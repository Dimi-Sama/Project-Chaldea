/* The C++ version of guest_gestures.h; without the Rust library (src/runtime-rs/src/guest/gestures.rs), and in
   tests/gestures_compare. Included where cpu_t and the memory macros are known (whole_boot.cpp). */
#include "guest_gestures.h"
#include "../../../core/graphics.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
struct fgo_gestures {
fgo_gestures_host host;fgo_gestures_facts facts={};
u64 returning_task=0,returning_selector=0,gp_window=0;u32 selector_done=0,selector_last=~0u;
u32 returning_ready_frame=0,returning_gesture=0,returning_state=~0u,returning_result=~0u,returning_hit_flags=0;uint16_t returning_x=0,returning_y=0;bool returning_verified=false;
u64 returning_wait_sample[10]={};unsigned returning_wait_samples=0;
/* Test-only touch hit-test trace (portable.touch_probe): armed by the fixture around its confirm taps; read only. */
u32 trace_until=0;unsigned trace_lines=0;u64 trace_seen[96]={};unsigned trace_seen_n=0;
u32 click_frame=0;bool click_released=false;
explicit fgo_gestures(const fgo_gestures_host &h):host(h){}
bool test(u32 which)const{return (host.tests&which)!=0;}
static unsigned long long rva_or(u64 a){return a-GUEST_IMAGE_BASE<GUEST_IMAGE_SIZE?a-GUEST_IMAGE_BASE:a;}
void log(const char *format,...){char text[1600];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
void touch(const fgo_pointer_event &e){host.touch(e.kind,e.x,e.y);}
void click(const fgo_gestures_now &now){
    if(!facts.clicked&&now.title_ready){
        struct{u32 main,sub,sub_phase;}mode={};
        if(host.mode(&mode.main)&&mode.main==1&&mode.sub==5&&mode.sub_phase==1){
            /* A labelled synthetic mouse click through the SAME InputService
               path as native events; no guest mode/ready/profile writes. */
            fgo_pointer_event down={FGO_POINTER_DOWN,32768,32768};touch(down);
            click_frame=host.passes();facts.clicked=1;
            log("portable.input.owned_fixture queued DOWN through InputService at original Advertise");
        }
    }
    /* Original dcfc00 hit-tests only TaskTouch phase 1 (HELD). Give this
       labelled fixture one ordinary held frame between its two edges. */
    if(facts.clicked&&!click_released&&host.passes()>=click_frame+2){
        fgo_pointer_event up={FGO_POINTER_UP,32768,32768};touch(up);click_released=true;
        log("portable.input.owned_fixture queued UP after one HELD frame");
    }
}
/* Test-only pointer script for the new-player terms window (SelCardRead state 0x20, window type 0x1a). Pointer positions are the
   window's own controls as drawn at 1920x1080 (scrollbar x=1562, y 395..750; Agree 1210,848). One event is queued per guest frame,
   so DOWN, HELD and UP are separate frames as the original touch task requires. Starts only when the controller has been in
   state 0x20 for 200 frames (window drawn); nothing in the game is written. */
/* Test-only read-only probe of the registration confirmation path (portable.confirm_probe lines): the info-window manager
   (INFO_WINDOW_MANAGER 0x1c3cd60: state +0x80, window object +0x90, window state +0x318 and type +0x640), the SelGender task
   (0x1c58920: state, chosen gender, cursor), the shared countdown task SEL_CARD_UTIL (0x1c58700) and the name-entry task
   (0x1c57bb0). A line is written only when one of those values changes, capped at 400 lines; nothing is written to the game. */
u32 c_last[24]={};bool c_have=false;unsigned c_lines=0;
void confirm_probe(){
    if(c_lines>=600)return;
    const u64 B=GUEST_IMAGE_BASE,mgr=B+0x1c3cd60,sg=B+0x1c58920,tm=B+0x1c58700,nm=B+0x1c57bb0;
    const u64 win=M64(mgr+0x90);
    u32 cur[24]={M32(mgr+0x80),win?1u:0u,win?(u32)M32(win+0x318):0xffffu,win?(u32)M32(win+0x640):0xffffu,
        M32(sg+0x80),M32(sg+0x94),M32(sg+0x1320),M32(tm+0x80),M32(tm+0x84),M32(tm+0x88),(u32)M8(tm+0x110),(u32)M8(tm+0x111),
        M32(nm+0x80),(u32)M8(sg+0x690),(u32)M8(sg+0x390),(u32)M8(mgr+0x9c),
        /* 16..: wait-screen/transition byte 0x1f15ef2, popup input-lock flag +0x68b, popup countdown +0xe08/+0xe10, popup button
           manager (+0x610): count at +0x628 and the press flags of its first two buttons (+0x50 of each 0x78-byte entry) */
        (u32)M8(B+0x1f15ef2),win?(u32)M8(win+0x68b):0xffu,win?(u32)M32(win+0xe08):0xffffu,win?(u32)M32(win+0xe10):0xffffu,
        win?(u32)M32(win+0x628):0xffffu,
        win&&M64(win+0x610)?(u32)M8(M64(win+0x610)+0x50)|((u32)M8(M64(win+0x610)+0x51)<<8):0xffffu,
        win&&M64(win+0x610)&&M32(win+0x628)>1?(u32)M8(M64(win+0x610)+0x78+0x50)|((u32)M8(M64(win+0x610)+0x78+0x51)<<8):0xffffu,0};
    u32 cmp[24];memcpy(cmp,cur,sizeof cmp);cmp[7]=cmp[8]=cmp[18]=0;   /* the countdown moves every frame */
    if(c_have&&!memcmp(cmp,c_last,sizeof cmp))return;
    memcpy(c_last,cmp,sizeof cmp);c_have=true;++c_lines;
    log("portable.confirm_probe frame=%u mgr[state=%u win=%u wstate=0x%x wtype=0x%x] selgender[state=%u chosen=%u cursor=%u anim=%u/%u] "
          "timer[%u %u %u flags=%u/%u] name_task[state=%u] mgr9c=%u wait_flags=0x%x win68b=%u cd=%d res=%d nbtn=%u btn0=0x%x btn1=0x%x",host.passes(),cur[0],cur[1],cur[2],cur[3],cur[4],cur[5],cur[6],
          cur[13],cur[14],cur[7],cur[8],cur[9],cur[10],cur[11],cur[12],cur[15],cur[16],cur[17],(int)cur[18],(int)cur[19],cur[20],cur[21],cur[22]);
}

struct TermsStep{unsigned kind,x,y;};std::vector<TermsStep> script;size_t t_next=0;u32 state_since=0;bool started=false;
u32 since2=0,since3=0,since3b=0,since4=0,since4b=0,lastw=~0u,lastw4=~0u;bool stage2=false,stage3=false,stage4=false;int g3=0,tries3b=0,tries4b=0;
void terms_script(){
    const u32 frame=host.passes();
    if(!started){
        const u64 task=GUEST_IMAGE_BASE+0x1c585e0;
        if(M32(task+0x80)!=0x20){state_since=0;return;}
        if(!state_since)state_since=frame;
        if(frame<state_since+200)return;
        auto at=[](unsigned v,unsigned maxp){return (unsigned)((unsigned long long)v*65535/maxp);};
        auto ev=[&](unsigned k,unsigned x,unsigned y){script.push_back({k,at(x,1919),at(y,1079)});};
        auto drag=[&](unsigned x,unsigned y0,unsigned y1,unsigned steps){
            ev(FGO_POINTER_DOWN,x,y0);ev(FGO_POINTER_MOVE,x,y0);ev(FGO_POINTER_MOVE,x,y0);
            for(unsigned i=1;i<=steps;++i){ev(FGO_POINTER_MOVE,x,y0+(int)(((int)y1-(int)y0)*(int)i/(int)steps));ev(FGO_POINTER_MOVE,x,y0+(int)(((int)y1-(int)y0)*(int)i/(int)steps));}
            ev(FGO_POINTER_UP,x,y1);for(int i=0;i<20;++i)ev(0,0,0);};
        drag(1562,435,745,16);                 /* scrollbar thumb to the bottom */
        for(int k=0;k<6;++k)drag(960,690,420,12); /* text drag, finger upwards */
        for(int i=0;i<60;++i)ev(0,0,0);
        ev(FGO_POINTER_DOWN,1210,848);ev(FGO_POINTER_MOVE,1210,848);ev(FGO_POINTER_MOVE,1210,848);ev(FGO_POINTER_UP,1210,848); /* Agree */
        started=true;facts.terms_start=frame;
        log("portable.terms_fixture start frame=%u script=%zu events (test fixture; state 0x20 for 200 frames)",frame,script.size());
    }
    if(t_next>=script.size()){
        if(!facts.terms_done){facts.terms_done=1;log("portable.terms_fixture done frame=%u",frame);}
        /* Stage 2: the registration confirmation ("save the game data with this card?") is answered Yes once the controller has
           been in state 0xc for 200 frames. Yes is the original's own default flow for a first player. */
        if(!stage2){const u64 task=GUEST_IMAGE_BASE+0x1c585e0;
            if(M32(task+0x80)!=0xc){since2=0;return;}
            if(!since2)since2=frame;
            if(frame<since2+200)return;
            script.clear();t_next=0;
            for(auto k:{FGO_POINTER_DOWN,FGO_POINTER_MOVE,FGO_POINTER_MOVE,FGO_POINTER_UP})script.push_back({(unsigned)k,(unsigned)(1160ull*65535/1919),(unsigned)(690ull*65535/1079)});
            stage2=true;log("portable.terms_fixture stage2 answer Yes at the registration confirmation frame=%u",frame);return;}
        /* Stage 3: the gender selection (CARD_ENTRY_MAIN state 6). The base screen has only the two gender buttons (male 770,575,
           female 1145,575 at 1920x1080); the confirm button (decide, 960,848) belongs to the confirmation popup that the game opens
           (INFO_WINDOW_MANAGER window) after a gender button was pressed, so it cannot be hit before. 3a: after 200 frames in state 6,
           one ordinary tap on the male button. 3b: once the popup window exists and its state has been unchanged for 150 frames,
           up to 3 taps on the confirm button 250 frames apart. Nothing is written to the game. */
        if(!stage3&&(*host.card_entry)){
            const u32 cs=M32((*host.card_entry)+0x80);
            if(g3>0&&cs!=6){stage3=true;log("portable.terms_fixture stage3 done: CARD_ENTRY_MAIN left state 6 (now %u) frame=%u taps_on_confirm=%d",cs,frame,tries3b);}
            else if(cs!=6){since3=0;return;}
            else if(g3==0){
                if(!since3)since3=frame;
                if(frame<since3+200)return;
                script.clear();t_next=0;
                const unsigned nx=(unsigned)(770ull*65535/1919),ny=(unsigned)(575ull*65535/1079);
                script.push_back({(unsigned)FGO_POINTER_DOWN,nx,ny});for(int i=0;i<8;++i)script.push_back({(unsigned)FGO_POINTER_MOVE,nx,ny});script.push_back({(unsigned)FGO_POINTER_UP,nx,ny});
                g3=1;log("portable.terms_fixture stage3a tap the male button frame=%u",frame);return;}
            else if(tries3b<3){
                const u64 w=M64(GUEST_IMAGE_BASE+0x1c3cd60+0x90);
                if(!w){since3b=0;lastw=~0u;if(tries3b>0&&(u32)M32(GUEST_IMAGE_BASE+0x1c58920+0x80)==2){g3=0;since3=0;log("portable.terms_fixture stage3: popup closed back to the selection, tapping a gender again frame=%u",frame);}return;}
                const u32 ws=M32(w+0x318);
                if(ws!=lastw||!since3b){lastw=ws;since3b=frame;return;}
                if(frame<since3b+150)return;
                script.clear();t_next=0;
                static const unsigned cand[3][2]={{708,849},{1212,849},{960,849}}; /* left / right registered rectangle centres, then the drawn centre */
                const unsigned nx=(unsigned)((unsigned long long)cand[tries3b%3][0]*65535/1919),ny=(unsigned)((unsigned long long)cand[tries3b%3][1]*65535/1079);
                {static const int hold[3]={12,40,2};script.push_back({(unsigned)FGO_POINTER_DOWN,nx,ny});for(int i=0;i<hold[tries3b%3];++i)script.push_back({(unsigned)FGO_POINTER_MOVE,nx,ny});script.push_back({(unsigned)FGO_POINTER_UP,nx,ny});}
                for(int i=0;i<250;++i)script.push_back({0,0,0});
                ++tries3b;since3b=frame+1000;log("portable.terms_fixture stage3b tap the confirm button #%d frame=%u popup_wstate=0x%x",tries3b,frame,ws);return;}
            else return;
            if(!stage3)return;}
        /* Stage 4: Master name entry (CARD_ENTRY_MAIN state 8, on-screen kana keyboard, 1920x1080 key centres read from the
           captured screen): katakana (210,625), then シ (768,532) and キ (672,532) of the kana grid, then 決定 (960,975). Starts when
           the task has been in state 8 for 300 frames. Ordinary pointer taps only; the name is typed through the original keyboard. */
        if(stage3&&!stage4&&(*host.card_entry)){
            if(M32((*host.card_entry)+0x80)!=8){since4=0;return;}
            if(!since4)since4=frame;
            if(frame<since4+300)return;
            script.clear();t_next=0;
            const unsigned keys[][2]={{210,625},{768,532},{672,532}};
            for(auto &k:keys){
                for(auto kind:{FGO_POINTER_DOWN,FGO_POINTER_MOVE,FGO_POINTER_MOVE,FGO_POINTER_UP})script.push_back({(unsigned)kind,(unsigned)((unsigned long long)k[0]*65535/1919),(unsigned)((unsigned long long)k[1]*65535/1079)});
                for(int i=0;i<40;++i)script.push_back({0,0,0});}
            {const unsigned nx=(unsigned)(960ull*65535/1919),ny=(unsigned)(975ull*65535/1079);
                script.push_back({(unsigned)FGO_POINTER_DOWN,nx,ny});for(int i=0;i<12;++i)script.push_back({(unsigned)FGO_POINTER_MOVE,nx,ny});script.push_back({(unsigned)FGO_POINTER_UP,nx,ny});
                for(int i=0;i<60;++i)script.push_back({0,0,0});}
            stage4=true;log("portable.terms_fixture stage4 type the Master name and confirm frame=%u",frame);}
        /* Stage 4b: the name confirmation popup (INFO_WINDOW_MANAGER window, state 0xc) opened by the base-screen confirm button. As on the
           gender popup the drawn buttons are not where the registered touch rectangles are; the same two rectangle centres are tried
           (right, left, centre), 250 frames apart, once the window state has been unchanged for 150 frames. */
        if(stage4&&tries4b<3&&(*host.card_entry)&&M32((*host.card_entry)+0x80)==8){
            const u64 w=M64(GUEST_IMAGE_BASE+0x1c3cd60+0x90);
            if(!w){since4b=0;lastw4=~0u;return;}
            const u32 ws=M32(w+0x318);
            if(ws!=lastw4||!since4b){lastw4=ws;since4b=frame;return;}
            if(ws!=0xc||frame<since4b+150)return;
            static const unsigned cand[3][2]={{1212,849},{708,849},{960,849}};
            script.clear();t_next=0;
            const unsigned nx=(unsigned)((unsigned long long)cand[tries4b][0]*65535/1919),ny=(unsigned)((unsigned long long)cand[tries4b][1]*65535/1079);
            script.push_back({(unsigned)FGO_POINTER_DOWN,nx,ny});for(int i=0;i<12;++i)script.push_back({(unsigned)FGO_POINTER_MOVE,nx,ny});script.push_back({(unsigned)FGO_POINTER_UP,nx,ny});
            for(int i=0;i<250;++i)script.push_back({0,0,0});
            ++tries4b;since4b=frame+1000;log("portable.terms_fixture stage4b tap the name confirmation #%d at (%u,%u) frame=%u popup_wtype=0x%x",tries4b,cand[tries4b-1][0],cand[tries4b-1][1],frame,(u32)M32(w+0x640));return;}
        return;}
    const TermsStep e=script[t_next++];
    if(e.kind&&(e.kind!=FGO_POINTER_MOVE)&&facts.terms_events>=50){const u64 w=M64(GUEST_IMAGE_BASE+0x1c3cd60+0x90);log("portable.terms_fixture event kind=%u x=%u y=%u frame=%u card_entry_state=%u popup_wstate=0x%x popup_wtype=0x%x",e.kind,e.x,e.y,frame,(*host.card_entry)?(u32)M32((*host.card_entry)+0x80):99u,w?(u32)M32(w+0x318):0xffffu,w?(u32)M32(w+0x640):0xffffu);}
    if(e.kind==FGO_POINTER_DOWN&&(u64)M64(GUEST_IMAGE_BASE+0x1c3cd60+0x90)&&!trace_until){trace_until=frame+30;trace_seen_n=0;
        log("portable.touch_probe armed frame=%u popup_wtype=0x%x at (%u,%u)",frame,(u32)M32((u64)M64(GUEST_IMAGE_BASE+0x1c3cd60+0x90)+0x640),e.x,e.y);}
    if(trace_until&&frame>=trace_until&&e.kind==0)trace_until=0;
    if(e.kind){fgo_pointer_event pe={e.kind,(uint16_t)e.x,(uint16_t)e.y};touch(pe);++facts.terms_events;}
}
void wait_probe(){
    /* Snapshot only: exact original 284560 task predicates and 858310 byte.
       A readable page is not a lifetime lease; samples do not change readiness. */
    auto rd=[&](u64 at,void *out,u32 n){return host.read(at,out,n)!=0;};
    u64 sample[10]={};const u64 tasks[]={GUEST_IMAGE_BASE+0x1c58700,GUEST_IMAGE_BASE+0x1c3d450};
    for(unsigned i=0;i<2;++i){u32 words[3]={};
        if(!rd(tasks[i]+0x68,&words[0],4)||!rd(tasks[i]+0x18,&words[1],8)||!rd(tasks[i]+(i?0x84:0x80),&sample[i*4+3],4))return;
        for(unsigned j=0;j<3;++j)sample[i*4+j]=words[j];}
    if(!rd(returning_task+0x138,&sample[8],8)||!sample[8]||!rd(sample[8]+0x1108,&sample[9],1))return;
    if(!returning_wait_samples||memcmp(sample,returning_wait_sample,sizeof sample)){
        memcpy(returning_wait_sample,sample,sizeof sample);
        if(returning_wait_samples++<32)log("portable.returning_wait frame=%u SEL_CARD_UTIL[flags68=%llx state18=%llu pending1c=%llu state80=%llu] CONTENT_PR[flags68=%llx state18=%llu pending1c=%llu state84=%llu] object=%llx busy1108=%llu (read-only; no completion supplied)",
            host.passes(),sample[0],sample[1],sample[2],sample[3],sample[4],sample[5],sample[6],sample[7],sample[8],sample[9]);}
}
/* Snapshot only: the in/loop/out animation player of the player-information object (P = task+0x138, player at P+0xe10,
   state byte +0x2f8 = P+0x1108) and its aet handle H = qword[player]: the fields the original step 0x182560 and the original
   completion test 0x182c60 read. Nothing is written; a sample is logged when the state, the handle or its flags change, and
   every 120 passes while the out-animation is awaited. */
u64 a_last[4]={~0ull,~0ull,~0ull,~0ull};unsigned a_lines=0,last_pass=0;u32 dumped=0;
void anim_probe(){
    auto rd=[&](u64 at,void *out,u32 n){return at&&host.read(at,out,n)!=0;}; /* never faults, never writes */
    u64 object=0;if(!rd(returning_task+0x138,&object,8)||!object)return;
    const u64 player=object+0xe10;u64 handle=0;u8 state=0,pflags=0,loopflag=0,paused=0;
    if(!rd(player,&handle,8)||!rd(player+0x2f8,&state,1)||!rd(player+0x2fa,&pflags,1)||!rd(player+0x2d0,&loopflag,1)||!rd(GUEST_IMAGE_BASE+0x1c15405,&paused,1))return;
    u32 hflags=0,refs=0;int32_t scene=-2;u64 layer=0;float range[2]={},frame=0,speed=0;
    if(handle&&(!rd(handle,&refs,4)||!rd(handle+0x14,&scene,4)||!rd(handle+0x28,&layer,8)||!rd(handle+0x30,range,8)||!rd(handle+0x38,&hflags,4)||
                !rd(handle+0x78,&speed,4)||!rd(handle+0x8c,&frame,4)))return;
    const u64 now[4]={state,handle,hflags,(u64)paused|(u64)pflags<<8|(u64)(u32)scene<<16};
    const unsigned pass=host.passes();
    if(!memcmp(now,a_last,sizeof now)&&!(state==5&&pass>=last_pass+120))return;
    memcpy(a_last,now,sizeof now);last_pass=pass;
    if(a_lines++>=160)return;
    auto text=[&](u64 at,char *out){ /* std::string: buffer or pointer at +0, size +0x10, capacity +0x18 */
        u64 size=0,cap=0,data=at;out[0]=0;
        if(!rd(at+0x10,&size,8)||!rd(at+0x18,&cap,8)){snprintf(out,64,"<unreadable>");return;}
        if(size>63){snprintf(out,64,"<size %llu>",(unsigned long long)size);return;}
        if(cap>15&&!rd(at,&data,8)){snprintf(out,64,"<pointer unreadable>");return;}
        if(size&&!rd(data,out,(u32)size)){snprintf(out,64,"<%llu bytes unreadable at %llx>",(unsigned long long)size,(unsigned long long)data);return;}
        out[size]=0;};
    char scene_name[64],current[64],names[3][64];text(player+0x10,scene_name);text(player+0x2d8,current);for(unsigned i=0;i<3;++i)text(player+0x50+0x20*i,names[i]);
    log("portable.returning_anim pass=%u task_state=%u player=%llx state=%u flags2fa=%x loop2d0=%x names[scene=\"%s\" in=\"%s\" loop=\"%s\" out=\"%s\" current=\"%s\"] handle=%llx refs=%u scene_id=%d layer=%llx range=[%.2f,%.2f] frame=%.2f speed=%.3f hflags=%x(finished=%u hidden=%u paused=%u always=%u) global_pause_1c10365=%u (read-only)",
        pass,returning_state,player,state,pflags,loopflag,scene_name,names[0],names[1],names[2],current,handle,refs,scene,layer,range[0],range[1],frame,speed,
        hflags,hflags&1,hflags>>18&1,hflags>>17&1,hflags>>28&1,paused);
    /* Once per player state: the loaded aet sets as the original scene lookup 0x17ad40 walks them (table 1befeb8, count
       1befec0, entry stride 0x18, set object at +0x10: loaded byte +0x10, scenes +0x20, scene count +0x28, scene stride 0x90,
       name range at +0x80), and the task's own handle at +0xb8 for comparison. */
    if(dumped>>state&1)return;dumped|=1u<<state;
    u64 table=0,count=0,own=0;int32_t own_scene=-2;u32 own_flags=0;
    if(rd(returning_task+0xb8,&own,8)&&own){rd(own+0x14,&own_scene,4);rd(own+0x38,&own_flags,4);}
    if(!rd(GUEST_IMAGE_BASE+0x1bf4f58,&table,8)||!rd(GUEST_IMAGE_BASE+0x1bf4f60,&count,8))return;
    log("portable.returning_aet pass=%u player_state=%u sets=%llu task_window_handle=%llx scene_id=%d flags=%x",pass,state,(unsigned long long)count,own,own_scene,own_flags);
    auto describe=[&](u64 i,char *out,size_t cap){u64 set=0,scenes=0;u8 loaded=0;int32_t n=0,refs=0;size_t used=0;out[0]=0;
        if(i>=count||!rd(table+i*0x18+0x10,&set,8)){snprintf(out,cap,"no table entry");return;}
        if(!set){snprintf(out,cap,"entry has no set object");return;}
        if(!rd(set+0x10,&loaded,1)||!rd(set+0x14,&refs,4)||!rd(set+0x20,&scenes,8)||!rd(set+0x28,&n,4)){snprintf(out,cap,"set object unreadable");return;}
        used=(size_t)snprintf(out,cap,"loaded=%u refs=%d scenes=%d [",loaded,refs,n);
        for(int k=0;k<n&&k<8&&scenes&&used+48<cap;++k){u64 range[2]={};char name[40]={};
            if(!rd(scenes+(u64)k*0x90+0x80,range,16)||range[1]<range[0]||range[1]-range[0]>39||!rd(range[0],name,(u32)(range[1]-range[0])))snprintf(name,sizeof name,"?");
            used+=(size_t)snprintf(out+used,cap-used,"%s%s",k?",":"",name);}
        snprintf(out+used,cap-used,"]");};
    /* the four sets the task's init 0x88f2f0 requests (task+0x118, 8 bytes each: sprite set id, aet set id) */
    static const char *const wanted[4]={"SEL_MAIN_MENU","SEL_AIMEINFO","SP_CMN","RANK_CMN"};
    for(unsigned h=0;h<4;++h){int32_t ids[2]={-9,-9};char text[400];
        if(!rd(returning_task+0x118+h*8,ids,8)){log("portable.returning_aet request %s unreadable",wanted[h]);continue;}
        describe((u64)(u32)ids[1],text,sizeof text);
        log("portable.returning_aet request %s sprite_set_id=%d aet_set_id=%d: %s",wanted[h],ids[0],ids[1],ids[1]>=0?text:"no aet set");}
    if(own_scene>=0){char text[400];describe((u64)own_scene,text,sizeof text);log("portable.returning_aet task window scene set %d: %s",own_scene,text);}
    /* where the scene the panel asks for is, if anywhere */
    unsigned loaded_sets=0,found=0;
    for(u64 i=0;i<count&&i<8192;++i){u64 set=0,scenes=0;u8 loaded=0;int32_t n=0;
        if(!rd(table+i*0x18+0x10,&set,8)||!set||!rd(set+0x10,&loaded,1)||!rd(set+0x20,&scenes,8)||!rd(set+0x28,&n,4))continue;
        loaded_sets+=loaded!=0;
        for(int k=0;k<n&&k<256&&scenes;++k){u64 range[2]={};char name[40]={};
            if(!rd(scenes+(u64)k*0x90+0x80,range,16)||range[1]-range[0]!=17||!rd(range[0],name,17)||memcmp(name,"sel_aimeinfo_main",17))continue;
            char text[400];describe(i,text,sizeof text);++found;
            log("portable.returning_aet scene sel_aimeinfo_main is scene %d of set %llu: %s",k,(unsigned long long)i,text);}}
    log("portable.returning_aet sets with a set object marked loaded=%u; sets holding scene sel_aimeinfo_main=%u",loaded_sets,found);
}
void returning_script(){
    /* 88e3f0 state14 -> 3bb790(buttons,0); entry0 Continue -> 88b4b6
       sets result1; 88d660 consumes that result and moves state3 -> 8.
       The rectangle is populated by the original AET registration, not constants. */
    const u32 frame=host.passes();
    if(!returning_task||!returning_selector)return;
    /* done: no more reads. Each checked read is a VirtualQuery, a /proc/self/maps parse on Linux / Android (~17k lines, ~10 ms
       on the Odin 3): two per frame for the rest of the session were 37 % of the Orleans battle's main thread there. */
    if(returning_verified&&returning_gesture>14)return;
    auto read=[&](u64 at,void *out,u32 bytes){return host.read(at,out,bytes)!=0;};
    u32 state=0,selector=0,count=0;u64 entries=0;
    if(!read(returning_task+0x80,&state,4)||!read(returning_selector+0x20,&selector,4))return;
    if(!returning_gesture){
        if(state!=0x14||selector!=3){returning_ready_frame=0;return;}
        float rect[4];
        if(!read(returning_task+0x88,&entries,8)||!read(returning_task+0xa0,&count,4)||count!=2||!entries||
           !read(entries+0x10,&rect[0],8)||!read(entries+0x1c,&rect[2],8)){returning_ready_frame=0;return;}
        if(!(rect[0]>=0&&rect[1]>=0&&rect[2]<=1919&&rect[3]<=1079&&rect[0]<rect[2]&&rect[1]<rect[3])){
            returning_ready_frame=0;return;}
        if(!returning_ready_frame){returning_ready_frame=frame;return;}
        if(frame<returning_ready_frame+120)return;
        /* Wait for an existing periodic owned GL capture, so the rendered
           original dialog is preserved before the legitimate test gesture. */
        if(test(FGO_GESTURES_RETURNING)&&!host.captured())return;
        returning_x=(uint16_t)((rect[0]+rect[2])*0.5*65535/1919);
        returning_y=(uint16_t)((rect[1]+rect[3])*0.5*65535/1079);
        log("portable.returning_fixture start frame=%u task=%llx entries=%llx count=%u rectangle0=(%.2f,%.2f,%.2f,%.2f) normalized=(%u,%u)",
              frame,returning_task,entries,count,rect[0],rect[1],rect[2],rect[3],returning_x,returning_y);
        returning_gesture=1;
    }
    if(returning_gesture>14)return;
    if(returning_gesture>1&&(returning_verified||state!=0x14))returning_gesture=14; /* always release the owned pointer */
    const u32 kind=returning_gesture==1?FGO_POINTER_DOWN:returning_gesture==14?FGO_POINTER_UP:FGO_POINTER_MOVE;
    fgo_pointer_event event={kind,returning_x,returning_y};
    touch(event);
    if(kind!=FGO_POINTER_MOVE)log("portable.returning_fixture input kind=%u frame=%u task_state=%u selector=%u",kind,frame,state,selector);
    ++returning_gesture;
}
/* Test only (FGO_PORTABLE_OWNED_RETURNING=1): the GP window. When the original window has been in its input state (4) for two
   seconds, one tap through the pointer path the mouse uses, at the centre of the rectangle the original registered for one
   offered option (button group at window +0x1f0: entries +0, count +0x18, entry stride 0x78, rectangle at entry +0x10 and
   +0x1c, the layout the continue dialog's group has; options 0..2 in mode 0, 3..5 in mode 1). FGO_PORTABLE_OWNED_GP_OPTION
   = 0 (default), 1 or 2 chooses the option. Nothing in the game is written. */
u32 g_ready=0,g_gesture=0;uint16_t g_x=0,g_y=0;bool noted=false;
void gp_script(){
    const u32 frame=host.passes();const u64 w=gp_window;
    if(!w||g_gesture>14)return;
    auto read=[&](u64 at,void *out,u32 bytes){return host.read(at,out,bytes)!=0;};
    u32 state=0;if(!read(w+0x80,&state,4))return;
    if(!g_gesture){
        if(state!=4){g_ready=0;return;}
        if(!g_ready){g_ready=frame;return;}
        if(frame<g_ready+120)return;
        const char *e=getenv("FGO_PORTABLE_OWNED_GP_OPTION");const u32 option=e&&(e[0]=='1'||e[0]=='2')&&!e[1]?(u32)(e[0]-'0'):0u;
        u64 entries=0;u32 count=0,mode=0;float rect[4];
        if(!read(w+0x1f0,&entries,8)||!read(w+0x208,&count,4)||!read(w+0x90,&mode,4)||!entries||count!=6||mode>1)return;
        const u64 entry=entries+(u64)((mode?3u:0u)+option)*0x78;
        if(!read(entry+0x10,&rect[0],8)||!read(entry+0x1c,&rect[2],8))return;
        if(!(rect[0]>=0&&rect[1]>=0&&rect[2]<=1919&&rect[3]<=1079&&rect[0]<rect[2]&&rect[1]<rect[3])){
            if(!noted){noted=true;log("portable.gp_fixture option %u has no touch rectangle (%.2f,%.2f,%.2f,%.2f): no tap",option,rect[0],rect[1],rect[2],rect[3]);}
            return;}
        g_x=(uint16_t)((rect[0]+rect[2])*0.5*65535/1919);g_y=(uint16_t)((rect[1]+rect[3])*0.5*65535/1079);
        log("portable.gp_fixture start frame=%u window=%llx mode=%u option=%u rectangle=(%.2f,%.2f,%.2f,%.2f) normalized=(%u,%u)",frame,(unsigned long long)w,mode,option,rect[0],rect[1],rect[2],rect[3],g_x,g_y);
        g_gesture=1;
    }
    if(g_gesture>1&&state!=4)g_gesture=14; /* always release the owned pointer */
    const u32 kind=g_gesture==1?FGO_POINTER_DOWN:g_gesture==14?FGO_POINTER_UP:FGO_POINTER_MOVE;
    fgo_pointer_event event={kind,g_x,g_y};
    touch(event);
    if(kind!=FGO_POINTER_MOVE)log("portable.gp_fixture input kind=%u frame=%u window_state=%u",kind,frame,state);
    ++g_gesture;
}
/* Test only (FGO_PORTABLE_OWNED_TAPS="seconds:x:y[:x2:y2][,...]", at most 32; x 0..1919, y 0..1079): labelled pointer gestures
   through the path the mouse uses, timed from the pass on which the entry selector finished (its state 0x12, after the GP
   window). "seconds:x:y" is a tap (DOWN, two held frames, UP); with ":x2:y2" it is a drag (DOWN, a short hold, 24 frames of
   movement to the second point, a short hold, UP). "@main.sub+seconds:x:y" is timed instead from the first entry into that
   game mode after the previous gesture (consecutive gestures with the same anchor share it), so a script survives battles
   of different lengths; "@100.<task scene>" anchors on the menu selector's task scene instead (portable.sel_main). Each gesture
   takes two private captures (at the DOWN and 1.5 s later). For exploring the original menus in a replay; nothing in the game is written. */
struct tap{u32 pass;long x,y,x2,y2;bool drag;int main=-1,sub=-1;};tap taps[64]={};unsigned count=0,s_next=0,stage=0;bool parsed=false;
int base_main=-1,base_sub=-1;u32 base_pass=0,floor_modes=0;
struct Mode{u32 main,sub,pass;};Mode modes[1024];u32 modes_count=0;
void mode(u32 main,u32 sub){if(modes_count<1024)modes[modes_count++]={main,sub,host.passes()};}
void tap_script(){
    if(!parsed){parsed=true;const char *e=getenv("FGO_PORTABLE_OWNED_TAPS");
        while(e&&*e&&count<64){char *end=nullptr;tap g={};
            if(*e=='@'){g.main=(int)strtol(e+1,&end,10);if(*end!='.')break;g.sub=(int)strtol(end+1,&end,10);if(*end!='+')break;e=end+1;}
            const double sec=strtod(e,&end);if(end==e||*end!=':')break;
            g.x=strtol(end+1,&end,10);if(*end!=':')break;g.y=strtol(end+1,&end,10);g.x2=g.x;g.y2=g.y;
            if(*end==':'){g.drag=true;g.x2=strtol(end+1,&end,10);if(*end!=':')break;g.y2=strtol(end+1,&end,10);}
            if(sec<0||sec>3600||g.x<0||g.x>1919||g.y<0||g.y>1079||g.x2<0||g.x2>1919||g.y2<0||g.y2>1079)break;
            g.pass=(u32)(sec*60.0);taps[count++]=g;
            if(*end!=',')break;e=end+1;}
        if(count)log("portable.tap_fixture %u scripted gesture(s) armed (test only; timed from the end of the entry selector)",count);}
    if(s_next>=count||!selector_done)return;
    const u32 frame=host.passes();const tap &t=taps[s_next];
    if(!stage){
        u32 base=selector_done;
        if(t.main>=0){
            if(base_main!=t.main||base_sub!=t.sub){
                u32 i=floor_modes;while(i<modes_count&&(modes[i].main!=(u32)t.main||modes[i].sub!=(u32)t.sub))++i;
                if(i>=modes_count)return;
                base_main=t.main;base_sub=t.sub;base_pass=modes[i].pass;
                log("portable.tap_fixture anchor main %d sub %d entered at pass %u",t.main,t.sub,base_pass);}
            base=base_pass;
        } else base_main=base_sub=-1;
        if(frame<base+t.pass)return;stage=1;}
    const u32 hold=t.drag?8u:2u,moves=t.drag?24u:0u,last=1+hold+moves+hold+1;     /* stage of the UP */
    double f=0;if(stage>1+hold)f=stage>=1+hold+moves?1.0:(double)(stage-1-hold)/(double)(moves?moves:1);
    const long x=t.x+(long)((double)(t.x2-t.x)*f),y=t.y+(long)((double)(t.y2-t.y)*f);
    const u32 kind=stage==1?FGO_POINTER_DOWN:stage==last?FGO_POINTER_UP:FGO_POINTER_MOVE;
    fgo_pointer_event event={kind,(uint16_t)(x*65535/1919),(uint16_t)(y*65535/1079)};
    touch(event);
    if(kind==FGO_POINTER_DOWN)log("portable.tap_fixture %s #%u at (%ld,%ld)%s frame=%u",t.drag?"drag":"tap",s_next+1,t.x,t.y,t.drag?" (moving to the second point)":"",frame);
    if(kind==FGO_POINTER_DOWN){trace_until=frame+8;trace_seen_n=0;trace_lines=0;   /* read-only: which touch areas the game tests */
        host.captures(90,181,0);}   /* private captures at the gesture and 1.5 s later */
    if(++stage>last){stage=0;++s_next;floor_modes=modes_count;}
}
/* Read-only observation of the first-summon presentation (menu::first_summon::SelFirstSummon, update 0x8871f0, state +0x10), the
   printer manager's state (object 0x1f12ce0 +0x90) and the summon queue / history counts. Logged on change, bounded.
   Test only (FGO_PORTABLE_OWNED_BATTLE=1): the presentation asks for a touch; the fixture taps the centre of the screen through
   the pointer path the mouse uses, every two seconds while the presentation runs. */
u32 last_state=~0u,last_printer=~0u,last_queue=~0u;unsigned logged=0,presses=0;bool down=false;
void first_summon(u64 task){
    const u64 B=GUEST_IMAGE_BASE;
    const u32 state=M32(task+0x10),printer=M32(B+0x1f12d70),pass=host.passes();
    const u64 summon=M64(B+0x1f12d98);const u64 data=summon?(u64)M64(summon+0x50):0;
    const u32 queue=data?(u32)M32(data+0xd84):0u,history=data?(u32)M32(data+0x1a08):0u;
    if((state!=last_state||printer!=last_printer||queue!=last_queue)&&logged<200){++logged;
        log("portable.first_summon state %u->%u printer_manager=%u summon_queue=%u history=%u pass=%u",last_state,state,printer,queue,history,pass);}
    if(state==9&&last_state!=9&&test(FGO_GESTURES_BATTLE)){host.captures(45,40,1);
        log("portable.battle_fixture private captures of what follows the presentation start at present %llu",(unsigned long long)host.presents()+1);}
    last_state=state;last_printer=printer;last_queue=queue;
    if(!test(FGO_GESTURES_BATTLE))return;
    const u32 beat=pass%120;const uint16_t x=(uint16_t)(960u*65535u/1919u),y=(uint16_t)(540u*65535u/1079u);
    if(state>=3&&state<=5&&((beat==0&&!down)||(beat>0&&beat<5&&down)||(beat>=5&&down))){
        const u32 kind=!down?FGO_POINTER_DOWN:beat>=5?FGO_POINTER_UP:FGO_POINTER_MOVE;
        fgo_pointer_event event={kind,x,y};touch(event);
        if(kind==FGO_POINTER_DOWN){down=true;if(++presses<=12)log("portable.battle_fixture pointer: presentation tap #%u at the screen centre, first-summon state %u pass=%u",presses,state,pass);}
        if(kind==FGO_POINTER_UP)down=false;
    }else if(down&&(state<3||state>5)){down=false;fgo_pointer_event event={FGO_POINTER_UP,x,y};touch(event);}
}
/* The title tap: DOWN, one HELD pass, UP (the title hit-tests the held phase), then 90 passes before another try. In the attract
   movie a tap returns the game to its title first. */
u32 fe_tap=0;u64 fe_tap_frame=0,fe_taps=0;
void title_tap(const fgo_gestures_now &now){
    const u64 frame=host.passes();
    if(fe_tap==1){if(frame>=fe_tap_frame+2){const fgo_pointer_event up={FGO_POINTER_UP,32768,32768};touch(up);
        fe_tap=2;fe_tap_frame=frame;}return;}
    if(fe_tap==2&&frame<fe_tap_frame+90)return;
    if(!now.title_ready)return;
    struct{u32 main,sub,sub_phase;}mode={};
    if(!host.mode(&mode.main)||mode.main!=1)return;
    if(!((mode.sub==5&&mode.sub_phase==1)||mode.sub==6))return;
    const fgo_pointer_event down={FGO_POINTER_DOWN,32768,32768};touch(down);
    fe_tap=1;fe_tap_frame=frame;++fe_taps;
    log("portable.frontend.title_tap %llu at attract sub mode %u phase %u through InputService; pass=%u",(unsigned long long)fe_taps,mode.sub,mode.sub_phase,host.passes());
}
void enter(cpu_t *s,u32 rva){
    if(rva==0x8871f0)first_summon(R64(RCX));
        if(rva==0x88e3f0){
            returning_task=R64(RCX);const u32 state=M32(returning_task+0x80),result=M32(returning_task+0x84);
            if(state!=returning_state||result!=returning_result){
                log("portable.returning_task update=%x object=%llx state=%u->%u result=%u->%u pass=%u",rva,returning_task,returning_state,state,returning_result,result,host.passes());
                returning_state=state;returning_result=result;}}
        if(rva==0x88e3f0&&test(FGO_GESTURES_RETURNING)&&returning_state==0x28)
            wait_probe();
        if(rva==0x88e3f0&&test(FGO_GESTURES_RETURNING))anim_probe();
        if(rva==0x3bb790&&test(FGO_GESTURES_RETURNING)&&
           returning_task&&R64(RCX)==returning_task+0x88){
            const u64 entries=M64(R64(RCX));
            if(entries&&M32(R64(RCX)+0x18)==2){const u32 flags=M8(entries+0x50)|(u32)M8(entries+0x78+0x50)<<8;
                if(flags&&flags!=returning_hit_flags)log("portable.returning_fixture original button scan flags0=%u flags1=%u pass=%u",flags&255,flags>>8,host.passes());
                returning_hit_flags=flags;}}
        if(rva==0xdd0900&&trace_until&&host.passes()<trace_until&&trace_lines<260){
            /* TouchArea hit test (area interface RCX, point RDX): which areas the game tests for the fixture tap, and their rectangles. */
            const u64 area=R64(RCX),pt=R64(RDX);bool seen=false;
            for(unsigned i=0;i<trace_seen_n;++i)seen|=trace_seen[i]==area;
            if(!seen&&trace_seen_n<96){
                trace_seen[trace_seen_n++]=area;++trace_lines;
                auto fl=[&](u64 ad){u32 v=M32(ad);float f;memcpy(&f,&v,4);return (double)f;};
                log("portable.touch_probe frame=%u area=%llx vt=%x pt=(%.1f,%.1f) a10=(%.1f,%.1f) a18=%.1f a1c=(%.1f,%.1f) mode=%u flags=%x cur_mode=%u",
                      host.passes(),(unsigned long long)area,(u32)rva_or(M64(area)),fl(pt),fl(pt+4),fl(area+0x10),fl(area+0x14),fl(area+0x18),
                      fl(area+0x1c),fl(area+0x20),(u32)M32(area+0x24),(u32)M32(area+0x20),(u32)M32(GUEST_IMAGE_BASE+0x1c15a70));}
        }
    if(rva==0x879c10)gp_window=R64(RCX);
    if(rva==0x88d660){const u32 v=M32(R64(RCX)+0x20);returning_selector=R64(RCX);
        if(v==0x12&&!selector_done)selector_done=host.passes();
        if(selector_last==3&&v==8&&returning_gesture&&returning_task&&M32(returning_task+0x84)==1){
            returning_verified=true;log("portable.returning_fixture VERIFIED original selector 3->8 task_result=1 pass=%u",host.passes());}
        selector_last=v;}
}
void reset(){returning_task=0;returning_ready_frame=0;returning_gesture=0;returning_state=~0u;returning_result=~0u;returning_verified=false;
    returning_selector=0; /* observed again when this session's selector runs */
    fe_tap=0;fe_tap_frame=0;}
std::string receipt()const{std::string text;char part[700];auto put=[&](const char *format,auto... v){snprintf(part,sizeof part,format,v...);text+=part;};
    put("{\"fixture\":\"OWNED_INPUTSERVICE_RETURNING_CONTINUE\",\"taskUpdateRva\":\"88e3f0\",\"selectorRva\":\"88d660\",\"task\":\"%llx\",\"gestureStages\":%u,\"taskState\":%u,\"taskResult\":%u,\"selector3To8\":%s,\"guestStateWrites\":false,\"waitSample\":[",
            returning_task,returning_gesture,returning_state,returning_result,returning_verified?"true":"false");
    for(unsigned i=0;i<10;++i)put("%s%llu",i?",":"",returning_wait_sample[i]);put("]}\n");
    return text;}
};
extern "C" fgo_gestures *fgo_gestures_create(const fgo_gestures_host *host){return new fgo_gestures(*host);}
extern "C" void fgo_gestures_destroy(fgo_gestures *w){delete w;}
extern "C" void fgo_gestures_reset(fgo_gestures *w){w->reset();}
extern "C" void fgo_gestures_end(fgo_gestures *w){w->fe_tap=0;}
extern "C" void fgo_gestures_mode(fgo_gestures *w,uint32_t main,uint32_t sub){w->mode(main,sub);}
extern "C" void fgo_gestures_enter(fgo_gestures *w,void *cpu,uint32_t rva){w->enter((cpu_t*)cpu,rva);}
extern "C" void fgo_gestures_pass(fgo_gestures *w,const fgo_gestures_now *now){
    if(w->test(FGO_GESTURES_CLICK))w->click(*now);
    if(w->test(FGO_GESTURES_TERMS)){w->confirm_probe();w->terms_script();}
    if(now->returning)w->returning_script();
    if(w->test(FGO_GESTURES_RETURNING))w->gp_script();
    if(now->start||w->fe_tap==1)w->title_tap(*now);
}
extern "C" void fgo_gestures_script(fgo_gestures *w){w->tap_script();}
extern "C" void fgo_gestures_get(const fgo_gestures *w,fgo_gestures_facts *out){*out=w->facts;out->selector=w->returning_selector;}
extern "C" uint32_t fgo_gestures_receipt(const fgo_gestures *w,char *out,uint32_t room){const std::string text=w->receipt();snprintf(out,room,"%s",text.c_str());return (uint32_t)text.size();}
