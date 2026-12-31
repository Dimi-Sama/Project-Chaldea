/* What a local player is answered with: guest_play.inc against the Rust version (src/runtime-rs/src/guest/play). No game data.
 *
 * A made-up game: its image's addresses, a heap and a stack, objects of the shapes that the two look at, and stand-ins for the
 * functions that they call, which write what the game's would, well or badly. Each step is lived by both from the same memory, the
 * same registers and equal stores. Afterwards the answer, the registers, the memory, what was logged, the stores and the
 * counts must be the same; every call of a stand-in is noted with its arguments and with all the memory as it was then.
 *
 * play_compare <directory of its own> <first scenario> <how many> */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef R8
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#define GUEST_IMAGE_BASE 0x140000000ull
#define GUEST_IMAGE_SIZE 0x2039000u
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
/* which of the lines were logged at all */
static std::set<const char *> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_play_create old_create
#define fgo_play_destroy old_destroy
#define fgo_play_counts_get old_counts_get
#define fgo_play_reader old_reader
#define fgo_play_call old_call
#define fgo_play_pass old_pass
#define fgo_play_registration old_registration
#define fgo_play_shutdown old_shutdown
#define fgo_play_reset old_reset
#define vsnprintf say
#include "guest_play.inc"
#include "card_pool.h"
#undef vsnprintf
#undef fgo_play_create
#undef fgo_play_destroy
#undef fgo_play_counts_get
#undef fgo_play_reader
#undef fgo_play_call
#undef fgo_play_pass
#undef fgo_play_registration
#undef fgo_play_shutdown
#undef fgo_play_reset
extern "C" {
fgo_play *fgo_play_create(const fgo_play_host *, const fgo_play_choices *);
void fgo_play_destroy(fgo_play *);
void fgo_play_counts_get(const fgo_play *, fgo_play_counts *);
uint32_t fgo_play_reader(fgo_play *, void *, uint32_t);
uint32_t fgo_play_call(fgo_play *, void *, uint32_t);
void fgo_play_pass(fgo_play *);
void fgo_play_registration(fgo_play *, uint32_t);
void fgo_play_shutdown(fgo_play *, void *);
void fgo_play_reset(fgo_play *);
}
namespace fs = std::filesystem;
static const u64 B = GUEST_IMAGE_BASE;

/* ---- chance: one for the scenario, and one that begins again for each version */
struct Chance {
    u64 state; u64 next() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
    u32 below(u32 n) { return (u32)(next() % n); } bool one_in(u32 n) { return !below(n); }
};
static Chance rnd, world;
static u64 hash(const void *p, size_t bytes, u64 h) { const u8 *b = (const u8 *)p; for (; bytes >= 8; bytes -= 8, b += 8) { u64 v; memcpy(&v, b, 8); h = (h ^ v) * 0x9fb21c651e98df25ull; h ^= h >> 32; } while (bytes--) h = (h ^ *b++) * 1099511628211ull; return h; }

/* ---- the game's memory */
static const u32 PAGES[] = {0x887000, 0x1300000, 0x1303000, 0x13ea000, 0x13eb000, 0x1404000, 0x1405000, 0x1406000, 0x1407000, 0x1408000, 0x14eb000, 0x14ec000, 0x14f2000, 0x14f3000, 0x197c000, 0x1bf9000, 0x1c15000, 0x1c16000, 0x1c55000, 0x1c56000, 0x1c81000,
                            0x1c7a000, 0x1c7b000, 0x1c7c000, 0x1c7d000, 0x1c7e000, 0x1c7f000, 0x1c8c000, 0x1c8d000, 0x1c8e000, 0x1c8f000, 0x1c90000, 0x1c91000, 0x1c92000, 0x1c93000, 0x1c94000, 0x1c95000, 0x1cb0000, 0x1cb1000, 0x1f0b000, 0x1f0c000, 0x1f12000, 0x1f13000, 0x1f18000, 0x1f19000};
static const size_t HEAP = 0x14000, STACK = 0x24000;
struct Span { u8 *at; size_t bytes; }; static std::vector<Span> spans; static size_t all_bytes;
static u8 *heap, *stack;
typedef std::vector<u8> Copy;
static void keep(Copy &c) { c.resize(all_bytes); size_t n = 0; for (auto &s : spans) { memcpy(c.data() + n, s.at, s.bytes); n += s.bytes; } }
static void put_back(const Copy &c) { size_t n = 0; for (auto &s : spans) { memcpy(s.at, c.data() + n, s.bytes); n += s.bytes; } }
static u64 all_hash(u64 sp) { u64 h = 5; for (auto &s : spans) { size_t skip = s.at == stack ? (size_t)(sp - 0x40 - (u64)stack) & ~7ull : 0; h = hash(s.at + skip, s.bytes - skip, h); } return h; }
/* the heap: its first eight bytes say how much is used */
static u64 room(u64 bytes) { const u64 at = M64(heap); if (at + bytes + 32 > (u64)heap + HEAP) { fprintf(stderr, "the heap is full\n"); exit(2); } M64(heap) = (at + bytes + 15) & ~15ull; return at; }
static u64 fresh; /* what a step may use again */

