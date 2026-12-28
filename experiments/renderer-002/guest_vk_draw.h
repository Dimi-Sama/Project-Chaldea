#ifndef FGO_GUEST_VK_DRAW_H
#define FGO_GUEST_VK_DRAW_H
#include "guest_vk_shaders.h"
#include "guest_vk_pipeline.h"
typedef struct fgo_vk_guest_draws fgo_vk_guest_draws;
typedef struct {
 uint32_t program,target,mode,first,count,instances;
 int32_t viewport[4],scissor[4];
 fgo_vk_guest_pipeline_state pipeline;
} fgo_vk_guest_draw_request;
typedef struct {uint64_t requested,submitted,completed,failed,uniform_buffers_created,uniform_buffers_released;} fgo_vk_guest_draw_stats;
/* Owner-only synchronous narrow draw path. Unknown descriptor/data/coordinate
   contracts fail before native submission. Guest source/state is never replaced. */
fgo_status fgo_vk_guest_draws_open(const fgo_vk_guest_environment *,fgo_device *,const char *,fgo_vk_guest_draws **);
fgo_status fgo_vk_guest_draws_execute(fgo_vk_guest_draws *,fgo_vk_guest_resources *,fgo_vk_guest_shaders *,fgo_vk_guest_pipelines *,const fgo_vk_guest_draw_request *);
fgo_status fgo_vk_guest_draws_stats(fgo_vk_guest_draws *,fgo_vk_guest_draw_stats *);
/* Completion failure retains native descriptor/uniform ownership for retry. */
fgo_status fgo_vk_guest_draws_close_report(fgo_vk_guest_draws *,fgo_vk_guest_draw_stats *);
#endif
