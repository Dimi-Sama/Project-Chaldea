/* Vulkan device backend of the portable runtime: backend kind 3 of graphics.h.
 *
 * Owns the instance, the device, the swapchain of the owned window, memory, the guest's portable buffers and command
 * submission, and attaches the guest command executor (vk_gl.cpp) for the image's "guest-gl45" vocabulary. Standard
 * Vulkan 1.3 only (dynamic rendering, synchronization2, timeline semaphores, buffer device address, descriptor indexing);
 * optional extensions are used only after they are queried and enabled. */
#include "vk_internal.h"
#include "vk_upscale.h"
#ifdef __ANDROID__
extern "C" void fgo_android_renderer_event(const char *event,const char *detail); /* src/platform/android/android_main.c */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
using namespace fgovk;

namespace fgovk {
static void logf(Device *d,int level,const char *fmt,...){
    char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);
}
fgo_status vk_result(Device *d,VkResult r,const char *op){
    if(r==VK_SUCCESS)return FGO_OK;
    logf(d,2,"Vulkan %s failed: VkResult %d",op,(int)r);
    return r==VK_ERROR_OUT_OF_DEVICE_MEMORY||r==VK_ERROR_OUT_OF_HOST_MEMORY?FGO_UNAVAILABLE:FGO_DRIVER_ERROR;
}
#define CHECK(d,expr,op) do{VkResult r_=(expr);if(r_!=VK_SUCCESS)return vk_result(d,r_,op);}while(0)

/* ---------------------------------------------------------------- submission */
static EndRenderingFn end_rendering_fn=nullptr;
void vk_set_end_rendering(Device *,EndRenderingFn f){end_rendering_fn=f;}
void vk_end_rendering(Device *d){if(end_rendering_fn&&d->stream)end_rendering_fn(d->stream);}
void vk_drain_deferred(Device *d){
    if(d->sub.open_cmd){vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);}
    vk_recorder_flush(d);
    d->fn.DeviceWaitIdle(d->device);vk_poll(d);
    vk_run_deferred(d);
}
void vk_barrier(Device *d,VkPipelineStageFlags2 src,VkAccessFlags2 sa,VkPipelineStageFlags2 dst,VkAccessFlags2 da){
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return;vk_end_rendering(d);
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};mb.srcStageMask=src;mb.srcAccessMask=sa;mb.dstStageMask=dst;mb.dstAccessMask=da;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.memoryBarrierCount=1;di.pMemoryBarriers=&mb;
    d->fn.CmdPipelineBarrier2(cmd,&di);d->barriers++;
}

/* ---------------------------------------------------------------- guest buffers */
Buffer *vk_buffer_of(Device *,fgo_device *dev,fgo_id id){return (Buffer*)fgo_device_payload(dev,id,FGO_KIND_BUFFER);}
/* The two threading options of this renderer: the guest stream on its own thread (FGO_VK_ASYNC_STREAM) and command
   recording on a second thread (FGO_VK_THREADED_RECORD). Both are on unless set to 0: validated on the Steam Deck and on Windows (
   battle main-thread work -11 %, two-mission loop and shutdown unchanged). */
static const char *threading_option(const char *name){
    const char *v=getenv(name);if(v&&*v)return v;
    return "1";
}
/* The device owner is the guest thread. With the asynchronous stream, the guest thread first waits until the stream thread
   executed everything queued (vk_async.h), and the stream thread counts as the owner while it executes those commands. */
static int owner_thread(void *p){Device *d=(Device*)p;const uint32_t t=fgo_host_thread_id();
    if(t==d->owner){vk_stream_drain(d);return 1;}
    return vk_stream_on_thread(d);}
