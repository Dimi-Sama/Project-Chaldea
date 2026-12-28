/* Native engine reconstruction: the particle group instance builder (b4aa40) and its closure, in native C++.
 *
 * What it is: reached from the mesh draw loop b66ce0 -> b66b60 for
 * materials with flags 0x440 (the batched particle path). For each live particle of a group (0x90-byte state records at
 * *(emitter + 0x290)) it writes one 0xd0-byte instance record into *(builder + 0x70): colour (packed bytes x 1/255, an
 * optional colour curve and the sRGB-to-linear table 0x141c919b0), texture-sheet cells and curves (b56460 twice), size,
 * age-integrated velocity / drag / acceleration, the emitter transform (fixed, or a keyframed position + quaternion
 * curve), the group's world 3x4 transform and a screen-aligned rotation frame. Measured cost: 14-16 % of the guest main
 * thread on the Steam Deck and the Odin 3 in the Fuyuki battle, and the same again on the game's job workers.
 *
 * How it is written: every function of the closure is a native function with the original's arguments, and every
 * floating-point statement mirrors one SSE instruction of the original, lane by lane, in the original order (the
 * translator executes exactly those operations, so the outputs are bit-identical; compare mode checks it). Nothing is
 * re-associated or contracted (fp contract off below; -ffp-contract=off in the build). Translator conventions kept:
 * cvttss2si / cvttps2dq give 0x80000000 outside the int32 range (lift_trunc32), dpps 0xff sums (t0+t1)+(t2+t3), rsqrtps
 * is 1/sqrtf, minps/maxps return the second operand on NaN or equality, roundps mode 1 is floorf, the CRT imports
 * floorf / ceilf / sqrtf / fabs are the host functions. Constants are read once from the image's .rdata in place; the
 * sRGB table and its clamp vectors (in .data, filled at start-up) are read at every use.
 *
 * Memory: the builder reads the group, the emitter, the curves and the draw parameters, and writes only its own output
 * records (all other stores of the original go to its own stack frame). The inputs are written before the particle job
 * is published and the outputs read after it completes, through the job system's own synchronisation, so the plain
 * accesses here keep the guest's ordering on AArch64 as well (guest_abi.h). The builder runs on every guest thread
 * (Binding::any_thread): the main thread and the job workers run the same particle jobs.
 *
 *   native (default)      FGO_NATIVE=particles:native
 *   translated            FGO_NATIVE=particles:translated (the rollback: the original translation)
 *   compare               FGO_NATIVE=particles:compare (output records, callee-saved GPRs and XMM6-15, RSP, RIP)
 *
 * Validation (section 15): compare mode on the Steam Deck, Fuyuki battle: 3 076 691 calls on the main thread and the job
 * workers, 0 mismatches; Odin 3 compare run without a mismatch. Native vs translated, same build: Deck 53.6 -> 57.1 FPS
 * (work p50 16.9 -> 15.5 ms, p95 25.0 -> 20.5 ms); Odin 3 guest CPU p50 20.5 -> 16.6 ms (GPU-bound there, 40.9 -> 42.2 FPS).
 *
 * A call whose integer divisors are zero or -1 (the original would fault or overflow) runs translated.
 */
#include "../core/native_registry.h"

#include <cmath>
#include <cstdint>
#include <cstring>

#pragma clang fp contract(off)

namespace fgo::native {
namespace {

/* ---- guest memory and SSE lane helpers ---- */
union V4 {
    float f[4];
    std::uint32_t u[4];
    std::int32_t i[4];
};
using u32 = std::uint32_t;
using i32 = std::int32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

inline V4 ld4(GuestAddress a) { V4 v; std::memcpy(&v, guest_ptr<void>(a), 16); return v; }
inline float ldf(GuestAddress a) { float v; std::memcpy(&v, guest_ptr<void>(a), 4); return v; }
inline i32 ldi(GuestAddress a) { i32 v; std::memcpy(&v, guest_ptr<void>(a), 4); return v; }
inline u32 ldu(GuestAddress a) { u32 v; std::memcpy(&v, guest_ptr<void>(a), 4); return v; }
inline u64 ldq(GuestAddress a) { u64 v; std::memcpy(&v, guest_ptr<void>(a), 8); return v; }
inline void st4(GuestAddress a, const V4 &v) { std::memcpy(guest_ptr<void>(a), &v, 16); }
inline void stf(GuestAddress a, float v) { std::memcpy(guest_ptr<void>(a), &v, 4); }
inline void stu(GuestAddress a, u32 v) { std::memcpy(guest_ptr<void>(a), &v, 4); }
inline void stq(GuestAddress a, u64 v) { std::memcpy(guest_ptr<void>(a), &v, 8); }

inline V4 v4(float a, float b, float c, float d) { V4 r; r.f[0] = a; r.f[1] = b; r.f[2] = c; r.f[3] = d; return r; }
inline V4 vi(i32 a, i32 b, i32 c, i32 d) { V4 r; r.i[0] = a; r.i[1] = b; r.i[2] = c; r.i[3] = d; return r; }
inline V4 splat(float x) { return v4(x, x, x, x); }
inline V4 add(const V4 &a, const V4 &b) { return v4(a.f[0] + b.f[0], a.f[1] + b.f[1], a.f[2] + b.f[2], a.f[3] + b.f[3]); }
inline V4 sub(const V4 &a, const V4 &b) { return v4(a.f[0] - b.f[0], a.f[1] - b.f[1], a.f[2] - b.f[2], a.f[3] - b.f[3]); }
inline V4 mul(const V4 &a, const V4 &b) { return v4(a.f[0] * b.f[0], a.f[1] * b.f[1], a.f[2] * b.f[2], a.f[3] * b.f[3]); }
inline V4 minps(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.f[k] = a.f[k] < b.f[k] ? a.f[k] : b.f[k]; return r; }
inline V4 maxps(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.f[k] = a.f[k] > b.f[k] ? a.f[k] : b.f[k]; return r; }
inline V4 floor4(const V4 &a) { return v4(std::floor(a.f[0]), std::floor(a.f[1]), std::floor(a.f[2]), std::floor(a.f[3])); }
inline V4 pand(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.u[k] = a.u[k] & b.u[k]; return r; }
inline V4 pandn(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.u[k] = ~a.u[k] & b.u[k]; return r; }
inline V4 por(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.u[k] = a.u[k] | b.u[k]; return r; }
inline V4 pxor(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.u[k] = a.u[k] ^ b.u[k]; return r; }
inline V4 padd(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.u[k] = a.u[k] + b.u[k]; return r; }
inline V4 psub(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.u[k] = a.u[k] - b.u[k]; return r; }
inline V4 pcmpgt(const V4 &a, const V4 &b) { V4 r; for (int k = 0; k < 4; ++k) r.u[k] = a.i[k] > b.i[k] ? ~0u : 0u; return r; }
inline V4 punpckl(const V4 &a, const V4 &b) { V4 r; r.u[0] = a.u[0]; r.u[1] = b.u[0]; r.u[2] = a.u[1]; r.u[3] = b.u[1]; return r; }
inline V4 shufps(const V4 &a, const V4 &b, unsigned imm) {
    V4 r;
    r.u[0] = a.u[imm & 3]; r.u[1] = a.u[(imm >> 2) & 3]; r.u[2] = b.u[(imm >> 4) & 3]; r.u[3] = b.u[(imm >> 6) & 3];
    return r;
}
inline V4 perm(const V4 &a, unsigned imm) { return shufps(a, a, imm); }
inline V4 haddps(const V4 &a, const V4 &b) { return v4(a.f[0] + a.f[1], a.f[2] + a.f[3], b.f[0] + b.f[1], b.f[2] + b.f[3]); }
inline V4 cvt4(const V4 &a) { return v4((float)a.i[0], (float)a.i[1], (float)a.i[2], (float)a.i[3]); }
/* cvttss2si / cvttps2dq as the translator executes them (lift_rt.h lift_trunc32 / lift_trunc64) */
inline i32 tr(float x) {
    const double d = x;
    if (!(d > -2147483649.0 && d < 2147483648.0)) return (i32)0x80000000u;
    return (i32)d;
}
inline i64 tr64(float x) {
    const double d = x;
    if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0)) return (i64)0x8000000000000000ull;
    return (i64)d;
}
inline V4 tr4(const V4 &a) { return vi(tr(a.f[0]), tr(a.f[1]), tr(a.f[2]), tr(a.f[3])); }
inline float dot4(const V4 &a) { /* dpps a,a,0xff */
    const float t0 = a.f[0] * a.f[0], t1 = a.f[1] * a.f[1], t2 = a.f[2] * a.f[2], t3 = a.f[3] * a.f[3];
    return (t0 + t1) + (t2 + t3);
}
inline float fabs32(float x) { return (float)std::fabs((double)x); } /* cvtps2pd, the fabs import, cvtsd2ss */
inline i32 wadd(i32 a, i32 b) { return (i32)((u32)a + (u32)b); }
inline i32 wsub(i32 a, i32 b) { return (i32)((u32)a - (u32)b); }
inline i32 wmul(i32 a, i32 b) { return (i32)((u32)a * (u32)b); }
inline float flip(float x) { u32 b; std::memcpy(&b, &x, 4); b ^= 0x80000000u; std::memcpy(&x, &b, 4); return x; } /* xorps sign */

