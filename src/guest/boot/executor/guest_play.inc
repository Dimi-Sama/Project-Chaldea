/* The answers of a local player (guest_play.h), in C++: the reference of src/runtime-rs/src/guest/play, and what a build without
 * Rust uses. Included by whole_boot.cpp and by tests/play_compare.cpp, after lift_rt.h. */
#include "guest_play.h"
#include "local_event.h"
#include "local_issue.h"
#include "local_master.h"
#include "local_play.h"
#include "local_quest.h"
#include "local_sortie.h"
#include "local_summon.h"
#include "digital_deck.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
struct PlayTitle{u32 vtable,start,poll,sent,answer;const char *name;bool pending,inner;unsigned answers;};
struct fgo_play{
    fgo_play_host host;fgo_play_choices choices;fgo_arcade_storage store;fgo_play_counts counts;
    bool master_loaded,summon_pending,summon_accepted,summon_committed,start_pending,tlo_loading,lottery_done,stamp_noted;
    unsigned summon_card_count;fgo_master_card summon_cards[FGO_LOCAL_MASTER_MAX_BATCH];
    std::vector<fgo_event_quest> quests;bool quests_read;
    bool sortie_commit_armed;unsigned sortie_card_count;fgo_master_card sortie_cards[FGO_LOCAL_SORTIE_MAX_CARDS];
    bool result_captured;unsigned result_count;fgo_quest_record result_records[32];
    PlayTitle titles[4];unsigned quest_dump_pass;
    bool shutdown_sequence,shutdown_sprites_down,registry_done,pools_noted,counted_noted;unsigned sprites_noted,refusals,issues_noted;
};
static fgo_play *P; /* one at a time */
static unsigned long long play_rva(u64 a){return a>=GUEST_IMAGE_BASE&&a<GUEST_IMAGE_BASE+GUEST_IMAGE_SIZE?a-GUEST_IMAGE_BASE:a;}
static void play_log(const char *format,...){
    char text[4096];va_list l;va_start(l,format);vsnprintf(text,sizeof text,format,l);va_end(l);P->host.log(text);
}
static u64 play_call(cpu_t *s,u64 rva,std::initializer_list<u64> list){return P->host.call(s,rva,(const uint64_t*)list.begin(),(uint32_t)list.size());}
struct PlayFiles{PlayFiles(){P->host.files_lock(1);}~PlayFiles(){P->host.files_lock(0);}};
/* PORTABLE local profile reader. With the Aime capability off, the Manager
   holds the image's null adapter (vtable 0x1303fc0) whose unit is the static null AimeUnit (object 0x197cac8, vtable
   0x1300f88). Their methods are shared constant stubs ("no reader"), so each is taken over only when `this` is exactly
   that object, and the stub body runs unchanged for every other caller. The unit slots follow the image's own
   app_am_aime_detail::AimeUnit (vtable 0x1303dd0) and the owned virtual reader answers them for one local profile.
   Nothing is written except the caller's out-record of slot +0x60, filled field by field like the image's own default
   constructor (0x23b390) plus the local card fields. */
static void play_reader_write_card(u64 out,const fgo_local_card &c){
    for(unsigned i=0;i<0x60;++i)M8(out+i)=0;
    M8(out)=c.valid;M8(out+1)=c.mobile;
    for(unsigned i=0;i<FGO_LOCAL_OFFLINE_ID_BYTES;++i)M8(out+2+i)=c.offline_id[i];
    for(unsigned i=0;i<FGO_LOCAL_CODE_BYTES;++i)M8(out+0x13+i)=c.access_code[i];
    M32(out+0x20)=c.aime_id;M8(out+0x24)=c.sega_id_registered;
    M64(out+0x40)=0xf; /* empty std::string capacity, as 0x23b390; size, buffer and the ID vector stay zero */
}
static int play_reader(cpu_t *s,unsigned rva){
    fgo_local_reader *r=P->host.reader;auto &st=P->counts;
    const u64 self=R64(RCX);if(!r||!self)return 0;
    const u64 manager=M64(GUEST_IMAGE_BASE+0x1bf90a0);
    const u64 facade=manager?(u64)M64(manager+0x100):0ULL;
    const u64 unit=GUEST_IMAGE_BASE+0x197cac8;
    const u64 now=P->host.now();u64 result=0;
    if(facade&&self==facade&&M64(facade)==GUEST_IMAGE_BASE+0x1303fc0){
        if(rva!=0x23b700)return 0;
        ++st.reader.facade_calls;result=1; /* Aime::enabled: a reader is present */
    }else if(self==unit&&M64(unit)==GUEST_IMAGE_BASE+0x1300f88){
        ++st.reader.calls;st.reader.last_slot=rva;
        switch(rva){
        case 0x23b1e0:result=fgo_local_reader_active(r,now);break;
        case 0x23b1f0:result=fgo_local_reader_ready(r,now);break;
        case 0x23b200:result=fgo_local_reader_busy(r,now);break;
        case 0x23b210:result=fgo_local_reader_connected(r,now);break;
        case 0x23b220:result=fgo_local_reader_has_error(r,now);break;
        case 0x23b230:result=fgo_local_reader_error(r,now);break;
        case 0x23b240:result=fgo_local_reader_error_detail(r,now);break;
        case 0x23b250:{const u64 flag=R64(RDX);result=fgo_local_reader_start(r,flag?(u32)(u8)M8(flag):0,now);
            if(result){++st.reader.starts;if(!st.reader.first_start){st.reader.first_start=P->host.pass();
                play_log("portable.profile.reader.start pass=%u ret=%llx",P->host.pass(),(unsigned long long)play_rva(M64(R64(RSP))));}}
            break;}
        case 0x23b270:result=fgo_local_reader_confirm_pending(r,now);break;
        case 0x23b280:result=fgo_local_reader_confirm_kind(r,now);break;
        case 0x23b370:result=fgo_local_reader_confirm_answer(r,(u32)(R64(RDX)&0xff),now);break;
        case 0x23b390:{const u64 out=R64(RDX);if(!out)return 0;fgo_local_card c;fgo_local_reader_card(r,now,&c);
            play_reader_write_card(out,c);result=out;
            if(c.aime_id!=0xffffffffu&&!st.reader.first_card){st.reader.first_card=P->host.pass();st.reader.local_id=c.aime_id;
                play_log("portable.profile.reader.card pass=%u local-profile=%08x (local namespace; not an Aime credential)",P->host.pass(),c.aime_id);}
            if(c.aime_id!=0xffffffffu)++st.reader.cards;
            break;}
        case 0x23b3f0:result=fgo_local_reader_cancel(r,now);if(result)++st.reader.cancels;break;
        default:return 0;
        }
    }else return 0;
    st.reader.bound=1;
    R64(RAX)=result;R64(RSP)+=8;return 1;
}
/* SelCardRead's own availability predicate (0x8895e0, one caller: the controller's start at 0x887700). The original answers
   "a card source may be used now" as: a reader present, ready, AND the ALL.Net authentication state of the Allnet facade
   (0xe50d20). The second term belongs to the Aime network login, which does not exist here. PORTABLE asks the owned
   local reader instead; the Allnet facade is not consulted and no authentication result is produced or changed. */
static int play_card_source(cpu_t *s){
    auto &st=P->counts;
    const u32 ready=fgo_local_reader_ready(P->host.reader,P->host.now());
    if(++st.reader.source_queries==1)play_log("portable.profile.card_source first query pass=%u ret=%llx: local reader %s; Allnet facade not consulted",
        P->host.pass(),(unsigned long long)play_rva(M64(R64(RSP))),ready?"ready":"not ready");
    if(ready)++st.reader.source_available;
    R64(RAX)=ready;R64(RSP)+=8;return 1;
}
/* PORTABLE local player entry. The Aime login request (net_mgr::pre_start, Manager vtable 0x1404e90) asks a game server which
   player a card belongs to. Its answer is a status plus a small plain struct in the Manager (+0xb0, status at +0xb8), which the
   image's own handler 0xb105b0 maps to the controller result and (0xb80cf0) copies into the player record. With a local profile
   there is no server: the ctrl step 0xaf8240 (poll) is answered from the local profile instead of the bank request. The profile
   has no stored game player, so the answer is the original's "no player" status -3 (handler: r=7, player flag +0x19, controller
   result 3 = CARD_ENTRY, the game's own new-player registration). The image's handler runs unchanged; no player data, session
   token or authorisation is invented, and -3 is used only because it is what "no player yet" means in 0xb80cf0 / 0xb105b0. */
static void play_issue_first();
static int play_local_entry(cpu_t *s){
    auto &st=P->counts;const u64 self=R64(RCX);
    if(!self||M64(self)!=GUEST_IMAGE_BASE+0x1404e90)return 0;
    /* A registered local Master (stored only after the original consumer accepted a summon) is a returning player: the answer is the
       original's status 1 (player exists) with the Master's name and gender in the answer struct, which the image's own b80cf0 then
       copies into the player record. Without one the answer stays -3 (no player yet). Only the fields the Master really holds are filled. */
    u32 answer=0xfffffffdu;
    P->master_loaded=false;
    {   static fgo_local_master pm;
        if(P->store.read){
            memset(&pm,0,sizeof pm);
            if(fgo_local_master_load(&P->store,&pm)==FGO_OK&&pm.registration==FGO_MASTER_REGISTERED&&pm.card_count>0){
                P->master_loaded=true;play_issue_first();
                if(!st.entries)play_log("portable.master.reload owned codec: name=%s gender=%u registered=%u card_count=%u first_words=%u/%u (card use by game unverified)",
                    pm.name,pm.gender,pm.registration,pm.card_count,pm.cards[0].word0,pm.cards[0].word1);
                const u64 sp=R64(RSP);const u64 buf=(sp-0x400)&~0xfULL;R64(RSP)=sp-0x500;
                const size_t len=strlen(pm.name);for(size_t i=0;i<=len;++i)M8(buf+i)=(u8)pm.name[i];
                play_call(s,0x70fe0,{self+0xc0,buf});
                R64(RSP)=sp;M32(self+0xe0)=pm.gender;
                M32(self+0x140)=1; /* terms version agreed (record +0x1c830, read by 0xb87e60): a registered Master passed the terms window before the name entry */
                {   /* mstr_exp (answer +0x34): the Master EXP the client computed in earlier sessions (src/runtime/local_play.h). */
                    fgo_local_play play;const fgo_status ps=fgo_local_play_load(&P->store,&play);
                    if(ps==FGO_OK)M32(self+0xe4)=play.master_exp;
                    play_log("portable.play_data.load master exp %u into the login answer (store status %u)",ps==FGO_OK?play.master_exp:0u,(u32)ps);}
                answer=1;
            }
        }
    }
    M32(self+0xb8)=answer;
    if(P->host.call_raising(s,0xb105b0,self))return 1; /* guest EH pending: propagate */
    if(++st.entries==1||answer==1){st.entry_status=answer;st.entry_pass=P->host.pass();
        play_log("portable.local_entry pre_start answered from the local profile: status %d (%s), no network; pass=%u",(int)answer,answer==1?"returning player: registered local Master":"no player",P->host.pass());}
    R64(RAX)=1;R64(RSP)+=8;return 1;
}
/* SelCardRead state 0x14 (0x8896e0). The translated body only contains the first block of the image's jump table 0x889948 (result
   0 and 5, the error exit); the other seven case blocks (0x889792 .. 0x889908) are not part of the Ghidra function and were never
   translated, so a login answer other than "error" aborts at the jump table. The step is re-expressed here from the decoded blocks,
   calling the image's own functions for every effect. Only used with a bound local reader. */
