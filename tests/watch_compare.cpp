/* What the log tells about the game's screens and start: guest_watch.inc against the Rust version
 * (src/runtime-rs/src/guest/watch.rs). No game data: a made-up image and made-up objects. Both see the same functions entered;
 * the lines of the log, the facts, the answers and all that they ask of the host must be the same. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80 };
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_watch_create old_create
#define fgo_watch_destroy old_destroy
#define fgo_watch_enter old_enter
#define vsnprintf say
#include "guest_watch.inc"
#undef vsnprintf
#undef fgo_watch_create
#undef fgo_watch_destroy
#undef fgo_watch_enter
extern "C" {
fgo_watch *fgo_watch_create(const fgo_watch_host *);
void fgo_watch_destroy(fgo_watch *);
uint32_t fgo_watch_enter(fgo_watch *, void *, uint32_t, uint32_t);
}
static const u64 B = GUEST_IMAGE_BASE;
static uint64_t state, differences, steps, lines, scenes, begun, refused;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }

/* objects of the game: blocks of 256 bytes, some of which cannot be read */
static u8 *pool; static const u32 POOL = 0x20000, OBJECTS = 0x10000; static bool hole[POOL / 256];
static u64 object() { return (u64)pool + 256 * below(OBJECTS / 256); }
static u32 checked_read(uint64_t at, void *to, uint32_t bytes) {
    for (u64 a = at; a < at + bytes; ++a) if (!(a - (u64)pool < POOL ? !hole[(a - (u64)pool) / 256] : a - B < GUEST_IMAGE_SIZE)) { ++refused; return 0; }
    if (at + bytes < at) return 0; memcpy(to, (void *)at, bytes); return 1;
}
static std::vector<std::string> notes[2], *now; static u32 pass_number; static u64 answers[2];
static void note(const char *format, ...) { char t[2400]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); now->push_back(t); }
static fgo_watch_facts facts[2];
static fgo_watch_host HOST = {
    [](const char *text) { note("%s", text); ++lines; }, [](uint32_t rva) -> uint32_t { return rva == 0x279f50 ? pass_number : rva == 0xd6ec20 ? pass_number % 300 : (rva ^ pass_number) & 0xffff; }, checked_read,
    [](void *, uint64_t rva, const uint64_t *a, uint32_t count) -> uint64_t { note("call %llx %u %llx", rva, count, count ? a[0] : 0); return answers[count ? 1 : 0]; },
    [](void *, uint32_t *out, uint32_t room) -> uint32_t { note("frames %u", room); const u32 n = pass_number % (room + 1); for (u32 i = 0; i < n; ++i) out[i] = pass_number * 7919 + i; return n; },
    [](uint32_t main, uint32_t sub) { note("scene %u %u", main, sub); ++scenes; }, [] { note("resources"); }, nullptr, 1, 1};
