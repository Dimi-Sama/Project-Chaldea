/* The game's socket calls: guest_lan.inc against the Rust one (src/runtime-rs/src/guest/network.rs). No game data.
 *
 * Two LANs live the same life, one per version. Each call gets the same registers and the same memory; then the registers,
 * the whole memory, the error and how the call ended must be the same. At the end of a scenario, so must the LANs' counters.
 * Sockets never wait here (the LAN's own tests do that), except in `select`, for a short time. */
#include <chrono>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#include "guest_lan.h"
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
#ifndef M32
#define M32(a) (*(u32 *)(a))
#endif
#ifndef M64
#define M64(a) (*(u64 *)(a))
#endif

struct GT { int unused; };
static fgo_virtual_lan *lans[2]; static int side;
static jmp_buf stop_place; static char refusal[32]; static int32_t portable_offline_wsa_error;
[[noreturn]] static void portable_unavailable(GT *, cpu_t *) { longjmp(stop_place, 1); }
static fgo_virtual_lan *lan_or_stop(GT *, cpu_t *) { return lans[side]; }
static void lan_refuse(GT *, cpu_t *s, const char *call, int32_t error, bool socket_result = false) {
    portable_offline_wsa_error = error; R64(RAX) = socket_result ? UINT64_MAX : (u64)(u32)-1; snprintf(refusal, sizeof refusal, "%s", call);
}
typedef void (*adapter)(GT *, cpu_t *);
namespace old {
#include "guest_lan.inc"
}
namespace rust {
#include "guest_lan_rust.inc"
}
struct Api { const char *name; adapter call[2]; };
#define BOTH(f) {#f, {old::portable_lan_##f, rust::portable_lan_##f}}
static const Api CALLS[] = {BOTH(bind), BOTH(listen), BOTH(accept), BOTH(connect), BOTH(send), BOTH(receive), BOTH(send_to), BOTH(receive_from),
    BOTH(select), BOTH(option_set), BOTH(option_get), BOTH(local_name), BOTH(peer_name), BOTH(shutdown), BOTH(close), BOTH(ioctl)};
enum { BIND, LISTEN, ACCEPT, CONNECT, SEND, RECEIVE, SEND_TO, RECEIVE_FROM, SELECT, OPTION_SET, OPTION_GET, LOCAL_NAME, PEER_NAME, SHUTDOWN, CLOSE, IOCTL, KINDS };

static uint64_t rng;
static uint64_t next() { uint64_t z = rng += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }

/* What each LAN says that it did; the first of the two is also asked by nothing_ready, which leaves no event. */
static uint64_t events[2];
static void event(void *user, const fgo_vlan_event *e) {
    const uint64_t parts[] = {e->kind, e->socket, e->other_socket, e->local.port, e->remote.port, (uint32_t)e->result, (uint32_t)e->error, e->bytes, e->data_bytes};
    auto &h = *(uint64_t *)user; for (uint64_t v : parts) h = (h ^ v) * 1099511628211ull ^ h >> 29; for (uint32_t i = 0; i < e->data_bytes; ++i) h = (h ^ e->data[i]) * 1099511628211ull;
}
static const size_t ROOM = 0x3000;
alignas(16) static u8 memory[ROOM], before[ROOM], after[ROOM];
static cpu_t *cpu, *start, *end_c;
static uint64_t sockets[64]; static unsigned socket_count;
static uint64_t served[KINDS], failed[KINDS], refused[KINDS], stopped[KINDS], values, differences;
static u64 at(unsigned offset) { return (u64)(memory + offset); }
enum { ADDRESS = 0x100, LENGTH = 0x140, VALUE = 0x180, TIME = 0x1C0, SETS = 0x200, REQUEST = 0x900, DATA = 0x1000, STACK = 0x2000 };

static uint64_t pick() { return !socket_count || chance(3) ? next() >> below(64) : sockets[below(socket_count)]; }
static void address(unsigned offset) {
    static const u8 HOSTS[][4] = {{0, 0, 0, 0}, {127, 0, 0, 1}, {192, 168, 92, 11}, {192, 168, 92, 12}, {192, 168, 92, 255}, {255, 255, 255, 255}, {10, 1, 2, 3}, {192, 168, 92, 77}};
    u8 *b = memory + offset; const unsigned port = chance(90) ? 5000 + below(4) * 257 : below(65536);
    b[0] = 2; b[1] = 0; b[2] = (u8)(port >> 8); b[3] = (u8)port; memcpy(b + 4, HOSTS[chance(80) ? below(4) : below(8)], 4);
    if (chance(3)) b[below(2)] ^= 1 << below(8);
}
static u32 length() { static const u32 SOME[] = {0, 15, 17, 28, 128, 0x80000000u, 0xffffffffu, 3, 4}; return chance(90) ? 16 : SOME[below(9)]; }

