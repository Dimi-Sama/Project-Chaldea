/* The C++ version of guest_menu.h; without the Rust library (src/runtime-rs/src/guest/menu.rs), and in tests/menu_compare.
   Included where cpu_t and the memory macros are known (whole_boot.cpp). */
#include "guest_menu.h"
#include "local_master.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
struct fgo_menu {
fgo_menu_host host;bool captured=false;   /* the Master of this session was kept */
int cover=-1;fgo_local_master read_back={};
explicit fgo_menu(const fgo_menu_host &h):host(h){}
void log(const char *format,...){char text[2400];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
void stage(const char *format,...){char text[400];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.stage(text);}
void master(){
    if(captured)return;
    if(!*host.card_entry||M32(*host.card_entry+0x80)!=9)return;
    captured=true;
    const u64 rec=GUEST_IMAGE_BASE+0x1c92b10;
    const u32 flag=(u32)M8(rec),gender=(u32)M32(rec+0x88);
    const u64 size=M64(rec+0x70),cap=M64(rec+0x78);
    char name[64]={};bool shape=size>0&&size<=FGO_LOCAL_MASTER_NAME_BYTES&&cap>=size&&cap<0x1000;
    if(shape){const u64 base=cap>=16?(u64)M64(rec+0x60):rec+0x60;for(u64 i=0;i<size;++i)name[i]=(char)(u8)M8(base+i);}
    log("portable.master_record flag=%u gender=%u name_size=%llu name_cap=%llu name_bytes=%s",flag,gender,(unsigned long long)size,(unsigned long long)cap,shape?name:"(unreadable)");
    if(!host.master->read||!host.master->write){log("portable.master_record: no local storage bound; nothing saved");return;}
    int kept=0;const fgo_status sv=shape?fgo_local_master_save_provisional(host.master,name,gender,&kept):FGO_INVALID;
    fgo_local_master &back=read_back;memset(&back,0,sizeof back);
    const fgo_status rd=fgo_local_master_load(host.master,&back);
    log("portable.master_record: provisional save status=%u kept_registered=%d; reload status=%u name_matches=%d gender=%u registration=%u cards=%u",
          (u32)sv,kept,(u32)rd,rd==FGO_OK&&shape&&!strcmp(back.name,name),(u32)back.gender,(u32)back.registration,(u32)back.card_count);
}

/* ---- loading screen (pc_frontend.h fgo_frontend_loading)
   The player sees the front end's loading screen from the first present until the PC menu is really there: the original has
   left its start-up mode and the menu's am2d windows are open (or, with FGO_PC_UI=overlay, the front end's own menu is the
   menu). Nothing is timed: the end is a measured condition, plus a bound for a menu that never opens (the front end's own menu
   then takes over rather than leaving the screen up for ever). Milestones go to stderr as "portable.startup stage=..." lines,
   which the launcher reads for its own splash. */
struct Loading{bool ready=false,started_logged=false,shown_logged=false;u64 started_ns=0,menu_ns=0;};
Loading portable_loading;
static constexpr u64 LOADING_MENU_SETTLE_NS=400000000ull;      /* the menu's windows finish their opening animation behind the screen */
static constexpr u64 LOADING_MENU_GIVE_UP_NS=25000000000ull;   /* after the game started: show whatever menu there is */
/* The start-up data task's state word (object whose pointer is at image+0x1c7bd08, state at +0x110; the same word the load
   watch reads; 12 = finished). Read only while the game has not yet left its start-up mode, and only from committed memory. */
u32 data_task_state(){
    auto readable=[&](u64 address,void *out,u32 bytes){return host.read(address,out,bytes)!=0;};
    u64 task=0;u32 state=0;
    if(!readable(GUEST_IMAGE_BASE+0x1c7bd08u,&task,8)||!task||!readable(task+0x110,&state,4))return FGO_FRONTEND_NO_STATE;
    return state;
}
void loading_update(fgo_frontend *it,u32 layers,u64 now){
    auto &L=portable_loading;
    if(L.ready||!it)return;
    if(!layers){L.ready=true;fgo_frontend_loading(it,0,FGO_FRONTEND_NO_STATE);return;}   /* no compositor: nothing to show it with */
    const bool started=fgo_frontend_game_started(it);
    if(started&&!L.started_ns){L.started_ns=now?now:1;}
    if(started&&!L.started_logged){L.started_logged=true;stage("portable.startup stage=game-started pass=%u",host.passes());}
    const bool menu_up=host.screens==1?(host.windows()!=0):started;
    if(menu_up&&!L.menu_ns)L.menu_ns=now?now:1;
    const bool settled=menu_up&&now-L.menu_ns>=LOADING_MENU_SETTLE_NS;
    const bool gave_up=started&&now-L.started_ns>=LOADING_MENU_GIVE_UP_NS;
    if(settled||gave_up){
        L.ready=true;fgo_frontend_loading(it,0,FGO_FRONTEND_NO_STATE);
        stage("portable.startup stage=main-menu-ready pass=%u%s",host.passes(),settled?"":" (the menu windows did not open; the front end's own menu is shown)");
        log("portable.loading screen ended: %s present=%llu pass=%u",settled?"the PC menu is up":"gave up waiting for the menu windows",(unsigned long long)host.presents(),host.passes());
        return;
    }
    fgo_frontend_loading(it,1,started?FGO_FRONTEND_NO_STATE:data_task_state());
}
/* Once per present: the game's mode (every present while the menu is up, four times a second in a session), then the menu's
   layer, under the overlay's own layers. */
void present(fgo_frontend *it,u64 now,u32 layers,u32 vw,u32 vh,fgo_overlay_frame *frame){
    const fgo_frontend_phase before=fgo_frontend_get_phase(it);
    if(fgo_frontend_visible(it)||!(host.presents()%15)){
        struct{u32 main,sub;}mode={};
        const bool ok=host.mode(&mode.main)!=0;
        fgo_frontend_game(it,now,ok,mode.main,mode.sub);
        /* the original selector of this session finished (its state 18; the Terminal follows): a covered selector is shown */
        if(fgo_frontend_get_phase(it)==FGO_FRONTEND_STARTING&&ok&&mode.main==2){
            u32 state=0,entry=0;const u64 selector=host.selector();const bool known=selector&&host.read(selector+0x20,&state,4);
            fgo_frontend_progress(it,known?state:FGO_FRONTEND_NO_STATE);
            /* or Mash welcomes a new Master (7, the registration at its state 4 or later) */
            if(known&&(state==18||(state==7&&*host.card_entry&&host.read(*host.card_entry+0x80,&entry,4)&&entry>=4)))fgo_frontend_session_ready(it,now);}
        /* QA only (FGO_PC_FRONTEND_COVER=0): nothing is covered, so captures show the original screens the panel would hide */
        {if(cover<0){const char *e=getenv("FGO_PC_FRONTEND_COVER");cover=!(e&&!strcmp(e,"0"));}
         if(!cover&&ok&&mode.main==2&&fgo_frontend_get_phase(it)==FGO_FRONTEND_STARTING)fgo_frontend_session_ready(it,now);}
        const fgo_frontend_phase after=fgo_frontend_get_phase(it);
        if(after!=before){char d[700];fgo_frontend_describe(it,d,sizeof d);
            log("portable.frontend phase %d -> %d (game mode %u/%u) present=%llu pass=%u | %s",(int)before,(int)after,mode.main,mode.sub,(unsigned long long)host.presents(),host.passes(),d);}
    }
    loading_update(it,layers,now);
    fgo_overlay_layer layer={},bar={};fgo_frontend_present(it,now,vw,vh,&layer);
    if(!layer.w||host.screens>=2)return;   /* QA recipes (poc, gallery): the game's own drawing is captured alone */
    const bool loading=fgo_frontend_is_loading(it);
    if(loading){
        fgo_frontend_present_bar(it,now,vw,vh,&bar);
        if(!portable_loading.shown_logged){portable_loading.shown_logged=true;
            stage("portable.startup stage=loading-screen pass=%u view=%ux%u",host.passes(),vw,vh);}
    }
    const u32 extra=bar.w?2:1,kept=frame->count<FGO_OVERLAY_LAYERS-extra?frame->count:FGO_OVERLAY_LAYERS-extra;
    for(u32 i=kept;i>0;--i)frame->layer[i+extra-1]=frame->layer[i-1];
    frame->layer[0]=layer;if(bar.w)frame->layer[1]=bar;
    frame->count=kept+extra;
}
};
static void fe_check_name(void *u,const char *name){((fgo_menu*)u)->host.check_name(name);}
static fgo_status fe_list(void *u,fgo_profile_info *out,uint32_t capacity,uint32_t *count){
    auto m=(fgo_menu*)u;return fgo_profile_list(fgo_master_session_root(m->host.session),out,capacity,count);
}
static fgo_status fe_play(void *u,const char *id,char *why,size_t why_bytes){
    auto m=(fgo_menu*)u;fgo_master_binding b={};fgo_status st;
    {m->host.reader(1);st=fgo_master_session_bind(m->host.session,id,m->host.now(),m->host.date(),&b);m->host.reader(0);}
    if(st){
        snprintf(why,why_bytes,"%s",st==FGO_UNAVAILABLE?"The save is in use by another game process, or it no longer exists.":
                                    st==FGO_INVALID?"The save does not verify; it was not opened and nothing was changed.":"The save could not be opened.");
        m->log("portable.frontend.bind refused slot=%s status=%d pass=%u",id,(int)st,m->host.passes());return st;}
    m->captured=false;m->host.begin(b.profile_id);
    m->log("portable.frontend.bind slot=%s state=%u cards=%u local-profile=%08x session-backup=%s pass=%u",id,(u32)b.info.state,(u32)b.info.card_count,b.profile_id,
          b.backup[0]?b.backup:"(unchanged)",m->host.passes());
    return FGO_OK;
}
static fgo_status fe_create(void *u,char id[FGO_PROFILE_ID_BYTES]){
    auto m=(fgo_menu*)u;const fgo_status st=fgo_master_session_create_slot(m->host.session,m->host.date(),id);
    m->log("portable.frontend.create status=%d slot=%s",(int)st,st?"-":id);return st;
}
/* The creation screen's "Create and start": a new slot (or the chosen EMPTY / unfinished one) is bound as Load Game binds a
   slot, then the registration answers are armed for this session. A slot that already holds a registered (or damaged) Master
   is refused before anything is bound: an existing Master is never overwritten. */
static fgo_status fe_create_master(void *u,const char *slot,const char *name,uint32_t look,char out[FGO_PROFILE_ID_BYTES],char *why,size_t why_bytes){
    auto m=(fgo_menu*)u;char id[FGO_PROFILE_ID_BYTES]="";fgo_status st;
    fgo_name_field check={};uint32_t bad=0;
    if(look>1||!name||fgo_name_insert_utf8(&check,name,&bad)==0||bad||fgo_name_check(&check,&bad)!=FGO_NAME_OK){
        snprintf(why,why_bytes,"The name or appearance is not valid.");return FGO_INVALID;}
    const char *root=fgo_master_session_root(m->host.session);
    if(slot&&slot[0]){
        fgo_profile_info info={};
        if((st=fgo_profile_inspect(root,slot,&info))!=FGO_OK){snprintf(why,why_bytes,"The chosen save cannot be read.");return st;}
        if(info.state!=FGO_PROFILE_EMPTY&&info.state!=FGO_PROFILE_PROVISIONAL){snprintf(why,why_bytes,"The chosen save already holds a Master; it was not changed.");return FGO_INVALID;}
        snprintf(id,sizeof id,"%s",slot);
    }else if((st=fgo_master_session_create_slot(m->host.session,m->host.date(),id))!=FGO_OK){
        snprintf(why,why_bytes,"A new save could not be created in the profiles folder.");return st;}
    if((st=fe_play(m,id,why,why_bytes))!=FGO_OK)return st;   /* binds, resets the session state */
    m->host.registration(name,look);
    snprintf(out,FGO_PROFILE_ID_BYTES,"%s",id);
    m->log("portable.pc_registration armed: slot=%s%s name=\"%s\" look=%s pass=%u",id,slot&&slot[0]?"":" (new)",name,look?"female":"male",m->host.passes());
    return FGO_OK;
}
static fgo_status fe_remove(void *u,const char *id,char *where,size_t where_bytes){
    auto m=(fgo_menu*)u;char moved[FGO_PROFILE_PATH_BYTES]="";
    const fgo_status st=fgo_profile_archive(fgo_master_session_root(m->host.session),id,m->host.date(),moved);
    snprintf(where,where_bytes,"%s",moved);m->log("portable.frontend.delete slot=%s status=%d moved to %s",id,(int)st,moved[0]?moved:"-");return st;
}
static void fe_ended(void *u){
    auto m=(fgo_menu*)u;const std::string id=fgo_master_session_bound(m->host.session);
    {m->host.reader(1);fgo_master_session_unbind(m->host.session,m->host.now());m->host.reader(0);}
    m->host.end();
    m->log("portable.frontend.session_ended slot=%s released pass=%u",id.c_str(),m->host.passes());
}
static void fe_settings(void *u){((fgo_menu*)u)->host.open_settings();}
static void fe_quit(void *u){auto m=(fgo_menu*)u;m->host.quit();m->log("portable.quit requested from the main menu (Exit Game)");}
static fgo_frontend *menu_open(fgo_menu *m,const char *platform,const char *build){
    fgo_frontend_desc fd={};
    fd.platform=platform;fd.build=build;fd.profiles_root=fgo_master_session_root(m->host.session);
    fd.host.user=m;fd.host.list=fe_list;fd.host.play=fe_play;fd.host.create=fe_create;fd.host.remove=fe_remove;fd.host.session_ended=fe_ended;
    fd.host.open_settings=fe_settings;fd.host.ui_event=[](void *u,uint32_t e){((fgo_menu*)u)->host.ui_event(e);};fd.host.quit=fe_quit;fd.host.check_name=fe_check_name;fd.host.create_master=fe_create_master;
    fgo_frontend *it=fgo_frontend_create(&fd);
    if(it)fgo_frontend_loading(it,1,FGO_FRONTEND_NO_STATE);   /* the loading screen until the menu is up (above) */
    return it;
}
extern "C" fgo_menu *fgo_menu_create(const fgo_menu_host *host){return new fgo_menu(*host);}
extern "C" void fgo_menu_destroy(fgo_menu *m){delete m;}
extern "C" fgo_frontend *fgo_menu_open(fgo_menu *m,const char *platform,const char *build){return menu_open(m,platform,build);}
extern "C" void fgo_menu_present(fgo_menu *m,fgo_frontend *it,uint64_t now,uint32_t layers,uint32_t vw,uint32_t vh,fgo_overlay_frame *frame){m->present(it,now,layers,vw,vh,frame);}
extern "C" void fgo_menu_master(fgo_menu *m){m->master();}