/* ---- one of the two versions */
struct Side {
    fgo_play *play; fgo_local_reader *reader; fgo_arcade_storage storage; std::map<std::string, std::string> store; std::vector<std::string> log; Chance faults; bool broken; u32 locks;
};
static Side sides[2], *now; static u32 pass_number, seed_number; static u64 clock_ns; static bool is_old;
static uint32_t enter(cpu_t *s, u32 rva) { return is_old ? old_call(now->play, s, rva) : fgo_play_call(now->play, s, rva); }
static void line(const char *format, ...) { char t[400]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); now->log.push_back(t); }
static fgo_status store_read(void *u, const char *key, void *to, uint64_t capacity, uint64_t *bytes) {
    auto *s = (Side *)u; line("read %s %llu", key, (unsigned long long)capacity); if (s->broken && s->faults.one_in(5)) return FGO_IO_ERROR;
    const auto f = s->store.find(key); if (f == s->store.end()) return FGO_UNAVAILABLE; if (f->second.size() > capacity) return FGO_INVALID; memcpy(to, f->second.data(), f->second.size()); *bytes = f->second.size(); return FGO_OK;
}
static fgo_status store_write(void *u, const char *key, const void *from, uint64_t bytes) {
    auto *s = (Side *)u; line("write %s %llu", key, (unsigned long long)bytes); if (s->broken && s->faults.one_in(5)) return FGO_IO_ERROR; s->store[key] = std::string((const char *)from, bytes); return FGO_OK;
}

/* ---- the game's functions. A yes or no is in the lowest byte: the others hold anything */
static u64 called[3];
static u64 yes_no(bool yes) { return (world.next() << 8) | (yes ? 1 + world.below(255) : 0); }
static void push(u64 list, u64 element) { const u64 end = M64(list + 8); if (!end) return; memcpy((void *)end, (void *)element, 0x30); M64(list + 8) = end + 0x30; }
static u64 summon_data() { return M64(M64(heap + 8) + 0x50); }
static void nested(cpu_t *s, u32 rva, u64 ret, u64 rcx, bool wanted) { /* the game comes back from here */
    u8 saved[sizeof s->r]; memcpy(saved, s->r, sizeof saved); R64(RSP) -= 0x100; M64(R64(RSP)) = ret; R64(RCX) = rcx; const u64 sp = R64(RSP);
    const uint32_t served = enter(s, rva); line("inside %x: %u, %llx, %lld", rva, served, served ? R64(RAX) : 0ull, (long long)(R64(RSP) - sp)); if (served != wanted) line("not as wanted"); memcpy(s->r, saved, sizeof saved);
}
static u64 answer(cpu_t *s, u64 rva, const u64 *a) {
    const bool well = !world.one_in(25);
    switch (rva) {
    case 0xde3a90: return world.one_in(60) ? 0 : M64(heap + 8);
    case 0xde1f30: memset((void *)a[0], (int)world.below(256), 0x30); return a[0];
    case 0x8cc870: push(a[0], a[1]); return 1;
    case 0xddcc50: return (world.next() << 16) | M16(a[0]);
    case 0xddccc0: return (world.next() << 16) | M16(a[0] + 2);
    case 0xddc9d0: M16(a[0]) = (u16)a[1]; return 0;
    case 0xddca70: M16(a[0] + 2) = (u16)(well ? a[1] : a[1] + 1); return 0;
    case 0xc299f0: memset((void *)a[0], 0x11, 0x26); return 0;
    case 0xc29bd0: M32(a[0] + 0xc) = 2; return 0;
    case 0xddc3d0: M16(a[0] + 14) = (u16)hash((void *)a[0], 14, 3); return 0;
    case 0xc29b50: return yes_no(well);
    case 0x56f110: { const u64 n = room(0x40); M64(n) = M64(n + 8) = n; return n; }
    case 0x56b370: { const u64 n = room(0x40); M64(n) = a[1]; M64(n + 8) = a[2]; memcpy((void *)(n + 16), (void *)a[3], 0x26); return n; }
    case 0x16a5e0: M64(a[0]) = hash((void *)a[1], a[2], 7); M64(a[0] + 8) = a[2]; return 1;
    case 0xe82410: M64(a[0]) = M64(a[1]) + 1; return a[0];
    case 0xe7a900: case 0xe822c0: { const u64 size = rva == 0xe7a900 ? 0x58 : 0x60, n = world.below(4); if (!n) return a[0]; const u64 v = room(size * n); M64(v) = M64(a[1]); M64(a[0]) = v; M64(a[0] + 8) = v + size * n; M64(a[0] + 16) = v + size * n; return a[0]; }
    case 0xe7aa50: { const u64 n = world.below(3), v = n ? room(0xd0 * n) : 0; M64(a[0]) = v; M64(a[0] + 8) = M64(a[0] + 16) = v + 0xd0 * n; return a[0]; }
    case 0xe60ae0: case 0xadb540: case 0xadd630: memcpy((void *)a[0], (void *)a[1], 24); return a[0];
    case 0x070fe0: strncpy((char *)a[0], (const char *)a[1], 0x1f); return a[0];
    case 0x182c60: return yes_no(!world.one_in(6));
    case 0x881c80: return M64(heap + 16);
    case 0xafdbb0: M32(a[1]) = world.below(10); return 0;
    case 0xb878c0: return B + 0x1c92b10;
    case 0xb87e60: case 0x188980: return yes_no(world.below(2));
    case 0xae9030: { if (world.one_in(30)) return 0; const u64 r = room(0x40), list = M64(B + 0x1c90af0 + 0x108); M32(r) = well ? 2 : world.below(4); if (list) memcpy((void *)(r + 8), (void *)list, 0x30); if (world.one_in(20)) M8(r + 0x14) ^= 1; return r; }
    case 0xae9120: case 0xae9f50: if (world.one_in(30)) return 0; M32(heap + 24) = well ? 2 : world.below(4); return (u64)heap + 24;
    case 0xe0f770: { nested(s, 0xe4b280, B + (well ? 0xe1ba50 + world.below(0xbe) : 0xe1ba50 + 0xbe), (u64)heap + 0x40, well && now->play && true); if (world.one_in(5)) return 0; const u64 v = room(0x68 * 2); M32(v) = 3; M32(v + 4) = 1; M8(a[0] + 0xa0) = 1; M64(a[0] + 0xa8) = v; M64(a[0] + 0xb0) = v + 0x68 * (1 + world.below(2)); return 1; }
    case 0xaff510: case 0xaff840: case 0xb00180: case 0xb031c0: nested(s, (u32)rva, B + 0x1234, a[0], false); M8(a[0] + 0x88) = M8(a[0] + 0xc4) = M8(a[0] + 0x16c) = (u8)world.below(3); return 0;
    case 0xb0ef90: if (world.below(2)) { M32(B + 0x1c92b90) += world.below(3) * 50; M32(B + 0x1c92edc) += world.below(2) * 7; } M32(B + 0x1c8cb68) = 2; return 0;   /* the handlers of answers */
    case 0xb0df90: { const u64 data = summon_data(), list = world.state && M64(a[0]) == B + 0x1405790 ? M64(a[0] + 0x1e0) : M64(a[0] + 0x108); if (!data) return 0; const u32 n = M32(data + 0x100); /* the summon screen takes the cards */
        for (u32 i = 0; i < n && i < 10; ++i) { M16(data + 0x156 + 0xa0 * i) = M16(list + 0x30 * i + 0xc); M16(data + 0x158 + 0xa0 * i) = M16(list + 0x30 * i + 0xe) + (well ? 0 : i); } M8(data + 0xc) = world.one_in(20) ? 12 : 0x14; return 0; }
    case 0xddf600: return yes_no(world.one_in(30));
    case 0x283500: M64(a[0]) = 20261225; return 0;
    case 0xddee20: return M64(heap + 32);
    case 0xde4b40: { const u64 data = summon_data(); if (data) { --M32(data + 0xd84); ++M32(data + 0x1a08); } return 1; }
    case 0x2869b0: if (well) M64(B + 0x1c15b80) = 0; return 0;
    case 0xa2e870: for (u32 i = 0; i < 99; ++i) if (!world.one_in(90)) M64(a[0] + 0x208 + 0x58 * i) = 0; return 0;
    }
    M32(heap + 28) = M32(heap + 28) * 31 + (u32)rva; return world.next(); /* the ones whose work nobody looks at */
}
static uint64_t guest_call(void *cpu, uint64_t rva, const uint64_t *args, uint32_t count) {
    cpu_t *s = (cpu_t *)cpu; const u64 a[4] = {count > 0 ? args[0] : 0, count > 1 ? args[1] : 0, count > 2 ? args[2] : 0, count > 3 ? args[3] : 0};
    line("call %llx(%llx, %llx, %llx, %llx) stack %llx memory %llx", (unsigned long long)rva, a[0], a[1], a[2], a[3], R64(RSP), all_hash(R64(RSP))); ++called[is_old]; if (world.below(2)) ++pass_number;
    return answer(s, rva, a);
}
static uint32_t guest_call_raising(void *cpu, uint64_t rva, uint64_t arg) {
    cpu_t *s = (cpu_t *)cpu; line("raising call %llx(%llx) memory %llx", (unsigned long long)rva, (unsigned long long)arg, all_hash(R64(RSP))); if (!world.one_in(12)) return 0; R64(RAX) = 0xbad; R64(RSP) += 0x40; return 1;
}
static const fgo_play_host HOST = {guest_call, guest_call_raising, [](const char *text) { now->log.push_back(text); }, [] { return pass_number; }, []() -> uint64_t { return clock_ns; }, [](uint32_t take) { now->locks += take ? 1 : 0x10000; },
                                   nullptr, nullptr, nullptr, &seed_number};