static bool inside(const Buffer *b,uint64_t offset,uint64_t bytes){return offset<=b->size&&bytes<=b->size-offset;}
static fgo_status buffer_create(void *p,const fgo_buffer_desc *desc,void **out){
    Device *d=(Device*)p;if(!owner_thread(p)||!desc||!out||!desc->bytes)return FGO_INVALID;*out=nullptr;
    Buffer *b=new Buffer();fgo_status s=vk_buffer_create(d,desc->bytes,desc->cpu_visible!=0,b);if(s){delete b;return s;}
    *out=b;return FGO_OK;
}
static fgo_status buffer_map(void *p,void *payload,uint64_t offset,uint64_t bytes,void **out){
    Buffer *b=(Buffer*)payload;if(!owner_thread(p)||!b||!out||!inside(b,offset,bytes))return FGO_INVALID;
    if(!b->host_visible)return FGO_UNAVAILABLE;
    *out=(uint8_t*)b->mem.mapped+offset;return FGO_OK;
}
static fgo_status buffer_flush(void *p,void *payload,uint64_t offset,uint64_t bytes){
    Buffer *b=(Buffer*)payload;return owner_thread(p)&&b&&inside(b,offset,bytes)?FGO_OK:FGO_INVALID; /* host coherent memory */
}
static fgo_status buffer_write(void *p,void *payload,uint64_t offset,const void *in,uint64_t bytes){
    return owner_thread(p)&&payload&&in?vk_buffer_write((Device*)p,(Buffer*)payload,offset,in,bytes):FGO_INVALID;}
static fgo_status buffer_copy(void *p,void *sp,uint64_t so,void *tp,uint64_t to,uint64_t bytes){
    return owner_thread(p)&&sp&&tp?vk_buffer_copy((Device*)p,(Buffer*)sp,so,(Buffer*)tp,to,bytes):FGO_INVALID;}
static fgo_status buffer_read(void *p,void *payload,uint64_t offset,void *out,uint64_t bytes){
    return owner_thread(p)&&payload&&out?vk_buffer_read((Device*)p,(Buffer*)payload,offset,out,bytes):FGO_INVALID;}
static fgo_status buffer_address(void *p,void *payload,uint64_t *out){
    if(!owner_thread(p)||!payload||!out)return FGO_INVALID;
    *out=vk_buffer_address((Device*)p,(Buffer*)payload);return *out?FGO_OK:FGO_DRIVER_ERROR;}
static fgo_status buffer_resident(void *p,void *payload,uint32_t){return owner_thread(p)&&payload?FGO_OK:FGO_INVALID;}

/* ---------------------------------------------------------------- owned semantic surface (boot display) */
struct SemTexture { VkImage image=VK_NULL_HANDLE; Allocation mem; uint32_t width=0,height=0; };
static fgo_status texture_create(void *p,const fgo_texture_desc *desc,void **out){
    Device *d=(Device*)p;if(!owner_thread(p)||!desc||!out||!desc->width||!desc->height)return FGO_INVALID;
    if(desc->format!=FGO_FORMAT_RGBA8_UNORM||desc->rgba)return FGO_UNAVAILABLE; /* only the display's render target is used */
    SemTexture *t=new SemTexture();t->width=desc->width;t->height=desc->height;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.imageType=VK_IMAGE_TYPE_2D;ci.format=VK_FORMAT_R8G8B8A8_UNORM;ci.extent={desc->width,desc->height,1};
    ci.mipLevels=1;ci.arrayLayers=1;ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if(d->fn.CreateImage(d->device,&ci,nullptr,&t->image)!=VK_SUCCESS){delete t;return FGO_DRIVER_ERROR;}
    VkMemoryRequirements req;d->fn.GetImageMemoryRequirements(d->device,t->image,&req);
    if(!vk_allocate(d,POOL_IMAGE,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),&t->mem,false)){
        d->fn.DestroyImage(d->device,t->image,nullptr);delete t;return FGO_UNAVAILABLE;}
    d->fn.BindImageMemory(d->device,t->image,t->mem.memory,t->mem.offset);*out=t;return FGO_OK;
}
static fgo_status sampler_create(void *,const fgo_sampler_desc *,void **){return FGO_UNAVAILABLE;}
static void delete_resource(void *p,uint32_t kind,void *payload){
    Device *d=(Device*)p;if(!payload)return;
    if(kind==FGO_KIND_BUFFER){Buffer *b=(Buffer*)payload;d->buffer_epoch++;vk_defer(d,[d,b](){d->fn.DestroyBuffer(d->device,b->handle,nullptr);vk_free(d,b->mem);delete b;});}
    else if(kind==FGO_KIND_TEXTURE){SemTexture *t=(SemTexture*)payload;vk_defer(d,[d,t](){d->fn.DestroyImage(d->device,t->image,nullptr);vk_free(d,t->mem);delete t;});}
}
static fgo_status upload(void *,uint32_t,const uint8_t *,uint64_t vb,const uint8_t *,uint64_t ub){return vb||ub?FGO_UNAVAILABLE:FGO_OK;}
/* Owned semantic frames: the boot display only ever begins a frame and cancels it; a clear-only packet is executed for
   real, and draws of the owned fixture vocabulary are not part of this backend. */