static int play_card_login_step(cpu_t *s){
    const u64 self=R64(RCX);
    if(!self||!P->host.reader)return 0;
    const u32 state=M32(self+0x80);
    if(!(play_call(s,0x182c60,{self+0xb0})&0xff)){R64(RAX)=state;R64(RSP)+=8;return 1;}
    const u64 selector=play_call(s,0x881c80,{});M32(selector+0x80)=0x1e;
    play_call(s,0xd337a0,{GUEST_IMAGE_BASE+0x13abb50,0});
    const u64 slot=R64(RSP)+0x10;M64(slot)=0;
    play_call(s,0xafdbb0,{self+0xff,slot});
    const u32 r=(u32)M32(slot);u32 next=state;
    auto fail=[&](){M32(self+0xb8)=2;play_call(s,0x88b740,{});play_call(s,0x889a90,{self,1});next=0x25;};
    switch(r){
    case 0:case 1:case 3:case 4:case 5:fail();break;
    case 2:M32(self+0xb8)=2;play_call(s,0x88b740,{});
        if(M8(self+0xfe)==0){play_call(s,0x889a90,{self,1});next=0x25;}else next=0x16;break;
    case 6:{u32 v=4;if(M8(self+0xfe))v=7;M32(self+0xb8)=v;
        const u64 pd=play_call(s,0xb878c0,{});
        if(!(play_call(s,0xb87e60,{pd})&0xff)||M8(self+0x108))next=0x26;else{M32(self+0x104)=0x26;next=0x1f;}break;}
    case 7:{M32(self+0xb8)=M8(self+0xfe)?8:3;
        if(M8(self+0xfd)==0){const u64 pd=play_call(s,0xb878c0,{});
            const u32 v=(play_call(s,0x188980,{})&0xff)?9:0xb;
            if(!(play_call(s,0xb87e60,{pd})&0xff)){play_call(s,0x8899a0,{self});next=v;}
            else{M32(self+0x104)=v;next=0x1f;}
        }else{play_call(s,0x8899a0,{self});next=0x26;}break;}
    case 8:{play_call(s,0x88b740,{});const u64 pd=play_call(s,0xb878c0,{});
        if(play_call(s,0xb87e60,{pd})&0xff){M32(self+0x104)=0x21;next=0x1f;}else next=0x21;break;}
    default:break;
    }
    play_log("portable.card_login_step pre_start result=%u -> controller result=%u next state=%u pass=%u",r,(u32)M32(self+0xb8),next,P->host.pass());
    R64(RAX)=next;R64(RSP)+=8;return 1;
}
/* PC Free Play (decision D-5). The new-player registration task CARD_ENTRY_MAIN (0x88b8b0) is started by the selector with
   0x88be70(paid): in the arcade flow a new card first runs the BUY_GP window (state 1, 0x87db70(1)) and only continues when the
   credits were paid; the second pass (result 8) starts it with paid=1 and the task takes its own "already paid" branch (state 0:
   player flag +0x18 = 1, +0x10 = 0xc, then registration, state 3). A standalone game has no coin purchase, so the payment
   requirement is satisfied from the start: the image's own paid=1 branch runs. No GP value is written, no purchase or payment
   acknowledgement is produced, and no spend request is answered. Transitional: later GP / spend_credit consumers are to be
   handled when they are reached. */
static void play_free_play_card_entry(cpu_t *s){
    auto &st=P->counts;
    if(R64(RCX)&0xff)return;
    R64(RCX)=1;
    if(++st.free_play==1)play_log("portable.free_play CARD_ENTRY_MAIN started as already paid (no BUY_GP window); pass=%u",P->host.pass());
}
/* PORTABLE local first summon (opt-in: env FGO_PORTABLE_LOCAL_SUMMON=1).
   The original first summon of 11.51 is: CARD_ENTRY_MAIN starts the net_mgr::pd_registration manager (global 0x1c90af0; start = vtable slot 1 0xafff20, poll =
   slot 2 0xaf6160, module 7 below them), and the manager's own handlers (slot 9 0xb10300 and slot 10 0xb06500) write the
   result block that CARD_ENTRY_MAIN copies (0xae9030: status, then one 0x30-byte element). Up to 11.00 the summon adapter also took it,
   to print the card; it still does for the cards of a sortie, whose request has the stamps its slot 0xde50c0 builds.
   Here, and only here, three things differ from the original and all three are PC-native, labelled and PORTABLE-only:
     1. the identity getter 0x24ef20, when called by the adapter's stamp builder (return address inside 0xde50c0), is answered with an
        install-scoped value from the local profile id (fgo_summon_local_stamp_source); the getter itself is never entered or changed;
     2. the manager's start (0xafff20) does not build or send a module-7 request: it runs the original pre-send hook (slot 8) and arms
        the local answer;
     3. the manager's poll (0xaf6160) answers from the native PC starter policy (fgo_summon_starter): one 0x30-byte element
        (install-scoped stamp, words from the policy), then the image's own slot 9 / slot 10 handlers run unchanged.
   Nothing here claims the original server's rules. The Master is registered only after the result block holds the card and
   CARD_ENTRY_MAIN accepted the result (state 0xb -> 0xc, which requires result status 2). */
static void play_summon_put16(u64 a,u16 v){M8(a)=(u8)v;M8(a+1)=(u8)(v>>8);}
/* Event schedule of the login follow-up (net_mgr::start answer, reader 0xeef3e0; answer = manager +0x98). The title
   server published the events it held in three lists that the start handler 0xb80f20 copies into the player record:
     tlf_open_setting_list   +0x4a0  elements 0xf028e0 (tlf_open_id, times, tlf_scenario_id, singularity_id, shop, image set, ...)
     quest_force_setting_list +0x470  elements 0xedbb00 (quest_id, quest_open, quest_close: the per-quest schedule)
     tlf_banner_setting_list +0x518  elements 0xf02370 (tlf_open_id, banner_data_id, priority, start_time, end_time)
   Each list is read here exactly as the original reader does: the image's JSON parser 0x16a5e0, the list reader, the
   container assignment, the temporary's destruction. text: a JSON array. Returns the element count now in the answer. */
static unsigned play_start_answer_list(cpu_t *s,u64 smgr,const char *what,const char *text){
    struct L{const char *name;u32 reader,assign,destroy,element,offset;bool vector_destroy;};
    static const L lists[]={{"tlf_open_setting_list",0xe82410,0xe60ae0,0x5711d0,0,0x4a0,false},
                            {"quest_force_setting_list",0xe7a900,0xadb540,0xafac30,0x58,0x470,true},
                            {"tlf_banner_setting_list",0xe822c0,0xadd630,0x60c480,0x60,0x518,true}};
    const L *l=nullptr;for(auto &x:lists)if(!strcmp(x.name,what))l=&x;
    if(!l||!text)return 0;
    const u64 len=strlen(text);if(!len)return 0;
    if(len>0x60000){play_log("portable.event.answer %s: %llu byte(s) of JSON exceeds MOST_TEXT (393216); list dropped",what,(unsigned long long)len);return 0;}
    const u64 sp=R64(RSP);const u64 base=(sp-0x400-len-0x80)&~0xfULL;const u64 json=base,tmp=base+0x20,txt=base+0x80;
    for(unsigned k=0;k<0x80;++k)M8(base+k)=0;
    for(u64 k=0;k<len;++k)M8(txt+k)=(u8)text[k];
    R64(RSP)=base-0x100;                                                    /* scratch below the live frames */
    play_call(s,0x16a5e0,{json,txt,len});
    play_call(s,l->reader,{tmp,json});
    const u64 dst=smgr+0x98+l->offset;
    play_call(s,l->assign,{dst,tmp});
    if(l->vector_destroy){const u64 first=M64(tmp),cap=M64(tmp+0x10);if(first)play_call(s,l->destroy,{tmp,first,(cap-first)/l->element});}
    else play_call(s,l->destroy,{tmp});
    play_call(s,0x1216a0,{json});
    R64(RSP)=sp;
    unsigned n=0;if(l->element){const u64 a=M64(dst),b=M64(dst+8);n=a&&b>=a?(unsigned)((b-a)/l->element):0;}
    play_log("portable.event.answer %s: %llu byte(s) of JSON read by the image's reader 0x%x into the start answer +0x%x%s%u element(s)",
          what,(unsigned long long)len,l->reader,l->offset,l->element?": ":" (container), ",n);
    return n;
}
/* Offline event archive (src/runtime/local_event.h): the held events, answered in the start answer's
   own lists. Descriptors are read from the game's loaded event table (arms_mst_coop_event_setting, manager 0x1c7a490: sorted
   0x1e0-byte entries, id at +0, descriptor at +8: image_data_set_id +0x20, sel_shop_id +0x24, event_2d_set std::string +0x28,
   direct_quest_list +0x98; lookup 0x9add50); quests from the installation's rom/single/quest_prop_*.txt. FGO_PORTABLE_EVENTS =
   all (default) | off | comma list of event singularities. FGO_PORTABLE_EVENT_ROWS / _FORCE / _BANNERS (diagnostic) replace
   the archive's lists. */