/* ---- the image constants (.rdata, read once in place) ---- */
struct Constants {
    float one, half, three_halves, c63, c2_5, c3_5, c5_5, c6_5, c4_5, eps, eps_axis, inv255, speed_floor, inv3000, zero, one_b,
        inv2pi, c2p22;
    V4 sign, mask_xyz, quat_identity, q670, q680, q690, q6a0, q6b0, q6c0, q6d0, q6e0, q6f0, pshufb_rgba, sheet_sign, curve_sign,
        curve_lo, curve_hi, mm_scale, phase_bias, white, sc_offsets, sc_magic, sc_signlo, sc_magic2, sc_quad, sc_half, sc_signs1,
        sc_signs2, sc_c1, sc_scale, sc_c2;
};
float imgf(u32 rva) { return ldf(image_address(rva)); }
V4 imgv(u32 rva) { return ld4(image_address(rva)); }
const Constants &K() {
    static const Constants k = [] {
        Constants c;
        c.one = imgf(0x15b0b70); c.half = imgf(0x15b0b44); c.three_halves = imgf(0x12f6648); c.c63 = imgf(0x138762c);
        c.c2_5 = imgf(0x137d0a8); c.c3_5 = imgf(0x132b4a8); c.c5_5 = imgf(0x13461b8); c.c6_5 = imgf(0x1411198);
        c.c4_5 = imgf(0x1411194); c.eps = imgf(0x12caf70); c.eps_axis = imgf(0x12f2b84); c.inv255 = imgf(0x12ff40c);
        c.speed_floor = imgf(0x12f34b8); c.inv3000 = imgf(0x1411178); c.zero = imgf(0x140f0b0); c.one_b = imgf(0x140f0b4);
        c.inv2pi = imgf(0x12f23e8); c.c2p22 = imgf(0x12f247c);
        c.sign = imgv(0x15b0dc0); c.mask_xyz = imgv(0x140ca60); c.quat_identity = imgv(0x1300850);
        c.q670 = imgv(0x1300670); c.q680 = imgv(0x1300680); c.q690 = imgv(0x1300690); c.q6a0 = imgv(0x13006a0);
        c.q6b0 = imgv(0x13006b0); c.q6c0 = imgv(0x13006c0); c.q6d0 = imgv(0x13006d0); c.q6e0 = imgv(0x13006e0); c.q6f0 = imgv(0x13006f0);
        c.pshufb_rgba = imgv(0x140f0a0); c.sheet_sign = imgv(0x140f0c0); c.curve_sign = imgv(0x140f0d0);
        c.curve_lo = imgv(0x1411320); c.curve_hi = imgv(0x1411290); c.mm_scale = imgv(0x1411280); c.phase_bias = imgv(0x14112a0);
        c.white = imgv(0x12ff420);
        c.sc_offsets = imgv(0x12f1f40); c.sc_magic = imgv(0x12f1ea0); c.sc_signlo = imgv(0x12f1ef0); c.sc_magic2 = imgv(0x12f1eb0);
        c.sc_quad = imgv(0x12f1f20); c.sc_half = imgv(0x12f1f30); c.sc_signs1 = imgv(0x12f1f10); c.sc_signs2 = imgv(0x12f1f00);
        c.sc_c1 = imgv(0x12f1ed0); c.sc_scale = imgv(0x12f1ec0); c.sc_c2 = imgv(0x12f1ee0);
        return c;
    }();
    return k;
}

/* ---- small integer helpers ---- */
inline u32 b68cb0(bool cl, bool dl) { return dl ? 2u : (cl ? 1u : 0u); }
inline i32 b56280(i32 ecx, i32 edx, i32 r8d) { /* age of a particle: a negative difference wraps by the period */
    const u32 d = (u32)edx - (u32)ecx;
    return (i32)((d >> 31) * (u32)r8d + d);
}
inline i32 b45000(i32 ecx, i32 edx, i32 r8d, i32 r9d) {
    i32 eax = wadd(wmul(edx, r8d), ecx);
    if (r8d > 0 && wsub(r9d, ecx) < 0) eax = wsub(eax, edx); /* jns: the sign of the 32-bit difference */
    return eax;
}
inline i32 b387d0(i32 ecx, i32 edx, i32 r8d) {
    if (ecx < edx) return edx;
    return r8d < ecx ? r8d : ecx;
}

/* A curve / texture table: +0 entries (16 bytes each), +8 width, +0xc height. */
struct Table { GuestAddress base; i32 w, h; };
inline Table table(GuestAddress t) { return Table{ldq(t), ldi(t + 8), ldi(t + 0xc)}; }
inline V4 entry(const Table &t, i64 index) { return ld4(t.base + (u64)index * 16u); }
inline V4 lerp(const V4 &s1, const V4 &s2, float t) { return add(mul(sub(s2, s1), splat(t)), s1); }