static fgo_status submit_frame(void *p,const fgo_frame_packet *packet){
    Device *d=(Device*)p;if(!owner_thread(p)||!packet)return FGO_INVALID;
    if(packet->draw_count)return FGO_UNAVAILABLE;
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return FGO_DRIVER_ERROR;
    for(uint32_t i=0;i<packet->pass_count;++i){SemTexture *t=(SemTexture*)packet->passes[i].target;if(!t)continue;
        VkImageMemoryBarrier2 ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};ib.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;ib.dstStageMask=VK_PIPELINE_STAGE_2_CLEAR_BIT;
        ib.dstAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;ib.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;ib.newLayout=VK_IMAGE_LAYOUT_GENERAL;ib.image=t->image;ib.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.imageMemoryBarrierCount=1;di.pImageMemoryBarriers=&ib;d->fn.CmdPipelineBarrier2(cmd,&di);
        VkClearColorValue cv;memcpy(cv.float32,packet->passes[i].pass.clear_rgba,16);VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        d->fn.CmdClearColorImage(cmd,t->image,VK_IMAGE_LAYOUT_GENERAL,&cv,1,&r);}
    return vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);
}
static fgo_status poll(void *p,uint32_t,uint32_t *result){Device *d=(Device*)p;vk_poll(d);*result=d->completed>=d->serial?FGO_POLL_READY:FGO_POLL_PENDING;return FGO_OK;}
static fgo_status capture(void *,uint32_t,uint8_t *,uint64_t){return FGO_UNAVAILABLE;}
static void yield_thread(void *){fgo_host_yield();}
static fgo_status wait_idle(void *p){Device *d=(Device*)p;fgo_status s=vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);if(s)return s;
    vk_recorder_flush(d);VkResult r=d->fn.DeviceWaitIdle(d->device);vk_poll(d);return vk_result(d,r,"shutdown vkDeviceWaitIdle");}

/* ---------------------------------------------------------------- surface (shared window module, same as GL) */
static fgo_status surface_info(void *p,fgo_surface_info *out){
    Device *d=(Device*)p;if(!owner_thread(p)||!out)return FGO_INVALID;
    fgo_surface_info m={0};m.version=1;m.backend=3;m.windowed=1;
    if(d->surface_close_requested||d->win->close_requested()){m.close_requested=1;*out=m;return FGO_OK;}
    uint32_t cw=0,ch=0;d->win->client_size(&cw,&ch);
    if(!cw||!ch)return FGO_UNAVAILABLE;
    m.client_width=cw;m.client_height=ch;m.presentable=1;
    /* Report the actual window pixels even with scaling. The separate render
       dimensions describe the fixed guest drawable, never a fabricated measurement. */
    m.scaled_presentation=d->scaled_presentation?1u:0u;
    *out=m;return FGO_OK;
}
static fgo_status surface_pump(void *p,fgo_surface_info *out){
    Device *d=(Device*)p;if(!owner_thread(p)||!out)return FGO_INVALID;
    const uint32_t count=d->win->pump(128);
    fgo_status s=surface_info(p,out);if(!s)out->messages_pumped=count;return s;
}
static fgo_status pointer_sink(void *p,fgo_pointer_sink sink,void *user){if(!owner_thread(p))return FGO_INVALID;return ((Device*)p)->win->set_pointer_sink(sink,user);}
static fgo_status input_sink(void *p,fgo_host_input_sink sink,void *user){if(!owner_thread(p))return FGO_INVALID;return ((Device*)p)->win->set_input_sink(sink,user);}
static fgo_status overlay(void *p,const fgo_overlay_frame *frame,fgo_overlay_target *target){return vk_overlay_set((Device*)p,frame,target);}
static fgo_status window_mode(void *p,uint32_t mode){if(!owner_thread(p))return FGO_INVALID;Device *d=(Device*)p;
    /* Win32: a chosen window mode presents the frame scaled into the window, aspect kept (the window need not be the frame's size) */
    if(!strcmp(d->win->name(),"win32")&&!d->scaled_presentation){d->scaled_presentation=true;d->preserve_aspect=true;d->win->set_content(d->desc.width,d->desc.height);}
    fgo_status s=d->win->set_mode(mode,d->desc.width,d->desc.height);if(!s)d->swap_dirty=true;return s;}
