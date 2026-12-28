/* The small answers of the system to the game: guest_answers.inc against the Rust ones (src/runtime-rs/src/guest/answers.rs).
 * Each side has its own start of the program, network, virtual LAN and files, all of them real; the window is made up. The same
 * calls with the same registers and memory must leave the same registers, memory, error and log.
 *
 * answers_compare <directory of its own> <first round> <how many> */
#include <cfloat>
#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#ifndef _WIN32
#define _putenv_s(name, value) setenv(name, value, 1)
#endif
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#define fgo_answers_create old_create
#define fgo_answers_destroy old_destroy
#define fgo_answers_quit old_quit
#define fgo_answers_call old_call
#define fgo_answers_copy old_copy
#define fgo_answers_fill old_fill
#include "guest_answers.h"
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88, XMM0_ = 0x1200 };
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define vsnprintf say
#include "guest_answers.inc"
#undef vsnprintf
#undef fgo_answers_create
#undef fgo_answers_destroy
#undef fgo_answers_quit
#undef fgo_answers_call
#undef fgo_answers_copy
#undef fgo_answers_fill
extern "C" {
fgo_answers *fgo_answers_create(const fgo_answers_host *);
void fgo_answers_destroy(fgo_answers *);
void fgo_answers_quit(fgo_answers *);
uint32_t fgo_answers_call(fgo_answers *, uint32_t, void *, uint64_t, const char *);
uint32_t fgo_answers_copy(void *);
uint32_t fgo_answers_fill(void *);
}
namespace fs = std::filesystem;
static uint64_t state, differences, calls, ends[5], answered[FGO_ANSWERS_COUNT];
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static std::string notes; static int who; static u32 starts, owner, closing, broken, callbacks; static uint64_t now_ns; static int32_t socket_error[2]; static std::mutex files_guard;
static void note(const char *format, ...) { char t[5000]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); notes += t; notes += '\n'; }
static const u32 MEMORY = 4096, IMAGE = 0x2039000;
struct Side {
    fgo_answers *answers; fgo_boot_startup *startup; fgo_boot_files *files; fgo_network_state network; fgo_virtual_lan *lan; uint32_t node; uint64_t peeks, quit_at; uint32_t armed, start_state; uint8_t *memory, *image; cpu_t *cpu;
};
static Side sides[2];
static const uint32_t FIELDS[] = {0x1c152cc, 0x1c152c4, 0x1c15a98, 0x1c15a9c, 0x1c15368, 0x1c15364, 0x1c152d8, 0x1c152d4, 0x1cb0a48, 0x1cb0a4c};
static const fgo_answers_host HOST = {[](const char *t) { note("%s", t); }, [](uint64_t) -> uint32_t { return owner; }, []() -> uint32_t { return starts; }, []() -> uint64_t { return now_ns; }, [](uint32_t e) { note("error %u", e); }, []() -> int32_t * { return &socket_error[who]; }, [](uint32_t take) { take ? files_guard.lock() : files_guard.unlock(); note("files %u", take); },
    [](uint32_t pump, fgo_surface_info *i) -> fgo_status { note("window %u", pump); if (broken) return FGO_UNAVAILABLE; i->render_width = 1920 + closing; i->render_height = 1080; i->client_width = 5; i->client_height = 6; i->close_requested = closing; return FGO_OK; }, [](uint32_t *there) -> fgo_status { note("callbacks"); *there = callbacks == 1; return callbacks == 2 ? FGO_INVALID : FGO_OK; }};
static bool begin(u64 round, const fs::path &base) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any();
    const bool lan = one_in(3); const u32 most_peeks = one_in(3) ? 1 + below(40) : 0, most_starts = one_in(3) ? 1 + below(30) : 0, arcade = !one_in(5), legacy = one_in(3), odd = one_in(3); starts = below(20); now_ns = 1000; closing = broken = callbacks = 0;
    static const char *const AA[] = {"1", "native", "on", "true", "0", "yes"}; _putenv_s("FGO_TAA", one_in(3) ? AA[below(6)] : ""); _putenv_s("FGO_AA", one_in(3) ? AA[below(6)] : "");
