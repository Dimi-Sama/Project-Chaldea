// Guest memory model contract (guest_memory_order.h, memory_instr.h): what the translated pool needs from the host, on
// any architecture. Built twice: the host's default mode (plain accesses on x86-64, acquire/release on AArch64) and with
// FGO_GUEST_ORDERED=1 forced (the AArch64 code paths: alignment split, containing-word CAS, executed on an x86-64 host).
//   1. every width at every offset of a 16-byte window: value, neighbours untouched (ordinary and LOCK accesses);
//   2. LOCK XADD / CMPXCHG / XCHG under contention, including unaligned operands whose word neighbours other threads
//      update at the same time: exact totals;
//   3. TSO litmus tests through the same macros: message passing (aligned and unaligned data), load buffering,
//      store buffering with a LOCK OR fence (forbidden outcomes must never appear);
//   4. 16-byte single-copy atomicity of aligned SSE-width accesses (enforced on x86-64; reported elsewhere, since
//      AArch64 guarantees it only with FEAT_LSE2).
// Passing on x86-64 proves the logic of the paths, not AArch64 ordering: that needs the AArch64 build on ARM hardware.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

extern "C" {
struct cpu { unsigned char r[0x2000]; };
uint64_t gmo_load(uint64_t, unsigned);
void gmo_store(uint64_t, unsigned, uint64_t);
unsigned __int128 gmo_load128(uint64_t);
void gmo_store128(uint64_t, unsigned __int128);
uint64_t gmo_lock_xadd8(cpu *, uint64_t, uint64_t);
uint64_t gmo_lock_xadd16(cpu *, uint64_t, uint64_t);
uint64_t gmo_lock_xadd32(cpu *, uint64_t, uint64_t);
uint64_t gmo_lock_xadd64(cpu *, uint64_t, uint64_t);
int gmo_lock_cmpxchg32(cpu *, uint64_t, uint32_t, uint32_t);
uint64_t gmo_xchg64(cpu *, uint64_t, uint64_t);
void gmo_xchg_store32(cpu *, uint64_t, uint32_t);
void gmo_lock_or0(cpu *, uint64_t);
int gmo_ordered_build(void);
extern unsigned long long gmo_test_retries, gmo_test_unsupported, gmo_test_violations;
}

static int failures, quiet;
#define CHECK(c, ...) do { if (!(c)) { ++failures; if (!quiet) { std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } } while (0)
static uint64_t A(const void *p) { return (uint64_t)(uintptr_t)p; }
static uint64_t mask(unsigned b) { return b == 8 ? ~0ull : (1ull << (8 * b)) - 1; }
static uint64_t xadd(cpu *c, uint64_t a, unsigned b, uint64_t v) {
    switch (b) { case 1: return gmo_lock_xadd8(c, a, v); case 2: return gmo_lock_xadd16(c, a, v); case 4: return gmo_lock_xadd32(c, a, v); default: return gmo_lock_xadd64(c, a, v); }
}
static bool lock_ok(uint64_t a, unsigned b) { return !gmo_ordered_build() || ((a & 15) + b <= 16); }

static void functional() {
    alignas(64) unsigned char buf[64];
    cpu c{};
    for (unsigned b : {1u, 2u, 4u, 8u})
        for (unsigned off = 0; off < 16; ++off) {
            std::memset(buf, 0xA5, sizeof buf);
            const uint64_t a = A(buf + 16 + off), v = 0x0123456789ABCDEFull ^ (off * 0x1111111111111111ull);
            gmo_store(a, b, v);
            CHECK(gmo_load(a, b) == (v & mask(b)), "store/load width %u offset %u", b, off);
            for (unsigned i = 0; i < sizeof buf; ++i)
                if (i < 16 + off || i >= 16 + off + b) CHECK(buf[i] == 0xA5, "ordinary store width %u offset %u touched byte %u", b, off, i);
            if (!lock_ok(a, b)) continue;
            std::memset(buf, 0xA5, sizeof buf);
            gmo_store(a, b, 5);
            CHECK(xadd(&c, a, b, 3) == 5 && gmo_load(a, b) == 8, "lock xadd width %u offset %u", b, off);
            for (unsigned i = 0; i < sizeof buf; ++i)
                if (i < 16 + off || i >= 16 + off + b) CHECK(buf[i] == 0xA5, "lock xadd width %u offset %u touched byte %u", b, off, i);
            if (b == 4) {
                CHECK(gmo_lock_cmpxchg32(&c, a, 8, 77) == 1 && gmo_load(a, 4) == 77, "cmpxchg equal offset %u", off);
                CHECK(gmo_lock_cmpxchg32(&c, a, 8, 99) == 0 && gmo_load(a, 4) == 77 && *(uint32_t *)c.r == 77, "cmpxchg not equal offset %u", off);
                gmo_xchg_store32(&c, a, 0x55AA55AA);
                CHECK(gmo_load(a, 4) == 0x55AA55AA, "store-only bracket offset %u", off);
            }
            if (b == 8) CHECK(gmo_xchg64(&c, a, 42) == 8 && gmo_load(a, 8) == 42, "xchg offset %u", off);
        }
    for (unsigned off = 0; off < 16; ++off) {
        std::memset(buf, 0xA5, sizeof buf);
        const unsigned __int128 v = ((unsigned __int128)0x1122334455667788ull << 64) | (0x99AABBCCDDEEFF00ull + off);
        gmo_store128(A(buf + 16 + off), v);
        CHECK(gmo_load128(A(buf + 16 + off)) == v, "128-bit store/load offset %u", off);
        for (unsigned i = 0; i < sizeof buf; ++i)
            if (i < 16 + off || i >= 32 + off) CHECK(buf[i] == 0xA5, "128-bit store offset %u touched byte %u", off, i);
    }
    CHECK(gmo_test_violations == 0, "bracket contract violations: %llu", gmo_test_violations);
}

