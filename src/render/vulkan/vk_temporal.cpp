/* Vulkan renderer: the game's temporal reconstruction stage, and a temporal upscaler in it.
 * src/runtime-rs/src/vulkan/temporal.rs and upscale.rs are the Rust version.
 *
 * The game runs its own TAA (shader temporal_aa_f) as one full-target draw after the 3D passes: it reads the 3D colour at
 * uv * g_resolution_scale (the 3D region of full-size targets), the previous TAA output (history), the linear depth and the
 * object velocity, and writes the full-size target that post-processing and the HUD / am2d UI are then drawn on. That draw
 * is the integration point of a temporal upscaler: its inputs are the game's own, its output is what later passes expect.
 *
 * Programs are recognised when they link, from their GLSL (the image's sources, which name every resource), never from a
 * GL name or a draw order. A role is assigned only when all of its interface names are present; the TAA program is replaced
 * only when, in addition, its full source matches a revision measured in this game (kTaaRevisions): another revision is
 * reported and left to the game. The other roles are read-only observers that provide the frame's jitter, camera and depth
 * conventions.
 *
 * FGO_VK_TEMPORAL_LOG=<every> (diagnostic): one row per sampled frame in <run>/temporal-inputs.tsv (bound textures, formats,
 * sizes, the TAA constants, the jitter read from the velocity pass's uniform block, the depth resolve's constants, the draws
 * after the TAA), and the fragment sources of the programs drawn after the TAA in <run>/temporal-shaders/ (private run
 * output: game shader text, never committed). */