static fgo_status surface_activate(void *p){if(!owner_thread(p))return FGO_INVALID;Device *d=(Device*)p;
    fgo_status s=d->win->activate();
    if(!s&&d->scaled_presentation){const char *fill=getenv("FGO_VK_WINDOW_FILL");d->win->place_scaled(d->desc.width,d->desc.height,fill&&!strcmp(fill,"1"));}
    return s;}
static fgo_status post_key(void *p,uint32_t code,uint32_t down){if(!owner_thread(p))return FGO_INVALID;return ((Device*)p)->win->post_key(code,(int)down);}

/* ---------------------------------------------------------------- presentation (vk_swapchain.cpp, or Rust) */
void vk_swapchain_made(Device *d,uint32_t cw,uint32_t ch){
    fprintf(stderr,"[fgo.display] stage=swapchain backend=3 render=%ux%u pixels=%ux%u drawable=%ux%u status=0\n",d->desc.width,d->desc.height,cw,ch,d->swap_extent.width,d->swap_extent.height);
}
fgo_status vk_present_image(Device *d,VkImage image,VkFormat format,uint32_t width,uint32_t height,bool *presented){
    fgo_status s=vk_swapchain_present(d,image,format,width,height,presented);if(s||!*presented)return s;
#ifdef __ANDROID__
    if(d->present_count==1)fgo_android_renderer_event("present","first frame presented");
#endif
    {static const uint64_t close_at=[]{const char *v=getenv("FGO_VK_CLOSE_AT_PRESENT");return v?strtoull(v,nullptr,10):0ull;}();
     if(close_at&&d->present_count==close_at){logf(d,1,"FGO_VK_CLOSE_AT_PRESENT=%llu: the window reports a close request (diagnostics)",(unsigned long long)close_at);d->surface_close_requested=1;}}
    return FGO_OK;
}

/* ---------------------------------------------------------------- stream */
struct StreamSelf { Device *d; GLExec *e; };
/* A queued command failed: the next synchronous command fails with its status (once), and the failing name is logged. */
static fgo_status async_failure(Device *d){
    const char *name=nullptr;fgo_status s=vk_stream_failure(d,&name);
    if(name)logf(d,3,"Vulkan stream thread: queued command %s failed with status %u; the stream stops",name,(unsigned)s);
    return s;
}
static fgo_status s_call(void *self,const char *name,const fgo_stream_args *a,uint64_t *r){
    StreamSelf *s=(StreamSelf*)self;if(fgo_status f=async_failure(s->d))return f;return gl_call(s->e,name,a,r);}