static std::string play_guest_string(u64 at){
    const u64 size=M64(at+0x10),cap=M64(at+0x18);if(size>256)return std::string();
    const u64 data=cap>=16?M64(at):at;std::string r;for(u64 i=0;i<size;++i)r+=(char)M8(data+i);return r;
}
static const std::vector<fgo_event_quest> &play_event_quests(){
    /* Read through the same file provider the game reads its rom with (no host path of our own). */
    auto &quests=P->quests;
    if(P->quests_read)return quests;P->quests_read=true;
    auto files=P->host.files;if(!files){play_log("portable.event.archive no file provider: no quest read");return quests;}
    PlayFiles lock;
    fgo_boot_file_entry entry;fgo_boot_find *find=fgo_boot_files_find_first(files,"rom/single/quest_prop_*.txt",&entry);
    if(!find){play_log("portable.event.archive no rom/single/quest_prop file in the installation");return quests;}
    static char buf[16384];
    do{const std::string guest=std::string("rom/single/")+entry.name;fgo_boot_file *f=fgo_boot_files_open(files,guest.c_str(),"rb");if(!f)continue;
       const uint64_t n=fgo_boot_files_read(f,buf,1,sizeof buf);fgo_boot_files_close(f);
       fgo_event_quest q;if(fgo_event_parse_quest_prop(buf,(size_t)n,&q))quests.push_back(q);}while(quests.size()<FGO_EVENT_QUEST_MAX&&!fgo_boot_files_find_next(find,&entry));
    fgo_boot_files_find_close(find);
    play_log("portable.event.archive %zu quest_prop file(s) read from the installation",quests.size());
    return quests;
}
static void play_event_archive_answer(cpu_t *s,u64 smgr){
    const char *rows=P->choices.event_rows,*force=P->choices.event_force,*banners=P->choices.event_banners;
    if(rows||force||banners){
        play_log("portable.event.archive DIAGNOSTIC rows from the environment replace the archive");
        if(rows)play_start_answer_list(s,smgr,"tlf_open_setting_list",rows);
        if(force)play_start_answer_list(s,smgr,"quest_force_setting_list",force);
        if(banners)play_start_answer_list(s,smgr,"tlf_banner_setting_list",banners);
        return;
    }
    fgo_event_policy policy;
    if(fgo_event_policy_parse(P->choices.events,&policy)){play_log("portable.event.archive FGO_PORTABLE_EVENTS is not all, off or a list of singularities: no event held");return;}
    if(!policy.all&&!policy.count){play_log("portable.event.archive off (FGO_PORTABLE_EVENTS=off): no event held");return;}
    const u64 B=GUEST_IMAGE_BASE,base=M64(B+0x1c7a490);
    if(!base){play_log("portable.event.archive the event descriptor table is not loaded: no event held");return;}
    const u64 first=M64(base+0x18),end=M64(base+0x20);
    if(!first||end<first||(end-first)%0x1e0||(end-first)/0x1e0>512){play_log("portable.event.archive event descriptor table not readable (%llx..%llx): no event held",(unsigned long long)first,(unsigned long long)end);return;}
    std::vector<fgo_event_descriptor> descriptors;
    for(u64 e=first;e<end;e+=0x1e0){const u64 d=e+8;fgo_event_descriptor x={};
        x.event_id=(int32_t)M32(e);x.image_data_set_id=(int32_t)M32(d+0x20);x.shop_id=(int32_t)M32(d+0x24);
        x.singularity_id=fgo_event_singularity_of_set(play_guest_string(d+0x28).c_str());x.direct_quest_list=M32(d+0x98)?1:0;
        descriptors.push_back(x);}
    const auto &quests=play_event_quests();
    static fgo_event_archive archive;
    if(fgo_event_archive_build(descriptors.data(),(uint32_t)descriptors.size(),quests.data(),(uint32_t)quests.size(),&policy,&archive)){play_log("portable.event.archive build refused: no event held");return;}
    char line[600];int o=0;
    for(uint32_t i=0;i<archive.count&&o<500;++i)o+=snprintf(line+o,sizeof line-o," %d(id %d, %u quests)",archive.events[i].singularity_id,archive.events[i].event_id,archive.quest_count[i]);
    play_log("portable.event.archive %zu event descriptor(s) in the game's table, %zu shipped quest(s); held: %u event(s):%s",descriptors.size(),quests.size(),archive.count,o?line:" none");
    if(!archive.count)return;
    static char text[0x60000];
    if(fgo_event_open_rows_json(&archive,text,sizeof text))play_start_answer_list(s,smgr,"tlf_open_setting_list",text);
    if(fgo_event_force_rows_json(&archive,quests.data(),(uint32_t)quests.size(),text,sizeof text))play_start_answer_list(s,smgr,"quest_force_setting_list",text);
    else play_log("portable.event.archive quest schedule rows do not fit: quests stay as the client's own dates");
}
static int play_local_summon(cpu_t *s,unsigned rva){
    
    const u64 B=GUEST_IMAGE_BASE,mgr=B+0x1c90af0;
    if(rva==0x24ef20){
        const u64 ret=play_rva(M64(R64(RSP)));
        if(ret<0xde50c0||ret>=0xde50c0+0xa2)return 0;   /* only the adapter's stamp builder */
        u8 id[12];fgo_summon_local_stamp_source(*P->host.seed,id);
        const u64 out=R64(RCX);M64(out)=0;M32(out+8)=0;
        for(unsigned i=0;i<12;++i)M8(out+i)=id[i];
        if(!P->stamp_noted){P->stamp_noted=true;play_log("portable.summon.stamp_source adapter stamp builder answered with the install-scoped local value (not a keychip / machine identity); getter 0x24ef20 not entered; pass=%u",P->host.pass());}
        R64(RAX)=out;R64(RSP)+=8;return 1;
    }
    if(rva==0xafff20&&R64(RCX)==mgr){
        const u64 vt=M64(mgr);
        play_call(s,M64(vt+0x40)-B,{mgr});          /* slot 8: the original pre-send hook (adapter prepare + player into the request) */
        M32(mgr+0x90)=600;M8(mgr+0x94)=0;M32(mgr+0x100)=0;
        P->summon_pending=true;
        play_log("portable.summon.start pd_registration request armed locally (no module-7 request built or sent); pass=%u",P->host.pass());
        R64(RAX)=1;R64(RSP)+=8;return 1;
    }
    if(rva==0xaf6160&&R64(RCX)==mgr&&P->summon_pending){
        P->summon_pending=false;
        const u64 vt=M64(mgr);
        /* Which card: the one the image's own first-summon screen presents, read from the
           instruction that names it. FGO_PORTABLE_STARTER=draw keeps the earlier PC-native draw (one of 120 base Servants by the
           local profile id), which is also the answer when the instruction is not the expected one. */
        fgo_master_card card={};bool first_card=false;u32 presented=0;
        if(!P->choices.drawn_starter){
            u8 code[10];for(unsigned k=0;k<10;++k)code[k]=M8(B+FGO_SUMMON_FIRST_PRESENTED_RVA+k);
            first_card=fgo_summon_first_presented(code,&presented)&&fgo_summon_first(presented,1,&card)==FGO_OK;
            if(!first_card)play_log("portable.summon.policy the first-summon screen's card could not be used (instruction read=%d value=%u): PC-native draw instead",
                                 fgo_summon_first_presented(code,&presented),presented);
        }
        if(!first_card&&fgo_summon_starter(*P->host.seed,1,&card)!=FGO_OK){play_log("portable.summon.refused starter policy refused");R64(RAX)=1;R64(RSP)+=8;return 1;}
        play_log("portable.summon.policy %s: card %u/%u for local profile %08x",first_card?"the card the original first-summon screen presents (image 0x8872df)":"PC-native draw (not the original's card)",
              (u32)card.word0,(u32)card.word1,*P->host.seed);
        const u64 sp=R64(RSP);const u64 elem=(sp-0x400)&~0xfULL;R64(RSP)=sp-0x500;   /* scratch below the live frames */
        M64(mgr+0x110)=M64(mgr+0x108);                                                  /* answer vector := empty */
        play_call(s,0xde1f30,{elem});                                              /* the image's default 0x30-byte answer element */
        u8 id[12];fgo_summon_local_stamp_source(*P->host.seed,id);for(unsigned k=0;k<12;++k)M8(elem+k)=id[k];
        play_summon_put16(elem+0xc,card.word0);play_summon_put16(elem+0xe,card.word1);
        play_call(s,0x8cc870,{mgr+0x108,elem});
        R64(RSP)=sp;
        M32(mgr+0x100)=1;                                                               /* server code 1 = success */
        play_call(s,M64(vt+0x48)-B,{mgr});                                         /* slot 9: result block (status 2, card) */
        play_call(s,M64(vt+0x50)-B,{mgr});                                         /* slot 10: the adapter, which waits for nothing */
        const u64 result=play_call(s,0xae9030,{});const u32 status=result?(u32)M32(result):0u;
        const u32 w0=result?(u32)M8(result+0x14)|(u32)M8(result+0x15)<<8:0u,w1=result?(u32)M8(result+0x16)|(u32)M8(result+0x17)<<8:0u;
        play_log("portable.summon.answer local first summon (%s): result status %u (2 = accepted), card %u/%u; pass=%u",first_card?"original presentation card":"PC-native draw",status,w0,w1,P->host.pass());
        if(status==2&&w0==card.word0&&w1==card.word1){P->summon_card_count=1;P->summon_cards[0]=card;P->summon_accepted=true;}
        R64(RAX)=1;R64(RSP)+=8;return 1;
    }
    /* The selector's second request after the card entry (state 8 -> 9): net_mgr::start (manager global 0x1c90280, module 5, start slot 1
       0xb036f0, poll slot 2 0xaf8920, handler slot 9 0xb10dd0 -> 0xb80f20 into the player record). A registered local Master has no server-side
       "start data": this experimental seam sets only code 1 over the Manager-owned answer.
       It does not establish empty progress: acebe0 has nonzero/nested constructor defaults,
       and the original b036f0 per-request acebe0/ae1410 reset is currently omitted.
       Same opt-in seam, after original summon acceptance. */
    const u64 smgr=B+0x1c90280;
    if(rva==0xb036f0&&R64(RCX)==smgr&&(P->summon_committed||P->master_loaded)){
        const u64 vt=M64(smgr);
        play_call(s,M64(vt+0x40)-B,{smgr});        /* slot 8: the original pre-send hook */
        M32(smgr+0x84)=600;M8(smgr+0x88)=0;P->start_pending=true;
        play_log("portable.start.start net_mgr::start request armed locally (no module-5 request sent); pass=%u",P->host.pass());
        R64(RAX)=1;R64(RSP)+=8;return 1;
    }
    if(rva==0xaf8920&&R64(RCX)==smgr&&P->start_pending){
        P->start_pending=false;
        const u64 vt=M64(smgr);
        M32(smgr+0x98)=1; /* experimental status only; remaining response fields are unvalidated */
        play_event_archive_answer(s,smgr);   /* the offline event archive's schedule */
        play_call(s,M64(vt+0x48)-B,{smgr});         /* slot 9: result block + player record */
        play_call(s,M64(vt+0x50)-B,{smgr});         /* slot 10 */
        play_log("portable.start.answer EXPERIMENTAL net_mgr::start local code 1; response/progression contract unvalidated; pass=%u",P->host.pass());
        R64(RAX)=1;R64(RSP)+=8;return 1;
    }
    return 0;
}
/* PORTABLE local quest progress. Grand Order -> a singularity starts
   net_mgr::get_singularity_quest_progress (manager global 0x1c8c670, module 0x26: start = slot 1 0xaff510, poll = slot 2 0xaf5820,
   pre-send hook = slot 8 0xb13510, result handler = slot 9 0xb0f9d0, slot 10 empty). The menu (0x533180 / 0x532c50) waits for the
   task and continues only when the result block 0x1c8cb68 reads status 2, which the handler writes for answer code 1; then the
   game's own quest property manager (0x1c53660) links every quest definition of rom/single to the player's quest records and
   evaluates their conditions itself (0x7aaf50 -> 0x4c6ed0: a quest counts as cleared when its record's best_result is not -1).
   The answer (manager +0x160, JSON writer 0xf4a3c0) is {cmd_result, quest_progress_list, coop_quest_progress_list,
   coop_quest_game_record_list, sync_play_data_response, ...}: the per-quest RESULTS the player has, not what is open.
   Here: the original start runs unchanged (it resets request and answer and runs its pre-send hook; its send finds no title
   server), then the request is marked as sent so that the task polls; the poll is answered with cmd_result 1 over the answer
   the original start has just reset: no quest result (this Master has played none: nothing local records a battle result yet),
   empty co-op lists, and the play-data block as the session's start left it. The image's own handler then runs.
   Nothing is marked cleared or opened here; which quests are open is decided by the original from its own data.
   FGO_PORTABLE_LOCAL_QUEST=off keeps the unanswered request (the original's communication error). */