/* b63560: one entry at normalised (x, y) */
inline V4 b63560(float x, float y, const Table &t) {
    const i32 col = b387d0(tr((float)t.w * x), 0, t.w - 1);
    const i32 row = tr((float)t.h * y);
    return entry(t, (i64)col + (i64)wmul(row, t.w));
}
/* b5fd60: two horizontally adjacent samples, interpolated */
V4 b5fd60(float x, float y, float s, float d, GuestAddress tex) {
    const Constants &k = K();
    const Table t = table(tex);
    const float v9 = s * x, f = std::floor(v9), inv = k.one / d;
    const float a = (f + k.half) * inv, b = (f + k.three_halves) * inv;
    const V4 s1 = b63560(a, y, t), s2 = b63560(b, y, t);
    return lerp(s1, s2, v9 - f);
}
/* b5fe80: as b5fd60 with the row from yfac and a 32-bit index sum */
V4 b5fe80(float x, float yfac, float s, float d, GuestAddress tex) {
    const Constants &k = K();
    const Table t = table(tex);
    const float v8 = s * x, f = std::floor(v8), inv = k.one / d;
    const float a = (f + k.half) * inv, b = (f + k.three_halves) * inv;
    const i32 row = tr((float)t.h * yfac);
    const i32 c1 = b387d0(tr((float)t.w * a), 0, t.w - 1);
    const V4 s1 = entry(t, wadd(c1, wmul(row, t.w)));
    const i32 c2 = b387d0(tr((float)t.w * b), 0, t.w - 1);
    const V4 s2 = entry(t, wadd(c2, wmul(row, t.w)));
    return lerp(s1, s2, v8 - f);
}
/* b44430 / b44290: one row of a curve table (row centre 0.5 or 1.5); b44290 normalises the sample */
V4 curve_row(float x, float a, float b, GuestAddress tex, float row_centre) {
    const Constants &k = K();
    const Table t = table(tex);
    const float v7 = x * a, f = std::floor(v7), inv = k.one / b;
    const float c1 = (f + k.half) * inv, yfac = row_centre / (float)t.h, c2 = (f + k.three_halves) * inv;
    const i32 row = tr((float)t.h * yfac);
    const i32 i1 = b387d0(tr((float)t.w * c1), 0, t.w - 1);
    const V4 s1 = entry(t, wadd(i1, wmul(row, t.w)));
    const i32 i2 = b387d0(tr((float)t.w * c2), 0, t.w - 1);
    const V4 s2 = entry(t, wadd(i2, wmul(row, t.w)));
    return lerp(s1, s2, v7 - f);
}
inline V4 b44430(float x, float a, float b, GuestAddress tex) { return curve_row(x, a, b, tex, K().half); }
V4 b44290(float x, float a, float b, GuestAddress tex) {
    const V4 v = curve_row(x, a, b, tex, K().three_halves);
    const float d = dot4(v);
    if (d > 0.0f) return mul(splat(1.0f / std::sqrt(d)), v);
    return v;
}
/* b5fc40: sample of a table at (x, y) with clamped integer coordinates, interpolated in x */
V4 b5fc40(float x, float y, const Table &t) {
    const Constants &k = K();
    const float f = std::floor(x);
    const float a = f + k.half, frac = x - f, b = f + k.three_halves;
    V4 c = vi(tr(a), tr(y), tr(b), tr(y));
    const V4 lim = vi(t.w - 1, t.h - 1, t.w - 1, t.h - 1);
    for (int q = 0; q < 4; ++q) {
        if (c.i[q] < 0) c.i[q] = 0;                 /* pmaxsd 0 */
        if (c.i[q] > lim.i[q]) c.i[q] = lim.i[q];   /* pminsd */
    }
    const V4 s1 = entry(t, wadd(c.i[0], wmul(t.w, c.i[1])));
    const V4 s2 = entry(t, wadd(c.i[2], wmul(t.w, c.i[3])));
    return lerp(s1, s2, frac);
}

/* ---- quaternions ---- */
struct Rows { V4 m0, m1, m2; };
/* the expansion of a quaternion into three matrix rows (the same instruction sequence in b4aa40, b55b90 and b5a1e0) */
Rows quat_rows(const V4 &q) {
    const Constants &k = K();
    const V4 p12 = perm(q, 0x12), p36 = perm(q, 0x36), p09 = perm(q, 0x09), p2d = perm(q, 0x2d), p23 = perm(q, 0x23),
             p1c = perm(q, 0x1c), p38 = perm(q, 0x38), p07 = perm(q, 0x07);
    Rows r;
    r.m0 = add(add(mul(mul(p2d, p09), k.q6a0), mul(mul(p36, p12), k.q670)), k.q6d0);
    r.m1 = add(add(mul(mul(p23, p12), k.q680), mul(mul(p38, p09), k.q6b0)), k.q6e0);
    r.m2 = add(add(mul(mul(p07, p09), k.q6c0), mul(mul(p1c, p12), k.q690)), k.q6f0);
    return r;
}
/* 143090 + its tail call 100150: shortest-arc lerp of two quaternions, then the original's scale by 1 / |q|^2 */
V4 b143090(const V4 &a, const V4 &b, float t) {
    const Constants &k = K();
    const float dot = ((a.f[1] * b.f[1] + a.f[0] * b.f[0]) + a.f[2] * b.f[2]) + a.f[3] * b.f[3];
    const float omt = k.one - t;
    const float t2 = dot >= 0.0f ? t : flip(t);
    V4 o;
    o.f[3] = a.f[3] * omt + b.f[3] * t2;
    o.f[2] = a.f[2] * omt + b.f[2] * t2;
    o.f[1] = a.f[1] * omt + b.f[1] * t2;
    o.f[0] = a.f[0] * omt + b.f[0] * t2;
    const float s = ((o.f[0] * o.f[0] + o.f[1] * o.f[1]) + o.f[2] * o.f[2]) + o.f[3] * o.f[3];
    if (s < 0.0f || s > 0.0f) { /* ucomiss ... jz: skipped when zero or NaN */
        const float inv = k.one / s;
        o.f[0] = o.f[0] * inv; o.f[1] = o.f[1] * inv; o.f[2] = o.f[2] * inv; o.f[3] = o.f[3] * inv;
    }
    return o;
}
/* 14d2b0 (through 123350): the pair {sin, cos} of x, with the original's special angles and integer-range polynomial */
void sincos_b14cfd0(float x, float out[2]) {
    const Constants &k = K();
    const V4 sx = splat(x);
    const V4 m0 = pandn(k.sign, add(k.sc_offsets, sx)), m3 = pandn(k.sign, sub(sx, k.sc_offsets));
    const float eps = k.eps;
    if (!(m0.f[0] >= eps)) { out[0] = 0.0f; out[1] = 1.0f; return; }
    if (!(m0.f[1] > eps)) { out[0] = 1.0f; out[1] = 0.0f; return; }
    if (!(m0.f[2] > eps)) { out[0] = -1.0f; out[1] = 0.0f; return; }
    if (!(m0.f[3] > eps)) { out[0] = 0.0f; out[1] = -1.0f; return; }
    if (!(m3.f[3] > eps)) { out[0] = 0.0f; out[1] = -1.0f; return; }
    V4 r4 = k.sc_magic, r2 = k.sc_signlo, r5 = v4(x, 0, 0, 0), r6 = v4(0, 0, 0, 0), r7 = r6, r0, r1, r3;
    r5.f[0] = r5.f[0] * k.inv2pi;
    r1 = r5; r1.f[0] = r1.f[0] + r4.f[0];
    r1 = psub(r1, k.sc_magic2);
    r0 = cvt4(r1);
    r1 = r7;
    r5.f[0] = r5.f[0] - r0.f[0];
    r5.f[0] = r5.f[0] * k.c2p22;
    r5.f[0] = r5.f[0] + r4.f[0];
    r4 = k.sc_quad;
    r5 = psub(r5, k.sc_magic2);
    r1 = pcmpgt(r1, r5);
    r7 = psub(r7, r5);
    r7 = pand(r7, r1);
    r2 = pand(r2, r1);
    r0 = r1;
    r2 = pxor(r2, r6);
    r1 = k.sc_half;
    r0 = pandn(r0, r5);
    r7 = padd(r7, r0);
    r0 = r4;
    r3 = pcmpgt(r7, r4);
    r0 = pand(r0, r3);
    r3 = punpckl(r3, r3);
    r3 = pand(r3, k.sc_signs1);
    r7 = psub(r7, r0);
    r3 = pxor(r3, r2);
    r4 = psub(r4, r7);
    r0 = pcmpgt(r7, r1);
    r4 = pand(r4, r0);
    r5 = punpckl(r0, r0);
    r0 = pandn(r0, r7);
    r5 = pand(r5, k.sc_signs2);
    r4 = padd(r4, r0);
    r0 = k.sc_c1;
    r5 = pxor(r5, r3);
    r1 = psub(r1, r4);
    r4 = punpckl(r4, r1);
    r2 = cvt4(r4);
    r2 = mul(r2, k.sc_scale);
    r3 = mul(r2, r2);
    r1 = r3;
    r3 = shufps(r3, r3, 0x50);
    r1 = mul(r1, r2);
    r1 = punpckl(r1, r2);
    r1 = mul(r1, r3);
    r3 = mul(r3, r3);
    r0 = mul(r0, r1);
    r3 = mul(r3, r1);
    r3 = mul(r3, k.sc_c2);
    r3 = add(r3, r0);
    r3 = haddps(r3, r3);
    r3 = add(r3, r2);
    r3 = pxor(r3, r5);
    out[0] = r3.f[0];
    out[1] = r3.f[1];
}

