#include "boot_display.h"
#include "renderer_bridge.h"
#include <stdio.h>
#include <string.h>
#ifdef FGO_TEST_SDL3_VIDEO
#include <SDL3/SDL.h>
#endif
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif
#define CHECK(x) do{if(!(x)){fprintf(stderr,"boot display line %d: %s\n",__LINE__,#x);return 1;}}while(0)
typedef struct { fgo_runtime *runtime; uint32_t captures,failed; } output;
static void capture(void *user,uint64_t frame,const uint8_t *rgba,uint64_t bytes) {
    output *out=user;out->captures++;
    if(frame!=1 || bytes!=UINT64_C(1920)*1080*4){out->failed=1;return;}
    for(uint64_t i=0;i<bytes;i+=4)if(rgba[i]!=255 || rgba[i+1] || rgba[i+2] || rgba[i+3]!=255){out->failed=1;break;}
    if(fgo_runtime_write(out->runtime,FGO_ROOT_CACHE,"boot-display/owned-clear.rgba",rgba,bytes))out->failed=1;
}
static void log_message(void *user,uint32_t severity,const char *message){(void)user;fprintf(stderr,"[%u] %s\n",severity,message);}

typedef struct { fgo_boot_display *display; fgo_status status; } foreign_probe;
#ifdef _WIN32
static DWORD WINAPI foreign_info(void *user) {
#else
static void *foreign_info(void *user) {
#endif
    foreign_probe *probe=user;fgo_surface_info info={0};
    probe->status=fgo_boot_display_info(probe->display,&info);
    return 0;
}
static fgo_status foreign_info_status(fgo_boot_display *display) {
    foreign_probe probe={display,FGO_OK};
#ifdef _WIN32
    HANDLE thread=CreateThread(NULL,0,foreign_info,&probe,0,NULL);
    if(!thread)return FGO_IO_ERROR;
    DWORD waited=WaitForSingleObject(thread,INFINITE);
    int closed=CloseHandle(thread)!=0;
    if(waited!=WAIT_OBJECT_0 || !closed)return FGO_IO_ERROR;
#else
    pthread_t thread;
    if(pthread_create(&thread,NULL,foreign_info,&probe))return FGO_IO_ERROR;
    if(pthread_join(thread,NULL))return FGO_IO_ERROR;
#endif
    return probe.status;
}
static int vulkan_surface_matches(const fgo_surface_info *info,uint32_t width,uint32_t height) {
    return info->backend==3 && info->presentable && info->windowed && !info->close_requested &&
        info->client_width>0 && info->client_height>0 && info->render_width==width && info->render_height==height &&
        ((info->client_width==width && info->client_height==height) || info->scaled_presentation);
}
/* Actual owned runtime Vulkan surface and boot-display lifecycle. This path does not submit a semantic capture:
   backend 3 explicitly reports that operation unavailable. Existing gl/vk capture cases below stay unchanged. */
static int vulkan_display(int argc,char **argv) {
    CHECK(argc==4 || argc==5);
    const char *mode=argc==5?argv[4]:"hdtv1080";uint32_t width=1920,height=1080;
    if(!strcmp(mode,"hdtv720")){width=1280;height=720;}
    else if(!strcmp(mode,"wqhd")){width=2560;height=1440;}
    else CHECK(!strcmp(mode,"hdtv1080"));
    fgo_runtime_desc desc={0};desc.data_root_utf8=argv[2];desc.writable_root_utf8=argv[3];
    desc.startup_timeout_ns=UINT64_C(10000000000);fgo_runtime_config_default(&desc.config);
    desc.config.width=width;desc.config.height=height;desc.config.backend=3;
    desc.diagnostics=(fgo_diagnostics){log_message,NULL};
    fgo_runtime *runtime=NULL;CHECK(fgo_runtime_create(&desc,&runtime)==FGO_OK);
    fgo_status started=fgo_runtime_start(runtime);
    if(started==FGO_UNAVAILABLE){
        fprintf(stderr,"FGO_TEST_HARDWARE_UNAVAILABLE: owned Vulkan display could not start (status %u)\n",started);
        (void)fgo_runtime_destroy(runtime);return 3;
    }
    CHECK(started==FGO_OK);
    fgo_surface_info initial={0};fgo_device *device=fgo_runtime_graphics(runtime);
    CHECK(fgo_device_surface_info(device,&initial)==FGO_OK && vulkan_surface_matches(&initial,width,height));
    fprintf(stderr,"measured owned Vulkan surface pixels %ux%u; render %ux%u; scaled presentation %u\n",
        initial.client_width,initial.client_height,initial.render_width,initial.render_height,initial.scaled_presentation);
    fgo_boot_display *display=NULL;fgo_boot_display_desc dd={1,runtime,width,height,FGO_BOOT_DISPLAY_EXCLUSIVE};
    CHECK(fgo_boot_display_create(&dd,&display)==FGO_UNAVAILABLE && !display);
    dd.mode=FGO_BOOT_DISPLAY_WINDOWED;dd.client_width=width-1;
    CHECK(fgo_boot_display_create(&dd,&display)==FGO_UNAVAILABLE && !display);
    dd.client_width=width;CHECK(fgo_boot_display_create(&dd,&display)==FGO_OK && display);
    CHECK(foreign_info_status(display)==FGO_INVALID);
    fgo_surface_info info={0};CHECK(fgo_boot_display_info(display,&info)==FGO_OK && vulkan_surface_matches(&info,width,height));
    CHECK(fgo_boot_display_pump(display,&info)==FGO_OK && info.messages_pumped<=128 && vulkan_surface_matches(&info,width,height));
    fgo_boot_renderer_surface prepared={0};
    CHECK(fgo_boot_renderer_prepare(display,width-1,height,&prepared)==FGO_UNAVAILABLE && !prepared.measured_surface);
    CHECK(fgo_boot_renderer_prepare(display,width,height-1,&prepared)==FGO_UNAVAILABLE && !prepared.measured_surface);
    CHECK(fgo_boot_renderer_prepare(display,width,height,&prepared)==FGO_OK && prepared.measured_surface && prepared.owned_device &&
        prepared.width==width && prepared.height==height && !prepared.guest_window_callbacks);
    const float red[]={1,0,0,1};CHECK(fgo_boot_display_cancel(display)==FGO_INVALID);
    CHECK(fgo_boot_display_begin(display,red,1)==FGO_OK && fgo_boot_display_drain(display)==FGO_INVALID);
    CHECK(fgo_boot_display_cancel(display)==FGO_OK && fgo_boot_display_drain(display)==FGO_OK);
    CHECK(fgo_boot_display_cancel(display)==FGO_INVALID);
    fgo_frame_stats frames={0};fgo_device_stats(device,&frames);CHECK(!frames.submitted && !frames.completed);
    fgo_boot_display_stats stats={0};CHECK(fgo_boot_display_snapshot(display,&stats)==FGO_OK && stats.pumps==1 &&
        stats.cancelled_frames==1 && !stats.semantic_frames && !stats.semantic_draws);
    uint32_t resize_attempted=0,letterbox=0;
#ifdef FGO_TEST_SDL3_VIDEO
    /* Only this process's owned SDL test window. A compositor may decline a
       requested size; log the measured result and keep its original render mode. */
    int window_count=0;SDL_Window **windows=SDL_GetWindows(&window_count);
    if(windows&&window_count==1&&info.scaled_presentation){
        resize_attempted=1;int resized=SDL_SetWindowFullscreen(windows[0],false);resized=SDL_SyncWindow(windows[0])&&resized;
        resized=SDL_SetWindowSize(windows[0],1000,800)&&resized;resized=SDL_SyncWindow(windows[0])&&resized;
        CHECK(fgo_boot_display_pump(display,&info)==FGO_OK&&vulkan_surface_matches(&info,width,height));
        letterbox=(uint64_t)info.client_width*height!=(uint64_t)info.client_height*width;
        fprintf(stderr,"owned Vulkan resize status=%u pixels=%ux%u render=%ux%u letterbox=%u\n",resized?0u:2u,info.client_width,info.client_height,width,height,letterbox);
        CHECK(fgo_boot_renderer_prepare(display,width,height,&prepared)==FGO_OK);
        CHECK(fgo_boot_display_begin(display,red,1)==FGO_OK&&fgo_boot_display_cancel(display)==FGO_OK);
    }
    SDL_free(windows);
#endif
    /* Exercise the real swapchain copy/scaling path with three owned clear
       frames, without loading original code, shaders, assets or any save. */
    fgo_stream *stream=NULL;CHECK(fgo_device_stream_open(device,"guest-gl45",NULL,&stream)==FGO_OK);
    fgo_stream_args args={0};uint64_t result=0;args.x[0]=UINT32_C(0x3f800000);args.x[3]=UINT32_C(0x3f800000);
    CHECK(fgo_stream_call(stream,"glClearColor",&args,&result)==FGO_OK);
    memset(&args,0,sizeof args);args.i[0]=UINT32_C(0x4000); /* GL_COLOR_BUFFER_BIT */
    for(unsigned frame=0;frame<3;frame++){
        CHECK(fgo_stream_call(stream,"glClear",&args,&result)==FGO_OK);
        CHECK(fgo_stream_present(stream)==FGO_OK);
    }
    fgo_stream_stats stream_stats={0};CHECK(fgo_stream_snapshot(stream,&stream_stats)==FGO_OK&&stream_stats.presents==3&&!stream_stats.errors&&!stream_stats.unavailable);
    CHECK(fgo_stream_close(stream)==FGO_OK&&fgo_boot_display_drain(display)==FGO_OK);
    char report[768];int n=snprintf(report,sizeof report,
        "{\"backend\":\"vulkan\",\"mode\":\"%s\",\"clientWidth\":%u,\"clientHeight\":%u,\"renderWidth\":%u,\"renderHeight\":%u,"
        "\"scaledPresentation\":%u,\"measuredSurface\":true,\"rendererPrepared\":true,\"foreignThreadRefused\":true,"
        "\"ownedFrameCancelled\":true,\"ownedPresents\":3,\"ownedResizeAttempted\":%u,\"letterboxPresented\":%u,\"semanticCaptureVerified\":false,\"guestScene\":false}\n",
        mode,info.client_width,info.client_height,width,height,info.scaled_presentation,resize_attempted,letterbox);
    CHECK(n>0 && n<(int)sizeof report && fgo_runtime_write(runtime,FGO_ROOT_LOG,"boot-display/result.json",report,(uint64_t)n)==FGO_OK);
    CHECK(fgo_boot_display_destroy(display)==FGO_OK);
    CHECK(fgo_runtime_stop(runtime)==FGO_OK && fgo_runtime_destroy(runtime)==FGO_OK);
    printf("owned Vulkan boot display PASS: %s render %ux%u; begin/cancel/drain, renderer prepare, foreign-thread guard, three owned presents\n",mode,width,height);
    return 0;
}
int main(int argc,char **argv) {
    if(argc>1 && !strcmp(argv[1],"vulkan"))return vulkan_display(argc,argv);
    CHECK(argc==4 && (!strcmp(argv[1],"gl") || !strcmp(argv[1],"vk")));
    output out={0};fgo_runtime_desc desc={0};desc.data_root_utf8=argv[2];desc.writable_root_utf8=argv[3];
    desc.startup_timeout_ns=UINT64_C(10000000000);
    fgo_runtime_config_default(&desc.config);desc.config.width=1920;desc.config.height=1080;desc.config.backend=!strcmp(argv[1],"gl") ? 1:2;
    desc.capture=capture;desc.capture_user=&out;desc.diagnostics=(fgo_diagnostics){log_message,NULL};
    fgo_runtime *runtime=NULL;CHECK(fgo_runtime_create(&desc,&runtime)==FGO_OK);out.runtime=runtime;
    CHECK(fgo_runtime_start(runtime)==FGO_OK);
    fgo_surface_info initial_surface={0};CHECK(fgo_device_surface_info(fgo_runtime_graphics(runtime),&initial_surface)==FGO_OK);
    fprintf(stderr,"measured owned surface %ux%u; render target %ux%u\n",initial_surface.client_width,initial_surface.client_height,initial_surface.render_width,initial_surface.render_height);
    fgo_boot_display *display=NULL;fgo_boot_display_desc display_desc={1,runtime,1920,1080,FGO_BOOT_DISPLAY_EXCLUSIVE};
    CHECK(fgo_boot_display_create(&display_desc,&display)==FGO_UNAVAILABLE && !display);
    display_desc.mode=FGO_BOOT_DISPLAY_WINDOWED;display_desc.client_width=1919;
    CHECK(fgo_boot_display_create(&display_desc,&display)==FGO_UNAVAILABLE && !display);
    display_desc.client_width=1920;
    CHECK(fgo_boot_display_create(&display_desc,&display)==FGO_OK && display);
    fgo_surface_info info;CHECK(fgo_boot_display_info(display,&info)==FGO_OK && info.presentable && info.windowed &&
        info.client_width==1920 && info.client_height==1080 && info.render_width==1920 && info.render_height==1080);
    CHECK(fgo_boot_display_pump(display,&info)==FGO_OK && info.messages_pumped<=128);
    fgo_boot_render_capabilities caps;CHECK(fgo_boot_display_capabilities(display,&caps)==FGO_OK && caps.rgba8_unorm && caps.frame_fences &&
        !caps.legacy_gl_extension_namespace && !caps.compatibility_profile && !caps.robust_access && !caps.guest_window_callbacks);
    int32_t extensions=12345;CHECK(fgo_boot_display_gl_integer(display,0x821d,&extensions)==FGO_UNAVAILABLE && extensions==12345);
    const char *extension="unchanged";CHECK(fgo_boot_display_gl_extension(display,0,&extension)==FGO_UNAVAILABLE && !strcmp(extension,"unchanged"));
    const float red[]={1,0,0,1};
    CHECK(fgo_boot_display_cancel(display)==FGO_INVALID);
    CHECK(fgo_boot_display_begin(display,red,1)==FGO_OK);
    CHECK(fgo_boot_display_drain(display)==FGO_INVALID);
    fgo_device *device=NULL;CHECK(fgo_boot_display_device(display,&device)==FGO_OK);
    CHECK(fgo_frame_flush(device)==FGO_OK); /* Actual upload is still unsubmitted. */
    CHECK(fgo_boot_display_cancel(display)==FGO_OK && fgo_boot_display_drain(display)==FGO_OK);
    fgo_frame_stats frames;fgo_device_stats(device,&frames);CHECK(!frames.submitted && !frames.completed && !out.captures);
    CHECK(fgo_boot_display_cancel(display)==FGO_INVALID);
    CHECK(fgo_boot_display_begin(display,red,1)==FGO_OK);
    CHECK(fgo_boot_display_end(display)==FGO_OK && fgo_boot_display_drain(display)==FGO_OK);
    CHECK(out.captures==1 && !out.failed);
    fgo_boot_display_stats stats;CHECK(fgo_boot_display_snapshot(display,&stats)==FGO_OK && stats.semantic_frames==1 &&
        !stats.semantic_draws && stats.unsupported_legacy_queries==2 && stats.cancelled_frames==1);
    char report[512];int n=snprintf(report,sizeof report,"{\"backend\":\"%s\",\"clientWidth\":1920,\"clientHeight\":1080,\"measuredSurface\":true,\"ownedClearFrame\":true,\"readbackBytes\":8294400,\"allPixelsExactRed\":true,\"guestScene\":false,\"guestGLCountQueryBridged\":false,\"legacyExtensionQuery\":\"UNAVAILABLE\"}\n",argv[1]);
    CHECK(n>0 && n<(int)sizeof report && fgo_runtime_write(runtime,FGO_ROOT_LOG,"boot-display/result.json",report,(uint64_t)n)==FGO_OK);
    CHECK(fgo_boot_display_destroy(display)==FGO_OK);
    CHECK(fgo_runtime_stop(runtime)==FGO_OK && fgo_runtime_destroy(runtime)==FGO_OK);
    puts("owned boot display PASS: measured1920x1080, boundedpump, Renderer002 clear/pass/present/readback; legacyGL extension query remains UNAVAILABLE, no guestscene claim");
    return 0;
}
