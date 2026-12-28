/* Command buffers and their submission. vk_backend_rust.cpp has the same functions over the Rust ones. */
#include "vk_internal.h"
#include <utility>
namespace fgovk {
#define CHECK(d,expr,op) do{VkResult r_=(expr);if(r_!=VK_SUCCESS)return vk_result(d,r_,op);}while(0)
void vk_poll(Device *d){
    uint64_t v=0;if(d->fn.GetSemaphoreCounterValue(d->device,d->timeline,&v)==VK_SUCCESS&&v>d->completed)d->completed=v;
    if(d->deferred.empty())return;
    size_t keep=0;
    for(size_t i=0;i<d->deferred.size();++i){
        if(d->deferred[i].first<=d->completed)d->deferred[i].second();
        else{if(keep!=i)d->deferred[keep]=std::move(d->deferred[i]);++keep;}
    }
    d->deferred.resize(keep);
}
fgo_status vk_wait(Device *d,uint64_t serial,uint64_t timeout_ns,bool *timed_out){
    if(timed_out)*timed_out=false;
    if(serial<=d->completed)return FGO_OK;
    if(d->rec)vk_recorder_wait_submitted(d,serial); /* a serial is waited for only once its work was submitted */
    vk_poll(d);if(serial<=d->completed)return FGO_OK;
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};wi.semaphoreCount=1;wi.pSemaphores=&d->timeline;wi.pValues=&serial;
    const uint64_t a=fgo_host_ticks();
    VkResult r=d->fn.WaitSemaphores(d->device,&wi,timeout_ns);
    d->waits++;d->wait_ns+=(uint64_t)(fgo_host_seconds(a,fgo_host_ticks())*1e9);
    if(r==VK_TIMEOUT){if(timed_out)*timed_out=true;return FGO_OK;}
    if(r!=VK_SUCCESS)return vk_result(d,r,"vkWaitSemaphores");
    vk_poll(d);return FGO_OK;
}
/* GPU busy spans: queries 2i / 2i+1 belong to context i; a context is reopened only after its previous submission completed
   (vk_cmd waits), so its pair is read before the host reset that reuses it */