static u64 word() { /* of an object: a number, a piece of text, another object, or anything */
    switch (below(8)) { case 0: case 1: return 0; case 2: case 3: return below(12); case 4: { char t[8]; for (char &c : t) c = one_in(12) ? (char)any() : (char)(' ' + below(95)); if (one_in(3)) t[below(8)] = 0; u64 v; memcpy(&v, t, 8); return v; } case 5: return object(); case 6: return below(3) | (u64)below(3) << 32; default: return any(); }
}
static u32 few() { return one_in(20) ? (u32)any() : below(5); }
static void text(u64 at) { const u32 n = below(130); for (u32 i = 0; i < n; ++i) M8(at + i) = (u8)(one_in(15) ? 128 + below(128) : ' ' + below(95)); M8(at + n) = 0; }
static u64 string_of(u64 at) { if (one_in(2)) { const u64 far_text = object() + below(40); text(far_text); M64(at) = one_in(9) ? 0 : far_text; M64(at + 24) = 16 + below(99); } else { for (int i = 0; i < 16; ++i) M8(at + i) = (u8)('a' + below(26)); if (!one_in(5)) M8(at + below(16)) = 0; M64(at + 24) = 15; } return at; }
static const u32 KNOWN[] = {0x27e3b0, 0x27ea60, 0xaa9a60, 0xaa50a0, 0x2569a0, 0xaac3d0, 0x1052320, 0x24f9a0, 0xaac2f0, 0xaac4f0, 0x822220, 0xd6ec20, 0xaa4900, 0x17c060, 0xaa4650, 0xaabdb0, 0xaf3790, 0xb16990, 0x887880, 0x88d660, 0x879c10, 0x88b8b0,
    0xdda690, 0xdda3a0, 0xddafc0, 0x7d4610, 0xb10d40, 0xb065f0, 0xb03590, 0x284960, 0xd37330, 0xd32e40, 0xd327e0, 0x8a2f50, 0x9cd320, 0x27a360, 0x69dbb0, 0xb95ec0, 0x2fd100, 0xafcce0, 0x2844d0, 0x9cfc50, 0xa62420, 0x3c3340, 0x9e4530, 0xd4b010, 0xa86c60, 0xb4a490,
    0xa0c320, 0x68f960, 0x9d0890, 0xdcc540, 0xab5330, 0x25d860, 0xd2f0f0, 0xbf7460, 0x259d00, 0x9d1ea0, 0x283370, 0x6a80d0, 0x280040, 0x2692a0, 0xbf81e0, 0xbf7eb0, 0x2869b0};
