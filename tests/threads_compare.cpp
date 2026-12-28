/* The game's threads, locks, events and shared memory (src/guest/boot): the C++ version and the Rust one get the same random
   calls and must give the same answers and leave the same memory. Then each Rust piece under several threads at once. */
#define gsync c_gsync
#include "executor/guest_sync.h"
#undef gsync
#undef FGO_GUEST_SYNC_H
#include "executor/guest_sync.h"
#include "atomic_memory.h"
#include "thread_primitives.h"
#include "worker_host.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#define ALSO_C(f) extern "C" decltype(f) c_##f;
ALSO_C(fgo_boot_memory_load) ALSO_C(fgo_boot_memory_store) ALSO_C(fgo_boot_memory_exchange) ALSO_C(fgo_boot_memory_compare_exchange) ALSO_C(fgo_boot_memory_fetch_add)
ALSO_C(fgo_boot_memory_fetch_logic) ALSO_C(fgo_boot_memory_read_bytes) ALSO_C(fgo_boot_memory_write_bytes) ALSO_C(fgo_boot_memory_compare_exchange128) ALSO_C(fgo_boot_memory_unsupported128_count)
ALSO_C(fgo_boot_thread_primitives_select_owned) ALSO_C(fgo_boot_thread_primitives_owned_provider) ALSO_C(fgo_boot_thread_primitives_create) ALSO_C(fgo_boot_thread_primitives_destroy)
ALSO_C(fgo_boot_thread_primitives_release_current_locks) ALSO_C(fgo_boot_thread_primitives_prepare_stop) ALSO_C(fgo_boot_thread_primitives_snapshot) ALSO_C(fgo_boot_thread_primitives_owns)
ALSO_C(fgo_boot_cnd_init) ALSO_C(fgo_boot_cnd_destroy) ALSO_C(fgo_boot_mtx_init) ALSO_C(fgo_boot_mtx_destroy) ALSO_C(fgo_boot_mtx_lock) ALSO_C(fgo_boot_mtx_trylock) ALSO_C(fgo_boot_mtx_unlock)
ALSO_C(fgo_boot_mtx_current_owns) ALSO_C(fgo_boot_cnd_wait) ALSO_C(fgo_boot_cnd_wait_for) ALSO_C(fgo_boot_cnd_signal) ALSO_C(fgo_boot_cnd_broadcast)
ALSO_C(fgo_boot_worker_host_create) ALSO_C(fgo_boot_worker_create) ALSO_C(fgo_boot_worker_wait_ready) ALSO_C(fgo_boot_worker_start) ALSO_C(fgo_boot_worker_request_stop) ALSO_C(fgo_boot_worker_host_request_stop)
ALSO_C(fgo_boot_worker_stop_requested) ALSO_C(fgo_boot_worker_snapshot_read) ALSO_C(fgo_boot_worker_host_snapshot) ALSO_C(fgo_boot_worker_set_ideal_processor) ALSO_C(fgo_boot_worker_set_priority)
ALSO_C(fgo_boot_worker_join) ALSO_C(fgo_boot_worker_host_join_all) ALSO_C(fgo_boot_worker_host_destroy)

static const char *part = "start"; static int step;
#define SAME(x) do { if (!(x)) { std::fprintf(stderr, "C++ and Rust differ, line %d (%s, step %d): %s\n", __LINE__, part, step, #x); std::exit(1); } } while (0)
static uint64_t seed = 0x2545f4914f6cdd1dull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)((seed >> 20) % n); }
static uint64_t wide() { return (uint64_t)rnd(~0u) << 32 | rnd(~0u); }

