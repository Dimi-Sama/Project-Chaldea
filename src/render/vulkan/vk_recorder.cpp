/* Vulkan renderer: command recording on a second thread (FGO_VK_THREADED_RECORD=1).
 *
 * The guest's thread keeps translating the GL stream, creating objects, updating descriptor sets and presenting. Only the
 * command-buffer work moves: every vkCmd* entry of the device function table is replaced by an encoder that copies the
 * call (and the arrays and structures its pointers reach) into a batch; the recording thread replays the batches into the
 * command buffer in the same order, begins and ends command buffers and submits them.
 *
 * Vulkan's threading rules, as applied here:
 *  - command pools and command buffers are used only by the recording thread once recording starts (begin, record,
 *    end, submit), and a pool is reset only after the GPU completed its previous submission (the guest thread waits for
 *    that serial before it asks for the reset, as before);
 *  - the queue is used by the recording thread for submissions and by the guest thread for presentation and
 *    vkDeviceWaitIdle, never at the same time: those calls first wait until the recorder is idle;
 *  - descriptor sets are written (vkUpdateDescriptorSets) on the guest thread before the bind that uses them is encoded,
 *    and a set is never updated once bound (pools are reset only for frames whose work completed);
 *  - anything the guest thread waits for (a serial, a readback, a query) is first submitted: vk_wait asks the recorder
 *    to reach that submission.
 * Batches hand over through a mutex, which orders the guest thread's writes (staging data, descriptor writes) before
 * the recording thread's use. */
#include "vk_internal.h"
#include "vk_upscale.h"
#include <condition_variable>
#include <deque>
#include <thread>
#include <atomic>
#include <new>

namespace fgovk {

struct Recorder;
struct OpHeader { void (*run)(OpHeader *,Recorder &); void (*drop)(OpHeader *); uint32_t size, magic; };
static const uint32_t OP_MAGIC=0x4f505243;
template<class F> struct Op { OpHeader h; F f;
    static void run(OpHeader *p,Recorder &r){reinterpret_cast<Op*>(p)->f(r);}
    static void drop(OpHeader *p){reinterpret_cast<Op*>(p)->~Op();} };
struct Batch { std::vector<uint8_t> bytes; size_t used=0; };

struct Recorder {
    Device *d=nullptr; Funcs real; /* the driver's entry points; d->fn holds the encoders */
    std::thread thread; std::mutex m; std::condition_variable work, idle;
    std::deque<Batch*> pending; std::vector<Batch*> spare; Batch *cur=nullptr;
    uint64_t pushed=0, done=0; bool stop=false;
    uint64_t submitted=0;            /* highest serial the recording thread submitted (under m) */
    VkResult failure=VK_SUCCESS;     /* first failure on the recording thread (under m) */
    VkCommandBuffer cmd=VK_NULL_HANDLE; /* recording thread only */
    uint64_t ops=0, batches=0;
    bool inline_mode=false; /* FGO_VK_THREADED_RECORD=inline: the same batches replayed on the calling thread (diagnostics) */
    static const size_t BATCH=256*1024, PUSH_AT=48*1024;

