/* Owned MSVC STL synchronisation primitives (_Mtx_*, _Cnd_*) and Win32-style kernel events for the translated image,
 * on any host (C++ standard library primitives). Linux uses only these; on Windows they replace msvcp140's and the
 * kernel's when the executor runs its owned runtime (validation of the Linux path on Windows).
 *
 * Mutexes and condition variables live in storage the guest provides ("in situ", the std::mutex / std::condition_variable
 * object itself) or that _Mtx_init / _Cnd_init allocates. The MSVC layout is kept where guest code could read it:
 * _Mtx_internal_imp_t (80 bytes: int _Type at 0, the critical-section area at 8, long _Thread_id at 72, int _Count at 76)
 * and _Cnd_internal_imp_t (72 bytes). The host object behind each sits in the area the MSVC implementation keeps for its
 * own lock. Semantics follow MSVC 14.44 crt/src/stl/mutex.cpp and cond.cpp: a plain mutex counts its owner's re-locks,
 * a non-recursive timed/try mutex refuses them, a wait gives up and takes back exactly one level of ownership.
 *
 * Kernel events are handles of this module: manual or automatic reset, waits on one or several, timeouts in ms. */
#ifndef FGO_GUEST_SYNC_H
#define FGO_GUEST_SYNC_H
#include <stddef.h>
#include <stdint.h>

namespace gsync {
enum Result { GS_SUCCESS = 0, GS_NOMEM = 1, GS_TIMEDOUT = 2, GS_BUSY = 3, GS_ERROR = 4 }; /* _Thrd_result */
enum { MTX_PLAIN = 1, MTX_TRY = 2, MTX_TIMED = 4, MTX_RECURSIVE = 0x100 };
enum { MTX_BYTES = 80, CND_BYTES = 72 };
struct Timespec64 { int64_t tv_sec; int32_t tv_nsec; }; /* _timespec64 */
uint32_t thread_id();                                   /* the id GetCurrentThreadId returns on this host */

void mtx_init_in_situ(void *mtx, int type);
void mtx_destroy_in_situ(void *mtx);
bool mtx_is_owned(const void *mtx);                     /* initialised by this module */
int mtx_lock(void *mtx);
int mtx_trylock(void *mtx);
int mtx_timedlock(void *mtx, const Timespec64 *target);
int mtx_unlock(void *mtx);
int mtx_current_owns(const void *mtx);
void cnd_init_in_situ(void *cnd);
void cnd_destroy_in_situ(void *cnd);
bool cnd_is_owned(const void *cnd);
int cnd_wait(void *cnd, void *mtx);
int cnd_timedwait(void *cnd, void *mtx, const Timespec64 *target);
/* a bounded wait for cooperative polling: GS_TIMEDOUT after ms (the mutex is held again either way) */
int cnd_wait_for(void *cnd, void *mtx, uint32_t ms);
int cnd_signal(void *cnd);
int cnd_broadcast(void *cnd);
/* releases every level the calling thread holds on mtx (administrative stop); returns the levels released */
uint32_t mtx_release_all(void *mtx);
/* xtime_get(TIME_UTC) as the STL reads it */
void xtime_now(Timespec64 *out);
int64_t xtime_get_ticks();                             /* _Xtime_get_ticks: 100 ns units since 1970-01-01 (system time) */
void thrd_sleep(const Timespec64 *target);             /* _Thrd_sleep: sleeps until the system time reaches target */

/* ---- kernel events (CreateEvent / SetEvent / ResetEvent / WaitForSingleObject / WaitForMultipleObjects / CloseHandle) */
enum : uint32_t { GS_WAIT_OBJECT_0 = 0, GS_WAIT_TIMEOUT = 258, GS_WAIT_FAILED = 0xffffffffu, GS_INFINITE = 0xffffffffu };
uint64_t event_create(bool manual_reset, bool initial_state);
bool is_event(uint64_t handle);
bool event_set(uint64_t handle);
bool event_reset(uint64_t handle);
uint32_t wait_one(uint64_t handle, uint32_t milliseconds);
uint32_t wait_many(uint32_t count, const uint64_t *handles, bool wait_all, uint32_t milliseconds);
bool handle_close(uint64_t handle);

/* ---- diagnostics (the load watch): a consistent copy under the module's own locks, nothing changed */
struct EventInfo { uint64_t handle; bool manual, signaled; uint32_t waiters; };
size_t events_snapshot(EventInfo *out, size_t capacity); /* returns the number of live events (may exceed capacity) */
int32_t mtx_owner(const void *mtx);                     /* thread id of the owner, -1 when free */
int32_t mtx_count(const void *mtx);
uint32_t cnd_waiters(const void *cnd);                 /* threads inside a wait on it now */
}

#endif
