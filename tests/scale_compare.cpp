/* The size of the 3D scenes and the TAA switch: guest_scale.inc against the Rust version (src/runtime-rs/src/guest/scale.rs).
 * No game data: a made-up image. Both see the same frames, settings, graphics card times and upscalers; the lines of the log,
 * the registers, the image's memory and what they tell of themselves must be the same. */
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
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_scale_create old_create
#define fgo_scale_destroy old_destroy
#define fgo_scale_select old_select
#define fgo_scale_frame old_frame
#define fgo_scale_controller old_controller
#define fgo_scale_viewport old_viewport
#define fgo_scale_get old_get
#define vsnprintf say
#include "guest_scale.inc"
#undef vsnprintf
#undef fgo_scale_create
#undef fgo_scale_destroy
#undef fgo_scale_select
#undef fgo_scale_frame
#undef fgo_scale_controller
#undef fgo_scale_viewport
#undef fgo_scale_get
extern "C" {
fgo_scale *fgo_scale_create(const fgo_scale_host *);
void fgo_scale_destroy(fgo_scale *);
void fgo_scale_select(fgo_scale *, const fgo_scale_choice *, const char *);
void fgo_scale_frame(fgo_scale *, void *, const fgo_scale_screen *);
uint32_t fgo_scale_controller(fgo_scale *, void *, const fgo_scale_screen *);
void fgo_scale_viewport(fgo_scale *, void *, uint32_t);
void fgo_scale_get(const fgo_scale *, const fgo_scale_screen *, fgo_scale_state *);
}
static const u64 B = GUEST_IMAGE_BASE;
static uint64_t state, differences, frames, lines, answered, moved, taa_writes, requests;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static float real(float a, float b) { return a + (b - a) * (float)below(1000001) / 1e6f; }
static u32 bits(float f) { u32 b; memcpy(&b, &f, 4); return b; }
template <size_t N> static const char *pick(const char *const (&list)[N]) { return list[below((u32)N)]; }
static std::vector<std::string> notes[2]; static int who; static uint64_t clock_ns; static u32 pass_number;
static fgo_scale_host HOST = {[](const char *text) { notes[who].push_back(text); lines += !who; }, []() -> uint64_t { return clock_ns; }, []() -> uint32_t { return pass_number; },
    [](uint64_t at) -> uint32_t { return at % 3 ? (u32)(at & 0xfff000) : 0xb964d0u; },
    [](uint32_t u, uint32_t q, uint32_t s) { char t[80]; snprintf(t, sizeof t, "request %u %u %u", u, q, s); notes[who].push_back(t); if (!who) { ++requests; fgo_temporal_request_set(u, q, s); } }};
