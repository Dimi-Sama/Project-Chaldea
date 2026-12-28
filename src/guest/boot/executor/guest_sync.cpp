/* Owned MSVC STL synchronisation primitives and kernel events: see guest_sync.h. */
#include "guest_sync.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <time.h>
#include <unistd.h>
#ifdef FGO_PS4
#include <pthread.h>
extern "C" int pthread_getthreadid_np(void);
#else
#include <sys/syscall.h>
#endif
#endif

namespace gsync {
uint32_t thread_id() {
#ifdef _WIN32
    return (uint32_t)GetCurrentThreadId();
#else
#ifdef FGO_PS4
    static thread_local uint32_t id = (uint32_t)pthread_getthreadid_np();
#else
    static thread_local uint32_t id = (uint32_t)syscall(SYS_gettid);
#endif
    return id;
#endif
}
void xtime_now(Timespec64 *out) {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    out->tv_sec = ns / 1000000000; out->tv_nsec = (int32_t)(ns % 1000000000);
}
/* milliseconds from now to target, 0 once it has passed (_Xtime_diff_to_millis2) */
static uint32_t millis_until(const Timespec64 *target) {
    Timespec64 now; xtime_now(&now);
    int64_t ms = (target->tv_sec - now.tv_sec) * 1000 + (target->tv_nsec - now.tv_nsec + 999999) / 1000000;
    return ms <= 0 ? 0u : ms > 0x7fffffff ? 0x7fffffffu : (uint32_t)ms;
}

int64_t xtime_get_ticks() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return (int64_t)(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() / 100);
}
void thrd_sleep(const Timespec64 *target) { /* cthread.cpp: sleep the remaining milliseconds until target has passed */
    Timespec64 now; xtime_now(&now);
    do {
        std::this_thread::sleep_for(std::chrono::milliseconds(millis_until(target)));
        xtime_now(&now);
    } while (now.tv_sec < target->tv_sec || (now.tv_sec == target->tv_sec && now.tv_nsec < target->tv_nsec));
}