// Concurrent LOCK XADD: the counter under test and, in the same aligned 16-byte block, neighbour bytes other threads
// increment with their own LOCK instructions. The containing-word CAS must lose neither.
static void contention(unsigned b, unsigned off, int threads, int iterations) {
    alignas(64) unsigned char buf[64] = {};
    const uint64_t a = A(buf + off), neighbour = A(buf + (off == 0 ? 15 : 0));
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            cpu c{};
            for (int i = 0; i < iterations; ++i) {
                if (t & 1) xadd(&c, neighbour, 1, 1); else xadd(&c, a, b, 1);
            }
        });
    for (auto &t : pool) t.join();
    const uint64_t want = (uint64_t)((threads + 1) / 2) * iterations;
    CHECK(gmo_load(a, b) == (want & mask(b)), "contention width %u offset %u: %llu, expected %llu", b, off,
          (unsigned long long)gmo_load(a, b), (unsigned long long)(want & mask(b)));
    CHECK(gmo_load(neighbour, 1) == (((uint64_t)(threads / 2) * iterations) & 0xff), "contention neighbour of width %u offset %u", b, off);
}

// Message passing: data then flag, both monotonic. Under TSO a reader that sees flag = n sees data >= n.
static void message_passing(unsigned data_off, int n) {
    alignas(64) unsigned char buf[128] = {};
    const uint64_t data = A(buf + data_off), flag = A(buf + 64);
    long bad = 0;
    std::thread writer([&] { for (int i = 1; i <= n; ++i) { gmo_store(data, 8, (uint64_t)i); gmo_store(flag, 4, (uint64_t)i); } });
    std::thread reader([&] {
        uint64_t f = 0;
        while (f < (uint64_t)n) { f = gmo_load(flag, 4); const uint64_t d = gmo_load(data, 8); if (d < f) ++bad; }
    });
    writer.join(); reader.join();
    CHECK(bad == 0, "message passing (data offset %u): %ld reads saw the flag before the data", data_off, bad);
}