/* ---- the closure ---- */
/* The context block the builder passes to its curve samplers: {emitter +0xbc, emitter +0xcc, &emitter table +0x1b8}. */
struct Ctx { float bc, cc; GuestAddress tex; };

/* b562d0 / b55000: a curve sampled at the age fraction, on table row y_num / height */
inline V4 curve_at(const Ctx &a, float agefrac, float y_num) {
    const Table t = table(a.tex);
    return b5fd60(agefrac, y_num / (float)t.h, a.cc, a.bc, a.tex);
}

/* b56460: texture-sheet cell and scroll of one of the two sheet layers (mode 0 none, 1 sheet animation, 2 curve) */
struct SheetIn { V4 v9; float v10[2]; i32 i11[2], i12[2], i13[2]; V4 v14; V4 pvec; };
struct SheetOut { V4 o15, o16; u32 o17[2]; };
SheetOut b56460(u32 mode, bool a5flag, bool f21, bool fe4, const Ctx &a, i32 age, i32 life, const SheetIn &in) {
    const Constants &k = K();
    SheetOut o;
    const float agef = (float)age, lifef = (float)life;
    o.o17[0] = o.o17[1] = 0;
    if (mode == 0) {
        o.o15 = splat(k.zero);
        o.o16 = splat(k.zero);
        return o;
    }
    if (mode == 2) {
        const Table t = table(a.tex);
        const float yfac = k.c6_5 / (float)t.h, x7 = agef / lifef;
        V4 r = b5fe80(x7, yfac, a.cc, a.bc, a.tex);
        r = add(r, mul(in.pvec, k.curve_sign));
        r = maxps(r, k.curve_lo);
        r = minps(r, k.curve_hi);
        o.o15 = r;
        o.o16 = splat(k.zero);
        return o;
    }
    const V4 x1 = mul(splat(agef), in.v9);
    V4 x11 = add(in.pvec, splat(k.one_b));
    const V4 t = tr4(in.pvec);
    const float x4 = k.one / in.v10[0], x10 = k.one / in.v10[1];
    const float x2 = x10 * agef;
    x11 = sub(x11, floor4(x11));
    const float a11x = (float)in.i11[0];
    x11 = add(x11, x1);
    const float x1s = x4 * agef;
    float x5 = a11x * x1s;
    const float a11y = (float)in.i11[1];
    float x6 = a11y * x2;
    const float ft2 = (float)t.i[2], ft0 = (float)t.i[0];
    x6 = x6 + ft2;
    x5 = x5 + ft0;
    i32 r12 = tr(x6), edx = tr(x5), r11 = 0, r14 = 0;
    if (!a5flag) {
        float x4b = x4 * lifef;
        if (fe4) x4b = x4b - k.one;
        const float x10b = x10 * lifef;
        r11 = tr(a11x * x4b + ft0);
        r14 = tr(a11y * x10b + ft2);
        if (r11 < edx) edx = r11;
        if (!(r14 >= r12)) r12 = r14;
    }
    const i32 cols = in.i12[0], rows = in.i12[1], d13x = in.i13[0], d13y = in.i13[1];
    const i32 r8 = wadd(edx % cols, t.i[1]);
    const i32 r9 = wadd(t.i[3], r12 % rows);
    const V4 x3 = add(mul(cvt4(vi(r8 % d13x, r8 / d13x, r9 % d13y, r9 / d13y)), in.v14), x11);
    V4 x2v;
    if (!f21) {
        x2v = splat(k.zero);
    } else {
        x6 = x6 + k.one;
        x5 = x5 + k.one;
        i32 r8b = tr(x6), eax = tr(x5);
        if (!a5flag) {
            if (r11 < eax) eax = r11;
            if (!(r14 >= r8b)) r8b = r14;
        }
        V4 xx1 = add(v4(x1s, x2, 0.0f, 0.0f), splat(k.one_b));
        const i32 ecx = wadd(eax % cols, t.i[1]);
        const i32 r8c = wadd(t.i[3], r8b % rows);
        x2v = add(mul(cvt4(vi(ecx % d13x, ecx / d13x, r8c % d13y, r8c / d13y)), in.v14), x11);
        xx1 = sub(xx1, floor4(xx1));
        o.o17[0] = xx1.u[0];
        o.o17[1] = xx1.u[1];
    }
    o.o15 = mul(x3, k.sheet_sign);
    o.o16 = mul(x2v, k.sheet_sign);
    return o;
}
inline bool sheet_divisors_ok(const SheetIn &in) {
    const i32 d[4] = {in.i12[0], in.i12[1], in.i13[0], in.i13[1]};
    for (i32 x : d)
        if (x == 0 || x == -1) return false;
    return true;
}

/* b55130: colour, optionally multiplied by or added to a colour curve, through the sRGB-to-linear table */
V4 b55130(const V4 &color, float agefrac, float s, float d, GuestAddress tex, bool f27, bool f3) {
    const Constants &k = K();
    V4 x3;
    if (f27 || f3) {
        const Table t = table(tex);
        const V4 r = b5fe80(agefrac, k.c4_5 / (float)t.h, s, d, tex);
        x3 = f27 ? mul(r, color) : add(r, color);
    } else {
        x3 = color;
    }
    const V4 hi = ld4(image_address(0x1c91dc0)), lo = ld4(image_address(0x1c91db0));
    V4 x1 = mul(hi, x3);
    x1 = maxps(x1, lo);
    x1 = minps(x1, hi);
    const V4 idx = tr4(x1);
    const GuestAddress lut = image_address(0x1c919b0);
    return v4(ldf(lut + (u64)(i64)idx.i[0] * 4u), ldf(lut + (u64)(i64)idx.i[1] * 4u), ldf(lut + (u64)(i64)idx.i[2] * 4u), x3.f[3]);
}