/* ---------------------------------------------------------------- mutex: _Mtx_internal_imp_t */
struct HostMutex { std::mutex m; };
struct HostCond { std::condition_variable cv; std::atomic<uint32_t> waiters{0}; };
static const uint64_t MTX_MAGIC = 0x44454e574f58544dULL, CND_MAGIC = 0x44454e574f444e43ULL; /* "MTXOWNED", "CNDOWNED" */
struct MsMtx { int32_t type; int32_t pad; uint64_t magic; HostMutex *host; uint8_t unused[48]; int32_t thread_id; int32_t count; };
struct MsCnd { uint64_t magic; HostCond *host; uint8_t unused[56]; };
static_assert(sizeof(MsMtx) == MTX_BYTES && offsetof(MsMtx, thread_id) == 72 && offsetof(MsMtx, count) == 76, "_Mtx_internal_imp_t");
static_assert(sizeof(MsCnd) == CND_BYTES, "_Cnd_internal_imp_t");
static inline int32_t load(const int32_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static inline void store(int32_t *p, int32_t v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }
static inline int32_t add(int32_t *p, int32_t v) { return __atomic_add_fetch(p, v, __ATOMIC_RELAXED); }

void mtx_init_in_situ(void *p, int type) {
    MsMtx *m = (MsMtx *)p; memset(m, 0, sizeof *m);
    m->type = type; m->magic = MTX_MAGIC; m->host = new HostMutex; m->thread_id = -1; m->count = 0;
}
void mtx_destroy_in_situ(void *p) {
    MsMtx *m = (MsMtx *)p;
    if (m->magic != MTX_MAGIC) return;
    delete m->host; m->host = nullptr; m->magic = 0;
}
bool mtx_is_owned(const void *p) { return p && ((const MsMtx *)p)->magic == MTX_MAGIC && ((const MsMtx *)p)->host; }
static int do_lock(MsMtx *m, const Timespec64 *target) {
    const int32_t cur = (int32_t)thread_id();
    if ((m->type & ~MTX_RECURSIVE) == MTX_PLAIN) {
        if (load(&m->thread_id) != cur) { m->host->m.lock(); store(&m->thread_id, cur); }
        add(&m->count, 1);
        return GS_SUCCESS;
    }
    bool got = false;
    if (!target) { if (load(&m->thread_id) != cur) m->host->m.lock(); got = true; }
    else if (target->tv_sec < 0 || (target->tv_sec == 0 && target->tv_nsec <= 0)) {
        got = load(&m->thread_id) == cur || m->host->m.try_lock();
    } else {
        for (;;) {
            if (load(&m->thread_id) == cur || m->host->m.try_lock()) { got = true; break; }
            if (!millis_until(target)) break;
            std::this_thread::yield();
        }
    }
    if (got) {
        if (1 < add(&m->count, 1)) { if (!(m->type & MTX_RECURSIVE)) { add(&m->count, -1); got = false; } }
        else store(&m->thread_id, cur);
    }
    if (got) return GS_SUCCESS;
    if (!target || (target->tv_sec == 0 && target->tv_nsec == 0)) return GS_BUSY;
    return GS_TIMEDOUT;
}
int mtx_lock(void *p) { return do_lock((MsMtx *)p, nullptr); }
int mtx_trylock(void *p) { Timespec64 zero{0, 0}; return do_lock((MsMtx *)p, &zero); }
int mtx_timedlock(void *p, const Timespec64 *t) { int r = do_lock((MsMtx *)p, t); return r == GS_BUSY ? GS_TIMEDOUT : r; }
int mtx_unlock(void *p) {
    MsMtx *m = (MsMtx *)p;
    if (add(&m->count, -1) == 0) { store(&m->thread_id, -1); m->host->m.unlock(); }
    return GS_SUCCESS;
}
int mtx_current_owns(const void *p) { const MsMtx *m = (const MsMtx *)p; return load(&m->thread_id) == (int32_t)thread_id() && load(&m->count) != 0; }
uint32_t mtx_release_all(void *p) {
    MsMtx *m = (MsMtx *)p;
    if (!mtx_is_owned(m) || load(&m->thread_id) != (int32_t)thread_id() || load(&m->count) <= 0) return 0;
    uint32_t n = (uint32_t)load(&m->count); store(&m->count, 0); store(&m->thread_id, -1); m->host->m.unlock();
    return n;
}

/* ---------------------------------------------------------------- condition variable: _Cnd_internal_imp_t */
void cnd_init_in_situ(void *p) { MsCnd *c = (MsCnd *)p; memset(c, 0, sizeof *c); c->magic = CND_MAGIC; c->host = new HostCond; }
void cnd_destroy_in_situ(void *p) { MsCnd *c = (MsCnd *)p; if (c->magic != CND_MAGIC) return; delete c->host; c->host = nullptr; c->magic = 0; }
bool cnd_is_owned(const void *p) { return p && ((const MsCnd *)p)->magic == CND_MAGIC && ((const MsCnd *)p)->host; }
static void clear_owner(MsMtx *m) { store(&m->thread_id, -1); add(&m->count, -1); }
static void reset_owner(MsMtx *m) { store(&m->thread_id, (int32_t)thread_id()); add(&m->count, 1); }
int cnd_wait(void *cp, void *mp) {
    MsCnd *c = (MsCnd *)cp; MsMtx *m = (MsMtx *)mp;
    clear_owner(m); c->host->waiters.fetch_add(1, std::memory_order_relaxed);
    { std::unique_lock<std::mutex> lock(m->host->m, std::adopt_lock); c->host->cv.wait(lock); lock.release(); }
    c->host->waiters.fetch_sub(1, std::memory_order_relaxed); reset_owner(m);
    return GS_SUCCESS;
}
static bool wait_ms(MsCnd *c, MsMtx *m, uint32_t ms) { /* true: woken, false: the time ran out */
    c->host->waiters.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock<std::mutex> lock(m->host->m, std::adopt_lock);
    const bool woken = c->host->cv.wait_for(lock, std::chrono::milliseconds(ms)) == std::cv_status::no_timeout;
    lock.release();
    c->host->waiters.fetch_sub(1, std::memory_order_relaxed);
    return woken;
}
int cnd_timedwait(void *cp, void *mp, const Timespec64 *target) {
    if (!target) return cnd_wait(cp, mp);
    MsCnd *c = (MsCnd *)cp; MsMtx *m = (MsMtx *)mp; int r = GS_SUCCESS;
    const uint32_t ms = millis_until(target);
    clear_owner(m);
    if (!wait_ms(c, m, ms) && millis_until(target) == 0) r = GS_TIMEDOUT;
    reset_owner(m);
    return r;
}
int cnd_wait_for(void *cp, void *mp, uint32_t ms) {
    MsCnd *c = (MsCnd *)cp; MsMtx *m = (MsMtx *)mp;
    clear_owner(m); const bool woken = wait_ms(c, m, ms); reset_owner(m);
    return woken ? GS_SUCCESS : GS_TIMEDOUT;
}
int cnd_signal(void *p) { ((MsCnd *)p)->host->cv.notify_one(); return GS_SUCCESS; }
int cnd_broadcast(void *p) { ((MsCnd *)p)->host->cv.notify_all(); return GS_SUCCESS; }

/* ---------------------------------------------------------------- kernel events */
/* Each waiting call registers itself on the events it waits for; SetEvent / CloseHandle wake only those callers (one
   shared condition variable woke every waiting thread of the process on every SetEvent: on the Odin 3 that was the
   largest share of the game thread's time, futex wake-ups). Everything stays under events_lock, as before. */
struct EventWaiter { std::condition_variable cv; };
struct Event { bool used = false, manual = false, signaled = false; std::vector<EventWaiter *> waiters; };
static std::mutex events_lock;
static std::vector<Event> events;
static void wake_waiters(Event *e) { for (EventWaiter *w : e->waiters) w->cv.notify_one(); }
static const uint64_t EVENT_BASE = 0x3e000000u;     /* handle = base + 4 * index: a 32-bit value like the kernel's */
static Event *event_of(uint64_t h) { /* events_lock held */
    if (h < EVENT_BASE || (h - EVENT_BASE) & 3) return nullptr;
    const uint64_t i = (h - EVENT_BASE) >> 2;
    return i < events.size() && events[i].used ? &events[i] : nullptr;
}
uint64_t event_create(bool manual, bool initial) {
    std::lock_guard<std::mutex> l(events_lock);
    size_t i = 0; while (i < events.size() && events[i].used) ++i;
    if (i == events.size()) events.emplace_back();
    events[i] = Event{true, manual, initial, {}};
    return EVENT_BASE + 4 * (uint64_t)i;
}
bool is_event(uint64_t h) { std::lock_guard<std::mutex> l(events_lock); return event_of(h) != nullptr; }
bool event_set(uint64_t h) {
    std::lock_guard<std::mutex> l(events_lock);
    Event *e = event_of(h); if (!e) return false;
    e->signaled = true; wake_waiters(e); return true;
}
bool event_reset(uint64_t h) { std::lock_guard<std::mutex> l(events_lock); Event *e = event_of(h); if (!e) return false; e->signaled = false; return true; }
uint32_t wait_many(uint32_t count, const uint64_t *handles, bool all, uint32_t ms) {
    if (!handles || !count || count > 64) return GS_WAIT_FAILED;
    std::unique_lock<std::mutex> l(events_lock);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms == GS_INFINITE ? 0 : ms);
    for (;;) {
        Event *e[64]; bool all_set = true; int first = -1;
        for (uint32_t i = 0; i < count; ++i) {
            e[i] = event_of(handles[i]);
            if (!e[i]) return GS_WAIT_FAILED;
            if (e[i]->signaled) { if (first < 0) first = (int)i; } else all_set = false;
        }
        if (all ? all_set : first >= 0) {
            if (all) { for (uint32_t i = 0; i < count; ++i) if (!e[i]->manual) e[i]->signaled = false; return GS_WAIT_OBJECT_0; }
            if (!e[first]->manual) e[first]->signaled = false;
            return GS_WAIT_OBJECT_0 + (uint32_t)first;
        }
        if (ms == 0) return GS_WAIT_TIMEOUT;
        /* registered on each event for this one wait; the event vector may move while waiting (event_create), so the
           registration is removed through the handles again */
        EventWaiter self;
        for (uint32_t i = 0; i < count; ++i) e[i]->waiters.push_back(&self);
        bool timed_out = false;
        if (ms == GS_INFINITE) self.cv.wait(l);
        else timed_out = self.cv.wait_until(l, deadline) == std::cv_status::timeout;
        for (uint32_t i = 0; i < count; ++i) if (Event *x = event_of(handles[i])) {
            auto &v = x->waiters; for (size_t k = 0; k < v.size(); ++k) if (v[k] == &self) { v[k] = v.back(); v.pop_back(); break; } }
        if (timed_out) {
            /* one last look under the lock before reporting the timeout */
            bool any = false, every = true;
            for (uint32_t i = 0; i < count; ++i) { Event *x = event_of(handles[i]); if (!x) return GS_WAIT_FAILED; if (x->signaled) any = true; else every = false; }
            if (!(all ? every : any)) return GS_WAIT_TIMEOUT;
        }
    }
}
uint32_t wait_one(uint64_t h, uint32_t ms) { return wait_many(1, &h, false, ms); }
bool handle_close(uint64_t h) {
    std::lock_guard<std::mutex> l(events_lock);
    Event *e = event_of(h); if (!e) return false;
    e->used = false; wake_waiters(e); e->waiters.clear(); return true;
}

size_t events_snapshot(EventInfo *out, size_t capacity) {
    std::lock_guard<std::mutex> l(events_lock);
    size_t n = 0;
    for (size_t i = 0; i < events.size(); ++i) if (events[i].used) {
        if (n < capacity) out[n] = EventInfo{EVENT_BASE + 4 * (uint64_t)i, events[i].manual, events[i].signaled, (uint32_t)events[i].waiters.size()};
        ++n;
    }
    return n;
}
int32_t mtx_owner(const void *p) { const MsMtx *m = (const MsMtx *)p; return mtx_is_owned(p) ? load(&m->thread_id) : -1; }
int32_t mtx_count(const void *p) { const MsMtx *m = (const MsMtx *)p; return mtx_is_owned(p) ? load(&m->count) : 0; }
uint32_t cnd_waiters(const void *p) { const MsCnd *c = (const MsCnd *)p; return cnd_is_owned(p) ? c->host->waiters.load(std::memory_order_relaxed) : 0; }
}
