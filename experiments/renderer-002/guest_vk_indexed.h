#ifndef FGO_GUEST_VK_INDEXED_H
#define FGO_GUEST_VK_INDEXED_H
#include "guest_vk_shaders.h"
#include "guest_vk_pipeline.h"
#ifdef __cplusplus
extern "C" {
#endif
#define FGO_VK_GUEST_INDEXED_BATCH_LIMIT 64
typedef struct fgo_vk_guest_indexed fgo_vk_guest_indexed;
typedef struct {
    int32_t count,base_vertex;
    /* Byte offset relative to the resident NV element range, never a host
       pointer or native GPU address. UInt16 native firstIndex is offset/2. */
    uint64_t index_byte_offset;
} fgo_vk_guest_indexed_batch;
typedef struct {
    uint32_t program,mode,index_type,batch_count,enabled_attributes,uniform_by_address;
    int32_t viewport[4],scissor[4];
    fgo_vk_guest_pipeline_state pipeline;
    /* Parent owns array/state snapshot. NV vertex/element ranges preserve
       resource,offset,length,generation; re-resolved and checked read-resident.
       Common binding0 is the actual object range; generation0 is permitted. */
    fgo_buffer_view vertex_range,index_range,common_uniform;
    fgo_vk_guest_indexed_batch batches[FGO_VK_GUEST_INDEXED_BATCH_LIMIT];
} fgo_vk_guest_indexed_request;
typedef struct {
    uint64_t requested,submitted,completed,failed,draws,indices,zero_batches;
    uint64_t descriptor_pools_created,descriptor_pools_released;
    uint64_t uniform_buffers_created,uniform_buffers_released,uniform_memories_created,uniform_memories_released;
    uint64_t buffer_pins_started,buffer_pins_ended,buffer_pins_live;
    uint64_t command_pools_created,command_pools_released,fences_created,fences_released;
    uint32_t pending,uncertain_submission,retained_failure;
} fgo_vk_guest_indexed_stats;
/* Narrow actual UI MDE: TRIANGLES/UNSIGNED_SHORT, active attrs0..2 binding0,
   stride24 and proved formats. Original count/baseVertex/index offsets and
   native buffers are bound, with no supplied geometry or GPU-address fallback.
   Parent preserves caller synchronization for raw persistent mapped pointers.
   Core private GPU read pins retain all distinct buffers until actual fence/
   queue completion. Any completion failure bars subsequent draw calls. */
fgo_status fgo_vk_guest_indexed_open(const fgo_vk_guest_environment *,fgo_device *,const char *directory,fgo_vk_guest_indexed **);
fgo_status fgo_vk_guest_indexed_execute(fgo_vk_guest_indexed *,fgo_vk_guest_resources *,fgo_vk_guest_shaders *,fgo_vk_guest_pipelines *,const fgo_vk_guest_indexed_request *);
fgo_status fgo_vk_guest_indexed_stats_read(fgo_vk_guest_indexed *,fgo_vk_guest_indexed_stats *);
fgo_status fgo_vk_guest_indexed_close_report(fgo_vk_guest_indexed *,fgo_vk_guest_indexed_stats *);
fgo_status fgo_vk_guest_indexed_close(fgo_vk_guest_indexed *);
#ifdef __cplusplus
}
#endif
#endif
