/* Native engine reconstruction: the bilinear 8-bit grid sample of the 3D object draw loop (c053a0 and its lerp c0f950).
 *
 * What it is: renderer::draw_3d_scene / draw_predepth -> bfef80 ->
 * bfa620 (the per-object draw setup) samples this grid up to 64 times per object, in a loop whose only call is c053a0.
 * Measured cost on the Steam Deck, Orleans battle (perf, 999 Hz, user space, 20 s): c053a0 + c0f950 = 2.4 % of the guest
 * main thread, about 0.55 ms of a 22 ms frame (see below: the native version showed that little of it is translation overhead).
 *
 * The contract, recovered from the image (bool c053a0(const Grid *g, float *out, const float *pos), Microsoft x64):
 *   g+0x00 int32 W           the grid is W x W cells, row stride W
 *   g+0x08 u16  *cells       cell (x, y) at cells[y * W + x]; its high byte is the sample
 *   g+0x18 / +0x20 float     origin of the two grid axes (a vec3 at +0x18 whose middle component is not read)
 *   g+0x24 / +0x2c float     extent of the two grid axes (a vec3 at +0x24, middle component not read)
 *   g+0x30 / +0x34 float     bias and scale of the result
 *   fx = (pos[0] - g+0x18) * (W / g+0x24), fy = (pos[1] - g+0x20) * (W / g+0x2c); x0 = trunc(fx), y0 = trunc(fy);
 *   false (out untouched) unless 0 <= x0 < W and 0 <= y0 <= W - 1; x1 = min(x0 + 1, W - 1), y1 likewise;
 *   lerp(a, b, t) = trunc((float)(b - a) * t) + a (c0f950, int32);
 *   row1 = lerp(c(x0,y1), c(x1,y1), fx - x0), row0 = lerp(c(x0,y0), c(x1,y0), fx - x0), v = lerp(row0, row1, fy - y0);
 *   *out = (float)v * k * scale + bias with k the image constant at 0x1412ff40c (in that order), true.
 * The grid reads as a height field over the ground plane (8-bit heights, scale and bias); that name is a hypothesis, the
 * behaviour above is the original's instruction for instruction (index arithmetic in 32 bits, sign-extended).
 *
 * How it is written: as the particle builder (effects/particle_builder.cpp): every floating-point statement mirrors one SSE
 * instruction in the original order, no contraction (fp contract off below, -ffp-contract=off in the build), cvttss2si as
 * the translator executes it (0x80000000 outside the int32 range). The caller reads AL, reloads the output from memory and
 * keeps its loop state in callee-saved registers (checked in the translation of bfa620), so the volatile registers the
 * original leaves behind are not part of the contract; compare mode checks AL, the output float, the callee-saved
 * registers, RSP and RIP.
 *
 *   translated (default)  FGO_NATIVE=gridsample:translated (the original translation)
 *   native                FGO_NATIVE=gridsample:native
 *   compare               FGO_NATIVE=gridsample:compare
 *
 * Validation (section 17.5): compare mode, Orleans battle: Steam Deck 42 672 128 calls, Odin 3 (AArch64) 20 488 192 calls,
 * 0 mismatches, 0 inconclusive. Measured gain: none. Same build, Deck Orleans, perf 999 Hz over 20 s of battle (share of
 * all samples): translated c053a0 + c0f950 1.25 %, native serve_sample 0.97 % + 0.04 %, plus the registry entry (0.19 %)
 * once native entries took the lean path (ENTRY_NATIVE_LEAN, whole_boot.cpp; before it the full entry path made native a
 * net loss). The native body still costs 78 % of the translation's samples for far fewer instructions; the likely reason
 * (inferred, not measured with cache counters) is that the four cell reads of a large grid miss the cache, which the
 * translation pays the same way. The compare-mode timings (155 ns translated, 21 ns native per call) are back-to-back runs
 * of one call on warm lines and overstate the gain. So the default stays the translation; the native code is
 * kept, validated, for a future batched form (one call per object instead of up to 64, with the cell rows prefetched).
 */
#include "../core/native_registry.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#pragma clang fp contract(off)