/* b56010: keyframed position + rotation of an animation track at time t (n frames per loop, 63 key segments) */
struct Pose { V4 pos, quat; };
Pose b56010(float t, u32 n, GuestAddress obj, bool flag) {
    const Constants &k = K();
    const float x0 = (float)ldi(obj + 0x82c);
    float x6 = t - x0;
    x6 = x6 / (float)(i64)(u64)n;
    const float f = std::floor(x6);
    x6 = (x6 - f) * k.c63;
    const float c = std::ceil(x6);
    const i32 esi = tr(c);
    const float x3 = c - x6;
    const i32 prev = esi <= 0 ? 0 : esi - 1;
    const u64 at = (u64)((i64)esi * 32), before = (u64)((i64)prev * 32);
    Pose p;
    if (ldi(obj + 0x824) == esi && flag) {
        const float f2 = std::floor(x6);
        const float m = ldf(obj + 0x828);
        x6 = x6 - f2;
        if (!(m >= k.one)) x6 = x6 / (k.one - m);
        p.pos = lerp(ld4(obj + before), ld4(obj + at), x6);
        p.quat = b143090(ld4(obj + 0x10 + before), ld4(obj + 0x10 + at), x6);
    } else {
        p.pos = lerp(ld4(obj + at), ld4(obj + before), x3);
        p.quat = b143090(ld4(obj + 0x10 + at), ld4(obj + 0x10 + before), x3);
    }
    return p;
}
/* b38500: the particle's animation track pose; the result is the original's AL (whether the track pose is used) */
bool b38500(float mat[12], Pose &anim, GuestAddress src48, i32 age, i32 birth, bool en, u32 n, float e8, float e4ac, GuestAddress track,
            bool f27) {
    const Constants &k = K();
    if (en && track) {
        float t = (float)age * e8 + (float)birth;
        if (t >= e4ac || !(e8 >= k.one)) {
            t = t < e4ac ? t : e4ac;
            anim = b56010(t, n, track, f27);
            static const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            std::memcpy(mat, id, sizeof id);
            return true;
        }
        anim.pos = anim.quat = v4(0, 0, 0, 0);
        std::memcpy(mat, guest_ptr<void>(src48), 48);
        return false;
    }
    anim.pos = anim.quat = v4(0, 0, 0, 0);
    std::memcpy(mat, guest_ptr<void>(src48), 48);
    return en;
}

/* b63060: rotation curve: two quaternion samples at the age fraction, lerped (zero when both are degenerate) */
V4 b63060(float x, float s, float d, GuestAddress tex) {
    const Constants &k = K();
    const Table t = table(tex);
    const float v7 = s * x, f = std::floor(v7), inv = k.one / d;
    const float b = (f + k.three_halves) * inv, a = (f + k.half) * inv, yy = k.c5_5 / (float)t.h;
    const V4 sa = b63560(a, yy, t), sb = b63560(b, yy, t);
    if (fabs32(dot4(sa)) > k.eps || fabs32(dot4(sb)) > k.eps) return b143090(sa, sb, v7 - f);
    return v4(0, 0, 0, 0);
}
/* b5a1e0: the particle position rotated by the rotation curve (or unchanged) */
V4 b5a1e0(const V4 &pt, float agefrac, float cc, float bc, GuestAddress tex, bool flag) {
    if (!flag) return pt;
    const Rows r = quat_rows(b63060(agefrac, cc, bc, tex));
    const float px = pt.f[0], py = pt.f[1], pz = pt.f[2];
    V4 o;
    o.f[0] = ((r.m0.f[0] * px + r.m0.f[1] * py) + r.m0.f[2] * pz) + r.m0.f[3];
    o.f[1] = ((r.m1.f[0] * px + r.m1.f[1] * py) + r.m1.f[2] * pz) + r.m1.f[3];
    o.f[2] = ((r.m2.f[0] * px + r.m2.f[1] * py) + r.m2.f[2] * pz) + r.m2.f[3];
    o.f[3] = 1.0f;
    return o;
}

/* b55b90: velocity offset of a particle (speed along its direction through the emitter rotation, drift, the track
   rotation or the track matrix, the emitter velocity / acceleration, x 1000) */
V4 b55b90(bool dl, bool f7, bool anim_on, const float a5[3], const float a6[3], float a7, float a8, GuestAddress dir, const float a10[3],
          i32 age, const V4 xform[2], float a14, const Pose &anim, float a15, const float a16[12]) {
    const Constants &k = K();
    const float agef = (float)age;
    if (!f7) return v4(0, 0, 0, 0);
    float sp;
    if (!(agef >= a15)) sp = a8 - agef * a14;
    else { sp = a8 - a7; sp = sp > k.speed_floor ? sp : k.speed_floor; }
    const float ox = sp * ldf(dir), oy = sp * ldf(dir + 4), oz = sp * ldf(dir + 8);
    const Rows e = quat_rows(xform[1]);
    const float rx = (e.m0.f[1] * oy + e.m0.f[0] * ox) + e.m0.f[2] * oz;
    const float ry = (e.m1.f[1] * oy + e.m1.f[0] * ox) + e.m1.f[2] * oz;
    const float rz = (e.m2.f[1] * oy + e.m2.f[0] * ox) + e.m2.f[2] * oz;
    const float x = agef * a10[0] + rx, y = agef * a10[1] + ry, z = agef * a10[2] + rz;
    float nx, ny, nz;
    if (anim_on && dl) {
        const Rows n = quat_rows(anim.quat);
        nx = (n.m0.f[0] * x + n.m0.f[1] * y) + n.m0.f[2] * z;
        ny = (n.m1.f[0] * x + n.m1.f[1] * y) + n.m1.f[2] * z;
        nz = (n.m2.f[0] * x + n.m2.f[1] * y) + n.m2.f[2] * z;
    } else {
        const float *m = a16;
        nx = (y * m[1] + x * m[0]) + z * m[2];
        nz = (y * m[9] + x * m[8]) + z * m[10];
        ny = (y * m[5] + x * m[4]) + z * m[6];
    }
    V4 out;
    out.f[1] = ((agef * a6[1]) + a5[1]) + ny;
    out.f[0] = ((agef * a6[0]) + a5[0]) + nx;
    out.f[2] = ((agef * a6[2]) + a5[2]) + nz;
    out.f[3] = 0.0f;
    return mul(out, k.mm_scale);
}

/* b554e0 (with b5fb50): the screen-aligned rotation frame of a particle: the direction of its projected motion,
   rotated about z by the angle sz */