/* PORTABLE offline sortie card draw (a project decision;
   native side src/runtime/local_sortie.h). Two seams, both only in play sessions (FGO_PORTABLE_LOCAL_SUMMON=1) and switched off
   together with FGO_PORTABLE_SORTIE_DRAW=off (the sortie then fails at state 5).
   1. The lottery setting. The sortie (0x8a2f50 state 5) draws one card per OPEN TYPE-3 card lottery of the calendar (0x1c7afd0
      +0x1a8, 0x9cd320), which the calendar refresh 0x9cdff0 (Advertise start) copies from the databank TloSetting (bank object
      0x1f18a10, vtable 0x14f33e8; getter 0xe487f0: +0x88 when the title server answered, +0xa8 when the cache was loaded).
      PORTABLE never runs the databank (no title server), so the list is empty. Here, before that refresh and only when the bank
      holds nothing, the image's own cache loader of this bank (slot 7, 0xe0f770: reset, 0xe1ba50 -> 0xe4b280 reads the cached
      text, 0xe41b90 decodes it with the element reader 0xefe120, copy to +0xa8, loaded flag +0xa0) runs once, and the cached
      text it reads (0xe4b280 called from 0xe1ba50) is a PC-native one: ONE type-3 lottery, lineup 1, no artwork ids, open
      2018-01-01T07:00+09:00 (the Terminal's own reference time) to 2099-12-31. Nothing else of the bank or calendar is written.
      Type 3 is read only by the sortie, the Terminal (0x93b600, the latest open lineup) and 0x5c8cc0; the summon menus skip it
      (0x9cc7f0 excludes type 3, 0x9cd570 reads type 6 only).
   2. The draw. single_battle_start (below) carries one 16-byte entry per prepared card (12-byte stamp, lineup id at +0xc,
      request vector +0xd8) and its answer's lot_res_list goes to the summon adapter's consumer. The poll answer is built from
      the native transaction: fgo_sortie_begin returns the Master's pending draw or makes and stores a new one BEFORE the answer
      exists; each element is the image's default element (0xde1f30) with the adapter's own stamp echoed (sid +0), tc_id
      (+0xc) = the drawn card, dcrt_id (+0xe) = 0, is_new / is_new_unq_id (+0x14 / +0x18) from the Master's collection. After
      the image's slot 9 (result block, status 2 for code 1) and slot 10 (adapter consumer 0xde44d0) ran, the cards are
      committed to the Master only if the adapter reached its done state 0x14 with exactly these words in its records; otherwise
      the draw stays pending and the next sortie answers the same cards. The card is issued later by the digital issue seam. */
static const char portable_tlo_setting_text[]=
    "[{\"tc_lottery_type\":3,\"lineup_id\":1,\"disp_priority\":0,\"frontispiece_id\":0,"
    "\"start_time\":\"2018-01-01T07:00:00+09:00\",\"end_time\":\"2099-12-31T23:59:59+09:00\",\"summon_ticket_banner_id\":0}]";
static int play_sortie_lottery(cpu_t *s,unsigned rva){
    if(P->choices.no_sortie_draw)return 0;
    const u64 B=GUEST_IMAGE_BASE,bank=B+0x1f18a10;
    if(rva==0x9cdff0){
        if(P->lottery_done)return 0;P->lottery_done=true;
        if(M64(bank)!=B+0x14f33e8){play_log("portable.sortie_lottery bank object %llx has vtable %x, not BankTloSetting: nothing loaded",(unsigned long long)play_rva(bank),(u32)play_rva(M64(bank)));return 0;}
        if(M8(bank+0x80)||M8(bank+0xa0)){play_log("portable.sortie_lottery TloSetting already holds data (server %u cache %u): the original's own list is used",(u32)M8(bank+0x80),(u32)M8(bank+0xa0));return 0;}
        P->tlo_loading=true;play_call(s,0xe0f770,{bank});P->tlo_loading=false;
        const u64 first=M64(bank+0xa8),end=M64(bank+0xb0);const u64 n=first&&end>=first?(end-first)/0x68:0;
        play_log("portable.sortie_lottery TloSetting loaded by the image's own cache loader 0xe0f770 from the PC-native text: cache flag %u, %llu lottery setting(s)%s type %d lineup %d; pass=%u",
              (u32)M8(bank+0xa0),(unsigned long long)n,n?",":"",n?(int)M32(first):-1,n?(int)M32(first+4):-1,P->host.pass());
        return 0;                                                           /* then the original refresh copies it */
    }
    if(rva==0xe4b280&&P->tlo_loading){
        const u64 ret=play_rva(M64(R64(RSP)));
        if(ret<0xe1ba50||ret>=0xe1ba50+0xbe)return 0;                       /* only the TloSetting bank's own loader */
        const u64 out=R64(RCX),sp=R64(RSP),text=(sp-0x400)&~0xfULL;const u64 n=sizeof portable_tlo_setting_text-1;
        for(u64 k=0;k<n;++k)M8(text+k)=(u8)portable_tlo_setting_text[k];
        R64(RSP)=sp-0x500;                                                  /* scratch below the live frames */
        play_call(s,0x16a5e0,{out,text,n});                            /* the image's JSON parser into the loader's value */
        R64(RSP)=sp;
        R64(RAX)=1;R64(RSP)+=8;return 1;
    }
    return 0;
}
static bool play_sortie_answer(cpu_t *s,u64 mgr){
    const u32 pass=P->host.pass();
    P->sortie_commit_armed=false;
    if(P->choices.no_sortie_draw){play_log("portable.sortie_draw.refused FGO_PORTABLE_SORTIE_DRAW=off: single_battle_start not answered; pass=%u",pass);return false;}
    const u64 adapter=play_call(s,0xde3a90,{});const u64 data=adapter?(u64)M64(adapter+0x50):0;
    const u64 req=M64(mgr+0xd8),req_end=M64(mgr+0xe0);const u64 entries=req&&req_end>=req?(req_end-req)/0x10:0;
    const u32 n=data?(u32)M32(data+0x100):0u,quest=M32(mgr+0xf0),lineup=entries?(u32)M32(req+0xc):0u;   /* quest: manager +0xa0 -> request +0xf0 */
    if(!data||M8(data+0xc)!=10||!n||n>FGO_LOCAL_SORTIE_MAX_CARDS||n!=entries){
        play_log("portable.sortie_draw.refused adapter not prepared for this request (state=%u count=%u request entries=%llu): no answer; pass=%u",data?(u32)M8(data+0xc):0u,n,(unsigned long long)entries,pass);return false;}
    if(!P->store.read||!P->store.write){play_log("portable.sortie_draw.refused no local Master storage bound; pass=%u",pass);return false;}
    fgo_master_card cards[FGO_LOCAL_SORTIE_MAX_CARDS];fgo_sortie_outcome outcome=FGO_SORTIE_REFUSED;
    const fgo_status st=fgo_sortie_begin(&P->store,*P->host.seed,quest,lineup,n,cards,&outcome);
    if(st!=FGO_OK){play_log("portable.sortie_draw.refused native draw status %u (no registered Master, damaged or foreign record, or no room): no answer; pass=%u",(u32)st,pass);return false;}
    static fgo_local_master m;memset(&m,0,sizeof m);
    const bool master_read=fgo_local_master_load(&P->store,&m)==FGO_OK;
    const u64 sp=R64(RSP);const u64 elem=(sp-0x400)&~0xfULL;R64(RSP)=sp-0x500;      /* scratch below the live frames */
    M64(mgr+0x1e8)=M64(mgr+0x1e0);                                                  /* lot_res_list := empty (the start reset it) */
    for(u32 i=0;i<n;++i){
        play_call(s,0xde1f30,{elem});                                          /* the image's default 0x30-byte element */
        unsigned diff=0;
        for(unsigned k=0;k<12;++k){M8(elem+k)=M8(data+0x114+0xa0*i+k);diff+=M8(elem+k)!=M8(req+0x10*i+k);}
        play_summon_put16(elem+0xc,cards[i].word0);play_summon_put16(elem+0xe,cards[i].word1);
        int is_new=0,is_new_unique=0;if(master_read)fgo_sortie_novelty(&m,&cards[i],&is_new,&is_new_unique);
        M32(elem+0x14)=(u32)is_new;M32(elem+0x18)=(u32)is_new_unique;
        play_call(s,0x8cc870,{mgr+0x1e0,elem});
        play_log("portable.sortie_draw.card %u/%u: tc_id %u dcrt_id %u is_new %d is_new_unq_id %d (stamp %s the request's)",i+1,n,(u32)cards[i].word0,(u32)cards[i].word1,is_new,is_new_unique,diff?"DIFFERS from":"equals");
    }
    R64(RSP)=sp;
    memcpy(P->sortie_cards,cards,sizeof cards[0]*n);P->sortie_card_count=n;P->sortie_commit_armed=true;
    play_log("portable.sortie_draw.answer single_battle_start quest %u lineup %u: %u card(s), PC-native offline draw (not the arcade lottery), %s; pass=%u",
          quest,lineup,n,outcome==FGO_SORTIE_RESUMED?"the stored pending draw (no reroll)":"a new draw stored pending before the answer",pass);
    return true;
}
static void play_sortie_accept(cpu_t *s){
    const u32 pass=P->host.pass();
    if(!P->sortie_commit_armed)return;
    P->sortie_commit_armed=false;
    const u64 adapter=play_call(s,0xde3a90,{});const u64 data=adapter?(u64)M64(adapter+0x50):0;
    const u64 result=play_call(s,0xae9120,{});
    const u32 state=data?(u32)M8(data+0xc):0u,status=result?(u32)M32(result):0u;
    if(state!=0x14||status!=2){play_log("portable.sortie_draw.not_accepted adapter state 0x%x result status %u: nothing granted, the draw stays pending (same card next sortie); pass=%u",state,status,pass);return;}
    for(u32 i=0;i<P->sortie_card_count;++i){
        const u64 rec=data+0x156+0xa0*i;
        const u32 w0=(u32)play_call(s,0xddcc50,{rec})&0xffff,w1=(u32)play_call(s,0xddccc0,{rec})&0xffff;
        if(w0!=P->sortie_cards[i].word0||w1!=P->sortie_cards[i].word1){
            play_log("portable.sortie_draw.not_accepted record %u holds %u/%u, offered %u/%u: nothing granted, the draw stays pending; pass=%u",i,w0,w1,(u32)P->sortie_cards[i].word0,(u32)P->sortie_cards[i].word1,pass);return;}
    }
    fgo_sortie_outcome outcome=FGO_SORTIE_REFUSED;
    const fgo_status st=fgo_sortie_commit(&P->store,*P->host.seed,P->sortie_cards,P->sortie_card_count,&outcome);
    static fgo_local_master m;memset(&m,0,sizeof m);const fgo_status rd=fgo_local_master_load(&P->store,&m);
    play_log("portable.sortie_draw.commit adapter done (0x14), result status 2: commit status %u outcome %s; Master now %u card(s) (reload %u); pass=%u",(u32)st,
          outcome==FGO_SORTIE_GRANTED?"GRANTED":outcome==FGO_SORTIE_ALREADY?"ALREADY (interrupted commit, no second copy)":"REFUSED (the draw stays pending)",rd==FGO_OK?(u32)m.card_count:0u,(u32)rd,pass);
}
/* PORTABLE local quest progress after a battle (native side src/runtime/local_quest.h).
   single_battle_result's pre-send hook 0xb13cc0 builds the battle result container (0xb88480; the request layout of writer
   0xf78e20: btl_rslt_cntnr_idx +0, cmn_btl_rslt +8, singularity_progress_list +0x1e8, quest_progress_list +0x200 with 0xd0-byte
   elements) and hands it to the player data manager's queue (object at 0x198c820, slot 8 = 0xb16e00, which numbers it).
   At that call, read only, the scalar members of every quest_progress_list element the CLIENT computed are copied; they are
   stored for the Master only after the image's own result handler (slot 9 0xb10990) accepted the local answer (result block
   0xae9f50 status 2). get_singularity_quest_progress then answers them back through the image's own list reader 0xe7aa50 (each
   element by 0xedbef0) from the stored records, so the quest select shows exactly what the original computed. Nothing is
   marked cleared or opened here; no reward is produced (the answer's reward lists stay empty). */
