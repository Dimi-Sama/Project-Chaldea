/* Real queue-fence markers for the actually reached guest sync vocabulary.
   Fence signal scope includes every earlier submitted command on this queue:
   https://docs.vulkan.org/spec/latest/chapters/synchronization.html#synchronization-fences-signaling
   vkQueueSubmit allows submitCount=0, pSubmits=NULL and a nonnull fence:
   https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit.html */
#include "guest_vk_sync.h"
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <stdio.h>
enum { SYNC_LIMIT=65536, GL_SYNC_ALREADY_SIGNALED_VALUE=0x911a, GL_SYNC_TIMEOUT_EXPIRED_VALUE=0x911b,
       GL_SYNC_CONDITION_SATISFIED_VALUE=0x911c, GL_SYNC_WAIT_FAILED_VALUE=0x911d };
typedef struct { VkFence fence;uint64_t token;uint32_t live,submitted,complete,deleted; } sync_item;
struct fgo_vk_guest_sync {
    fgo_vk_guest_environment env;fgo_vk_guest_sync_stats stats;
    uint32_t generation,next,failed,closing;
    sync_item items[SYNC_LIMIT];
    PFN_vkCreateFence CreateFence;PFN_vkDestroyFence DestroyFence;
    PFN_vkQueueSubmit QueueSubmit;PFN_vkGetFenceStatus GetFenceStatus;
    PFN_vkWaitForFences WaitForFences;PFN_vkQueueWaitIdle QueueWaitIdle;
};
static atomic_uint generation=1;
static int owner(fgo_vk_guest_sync *s) { return s && s->env.owner_thread(s->env.user); }
static fgo_status driver(fgo_vk_guest_sync *s,VkResult result,const char *operation) {
    if (result==VK_SUCCESS) return FGO_OK;
    if (result==VK_TIMEOUT || result==VK_NOT_READY) return FGO_UNAVAILABLE;
    ++s->stats.errors;char text[160];snprintf(text,sizeof text,"Vulkan sync %s: VkResult%d",operation,result);
    fgo_log(s->env.diagnostics,2,text);return FGO_DRIVER_ERROR;
}
static fgo_status prior_work(fgo_vk_guest_sync *s) {
    if (!s->env.flush_recording) return FGO_OK;
    fgo_status status=s->env.flush_recording(s->env.user);
    if (!status) ++s->stats.flushes;
    return status;
}
static void completed(fgo_vk_guest_sync *s,sync_item *item) {
    if (item->submitted && !item->complete) { item->complete=1;++s->stats.completed; }
}
static void release_native(fgo_vk_guest_sync *s,sync_item *item) {
    if (item->fence) { s->DestroyFence(s->env.device,item->fence,NULL);item->fence=VK_NULL_HANDLE;++s->stats.fences_released;if(!item->submitted)--s->stats.unpublished_live; }
    if (item->deleted) { item->deleted=0;--s->stats.deferred_live; }
}
static sync_item *lookup(fgo_vk_guest_sync *s,uint64_t token) {
    uint32_t slot=(uint32_t)(token&UINT64_C(0xffffff));
    if (!slot || slot>s->next) return NULL;
    sync_item *item=&s->items[slot-1];return item->live && item->token==token?item:NULL;
}
static fgo_status collect_deleted(fgo_vk_guest_sync *s) {
    for (uint32_t i=0;i<s->next;++i) {
        sync_item *item=&s->items[i];if (!item->deleted || !item->fence) continue;
        VkResult result=s->GetFenceStatus(s->env.device,item->fence);
        if (result==VK_NOT_READY) continue;
        if (result!=VK_SUCCESS) { s->failed=1;return driver(s,result,"retired fence poll"); }
        completed(s,item);release_native(s,item);
    }
    return FGO_OK;
}
fgo_status fgo_vk_guest_sync_open(const fgo_vk_guest_environment *env,fgo_vk_guest_sync **out) {
    if (!env || !out || env->version!=1 || !env->device || !env->queue || !env->get_device_proc ||
        !env->owner_thread || !env->owner_thread(env->user)) return FGO_INVALID;
    *out=NULL;fgo_vk_guest_sync *s=calloc(1,sizeof *s);if (!s) return FGO_UNAVAILABLE;s->env=*env;
    unsigned current=atomic_load(&generation);
    for (;;) {
        if (!current || current==UINT32_MAX) { free(s);return FGO_UNAVAILABLE; }
        if (atomic_compare_exchange_weak(&generation,&current,current+1)) break;
    }
    s->generation=current;
#define LOAD(n) s->n=(PFN_vk##n)env->get_device_proc(env->device,"vk" #n);if(!s->n){free(s);return FGO_UNAVAILABLE;}
    LOAD(CreateFence) LOAD(DestroyFence) LOAD(QueueSubmit) LOAD(GetFenceStatus) LOAD(WaitForFences) LOAD(QueueWaitIdle)
#undef LOAD
    *out=s;return FGO_OK;
}
static fgo_status fence(fgo_vk_guest_sync *s,const fgo_stream_args *args,uint64_t *out) {
    if ((uint32_t)args->i[0]!=0x9117) return FGO_UNAVAILABLE;
    if ((uint32_t)args->i[1]) return FGO_INVALID;
    if (s->next==SYNC_LIMIT) return FGO_UNAVAILABLE;
    fgo_status status=prior_work(s);if(status)return status;status=collect_deleted(s);if(status)return status;
    sync_item *item=&s->items[s->next];VkFenceCreateInfo info={0};info.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkResult result=s->CreateFence(s->env.device,&info,NULL,&item->fence);
    if (result!=VK_SUCCESS) return driver(s,result,"create fence");
    ++s->stats.fences_created;
    /* No command buffer and no CPU signal. Native fence scope covers earlier
       submitted work on this same queue, after prior_work flushes recordings. */
    result=s->QueueSubmit(s->env.queue,0,NULL,item->fence);
    if (result!=VK_SUCCESS) {
        /* Retain on every submission failure. No guest token is published,
           and no successful-submission/completion count is invented. Checked
           queue-idle proof at close is required before destroying the fence. */
        ++s->next;++s->stats.unpublished_live;s->failed=1;
        return driver(s,result,"queue marker");
    }
    ++s->next;item->token=UINT64_C(0x5300000000000000)|((uint64_t)s->generation<<24)|s->next;
    item->live=item->submitted=1;++s->stats.tokens_created;++s->stats.tokens_live;++s->stats.submissions;
    *out=item->token;return FGO_OK;
}
static fgo_status wait_client(fgo_vk_guest_sync *s,const fgo_stream_args *args,uint64_t *out) {
    *out=GL_SYNC_WAIT_FAILED_VALUE;sync_item *item=lookup(s,args->i[0]);
    if (!item || ((uint32_t)args->i[1]&~1u)) return FGO_INVALID;
    if ((uint32_t)args->i[1]&1u) { fgo_status status=prior_work(s);if(status)return status; }
    ++s->stats.client_waits;VkResult result=s->GetFenceStatus(s->env.device,item->fence);
    if (result==VK_SUCCESS) { completed(s,item);*out=GL_SYNC_ALREADY_SIGNALED_VALUE;++s->stats.already_signaled;return FGO_OK; }
    if (result!=VK_NOT_READY) { s->failed=1;return driver(s,result,"client fence poll"); }
    if (!args->i[2]) { *out=GL_SYNC_TIMEOUT_EXPIRED_VALUE;++s->stats.timeout_expired;return FGO_OK; }
    result=s->WaitForFences(s->env.device,1,&item->fence,VK_TRUE,args->i[2]);
    if (result==VK_SUCCESS) { completed(s,item);*out=GL_SYNC_CONDITION_SATISFIED_VALUE;++s->stats.condition_satisfied;return FGO_OK; }
    if (result==VK_TIMEOUT) { *out=GL_SYNC_TIMEOUT_EXPIRED_VALUE;++s->stats.timeout_expired;return FGO_OK; }
    s->failed=1;return driver(s,result,"client fence wait");
}
static fgo_status delete_sync(fgo_vk_guest_sync *s,uint64_t token) {
    sync_item *item=lookup(s,token);if(!item)return FGO_INVALID;
    VkResult result=s->GetFenceStatus(s->env.device,item->fence);
    if (result!=VK_SUCCESS && result!=VK_NOT_READY) { s->failed=1;return driver(s,result,"delete fence poll"); }
    item->live=0;--s->stats.tokens_live;++s->stats.tokens_deleted;++s->stats.tokens_released;
    if (result==VK_SUCCESS) { completed(s,item);release_native(s,item); }
    else { item->deleted=1;++s->stats.deferred_live; }
    return FGO_OK;
}
fgo_status fgo_vk_guest_sync_call(fgo_vk_guest_sync *s,const char *name,const fgo_stream_args *args,uint64_t *out,uint32_t *handled) {
    if (!owner(s) || !name || !args || !out || !handled) return FGO_INVALID;
    *handled=0;
    int is_fence=!strcmp(name,"glFenceSync"),is_wait=!strcmp(name,"glClientWaitSync"),is_delete=!strcmp(name,"glDeleteSync");
    if (!is_fence && !is_wait && !is_delete) return FGO_UNAVAILABLE;
    *handled=1;*out=is_wait?GL_SYNC_WAIT_FAILED_VALUE:0;++s->stats.calls;
    if (s->closing || s->failed) { ++s->stats.unavailable;return FGO_UNAVAILABLE; }
    fgo_status status=is_fence?fence(s,args,out):is_wait?wait_client(s,args,out):delete_sync(s,args->i[0]);
    if (status==FGO_UNAVAILABLE) ++s->stats.unavailable;
    return status;
}
fgo_status fgo_vk_guest_sync_stats_read(fgo_vk_guest_sync *s,fgo_vk_guest_sync_stats *out) {
    if (!owner(s) || !out) return FGO_INVALID;*out=s->stats;return FGO_OK;
}
fgo_status fgo_vk_guest_sync_close_report(fgo_vk_guest_sync *s,fgo_vk_guest_sync_stats *out) {
    if (!owner(s)) return FGO_INVALID;s->closing=1;
    fgo_status status=prior_work(s);if(status){if(out)*out=s->stats;return status;}
    for (uint32_t i=0;i<s->next;++i) {
        sync_item *item=&s->items[i];if(!item->fence || !item->submitted || item->complete)continue;
        status=driver(s,s->WaitForFences(s->env.device,1,&item->fence,VK_TRUE,UINT64_C(5000000000)),"close fence completion");
        if(status){if(out)*out=s->stats;return status;}completed(s,item);
    }
    status=driver(s,s->QueueWaitIdle(s->env.queue),"close queue completion");
    if(status){if(out)*out=s->stats;return status;}
    for (uint32_t i=0;i<s->next;++i) {
        sync_item *item=&s->items[i];completed(s,item);
        if(item->live){item->live=0;--s->stats.tokens_live;++s->stats.tokens_released;}
        release_native(s,item);
    }
    if(out)*out=s->stats;free(s);return FGO_OK;
}
fgo_status fgo_vk_guest_sync_close(fgo_vk_guest_sync *s) { return fgo_vk_guest_sync_close_report(s,NULL); }