void b554e0(float rot[12], bool dl, GuestAddress world, const V4 &v, const float p[3], float sz) {
    const Constants &k = K();
    if (!dl) {
        static const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        std::memcpy(rot, id, sizeof id);
        return;
    }
    float m[12];
    std::memcpy(m, guest_ptr<void>(world), 48);
    const float px = p[0], py = p[1], pz = p[2];
    const float wz = ((px * m[8] + py * m[9]) + pz * m[10]) + m[11];
    const float wx = ((m[0] * px + m[1] * py) + m[2] * pz) + m[3];
    const float wy = ((m[4] * px + m[5] * py) + m[6] * pz) + m[7];
    const float qx = px + v.f[0], qy = py + v.f[1], qz = pz + v.f[2];
    const float w2x = ((m[0] * qx + m[1] * qy) + m[2] * qz) + m[3];
    const float w2y = ((m[4] * qx + m[5] * qy) + m[6] * qz) + m[7];
    const float w2z = ((m[8] * qx + m[9] * qy) + m[10] * qz) + m[11];
    const float ez = fabs32(wz) > k.eps ? wz : k.eps_axis;
    const float e2z = fabs32(w2z) > k.eps ? w2z : k.eps_axis;
    const float i1 = k.one / e2z, i0 = k.one / ez;
    const float dx = wx * i0 - w2x * i1, dy = wy * i0 - w2y * i1;
    const float l2 = dy * dy + dx * dx;
    float dir[3];
    if (fabs32(l2) > k.eps) {
        const float inv = k.one / std::sqrt(l2);
        dir[0] = dx * inv; dir[1] = dy * inv; dir[2] = inv * 0.0f;
    } else {
        dir[0] = 0.0f; dir[1] = 1.0f; dir[2] = 0.0f;
    }
    float sc[2];
    sincos_b14cfd0(sz, sc);
    const float a = sc[0], b = sc[1], na = flip(a);
    const float rx = (dir[1] * na + dir[0] * b) + dir[2] * 0.0f;
    const float ry = (dir[0] * a + dir[1] * b) + dir[2] * 0.0f;
    const float rz = dir[2];
    rot[0] = ry - rz * 0.0f; rot[1] = rx; rot[2] = 0.0f; rot[3] = 0.0f;
    rot[4] = rz * 0.0f - rx; rot[5] = ry; rot[6] = 0.0f; rot[7] = 0.0f;
    rot[8] = rx * 0.0f - ry * 0.0f; rot[9] = rz; rot[10] = 1.0f; rot[11] = 0.0f;
}

/* b42610 (with b43100): the instance colour: the draw tint (or white, or the tint x emitter scale), the draw alpha in w,
   times the particle colour */
V4 b42610(const V4 &color, GuestAddress em, GuestAddress dp, float a6) {
    const Constants &k = K();
    const u32 e0 = ldu(em + 0xe0);
    const V4 tint = ld4(ldq(dp + 0x38) + 0x10);
    V4 l = k.white;
    if (!((e0 >> 25) & 1)) l = tint;
    if ((e0 >> 12) & 1) {
        const float s = ldf(em + 0x178);
        l = v4(s * tint.f[0], s * tint.f[1], s * tint.f[2], s * tint.f[3]);
    }
    if (!((ldu(em + 0xe8) >> 10) & 1)) { l.f[0] = l.f[0] * a6; l.f[1] = l.f[1] * a6; l.f[2] = l.f[2] * a6; }
    l.f[3] = ldf(dp + 8);
    return mul(l, color);
}

