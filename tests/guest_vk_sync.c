/* Owned native GPU sync and cleanup-only parent oracle. Every observed driver
   call forwards first. Reported negative provider statuses exercise retention;
   they are not hardware latency, native injection, or guest/game results. */
#include "guest_vk_sync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define PTR(p) ((uint64_t)(uintptr_t)(p))
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"Vulkan sync line%d: %s\n",__LINE__,#x); goto failed; } ++checks; } while (0)
static PFN_vkGetDeviceProcAddr native_proc;
static PFN_vkGetFenceStatus native_poll;
static PFN_vkWaitForFences native_wait;
static PFN_vkQueueWaitIdle native_idle;
static PFN_vkQueueSubmit native_submit;
static PFN_vkDestroyFence native_destroy;
static VkResult observed_poll,observed_wait;
static unsigned report_not_ready,report_timeout,idle_failure_countdown;
static unsigned report_submit_error,reported_submit_errors,destroy_calls;
static unsigned reported_not_ready,reported_timeouts,reported_idle_failures,flushes,markers;
static VKAPI_ATTR VkResult VKAPI_CALL poll_observer(VkDevice device,VkFence fence) {
    VkResult result=native_poll(device,fence);observed_poll=result;
    if (report_not_ready && (result==VK_SUCCESS || result==VK_NOT_READY)) {
        --report_not_ready;++reported_not_ready;return VK_NOT_READY;
    }
    return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL wait_observer(VkDevice device,uint32_t count,
    const VkFence *fences,VkBool32 all,uint64_t timeout) {
    VkResult result=native_wait(device,count,fences,all,timeout);observed_wait=result;
    if (report_timeout && result==VK_SUCCESS) { --report_timeout;++reported_timeouts;return VK_TIMEOUT; }
    return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL idle_observer(VkQueue queue) {
    VkResult result=native_idle(queue);
    if (result==VK_SUCCESS && idle_failure_countdown && !--idle_failure_countdown) {
        ++reported_idle_failures;return VK_ERROR_DEVICE_LOST;
    }
    return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL submit_observer(VkQueue queue,uint32_t count,const VkSubmitInfo *batch,VkFence fence) {
    VkResult result=native_submit(queue,count,batch,fence);
    if (result==VK_SUCCESS && !count && !batch && fence) ++markers;
    if (result==VK_SUCCESS && report_submit_error) { --report_submit_error;++reported_submit_errors;return VK_ERROR_OUT_OF_HOST_MEMORY; }
    return result;
}
static VKAPI_ATTR void VKAPI_CALL destroy_observer(VkDevice device,VkFence fence,const VkAllocationCallbacks *allocator) {
    native_destroy(device,fence,allocator);++destroy_calls;
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL provider(VkDevice device,const char *name) {
    if (!strcmp(name,"vkGetFenceStatus")) return (PFN_vkVoidFunction)poll_observer;
    if (!strcmp(name,"vkWaitForFences")) return (PFN_vkVoidFunction)wait_observer;
    if (!strcmp(name,"vkQueueWaitIdle")) return (PFN_vkVoidFunction)idle_observer;
    if (!strcmp(name,"vkQueueSubmit")) return (PFN_vkVoidFunction)submit_observer;
    if (!strcmp(name,"vkDestroyFence")) return (PFN_vkVoidFunction)destroy_observer;
    return native_proc(device,name);
}
static fgo_status flush_recording(void *user) { (void)user;++flushes;return FGO_OK; }
static void diagnostic(void *user,uint32_t severity,const char *message) {
    (void)user;if(severity)fprintf(stderr,"Vulkan sync[%u]: %s\n",severity,message);
}
static int owned_output(const char *input,char *path,size_t bytes) {
    if(!_fullpath(path,input,bytes))return 0;
    for(char *p=path;*p;++p)if(*p=='/')*p='\\';
    int build=0;
    for(char *p=path;*p;++p)if(*p=='\\') {
        if(!_strnicmp(p,"\\build\\",7))build=1;
        if(!_strnicmp(p,"\\reference\\",11)||!_strnicmp(p,"\\games\\",7))return 0;
        if(p-path>2){char saved=*p;*p=0;DWORD a=GetFileAttributesA(path);*p=saved;
            if(a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_REPARSE_POINT))return 0;}
    }
    DWORD a=GetFileAttributesA(path);return build&&a!=INVALID_FILE_ATTRIBUTES&&(a&FILE_ATTRIBUTE_DIRECTORY)&&!(a&FILE_ATTRIBUTE_REPARSE_POINT);
}
static fgo_status command(fgo_vk_guest_sync *s,const char *name,fgo_stream_args args,uint64_t *out) {
    uint64_t value=UINT64_MAX;uint32_t handled=0;
    fgo_status status=fgo_vk_guest_sync_call(s,name,&args,&value,&handled);
    if(out)*out=value;return handled?status:FGO_UNAVAILABLE;
}
typedef struct {
    VkBuffer buffer;VkDeviceMemory memory;VkCommandPool pool;VkCommandBuffer command;
} owned_work;
/* Queue actual GPU fill+HOST availability before creating the marker. No
   fence/queue wait here: the sync primitive must cover this earlier work. */
static int submit_work(const fgo_vk_guest_environment *e,owned_work *w) {
#define FN(n) PFN_vk##n n=(PFN_vk##n)native_proc(e->device,"vk" #n)
    FN(CreateBuffer);FN(GetBufferMemoryRequirements);FN(AllocateMemory);FN(BindBufferMemory);
    FN(CreateCommandPool);FN(AllocateCommandBuffers);FN(BeginCommandBuffer);FN(EndCommandBuffer);
    FN(CmdFillBuffer);FN(CmdPipelineBarrier);
#undef FN
    if(!CreateBuffer||!GetBufferMemoryRequirements||!AllocateMemory||!BindBufferMemory||!CreateCommandPool||
       !AllocateCommandBuffers||!BeginCommandBuffer||!EndCommandBuffer||!CmdFillBuffer||!CmdPipelineBarrier)return 0;
    VkBufferCreateInfo b={0};b.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;b.size=64;b.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;b.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(CreateBuffer(e->device,&b,NULL,&w->buffer)!=VK_SUCCESS)return 0;
    VkMemoryRequirements req;GetBufferMemoryRequirements(e->device,w->buffer,&req);uint32_t type=UINT32_MAX;
    for(uint32_t i=0;i<e->memory.memoryTypeCount;++i)if((req.memoryTypeBits&(1u<<i))&&
        (e->memory.memoryTypes[i].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)){type=i;break;}
    if(type==UINT32_MAX)return 0;
    VkMemoryAllocateInfo a={0};a.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;a.allocationSize=req.size;a.memoryTypeIndex=type;
    if(AllocateMemory(e->device,&a,NULL,&w->memory)!=VK_SUCCESS||BindBufferMemory(e->device,w->buffer,w->memory,0)!=VK_SUCCESS)return 0;
    VkCommandPoolCreateInfo p={0};p.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;p.queueFamilyIndex=e->queue_family;
    if(CreateCommandPool(e->device,&p,NULL,&w->pool)!=VK_SUCCESS)return 0;
    VkCommandBufferAllocateInfo c={0};c.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;c.commandPool=w->pool;c.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;c.commandBufferCount=1;
    if(AllocateCommandBuffers(e->device,&c,&w->command)!=VK_SUCCESS)return 0;
    VkCommandBufferBeginInfo begin={0};begin.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(BeginCommandBuffer(w->command,&begin)!=VK_SUCCESS)return 0;
    CmdFillBuffer(w->command,w->buffer,0,64,UINT32_C(0x13579bdf));
    VkBufferMemoryBarrier barrier={0};barrier.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;barrier.buffer=w->buffer;barrier.size=64;
    CmdPipelineBarrier(w->command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,NULL,1,&barrier,0,NULL);
    if(EndCommandBuffer(w->command)!=VK_SUCCESS)return 0;
    VkSubmitInfo submit={0};submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;submit.commandBufferCount=1;submit.pCommandBuffers=&w->command;
    return native_submit(e->queue,1,&submit,VK_NULL_HANDLE)==VK_SUCCESS;
}
static int read_work(const fgo_vk_guest_environment *e,const owned_work *w,uint32_t out[16]) {
    PFN_vkMapMemory map=(PFN_vkMapMemory)native_proc(e->device,"vkMapMemory");
    PFN_vkUnmapMemory unmap=(PFN_vkUnmapMemory)native_proc(e->device,"vkUnmapMemory");void *p=NULL;
    if(!map||!unmap||map(e->device,w->memory,0,64,0,&p)!=VK_SUCCESS)return 0;
    memcpy(out,p,64);unmap(e->device,w->memory);return 1;
}
static void destroy_work(const fgo_vk_guest_environment *e,owned_work *w) {
    if(!w->pool&&!w->buffer&&!w->memory)return;
    PFN_vkDestroyCommandPool pool=(PFN_vkDestroyCommandPool)native_proc(e->device,"vkDestroyCommandPool");
    PFN_vkDestroyBuffer buffer=(PFN_vkDestroyBuffer)native_proc(e->device,"vkDestroyBuffer");
    PFN_vkFreeMemory memory=(PFN_vkFreeMemory)native_proc(e->device,"vkFreeMemory");
    if(w->pool)pool(e->device,w->pool,NULL);if(w->buffer)buffer(e->device,w->buffer,NULL);if(w->memory)memory(e->device,w->memory,NULL);memset(w,0,sizeof *w);
}
static const char vertex_source[]="#version 430\nvoid main(){vec2 p=vec2((gl_VertexID==1)?3.0:-1.0,(gl_VertexID==2)?3.0:-1.0);gl_Position=vec4(p,0,1);}\n";
static const char fragment_source[]="#version 430\nlayout(location=0)out vec4 owned_color;void main(){owned_color=vec4(0.25,0.5,0.75,1.0);}\n";
static fgo_status stream_compile(fgo_stream_ops ops,void *self,uint32_t stage,const char *text,uint32_t *id) {
    fgo_stream_args args={{stage},{0}};uint64_t value=0;fgo_status status=ops.call(self,"glCreateShader",&args,&value);if(status)return status;*id=(uint32_t)value;
    int32_t bytes=(int32_t)strlen(text);args=(fgo_stream_args){{*id,1,PTR(&text),PTR(&bytes)},{0}};status=ops.call(self,"glShaderSource",&args,&value);if(status)return status;
    args=(fgo_stream_args){{*id},{0}};return ops.call(self,"glCompileShader",&args,&value);
}
static int ledger(const char *directory,const char *name,char out[4096]) {
    char path[2304];int n=snprintf(path,sizeof path,"%s/%s",directory,name);if(n<1||(size_t)n>=sizeof path)return 0;
    FILE *file=fopen(path,"rb");if(!file)return 0;size_t bytes=fread(out,1,4095,file);int good=!ferror(file)&&feof(file);if(fclose(file))good=0;out[bytes]=0;return good;
}
static int field(const char *text,const char *name,uint64_t *out) {
    char key[96];int n=snprintf(key,sizeof key,"\"%s\":",name);if(n<1||(size_t)n>=sizeof key)return 0;
    const char *p=strstr(text,key);if(!p)return 0;p+=n;if(*p<'0'||*p>'9')return 0;errno=0;char *end=NULL;unsigned long long value=strtoull(p,&end,10);
    if(errno||end==p||(*end!=','&&*end!='}'))return 0;*out=(uint64_t)value;return 1;
}
static int zero(const char *text,const char *name){uint64_t value=UINT64_MAX;return field(text,name,&value)&&!value;}
static int equal(const char *text,const char *a,const char *b){uint64_t x=UINT64_MAX,y=0;return field(text,a,&x)&&field(text,b,&y)&&x==y;}
int main(int argc,char **argv) {
    unsigned checks=0;int result=1;char output[2048],text[4096];
    fgo_device *device=NULL;fgo_vk_guest_sync *sync=NULL,*other=NULL;fgo_stream_ops ops={0};void *self=NULL;
    fgo_vk_guest_environment env={0};owned_work work={0};
    if(argc!=2||!owned_output(argv[1],output,sizeof output)){fprintf(stderr,"Pass an existing owned build directory without reparse paths\n");return 1;}
    fgo_device_desc desc={8,8,4096,4096,NULL,NULL,{diagnostic,NULL}};CHECK(fgo_device_create(2,&desc,&device)==FGO_OK);
    CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&env)==FGO_OK);
    native_proc=env.get_device_proc;native_poll=(PFN_vkGetFenceStatus)native_proc(env.device,"vkGetFenceStatus");native_wait=(PFN_vkWaitForFences)native_proc(env.device,"vkWaitForFences");
    native_idle=(PFN_vkQueueWaitIdle)native_proc(env.device,"vkQueueWaitIdle");native_submit=(PFN_vkQueueSubmit)native_proc(env.device,"vkQueueSubmit");
    native_destroy=(PFN_vkDestroyFence)native_proc(env.device,"vkDestroyFence");
    CHECK(native_poll&&native_wait&&native_idle&&native_submit&&native_destroy);
    CHECK(submit_work(&env,&work));env.get_device_proc=provider;env.flush_recording=flush_recording;
    CHECK(fgo_vk_guest_sync_open(&env,&sync)==FGO_OK);
    fgo_stream_args args={{0x9117,1},{0}};uint64_t token=UINT64_MAX,value=UINT64_MAX;
    CHECK(command(sync,"glFenceSync",args,&value)==FGO_INVALID&&!value);
    args=(fgo_stream_args){{0,0},{0}};CHECK(command(sync,"glFenceSync",args,&value)==FGO_UNAVAILABLE&&!value);
    fgo_vk_guest_sync_stats stats={0};CHECK(fgo_vk_guest_sync_stats_read(sync,&stats)==FGO_OK&&!stats.fences_created&&!stats.tokens_created);
    args=(fgo_stream_args){{0x9117,0},{0}};CHECK(command(sync,"glFenceSync",args,&token)==FGO_OK&&token&&markers==1&&flushes==1);
    args=(fgo_stream_args){{token,2,0},{0}};CHECK(command(sync,"glClientWaitSync",args,&value)==FGO_INVALID&&value==0x911d);
    args=(fgo_stream_args){{token,0,0},{0}};CHECK(command(sync,"glClientWaitSync",args,&value)==FGO_OK);
    CHECK((observed_poll==VK_SUCCESS&&value==0x911a)||(observed_poll==VK_NOT_READY&&value==0x911b));
    args=(fgo_stream_args){{token,1,UINT64_C(5000000000)},{0}};CHECK(command(sync,"glClientWaitSync",args,&value)==FGO_OK);
    CHECK((observed_poll==VK_SUCCESS&&value==0x911a)||(observed_poll==VK_NOT_READY&&observed_wait==VK_SUCCESS&&value==0x911c));
    uint32_t observed[16];CHECK(read_work(&env,&work,observed));for(unsigned i=0;i<16;++i)CHECK(observed[i]==UINT32_C(0x13579bdf));
    /* Negative pending reports cover both branches without assuming GPU
       latency. The waited-success branch still requires real driver success. */
    report_not_ready=1;args=(fgo_stream_args){{token,0,0},{0}};
    CHECK(command(sync,"glClientWaitSync",args,&value)==FGO_OK&&value==0x911b&&!report_not_ready);
    report_not_ready=1;args=(fgo_stream_args){{token,0,UINT64_C(5000000000)},{0}};
    CHECK(command(sync,"glClientWaitSync",args,&value)==FGO_OK&&value==0x911c&&observed_wait==VK_SUCCESS&&!report_not_ready);
    CHECK(fgo_vk_guest_sync_open(&env,&other)==FGO_OK);
    args=(fgo_stream_args){{0x9117,0},{0}};uint64_t other_token=0;CHECK(command(other,"glFenceSync",args,&other_token)==FGO_OK&&other_token!=token);
    args=(fgo_stream_args){{other_token,0,0},{0}};CHECK(command(sync,"glClientWaitSync",args,&value)==FGO_INVALID&&value==0x911d);
    CHECK(fgo_vk_guest_sync_close(other)==FGO_OK);other=NULL;
    args=(fgo_stream_args){{token},{0}};CHECK(command(sync,"glDeleteSync",args,NULL)==FGO_OK);
    args=(fgo_stream_args){{token,0,0},{0}};CHECK(command(sync,"glClientWaitSync",args,&value)==FGO_INVALID&&value==0x911d);
    CHECK(command(sync,"glWaitSync",args,NULL)==FGO_UNAVAILABLE);
    args=(fgo_stream_args){{0x9117,0},{0}};uint64_t pending_token=0;CHECK(command(sync,"glFenceSync",args,&pending_token)==FGO_OK&&pending_token!=token);
    report_not_ready=1;args=(fgo_stream_args){{pending_token},{0}};CHECK(command(sync,"glDeleteSync",args,NULL)==FGO_OK&&reported_not_ready==3&&!report_not_ready);
    CHECK(fgo_vk_guest_sync_stats_read(sync,&stats)==FGO_OK&&stats.submissions==2&&stats.completed==1&&stats.deferred_live==1&&!stats.tokens_live&&stats.fences_released==1);
    report_timeout=1;CHECK(fgo_vk_guest_sync_close_report(sync,&stats)==FGO_UNAVAILABLE&&reported_timeouts==1&&!report_timeout&&stats.completed==1&&stats.fences_released==1&&stats.deferred_live==1);
    args=(fgo_stream_args){{0x9117,0},{0}};CHECK(command(sync,"glFenceSync",args,&value)==FGO_UNAVAILABLE&&!value);
    idle_failure_countdown=1;CHECK(fgo_vk_guest_sync_close_report(sync,&stats)==FGO_DRIVER_ERROR&&reported_idle_failures==1&&!idle_failure_countdown&&stats.completed==2&&stats.fences_released==1&&stats.deferred_live==1);
    CHECK(fgo_vk_guest_sync_close_report(sync,&stats)==FGO_OK);sync=NULL;
    CHECK(stats.submissions==stats.completed&&stats.tokens_created==stats.tokens_released&&!stats.tokens_live&&!stats.deferred_live&&stats.fences_created==stats.fences_released);

    /* A failed-submit report publishes no token and cannot prove that its
       native fence is unused. Retain it even for a reported OOM status. */
    CHECK(fgo_vk_guest_sync_open(&env,&sync)==FGO_OK);
    unsigned destroyed_before_submit=destroy_calls;
    report_submit_error=1;args=(fgo_stream_args){{0x9117,0},{0}};
    CHECK(command(sync,"glFenceSync",args,&value)==FGO_DRIVER_ERROR&&!value&&
          reported_submit_errors==1&&!report_submit_error&&destroy_calls==destroyed_before_submit);
    CHECK(fgo_vk_guest_sync_stats_read(sync,&stats)==FGO_OK&&stats.fences_created==1&&!stats.fences_released&&
          !stats.tokens_created&&!stats.submissions&&!stats.completed&&stats.unpublished_live==1);
    idle_failure_countdown=1;
    CHECK(fgo_vk_guest_sync_close_report(sync,&stats)==FGO_DRIVER_ERROR&&reported_idle_failures==2&&
          stats.unpublished_live==1&&!stats.fences_released&&destroy_calls==destroyed_before_submit);
    CHECK(fgo_vk_guest_sync_close_report(sync,&stats)==FGO_OK);sync=NULL;
    CHECK(!stats.unpublished_live&&stats.fences_created==stats.fences_released&&
          destroy_calls==destroyed_before_submit+1&&!stats.tokens_created&&!stats.submissions&&!stats.completed);

    /* Real nonzero image/shader/pipeline counters survive a partial close
       after draws/sync/query/pipelines are released, before resources close. */
    CHECK(fgo_vk2_stream_open_provider_fixture(fgo_device_backend(device),device,output,provider,&ops,&self)==FGO_OK&&self);
    uint32_t texture=0;args=(fgo_stream_args){{0xde1,1,PTR(&texture)},{0}};CHECK(ops.call(self,"glCreateTextures",&args,&value)==FGO_OK&&texture);
    args=(fgo_stream_args){{texture,1,0x8058,4,4},{0}};CHECK(ops.call(self,"glTextureStorage2D",&args,&value)==FGO_OK);
    uint32_t vs=0,fs=0;CHECK(stream_compile(ops,self,0x8b31,vertex_source,&vs)==FGO_OK);CHECK(stream_compile(ops,self,0x8b30,fragment_source,&fs)==FGO_OK);
    args=(fgo_stream_args){0};CHECK(ops.call(self,"glCreateProgram",&args,&value)==FGO_OK);uint32_t program=(uint32_t)value;
    args=(fgo_stream_args){{program,vs},{0}};CHECK(ops.call(self,"glAttachShader",&args,&value)==FGO_OK);args=(fgo_stream_args){{program,fs},{0}};CHECK(ops.call(self,"glAttachShader",&args,&value)==FGO_OK);
    args=(fgo_stream_args){{program},{0}};CHECK(ops.call(self,"glLinkProgram",&args,&value)==FGO_OK);
    args=(fgo_stream_args){{0x9117,0},{0}};CHECK(ops.call(self,"glFenceSync",&args,&value)==FGO_OK&&value);
    fgo_stream_stats before={0},after={0};CHECK(ops.stats(self,&before)==FGO_OK&&before.images>=1&&before.stages_compiled==2&&before.pipelines>=1);
    idle_failure_countdown=4;CHECK(ops.close(self)==FGO_DRIVER_ERROR&&!idle_failure_countdown&&reported_idle_failures==3);
    CHECK(ops.stats(self,&after)==FGO_OK&&after.images==before.images&&after.image_views==before.image_views&&after.stages_compiled==before.stages_compiled&&after.programs_linked==before.programs_linked&&after.pipelines==before.pipelines);
    args=(fgo_stream_args){{1},{0}};value=UINT64_MAX;CHECK(ops.call(self,"wglSwapIntervalEXT",&args,&value)==FGO_UNAVAILABLE&&value==UINT64_MAX);
    args=(fgo_stream_args){{0xb71},{0}};value=UINT64_MAX;CHECK(ops.call(self,"glEnable",&args,&value)==FGO_UNAVAILABLE&&value==UINT64_MAX);
    CHECK(ops.present(self)==FGO_UNAVAILABLE);CHECK(ops.close(self)==FGO_OK);self=NULL;
    CHECK(ledger(output,"vk-sync-lifetime.json",text)&&zero(text,"closeStatus")&&zero(text,"tokensLive")&&zero(text,"deferredLive")&&zero(text,"unpublishedLive")&&equal(text,"tokensCreated","tokensReleased")&&equal(text,"fencesCreated","fencesReleased")&&equal(text,"submissions","completed"));
    CHECK(ledger(output,"vk-resource-lifetime.json",text)&&zero(text,"closeStatus")&&zero(text,"texturesLive")&&zero(text,"samplersLive")&&zero(text,"targetsLive")&&zero(text,"pairsResident")&&equal(text,"imagesAllocated","imagesReleased")&&equal(text,"viewsCreated","viewsReleased")&&equal(text,"bufferViewsCreated","bufferViewsReleased")&&equal(text,"framebuffersCreated","framebuffersReleased")&&equal(text,"nativeSamplersCreated","nativeSamplersReleased")&&equal(text,"deviceMemoriesAllocated","deviceMemoriesReleased"));
    CHECK(ledger(output,"vk-pipeline-lifetime.json",text)&&zero(text,"closeStatus")&&zero(text,"live")&&equal(text,"pipelineHandlesCreated","pipelineHandlesReleased")&&equal(text,"descriptorLayoutsCreated","descriptorLayoutsReleased")&&equal(text,"pipelineLayoutsCreated","pipelineLayoutsReleased")&&equal(text,"cachesCreated","cachesReleased"));
    CHECK(ledger(output,"vk-query-lifetime.json",text)&&zero(text,"closeStatus")&&zero(text,"namesLive")&&zero(text,"queriesLive")&&equal(text,"queryPoolsCreated","queryPoolsReleased")&&equal(text,"commandPoolsCreated","commandPoolsReleased")&&equal(text,"fencesCreated","fencesReleased"));
    CHECK(ledger(output,"vk-shader-lifetime.json",text)&&zero(text,"closeStatus")&&zero(text,"modulesLive")&&equal(text,"modulesCreated","modulesDestroyed"));
    CHECK(ledger(output,"vk-draw-lifetime.json",text)&&zero(text,"closeStatus")&&equal(text,"submitted","completed")&&equal(text,"uniformBuffersCreated","uniformBuffersReleased"));
    CHECK(fgo_device_drain(device)==FGO_OK);destroy_work(&env,&work);fgo_device_destroy(device);device=NULL;result=0;
    printf("PASS: %u checks; actual GPU fill covered by native queue fence, poll/wait/deferred deletion and reported provider-failure close retry; cleanup-only parent counters retained; no game workload\n",checks);
failed:
    report_not_ready=report_timeout=idle_failure_countdown=report_submit_error=0;
    if(self&&ops.close(self)!=FGO_OK){fprintf(stderr,"Parent native completion unproven; ownership retained\n");return 1;}
    if(other&&fgo_vk_guest_sync_close(other)!=FGO_OK){fprintf(stderr,"Other sync native completion unproven; ownership retained\n");return 1;}
    if(sync&&fgo_vk_guest_sync_close(sync)!=FGO_OK){fprintf(stderr,"Sync native completion unproven; ownership retained\n");return 1;}
    if(device){if(native_idle&&native_idle(env.queue)!=VK_SUCCESS){fprintf(stderr,"Owned fill queue completion unproven; ownership retained\n");return 1;}destroy_work(&env,&work);fgo_device_destroy(device);}
    return result;
}