#include "vk_gl.h"
#include "vk_upscale.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
namespace fgovk {
enum : uint8_t { TR_NONE=0, TR_TAA=1, TR_VELOCITY=2, TR_VELOCITY_CAMERA=3, TR_LINEAR_DEPTH=4, TR_COMPOSITE=5, TR_FRAME_COPY=6 };
static const char *const temporal_role_name[]={"none","temporal_aa_f","velocity_v","velocity_camera_f","sao_resolve_depth_f","the final composite (tone map, LUT)","the frame copy"};
/* full-source FNV-1a 64 of the temporal_aa_f fragment stage as the image links it (the run's shaders/8b30_<hash>.glsl) */
static const uint64_t kTaaRevisions[]={0x47a5f46a31f57641ull};
/* the same for the final composite's fragment variants (frame + glare + diffusion, tone map, LUT) */
static const uint64_t kCompositeRevisions[]={0x11e2617e7fed2b9dull,0x5d2c80edd373ddc4ull};
/* the plain copy that brings the composite's region to the frame (its texture coordinates span the 3D region) */
static const uint64_t kFrameCopyRevisions[]={0xc8094f4c3dd06320ull};

static std::string_view temporal_text(const Span<char> &s){return {s.data,s.size()};}
static uint64_t temporal_fnv(std::string_view s){uint64_t h=0xcbf29ce484222325ULL;for(unsigned char c:s){h^=c;h*=0x100000001b3ULL;}return h;}
static bool temporal_has_all(std::string_view s,std::initializer_list<const char*> names){for(const char *n:names)if(s.find(n)==std::string::npos)return false;return true;}

struct TemporalTex { uint32_t name=0,levels=0,w=0,h=0; int32_t format=0; };
struct TemporalState {
    uint64_t log_every=0,log_from=0,rows=0; FILE *file=nullptr; bool any_revision=false;
    std::unordered_set<uint64_t> shaders_written;
    /* the current frame */
    uint32_t taa_draws=0,vel_draws=0,cam_draws=0,depth_draws=0,taa_draw_index=0,taa_pass=0,after_taa=0;
    float taa_c[20]={},cam_c[24]={},depth_c[4]={},jitter[4]={},depth_mod=0; int jitter_src=0; /* 0 none, 1 host-visible block, 2 not readable */
    int32_t taa_vp[4]={},depth_vp[4]={},vel_vp[4]={},cam_vp[4]={}; int64_t cam_area=0;
    uint32_t composite_draws=0,composite_target=0; int32_t composite_vp[4]={}; bool composite_mixed=false; std::string composite_list; /* the frame's final composite */
    struct TemporalUpscale *up=nullptr; /* the reconstruction that replaces the TAA draw (FGO_VK_UPSCALER) */
    TemporalTex taa_in[4],taa_out,depth_in,depth_out,vel_out;
    std::string after_programs,taa_targets; uint32_t after_listed=0; bool taa_blend=false,taa_scissor=false;
    bool sampling=false;
};
static TemporalState *temporal_state(GLExec *e){
    if(!e->temporal){TemporalState *t=new TemporalState();e->temporal=t;
        const char *v=getenv("FGO_VK_TEMPORAL_LOG");long n=v?strtol(v,nullptr,10):0;t->log_every=n>0&&n<=100000?(uint64_t)n:0;
        const char *lf=getenv("FGO_VK_TEMPORAL_LOG_FROM");t->log_from=lf?strtoull(lf,nullptr,10):0;
        const char *a=getenv("FGO_VK_TEMPORAL_ANY_REVISION");t->any_revision=a&&*a=='1';}
    return e->temporal;
}
static void temporal_upscale_free(GLExec *e,TemporalState *t);
static void temporal_free(GLExec *e){if(!e->temporal)return;temporal_upscale_free(e,e->temporal);if(e->temporal->file)fclose(e->temporal->file);delete e->temporal;e->temporal=nullptr;}

/* at link: the program's role in the temporal stage (or none) */
static void temporal_classify(GLExec *e,Program *p){
    p->temporal_role=TR_NONE;p->temporal_hash=0;p->temporal_known=false;p->fs_hash=0;
    const Shader *vs=nullptr,*fs=nullptr;
    for(const Shader *s:p->attached){if(s->type==GL_VERTEX_SHADER)vs=s;else if(s->type==GL_FRAGMENT_SHADER)fs=s;}
    const std::string_view vt=vs?temporal_text(vs->source):std::string_view(),ft=fs?temporal_text(fs->source):std::string_view();
    if(fs)p->fs_hash=temporal_fnv(ft);
    uint8_t role=TR_NONE;uint64_t hash=0;
    if(fs&&temporal_has_all(ft,{"g_current_sampler","g_prev_sampler","g_linear_depth_sampler","g_velocity_sampler","g_prev_proj_from_proj_row0","g_history_resolution_scale","g_constants"})){role=TR_TAA;hash=p->fs_hash;}
    else if(vs&&temporal_has_all(vt,{"g_transform_prev","g_jitter","a_position1","a_position0"})){role=TR_VELOCITY;hash=temporal_fnv(vt);}
    else if(fs&&temporal_has_all(ft,{"g_view_from_w_div_proj","calculate_prev_projection","g_fconstants"})){role=TR_VELOCITY_CAMERA;hash=p->fs_hash;}
    else if(fs&&temporal_has_all(ft,{"result_linear_depth","g_linear_z_params","g_depth_sampler"})){role=TR_LINEAR_DEPTH;hash=p->fs_hash;}
    else if(fs&&temporal_has_all(ft,{"g_frame_sampler","g_glare_sampler","g_diffusion_sampler","g_lut_sampler0"})){role=TR_COMPOSITE;hash=p->fs_hash;}
    else if(fs&&temporal_has_all(ft,{"g_color_sampler","result = texture(g_color_sampler, frg.texcoord);"})){
        bool known=e->temporal&&e->temporal->any_revision;for(uint64_t k:kFrameCopyRevisions)known|=k==p->fs_hash;
        if(known){role=TR_FRAME_COPY;hash=p->fs_hash;}}
    if(!role&&fs&&ft.find("g_frame_sampler")!=std::string_view::npos&&ft.find("g_glare_sampler")!=std::string_view::npos){
        char m[160];snprintf(m,sizeof m,"temporal: program %u has a composite-like fragment stage %016llx without every composite name",p->name,(unsigned long long)p->fs_hash);fgo_log(e->log,1,m);}
    if(!role)return;
    TemporalState *t=temporal_state(e);
    p->temporal_role=role;p->temporal_hash=hash;
    if(role==TR_TAA){for(uint64_t k:kTaaRevisions)if(k==hash)p->temporal_known=true;if(t->any_revision)p->temporal_known=true;}
    else if(role==TR_COMPOSITE){for(uint64_t k:kCompositeRevisions)if(k==hash)p->temporal_known=true;if(t->any_revision)p->temporal_known=true;}
    else if(role==TR_FRAME_COPY)p->temporal_known=true; /* only a pinned revision gets the role */
    else p->temporal_known=true;
    char m[200];snprintf(m,sizeof m,"temporal: program %u is %s (source %016llx%s)",p->name,temporal_role_name[role],(unsigned long long)hash,
                         role==TR_TAA||role==TR_COMPOSITE?(p->temporal_known?", a measured revision":", an UNKNOWN revision: left to the game"):"");
    fgo_log(e->log,(role==TR_TAA||role==TR_COMPOSITE)&&!p->temporal_known?2:1,m);
}

/* default-block uniform floats (vec4 arrays) of a program as the guest last set them */
static uint32_t temporal_uniform(const Program *p,const char *name,float *out,uint32_t max){
    UniformDest d;uint32_t count=0,n=0;if(!program_uniform_place(p,name,&d,&count))return 0;
    const uint8_t *b=p->block[d.stage];const uint32_t size=p->block_size[d.stage],stride=d.array_stride?d.array_stride:d.components*4;
    for(uint32_t i=0;i<count;++i)for(uint32_t c=0;c<d.components;++c){if(n>=max)return n;const uint32_t off=d.offset+i*stride+c*4;if(off+4>size)return n;memcpy(&out[n++],b+off,4);}
    return n;
}
static TemporalTex temporal_tex(GLExec *e,uint32_t name){TemporalTex r;r.name=name;Texture *t=name?tex_get(e,name):nullptr;
    if(t&&t->allocated){r.format=(int32_t)t->format;r.w=t->width;r.h=t->height;r.levels=t->levels;}return r;}
/* the draw framebuffer's colour attachments as name list "a/b/..." */
static std::string temporal_targets(GLExec *e){
    uint32_t names[8],n=0;if(!e->s.draw_fb)return "fb0";if(!framebuffer_colors(e,e->s.draw_fb,names,&n))return "?";
    std::string r;for(uint32_t k=0;k<n&&k<8;++k){char b[16];snprintf(b,sizeof b,"%s%u",k?"/":"",names[k]);r+=b;}
    return r;
}
static uint32_t temporal_draw_target(GLExec *e){uint32_t names[8],n=0;return e->s.draw_fb&&framebuffer_colors(e,e->s.draw_fb,names,&n)?names[0]:0;}
static bool temporal_sampled(GLExec *e,TemporalState *t){return t->log_every&&!e->capture_dir.empty()&&e->presents+1>=t->log_from&&(e->presents+1)%t->log_every==0&&t->rows<4000;}

/* every draw of a program with a role, and the draws after the TAA (observation only) */
static void temporal_note_draw(GLExec *e,Program *p){
    TemporalState *t=e->temporal;if(!t)return;
    if(t->taa_draws&&p->temporal_role!=TR_TAA){++t->after_taa;
        if(temporal_sampled(e,t)&&t->after_listed<64){
            /* program:fragment hash:draw target>units 0..5 (texture names): the dependency graph after the TAA */
            char b[200];int n=snprintf(b,sizeof b,"%s%u:%016llx:%u@%d,%d,%d,%d>",t->after_listed?",":"",p->name,(unsigned long long)p->fs_hash,temporal_draw_target(e),
                                       e->s.viewport[0],e->s.viewport[1],e->s.viewport[2],e->s.viewport[3]);
            for(uint32_t k=0;k<6&&n>0&&n<(int)sizeof b-16;++k)n+=snprintf(b+n,sizeof b-n,"%s%u",k?"/":"",e->s.unit_tex[k][1]);
            t->after_programs+=b;++t->after_listed;
            if(t->shaders_written.size()<96&&t->shaders_written.insert(p->fs_hash).second){
                std::string dir=e->capture_dir+"/temporal-shaders";fgo_host_mkdir(dir.c_str());
                for(const Shader *s:p->attached)if(s->type==GL_FRAGMENT_SHADER){char path[1400];snprintf(path,sizeof path,"%s/8b30_%016llx.glsl",dir.c_str(),(unsigned long long)p->fs_hash);
                    if(FILE *f=fopen(path,"wb")){fwrite(s->source.data,1,s->source.size(),f);fclose(f);}}}}}
    switch(p->temporal_role){
    case TR_TAA:
        ++t->taa_draws;t->taa_draw_index=(uint32_t)e->draws_frame;t->taa_pass=e->frame_pass;memcpy(t->taa_vp,e->s.viewport,sizeof t->taa_vp);
        temporal_uniform(p,"g_constants",t->taa_c,20);
        for(uint32_t k=0;k<4;++k)t->taa_in[k]=temporal_tex(e,e->s.unit_tex[k][1]);
        t->taa_out=temporal_tex(e,temporal_draw_target(e));t->taa_targets=temporal_targets(e);
        t->taa_blend=e->s.blend[0].enable;t->taa_scissor=e->s.scissor_test;break;
    case TR_VELOCITY:
        if(!t->vel_draws++){memcpy(t->vel_vp,e->s.viewport,sizeof t->vel_vp);t->vel_out=temporal_tex(e,temporal_draw_target(e));
            /* g_jitter: std140 block binding 0, after g_transform[4] and g_transform_prev[4] (offset 128) */
            BufRef r;bool ok=false;
            if(e->s.ubo_unified&&e->s.ubo_address[0].address)ok=by_address(e,e->s.ubo_address[0].address,e->s.ubo_address[0].length,&r);
            else if(e->s.ubo[0].buffer)ok=by_name(e,e->s.ubo[0].buffer,e->s.ubo[0].offset,&r);
            if(ok&&r.b&&r.b->host_visible&&r.size>=160){const float *f=(const float*)((const uint8_t*)r.b->mem.mapped+r.offset);memcpy(t->jitter,f+32,16);t->depth_mod=f[36];t->jitter_src=1;}
            else t->jitter_src=2;}
        break;
    case TR_VELOCITY_CAMERA:{ /* the camera of the frame's largest 3D view (the main camera; cut-in panes are narrower) */
        const int64_t area=(int64_t)e->s.viewport[2]*e->s.viewport[3];
        if(!t->cam_draws++||area>=t->cam_area){temporal_uniform(p,"g_fconstants",t->cam_c,24);t->cam_area=area;memcpy(t->cam_vp,e->s.viewport,sizeof t->cam_vp);}
        break;}
    case TR_COMPOSITE:{const uint32_t tg=temporal_draw_target(e);
        if(t->composite_draws&&(tg!=t->composite_target||memcmp(t->composite_vp,e->s.viewport,sizeof t->composite_vp)))t->composite_mixed=true;
        if(t->composite_list.size()<200){char b[64];snprintf(b,sizeof b," %u:%016llx>%u@%dx%d",p->name,(unsigned long long)p->fs_hash,tg,e->s.viewport[2],e->s.viewport[3]);t->composite_list+=b;}
        ++t->composite_draws;t->composite_target=tg;memcpy(t->composite_vp,e->s.viewport,sizeof t->composite_vp);break;}
    case TR_LINEAR_DEPTH:
        if(!t->depth_draws++){temporal_uniform(p,"g_constants",t->depth_c,4);t->depth_in=temporal_tex(e,e->s.unit_tex[0][1]);t->depth_out=temporal_tex(e,temporal_draw_target(e));memcpy(t->depth_vp,e->s.viewport,sizeof t->depth_vp);}
        break;
    default:break;}
}
static void temporal_tex_cols(FILE *f,const TemporalTex &x){fprintf(f,"\t%u:%d:%ux%u:%u",x.name,x.format,x.w,x.h,x.levels);}
/* at present: the sampled frame's row, then the per-frame state is cleared */
static void temporal_upscale_present(GLExec *e,TemporalState *t);
static void temporal_present(GLExec *e){
    TemporalState *t=e->temporal;if(!t)return;
    temporal_upscale_present(e,t);
    if(temporal_sampled(e,t)&&(t->taa_draws||t->vel_draws||t->depth_draws)){
        if(!t->file){t->file=fopen((e->capture_dir+"/temporal-inputs.tsv").c_str(),"wb");
            if(t->file)fputs("present\ttaa_draws\ttaa_draw_index\ttaa_pass\tdraws_frame\tdraws_after_taa\tvel_draws\tcam_draws\tdepth_draws\ttaa_viewport\tvel_viewport\tdepth_viewport"
                             "\ttaa_current\ttaa_prev\ttaa_linear_depth\ttaa_velocity\ttaa_output\tdepth_source\tdepth_output\tvel_output"
                             "\ttaa_targets\ttaa_blend\ttaa_scissor\tjitter_src\tjitter_cur_x\tjitter_cur_y\tjitter_prev_x\tjitter_prev_y\tdepth_modifier\ttaa_constants\tcam_constants\tdepth_constants\tafter_taa_programs\n",t->file);}
        if(FILE *f=t->file){
            fprintf(f,"%llu\t%u\t%u\t%u\t%llu\t%u\t%u\t%u\t%u\t%d,%d,%d,%d\t%d,%d,%d,%d\t%d,%d,%d,%d",(unsigned long long)(e->presents+1),t->taa_draws,t->taa_draw_index,t->taa_pass,
                    (unsigned long long)e->draws_frame,t->after_taa,t->vel_draws,t->cam_draws,t->depth_draws,t->taa_vp[0],t->taa_vp[1],t->taa_vp[2],t->taa_vp[3],
                    t->vel_vp[0],t->vel_vp[1],t->vel_vp[2],t->vel_vp[3],t->depth_vp[0],t->depth_vp[1],t->depth_vp[2],t->depth_vp[3]);
            for(auto &x:t->taa_in)temporal_tex_cols(f,x);temporal_tex_cols(f,t->taa_out);temporal_tex_cols(f,t->depth_in);temporal_tex_cols(f,t->depth_out);temporal_tex_cols(f,t->vel_out);
            fprintf(f,"\t%s\t%d\t%d\t%d\t%.9g\t%.9g\t%.9g\t%.9g\t%.9g\t",t->taa_targets.c_str(),(int)t->taa_blend,(int)t->taa_scissor,t->jitter_src,t->jitter[0],t->jitter[1],t->jitter[2],t->jitter[3],t->depth_mod);
            for(int i=0;i<20;++i)fprintf(f,"%s%.9g",i?",":"",t->taa_c[i]);fputc('\t',f);
            for(int i=0;i<24;++i)fprintf(f,"%s%.9g",i?",":"",t->cam_c[i]);fputc('\t',f);
            for(int i=0;i<4;++i)fprintf(f,"%s%.9g",i?",":"",t->depth_c[i]);
            fprintf(f,"\t%s\n",t->after_programs.empty()?"-":t->after_programs.c_str());
            if(++t->rows%16==0)fflush(f);}
    }
    t->taa_draws=t->vel_draws=t->cam_draws=t->depth_draws=t->after_taa=t->after_listed=0;t->cam_area=0;t->composite_draws=0;t->composite_target=0;t->composite_mixed=false;t->composite_list.clear();t->after_programs.clear();t->jitter_src=0;
}
/* Vulkan renderer: a temporal upscaler in the game's frame (vk_upscale.h).
 *
 * FGO_VK_UPSCALER=fsr2|dlss (unset / game / off: the game's TAA alone). Measured frame structure: the game renders 3D into the region render_w x render_h at the origin of full-size targets (its own or the
 * portable dynamic resolution), and its TAA, glare, diffusion and the final composite (tone map, LUT) all work inside that
 * region, the composite included; a plain copy then stretches the region to the frame (bilinear), and the HUD and the
 * am2d UI are drawn on the frame at output resolution. The upscaler therefore takes the place of that stretch:
 *  1. at the TAA draw: the frame's temporal inputs are captured (motion converted, depth copied) and the game's TAA runs
 *     in its own history-reset form (current-frame weight 1, no sharpening), so the jittered samples reach the upscaler
 *     unfiltered and nothing is accumulated twice;
 *  2. at the frame copy (the game's own stretch of the composite's 3D region to the frame, just before the HUD and UI):
 *     the backend upscales that region (the game's final LDR picture, every game effect included) into the frame in
 *     place of the copy.
 * Every input is the game's own and is validated; any missing or unexpected one leaves the frame to the game (counted by
 * reason). A backend that fails to start or to record is retired for the run, and the game's TAA continues.
 *  - motion: the TAA's g_velocity_sampler (RG16_UNORM, every pixel written by velocity_camera_f, objects by velocity_f:
 *    current minus previous NDC position, jitter removed, stored as v / 8 + 0.5; checked against the TAA's camera
 *    reprojection, scripts/render/temporal_velocity_check.py) converted to RG16F UV motion previous minus current
 *    = (0.5 - s) * 4, with 0.5 at its stored value 32768 / 65535;
 *  - depth: the D32 depth the frame's linear-depth resolve (sao_resolve_depth_f) read, copied to R32F; reversed when that
 *    resolve's constants select its reversed branch (z > 0: near = z, far = 1 / w; else near = 1 / y, far = 1 / (x + y));
 *  - jitter: g_jitter (the projection offset in NDC) = -g_view_from_w_div_proj.yw of velocity_camera_f for the main camera,
 *    times half the render size (the game's Halton 2,3 phase, a quarter pixel at most);
 *  - vertical field of view: 2 atan(g_view_from_w_div_proj.z);
 *  - render size: the TAA's g_resolution_scale of the output size;
 *  - history reset: the TAA's own current-frame weight reaching 1 (the game discards its history), a frame without the
 *    capture before it, an output size change, the first frame. */
struct TupImage { VkImage image=VK_NULL_HANDLE; Allocation mem; VkImageView view=VK_NULL_HANDLE; VkFormat format=VK_FORMAT_UNDEFINED; uint32_t w=0,h=0; };
struct TemporalUpscale {
    int want=UPSCALER_GAME_TAA; UpscaleBackend *backend=nullptr; bool retired=false; float sharpness=0.0f;
    std::mutex fail_m; bool record_failed=false; std::string record_why; /* set on the recording thread */
    /* capture (motion conversion, depth copy) */
    VkDescriptorSetLayout layout=VK_NULL_HANDLE; VkPipelineLayout pl=VK_NULL_HANDLE; VkPipeline pipe=VK_NULL_HANDLE; VkDescriptorPool pool=VK_NULL_HANDLE;
    VkDescriptorSet sets[4]={}; uint32_t set_next=0; VkSampler sampler=VK_NULL_HANDLE;
    TupImage mv,depth,color; /* RG16F motion, R32F depth, a copy of the composite's region (its format) */
    /* this frame */
    bool pending=false,passthrough=false; uint64_t pending_present=0; UpscaleFrame fr; float saved_c[2]={};
    bool last_ok=true; /* the previous frame was upscaled (or none was tried yet): the TAA then runs in its reset form */
    /* history */
    uint64_t last_present=0; uint32_t last_out=0; bool first=true;
    uint64_t replaced=0,resets=0; std::map<std::string,uint64_t> fallbacks; uint64_t last_ns=0;
    /* GPU time of the capture + the backend */
    VkQueryPool ts=VK_NULL_HANDLE; uint32_t ts_slot=0; std::vector<std::pair<uint32_t,uint64_t>> ts_pending; std::vector<float> gpu_ms;
    uint32_t rw=0,rh=0,ow=0,oh=0;
    /* V0.3.2 live switching (graphics.h fgo_temporal_request): the preset this backend was made for (the settings' numbers),
       the request applied last, a backend waiting to be created until the retired one is destroyed (NGX's initialisation is
       per device: a new DLSS must not start before the old one's shutdown ran), and how many retired backends are pending */
    uint32_t quality=0,req_gen=0; bool create_pending=false; std::shared_ptr<std::atomic<int>> retiring=std::make_shared<std::atomic<int>>(0);
    uint32_t state=0; std::string reason; uint64_t switches=0;
    std::unordered_map<int,bool> storage; /* whether a format can be written by a shader */
    float jitter_sign=1; /* FGO_VK_UPSCALER_JITTER_SIGN=-1 (diagnostic only): the opposite convention, to show what a wrong sign looks like */
};
static void tup_publish(TemporalUpscale *u,uint32_t state,const char *reason);
static void tup_log(GLExec *e,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(e->log,level,b);}
static uint32_t tup_quality_of(const char *q){
    static const char *const n[]={"follow","native","quality","balanced","performance","ultra"};
    if(q)for(uint32_t i=0;i<6;++i)if(!strcmp(q,n[i]))return i;return 0;
}
/* creates the chosen backend (u->want, u->quality); on failure the game's TAA continues and the reason is published */
static void tup_create(GLExec *e,TemporalUpscale *u){
    u->create_pending=false;u->retired=false;u->first=true;u->last_ok=false;
    {std::lock_guard<std::mutex> lk(u->fail_m);u->record_failed=false;} /* the failure was another backend's, whose work is over */
    if(u->want==UPSCALER_GAME_TAA){tup_publish(u,0,nullptr);return;}
    std::string why;
    u->backend=u->want==UPSCALER_FSR2?upscale_create_fsr2(e->d,&why):u->want==UPSCALER_FFX?upscale_create_ffx(e->d,&why):upscale_create_dlss(e->d,u->quality,&why);
    if(!u->backend){u->retired=true;tup_log(e,2,"temporal upscaler %s unavailable: %s; the game's TAA is used",upscaler_name(u->want),why.c_str());tup_publish(u,2,why.c_str());}
    else{tup_log(e,1,"temporal upscaler: %s upscales the game's final 3D picture (sharpening %.2f, SDK render scale %.4f)",u->backend->label(),(double)u->sharpness,(double)u->backend->optimal_scale());tup_publish(u,1,nullptr);}
}
/* a live request from the menu: a new backend or preset retires the current one (destroyed once the GPU completed every
   frame that used it) and the new one is created when that destruction has run; the history starts again */
static void tup_poll_request(GLExec *e,TemporalUpscale *u){
    fgo_temporal_request r;fgo_temporal_request_latest(&r);
    if(r.generation&&r.generation!=u->req_gen){
        u->req_gen=r.generation;
        const int want=r.upscaler==2?UPSCALER_FSR2:r.upscaler==3?UPSCALER_DLSS:r.upscaler==4?UPSCALER_FFX:UPSCALER_GAME_TAA;
        const uint32_t q=r.quality<=5?r.quality:0;const float sharp=std::min(1.0f,(float)r.sharpness/10.0f);
        const bool same=want==u->want&&(want!=UPSCALER_DLSS||q==u->quality)&&(u->backend||want==UPSCALER_GAME_TAA)&&!u->retired;
        u->sharpness=sharp;
        if(same){u->quality=q;tup_publish(u,u->state,u->reason.c_str());tup_log(e,1,"temporal upscaler: live request %u keeps %s (quality %u, sharpening %.2f)",r.generation,u->backend?u->backend->label():upscaler_name(u->want),q,(double)sharp);}
        else{
            if(u->backend){UpscaleBackend *b=u->backend;auto c=u->retiring;c->fetch_add(1);
                vk_defer(e->d,[b,c](){b->destroy();delete b;c->fetch_sub(1);});u->backend=nullptr;}
            tup_log(e,1,"temporal upscaler: live request %u: %s -> %s, quality %u (the current backend is retired after its last frame)",
                    r.generation,upscaler_name(u->want),upscaler_name(want),q);
            u->want=want;u->quality=q;u->retired=false;u->create_pending=true;++u->switches;
            u->rw=u->rh=u->ow=u->oh=0;tup_publish(u,0,nullptr);}
    }
    if(u->create_pending&&u->retiring->load()==0)tup_create(e,u);
}
static TemporalUpscale *temporal_upscale(GLExec *e,TemporalState *t){
    if(t->up){tup_poll_request(e,t->up);return t->up;}TemporalUpscale *u=new TemporalUpscale();t->up=u;
    if(const char *js=getenv("FGO_VK_UPSCALER_JITTER_SIGN"))if(atof(js)<0)u->jitter_sign=-1;
    const char *v=getenv("FGO_VK_UPSCALER");
    if(v&&!strcmp(v,"fsr2"))u->want=UPSCALER_FSR2;else if(v&&!strcmp(v,"dlss"))u->want=UPSCALER_DLSS;else if(v&&!strcmp(v,"fsr"))u->want=UPSCALER_FFX;
    else if(v&&*v&&strcmp(v,"off")&&strcmp(v,"game")&&strcmp(v,"taa"))tup_log(e,2,"FGO_VK_UPSCALER=%s is not fsr2, fsr, dlss or off: the game's TAA is used",v);
    if(const char *sh=getenv("FGO_VK_UPSCALER_SHARPNESS"))u->sharpness=std::max(0.0f,std::min(1.0f,(float)atof(sh)));
    u->quality=tup_quality_of(getenv("FGO_UPSCALER_QUALITY"));
    {fgo_temporal_request r;fgo_temporal_request_latest(&r);u->req_gen=r.generation;} /* a request made before the first 3D frame is applied below */
    if(u->req_gen){u->req_gen=0;tup_poll_request(e,u);}else if(u->want!=UPSCALER_GAME_TAA)tup_create(e,u);
    return u;
}
/* the status the menu shows and the 3D scale seam follows (graphics.h fgo_temporal_status) */
static void tup_publish(TemporalUpscale *u,uint32_t state,const char *reason){
    u->state=state;u->reason=reason?reason:"";
    fgo_temporal_status s{};fgo_temporal_latest(&s);s.state=state;s.render_w=u->rw;s.render_h=u->rh;s.output_w=u->ow;s.output_h=u->oh;
    s.gpu_ms=u->gpu_ms.empty()?0.0f:u->gpu_ms.back();
    s.kind=u->want==UPSCALER_FSR2?2u:u->want==UPSCALER_DLSS?3u:u->want==UPSCALER_FFX?4u:0u;s.quality=u->quality;s.generation=u->req_gen;
    s.optimal_scale=u->backend&&state==1?u->backend->optimal_scale():0.0f;
    snprintf(s.label,sizeof s.label,"%s",u->backend?u->backend->label():upscaler_name(u->want));snprintf(s.reason,sizeof s.reason,"%s",reason?reason:"");
    fgo_temporal_publish(&s);
}
static bool tup_fallback(TemporalUpscale *u,const char *why){++u->fallbacks[why];u->last_ok=false;return false;}
static bool tup_active(GLExec *e){TemporalState *t=e->temporal;if(!t)return false;TemporalUpscale *u=temporal_upscale(e,t);return u->want!=UPSCALER_GAME_TAA&&!u->retired&&u->backend;}

static void tup_image_free(Device *d,TupImage &i,bool deferred){
    if(!i.image)return;VkImage im=i.image;VkImageView v=i.view;Allocation a=i.mem;
    if(deferred)vk_defer(d,[d,im,v,a]()mutable{if(v)d->fn.DestroyImageView(d->device,v,nullptr);d->fn.DestroyImage(d->device,im,nullptr);vk_free(d,a);});
    else{if(v)d->fn.DestroyImageView(d->device,v,nullptr);d->fn.DestroyImage(d->device,im,nullptr);vk_free(d,a);}
    i=TupImage();
}
static bool tup_image(GLExec *e,TupImage &i,VkFormat f,uint32_t w,uint32_t h,VkImageUsageFlags usage,const char *name){
    Device *d=e->d;if(i.image&&i.format==f&&i.w==w&&i.h==h)return true;
    tup_image_free(d,i,true);
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.imageType=VK_IMAGE_TYPE_2D;ci.format=f;ci.extent={w,h,1};ci.mipLevels=1;ci.arrayLayers=1;
    ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=usage;
    if(d->fn.CreateImage(d->device,&ci,nullptr,&i.image)!=VK_SUCCESS){i.image=VK_NULL_HANDLE;return false;}
    VkMemoryRequirements req;d->fn.GetImageMemoryRequirements(d->device,i.image,&req);
    if(!vk_allocate(d,POOL_IMAGE,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),&i.mem,false)){d->fn.DestroyImage(d->device,i.image,nullptr);i.image=VK_NULL_HANDLE;return false;}
    d->fn.BindImageMemory(d->device,i.image,i.mem.memory,i.mem.offset);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=i.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=f;vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    if(d->fn.CreateImageView(d->device,&vi,nullptr,&i.view)!=VK_SUCCESS){i.view=VK_NULL_HANDLE;return false;}
    vk_name(d,VK_OBJECT_TYPE_IMAGE,(uint64_t)i.image,name);
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};b.srcStageMask=VK_PIPELINE_STAGE_2_NONE;b.dstStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask=VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_MEMORY_WRITE_BIT;b.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;b.newLayout=VK_IMAGE_LAYOUT_GENERAL;b.image=i.image;
    b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.imageMemoryBarrierCount=1;di.pImageMemoryBarriers=&b;d->fn.CmdPipelineBarrier2(cmd_of(e),&di);
    i.format=f;i.w=w;i.h=h;return true;
}
/* the capture pipeline: game velocity -> RG16F UV motion, game depth -> R32F */
static bool tup_pipeline_make(GLExec *e,TemporalUpscale *u){
    Device *d=e->d;
    static const char *src=
        "#version 450\n"
        "layout(local_size_x=8,local_size_y=8) in;\n"
        "layout(set=0,binding=0) uniform sampler2D velocity;\n"
        "layout(set=0,binding=1,rg16f) uniform writeonly image2D motion;\n"
        "layout(set=0,binding=2) uniform sampler2D depth;\n"
        "layout(set=0,binding=3,r32f) uniform writeonly image2D depth_copy;\n"
        "layout(push_constant) uniform P { ivec2 size; float zero; float scale; } pc;\n"
        "void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,pc.size)))return;\n"
        " vec2 s=texelFetch(velocity,p,0).rg; imageStore(motion,p,vec4((vec2(pc.zero)-s)*pc.scale,0.0,0.0));\n"
        " imageStore(depth_copy,p,vec4(texelFetch(depth,p,0).r,0.0,0.0,0.0)); }\n";
    std::vector<uint32_t> spirv;std::string log;
    if(!glsl_compile_vulkan_compute(src,spirv,log)){tup_log(e,3,"temporal upscaler: capture shader: %.300s",log.c_str());return false;}
    VkDescriptorSetLayoutBinding b[4]={{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                                       {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{3,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};li.bindingCount=4;li.pBindings=b;
    if(d->fn.CreateDescriptorSetLayout(d->device,&li,nullptr,&u->layout)!=VK_SUCCESS)return false;
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT,0,16};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pli.setLayoutCount=1;pli.pSetLayouts=&u->layout;pli.pushConstantRangeCount=1;pli.pPushConstantRanges=&pr;
    if(d->fn.CreatePipelineLayout(d->device,&pli,nullptr,&u->pl)!=VK_SUCCESS)return false;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mi.codeSize=spirv.size()*4;mi.pCode=spirv.data();VkShaderModule m;
    if(d->fn.CreateShaderModule(d->device,&mi,nullptr,&m)!=VK_SUCCESS)return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};ci.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;ci.stage.module=m;ci.stage.pName="main";ci.layout=u->pl;
    const VkResult r=d->fn.CreateComputePipelines(d->device,VK_NULL_HANDLE,1,&ci,nullptr,&u->pipe);d->fn.DestroyShaderModule(d->device,m,nullptr);if(r!=VK_SUCCESS){u->pipe=VK_NULL_HANDLE;return false;}
    VkDescriptorPoolSize ps[2]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,8},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,8}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pi.maxSets=4;pi.poolSizeCount=2;pi.pPoolSizes=ps;
    if(d->fn.CreateDescriptorPool(d->device,&pi,nullptr,&u->pool)!=VK_SUCCESS)return false;
    VkDescriptorSetLayout ls[4]={u->layout,u->layout,u->layout,u->layout};VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool=u->pool;ai.descriptorSetCount=4;ai.pSetLayouts=ls;if(d->fn.AllocateDescriptorSets(d->device,&ai,u->sets)!=VK_SUCCESS)return false;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};si.magFilter=si.minFilter=VK_FILTER_NEAREST;si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if(d->fn.CreateSampler(d->device,&si,nullptr,&u->sampler)!=VK_SUCCESS)return false;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qi.queryType=VK_QUERY_TYPE_TIMESTAMP;qi.queryCount=32;
    if(d->fn.CreateQueryPool(d->device,&qi,nullptr,&u->ts)!=VK_SUCCESS)u->ts=VK_NULL_HANDLE;
    return true;
}
static void tup_pipeline_free(Device *d,TemporalUpscale *u){
    if(u->pipe)d->fn.DestroyPipeline(d->device,u->pipe,nullptr);if(u->pl)d->fn.DestroyPipelineLayout(d->device,u->pl,nullptr);
    if(u->pool)d->fn.DestroyDescriptorPool(d->device,u->pool,nullptr);if(u->layout)d->fn.DestroyDescriptorSetLayout(d->device,u->layout,nullptr);
    if(u->sampler)d->fn.DestroySampler(d->device,u->sampler,nullptr);if(u->ts)d->fn.DestroyQueryPool(d->device,u->ts,nullptr);
    u->pipe=VK_NULL_HANDLE;u->pl=VK_NULL_HANDLE;u->pool=VK_NULL_HANDLE;u->layout=VK_NULL_HANDLE;u->sampler=VK_NULL_HANDLE;u->ts=VK_NULL_HANDLE;
}
static bool tup_pipeline(GLExec *e,TemporalUpscale *u){if(u->pipe)return true;if(tup_pipeline_make(e,u))return true;tup_pipeline_free(e->d,u);return false;}
static bool tup_storage_format(GLExec *e,VkFormat f){VkFormatProperties fp{};e->d->fn.GetPhysicalDeviceFormatProperties(e->d->physical,f,&fp);return (fp.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)!=0;}
static bool tup_storage_ok(GLExec *e,TemporalUpscale *u,VkFormat f){auto &known=u->storage;auto k=known.find((int)f);if(k==known.end())k=known.emplace((int)f,tup_storage_format(e,f)).first;return k->second;}
static void tup_ts(GLExec *e,TemporalUpscale *u,VkCommandBuffer cmd,bool begin){
    if(!u->ts)return;Device *d=e->d;
    if(begin){const uint32_t slot=u->ts_slot;u->ts_slot=(u->ts_slot+1)%16;d->fn.CmdResetQueryPool(cmd,u->ts,2*slot,2);d->fn.CmdWriteTimestamp2(cmd,VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,u->ts,2*slot);u->ts_pending.push_back({slot,0});}
    else if(!u->ts_pending.empty()&&!u->ts_pending.back().second){const uint32_t slot=u->ts_pending.back().first;d->fn.CmdWriteTimestamp2(cmd,VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,u->ts,2*slot+1);u->ts_pending.back().second=vk_recording_serial(d);}
}