/* ---- shared memory */
static void memory() {
    part = "memory"; alignas(64) uint8_t a[160], b[160]; unsigned long good = 0, bad = 0, swapped = 0, by[9] = {};
    for (int i = 0; i < 160; ++i) a[i] = b[i] = (uint8_t)rnd(256);
    for (step = 0; step < 400000; ++step) {
        const uint32_t at = 8 + rnd(120), what = rnd(9); uint32_t width = rnd(40) ? 1u << rnd(4) : rnd(2) ? 16 : rnd(20); if (what >= 7) width = rnd(40) ? rnd(17) : 17 + rnd(3);
        const uint64_t v = wide(), w = wide(); const int none = !rnd(150), inside = !rnd(60), end = !rnd(400);
        uint64_t x = 5, y = 5; uint32_t m = 6, n = 6; const uint32_t where = 8 * rnd(18);
        void *p = none ? nullptr : end ? (void *)(~(uintptr_t)0 - rnd(3)) : a + at, *q = none ? nullptr : end ? p : b + at;
        if (end && what != 1) continue; /* only refused, never read; the sizes below 4 are not all refused */
        if (end && width < 4) continue;
        uint64_t *ox = inside ? (uint64_t *)(a + where) : &x, *oy = inside ? (uint64_t *)(b + where) : &y; fgo_status i, j;
        switch (what) {
        case 0: i = c_fgo_boot_memory_load(p, width, ox); j = fgo_boot_memory_load(q, width, oy); break;
        case 1: i = c_fgo_boot_memory_store(p, width, v); j = fgo_boot_memory_store(q, width, v); break;
        case 2: i = c_fgo_boot_memory_exchange(p, width, v, ox); j = fgo_boot_memory_exchange(q, width, v, oy); break;
        case 3: case 4: { uint64_t now = 0; std::memcpy(&now, a + at, 8); if (rnd(3)) now = v; /* the rest of `expected` does not count */ else if (width < 8 && rnd(2)) now ^= 1ull << 63;
            i = c_fgo_boot_memory_compare_exchange(p, width, now, w, ox, &m); j = fgo_boot_memory_compare_exchange(q, width, now, w, oy, &n); swapped += !i && m; break; }
        case 5: i = c_fgo_boot_memory_fetch_add(p, width, v, ox); j = fgo_boot_memory_fetch_add(q, width, v, oy); break;
        case 6: { const uint32_t op = rnd(30) ? 1 + rnd(3) : rnd(6); i = c_fgo_boot_memory_fetch_logic(p, width, op, v, ox); j = fgo_boot_memory_fetch_logic(q, width, op, v, oy); break; }
        case 7: { uint8_t s[24], t[24]; std::memset(s, 7, 24); std::memset(t, 7, 24); i = c_fgo_boot_memory_read_bytes(p, inside ? (void *)ox : s, width); j = fgo_boot_memory_read_bytes(q, inside ? (void *)oy : t, width); SAME(!std::memcmp(s, t, 24)); break; }
        default: { uint8_t s[24]; for (auto &c : s) c = (uint8_t)rnd(256); i = c_fgo_boot_memory_write_bytes(p, inside ? (void *)ox : s, width); j = fgo_boot_memory_write_bytes(q, inside ? (void *)oy : s, width); break; }
        }
        SAME(i == j && x == y && m == n); SAME(!std::memcmp(a, b, sizeof a)); ++(i ? bad : good); by[what] += !i;
    }
    uint32_t e = 0; SAME(c_fgo_boot_memory_compare_exchange128(a, nullptr, nullptr, nullptr, &e) == fgo_boot_memory_compare_exchange128(b, nullptr, nullptr, nullptr, &e));
    SAME(c_fgo_boot_memory_unsupported128_count() == fgo_boot_memory_unsupported128_count() && fgo_boot_memory_unsupported128_count() > 1000);
    std::printf("  memory: %lu operations, %lu refused, %lu swaps\n", good, bad, swapped); SAME(good > 300000 && bad > 5000 && swapped > 10000); for (auto n : by) SAME(n > 20000);
    /* both and the C++ compiler's own atomics on the same bytes, some of them across two cache lines */
    alignas(64) static uint8_t cells[192]; std::memset(cells, 0, sizeof cells); std::vector<std::thread> threads; static const uint32_t places[] = {0, 13, 61, 124};
    for (int t = 0; t < 6; ++t) threads.emplace_back([t] { for (int i = 0; i < 60000; ++i) { uint8_t *p = cells + places[i & 3]; uint64_t o; uint32_t done = 0;
        if (t < 2) fgo_boot_memory_fetch_add(p, 8, 1, &o); else if (t < 4) { fgo_boot_memory_load(p, 8, &o); while (fgo_boot_memory_compare_exchange(p, 8, o, o + 1, &o, &done), !done) {} } else c_fgo_boot_memory_fetch_add(p, 8, 1, &o); } });
    for (auto &t : threads) t.join(); for (auto at : places) { uint64_t v; std::memcpy(&v, cells + at, 8); SAME(v == 90000); }
    std::memset(cells, 0, sizeof cells); threads.clear();
    for (int t = 0; t < 8; ++t) threads.emplace_back([t] { uint64_t o; for (int i = 0; i < 20001; ++i) fgo_boot_memory_fetch_logic(cells + 62, 4, 3, 1ull << (4 * t), &o); });
    for (auto &t : threads) t.join(); uint32_t v; std::memcpy(&v, cells + 62, 4); SAME(v == 0x11111111);
}

