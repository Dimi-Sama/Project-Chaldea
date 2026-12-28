/* The C++ version of guest_layer.h; without the Rust library (src/runtime-rs/src/guest/layer.rs), and in tests/layer_compare.
   Included in whole_boot.cpp. */
#include "guest_layer.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
extern "C" const char *fgo_drs_mode_name(uint32_t mode);
struct fgo_layer {
fgo_layer_host host;
fgo_overlay_target target={};bool target_valid=false,confirmed=false,measure=false;
std::string ini,cfg,summary;uint64_t last_end=0,next_ns=0;uint32_t volume=100,display_mode=0;
/* V0.3.2 live upscaler switching: the renderer can take a request (Vulkan), the choice the renderer runs now */
bool up_live=false;uint32_t up[3]={0,0,0};
bool layers=true;   /* the backend composites the overlay's layers (false: OpenGL; the menu is the game's am2d window) */
double every=0;
void log(const char *format,...){char text[2600];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
fgo_overlay *&overlay(){return *host.overlay;}
fgo_frontend *&frontend(){return *host.frontend;}
void select(const fgo_settings *s,const char *why){const fgo_scale_choice c={s->render_scale_native,s->drs_target_fps,s->drs_min_pct,s->drs_max_pct};host.select(&c,why);}
void apply(const fgo_settings *s,uint32_t what){
    select(s,"in-game settings");
    if(s->volume!=volume){volume=s->volume;const fgo_status st=host.volume(s->volume);
        log("portable.audio volume %u%% (in-game settings), device status %d",s->volume,(int)st);}
    if(what==FGO_APPLY_DISPLAY&&s->display_mode!=display_mode){display_mode=s->display_mode;
        const fgo_status st=host.window(s->display_mode);
        log("portable.window mode %u (in-game settings): status %d",s->display_mode,(int)st);}
    /* the temporal upscaler, its preset and sharpening apply live (the renderer retires one backend and creates the next);
       FSR 1, the presentation scaler, is chosen at start */
    if(up_live&&s->upscaler!=FGO_UPSCALER_FSR1&&up[0]!=FGO_UPSCALER_FSR1&&
       (s->upscaler!=up[0]||s->upscaler_quality!=up[1]||s->upscaler_sharpness!=up[2])){
        up[0]=s->upscaler;up[1]=s->upscaler_quality;up[2]=s->upscaler_sharpness;
        host.upscale(s->upscaler,s->upscaler_quality,s->upscaler_sharpness);
        log("portable.upscaler live request: upscaler %u quality %u sharpness %u (in-game settings) pass=%u",s->upscaler,s->upscaler_quality,s->upscaler_sharpness,host.passes());}
}
static const char *platform(){
#ifdef _WIN32
    return "Windows (x86-64)";
#elif defined(__ANDROID__)
    return "Android (ARM64)";
#else
    static char name[64];if(name[0])return name;
    char product[32]={};if(FILE *f=fopen("/sys/class/dmi/id/product_name","r")){if(!fgets(product,sizeof product,f))product[0]=0;fclose(f);}
    snprintf(name,sizeof name,"%s",!strncmp(product,"Galileo",7)?"Steam Deck OLED (Linux)":!strncmp(product,"Jupiter",7)?"Steam Deck LCD (Linux)":"Linux (x86-64)");
    return name;
#endif
}
/* Created before the surface sinks are bound (the boot trace is not open yet: the summary is logged later). */
explicit fgo_layer(const fgo_layer_host &h):host(h){
    ini=h.settings?h.settings:"";cfg=h.config?h.config:"";every=h.statistics?atof(h.statistics):0.0;
    fgo_overlay_desc od={};uint32_t invalid=0;
    invalid=fgo_settings_session(&od.initial,ini.empty()?nullptr:ini.c_str(),cfg.empty()?nullptr:cfg.c_str());
    if(h.enabled&&!strcmp(h.enabled,"0")){ /* the 3D scale mode still applies without the menu */
        select(&od.initial,"session settings");
        summary="disabled (FGO_OVERLAY=0): the game runs without the in-game menu and counter";return;}
    od.ini_path=ini.empty()?nullptr:ini.c_str();od.cfg_path=cfg.empty()?nullptr:cfg.c_str();
    od.upscalers_available=h.vulkan!=0;od.build=h.vulkan?"Project Chaldea (Vulkan)":"Project Chaldea (OpenGL)";
    od.platform=platform();od.notice=h.notice;od.bindings=h.bindings;od.quit_label=h.quit_label;
    od.host.user=this;od.host.apply=[](void *u,const fgo_settings *s,uint32_t what){((fgo_layer*)u)->apply(s,what);};
    od.host.touch=[](void *u,const fgo_pointer_event *e){((fgo_layer*)u)->host.touch(e);};
    od.host.release_game_input=[](void *u){fgo_controls_release(((fgo_layer*)u)->host.controls);};
    od.host.quit=[](void *u){auto l=(fgo_layer*)u;l->host.quit();l->log("portable.quit requested from the in-game settings menu");};
    if(h.master){
        /* Return to main menu (PC Rebirth): offered where the original's own End Game button is live, pressed for the player */
        od.host.can_return_to_menu=[](void *u){return (int)((fgo_layer*)u)->host.can_leave();};
        od.host.return_to_menu=[](void *u){auto l=(fgo_layer*)u;l->host.leave();
            l->log("portable.frontend.return_to_menu requested from the settings menu: the game's End Game button is pressed next pass=%u",l->host.passes());};
        /* PC Rebirth: the menu's UI cues are the game's own (guest_windows.h), and the menu is drawn as the game's option window */
        od.host.ui_event=[](void *u,uint32_t e){((fgo_layer*)u)->host.ui_event(e);};
    }
    overlay()=fgo_overlay_create(&od);
    if(overlay()&&h.master&&h.screens==1)fgo_overlay_set_menu_external(overlay(),1);
    if(overlay()&&h.master)frontend()=h.menu(platform(),"PORTABLE runtime, Vulkan");
    select(&od.initial,"session settings");volume=od.initial.volume;
    up_live=od.upscalers_available!=0;up[0]=od.initial.upscaler;up[1]=od.initial.upscaler_quality;up[2]=od.initial.upscaler_sharpness;
    if(overlay()&&od.initial.display_mode){display_mode=od.initial.display_mode;host.window(od.initial.display_mode);}
    char line[1400];snprintf(line,sizeof line,"%s; settings file=%s launcher config=%s invalid values=%u; render scale=%s fps overlay=%u volume=%u window=%u platform=%s; validation script steps=%zu",
        overlay()?"ready":"unavailable (allocation failed)",od.ini_path?od.ini_path:"(none: not saved)",od.cfg_path?od.cfg_path:"(none)",invalid,
        fgo_drs_mode_name(od.initial.render_scale_native),od.initial.fps_overlay,od.initial.volume,od.initial.display_mode,od.platform,(size_t)(overlay()?fgo_controls_steps(host.controls):0));
    summary=line;
}
~fgo_layer(){
    if(overlay()){host.show(nullptr,nullptr);fgo_overlay_destroy(overlay());overlay()=nullptr;}
    if(frontend()){fgo_frontend_destroy(frontend());frontend()=nullptr;}
}
uint32_t read32(uint64_t rva){uint32_t v=0;return host.read(0x140000000ull+rva,&v,4)?v:0;}
void draw_menu(uint64_t now,fgo_overlay_frame *frame){host.draw_menu(now,layers,target_valid?target.view_width:0,target_valid?target.view_height:0,frame);}
/* once per present, before it: statistics in, layers out (cheap when nothing is shown: no drawing, no device work) */
void present(uint64_t begin,uint64_t frequency){
    if(!overlay()){
        if(frontend()){   /* a backend without the overlay compositor: the PC screens are the game's own am2d windows */
            fgo_controls_script(host.controls);fgo_overlay_frame frame={};draw_menu(host.now(),&frame);}
        return;}
    fgo_controls_script(host.controls);
    if(!overlay())return;
    fgo_overlay_stats s={};s.now_ns=host.now();
    s.fps_cap=host.pace(&s.sim_passes);s.render_passes=host.presents();
    s.work_ms=last_end&&begin>last_end?(float)((double)(begin-last_end)*1000.0/(double)frequency):0.0f;
    s.render_w=target.frame_width;s.render_h=target.frame_height;
    /* the advanced counter, or the settings menu's Advanced page (its live resolution rows), read the renderer's state */
    measure=fgo_overlay_advanced_telemetry(overlay())!=0||fgo_overlay_menu_open(overlay());
    if(measure){
        s.internal_w=read32(0x1cb0a48);s.internal_h=read32(0x1cb0a4c);
        const uint32_t bits=read32(0x1c50ab8);float f;memcpy(&f,&bits,4);s.drs_scale=f>=0.05f&&f<=4.0f?f:0.0f;
        fgo_scale_state d={};host.scale(&d);s.vp3d_w=d.view_width;s.vp3d_h=d.view_height;s.taa=read32(0x1c152cc)!=0;
        s.drs_mode=d.mode;s.drs_branch=d.branch;s.drs_reason=d.reason;s.drs_used=d.used;s.drs_game=d.game;
        s.gpu_busy_ms=d.gpu_busy;s.gpu_span_ms=d.gpu_span;s.drs_target_fps=d.target_fps;
        uint32_t mode[2]={};if(host.mode(mode)){s.mode_main=mode[0];s.mode_sub=mode[1];s.mode_valid=1;}
    }
    fgo_overlay_frame frame={};fgo_overlay_present(overlay(),&s,target_valid?&target:nullptr,&frame);
    if(frontend())draw_menu(s.now_ns,&frame);
    /* FGO_OVERLAY_STATS_LOG=<seconds>: the counter's own lines (FPS, frame-time percentiles, GPU time, internal resolution, 3D scale)
       into the session log at that interval - the measurements of a benchmark, taken by the same code the player sees */
    if(every>0&&s.now_ns>=next_ns){next_ns=s.now_ns+(uint64_t)(every*1e9);char d[1500],line[1700];fgo_overlay_describe(overlay(),d,sizeof d);
        snprintf(line,sizeof line,"[perf] t=%lld present=%llu %s",(long long)host.date(),(unsigned long long)s.render_passes,d);host.report(line);}
    fgo_overlay_target seen={};
    if(!layers)return;   /* a backend without the compositor: the menu is the game's window, nothing to hand over */
    const fgo_status shown=host.show(&frame,&seen);
    if(shown==FGO_OK){target=seen;target_valid=true;}
    else if(shown==FGO_UNAVAILABLE&&frontend()&&host.screens==1&&fgo_overlay_menu_external(overlay())){
        /* the legacy OpenGL backend cannot composite layers, but the settings menu and the PC screens are the game's own am2d
           windows: the menu stays (its counter and virtual pointer, which would be invisible, are off) */
        layers=false;fgo_overlay_set_layers_available(overlay(),0);fgo_overlay_set_renderer(overlay(),"OpenGL");
        host.report("PC front end: drawn by the game's own windows; the settings menu is the game's option window (no overlay counter on this backend).");
        log("portable.overlay this graphics backend composites no layers: the settings menu is drawn as the game's am2d option window; "
            "the FPS counter and the virtual touch pointer are off");}
    else if(shown==FGO_UNAVAILABLE){ /* a backend that cannot draw it (the legacy OpenGL one): no invisible menu takes input */
        log("portable.overlay this graphics backend draws no overlay: menu, counter and pointer are off for the session; input goes to the game as before");
        fgo_overlay_destroy(overlay());overlay()=nullptr;
        if(frontend()&&host.screens==1){   /* the PC screens do not need it: they are the game's own am2d windows */
            host.report("PC front end: drawn by the game's own windows; the settings menu (overlay) is not available on this graphics backend.");
            fgo_frontend_set_settings_available(frontend(),0);
            log("portable.frontend kept without the overlay compositor: its screens are the game's am2d windows (FGO_PC_UI=am2d); no settings menu");}
        else if(frontend()){ /* no Master can be chosen without the menu: the session ends instead of waiting at the title for ever */
            fgo_frontend_destroy(frontend());frontend()=nullptr;host.quit();
            host.report("PC front end: this graphics backend cannot draw the main menu (Vulkan renderer needed); the game closes.");
            log("portable.frontend unavailable: no overlay compositor on this backend; quit requested");}}
}
void shown(uint64_t end){last_end=end;
    /* settings changed in the menu that need a restart are accepted once a session with them reaches a steady state */
    if(host.presents()==600&&!confirmed&&!ini.empty()){confirmed=true;
        fgo_settings_confirm(ini.c_str());log("portable.settings steady state at present 600: a pending restart trial (if any) is accepted");}}
void end(bool returned){
    if(!overlay())return;
    fgo_overlay_counters oc={};fgo_overlay_get_counters(overlay(),&oc);
    log("portable.overlay menu opened %llu times, %llu menu drawings, %llu counter drawings, %llu virtual touches (%llu moves), %llu pad frames held back, %llu saves (%llu failed)",
        (unsigned long long)oc.menu_opens,(unsigned long long)oc.menu_redraws,(unsigned long long)oc.fps_redraws,(unsigned long long)oc.touch_taps,(unsigned long long)oc.touch_moves,
        (unsigned long long)oc.pad_frames_held_back,(unsigned long long)oc.saves,(unsigned long long)oc.save_errors);
    if(!confirmed&&!ini.empty()&&returned)fgo_settings_clean_exit(ini.c_str());}
};
extern "C" {
fgo_layer *fgo_layer_create(const fgo_layer_host *h){return h?new fgo_layer(*h):nullptr;}
void fgo_layer_destroy(fgo_layer *l){delete l;}
void fgo_layer_started(const fgo_layer *l){if(l)const_cast<fgo_layer*>(l)->log("portable.overlay %s",l->summary.c_str());}
uint32_t fgo_layer_present(fgo_layer *l,uint64_t begin,uint64_t frequency){if(!l)return 0;l->present(begin,frequency);return l->measure;}
void fgo_layer_shown(fgo_layer *l,uint64_t end){if(l)l->shown(end);}
uint32_t fgo_layer_over(const fgo_layer *l){return !l||l->layers;}
void fgo_layer_end(const fgo_layer *l,uint32_t returned){if(l)const_cast<fgo_layer*>(l)->end(returned!=0);}
}
