/* Actual owned GPU timestamp oracle. No game files, native game, CPU-clock
   substitute, elapsed-duration assumption or profiling optimization. */
#include "guest_vk_queries.h"
#include "backend.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#define PTR(p) ((uint64_t)(uintptr_t)(p))
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"GPU queries line%d: %s\n",__LINE__,#x); goto failed; } ++checks; } while (0)
static PFN_vkGetDeviceProcAddr native_proc;
static PFN_vkGetQueryPoolResults native_get_results;
static uint64_t observed_ticks,observed_available,native_reads;
static VkResult observed_status;
static VkQueryPool observed_pool;
static uint32_t native_reset_submissions,native_reset_completions;
static uint32_t native_reset_pools_created,native_reset_pools_released,native_reset_fences_created,native_reset_fences_released;
static int native_reset_unproven;
static void diagnostic(void *user,uint32_t severity,const char *message) {
    (void)user; if (severity) fprintf(stderr,"GPU timestamp[%u]: %s\n",severity,message);
}
/* This owned observer always calls the real driver first. It does not replace
   a result, availability bit, timestamp or native status. */
static VKAPI_ATTR VkResult VKAPI_CALL observe_results(VkDevice device,VkQueryPool pool,uint32_t first,uint32_t count,
    size_t bytes,void *data,VkDeviceSize stride,VkQueryResultFlags flags) {
    VkResult status=native_get_results(device,pool,first,count,bytes,data,stride,flags);
    ++native_reads;
    observed_status=status;observed_pool=pool;
    if ((status==VK_SUCCESS||status==VK_NOT_READY) && count==1 && bytes==16 && stride==16 &&
        flags==(VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WITH_AVAILABILITY_BIT)) {
        uint64_t values[2]; memcpy(values,data,sizeof values);
        observed_ticks=values[0]; observed_available=values[1];
    }
    return status;
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL query_proc(VkDevice device,const char *name) {
    if (!strcmp(name,"vkGetQueryPoolResults")) return (PFN_vkVoidFunction)observe_results;
    return native_proc(device,name);
}
/* Independent wide-integer reference for the actual device's binary32 period;
   the runtime implementation instead uses two64-bit product words. */
static int reference_ns(uint64_t ticks,float period,uint64_t *out) {
    uint32_t bits; memcpy(&bits,&period,4);
    unsigned exponent=(bits>>23)&255; uint32_t significand=bits&0x7fffff;
    if (exponent) significand|=0x800000;
    if ((bits>>31)||exponent==255||!significand) return 0;
    int scale=exponent?(int)exponent-150:-149;
    unsigned __int128 value=(unsigned __int128)ticks*significand;
    if (scale>=0) {
        if (value && (scale>=64 || value>((unsigned __int128)UINT64_MAX>>(unsigned)scale))) return 0;
        if (value) value<<=(unsigned)scale;
    } else if (-scale>=128) value=0;
    else value>>=(unsigned)-scale;
    if (value>UINT64_MAX) return 0; *out=(uint64_t)value; return 1;
}
static fgo_status command(fgo_vk_guest_queries *q,const char *name,fgo_stream_args args,uint64_t *out) {
    uint64_t value=UINT64_C(0x1122334455667788); uint32_t handled=0;
    fgo_status status=fgo_vk_guest_queries_call(q,name,&args,&value,&handled);
    if (out) *out=value; return handled?status:FGO_UNAVAILABLE;
}
/* Make the actual owned pool genuinely unavailable: reset its slot through
   native GPU commands after the service's counter completed. No timestamp,
   availability bit or native return code is substituted by the observer. */
static int reset_owned_query(const fgo_vk_guest_environment *e,VkQueryPool query_pool) {
#define FN(n) PFN_vk##n n=(PFN_vk##n)e->get_device_proc(e->device,"vk" #n)
    FN(CreateCommandPool);FN(DestroyCommandPool);FN(AllocateCommandBuffers);FN(BeginCommandBuffer);FN(EndCommandBuffer);
    FN(CmdResetQueryPool);FN(CreateFence);FN(DestroyFence);FN(QueueSubmit);FN(WaitForFences);FN(QueueWaitIdle);
#undef FN
    if(!query_pool||!CreateCommandPool||!DestroyCommandPool||!AllocateCommandBuffers||!BeginCommandBuffer||!EndCommandBuffer||
       !CmdResetQueryPool||!CreateFence||!DestroyFence||!QueueSubmit||!WaitForFences||!QueueWaitIdle)return 0;
    VkCommandPool pool=VK_NULL_HANDLE;VkCommandBuffer command_buffer=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;
    int ok=0,attempted=0,completed=0;
    VkCommandPoolCreateInfo p={0};p.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;p.queueFamilyIndex=e->queue_family;
    if(CreateCommandPool(e->device,&p,NULL,&pool)!=VK_SUCCESS)goto done;
    ++native_reset_pools_created;
    VkCommandBufferAllocateInfo a={0};a.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;a.commandPool=pool;a.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;a.commandBufferCount=1;
    if(AllocateCommandBuffers(e->device,&a,&command_buffer)!=VK_SUCCESS)goto done;
    VkCommandBufferBeginInfo b={0};b.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;b.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(BeginCommandBuffer(command_buffer,&b)!=VK_SUCCESS)goto done;
    CmdResetQueryPool(command_buffer,query_pool,0,1);
    if(EndCommandBuffer(command_buffer)!=VK_SUCCESS)goto done;
    VkFenceCreateInfo f={0};f.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if(CreateFence(e->device,&f,NULL,&fence)!=VK_SUCCESS)goto done;
    ++native_reset_fences_created;
    VkSubmitInfo submit={0};submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;submit.commandBufferCount=1;submit.pCommandBuffers=&command_buffer;
    attempted=1;VkResult submitted=QueueSubmit(e->queue,1,&submit,fence);
    if(submitted==VK_SUCCESS){++native_reset_submissions;
        if(WaitForFences(e->device,1,&fence,VK_TRUE,UINT64_C(5000000000))==VK_SUCCESS){completed=1;++native_reset_completions;ok=1;}}
    /* A failed submission/wait still owns referenced native objects until a
       real queue completion proves destruction safe. */
    if(!completed&&QueueWaitIdle(e->queue)==VK_SUCCESS){completed=1;if(submitted==VK_SUCCESS)++native_reset_completions;}
done:
    if(!attempted||completed){
        if(fence){DestroyFence(e->device,fence,NULL);++native_reset_fences_released;}
        if(pool){DestroyCommandPool(e->device,pool,NULL);++native_reset_pools_released;}
    }else native_reset_unproven=1;
    return ok;
}
int main(void) {
    unsigned checks=0; int result=1; fgo_device *device=NULL; fgo_vk_guest_queries *queries=NULL;
    fgo_device_desc desc={8,8,4096,4096,NULL,NULL,{diagnostic,NULL}};
    CHECK(fgo_device_create(2,&desc,&device)==FGO_OK);
    fgo_vk_guest_environment env={0};
    CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&env)==FGO_OK);
    CHECK(env.timestamp_valid_bits==64 && env.properties.limits.timestampComputeAndGraphics &&
          isfinite(env.properties.limits.timestampPeriod) && env.properties.limits.timestampPeriod>0);
    native_proc=env.get_device_proc;
    native_get_results=(PFN_vkGetQueryPoolResults)native_proc(env.device,"vkGetQueryPoolResults");
    CHECK(native_get_results!=NULL); env.get_device_proc=query_proc;
    CHECK(fgo_vk_guest_queries_open(&env,&queries)==FGO_OK);
    uint32_t names[3]={0}; fgo_stream_args args={{3,PTR(names)},{0}};
    CHECK(command(queries,"glGenQueries",args,NULL)==FGO_OK && names[0] && names[1] && names[2]);
    uint64_t predicate=9; args=(fgo_stream_args){{names[0]},{0}};
    CHECK(command(queries,"glIsQuery",args,&predicate)==FGO_OK && !predicate);
    uint64_t untouched=UINT64_C(0xabcdef0123456789);
    args=(fgo_stream_args){{names[0],0x8866,PTR(&untouched)},{0}};
    CHECK(command(queries,"glGetQueryObjectui64v",args,NULL)==FGO_INVALID && untouched==UINT64_C(0xabcdef0123456789));
    uint64_t measured[3]={0};
    for (unsigned i=0;i<3;++i) {
        uint32_t id=i==2?names[1]:names[0];
        args=(fgo_stream_args){{id,0x8e28},{0}};
        CHECK(command(queries,"glQueryCounter",args,NULL)==FGO_OK);
        args=(fgo_stream_args){{id},{0}};
        CHECK(command(queries,"glIsQuery",args,&predicate)==FGO_OK && predicate==1);
        int32_t available=-1; args=(fgo_stream_args){{id,0x8867,PTR(&available)},{0}};
        CHECK(command(queries,"glGetQueryObjectiv",args,NULL)==FGO_OK && available==1 && observed_available!=0);
        args=(fgo_stream_args){{id,0x8866,PTR(&measured[i])},{0}};
        CHECK(command(queries,"glGetQueryObjectui64v",args,NULL)==FGO_OK);
        uint64_t reference=0;
        CHECK(reference_ns(observed_ticks,env.properties.limits.timestampPeriod,&reference) && measured[i]==reference);
        if (i) CHECK(measured[i]>=measured[i-1]); /* Equal is permitted; no invented minimum duration. */
    }
    fgo_vk_guest_query_stats stats={0};
    CHECK(fgo_vk_guest_queries_stats(queries,&stats)==FGO_OK && stats.timestamps_written==3 &&
          stats.submissions==3 && stats.completed==3 && stats.query_pools_created==2 &&
          stats.queries_instantiated==2 && stats.queries_live==2 && stats.result_reads==6 && native_reads==6);
    args=(fgo_stream_args){{names[0],0x9194,PTR(&untouched)},{0}};
    CHECK(command(queries,"glGetQueryObjectui64v",args,NULL)==FGO_OK && observed_status==VK_SUCCESS && observed_available!=0);
    uint64_t reference=0;
    CHECK(reference_ns(observed_ticks,env.properties.limits.timestampPeriod,&reference) && untouched==reference);
    untouched=UINT64_C(0xabcdef0123456789);args=(fgo_stream_args){{names[0],0x9195,PTR(&untouched)},{0}};
    CHECK(command(queries,"glGetQueryObjectui64v",args,NULL)==FGO_UNAVAILABLE && untouched==UINT64_C(0xabcdef0123456789));
    CHECK(reset_owned_query(&env,observed_pool));
    args=(fgo_stream_args){{names[0],0x9194,PTR(&untouched)},{0}};
    CHECK(command(queries,"glGetQueryObjectui64v",args,NULL)==FGO_OK && observed_status==VK_NOT_READY && !observed_available && untouched==UINT64_C(0xabcdef0123456789));
    int32_t available=-1;args=(fgo_stream_args){{names[0],0x8867,PTR(&available)},{0}};
    CHECK(command(queries,"glGetQueryObjectiv",args,NULL)==FGO_OK && observed_status==VK_NOT_READY && !observed_available && !available);
    args=(fgo_stream_args){{names[0],0x8e28},{0}};
    CHECK(command(queries,"glQueryCounter",args,NULL)==FGO_OK);
    args=(fgo_stream_args){{names[0],0x9194,PTR(&untouched)},{0}};
    CHECK(command(queries,"glGetQueryObjectui64v",args,NULL)==FGO_OK && observed_status==VK_SUCCESS && observed_available!=0);
    CHECK(reference_ns(observed_ticks,env.properties.limits.timestampPeriod,&reference) && untouched==reference);
    CHECK(native_reset_submissions==1 && native_reset_completions==1 && native_reset_pools_created==1 && native_reset_pools_released==1 && native_reset_fences_created==1 && native_reset_fences_released==1);
    CHECK(fgo_vk_guest_queries_stats(queries,&stats)==FGO_OK && stats.result_reads==10 && native_reads==10 && stats.timestamps_written==4 && stats.submissions==4 && stats.completed==4);
    untouched=UINT64_C(0xabcdef0123456789);
    args=(fgo_stream_args){{names[0],0x8866,PTR(&untouched)},{0}};
    CHECK(command(queries,"glGetQueryObjectiv",args,NULL)==FGO_UNAVAILABLE && untouched==UINT64_C(0xabcdef0123456789));
    args=(fgo_stream_args){{names[0],0x8914},{0}};
    CHECK(command(queries,"glQueryCounter",args,NULL)==FGO_UNAVAILABLE);
    uint32_t remove[]={names[0],names[0],0,UINT32_MAX}; args=(fgo_stream_args){{4,PTR(remove)},{0}};
    CHECK(command(queries,"glDeleteQueries",args,NULL)==FGO_OK);
    args=(fgo_stream_args){{names[0]},{0}};
    CHECK(command(queries,"glIsQuery",args,&predicate)==FGO_OK && !predicate);
    args=(fgo_stream_args){{names[0],0x8866,PTR(&untouched)},{0}};
    CHECK(command(queries,"glGetQueryObjectui64v",args,NULL)==FGO_INVALID && untouched==UINT64_C(0xabcdef0123456789));
    CHECK(fgo_vk_guest_queries_stats(queries,&stats)==FGO_OK && stats.query_pools_released==1 &&
          stats.names_live==2 && stats.queries_live==1 && stats.names_deleted==1);
    CHECK(fgo_vk_guest_queries_close_report(queries,&stats)==FGO_OK); queries=NULL;
    CHECK(!stats.names_live && !stats.queries_live && stats.names_generated==stats.names_released &&
          stats.query_pools_created==stats.query_pools_released && stats.query_pools_created==2 &&
          stats.command_pools_created==stats.command_pools_released && stats.command_pools_created==1 &&
          stats.fences_created==stats.fences_released && stats.fences_created==1);
    CHECK(fgo_device_drain(device)==FGO_OK); fgo_device_destroy(device); device=NULL; result=0;
    printf("PASS: %u checks; FIXTURE actual Vulkan timestamp counter/availability/native ticks->ns, NO_WAIT ready and genuine reset VK_NOT_READY destination preservation, monotonic reuse and native lifetime balance\n",checks);
failed:
    if(native_reset_unproven){fprintf(stderr,"Owned reset queue completion unproven; native ownership retained\n");return 1;}
    if (queries && fgo_vk_guest_queries_close(queries)!=FGO_OK) { fprintf(stderr,"Timestamp queue completion unproven; native ownership retained\n"); return 1; }
    if (device) fgo_device_destroy(device);
    return result;
}
