#ifndef FGO_GUEST_VK_PRESENT_H
#define FGO_GUEST_VK_PRESENT_H
#include <stdint.h>
/* Private native presentation ledger. Presented means successful native queue
   submission, accepted QueuePresent and observed render-fence completion. It
   does not prove presentation-engine/display completion or a guest game scene. */
typedef struct {
    uint64_t requests,acquisitions,acquire_completed,submissions,completed,present_calls_accepted,presented,failures;
    uint64_t command_pools_created,command_pools_released;
    uint64_t render_fences_created,render_fences_released,acquire_fences_created,acquire_fences_released;
    uint64_t acquire_semaphores_created,acquire_semaphores_released,readback_buffers_created,readback_buffers_released;
    uint64_t readback_memories_created,readback_memories_released;
    uint32_t source_width,source_height,destination_width,destination_height;
    uint32_t pending_acquisition,pending_submission,uncertain_submission,failed,source_y_flipped;
} fgo_vk_guest_present_stats;
struct fgo_vk_guest_texture;
#endif