/* 1. At the game's TAA draw: capture, and the TAA in its history-reset form. Returns true when the draw must be made with the
   saved constants restored afterwards (temporal_taa_after). */
static bool temporal_at_taa(GLExec *e,Program *p){
    TemporalState *t=e->temporal;TemporalUpscale *u=temporal_upscale(e,t);
    u->pending=false;
    if(u->want==UPSCALER_GAME_TAA||u->retired||!u->backend)return false;
    {std::lock_guard<std::mutex> lk(u->fail_m);if(u->record_failed){u->retired=true;
        tup_log(e,3,"temporal upscaler %s stopped: %s; the game's TAA continues",u->backend->label(),u->record_why.c_str());tup_publish(u,2,u->record_why.c_str());return false;}}
    if(!p->temporal_known)return tup_fallback(u,"unknown TAA revision");
    Device *d=e->d;
    Texture *color=tex_get(e,e->s.unit_tex[0][1]),*vel=tex_get(e,e->s.unit_tex[3][1]),*out=tex_get(e,temporal_draw_target(e));
    if(!t->depth_draws)return tup_fallback(u,"no depth resolve this frame");
    if(!t->cam_draws)return tup_fallback(u,"no camera velocity this frame");
    Texture *depth=tex_get(e,t->depth_in.name);
    if(!color||!vel||!out||!depth||!color->allocated||!vel->allocated||!out->allocated||!depth->allocated)return tup_fallback(u,"an input is not allocated");
    if(vel->root||depth->root)return tup_fallback(u,"an input is a texture view");
    if(color->format!=VK_FORMAT_R16G16B16A16_SFLOAT)return tup_fallback(u,"colour is not RGBA16F");
    if(vel->format!=VK_FORMAT_R16G16_UNORM)return tup_fallback(u,"velocity is not RG16_UNORM");
    if(depth->format!=VK_FORMAT_D32_SFLOAT&&depth->format!=VK_FORMAT_D32_SFLOAT_S8_UINT)return tup_fallback(u,"depth is not D32");
    const uint32_t W=out->width,H=out->height;
    if(color->width!=W||color->height!=H||vel->width!=W||vel->height!=H||depth->width!=W||depth->height!=H)return tup_fallback(u,"inputs and output differ in size");
    float c[20]={};if(temporal_uniform(p,"g_constants",c,20)!=20)return tup_fallback(u,"TAA constants not readable");
    const float scale=c[18],weight=c[16];
    if(!(scale>=0.25f&&scale<=1.0001f))return tup_fallback(u,"render scale out of range");
    const uint32_t rw=std::min(W,(uint32_t)(W*scale+0.5f)),rh=std::min(H,(uint32_t)(H*scale+0.5f));
    if(e->s.viewport[0]||e->s.viewport[1]||(uint32_t)e->s.viewport[2]!=rw||(uint32_t)e->s.viewport[3]!=rh||e->s.blend[0].enable||e->s.scissor_test)return tup_fallback(u,"the TAA draw does not cover the 3D region");
    const float x=t->depth_c[0],y=t->depth_c[1],z=t->depth_c[2],w=t->depth_c[3];
    const bool inverted=z>0.0f;const float n=inverted?z:(y>0?1.0f/y:0.0f),f=inverted?(w>0?1.0f/w:0.0f):(x+y>0?1.0f/(x+y):0.0f);
    if(!(n>0.0f&&f>n))return tup_fallback(u,"depth range not recognised");
    const float tan_half=t->cam_c[2];if(!(tan_half>0.001f&&tan_half<100.0f))return tup_fallback(u,"camera projection not recognised");
    VkImageView vel_view=tex_view(e,vel,0,1,0,1,VK_IMAGE_VIEW_TYPE_2D,VK_IMAGE_ASPECT_COLOR_BIT,vel->format);
    VkImageView depth_view=tex_view(e,depth,0,1,0,1,VK_IMAGE_VIEW_TYPE_2D,VK_IMAGE_ASPECT_DEPTH_BIT,depth->format);
    if(!vel_view||!depth_view)return tup_fallback(u,"an image view was refused");
    VkCommandBuffer cmd=cmd_of(e);if(!cmd)return tup_fallback(u,"no command buffer");
    end_pass(e,"temporal-upscaler");
    if(!tup_pipeline(e,u)||!tup_image(e,u->mv,VK_FORMAT_R16G16_SFLOAT,W,H,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,"temporal upscaler motion")||
       !tup_image(e,u->depth,VK_FORMAT_R32_SFLOAT,W,H,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,"temporal upscaler depth")){
        u->retired=true;tup_log(e,3,"temporal upscaler: its capture images or pipeline could not be created; the game's TAA is used");return false;}
    tup_ts(e,u,cmd,true);
    VkDescriptorSet set=u->sets[u->set_next];u->set_next=(u->set_next+1)%4; /* rewritten 4 frames later, after its frame completed */
    VkDescriptorImageInfo ii[4]={{u->sampler,vel_view,VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,u->mv.view,VK_IMAGE_LAYOUT_GENERAL},
                                 {u->sampler,depth_view,VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,u->depth.view,VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[4];for(uint32_t k=0;k<4;++k){wr[k]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};wr[k].dstSet=set;wr[k].dstBinding=k;wr[k].descriptorCount=1;
        wr[k].descriptorType=k&1?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;wr[k].pImageInfo=&ii[k];}
    d->fn.UpdateDescriptorSets(d->device,4,wr,0,nullptr);
    vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_WRITE_BIT,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT);
    struct { int32_t w,h; float zero,scale; } pc{(int32_t)rw,(int32_t)rh,32768.0f/65535.0f,4.0f};
    d->fn.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u->pipe);d->fn.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u->pl,0,1,&set,0,nullptr);
    d->fn.CmdPushConstants(cmd,u->pl,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof pc,&pc);d->fn.CmdDispatch(cmd,(rw+7)/8,(rh+7)/8,1);
    vk_barrier(d,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_WRITE_BIT,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_READ_BIT);
    tup_ts(e,u,cmd,false);
    e->bound_pipeline=VK_NULL_HANDLE;e->bound_layout=VK_NULL_HANDLE;for(auto &s:e->bound_sets)s=VK_NULL_HANDLE;
    /* the frame's parameters for the composite */
    UpscaleFrame &fr=u->fr;fr=UpscaleFrame();
    fr.depth={u->depth.image,u->depth.view,VK_FORMAT_R32_SFLOAT,W,H};fr.motion={u->mv.image,u->mv.view,VK_FORMAT_R16G16_SFLOAT,W,H};
    fr.render_w=rw;fr.render_h=rh;fr.display_w=W;fr.display_h=H;
    fr.jitter_x=-u->jitter_sign*t->cam_c[1]*(float)rw*0.5f;fr.jitter_y=-u->jitter_sign*t->cam_c[3]*(float)rh*0.5f;
    fr.near_plane=n;fr.far_plane=f;fr.fov_y=2.0f*atanf(tan_half);fr.depth_inverted=inverted;fr.sharpness=u->sharpness;
    fr.reset=u->first||weight>=0.999f||e->presents!=u->last_present+1||W!=u->last_out;
    u->pending=true;u->pending_present=e->presents;
    /* the game's TAA in its own history-reset form (the current frame only, weight 1, no sharpening) when this frame is
       expected to be upscaled (the previous one was); in a scene the upscaler leaves to the game, the game's TAA runs as is */
    u->passthrough=u->last_ok;
    if(!u->passthrough)return false;
    u->saved_c[0]=c[16];u->saved_c[1]=c[17];const float pass[2]={1.0f,0.0f};
    const int32_t loc=program_uniform_location(p,"g_constants[4]");
    if(loc<0){u->pending=false;return tup_fallback(u,"TAA constant location not found");}
    program_set_uniform(e,p,loc,1,2,BT_FLOAT,pass);
    return true;
}
/* after the TAA draw: the guest's constants as it set them */
static void temporal_taa_after(GLExec *e,Program *p){
    TemporalUpscale *u=e->temporal->up;const int32_t loc=program_uniform_location(p,"g_constants[4]");if(loc>=0)program_set_uniform(e,p,loc,1,2,BT_FLOAT,u->saved_c);
}

