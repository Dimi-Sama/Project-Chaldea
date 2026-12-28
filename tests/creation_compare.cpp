/* A new Master from the PC's creation screen, and the way back to its menu: guest_creation.inc against the Rust version
 * (src/runtime-rs/src/guest/creation.rs). No game data: a made-up image with the few states that the two look at. Both live the
 * same passes; the answers, the registers, the memory and everything they asked of the host must be the same. */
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
static std::set<const char *> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_creation_create old_create
#define fgo_creation_destroy old_destroy
#define fgo_creation_start old_start
#define fgo_creation_stop old_stop
#define fgo_creation_reset old_reset
#define fgo_creation_check old_check
#define fgo_creation_call old_call
#define fgo_creation_can_leave old_can_leave
#define fgo_creation_leave old_leave
#define fgo_creation_pass old_pass
#define vsnprintf say
#include "guest_creation.inc"
#undef vsnprintf
#undef fgo_creation_create
#undef fgo_creation_destroy
#undef fgo_creation_start
#undef fgo_creation_stop
#undef fgo_creation_reset
#undef fgo_creation_check
#undef fgo_creation_call
#undef fgo_creation_can_leave
#undef fgo_creation_leave
#undef fgo_creation_pass
extern "C" {
fgo_creation *fgo_creation_create(const fgo_creation_host *);
void fgo_creation_destroy(fgo_creation *);
void fgo_creation_start(fgo_creation *, const char *, uint32_t);
void fgo_creation_stop(fgo_creation *);
void fgo_creation_reset(fgo_creation *);
void fgo_creation_check(fgo_creation *, const char *);
uint32_t fgo_creation_call(fgo_creation *, void *, uint32_t);
uint32_t fgo_creation_can_leave(fgo_creation *);
void fgo_creation_leave(fgo_creation *);
void fgo_creation_pass(fgo_creation *, void *);
}
static const u64 B = GUEST_IMAGE_BASE;
static uint64_t state, differences, answered, steps, presses;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }

/* the game's memory: the pages with the card window, the End Game button, the windows, and one for objects and the stack */
static const u32 PAGES[] = {0x1c3c000, 0x1c54000, 0x1c57000, 0x1c58000}; static u8 *more;
static const size_t PAGE = 0x1000, ALL = 5 * PAGE;
static u8 *page(int i) { return i < 4 ? (u8 *)(B + PAGES[i]) : more; }
static void keep(u8 *to) { for (int i = 0; i < 5; ++i) memcpy(to + PAGE * i, page(i), PAGE); }
static void put_back(const u8 *from) { for (int i = 0; i < 5; ++i) memcpy(page(i), from + PAGE * i, PAGE); }

static std::vector<std::string> notes[2], *now; static u32 pass_number, menu_phase, mode[2], mode_known, refusal; static u64 entry; static bool cannot_read;
static void note(const char *format, ...) { char t[1200]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); now->push_back(t); }
static uint64_t guest_call(void *, uint64_t rva, const uint64_t *a, uint32_t count) { /* a text of the caller's is noted by what it holds: its place may differ */
    if (rva == 0x70fe0) { const std::string text((const char *)a[1], a[2]); note("assign \"%s\" %llu %u, was %llu %llu %u", text.c_str(), a[2], count, M64(a[0] + 0x10), M64(a[0] + 0x18), M8(a[0])); M64(a[0] + 0x10) = a[2]; if (a[2] > 15) { M64(a[0] + 0x18) = 31; M64(a[0]) = 77; } else memcpy((void *)a[0], text.c_str(), a[2] + 1); return 1; }
    if (rva == 0x70920) { note("free %llu %u", M64(a[0] + 0x18), count); M64(a[0] + 0x18) = 15; return 0; }
    note("check %llx %u, %llu", rva, count, M64(a[0] + 0x10)); if (refusal & 8) M64(a[0] + 0x18) = 15; /* it freed the text itself */ return 0x700 | ((rva == 0xa6f460 ? refusal & 1 : rva == 0xa71c80 ? refusal & 2 : refusal & 4) ? 1 : 0);
}
static const fgo_creation_host HOST = {
    guest_call, [](const char *text) { note("%s", text); }, [] { return pass_number; },
    [](uint64_t at, void *to, uint32_t bytes) -> uint32_t { note("read %llx %u", at, bytes); if (cannot_read && (at & 0xf) != 0) return 1; memcpy(to, (void *)at, bytes); return 0; },
    [](uint32_t *out) -> uint32_t { if (!mode_known) return 1; out[0] = mode[0]; out[1] = mode[1]; return 0; },
    [](uint32_t kind, uint16_t x, uint16_t y) { ++presses; note("pointer %u %u %u", kind, x, y); }, [] { return menu_phase; }, [] { note("ready"); }, [](uint32_t problem) { note("checked %u", problem); }, &entry};