static cpu_t cpu; static cpu_t *const s = &cpu; static u8 *stack, post[2][0xd40];
static fgo_scale *both[2];
/* the same call to both: the same registers and memory before, and what must be the same afterwards */
template <class F> static bool same(const char *what, u64 round, F call) {
    const cpu_t regs = cpu; static cpu_t end[2]; static u8 before[2][0xd40], after[2][2][0xd40]; u32 result[2]; memcpy(before, post, sizeof post);
    for (who = 0; who < 2; ++who) { cpu = regs; memcpy(post, before, sizeof post); notes[who].clear(); result[who] = call(who); end[who] = cpu; memcpy(after[who], post, sizeof post); }
    taa_writes += memcmp(before, after[0], sizeof before) != 0; moved += memcmp(regs.r, end[0].r, sizeof regs.r) != 0;
    if (notes[0] == notes[1] && result[0] == result[1] && !memcmp(end[0].r, end[1].r, sizeof cpu.r) && !memcmp(after[0], after[1], sizeof after[0])) return true;
    ++differences; printf("round %llu, %s: answers %u and %u, registers %s, memory %s\n", round, what, result[0], result[1], memcmp(end[0].r, end[1].r, sizeof cpu.r) ? "differ" : "same", memcmp(after[0], after[1], sizeof after[0]) ? "differs" : "same");
    for (int i = 0; i < 2; ++i) for (auto &t : notes[i]) printf("  %s %s\n", i ? "Rust" : "C++ ", t.c_str());
    return false;
}
static bool states(u64 round, const fgo_scale_screen &at) {
    fgo_scale_state a, b; old_get(both[0], &at, &a); fgo_scale_get(both[1], &at, &b); if (!memcmp(&a, &b, sizeof a)) return true;
    ++differences; for (size_t i = 0; i < sizeof a / 4; ++i) if (((u32 *)&a)[i] != ((u32 *)&b)[i]) printf("round %llu: number %zu of the state is %x in C++, %x in Rust\n", round, i, ((u32 *)&a)[i], ((u32 *)&b)[i]); return false;
}
static void upscaler() {
    fgo_temporal_status t = {}; t.available = one_in(4) ? 0 : below(8) * 2; t.state = below(3); t.kind = below(5); t.quality = one_in(20) ? 9 : below(6); t.optimal_scale = one_in(2) ? 0 : one_in(9) ? real(-1, 3) : real(0.3f, 1);
    snprintf(t.label, sizeof t.label, "%s", pick({"AMD FSR 2.2", "NVIDIA DLSS 3.10", ""})); if (one_in(3)) t.state = 0; fgo_temporal_publish(&t);
}
static void scenario(u64 round) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); memset(&cpu, 0, sizeof cpu); pass_number = below(500); clock_ns = one_in(9) ? 0 : any() >> 20;
    static const char *const names[] = {"FGO_TAA", "FGO_AA", "FGO_TAA_SWITCH", "FGO_VK_UPSCALER", "FGO_DRS_EXACT_SCALE", "FGO_VIEWPORT_PROBE", "FGO_UPSCALER_SCHEDULE"};
    for (const char *name : names) _putenv_s(name, "");
    if (one_in(2)) _putenv_s(names[0], pick({"native", "1", "on", "true", "0", "off", "Native"})); if (one_in(3)) _putenv_s(names[1], pick({"native", "0", "true"})); if (one_in(5)) _putenv_s(names[2], pick({"0", "1"}));
    if (one_in(2)) _putenv_s(names[3], pick({"fsr2", "dlss", "fsr", "FSR2", "off"})); if (one_in(6)) _putenv_s(names[4], pick({"0", "1"})); if (one_in(40)) _putenv_s(names[5], pick({"1", "1", "0"}));
    if (one_in(4)) { std::string list; for (u32 i = 0, at = pass_number, n = 1 + below(6); i < n; ++i) { char t[80]; at += below(150); const u32 q = below(6);
            switch (below(9)) { case 0: snprintf(t, sizeof t, "%u:%u", at, q); break; case 1: *t = 0; break; case 2: snprintf(t, sizeof t, "x%u:1:2", at); break; case 3: case 4: snprintf(t, sizeof t, "%u:%u:%u", at, below(5), q); break; default: snprintf(t, sizeof t, "%u:%u:%u:%u", at, below(5), q, below(11)); }
            list += t; if (i + 1 < n || one_in(3)) list += ';'; } _putenv_s(names[6], list.c_str()); }
    upscaler(); both[0] = old_create(&HOST); both[1] = fgo_scale_create(&HOST);
    static const u32 sizes[][2] = {{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}, {1600, 900}, {1280, 768}, {1920, 1200}, {0, 720}, {1366, 768}}; const u32 *size = sizes[below(9)];
    fgo_scale_screen at = {one_in(2) ? 0u : 60u + 30 * below(5), size[0], size[1]}; fgo_scale_choice choice = {};
    auto select = [&](const char *why) { if (one_in(3)) ++choice.min_percent; choice.mode = one_in(9) ? below(12) : one_in(3) ? choice.mode : below(6); if (one_in(3)) choice = {choice.mode, below(3) ? 30 + below(150) : 0, 50 + below(40), 60 + below(41)};
        return same("the choice", round, [&](int i) { if (i) fgo_scale_select(both[1], &choice, why); else old_select(both[0], &choice, why); return 0u; }); };
    M64(B + 0x1cafe78) = 0; for (u32 i = 0; i < 8; ++i) M32(B + 0x1c510a0 + 4 * i) = 0; const float load = real(3, 30); float last = 1;
    bool good = one_in(3) || select(nullptr);
    for (u32 k = 0, n = round % 25 ? 500 : 4000; k < n && good; ++k) {
        pass_number += below(3); clock_ns += one_in(150) ? 600000000 + below(900000000) : 5000000 + below(15000000);
        if (one_in(90)) M64(B + 0x1cafe78) = one_in(4) ? 0 : (u64)post[below(2)];
        if (one_in(70)) { u8 *p = post[below(2)] + 0xd18; *p = (u8)below(8); const u32 w = bits(one_in(5) ? real(0, 1e-6f) : one_in(5) ? real(0, 1e8f) : 0.04f), h = bits(real(0, 1)); memcpy(p + 4, &w, 4); memcpy(p + 8, &h, 4); }
        if (one_in(60)) for (u32 i = 0; i < 4; ++i) { M32(B + 0x1c510a0 + 8 * i) = below(4) | (one_in(9) ? (u32)any() & ~3u : 0); M32(B + 0x1c510a4 + 8 * i) = one_in(2) ? 0 : bits(one_in(9) ? real(-1, 2) : real(0.4f, 1)); }
        if (one_in(100)) upscaler(); if (one_in(130)) fgo_temporal_request_set(below(6), below(6), below(11));
        if (!one_in(4)) { const float busy = one_in(60) ? 60 : load * last * last * real(0.8f, 1.2f); fgo_gpu_frame_publish(busy, busy + real(0, 6)); }
        R64(RSP) = (u64)stack + 0x100 + 16 * below(8); for (u32 r : {(u32)RAX, (u32)RCX, (u32)RDX, (u32)R8_, (u32)R9_}) R64(r) = one_in(3) ? any() : below(3000);
        for (u32 i = 0; i < 8; i += 8) for (u32 v : {0x1200u, 0x1380u}) { R64(v + i) = any(); R64(v + 8) = any(); } if (one_in(3)) for (u32 i = 4; i < 16; i += 4) R32(0x1380 + i) = 0;
        if (!one_in(40)) R32(0x1380) = bits(one_in(3) ? real(0.3f, 1.2f) : one_in(2) ? 1.0f : 2.0f / 3);
        if ((R32(0x1380) & 0x7f800000u) == 0x7f800000u) R32(0x1380) = bits(0.5f); /* no number: the two write that differently */
        M64(R64(RSP)) = one_in(5) ? any() : one_in(2) ? B + 0x693f16 : B + 0x690000 + below(40); if (one_in(200)) { size = sizes[below(9)]; at.width = size[0]; at.height = size[1]; }
        if (one_in(3)) good = same("the game's controller", round, [&](int i) { const u32 r = i ? fgo_scale_controller(both[1], s, &at) : old_controller(both[0], s, &at); answered += !i && r; return r; });
        if (good && one_in(2)) { M32(R64(RSP) + 0x28) = one_in(3) ? size[1] : below(2000); if (one_in(2)) R64(R9_) = size[0] / (1 + below(3)); if (one_in(3)) for (u32 i = 0; i < 40; ++i) M32(B + 0x1b00000 + 4 * below(0x80000)) = one_in(2) ? bits(real(0, 5)) : one_in(2) ? 480 + 240 * below(3) : (u32)any();
            /* what the frame itself reads is not to be made up at random */ M64(B + 0x1cafe78) = one_in(3) ? 0 : (u64)post[0]; for (u32 i = 0; i < 4; ++i) M32(B + 0x1c510a0 + 8 * i) &= ~0x80000000u;
            const u32 measure = !one_in(3); good = same("a viewport", round, [&](int i) { if (i) fgo_scale_viewport(both[1], s, measure); else old_viewport(both[0], s, measure); return 0u; }); }
        if (good) { ++frames; good = same("a frame", round, [&](int i) { if (i) fgo_scale_frame(both[1], s, &at); else old_frame(both[0], s, &at); return 0u; }); float f; const u32 b = R32(0x1380); memcpy(&f, &b, 4); if (f > 0.2f && f <= 1) last = f; }
        if (good) good = states(round, at); if (good && one_in(80)) { good = select(one_in(9) ? nullptr : "in-game settings") && states(round, at); }
        if (one_in(400)) at.rate = one_in(2) ? 0 : 120;
    }
    old_destroy(both[0]); fgo_scale_destroy(both[1]);
}
int main(int argc, char **argv) {
    const u64 first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 0) : 2000;
    if (VirtualAlloc((void *)B, GUEST_IMAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)B) { puts("FAIL no room for the image"); return 1; }
    stack = (u8 *)VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    for (u64 n = first; n < first + count && differences < 6; ++n) scenario(n);
    fgo_scale_destroy(nullptr); if (argc > 3) for (auto &f : said) puts(f.c_str());
    printf("%llu frames, %llu lines, %llu answers to the game's controller, %llu calls that changed a register, %llu that changed the TAA bit, %llu requests, %zu kinds of lines\n", frames, lines, answered, moved, taa_writes, requests, said.size());
    if (count >= 1000 && (said.size() < 11 || frames < 500000 || lines < 100000 || answered < 10000 || moved < 100000 || taa_writes < 1000 || requests < 500)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