/* 2. At the frame copy (the game's own stretch of the composite's region to the frame): the backend upscales that region
   into the copy's target instead. True when the copy was replaced. */
static bool temporal_at_copy(GLExec *e,Program *p){
    TemporalState *t=e->temporal;TemporalUpscale *u=t->up;
    if(!u||!u->pending||u->pending_present!=e->presents)return false;
    u->pending=false;
    if(!p->temporal_known)return tup_fallback(u,"unknown frame copy revision");
    const uint32_t src=e->s.unit_tex[0][1];
    if(!t->composite_draws||t->composite_mixed){const char *why=!t->composite_draws?"no composite before the frame copy":"composites of different targets or regions before the frame copy";
        if(u->fallbacks[why]<3)tup_log(e,1,"temporal upscaler: present %llu: %s (copy reads %u; composites:%s)",(unsigned long long)e->presents+1,why,src,t->composite_list.c_str());
        return tup_fallback(u,why);}
    if(!src||src!=t->composite_target)return tup_fallback(u,"the frame copy does not read the composite");
    UpscaleFrame fr=u->fr;
    Texture *in=tex_get(e,src),*out=e->s.draw_fb?tex_get(e,temporal_draw_target(e)):e->fb0_color;
    if(!in||!out||!in->allocated||!out->allocated||in->root||out->root)return tup_fallback(u,"composite or frame unusable");
    if(in->width!=fr.display_w||in->height!=fr.display_h||out->width!=fr.display_w||out->height!=fr.display_h)return tup_fallback(u,"composite or frame size differs from the 3D targets");
    if(t->composite_vp[0]||t->composite_vp[1]||(uint32_t)t->composite_vp[2]!=fr.render_w||(uint32_t)t->composite_vp[3]!=fr.render_h)return tup_fallback(u,"the composite did not draw the 3D region");
    if(e->s.viewport[0]||e->s.viewport[1]||(uint32_t)e->s.viewport[2]!=out->width||(uint32_t)e->s.viewport[3]!=out->height||e->s.scissor_test||e->s.blend[0].enable)return tup_fallback(u,"the frame copy does not cover its target");
    if(!tup_storage_ok(e,u,out->format))return tup_fallback(u,"the frame format is not a storage format here");
    Device *d=e->d;
    {std::string why;if(!u->backend->ensure(fr.display_w,fr.display_h,fr.display_w,fr.display_h,fr.depth_inverted,false,&why)){u->retired=true;
        tup_log(e,3,"temporal upscaler %s could not start: %s; the game's TAA is used",u->backend->label(),why.c_str());tup_publish(u,2,why.c_str());return false;}}
    VkCommandBuffer cmd=cmd_of(e);if(!cmd)return tup_fallback(u,"no command buffer");
    end_pass(e,"temporal-upscaler");
    if(!tup_image(e,u->color,in->format,in->width,in->height,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_STORAGE_BIT,"temporal upscaler colour")){
        u->retired=true;tup_log(e,3,"temporal upscaler: its colour image could not be created; the game's TAA is used");return false;}
    fr.output={out->image,tex_view(e,out,0,1,0,1,VK_IMAGE_VIEW_TYPE_2D,VK_IMAGE_ASPECT_COLOR_BIT,out->format),out->format,out->width,out->height};
    if(!fr.output.view)return tup_fallback(u,"frame view refused");
    tup_ts(e,u,cmd,true);
    /* the composite's region is the backend's input (the backend writes the whole frame) */
    VkImageCopy cp{};cp.srcSubresource=cp.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};cp.extent={fr.render_w,fr.render_h,1};
    d->fn.CmdCopyImage(cmd,in->image,VK_IMAGE_LAYOUT_GENERAL,u->color.image,VK_IMAGE_LAYOUT_GENERAL,1,&cp);
    vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT);
    fr.color={u->color.image,u->color.view,u->color.format,u->color.w,u->color.h};
    const uint64_t now=fgo_host_ticks();fr.frame_ms=u->last_ns?(float)std::min(100.0,fgo_host_seconds(u->last_ns,now)*1000.0):16.67f;u->last_ns=now;
    if(fr.reset)++u->resets;
    u->first=false;u->last_present=e->presents;u->last_out=fr.display_w;u->rw=fr.render_w;u->rh=fr.render_h;u->ow=fr.display_w;u->oh=fr.display_h;
    UpscaleBackend *b=u->backend;
    vk_record_external(d,[b,fr,u](VkCommandBuffer c2,const Funcs &fn){std::string why;
        if(!b->record(c2,fn,fr,&why)){std::lock_guard<std::mutex> lk(u->fail_m);if(!u->record_failed){u->record_failed=true;u->record_why=why;}}});
    tup_ts(e,u,cmd,false);
    e->bound_pipeline=VK_NULL_HANDLE;e->bound_layout=VK_NULL_HANDLE;for(auto &s:e->bound_sets)s=VK_NULL_HANDLE;
    u->last_ok=true;
    if(!(u->replaced&15))tup_publish(u,1,nullptr);
    if(!u->replaced++)tup_log(e,1,"temporal upscaler %s: first frame %ux%u -> %ux%u, jitter %.4f,%.4f px, depth %s %.3g..%.3g, vertical FOV %.2f deg",
        b->label(),fr.render_w,fr.render_h,fr.display_w,fr.display_h,(double)fr.jitter_x,(double)fr.jitter_y,fr.depth_inverted?"reversed":"standard",
        (double)fr.near_plane,(double)fr.far_plane,(double)(fr.fov_y*57.29578f));
    return true;
}
/* at present: completed GPU timings (capture and backend of a frame together), a capture without its composite */
static void temporal_upscale_present(GLExec *e,TemporalState *t){
    TemporalUpscale *u=t->up;
    /* a live request is applied here too, so it takes effect even while no TAA draw runs (the upscaler was off) */
    if(!u){fgo_temporal_request r;fgo_temporal_request_latest(&r);if(!r.generation)return;u=temporal_upscale(e,t);}else tup_poll_request(e,u);
    Device *d=e->d;
    if(u->pending&&u->pending_present==e->presents){u->pending=false;tup_fallback(u,"no frame copy after the TAA");}
    if(!u->ts)return;
    float frame_ms=0;bool any=false;
    while(!u->ts_pending.empty()&&u->ts_pending.front().second&&u->ts_pending.front().second<=d->completed){uint64_t q[2]={};const uint32_t k=u->ts_pending.front().first;u->ts_pending.erase(u->ts_pending.begin());
        if(d->fn.GetQueryPoolResults(d->device,u->ts,2*k,2,sizeof q,q,8,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS&&q[1]>=q[0]){frame_ms+=(float)((double)(q[1]-q[0])*d->props.limits.timestampPeriod/1e6);any=true;}}
    if(any&&u->gpu_ms.size()<400000)u->gpu_ms.push_back(frame_ms);
}
static void temporal_upscale_free(GLExec *e,TemporalState *t){
    TemporalUpscale *u=t->up;if(!u)return;Device *d=e->d;
    if(u->switches)tup_log(e,1,"temporal upscaler: %llu live switches in this run",(unsigned long long)u->switches);
    if(u->retiring->load())vk_drain_deferred(d); /* a retired backend's shutdown runs before the current one's (NGX is per device) */
    if(u->want!=UPSCALER_GAME_TAA){
        std::string fb;for(auto &x:u->fallbacks){char b[160];snprintf(b,sizeof b,"%s%s: %llu",fb.empty()?"":"; ",x.first.c_str(),(unsigned long long)x.second);fb+=b;}
        std::vector<float> g=u->gpu_ms;std::sort(g.begin(),g.end());char gs[200]="no GPU time";
        if(!g.empty())snprintf(gs,sizeof gs,"GPU (capture + upscale, in present batches) %.3f ms median, %.3f p95, %.3f p99 over %zu samples",g[g.size()/2],g[std::min(g.size()-1,g.size()*95/100)],g[std::min(g.size()-1,g.size()*99/100)],g.size());
        tup_log(e,1,"temporal upscaler %s: %llu frames upscaled (%llu history resets, last %ux%u -> %ux%u), %s; frames left to the game: %s",
            u->backend?u->backend->label():upscaler_name(u->want),(unsigned long long)u->replaced,(unsigned long long)u->resets,u->rw,u->rh,u->ow,u->oh,gs,fb.empty()?"none":fb.c_str());}
    if(u->backend){u->backend->destroy();delete u->backend;}
    tup_image_free(d,u->mv,false);tup_image_free(d,u->depth,false);tup_image_free(d,u->color,false);
    tup_pipeline_free(d,u);
    delete u;t->up=nullptr;
}
/* ---- vk_gl.h */
void temporal_linked(GLExec *e,Program *p){temporal_classify(e,p);}
void temporal_over(GLExec *e){temporal_present(e);}
void temporal_close(GLExec *e){temporal_free(e);}
/* the game's TAA draw and frame copy, where a temporal upscaler works (vk_temporal_upscale.inc) */
bool temporal_arrays(GLExec *e,uint32_t mode,int32_t first,uint32_t count,uint32_t instances,fgo_status *s){
    if(!e->temporal||!tup_active(e))return false;
    Program *p=program_get(e,e->s.program);if(!p||!p->linked)return false;
    if(p->temporal_role==TR_TAA){temporal_note_draw(e,p);e->temporal->taa_draws--; /* counted again by the draw's own preparation */
        if(!temporal_at_taa(e,p))return false;
        *s=draw_arrays(e,mode,first,count,instances);temporal_taa_after(e,p);return true;}
    if(p->temporal_role!=TR_FRAME_COPY||!temporal_at_copy(e,p))return false;
    e->stats.draws++;e->draws_frame++;*s=FGO_OK;return true;
}
void temporal_noted(GLExec *e,Program *p){if(e->temporal)temporal_note_draw(e,p);}
}