/* ---- b4aa40 ---- */
/* false when the call must run translated (an integer divisor the original would fault or overflow on) */
bool build(GuestAddress builder, GuestAddress dp, i32 count, GuestAddress arg4, bool arg5, float arg6) {
    const Constants &k = K();
    const GuestAddress em = ldq(builder);
    const u32 dp3 = ldu(dp + 0xc);
    const u32 mode1 = b68cb0((dp3 >> 4) & 1, (dp3 >> 25) & 1), mode2 = b68cb0((dp3 >> 4) & 1, false);

    /* the emitter-constant inputs of the two sheet layers */
    const V4 e20 = tr4(ld4(em + 0x20)), e30 = tr4(ld4(em + 0x30)), e40 = tr4(ld4(em + 0x40));
    SheetIn sh1, sh2;
    sh1.v9 = ld4(em + 0x70); sh1.v10[0] = ldf(em + 0x10); sh1.v10[1] = ldf(em + 0x14);
    sh1.i11[0] = e40.i[0]; sh1.i11[1] = e40.i[1]; sh1.i12[0] = e20.i[0]; sh1.i12[1] = e20.i[1];
    sh1.i13[0] = e30.i[0]; sh1.i13[1] = e30.i[1]; sh1.v14 = ld4(em + 0x50);
    sh2.v9 = ld4(em + 0x80); sh2.v10[0] = ldf(em + 0x18); sh2.v10[1] = ldf(em + 0x1c);
    sh2.i11[0] = e40.i[2]; sh2.i11[1] = e40.i[3]; sh2.i12[0] = e20.i[2]; sh2.i12[1] = e20.i[3];
    sh2.i13[0] = e30.i[2]; sh2.i13[1] = e30.i[3]; sh2.v14 = ld4(em + 0x60);

    const i32 period_a = ldi(em + 0x1a0);
    if (period_a == 0 || period_a == -1) return false;
    if (arg5) { const i32 p = ldi(em + 0x1a4); if (p == 0 || p == -1) return false; }
    if ((mode1 == 1 && !sheet_divisors_ok(sh1)) || (mode2 == 1 && !sheet_divisors_ok(sh2))) return false;

    const i32 dp0 = ldi(dp);
    const i32 cur_mod = dp0 % period_a;
    const u32 em4_trunc = (u32)tr64(ldf(em + 4));
    const Ctx a{ldf(em + 0xbc), ldf(em + 0xcc), em + 0x1b8};
    const float em_c = ldf(em + 0xc), em_8 = ldf(em + 8), em_4ac = ldf(em + 0x4ac);
    const float b[3] = {ldf(em + 0xb0), ldf(em + 0xb4), ldf(em + 0xb8)}, c[3] = {ldf(em + 0xc0), ldf(em + 0xc4), ldf(em + 0xc8)};
    const bool fe4 = (ldu(em + 0xe4) >> 27) & 1, f21 = (dp3 >> 21) & 1;
    i32 q = 0, period = 0;
    if (arg5) {
        period = ldi(em + 0x1a4);
        q = dp0 / period;
        if (q <= 0) period = 0;
    }
    i32 n = count;
    const i32 cap = ldi(em + 0x204);
    if (cap < n) n = cap;

    for (i32 i = 0; i < n; ++i) {
        const GuestAddress out = ldq(builder + 0x70) + (u64)i * 0xd0u;
        const GuestAddress ps = ldq(em + 0x290) + (u64)i * 0x90u;
        const i32 cur = wsub(ldi(dp), wmul(q, ldi(em + 0x1a4)));
        const i32 life = tr(ldf(ps + 0x2c)), birth = tr(ldf(ps + 0xc));
        const i32 age = b56280(birth, cur, period);
        if (age < 0 || age >= life) {
            stu(out + 0x1c, 0);
            stq(out, 0);
            stq(out + 8, 0);
            continue;
        }
        const u32 d3 = ldu(dp + 0xc);
        u32 flags = age == 0 ? 0u : ldu(out + 0x1c);
        const float agef = (float)age, agefrac = agef / (float)life;

        sh1.pvec = ld4(ps + 0x50);
        const SheetOut s1 = b56460(mode1, arg5, f21, fe4, a, age, life, sh1);
        sh2.pvec = ld4(ps + 0x60);
        const SheetOut s2 = b56460(mode2, arg5, f21, fe4, a, age, life, sh2);

        /* size curve (b562d0), colour (b55130), alpha curve (b55000) */
        const V4 size_curve = (d3 >> 2) & 1 ? curve_at(a, agefrac, k.c2_5) : v4(0, 0, 0, 0);
        const float sz = size_curve.f[2] * ldf(ps + 0x88) + ldf(ps + 0x78);
        V4 packed, bytes;
        packed.u[0] = packed.u[1] = packed.u[2] = packed.u[3] = ldu(ps + 0x1c);
        {   /* pshufb with the mask at 0x140f0a0 */
            const unsigned char *src = reinterpret_cast<const unsigned char *>(packed.u);
            const unsigned char *msk = reinterpret_cast<const unsigned char *>(k.pshufb_rgba.u);
            unsigned char *dst = reinterpret_cast<unsigned char *>(bytes.u);
            for (int j = 0; j < 16; ++j) dst[j] = msk[j] & 0x80 ? 0 : src[msk[j] & 15];
        }
        const V4 color_in = mul(cvt4(bytes), splat(k.inv255));
        const V4 color_lin = b55130(color_in, agefrac, a.cc, a.bc, a.tex, (d3 >> 27) & 1, (d3 >> 3) & 1);
        const V4 alpha_curve = (d3 >> 8) & 1 ? curve_at(a, agefrac, k.c3_5) : v4(1, 1, 1, 1);

        float sx = size_curve.f[0] * ldf(ps + 0x80), sy = size_curve.f[1] * ldf(ps + 0x84);
        if ((d3 >> 28) & 1) { sx = sx * ldf(ps + 0x70); sy = sy * ldf(ps + 0x74); }
        else { sx = sx + ldf(ps + 0x70); sy = sy + ldf(ps + 0x74); }
        const float tri = ((agef + k.one) * agef) * k.half;
        const i32 abs_birth = b45000(tr(ldf(ps + 0xc)), ldi(em + 0x1a4), q, cur);

        /* start position, optionally scaled by the emission-time table (b5fc40) */
        float px = ldf(ps), py = ldf(ps + 4), pz = ldf(ps + 8);
        if (((ldu(em + 0xe8) >> 22) & 1) && ldi(em + 0x490) > 0) {
            const Table t = table(em + 0x1b8);
            const float x = ((float)wsub(abs_birth, ldi(em + 0x48c)) / (float)ldi(em + 0x490)) * (float)t.w;
            const V4 m = b5fc40(x, 7.5f, t);
            px = m.f[0] * px; py = m.f[1] * py; pz = m.f[2] * pz;
        }
        /* distance travelled along the start direction (d5) and the emitter velocity (L), with drag */
        const V4 vel = mul(ld4(dp + 0x18), splat(ldf(em + 0x184)));
        const float len = std::sqrt(dot4(pand(vel, k.mask_xyz)));
        float L = len * k.inv3000;
        const float p3c = ldf(ps + 0x3c), p4c = ldf(ps + 0x4c);
        float v11 = p3c, T = (float)life, a14 = 0.0f, d5;
        if (!(p3c < 0.0f || p3c > 0.0f)) { /* ucomiss ... jnz: zero or NaN */
            d5 = p4c * agef;
            L = L * agef;
        } else {
            if ((d3 >> 19) & 1) { T = p3c; v11 = p4c; }
            else T = em_c;
            const float r7 = (v11 / p4c) * L;
            const float inv = k.one / T;
            const float x1 = v11 * inv, x6 = r7 * inv;
            a14 = x1;
            if (!(agef >= T) || ((d3 >> 20) & 1)) {
                d5 = p4c * agef - x1 * tri;
                L = L * agef - x6 * tri;
            } else {
                const float x2 = L * T;
                const float x4 = ((T + k.one) * T) * k.half;
                const float l8 = L - r7, x5 = T * p4c, x3 = agef - T;
                L = (x2 - x4 * x6) + l8 * x3;
                d5 = (x5 - x4 * x1) + (p4c - v11) * x3;
            }
        }
        px = px + d5 * ldf(ps + 0x10);
        pz = pz + d5 * ldf(ps + 0x18);
        py = py + d5 * ldf(ps + 0x14);

        /* the emitter transform: fixed (identity), keyframed curve (b439b0) or the emitter's own (b44600) */
        V4 xform[2];
        if ((ldu(em + 0xe8) >> 26) & 1) {
            xform[0] = v4(0, 0, 0, 0);
            xform[1] = k.quat_identity;
        } else {
            if ((d3 >> 1) & 1) {
                const V4 e380 = ld4(em + 0x380), e390 = ld4(em + 0x390), e3a0 = ld4(em + 0x3a0);
                const float f1 = (float)wsub(cur_mod, age), f2 = (float)abs_birth;
                V4 x6 = add(mul(splat(f1), e390), k.phase_bias);
                x6 = sub(x6, floor4(x6));
                V4 x1 = mul(sub(splat(f2), e380), e390);
                x1 = por(pand(x1, e3a0), pandn(e3a0, x6));
                xform[0] = b44430(x1.f[0], a.cc, a.bc, a.tex);
                xform[1] = b44290(x1.f[1], a.cc, a.bc, a.tex);
            } else {
                xform[0] = v4(ldf(em + 0x90), ldf(em + 0x94), ldf(em + 0x98), 1.0f);
                xform[1] = ld4(em + 0xa0);
            }
            const Rows r = quat_rows(xform[1]);
            const float X = (((py * r.m0.f[1] + px * r.m0.f[0]) + pz * r.m0.f[2]) + r.m0.f[3]) + xform[0].f[0];
            const float Y = (((py * r.m1.f[1] + px * r.m1.f[0]) + pz * r.m1.f[2]) + r.m1.f[3]) + xform[0].f[1];
            const float Z = xform[0].f[2] + (((py * r.m2.f[1] + px * r.m2.f[0]) + pz * r.m2.f[2]) + r.m2.f[3]);
            px = X; py = Y; pz = Z;
        }
        px = px + tri * ldf(ps + 0x20);
        py = py + tri * ldf(ps + 0x24);
        pz = pz + tri * ldf(ps + 0x28);
        const V4 res = b5a1e0(v4(px, py, pz, 1.0f), agefrac, a.cc, a.bc, a.tex, (d3 >> 5) & 1);

        /* the draw scale, the animation track, the velocity offset */
        const V4 scale = mul(ld4(dp + 0x40), ld4(ldq(dp + 0x38)));
        const float lx = res.f[0] * scale.f[0], ly = res.f[1] * scale.f[1], lz = res.f[2] * scale.f[2];
        float mat[12];
        Pose anim;
        const bool anim_on = b38500(mat, anim, ldq(dp + 0x28), age, birth, d3 & 1, em4_trunc, em_8, em_4ac, arg4, (d3 >> 27) & 1);
        const float a10[3] = {ldf(ps + 0x20), ldf(ps + 0x24), ldf(ps + 0x28)};
        const V4 voff = b55b90(true, (d3 >> 7) & 1, anim_on, c, b, v11, p4c, ps + 0x10, a10, age, xform, a14, anim, T, mat);

        float X, Y, Z;
        if (anim_on) {
            const Rows r = quat_rows(anim.quat);
            X = anim.pos.f[0] + (((ly * r.m0.f[1] + lx * r.m0.f[0]) + lz * r.m0.f[2]) + r.m0.f[3]);
            Y = anim.pos.f[1] + (((ly * r.m1.f[1] + lx * r.m1.f[0]) + lz * r.m1.f[2]) + r.m1.f[3]);
            Z = anim.pos.f[2] + (((ly * r.m2.f[1] + lx * r.m2.f[0]) + lz * r.m2.f[2]) + r.m2.f[3]);
        } else {
            X = ((ly * mat[1] + lx * mat[0]) + lz * mat[2]) + mat[3];
            Y = ((ly * mat[5] + lx * mat[4]) + lz * mat[6]) + mat[7];
            Z = ((ly * mat[9] + lx * mat[8]) + lz * mat[10]) + mat[11];
        }

        /* acceleration (b43040: optionally rotated by the track matrix) and the emitter velocity */
        const V4 scale2 = mul(ld4(dp + 0x40), ld4(ldq(dp + 0x38)));
        const float ai[3] = {(tri * b[0] + c[0] * agef) * scale2.f[0], (tri * b[1] + c[1] * agef) * scale2.f[1],
                             (tri * b[2] + c[2] * agef) * scale2.f[2]};
        float acc[3] = {ai[0], ai[1], ai[2]};
        if ((ldu(dp + 0xc) >> 24) & 1) {
            float m2[12];
            std::memcpy(m2, guest_ptr<void>(ldq(dp + 0x28)), 48);
            acc[0] = (ai[1] * m2[1] + ai[0] * m2[0]) + ai[2] * m2[2];
            acc[1] = (ai[0] * m2[4] + ai[1] * m2[5]) + ai[2] * m2[6];
            acc[2] = (ai[0] * m2[8] + ai[1] * m2[9]) + ai[2] * m2[10];
        }
        X = (X + acc[0]) + vel.f[0] * L;
        Y = (Y + acc[1]) + vel.f[1] * L;
        Z = (Z + acc[2]) + vel.f[2] * L;

        const V4 rgba = b42610(color_lin, em, dp, arg6);
        const GuestAddress world = ldq(dp + 0x30);
        float w[12];
        std::memcpy(w, guest_ptr<void>(world), 48);
        const float W0 = ((Y * w[1] + X * w[0]) + Z * w[2]) + w[3];
        const float W2 = ((X * w[8] + Y * w[9]) + Z * w[10]) + w[11];
        const float W1 = ((X * w[4] + Y * w[5]) + Z * w[6]) + w[7];
        float rot[12];
        const float lp[3] = {X, Y, Z};
        b554e0(rot, (ldu(dp + 0xc) >> 7) & 1, world, voff, lp, sz);

        /* the instance record */
        stu(out + 0x1c, flags | 1u);
        stf(out + 0x10, X); stf(out + 0x14, Y); stf(out + 0x18, Z);
        stf(out + 0x20, W0); stf(out + 0x24, W1); stf(out + 0x28, W2); stu(out + 0x2c, 0x3f800000u);
        const float alpha = (ldu(dp + 0xc) >> 8) & 1 ? (alpha_curve.f[3] > k.inv255 ? alpha_curve.f[3] : k.inv255) : k.inv255;
        stf(out + 0x30, sx); stf(out + 0x34, sy); stf(out + 0x38, sz); stf(out + 0x3c, alpha);
        st4(out, rgba);
        stf(out + 0xb0, rot[0]); stf(out + 0xb4, rot[1]); stf(out + 0xb8, rot[2]);
        stf(out + 0xc0, rot[4]); stf(out + 0xc4, rot[5]); stf(out + 0xc8, rot[6]);
        st4(out + 0x40, s1.o15); st4(out + 0x60, s2.o15); st4(out + 0x50, s1.o16); st4(out + 0x70, s2.o16);
        stu(out + 0x80, s1.o17[0]); stu(out + 0x84, s1.o17[1]); stu(out + 0x88, s2.o17[0]); stu(out + 0x8c, s2.o17[1]);
        stq(out + 0x90, 0); stq(out + 0x98, 0); stq(out + 0xa0, 0); stq(out + 0xa8, 0);
        stu(out + 0xbc, 0); stu(out + 0xcc, 0);
    }
    return true;
}

