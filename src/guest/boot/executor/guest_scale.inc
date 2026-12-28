/* The C++ version of guest_scale.h; without the Rust library (src/runtime-rs/src/guest/scale.rs), and in tests/scale_compare.
   Included where cpu_t and the memory macros are known (whole_boot.cpp). */
#include "guest_scale.h"
#include "../../../core/graphics.h"
#include "../../../runtime/drs/drs_controller.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
/* ---- the 3D scale: one owner per frame.
   RVA 693a40 has chosen this frame's scale in xmm6 (1.0 when the scene's render settings - table 0x141c510a0, first active
   slot of four - do not select automatic, the scene's fixed value when they set one, else its controller's result, RVA
   68df00) and calls RVA ba8b90 (return 690da8) before its own clamps (at least 32 / renderer config +0x570; 1.0 for capture
   and special render modes), the viewports and the passes. xmm6 is callee-saved, so the value set here is the one the rest
   of 693a40 uses: the single point where a mode decides. "dynamic" keeps the original's value; "native" sets 1.0; the
   portable modes set the controller's scale. A scene's own fixed value (branch 1) is always kept. Read only otherwise. */
namespace guest_scale_cxx {
static unsigned long long image_rva(u64 a){return a-GUEST_IMAGE_BASE<GUEST_IMAGE_SIZE?a-GUEST_IMAGE_BASE:a;}
}
struct fgo_scale {
fgo_scale_host host;
struct Decision {
    fgo_drs_state st{};bool configured=false;
    uint32_t mode=FGO_DRS_ORIGINAL,custom_fps=0,custom_min_pct=60,custom_max_pct=100;
    uint32_t branch=3;          /* the original's choice this frame: 0 scene setting off (1.0), 1 scene's fixed value, 2 its controller, 3 not seen */
    float game_scale=1.0f,used=1.0f,target_fps=60.0f,gpu_busy=0,gpu_span=0;
    u64 last_ns=0;float interval_ms=0;uint64_t seams=0,logged=0;
} d;
int quantise=-1,probe=-1;unsigned seen=0;u32 view_w=0,view_h=0;u64 site[16]={};bool main3d[16]={};
struct Seen{u64 caller;u32 w,h;};std::vector<Seen> views;std::vector<u8> before;u32 first_w=0;bool diffed=false;
explicit fgo_scale(const fgo_scale_host &h):host(h){}
void log(const char *format,...){char text[1000];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
/* The mode that decides. The original's controller is made for its 60 images a second (it lets the graphics card take 14.5 ms):
   above 60, where the setting leaves it to the original, the portable controller keeps the wanted rate instead. */
uint32_t rule(const fgo_scale_screen &at)const{return d.mode==FGO_DRS_ORIGINAL&&at.rate?(uint32_t)FGO_DRS_QUALITY:d.mode;}
void select(const fgo_scale_choice &s,const char *why){
    const uint32_t mode=s.mode<FGO_DRS_MODE_COUNT?s.mode:FGO_DRS_ORIGINAL;
    if(d.configured&&mode==d.mode&&(mode!=FGO_DRS_CUSTOM||(s.fps==d.custom_fps&&s.min_percent==d.custom_min_pct&&s.max_percent==d.custom_max_pct)))return;
    d.mode=mode;d.custom_fps=s.fps;d.custom_min_pct=s.min_percent;d.custom_max_pct=s.max_percent;d.configured=false;
    if(why)log("portable.render_scale %s (%s, pass %u)",fgo_drs_mode_name(mode),why,host.passes());
}
/* The game's own TAA switch: bit 1 of the post-process AA settings {flags, current-frame
   weight 0.04, sharpness 0.25} at [0x1cafe78]+0xd18, which the post-process initialisation (0xb99aa0 -> 0xbaaaf0) sets to
   flags 1 (TAA off); no scene of the measured routes sets the bit, and the -aa switch (0x1c152cc) alone does not run it.
   With the bit, the camera setup jitters the projection (0x6916a0: Halton 2,3, 8 phases), the 3D pass list draws the object
   velocity (0xba8c20) and the composite (0xb9f7b0) runs temporal_aa_f (0xb9da50) on the 3D region of the frame.
   A temporal upscaler (FGO_VK_UPSCALER, on Vulkan) sets it, and so does FGO_TAA=native (the TAA setting) unless
   FGO_TAA_SWITCH=0; otherwise the game's value is left as it is. */
int want=-1,base=-1;u64 seen_pp=0;u32 taa_logged=0,req_seen=0;bool forced=false;
void taa_switch(){
    /* V0.3.1 made FGO_TAA=native need FGO_TAA_SWITCH=1 because the game's TAA under a 3D scale below 1 drew a white band on
       the Steam Deck. V0.3.2 found its cause (a fractional 3D region: the scale is now put on the frame's grid in
       portable_drs_seam), so the TAA setting runs the TAA again; FGO_TAA_SWITCH=0 keeps the earlier behaviour */
    if(want<0){const char *v=getenv("FGO_TAA");if(!v)v=getenv("FGO_AA");const char *sw=getenv("FGO_TAA_SWITCH");
        want=v&&(!strcmp(v,"1")||!strcmp(v,"native")||!strcmp(v,"on")||!strcmp(v,"true"))&&!(sw&&!strcmp(sw,"0"));
        /* a temporal upscaler reads the TAA path's jitter, velocity and depth: it needs the switch too, where the renderer
           offers one (Vulkan; under OpenGL the setting changes nothing) */
        base=want;
        const char *u=getenv("FGO_VK_UPSCALER");fgo_temporal_status ts;fgo_temporal_latest(&ts);
        if(u&&(!strcmp(u,"fsr2")||!strcmp(u,"dlss")||!strcmp(u,"fsr"))&&(ts.available&14))want=1;}
    /* V0.3.2: a live upscaler choice from the menu (fgo_temporal_request) sets the bit for a temporal upscaler the renderer
       offers, and gives it back to the TAA setting when the upscaler is turned off */
    {fgo_temporal_request r;fgo_temporal_request_latest(&r);
     if(r.generation&&r.generation!=req_seen){req_seen=r.generation;fgo_temporal_status ts;fgo_temporal_latest(&ts);
        const u32 bit=r.upscaler==2?2u:r.upscaler==3?4u:r.upscaler==4?8u:0u;
        want=(bit&&(ts.available&bit))?1:base;
        log("portable.taa: live upscaler request %u (upscaler %u): the TAA bit is %s",r.generation,r.upscaler,want?"set":"left to the TAA setting");}}
    const u64 pp=M64(GUEST_IMAGE_BASE+0x1cafe78);if(!pp)return;
    const u32 flags=(u32)M8(pp+0xd18);
    if(pp!=seen_pp&&taa_logged<8){++taa_logged;seen_pp=pp;u32 w=(u32)M32(pp+0xd1c),sh=(u32)M32(pp+0xd20);float wf,shf;memcpy(&wf,&w,4);memcpy(&shf,&sh,4);
        log("portable.taa: post-process AA settings at %llx: flags %x (TAA %s by the game), current-frame weight %g, sharpness %g; %s",
              (unsigned long long)pp,flags,flags&2?"on":"off",(double)wf,(double)shf,want?"the TAA bit is set (a temporal upscaler, or the TAA setting FGO_TAA=native)":"left to the game");}
    if(want&&!(flags&2)){M8(pp+0xd18)=(u8)(flags|2);forced=true;}
    else if(!want&&forced&&(flags&2)){M8(pp+0xd18)=(u8)(flags&~2u);forced=false;} /* only a bit this runner set */
}
/* A temporal upscaler's quality preset (FGO_UPSCALER_QUALITY with FGO_VK_UPSCALER=fsr2|dlss): the 3D scale at the SDKs'
   published ratios (native 1, quality 1/1.5, balanced 1/1.7, performance 1/2, ultra performance 1/3), applied where the
   scene does not fix its own value; "follow" (or unset) keeps the 3D render scale setting (fixed or dynamic). 0 = none. */
/* V0.3.2: the preset is the one the renderer reports for its ready backend (fgo_temporal_status: the start-up choice or a live
   one from the menu), and the SDK's own recommended render size when the backend has one (DLSS's optimal settings, e.g.
   Balanced at 3840x2160 = 2227x1253, DLAA = native). The scale applies only while that backend is ready. */
float upscaler_logged=-1;
float upscaler_scale(){
    static const float ratio[6]={0.0f,1.0f,1.0f/1.5f,1.0f/1.7f,0.5f,1.0f/3.0f};
    fgo_temporal_status ts;fgo_temporal_latest(&ts);
    if(ts.state!=1||!ts.kind||!ts.quality||ts.quality>5)return 0;
    const float v=ts.optimal_scale>0.0f&&ts.optimal_scale<=1.0f?ts.optimal_scale:ratio[ts.quality];
    if(v!=upscaler_logged){upscaler_logged=v;log("portable.upscaler: %s, preset %u: 3D scale %.4f of the output in every scene without its own value (%s)",ts.label,ts.quality,(double)v,
                                   ts.optimal_scale>0.0f?"the SDK's optimal render size":"the published ratio");}
    return v;
}
/* QA (V0.3.2 live switching): FGO_UPSCALER_SCHEDULE="pass:upscaler:quality[:sharpness];..." makes the same live request the
   in-game menu makes (fgo_temporal_request_set, the settings' numbers: upscaler 0 off / 2 FSR 2 / 3 DLSS / 4 FSR SDK,
   quality 0..5) when the game's pass counter reaches each pass: a scripted Native -> DLSS -> DLAA -> FSR 2 -> Native run */
struct Step{u32 pass,up,q,sh;};std::vector<Step> steps;size_t next=0;bool parsed=false;
void upscaler_schedule(){
    if(!parsed){parsed=true;const char *v=getenv("FGO_UPSCALER_SCHEDULE");
        for(const char *c=v;c&&*c;){Step st{0,0,0,0};int n=0;
            if(sscanf(c,"%u:%u:%u:%u%n",&st.pass,&st.up,&st.q,&st.sh,&n)==4||(st.sh=0,sscanf(c,"%u:%u:%u%n",&st.pass,&st.up,&st.q,&n)==3))steps.push_back(st);
            const char *e=strchr(c,';');c=e?e+1:nullptr;}
        if(!steps.empty())log("portable.upscaler schedule (QA): %zu live requests",steps.size());}
    if(next>=steps.size())return;
    const u32 pass=host.passes();
    while(next<steps.size()&&pass>=steps[next].pass){const Step &st=steps[next++];host.request(st.up,st.q,st.sh);
        log("portable.upscaler schedule: live request upscaler %u quality %u sharpness %u at pass %u",st.up,st.q,st.sh,pass);}
}
void frame(cpu_t *s,const fgo_scale_screen &at){
    upscaler_schedule();
    taa_switch();
    const uint32_t mode=rule(at);
    if(!d.configured){
        const float frame_target=at.rate?(float)at.rate:60.0f;
        d.target_fps=mode==FGO_DRS_CUSTOM&&d.custom_fps?(float)d.custom_fps:frame_target;
        fgo_drs_config c;fgo_drs_config_for(mode,d.target_fps,d.custom_min_pct/100.0f,d.custom_max_pct/100.0f,&c);
        const float keep=d.st.scale>0&&d.seams?d.st.scale:c.max_scale;fgo_drs_init(&d.st,&c);
        if(keep>=c.min_scale&&keep<=c.max_scale)d.st.scale=keep; /* a mode change keeps the picture where it is */
        d.configured=true;
        log("portable.drs mode %s: %s; frame target %.0f FPS, GPU target %.2f ms, scale %.3f..%.3f",fgo_drs_mode_name(mode),
              mode==FGO_DRS_ORIGINAL?"the original decides (its controller only where the scene's render settings select it, 1.0 elsewhere)":
              mode==FGO_DRS_NATIVE?"1.0 in every scene without a fixed scene value":"the portable controller decides from the GPU busy time",
              d.target_fps,1000.0f/d.target_fps*c.gpu_share,c.min_scale,c.max_scale);}
    const u64 now=host.now_ns();
    if(d.last_ns){d.interval_ms=(float)((double)(now-d.last_ns)/1e6);if(d.interval_ms>500.0f)fgo_drs_reset_history(&d.st);} /* loading, menus */
    d.last_ns=now;++d.seams;
    u32 slot=3;for(u32 i=0;i<4;++i)if(M32(GUEST_IMAGE_BASE+0x1c510a0+8*i)&1){slot=i;break;}
    const u32 flags=M32(GUEST_IMAGE_BASE+0x1c510a0+8*slot),vbits=M32(GUEST_IMAGE_BASE+0x1c510a4+8*slot);float value;memcpy(&value,&vbits,4);
    const u32 branch=!(flags&2)?0u:value>0?1u:2u;
    const u32 gbits=R32(0x1380);float game;memcpy(&game,&gbits,4);
    if(branch!=d.branch){
        log("portable.drs scene setting: %s (slot %u flags %x value %g; game scale %.3f) pass %u",branch==0?"off (1.0)":branch==1?"fixed value":"automatic (the original's controller)",
              slot,flags,(double)value,(double)game,host.passes());
        if(d.branch!=3)fgo_drs_reset_history(&d.st);d.branch=branch;}
    d.game_scale=game;
    float busy=0,span=0;const uint64_t seq=fgo_gpu_frame_latest(&busy,&span);if(seq){d.gpu_busy=busy;d.gpu_span=span;}
    float use=game;
    if(branch!=1){
        if(mode==FGO_DRS_NATIVE)use=1.0f;
        else if(mode>=FGO_DRS_QUALITY)use=fgo_drs_step(&d.st,seq,busy,d.interval_ms);}
    /* the preset's scale only while the renderer's upscaler is ready: unavailable (a DLSS choice on another GPU) or stopped,
       the 3D render scale setting applies again */
    {const float us=branch!=1?upscaler_scale():0.0f;if(us>0)use=us;}
    /* V0.3.2 white band: the game sizes its 3D region by truncating scale x size in
       some passes and samples it at scale x size in others (the TAA reads its current colour at uv * g_resolution_scale).
       When scale x height is not an integer (0.65f x 720 = 467.99997) one row is sampled that no pass wrote, and on RADV its
       stale contents went through the TAA and the glare as a white band. The scale is therefore put on the frame's own grid
       (gcd(width, height): 16:9 frames step 1/80 at 720p, 1/120 at 1080p, 1/240 at 4K) plus a small margin, so truncation
       and rounding give the same whole region in both axes. This applies to every scale below 1, the original controller's
       too (its 2/3 gives 853.33 columns at 720p) and a scene's fixed value; the change is under one grid step. A scale of 1
       is left as it is; FGO_DRS_EXACT_SCALE=0 (diagnostic) writes the unquantised value. */
    {if(quantise<0)quantise=[]()->int{const char *v=getenv("FGO_DRS_EXACT_SCALE");return !(v&&!strcmp(v,"0"));}();
     if(quantise>0&&use>0.0f&&use<0.9995f&&at.width&&at.height){
        u32 a=at.width,b=at.height;while(b){const u32 t=a%b;a=b;b=t;}const float g=(float)a;   /* grid: 1/g of the frame */
        const float q=(floorf(use*g+0.5f)+0.01f)/g;
        if(q>0.0f&&q<1.0f)use=q;}}
    if(use!=game){u32 b;memcpy(&b,&use,4);R32(0x1380)=b;R32(0x1384)=0;R32(0x1388)=0;R32(0x138c)=0;}
    if(fabsf(use-d.used)>0.0005f&&d.logged<600){++d.logged;
        log("portable.drs scale %.3f -> %.3f (%s) gpu busy %.2f ms avg %.2f span %.2f interval %.2f target %.2f; game %.3f pass %u",(double)d.used,(double)use,
              fgo_drs_reason_name(d.st.reason),(double)busy,(double)d.st.gpu_ms_avg,(double)span,(double)d.interval_ms,
              (double)(1000.0f/d.st.cfg.target_fps*d.st.cfg.gpu_share),(double)game,host.passes());}
    d.used=use;
}
/* The original's dynamic 3D resolution: the render camera
       function (RVA 693a40) calls its controller (RVA 68df00: rdx measured GPU frame time, r8 the 14.5 ms target of RVA
       6913e0) and scales the 3D passes by the returned factor, between 2/3 and 1 of the internal size (2/3 at once when
       the measurement exceeds 16 ms). It is reached only in the scenes whose render settings select it (portable_drs_seam).
       Every mode other than "dynamic" (the original) answers that one call, from that one site (return RVA 693f16), so the
       original controller never runs beside the portable decision; the seam then sets the frame's scale. */
uint32_t controller(cpu_t *s,const fgo_scale_screen &at){
    using guest_scale_cxx::image_rva;
        /* read-only: what the controller is given (bounded): the GPU frame time (rdx, ns) and the target (r8, ns) */
        {if(seen<8||!(seen%600))
            log("portable.drs controller input gpu_ns=%llu target_ns=%llu call=%u return=%llx",(unsigned long long)R64(RDX),(unsigned long long)R64(R8_),seen,image_rva(M64(R64(RSP))));++seen;}

        /* the mode comes from FGO_RENDER_SCALE or the in-game settings ("3D render scale"), and may change while the game runs */
        if(rule(at)!=FGO_DRS_ORIGINAL&&M64(R64(RSP))==GUEST_IMAGE_BASE+0x693f16){
            const float v=rule(at)==FGO_DRS_NATIVE?1.0f:d.used;u32 b;memcpy(&b,&v,4);
            R128(0x1200)=0;R32(0x1200)=b; /* xmm0 */
            R64(RSP)+=8;return 1;}
        return 0;
}
/* FGO_VIEWPORT_PROBE=1 (diagnostic, read only): the renderer's viewport function (guest RVA c1c8f0, edx/r8d/r9d/[rsp+28] =
   x/y/width/height) logs every new caller / size pair, to find where the 3D passes' scaled viewport is computed. */
void viewport(cpu_t *s,uint32_t measure){
    using guest_scale_cxx::image_rva;
        if(measure){const u64 caller=M64(R64(RSP));
            /* the few call sites repeat every frame: their classification is cached instead of searched per call */
            bool known=false,is3d=false;
            for(unsigned i=0;i<16&&site[i];++i)if(site[i]==caller){known=true;is3d=main3d[i];break;}
            if(!known){is3d=host.function(caller)==0xb964d0;for(unsigned i=0;i<16;++i)if(!site[i]){site[i]=caller;main3d[i]=is3d;break;}}
            if(is3d){view_w=R32(R9_);view_h=(u32)M32(R64(RSP)+0x28);}}
        if(probe<0)probe=[]()->int{const char *e=getenv("FGO_VIEWPORT_PROBE");return e&&!strcmp(e,"1");}();
        
        if(probe>0&&views.size()<512){const u64 caller=M64(R64(RSP));const u32 w=R32(R9_),h=(u32)M32(R64(RSP)+0x28);
            bool known=false;for(const Seen &k:views)if(k.caller==caller&&k.w==w&&k.h==h){known=true;break;}
            if(!known&&(views.push_back({caller,w,h}),true))log("portable.viewport_probe caller=%llx fn=%x x=%u y=%u w=%u h=%u pass=%u",image_rva(caller),host.function(caller),R32(RDX),R32(R8_),w,h,host.passes());
            /* the first 3D-pass viewport (function RVA b964d0) and the first time its width changes: the guest's global data
               (RVA 1b00000..1d00000) is compared between the two moments and every changed 32-bit value is logged */
            
            if(host.function(caller)==0xb964d0&&!diffed){const u8 *g=(const u8*)(GUEST_IMAGE_BASE+0x1b00000);const size_t n=0x200000;
                if(before.empty()){before.assign(g,g+n);first_w=w;}
                else if(w!=first_w){diffed=true;unsigned logged=0;
                    for(size_t o=0;o+4<=n&&logged<300;o+=4){u32 a,b;memcpy(&a,&before[o],4);memcpy(&b,g+o,4);if(a==b)continue;float fa,fb;memcpy(&fa,&a,4);memcpy(&fb,&b,4);
                        const bool scale_like=(fa>=0.05f&&fa<=4.0f)||(fb>=0.05f&&fb<=4.0f),size_like=a==w||b==w||a==first_w||b==first_w||a==720||b==480;
                        if(!scale_like&&!size_like)continue;
                        log("portable.viewport_probe.diff rva=%llx old=%08x new=%08x float %g -> %g",(unsigned long long)(0x1b00000+o),a,b,fa,fb);++logged;}}}}
    }
};
extern "C" fgo_scale *fgo_scale_create(const fgo_scale_host *host){return new fgo_scale(*host);}
extern "C" void fgo_scale_destroy(fgo_scale *w){delete w;}
extern "C" void fgo_scale_select(fgo_scale *w,const fgo_scale_choice *choice,const char *why){w->select(*choice,why);}
extern "C" void fgo_scale_frame(fgo_scale *w,void *cpu,const fgo_scale_screen *at){w->frame((cpu_t*)cpu,*at);}
extern "C" uint32_t fgo_scale_controller(fgo_scale *w,void *cpu,const fgo_scale_screen *at){return w->controller((cpu_t*)cpu,*at);}
extern "C" void fgo_scale_viewport(fgo_scale *w,void *cpu,uint32_t measure){w->viewport((cpu_t*)cpu,measure);}
extern "C" void fgo_scale_get(const fgo_scale *w,const fgo_scale_screen *at,fgo_scale_state *out){
    const auto &d=w->d;*out={w->rule(*at),d.st.reason,d.branch,d.used,d.game_scale,d.target_fps,d.gpu_busy,d.gpu_span,w->view_w,w->view_h};}