static int s_defer(void *self,const char *name,const fgo_stream_args *a){return vk_stream_defer(((StreamSelf*)self)->d,name,a);}
static fgo_status s_present(void *self){StreamSelf *s=(StreamSelf*)self;if(fgo_status f=async_failure(s->d))return f;{const fgo_status f=gl_present(s->e);if(!f)vk_stream_presented(s->d,s->e);return f;}}
static fgo_status s_stats(void *self,fgo_stream_stats *o){gl_stats(((StreamSelf*)self)->e,o);return FGO_OK;}
static fgo_status s_completed(void *self,uint64_t *p){*p=gl_completed_presents(((StreamSelf*)self)->e);return FGO_OK;}
static fgo_status s_close(void *self){StreamSelf *s=(StreamSelf*)self;
    if(s->d->async){StreamCounts n;vk_stream_stop(s->d,&n);
        logf(s->d,1,"Vulkan stream thread: %llu commands deferred (%llu payload bytes), %llu ownership checks, %llu waits for the stream thread (%.1f ms), %llu waits for ring space",
             (unsigned long long)n.deferred,(unsigned long long)n.payload_bytes,(unsigned long long)n.drains,(unsigned long long)n.drain_waits,
             (double)n.drain_ns/1e6,(unsigned long long)n.full_waits);}
    gl_close(s->e);s->d->stream=nullptr;delete s;return FGO_OK;}
static fgo_status stream_open(void *p,fgo_device *dev,const char *vocabulary,const char *capture_dir,fgo_stream_ops *ops,void **self){
    Device *d=(Device*)p;if(!owner_thread(p)||!vocabulary||!ops||!self)return FGO_INVALID;
    if(strcmp(vocabulary,"guest-gl45"))return FGO_UNAVAILABLE;
    if(d->stream)return FGO_INVALID;
    GLExec *e=gl_open(d,dev,capture_dir);if(!e)return FGO_UNAVAILABLE;
    if(!d->scaler)vk_scaler_init(d,capture_dir);
    if(capture_dir)d->capture_dir=capture_dir;
    StreamSelf *s=new StreamSelf{d,e};d->stream=e;
    *ops=fgo_stream_ops{s_call,s_present,s_stats,s_close,s_completed,nullptr};*self=s;
    {const char *as=threading_option("FGO_VK_ASYNC_STREAM");
     if(as&&*as&&strcmp(as,"0")){/* some frames of commands: larger, and no write finds its line in the processor's cache */
         vk_stream_start(d,e,gl_call,(size_t)8<<20);ops->defer=s_defer;
         logf(d,1,"Vulkan: guest stream executed on its own thread (FGO_VK_ASYNC_STREAM=1, 8 MiB command ring)");}}
    return FGO_OK;
}

