/* Vulkan renderer, guest executor: opening, the game's commands by name, presentation and closing (frame.rs is the Rust
 * version). See vk_gl.h. */
#include "vk_gl.h"
#include "vk_gl_command.h"
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <map>

namespace fgovk {
namespace {
struct Frames {
    std::string cache_path; /* persisted VkPipelineCache data (FGO_SHADER_CACHE or <run>/cache) */
    uint64_t saved_pipelines=0,saved_ticks=0; /* periodic saves: the process is normally ended by the system, not shut down */
    struct Stamps { uint32_t slot; uint64_t serial; }; std::vector<Stamps> pending; std::vector<float> gpu_ms;
    std::vector<uint64_t> serials; /* of the newest presents */
    std::map<std::string,uint32_t> reported; /* once-per-reason diagnostics */
};
Frames &own(GLExec *e){if(!e->frame)e->frame=new Frames();return *(Frames*)e->frame;}
}
void frame_forget(GLExec *e){delete (Frames*)e->frame;e->frame=nullptr;}
const std::vector<float> &frame_times(GLExec *e){return own(e).gpu_ms;}
const std::map<std::string,uint32_t> &frame_notes(GLExec *e){return own(e).reported;}
void gl_noted(GLExec *e,const char *reason,const char *b){
    uint32_t &n=own(e).reported[reason];if(++n>3)return;
    char m[1000];snprintf(m,sizeof m,"vulkan executor [%s]%s %.899s",reason,n==3?" (last report of this kind)":"",b);fgo_log(e->log,1,m);
#ifdef FGO_PS4
    fprintf(stderr,"%s\n",m); /* the console session log keeps these (three per kind) */
#endif
}
/* A guest error as GL defines it: recorded for glGetError, the command has no effect. */
fgo_status gl_fail(GLExec *e,const char *what){gl_note(e,"gl-error","%s",what);if(!e->error)e->error=GL_INVALID_OPERATION;return FGO_OK;}
/* what the game may ask, that is about no other part of the executor */
/* ---------------------------------------------------------------- shaders and programs */
H(glLinkProgram){UNUSED;Program *p=program_get(e,U(0));if(!p)return gl_fail(e,"link of an unknown program");
    if(e->s.program==U(0))end_pass(e,nullptr);
    draws_forget(e,p,true);const fgo_status st=program_link(e,p);if(p->linked)temporal_linked(e,p);return st;}
H(glDeleteProgram){UNUSED;Program *p=program_get(e,U(0));if(!p)return FGO_OK;
    if(e->active_program_name==U(0)){e->active_program=nullptr;e->active_program_name=0;}
    draws_forget(e,p,false);program_delete(e,U(0));if(e->s.program==U(0))e->s.program=0;return FGO_OK;}
/* ---------------------------------------------------------------- draws */
static fgo_status game_draw_arrays(GLExec *e,uint32_t mode,int32_t first,uint32_t count,uint32_t instances){
    if(!count||!instances)return FGO_OK;
    fgo_status s=FGO_OK;return e->temporal&&temporal_arrays(e,mode,first,count,instances,&s)?s:draw_arrays(e,mode,first,count,instances);
}
H(glDrawArrays){UNUSED;return game_draw_arrays(e,U(0),I(1),U(2),1);}
H(glDrawArraysInstanced){UNUSED;return game_draw_arrays(e,U(0),I(1),U(2),U(3));}

/* ---------------------------------------------------------------- queries of the implementation */
H(glGetIntegerv){UNUSED;int32_t *out=(int32_t*)P(1);if(!out)return gl_fail(e,"glGetIntegerv output");Device *d=e->d;
    switch(U(0)){
    case 0x8A34:*out=256;break;                                   /* GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT: 256 (what the original driver reported; a multiple of the device's) */
    case 0x90DF:*out=(int32_t)std::max<uint64_t>(16,d->props.limits.minStorageBufferOffsetAlignment);break; /* SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT */
    case 0x0D33:*out=(int32_t)d->props.limits.maxImageDimension2D;break; /* MAX_TEXTURE_SIZE */
    case 0x8A30:*out=(int32_t)std::min<uint32_t>(65536,d->props.limits.maxUniformBufferRange);break; /* MAX_UNIFORM_BLOCK_SIZE */
    case 0x8872:case 0x8B4D:*out=32;break;                        /* MAX_TEXTURE_IMAGE_UNITS / COMBINED */
    case 0x8869:*out=16;break;                                     /* MAX_VERTEX_ATTRIBS */
    case 0x821B:*out=4;break;case 0x821C:*out=5;break;            /* MAJOR / MINOR version */
    case 0x8CDF:*out=8;break;case 0x8824:*out=8;break;            /* MAX_COLOR_ATTACHMENTS, MAX_DRAW_BUFFERS */
    case 0x84FF:*out=(int32_t)d->props.limits.maxSamplerAnisotropy;break;
    case 0x8CA6:*out=(int32_t)e->s.draw_fb;break;case 0x8CAA:*out=(int32_t)e->s.read_fb;break;case 0x8B8D:*out=(int32_t)e->s.program;break;
    case 0x0BA2:memcpy(out,e->s.viewport,16);break;
    /* NVX_gpu_memory_info (the image sizes its budgets from it): the device's own device-local heap, in KiB */
    case 0x9047:case 0x9048:case 0x9049:{
        uint64_t heap=0,avail=0;int hi=-1;
        for(uint32_t i=0;i<d->memory.memoryHeapCount;++i)if((d->memory.memoryHeaps[i].flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)&&d->memory.memoryHeaps[i].size>heap){heap=d->memory.memoryHeaps[i].size;hi=(int)i;}
        avail=heap>d->allocated_bytes?heap-d->allocated_bytes:0;
        if(d->has_memory_budget&&hi>=0){VkPhysicalDeviceMemoryBudgetPropertiesEXT b{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
            VkPhysicalDeviceMemoryProperties2 mp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};mp.pNext=&b;d->fn.GetPhysicalDeviceMemoryProperties2(d->physical,&mp);
            avail=b.heapBudget[hi]>b.heapUsage[hi]?b.heapBudget[hi]-b.heapUsage[hi]:0;}
        uint64_t v=U(0)==0x9049?avail:heap;*out=(int32_t)std::min<uint64_t>(v/1024,0x7FFFFFFF);break;}
    case 0x904A:case 0x904B:*out=0;break; /* eviction count / evicted memory: this device does not evict */
    default:gl_note(e,"get-integer","glGetIntegerv 0x%x",U(0));return FGO_UNAVAILABLE;}
    return FGO_OK;}
static std::string gl_renderer_string;
H(glGetString){UNUSED;switch(U(0)){
    case GL_VENDOR:*r=(uint64_t)(uintptr_t)"FGO Arcade Portable";break;
    case GL_RENDERER:gl_renderer_string="Vulkan executor on "+e->d->device_name;*r=(uint64_t)(uintptr_t)gl_renderer_string.c_str();break;
    case GL_VERSION:*r=(uint64_t)(uintptr_t)"4.5.0 FGO Arcade Portable (Vulkan)";break;case GL_SHADING_LANGUAGE_VERSION:*r=(uint64_t)(uintptr_t)"4.50";break;
    default:*r=0;gl_note(e,"get-string","glGetString 0x%x",U(0));return FGO_UNAVAILABLE;}return FGO_OK;}
H(wglSwapIntervalEXT){UNUSED;e->swap_interval=U(0);*r=1;return FGO_OK;} /* the runtime paces presents; the present mode is the backend's */
H(wglGetSwapIntervalEXT){UNUSED;*r=e->swap_interval;return FGO_OK;}

/* ---------------------------------------------------------------- dispatch */
static const struct { const char *name; Handler h; } HANDLERS[]={
#define E(n) {#n,h_##n},
    E(glLinkProgram)E(glDeleteProgram)
    E(glDrawArrays)E(glDrawArraysInstanced)
    E(glGetIntegerv)E(glGetString)E(wglSwapIntervalEXT)E(wglGetSwapIntervalEXT)
#undef E
};
static std::unordered_map<std::string,Handler> handler_map;
static std::unordered_map<const char*,Handler> handler_cache;
struct FastHandlerEntry { const char *name; Handler h; };
static FastHandlerEntry fast_cache[256];
fgo_status gl_call(GLExec *e,const char *name,const fgo_stream_args *a,uint64_t *r){
    if(!name||!a||!r)return FGO_INVALID;
    const uintptr_t idx = (((uintptr_t)name >> 4) ^ ((uintptr_t)name >> 12)) & 255;
    Handler h = nullptr;
    if(fast_cache[idx].name == name){
        h = fast_cache[idx].h;
    }else{
        auto c = handler_cache.find(name);
        if(c != handler_cache.end()) h = c->second;
        else{
            if(handler_map.empty()) for(auto &x:HANDLERS) handler_map[x.name] = x.h;
            auto f = handler_map.find(name);
            h = f == handler_map.end() ? nullptr : f->second;
            if(!h) h = draw_command(name);
            if(!h) h = pass_command(name);
            if(!h) h = state_command(name);
            handler_cache[name] = h;
        }
        fast_cache[idx] = {name, h};
    }
    e->stats.calls++;
    if(!h){e->stats.unavailable++;gl_note(e,"unknown","guest command %s has no Vulkan handler",name);return FGO_UNAVAILABLE;}
    *r=0;
    if(draw_watch(e)&WATCH_TEXT)watch_command(e,name,a);
    fgo_status s;
    if(!e->d->call_timing){
        s = h(e,a,r);
    }else{
        const uint64_t call_t0=__rdtsc();
        watch_timed(e,name);
        s = h(e,a,r);
        extern uint64_t vk_call_ticks[5],vk_call_counts[5];
        vk_call_ticks[4]+=__rdtsc()-call_t0;
        vk_call_counts[4]++;
    }
    if(s==FGO_UNAVAILABLE)e->stats.unavailable++;else if(s)e->stats.errors++;
    return s;
}

/* ---------------------------------------------------------------- presentation */
/* The driver's pipeline cache data, written atomically. At shutdown, and while playing whenever new pipelines were compiled (at
   most every 30 s): a game ended by the system (Android swipe / stop, a crash) never reaches the shutdown, and without this every
   session would compile the same pipelines again. */
static void save_pipeline_cache(GLExec *e){
    Device *d=e->d;Frames &f=own(e);if(!e->pipeline_cache||f.cache_path.empty())return;
    size_t n=0;if(d->fn.GetPipelineCacheData(d->device,e->pipeline_cache,&n,nullptr)!=VK_SUCCESS||!n)return;
    std::vector<uint8_t> blob(n);if(d->fn.GetPipelineCacheData(d->device,e->pipeline_cache,&n,blob.data())==VK_SUCCESS&&n>=32){
        std::string t=f.cache_path+".tmp";if(FILE *to=fopen(t.c_str(),"wb")){bool ok=fwrite(blob.data(),1,n,to)==n;ok=fclose(to)==0&&ok;
            if(ok)fgo_host_replace_file(t.c_str(),f.cache_path.c_str());else remove(t.c_str());}}
    f.saved_pipelines=e->pipelines_created;
}
fgo_status gl_present(GLExec *e){
    Device *d=e->d;Frames &f=own(e);
    cmd_of(e);end_pass(e,"present");
    const uint64_t n=e->presents+1;
    watch_frame(e,n);
    if(e->frame_ts_open){d->fn.CmdWriteTimestamp2(cmd_of(e),VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,e->frame_ts_pool,2*e->frame_ts_slot+1);}
    bool shown=false;fgo_status s=vk_present_image(d,e->fb0_color->image,e->fb0_color->format,e->fb0_width,e->fb0_height,&shown);
    if(s)return s;
    if(e->frame_ts_open){f.pending.push_back({e->frame_ts_slot,d->serial});e->frame_ts_open=false;e->frame_ts_slot=(e->frame_ts_slot+1)%FRAME_TS_SLOTS;}
    watch_submitted(e,n);
    temporal_over(e);
    e->bound_cmd=VK_NULL_HANDLE;e->rendering=false;
    e->presents++;e->stats.presents++;e->frame_pass=0;f.serials.push_back(d->serial);
    {const uint64_t now=fgo_host_ticks();const uint64_t freq=fgo_host_tick_hz();
     if(e->pipelines_created>f.saved_pipelines&&(!f.saved_ticks||(double)(now-f.saved_ticks)/(double)freq>=30.0)){
        if(!f.saved_ticks){f.saved_ticks=now;}else{save_pipeline_cache(e);f.saved_ticks=now;}}}
    watch_presented(e);
    if(const fgo_status s=draws_turn(e))return s;
    /* at most two frames queued on the GPU (latency) */
    if(f.serials.size()>=3){uint64_t older=f.serials[f.serials.size()-3];if(older>d->completed&&vk_wait(d,older,UINT64_MAX,nullptr))return FGO_DRIVER_ERROR;}
    if(f.serials.size()>64)f.serials.erase(f.serials.begin(),f.serials.begin()+32);
    vk_poll(d);
    /* completed frames: GPU span from their two timestamps, and GPU busy time = the sum of the spans of the frame's own
       submissions (serials after the previous frame's present, up to its present); both published for the portable dynamic
       resolution (src/runtime/drs) */
    vk_busy_collect(d);
    while(!f.pending.empty()&&f.pending.front().serial<=d->completed){
        uint64_t ts[2]={};const uint32_t k=f.pending.front().slot;const uint64_t frame_serial=f.pending.front().serial;
        f.pending.erase(f.pending.begin());
        uint64_t busy_ns=0;const uint32_t used=vk_busy_take(d,frame_serial,&busy_ns);
        if(d->fn.GetQueryPoolResults(d->device,e->frame_ts_pool,2*k,2,sizeof ts,ts,8,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS&&ts[1]>=ts[0]){
            const float span=(float)((double)(ts[1]-ts[0])*d->props.limits.timestampPeriod/1e6),busy=used?(float)((double)busy_ns/1e6):-1.0f;
            f.gpu_ms.push_back(span);e->gpu_ms=span;
            fgo_gpu_frame_publish(busy>0&&busy<=span*1.05f?busy:span,span);}}
    watch_turn(e);
    e->draws_frame=0;
    e->d->win->pump(UINT32_MAX);
    return FGO_OK;
}
uint64_t gl_completed_presents(GLExec *e){
    const Frames &f=own(e);vk_poll(e->d);uint64_t done=e->presents;
    /* present_serials holds the newest presents; any present not in it is older and complete */
    const uint64_t base=e->presents-f.serials.size();
    for(size_t i=0;i<f.serials.size();++i)if(f.serials[i]>e->d->completed){done=base+i;break;}
    return done;
}
/* ---------------------------------------------------------------- open / close */
bool frame_open(GLExec *e){
    Device *d=e->d;Frames &f=own(e);
    /* Shader caches: FGO_SHADER_CACHE names a directory kept between sessions (the run scripts default it to the
       project's ignored build/shader-cache); otherwise the run's own cache directory. It holds the translator's SPIR-V
       (vk_glsl) and the driver's pipeline cache data, which the driver validates against itself and ignores when foreign. */
    {std::string dir;const char *env=getenv("FGO_SHADER_CACHE");
     if(env&&*env)dir=env;else if(!e->capture_dir.empty())dir=e->capture_dir+"/cache";
     if(!dir.empty()){fgo_host_mkdir(dir.c_str());glsl_set_cache_dir(dir+"/spirv"); /* the translated SPIR-V does not depend on the driver */
        /* The driver's own pipeline cache is private to that driver: the system driver keeps <dir>/vulkan-pipelines.bin; a driver
           chosen by the launcher (FGO_VK_DRIVER_ID, a custom package) gets <dir>/drivers/<id>-<cache UUID>/ of its own, so
           switching drivers never touches another driver's cache. */
        std::string sub;const char *drv=getenv("FGO_VK_DRIVER_ID");
        if(drv&&*drv&&strcmp(drv,"system")){std::string id;for(const char *c=drv;*c&&id.size()<48;++c)id+=(isalnum((unsigned char)*c)||*c=='-'||*c=='_'||*c=='.')?*c:'_';
            char u[2*VK_UUID_SIZE+1];for(int i=0;i<VK_UUID_SIZE;++i)snprintf(u+2*i,3,"%02x",d->props.pipelineCacheUUID[i]);
            fgo_host_mkdir((dir+"/drivers").c_str());sub="/drivers/"+id+"-"+std::string(u).substr(0,16);fgo_host_mkdir((dir+sub).c_str());}
        f.cache_path=dir+sub+"/vulkan-pipelines.bin";}}
    {std::vector<uint8_t> blob;
     if(!f.cache_path.empty())if(FILE *from=fopen(f.cache_path.c_str(),"rb")){fseek(from,0,SEEK_END);long n=ftell(from);fseek(from,0,SEEK_SET);
        if(n>0&&n<(256l<<20)){blob.resize((size_t)n);if(fread(blob.data(),1,blob.size(),from)!=blob.size())blob.clear();}fclose(from);}
     /* VkPipelineCacheHeaderVersionOne: size, version, vendor, device, UUID. Data made by another driver, driver build or device is
        not offered to this one (the spec lets a driver ignore it, but not every driver does so safely); the file is replaced at exit. */
     if(!blob.empty()){uint32_t hs=0,hv=0,vid=0,did=0;if(blob.size()>=32){memcpy(&hs,blob.data(),4);memcpy(&hv,blob.data()+4,4);memcpy(&vid,blob.data()+8,4);memcpy(&did,blob.data()+12,4);}
        if(blob.size()<32||hs<32||hv!=1||vid!=d->props.vendorID||did!=d->props.deviceID||memcmp(blob.data()+16,d->props.pipelineCacheUUID,VK_UUID_SIZE)){
            fgo_log(d->log,1,"vulkan pipeline cache: the saved data belongs to another driver or device; not loaded (a new one is saved at exit)");blob.clear();}}
     VkPipelineCacheCreateInfo pc{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};pc.initialDataSize=blob.size();pc.pInitialData=blob.empty()?nullptr:blob.data();
     if(d->fn.CreatePipelineCache(d->device,&pc,nullptr,&e->pipeline_cache)!=VK_SUCCESS&&!blob.empty()){pc.initialDataSize=0;pc.pInitialData=nullptr;d->fn.CreatePipelineCache(d->device,&pc,nullptr,&e->pipeline_cache);}}
    draws_open(e);programs_init(e);watch_open(e);
    if(!obj_init(e)||!passes_open(e)){programs_shutdown(e);draws_close(e);obj_shutdown(e);passes_close(e);watch_close(e);if(e->pipeline_cache)d->fn.DestroyPipelineCache(d->device,e->pipeline_cache,nullptr);fgo_log(d->log,3,"vulkan executor: initialisation failed");return false;}
    /* the default framebuffer's first contents: GL leaves them undefined; black is one outcome */
    {VkCommandBuffer cmd=cmd_of(e);VkClearColorValue cv{};VkImageSubresourceRange rr{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
     d->fn.CmdClearColorImage(cmd,e->fb0_color->image,VK_IMAGE_LAYOUT_GENERAL,&cv,1,&rr);
     VkClearDepthStencilValue dv{1.0f,0};VkImageSubresourceRange dr{VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT,0,1,0,1};
     d->fn.CmdClearDepthStencilImage(cmd,e->fb0_depth->image,VK_IMAGE_LAYOUT_GENERAL,&dv,1,&dr);tex_barrier_after_transfer(e);}
    char m[600];snprintf(m,sizeof m,"guest stream: Vulkan executor on %s (%s); default framebuffer %ux%u",d->device_name.c_str(),d->driver_info.c_str(),e->fb0_width,e->fb0_height);fgo_log(d->log,0,m);
    return true;
}
void frame_close(GLExec *e){
    Device *d=e->d;
    cmd_of(e);end_pass(e,nullptr);vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);vk_recorder_flush(d);d->fn.DeviceWaitIdle(d->device);vk_poll(d);
    watch_report(e);
    temporal_close(e);
    for(Program *p:program_list(e))draws_forget(e,p,false);programs_shutdown(e);e->active_program=nullptr;e->active_program_name=0;
    vk_drain_deferred(d);
    /* descriptor sets before what they reference: the per-frame pools go first, then (obj_shutdown) the bindless pool,
       then views, images and samplers */
    draws_close(e);
    obj_shutdown(e);passes_close(e);
    watch_close(e);
    vk_drain_deferred(d);
    if(e->pipeline_cache){
        save_pipeline_cache(e);
        d->fn.DestroyPipelineCache(d->device,e->pipeline_cache,nullptr);}
    char m[300];snprintf(m,sizeof m,"guest stream closed: %llu calls, %llu draws, %llu presents, %llu pipelines",(unsigned long long)e->stats.calls,(unsigned long long)e->stats.draws,(unsigned long long)e->stats.presents,(unsigned long long)e->pipelines_created);
    fgo_log(d->log,0,m);
}
}
