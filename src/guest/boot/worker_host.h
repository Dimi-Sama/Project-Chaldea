#ifndef FGO_BOOT_WORKER_HOST_H
#define FGO_BOOT_WORKER_HOST_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_boot_worker_host fgo_boot_worker_host;
typedef struct fgo_boot_worker fgo_boot_worker;
/* Capacity: guest-created threads over the life of the host. The game creates 34 without sound; with its sound engine
   running it adds its render thread, 32 cue threads and two threads per Ogg stream player (11 stream slots). */
enum { FGO_BOOT_WORKER_HOST_VERSION=1,FGO_BOOT_WORKER_HOST_CAPACITY=512 };
enum { FGO_BOOT_WORKER_READY=1,FGO_BOOT_WORKER_ENTERED=2,FGO_BOOT_WORKER_EXITED=3,
       FGO_BOOT_WORKER_STOP_REQUESTED=4,FGO_BOOT_WORKER_JOINED=5 };
typedef struct {
    uint32_t version,event,creator_rva,entry_rva,host_thread_id;
    uint64_t worker_id;
    uint32_t entry_executed,exit_code,callback_exception;
} fgo_boot_worker_event;
/* Typed owned host callbacks, never raw guest addresses. The profile callback
   installs its actual GT/CPU/stack/TLS/EH then dispatches the guest entry.
   Observation is diagnostic and cannot replace the guest launch handshake.
   Observer must not throw; no host callback may delete its live worker/host. */
typedef uint32_t (*fgo_boot_worker_entry_fn)(void *user,const fgo_boot_worker *control);
typedef void (*fgo_boot_worker_observer_fn)(void *user,const fgo_boot_worker_event *);
typedef struct {
    uint32_t version,atomic_contract_ready,creator_rva,entry_rva;
    uint64_t guest_stack_bytes,host_stack_reserve_bytes;
    fgo_boot_worker_entry_fn entry;
    void *entry_user; /* Borrowed until join; profile owns actual guest args. */
    fgo_boot_worker_observer_fn observe;
    void *observer_user; /* Borrowed through host destruction. */
} fgo_boot_worker_desc;
typedef struct {
    uint32_t version,host_ready,start_released,entry_executed,finished,joined;
    uint32_t stop_requested,callback_exception,exit_code,host_thread_id,join_pending;
    uint64_t worker_id,guest_stack_bytes,host_stack_reserve_bytes;
    uint32_t creator_rva,entry_rva;
} fgo_boot_worker_snapshot;
/* entry_executed tracks the OWNED dispatch callback, not a first translated
   routine. The profile records actual guest entry separately. finished denotes
   callback return; only joined proves native/CRT thread termination. */
typedef struct {
    uint32_t version,workers_created,workers_started,workers_finished,workers_joined;
    uint32_t workers_retained,callback_exceptions;
} fgo_boot_worker_host_stats;
/* Owner-controlled destruction; descendants may create/start/join workers.
   Windows uses private CRT _beginthreadex; Linux uses a joinable pthread with an
   explicit host stack size. Public API has no native handles,
   Win32 layouts or guest function-pointer casts. atomic_contract_ready is the
   caller's reviewed gate; zero denies creation, not an atomic implementation.
   create never executes entry: wait_ready observes the gated host trampoline,
   start explicitly releases it. No synthetic guest started flag is written.
   Root must route original waits/joins/closes to its owned worker-token map;
   neither an opaque worker nor any service-owned handle may be native-passed.
   Prevent new calls before final destroy. Stop is cooperative: join timeout
   retains all borrowed guest/image/runtime state. No detach/kill/TerminateProcess. */
fgo_status fgo_boot_worker_host_create(fgo_boot_worker_host **);
fgo_status fgo_boot_worker_create(fgo_boot_worker_host *,const fgo_boot_worker_desc *,fgo_boot_worker **);
fgo_status fgo_boot_worker_wait_ready(fgo_boot_worker_host *,fgo_boot_worker *,uint32_t timeout_ms);
fgo_status fgo_boot_worker_start(fgo_boot_worker_host *,fgo_boot_worker *);
fgo_status fgo_boot_worker_request_stop(fgo_boot_worker_host *,fgo_boot_worker *);
/* Stops admission of new workers before requesting every registered stop. */
fgo_status fgo_boot_worker_host_request_stop(fgo_boot_worker_host *);
/* Acquire-load stop flag; root may check it at translated entry/sleep/wait seams.
   It does not interrupt an OS wait; those adapters need an explicit wake policy. */
uint32_t fgo_boot_worker_stop_requested(const fgo_boot_worker *);
fgo_status fgo_boot_worker_snapshot_read(fgo_boot_worker_host *,fgo_boot_worker *,fgo_boot_worker_snapshot *);
fgo_status fgo_boot_worker_host_snapshot(fgo_boot_worker_host *,fgo_boot_worker_host_stats *);
/* Windows SDK scheduling operations on this service's retained native thread
   handle, serialized with join closure. Linux maps priority to the thread's
   nice value and reports OS failures. With FGO_HAVE_SDL3_NATIVE_PRIORITY, an
   EACCES/EPERM denial may use SDL's existing desktop/RealtimeKit nice helper.
   Success requires getpriority to confirm the requested nice value or better;
   SDL's less urgent clamp is rejected, with restoration of the prior value
   attempted when captured. No scheduler policy or resource limit is changed.
   Up to 16 portable.scheduler records report actual applied_nice (omitted
   if its query fails), final result/error and initial setpriority errno;
   a failed rollback leaves its actual final nice visible in that record.
   An ideal processor is a recorded advisory
   preference (it never restricts affinity). No handle escapes. Result/error
   outputs use the Win32 contract, including previous ideal DWORD/MAX on failure.
   Profile must independently reject a logically closed guest token. */
fgo_status fgo_boot_worker_set_ideal_processor(fgo_boot_worker_host *,fgo_boot_worker *,uint32_t processor,uint32_t *previous,uint32_t *native_error);
fgo_status fgo_boot_worker_set_priority(fgo_boot_worker_host *,fgo_boot_worker *,int32_t priority,int32_t *native_result,uint32_t *native_error);
/* timeout_ms is bounded and excludes UINT32_MAX/infinite. Self-join is INVALID;
   a second simultaneous join is UNAVAILABLE with snapshot.join_pending=true.
   waits real native termination, closes its private handle exactly once and
   leaves worker metadata alive until host_destroy. Callback failure remains
   DRIVER_ERROR even though join/cleanup succeeds; inspect snapshot.joined. */
fgo_status fgo_boot_worker_join(fgo_boot_worker_host *,fgo_boot_worker *,uint32_t timeout_ms,fgo_boot_worker_snapshot *);
fgo_status fgo_boot_worker_host_join_all(fgo_boot_worker_host *,uint32_t timeout_ms);
/* Does not stop or join implicitly. Retains context unless EVERY worker joined.
   Each GT/TLS/EH and the image/runtime may be freed only after confirmed joins. */
fgo_status fgo_boot_worker_host_destroy(fgo_boot_worker_host *);
#ifdef __cplusplus
}
#endif
#endif