    Batch *take(size_t need){Batch *b;if(!spare.empty()){b=spare.back();spare.pop_back();}else b=new Batch();
        if(b->bytes.size()<need)b->bytes.resize(std::max(need,BATCH));b->used=0;return b;}
    /* room for `bytes` in the current batch (a new batch when it does not fit: payload and op stay together) */
    void reserve(size_t bytes){
        bytes+=1024; /* headroom: payload record headers and alignment of every copy plus the op itself */
        if(cur&&cur->used+bytes<=cur->bytes.size())return;
        push();std::lock_guard<std::mutex> lk(m);cur=take(bytes);}
    void push(){if(!cur||!cur->used)return;
        if(inline_mode){Batch *b=cur;cur=nullptr;++batches;replay(b);std::lock_guard<std::mutex> lk(m);spare.push_back(b);return;}
        {std::lock_guard<std::mutex> lk(m);pending.push_back(cur);cur=nullptr;++pushed;++batches;}work.notify_one();}
    void replay(Batch *b){for(size_t at=0;at<b->used;){OpHeader *h=reinterpret_cast<OpHeader*>(b->bytes.data()+at);
        if(h->magic!=OP_MAGIC||!h->size){char m[200];snprintf(m,sizeof m,"recording thread: damaged op at offset %zu of %zu (magic %08x size %u)",at,b->used,h->magic,h->size);fgo_log(d->log,3,m);abort();}
        const uint32_t size=h->size;h->run(h,*this);h->drop(h);at+=size;}}
    /* payload: a record of its own that replay steps over (header, then the bytes) */
    static void skip_run(OpHeader *,Recorder &){}
    static void skip_drop(OpHeader *){}
    template<class T> T *copy(const T *src,uint32_t n){if(!src||!n)return nullptr;
        const size_t hdr=(sizeof(OpHeader)+15)&~size_t(15),sz=hdr+(((sizeof(T)*n)+15)&~size_t(15));
        if(cur->used+sz>cur->bytes.size())overflow("payload",sz);
        OpHeader *h=reinterpret_cast<OpHeader*>(cur->bytes.data()+cur->used);h->run=&skip_run;h->drop=&skip_drop;h->size=(uint32_t)sz;h->magic=OP_MAGIC;
        T *dst=reinterpret_cast<T*>(cur->bytes.data()+cur->used+hdr);memcpy(dst,src,sizeof(T)*n);cur->used+=sz;return dst;}
    void overflow(const char *what,size_t sz){char m[160];snprintf(m,sizeof m,"recording thread: %s of %zu bytes overflows its batch (%zu of %zu used)",what,sz,cur->used,cur->bytes.size());fgo_log(d->log,3,m);abort();}
    template<class F> void put(F &&f){
        using O=Op<typename std::decay<F>::type>;const size_t sz=(sizeof(O)+15)&~size_t(15);
        if(!cur||cur->used+sz>cur->bytes.size())reserve(sz);
        if(cur->used+sz>cur->bytes.size())overflow("op",sz);
        O *o=new(cur->bytes.data()+cur->used) O{{&O::run,&O::drop,(uint32_t)sz,OP_MAGIC},std::forward<F>(f)};(void)o;cur->used+=sz;++ops;
        if(cur->used>=PUSH_AT)push();}
    void loop(){
        for(;;){
            Batch *b;{std::unique_lock<std::mutex> lk(m);work.wait(lk,[&]{return stop||!pending.empty();});if(pending.empty())return;b=pending.front();pending.pop_front();}
            replay(b);
            {std::lock_guard<std::mutex> lk(m);++done;spare.push_back(b);}idle.notify_all();
        }
    }
};

static Recorder *g_rec=nullptr; /* the encoders are plain functions in the table: one recorder per process (one device) */
static inline Recorder &R(){return *g_rec;}

/* ---- encoders: every argument is copied; the command buffer argument is the recording thread's own ---- */
#define ENC(name) static void VKAPI_PTR enc_##name
ENC(CmdDraw)(VkCommandBuffer,uint32_t a,uint32_t b,uint32_t c,uint32_t e){R().put([=](Recorder &r){r.real.CmdDraw(r.cmd,a,b,c,e);});}
ENC(CmdDrawIndexed)(VkCommandBuffer,uint32_t a,uint32_t b,uint32_t c,int32_t v,uint32_t e){R().put([=](Recorder &r){r.real.CmdDrawIndexed(r.cmd,a,b,c,v,e);});}
ENC(CmdDispatch)(VkCommandBuffer,uint32_t x,uint32_t y,uint32_t z){R().put([=](Recorder &r){r.real.CmdDispatch(r.cmd,x,y,z);});}
ENC(CmdBindPipeline)(VkCommandBuffer,VkPipelineBindPoint bp,VkPipeline p){R().put([=](Recorder &r){r.real.CmdBindPipeline(r.cmd,bp,p);});}
ENC(CmdBindIndexBuffer)(VkCommandBuffer,VkBuffer b,VkDeviceSize o,VkIndexType t){R().put([=](Recorder &r){r.real.CmdBindIndexBuffer(r.cmd,b,o,t);});}
ENC(CmdEndRendering)(VkCommandBuffer){R().put([=](Recorder &r){r.real.CmdEndRendering(r.cmd);});}
ENC(CmdSetCullMode)(VkCommandBuffer,VkCullModeFlags v){R().put([=](Recorder &r){r.real.CmdSetCullMode(r.cmd,v);});}
ENC(CmdSetFrontFace)(VkCommandBuffer,VkFrontFace v){R().put([=](Recorder &r){r.real.CmdSetFrontFace(r.cmd,v);});}
ENC(CmdSetPrimitiveTopology)(VkCommandBuffer,VkPrimitiveTopology v){R().put([=](Recorder &r){r.real.CmdSetPrimitiveTopology(r.cmd,v);});}
ENC(CmdSetDepthTestEnable)(VkCommandBuffer,VkBool32 v){R().put([=](Recorder &r){r.real.CmdSetDepthTestEnable(r.cmd,v);});}
ENC(CmdSetDepthWriteEnable)(VkCommandBuffer,VkBool32 v){R().put([=](Recorder &r){r.real.CmdSetDepthWriteEnable(r.cmd,v);});}
ENC(CmdSetDepthCompareOp)(VkCommandBuffer,VkCompareOp v){R().put([=](Recorder &r){r.real.CmdSetDepthCompareOp(r.cmd,v);});}
ENC(CmdSetStencilTestEnable)(VkCommandBuffer,VkBool32 v){R().put([=](Recorder &r){r.real.CmdSetStencilTestEnable(r.cmd,v);});}
ENC(CmdSetStencilOp)(VkCommandBuffer,VkStencilFaceFlags f,VkStencilOp a,VkStencilOp b,VkStencilOp c,VkCompareOp o){R().put([=](Recorder &r){r.real.CmdSetStencilOp(r.cmd,f,a,b,c,o);});}
ENC(CmdSetStencilCompareMask)(VkCommandBuffer,VkStencilFaceFlags f,uint32_t v){R().put([=](Recorder &r){r.real.CmdSetStencilCompareMask(r.cmd,f,v);});}
ENC(CmdSetStencilWriteMask)(VkCommandBuffer,VkStencilFaceFlags f,uint32_t v){R().put([=](Recorder &r){r.real.CmdSetStencilWriteMask(r.cmd,f,v);});}
ENC(CmdSetStencilReference)(VkCommandBuffer,VkStencilFaceFlags f,uint32_t v){R().put([=](Recorder &r){r.real.CmdSetStencilReference(r.cmd,f,v);});}
ENC(CmdSetPrimitiveRestartEnable)(VkCommandBuffer,VkBool32 v){R().put([=](Recorder &r){r.real.CmdSetPrimitiveRestartEnable(r.cmd,v);});}
ENC(CmdSetRasterizerDiscardEnable)(VkCommandBuffer,VkBool32 v){R().put([=](Recorder &r){r.real.CmdSetRasterizerDiscardEnable(r.cmd,v);});}
ENC(CmdSetDepthBiasEnable)(VkCommandBuffer,VkBool32 v){R().put([=](Recorder &r){r.real.CmdSetDepthBiasEnable(r.cmd,v);});}
ENC(CmdSetLineWidth)(VkCommandBuffer,float v){R().put([=](Recorder &r){r.real.CmdSetLineWidth(r.cmd,v);});}
ENC(CmdSetDepthBounds)(VkCommandBuffer,float a,float b){R().put([=](Recorder &r){r.real.CmdSetDepthBounds(r.cmd,a,b);});}
ENC(CmdSetDepthBoundsTestEnable)(VkCommandBuffer,VkBool32 v){R().put([=](Recorder &r){r.real.CmdSetDepthBoundsTestEnable(r.cmd,v);});}
ENC(CmdSetBlendConstants)(VkCommandBuffer,const float c[4]){float v[4];memcpy(v,c,sizeof v);R().put([=](Recorder &r){r.real.CmdSetBlendConstants(r.cmd,v);});}
ENC(CmdWriteTimestamp2)(VkCommandBuffer,VkPipelineStageFlags2 s,VkQueryPool q,uint32_t i){R().put([=](Recorder &r){r.real.CmdWriteTimestamp2(r.cmd,s,q,i);});}
ENC(CmdBeginQuery)(VkCommandBuffer,VkQueryPool q,uint32_t i,VkQueryControlFlags f){R().put([=](Recorder &r){r.real.CmdBeginQuery(r.cmd,q,i,f);});}
ENC(CmdEndQuery)(VkCommandBuffer,VkQueryPool q,uint32_t i){R().put([=](Recorder &r){r.real.CmdEndQuery(r.cmd,q,i);});}
ENC(CmdResetQueryPool)(VkCommandBuffer,VkQueryPool q,uint32_t a,uint32_t n){R().put([=](Recorder &r){r.real.CmdResetQueryPool(r.cmd,q,a,n);});}
ENC(CmdFillBuffer)(VkCommandBuffer,VkBuffer b,VkDeviceSize o,VkDeviceSize s,uint32_t v){R().put([=](Recorder &r){r.real.CmdFillBuffer(r.cmd,b,o,s,v);});}
/* calls with arrays: payload and op go to the same batch */
ENC(CmdSetViewport)(VkCommandBuffer,uint32_t first,uint32_t n,const VkViewport *v){Recorder &q=R();q.reserve(n*sizeof(VkViewport)+64+128);
    const VkViewport *c=q.copy(v,n);q.put([=](Recorder &r){r.real.CmdSetViewport(r.cmd,first,n,c);});}
ENC(CmdSetScissor)(VkCommandBuffer,uint32_t first,uint32_t n,const VkRect2D *v){Recorder &q=R();q.reserve(n*sizeof(VkRect2D)+64+128);
    const VkRect2D *c=q.copy(v,n);q.put([=](Recorder &r){r.real.CmdSetScissor(r.cmd,first,n,c);});}
ENC(CmdBindVertexBuffers2)(VkCommandBuffer,uint32_t first,uint32_t n,const VkBuffer *b,const VkDeviceSize *o,const VkDeviceSize *s,const VkDeviceSize *st){
    Recorder &q=R();q.reserve(n*(sizeof(VkBuffer)+3*sizeof(VkDeviceSize))+4*16+128);
    const VkBuffer *cb=q.copy(b,n);const VkDeviceSize *co=q.copy(o,n),*cs=q.copy(s,n),*cst=q.copy(st,n);
    q.put([=](Recorder &r){r.real.CmdBindVertexBuffers2(r.cmd,first,n,cb,co,cs,cst);});}
ENC(CmdBindDescriptorSets)(VkCommandBuffer,VkPipelineBindPoint bp,VkPipelineLayout l,uint32_t first,uint32_t n,const VkDescriptorSet *s,uint32_t nd,const uint32_t *dyn){
    Recorder &q=R();q.reserve(n*sizeof(VkDescriptorSet)+nd*4+32+128);const VkDescriptorSet *cs=q.copy(s,n);const uint32_t *cd=q.copy(dyn,nd);
    q.put([=](Recorder &r){r.real.CmdBindDescriptorSets(r.cmd,bp,l,first,n,cs,nd,cd);});}
ENC(CmdPushConstants)(VkCommandBuffer,VkPipelineLayout l,VkShaderStageFlags st,uint32_t off,uint32_t size,const void *v){
    Recorder &q=R();q.reserve(size+16+128);const uint8_t *c=q.copy((const uint8_t*)v,size);q.put([=](Recorder &r){r.real.CmdPushConstants(r.cmd,l,st,off,size,c);});}
ENC(CmdUpdateBuffer)(VkCommandBuffer,VkBuffer b,VkDeviceSize o,VkDeviceSize size,const void *v){
    Recorder &q=R();q.reserve((size_t)size+16+128);const uint8_t *c=q.copy((const uint8_t*)v,(uint32_t)size);q.put([=](Recorder &r){r.real.CmdUpdateBuffer(r.cmd,b,o,size,c);});}
ENC(CmdCopyBuffer)(VkCommandBuffer,VkBuffer s,VkBuffer t,uint32_t n,const VkBufferCopy *g){
    Recorder &q=R();q.reserve(n*sizeof(VkBufferCopy)+16+128);const VkBufferCopy *c=q.copy(g,n);q.put([=](Recorder &r){r.real.CmdCopyBuffer(r.cmd,s,t,n,c);});}
ENC(CmdCopyBufferToImage)(VkCommandBuffer,VkBuffer s,VkImage t,VkImageLayout l,uint32_t n,const VkBufferImageCopy *g){
    Recorder &q=R();q.reserve(n*sizeof(VkBufferImageCopy)+16+128);const VkBufferImageCopy *c=q.copy(g,n);q.put([=](Recorder &r){r.real.CmdCopyBufferToImage(r.cmd,s,t,l,n,c);});}
ENC(CmdCopyImageToBuffer)(VkCommandBuffer,VkImage s,VkImageLayout l,VkBuffer t,uint32_t n,const VkBufferImageCopy *g){
    Recorder &q=R();q.reserve(n*sizeof(VkBufferImageCopy)+16+128);const VkBufferImageCopy *c=q.copy(g,n);q.put([=](Recorder &r){r.real.CmdCopyImageToBuffer(r.cmd,s,l,t,n,c);});}
ENC(CmdCopyImage)(VkCommandBuffer,VkImage s,VkImageLayout sl,VkImage t,VkImageLayout tl,uint32_t n,const VkImageCopy *g){
    Recorder &q=R();q.reserve(n*sizeof(VkImageCopy)+16+128);const VkImageCopy *c=q.copy(g,n);q.put([=](Recorder &r){r.real.CmdCopyImage(r.cmd,s,sl,t,tl,n,c);});}
ENC(CmdBlitImage)(VkCommandBuffer,VkImage s,VkImageLayout sl,VkImage t,VkImageLayout tl,uint32_t n,const VkImageBlit *g,VkFilter f){
    Recorder &q=R();q.reserve(n*sizeof(VkImageBlit)+16+128);const VkImageBlit *c=q.copy(g,n);q.put([=](Recorder &r){r.real.CmdBlitImage(r.cmd,s,sl,t,tl,n,c,f);});}
ENC(CmdClearColorImage)(VkCommandBuffer,VkImage i,VkImageLayout l,const VkClearColorValue *v,uint32_t n,const VkImageSubresourceRange *g){
    Recorder &q=R();q.reserve(n*sizeof(VkImageSubresourceRange)+sizeof(VkClearColorValue)+32+128);
    const VkClearColorValue *cv=q.copy(v,1);const VkImageSubresourceRange *c=q.copy(g,n);q.put([=](Recorder &r){r.real.CmdClearColorImage(r.cmd,i,l,cv,n,c);});}
ENC(CmdClearDepthStencilImage)(VkCommandBuffer,VkImage i,VkImageLayout l,const VkClearDepthStencilValue *v,uint32_t n,const VkImageSubresourceRange *g){
    Recorder &q=R();q.reserve(n*sizeof(VkImageSubresourceRange)+sizeof(VkClearDepthStencilValue)+32+128);
    const VkClearDepthStencilValue *cv=q.copy(v,1);const VkImageSubresourceRange *c=q.copy(g,n);q.put([=](Recorder &r){r.real.CmdClearDepthStencilImage(r.cmd,i,l,cv,n,c);});}
ENC(CmdClearAttachments)(VkCommandBuffer,uint32_t na,const VkClearAttachment *a,uint32_t nr,const VkClearRect *g){
    Recorder &q=R();q.reserve(na*sizeof(VkClearAttachment)+nr*sizeof(VkClearRect)+32+128);
    const VkClearAttachment *ca=q.copy(a,na);const VkClearRect *cr=q.copy(g,nr);q.put([=](Recorder &r){r.real.CmdClearAttachments(r.cmd,na,ca,nr,cr);});}
ENC(CmdPipelineBarrier2)(VkCommandBuffer,const VkDependencyInfo *di){
    Recorder &q=R();q.reserve(di->memoryBarrierCount*sizeof(VkMemoryBarrier2)+di->bufferMemoryBarrierCount*sizeof(VkBufferMemoryBarrier2)+
                              di->imageMemoryBarrierCount*sizeof(VkImageMemoryBarrier2)+48+256);
    VkDependencyInfo c=*di;c.pNext=nullptr;
    c.pMemoryBarriers=q.copy(di->pMemoryBarriers,di->memoryBarrierCount);c.pBufferMemoryBarriers=q.copy(di->pBufferMemoryBarriers,di->bufferMemoryBarrierCount);
    c.pImageMemoryBarriers=q.copy(di->pImageMemoryBarriers,di->imageMemoryBarrierCount);
    q.put([=](Recorder &r){r.real.CmdPipelineBarrier2(r.cmd,&c);});}
ENC(CmdBeginRendering)(VkCommandBuffer,const VkRenderingInfo *ri){
    Recorder &q=R();q.reserve(ri->colorAttachmentCount*sizeof(VkRenderingAttachmentInfo)+2*sizeof(VkRenderingAttachmentInfo)+48+256);
    VkRenderingInfo c=*ri;c.pNext=nullptr;c.pColorAttachments=q.copy(ri->pColorAttachments,ri->colorAttachmentCount);
    c.pDepthAttachment=q.copy(ri->pDepthAttachment,ri->pDepthAttachment?1u:0u);c.pStencilAttachment=q.copy(ri->pStencilAttachment,ri->pStencilAttachment?1u:0u);
    q.put([=](Recorder &r){r.real.CmdBeginRendering(r.cmd,&c);});}
ENC(CmdSetColorBlendEnableEXT)(VkCommandBuffer,uint32_t first,uint32_t n,const VkBool32 *v){Recorder &q=R();q.reserve(n*4+16+128);
    const VkBool32 *c=q.copy(v,n);q.put([=](Recorder &r){r.real.CmdSetColorBlendEnableEXT(r.cmd,first,n,c);});}
ENC(CmdSetColorBlendEquationEXT)(VkCommandBuffer,uint32_t first,uint32_t n,const VkColorBlendEquationEXT *v){Recorder &q=R();q.reserve(n*sizeof(VkColorBlendEquationEXT)+16+128);
    const VkColorBlendEquationEXT *c=q.copy(v,n);q.put([=](Recorder &r){r.real.CmdSetColorBlendEquationEXT(r.cmd,first,n,c);});}
ENC(CmdSetColorWriteMaskEXT)(VkCommandBuffer,uint32_t first,uint32_t n,const VkColorComponentFlags *v){Recorder &q=R();q.reserve(n*4+16+128);
    const VkColorComponentFlags *c=q.copy(v,n);q.put([=](Recorder &r){r.real.CmdSetColorWriteMaskEXT(r.cmd,first,n,c);});}
#undef ENC

bool vk_recorder_start(Device *d,bool inline_mode){
    if(g_rec)return false;
    Recorder *r=new Recorder();r->d=d;r->real=d->fn;r->inline_mode=inline_mode;g_rec=r;d->rec=r;
#define SWAP(name) if(d->fn.name)d->fn.name=enc_##name;
    SWAP(CmdDraw) SWAP(CmdDrawIndexed) SWAP(CmdDispatch) SWAP(CmdBindPipeline) SWAP(CmdBindIndexBuffer) SWAP(CmdEndRendering) SWAP(CmdSetCullMode)
    SWAP(CmdSetFrontFace) SWAP(CmdSetPrimitiveTopology) SWAP(CmdSetDepthTestEnable) SWAP(CmdSetDepthWriteEnable) SWAP(CmdSetDepthCompareOp)
    SWAP(CmdSetStencilTestEnable) SWAP(CmdSetStencilOp) SWAP(CmdSetStencilCompareMask) SWAP(CmdSetStencilWriteMask) SWAP(CmdSetStencilReference)
    SWAP(CmdSetPrimitiveRestartEnable) SWAP(CmdSetRasterizerDiscardEnable) SWAP(CmdSetDepthBiasEnable) SWAP(CmdSetLineWidth) SWAP(CmdSetDepthBounds)
    SWAP(CmdSetDepthBoundsTestEnable) SWAP(CmdSetBlendConstants) SWAP(CmdWriteTimestamp2) SWAP(CmdBeginQuery) SWAP(CmdEndQuery) SWAP(CmdResetQueryPool)
    SWAP(CmdFillBuffer) SWAP(CmdSetViewport) SWAP(CmdSetScissor) SWAP(CmdBindVertexBuffers2) SWAP(CmdBindDescriptorSets) SWAP(CmdPushConstants)
    SWAP(CmdUpdateBuffer) SWAP(CmdCopyBuffer) SWAP(CmdCopyBufferToImage) SWAP(CmdCopyImageToBuffer) SWAP(CmdCopyImage) SWAP(CmdBlitImage)
    SWAP(CmdClearColorImage) SWAP(CmdClearDepthStencilImage) SWAP(CmdClearAttachments) SWAP(CmdPipelineBarrier2) SWAP(CmdBeginRendering)
    SWAP(CmdSetColorBlendEnableEXT) SWAP(CmdSetColorBlendEquationEXT) SWAP(CmdSetColorWriteMaskEXT)
#undef SWAP
    if(!inline_mode)r->thread=std::thread([r]{fgo_host_name_thread("fgo-vk-record");r->loop();});
    return true;
}
/* an external recorder (a temporal upscaler SDK that records with its own Vulkan entry points): in stream order on the
   recording thread with that thread's command buffer and the driver's table; at once when nothing records elsewhere */
void vk_record_external(Device *d,std::function<void(VkCommandBuffer,const Funcs &)> f){
    if(!d->rec){f(vk_cmd(d),d->fn);return;}
    R().put([f](Recorder &r){f(r.cmd,r.real);});
}
/* everything encoded so far has been recorded (and submitted where a submit was encoded) */
void vk_recorder_flush(Device *d){
    Recorder *r=d->rec;if(!r)return;r->push();
    std::unique_lock<std::mutex> lk(r->m);r->idle.wait(lk,[&]{return r->done==r->pushed;});
}
/* the recording thread submitted `serial` (or failed) */
void vk_recorder_wait_submitted(Device *d,uint64_t serial){
    Recorder *r=d->rec;if(!r)return;
    {std::lock_guard<std::mutex> lk(r->m);if(r->submitted>=serial)return;}
    vk_recorder_flush(d);
}
VkResult vk_recorder_failure(Device *d){Recorder *r=d->rec;if(!r)return VK_SUCCESS;std::lock_guard<std::mutex> lk(r->m);return r->failure;}
void vk_recorder_begin(Device *d,VkCommandPool pool,VkCommandBuffer cmd){
    Recorder &q=*d->rec;
    q.put([=](Recorder &r){r.real.ResetCommandPool(r.d->device,pool,0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VkResult res=r.real.BeginCommandBuffer(cmd,&bi);r.cmd=cmd;
        if(res!=VK_SUCCESS){std::lock_guard<std::mutex> lk(r.m);if(r.failure==VK_SUCCESS)r.failure=res;}});
}
void vk_recorder_submit(Device *d,VkCommandBuffer cmd,uint64_t serial,VkSemaphore wait_binary,VkSemaphore signal_binary){
    Recorder &q=*d->rec;VkSemaphore timeline=d->timeline;VkQueue queue=d->queue;
    q.put([=](Recorder &r){
        VkResult res=r.real.EndCommandBuffer(cmd);
        if(res==VK_SUCCESS){
            VkCommandBufferSubmitInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};cb.commandBuffer=cmd;
            VkSemaphoreSubmitInfo sig[2]={{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO},{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
            sig[0].semaphore=timeline;sig[0].value=serial;sig[0].stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            uint32_t nsig=1;if(signal_binary){sig[1].semaphore=signal_binary;sig[1].stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;nsig=2;}
            VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};wait.semaphore=wait_binary;wait.stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};si.commandBufferInfoCount=1;si.pCommandBufferInfos=&cb;si.signalSemaphoreInfoCount=nsig;si.pSignalSemaphoreInfos=sig;
            if(wait_binary){si.waitSemaphoreInfoCount=1;si.pWaitSemaphoreInfos=&wait;}
            res=r.real.QueueSubmit2(queue,1,&si,VK_NULL_HANDLE);}
        r.cmd=VK_NULL_HANDLE;
        std::lock_guard<std::mutex> lk(r.m);if(res!=VK_SUCCESS&&r.failure==VK_SUCCESS)r.failure=res;if(serial>r.submitted)r.submitted=serial;});
    q.push(); /* a submission is worth starting now */
}
void vk_recorder_stop(Device *d){
    Recorder *r=d->rec;if(!r)return;vk_recorder_flush(d);
    {std::lock_guard<std::mutex> lk(r->m);r->stop=true;}r->work.notify_all();if(r->thread.joinable())r->thread.join();
    char m[160];snprintf(m,sizeof m,"Vulkan recording thread: %llu commands in %llu batches",(unsigned long long)r->ops,(unsigned long long)r->batches);fgo_log(d->log,0,m);
    d->fn=r->real;for(Batch *b:r->spare)delete b;delete r->cur;d->rec=nullptr;g_rec=nullptr;delete r;
}
}
