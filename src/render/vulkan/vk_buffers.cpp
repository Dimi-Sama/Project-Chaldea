/* The guest's buffers. vk_backend_rust.cpp has the same functions over the Rust ones. */
#include "vk_internal.h"
#include <atomic>
#include <cstdio>
#include <cstring>
namespace fgovk {
static bool inside(const Buffer *b,uint64_t offset,uint64_t bytes){return offset<=b->size&&bytes<=b->size-offset;}
fgo_status vk_buffer_create(Device *d,uint64_t bytes,bool cpu_visible,Buffer *b){
    b->size=bytes;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=bytes;
    bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|
             VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|
             VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    if(d->fn.CreateBuffer(d->device,&bi,nullptr,&b->handle)!=VK_SUCCESS)return FGO_DRIVER_ERROR;
    VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,b->handle,&req);
    int type=cpu_visible?vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   d->host_buffer_type>=0?d->memory.memoryTypes[d->host_buffer_type].propertyFlags:0)
                              :vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if(!vk_allocate(d,POOL_BUFFER,req,type,&b->mem,true)){d->fn.DestroyBuffer(d->device,b->handle,nullptr);b->handle=VK_NULL_HANDLE;
        char m[160];snprintf(m,sizeof m,"Vulkan: no memory for a %llu-byte guest buffer (%s)",(unsigned long long)bytes,cpu_visible?"host visible":"device local");fgo_log(d->log,2,m);return FGO_UNAVAILABLE;}
    d->fn.BindBufferMemory(d->device,b->handle,b->mem.memory,b->mem.offset);
    static std::atomic<uint64_t> made{0};b->serial=++made;
    b->host_visible=b->mem.mapped!=nullptr;return FGO_OK;
}
/* glNamedBufferSubData: ordered with the commands around it. A fresh buffer (no command or shader address can reach it
   yet) is written directly when it is host visible; otherwise the bytes are staged and copied in command order. */
fgo_status vk_buffer_write(Device *d,Buffer *b,uint64_t offset,const void *in,uint64_t bytes){
    if(!inside(b,offset,bytes))return FGO_INVALID;
    if(!bytes)return FGO_OK;
    if(b->fresh&&b->host_visible){memcpy((uint8_t*)b->mem.mapped+offset,in,(size_t)bytes);return FGO_OK;}
    VkBuffer src;uint64_t so;void *m;if(!vk_ring_alloc(d,bytes,16,&src,&so,&m))return FGO_UNAVAILABLE;
    memcpy(m,in,(size_t)bytes);
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return FGO_DRIVER_ERROR;vk_end_rendering(d);
    if(!b->fresh)vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                           VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_UNIFORM_READ_BIT|VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_2_INDEX_READ_BIT|VK_ACCESS_2_TRANSFER_READ_BIT,
                           VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT);
    b->fresh=false;
    VkBufferCopy c{so,offset,bytes};d->fn.CmdCopyBuffer(cmd,src,b->handle,1,&c);
    vk_barrier(d,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
               VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_UNIFORM_READ_BIT|VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_2_INDEX_READ_BIT|VK_ACCESS_2_TRANSFER_READ_BIT);
    return FGO_OK;
}
fgo_status vk_buffer_copy(Device *d,Buffer *s,uint64_t so,Buffer *t,uint64_t to,uint64_t bytes){
    if(!inside(s,so,bytes)||!inside(t,to,bytes))return FGO_INVALID;
    if(!bytes)return FGO_OK;
    s->fresh=false;t->fresh=false;
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return FGO_DRIVER_ERROR;
    vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
               VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_UNIFORM_READ_BIT|VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_2_INDEX_READ_BIT|VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferCopy c{so,to,bytes};d->fn.CmdCopyBuffer(cmd,s->handle,t->handle,1,&c);
    vk_barrier(d,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
               VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_UNIFORM_READ_BIT|VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_2_INDEX_READ_BIT|VK_ACCESS_2_TRANSFER_READ_BIT);
    return FGO_OK;
}
/* Read back: everything recorded so far is submitted and completed first (a synchronous read, as glGetNamedBufferSubData). */
fgo_status vk_buffer_read(Device *d,Buffer *b,uint64_t offset,void *out,uint64_t bytes){
    if(!inside(b,offset,bytes))return FGO_INVALID;
    if(b->host_visible){fgo_status s=vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);if(s)return s;s=vk_wait(d,d->serial,UINT64_MAX,nullptr);if(s)return s;
        memcpy(out,(uint8_t*)b->mem.mapped+offset,(size_t)bytes);return FGO_OK;}
    VkBuffer dst;uint64_t doff;void *m;if(!vk_ring_alloc(d,bytes,16,&dst,&doff,&m))return FGO_UNAVAILABLE;
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return FGO_DRIVER_ERROR;
    vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_WRITE_BIT,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferCopy c{offset,doff,bytes};d->fn.CmdCopyBuffer(cmd,b->handle,dst,1,&c);
    fgo_status s=vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);if(s)return s;s=vk_wait(d,d->serial,UINT64_MAX,nullptr);if(s)return s;
    memcpy(out,m,(size_t)bytes);return FGO_OK;
}
uint64_t vk_buffer_address(Device *d,Buffer *b){
    if(!b->address){VkBufferDeviceAddressInfo ai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};ai.buffer=b->handle;b->address=d->fn.GetBufferDeviceAddress(d->device,&ai);}
    b->fresh=false;return b->address;
}
}