/* ---------------------------------------------------------------- device creation */
static void destroy(void *p){
    Device *d=(Device*)p;if(!d)return;
    logf(d,0,"Vulkan release on thread %u (device owner thread %u)",fgo_host_thread_id(),d->owner);
    vk_note_hooks(d); /* injected libraries can arrive after the device was created */
    vk_recorder_stop(d);
    if(d->device){VkResult idle=d->fn.DeviceWaitIdle(d->device);vk_poll(d);
        logf(d,idle==VK_SUCCESS?0:2,"Vulkan release: recorder joined=%u idle=%d submitted=%llu completed=%llu open=%u",
             d->rec?0u:1u,(int)idle,(unsigned long long)d->serial,(unsigned long long)d->completed,d->sub.open_cmd?1u:0u);
        vk_scaler_destroy(d);vk_overlay_destroy(d);
        logf(d,0,"Vulkan release: %zu deferred destructions",vk_deferred_count(d));
        vk_run_deferred(d);
        logf(d,0,"Vulkan release: ring and swapchain");
        vk_ring_release(d);
        vk_swapchain_destroy(d,true);
        /* Diagnostic A/B only. Surface lifetime requires all its swapchains
           gone and the instance alive (VUID-vkDestroySurfaceKHR-surface-01266),
           but does not require destroying the logical device first. */
        {const char *first=getenv("FGO_VK_SURFACE_FIRST");
         if(first&&!strcmp(first,"1")&&d->surface){
             logf(d,1,"Vulkan release: surface before device (FGO_VK_SURFACE_FIRST=1)");
             d->fn.DestroySurfaceKHR(d->instance,d->surface,nullptr);d->surface=VK_NULL_HANDLE;
         }}
        logf(d,0,"Vulkan release: command pools, memory, device");
        vk_submissions_release(d);
        /* V0.3.2: the renderer's own device memory (game buffers, textures, render targets, capture images; the SDKs'
           internal allocations are not included), for the resolution comparison */
        logf(d,1,"Vulkan device memory of the renderer: high water %.1f MiB, %.1f MiB at release, %llu allocations",
             (double)d->allocated_high_water/1048576.0,(double)d->allocated_bytes/1048576.0,(unsigned long long)d->allocation_count);
        logf(d,0,"Vulkan release: memory blocks");
        vk_memory_release(d);
        vk_report_objects(d);
        logf(d,0,"Vulkan release: device");
        vk_device_destroy(d);
        }
    logf(d,0,"Vulkan release: surface and instance");
    vk_instance_close(d);
    logf(d,0,"Vulkan release: window");
    /* The loader stays loaded until the process ends: unloading it also unloads the driver, whose own threads may still be
       finishing after vkDestroyInstance (an intermittent fault at session end, exit code 139 once in s10-q72vk1). */
    delete d->win;d->win=nullptr;logf(d,0,"Vulkan device released");delete d;
}
static fgo_status fail_init(Device *d,const char *why){logf(d,3,"Vulkan device unavailable: %s",why);return FGO_UNAVAILABLE;}
static fgo_status initialize(Device *d){
    if(fgo_status made=vk_instance_open(d))return made;
    CHECK(d,d->win->create_surface(d->instance,d->fn.GetInstanceProcAddr,&d->surface),"surface of the presentation window");
    if(fgo_status opened=vk_device_open(d))return opened;
    if(const char *missing=vk_device_functions(d)){char why[96];snprintf(why,sizeof why,"device function vk%s missing",missing);return fail_init(d,why);}
    {fgo_temporal_status ts{};ts.available=(upscale_built(UPSCALER_FSR2)?2u:0u)|(upscale_built(UPSCALER_DLSS)&&d->props.vendorID==0x10DE?4u:0u)|
        (upscale_built(UPSCALER_FFX)&&upscale_ffx_runtime_present()?8u:0u);fgo_temporal_publish(&ts);}
    /* NVIDIA DLSS is offered only when NGX really initialises here (the runtime found, the driver and GPU accepting it):
       a probe creates the backend and shuts it down again (NGX is initialised per use, as the live switching does); the
       reason of a refusal is logged and published for the menu. */
    {fgo_temporal_status ts{};fgo_temporal_latest(&ts);
     if((ts.available&4u)&&!(getenv("FGO_VK_DLSS_PROBE")&&!strcmp(getenv("FGO_VK_DLSS_PROBE"),"0"))){
        std::string why;UpscaleBackend *probe=upscale_create_dlss(d,0,&why);
        if(probe){delete probe;logf(d,1,"NVIDIA DLSS: NGX initialised (the bundled or configured runtime was found): DLSS and DLAA are offered");}
        else{ts.available&=~4u;snprintf(ts.dlss_reason,sizeof ts.dlss_reason,"%s",why.c_str());fgo_temporal_publish(&ts);
             logf(d,2,"NVIDIA DLSS is not offered: %s",why.c_str());}}}
#ifdef VK_QCOM_tile_properties
    if(d->has_tiles){d->tile_properties=(void*)d->fn.GetDeviceProcAddr(d->device,"vkGetDynamicRenderingTilePropertiesQCOM");
        logf(d,1,"Vulkan: VK_QCOM_tile_properties enabled for the pass census (FGO_VK_TILE_PROPERTIES=1)%s",d->tile_properties?"":", but the function is missing");}
#endif
    if(d->has_eds3){d->fn.CmdSetColorBlendEnableEXT=(PFN_vkCmdSetColorBlendEnableEXT)d->fn.GetDeviceProcAddr(d->device,"vkCmdSetColorBlendEnableEXT");
        d->fn.CmdSetColorBlendEquationEXT=(PFN_vkCmdSetColorBlendEquationEXT)d->fn.GetDeviceProcAddr(d->device,"vkCmdSetColorBlendEquationEXT");
        d->fn.CmdSetColorWriteMaskEXT=(PFN_vkCmdSetColorWriteMaskEXT)d->fn.GetDeviceProcAddr(d->device,"vkCmdSetColorWriteMaskEXT");
        if(!d->fn.CmdSetColorBlendEnableEXT||!d->fn.CmdSetColorBlendEquationEXT||!d->fn.CmdSetColorWriteMaskEXT)d->has_eds3=false;}
    {const char *ct=getenv("FGO_VK_CALL_TIMING");if(ct&&!strcmp(ct,"1"))vk_time_calls(d);}
    {const char *to=getenv("FGO_VK_TRACK_OBJECTS");if(to&&!strcmp(to,"1"))vk_track_objects(d);}
    {const char *tr=threading_option("FGO_VK_THREADED_RECORD");if(tr&&(!strcmp(tr,"1")||!strcmp(tr,"inline"))&&vk_recorder_start(d,!strcmp(tr,"inline")))logf(d,1,"Vulkan command recording on a second thread (FGO_VK_THREADED_RECORD=1)");}
    d->fn.GetDeviceQueue(d->device,d->queue_family,0,&d->queue);
    VkPhysicalDeviceSubgroupProperties sp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};p2.pNext=&sp;
    d->fn.GetPhysicalDeviceProperties2(d->physical,&p2);d->subgroup_size=sp.subgroupSize;
    VkPhysicalDeviceDriverProperties dp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};p2.pNext=&dp;d->fn.GetPhysicalDeviceProperties2(d->physical,&p2);d->driver_info=std::string(dp.driverName)+" "+dp.driverInfo;
    {char u[2*VK_UUID_SIZE+1];for(int i=0;i<VK_UUID_SIZE;++i)snprintf(u+2*i,3,"%02x",d->props.pipelineCacheUUID[i]);
     logf(d,0,"Vulkan driver: %s %s (driverID %d, driverVersion 0x%08x), device %s, API %u.%u.%u, pipeline cache UUID %s",dp.driverName,dp.driverInfo,(int)dp.driverID,d->props.driverVersion,
          d->props.deviceName,VK_API_VERSION_MAJOR(d->props.apiVersion),VK_API_VERSION_MINOR(d->props.apiVersion),VK_API_VERSION_PATCH(d->props.apiVersion),u);
#ifdef __ANDROID__
     char info[VK_MAX_DRIVER_INFO_SIZE];snprintf(info,sizeof info,"%s",dp.driverInfo);for(char *c=info;*c;++c)if(*c=='\n'||*c=='\r')*c=' '; /* some drivers return several lines */
     char detail[900];snprintf(detail,sizeof detail,"deviceName=%s\ndriverName=%s\ndriverInfo=%s\ndriverID=%d\napiVersion=%u.%u.%u\ndriverVersion=0x%08x\nvendorID=0x%04x\ndeviceID=0x%04x\npipelineCacheUUID=%s",
        d->props.deviceName,dp.driverName,info,(int)dp.driverID,VK_API_VERSION_MAJOR(d->props.apiVersion),VK_API_VERSION_MINOR(d->props.apiVersion),VK_API_VERSION_PATCH(d->props.apiVersion),
        d->props.driverVersion,d->props.vendorID,d->props.deviceID,u);
     fgo_android_renderer_event("device",detail);
#endif
    }
    /* memory policy for guest buffers. Host-visible guest buffers (the image maps them write-only, persistently) go to
       device-local host-visible memory when the device exposes all of its memory that way (resizable BAR or a unified
       memory device); otherwise to system memory. FGO_VK_HOST_BUFFERS=vram|sysmem overrides. */
    d->host_buffer_type=d->staging_type=vk_device_host_memory(d);
    /* submission objects */
    if(fgo_status started=vk_submissions_start(d))return started;
    if(!vk_ring_start(d))return fail_init(d,"no memory for the upload ring");
    fgo_status s=vk_swapchain_create(d);if(s)return s;
    logf(d,0,"Vulkan device: %s, driver %s, API %u.%u.%u, subgroup %u; optional: dynamic blend %s, custom border colors %s, float atomics %s, 8-bit indices %s",
         d->device_name.c_str(),d->driver_info.c_str(),VK_API_VERSION_MAJOR(d->props.apiVersion),VK_API_VERSION_MINOR(d->props.apiVersion),VK_API_VERSION_PATCH(d->props.apiVersion),
         d->subgroup_size,d->has_eds3?"yes":"no",d->has_custom_border?"yes":"no",d->float_atomic_add?"yes":"no",d->has_index_uint8?"yes":"no");
    return FGO_OK;
}
}

