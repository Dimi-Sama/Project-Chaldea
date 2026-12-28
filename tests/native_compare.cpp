/* The functions of the game that are served here (src/native) against the Rust version (src/runtime-rs/src/native): the
 * particles' records bit for bit on made-up groups, the answers of the session at every place that asks, the watched functions.
 *
 * native_compare <rounds> [compare]: with "compare" the Rust version runs its own check of the particles against the "game's own"
 * function, which is the C++ one here. */
#include "../src/native/core/native_registry.h"
#include "../src/native/economy/standalone_session.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>
using namespace fgo::native;
extern "C" {
std::size_t old_native_configure(const fgo_native_runner_services *); std::size_t old_native_bound_rvas(std::uint32_t *, std::size_t); int old_native_enter(cpu *, std::uint32_t); int old_native_probe_state(std::uint32_t, std::uint64_t *, std::uint64_t *);
std::size_t old_load_watch_bindings(const std::uint32_t **, const char *const **); std::size_t fgo_load_watch_bindings(const std::uint32_t **, const char *const **);
}
typedef std::uint8_t u8; typedef std::uint32_t u32; typedef std::int32_t i32; typedef std::uint64_t u64;
static const u64 B = 0x140000000ull; static const size_t IMAGE = 0x2039000, CPU = 0x3000;
static u64 state = 1; static u64 differences, records, dead, handed, answers, notes, not_numbers, probes;
static u32 below(u32 n) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return (u32)((state * 0x2545f4914f6cdd1dull >> 7) % n); }
static bool one_in(u32 n) { return !below(n); }
static float real(float low, float high) { return low + (high - low) * (float)below(1 << 20) / (float)(1 << 20); }
template <class T> static void put(u64 at, T v) { memcpy((void *)at, &v, sizeof v); }
template <class T> static T get(u64 at) { T v; memcpy(&v, (void *)at, sizeof v); return v; }
static void reals(u64 at, int n, float low, float high) { for (int i = 0; i < n; ++i) put(at + 4 * i, one_in(12) ? 0.0f : real(low, high)); }
alignas(64) static u8 machine[CPU]; static u8 *heap, *stack; static int side; static std::string lines[2]; static std::vector<u32> own[2]; static bool foreign, comparing, spoil; static u64 mismatch_lines;
static void line(int i, const char *t) { mismatch_lines += strstr(t, "MISMATCH") != nullptr; if (!strncmp(t, "native.session ", 15) && !strstr(t, " model=")) { lines[i] += t; lines[i] += '\n'; ++notes; } }
/* the game's own function: it says that it ran, and returns */
static void run_own(cpu *s, u32 rva) {
    own[side].push_back(rva); if ((side ? fgo_native_enter : old_native_enter)(s, rva)) { puts("the game's own function did not run"); ++differences; }
    if (comparing && side && rva == 0xb4aa40) { side = 0; if (!old_native_enter(s, rva)) ++differences; side = 1; if (spoil) heap[0x8000] ^= 1; return; }
    GuestCall c(s); c.reg64(reg::RAX) = rva * 0x9e3779b97f4a7c15ull; c.finish(); }