/* ---- locks and conditions in the game's memory */
struct Both { alignas(16) uint8_t c[80], r[80]; };
static void state(const Both &m, size_t size) { /* all but the pointer to the host's own object */
    const size_t host = size == 80 ? 16 : 8; SAME(!std::memcmp(m.c, m.r, host)); SAME(!std::memcmp(m.c + host + 8, m.r + host + 8, size - host - 8));
}
static void locks() {
    part = "locks"; static Both m[8], v[4]; int count[8] = {}, kind[8]; static const int kinds[] = {1, 2, 4, 6, 0x101, 0x102, 0x104, 0x106}; unsigned long by[16] = {}, results[5] = {};
    for (int i = 0; i < 8; ++i) { std::memset(&m[i], 0xa5, sizeof m[i]); kind[i] = kinds[i]; SAME(!gsync::mtx_is_owned(m[i].r) && gsync::mtx_owner(m[i].r) == -1 && !gsync::mtx_count(m[i].r)); c_gsync::mtx_init_in_situ(m[i].c, kind[i]); gsync::mtx_init_in_situ(m[i].r, kind[i]); }
    for (auto &c : v) { std::memset(&c, 0xa5, sizeof c); SAME(!gsync::cnd_is_owned(c.r) && !gsync::cnd_waiters(c.r)); c_gsync::cnd_init_in_situ(c.c); gsync::cnd_init_in_situ(c.r); }
    SAME(!gsync::mtx_is_owned(nullptr) && !gsync::cnd_is_owned(nullptr) && c_gsync::thread_id() == gsync::thread_id());
    for (step = 0; step < 60000; ++step) {
        const uint32_t i = rnd(8), k = rnd(4), what = rnd(16); auto &M = m[i]; auto &V = v[k]; int a = 0, b = 0;
        auto target = [&](auto *t, bool past) { using T = std::remove_pointer_t<decltype(t)>; if (past) *t = T{(int64_t[]){0, -1, 0, 1000}[step & 3], (int32_t[]){0, 5, -3, 7}[step & 3]}; };
        switch (what) {
        case 0: case 1: a = c_gsync::mtx_lock(M.c); b = gsync::mtx_lock(M.r); if (!a) ++count[i]; break;
        case 2: a = c_gsync::mtx_trylock(M.c); b = gsync::mtx_trylock(M.r); if (!a) ++count[i]; break;
        case 3: { c_gsync::Timespec64 s; gsync::Timespec64 t; c_gsync::xtime_now(&s); gsync::xtime_now(&t); s.tv_sec += 2; t.tv_sec += 2; const bool past = rnd(2); target(&s, past); target(&t, past);
            const bool none = !rnd(9); a = c_gsync::mtx_timedlock(M.c, none ? nullptr : &s); b = gsync::mtx_timedlock(M.r, none ? nullptr : &t); if (!a) ++count[i]; break; }
        case 4: case 5: case 6: if (!count[i]) continue; a = c_gsync::mtx_unlock(M.c); b = gsync::mtx_unlock(M.r); --count[i]; break;
        case 7: a = c_gsync::mtx_current_owns(M.c); b = gsync::mtx_current_owns(M.r); SAME(b == (count[i] > 0)); break;
        case 8: a = (int)c_gsync::mtx_release_all(M.c); b = (int)gsync::mtx_release_all(M.r); SAME(b == count[i]); count[i] = 0; break;
        case 9: a = c_gsync::mtx_owner(M.c) + c_gsync::mtx_count(M.c); b = gsync::mtx_owner(M.r) + gsync::mtx_count(M.r); break;
        case 10: if (!count[i] || rnd(4)) continue; { const uint32_t ms = rnd(2); a = c_gsync::cnd_wait_for(V.c, M.c, ms); b = gsync::cnd_wait_for(V.r, M.r, ms); break; }
        case 11: { if (!count[i]) continue; c_gsync::Timespec64 s; gsync::Timespec64 t; target(&s, true); target(&t, true); a = c_gsync::cnd_timedwait(V.c, M.c, &s); b = gsync::cnd_timedwait(V.r, M.r, &t); break; }
        case 12: a = c_gsync::cnd_signal(V.c); b = gsync::cnd_signal(V.r); break;
        case 13: a = c_gsync::cnd_broadcast(V.c); b = gsync::cnd_broadcast(V.r); break;
        case 14: if (rnd(4) || !count[i] || (kind[i] & ~0x100) == 1) continue; /* a plain one would wait */ std::thread([&] { a = c_gsync::mtx_trylock(M.c); b = gsync::mtx_trylock(M.r); }).join(); SAME(b == 3); break;
        default: if (rnd(20)) continue; if (count[i]) { c_gsync::mtx_release_all(M.c); gsync::mtx_release_all(M.r); count[i] = 0; } c_gsync::mtx_destroy_in_situ(M.c); gsync::mtx_destroy_in_situ(M.r); state(M, 80); SAME(!gsync::mtx_is_owned(M.r) && !gsync::mtx_release_all(M.r));
            c_gsync::mtx_destroy_in_situ(M.c); gsync::mtx_destroy_in_situ(M.r); c_gsync::mtx_init_in_situ(M.c, kind[i]); gsync::mtx_init_in_situ(M.r, kind[i]); break;
        }
        if (a != b) std::fprintf(stderr, "operation %u on kind %x: C++ %d, Rust %d\n", what, kind[i], a, b);
        SAME(a == b); state(M, 80); state(V, 72); ++by[what]; if (a >= 0 && a < 5) ++results[a];
    }
    std::printf("  locks: %lu well, %lu out of time, %lu busy\n", results[0], results[2], results[3]); for (auto n : by) SAME(n > 20); SAME(results[2] > 1000 && results[3] > 1000);
    for (int i = 0; i < 8; ++i) { c_gsync::mtx_release_all(m[i].c); gsync::mtx_release_all(m[i].r); c_gsync::mtx_destroy_in_situ(m[i].c); gsync::mtx_destroy_in_situ(m[i].r); }
    for (auto &c : v) { c_gsync::cnd_destroy_in_situ(c.c); gsync::cnd_destroy_in_situ(c.r); state(c, 72); }
    const int64_t before = c_gsync::xtime_get_ticks(), now = gsync::xtime_get_ticks(), after = c_gsync::xtime_get_ticks(); SAME(before <= now && now <= after);
    gsync::Timespec64 t; gsync::xtime_now(&t); t.tv_nsec += 20000000; if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; ++t.tv_sec; } gsync::thrd_sleep(&t); gsync::Timespec64 u; gsync::xtime_now(&u); SAME(u.tv_sec > t.tv_sec || (u.tv_sec == t.tv_sec && u.tv_nsec >= t.tv_nsec));
    gsync::thrd_sleep(&t);
    /* a queue between six threads, with every way to lock and to wait */
    alignas(16) static uint8_t lock[80], filled[72], room[72]; gsync::mtx_init_in_situ(lock, 0x106); gsync::cnd_init_in_situ(filled); gsync::cnd_init_in_situ(room); static uint64_t sum; static int queue[5], used, left; sum = 0; used = 0; left = 60000;
    std::vector<std::thread> threads;
    for (int k = 0; k < 6; ++k) threads.emplace_back([k] { for (int i = 1; i <= 20000; ++i) {
        gsync::Timespec64 later; gsync::xtime_now(&later); later.tv_sec += 60; if (i % 3 == 0) { if (gsync::mtx_timedlock(lock, &later)) std::exit(5); } else if (i % 3 == 1) { while (gsync::mtx_trylock(lock)) std::this_thread::yield(); } else gsync::mtx_lock(lock);
        gsync::mtx_lock(lock); gsync::mtx_unlock(lock); if (gsync::mtx_count(lock) != 1 || !gsync::mtx_current_owns(lock)) std::exit(6); void *mine = k < 3 ? room : filled;
        while (k < 3 ? used == 5 : !used) { if (i & 1) gsync::cnd_wait(mine, lock); else if (i & 2) gsync::cnd_wait_for(mine, lock, 500); else gsync::cnd_timedwait(mine, lock, &later); }
        if (k < 3) queue[used++] = i; else { sum += (uint64_t)queue[--used]; --left; }
        if (i & 4) gsync::cnd_broadcast(k < 3 ? filled : room); else gsync::cnd_signal(k < 3 ? filled : room); gsync::mtx_unlock(lock); } });
    for (auto &t2 : threads) t2.join(); SAME(!left && !used && sum == 3ull * 20000 * 20001 / 2 && !gsync::cnd_waiters(filled) && gsync::mtx_owner(lock) == -1);
}