static cpu_t cpu; static cpu_t *const s = &cpu;
static void prepare(u32 rva) {
    for (u32 i = 0; i < 0x100; i += 8) if (i != RSP) R64(i) = one_in(3) ? any() : word();
    const u64 o = object(), other = object(); R64(RCX) = o; R64(RDX) = other; R64(R8_) = one_in(9) ? 0 : object();
    M64(R64(RSP)) = one_in(4) ? any() : one_in(3) ? B + GUEST_IMAGE_SIZE - below(2) : B + below(0x1000000);
    for (int i = 0; i < 12; ++i) M64(o + 8 * below(64)) = word();
    auto global = [](u32 at) { return B + at; }; M32(global(0x1c81e58)) = below(4); M32(global(0x1c2b0e0)) = few(); M8(global(0x1c2b10d)) = (u8)below(2); M32(global(0x1c56e14)) = few(); M32(global(0x1c81bf4)) = one_in(30) ? ~0u : few(); for (u32 i = 0; i < 3; ++i) M8(global(0x1c81c00 + i)) = (u8)below(2);
    M64(global(0x1cb0220)) = one_in(2) ? 0 : any(); M64(global(0x1c15b80)) = one_in(6) ? 0 : object(); M32(global(0x1f0e120)) = few();
    switch (rva) {
    case 0x27ea60: M32(o) = few(); M32(o + 0x38) = few(); R64(RDX) = one_in(3) ? 7 : below(9); if (one_in(2)) R64(R8_) = 0x34; break;
    case 0xaa50a0: case 0x2569a0: if (one_in(2)) R64(RCX) = one_in(2) ? 920 : 949; break;
    case 0x1052320: M64(o + 0x50) = other; M64(other) = object(); break;
    case 0x24f9a0: if (!one_in(4)) M64(R64(RSP)) = B + 0xaac46d; break;
    case 0xaac2f0: M64(global(0x1c7bd08)) = one_in(9) ? 0 : o; M32(o + 0x110) = one_in(2) ? 5 : few(); M32(o + 0x18) = few(); M32(o + 0x1c) = few(); M32(o + 0xc4) = one_in(9) ? ~0u : below(300); M64(global(0x1f0b5f8)) = one_in(9) ? 0 : one_in(9) ? ~0ull - below(9000) : one_in(9) ? 0x1000 : (u64)pool; break;
    case 0x822220: M32(o + 0x84) = one_in(2) ? 5 + below(4) : few(); M32(o + 0x80) = few(); for (u32 a : {0x1c55360u, 0x1c55364u, 0x1c5533cu}) M32(global(a)) = below(2); break;
    case 0xd6ec20: M32(o + 8) = one_in(2) ? 3 : few(); for (u32 i = 0; i < 9; ++i) M64(o + 0x20 + 16 * i) = one_in(3) ? 0 : (u64)pool + 256 * (i + (one_in(9) ? 9 : 0)); break;
    case 0x17c060: { const u64 name = object() + below(32); memcpy((void *)name, one_in(4) ? "ADV_CMM" : "ADV_CMN", 7); M64(other) = name; M64(other + 8) = name + (one_in(4) ? below(20) : 7); if (one_in(20)) M64(other + 8) = name - 7; break; }
    case 0x887880: case 0x879c10: case 0x88b8b0: M32(o + 0x80) = few(); M32(o + 0xb8) = few(); break;
    case 0x88d660: M32(o + 0x20) = few(); break;
    case 0x8a2f50: M32(o + 0x4210) = few(); M8(o + 0xbb4c) = (u8)below(2); break;
    case 0xdda690: M64(o + 0xf0) = one_in(4) ? 0 : other; M32(o + 0x80) = few(); M32(other) = few(); break;
    case 0xdda3a0: { answers[0] = one_in(9) ? 0 : any() | 1; const u64 player = object(); answers[1] = one_in(9) ? 0 : player; for (u32 at : {0x388u, 0x398u}) { const u64 map = object(); M64(player + at) = one_in(5) ? 0 : map; M64(player + at + 8) = below(4); } for (u32 at : {0x388u, 0x398u}) if (const u64 map = M64(player + at)) M64(map) = object(); break; }
    case 0xb10d40: case 0xb065f0: case 0xb03590: M32(B + 0x1c90c60 + 0x88) = (u32)any(); M32(B + 0x1c90c60 + 0xa8) = few(); if (!one_in(4)) R64(RCX) = B + 0x1c90c60; break;
    case 0x284960: { static const char *NAMES[] = {"NET_MGR_START", "NET_MGR_", "NET_MGR_LONGER_THAN_32_BYTES_IS_CUT", "NET_MGRX", "OTHER", "NET_MGR_\xe9t\xe9"}; char t[48]; snprintf(t, sizeof t, "%s", NAMES[below(6)]); if (one_in(3)) snprintf(t, sizeof t, "NET_MGR_T%u", below(70)); const u64 at = one_in(6) ? (other | 0xf0) : other; memcpy((void *)at, t, sizeof t); R64(RDX) = one_in(20) ? 0 : at; break; }
    case 0xd37330: string_of(o); string_of(o + 0x20); if (one_in(20)) R64(RCX) = 0; break;
    case 0xd32e40: case 0xd327e0: for (u32 r : {(u32)RCX, (u32)RDX, (u32)R8_}) if (R64(r)) { R64(r) += below(200); text(R64(r)); } if (one_in(12)) R64(below(2) ? RCX : RDX) = one_in(2) ? 0 : 0x1234; break;
    case 0x2869b0: { u64 at = M64(global(0x1c15b80)); const u64 first = at; if (!at) break; for (int i = 0; i < 30; ++i) { const u64 next = one_in(25) ? 0 : one_in(25) ? first : one_in(40) ? 0x77 : object(); M64(at) = next; M64(at + 48) = one_in(9) ? 0 : one_in(9) ? any() : object(); if (!one_in(3)) for (u32 k = 0; k < 32; ++k) M8(at + 16 + k) = (u8)(one_in(20) ? any() : k > 9 + below(20) ? 0 : 'A' + below(26)); if (one_in(3)) { const u64 range = object() + below(100); const u32 w = 7 + below(6), n = 1 + below(70); for (u32 k = 0; k < n; ++k) M8(range + k) = (u8)(one_in(90) ? 7 : ' ' + below(95)); M64(at + 8 * w) = range; M64(at + 8 * w + 8) = range + n; } if (next < 0x1000 || next == first) break; at = next; } break; }
    }
}
static void fault(u64 scenario, u32 rva, const char *what, const std::string &a = "", const std::string &b = "") { if (++differences <= 12) printf("scenario %llu, function %x: %s\n  C++  %s\n  Rust %s\n", scenario, rva, what, a.c_str(), b.c_str()); }
static bool enter(u64 n, u32 rva, fgo_watch **both, u8 *kept) {
    const u32 main = !one_in(8); const cpu_t regs = cpu; cpu_t end[2]; u32 result[2]; const bool look = one_in(200); if (look) memcpy(kept, pool, POOL); ++steps;
    for (int i = 0; i < 2; ++i) { cpu = regs; now = &notes[i]; now->clear(); result[i] = i ? fgo_watch_enter(both[i], s, rva, main) : old_enter(both[i], s, rva, main); end[i] = cpu; }
    begun += result[0];
    for (size_t i = 0; i < notes[0].size() || i < notes[1].size(); ++i) { const std::string a = i < notes[0].size() ? notes[0][i] : "", b = i < notes[1].size() ? notes[1][i] : ""; if (a != b) { fault(n, rva, "other notes", a, b); return false; } }
    if (result[0] != result[1]) { fault(n, rva, "other answer"); return false; }
    if (memcmp(&facts[0], &facts[1], sizeof facts[0])) { size_t k = 0; while (((u32 *)&facts[0])[k] == ((u32 *)&facts[1])[k]) ++k; fault(n, rva, "facts", std::to_string(k) + ": " + std::to_string(((u32 *)&facts[0])[k]), std::to_string(((u32 *)&facts[1])[k])); return false; }
    if (memcmp(end[0].r, end[1].r, sizeof cpu.r) || (look && memcmp(kept, pool, POOL))) { fault(n, rva, "registers or memory were changed"); return false; }
    return true;
}
static void scenario(u64 n) {
    state = n * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); memset(&cpu, 0, sizeof cpu); memset(facts, 0, sizeof facts); pass_number = below(9000);
    for (u32 at = 0; at < POOL; at += 8) M64(pool + at) = word(); for (bool &h : hole) h = one_in(25); for (u32 i = 0; i < 7 * 56; i += 4) M32(B + 0x13148d0 + i) = below(60);
    HOST.portable = !one_in(6); HOST.arcade = !one_in(6); fgo_watch *both[2]; HOST.facts = &facts[0]; both[0] = old_create(&HOST); HOST.facts = &facts[1]; both[1] = fgo_watch_create(&HOST);
    static u8 kept[POOL]; bool same = true; const u32 favourite = KNOWN[below(sizeof KNOWN / 4)]; const u32 count = n % 40 ? 700 : 9000;
    for (u32 step = 0; step < count && same; ++step) {
        pass_number += below(3); R64(RSP) = (u64)pool + POOL - 0x100;
        const u32 rva = one_in(3) ? favourite : KNOWN[below(one_in(3) ? sizeof KNOWN / 4 : 35)]; prepare(rva); same = enter(n, one_in(200) ? rva + 1 : rva, both, kept);
        if (one_in(60)) { for (auto &f : facts) f.startupArmedAtPass = 0; } /* the host has a hand in them too */
    }
    old_destroy(both[0]); fgo_watch_destroy(both[1]);
}
int main(int argc, char **argv) {
    const u64 first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 0) : 6000;
    if (VirtualAlloc((void *)B, GUEST_IMAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)B) { puts("FAIL no room for the image"); return 1; }
    pool = (u8 *)VirtualAlloc(nullptr, POOL, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (u64 n = first; n < first + count && differences < 12; ++n) scenario(n);
    printf("%llu functions entered, %llu lines, %llu scenes, %llu shutdowns, %llu reads refused, %zu kinds of lines\n", steps, lines / 2, scenes / 2, begun, refused / 2, said.size());
    if (argc > 3) for (auto &f : said) puts(f.c_str());
    if (said.size() < 40 || lines < 100000 || scenes < 10000 || begun < 100 || refused < 10000) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
