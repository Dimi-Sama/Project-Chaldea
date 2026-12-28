#ifndef FGO_GUEST_VK_SYNC_H
#define FGO_GUEST_VK_SYNC_H
#include "guest_vk_resources.h"
#include "backend.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_vk_guest_sync fgo_vk_guest_sync;
typedef struct {
    uint64_t calls,unavailable,errors;
    uint64_t tokens_created,tokens_deleted,tokens_released,tokens_live;
    uint64_t submissions,completed,client_waits,already_signaled,timeout_expired,condition_satisfied;
    uint64_t fences_created,fences_released,deferred_live,unpublished_live,flushes;
} fgo_vk_guest_sync_stats;
/* Reached FenceSync/ClientWaitSync/DeleteSync only. Opaque generation-tagged
   tokens never expose native fence handles. Owner-serialized queue submission
   establishes a marker covering prior submitted work, not a simulated signal.
   Optional flush_recording must submit earlier local recordings first. NULL
   requires the caller guarantee that no earlier recording remains unsubmitted;
   the currently supported owned stream helpers submit synchronously.
   Delete invalidates the token immediately, retaining an unsignaled fence until
   actual completion. Close failure retains the service and blocks new calls.
   Server waits and other sync helpers remain explicit UNAVAILABLE. */
fgo_status fgo_vk_guest_sync_open(const fgo_vk_guest_environment *,fgo_vk_guest_sync **);
fgo_status fgo_vk_guest_sync_call(fgo_vk_guest_sync *,const char *,const fgo_stream_args *,uint64_t *,uint32_t *handled);
fgo_status fgo_vk_guest_sync_stats_read(fgo_vk_guest_sync *,fgo_vk_guest_sync_stats *);
fgo_status fgo_vk_guest_sync_close_report(fgo_vk_guest_sync *,fgo_vk_guest_sync_stats *);
fgo_status fgo_vk_guest_sync_close(fgo_vk_guest_sync *);
/* Private owned provider-failure fixture seam. Context, handles, capabilities
   and owner are always obtained from the actual backend. The approved fixture
   supplies a typed procedure getter that forwards driver calls first and may
   report a failure; normal stream creation never uses a provider override. */
fgo_status fgo_vk2_stream_open_provider_fixture(void *backend,fgo_device *,const char *directory,PFN_vkGetDeviceProcAddr,fgo_stream_ops *,void **);
#ifdef __cplusplus
}
#endif
#endif