namespace fgo::native {
namespace {

using u32 = std::uint32_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using u64 = std::uint64_t;

inline float ldf(GuestAddress a) { float v; std::memcpy(&v, guest_ptr<void>(a), 4); return v; }
inline i32 ldi(GuestAddress a) { i32 v; std::memcpy(&v, guest_ptr<void>(a), 4); return v; }
inline u64 ldq(GuestAddress a) { u64 v; std::memcpy(&v, guest_ptr<void>(a), 8); return v; }
inline std::uint8_t ldb(GuestAddress a) { return *guest_ptr<std::uint8_t>(a); }
inline void stf(GuestAddress a, float v) { std::memcpy(guest_ptr<void>(a), &v, 4); }

/* cvttss2si as the translator executes it (lift_rt.h lift_trunc32) */
inline i32 tr(float x) {
    const double d = x;
    if (!(d > -2147483649.0 && d < 2147483648.0)) return (i32)0x80000000u;
    return (i32)d;
}
/* c0f950: sub edx, ecx; cvtdq2ps xmm0, edx; mulss xmm0, xmm2; cvttss2si eax, xmm0; add eax, ecx */
inline i32 lerp(i32 a, i32 b, float t) {
    const float d = (float)(i32)((u32)b - (u32)a);
    return (i32)((u32)tr(d * t) + (u32)a);
}

constexpr GuestAddress kScaleConstant = 0x1412ff40cULL;

bool sample(GuestAddress g, GuestAddress out, GuestAddress pos) {
    const i32 w = ldi(g);
    float fx = ldf(pos);
    fx = fx - ldf(g + 0x18);
    float fy = ldf(pos + 4);
    fy = fy - ldf(g + 0x20);
    const GuestAddress cells = ldq(g + 8);
    const float wf = (float)w;
    const float sx = wf / ldf(g + 0x24);
    const float sy = wf / ldf(g + 0x2c);
    fx = fx * sx;
    fy = fy * sy;
    const i32 x0 = tr(fx), y0 = tr(fy);
    if (x0 < 0 || w <= x0) return false;
    const i32 last = (i32)((u32)w - 1u);
    if (y0 < 0 || last < y0) return false;
    i32 y1 = (i32)((u32)y0 + 1u);
    i32 x1 = (i32)((u32)x0 + 1u);
    if (last < x1) x1 = last;
    if (last < y1) y1 = last;
    const float tx = fx - (float)x0;
    const float ty = fy - (float)y0;
    const i32 r1 = (i32)((u32)y1 * (u32)w), r0 = (i32)((u32)y0 * (u32)w);
    auto cell = [&](i32 r, i32 x) { return (i32)ldb(cells + 1 + 2 * (u64)(i64)(i32)((u32)r + (u32)x)); };
    const i32 v11 = cell(r1, x1), v01 = cell(r1, x0);
    const i32 row1 = lerp(v01, v11, tx);
    const i32 v10 = cell(r0, x1), v00 = cell(r0, x0);
    const i32 row0 = lerp(v00, v10, tx);
    const i32 v = lerp(row0, row1, ty);
    float f = (float)v;
    f = f * ldf(kScaleConstant);
    f = f * ldf(g + 0x34);
    f = f + ldf(g + 0x30);
    stf(out, f);
    return true;
}

/* ---- registry binding ---- */
constexpr std::uint32_t kGridSample = 0xc053a0;
constexpr unsigned kSavedGpr[8] = {0x18, 0x28, 0x30, 0x38, 0xa0, 0xa8, 0xb0, 0xb8}; /* RBX RBP RSI RDI R12..R15 */
constexpr std::size_t kSavedBytes = 8 * 8 + 10 * 16;                                  /* + XMM6..XMM15 */

void serve_sample(GuestCall &call) {
    call.return_bool(sample(call.arg(0), call.arg(1), call.arg(2)));
    call.finish();
}
const Binding kBindings[] = {
    {kGridSample, "bilinear 8-bit grid sample of the object draw setup (native)", serve_sample, Result::Bool, false},
};

class GridSampleSubsystem final : public Subsystem {
public:
    const char *id() const override { return "gridsample"; }
    const Binding *bindings(std::size_t &count) const override { count = 1; return kBindings; }
    void prepare(cpu *s, std::uint32_t) override {
        state_ = s;
        out_ = GuestCall(s).arg(1);
    }
    std::size_t state_size() const override { return kSavedBytes + 4; }
    void capture(unsigned char *o) const override {
        const unsigned char *r = reinterpret_cast<const unsigned char *>(state_);
        for (unsigned g = 0; g < 8; ++g) std::memcpy(o + 8 * g, r + kSavedGpr[g], 8);
        for (unsigned x = 0; x < 10; ++x) std::memcpy(o + 64 + 16 * x, r + reg::XMM0 + 0x40 * (6 + x), 16);
        if (out_) std::memcpy(o + kSavedBytes, guest_ptr<unsigned char>(out_), 4);
        else std::memset(o + kSavedBytes, 0, 4);
    }
    /* the registry puts the register file back itself; the output float is the only guest memory the sample writes */
    void restore(const unsigned char *in) override {
        if (out_) std::memcpy(guest_ptr<unsigned char>(out_), in + kSavedBytes, 4);
    }
    void describe(std::size_t offset, char *text, std::size_t size) const override {
        static const char *const gpr[8] = {"RBX", "RBP", "RSI", "RDI", "R12", "R13", "R14", "R15"};
        if (offset < 64) std::snprintf(text, size, "%s", gpr[offset / 8]);
        else if (offset < kSavedBytes) std::snprintf(text, size, "XMM%zu", 6 + (offset - 64) / 16);
        else std::snprintf(text, size, "output float +%zu", offset - kSavedBytes);
    }
    void set_dry_run(bool) override {}
    bool take_inconclusive() override { return false; }

private:
    cpu *state_ = nullptr; /* main thread only (Binding::any_thread false) */
    GuestAddress out_ = 0;
};
} // namespace

Subsystem &grid_sample_subsystem() {
    static GridSampleSubsystem subsystem;
    return subsystem;
}
} // namespace fgo::native
