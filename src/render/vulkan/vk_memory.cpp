/* The device's memory: blocks of the driver, given out in parts. vk_backend_rust.cpp has the same functions over the Rust one. */
#include "vk_internal.h"
#include <algorithm>
namespace fgovk {
int vk_memory_type(Device *d,uint32_t bits,VkMemoryPropertyFlags required,VkMemoryPropertyFlags preferred){
    int best=-1;
    for(uint32_t i=0;i<d->memory.memoryTypeCount;++i){
        if(!(bits&(1u<<i)))continue;VkMemoryPropertyFlags f=d->memory.memoryTypes[i].propertyFlags;
        if((f&required)!=required)continue;
        if((f&preferred)==preferred)return (int)i;
        if(best<0)best=(int)i;
    }
    return best;
}
static const uint64_t BLOCK_SIZE=128ull<<20, DEDICATED_ABOVE=32ull<<20;
bool vk_allocate(Device *d,uint32_t pool,VkMemoryRequirements req,int type,Allocation *out,bool device_address){
    if(type<0||!(req.memoryTypeBits&(1u<<type)))return false;
    const bool host=(d->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)!=0;
    auto new_block=[&](uint64_t size,bool dedicated)->MemBlock*{
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=size;ai.memoryTypeIndex=(uint32_t)type;
        VkMemoryAllocateFlagsInfo fl{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};fl.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        if(device_address)ai.pNext=&fl;
        VkDeviceMemory mem;if(d->fn.AllocateMemory(d->device,&ai,nullptr,&mem)!=VK_SUCCESS)return nullptr;
        MemBlock *b=new MemBlock();b->memory=mem;b->size=size;b->type=(uint32_t)type;b->pool=pool;b->dedicated=dedicated;b->device_address=device_address;
        if(host&&d->fn.MapMemory(d->device,mem,0,VK_WHOLE_SIZE,0,&b->mapped)!=VK_SUCCESS){d->fn.FreeMemory(d->device,mem,nullptr);delete b;return nullptr;}
        if(!dedicated)b->free_ranges[0]=size;
        d->allocated_bytes+=size;d->allocation_count++;if(d->allocated_bytes>d->allocated_high_water)d->allocated_high_water=d->allocated_bytes;
        d->blocks[pool].push_back(b);return b;};
    uint64_t align=req.alignment?req.alignment:1;
    if(pool==POOL_IMAGE&&d->props.limits.bufferImageGranularity>align)align=d->props.limits.bufferImageGranularity;
    if(req.size>DEDICATED_ABOVE){MemBlock *b=new_block(req.size,true);if(!b)return false;b->used=req.size;
        out->block=b;out->memory=b->memory;out->offset=0;out->size=req.size;out->mapped=b->mapped;return true;}
    for(int attempt=0;attempt<2;++attempt){
        for(MemBlock *b:d->blocks[pool]){
            /* An address-capable buffer may only bind memory allocated with DEVICE_ADDRESS (VUID 03339). */
            if(b->dedicated||b->type!=(uint32_t)type||(device_address&&!b->device_address))continue;
            for(auto it=b->free_ranges.begin();it!=b->free_ranges.end();++it){
                uint64_t off=(it->first+align-1)/align*align,end=it->first+it->second;
                if(off+req.size>end)continue;
                uint64_t start=it->first;b->free_ranges.erase(it);
                if(off>start)b->free_ranges[start]=off-start;
                if(off+req.size<end)b->free_ranges[off+req.size]=end-(off+req.size);
                b->used+=req.size;out->block=b;out->memory=b->memory;out->offset=off;out->size=req.size;out->mapped=b->mapped?(uint8_t*)b->mapped+off:nullptr;return true;
            }
        }
        if(attempt==0&&!new_block(BLOCK_SIZE,false))return false;
    }
    return false;
}
void vk_free(Device *d,Allocation &a){
    MemBlock *b=a.block;if(!b){a=Allocation();return;}
    if(b->dedicated){
        auto &v=d->blocks[b->pool];v.erase(std::remove(v.begin(),v.end(),b),v.end());
        if(b->mapped)d->fn.UnmapMemory(d->device,b->memory);d->fn.FreeMemory(d->device,b->memory,nullptr);d->allocated_bytes-=b->size;delete b;a=Allocation();return;}
    uint64_t off=a.offset,size=a.size;b->used-=size;
    auto next=b->free_ranges.lower_bound(off);
    if(next!=b->free_ranges.end()&&off+size==next->first){size+=next->second;next=b->free_ranges.erase(next);}
    if(next!=b->free_ranges.begin()){auto prev=std::prev(next);if(prev->first+prev->second==off){prev->second+=size;a=Allocation();return;}}
    b->free_ranges[off]=size;a=Allocation();
}
bool vk_memory_has_address(Device *,const Allocation &a){return a.block&&a.block->device_address;}
uint64_t vk_memory_release(Device *d){
    uint64_t used=0;
    for(int pool=0;pool<POOL_COUNT;++pool){for(MemBlock *b:d->blocks[pool]){used+=b->used;if(b->mapped)d->fn.UnmapMemory(d->device,b->memory);d->fn.FreeMemory(d->device,b->memory,nullptr);delete b;}d->blocks[pool].clear();}
    return used;
}
}
