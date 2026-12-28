/* The game's threads and waits: guest_threads.inc against the Rust ones (src/runtime-rs/src/guest/threads.rs). No game data.
 *
 * The same calls are made on two sets of threads and events. A thread ends at once, or when its gate is opened, so that what a
 * wait finds never depends on the clock; how long a wait lasts is checked against what was asked. The answers, the errors, the
 * memory, what the diagnosis of a join sees and why a run ends must be the same.
 *
 * waits_compare <first scenario> <how many> */
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <chrono>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#include "../atomic_memory.h"
#include "guest_sync.h"
#include "guest_closing.h"
#include "guest_threads.h"
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
#undef M32
#undef M64
#define M32(a) (*(uint32_t *)(a))
#define M64(a) (*(u64 *)(a))

/* ---- what the two versions need of the executor ---- */
struct GT { u64 cur_ret; };
typedef void (*adapter)(GT *, cpu_t *);
struct PortableWorker { fgo_boot_worker *control = nullptr; u64 start = 0, arg = 0; std::atomic<bool> closed{false}; std::atomic<bool> gate{false}; };
struct Boot { fgo_boot_worker_host *workers = nullptr; uint64_t deadline = UINT64_MAX; std::vector<PortableWorker *> records; };
static Boot boots[2], *portable_boot; static int side; static bool owned_runtime, diagnosed;
static std::atomic<bool> portable_stopping{false}, portable_guest_executing{false}; static thread_local const fgo_boot_worker *portable_current_worker;
struct Stop { char symbol[96]; u64 ret; }; static Stop stop; static jmp_buf stop_place;
struct Outcome { uint32_t stopped, last_error; u64 rax, probes; char reason[200]; }; static Outcome *now;
extern "C" uint64_t fgo_runtime_monotonic_ns(void);
[[noreturn]] static void guest_abort(cpu_t *, const char *why, unsigned long long detail) { snprintf(now->reason, sizeof now->reason, "%s|%s|%llx|%llx", why, stop.symbol, (unsigned long long)stop.ret, detail); now->stopped = 1; longjmp(stop_place, 1); }
[[noreturn]] static void portable_worker_operation_unavailable(GT *, cpu_t *s, const char *name) { snprintf(stop.symbol, sizeof stop.symbol, "virtual %s", name); guest_abort(s, "virtual worker", 0); }
static uint32_t worker_main(void *user, const fgo_boot_worker *) { auto w = (PortableWorker *)user; while (w->start == 2 && !w->gate) std::this_thread::sleep_for(std::chrono::milliseconds(1)); return (uint32_t)w->arg * 3; }
static PortableWorker *portable_worker_create_guest(GT *, cpu_t *s, u64 entry, u64 arg, u64 reserve) {
    if (entry != 1 && entry != 2) guest_abort(s, "guest thread entry unavailable", entry); if (reserve != 67108864) guest_abort(s, "another stack", reserve);
    auto w = new PortableWorker; w->start = entry; w->arg = arg; portable_boot->records.push_back(w); fgo_boot_worker_desc d = {1, 1, 5, 6, 65536, 1 << 20, worker_main, w, nullptr, nullptr};
    if (fgo_boot_worker_create(portable_boot->workers, &d, &w->control) || fgo_boot_worker_wait_ready(portable_boot->workers, w->control, 5000) || fgo_boot_worker_start(portable_boot->workers, w->control)) abort(); return w;
}
static PortableWorker *portable_worker_find(u64 handle) { for (auto w : portable_boot->records) if ((u64)w->control == handle) return w; return nullptr; }
static bool closing_of_thread(GT *, u64 handle, fgo_closing_cue &cue) { cue.index = 7; return diagnosed && portable_worker_find(handle); }
static void closing_tell(const fgo_closing_cue &cue, uint32_t phase, int result, u64 handle) { now->probes = now->probes * 1000 + cue.index * 100 + phase * 10 + (unsigned)result + (portable_worker_find(handle) ? 1 : 0); }
static bool portable_file_token(u64 h) { return h >> 32 == 0x7e5a; } static bool portable_file_close(u64 h) { return h & 4; }
namespace old {
#include "guest_threads.inc"
}
namespace rust {
#include "guest_threads_rust.inc"
}
struct Api { const char *name; adapter call[2]; };
#define BOTH(f) {#f, {old::portable_##f, rust::portable_##f}}
static const Api CALLS[] = {BOTH(thrd_start), BOTH(beginthread), BOTH(thrd_join), BOTH(wait_single), BOTH(wait_single_ex), BOTH(wait_multiple), BOTH(thread_priority), BOTH(thread_ideal_processor), BOTH(close_handle)};
enum { START, BEGIN, JOIN, WAIT, WAIT_EX, WAIT_MANY, PRIORITY, PROCESSOR, CLOSE, KINDS };