static void play_result_capture(cpu_t *s){
    const u64 ret=play_rva(M64(R64(RSP)));
    if(ret<0xb13cc0||ret>=0xb13cc0+0x178)return;                           /* only the battle result's own pre-send */
    const u64 c=R64(RDX),first=M64(c+0x200),end=M64(c+0x208);const u32 pass=P->host.pass();
    P->result_captured=false;P->result_count=0;
    if((!first&&end)||end<first||(end-first)%0xd0||(end-first)/0xd0>32){play_log("portable.battle_result.capture quest_progress_list not readable (%llx..%llx): nothing captured; pass=%u",(unsigned long long)first,(unsigned long long)end,pass);return;}
    const unsigned n=(unsigned)((end-first)/0xd0);
    for(unsigned i=0;i<n;++i){
        const u64 e=first+0xd0ull*i;fgo_quest_record &r=P->result_records[i];memset(&r,0,sizeof r);
        r.singularity_id=(int32_t)M32(e+0x60);r.quest_id=M32(e+0x64);r.is_opened=M8(e+0x68)?1:0;r.best_result=(int16_t)(M8(e+0x6a)|M8(e+0x6b)<<8);
        r.is_mission_all_clear=M8(e+0x6c)?1:0;r.now_mission_no=(int16_t)(M8(e+0x6e)|M8(e+0x6f)<<8);r.is_qp_appear=M8(e+0x98)?1:0;r.is_get_first_clear_reward=M8(e+0x99)?1:0;
        r.quest_clear_for_mission=(int32_t)M32(e+0xb8);r.clear_time=(int32_t)M32(e+0xbc);r.result_rank=(int32_t)M32(e+0xc0);r.best_clear_time=(int32_t)M32(e+0xc4);r.best_result_rank=(int32_t)M32(e+0xc8);
        play_log("portable.battle_result.capture client quest progress %u/%u: singularity %d quest %u is_opened %u best_result %d mission_all_clear %u now_mission %d qp %u first_clear_reward %u clear_for_mission %d clear_time %d result_rank %d best_clear_time %d best_rank %d",
              i+1,n,r.singularity_id,r.quest_id,(u32)r.is_opened,(int)r.best_result,(u32)r.is_mission_all_clear,(int)r.now_mission_no,(u32)r.is_qp_appear,(u32)r.is_get_first_clear_reward,
              r.quest_clear_for_mission,r.clear_time,r.result_rank,r.best_clear_time,r.best_result_rank);
    }
    const u64 sf=M64(c+0x1e8),se=M64(c+0x1f0);
    play_log("portable.battle_result.capture container %llx: %u quest progress element(s), singularity_progress_list %llu byte(s); pass=%u",(unsigned long long)c,n,(unsigned long long)(sf&&se>=sf?se-sf:0),pass);
    P->result_count=n;P->result_captured=true;
}
static void play_result_accept(cpu_t *s){
    const u32 pass=P->host.pass();
    const u64 result=play_call(s,0xae9f50,{});const u32 status=result?(u32)M32(result):0u;
    if(!P->result_captured){play_log("portable.battle_result.commit nothing captured from the client's request: no progress stored; pass=%u",pass);return;}
    P->result_captured=false;
    if(status!=2){play_log("portable.battle_result.commit result status %u (not accepted): no progress stored; pass=%u",status,pass);return;}
    if(P->store.read&&P->store.write){
        /* The Master EXP the client itself computed for this battle (player record +0x80). */
        const u32 exp=M32(GUEST_IMAGE_BASE+0x1c92b10+0x80);fgo_play_outcome outcome=FGO_PLAY_UNCHANGED;
        const fgo_status st=fgo_local_play_put_master_exp(&P->store,exp,&outcome);
        play_log("portable.play_data.commit master exp %u as the client computed it: store status %u, %s; pass=%u",exp,(u32)st,
              st?"not written":outcome==FGO_PLAY_STORED?"stored":outcome==FGO_PLAY_KEPT?"lower than the stored value, kept the stored one":"unchanged",pass);
    }
    if(!P->result_count){play_log("portable.battle_result.commit the client sent no quest progress: nothing to store; pass=%u",pass);return;}
    if(!P->store.read||!P->store.write){play_log("portable.battle_result.commit no local storage bound; pass=%u",pass);return;}
    const fgo_status st=fgo_local_quest_put(&P->store,P->result_records,P->result_count);
    static fgo_local_quest q;const fgo_status rd=fgo_local_quest_load(&P->store,&q);
    play_log("portable.battle_result.commit accepted (status 2): %u quest record(s) as the client computed them, store status %u; the store now holds %u quest(s) (reload %u); pass=%u",
          P->result_count,(u32)st,rd==FGO_OK?(u32)q.count:0u,(u32)rd,pass);
}
/* get_singularity_quest_progress: the stored records of the requested singularity into the answer's quest_progress_list
   (manager +0x168), through the image's JSON parser 0x16a5e0 and list reader 0xe7aa50, then the old list is destroyed with
   0x571070 and the new one moved in, as the answer reader 0xeb0e70 does. */
static unsigned play_quest_answer_records(cpu_t *s,u64 mgr){
    
    if(!P->store.read)return 0;
    static fgo_local_quest q;static fgo_quest_record rows[FGO_LOCAL_QUEST_MAX];static char text[FGO_LOCAL_QUEST_MAX*700];
    const fgo_status ld=fgo_local_quest_load(&P->store,&q);
    if(ld!=FGO_OK){play_log("portable.quest_progress.store unreadable (status %u): answered without results",(u32)ld);return 0;}
    const int32_t singularity=(int32_t)M32(mgr+0x9c);
    const u32 n=fgo_local_quest_of(&q,singularity,rows,FGO_LOCAL_QUEST_MAX);if(!n)return 0;
    const u32 len=fgo_local_quest_json(rows,n,text,sizeof text);if(!len||len>0x60000){play_log("portable.quest_progress.store text of %u byte(s) does not fit the scratch area: answered without results",len);return 0;}
    const u64 sp=R64(RSP);const u64 base=(sp-0x400-len-0x40)&~0xfULL;const u64 json=base,vec=base+0x10,txt=base+0x30;
    for(unsigned k=0;k<0x30;++k)M8(base+k)=0;
    for(u32 k=0;k<len;++k)M8(txt+k)=(u8)text[k];
    R64(RSP)=base-0x100;                                                    /* scratch below the live frames */
    play_call(s,0x16a5e0,{json,txt,len});
    play_call(s,0xe7aa50,{vec,json});
    play_call(s,0x571070,{mgr+0x168});                                 /* the old (reset) list */
    for(unsigned k=0;k<0x18;k+=8){M64(mgr+0x168+k)=M64(vec+k);M64(vec+k)=0;}
    play_call(s,0x1216a0,{json});
    R64(RSP)=sp;
    const u32 got=(u32)((M64(mgr+0x170)-M64(mgr+0x168))/0xd0);
    play_log("portable.quest_progress.store singularity %d: %u stored quest result(s) answered through the image's reader 0xe7aa50 (%u element(s) in the answer)",singularity,n,got);
    return got;
}
/* The same seam serves the title requests of a Grand Order sortie that have a recovered, reached contract; each is identified by
   its manager's vtable. single_battle_result (answered below), for the record:
     get_singularity_quest_progress  module 0x26  vtable 0x1405b50  start 0xaff510  poll 0xaf5820  sent +0x88   answer +0x160
     single_battle_start             module 0x1c  vtable 0x1405790  start 0xb00180  poll 0xaf6380  sent +0xc4   answer +0x1d8
     single_battle_result            module 0x1e  vtable 0x1405910  start 0xb031c0  poll 0xaf85b0  sent +0x16c  answer +0x250
   single_battle_start's answer (writer 0xf7a460) is {cmd_result, lot_res_list, drop_printing_ticket_list,
   play_data_tlf_info_list, tlf_bb_slot_result_list, mash_ascension, draco_acquisition, sync block}: lot_res_list is the
   answer of a card lottery, handed to the summon adapter (slot 10 0xb065c0 -> 0xde44d0), which takes it only when a summon
   is prepared.
   Answered here:
     get_singularity_quest_progress  vtable 0x1405b50  start 0xaff510  poll 0xaf5820  sent +0x88   answer +0x160
     get_summon_point                vtable 0x14075f0  start 0xaff840  poll 0xaf5a80  sent +0x88   answer +0xa0
   asked when a sortie starts; answer (writer 0xf536e0) {cmd_result, ctrl_id_unmatch, summon_point_list}, copied into the
   player record by 0xb80030. Nothing local ever grants summon points, so the list is empty.
     single_battle_start             vtable 0x1405790  start 0xb00180  poll 0xaf6380  sent +0xc4   answer +0x1d8
   answered with the native sortie draw above (portable_sortie_answer / portable_sortie_accept). */