/* ---- the objects, as the game would have them */
static const u32 TABLES[] = {0x1405b90, 0x1405bd0, 0x1405b50, 0x14075f0, 0x1405790, 0x1405910}, MANAGERS[] = {0x1c90af0, 0x1c90280, 0x1c8c670, 0x1c8c890, 0x1c88000, 0x1c89000};
static const u32 ASKS[] = {0xaff510, 0xaff840, 0xb00180, 0xb031c0}, LOOKS[] = {0xaf5820, 0xaf5a80, 0xaf6380, 0xaf85b0};
static fgo_master_card any_card() { const auto &e = fgo_summon_catalog[rnd.below(fgo_summon_catalog_count)]; return {e.trading_card_id, 0}; }
static bool many; /* events and quests: more than there is room for */
static void image() {
    M64(B + 0x197cac8) = B + 0x1300f88; const u64 manager = room(0x110), adapter = room(16); M64(B + 0x1bf90a0) = manager; M64(manager + 0x100) = adapter; M64(adapter) = B + 0x1303fc0;
    for (int i = 0; i < 6; ++i) { M64(B + MANAGERS[i]) = B + TABLES[i]; }
    for (u32 t : TABLES) { M64(B + t + 0x40) = B + 0xb13510; M64(B + t + 0x48) = B + 0xb0ef90; M64(B + t + 0x50) = B + (t == 0x1405b90 || t == 0x1405790 ? 0xb0df90 : 0xb065c0); }
    { u8 code[10] = {0xb8, 0, 0, 0, 0, 0x66, 0x89, 0x44, 0x24, 0x30}; const u32 shown = rnd.one_in(5) ? rnd.below(70000) : any_card().word0; memcpy(code + 1, &shown, 4); if (rnd.one_in(8)) code[rnd.below(2) * 6] ^= 1; memcpy((void *)(B + FGO_SUMMON_FIRST_PRESENTED_RVA), code, 10); }
    const u64 summon = room(0x60), data = room(0x1a10 + 0x10), unit = room(16); M64(heap + 8) = summon; M64(summon) = B + (rnd.one_in(20) ? 0x14ec1d8 : 0x14ec1d0); M64(summon + 0x50) = data; M64(B + 0x1f12d98) = rnd.one_in(8) ? 0 : summon;
    M64(B + 0x14ec1d0 + 0x88) = B + 0xddee20; M64(B + 0x14ebfe0 + 0x40) = B + 0xde4b40; M64(unit) = B + 0x14ebfe0; M64(heap + 32) = unit; M64(heap + 16) = room(0x90);
    M64(B + 0x1f18a10) = B + (rnd.one_in(9) ? 0x14f33e0 : 0x14f33e8); if (rnd.one_in(9)) M8(B + 0x1f18a10 + (rnd.below(2) ? 0x80 : 0xa0)) = 1;
    M64(B + 0x1c7c6f0) = B + (rnd.one_in(9) ? 0x13ea590 : 0x13ea598); M64(B + 0x13ea598 + 0x18) = B + 0xa2e870; if (!rnd.one_in(4)) for (u32 i = 0; i < 99; ++i) M64(B + 0x1c7c6f0 + 0x208 + 0x58 * i) = rnd.below(2);
    { const u64 r = room(16); M64(r + 8) = 356; M64(B + 0x1c15b80) = r; M64(B + 0x1cb0220) = r; } if (rnd.below(2)) M64(B + 0x1f0b5f8) = 1; if (rnd.one_in(3)) M64(B + 0x1f0b5e8) = 1;
    { const u64 player = B + 0x1c92b10; const u32 n = rnd.below(60); for (u32 i = 0; i < n; ++i) { const u64 r = player + 0x7c0 + 0x58 * i; M32(r + 0x18) = rnd.below(3); M32(r + 0x1c) = 100 + i; M32(r + 0x24) = rnd.below(3) - 1; M8(r + 0x20) = 1; M8(r + 0x28) = (u8)rnd.below(2); M16(r + 0x2a) = (u16)rnd.next(); M64(r + 0x48) = rnd.below(2); M32(r + 0x52) = rnd.below(2) | rnd.below(2) << 8 | rnd.below(2) << 24; } M32(player + 0x80) = rnd.below(900); }
    /* the events' descriptions: "coop_<number>"-like names in both kinds of std::string */
    if (!rnd.one_in(9)) { const u64 table = room(0x28); M64(B + 0x1c7a490) = table; const u32 n = many ? (rnd.below(2) ? 80 : 60) : rnd.below(12); const u64 first = room(0x1e0ull * n + 16); M64(table + 0x18) = rnd.one_in(20) ? 0 : first; M64(table + 0x20) = first + 0x1e0 * n + (rnd.one_in(20) ? 8 : 0);
        for (u32 i = 0; i < n; ++i) { const u64 e = first + 0x1e0 * i, d = e + 8, text = d + 0x28; M32(e) = 500 + i; M32(d + 0x20) = !many && rnd.one_in(9) ? -1 : i; M32(d + 0x24) = 70 + i; M32(d + 0x98) = many || !rnd.one_in(6); char name[64]; const int bytes = many || !rnd.one_in(8) ? snprintf(name, sizeof name, "QST_SING_%u", 2000 + (many ? i : rnd.below(8))) : snprintf(name, sizeof name, "QST_SING_%u_and_a_longer_name", 2000 + i);
            if (bytes < 16 && !rnd.one_in(4)) { strcpy((char *)text, name); M64(text + 0x18) = 15; } else { M64(text) = room(bytes + 1); strcpy((char *)M64(text), name); M64(text + 0x18) = 31; } M64(text + 0x10) = rnd.one_in(30) ? 300 : bytes; } }
}
static void prepare_summon(u32 count) { /* the screen's own preparation of a request */
    const u64 data = summon_data(); if (!data) return; M8(data + 0xc) = rnd.one_in(25) ? 9 : 10; M32(data + 0x100) = count; for (u32 i = 0; i < 10; ++i) for (u32 k = 0; k < 12; k += 4) M32(data + 0x114 + 0xa0 * i + k) = (u32)rnd.next();
}
static void list_room(u64 list) { M64(list) = M64(list + 8) = room(0x30 * 11); }