/* ---- registry binding ---- */
constexpr std::uint32_t kParticleBuilder = 0xb4aa40;
constexpr std::size_t kRecord = 0xd0;
/* the callee-saved registers of the Microsoft x64 convention, as offsets in cpu_t */
constexpr unsigned kSavedGpr[8] = {0x18, 0x28, 0x30, 0x38, 0xa0, 0xa8, 0xb0, 0xb8}; /* RBX RBP RSI RDI R12..R15 */
constexpr std::size_t kSavedBytes = 8 * 8 + 10 * 16;                                  /* + XMM6..XMM15 */

void serve_builder(GuestCall &call) {
    const u32 bits = (u32)call.arg(5);
    float arg6;
    std::memcpy(&arg6, &bits, 4);
    if (!build(call.arg(0), call.arg(1), call.arg_i32(2), call.arg(3), call.arg_bool(4), arg6)) {
        Registry::instance().run_translated_body(call.state(), kParticleBuilder); /* performs the guest ret itself */
        return;
    }
    call.finish();
}
const Binding kBindings[] = {
    {kParticleBuilder, "particle group instance builder (native)", serve_builder, Result::None, true},
};

class ParticleSubsystem final : public Subsystem {
public:
    const char *id() const override { return "particles"; }
    const Binding *bindings(std::size_t &count) const override { count = 1; return kBindings; }
    /* compare: the output records of this call */
    void prepare(cpu *s, std::uint32_t) override {
        state_ = s;
        out_ = 0;
        out_bytes_ = 0;
        GuestCall call(s);
        const GuestAddress builder = call.arg(0);
        if (!builder) return;
        const GuestAddress em = ldq(builder), out = ldq(builder + 0x70);
        if (!em || !out) return;
        i32 n = call.arg_i32(2);
        const i32 cap = ldi(em + 0x204);
        if (cap < n) n = cap;
        if (n <= 0) return;
        out_ = out;
        out_bytes_ = (std::size_t)n * kRecord;
    }
    std::size_t state_size() const override { return kSavedBytes + out_bytes_; }
    void capture(unsigned char *o) const override {
        const unsigned char *r = reinterpret_cast<const unsigned char *>(state_);
        for (unsigned g = 0; g < 8; ++g) std::memcpy(o + 8 * g, r + kSavedGpr[g], 8);
        for (unsigned x = 0; x < 10; ++x) std::memcpy(o + 64 + 16 * x, r + reg::XMM0 + 0x40 * (6 + x), 16);
        if (out_bytes_) std::memcpy(o + kSavedBytes, guest_ptr<unsigned char>(out_), out_bytes_);
    }
    /* the registry puts the register file back itself; the records are the only guest memory the builder writes */
    void restore(const unsigned char *in) override {
        if (out_bytes_) std::memcpy(guest_ptr<unsigned char>(out_), in + kSavedBytes, out_bytes_);
    }
    void describe(std::size_t offset, char *text, std::size_t size) const override {
        static const char *const gpr[8] = {"RBX", "RBP", "RSI", "RDI", "R12", "R13", "R14", "R15"};
        if (offset < 64) std::snprintf(text, size, "%s", gpr[offset / 8]);
        else if (offset < kSavedBytes) std::snprintf(text, size, "XMM%zu", 6 + (offset - 64) / 16);
        else {
            const std::size_t at = offset - kSavedBytes;
            std::snprintf(text, size, "particle record %zu +0x%zx", at / kRecord, at % kRecord);
        }
    }
    void set_dry_run(bool) override {}
    bool take_inconclusive() override { return false; }

private:
    /* per thread: the job workers compare their own calls at the same time as the main thread */
    static thread_local cpu *state_;
    static thread_local GuestAddress out_;
    static thread_local std::size_t out_bytes_;
};
thread_local cpu *ParticleSubsystem::state_ = nullptr;
thread_local GuestAddress ParticleSubsystem::out_ = 0;
thread_local std::size_t ParticleSubsystem::out_bytes_ = 0;
} // namespace

Subsystem &particle_subsystem() {
    static ParticleSubsystem subsystem;
    return subsystem;
}
} // namespace fgo::native
