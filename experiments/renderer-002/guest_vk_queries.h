#ifndef FGO_GUEST_VK_QUERIES_H
#define FGO_GUEST_VK_QUERIES_H
#include "guest_vk_resources.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_vk_guest_queries fgo_vk_guest_queries;
typedef struct {
    uint64_t calls,names_generated,names_deleted,names_released,names_live,unavailable;
    uint64_t timestamps_written,submissions,completed,result_reads;
    uint64_t queries_instantiated,queries_live;
    uint64_t query_pools_created,query_pools_released;
    uint64_t command_pools_created,command_pools_released,fences_created,fences_released;
} fgo_vk_guest_query_stats;
/* OpenGL GenQueries reserves names; it does not instantiate query objects.
   GL_TIMESTAMP first use creates a real native query pool. Counter submission
   completes synchronously before reuse/deletion. GetQueryObjectiv accepts
   RESULT_AVAILABLE; GetQueryObjectui64v accepts RESULT/RESULT_AVAILABLE.
   Results are measured native ticks converted to nanoseconds, never CPU time.
   Other targets, Begin/End, 32-bit result narrowing and no-wait results remain
   explicit UNAVAILABLE. Queue failure retains ownership for close retry. */
fgo_status fgo_vk_guest_queries_open(const fgo_vk_guest_environment *,fgo_vk_guest_queries **);
fgo_status fgo_vk_guest_queries_call(fgo_vk_guest_queries *,const char *,const fgo_stream_args *,uint64_t *,uint32_t *handled);
fgo_status fgo_vk_guest_queries_stats(fgo_vk_guest_queries *,fgo_vk_guest_query_stats *);
fgo_status fgo_vk_guest_queries_close_report(fgo_vk_guest_queries *,fgo_vk_guest_query_stats *);
fgo_status fgo_vk_guest_queries_close(fgo_vk_guest_queries *);
#ifdef __cplusplus
}
#endif
#endif