/* ---- the steps */
static cpu_t cpu; static cpu_t *const s = &cpu; static u64 differences, steps, served_steps; static std::map<std::string, u64> kinds;
static void fault(u64 scenario, const char *what, const std::string &a = "", const std::string &b = "") { if (++differences <= 12) printf("scenario %llu: %s\n  C++  %s\n  Rust %s\n", scenario, what, a.c_str(), b.c_str()); }
template <class Act> static bool both(u64 scenario, const char *name, Act act) {
    static Copy before, after[2]; cpu_t regs = cpu, end[2]; const u32 pass = pass_number; u32 result[2], passes[2]; const Chance chance{rnd.next() | 1}; keep(before); ++steps; ++kinds[name];
    for (int i = 0; i < 2; ++i) { if (i) put_back(before); cpu = regs; pass_number = pass; world = chance; now = &sides[i]; is_old = !i; now->log.clear(); now->faults = chance; result[i] = act(); end[i] = cpu; passes[i] = pass_number; keep(after[i]); }
    auto &a = sides[0], &b = sides[1]; const size_t lines = std::min(a.log.size(), b.log.size());
    for (size_t i = 0; i < lines; ++i) if (a.log[i] != b.log[i]) { fault(scenario, name, a.log[i], b.log[i]); return false; }
    if (a.log.size() != b.log.size()) { fault(scenario, (std::string(name) + ": more was done").c_str(), a.log.size() > lines ? a.log[lines] : "", b.log.size() > lines ? b.log[lines] : ""); return false; }
    if (result[0] != result[1]) { fault(scenario, (std::string(name) + ": the answer").c_str(), std::to_string(result[0]), std::to_string(result[1])); return false; }
    if (memcmp(end[0].r, end[1].r, sizeof cpu.r)) { fault(scenario, (std::string(name) + ": the registers").c_str()); return false; }
    if (after[0] != after[1]) { size_t n = 0; while (after[0][n] == after[1][n]) ++n; size_t at = n; u64 where = 0; for (auto &x : spans) { if (at < x.bytes) { where = (u64)x.at + at; break; } at -= x.bytes; } char t[40]; snprintf(t, sizeof t, "at %llx", where); fault(scenario, (std::string(name) + ": the memory").c_str(), t); return false; }
    if (a.store != b.store || a.locks != b.locks || passes[0] != passes[1]) { fault(scenario, (std::string(name) + ": the store").c_str()); return false; }
    fgo_play_counts x, y; old_counts_get(a.play, &x); fgo_play_counts_get(b.play, &y); if (memcmp(&x, &y, sizeof x)) { fault(scenario, (std::string(name) + ": the counts").c_str()); return false; }
    fgo_local_reader_stats u{}, v{}; fgo_local_reader_stats_get(a.reader, &u); fgo_local_reader_stats_get(b.reader, &v); u.updates = v.updates = 0; if (memcmp(&u, &v, sizeof u)) { fault(scenario, (std::string(name) + ": the reader").c_str()); return false; }
    served_steps += result[0]; return true;
}
static void arguments(u64 ret, u64 rcx, u64 rdx = 0, u64 r8 = 0) {
    for (u32 i = 0; i < 0x80; i += 8) R64(i) = rnd.next(); for (u32 i = 0x80; i < 0xc0; i += 8) R64(i) = rnd.next();
    R64(RSP) = (u64)stack + STACK - 0x2000 - 8 * rnd.below(200) - 8; M64(R64(RSP)) = B + ret; R64(RCX) = rcx; R64(RDX) = rdx; R64(R8_) = r8;
}
static u64 from(u32 function, u32 bytes) { return rnd.one_in(15) ? function + (rnd.below(2) ? bytes : -1) : function + rnd.below(bytes); }
static bool call(u64 n, const char *name, u32 rva) { return both(n, name, [&] { return enter(s, rva); }); }
static bool ask_reader(u64 n) {
    static const u32 F[] = {0x23b1e0, 0x23b1f0, 0x23b200, 0x23b210, 0x23b220, 0x23b230, 0x23b240, 0x23b250, 0x23b270, 0x23b280, 0x23b370, 0x23b390, 0x23b390, 0x23b3f0, 0x23b700, 0x23b250, 0x23b4b0};
    const u64 unit = B + 0x197cac8, manager = M64(B + 0x1bf90a0), adapter = manager ? M64(manager + 0x100) : 0; if (rnd.one_in(40)) M64(B + 0x1bf90a0) = manager ? 0 : (u64)heap + 0x100; const u32 f = F[rnd.below(17)];
    const u64 self = rnd.one_in(12) ? (rnd.below(2) ? 0 : (u64)heap + 0x40) : f == 0x23b700 || rnd.one_in(12) ? (adapter ? adapter : unit) : unit; const u64 out = rnd.one_in(15) ? 0 : fresh; if (out) memset((void *)out, 0x77, 0x80);
    arguments(rnd.below(0x100000), self, out); return both(n, "reader", [&] { return is_old ? old_reader(now->play, s, f) : fgo_play_reader(now->play, s, f); });
}
static bool registered; /* as far as this scenario wants it */
static bool step(u64 n) {
    clock_ns += rnd.below(400) * 1000000ull; ++pass_number; const u32 what = rnd.below(100); const u64 mark = M64(heap); fresh = mark; bool same = true;
    M32(B + 0x1c92b10 + 8) = (u32)rnd.next(); M32(B + 0x1c8cb68 + 4) = (u32)rnd.next(); for (u32 m : MANAGERS) for (u32 k = 0x84; k < 0x98; k += 4) M32(B + m + k) = (u32)rnd.next(); /* what an answer left there */
    auto manager = [&](int i) { return rnd.one_in(25) ? (u64)heap + 0x40 : B + MANAGERS[i]; };
    if (what < 16) { same = ask_reader(n); }
    else if (what < 19) { arguments(0x887720, rnd.next()); same = both(n, "card source", [&] { return is_old ? old_reader(now->play, s, 0x8895e0) : fgo_play_reader(now->play, s, 0x8895e0); }); }
    else if (what < 21) { arguments(0x1000, rnd.below(2) ? 0x5500 : 0x5501); same = call(n, "pay", 0x88be70); }
    else if (what < 30) { const u64 screen = room(0x120); for (u32 i = 0; i < 0x120; i += 4) M32(screen + i) = rnd.below(2) ? 0 : (u32)rnd.next(); M8(screen + 0xfd) = (u8)rnd.below(2); M8(screen + 0xfe) = (u8)rnd.below(2); M8(screen + 0x108) = (u8)rnd.one_in(3); arguments(0x1000, rnd.one_in(20) ? 0 : screen); same = call(n, "login step", 0x8896e0); }
    else if (what < 36) { const u64 login = room(0x160); M64(login) = B + (rnd.one_in(15) ? 0x1404e98 : 0x1404e90); arguments(0x1000, rnd.one_in(20) ? 0 : login); same = call(n, "entry", 0xaf8240); }
    else if (what < 39) { memset((void *)fresh, 0x99, 16); arguments(from(0xde50c0, 0xa2), fresh); same = call(n, "stamp", 0x24ef20); }
    else if (what < 45) { arguments(0x1000, manager(0)); same = call(n, "summon asked", 0xafff20); }
    else if (what < 52) { list_room(B + 0x1c90af0 + 0x108); arguments(0x1000, manager(0)); same = call(n, "summon", 0xaf6160);
        if (same && !rnd.one_in(4)) { const u32 state = 0xb + rnd.below(9); same = both(n, "registration", [&] { is_old ? old_registration(now->play, state) : fgo_play_registration(now->play, state); return 0u; }); } }
    else if (what < 56) { arguments(0x1000, manager(1)); same = call(n, "start asked", 0xb036f0); }
    else if (what < 60) { arguments(0x1000, manager(1)); same = call(n, "start", 0xaf8920); }
    else if (what < 74) { /* a title request; mostly the answer follows */
        const int i = rnd.below(4); const u64 m = manager(2 + i); if (m >= B) { M32(m + 0x9c) = 2000 + rnd.below(4); M32(m + 0xf0) = 100 + rnd.below(3); } const bool ask = !rnd.one_in(8); if (ask) { arguments(0x1000, m); same = call(n, "title asked", ASKS[i]); }
        if (i == 3 && same && !rnd.one_in(5)) { /* the client hands over its result in between */
            const u64 c = room(0x210); const u32 count = rnd.one_in(12) ? 33 : rnd.below(5); const u64 v = count < 33 ? room(0xd0 * count + 16) : (u64)heap; M64(c + 0x200) = rnd.one_in(20) ? 0 : v; M64(c + 0x208) = v + 0xd0 * count + (rnd.one_in(20) ? 4 : 0); M64(c + 0x1e8) = v; M64(c + 0x1f0) = rnd.one_in(5) ? 0 : v + 24;
            for (u32 k = 0; k < count && count < 33; ++k) { const u64 e = v + 0xd0 * k; for (u32 o = 0; o < 0xd0; o += 4) M32(e + o) = (u32)rnd.next(); M32(e + 0x60) = 2000 + rnd.below(4); M32(e + 0x64) = 1 + k * 7 + rnd.below(7); M8(e + 0x68) = (u8)rnd.below(3); M8(e + 0x6c) = (u8)rnd.below(3); M16(e + 0x6a) = (u16)(rnd.below(20) - 1); M8(e + 0x98) = (u8)rnd.below(3); M8(e + 0x99) = (u8)rnd.below(2); }
            arguments(from(0xb13cc0, 0x178), B + 0x198c820, c); same = call(n, "result handed over", 0xb16e00); if (same && rnd.one_in(9)) same = both(n, "reset", [&] { is_old ? old_reset(now->play) : fgo_play_reset(now->play); return 0u; }); }
        if (i == 2) { const u32 count = rnd.one_in(12) ? rnd.below(13) : 1 + rnd.below(3); prepare_summon(count); if (m >= B) { list_room(m + 0x1e0); const u64 q = room(16 * 14), data = summon_data(); for (u32 k = 0; k < count; ++k) { if (data && k < 10) memcpy((void *)(q + 16 * k), (void *)(data + 0x114 + 0xa0 * k), 12); M32(q + 16 * k + 12) = 1; if (rnd.one_in(20)) M8(q + 16 * k) ^= 1; } M64(m + 0xd8) = rnd.one_in(30) ? 0 : q; M64(m + 0xe0) = q + 16 * (count + rnd.one_in(25)); } }
        if (same && !rnd.one_in(8)) { arguments(0x1000, m); same = call(n, "title", LOOKS[i]); }
    }
    else if (what < 76) { arguments(0x1000, rnd.next()); same = call(n, "lottery", rnd.one_in(5) ? 0xe4b280 : 0x9cdff0); }
    else if (what < 84) { /* a card waits in the queue; the job for it has ended */
        const u64 data = summon_data(), job = rnd.one_in(25) ? 0 : room(0x190); M64(B + 0x1f12a68) = job; M32(B + 0x1f12ab4) = rnd.one_in(25); const u32 queued = rnd.one_in(20) ? rnd.below(30) : 1 + rnd.below(3);
        if (data) { M32(data + 0xd84) = queued; const u64 head = data + 0xd88; for (u32 k = 0; k < 12; k += 4) M32(head + 0x10 + k) = (u32)rnd.next(); fgo_local_master m; now = &sides[0]; const bool broken = now->broken; now->broken = false; const bool some = fgo_local_master_load(&now->storage, &m) == FGO_OK && m.card_count; now->broken = broken; const fgo_master_card c = some && !rnd.one_in(8) ? m.cards[rnd.below(m.card_count)] : any_card(); M16(head + 0x52) = c.word0; M16(head + 0x54) = c.word1;
            if (job) { M32(job + 0x80) = rnd.one_in(20) ? 9 : 10; M8(job + 0x188) = rnd.one_in(25); memcpy((void *)(job + 0x99), (void *)(head + 0x10), 12); if (rnd.one_in(20)) M8(job + 0x99 + rnd.below(12)) ^= 4; } }
        arguments(from(0xde0a10, 0x511), B + 0x1f12ce0); same = call(n, "issue", 0xddf430); }
    else if (what < 91) { static const u32 F[] = {0x284840, 0x7e76e0, 0x7e76a0, 0x7e7100, 0x7e7100, 0x7e7100}; arguments(from(0xdda690, 0x36d), rnd.one_in(15) ? B + 0x1c55258 : B + 0x1c55250, room(16)); same = call(n, "tray", F[rnd.below(6)]); }
    else if (what < 98) { pass_number += rnd.below(3); same = both(n, "pass", [&] { is_old ? old_pass(now->play) : fgo_play_pass(now->play); return 0u; }); }
    else if (what == 98 && rnd.below(2)) { seed_number = 0x12345671 + rnd.below(3); same = both(n, "reset", [&] { is_old ? old_reset(now->play) : fgo_play_reset(now->play); return 0u; }); fgo_local_identity id; fgo_local_identity_from_id(seed_number, &id); for (auto &x : sides) fgo_local_reader_bind(x.reader, rnd.state & 64 ? &id : nullptr, clock_ns); }
    else if (what == 99) { static const u32 F[] = {0xbf7eb0, 0x2869b0, 0xd3d580, 0xd3ecb0, 0xaa1fb0, 0xd47c90}; const u64 h = room(8); M32(h) = 5; arguments(0x27a370, h); same = call(n, "order too early", F[rnd.below(6)]); }
    /* what this step took of the heap is free again, but for what the game would still have */
    (void)mark; return same;
}
static bool the_end(u64 n) {
    arguments(0x27a370, 0); if (!both(n, "end", [&] { is_old ? old_shutdown(now->play, s) : fgo_play_shutdown(now->play, s); return 0u; })) return false;
    for (int i = 0; i < 40; ++i) {
        const u32 what = rnd.below(8); const u64 h = room(8); M32(h) = rnd.one_in(8) ? ~0u : rnd.below(99); if (rnd.one_in(9)) M64(B + 0x1f0b5f8) = M64(B + 0x1f0b5e8) = 0; if (rnd.one_in(30)) M64(B + 0x1cb0220) = 0;
        const u32 f = what < 2 ? 0xbf7eb0 : what < 4 ? 0x2869b0 : what < 5 && i > 9 ? 0xd3d580 : 0xd3ecb0; arguments(f == 0xbf7eb0 ? from(0xbf81e0, 0x2d6) : f == 0x2869b0 ? from(0x27a360, 0x102) : 0x12b6770, rnd.one_in(20) ? 0 : h); if (!call(n, "order at the end", f)) return false;
        const u32 pool = rnd.below(7); if (pool < 5) M64(B + 0x1c81a40 + 0x38 * pool + 0x28) = rnd.below(2) ? h : 0; arguments(0x267f80, pool | (rnd.next() << 32), rnd.one_in(9) ? 0 : h); if (!call(n, "pool at the end", 0xaa1fb0)) return false;
        M64(B + 0x1f0b7b0) = rnd.one_in(4) ? h : 0; M64(h) = rnd.one_in(5) ? 0 : h; arguments(0x4add4b, rnd.one_in(15) ? 0 : h); if (!call(n, "counted at the end", 0xd47c90)) return false;
    }
    return true;
}
static void scenario(u64 n, fgo_boot_files *const *installations) { /* usual, without quests, with many */
    many = n % 20 == 3; fgo_boot_files *const files = installations[many ? 2 : n % 20 == 4]; const bool long_list = n % 20 == 5;
    rnd.state = n * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 5; ++i) rnd.next(); for (auto &x : spans) memset(x.at, 0, x.bytes); M64(heap) = (u64)heap + 0x100; memset(&cpu, 0, sizeof cpu);
    pass_number = rnd.below(5000); seed_number = 0x12345671 + rnd.below(3); clock_ns = rnd.next() >> 20; image();
    static const char *EVENTS[] = {nullptr, "all", "2001,2003", "off", "x", "2002", nullptr, nullptr}; fgo_play_choices c{}; c.events = EVENTS[many ? 0 : rnd.below(8)]; if (rnd.one_in(8)) { c.event_rows = rnd.below(2) ? "[{\"tlf_open_id\":1}]" : ""; c.event_force = rnd.below(2) ? "[]" : nullptr; c.event_banners = "[{\"b\":2}]"; }
    c.title_server = !rnd.one_in(15); c.drawn_starter = rnd.one_in(5); c.no_sortie_draw = rnd.one_in(12); c.no_quests = rnd.one_in(15); c.original_shutdown = rnd.one_in(9); c.no_deck = rnd.one_in(15); c.no_growth = 1; /* the C++ side has none */
    const fgo_local_reader_policy policy = {1, rnd.one_in(9) ? ~0ull : 300000000ull}; fgo_local_identity id; fgo_local_identity_from_id(seed_number, &id); const bool nothing = rnd.one_in(15), read_only = rnd.one_in(15), no_reader = rnd.one_in(25), no_files = rnd.one_in(15), broken = rnd.one_in(4); registered = rnd.below(2);
    const u32 owned = registered ? 1 + rnd.below(45) : 0; std::vector<fgo_master_card> cards(owned); for (auto &x : cards) x = any_card(); const bool new_one = !registered && !rnd.one_in(6);
    for (int i = 0; i < 2; ++i) {
        Side &x = sides[i]; now = &x; is_old = !i; x.store.clear(); x.log.clear(); x.broken = false; x.locks = 0; x.storage = {&x, store_read, store_write};
        if (registered || new_one) { int kept; if (fgo_local_master_save_provisional(&x.storage, "Ritsuka", 1, &kept)) { puts("FAIL no Master"); exit(1); } }
        for (u32 k = 0; k < owned;) { const u32 some = std::min(10u, owned - k); if (!k) { int kept; fgo_local_master_register(&x.storage, cards.data(), some, &kept); } else { fgo_local_master m; fgo_local_master_load(&x.storage, &m); fgo_local_master_add_cards(&m, cards.data() + k, some); fgo_local_master_save(&x.storage, &m); } k += some; }
        if (long_list) for (int first = 0; first < 390; first += 65) { static fgo_quest_record q[65]; for (int k = 0; k < 65; ++k) { q[k] = {}; q[k].singularity_id = 2000 + (n % 40 == 5 ? 0 : (first + k) % 4); q[k].quest_id = 1 + first + k; } fgo_local_quest_put(&x.storage, q, 65); }
        x.broken = broken; if (nothing) x.storage = {}; else if (read_only) x.storage.write = nullptr;
        if (n % 40 == 7) x.store["issue.local"] = "damaged"; if (n % 40 == 9) x.store["quest.local"] = "damaged"; if (n % 40 == 11) x.store["master.local"] = "damaged";
        if (fgo_local_reader_create(&id, &policy, &x.reader)) { puts("FAIL no reader"); exit(1); }
        fgo_play_host h = HOST; h.storage = &x.storage; h.reader = no_reader ? nullptr : x.reader; h.files = no_files ? nullptr : files; x.play = is_old ? old_create(&h, &c) : fgo_play_create(&h, &c);
    }
    bool same = true; const u64 begin = M64(heap); (void)begin; Copy clean; keep(clean);
    for (int i = 0; i < 160 && same; ++i) { if (M64(heap) > (u64)heap + HEAP - 0x2800) { M64(heap) = begin; memset((void *)begin, 0, (size_t)((u64)heap + HEAP - begin)); } same = step(n); }
    if (same) { M64(heap) = begin; the_end(n); }
    old_destroy(sides[0].play); fgo_play_destroy(sides[1].play); for (auto &x : sides) fgo_local_reader_destroy(x.reader);
}
int main(int argc, char **argv) {
    if (test_card_pool(fgo_summon_catalog_set) != FGO_OK) return 2;
    if (argc != 4) return 2;
    const fs::path all = fs::absolute(argv[1]); fs::remove_all(all); fgo_boot_files *files[3] = {}; static const u32 QUESTS[] = {30, 0, 1500};
    for (int k = 0; k < 3; ++k) {
        const fs::path base = all / std::to_string(k); for (auto *n : {"data/rom/single", "state", "cache", "log"}) fs::create_directories(base / n);
        for (u32 i = 0; i < QUESTS[k]; ++i) { std::ofstream f(base / "data/rom/single" / ("quest_prop_" + std::to_string(100 + i) + ".txt"), std::ios::binary); if (i == 5) f << "nothing"; else f << "quest_id=" << 100 + i << "\r\nquest_type=" << (i % 4 || k ? "EVENT" : "MAIN") << "\r\nsingular_point_id=" << 2000 + i % (k ? 80 : 8) << "\r\n"; }
        const std::string d = (base / "data").generic_string(), st = (base / "state").generic_string(), c = (base / "cache").generic_string(), l = (base / "log").generic_string();
        fgo_boot_files_desc desc = {}; desc.data_root_utf8 = d.c_str(); desc.state_root_utf8 = st.c_str(); desc.cache_root_utf8 = c.c_str(); desc.log_root_utf8 = l.c_str(); desc.guest_app_root_utf8 = "C:\\Game\\App"; if (fgo_boot_files_create(&desc, &files[k])) { puts("FAIL no files"); return 1; }
    }
    if (VirtualAlloc((void *)B, GUEST_IMAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)B) { puts("FAIL no room for the image"); return 1; }
    heap = (u8 *)VirtualAlloc(nullptr, HEAP, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); stack = (u8 *)VirtualAlloc(nullptr, STACK, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (u32 p : PAGES) spans.push_back({(u8 *)(B + p), 0x1000}); spans.push_back({heap, HEAP}); spans.push_back({stack, STACK}); for (auto &x : spans) all_bytes += x.bytes;
    const u64 first = strtoull(argv[2], nullptr, 10), count = strtoull(argv[3], nullptr, 10); for (u64 n = first; n < first + count && differences < 12; ++n) scenario(n, files);
    printf("%llu steps, %llu answered, %llu calls, %zu kinds of lines\n", steps, served_steps, called[1], said.size()); for (auto &k : kinds) printf("  %s %llu", k.first.c_str(), k.second); puts("");
    if (getenv("FGO_PLAY_SAID")) for (auto *f : said) puts(f);
    if (called[0] != called[1]) { puts("not as many calls"); ++differences; } if (count >= 100 && (said.size() < 73 || served_steps * 4 < steps)) { puts("not tried enough"); ++differences; }
    for (auto *f : files) fgo_boot_files_destroy(f); fs::remove_all(all); printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