static const PlayTitle PLAY_TITLES[4]={
    {0x1405b50,0xaff510,0xaf5820,0x88,0x160,"get_singularity_quest_progress",false,false,0},
    {0x14075f0,0xaff840,0xaf5a80,0x88,0xa0,"get_summon_point",false,false,0},
    {0x1405790,0xb00180,0xaf6380,0xc4,0x1d8,"single_battle_start",false,false,0},
    {0x1405910,0xb031c0,0xaf85b0,0x16c,0x250,"single_battle_result",false,false,0},
};
static int play_local_quest_progress(cpu_t *s,unsigned rva){
    if(P->choices.no_quests)return 0;
    const u64 B=GUEST_IMAGE_BASE,mgr=R64(RCX);
    if(!mgr||!(P->summon_committed||P->master_loaded))return 0;
    for(auto &q:P->titles){
        if(rva!=q.start&&rva!=q.poll)continue;
        if(mgr<B||mgr>=B+GUEST_IMAGE_SIZE||M64(mgr)!=B+q.vtable)return 0;       /* the manager singletons are image globals */
        if(rva==q.start){
            if(q.inner)return 0;                                                 /* the original body, called just below */
            q.inner=true;play_call(s,q.start,{mgr});q.inner=false;
            const u32 sent=M8(mgr+q.sent);
            M8(mgr+q.sent)=1;q.pending=true;
            if(q.start==0xaff510)play_log("portable.quest_progress.start singularity %d (request +0x9c), original start ran (its send reported %u); answer armed locally; pass=%u",(int)M32(mgr+0x9c),sent,P->host.pass());
            else play_log("portable.local_title.start %s: original start ran (its send reported %u); answer armed locally; pass=%u",q.name,sent,P->host.pass());
            if(q.start==0xb00180)play_log("portable.battle_start.request word +0xd4=%u, quest %u (manager +0xa0 -> request +0xf0), request words +0x110=%u +0x114=%u +0x118=%u +0x11c=%u +0x120=%u",
                                       (u32)M32(mgr+0xd4),(u32)M32(mgr+0xf0),(u32)M32(mgr+0x110),(u32)M32(mgr+0x114),(u32)M32(mgr+0x118),(u32)M32(mgr+0x11c),(u32)M32(mgr+0x120));
            R64(RAX)=1;R64(RSP)+=8;return 1;
        }
        if(!q.pending)return 0;
        if(q.start==0xb00180&&!play_sortie_answer(s,mgr)){q.pending=false;return 0;}  /* no draw: the original poll runs (no answer) */
        q.pending=false;++q.answers;
        const u64 vt=M64(mgr);
        if(q.start==0xaff510)play_quest_answer_records(s,mgr);             /* stored results of this Master, if any */
        M32(mgr+q.answer)=1;                                                    /* cmd_result 1 */
        const u64 pr=B+0x1c92b10;const u32 exp0=M32(pr+0x80),qp0=M32(pr+0x3cc);
        play_call(s,M64(vt+0x48)-B,{mgr});                                 /* slot 9: result block + player record */
        if((M32(pr+0x80)!=exp0||M32(pr+0x3cc)!=qp0)&&q.answers<64)
            play_log("portable.player_record %s answer handler: master exp %u -> %u, qp %u -> %u (read only)",q.name,exp0,M32(pr+0x80),qp0,M32(pr+0x3cc));
        M32(B+0x1c92b10+8)=0;                                                   /* the poll's own "answered" step */
        play_call(s,M64(vt+0x50)-B,{mgr});                                 /* slot 10 */
        if(q.start==0xb00180)play_sortie_accept(s);
        if(q.start==0xb031c0)play_result_accept(s);
        if(q.start==0xaff510){
            play_log("portable.quest_progress.answer local: cmd_result 1, %llu quest result(s), no co-op record; result block status=%u code=%u; pass=%u",
                  (unsigned long long)((M64(mgr+0x170)-M64(mgr+0x168))/0xd0),(u32)M32(B+0x1c8cb68),(u32)M32(B+0x1c8cb6c),P->host.pass());
            P->quest_dump_pass=P->host.pass()+3;
        }else play_log("portable.local_title.answer %s: cmd_result 1 over the answer the original start reset (no list entry); pass=%u",q.name,P->host.pass());
        R64(RAX)=1;R64(RSP)+=8;return 1;
    }
    return 0;
}
/* Read-only: the player's quest records (player record +0x7c0, 0x58 bytes each, at most 0x400, quest id at +0x1c; 0xb85ec0)
   a few passes after the answer, when the quest property manager has linked and evaluated them. Per record: singularity
   +0x18, quest +0x1c, is_opened +0x20, best_result +0x24, mission all clear +0x28, the manager's own flags +0x52 (conditions
   met), +0x53 (newly), +0x54, +0x55 (in the answer). */
static void play_quest_records_dump(){
    const u64 B=GUEST_IMAGE_BASE,player=B+0x1c92b10;unsigned n=0,open=0,cleared=0,logged=0;
    for(unsigned i=0;i<0x400;++i){
        const u64 r=player+0x7c0+(u64)i*0x58;const u32 id=M32(r+0x1c);if(!id)break;
        ++n;open+=M8(r+0x52)!=0;cleared+=(int)M32(r+0x24)!=-1;
        if((M8(r+0x52)||(int)M32(r+0x18)==0)&&logged<12){++logged;
            play_log("portable.quest_progress.record quest %u singularity %d: is_opened=%u best_result=%d mission_all_clear=%u now_mission=%u | conditions met=%u new=%u linked=%u in answer=%u",
                  id,(int)M32(r+0x18),(u32)M8(r+0x20),(int)M32(r+0x24),(u32)M8(r+0x28),(u32)(M8(r+0x2a)|M8(r+0x2b)<<8),(u32)M8(r+0x52),(u32)M8(r+0x53),(u32)(M64(r+0x48)!=0),(u32)M8(r+0x55));}}
    play_log("portable.quest_progress.records %u quest record(s) in the player record: %u with their conditions met, %u with a result (best_result != -1); pass=%u",n,open,cleared,P->host.pass());
}
/* 11.51 prints no first card: it is issued with the registration, or here for a Master of an earlier version. */
static void play_issue_first(){
    static fgo_local_master m;static fgo_local_issue l;fgo_issue_outcome what;
    if(!P->store.read||!P->store.write||fgo_local_master_load(&P->store,&m)!=FGO_OK||m.registration!=FGO_MASTER_REGISTERED||!m.card_count)return;
    if(fgo_local_issue_load(&P->store,&l)!=FGO_OK||fgo_local_issue_count(&l,&m.cards[0]))return;
    const fgo_status st=fgo_local_issue_confirm(&P->store,&m.cards[0],&what);
    play_log("portable.issue.first card=%u/%u is on the tray from now on: status %u",(u32)m.cards[0].word0,(u32)m.cards[0].word1,(u32)st);
}
/* Registration commit, called from the CARD_ENTRY_MAIN update hook. State 0xb -> 0xc only happens on result status 2, so state >= 0xc
   with an accepted adapter result is the verified success point. */
static void play_summon_commit(u32 card_entry_state){
    
    if(!P->summon_accepted||P->summon_committed||card_entry_state<0xc||card_entry_state>0x12)return;
    P->summon_committed=true;
    if(!P->store.read||!P->store.write){play_log("portable.summon.commit: no local storage bound; nothing saved");return;}
    int kept=0;const fgo_status sv=fgo_local_master_register(&P->store,P->summon_cards,P->summon_card_count,&kept);
    play_issue_first();
    static fgo_local_master back;memset(&back,0,sizeof back);
    const fgo_status rd=fgo_local_master_load(&P->store,&back);
    play_log("portable.summon.commit card_entry_state=0x%x register status=%u kept=%d; reload status=%u registration=%u cards=%u first=%u/%u name=%s",card_entry_state,(u32)sv,kept,(u32)rd,
          (u32)back.registration,(u32)back.card_count,back.card_count?(u32)back.cards[0].word0:0u,back.card_count?(u32)back.cards[0].word1:0u,rd==FGO_OK?back.name:"(none)");
}
/* PORTABLE shutdown order. The image's shutdown 0x27a360 destroys its graphics objects
   (0xbf81e0, whose last step 0xbf7eb0 destroys the object at global 0x1cb0220 and clears the global) and only then empties the
   named resource registry (0x2869b0 -> 0x286940): for every entry 0xc15c90 drops the registry's reference and, when it was the
   last one, unlinks the texture from the list at [0x1cb0220] + 0x48 (0xc165d0) and destroys it. The global is already 0 there,
   so the unlink writes to address 0x48 .. 0x58: with any registered texture left the original faults in its own exit sequence
   (measured: 356 entries at the title, the permanently loaded sprite sets, none released by an earlier step; replays
   portable-s5-quit1..3, portable-s6-quit1). The code is the image's, unchanged by translation: 0xc15c90 has no test of the global.
   The repair is an order, not a suppression: when the shutdown reaches 0xbf7eb0 with the registry still populated, the image's
   own 0x2869b0 runs first, while the object its textures are unlinked from still exists; every texture is released by the
   original code. The original's later call then finds the registry pointer 0 (0x2869b0 cleared it) and has nothing to do: it is
   answered as the empty call it is, because the unmodified body would read through that null pointer. Nothing is skipped that
   still has work, no destructor is suppressed and no status is written. FGO_PORTABLE_SHUTDOWN_ORDER=original keeps the image's
   order (and its fault) for comparison. */
