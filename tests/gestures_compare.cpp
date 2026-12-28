/* What touches the screen in the player's place: guest_gestures.inc against the Rust version (src/runtime-rs/src/guest/
 * gestures.rs). No game data: a made-up image whose screens open, wait and close as the game's do. Both live the same passes;
 * the touches, the lines of the log and everything else they ask of the host must be the same. */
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
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20 };
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_gestures_create old_create
#define fgo_gestures_destroy old_destroy
#define fgo_gestures_reset old_reset
#define fgo_gestures_end old_end
#define fgo_gestures_mode old_mode
#define fgo_gestures_enter old_enter
#define fgo_gestures_pass old_pass
#define fgo_gestures_script old_script
#define fgo_gestures_get old_get
#define fgo_gestures_receipt old_receipt
#define vsnprintf say
#include "guest_gestures.inc"
#undef vsnprintf
#undef fgo_gestures_create
#undef fgo_gestures_destroy
#undef fgo_gestures_reset
#undef fgo_gestures_end
#undef fgo_gestures_mode
#undef fgo_gestures_enter
#undef fgo_gestures_pass
#undef fgo_gestures_script
#undef fgo_gestures_get
#undef fgo_gestures_receipt
extern "C" {
fgo_gestures *fgo_gestures_create(const fgo_gestures_host *);
void fgo_gestures_destroy(fgo_gestures *);
void fgo_gestures_reset(fgo_gestures *);
void fgo_gestures_end(fgo_gestures *);
void fgo_gestures_mode(fgo_gestures *, uint32_t, uint32_t);
void fgo_gestures_enter(fgo_gestures *, void *, uint32_t);
void fgo_gestures_pass(fgo_gestures *, const fgo_gestures_now *);
void fgo_gestures_script(fgo_gestures *);
void fgo_gestures_get(const fgo_gestures *, fgo_gestures_facts *);
uint32_t fgo_gestures_receipt(const fgo_gestures *, char *, uint32_t);
}
static const u64 B = GUEST_IMAGE_BASE;
static uint64_t state, differences, passes, lines, touches, calls;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static float real(float a, float b) { return a + (b - a) * (float)below(1000001) / 1e6f; }
static void put(u64 at, float f) { memcpy((void *)at, &f, 4); }
static u8 *pool; static const u32 POOL = 0x40000; static u64 hole; /* a page of the pool that cannot be read now, or 0 */
static u64 object(u32 i) { return (u64)pool + 0x4000 * i; }
static std::vector<std::string> notes[2]; static int who; static u32 pass_number, shown; static uint64_t card; static u32 game[3]; static bool game_known;
static void note(const char *format, ...) { char t[2400]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); notes[who].push_back(t); }
static fgo_gestures_host HOST = {
    [](const char *text) { note("%s", text); lines += !who; }, []() -> uint32_t { return pass_number; },
    [](uint64_t at, void *to, uint32_t bytes) -> uint32_t {
        const bool good = (at - (u64)pool < POOL && at + bytes <= (u64)pool + POOL && !(hole && at < hole + 0x1000 && at + bytes > hole)) || (at - B < GUEST_IMAGE_SIZE && at - B + bytes <= GUEST_IMAGE_SIZE);
        if (good) memcpy(to, (void *)at, bytes); return good; },
    [](uint32_t kind, uint32_t x, uint32_t y) { note("touch %u %u %u", kind, x, y); touches += !who; },
    [](uint32_t stride, uint32_t burst, uint32_t replace) { note("captures %u %u %u", stride, burst, replace); }, []() -> uint64_t { return 7ull * pass_number; }, []() -> uint32_t { return shown % 3 == 0; },
    [](uint32_t *out) -> uint32_t { memcpy(out, game, sizeof game); return game_known; }, &card, 0};