#ifndef _WIN32
    if (one_in(2)) unsetenv("FGO_TAA");
#endif
    for (who = 0; who < 2; ++who) {
        Side &s = sides[who]; const fs::path root = base / ("side" + std::to_string(who)); for (auto *n : {"data", "state", "cache", "log"}) fs::create_directories(root / n);
        const std::string d = (root / "data").generic_string(), st = (root / "state").generic_string(), c = (root / "cache").generic_string(), l = (root / "log").generic_string();
        fgo_boot_files_desc fd = {}; fd.data_root_utf8 = d.c_str(); fd.state_root_utf8 = st.c_str(); fd.cache_root_utf8 = c.c_str(); fd.log_root_utf8 = l.c_str(); fd.guest_app_root_utf8 = "C:\\Game\\App";
        const char *args[] = {"ago.exe", "-w"}; const fgo_boot_startup_desc sd = {1, FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL, 2, args, 0, nullptr};
        fgo_network_state_desc nd = {}; nd.version = FGO_NETWORK_STATE_VERSION; nd.mode = odd ? FGO_NETWORK_VIRTUAL_CONFIGURED : FGO_NETWORK_OFFLINE; nd.local_title_route = "local";
        if (fgo_boot_files_create(&fd, &s.files) || fgo_boot_startup_create(&sd, &s.startup) || fgo_network_state_configure(&nd, &s.network)) { puts("FAIL set-up"); return false; }
        s.lan = nullptr; s.node = 0; if (lan) { fgo_virtual_lan_desc ld = {}; ld.version = FGO_VIRTUAL_LAN_VERSION; ld.network[0] = 192; ld.network[1] = 168; ld.network[2] = 92; ld.prefix_bits = 24; const uint8_t me[4] = {192, 168, 92, 11}; if (fgo_virtual_lan_create(&ld, &s.lan) || fgo_virtual_lan_node_add(s.lan, me, &s.node)) { puts("FAIL LAN"); return false; } }
        s.peeks = 0; s.quit_at = 0; s.armed = 0; s.start_state = 0; socket_error[who] = 0;
        fgo_answers_host h = HOST; h.startup = s.startup; h.files = s.files; h.network = &s.network; h.lan = s.lan; h.lan_node = s.node; h.arcade = arcade; h.legacy = legacy; h.peeks = &s.peeks; h.armed_at = &s.armed; h.start_state = &s.start_state; h.quit_at = &s.quit_at; h.most_peeks = most_peeks; h.most_start_passes = most_starts; h.image = (u64)s.image; h.image_bytes = IMAGE;
        s.answers = who ? fgo_answers_create(&h) : old_create(&h);
    }
    return true;
}
static void end() { for (who = 0; who < 2; ++who) { Side &s = sides[who]; who ? fgo_answers_destroy(s.answers) : old_destroy(s.answers); fgo_boot_startup_destroy(s.startup); fgo_boot_files_destroy(s.files); if (s.lan) { uint32_t left; fgo_virtual_lan_destroy(s.lan, &left); } } }
static u64 odd_real() { switch (below(12)) { case 0: return 0; case 1: return 1ull << 63; case 2: return 0x7ff0000000000000ull; case 3: return 0xfff0000000000000ull; case 4: return 0x7ff8000000000001ull; case 5: return any() & 0xfffffffffffff; case 6: { double v = (double)below(1000); u64 b; memcpy(&b, &v, 8); return b; } case 7: { double v = -(double)below(100000) / 64; u64 b; memcpy(&b, &v, 8); return b; } default: return any() << 57 ^ any(); } }
static u32 odd_float() { switch (below(12)) { case 0: return 0; case 1: return 1u << 31; case 2: return 0x7f800000; case 3: return 0xff800000; case 4: return 0x7fc00001; case 5: return below(1u << 23); case 6: { float v = -(float)below(9000) / 16; u32 b; memcpy(&b, &v, 4); return b; } default: return (u32)any(); } }
static bool one(u64 round, u32 step) {
    /* the registers are made for the first side; what points into its memory is moved for the other */
    static uint8_t start[MEMORY]; for (u32 i = 0; i < MEMORY; i += 8) { const u64 v = any(); memcpy(start + i, &v, 8); }
    static cpu_t first; for (u32 i = 0; i + 8 <= sizeof first.r; i += 8) { const u64 v = i < 0x1400 ? any() : 0; memcpy(first.r + i, &v, 8); }
    cpu_t *s = &first; const u32 call = below(FGO_ANSWERS_COUNT + 2); u32 moved = 0; const char *name = one_in(2) ? "SymInitializeW" : nullptr; const bool inside = !one_in(4); const u64 at = below(IMAGE);
    auto place = [&](unsigned reg, u32 offset) { R64(reg) = offset; moved |= 1u << (reg / 8); }; auto real = [&](u64 v) { R64(XMM0_) = v; };
    static const u32 OWNERS[] = {0x104a40, 0x119d90, 0x119e90, 0x10f5d80, 0x1234}; owner = OWNERS[below(5)]; static const char *const PLACES[] = {"127.0.0.1", "192.168.92.255", "1.2.3", "1.2.3.4.", "1.2.3.4.5", "", "1.2.3.256", "0000000000000000001.2.3.4", "1..2.3", "a.b.c.d", "4294967297.1.1.1", "1.2.3.4 ", ".1.2.3", "1.2.3.", "255.255.255.255", "1.2.3.4.."};
    if (one_in(30)) now_ns += below(2000); if (one_in(5)) ++starts; closing = one_in(400); broken = one_in(60); callbacks = one_in(3) ? below(3) : 0; if (one_in(40)) { const u32 a = below(30), b = 2 + below(3); for (auto &x : sides) { x.armed = a; x.start_state = b; } } if (one_in(300)) sides[0].quit_at = sides[1].quit_at = now_ns + below(3000); if (one_in(500)) { old_quit(sides[0].answers); fgo_answers_quit(sides[1].answers); } if (one_in(100)) for (auto &x : sides) for (u32 f : FIELDS) { const u32 v = f == 0x1c152cc && step % 2 ? 0 : (f * 31 + step) & 0x030303; memcpy(x.image + f, &v, f == 0x1c152cc && step % 3 ? 0 : 4); }
    if (one_in(60)) { const int32_t e = one_in(2) ? 0 : 10035; socket_error[0] = socket_error[1] = e; }
    place(RSP, 64);
    switch (call) {
    case FGO_ANSWER_FLOAT_SIGN: case FGO_ANSWER_MODFF: real(any() << 32 | odd_float()); place(RDX, 512); break; case FGO_ANSWER_DOUBLE_SIGN: case FGO_ANSWER_FREXP: case FGO_ANSWER_MODF: real(odd_real()); place(RDX, 512); break;
    case FGO_ANSWER_COMPARE: { const u64 a = odd_real(), b = one_in(3) ? a : odd_real(); real(a); memcpy(first.r + XMM0_ + 0x40, &b, 8); break; } case FGO_ANSWER_FLOAT_TEST: { const u32 v = odd_float(); memcpy(start + 256, &v, 4); place(RCX, 256); break; } case FGO_ANSWER_DOUBLE_TEST: { const u64 v = odd_real(); memcpy(start + 256, &v, 8); place(RCX, 256); break; }
    case FGO_ANSWER_LDIV: if (one_in(4)) R64(RDX) = below(3) - 1; if (one_in(4)) R64(RCX) = 0x80000000u; break; case FGO_ANSWER_ADDRESS: strcpy((char *)start + 256, PLACES[below(16)]); if (one_in(3)) snprintf((char *)start + 256, 64, "%u.%u.%u.%u", below(300), below(256), below(256), below(256)); if (one_in(20)) R64(RCX) = 0; else place(RCX, 256); break;
    case FGO_ANSWER_APP_TYPE: case FGO_ANSWER_ARGV: R64(RCX) = below(4); break; case FGO_ANSWER_SOCKETS: R64(RCX) = one_in(5) ? 0 : 0x202; if (one_in(4)) R64(RDX) = 0; else place(RDX, 1024); break; case FGO_ANSWER_SOCKET: R64(RCX) = one_in(6) ? 23 : 2; R64(RDX) = 1 + below(3); R64(R8_) = one_in(2) ? 0 : one_in(2) ? 6 : 17; break;
    case FGO_ANSWER_COM: R64(RCX) = one_in(8); R64(RDX) = one_in(2) ? 0 : 2; break; case FGO_ANSWER_TIMER: case FGO_ANSWER_TIMER_END: R64(RCX) = below(3); break; case FGO_ANSWER_MODULE_NAME: R64(RCX) = one_in(6); if (one_in(8)) R64(RDX) = 0; else place(RDX, 256); R64(R8_) = one_in(2) ? below(24) : 260; break; case FGO_ANSWER_NO_INPUT: if (one_in(3)) R64(R9_) = 0; else place(R9_, 256); break;
    case FGO_ANSWER_NO_CLASS: if (one_in(5)) R64(RCX) = 0; else place(RCX, 256); break; case FGO_ANSWER_METRIC: R64(RCX) = one_in(4) ? below(100) : one_in(3) ? 94 : below(2); break; case FGO_ANSWER_PEEK: if (one_in(6)) R64(RCX) = 0; else place(RCX, 256); break; case FGO_ANSWER_MESSAGE: { if (one_in(6)) R64(RCX) = 0; else place(RCX, 256); const u32 m = one_in(5) ? 0x100 : 0x12; memcpy(start + 264, &m, 4); break; }
    case FGO_ANSWERS_COUNT: case FGO_ANSWERS_COUNT + 1: place(RCX, 256 + below(1024)); if (call == FGO_ANSWERS_COUNT) { if (one_in(20)) R64(RDX) = 0; else place(RDX, 256 + below(1024)); } R64(R8_) = one_in(6) ? 0 : below(1024); if (one_in(20)) { R64(RCX) = 0; moved &= ~(1u << (RCX / 8)); } if (one_in(20)) R64(R8_) = ~0ull - below(8); break; }
    std::string out[2]; uint32_t result[2]; static cpu_t after[2]; static uint8_t memories[2][MEMORY]; ++calls;
    const uint32_t antialiasing = *(uint32_t *)(sides[0].image + 0x1c152cc); const bool there = !one_in(3); /* an address to write the class to */
    for (who = 0; who < 2; ++who) {
        Side &side = sides[who]; notes.clear(); cpu_t *s = side.cpu; *(uint32_t *)(side.image + 0x1c152cc) = antialiasing; memcpy((void *)s, &first, sizeof first); memcpy(side.memory, start, MEMORY); for (u32 i = 0; i < 18; ++i) if (moved & 1u << i) R64(i * 8) += (u64)side.memory; const u64 class_out = there ? (u64)side.memory + 1024 : 0; memcpy(side.memory + 64 + 0x20, &class_out, 8);
        const u64 ret = inside ? (u64)side.image + at : 0x1000 + at; const bool copy = call == FGO_ANSWERS_COUNT, fill = call == FGO_ANSWERS_COUNT + 1;
        result[who] = copy ? who ? fgo_answers_copy(s) : old_copy(s) : fill ? who ? fgo_answers_fill(s) : old_fill(s) : who ? fgo_answers_call(side.answers, call, s, ret, name) : old_call(side.answers, call, s, ret, name);
        for (u32 i = 0; i < 18; ++i) if (R64(i * 8) - (u64)side.memory < MEMORY) R64(i * 8) -= (u64)side.memory; if (class_out) memset(side.memory + 64 + 0x20, 0, 8); if (call == FGO_ANSWER_SOCKETS && R64(RDX)) memset(side.memory + 1024 + 8, 0, 8); /* the vendor's address is Windows' own */
        if (call == FGO_ANSWER_COM && R64(RAX) == 1) R64(RAX) = 0; /* S_FALSE: the other side had begun on this thread */
        note("result %u, peeks %llu, socket error %d, antialiasing %u", result[who], (unsigned long long)side.peeks, socket_error[who], *(uint32_t *)(side.image + 0x1c152cc)); out[who] = notes; memcpy((void *)&after[who], s, sizeof after[who]); memcpy(memories[who], side.memory, MEMORY);
    }
    if (call < FGO_ANSWERS_COUNT) { ++ends[result[0] < 5 ? result[0] : 1]; if (!result[0]) ++answered[call]; }
    /* a result in rax may be nowhere of ours: an old handler, a socket */
    if (out[0] == out[1] && !memcmp(memories[0], memories[1], MEMORY) && !memcmp((void *)&after[0], (void *)&after[1], sizeof after[0])) return true;
    ++differences; u32 r = 0, m = 0; while (r + 8 < sizeof first.r && !memcmp(after[0].r + r, after[1].r + r, 8)) r += 8; while (m < MEMORY && memories[0][m] == memories[1][m]) ++m;
    printf("round %llu, step %u, call %u: register %x %llx / %llx, memory at %u\n--- C++\n%s--- Rust\n%s", (unsigned long long)round, step, call, r, (unsigned long long)*(u64 *)(after[0].r + r), (unsigned long long)*(u64 *)(after[1].r + r), m, out[0].c_str(), out[1].c_str()); return false;
}
int main(int argc, char **argv) {
    if (argc < 2) return 2; const fs::path base = fs::absolute(argv[1]); const u64 first = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1, count = argc > 3 ? strtoull(argv[3], nullptr, 0) : 300;
    for (auto &s : sides) { s.memory = (uint8_t *)calloc(1, MEMORY * 2);  s.cpu = (cpu_t *)calloc(1, sizeof(cpu_t) + 64); s.cpu = (cpu_t *)(((u64)s.cpu + 63) & ~63ull); }
    sides[0].image = sides[1].image = (uint8_t *)calloc(1, IMAGE); /* one: its address is in the log */
    for (u64 n = first; n < first + count && differences < 3; ++n) { if (!begin(n, base)) return 1; for (u32 i = 0; i < 3000 && one(n, i); ++i) {} end(); }
    fgo_answers_destroy(nullptr); fgo_answers_quit(nullptr); if (fgo_answers_create(nullptr) || fgo_answers_call(nullptr, 0, sides[1].cpu, 0, nullptr) != FGO_ANSWER_UNAVAILABLE) { puts("a null"); ++differences; }
    u32 never = 0; for (u32 i = 0; i < FGO_ANSWERS_COUNT; ++i) if (answered[i] < count) { printf("answer %u only %llu times\n", i, (unsigned long long)answered[i]); ++never; }
    if (argc > 4) for (auto &f : said) puts(f.c_str());
    printf("%llu calls, %zu kinds of lines, ends %llu %llu %llu %llu %llu\n", (unsigned long long)calls, said.size(), (unsigned long long)ends[0], (unsigned long long)ends[1], (unsigned long long)ends[2], (unsigned long long)ends[3], (unsigned long long)ends[4]);
    if (count >= 300 && !differences && (never || said.size() < 13)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", (unsigned long long)differences); return differences != 0;
}
