/* Owned real source-image presentation. Captures are native GPU-source pixels,
   not frontbuffer readback. Driver-forwarded offsets prove the submitted Y
   conversion; no game image, dummy frame packet, draw or swapchain usage change. */
#include "guest_vk_sync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define PTR(p) ((uint64_t)(uintptr_t)(p))
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"Vulkan present line%d: %s\n",__LINE__,#x); goto failed; } ++checks; } while (0)
static PFN_vkGetDeviceProcAddr native_proc;
static PFN_vkAcquireNextImageKHR native_acquire;
static PFN_vkQueueSubmit native_submit;
static PFN_vkQueuePresentKHR native_present;
static PFN_vkCmdBlitImage native_blit;
static PFN_vkWaitForFences native_wait;
static PFN_vkQueueWaitIdle native_idle;
static VkFence last_acquire_fence;
static VkSemaphore submit_signal,per_image_signal[64];
static VkImage blit_source,blit_destination;
static VkImageBlit observed_blit;
static uint32_t acquire_calls,submit_calls,present_calls,blit_calls,observer_error;
static uint32_t report_render_timeout,report_acquire_error,report_acquire_timeout,report_idle_error;
static uint32_t reported_render_timeouts,reported_acquire_errors,reported_acquire_timeouts,reported_idle_errors;
static VKAPI_ATTR VkResult VKAPI_CALL acquire_observer(VkDevice device,VkSwapchainKHR swapchain,uint64_t timeout,
    VkSemaphore semaphore,VkFence fence,uint32_t *index) {
    VkResult result=native_acquire(device,swapchain,timeout,semaphore,fence,index);
    ++acquire_calls;last_acquire_fence=fence;if(semaphore||!fence)observer_error=1;
    if(report_acquire_error&&(result==VK_SUCCESS||result==VK_SUBOPTIMAL_KHR)){
        --report_acquire_error;++reported_acquire_errors;return VK_ERROR_OUT_OF_DATE_KHR;
    }
    return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL submit_observer(VkQueue queue,uint32_t count,const VkSubmitInfo *submits,VkFence fence) {
    VkResult result=native_submit(queue,count,submits,fence);
    if(result==VK_SUCCESS&&count==1&&submits->signalSemaphoreCount==1){
        ++submit_calls;submit_signal=submits->pSignalSemaphores[0];
        if(submits->commandBufferCount!=1||!fence||submits->waitSemaphoreCount)observer_error=1;
    }
    return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL present_observer(VkQueue queue,const VkPresentInfoKHR *present) {
    VkResult result=native_present(queue,present);
    if(result==VK_SUCCESS||result==VK_SUBOPTIMAL_KHR){
        ++present_calls;
        if(present->swapchainCount!=1||present->waitSemaphoreCount!=1||present->pWaitSemaphores[0]!=submit_signal)observer_error=1;
        else{uint32_t index=present->pImageIndices[0];if(index>=64)observer_error=1;
            else if(per_image_signal[index]&&per_image_signal[index]!=present->pWaitSemaphores[0])observer_error=1;
            else per_image_signal[index]=present->pWaitSemaphores[0];}
    }
    return result;
}
static VKAPI_ATTR void VKAPI_CALL blit_observer(VkCommandBuffer command,VkImage source,VkImageLayout source_layout,
    VkImage destination,VkImageLayout destination_layout,uint32_t count,const VkImageBlit *regions,VkFilter filter) {
    native_blit(command,source,source_layout,destination,destination_layout,count,regions,filter);
    ++blit_calls;
    if(count!=1||source_layout!=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL||destination_layout!=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL||filter!=VK_FILTER_NEAREST)observer_error=1;
    else{observed_blit=regions[0];blit_source=source;blit_destination=destination;}
}
static VKAPI_ATTR VkResult VKAPI_CALL wait_observer(VkDevice device,uint32_t count,const VkFence *fences,VkBool32 all,uint64_t timeout) {
    VkResult result=native_wait(device,count,fences,all,timeout);
    if(result==VK_SUCCESS&&count==1&&fences[0]==last_acquire_fence&&report_acquire_timeout){--report_acquire_timeout;++reported_acquire_timeouts;return VK_TIMEOUT;}
    if(result==VK_SUCCESS&&count==1&&fences[0]!=last_acquire_fence&&report_render_timeout){--report_render_timeout;++reported_render_timeouts;return VK_TIMEOUT;}
    return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL idle_observer(VkQueue queue) {
    VkResult result=native_idle(queue);
    if(result==VK_SUCCESS&&report_idle_error){--report_idle_error;++reported_idle_errors;return VK_ERROR_DEVICE_LOST;}
    return result;
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL provider(VkDevice device,const char *name) {
    if(!strcmp(name,"vkAcquireNextImageKHR"))return (PFN_vkVoidFunction)acquire_observer;
    if(!strcmp(name,"vkQueueSubmit"))return (PFN_vkVoidFunction)submit_observer;
    if(!strcmp(name,"vkQueuePresentKHR"))return (PFN_vkVoidFunction)present_observer;
    if(!strcmp(name,"vkCmdBlitImage"))return (PFN_vkVoidFunction)blit_observer;
    if(!strcmp(name,"vkWaitForFences"))return (PFN_vkVoidFunction)wait_observer;
    if(!strcmp(name,"vkQueueWaitIdle"))return (PFN_vkVoidFunction)idle_observer;
    return native_proc(device,name);
}
static int setup_provider(fgo_vk_guest_environment *env) {
    native_proc=env->get_device_proc;
    native_acquire=(PFN_vkAcquireNextImageKHR)native_proc(env->device,"vkAcquireNextImageKHR");
    native_submit=(PFN_vkQueueSubmit)native_proc(env->device,"vkQueueSubmit");native_present=(PFN_vkQueuePresentKHR)native_proc(env->device,"vkQueuePresentKHR");
    native_blit=(PFN_vkCmdBlitImage)native_proc(env->device,"vkCmdBlitImage");native_wait=(PFN_vkWaitForFences)native_proc(env->device,"vkWaitForFences");
    native_idle=(PFN_vkQueueWaitIdle)native_proc(env->device,"vkQueueWaitIdle");
    memset(per_image_signal,0,sizeof per_image_signal);env->get_device_proc=provider;
    return native_acquire&&native_submit&&native_present&&native_blit&&native_wait&&native_idle;
}
static void diagnostic(void *user,uint32_t severity,const char *message){(void)user;if(severity)fprintf(stderr,"Vulkan present[%u]: %s\n",severity,message);}
static int owned_output(const char *input,char *path,size_t bytes){
    if(!_fullpath(path,input,bytes))return 0;for(char *p=path;*p;++p)if(*p=='/')*p='\\';int build=0;
    for(char *p=path;*p;++p)if(*p=='\\'){
        if(!_strnicmp(p,"\\build\\",7))build=1;if(!_strnicmp(p,"\\reference\\",11)||!_strnicmp(p,"\\games\\",7))return 0;
        if(p-path>2){char saved=*p;*p=0;DWORD a=GetFileAttributesA(path);*p=saved;if(a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_REPARSE_POINT))return 0;}}
    DWORD a=GetFileAttributesA(path);return build&&a!=INVALID_FILE_ATTRIBUTES&&(a&FILE_ATTRIBUTE_DIRECTORY)&&!(a&FILE_ATTRIBUTE_REPARSE_POINT);
}
static int read_black_ppm(const char *directory){
    char path[2304];int n=snprintf(path,sizeof path,"%s/vk-default-color-clear-present.ppm",directory);if(n<1||(size_t)n>=sizeof path)return 0;
    FILE *file=fopen(path,"rb");if(!file)return 0;const char header[]="P6\n8 8\n255\n";char actual[sizeof header-1];
    int good=fread(actual,1,sizeof actual,file)==sizeof actual&&!memcmp(actual,header,sizeof actual);
    for(unsigned i=0;good&&i<8*8*3;++i)if(fgetc(file)!=0)good=0;
    if(good&&fgetc(file)!=EOF)good=0;if(ferror(file)||fclose(file))good=0;return good;
}
static int read_text(const char *directory,const char *name,char out[4096]){
    char path[2304];int n=snprintf(path,sizeof path,"%s/%s",directory,name);if(n<1||(size_t)n>=sizeof path)return 0;
    FILE *file=fopen(path,"rb");if(!file)return 0;size_t bytes=fread(out,1,4095,file);int good=!ferror(file)&&feof(file);if(fclose(file))good=0;out[bytes]=0;return good;
}
static int field(const char *text,const char *name,uint64_t *out){
    char key[96];int n=snprintf(key,sizeof key,"\"%s\":",name);if(n<1||(size_t)n>=sizeof key)return 0;const char *p=strstr(text,key);if(!p)return 0;p+=n;
    if(*p<'0'||*p>'9')return 0;errno=0;char *end=NULL;unsigned long long value=strtoull(p,&end,10);if(errno||end==p||(*end!=','&&*end!='}'))return 0;*out=(uint64_t)value;return 1;
}
static int zero(const char *text,const char *name){uint64_t value=UINT64_MAX;return field(text,name,&value)&&!value;}
static int equal(const char *text,const char *a,const char *b){uint64_t x=UINT64_MAX,y=0;return field(text,a,&x)&&field(text,b,&y)&&x==y;}
static int native_balance(const fgo_vk_guest_present_stats *s){
    return s->command_pools_created==s->command_pools_released&&s->render_fences_created==s->render_fences_released&&s->acquire_fences_created==s->acquire_fences_released&&
        s->acquire_semaphores_created==s->acquire_semaphores_released&&s->readback_buffers_created==s->readback_buffers_released&&s->readback_memories_created==s->readback_memories_released;
}
static fgo_status resource(fgo_vk_guest_resources *r,const char *name,fgo_stream_args args){uint64_t value=0;uint32_t handled=0;fgo_status status=fgo_vk_guest_resources_call(r,name,&args,&value,&handled);return handled?status:FGO_UNAVAILABLE;}
static int write_owned_capture(const char *directory,const uint8_t rgba[256]){
    char path[2304];int n=snprintf(path,sizeof path,"%s/owned-gradient-gpu-source-top-left.rgba",directory);if(n<1||(size_t)n>=sizeof path)return 0;
    FILE *file=fopen(path,"wb");if(!file)return 0;int good=fwrite(rgba,1,256,file)==256;if(fclose(file))good=0;return good;
}
int main(int argc,char **argv){
    unsigned checks=0;int result=1;char output[2048],text[4096];fgo_device *device=NULL;fgo_vk_guest_resources *resources=NULL;void *presentation=NULL,*parent=NULL;
    fgo_stream_ops ops={0};fgo_vk_guest_environment env={0};fgo_vk_guest_present_stats stats={0};
    if(argc!=2||!owned_output(argv[1],output,sizeof output)){fprintf(stderr,"Pass an existing owned build directory without reparse paths\n");return 1;}
    fgo_device_desc desc={8,8,4096,4096,NULL,NULL,{diagnostic,NULL}};
    CHECK(fgo_device_create(2,&desc,&device)==FGO_OK);CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&env)==FGO_OK);
    CHECK(env.present_open&&env.present_source&&env.present_capture&&env.present_stats&&env.present_close&&env.swapchain_transform==VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
    CHECK(setup_provider(&env));
    CHECK(fgo_vk2_stream_open_provider_fixture(fgo_device_backend(device),device,output,provider,&ops,&parent)==FGO_OK);
    CHECK(ops.present(parent)==FGO_UNAVAILABLE&&!acquire_calls&&!present_calls);
    fgo_stream_args args={{1},{0}};uint64_t value=0;CHECK(ops.call(parent,"wglSwapIntervalEXT",&args,&value)==FGO_OK&&value==1);
    args=(fgo_stream_args){{0x4000},{0}};CHECK(ops.call(parent,"glClear",&args,&value)==FGO_OK);
    CHECK(ops.present(parent)==FGO_OK&&acquire_calls==1&&submit_calls==1&&present_calls==1&&blit_calls==1&&!observer_error);
    fgo_stream_stats stream={0};CHECK(ops.stats(parent,&stream)==FGO_OK&&stream.presents==1&&!stream.draws&&stream.images==1);
    CHECK(read_black_ppm(output));CHECK(ops.close(parent)==FGO_OK);parent=NULL;
    CHECK(read_text(output,"vk-present-lifetime.json",text)&&zero(text,"closeStatus")&&zero(text,"pendingAcquisition")&&zero(text,"pendingSubmission")&&zero(text,"uncertainSubmission")&&zero(text,"failed"));
    uint64_t presented=0;CHECK(field(text,"presented",&presented)&&presented==1&&equal(text,"acquisitions","acquireCompleted")&&equal(text,"submitted","completed")&&equal(text,"commandPoolsCreated","commandPoolsReleased")&&equal(text,"renderFencesCreated","renderFencesReleased")&&equal(text,"acquireFencesCreated","acquireFencesReleased")&&equal(text,"acquireSemaphoresCreated","acquireSemaphoresReleased")&&equal(text,"readbackBuffersCreated","readbackBuffersReleased")&&equal(text,"readbackMemoriesCreated","readbackMemoriesReleased"));
    CHECK(read_text(output,"vk-resource-lifetime.json",text)&&zero(text,"closeStatus")&&equal(text,"imagesAllocated","imagesReleased")&&equal(text,"viewsCreated","viewsReleased")&&equal(text,"framebuffersCreated","framebuffersReleased")&&equal(text,"deviceMemoriesAllocated","deviceMemoriesReleased"));

    CHECK(fgo_vk_guest_resources_open(&env,device,&resources)==FGO_OK);
    uint32_t texture=0;args=(fgo_stream_args){{0xde1,1,PTR(&texture)},{0}};CHECK(resource(resources,"glCreateTextures",args)==FGO_OK);
    args=(fgo_stream_args){{texture,1,0x8058,8,8},{0}};CHECK(resource(resources,"glTextureStorage2D",args)==FGO_OK);
    uint8_t gradient[256],captured[256];
    for(unsigned row=0;row<8;++row)for(unsigned column=0;column<8;++column){unsigned i=(row*8+column)*4;gradient[i]=(uint8_t)(17+row*19);gradient[i+1]=(uint8_t)(13+column*23);gradient[i+2]=(uint8_t)(5+row*9+column*3);gradient[i+3]=255;}
    args=(fgo_stream_args){{texture,0,0,0,8,8,0x1908,0x1401,PTR(gradient)},{0}};CHECK(resource(resources,"glTextureSubImage2D",args)==FGO_OK);
    fgo_vk_guest_texture source={0};CHECK(fgo_vk_guest_resources_texture(resources,texture,&source)==FGO_OK&&source.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    CHECK(env.present_open(env.user,provider,&presentation)==FGO_OK);uint32_t acquires_before=acquire_calls;
    fgo_vk_guest_texture invalid=source;invalid.width=7;CHECK(env.present_source(presentation,&invalid)==FGO_UNAVAILABLE&&acquire_calls==acquires_before);
    invalid=source;invalid.layout=VK_IMAGE_LAYOUT_UNDEFINED;CHECK(env.present_source(presentation,&invalid)==FGO_UNAVAILABLE&&acquire_calls==acquires_before);
    invalid=source;invalid.usage=0;CHECK(env.present_source(presentation,&invalid)==FGO_UNAVAILABLE&&acquire_calls==acquires_before);
    CHECK(env.present_source(presentation,&source)==FGO_OK&&!observer_error);
    CHECK(blit_source==source.image&&blit_destination&&blit_destination!=source.image&&
          observed_blit.srcOffsets[0].x==0&&observed_blit.srcOffsets[0].y==8&&observed_blit.srcOffsets[0].z==0&&
          observed_blit.srcOffsets[1].x==8&&observed_blit.srcOffsets[1].y==0&&observed_blit.srcOffsets[1].z==1&&
          observed_blit.dstOffsets[0].x==0&&observed_blit.dstOffsets[0].y==0&&observed_blit.dstOffsets[0].z==0&&
          observed_blit.dstOffsets[1].x==(int32_t)env.swapchain_width&&observed_blit.dstOffsets[1].y==(int32_t)env.swapchain_height&&observed_blit.dstOffsets[1].z==1);
    CHECK(env.present_capture(presentation,captured,sizeof captured)==FGO_OK);
    for(unsigned row=0;row<8;++row)for(unsigned column=0;column<8;++column)for(unsigned channel=0;channel<4;++channel)
        CHECK(captured[(row*8+column)*4+channel]==gradient[((7-row)*8+column)*4+channel]);
    CHECK(write_owned_capture(output,captured));
    CHECK(env.present_source(presentation,&source)==FGO_OK&&!observer_error);
    CHECK(env.present_capture(presentation,captured,sizeof captured)==FGO_OK);
    for(unsigned row=0;row<8;++row)CHECK(!memcmp(captured+row*32,gradient+(7-row)*32,32));
    CHECK(env.present_stats(presentation,&stats)==FGO_OK&&stats.acquisitions==2&&stats.acquire_completed==2&&stats.submissions==2&&stats.completed==2&&stats.present_calls_accepted==2&&stats.presented==2&&stats.source_y_flipped&&!stats.pending_acquisition&&!stats.pending_submission&&!stats.acquire_semaphores_created&&!stats.acquire_semaphores_released);
    CHECK(env.present_close(presentation,&stats)==FGO_OK);presentation=NULL;CHECK(native_balance(&stats));
    fgo_frame_stats frames={0};fgo_device_stats(device,&frames);CHECK(!frames.submitted&&!frames.completed); /* No dummy owned packet. */

    /* Reported render timeout occurs only after real successful acquisition,
       submission and QueuePresent. Its slot/source owner survives close failure. */
    CHECK(env.present_open(env.user,provider,&presentation)==FGO_OK);
    report_render_timeout=1;CHECK(env.present_source(presentation,&source)==FGO_UNAVAILABLE&&reported_render_timeouts==1&&!report_render_timeout);
    CHECK(env.present_stats(presentation,&stats)==FGO_OK&&stats.pending_submission&&stats.failed&&stats.submissions==1&&!stats.completed&&!stats.presented&&stats.present_calls_accepted==1&&!stats.readback_buffers_released);
    CHECK(env.present_source(presentation,&source)==FGO_UNAVAILABLE&&env.present_capture(presentation,captured,sizeof captured)==FGO_UNAVAILABLE);
    report_idle_error=1;CHECK(env.present_close(presentation,&stats)==FGO_DRIVER_ERROR&&reported_idle_errors==1&&!report_idle_error&&stats.completed==1&&stats.presented==1&&!stats.readback_buffers_released);
    CHECK(fgo_vk_guest_resources_texture(resources,texture,&invalid)==FGO_OK&&invalid.image==source.image);
    CHECK(env.present_close(presentation,&stats)==FGO_OK);presentation=NULL;CHECK(native_balance(&stats));
    CHECK(env.present_open(env.user,provider,&presentation)==FGO_UNAVAILABLE&&!presentation);
    fgo_vk_guest_resource_stats closed={0};CHECK(fgo_vk_guest_resources_close_report(resources,&closed)==FGO_OK);resources=NULL;
    CHECK(closed.images_allocated==closed.images_released&&closed.views_created==closed.views_released&&closed.device_memories_allocated==closed.device_memories_released);
    CHECK(fgo_device_drain(device)==FGO_OK);fgo_device_destroy(device);device=NULL;

    /* A real acquisition can be hidden by a reported error. Queue idle alone
       is insufficient; the separately signaled acquisition fence proves safe
       cleanup. No accepted acquisition/presentation success is invented. */
    CHECK(fgo_device_create(2,&desc,&device)==FGO_OK);CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&env)==FGO_OK);CHECK(setup_provider(&env));
    CHECK(fgo_vk_guest_resources_open(&env,device,&resources)==FGO_OK);float black[4]={0};
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x4000,15,0,black)==FGO_OK);CHECK(fgo_vk_guest_resources_default_color(resources,&source)==FGO_OK);
    CHECK(env.present_open(env.user,provider,&presentation)==FGO_OK);
    report_acquire_error=1;CHECK(env.present_source(presentation,&source)==FGO_DRIVER_ERROR&&reported_acquire_errors==1&&!report_acquire_error);
    CHECK(env.present_stats(presentation,&stats)==FGO_OK&&stats.pending_acquisition&&!stats.acquisitions&&!stats.submissions&&!stats.presented);
    report_acquire_timeout=1;CHECK(env.present_close(presentation,&stats)==FGO_UNAVAILABLE&&reported_acquire_timeouts==1&&!report_acquire_timeout&&stats.pending_acquisition&&stats.acquire_fences_created==1&&!stats.acquire_fences_released&&!stats.readback_buffers_released);
    CHECK(env.present_close(presentation,&stats)==FGO_OK);presentation=NULL;
    CHECK(native_balance(&stats)&&stats.acquire_completed==1&&!stats.acquisitions&&!stats.submissions&&!stats.presented&&!stats.pending_acquisition);
    CHECK(fgo_vk_guest_resources_close_report(resources,&closed)==FGO_OK);resources=NULL;
    CHECK(closed.images_allocated==closed.images_released&&closed.views_created==closed.views_released&&closed.device_memories_allocated==closed.device_memories_released);
    CHECK(fgo_device_drain(device)==FGO_OK);fgo_device_destroy(device);device=NULL;result=0;
    printf("PASS: %u checks; actual source-copy/blit/acquire/submit/QueuePresent, GPU-source top-left gradient and clear-only artifact; acquisition/render-fence retention and checked close; no game-frame/frontbuffer claim\n",checks);
failed:
    report_render_timeout=report_acquire_error=report_acquire_timeout=report_idle_error=0;
    if(parent&&ops.close(parent)!=FGO_OK){fprintf(stderr,"Parent presentation completion unproven; ownership retained\n");return 1;}
    if(presentation&&env.present_close(presentation,NULL)!=FGO_OK){fprintf(stderr,"Presentation/acquisition completion unproven; ownership retained\n");return 1;}
    if(resources&&fgo_vk_guest_resources_close(resources)!=FGO_OK){fprintf(stderr,"Source resource completion unproven; ownership retained\n");return 1;}
    if(device)fgo_device_destroy(device);return result;
}