static u64 no_call(cpu *, u64, const u64 *, unsigned) { return 0; }
static int is_main(cpu *) { return !foreign; }
static u64 &word(unsigned at) { return *(u64 *)(machine + at); }
static bool same_numbers(const u8 *a, const u8 *b, size_t bytes, size_t &at) { for (at = 0; at < bytes; at += 4) { u32 x, y; memcpy(&x, a + at, 4); memcpy(&y, b + at, 4); const bool nx = (x & 0x7fffffff) > 0x7f800000, ny = (y & 0x7fffffff) > 0x7f800000; not_numbers += nx; if (x != y && !(nx && ny)) return false; } return true; }
/* what the image holds: some as they are named, the rest any */
static void constants() {
    const auto f = [](u32 rva, float v) { put(B + rva, v); };
    f(0x15b0b70, 1); f(0x15b0b44, .5f); f(0x12f6648, 1.5f); f(0x138762c, 63); f(0x137d0a8, 2.5f); f(0x132b4a8, 3.5f); f(0x13461b8, 5.5f); f(0x1411198, 6.5f); f(0x1411194, 4.5f); f(0x12caf70, 1e-6f); f(0x12f2b84, 1e-4f);
    f(0x12ff40c, 1 / 255.f); f(0x12f34b8, 1e-5f); f(0x1411178, 1 / 3000.f); f(0x140f0b0, 0); f(0x140f0b4, 1); f(0x12f23e8, .15915494f); f(0x12f247c, 4194304);
    const auto v = [&](u32 rva, float a, float b, float c, float d) { f(rva, a); f(rva + 4, b); f(rva + 8, c); f(rva + 12, d); }; const auto i = [](u32 rva, u32 a, u32 b, u32 c, u32 d) { put(B + rva, a); put(B + rva + 4, b); put(B + rva + 8, c); put(B + rva + 12, d); };
    i(0x15b0dc0, 1u << 31, 1u << 31, 1u << 31, 1u << 31); i(0x140ca60, ~0u, ~0u, ~0u, 0); v(0x1300850, 0, 0, 0, 1);
    v(0x1300670, 2, 2, 2, 0); v(0x1300680, 2, -2, 2, 0); v(0x1300690, 2, 2, -2, 0); v(0x13006a0, -2, 2, -2, 0); v(0x13006b0, 2, 2, -2, 0); v(0x13006c0, -2, 2, 2, 0); v(0x13006d0, 1, 0, 0, 0); v(0x13006e0, 0, 1, 0, 0); v(0x13006f0, 0, 0, 1, 0);
    i(0x140f0a0, 0x80808000, 0x80808001, 0x80808002, 0x80808003); v(0x140f0c0, 1, -1, 1, -1); v(0x140f0d0, 1, -1, 1, 1); v(0x1411320, -8, -8, -8, -8); v(0x1411290, 8, 8, 8, 8); v(0x1411280, 1000, 1000, 1000, 1000); v(0x14112a0, 1, 1, 1, 1); v(0x12ff420, 1, 1, 1, 1);
    const float pi = 3.14159274f; v(0x12f1f40, 0, -pi / 2, pi / 2, pi); v(0x12f1ea0, 12582912, 12582912, 12582912, 12582912); i(0x12f1eb0, 0x4b400000, 0x4b400000, 0x4b400000, 0x4b400000); i(0x12f1ef0, 1u << 31, 0, 0, 0); i(0x12f1f10, 0, 1u << 31, 0, 1u << 31); i(0x12f1f00, 0, 1u << 31, 0, 1u << 31);
    i(0x12f1f20, 1 << 21, 1 << 21, 1 << 21, 1 << 21); i(0x12f1f30, 1 << 20, 1 << 20, 1 << 20, 1 << 20); v(0x12f1ed0, -.16666f, 1, -.5f, 1); v(0x12f1ec0, 1.4980281e-6f, 1.4980281e-6f, 0, 0); v(0x12f1ee0, .00833f, .0001f, .0416f, .0001f);
    v(0x1c91dc0, 255, 255, 255, 255); v(0x1c91db0, 0, 0, 0, 0); for (u32 k = 0; k < 257; ++k) f(0x1c919b0 + 4 * k, powf((float)k / 255, 2.2f));
}
static bool particles(u64 n) {
    const u64 h = (u64)heap, group = h, builder = h + 0x1000, draw = h + 0x1100, more = h + 0x1200, track = h + 0x2000, table = h + 0x3000, list = h + 0x5000, out = h + 0x8000; const u32 many = below(12);
    for (size_t i = 0; i < 0x8000 / 4; ++i) put(h + 4 * i, one_in(3) ? 0.0f : real(-4, 4));
    put(builder, group); put(builder + 0x70, out); put(group + 0x204, (i32)below(14) - 1); put(group + 0x290, list);
    for (int k = 0; k < 4; ++k) { put(group + 0x20 + 4 * k, one_in(90) ? 0.f : one_in(90) ? -1.f : (float)(1 + below(9))); put(group + 0x30 + 4 * k, one_in(90) ? 0.f : (float)(1 + below(8))); put(group + 0x40 + 4 * k, (float)below(4)); put(group + 0x10 + 4 * k, real(.5f, 9)); }
    reals(group + 0x50, 8, 0, 1); reals(group + 0x70, 8, -.1f, .1f); put(group + 0x1a0, one_in(60) ? 0 : (i32)below(200) - 2); put(group + 0x1a4, one_in(60) ? -1 : 1 + (i32)below(90)); put(group + 4, one_in(30) ? 5e9f : real(1, 99)); put(group + 8, one_in(3) ? 1.0f : real(0, 2)); put(group + 0x4ac, real(0, 90));
    const u32 w = 4 + below(28), rows = 8; put(group + 0x1b8, table); put(group + 0x1c0, w); put(group + 0x1c4, rows); put(group + 0xbc, (float)w); put(group + 0xcc, (float)(w - 1)); reals(table, 4 * w * rows, -1.5f, 1.5f);
    for (u32 at : {0xe0u, 0xe4u, 0xe8u}) put(group + at, (u32)(state >> 13)), below(2); for (int k = 0; k < 4; ++k) put(group + 0x3a0 + 4 * k, one_in(2) ? ~0u : 0u); put(group + 0x48c, (i32)below(20)); put(group + 0x490, (i32)below(60) - 9); put(group + 0xc, real(1, 60));
    const i32 now = one_in(20) ? -(i32)below(99) : (i32)below(400); below(2); put(draw, now); put(draw + 0xc, (u32)(state >> 17)); put(draw + 0x28, more); put(draw + 0x30, more + 0x40); put(draw + 0x38, more + 0x80); put(draw + 8, real(0, 1));
    put(track + 0x824, (i32)below(64)); put(track + 0x828, one_in(5) ? 1.0f : real(0, 1)); put(track + 0x82c, (i32)below(50));
    for (u32 k = 0; k < 14; ++k) { const u64 p = list + 0x90 * k; put(p + 0xc, one_in(50) ? 1e12f : (float)(now % 90 - (i32)below(40) + 4)); put(p + 0x2c, (float)(1 + below(60))); put(p + 0x1c, (u32)(state >> 9)); below(2); if (one_in(2)) put(p + 0x3c, 0.0f); else put(p + 0x3c, real(0, 40)); if (one_in(4)) put(p + 0x78, real(-9, 9)); if (one_in(60)) put(p + 4 * below(36), one_in(2) ? INFINITY : NAN); }
    for (size_t i = 0; i < 14 * 0xd0; ++i) ((u8 *)out)[i] = (u8)below(256);
    for (size_t i = 0; i < 0x2000; i += 8) put((u64)machine + i, state), below(2); const u64 sp = (u64)stack + 0x800; word(reg::RSP) = sp; put(sp, B + 0xb66c00 + below(200)); word(reg::RCX) = builder; word(reg::RDX) = draw; word(reg::R8) = many; word(reg::R9) = one_in(4) ? 0 : track; put(sp + 0x28, (u64)(state << 8 | (below(3) == 0))); put(sp + 0x30, (u64)0); put(sp + 0x30, real(0, 2));
    std::vector<u8> before(machine, machine + CPU), made(heap, heap + 0xa000), after[2], records_of[2]; foreign = one_in(2);
    for (side = 0; side < 2; ++side) { own[side].clear(); memcpy(machine, before.data(), CPU); memcpy(heap, made.data(), made.size()); if (!(side ? fgo_native_enter : old_native_enter)((cpu *)machine, 0xb4aa40)) { puts("not served"); ++differences; } after[side].assign(machine, machine + CPU); records_of[side].assign(heap, heap + 0xa000); }
    size_t at = 0; const bool numbers = same_numbers(records_of[0].data(), records_of[1].data(), 0xa000, at); if (comparing) { if (!numbers) { ++differences; printf("round %llu: record byte %zx\n", n, at - 0x8000); } return numbers; }
    handed += !own[0].empty(); for (u32 k = 0; k < many; ++k) { const u32 live = get<u32>(out + 0xd0 * k + 0x1c); (live & 1 ? records : dead)++; }
    if (numbers && after[0] == after[1] && own[0] == own[1]) return true;
    u32 a = 0, b = 0; if (at < 0xa000) { memcpy(&a, &records_of[0][at], 4); memcpy(&b, &records_of[1][at], 4); } printf("round %llu: record %zu +%zx: %08x, Rust %08x; registers %s; own %zu %zu\n", n, (at - 0x8000) / 0xd0, (at - 0x8000) % 0xd0, a, b, after[0] == after[1] ? "same" : "differ", own[0].size(), own[1].size()); ++differences; return false;
}
static bool session(u64 n, const std::vector<u32> &functions) {
    const u32 rva = functions[below((u32)functions.size())]; const u64 keeper = B + 0x1c54600, sp = (u64)stack + 0x800;
    for (u32 k = 0x80; k < 0x104; k += 4) put(keeper + k, one_in(2) ? 0u : below(900) - 300); for (u32 k = 0; k < 0x100; k += 4) put(B + 0x1c54350 + k, below(9)); put(B + 0x1c58698, below(9));
    std::size_t sites = 0; const auto *site = economy::consumer_sites(sites); const u32 back = one_in(3) ? 0x88d650 + below(0x760) : one_in(2) ? site[below((u32)sites)].return_rva : 0x500000 + below(0x500000);
    for (size_t i = 0; i < 0x2000; i += 8) put((u64)machine + i, state), below(2); word(reg::RSP) = sp; put(sp, B + back); word(reg::RCX) = rva == 0x7d2260 ? B + 0x1c54350 : rva == 0x7d27e0 ? keeper : (u64)(i32)(below(700) - 100); word(reg::RDX) = below(7) - 1; foreign = one_in(30);
    std::vector<u8> before(machine, machine + CPU), image((u8 *)B + 0x1c54000, (u8 *)B + 0x1c59000), after[2], left[2]; int served[2];
    for (side = 0; side < 2; ++side) { lines[side].clear(); own[side].clear(); memcpy(machine, before.data(), CPU); memcpy((u8 *)B + 0x1c54000, image.data(), image.size()); served[side] = (side ? fgo_native_enter : old_native_enter)((cpu *)machine, rva); after[side].assign(machine, machine + CPU); left[side].assign((u8 *)B + 0x1c54000, (u8 *)B + 0x1c59000); }
    ++answers; if (served[0] == served[1] && after[0] == after[1] && left[0] == left[1] && lines[0] == lines[1] && own[0] == own[1]) return true;
    printf("round %llu: function %x from %x: served %d %d, registers %s, memory %s\n--- C++\n%s--- Rust\n%s", n, rva, back, served[0], served[1], after[0] == after[1] ? "same" : "differ", left[0] == left[1] ? "same" : "differ", lines[0].c_str(), lines[1].c_str()); ++differences; return false;
}
int main(int argc, char **argv) {
    u64 rounds = argc > 1 ? strtoull(argv[1], nullptr, 0) : 0; if (!rounds) rounds = 60000; comparing = argc > 2;
    if (VirtualAlloc((void *)B, IMAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)B) { puts("FAIL no room for the image"); return 1; }
    heap = (u8 *)VirtualAlloc(nullptr, 0x20000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); stack = (u8 *)VirtualAlloc(nullptr, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); constants();
    if (fgo_native_enter((cpu *)machine, 0xb4aa40) || fgo_native_bound_rvas(nullptr, 0) || fgo_native_configure(nullptr)) { puts("served before it was asked to"); ++differences; }
    const fgo_native_runner_services host[2] = {{no_call, run_own, [](const char *t) { line(0, t); }, is_main}, {no_call, run_own, [](const char *t) { line(1, t); }, is_main}};
    SetEnvironmentVariableA("FGO_NATIVE", nullptr); _putenv("FGO_NATIVE="); old_native_configure(&host[0]); if (comparing) { _putenv("FGO_NATIVE=particles:compare"); SetEnvironmentVariableA("FGO_NATIVE", "particles:compare"); }
    std::vector<u32> functions(fgo_native_configure(&host[1])), old(old_native_bound_rvas(nullptr, 0)); fgo_native_bound_rvas(functions.data(), functions.size()); old_native_bound_rvas(old.data(), old.size());
    const u32 *watched[2]; const char *const *names[2]; const size_t count = old_load_watch_bindings(&watched[0], &names[0]); if (count != fgo_load_watch_bindings(&watched[1], &names[1])) { puts("FAIL watched functions"); return 1; }
    std::vector<u32> ours; for (u32 rva : functions) { bool is = rva == 0xb4aa40; for (size_t i = 0; i < count; ++i) is |= watched[1][i] == rva; if (!is) ours.push_back(rva); bool known = false; for (u32 o : old) known |= o == rva; if (!known) { printf("%x is new\n", rva); ++differences; } }
    if (ours.size() != 40 || functions.size() != 41 + count) { printf("%zu functions, %zu of the session\n", functions.size(), ours.size()); ++differences; }
    for (u64 n = 1; n <= rounds && differences < 4; ++n) { state = n * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) below(2); particles(n); if (!comparing) session(n, ours); }
    foreign = false; for (size_t i = 0; i < count && differences < 4; ++i) { if (watched[0][i] != watched[1][i] || strcmp(names[0][i], names[1][i])) { printf("watched %zu\n", i); ++differences; continue; } const u32 times = 1 + below(5); u64 seen[2][2];
        for (side = 0; side < 2; ++side) { for (u32 k = 0; k < times; ++k) { word(reg::RSP) = (u64)stack + 0x800; if (!(side ? fgo_native_enter : old_native_enter)((cpu *)machine, watched[0][i])) ++differences; ++probes; } if (!(side ? fgo_native_probe_state : old_native_probe_state)(watched[0][i], &seen[side][0], &seen[side][1])) ++differences; } if (memcmp(seen[0], seen[1], 16) || seen[1][0] != times) { printf("watched %s: %llu calls, not %llu\n", names[1][i], seen[1][0], seen[0][0]); ++differences; } }
    if (fgo_native_probe_state(0x7d27e0, nullptr, nullptr) || fgo_native_enter((cpu *)machine, 0x123456)) { puts("not one of them"); ++differences; }
    if (comparing) { printf("%llu lines of a difference\n", mismatch_lines); if (mismatch_lines) ++differences; const u64 good = differences;
        /* a record that is not the same is told */
        spoil = true; u64 n = 1; do { state = ++n * 0x9e3779b97f4a7c15ull | 1; particles(n); } while (!mismatch_lines && n < 200); differences = good + !mismatch_lines; if (!mismatch_lines) puts("a wrong record was not told");
        fgo_native_report("native-compare-report.tsv"); FILE *f = fopen("native-compare-report.tsv", "r"); char t[400]; bool told = false; while (f && fgets(t, sizeof t, f)) { u64 calls, compared, wrong; if (sscanf(t, "particles\tb4aa40\tparticle group instance builder\tcompare\t%llu\t%llu\t%llu", &calls, &compared, &wrong) == 3) told = !calls && compared == rounds + n - 1 && wrong == 1; } if (f) fclose(f); if (!told) { puts("the report"); ++differences; } }
    printf("%llu records, %llu empty, %llu calls given back, %llu not numbers; %llu answers, %llu lines; %llu watched\n", records, dead, handed, not_numbers, answers, notes, probes);
    if (!comparing && rounds >= 20000 && !differences && (records < 20000 || dead < 2000 || handed < 200 || notes < 60)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