static cpu_t cpu; static cpu_t *const s = &cpu; static fgo_creation *both_of[2];
static void fault(u64 scenario, const char *what, const std::string &a = "", const std::string &b = "") { if (++differences <= 12) printf("scenario %llu: %s\n  C++  %s\n  Rust %s\n", scenario, what, a.c_str(), b.c_str()); }
template <class Act> static bool both(u64 n, const char *name, Act act) {
    static u8 before[ALL], after[2][ALL]; keep(before); const cpu_t regs = cpu; cpu_t end[2]; u32 result[2]; ++steps;
    for (int i = 0; i < 2; ++i) { if (i) put_back(before); cpu = regs; now = &notes[i]; now->clear(); result[i] = act(i, both_of[i]); end[i] = cpu; keep(after[i]); }
    for (size_t i = 0; i < notes[0].size() || i < notes[1].size(); ++i) { const std::string a = i < notes[0].size() ? notes[0][i] : "", b = i < notes[1].size() ? notes[1][i] : ""; if (a != b) { fault(n, name, a, b); return false; } }
    if (result[0] != result[1]) { fault(n, name, std::to_string(result[0]), std::to_string(result[1])); return false; }
    if (memcmp(end[0].r, end[1].r, sizeof cpu.r) || memcmp(after[0], after[1], ALL)) { fault(n, name, "other registers or memory"); return false; }
    answered += result[0]; return true;
}
static void rectangle(u64 button) { /* of a button: mostly on the screen */
    float r[4] = {(float)below(1700), (float)below(1000), 0, 0}; r[2] = r[0] + 1 + (float)below(200); r[3] = r[1] + 1 + (float)below(70); if (one_in(3)) r[0] += 0.37f; if (one_in(9)) r[below(4)] = -1; if (one_in(9)) r[2] = r[0]; if (one_in(12)) r[3] = 1079.5f; if (one_in(12)) memset(r, 0, sizeof r); if (one_in(12)) { r[2] = 1919; r[3] = 1079; }
    memcpy((void *)(button + 0x10), r, 8); memcpy((void *)(button + 0x1c), r + 2, 8);
}
static void scenario(u64 n) {
    state = n * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); for (int i = 0; i < 5; ++i) memset(page(i), 0, PAGE); memset(&cpu, 0, sizeof cpu); pass_number = below(9000); entry = 0; cannot_read = false; menu_phase = 0;
    both_of[0] = old_create(&HOST); both_of[1] = fgo_creation_create(&HOST); const u64 buttons = (u64)more, object = (u64)more + 0x200, text = (u64)more + 0x400;
    static const char *NAMES[] = {"Ritsuka", "", "Gudao", "A name of 36 bytes, no more, no less", "This one is longer than any name can be: it is cut", "\xe8\x97\xa4\xe4\xb8\xb8 \xe7\xab\x8b\xe9\xa6\x99", " ", "exactly15 bytes", "exactly 16 bytes"};
    bool same = true;
    for (int step = 0; step < (n % 100 ? 400 : 4000) && same; ++step) {
        ++pass_number; if (one_in(40)) pass_number += below(70);
        if (one_in(6)) entry = one_in(4) ? 0 : object; M32(object + 0x80) = one_in(3) ? below(12) : 9; menu_phase = one_in(20) ? ~0u : below(4); mode_known = !one_in(12); mode[0] = one_in(12) ? below(4) : 2; mode[1] = one_in(12) ? below(9) : 7; refusal = one_in(2) ? 0 : below(16); cannot_read = one_in(12);
        const u64 give_up = B + 0x1c541c0, windows = B + 0x1c3cd60, window = B + 0x1c57ab0;
        M32(give_up + 0x80) = one_in(9) ? below(5) : 2; M8(give_up + 0xf0) = (u8)one_in(12); M32(give_up + 0x88) = below(4); M32(give_up + 0x84) = one_in(9) ? below(4) : M32(give_up + 0x88); M64(windows + 0x90) = one_in(12) ? 0x1234 : 0; M64(windows + 0xe0) = 0x5000; M64(windows + 0xe8) = one_in(12) ? 0x5010 : 0x5000; M64(give_up + 0xc0) = one_in(12) ? 0 : buttons; M32(give_up + 0xc0 + 0x18) = one_in(12) ? 0 : one_in(12) ? ~0u : 1;
        M32(B + 0x1c585e0 + 0x80) = one_in(3) ? 0x1f : one_in(3) ? 0x20 : one_in(5) ? below(40) : 0xc; M32(window + 0xe0) = one_in(12) ? 5 : 6; M32(window + 0xe4) = one_in(9) ? below(3) : ~0u; M32(window + 0x80) = one_in(9) ? 0x13 : 0x14; M64(window + 0xb0) = one_in(12) ? 0 : buttons; M32(window + 0xb0 + 0x18) = one_in(12) ? below(2) : 2 + below(2); rectangle(buttons); rectangle(buttons + 0x78);
        const u32 what = below(100);
        if (what < 45) same = both(n, "pass", [](int i, fgo_creation *c) { i ? fgo_creation_pass(c, s) : old_pass(c, s); return 0u; });
        else if (what < 85) {
            static const u32 F[] = {0x4e2b10, 0x4e2280, 0x88c270, 0x88d350, 0x884880, 0x88beb0, 0x88beb1}; const u32 f = F[below(one_in(9) ? 7 : 6)]; const bool read = f < 0x500000; if (read) M32(B + 0x1c585e0 + 0x80) = one_in(6) ? 0xc : f == 0x4e2b10 ? 0x1f : 0x20;
            for (u32 i = 0; i < 0x80; i += 8) R64(i) = any(); R64(RSP) = (u64)more + 0xe00; const u32 from = read ? 0x887880 : 0x88b8b0, bytes = read ? 0x1990 : 0x4c8; M64(R64(RSP)) = B + from + (one_in(9) ? (one_in(2) ? bytes : 0u - 1u) : below(bytes)) - (one_in(30) ? B : 0) * 0; R64(RCX) = text; M32(text) = one_in(9) ? 3 : 0x1a; R64(RDX) = text + 0x40; memset((void *)(text + 0x40), 0x66, 0x40); M64(text + 0x40 + 0x18) = one_in(2) ? 15 : 31;
            same = both(n, "function", [&](int i, fgo_creation *c) { return i ? fgo_creation_call(c, s, f) : old_call(c, s, f); });
        }
        else if (what < 88) { const char *name = NAMES[below(9)]; const u32 look = below(2); same = both(n, "start", [&](int i, fgo_creation *c) { i ? fgo_creation_start(c, name, look) : old_start(c, name, look); return 0u; }); }
        else if (what < 92) { const char *name = one_in(9) ? nullptr : NAMES[below(9)]; same = both(n, "check", [&](int i, fgo_creation *c) { i ? fgo_creation_check(c, name) : old_check(c, name); return 0u; }); }
        else if (what < 95) same = both(n, "leave", [](int i, fgo_creation *c) { i ? fgo_creation_leave(c) : old_leave(c); return 0u; });
        else if (what < 98) same = both(n, "can leave", [](int i, fgo_creation *c) { return i ? fgo_creation_can_leave(c) : old_can_leave(c); });
        else if (one_in(3)) same = both(n, "stop", [](int i, fgo_creation *c) { i ? fgo_creation_stop(c) : old_stop(c); return 0u; });
        else if (one_in(3)) same = both(n, "reset", [](int i, fgo_creation *c) { i ? fgo_creation_reset(c) : old_reset(c); return 0u; });
    }
    old_destroy(both_of[0]); fgo_creation_destroy(both_of[1]);
}
int main() {
    if (VirtualAlloc((void *)B, GUEST_IMAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)B) { puts("FAIL no room for the image"); return 1; }
    more = (u8 *)VirtualAlloc(nullptr, PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (u64 n = 1; n <= 2000 && differences < 12; ++n) scenario(n);
    printf("%llu steps, %llu answered, %llu events of the pointer, %zu kinds of lines\n", steps, answered, presses, said.size());
    if (said.size() < 12 || answered < 50000 || presses < 50000) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
