#ifndef FGO_BOOT_THREAD_PRIMITIVES_H
#define FGO_BOOT_THREAD_PRIMITIVES_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_boot_thread_primitives fgo_boot_thread_primitives;
enum { FGO_BOOT_THREAD_PRIMITIVES_VERSION=1, FGO_BOOT_THREAD_PRIMITIVES_CAPACITY=256 };
enum { FGO_BOOT_THREAD_OBJECT_CND=1,FGO_BOOT_THREAD_OBJECT_MTX=2 };
typedef struct {
    uint32_t version,conditions_live,mutexes_live,operations_active;
    uint64_t allocated,released,waits,signals,broadcasts;
} fgo_boot_thread_primitives_stats;
/* Windows/MSVCP-specific adapter, not a portable recovered object layout.
   Borrowed object values come from actual native _Cnd_init/_Mtx_init and are
   never dereferenced by this API. A guest bridge must use its exact established
   address model. Only this registry's objects are accepted, never raw unknown
   frees. Original guest threads remain separately blocked by B20/B36.
   Operations may be called by owned fixture threads. Destruction is owner-only;
   callers must prevent new calls and quiesce concurrent metadata operations
   before final destruction (the registry is not a shared lifetime handle).
   Tracked native waits/calls or locks held by another thread retain the registry.
   Idle orphan objects and locks held by the creating owner are reclaimed. */
/* The provider of the objects: the system's msvcp140 (Windows default) or the owned implementation of
   executor/guest_sync.h (always on other hosts; on Windows when selected before create, for the owned runtime). */
void fgo_boot_thread_primitives_select_owned(int owned);
int fgo_boot_thread_primitives_owned_provider(void);
fgo_status fgo_boot_thread_primitives_create(fgo_boot_thread_primitives **);
fgo_status fgo_boot_thread_primitives_destroy(fgo_boot_thread_primitives *);
/* Aborted guest shutdown only. release_current_locks may be called by any
   current native thread and releases only its own registry-tracked recursion.
   prepare_stop is creating-owner-only: releases that owner's locks, then wakes
   live conditions. Objects and active wait counts survive until workers join.
   Caller sets stop flags/prevents new waits first. Broadcast is not a substitute
   for predicate synchronization with a concurrently entering native wait. */
fgo_status fgo_boot_thread_primitives_release_current_locks(fgo_boot_thread_primitives *);
fgo_status fgo_boot_thread_primitives_prepare_stop(fgo_boot_thread_primitives *);
fgo_status fgo_boot_thread_primitives_snapshot(fgo_boot_thread_primitives *,fgo_boot_thread_primitives_stats *);
/* Metadata predicate only. Invalid arguments, wrong kind and unknown objects
   return zero. Zero never authorizes passing a raw pointer to a host function:
   an in-situ fallback needs its separate established ownership/span evidence. */
uint32_t fgo_boot_thread_primitives_owns(fgo_boot_thread_primitives *,const void *object,uint32_t kind);
/* native_result is exact SDK _Thrd_result int, not fgo_status. Failure to find a
   provider/object is explicit fgo INVALID/UNAVAILABLE, never native success.
   Initializers do not overwrite an already owned object in the output cell. */
fgo_status fgo_boot_cnd_init(fgo_boot_thread_primitives *,void **object,int32_t *native_result);
fgo_status fgo_boot_cnd_destroy(fgo_boot_thread_primitives *,void *object);
fgo_status fgo_boot_mtx_init(fgo_boot_thread_primitives *,int32_t type,void **object,int32_t *native_result);
fgo_status fgo_boot_mtx_destroy(fgo_boot_thread_primitives *,void *object);
fgo_status fgo_boot_mtx_lock(fgo_boot_thread_primitives *,void *,int32_t *native_result);
fgo_status fgo_boot_mtx_trylock(fgo_boot_thread_primitives *,void *,int32_t *native_result);
fgo_status fgo_boot_mtx_unlock(fgo_boot_thread_primitives *,void *,int32_t *native_result);
fgo_status fgo_boot_mtx_current_owns(fgo_boot_thread_primitives *,void *,int32_t *native_result);
fgo_status fgo_boot_cnd_wait(fgo_boot_thread_primitives *,void *condition,void *mutex,int32_t *native_result);
/* Administrative bounded native wait for cooperative runtime polling. Exact
   SDK timed wait reacquires the mutex on success or timeout; native_result2 is
   a real timeout (FGO_DRIVER_ERROR, following this module's native mapping),
   never synthesized guest success. milliseconds must be <=INT32_MAX-1. */
fgo_status fgo_boot_cnd_wait_for(fgo_boot_thread_primitives *,void *condition,void *mutex,uint32_t milliseconds,int32_t *native_result);
fgo_status fgo_boot_cnd_signal(fgo_boot_thread_primitives *,void *,int32_t *native_result);
fgo_status fgo_boot_cnd_broadcast(fgo_boot_thread_primitives *,void *,int32_t *native_result);
#ifdef __cplusplus
}
#endif
#endif