static cpu_t cpu; static cpu_t *const s = &cpu; static fgo_gestures *both[2];
template <class F> static bool same(const char *what, u64 round, F call) {
    const cpu_t regs = cpu; ++calls;
    for (who = 0; who < 2; ++who) { cpu = regs; notes[who].clear(); call(who); if (memcmp(cpu.r, regs.r, sizeof cpu.r)) note("registers were changed"); }
    cpu = regs; if (notes[0] == notes[1]) return true;
    ++differences; printf("round %llu, pass %u, %s\n", round, pass_number, what); for (int i = 0; i < 2; ++i) for (auto &t : notes[i]) printf("  %s %s\n", i ? "Rust" : "C++ ", t.c_str());
    return false;
}
/* a button's corners at +0x10 and +0x1c */
static void button(u64 at) { const bool bad = one_in(8); const float x = real(0, 1700), y = real(0, 1000); put(at + 0x10, bad && one_in(2) ? -1 : x); put(at + 0x14, y); put(at + 0x1c, bad ? real(1000, 3000) : x + real(1, 200)); put(at + 0x20, y + (bad && one_in(2) ? 0 : real(1, 70))); }
static void text(u64 at, u64 behind) { /* the game's std::string */
    const u32 n = one_in(30) ? 64 + below(9) : below(3) ? below(16) : below(60); const bool far_text = n > 15 || one_in(4); const u64 data = far_text ? behind : at; if (n < 64) for (u32 i = 0; i < n; ++i) M8(data + i) = (u8)('a' + below(26));
    if (far_text) M64(at) = one_in(12) ? 0x33 : behind; M64(at + 0x10) = n; M64(at + 0x18) = far_text ? 16 + n : 15; }
/* animation sets: a table of eight, the sets, their scenes and names */
static void sets() { const u64 table = object(8), scenes = object(9), names = object(10); M64(B + 0x1bf4f58) = one_in(20) ? 0x99 : table; M64(B + 0x1bf4f60) = below(9);
    for (u32 i = 0; i < 8; ++i) { const u64 set = table + 0x400 + 0x100 * i; M64(table + i * 0x18 + 0x10) = one_in(6) ? 0 : one_in(20) ? 0x77 : set; M8(set + 0x10) = (u8)below(2); M32(set + 0x14) = below(9) - 2; M64(set + 0x20) = one_in(9) ? 0 : scenes + 0x600 * (i % 8); M32(set + 0x28) = one_in(9) ? ~0u : below(10);
        for (u32 k = 0; k < 10; ++k) { const u64 r = scenes + 0x600 * i + k * 0x90 + 0x80, name = names + 0x40 * (i * 10 + k); const u32 n = one_in(3) ? 17 : below(44); if (one_in(3)) memcpy((void *)name, "sel_aimeinfo_mainsel_aimeinfo_main_and_more", 44); else for (u32 c = 0; c < 44; ++c) M8(name + c) = (u8)('a' + below(26)); M64(r) = one_in(20) ? 0 : name; M64(r + 8) = one_in(20) ? name - 1 : name + n; } } }