/* ---- events: both begin with none, so the numbers are the same too */
static void events() {
    part = "events"; std::vector<uint64_t> all; unsigned long by[8] = {}, ended = 0, late = 0, failed = 0;
    for (step = 0; step < 60000; ++step) {
        const uint32_t what = rnd(12); auto any = [&]() -> uint64_t { return all.empty() || !rnd(60) ? (uint64_t[]){0, 0x3e000001, 0x3e00f000, 5, ~0ull}[rnd(5)] : all[rnd((uint32_t)all.size())]; }; const uint64_t h = any();
        switch (what) {
        case 0: if (all.size() < 70 && !rnd(3)) { const bool m = rnd(2), s = rnd(2); const uint64_t a = c_gsync::event_create(m, s), b = gsync::event_create(m, s); SAME(a == b); all.push_back(a); ++by[0]; } break;
        case 1: if (rnd(4)) break; { const bool a = c_gsync::handle_close(h), b = gsync::handle_close(h); SAME(a == b); for (size_t i = 0; i < all.size(); ++i) if (all[i] == h) { all[i] = all.back(); all.pop_back(); break; } ++by[1]; break; }
        case 2: case 3: case 4: SAME(c_gsync::event_set(h) == gsync::event_set(h)); ++by[2]; break;
        case 5: SAME(c_gsync::event_reset(h) == gsync::event_reset(h)); ++by[3]; break;
        case 6: SAME(c_gsync::is_event(h) == gsync::is_event(h)); ++by[4]; break;
        case 7: { const uint32_t ms = rnd(60) ? 0 : 1, a = c_gsync::wait_one(h, ms), b = gsync::wait_one(h, ms); SAME(a == b); ++by[5]; break; }
        case 8: { c_gsync::EventInfo s[80]; gsync::EventInfo t[80]; const size_t n = rnd(80), a = c_gsync::events_snapshot(s, n), b = gsync::events_snapshot(t, n); SAME(a == b && a == all.size());
            for (size_t i = 0; i < a && i < n; ++i) SAME(s[i].handle == t[i].handle && s[i].manual == t[i].manual && s[i].signaled == t[i].signaled && !s[i].waiters && !t[i].waiters); ++by[6]; break; }
        default: { uint64_t list[66]; const uint32_t n = rnd(30) ? 1 + rnd(5) : rnd(67); for (uint32_t i = 0; i < n; ++i) list[i] = rnd(9) || !i ? any() : list[rnd(i)]; const bool every = rnd(2), none = !rnd(99); const uint32_t ms = rnd(60) ? 0 : 1;
            const uint32_t a = c_gsync::wait_many(n, none ? nullptr : list, every, ms), b = gsync::wait_many(n, none ? nullptr : list, every, ms); SAME(a == b); ++(a == 258 ? late : a == ~0u ? failed : ended); ++by[7]; break; }
        }
    }
    std::printf("  events: %lu waits ended, %lu out of time, %lu failed\n", ended, late, failed); SAME(ended > 3000 && late > 3000 && failed > 500); for (auto n : by) SAME(n > 500);
    for (auto h : all) gsync::handle_close(h);
}

