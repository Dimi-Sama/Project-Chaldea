/* The C++ version of guest_controls.h; without the Rust library (src/runtime-rs/src/guest/controls.rs), and in
   tests/controls_compare. Included in whole_boot.cpp. */
#include "guest_controls.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>
struct fgo_controls {
fgo_controls_host host;fgo_controls_facts facts={};
explicit fgo_controls(const fgo_controls_host &h):host(h){script_parse();}
void log(const char *format,...){char text[2600];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
fgo_overlay *overlay()const{return *host.overlay;}
fgo_frontend *frontend()const{return *host.frontend;}
/* While the PC front end is on screen it takes every pointer event and key (F1 / F2 stay the overlay's), unless the settings menu is open. */
bool frontend_has_input(){return frontend()&&fgo_frontend_visible(frontend())&&!(overlay()&&fgo_overlay_menu_open(overlay()));}
void pointer(const fgo_pointer_event *e){
    /* the settings menu drawn as the game's option window: a press is hit-tested on what it drew (guest_windows.h) */
    if(overlay()&&fgo_overlay_menu_open(overlay())&&fgo_overlay_menu_external(overlay())&&host.drawn(1,e))return;
    /* the PC screens drawn as am2d windows: a press is hit-tested on what they drew (portable_pc_ui_hit) */
    if(frontend_has_input()&&host.drawn(0,e))return;
    if(frontend_has_input()){fgo_frontend_pointer(frontend(),host.now(),e);return;}
    if(overlay()&&fgo_overlay_pointer(overlay(),e))return;fgo_portable_input_pointer_sink(host.pointer,e);}
void key(const fgo_host_input_event *e){
    if(frontend_has_input()&&(e->kind==FGO_HOST_KEY_DOWN||e->kind==FGO_HOST_KEY_UP||e->kind==FGO_HOST_TEXT)&&e->code!=FGO_KEY_F1&&e->code!=FGO_KEY_F2){fgo_frontend_key(frontend(),host.now(),e);return;}
    if(e->kind==FGO_HOST_TEXT)return;   /* typed text is the front end's only */
    if(overlay()&&fgo_overlay_key(overlay(),e))return;fgo_game_input_host_sink(host.keys,e);}
/* the menu opened: every key the game holds is released (its focus state is kept), a held touch ends */
void release(){const u32 focused=host.keys->focused;
    const fgo_host_input_event lost={FGO_HOST_FOCUS_LOST,0},gained={FGO_HOST_FOCUS_GAINED,0};
    fgo_game_input_host_sink(host.keys,&lost);if(focused)fgo_game_input_host_sink(host.keys,&gained);
    if(host.pointer->held||host.pointer->count){const fgo_pointer_event r={FGO_POINTER_RESET,0,0};fgo_portable_input_pointer_sink(host.pointer,&r);}}
/* FGO_OVERLAY_SCRIPT="N:key:f1:tap;N:pad:a+start:lx,ly,rx,ry,lt,rt;N:pad:none;N:padoff;N:note"  N = present number.
   key:<name>:down|up|tap posts the host key through fgo_surface_post_key (the window's real event path; tap = down now, up 3
   presents later); pad:<buttons joined by +>[:six axes] holds that gamepad state from then on; padoff returns to the device. */
struct OverlayStep{u64 present;int kind;u32 code;u32 down;fgo_gamepad_state pad;};std::vector<OverlayStep> script;size_t script_next=0;
bool script_pad=false;fgo_gamepad_state script_state={};
void script_parse(){
    const char *v=getenv("FGO_OVERLAY_SCRIPT");if(!v||!*v)return;
    static const struct{const char *n;u32 b;}names[]={{"a",FGO_PAD_A},{"b",FGO_PAD_B},{"x",FGO_PAD_X},{"y",FGO_PAD_Y},{"back",FGO_PAD_BACK},
        {"start",FGO_PAD_START},{"l3",FGO_PAD_LEFT_STICK},{"r3",FGO_PAD_RIGHT_STICK},{"lb",FGO_PAD_LEFT_SHOULDER},{"rb",FGO_PAD_RIGHT_SHOULDER},
        {"up",FGO_PAD_DPAD_UP},{"down",FGO_PAD_DPAD_DOWN},{"left",FGO_PAD_DPAD_LEFT},{"right",FGO_PAD_DPAD_RIGHT}};
    std::string all=v;size_t at=0;
    while(at<all.size()){size_t end=all.find(';',at);if(end==std::string::npos)end=all.size();std::string step=all.substr(at,end-at);at=end+1;
        std::vector<std::string> f;size_t s=0;while(s<=step.size()){size_t c=step.find(':',s);if(c==std::string::npos)c=step.size();f.push_back(step.substr(s,c-s));s=c+1;}
        if(f.size()<2)continue;OverlayStep st={};st.present=strtoull(f[0].c_str(),nullptr,10);
        if(f[1]=="key"&&f.size()>=3){st.kind=1;st.code=fgo_game_key_code(f[2].c_str(),f[2].size());const std::string mode=f.size()>3?f[3]:"tap";
            if(!st.code)continue;st.down=mode=="up"?0:1;script.push_back(st);
            if(mode=="tap"){st.present+=3;st.down=0;script.push_back(st);}}
        else if(f[1]=="pad"){st.kind=2;st.pad.connected=1;
            if(f.size()>2&&f[2]!="none"){size_t b=0;while(b<=f[2].size()){size_t e=f[2].find('+',b);if(e==std::string::npos)e=f[2].size();const std::string n=f[2].substr(b,e-b);
                for(auto &k:names)if(n==k.n)st.pad.buttons|=k.b;b=e+1;}}
            if(f.size()>3){float ax[6]={};sscanf(f[3].c_str(),"%f,%f,%f,%f,%f,%f",&ax[0],&ax[1],&ax[2],&ax[3],&ax[4],&ax[5]);
                st.pad.left_x=ax[0];st.pad.left_y=ax[1];st.pad.right_x=ax[2];st.pad.right_y=ax[3];st.pad.left_trigger=ax[4];st.pad.right_trigger=ax[5];}
            script.push_back(st);}
        else if(f[1]=="padoff"){st.kind=3;script.push_back(st);}
        else if(f[1]=="tap"&&f.size()>=4){ /* tap:x:y, normalised 0..65535: down now, up 3 presents later, through the window's pointer sink */
            st.kind=5;st.code=(u32)(strtoul(f[2].c_str(),nullptr,10)&65535)<<16|(u32)(strtoul(f[3].c_str(),nullptr,10)&65535);st.down=1;script.push_back(st);
            st.present+=3;st.down=0;script.push_back(st);}
        else if(f[1]=="text"&&f.size()>=3){ /* text:<ASCII>: typed characters (FGO_HOST_TEXT), one per present */
            for(unsigned char c:f[2]){st.kind=6;st.code=c;script.push_back(st);++st.present;}}
        else if(f[1]=="textx"&&f.size()>=3){ /* textx:30b7,30ad: typed characters given as hexadecimal code points */
            size_t b=0;while(b<f[2].size()){size_t e=f[2].find(',',b);if(e==std::string::npos)e=f[2].size();
                st.kind=6;st.code=(u32)strtoul(f[2].substr(b,e-b).c_str(),nullptr,16);if(st.code)script.push_back(st);++st.present;b=e+1;}}
        else{st.kind=4;script.push_back(st);} /* a note: the overlay's state is logged */
    }
    std::stable_sort(script.begin(),script.end(),[](const OverlayStep &a,const OverlayStep &b){return a.present<b.present;});
}
void script_run(){
    while(script_next<script.size()&&script[script_next].present<=host.presents()){
        const auto &st=script[script_next++];fgo_status status=FGO_OK;
        if(st.kind==1)status=host.post_key(st.code,st.down);
        else if(st.kind==2){script_pad=true;script_state=st.pad;}
        else if(st.kind==3)script_pad=false;
        else if(st.kind==5){const fgo_pointer_event e={st.down?(u32)FGO_POINTER_DOWN:(u32)FGO_POINTER_UP,(uint16_t)(st.code>>16),(uint16_t)st.code};pointer(&e);}
        else if(st.kind==6){const fgo_host_input_event e={FGO_HOST_TEXT,st.code};key(&e);}
        char state[1200]="(no overlay)";if(overlay())fgo_overlay_describe(overlay(),state,sizeof state);
        char front[700]="";if(frontend())fgo_frontend_describe(frontend(),front,sizeof front);
        log("portable.overlay.script present=%llu pass=%u step=%s code=0x%x down=%u buttons=0x%x status=%d | %s | %s",(unsigned long long)host.presents(),host.passes(),
              st.kind==1?"key":st.kind==2?"pad":st.kind==3?"padoff":st.kind==5?"tap":st.kind==6?"text":"note",st.code,st.down,st.pad.buttons,(int)status,state,front);
    }
}
bool fe_pad_sync=false;fgo_game_input_frame game_frame={};u32 game_log_lines=0;
u32 play(u64 output){
    const u64 pass=host.passes();
    fgo_gamepad_state pad={};
    bool have_pad=host.pad(host.now(),&pad)!=0;
    if(script_pad){pad=script_state;have_pad=pad.connected!=0;}
    if(overlay()&&frontend()&&fgo_frontend_visible(frontend())){
        /* the PC front end has the pad: the overlay only sees START (it opens the settings menu) unless its menu is open;
           the game sees a neutral pad */
        const u64 now=host.now();fgo_gamepad_state to_overlay=pad,to_game={};
        if(!fgo_overlay_menu_open(overlay())){to_overlay.buttons&=FGO_PAD_START;to_overlay.left_x=to_overlay.left_y=to_overlay.right_x=to_overlay.right_y=0;
            to_overlay.left_trigger=to_overlay.right_trigger=0;}
        fgo_overlay_pad(overlay(),now,have_pad?&to_overlay:nullptr,&to_game);
        if(fgo_overlay_menu_open(overlay()))fe_pad_sync=true;
        else if(fe_pad_sync){fe_pad_sync=false;fgo_frontend_pad_sync(frontend(),have_pad?&pad:nullptr);}
        else fgo_frontend_pad(frontend(),now,have_pad?&pad:nullptr);
        fgo_gamepad_state neutral={};neutral.connected=have_pad?pad.connected:0;
        fgo_game_input_pad(host.keys,neutral.connected?&neutral:nullptr);}
    else if(overlay()){ /* unchanged unless the menu is open or the virtual touch pointer is in use (overlay.h) */
        if(frontend())fgo_frontend_pad(frontend(),host.now(),have_pad?&pad:nullptr); /* keeps its reference while hidden */
        fgo_gamepad_state to_game={};fgo_overlay_pad(overlay(),host.now(),have_pad?&pad:nullptr,&to_game);
        fgo_game_input_pad(host.keys,to_game.connected?&to_game:nullptr);}
    else if(frontend()&&fgo_frontend_visible(frontend())){   /* no overlay (backend without it): the PC screens have the pad */
        fgo_frontend_pad(frontend(),host.now(),have_pad?&pad:nullptr);
        fgo_gamepad_state neutral={};neutral.connected=have_pad?pad.connected:0;fgo_game_input_pad(host.keys,neutral.connected?&neutral:nullptr);}
    else if(have_pad)fgo_game_input_pad(host.keys,&pad);
    else fgo_game_input_pad(host.keys,nullptr);
    fgo_game_input_frame frame={};uint8_t record[FGO_PORTABLE_INPUT_RAW_BYTES]={};
    if(fgo_game_input_step(host.keys,pass,&frame)||fgo_portable_input_gameplay(&frame,record,sizeof record)) return FGO_CONTROLS_NO_FRAME;
    for(unsigned offset=0;offset<FGO_ORIGINAL_RECORD_SETS_BYTES;offset+=16){
        const unsigned count=FGO_ORIGINAL_RECORD_SETS_BYTES-offset<16?FGO_ORIGINAL_RECORD_SETS_BYTES-offset:16;
        if(!host.write(output+offset,record+offset,count))return FGO_CONTROLS_NO_BUTTONS;
    }
    if(!host.write(output+FGO_ORIGINAL_RECORD_LEVER_OFFSET,record+FGO_ORIGINAL_RECORD_LEVER_OFFSET,8))return FGO_CONTROLS_NO_LEVER;
    const bool moving=frame.move_x!=0.0f||frame.move_y!=0.0f,was_moving=game_frame.move_x!=0.0f||game_frame.move_y!=0.0f;
    if((frame.pressed||frame.released||moving!=was_moving)&&game_log_lines<600){++game_log_lines;
        log("portable.game_input pass=%llu move=(%.3f,%.3f) held=0x%x pressed=0x%x released=0x%x keyboard=%u gamepad=%u focus=%u",(unsigned long long)pass,
              (double)frame.move_x,(double)frame.move_y,frame.held,frame.pressed,frame.released,frame.keyboard_active,frame.pad_active,host.keys->focused);}
    game_frame=frame;
    if(moving)++facts.lever;
    if(frame.held)++facts.buttons;
    if(frame.keyboard_active)++facts.keyboard;
    if(frame.pad_active)++facts.gamepad;
    for(unsigned i=0;i<FGO_ACTION_COUNT;++i)if(frame.pressed&(1u<<i))++facts.pressed[i];
    return FGO_CONTROLS_DONE;
}
u32 touch(u64 output){
    if(fgo_portable_input_frame(host.pointer,host.passes()))return FGO_CONTROLS_NO_FRAME;
    /* Coherent copies are limited to sixteen bytes each. */
    uint8_t raw[FGO_PORTABLE_INPUT_RAW_BYTES]={};
    if(fgo_portable_input_raw(host.pointer,raw,sizeof raw)||!host.write(output+0xa8,raw+0xa8,1)||!host.write(output+0xac,raw+0xac,16))return FGO_CONTROLS_NO_TOUCH;
    return FGO_CONTROLS_DONE;
}
};
extern "C" fgo_controls *fgo_controls_create(const fgo_controls_host *host){return new fgo_controls(*host);}
extern "C" void fgo_controls_destroy(fgo_controls *c){delete c;}
extern "C" void fgo_controls_pointer(void *c,const fgo_pointer_event *e){((fgo_controls*)c)->pointer(e);}
extern "C" void fgo_controls_key(void *c,const fgo_host_input_event *e){((fgo_controls*)c)->key(e);}
extern "C" void fgo_controls_release(fgo_controls *c){c->release();}
extern "C" uint32_t fgo_controls_steps(const fgo_controls *c){return (uint32_t)c->script.size();}
extern "C" void fgo_controls_script(fgo_controls *c){c->script_run();}
extern "C" uint32_t fgo_controls_touch(fgo_controls *c,uint64_t record){return c->touch(record);}
extern "C" uint32_t fgo_controls_play(fgo_controls *c,uint64_t record){return c->play(record);}
extern "C" void fgo_controls_get(const fgo_controls *c,fgo_controls_facts *out){*out=c->facts;}
