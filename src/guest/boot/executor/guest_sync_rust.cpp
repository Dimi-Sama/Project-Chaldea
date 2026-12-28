/* guest_sync.h in Rust (src/runtime-rs/src/guest/sync.rs): its C++ names for the functions there. */
#include "guest_sync.h"

extern "C" {
void fgo_guest_mutex_init(void *, int32_t); void fgo_guest_mutex_destroy(void *); bool fgo_guest_mutex_is_owned(const void *);
int32_t fgo_guest_mutex_lock(void *); int32_t fgo_guest_mutex_trylock(void *); int32_t fgo_guest_mutex_timedlock(void *, const gsync::Timespec64 *);
int32_t fgo_guest_mutex_unlock(void *); int32_t fgo_guest_mutex_current_owns(const void *); uint32_t fgo_guest_mutex_release_all(void *);
int32_t fgo_guest_mutex_owner(const void *); int32_t fgo_guest_mutex_count(const void *);
void fgo_guest_condition_init(void *); void fgo_guest_condition_destroy(void *); bool fgo_guest_condition_is_owned(const void *);
int32_t fgo_guest_condition_wait(void *, void *); int32_t fgo_guest_condition_timedwait(void *, void *, const gsync::Timespec64 *);
int32_t fgo_guest_condition_wait_for(void *, void *, uint32_t); int32_t fgo_guest_condition_signal(void *); int32_t fgo_guest_condition_broadcast(void *);
uint32_t fgo_guest_condition_waiters(const void *);
uint32_t fgo_guest_thread_id(void); void fgo_guest_time_now(gsync::Timespec64 *); int64_t fgo_guest_time_ticks(void); void fgo_guest_time_sleep(const gsync::Timespec64 *);
uint64_t fgo_guest_event_create(bool, bool); bool fgo_guest_event_exists(uint64_t); bool fgo_guest_event_set(uint64_t); bool fgo_guest_event_reset(uint64_t);
bool fgo_guest_event_close(uint64_t); uint32_t fgo_guest_event_wait(uint32_t, const uint64_t *, bool, uint32_t); size_t fgo_guest_events_snapshot(gsync::EventInfo *, size_t);
}
namespace gsync {
uint32_t thread_id() { return fgo_guest_thread_id(); }
void mtx_init_in_situ(void *m, int type) { fgo_guest_mutex_init(m, type); }
void mtx_destroy_in_situ(void *m) { fgo_guest_mutex_destroy(m); }
bool mtx_is_owned(const void *m) { return fgo_guest_mutex_is_owned(m); }
int mtx_lock(void *m) { return fgo_guest_mutex_lock(m); }
int mtx_trylock(void *m) { return fgo_guest_mutex_trylock(m); }
int mtx_timedlock(void *m, const Timespec64 *target) { return fgo_guest_mutex_timedlock(m, target); }
int mtx_unlock(void *m) { return fgo_guest_mutex_unlock(m); }
int mtx_current_owns(const void *m) { return fgo_guest_mutex_current_owns(m); }
uint32_t mtx_release_all(void *m) { return fgo_guest_mutex_release_all(m); }
int32_t mtx_owner(const void *m) { return fgo_guest_mutex_owner(m); }
int32_t mtx_count(const void *m) { return fgo_guest_mutex_count(m); }
void cnd_init_in_situ(void *c) { fgo_guest_condition_init(c); }
void cnd_destroy_in_situ(void *c) { fgo_guest_condition_destroy(c); }
bool cnd_is_owned(const void *c) { return fgo_guest_condition_is_owned(c); }
int cnd_wait(void *c, void *m) { return fgo_guest_condition_wait(c, m); }
int cnd_timedwait(void *c, void *m, const Timespec64 *target) { return fgo_guest_condition_timedwait(c, m, target); }
int cnd_wait_for(void *c, void *m, uint32_t ms) { return fgo_guest_condition_wait_for(c, m, ms); }
int cnd_signal(void *c) { return fgo_guest_condition_signal(c); }
int cnd_broadcast(void *c) { return fgo_guest_condition_broadcast(c); }
uint32_t cnd_waiters(const void *c) { return fgo_guest_condition_waiters(c); }
void xtime_now(Timespec64 *out) { fgo_guest_time_now(out); }
int64_t xtime_get_ticks() { return fgo_guest_time_ticks(); }
void thrd_sleep(const Timespec64 *target) { fgo_guest_time_sleep(target); }
uint64_t event_create(bool manual, bool initial) { return fgo_guest_event_create(manual, initial); }
bool is_event(uint64_t h) { return fgo_guest_event_exists(h); }
bool event_set(uint64_t h) { return fgo_guest_event_set(h); }
bool event_reset(uint64_t h) { return fgo_guest_event_reset(h); }
uint32_t wait_one(uint64_t h, uint32_t ms) { return fgo_guest_event_wait(1, &h, false, ms); }
uint32_t wait_many(uint32_t count, const uint64_t *handles, bool all, uint32_t ms) { return fgo_guest_event_wait(count, handles, all, ms); }
bool handle_close(uint64_t h) { return fgo_guest_event_close(h); }
size_t events_snapshot(EventInfo *out, size_t capacity) { return fgo_guest_events_snapshot(out, capacity); }
}