/* PORTABLE shutdown order, battle items. The image keeps one TaskGameItem as a static object
   (RVA 0x1c7c6f0, constructed by 0xa2dea0, destroyed after exit(0) by the exit function 0x12b5730 -> 0xa2dfe0). Its 99 item
   slots hold reference-counted model handles (object + 0x208 + i * 0x58) while a battle shows items; the task's own release
   (vtable slot 3, 0xa2e870) drops them all when its scene ends. When the game is closed during a battle no scene ends: the
   image's shutdown 0x27a360 then destroys the graphics objects (0xbf7eb0; its last step destroys the resource list owner at
   global 0x1cafec0 and clears it), and the static destructor later releases the handles through 0xb5eea0 -> 0xb4a2b0 ->
   0xc15840, which unlinks each last-referenced GPU resource from [0x1cafec0] + 0x48: a read of address 0x58 (measured:
   portable-play-20261029-175416, shadow frames a2dfe0 -> b40610 -> b5eea0 -> b4a2b0 -> c15840 -> c16410). The code is the
   image's own. The repair is an order: at the entry of the shutdown sequence, while every graphics object still exists, the
   task's own release runs when the static object still holds a handle; the destructor later finds the handles cleared and
   has nothing to release. Nothing is skipped; FGO_PORTABLE_SHUTDOWN_ORDER=original keeps the image's order and its fault. */
static void play_shutdown_release_items(cpu_t *s){
    if(P->choices.original_shutdown)return;
    const u64 B=GUEST_IMAGE_BASE,item=B+0x1c7c6f0;
    if(M64(item)!=B+0x13ea598){play_log("portable.shutdown items: the static TaskGameItem is not in place (vtable %llx): not touched",(unsigned long long)play_rva(M64(item)));return;}
    unsigned held=0;
    for(unsigned i=0;i<99;++i)held+=M64(item+0x208+i*0x58)!=0;
    if(!held){play_log("portable.shutdown items: the static TaskGameItem holds no model handle");return;}
    play_call(s,M64(B+0x13ea598+0x18)-B,{item});
    unsigned left=0;
    for(unsigned i=0;i<99;++i)left+=M64(item+0x208+i*0x58)!=0;
    P->counts.shutdown_items=held-left;
    play_log("portable.shutdown items: the static TaskGameItem held %u model handles (closed during a battle); its own release 0xa2e870 ran before the graphics shutdown, %u left; pass=%u",
          held,left,P->host.pass());
}
static int play_shutdown_order(cpu_t *s,unsigned rva){
    const u64 B=GUEST_IMAGE_BASE;
    if(P->choices.original_shutdown||!P->shutdown_sequence)return 0;
    if(rva==0xbf7eb0){
        const u64 registry=M64(B+0x1c15b80);
        if(P->registry_done||!registry||!M64(B+0x1cb0220)||play_rva(M64(R64(RSP)))-0xbf81e0u>=0x2d6u)return 0;   /* only from the graphics shutdown, once */
        const u64 entries=M64(registry+8);
        P->registry_done=true;
        play_call(s,0x2869b0,{});
        play_log("portable.shutdown order: registry emptied by the image's own 0x2869b0 before the graphics object is destroyed: %llu entries released, registry pointer now %llx, graphics object %llx; pass=%u",
              (unsigned long long)entries,(unsigned long long)M64(B+0x1c15b80),(unsigned long long)M64(B+0x1cb0220),P->host.pass());
        return 0;                                            /* then the original 0xbf7eb0 body */
    }
    if(rva==0x2869b0&&P->registry_done&&!M64(B+0x1c15b80)&&play_rva(M64(R64(RSP)))-0x27a360u<0x102u){
        play_log("portable.shutdown order: the original's own call of 0x2869b0 finds the registry already emptied (pointer 0): nothing left to release");
        R64(RSP)+=8;return 1;
    }
    /* Static sprite handles. The image keeps sprite-set handles in static objects whose
       destructors run after exit(0) (exit functions such as 0x12b6770: 0x1797a0 -> 0xd3ecb0). 0xd3ecb0(handle) releases the set
       the handle names in the sprite manager's set table ([0x1f0b5f8] + index * 0x28) and then clears the handle to -1. But the
       image's own shutdown has already run the sprite manager's shutdown 0xd3d580 (from 0x9d0890): 0xd3d2f0 destroyed every set
       of that table itself and freed the table (pointer 0, count 0). The release then reads address index * 0x28 + 0x24: the
       original faults in its own exit sequence (measured: exit function 0x12b6770 at the title, 0x12ba6e0 from the menu).
       Here, once the image's own sprite manager shutdown has run in the shutdown sequence and its table is gone, a handle that
       still names a set has nothing left to release (the manager destroyed the set with the table): the function's remaining
       effect, clearing the handle, is applied and the call returns. With the table present the original body runs. No
       destructor is skipped and no set is left alive; FGO_PORTABLE_SHUTDOWN_ORDER=original keeps the image's fault. */
    if(rva==0xd3d580){P->shutdown_sprites_down=true;return 0;}
    if(rva==0xd3ecb0&&P->shutdown_sprites_down){
        const u64 handle=R64(RCX);
        if(!handle||(u32)M32(handle)==0xffffffffu||M64(B+0x1f0b5f8)||M64(B+0x1f0b5e8))return 0;
        if(P->sprites_noted++<12)play_log("portable.shutdown order: static sprite handle %llx still names set %u after the image's sprite manager shutdown destroyed its table: nothing left to release, handle cleared (caller %x)",
                              (unsigned long long)play_rva(handle),(u32)M32(handle),(u32)play_rva(M64(R64(RSP))));
        ++P->counts.shutdown_sprites;
        M32(handle)=0xffffffffu;R64(RSP)+=8;return 1;
    }
    /* A counted object of the manager at 0x1f0b7b0, released (0xd47c90) after the manager ended: the original unlinks it from the
       manager's list and gives its block back to the manager's heap, both gone, and faults at address 0x48 (measured: closed on
       the result screen of a sortie, exit function 588: 0x46ea40 -> 0x4adc40). What is left to do is to clear the reference. */
    if(rva==0xd47c90){
        const u64 reference=R64(RCX);
        if(!reference||!M64(reference)||M64(B+0x1f0b7b0))return 0;
        if(!P->counted_noted){P->counted_noted=true;play_log("portable.shutdown order: a counted object is released after its manager ended: nothing left to release, reference cleared");}
        M64(reference)=0;R64(RSP)+=8;return 1;
    }
    /* A block given back to a pool that has ended. The image takes a block of pool n (0x1c81a40 + n * 0x38) with 0xaa1d10, which
       first asks whether the pool has its memory (0x2c5c70: +0x28), and gives it back with 0xaa1fb0, which does not ask: closed
       while the game still loads, a static object that ends after the pools (exit function 0x12b6580 -> 0x263040 -> 0x267ed0)
       reads address 0 (measured in 11.00 and 11.51). The pool's memory went with the pool: nothing is left to give back. */
    if(rva==0xaa1fb0){
        const u32 pool=(u32)R64(RCX);
        if(pool>=5||!R64(RDX)||M64(B+0x1c81a40+pool*0x38+0x28))return 0;
        if(!P->pools_noted){P->pools_noted=true;play_log("portable.shutdown order: a block of memory pool %u is given back after the pool ended: nothing left to release",pool);}
        R64(RSP)+=8;return 1;
    }
    return 0;
}
/* PORTABLE digital card issue (native side: src/runtime/local_issue.h).
   The original presents a summoned card and prints it: the accepted card waits in the summon queue (trc_summon data block, count
   +0xd84, 0xa0-byte records from +0xd88), MultiPrinterManager (update 0xde0a10, state at object +0x90) builds a print job for the
   first record (state 2), waits for the presenting screen's go (state 4 -> 5) and triggers the print with 0xddf430 (state 5). With
   no printer task (hw::TaskPrinter is not started in PORTABLE: 0xddf600 is false) the image's own job ends at once with status 0
   and without printing (0xddee20 default case), but the record leaves the queue only through the job's success call (unit interface
   slot 8, 0xde4b40, reached from 0xde06a0 after a real print), so the manager would print the same record for ever and every screen
   that waits for the printer (first-summon presentation 0x8871f0 state 5, card notice 0x6d2680) would never close.
   Here, at the print trigger and only when the original job ended that way, the card is issued digitally: the native ledger
   confirms that the registered local Master owns exactly this card (it never grants one), then the image's own success call runs:
   it marks the record issued, stamps the time and takes it off the queue (into the game's issue history when the game keeps one:
   0xde4430 skips the history when the summon object's byte +0x18 is set, as it was in the replay). Nothing is printed, no
   printer answer is produced, no manager state is written; the original trigger body runs afterwards unchanged. A card the Master
   does not own is refused and stays queued. */