/* Whether `select` would wait for ever: asked of the first LAN with a copy of the sets. */
static u64 setting(unsigned r) { cpu_t *s = start; return R64(r); }
static bool nothing_ready() {
    uint64_t h[2][64]; uint32_t n[2] = {0, 0}; int32_t error = 0;
    for (int k = 0; k < 2; ++k) if (u64 set = setting(k ? R8_ : RDX)) { n[k] = M32(set); if (n[k] > 64) return false; memcpy(h[k], (void *)(set + 8), 8 * n[k]); }
    int32_t r[2]; for (int l = 0; l < 2; ++l) { uint64_t c[2][64]; memcpy(c, h, sizeof c); uint32_t m[2] = {n[0], n[1]}; r[l] = fgo_vlan_select(lans[l], c[0], &m[0], c[1], &m[1], 0, &error); }
    return r[0] == 0 || r[1] == 0;
}
static void arguments(int kind) {
    for (size_t i = 0; i < ROOM; i += 8) { u64 v = next(); memcpy(memory + i, &v, 8); }
    cpu_t *s = start; for (unsigned r = 0; r < 0x100; r += 8) R64(r) = next();
    const u64 sp = at(STACK); R64(RSP) = sp; R64(RCX) = pick();
    address(ADDRESS); M32(at(LENGTH)) = length();
    const auto high = [&](u32 v) { return (u64)v | (chance(20) ? next() << 32 : 0); }; /* a 32-bit argument: the upper half is not its business */
    const u64 name = chance(96) ? at(ADDRESS) : 0, size = chance(96) ? at(LENGTH) : 0;
    const auto bytes = [&] { return high(chance(3) ? 0xffffffffu : below(chance(80) ? 200 : 0xF00)); };
    switch (kind) {
    case BIND: case CONNECT: R64(RDX) = name; R64(R8_) = high(length()); break;
    case LISTEN: R64(RDX) = high(below(8)); break;
    case ACCEPT: case LOCAL_NAME: case PEER_NAME: R64(RDX) = name; R64(R8_) = size; break;
    case SEND: case RECEIVE: case SEND_TO: case RECEIVE_FROM:
        R64(RDX) = chance(97) ? at(DATA) : 0; R64(R8_) = bytes(); R64(R9_) = high(chance(98) ? 0 : 1u << below(32));
        M64(sp + 0x20) = name; M64(sp + 0x28) = kind == SEND_TO ? high(length()) : size; break;
    case SELECT: {
        for (int k = 0; k < 2; ++k) {
            const u64 set = at(SETS + 0x300 * k); u32 n = chance(97) ? below(5) : chance(50) ? 64 : 65 + below(9); if (chance(1)) n = 1u << 31;
            M32(set) = n; for (u32 i = 0; i < n && i < 80; ++i) M64(set + 8 + 8 * i) = n > 5 ? sockets[below(socket_count)] : pick();
            R64(k ? R8_ : RDX) = chance(85) ? set : 0;
        }
        R64(R9_) = chance(50) ? at(VALUE) : 0;
        M32(at(TIME)) = chance(97) ? 0 : 0u - below(3); M32(at(TIME + 4)) = chance(95) ? 0 : chance(50) ? below(300) : 0x80000000u + below(9);
        M64(sp + 0x20) = at(TIME); if (chance(30) && !nothing_ready()) M64(sp + 0x20) = 0;
        break; }
    case OPTION_SET: case OPTION_GET: {
        static const u32 OPTIONS[] = {8, 0x20, 0x1001, 0x1002, 0x1003};
        R64(RDX) = high(chance(95) ? 0xffff : 6); R64(R8_) = high(OPTIONS[below(chance(95) ? 4 : 5)]); R64(R9_) = chance(96) ? at(VALUE) : 0;
        M32(at(VALUE)) = chance(50) ? below(2) : below(1 << 21); const u32 n = chance(92) ? 4 + 4 * below(2) : length(); M32(at(LENGTH)) = n;
        M64(sp + 0x20) = kind == OPTION_SET ? high(n) : size; break; }
    case SHUTDOWN: R64(RDX) = high(below(chance(95) ? 3 : 5)); break;
    case IOCTL:
        R64(RDX) = high(chance(95) ? 0x98000004u : 0x98000001u); R64(R8_) = chance(96) ? at(REQUEST) : 0; R64(R9_) = high(chance(95) ? 12 + below(3) : below(12));
        M32(at(REQUEST)) = below(3); M64(sp + 0x30) = chance(80) ? at(VALUE) : 0; M64(sp + 0x38) = chance(97) ? 0 : 1ull << below(64); M64(sp + 0x40) = chance(97) ? 0 : 1ull << below(64); break;
    }
}
struct Outcome { int stopped; int32_t error; char refusal[32]; };
static void play(int kind, int which, Outcome *o) {
    memset(o, 0, sizeof *o); side = which; memcpy(memory, before, ROOM); memcpy(cpu, start, sizeof *cpu); refusal[0] = 0; portable_offline_wsa_error = 777;
    if (!setjmp(stop_place)) CALLS[kind].call[which](nullptr, cpu); else o->stopped = 1;
    o->error = portable_offline_wsa_error; memcpy(o->refusal, refusal, sizeof refusal);
}
static Outcome a, b;
static bool one(int kind) {
    arguments(kind); memcpy(before, memory, ROOM);
    play(kind, 0, &a); memcpy(after, memory, ROOM); memcpy(end_c, cpu, sizeof *cpu); play(kind, 1, &b);
    values += ROOM / 8 + 40; cpu_t *s = cpu;
    if (a.stopped) ++stopped[kind]; else if (a.refusal[0]) ++refused[kind]; else if (a.error != 777) ++failed[kind]; else ++served[kind];
    if (kind == ACCEPT && a.error == 777 && !a.stopped && socket_count < 60) { sockets[socket_count++] = R64(RAX); int32_t e; for (auto l : lans) fgo_vlan_nonblocking_set(l, R64(RAX), 1, &e); }
    return !memcmp(&a, &b, sizeof a) && !memcmp(after, memory, ROOM) && !memcmp(end_c, cpu, sizeof *cpu);
}
static bool complain(int kind, uint64_t seed, int call) {
    printf("FAIL %s, scenario %llu, call %d: stopped %d %d, error %d %d, refusal '%s' '%s', result %llx %llx, memory %s\n", CALLS[kind].name, (unsigned long long)seed, call, a.stopped, b.stopped, a.error, b.error,
        a.refusal, b.refusal, (unsigned long long)*(u64_a *)(end_c->r + RAX), (unsigned long long)*(u64_a *)(cpu->r + RAX), memcmp(after, memory, ROOM) ? "differs" : "same");
    return false;
}
static bool scenario(uint64_t seed) {
    rng = seed * 0x1234567; socket_count = 0; uint32_t nodes[2]; int32_t e;
    events[0] = events[1] = 0;
    for (auto &l : lans) {
        fgo_virtual_lan_desc d = {FGO_VIRTUAL_LAN_VERSION, {192, 168, 92, 0}, 24, event, &events[&l - lans]}; const u8 hosts[2][4] = {{192, 168, 92, 11}, {192, 168, 92, 12}};
        if (fgo_virtual_lan_create(&d, &l) || fgo_virtual_lan_node_add(l, hosts[0], &nodes[0]) || fgo_virtual_lan_node_add(l, hosts[1], &nodes[1])) return false;
    }
    for (int i = 0; i < 9; ++i) {
        const int type = i < 6 ? FGO_VLAN_STREAM : FGO_VLAN_DATAGRAM; uint64_t h[2];
        for (int l = 0; l < 2; ++l) { h[l] = fgo_vlan_socket(lans[l], nodes[i & 1], 2, type, 0, &e); fgo_vlan_nonblocking_set(lans[l], h[l], 1, &e);
            fgo_vlan_endpoint own = {{0, 0, 0, 0}, (uint16_t)(5000 + 257 * (i / 2 % 4))};
            if (i < 3 || i > 6) fgo_vlan_bind(lans[l], h[l], &own, &e); if (i < 2) fgo_vlan_listen(lans[l], h[l], 5, &e);
            if (i == 4 || i == 5) { fgo_vlan_endpoint to = {{192, 168, 92, (u8)(11 + (i & 1))}, 5000}; fgo_vlan_connect(lans[l], h[l], &to, &e); } }
        if (h[0] != h[1]) return false; sockets[socket_count++] = h[0];
    }
    static const u8 OFTEN[] = {SEND, SEND, SEND, RECEIVE, RECEIVE, SEND_TO, SEND_TO, RECEIVE_FROM, RECEIVE_FROM, SELECT, SELECT, ACCEPT, ACCEPT, CONNECT, LOCAL_NAME, PEER_NAME, OPTION_GET, OPTION_SET, IOCTL};
    for (int i = 0; i < 60; ++i) { const int kind = chance(80) ? OFTEN[below(sizeof OFTEN)] : below(KINDS); if (!one(kind)) { return complain(kind, seed, i); } }
    fgo_virtual_lan_stats st[2]; memset(st, 0, sizeof st); for (int l = 0; l < 2; ++l) { fgo_virtual_lan_stats_get(lans[l], &st[l]); fgo_virtual_lan_destroy(lans[l], nullptr); }
    return !memcmp(&st[0], &st[1], sizeof st[0]) && events[0] == events[1];
}
/* How long `select` waits: seconds and microseconds are not mixed up. */
static bool waits() {
    static const struct { u32 seconds, micros, least, most; } CASES[] = {{0, 60000, 55, 700}, {1, 0, 990, 1700}, {0, 0, 0, 40}};
    rng = 5; socket_count = 0; fgo_virtual_lan_desc d = {FGO_VIRTUAL_LAN_VERSION, {192, 168, 92, 0}, 24, nullptr, nullptr}; const u8 host[4] = {192, 168, 92, 11};
    uint32_t node; int32_t e; for (auto &l : lans) { fgo_virtual_lan_create(&d, &l); fgo_virtual_lan_node_add(l, host, &node); sockets[0] = fgo_vlan_socket(l, node, 2, FGO_VLAN_DATAGRAM, 0, &e); } socket_count = 1;
    bool good = true;
    for (const auto &c : CASES) for (int which = 0; which < 2; ++which) {
        arguments(CLOSE); cpu_t *s = start; M32(at(SETS)) = 1; M64(at(SETS + 8)) = sockets[0]; R64(RDX) = at(SETS); R64(R8_) = R64(R9_) = 0;
        M32(at(TIME)) = c.seconds; M32(at(TIME + 4)) = c.micros; M64(at(STACK) + 0x20) = at(TIME); memcpy(before, memory, ROOM); Outcome o;
        const auto t = std::chrono::steady_clock::now(); play(SELECT, which, &o);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count(); s = cpu;
        if (o.stopped || o.error != 777 || R64(RAX) || ms < c.least || ms > c.most) { printf("FAIL waits %u s %u us: %lld ms, version %d\n", c.seconds, c.micros, (long long)ms, which); good = false; }
    }
    for (auto l : lans) fgo_virtual_lan_destroy(l, nullptr);
    return good;
}
int main() {
    cpu = (cpu_t *)calloc(1, sizeof *cpu); start = (cpu_t *)calloc(1, sizeof *start); end_c = (cpu_t *)calloc(1, sizeof *end_c);
    if (!cpu || !start || !end_c) return 1;
    if (!waits()) ++differences;
    for (uint64_t seed = 1; seed <= 20000 && differences < 5; ++seed) if (!scenario(seed)) { printf("scenario %llu differs\n", (unsigned long long)seed); ++differences; }
    bool enough = true;
    for (int k = 0; k < KINDS; ++k) {
        printf("%-13s served %7llu  failed %7llu  refused %6llu  stopped %6llu\n", CALLS[k].name, (unsigned long long)served[k], (unsigned long long)failed[k], (unsigned long long)refused[k], (unsigned long long)stopped[k]);
        const bool refuses = k != LISTEN && k != SEND && k != RECEIVE && k != SHUTDOWN && k != CLOSE && k != IOCTL, stops = k == IOCTL || (k >= SEND && k <= RECEIVE_FROM);
        enough &= served[k] > 200 && failed[k] > 200 && (!refuses || refused[k] > 200) && (!stops || stopped[k] > 200);
    }
    printf("%llu values, %llu differences\n", (unsigned long long)values, (unsigned long long)differences);
    if (!enough) puts("FAIL: a case is hardly tried");
    return differences || !enough;
}