extern "C" fgo_status fgo_vk3_create(const fgo_device_desc *desc,void **out,fgo_semantic_ops *ops){
    if(!desc||!out||!ops||!desc->width||!desc->height||desc->width>4096||desc->height>4096)return FGO_INVALID;
    Device *d=new Device();d->desc=*desc;d->log=desc->diagnostics;d->owner=fgo_host_thread_id();
    {const char *sc=getenv("FGO_VK_SCALER");d->scaled_presentation=sc&&*sc;}
    {const char *why="";d->win=vk_window_make(&why);
     if(!d->win){logf(d,3,"Vulkan presentation window unavailable: %s",why);delete d;return FGO_UNAVAILABLE;}
     if(!d->win->create(desc->width,desc->height,"Project Chaldea")){logf(d,3,"Vulkan presentation window (%s) could not be created: %s",d->win->name(),d->win->error());delete d->win;delete d;return FGO_UNAVAILABLE;}
     if(!strcmp(d->win->name(),"sdl3")||!strcmp(d->win->name(),"ps4")){d->scaled_presentation=true;d->preserve_aspect=true;}
     /* Win32: a game frame larger than its monitor's work area (a 2560x1440 or 3840x2160 output on a smaller display) is
        presented scaled into a window that fits, with its aspect kept (the 16:9 frame inside bars on another shape) and
        pointer positions normalised to the picture; the frame itself keeps its full size. FGO_VK_SCALER also selects
        scaled presentation, now with the aspect kept too. */
     if(!strcmp(d->win->name(),"win32")){uint32_t mw=0,mh=0,ww=0,wh=0,hz=0;
        if(d->win->monitor(&mw,&mh,&ww,&wh,&hz)&&(desc->width>ww||desc->height>wh)&&!d->scaled_presentation){d->scaled_presentation=true;
            logf(d,1,"game frame %ux%u is larger than the monitor's work area %ux%u (monitor %ux%u, %u Hz): presented scaled, aspect kept",desc->width,desc->height,ww,wh,mw,mh,hz);}
        if(d->scaled_presentation){d->preserve_aspect=true;d->win->set_content(desc->width,desc->height);}}
     if(strcmp(d->win->name(),"win32"))logf(d,1,"Vulkan presentation window: %s",d->win->name());}
    fgo_status s=initialize(d);if(s){destroy(d);return s;}
    fgo_semantic_ops o{};
    o.owner_thread=owner_thread;o.yield_thread=yield_thread;o.texture=texture_create;o.sampler=sampler_create;o.delete_resource=delete_resource;
    o.upload=upload;o.submit=submit_frame;o.poll=poll;o.capture=capture;o.wait_idle=wait_idle;o.destroy=destroy;o.surface_info=surface_info;o.surface_pump=surface_pump;
    o.buffer=buffer_create;o.buffer_map=buffer_map;o.buffer_read=buffer_read;o.buffer_write=buffer_write;o.buffer_flush=buffer_flush;o.buffer_address=buffer_address;
    o.buffer_resident=buffer_resident;o.stream_open=stream_open;o.pointer_sink=pointer_sink;o.buffer_copy=buffer_copy;o.input_sink=input_sink;o.overlay=overlay;o.window_mode=window_mode;
    o.surface_activate=surface_activate;o.post_key=post_key;
    *ops=o;*out=d;return FGO_OK;
}