/* ---- the list of the locks that the game asks for */
static void lists(bool owned) {
    part = owned ? "list, ours" : "list, the system's"; c_fgo_boot_thread_primitives_select_owned(owned); fgo_boot_thread_primitives_select_owned(owned); SAME(!c_fgo_boot_thread_primitives_owned_provider() == !fgo_boot_thread_primitives_owned_provider());
    fgo_boot_thread_primitives *c = nullptr, *r = nullptr; SAME(!c_fgo_boot_thread_primitives_create(&c) && !fgo_boot_thread_primitives_create(&r)); unsigned long good = 0, bad = 0, by[14] = {}, full = 0, woken = 0;
    struct Object { void *c, *r; bool mutex; }; std::vector<Object> all; static int nothing;
    for (step = 0; step < 60000; ++step) {
        const uint32_t what = rnd(17); const bool few = step / 6000 % 2; int32_t x = 77, y = 77; fgo_status a = 0, b = 0; const Object junk = {&nothing, &nothing, false}, empty = {nullptr, nullptr, false};
        auto pick = [&](int want) { if (!rnd(80)) return rnd(2) ? junk : empty; for (int i = 0; i < 40 && !all.empty(); ++i) { const Object o = all[all.size() - 1 - rnd((uint32_t)std::min<size_t>(all.size(), 6))]; if (o.mutex == (want == 2) || !rnd(200)) return o; } return junk; };
        const Object m = pick(2), v = pick(1); int32_t *const px = rnd(300) ? &x : nullptr, *const py = px ? &y : nullptr; int did = -1;
        switch (what) {
        case 0: case 1: case 2: if (few && rnd(9)) continue; { const bool mutex = what; Object o = rnd(30) || all.empty() ? empty : all[rnd((uint32_t)all.size())]; if (!rnd(9)) o = junk; const Object was = o; const int32_t kind = rnd(20) ? (1 << rnd(3)) | (rnd(2) << 8) : (int32_t)rnd(0x300);
            if (mutex) { a = c_fgo_boot_mtx_init(c, kind, &o.c, px); b = fgo_boot_mtx_init(r, kind, &o.r, py); } else { a = c_fgo_boot_cnd_init(c, &o.c, px); b = fgo_boot_cnd_init(r, &o.r, py); }
            SAME((o.c == was.c) == (o.r == was.r) && !o.c == !o.r); if (!a) { o.mutex = mutex; all.push_back(o); } full += a == 2 && x == 1; did = 0; break; }
        case 3: if (!few && rnd(3)) continue; { const Object o = all.empty() ? junk : all[rnd((uint32_t)all.size())]; const bool wrong = !rnd(9); if (o.mutex != wrong) { a = c_fgo_boot_mtx_destroy(c, o.c); b = fgo_boot_mtx_destroy(r, o.r); } else { a = c_fgo_boot_cnd_destroy(c, o.c); b = fgo_boot_cnd_destroy(r, o.r); }
            if (!a) for (size_t i = 0; i < all.size(); ++i) if (all[i].c == o.c) { all.erase(all.begin() + (long)i); break; } did = 1; break; }
        case 4: case 5: { int32_t mine = 0; SAME(c_fgo_boot_mtx_current_owns(c, m.c, &mine) == fgo_boot_mtx_current_owns(r, m.r, &x)); SAME(m.c == junk.c || !m.c || !m.mutex || mine == x); if (mine > 0 && rnd(4)) { x = 77; continue; } x = 77;
            a = c_fgo_boot_mtx_lock(c, m.c, px); b = fgo_boot_mtx_lock(r, m.r, py); did = 2; break; }
        case 6: a = c_fgo_boot_mtx_trylock(c, m.c, px); b = fgo_boot_mtx_trylock(r, m.r, py); did = 3; break;
        case 7: case 8: case 9: a = c_fgo_boot_mtx_unlock(c, m.c, px); b = fgo_boot_mtx_unlock(r, m.r, py); did = 4; break;
        case 10: a = c_fgo_boot_cnd_signal(c, v.c, px); b = fgo_boot_cnd_signal(r, v.r, py); did = 5; break;
        case 11: a = c_fgo_boot_cnd_broadcast(c, v.c, px); b = fgo_boot_cnd_broadcast(r, v.r, py); did = 6; break;
        case 12: { const uint32_t ms = rnd(50) ? 0 : rnd(3) ? 1 : 0x7fffffffu; a = c_fgo_boot_cnd_wait_for(c, v.c, m.c, ms, px); b = fgo_boot_cnd_wait_for(r, v.r, m.r, ms, py); if (ms == 0x7fffffffu) SAME(b == 1); did = 7;
            /* a wait on a condition may end although nobody woke it: the C++ library says so when the system's clock was a little early */
            if (!owned && ms != 0x7fffffffu && ((!a && !x && b == 3 && y == 2) || (a == 3 && x == 2 && !b && !y))) { ++woken; b = a; y = x; } break; }
        case 13: { const uint32_t k = rnd(5); const Object o = rnd(2) ? m : v; a = c_fgo_boot_thread_primitives_owns(c, o.c, k); b = fgo_boot_thread_primitives_owns(r, o.r, k); did = 8; break; }
        case 14: if (rnd(20)) continue; a = c_fgo_boot_thread_primitives_release_current_locks(c); b = fgo_boot_thread_primitives_release_current_locks(r); did = 9; break;
        case 15: if (rnd(20)) continue; a = c_fgo_boot_thread_primitives_prepare_stop(c); b = fgo_boot_thread_primitives_prepare_stop(r); did = 10; break;
        default: if (rnd(20)) continue; std::thread([&] { a = c_fgo_boot_mtx_unlock(c, m.c, px); b = fgo_boot_mtx_unlock(r, m.r, py); SAME(a == b); a = c_fgo_boot_mtx_trylock(c, m.c, px); b = fgo_boot_mtx_trylock(r, m.r, py); if (!a) { c_fgo_boot_thread_primitives_release_current_locks(c); fgo_boot_thread_primitives_release_current_locks(r); }
                SAME(fgo_boot_thread_primitives_destroy(r) == FGO_INVALID && fgo_boot_thread_primitives_prepare_stop(r) == FGO_INVALID); }).join(); did = 11; break;
        }
        if (a != b || x != y) std::fprintf(stderr, "operation %u: C++ %u/%d, Rust %u/%d\n", what, a, x, b, y); SAME(a == b && x == y); ++by[did]; ++(a ? bad : good);
        fgo_boot_thread_primitives_stats s{}, t{}; SAME(!c_fgo_boot_thread_primitives_snapshot(c, &s) && !fgo_boot_thread_primitives_snapshot(r, &t)); SAME(!std::memcmp(&s, &t, sizeof s));
        if (all.size() > 200 && !rnd(4000)) { SAME(c_fgo_boot_thread_primitives_destroy(c) == FGO_OK && fgo_boot_thread_primitives_destroy(r) == FGO_OK); all.clear(); SAME(!c_fgo_boot_thread_primitives_create(&c) && !fgo_boot_thread_primitives_create(&r)); }
    }
    std::printf("  %s: %lu well, %lu refused or failed, %lu with a full list\n", part, good, bad, full); SAME(good > 10000 && bad > 3000 && full > 20 && woken < 10); for (int i = 0; i < 12; ++i) SAME(by[i] > 100);
    int32_t x; SAME(fgo_boot_mtx_lock(nullptr, nullptr, &x) == FGO_INVALID && fgo_boot_cnd_destroy(nullptr, nullptr) == FGO_INVALID && fgo_boot_thread_primitives_snapshot(r, nullptr) == FGO_INVALID && fgo_boot_thread_primitives_destroy(nullptr) == FGO_INVALID && !fgo_boot_thread_primitives_owns(nullptr, &x, 1));
    SAME(c_fgo_boot_thread_primitives_destroy(c) == FGO_OK && fgo_boot_thread_primitives_destroy(r) == FGO_OK);
    /* one that waits holds everything until it is woken */
    SAME(!fgo_boot_thread_primitives_create(&r)); void *lock = nullptr, *cond = nullptr; SAME(!fgo_boot_mtx_init(r, 1, &lock, &x) && !fgo_boot_cnd_init(r, &cond, &x)); std::atomic<int> done{0}; static bool go; go = false;
    std::vector<std::thread> threads; for (int k = 0; k < 4; ++k) threads.emplace_back([&] { int32_t n; if (fgo_boot_mtx_lock(r, lock, &n)) std::exit(7); while (!go) if (fgo_boot_cnd_wait(r, cond, lock, &n)) std::exit(8); ++done; if (fgo_boot_mtx_unlock(r, lock, &n)) std::exit(9); });
    fgo_boot_thread_primitives_stats s{}; do { std::this_thread::sleep_for(std::chrono::milliseconds(1)); SAME(!fgo_boot_thread_primitives_snapshot(r, &s)); } while (s.waits < 4);
    SAME(s.operations_active == 8 && fgo_boot_thread_primitives_destroy(r) == FGO_UNAVAILABLE && fgo_boot_cnd_destroy(r, cond) == FGO_UNAVAILABLE && fgo_boot_mtx_destroy(r, lock) == FGO_UNAVAILABLE);
    SAME(!fgo_boot_mtx_lock(r, lock, &x)); go = true; SAME(!fgo_boot_thread_primitives_prepare_stop(r)); for (auto &t : threads) t.join(); SAME(done == 4 && !fgo_boot_thread_primitives_destroy(r));
}