static int play_digital_issue(cpu_t *s){
    
    const u64 B=GUEST_IMAGE_BASE,ret=play_rva(M64(R64(RSP)));
    if(ret<0xde0a10||ret>=0xde0a10+0x511)return 0;                              /* only MultiPrinterManager's own trigger */
    const u32 pass=P->host.pass();
    auto refuse=[&](const char *why,u32 a,u32 b){if(P->refusals++<8)play_log("portable.issue.refused %s (%u, %u): the card stays queued; pass=%u",why,a,b,pass);return 0;};
    if(play_call(s,0xddf600,{})&0xff)return refuse("a printer task is running: the original print path is not served",0,0);
    const u64 job=M64(B+0x1f12a68);
    if(!job)return refuse("no print job",0,0);
    if(M32(job+0x80)!=10||M32(B+0x1f12ab4)!=0||M8(job+0x188))return refuse("the print job did not end as the printerless job does",(u32)M32(job+0x80),(u32)M32(B+0x1f12ab4));
    const u64 summon=play_call(s,0xde3a90,{});const u64 data=summon?(u64)M64(summon+0x50):0;
    if(!data||M64(summon)!=B+0x14ec1d0)return refuse("no summon queue object",0,0);
    const u32 queued=M32(data+0xd84);
    if(!queued||queued>0x14)return refuse("the summon queue is empty or malformed",queued,0);
    const u64 head=data+0xd88;
    for(unsigned i=0;i<12;++i)if(M8(job+0x99+i)!=M8(head+0x10+i))return refuse("the print job is not for the first queued card",i,queued);
    fgo_master_card card={(uint16_t)(play_call(s,0xddcc50,{head+0x52})&0xffff),(uint16_t)(play_call(s,0xddccc0,{head+0x52})&0xffff)};
    if(!P->store.read||!P->store.write)return refuse("no local storage bound",card.word0,card.word1);
    fgo_issue_outcome outcome=FGO_ISSUE_REFUSED;
    const fgo_status st=fgo_local_issue_confirm(&P->store,&card,&outcome);
    if(st==FGO_INVALID||st==FGO_UNAVAILABLE)
        return refuse(outcome==FGO_ISSUE_NOT_OWNED?"the local Master does not own this card":outcome==FGO_ISSUE_NO_MASTER?"no registered local Master":"damaged local data or a card that cannot be stored",card.word0,card.word1);
    if(st!=FGO_OK)play_log("portable.issue.ledger_write_failed status=%u card=%u/%u: ownership is already saved with the Master; the issue stays pending in the ledger and is confirmed again next time",(u32)st,(u32)card.word0,(u32)card.word1);
    const u32 history=M32(data+0x1a08);
    const u64 unit=play_call(s,M64(M64(summon)+0x88)-B,{summon});
    const u64 sp=R64(RSP);const u64 when=(sp-0x400)&~0xfULL;R64(RSP)=sp-0x500;      /* scratch below the live frames */
    for(unsigned i=0;i<0x40;i+=8)M64(when+i)=0;
    play_call(s,0x283500,{when});                                             /* the image's current time, as 0xde06a0 passes it */
    play_call(s,M64(M64(unit)+0x40)-B,{unit,when});                           /* unit slot 8 = 0xde4b40: issued flag, time, queue -> history */
    R64(RSP)=sp;
    if(P->issues_noted++<32)play_log("portable.issue.done card=%u/%u ledger=%s queue %u->%u history %u->%u (original completion 0xde4b40; nothing printed); pass=%u",
        (u32)card.word0,(u32)card.word1,st!=FGO_OK?"WRITE FAILED":outcome==FGO_ISSUE_RECORDED?"recorded":"already recorded",queued,(u32)M32(data+0xd84),history,(u32)M32(data+0x1a08),pass);
    return 0;
}
/* PORTABLE digital deck (native side: src/runtime/digital_deck.h).
   The original's party formation starts from the cards on the cabinet's card tray. Its deck manager
   (trc_deck_manager_detail::DeckManager, task TRC_DECK_MANAGER, update 0xdda690, started by the menu's card read button through
   0xddafc0) asks the reader task object 0x1c55250 (hw::TaskRfidDeckReader) four things: is the task alive (0x284840), is it in a fault
   state (0x7e76a0), is it ready (0x7e76e0), and which cards it read (0x7e7100: a list of 0x26-byte entries = 12-byte card serial,
   type word, 4-byte mark, 4 zero bytes, 16-byte trading-card record). The manager itself then validates every entry (0xc29b50:
   serial not zero, type 2, mark, record checksum, kind and reserved bits), keeps at most 30, drops cards the trading-card master
   does not know (0x67af00) and, on the screen's go, resolves them into the player's Servants and Craft Essences (0xdd9cc0).
   PORTABLE starts no reader task (it belongs to the cabinet start-up and drives a serial board), so the manager ends at once
   with "no reader" (-1) and the screen says that no card was read.
   Here, and only for calls made by the deck manager's own update on the main guest thread, those four questions are answered
   from the selected local Master: the task counts as alive, without fault and ready, and the cards "read" are the Master's digitally issued
   cards (never more than it owns, never another Master's; an empty or damaged collection is an empty tray). Each entry is built
   by the image's own functions: default entry 0xc299f0, type and mark 0xc29bd0, the record's two fields 0xddc9d0 / 0xddca70 with
   the Master's stored words, record checksum 0xddc3d0; the list by the image's own node allocators (0x56f110, 0x56b370), linked
   as the reader's own code links them (0x7e8ad0). An entry the image's own validity test 0xc29b50 would refuse is not
   presented. No radio protocol, stored card block or cipher text is produced; the serial is a PC-native value. Everything
   after the list is the original, unchanged: validation, the 30-card limit, master lookup, resolution, the party screen.
   FGO_PORTABLE_DIGITAL_DECK=off keeps the original's no-reader answer. */
static int play_digital_deck(cpu_t *s,unsigned rva){
    auto &st=P->counts;const u64 B=GUEST_IMAGE_BASE;
    if(!P->store.read||P->choices.no_deck)return 0;
    if(R64(RCX)!=B+0x1c55250)return 0;                                           /* the reader task object, nothing else */
    const u64 ret=play_rva(M64(R64(RSP)));
    if(ret<0xdda690||ret>=0xdda690+0x36d)return 0;                               /* only DeckManager's own update */
    if(!st.deck_bound){st.deck_bound=1;play_log("portable.deck bound: the deck manager's reader questions are answered from the local Master's issued cards; pass=%u",P->host.pass());}
    if(rva==0x284840||rva==0x7e76e0){R64(RAX)=1;R64(RSP)+=8;return 1;}
    if(rva==0x7e76a0){R64(RAX)=0;R64(RSP)+=8;return 1;}                           /* no reader fault: the unstarted task's own state 0 reads as one */
    if(rva!=0x7e7100)return 0;
    const u64 out=R64(RDX),pass=P->host.pass();
    static fgo_digital_deck deck;
    const fgo_status ls=fgo_digital_deck_load(&P->store,*P->host.seed,&deck);
    ++st.deck_reads;st.deck_cards=0;st.deck_issued=deck.issued;st.deck_owned=deck.owned;
    if(ls!=FGO_OK)play_log("portable.deck.read no cards presented: %s (status %u); pass=%u",ls==FGO_UNAVAILABLE?"no registered local Master":"damaged local Master or issue ledger",(u32)ls,(u32)pass);
    M64(out)=0;M64(out+8)=0;
    const u64 head=play_call(s,0x56f110,{out,0,0});                         /* the empty list, as 0x7e7100 builds it */
    M64(out)=head;
    const u64 sp=R64(RSP);const u64 entry=(sp-0x400)&~0xfULL;R64(RSP)=sp-0x500;   /* scratch below the live frames */
    for(u32 i=0;i<deck.count;++i){const fgo_digital_card &c=deck.cards[i];
        for(unsigned k=0;k<0x28;++k)M8(entry+k)=0;
        play_call(s,0xc299f0,{entry});                                      /* default entry: zero serial, type 0, default record of the current kind */
        play_call(s,0xc29bd0,{entry});                                      /* type 2 and the mark */
        for(unsigned k=0;k<FGO_DIGITAL_CARD_SERIAL_BYTES;++k)M8(entry+k)=c.serial[k];
        play_call(s,0xddc9d0,{entry+0x16,c.card.word0});
        play_call(s,0xddca70,{entry+0x16,c.card.word1});
        play_call(s,0xddc3d0,{entry+0x16});                                 /* record checksum, as the game writes it (0x5779c0) */
        const u32 w0=(u32)play_call(s,0xddcc50,{entry+0x16})&0xffff,w1=(u32)play_call(s,0xddccc0,{entry+0x16})&0xffff;
        if(!(play_call(s,0xc29b50,{entry})&0xff)||w0!=c.card.word0||w1!=c.card.word1){++st.deck_refused;
            play_log("portable.deck.refused card %u/%u (issue %u): the image's own validity test or read-back (%u/%u) does not accept the built entry; not presented",(u32)c.card.word0,(u32)c.card.word1,(u32)c.issue_index,w0,w1);
            continue;}
        const u64 node=play_call(s,0x56b370,{out,head,M64(head+8),entry});  /* node with a copy of the entry, before the head */
        M64(out+8)=M64(out+8)+1;M64(head+8)=node;M64(M64(node+8))=node;
        ++st.deck_cards;
        if(i<8)play_log("portable.deck.card presented: words %u/%u, issue %u, record kind %u",(u32)c.card.word0,(u32)c.card.word1,(u32)c.issue_index,(u32)(M8(entry+0x18)&0xf));
    }
    R64(RSP)=sp;
    play_log("portable.deck.read #%u: %u card(s) presented to the original deck manager (issued %u, owned %u%s); pass=%u",st.deck_reads,st.deck_cards,deck.issued,deck.owned,
          deck.issued>deck.count?"; one read takes 30":"",(u32)pass);
    R64(RAX)=out;R64(RSP)+=8;return 1;
}
extern "C" fgo_play *fgo_play_create(const fgo_play_host *host,const fgo_play_choices *choices){
    P=new fgo_play{};P->host=*host;P->choices=*choices;memcpy(P->titles,PLAY_TITLES,sizeof PLAY_TITLES);return P;
}
extern "C" void fgo_play_destroy(fgo_play *play){delete play;}
extern "C" void fgo_play_counts_get(const fgo_play *play,fgo_play_counts *out){*out=play->counts;}
extern "C" uint32_t fgo_play_reader(fgo_play *play,void *cpu,uint32_t rva){
    P=play;if(!P->host.reader)return 0;
    return rva==0x8895e0?play_card_source((cpu_t*)cpu):play_reader((cpu_t*)cpu,rva);
}
extern "C" uint32_t fgo_play_call(fgo_play *play,void *cpu,uint32_t rva){
    P=play;P->store=*P->host.storage;cpu_t *s=(cpu_t*)cpu;
    switch(rva){
    case 0x88be70:if(P->host.reader)play_free_play_card_entry(s);return 0;
    case 0x8896e0:return P->host.reader?play_card_login_step(s):0;
    case 0xaf8240:return P->host.reader?play_local_entry(s):0;
    case 0xddf430:play_digital_issue(s);return 0;                             /* then the original trigger body */
    case 0x284840:case 0x7e76e0:case 0x7e76a0:case 0x7e7100:return play_digital_deck(s,rva);
    case 0xbf7eb0:case 0x2869b0:case 0xd3d580:case 0xd3ecb0:case 0xaa1fb0:case 0xd47c90:return play_shutdown_order(s,rva);
    }
    if(!P->choices.title_server)return 0;
    switch(rva){
    case 0x24ef20:case 0xafff20:case 0xaf6160:case 0xb036f0:case 0xaf8920:return play_local_summon(s,rva);
    case 0xaff510:case 0xaf5820:case 0xaff840:case 0xaf5a80:case 0xb00180:case 0xaf6380:case 0xb031c0:case 0xaf85b0:return play_local_quest_progress(s,rva);
    case 0x9cdff0:case 0xe4b280:return play_sortie_lottery(s,rva);
    case 0xb16e00:if(!P->choices.no_quests)play_result_capture(s);return 0;    /* read only, then the original */
    }
    return 0;
}
extern "C" void fgo_play_pass(fgo_play *play){
    P=play;if(P->quest_dump_pass&&P->host.pass()>=P->quest_dump_pass){P->quest_dump_pass=0;play_quest_records_dump();}
}
extern "C" void fgo_play_registration(fgo_play *play,uint32_t state){P=play;P->store=*P->host.storage;play_summon_commit(state);}
extern "C" void fgo_play_shutdown(fgo_play *play,void *cpu){P=play;P->shutdown_sequence=true;play_shutdown_release_items((cpu_t*)cpu);}
extern "C" void fgo_play_reset(fgo_play *play){
    P=play;P->summon_pending=P->summon_accepted=P->summon_committed=P->start_pending=false;P->summon_card_count=0;
    P->result_captured=false;P->result_count=0;P->master_loaded=false;
}
