/* Logical names and the reached GL_TIMESTAMP path. No CPU-clock results.
   Native timestamp submission completes before reuse/deletion is accepted. */
#include "guest_vk_queries.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <limits.h>
enum { QUERY_NAME_LIMIT = 65536, GL_TIMESTAMP_VALUE = 0x8e28, GL_RESULT = 0x8866, GL_AVAILABLE = 0x8867, GL_RESULT_NO_WAIT = 0x9194 };
#define FUNCTIONS(X) X(CreateQueryPool) X(DestroyQueryPool) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandPool) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(QueueSubmit) X(QueueWaitIdle) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults)
typedef struct { VkQueryPool pool; uint32_t reserved,used; } query;
struct fgo_vk_guest_queries {
    fgo_vk_guest_environment env;
    fgo_vk_guest_query_stats stats;
    uint32_t next,loaded,pending,failed,closing;
    query names[QUERY_NAME_LIMIT];
    VkCommandPool pool;
    VkCommandBuffer command;
    VkFence fence;
#define DECLARE(n) PFN_vk##n n;
    FUNCTIONS(DECLARE)
#undef DECLARE
};
static int owner(fgo_vk_guest_queries *q) { return q && q->env.owner_thread(q->env.user); }
static int capability(fgo_vk_guest_queries *q) {
    return q->env.device && q->env.queue && q->env.get_device_proc && q->env.timestamp_valid_bits == 64 &&
           q->env.properties.limits.timestampComputeAndGraphics &&
           isfinite(q->env.properties.limits.timestampPeriod) && q->env.properties.limits.timestampPeriod > 0;
}
static fgo_status native(VkResult status) {
    return status == VK_SUCCESS ? FGO_OK : status == VK_TIMEOUT || status == VK_NOT_READY ? FGO_UNAVAILABLE : FGO_DRIVER_ERROR;
}
static void release_commands(fgo_vk_guest_queries *q) {
    if (q->fence) { q->DestroyFence(q->env.device,q->fence,NULL); q->fence=VK_NULL_HANDLE; ++q->stats.fences_released; }
    if (q->pool) { q->DestroyCommandPool(q->env.device,q->pool,NULL); q->pool=VK_NULL_HANDLE; ++q->stats.command_pools_released; }
    q->command=VK_NULL_HANDLE;
}
static fgo_status commands(fgo_vk_guest_queries *q) {
    if (!q->loaded) {
#define LOAD(n) q->n=(PFN_vk##n)q->env.get_device_proc(q->env.device,"vk" #n); if(!q->n)return FGO_UNAVAILABLE;
        FUNCTIONS(LOAD)
#undef LOAD
        q->loaded=1;
    }
    if (q->pool && q->command && q->fence) return FGO_OK;
    release_commands(q);
    VkCommandPoolCreateInfo p={0}; p.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO; p.queueFamilyIndex=q->env.queue_family;
    fgo_status status=native(q->CreateCommandPool(q->env.device,&p,NULL,&q->pool));
    if (q->pool) ++q->stats.command_pools_created;
    VkCommandBufferAllocateInfo a={0}; a.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO; a.commandPool=q->pool;
    a.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; a.commandBufferCount=1;
    if (!status) status=native(q->AllocateCommandBuffers(q->env.device,&a,&q->command));
    VkFenceCreateInfo f={0}; f.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (!status) { status=native(q->CreateFence(q->env.device,&f,NULL,&q->fence)); if(q->fence)++q->stats.fences_created; }
    if (status) release_commands(q);
    return status;
}
static fgo_status prior_work(fgo_vk_guest_queries *q) {
    if (q->env.flush_recording) { fgo_status status=q->env.flush_recording(q->env.user); if(status)return status; }
    return FGO_OK;
}
static fgo_status counter(fgo_vk_guest_queries *q,uint32_t id,uint32_t target) {
    if (!capability(q)) return FGO_UNAVAILABLE;
    if (target != GL_TIMESTAMP_VALUE) return FGO_UNAVAILABLE;
    if (!id || id>q->next || !q->names[id-1].reserved) return FGO_INVALID;
    fgo_status status=commands(q); if(status)return status;
    status=prior_work(q); if(status)return status;
    query *item=&q->names[id-1];
    if (!item->pool) {
        VkQueryPoolCreateInfo p={0}; p.sType=VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO; p.queryType=VK_QUERY_TYPE_TIMESTAMP; p.queryCount=1;
        status=native(q->CreateQueryPool(q->env.device,&p,NULL,&item->pool));
        if(item->pool)++q->stats.query_pools_created;
        if(status){if(item->pool){q->DestroyQueryPool(q->env.device,item->pool,NULL);item->pool=VK_NULL_HANDLE;++q->stats.query_pools_released;}return status;}
    }
    status=native(q->ResetCommandPool(q->env.device,q->pool,0)); if(status)return status;
    VkCommandBufferBeginInfo b={0}; b.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; b.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    status=native(q->BeginCommandBuffer(q->command,&b)); if(status)return status;
    q->CmdResetQueryPool(q->command,item->pool,0,1);
    q->CmdWriteTimestamp(q->command,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,item->pool,0);
    status=native(q->EndCommandBuffer(q->command)); if(status)return status;
    status=native(q->ResetFences(q->env.device,1,&q->fence)); if(status)return status;
    VkSubmitInfo submit={0}; submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO; submit.commandBufferCount=1; submit.pCommandBuffers=&q->command;
    status=native(q->QueueSubmit(q->env.queue,1,&submit,q->fence));
    if(status){q->failed=1;return status;}
    if(!item->used){item->used=1;++q->stats.queries_instantiated;++q->stats.queries_live;}
    q->pending=1; ++q->stats.submissions; ++q->stats.timestamps_written;
    status=native(q->WaitForFences(q->env.device,1,&q->fence,VK_TRUE,UINT64_C(5000000000)));
    if(status){q->failed=1;return status;} q->pending=0; ++q->stats.completed;
    return FGO_OK;
}
/* Exact non-negative binary32-period multiplication, flooring fractional ns.
   A 64x24-bit product uses two integers, avoiding a lossy double tick cast. */