void vk_busy_collect(Device *d){
    Submissions &u=d->sub;if(!u.timestamps)return;
    for(uint32_t i=0;i<u.count;++i){const uint64_t serial=u.contexts[i].timed;if(!serial||serial>d->completed)continue;
        uint64_t ts[2]={};u.contexts[i].timed=0;
        if(d->fn.GetQueryPoolResults(d->device,u.timestamps,2*i,2,sizeof ts,ts,8,VK_QUERY_RESULT_64_BIT)!=VK_SUCCESS||ts[1]<ts[0])continue;
        uint32_t at=u.span_count++;while(at&&u.spans[at-1].serial>serial){u.spans[at]=u.spans[at-1];--at;} /* kept in serial order */
        u.spans[at].serial=serial;u.spans[at].ns=(uint64_t)((double)(ts[1]-ts[0])*d->props.limits.timestampPeriod);}
    if(u.span_count>256){for(uint32_t k=128;k<u.span_count;++k)u.spans[k-128]=u.spans[k];u.span_count-=128;} /* no stream consumes them */
}
uint32_t vk_busy_take(Device *d,uint64_t serial,uint64_t *ns){
    Submissions &u=d->sub;uint32_t used=0;*ns=0;while(used<u.span_count&&u.spans[used].serial<=serial)*ns+=u.spans[used++].ns;
    for(uint32_t k=used;k<u.span_count;++k)u.spans[k-used]=u.spans[k];u.span_count-=used;return used;
}
static void busy_begin(Device *d,uint32_t i){
    Submissions &u=d->sub;if(!u.timestamps)return;
    if(u.contexts[i].timed)vk_busy_collect(d);
    u.contexts[i].timed=0;d->fn.ResetQueryPool(d->device,u.timestamps,2*i,2);
    d->fn.CmdWriteTimestamp2(u.open_cmd,VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,u.timestamps,2*i);u.timing=1;
}
static void busy_end(Device *d){
    Submissions &u=d->sub;if(!u.timing)return;
    d->fn.CmdWriteTimestamp2(u.open_cmd,VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,u.timestamps,2*u.open+1);u.contexts[u.open].timed=u.open_serial;u.timing=0;
}
static void opened(Device *d,uint32_t i){Submissions &u=d->sub;auto &c=u.contexts[i];c.serial=d->serial+1;u.open_cmd=c.cmd;u.open_serial=c.serial;u.open=i;busy_begin(d,i);}
VkCommandBuffer vk_cmd(Device *d){
    Submissions &u=d->sub;if(u.open_cmd)return u.open_cmd;
    const uint32_t i=u.next;Submissions::Context &c=u.contexts[i];u.next=(u.next+1)%u.count;
    if(c.serial>d->completed){if(vk_wait(d,c.serial,UINT64_MAX,nullptr))return VK_NULL_HANDLE;}
    if(d->rec){vk_recorder_begin(d,c.pool,c.cmd);opened(d,i);return c.cmd;} /* reset and begin on the recording thread */
    d->fn.ResetCommandPool(d->device,c.pool,0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(d->fn.BeginCommandBuffer(c.cmd,&bi)!=VK_SUCCESS)return VK_NULL_HANDLE;
    opened(d,i);return c.cmd;
}
uint64_t vk_recording_serial(Device *d){return d->sub.open_cmd?d->sub.open_serial:d->serial+1;}
fgo_status vk_submit(Device *d,VkSemaphore wait_binary,VkSemaphore signal_binary){
    if(!d->sub.open_cmd){
        if(!wait_binary&&!signal_binary)return FGO_OK;
        vk_cmd(d);if(!d->sub.open_cmd)return FGO_DRIVER_ERROR;
    }
    vk_end_rendering(d);
    Submissions::Context *c=&d->sub.contexts[d->sub.open];busy_end(d);
    if(d->rec){ /* end and submit on the recording thread; the bookkeeping stays here */
        VkResult fr=vk_recorder_failure(d);if(fr!=VK_SUCCESS)return vk_result(d,fr,"recording thread");
        vk_recorder_submit(d,c->cmd,c->serial,wait_binary,signal_binary);d->sub.open_cmd=VK_NULL_HANDLE;
        d->serial=c->serial;d->submissions++;if(!d->ring.empty())d->ring[d->ring_current].serial=d->serial;return FGO_OK;}
    CHECK(d,d->fn.EndCommandBuffer(c->cmd),"vkEndCommandBuffer");
    VkCommandBufferSubmitInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};cb.commandBuffer=c->cmd;
    VkSemaphoreSubmitInfo sig[2]={{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO},{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    sig[0].semaphore=d->timeline;sig[0].value=c->serial;sig[0].stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    uint32_t nsig=1;if(signal_binary){sig[1].semaphore=signal_binary;sig[1].stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;nsig=2;}
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};wait.semaphore=wait_binary;wait.stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};si.commandBufferInfoCount=1;si.pCommandBufferInfos=&cb;si.signalSemaphoreInfoCount=nsig;si.pSignalSemaphoreInfos=sig;
    if(wait_binary){si.waitSemaphoreInfoCount=1;si.pWaitSemaphoreInfos=&wait;}
    d->sub.open_cmd=VK_NULL_HANDLE;
    VkResult r=d->fn.QueueSubmit2(d->queue,1,&si,VK_NULL_HANDLE);
    if(r!=VK_SUCCESS)return vk_result(d,r,"vkQueueSubmit2");
    d->serial=c->serial;d->submissions++;
    /* the ring chunk in use is now referenced by this submission */
    if(!d->ring.empty())d->ring[d->ring_current].serial=d->serial;
    return FGO_OK;
}
void vk_defer(Device *d,std::function<void()> f){d->deferred.push_back({vk_recording_serial(d),std::move(f)});}
size_t vk_deferred_count(Device *d){return d->deferred.size();}
void vk_run_deferred(Device *d){while(!d->deferred.empty()){auto v=std::move(d->deferred);d->deferred.clear();for(auto &x:v)x.second();}}
fgo_status vk_submissions_start(Device *d){
    Submissions &u=d->sub;
    VkSemaphoreTypeCreateInfo tci{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};tci.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE;tci.initialValue=0;
    VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};si.pNext=&tci;CHECK(d,d->fn.CreateSemaphore(d->device,&si,nullptr,&u.timeline),"timeline semaphore");
    for(auto &c:u.contexts){VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pi.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;pi.queueFamilyIndex=d->queue_family;
        CHECK(d,d->fn.CreateCommandPool(d->device,&pi,nullptr,&c.pool),"command pool");++u.count;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ai.commandPool=c.pool;ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ai.commandBufferCount=1;
        CHECK(d,d->fn.AllocateCommandBuffers(d->device,&ai,&c.cmd),"command buffer");}
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qi.queryType=VK_QUERY_TYPE_TIMESTAMP;qi.queryCount=2*u.count;VkQueryPool pool=VK_NULL_HANDLE;
    if(d->fn.CreateQueryPool(d->device,&qi,nullptr,&pool)==VK_SUCCESS){d->fn.ResetQueryPool(d->device,pool,0,qi.queryCount);u.timestamps=pool;}
    else fgo_log(d->log,1,"Vulkan: no GPU busy timestamps (query pool refused); the portable dynamic resolution holds its scale");
    return FGO_OK;
}
void vk_submissions_release(Device *d){
    Submissions &u=d->sub;for(uint32_t i=0;i<u.count;++i)if(u.contexts[i].pool)d->fn.DestroyCommandPool(d->device,u.contexts[i].pool,nullptr);
    u.count=0;if(u.timestamps)d->fn.DestroyQueryPool(d->device,u.timestamps,nullptr);if(u.timeline)d->fn.DestroySemaphore(d->device,u.timeline,nullptr);
    u.timestamps=VK_NULL_HANDLE;u.timeline=VK_NULL_HANDLE;
}
}
