/* The ring of upload buffers. vk_backend_rust.cpp has the same functions over the Rust one. */
#include "vk_internal.h"
namespace fgovk {
static const uint64_t RING_CHUNK=32ull<<20;
static bool ring_chunk_create(Device *d,uint64_t size,RingChunk *c){
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=size;
    bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
             VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if(d->fn.CreateBuffer(d->device,&bi,nullptr,&c->handle)!=VK_SUCCESS)return false;
    VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,c->handle,&req);
    if(!vk_allocate(d,POOL_BUFFER,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        d->staging_type>=0?d->memory.memoryTypes[d->staging_type].propertyFlags:VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),&c->mem,false)){
        d->fn.DestroyBuffer(d->device,c->handle,nullptr);c->handle=VK_NULL_HANDLE;return false;}
    d->fn.BindBufferMemory(d->device,c->handle,c->mem.memory,c->mem.offset);c->size=size;c->used=0;c->serial=0;return true;
}
bool vk_ring_alloc(Device *d,uint64_t bytes,uint64_t alignment,VkBuffer *buffer,uint64_t *offset,void **mapped){
    if(!bytes)bytes=1;if(alignment<16)alignment=16;
    if(bytes>RING_CHUNK){
        /* one-off chunk, destroyed after the work that reads it */
        RingChunk c;if(!ring_chunk_create(d,bytes,&c))return false;
        *buffer=c.handle;*offset=0;*mapped=c.mem.mapped;
        vk_defer(d,[d,c]()mutable{d->fn.DestroyBuffer(d->device,c.handle,nullptr);vk_free(d,c.mem);});return true;}
    for(int tries=0;;++tries){
        RingChunk &c=d->ring[d->ring_current];
        uint64_t off=(c.used+alignment-1)/alignment*alignment;
        if(off+bytes<=c.size){c.used=off+bytes;c.serial=vk_recording_serial(d);*buffer=c.handle;*offset=off;*mapped=(uint8_t*)c.mem.mapped+off;return true;}
        /* Stop new cached-uniform references to a full chunk. Existing reads
           keep their serial protection until completion; later uses migrate. */
        c.retiring=true;
        vk_poll(d);
        uint32_t next=(d->ring_current+1)%(uint32_t)d->ring.size();
        d->ring_epoch++;
        uint32_t reusable=UINT32_MAX,oldest=UINT32_MAX;uint64_t oldest_serial=UINT64_MAX;
        /* A pinned neighbour does not make the other completed chunks busy. */
        for(uint32_t n=0;n<d->ring.size();++n){const uint32_t index=(next+n)%(uint32_t)d->ring.size();
            if(index==d->ring_current)continue;const auto &candidate=d->ring[index];
            if(candidate.serial<=d->completed){reusable=index;break;}
            if(candidate.serial<=d->serial&&candidate.serial<oldest_serial){oldest=index;oldest_serial=candidate.serial;}}
        if(reusable!=UINT32_MAX){auto &reuse=d->ring[reusable];d->ring_current=reusable;reuse.used=0;reuse.cycle++;reuse.retiring=false;continue;}
        if(d->ring.size()>=Ring::MOST){
            /* Never wait for this thread's open/unsubmitted recording: no GPU
               can signal it. Submitting here would invalidate caller-local
               prepared command buffers, so a single recording exceeding the
               whole bound fails explicitly instead. */
            if(oldest==UINT32_MAX){fgo_log(d->log,2,"Vulkan upload ring exhausted by unsubmitted work (64 chunks)");return false;}
            if(vk_wait(d,oldest_serial,UINT64_MAX,nullptr)||d->ring[oldest].serial>d->completed)return false;
            auto &reuse=d->ring[oldest];d->ring_current=oldest;reuse.used=0;reuse.cycle++;reuse.retiring=false;continue;}
        RingChunk nc;if(!ring_chunk_create(d,RING_CHUNK,&nc))return false;
        d->ring.insert(next,nc);d->ring_current=next;
        if(tries>4)return false;
    }
}
bool vk_ring_start(Device *d){while(d->ring.size()<4){RingChunk c;if(!ring_chunk_create(d,RING_CHUNK,&c))return false;d->ring.insert(d->ring.size(),c);}return true;}
void vk_ring_release(Device *d){for(auto &c:d->ring){d->fn.DestroyBuffer(d->device,c.handle,nullptr);vk_free(d,c.mem);}d->ring.count=0;}
}