_Static_assert(CHAR_BIT==8 && sizeof(float)==4 && FLT_RADIX==2 && FLT_MANT_DIG==24 && FLT_MAX_EXP==128,"Vulkan binary32 timestamp period");
static int nanoseconds(uint64_t ticks,float period,uint64_t *out) {
    uint32_t bits; memcpy(&bits,&period,4); unsigned exponent=(bits>>23)&255;
    uint32_t significand=bits&0x7fffff; if(exponent)significand|=0x800000;
    if((bits>>31)||exponent==255||!significand)return 0;
    int scale=exponent?(int)exponent-150:-149;
    uint64_t low_product=(ticks&UINT32_MAX)*significand,high_product=(ticks>>32)*significand;
    uint64_t lo=low_product+(high_product<<32),hi=(high_product>>32)+(lo<low_product);
    if(!hi&&!lo){*out=0;return 1;}
    if(scale>=0){if(hi||scale>=64||lo>(UINT64_MAX>>(unsigned)scale))return 0;*out=lo<<(unsigned)scale;return 1;}
    unsigned shift=(unsigned)-scale;
    if(shift>=128){*out=0;return 1;}
    if(shift>=64){*out=hi>>(shift-64);return 1;}
    if(hi>>shift)return 0;
    *out=(lo>>shift)|(hi<<(64-shift));return 1;
}
static fgo_status get_result(fgo_vk_guest_queries *q,const char *name,const fgo_stream_args *args) {
    if(!capability(q))return FGO_UNAVAILABLE;
    uint32_t id=(uint32_t)args->i[0],pname=(uint32_t)args->i[1];
    int wide=!strcmp(name,"glGetQueryObjectui64v");
    if(pname!=GL_AVAILABLE && !(wide&&(pname==GL_RESULT||pname==GL_RESULT_NO_WAIT)))return FGO_UNAVAILABLE;
    if(!id||id>q->next||!q->names[id-1].reserved||!q->names[id-1].used||!args->i[2])return FGO_INVALID;
    uint64_t values[2]={0};
    VkResult status=q->GetQueryPoolResults(q->env.device,q->names[id-1].pool,0,1,sizeof values,values,sizeof values,
                                          VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    ++q->stats.result_reads;
    if(status!=VK_SUCCESS && status!=VK_NOT_READY){q->failed=1;return native(status);}
    /* ARB_query_buffer_object: NO_WAIT leaves the destination unchanged if
       unavailable. Query only actual native availability, with no WAIT flag,
       partial-result bit, CPU clock or fabricated timestamp. */
    if(pname==GL_RESULT_NO_WAIT && (status!=VK_SUCCESS||!values[1]))return FGO_OK;
    if(pname==GL_RESULT && (status!=VK_SUCCESS||!values[1]))return FGO_UNAVAILABLE;
    uint64_t value=values[1]?1:0;
    if((pname==GL_RESULT||pname==GL_RESULT_NO_WAIT) && !nanoseconds(values[0],q->env.properties.limits.timestampPeriod,&value))return FGO_UNAVAILABLE;
    if(wide)memcpy((void*)(uintptr_t)args->i[2],&value,8);
    else{int32_t available=(int32_t)value;memcpy((void*)(uintptr_t)args->i[2],&available,4);}
    return FGO_OK;
}
fgo_status fgo_vk_guest_queries_open(const fgo_vk_guest_environment *env,fgo_vk_guest_queries **out) {
    if(!env||!out||env->version!=1||!env->owner_thread||!env->owner_thread(env->user))return FGO_INVALID;
    *out=NULL;fgo_vk_guest_queries *q=calloc(1,sizeof *q);if(!q)return FGO_UNAVAILABLE;q->env=*env;*out=q;return FGO_OK;
}
fgo_status fgo_vk_guest_queries_call(fgo_vk_guest_queries *q,const char *name,const fgo_stream_args *args,uint64_t *result,uint32_t *handled) {
    if(!owner(q)||!name||!args||!result||!handled)return FGO_INVALID;*handled=1;
    if(q->pending||q->failed||q->closing){++q->stats.unavailable;return FGO_UNAVAILABLE;}
    uint32_t n=(uint32_t)args->i[0];
    if(!strcmp(name,"glGenQueries")) {
        if(n>QUERY_NAME_LIMIT-q->next)return FGO_UNAVAILABLE;
        uint32_t *out=(uint32_t*)(uintptr_t)args->i[1];if(n&&!out)return FGO_INVALID;
        for(uint32_t i=0;i<n;++i){q->names[q->next].reserved=1;out[i]=++q->next;}
        q->stats.names_generated+=n;q->stats.names_live+=n;++q->stats.calls;return FGO_OK;
    }
    if(!strcmp(name,"glDeleteQueries")) {
        if(n>QUERY_NAME_LIMIT)return FGO_INVALID;
        const uint32_t *list=(const uint32_t*)(uintptr_t)args->i[1];if(n&&!list)return FGO_INVALID;
        /* Every counter already completed its fence. Check the queue boundary
           again before native destruction; a failure consumes no name/pool. */
        if(n&&q->loaded){fgo_status status=prior_work(q);if(!status)status=native(q->QueueWaitIdle(q->env.queue));if(status){q->failed=1;return status;}}
        for(uint32_t i=0;i<n;++i){uint32_t id=list[i];if(id&&id<=q->next&&q->names[id-1].reserved){query *item=&q->names[id-1];
            if(item->pool){q->DestroyQueryPool(q->env.device,item->pool,NULL);++q->stats.query_pools_released;}
            if(item->used)--q->stats.queries_live;memset(item,0,sizeof *item);--q->stats.names_live;++q->stats.names_deleted;++q->stats.names_released;}}
        ++q->stats.calls;return FGO_OK;
    }
    if(!strcmp(name,"glIsQuery")) {*result=n&&n<=q->next&&q->names[n-1].reserved&&q->names[n-1].used?1:0;++q->stats.calls;return FGO_OK;}
    if(!strcmp(name,"glQueryCounter")||!strcmp(name,"glGetQueryObjectiv")||!strcmp(name,"glGetQueryObjectui64v")) {
        fgo_status status=!strcmp(name,"glQueryCounter")?counter(q,n,(uint32_t)args->i[1]):get_result(q,name,args);
        if(!status)++q->stats.calls;else if(status==FGO_UNAVAILABLE)++q->stats.unavailable;return status;
    }
    if(!strcmp(name,"glCreateQueries")||!strcmp(name,"glBeginQuery")||!strcmp(name,"glEndQuery")||
       !strcmp(name,"glBeginQueryIndexed")||!strcmp(name,"glEndQueryIndexed")||
       !strcmp(name,"glGetQueryiv")||!strcmp(name,"glGetQueryIndexediv")||
       !strcmp(name,"glGetQueryObjectuiv")||!strcmp(name,"glGetQueryObjecti64v")||
       !strcmp(name,"glGetQueryBufferObjectiv")||!strcmp(name,"glGetQueryBufferObjectuiv")||
       !strcmp(name,"glGetQueryBufferObjecti64v")||!strcmp(name,"glGetQueryBufferObjectui64v")) {
        ++q->stats.unavailable;return FGO_UNAVAILABLE;
    }
    *handled=0;return FGO_UNAVAILABLE;
}
fgo_status fgo_vk_guest_queries_stats(fgo_vk_guest_queries *q,fgo_vk_guest_query_stats *out) {if(!owner(q)||!out)return FGO_INVALID;*out=q->stats;return FGO_OK;}
fgo_status fgo_vk_guest_queries_close_report(fgo_vk_guest_queries *q,fgo_vk_guest_query_stats *out) {
    if(!owner(q))return FGO_INVALID;q->closing=1;
    if(q->loaded){
        if(q->pending){fgo_status status=native(q->WaitForFences(q->env.device,1,&q->fence,VK_TRUE,UINT64_C(5000000000)));if(status){if(out)*out=q->stats;return status;}q->pending=0;++q->stats.completed;}
        fgo_status status=prior_work(q);if(!status)status=native(q->QueueWaitIdle(q->env.queue));if(status){if(out)*out=q->stats;return status;}
        for(uint32_t i=0;i<q->next;++i)if(q->names[i].pool){q->DestroyQueryPool(q->env.device,q->names[i].pool,NULL);q->names[i].pool=VK_NULL_HANDLE;++q->stats.query_pools_released;}
        release_commands(q);
    }
    q->stats.queries_live=0;q->stats.names_released+=q->stats.names_live;q->stats.names_live=0;if(out)*out=q->stats;free(q);return FGO_OK;
}
fgo_status fgo_vk_guest_queries_close(fgo_vk_guest_queries *q) {return fgo_vk_guest_queries_close_report(q,NULL);}