/* ---- threads */
struct Life { std::mutex guard; int events[6] = {}; uint32_t entered = 0, bad = 0; int mode = 0, throw_at = 0; bool rust = false; std::atomic<bool> leave{false}; };
static void on_event(void *user, const fgo_boot_worker_event *e) {
    auto *l = (Life *)user; { std::lock_guard<std::mutex> g(l->guard); if (e->version != 1 || e->event < 1 || e->event > 5 || e->creator_rva != 0x123 || e->entry_rva != 0x456 || (e->event == 1 && (!e->host_thread_id || e->exit_code || e->entry_executed))) ++l->bad; ++l->events[e->event]; }
    if ((int)e->event == l->throw_at) throw std::runtime_error("observer");
}
static uint32_t on_entry(void *user, const fgo_boot_worker *w) {
    auto *l = (Life *)user; ++l->entered; while (l->mode && !l->leave && !(l->rust ? fgo_boot_worker_stop_requested(w) : c_fgo_boot_worker_stop_requested(w))) std::this_thread::yield();
    if (l->mode == 2) throw 5; return 1000 + (uint32_t)l->mode;
}
static void compare(int from, fgo_boot_worker_snapshot a, fgo_boot_worker_snapshot b) {
    SAME(!a.host_thread_id == !b.host_thread_id); a.host_thread_id = b.host_thread_id = 0;
#define FIELD(f) if (a.f != b.f) { std::fprintf(stderr, #f ": C++ %llu, Rust %llu, line %d\n", (unsigned long long)a.f, (unsigned long long)b.f, from); SAME(!#f); }
    FIELD(version) FIELD(host_ready) FIELD(start_released) FIELD(entry_executed) FIELD(finished) FIELD(joined) FIELD(stop_requested) FIELD(callback_exception) FIELD(exit_code) FIELD(join_pending) FIELD(worker_id) FIELD(guest_stack_bytes) FIELD(host_stack_reserve_bytes) FIELD(creator_rva) FIELD(entry_rva)
}
static void workers() {
    part = "threads"; unsigned long made = 0, refused = 0, threw = 0, late = 0, never = 0;
    for (int round = 0; round < 12; ++round) {
        fgo_boot_worker_host *c = nullptr, *r = nullptr; SAME(!c_fgo_boot_worker_host_create(&c) && !fgo_boot_worker_host_create(&r)); SAME(fgo_boot_worker_host_create(nullptr) == FGO_INVALID); std::vector<Life *> lives; std::vector<std::pair<fgo_boot_worker *, fgo_boot_worker *>> all;
        for (int i = 0; i < 40; ++i, ++step) {
            Life *x = new Life, *y = new Life; lives.push_back(x); lives.push_back(y); x->mode = y->mode = (int)rnd(3); x->throw_at = y->throw_at = rnd(4) ? 0 : 1 + (int)rnd(5); y->rust = true;
            fgo_boot_worker_desc d{}; d.version = rnd(40) ? 1 : 2; d.atomic_contract_ready = rnd(30) ? 1 : rnd(3); d.creator_rva = 0x123; d.entry_rva = 0x456; d.guest_stack_bytes = rnd(30) ? 1 << 20 : (uint64_t[]){0, 64ull << 20, (64ull << 20) + 1}[rnd(3)];
            d.host_stack_reserve_bytes = rnd(30) ? 1 << 20 : (uint64_t[]){1, 256ull << 20, (256ull << 20) + 1}[rnd(3)]; d.entry = rnd(40) ? on_entry : nullptr; d.observe = rnd(9) || x->throw_at ? on_event : nullptr; d.entry_user = d.observer_user = x; fgo_boot_worker_desc e = d; e.entry_user = e.observer_user = y;
            fgo_boot_worker *u = nullptr, *v = nullptr; const fgo_status a = c_fgo_boot_worker_create(c, &d, &u), b = fgo_boot_worker_create(r, &e, &v); if (a != b) std::fprintf(stderr, "create: %u %u\n", a, b); SAME(a == b && !u == !v); if (a) { ++refused; continue; } ++made; all.push_back({u, v});
            if (x->throw_at == 1) { /* whether `ready` is seen before or after the observer threw is a race */ c_fgo_boot_worker_wait_ready(c, u, 5000); fgo_boot_worker_wait_ready(r, v, 5000); fgo_boot_worker_snapshot s{}, t{}; do { std::this_thread::yield(); c_fgo_boot_worker_snapshot_read(c, u, &s); fgo_boot_worker_snapshot_read(r, v, &t); } while (!s.callback_exception || !t.callback_exception); }
            SAME(c_fgo_boot_worker_wait_ready(c, u, 60001) == fgo_boot_worker_wait_ready(r, v, 60001)); SAME(c_fgo_boot_worker_wait_ready(c, u, 5000) == fgo_boot_worker_wait_ready(r, v, 5000));
            const uint32_t plan = rnd(6); if (plan == 0) { SAME(c_fgo_boot_worker_request_stop(c, u) == fgo_boot_worker_request_stop(r, v)); ++never; }
            if (plan != 1) { const fgo_status began = fgo_boot_worker_start(r, v); SAME(c_fgo_boot_worker_start(c, u) == began); if (!began) { fgo_boot_worker_snapshot s{}, t{}; while (!s.entry_executed || !t.entry_executed) { std::this_thread::yield(); c_fgo_boot_worker_snapshot_read(c, u, &s); fgo_boot_worker_snapshot_read(r, v, &t); } } SAME(c_fgo_boot_worker_start(c, u) == fgo_boot_worker_start(r, v)); }
            fgo_boot_worker_snapshot s{}, t{}; const bool stays = x->mode && !x->throw_at && plan > 1;
            if (stays || plan == 1) { if (x->throw_at != 1) { SAME(c_fgo_boot_worker_join(c, u, 1, &s) == fgo_boot_worker_join(r, v, 1, &t)); if (stays) { while (!s.entry_executed || !t.entry_executed) { c_fgo_boot_worker_snapshot_read(c, u, &s); fgo_boot_worker_snapshot_read(r, v, &t); } } compare(__LINE__, s, t); SAME(!t.joined && !t.join_pending); ++late; }
                uint32_t p = 9, q = 9, f = 0, g = 0; int32_t m = 9, n = 9; const uint32_t cpu = rnd(3) ? rnd(2) : rnd(2) ? 64 : 1000; SAME(c_fgo_boot_worker_set_ideal_processor(c, u, cpu, &p, &f) == fgo_boot_worker_set_ideal_processor(r, v, cpu, &q, &g)); SAME((p == ~0u) == (q == ~0u) && (p != ~0u || f == g));
                const int32_t priority = rnd(9) ? (int32_t)rnd(3) - 2 : 77; SAME(c_fgo_boot_worker_set_priority(c, u, priority, &m, &f) == fgo_boot_worker_set_priority(r, v, priority, &n, &g)); SAME(m == n && (m || f == g)); }
            const bool leaves = rnd(3), over = plan > 1 && (leaves || !x->mode || x->throw_at == 2); if (leaves) x->leave = y->leave = true;
            if (over) { /* it ends by itself: before it is asked to, or who was first is a race */ SAME(c_fgo_boot_worker_join(c, u, 20000, &s) == fgo_boot_worker_join(r, v, 20000, &t)); compare(__LINE__, s, t); SAME(t.joined); }
            if (rnd(4)) { SAME(c_fgo_boot_worker_request_stop(c, u) == fgo_boot_worker_request_stop(r, v)); if (plan == 1 || plan == 0 || rnd(2)) { SAME(c_fgo_boot_worker_join(c, u, 20000, &s) == fgo_boot_worker_join(r, v, 20000, &t)); compare(__LINE__, s, t); SAME(t.joined); threw += t.callback_exception;
                    SAME(c_fgo_boot_worker_join(c, u, 0, &s) == fgo_boot_worker_join(r, v, 0, &t)); compare(__LINE__, s, t); uint32_t p, q, f, g; SAME(c_fgo_boot_worker_set_ideal_processor(c, u, 0, &p, &f) == fgo_boot_worker_set_ideal_processor(r, v, 0, &q, &g)); SAME(p == q && f == g); int32_t m, n; SAME(c_fgo_boot_worker_set_priority(c, u, 0, &m, &f) == fgo_boot_worker_set_priority(r, v, 0, &n, &g)); SAME(m == n && f == g); } }
        }
        fgo_boot_worker_snapshot s; SAME(fgo_boot_worker_join(r, (fgo_boot_worker *)&s, 1, &s) == FGO_INVALID && fgo_boot_worker_start(r, nullptr) == FGO_INVALID && fgo_boot_worker_snapshot_read(r, all[0].second, nullptr) == FGO_INVALID); std::thread([&] { SAME(fgo_boot_worker_host_destroy(r) == FGO_INVALID && fgo_boot_worker_host_join_all(r, 1) == FGO_INVALID); }).join();
        SAME(c_fgo_boot_worker_host_request_stop(c) == fgo_boot_worker_host_request_stop(r)); fgo_boot_worker_desc d{}; d.version = d.atomic_contract_ready = 1; d.guest_stack_bytes = d.host_stack_reserve_bytes = 1 << 20; d.entry = on_entry; fgo_boot_worker *none = nullptr; SAME(fgo_boot_worker_create(r, &d, &none) == FGO_UNAVAILABLE && !none);
        SAME(c_fgo_boot_worker_start(c, all[0].first) == fgo_boot_worker_start(r, all[0].second)); SAME(c_fgo_boot_worker_host_join_all(c, 30000) == fgo_boot_worker_host_join_all(r, 30000));
        fgo_boot_worker_host_stats p{}, q{}; SAME(!c_fgo_boot_worker_host_snapshot(c, &p) && !fgo_boot_worker_host_snapshot(r, &q) && !std::memcmp(&p, &q, sizeof p) && q.workers_joined == all.size() && !q.workers_retained);
        for (auto &w : all) { fgo_boot_worker_snapshot a, b; SAME(!c_fgo_boot_worker_snapshot_read(c, w.first, &a) && !fgo_boot_worker_snapshot_read(r, w.second, &b)); compare(__LINE__, a, b); }
        for (size_t i = 0; i < lives.size(); i += 2) { SAME(!std::memcmp(lives[i]->events, lives[i + 1]->events, sizeof lives[i]->events)); SAME(lives[i]->entered == lives[i + 1]->entered && !lives[i]->bad && !lives[i + 1]->bad); }
        SAME(c_fgo_boot_worker_host_destroy(c) == FGO_OK && fgo_boot_worker_host_destroy(r) == FGO_OK); for (auto *l : lives) delete l;
    }
    std::printf("  threads: %lu made, %lu refused, %lu threw, %lu joined too early, %lu stopped before they began\n", made, refused, threw, late, never); SAME(made > 300 && refused > 20 && threw > 40 && late > 80 && never > 20);
}
/* threads_compare [part]: all of them without one */
int main(int argc, char **argv) {
    const char *only = argc > 1 ? argv[1] : nullptr; int done = 0; const auto asked = [&](const char *name) { const bool yes = !only || !std::strcmp(only, name); done += yes; return yes; };
    if (asked("memory")) memory();
    if (asked("locks")) locks();
    if (asked("events")) events();
    if (asked("list")) lists(true);
#ifdef _WIN32
    if (asked("system-list")) lists(false);
#endif
    if (asked("workers")) workers();
    if (!done) { std::fputs("no such part\n", stderr); return 2; }
    std::puts("PASS: the game's threads, locks, events and shared memory: C++ and Rust agree"); return 0;
}
