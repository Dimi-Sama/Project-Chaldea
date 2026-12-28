/* The game's mutexes and conditions: guest_locks.inc against the Rust one (src/runtime-rs/src/guest/locks.rs). No game data.
 *
 * One thread does the same random things to objects of each version, which stand in our memory or come from the library, with
 * the system's library and with the owned one; another thread looks in from time to time. Every answer must be the same. What
 * the library itself does not allow (releasing what is not held, ending what is held) is left out. Then threads that wait for
 * each other must all arrive.
 *
 * locks_compare <first scenario> <how many> */
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#include "guest_locks.h"
#include "guest_sync.h"
enum { RAX = 0, RCX = 8, RDX = 0x10 };

/* ---- what the two versions need of the executor ---- */
struct GT { u64 cur_ret; };
struct fgo_whole_boot {
    struct GuestLocks { fgo_guest_locks *list = fgo_guest_locks_create(); ~GuestLocks() { fgo_guest_locks_destroy(list); } } locks;
    std::mutex in_situ_guard; std::vector<std::pair<void *, uint32_t>> in_situ; fgo_boot_thread_primitives *thread_primitives = nullptr; uint64_t deadline = UINT64_MAX;
};
static fgo_whole_boot *boots[2]; static thread_local fgo_whole_boot *portable_boot;
static bool owned_runtime, resume_waits = true; static bool owned_runtime_flag() { return owned_runtime; } static bool cnd_wait_resume() { return resume_waits; }
static std::atomic<bool> portable_stopping{false}, portable_in_situ_release_failed{false}; static std::atomic<u64> cnd_wait_slices_returned{0};
static uint64_t fgo_runtime_monotonic_ns_here() { return (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count(); }
#define fgo_runtime_monotonic_ns fgo_runtime_monotonic_ns_here
static thread_local jmp_buf leave; static thread_local char rejection[96];
[[noreturn]] static void portable_unavailable(GT *, cpu_t *) { longjmp(leave, 1); }
[[noreturn]] static void guest_abort(cpu_t *, const char *, unsigned long long) { longjmp(leave, 3); }
[[noreturn]] static void portable_in_situ_reject(GT *, cpu_t *, const char *operation, const char *reason, void *, size_t size, SIZE_T queried, const MEMORY_BASIC_INFORMATION &info, uint32_t type) {
    snprintf(rejection, sizeof rejection, "%s %s %zu %d %lx %u", operation, reason, size, queried != 0, info.Protect, type); longjmp(leave, 2);
}
typedef void (*adapter)(GT *, cpu_t *);
namespace old {
#include "guest_locks.inc"
}
namespace rust {
#include "guest_locks_rust.inc"
}
struct Api { const char *name; adapter call[2]; };
#define BOTH(f) {#f, {old::portable_##f, rust::portable_##f}}
static const Api CALLS[] = {BOTH(cnd_init), BOTH(cnd_destroy), BOTH(mtx_init), BOTH(mtx_destroy), BOTH(cnd_in_situ_init), BOTH(cnd_in_situ_destroy), BOTH(mtx_in_situ_init), BOTH(mtx_in_situ_destroy),
    BOTH(mtx_lock_now), BOTH(mtx_trylock), BOTH(mtx_unlock), BOTH(mtx_owns), BOTH(cnd_signal), BOTH(cnd_broadcast), BOTH(cnd_wait)};
enum { C_NEW, C_FREE, M_NEW, M_FREE, C_BEGIN, C_END, M_BEGIN, M_END, LOCK, TRY, UNLOCK, OWNS, SIGNAL, BROADCAST, WAIT, KINDS };

static uint64_t rng;
static uint64_t next() { uint64_t z = rng += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }

static const bool STEPS = getenv("FGO_STEPS");
struct Outcome { int left; u64 result; char rejection[96]; };
static Outcome call(int kind, int side, u64 rcx, u64 rdx) {
    static thread_local cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); cpu_t *volatile kept = cpu; GT thread = {5};
    if (STEPS) printf("%s version %d %llx %llx thread %lx\n", CALLS[kind].name, side, (unsigned long long)rcx, (unsigned long long)rdx, GetCurrentThreadId());
    { cpu_t *s = cpu; R64(RAX) = 0x5555555555555555ull; R64(RCX) = rcx; R64(RDX) = rdx; } portable_boot = boots[side]; rejection[0] = 0;
    Outcome o; memset(&o, 0, sizeof o); const int left = setjmp(leave); if (!left) CALLS[kind].call[side](&thread, kept);
    cpu_t *s = kept; o.left = left; o.result = R64(RAX); memcpy(o.rejection, rejection, sizeof rejection); return o;
}
static uint64_t outcomes[KINDS][4], others, differences;
static bool same(int kind, const Outcome &a, const Outcome &b, uint64_t seed) {
    ++outcomes[kind][a.left]; if (!memcmp(&a, &b, sizeof a)) return true;
    printf("FAIL %s, scenario %llu (%s): left %d %d, result %llx %llx, '%s' '%s'\n", CALLS[kind].name, (unsigned long long)seed, owned_runtime ? "owned" : "system", a.left, b.left, (unsigned long long)a.result, (unsigned long long)b.result, a.rejection, b.rejection);
    ++differences; return false;
}
/* An object of each version: in our memory, or from the library. */
struct Thing { u64 at[2]; bool mutex, dynamic, there; int type; unsigned depth; };
static u8 *pages[2]; /* written, only read, closed: one page of each */
static const unsigned PAGE = 4096;
static void boot() {
    fgo_boot_thread_primitives_select_owned(owned_runtime);
    for (auto &b : boots) { b = new fgo_whole_boot; if (fgo_boot_thread_primitives_create(&b->thread_primitives)) abort(); }
}
static void unboot() { for (auto &b : boots) { if (fgo_boot_thread_primitives_destroy(b->thread_primitives)) { puts("FAIL something is still held"); ++differences; } delete b; } }
static const int TYPES[] = {1, 2, 4, 6, 0x101, 0x102, 0x104};
static bool scenario(uint64_t seed) {
    rng = seed * 7919; owned_runtime = seed & 1; resume_waits = true; portable_stopping = false; boot(); std::vector<Thing> things;
    for (int side = 0; side < 2; ++side) memset(pages[side], 0, PAGE);
    for (int i = 0; i < 14; ++i) things.push_back({{(u64)pages[0] + 96 * i, (u64)pages[1] + 96 * i}, i < 9, false, false, 0, 0});
    bool fine = true; const auto run = [&](int kind, u64 a0, u64 a1, u64 rdx0, u64 rdx1) { const Outcome a = call(kind, 0, a0, rdx0), b = call(kind, 1, a1, rdx1); fine = same(kind, a, b, seed); return a; };
    for (int step = 0; step < 300 && fine; ++step) {
        Thing &t = things[below((unsigned)things.size())]; const u64 rdx = next() << 32 | (u32)TYPES[below(7)];
        if (chance(2)) { /* what is no object */
            static const unsigned ODD[] = {0, PAGE - 40, PAGE + 64, 2 * PAGE + 8}; const unsigned o = ODD[below(4)]; const u64 a = o ? (u64)pages[0] + o : 0, b = o ? (u64)pages[1] + o : 0;
            const int kind = below(KINDS); if (kind != C_NEW && kind != M_NEW) run(kind, a, b, kind == WAIT ? a : 1, kind == WAIT ? b : 1); continue; }
        if (chance(3) || things.size() < 20) { /* one from the library */
            u64 cell[2] = {1, 1}; const bool mutex = chance(65); const int type = chance(94) ? TYPES[below(7)] : 3 + 5 * below(3); const bool nowhere = chance(1);
            const Outcome o = run(mutex ? M_NEW : C_NEW, nowhere ? 0 : (u64)&cell[0], nowhere ? 0 : (u64)&cell[1], (u32)type, (u32)type);
            if (!!cell[0] != !!cell[1]) { puts("FAIL only one made an object"); ++differences; fine = false; }
            if (!o.left && !(u32)o.result && cell[0]) things.push_back({{cell[0], cell[1]}, mutex, true, true, type, 0}); continue; }
        if (!t.there && !t.dynamic) { /* mostly begun; or used before it is */
            const int kind = chance(75) ? (t.mutex ? M_BEGIN : C_BEGIN) : t.mutex ? LOCK + below(4) : SIGNAL + below(2);
            const Outcome o = run(chance(3) ? (t.mutex ? M_END : C_END) : kind, t.at[0], t.at[1], rdx, rdx); if (kind == (t.mutex ? M_BEGIN : C_BEGIN) && !o.left && o.result) { t.there = boots[0]->in_situ.size() && boots[0]->in_situ.back().first == (void *)t.at[0]; t.type = (int)(u32)rdx; t.depth = 0; }
            continue; }
        if (!t.there) continue;
        if (chance(3)) { run(t.mutex ? M_BEGIN : C_BEGIN, t.at[0], t.at[1], rdx, rdx); continue; } /* once more */
        if (chance(4) && (t.dynamic || !t.depth)) { const Outcome o = run(t.dynamic ? (t.mutex ? M_FREE : C_FREE) : t.mutex ? M_END : C_END, t.at[0], t.at[1], 0, 0); if (!o.left) t.there = false; continue; }
        if (!t.mutex) {
            if (chance(5)) { Thing &m = things[below((unsigned)things.size())]; if (m.mutex && m.there && (m.depth == 1 || m.dynamic || t.dynamic)) run(WAIT, t.at[0], t.at[1], m.at[0], m.at[1]); }
            else run(chance(3) ? (int)LOCK : (int)SIGNAL + (int)below(2), t.at[0], t.at[1], 0, 0);
            continue; }
        if (chance(3) && (!t.depth || t.dynamic || (t.type & 0xff) != 1)) { /* another thread; trying a plain mutex that is held waits, as the library's does */
            ++others; Outcome a[2], b[2], c[2]; memset(c, 0, sizeof c); std::thread([&] { for (int side = 0; side < 2; ++side) { a[side] = call(TRY, side, t.at[side], 0); b[side] = call(OWNS, side, t.at[side], 0); if (!a[side].left && !(u32)a[side].result) c[side] = call(UNLOCK, side, t.at[side], 0); } }).join();
            fine = same(TRY, a[0], a[1], seed) && same(OWNS, b[0], b[1], seed) && same(UNLOCK, c[0], c[1], seed); continue; }
        const int kind = chance(3) ? (int)SIGNAL : (int)LOCK + (int)below(4); if (kind == UNLOCK && !t.depth && !t.dynamic) continue;
        if (kind == LOCK && t.depth && !(t.type & 0x100) && t.type != 1 && !owned_runtime && t.dynamic) continue;
        const Outcome o = run(kind, t.at[0], t.at[1], 0, 0); if (!o.left && !(u32)o.result) { if (kind == LOCK || kind == TRY) ++t.depth; else if (kind == UNLOCK && t.depth) --t.depth; }
    }
    if (STEPS) puts("end");
    /* the end of a stopped run: what this thread holds in our memory is free again */
    for (int side = 0; side < 2; ++side) { portable_boot = boots[side]; portable_in_situ_release_failed = false; side ? rust::portable_release_in_situ_owned() : old::portable_release_in_situ_owned(); if (portable_in_situ_release_failed) { puts("FAIL not released"); fine = false; } }
    if (fine) std::thread([&] { for (auto &t : things) if (t.mutex && t.there && !t.dynamic) for (int side = 0; side < 2; ++side) { const Outcome o = call(TRY, side, t.at[side], 0); if (o.left || (u32)o.result) { printf("FAIL still held, version %d\n", side); fine = false; ++differences; } else call(UNLOCK, side, t.at[side], 0); } }).join();
    fgo_guest_lock_entry known[32]; const size_t count = fgo_guest_locks_snapshot(boots[1]->locks.list, known, 32); size_t alike = 0;
    for (auto &e : boots[0]->in_situ) for (size_t i = 0; i < count; ++i) alike += (u8 *)known[i].object - pages[1] == (u8 *)e.first - pages[0] && known[i].kind == e.second;
    if (fine && (count != boots[0]->in_situ.size() || alike != count)) { puts("FAIL other objects are known"); fine = false; }
    for (auto &b : boots) fgo_boot_thread_primitives_prepare_stop(b->thread_primitives);
    unboot(); if (!fine) ++differences; return fine;
}
/* Threads that hand a number to each other, and how a wait ends. */
static bool together(int side, bool owned, bool dynamic) {
    owned_runtime = owned; resume_waits = true; portable_stopping = false; boot(); memset(pages[side], 0, PAGE); u64 m = (u64)pages[side], c = m + 128;
    if (dynamic) { u64 cell = 0; call(M_NEW, side, (u64)&cell, 1); m = cell; cell = 0; call(C_NEW, side, (u64)&cell, 0); c = cell; } else { call(M_BEGIN, side, m, 1); call(C_BEGIN, side, c, 0); }
    if (STEPS) printf("together %d %d %d\n", side, owned, dynamic);
    const int THREADS = 4, TURNS = STEPS ? 20 : 3000; int turn = 0; std::atomic<int> bad{0}; std::vector<std::thread> all; const u64 slices = cnd_wait_slices_returned;
    for (int me = 0; me < THREADS; ++me) all.emplace_back([&, me] { for (int i = 0; i < TURNS; ++i) {
        bad += call(LOCK, side, m, 0).left; while (turn % THREADS != me) { const Outcome o = call(WAIT, side, c, m); if (o.left || (u32)o.result) { ++bad; break; } }
        ++turn; bad += call(BROADCAST, side, c, 0).left; bad += call(UNLOCK, side, m, 0).left; } });
    for (auto &t : all) t.join(); bool good = !bad && turn == THREADS * TURNS && cnd_wait_slices_returned - slices < 40;
    const auto now = [] { return std::chrono::steady_clock::now(); }; const auto since = [&](auto t) { return std::chrono::duration_cast<std::chrono::milliseconds>(now() - t).count(); };
    /* the time of one slice ends: it says so to nobody but the counter */
    call(LOCK, side, m, 0); auto t = now(); u64 before = cnd_wait_slices_returned; Outcome o = call(WAIT, side, c, m); auto ms = since(t);
    /* Windows' own library sometimes ends its wait a moment early and calls that woken: again then, a few times */
    for (int tries = 0; tries < 5 && !o.left && !(u32)o.result && ms >= 80 && ms <= 100 && cnd_wait_slices_returned == before; ++tries) { t = now(); o = call(WAIT, side, c, m); ms = since(t); }
    const bool slice = !o.left && !(u32)o.result && ms >= 80 && ms < 600 && cnd_wait_slices_returned == before + 1;
    /* without that, it goes on until the run's time ends, with the mutex held */
    resume_waits = false; portable_boot = boots[side]; boots[side]->deadline = fgo_runtime_monotonic_ns_here() + 250000000; t = now(); o = call(WAIT, side, c, m); ms = since(t); const bool goes_on = o.left == 3 && ms >= 240 && ms < 900 && (u32)call(OWNS, side, m, 0).result == 1; boots[side]->deadline = UINT64_MAX;
    portable_stopping = true; t = now(); const bool stops = call(WAIT, side, c, m).left == 3 && since(t) < 50; portable_stopping = false; resume_waits = true; call(UNLOCK, side, m, 0);
    /* the end wakes whoever waits in our memory */
    bool woken = true; if (!dynamic) for (int tries = 0; tries < 5; ++tries) { std::atomic<bool> in{false}; long long waited = 0; before = cnd_wait_slices_returned; std::thread w([&] { call(LOCK, side, m, 0); in = true; const auto from = now(); call(WAIT, side, c, m); waited = since(from); call(UNLOCK, side, m, 0); });
        while (!in) std::this_thread::yield(); call(LOCK, side, m, 0); call(UNLOCK, side, m, 0); portable_boot = boots[side]; side ? rust::portable_wake_in_situ(boots[1]) : old::portable_wake_in_situ(boots[0]); w.join(); woken = waited < 80 && cnd_wait_slices_returned == before; if (woken) break; }
    if (dynamic) { call(M_FREE, side, m, 0); call(C_FREE, side, c, 0); } unboot();
    if (!(good && slice && goes_on && stops && woken)) printf("FAIL together, version %d owned %d dynamic %d: arrived %d (turn %d, bad %d), slice %d, goes on %d, stops %d, woken %d\n", side, owned, dynamic, good, turn, bad.load(), slice, goes_on, stops, woken);
    return good && slice && goes_on && stops && woken;
}
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    setvbuf(stdout, nullptr, _IONBF, 0);
    const uint64_t first = strtoull(argv[1], nullptr, 10), count = strtoull(argv[2], nullptr, 10);
    for (auto &p : pages) { DWORD old; p = (u8 *)VirtualAlloc(nullptr, 3 * PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); if (!p) return 1; VirtualProtect(p + PAGE, PAGE, PAGE_READONLY, &old); VirtualProtect(p + 2 * PAGE, PAGE, PAGE_NOACCESS, &old); }
    for (int i = 0; i < 8; ++i) if (!together(i & 1, i & 2, i & 4)) ++differences;
    for (uint64_t seed = first; seed < first + count && differences < 4; ++seed) scenario(seed);
    bool enough = others > count;
    for (int k = 0; k < KINDS; ++k) { printf("%-20s served %7llu  unavailable %6llu  rejected %6llu\n", CALLS[k].name, (unsigned long long)outcomes[k][0], (unsigned long long)outcomes[k][1], (unsigned long long)outcomes[k][2]);
        enough &= outcomes[k][0] > count / 4 && outcomes[k][1] + outcomes[k][2] > count / 40; }
    printf("%llu differences\n", (unsigned long long)differences); if (!enough) puts("FAIL: a case is hardly tried");
    return differences || !enough;
}