static uint64_t rng;
static uint64_t next() { uint64_t z = rng += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }
static uint64_t served[KINDS], ended[KINDS], timed_out, failed_waits; static Outcome results[2]; static double lasted[2]; static uint32_t memory[2][512];
struct Failure {};
/* a: the registers of each version; m: what the game's memory holds of each is compared outside */
static bool both(int kind, const u64 (&a)[2][4], u64 five = 0, u64 six0 = 0, u64 six1 = 0) {
    static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); memset(results, 0, sizeof results);
    for (side = 0; side < 2; ++side) {
        GT t = {0x4321}; u64 stack[8] = {}; stack[4] = five; stack[5] = side ? six1 : six0; now = &results[side]; portable_boot = &boots[side]; memset(&stop, 0, sizeof stop);
        cpu_t *s = cpu; R64(RAX) = 0x5555555555555555ull; R64(RCX) = a[side][0]; R64(RDX) = a[side][1]; R64(R8_) = a[side][2]; R64(R9_) = a[side][3]; R64(RSP) = (u64)stack; const auto from = std::chrono::steady_clock::now(); SetLastError(0x5555);
        if (!setjmp(stop_place)) CALLS[kind].call[side](&t, cpu);
        results[side].last_error = GetLastError(); s = cpu; results[side].rax = results[side].stopped ? 0 : R64(RAX); lasted[side] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    }
    side = 0; ++(results[0].stopped ? ended : served)[kind]; if (kind == BEGIN && !results[0].stopped && !results[1].stopped) { /* the handle is the new worker */
        for (int i = 0; i < 2; ++i) results[i].rax = results[i].rax == (u64)boots[i].records.back()->control; }
    if (results[0].stopped) results[0].last_error = results[1].last_error = 0; /* the run is over */
    if (!memcmp(&results[0], &results[1], sizeof results[0])) return true;
    printf("FAIL %s (%llx %llx %llx %llx) %s: rax %llx %llx, error %u %u, probes %llu %llu, '%s' '%s'\n", CALLS[kind].name, (unsigned long long)a[0][0], (unsigned long long)a[0][1], (unsigned long long)a[0][2], (unsigned long long)a[0][3], owned_runtime ? "owned" : "system",
        (unsigned long long)results[0].rax, (unsigned long long)results[1].rax, results[0].last_error, results[1].last_error, (unsigned long long)results[0].probes, (unsigned long long)results[1].probes, results[0].reason, results[1].reason);
    throw Failure{};
}
static void need(bool good, const char *what) { if (!good) { printf("FAIL %s (%.1f ms and %.1f ms)\n", what, lasted[0], lasted[1]); throw Failure{}; } }
struct Event { u64 h[2]; bool manual, set, open; };
static bool scenario(uint64_t seed) {
    rng = seed * 7919; owned_runtime = seed & 1; std::vector<Event> events; std::vector<int> threads; bool fine = true; portable_stopping = false; portable_guest_executing = true;
    for (auto &b : boots) { b = Boot(); if (fgo_boot_worker_host_create(&b.workers)) abort(); }
    const auto event_set = [&](Event &e, bool on) { for (u64 h : e.h) owned_runtime ? (void)(on ? gsync::event_set(h) : gsync::event_reset(h)) : (void)(on ? SetEvent((HANDLE)h) : ResetEvent((HANDLE)h)); e.set = on; };
    for (int i = 0; i < 6; ++i) { Event e = {{0, 0}, chance(50), chance(50), true}; for (u64 &h : e.h) h = owned_runtime ? gsync::event_create(e.manual, e.set) : (u64)CreateEventA(nullptr, e.manual, e.set, nullptr); events.push_back(e); }
    const auto record = [&](int v, int i) { return boots[v].records[i]; };
    const auto finished = [&](int i) { return record(0, i)->start == 1 || record(0, i)->gate; }; const auto joined = [&](int i) { fgo_boot_worker_snapshot x = {}; fgo_boot_worker_snapshot_read(boots[0].workers, record(0, i)->control, &x); return x.joined != 0; };
    try { for (int step = 0; step < 60; ++step) {
        const u64 junk = next() << 32; if (chance(15)) event_set(events[below(6)], chance(60)); if (chance(15) && !threads.empty()) { const int i = threads[below((unsigned)threads.size())]; for (int v = 0; v < 2; ++v) record(v, i)->gate = true; }
        diagnosed = chance(30); portable_stopping = chance(3); if (chance(3)) for (auto &b : boots) b.deadline = 1; portable_guest_executing = chance(70); const bool ending = portable_stopping || boots[0].deadline == 1;
        const unsigned kind = threads.size() < 2 ? below(2) : chance(12) ? below(2) : 2 + below(7);
        const unsigned odd = below(100); const int i = threads.empty() ? 0 : threads[below((unsigned)threads.size())]; Event &e = events[below(6)]; const bool on_event = chance(50) || threads.empty();
        const u64 h[2] = {odd < 4 ? 0 : odd < 8 ? 0x7770001 : on_event ? e.h[0] : (u64)record(0, i)->control, odd < 4 ? 0 : odd < 8 ? 0x7770001 : on_event ? e.h[1] : (u64)record(1, i)->control};
        const uint32_t shorts[] = {0, 1, 7, 25, 130}; const uint32_t asked = shorts[below(chance(15) ? 5 : 4)];
        if (kind <= BEGIN) {
            const u64 entry = chance(4) ? 9 : 1 + below(2), arg = below(1000); const size_t had = boots[0].records.size(); memset(memory, 0x33, sizeof memory);
            if (kind == START) { const bool nowhere = chance(4); const u64 a[2][4] = {{nowhere ? 0 : (u64)memory[0], entry, arg, junk}, {nowhere ? 0 : (u64)memory[1], entry, arg, junk}}; both(START, a); }
            else { const u64 a[2][4] = {{chance(4) ? 5u : 0u, junk | (chance(4) ? 4096 : 0), entry, arg}, {0, 0, entry, arg}}; u64 same_a[2][4]; for (auto &r : same_a) memcpy(r, a[0], sizeof r); const bool told = chance(70); both(BEGIN, same_a, junk | (chance(4) ? 4 : 0), told ? (u64)memory[0] : 0, told ? (u64)memory[1] : 0); if (!results[0].stopped && !told) for (auto &m : memory) need(m[0] == 0x33333333, "an identifier that nobody asked for"); if (!told) for (int v = 0; v < 2; ++v) memory[v][2] = 0; }
            need(boots[0].records.size() == boots[1].records.size(), "only one made a thread");
            if (boots[0].records.size() > had) { threads.push_back((int)had); for (int v = 0; v < 2; ++v) { fgo_boot_worker_snapshot x = {}; fgo_boot_worker_snapshot_read(boots[v].workers, record(v, (int)had)->control, &x);
                if (kind == START && !results[0].stopped) need(M64(memory[v]) == (u64)record(v, (int)had)->control && M64(memory[v] + 2) == x.host_thread_id, "the record of a thread"); else if (memory[v][2] == 0x33333333) need(memory[v][0] == x.host_thread_id && memory[v][1] == 0x33333333, "the identifier of a thread"); } }
        } else if (kind == JOIN) {
            if (!finished(i) && !ending) for (int v = 0; v < 2; ++v) record(v, i)->gate = true; const bool code = chance(70); memset(memory, 0x33, sizeof memory);
            _Thrd_t t[2] = {}; for (int v = 0; v < 2; ++v) { t[v]._Hnd = odd < 6 ? (void *)0x1234 : (void *)record(v, i)->control; t[v]._Id = 3; } const bool nowhere = chance(3);
            const u64 a[2][4] = {{nowhere ? 0 : (u64)&t[0], code ? (u64)memory[0] : 0, junk, junk}, {nowhere ? 0 : (u64)&t[1], code ? (u64)memory[1] : 0, junk, junk}}; both(JOIN, a); need(!memcmp(memory[0], memory[1], sizeof memory[0]), "another exit code"); if (!results[0].stopped && code) need(memory[1][0] == (uint32_t)record(1, i)->arg * 3, "the exit code");
        } else if (kind == WAIT || kind == WAIT_EX) {
            /* what cannot be answered at once is asked for a short time; a finished thread, for as long as it takes */
            const bool sure = !on_event && odd >= 8 && finished(i); const uint32_t time = sure ? (chance(50) ? UINT32_MAX : 4000) : on_event && odd >= 8 && e.set && e.open && chance(30) ? UINT32_MAX : asked; const bool alertable = kind == WAIT_EX && chance(25);
            const u64 a[2][4] = {{h[0], junk | time, junk | (alertable ? 1u : 0u), junk}, {h[1], junk | time, junk | (alertable ? 1u : 0u), junk}}; both((int)kind, a);
            if (!results[0].stopped && results[0].rax == WAIT_TIMEOUT) { ++timed_out; need(lasted[0] >= time - 1.5 && lasted[1] >= time - 1.5 && lasted[0] < time + 250 && lasted[1] < time + 250, "the length of a wait"); } if (results[0].rax == WAIT_FAILED) ++failed_waits;
            if (on_event && odd >= 8 && !results[0].stopped && results[0].rax == 0 && !e.manual) e.set = false;
        } else if (kind == WAIT_MANY) {
            u64 list[2][70]; const unsigned count = chance(4) ? (chance(50) ? 0 : 65 + below(5)) : 1 + below(5); unsigned at = below(6); for (unsigned k = 0; k < 70; ++k) for (int v = 0; v < 2; ++v) list[v][k] = events[(at + k) % 6].h[v]; if (chance(6)) for (int v = 0; v < 2; ++v) list[v][below(count ? count : 1) * 0] = (u64)record(v, i)->control; if (chance(5)) for (auto &l : list) l[count ? count - 1 : 0] = 0x7770001;
            const bool nowhere = chance(3); const u64 a[2][4] = {{junk | count, nowhere ? 0 : (u64)list[0], junk | (chance(40) ? 1u : 0u), junk | asked}, {0, nowhere ? 0 : (u64)list[1], 0, 0}}; u64 b[2][4]; memcpy(b, a, sizeof b); b[1][0] = a[0][0]; b[1][2] = a[0][2]; b[1][3] = a[0][3]; both(WAIT_MANY, b);
            if (!results[0].stopped && results[0].rax == WAIT_TIMEOUT) { ++timed_out; need(lasted[0] >= asked - 1.5 && lasted[1] >= asked - 1.5 && lasted[0] < asked + 250 && lasted[1] < asked + 250, "the length of a wait"); } if (results[0].rax == WAIT_FAILED) ++failed_waits;
            for (auto &x : events) if (!owned_runtime && x.open && !x.manual) { const DWORD r = WaitForSingleObject((HANDLE)x.h[0], 0), q = WaitForSingleObject((HANDLE)x.h[1], 0); need(r == q, "another event was taken"); x.set = r == 0; if (x.set) event_set(x, true); }
                else if (owned_runtime && x.open && !x.manual) { const uint32_t r = gsync::wait_one(x.h[0], 0), q = gsync::wait_one(x.h[1], 0); need(r == q, "another event was taken"); x.set = r == 0; if (x.set) event_set(x, true); }
        } else if (kind == PRIORITY || kind == PROCESSOR) {
            static const int LEVELS[] = {-15, -2, -1, 0, 1, 2, 15, 77}; const uint32_t value = kind == PRIORITY ? (uint32_t)LEVELS[below(8)] : chance(15) ? 1000 : below(2); const u64 a[2][4] = {{h[0], junk | value, junk, junk}, {h[1], junk | value, junk, junk}};
            if (kind == PROCESSOR && !on_event && odd >= 8) for (int v = 0; v < 2; ++v) { uint32_t was, error; fgo_boot_worker_set_ideal_processor(boots[v].workers, record(v, i)->control, 0, &was, &error); } /* the system's first choice is its own */
            both((int)kind, a);
        } else { /* an event that is closed is not used again, except by a call that expects an error */
            if (odd >= 90) { const u64 token = 0x7e5a00000000ull + 4 * below(8); const u64 a[2][4] = {{token, junk, junk, junk}, {token, junk, junk, junk}}; both(CLOSE, a); }
            else if (on_event && odd >= 8) { Event made = {{0, 0}, true, true, true}; for (u64 &x : made.h) x = owned_runtime ? gsync::event_create(true, true) : (u64)CreateEventA(nullptr, TRUE, TRUE, nullptr); const u64 a[2][4] = {{made.h[0], junk, junk, junk}, {made.h[1], junk, junk, junk}}; both(CLOSE, a); need(results[0].rax == 1, "closing an event"); if (owned_runtime) { both(CLOSE, a); need(results[0].rax == 0, "closing it twice"); } }
            else { const u64 a[2][4] = {{h[0], junk, junk, junk}, {h[1], junk, junk, junk}}; both(CLOSE, a); }
        }
        for (int x : threads) need(record(0, x)->closed == record(1, x)->closed, "only one is closed"); for (auto &b : boots) b.deadline = UINT64_MAX;
    } } catch (const Failure &) { printf("scenario %llu\n", (unsigned long long)seed); fine = false; }
    portable_stopping = false; for (auto &b : boots) { for (auto w : b.records) w->gate = true; if (fgo_boot_worker_host_join_all(b.workers, 5000) || fgo_boot_worker_host_destroy(b.workers)) { puts("FAIL a thread stays"); fine = false; } for (auto w : b.records) delete w; b = Boot(); }
    for (auto &e : events) for (u64 h : e.h) owned_runtime ? (void)gsync::handle_close(h) : (void)CloseHandle((HANDLE)h); (void)joined; return fine;
}
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    setvbuf(stdout, nullptr, _IONBF, 0); const uint64_t first = strtoull(argv[1], nullptr, 10), count = strtoull(argv[2], nullptr, 10); int bad = 0;
    for (uint64_t seed = first; seed < first + count && bad < 3; ++seed) bad += !scenario(seed);
    bool enough = timed_out > count && failed_waits > count / 2; static const int ENDS[KINDS] = {1, 1, 1, 1, 1, 1, 0, 0, 0};
    for (int k = 0; k < KINDS; ++k) { printf("%-24s served %6llu  the run ends %5llu\n", CALLS[k].name, (unsigned long long)served[k], (unsigned long long)ended[k]); enough &= served[k] > count && (!ENDS[k] || ended[k] > count / 10); }
    printf("waits that timed out %llu, that failed %llu, scenarios that differ %d\n", (unsigned long long)timed_out, (unsigned long long)failed_waits, bad); if (!enough) puts("FAIL: a case is hardly tried");
    return bad || !enough;
}