// Litmus tests that need both threads to start each round together.
struct Round { std::atomic<int> go{0}, done{0}; };
static void wait_for(std::atomic<int> &v, int value) { while (v.load(std::memory_order_acquire) < value) {} }
static void litmus(const char *name, int rounds, void (*t0)(unsigned char *, uint64_t *), void (*t1)(unsigned char *, uint64_t *),
                   bool (*forbidden)(uint64_t, uint64_t)) {
    alignas(64) unsigned char buf[256];
    Round r;
    uint64_t r0 = 0, r1 = 0;
    long seen = 0;
    std::thread second([&] {
        for (int i = 1; i <= rounds; ++i) { wait_for(r.go, i); t1(buf, &r1); r.done.fetch_add(1, std::memory_order_acq_rel); wait_for(r.done, 2 * i); }
    });
    for (int i = 1; i <= rounds; ++i) {
        std::memset(buf, 0, sizeof buf);
        r.go.store(i, std::memory_order_release);
        t0(buf, &r0);
        r.done.fetch_add(1, std::memory_order_acq_rel);
        wait_for(r.done, 2 * i);
        if (forbidden(r0, r1)) ++seen;
    }
    second.join();
    CHECK(seen == 0, "%s: forbidden outcome seen %ld times in %d rounds", name, seen, rounds);
}
// SB + LOCK: x = 1; lock or [z],0; r0 = y  ||  y = 1; lock or [z],0; r1 = x  -- forbidden: r0 = r1 = 0
static void sb0(unsigned char *b, uint64_t *r) { cpu c{}; gmo_store(A(b), 4, 1); gmo_lock_or0(&c, A(b + 128)); *r = gmo_load(A(b + 64), 4); }
static void sb1(unsigned char *b, uint64_t *r) { cpu c{}; gmo_store(A(b + 64), 4, 1); gmo_lock_or0(&c, A(b + 192)); *r = gmo_load(A(b), 4); }
static bool sb_forbidden(uint64_t r0, uint64_t r1) { return r0 == 0 && r1 == 0; }
// Control: the same without the LOCK fence. TSO allows r0 = r1 = 0 here; seeing it shows the harness detects reordering.
static void sbn0(unsigned char *b, uint64_t *r) { gmo_store(A(b), 4, 1); *r = gmo_load(A(b + 64), 4); }
static void sbn1(unsigned char *b, uint64_t *r) { gmo_store(A(b + 64), 4, 1); *r = gmo_load(A(b), 4); }
// LB: r0 = x; y = 1  ||  r1 = y; x = 1  -- forbidden under TSO: r0 = r1 = 1
static void lb0(unsigned char *b, uint64_t *r) { *r = gmo_load(A(b), 4); gmo_store(A(b + 64), 4, 1); }
static void lb1(unsigned char *b, uint64_t *r) { *r = gmo_load(A(b + 64), 4); gmo_store(A(b), 4, 1); }
static bool lb_forbidden(uint64_t r0, uint64_t r1) { return r0 == 1 && r1 == 1; }

// 16-byte single-copy atomicity: writers store (i, i), a reader must never see two different halves.
static long vector_tearing(int n) {
    alignas(64) unsigned char buf[64] = {};
    const uint64_t a = A(buf + 16);
    std::atomic<bool> stop{false};
    long torn = 0;
    std::thread writer([&] { for (uint64_t i = 1; i <= (uint64_t)n; ++i) gmo_store128(a, ((unsigned __int128)i << 64) | i); stop = true; });
    std::thread reader([&] { while (!stop.load(std::memory_order_relaxed)) { const unsigned __int128 v = gmo_load128(a); if ((uint64_t)v != (uint64_t)(v >> 64)) ++torn; } });
    writer.join(); reader.join();
    return torn;
}

int main(int argc, char **argv) {
    // --litmus: only the reordering tests (MP, LB, SB+LOCK). Used as a negative control with FGO_GUEST_ORDERED=0 on AArch64,
    // where the functional part would stop on its first unaligned LOCK operand (alignment fault).
    const bool litmus_only = argc > 1 && !std::strcmp(argv[1], "--litmus");
    const bool x86 =
#if defined(__x86_64__) || defined(_M_X64)
        true;
#else
        false;
#endif
    std::printf("guest memory order contract: host %s, mode %s\n", x86 ? "x86-64" : "non-x86",
                gmo_ordered_build() ? "ordered (acquire/release, word CAS)" : "plain (host TSO)");
    if (!litmus_only) {
        functional();
        for (unsigned b : {1u, 2u, 4u, 8u})
            for (unsigned off : {0u, 1u, 3u, 6u, 13u}) if (lock_ok(off, b) && (b > 1 || off == 0)) contention(b, off, 4, 100000);
    }
    message_passing(0, 2000000);
    if (!litmus_only) message_passing(3, 2000000);
    litmus("SB+lock", 100000, sb0, sb1, sb_forbidden);
    litmus("LB", 100000, lb0, lb1, lb_forbidden);
    {
        const int saved = failures;
        quiet = 1;
        litmus("SB without fence (control, allowed)", 100000, sbn0, sbn1, sb_forbidden);
        std::printf("control: store buffering %s by the harness\n", failures > saved ? "observed" : "not observed");
        failures = saved;
        quiet = 0;
    }
    const long torn = vector_tearing(2000000);
    if (x86) CHECK(torn == 0, "16-byte accesses tore %ld times", torn);
    else std::printf("16-byte aligned accesses torn: %ld (0 expected with FEAT_LSE2)\n", torn);
    std::printf("bracket retries %llu, unsupported operands %llu\n", gmo_test_retries, gmo_test_unsupported);
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