static void scenario(u64 round) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); memset(&cpu, 0, sizeof cpu); memset(pool, 0, POOL); hole = 0; card = 0; pass_number = 1 + below(9000); shown = below(9); game_known = true; memset(game, 0, sizeof game);
    const u64 reader = B + 0x1c585e0, windows = B + 0x1c3cd60, gender = B + 0x1c58920; for (u64 a : {reader, windows, gender, B + 0x1c58700, B + 0x1c57bb0, B + 0x1c3d450}) memset((void *)a, 0, 0x140); M32(gender + 0x1320) = 0; M8(gender + 0x390) = M8(gender + 0x690) = 0; M64(B + 0x1f12d98) = 0;
    const u32 kind = (u32)(round % 6); HOST.tests = kind == 0 ? 2 : kind == 1 ? 4 : kind == 2 ? 8 : kind == 3 ? 1 : kind == 4 ? 0 : below(16);
    _putenv_s("FGO_PORTABLE_OWNED_GP_OPTION", one_in(3) ? "" : one_in(2) ? "1" : one_in(2) ? "2" : "12"); std::string script;
    if (!one_in(3)) for (u32 i = 0, n = 1 + below(5); i < n; ++i) { char t[120], *e = t; if (one_in(3)) e += sprintf(e, one_in(25) ? "@%u+%u+" : "@%u.%u+", one_in(6) ? 100 : 1 + below(3), below(4)); e += sprintf(e, one_in(3) ? "%.2f" : "%.0f", real(0, 6)); e += sprintf(e, one_in(30) ? ":%u" : ":%u:%u", below(one_in(30) ? 2500 : 1920), below(one_in(30) ? 1500 : 1080));
        if (one_in(3)) e += sprintf(e, one_in(25) ? ":%u" : ":%u:%u", below(1920), below(1080)); script += t; if (i + 1 < n || one_in(9)) script += one_in(40) ? ";" : one_in(20) ? ", " : ","; }
    _putenv_s("FGO_PORTABLE_OWNED_TAPS", script.c_str()); both[0] = old_create(&HOST); both[1] = fgo_gestures_create(&HOST);
    const u64 task = object(0), selector = object(1), gp = object(2), window = object(3), summon = object(4), player = object(5) + 0xe10, handle = object(6), entry = object(7), area = object(11); bool good = true;
    text(player + 0x10, object(12)); for (u32 i = 0; i < 3; ++i) text(player + 0x50 + 0x20 * i, object(12) + 0x100 * (i + 1)); text(player + 0x2d8, object(12) + 0x400); sets(); M64(task + 0x138) = object(5); u32 since = 0, step = 0;
    const u32 count = kind == 0 ? 6000 : 1500; u32 gp_since = 0;
    auto enter = [&](u32 rva, u64 rcx) { R64(RCX) = rcx; return same("a function", round, [&](int i) { i ? fgo_gestures_enter(both[1], s, rva) : old_enter(both[0], s, rva); }); };
    for (u32 k = 0; k < count && good; ++k, ++since) {
        pass_number += one_in(300) ? 0 : 1; ++shown; ++passes; if (one_in(200)) hole = one_in(2) ? 0 : (u64)pool + 0x1000 * below(POOL / 0x1000); if (one_in(25)) hole = 0;
        fgo_gestures_now now = {!one_in(20), HOST.tests & 4 || kind == 4 || one_in(9), k % 700 > 100 && !one_in(9)};
        /* the title */ if (one_in(60)) { game[0] = below(3); game[1] = 4 + below(4); game[2] = below(3); game_known = !one_in(9); } if (one_in(90)) { const u32 m = one_in(6) ? 100 : 1 + below(3), u = below(4); good = same("a mode", round, [&](int i) { i ? fgo_gestures_mode(both[1], m, u) : old_mode(both[0], m, u); }); }
        /* the registration: each screen opens once the one before was answered, or by itself */
        if (HOST.tests & 2) { if (since > 150 + 400 * (step == 0) && one_in(150)) { since = 0; ++step; } if (step > 9) step = below(3) ? 9 : 4;
            M32(reader + 0x80) = step == 0 ? 0x20 : step < 3 ? 0xc : 2; card = step < 2 ? 0 : (u64)object(13); M32(object(13) + 0x80) = step < 3 ? 5 : step < 6 ? 6 : step < 9 ? 8 : 9; M32(gender + 0x80) = step == 5 || one_in(30) ? 2 : 3;
            const bool open = step == 4 || step == 7 || step == 8 || (step == 5 && k & 512); M64(windows + 0x90) = open ? window : 0; if (one_in(300)) M32(window + 0x318) = one_in(4) ? 0xb : 0xc; M64(window + 0x610) = one_in(400) ? 0 : entry; M32(window + 0x628) = 2; if (one_in(100)) M8(entry + 0x50 + 0x78 * below(2) + below(2)) = (u8)below(2); if (one_in(150)) M32(gender + (one_in(2) ? 0x94 : 0x1320)) = below(3); M32(B + 0x1c58700 + 0x84) = pass_number; M32(window + 0xe08) = pass_number; if (one_in(300)) M32(window + 0x640) = below(30); if (one_in(300)) M8(B + 0x1f15ef2) = (u8)below(3);
            /* what only the report looks at */
            if (one_in(120)) { const u64 seen[] = {windows + 0x80, windows + 0x9c, gender + 0x390, gender + 0x690, B + 0x1c58700 + 0x80, B + 0x1c58700 + 0x88, B + 0x1c58700 + 0x110, B + 0x1c58700 + 0x111, B + 0x1c57bb0 + 0x80, window + 0x68b, window + 0xe10}; M8(seen[below(11)]) = (u8)below(7); } }
        /* the returning player's dialog */
        if (good && (now.returning || HOST.tests & 4)) { if (one_in(k % 400 < 200 ? 20 : 200)) { M32(task + 0x80) = one_in(8) ? 0x28 : below(9) ? 0x14 : below(40); M32(task + 0x84) = below(3) == 1; }
            if (one_in(100)) { M64(task + 0x88) = one_in(9) ? 0 : entry + 0x1000; M32(task + 0xa0) = one_in(9) ? 3 : 2; button(entry + 0x1000); M64(entry + 0x1000 + 0) = 0; } M32(task + 0x88 + 0x18) = M32(task + 0xa0); if (one_in(15)) M8(entry + 0x1000 + 0x50 + 0x78 * below(2)) = (u8)below(3);
            for (u64 t : {B + 0x1c58700, B + 0x1c3d450}) if (one_in(60)) M32(t + (one_in(2) ? 0x18 : one_in(2) ? 0x1c : one_in(2) ? 0x68 : 0x84)) = below(4); if (one_in(50)) M8(object(5) + 0x1108) = (u8)below(7);
            if (one_in(40)) { M64(player) = one_in(4) ? 0 : handle; M32(handle) = below(4); M32(handle + 0x14) = one_in(5) ? ~0u : below(9); M64(handle + 0x28) = any(); for (u32 o : {0x30u, 0x34u, 0x78u, 0x8cu}) put(handle + o, real(-3, 90)); M32(handle + 0x38) = (u32)any(); M8(player + 0x2fa) = (u8)below(3); M8(B + 0x1c15405) = (u8)below(2); M64(task + 0xb8) = one_in(3) ? 0 : handle; for (u32 o = 0; o < 32; o += 4) M32(task + 0x118 + o) = one_in(4) ? ~0u : below(9); }
            good = enter(0x88e3f0, task) && (one_in(2) || enter(0x3bb790, one_in(9) ? entry : task + 0x88)); }
        if (good && one_in(3)) { u32 at = M32(selector + 0x20); if (one_in(30)) M32(selector + 0x20) = at == 3 ? (one_in(4) ? 4 : 8) : one_in(4) ? 0x12 : 3; good = enter(0x88d660, selector); }
        if (good && one_in(40)) good = enter(0x879c10, gp); if (since % 400 == 0) M32(gp + 0x80) = below(3) ? 4 : below(6); M64(gp + 0x1f0) = one_in(300) ? 0 : entry + 0x2000; M32(gp + 0x208) = one_in(200) ? 5 : 6; if (one_in(200)) { M32(gp + 0x90) = below(3); for (u32 i = 0; i < 6; ++i) button(entry + 0x2000 + 0x78 * i); }
        if (good && one_in(2)) { if (one_in(60)) M32(summon + 0x10) = one_in(3) ? 9 : below(11); if (one_in(200)) { M64(B + 0x1f12d98) = one_in(3) ? 0 : summon + 0x100; M64(summon + 0x150) = one_in(3) ? 0 : summon + 0x200; M32(summon + 0x200 + 0xd84) = below(4); M32(summon + 0x200 + 0x1a08) = below(9); M32(B + 0x1f12d70) = below(3); } good = enter(0x8871f0, summon); }
        if (good && one_in(4)) { const u64 a = area + 0x40 * below(120); M64(a) = one_in(2) ? B + 0x1200000 + below(99) : any(); for (u32 o = 0x10; o < 0x28; o += 4) put(a + o, real(0, 1900)); put(area + 0x3f00, real(0, 1919)); put(area + 0x3f04, real(0, 1079)); R64(RDX) = area + 0x3f00; good = enter(0xdd0900, a); }
        if (good) good = same("a pass", round, [&](int i) { i ? fgo_gestures_pass(both[1], &now) : old_pass(both[0], &now); });
        if (good) good = same("the script", round, [&](int i) { i ? fgo_gestures_script(both[1]) : old_script(both[0]); });
        if (good) good = same("the facts", round, [&](int i) { fgo_gestures_facts f = {}; i ? fgo_gestures_get(both[1], &f) : old_get(both[0], &f); note("%u %u %u %u %llx", f.clicked, f.terms_start, f.terms_events, f.terms_done, f.selector); });
        if (good && one_in(50)) good = same("the receipt", round, [&](int i) { char t[1500]; const u32 n = i ? fgo_gestures_receipt(both[1], t, sizeof t) : old_receipt(both[0], t, sizeof t); note("%u %s", n, t); });
        if (one_in(500)) { good = good && same("a new session", round, [&](int i) { i ? fgo_gestures_reset(both[1]) : old_reset(both[0]); }); }
        if (one_in(900)) good = good && same("the session's end", round, [&](int i) { i ? fgo_gestures_end(both[1]) : old_end(both[0]); });
    }
    old_destroy(both[0]); fgo_gestures_destroy(both[1]);
}
int main(int argc, char **argv) {
    const u64 first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 0) : 900;
    if (VirtualAlloc((void *)B, GUEST_IMAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)B) { puts("FAIL no room for the image"); return 1; }
    pool = (u8 *)VirtualAlloc(nullptr, POOL, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (u64 n = first; n < first + count && differences < 6; ++n) scenario(n);
    fgo_gestures_destroy(nullptr); if (argc > 3) for (auto &f : said) puts(f.c_str());
    printf("%llu passes, %llu calls, %llu lines, %llu touches, %zu kinds of lines\n", passes, calls, lines, touches, said.size());
    if (count >= 600 && (said.size() < 37 || lines < 100000 || touches < 80000)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
