/* Instruction semantics the P-code of the image leaves opaque (CALLOTHER operations), implemented once for
 * every runner: the SSE2 / SSSE3 / SSE4.1 / F16C operations that occur in ago.exe.
 *
 *   int lift_userop(const char *op, void *out, int out_size, int nargs, const void **args)
 *
 * returns 1 when it served the operation (operations are classified by lu_op, below). args[i] points at operand i, args[nargs] at an array of the operand
 * sizes in bytes (emitted by LiftPcode.java from the BOOT-R1 revision on): the same instruction takes a
 * register (16 bytes) or a narrower memory operand. Operand order is Ghidra's: (destination, source[, imm8]).
 *
 * Every lane is computed in plain C, in the order the instruction set reference gives, so results do not depend
 * on the host. Exceptions, stated where they occur: the reciprocal estimates (RCPPS, RCPSS, RSQRTPS, RSQRTSS)
 * are table-driven on real processors and differ between vendors; here they are the correctly rounded
 * single-precision quotient, which is within the documented error bound but not bit-equal to any one processor.
 * ROUNDPS and VCVTPS2PH with "use MXCSR" selected assume round-to-nearest-even (the image writes MXCSR in one
 * function only).
 */
#ifndef LIFT_USEROPS_H
#define LIFT_USEROPS_H

#include <string.h>

typedef struct lift_v128 { unsigned char b[16]; } lift_v128;

static inline lift_v128 lu_arg(const void *p, int size) {
    lift_v128 v;
    memset(&v, 0, sizeof v);
    memcpy(&v, p, size > 16 ? 16 : (size_t)size);
    return v;
}
static inline float lu_f(const lift_v128 *v, int i) { float f; memcpy(&f, v->b + 4 * i, 4); return f; }
static inline void lu_setf(lift_v128 *v, int i, float f) { memcpy(v->b + 4 * i, &f, 4); }
static inline double lu_d(const lift_v128 *v, int i) { double f; memcpy(&f, v->b + 8 * i, 8); return f; }
static inline void lu_setd(lift_v128 *v, int i, double f) { memcpy(v->b + 8 * i, &f, 8); }
static inline unsigned lu_u32(const lift_v128 *v, int i) { unsigned x; memcpy(&x, v->b + 4 * i, 4); return x; }
static inline void lu_set32(lift_v128 *v, int i, unsigned x) { memcpy(v->b + 4 * i, &x, 4); }
static inline unsigned short lu_u16(const lift_v128 *v, int i) { unsigned short x; memcpy(&x, v->b + 2 * i, 2); return x; }
static inline void lu_set16(lift_v128 *v, int i, unsigned short x) { memcpy(v->b + 2 * i, &x, 2); }

static inline float lu_round(float x, int mode) { /* 0 nearest-even, 1 toward -inf, 2 toward +inf, 3 toward zero */
    switch (mode & 3) {
        case 1: return __builtin_floorf(x);
        case 2: return __builtin_ceilf(x);
        case 3: return __builtin_truncf(x);
        default: return __builtin_rintf(x); /* the host rounding mode is nearest-even: nothing in the runner changes it */
    }
}

/* IEEE binary32 -> binary16 with the given rounding (0 nearest-even, 1 down, 2 up, 3 toward zero) */
static inline unsigned short lu_half(float f, int mode) {
    unsigned x;
    memcpy(&x, &f, 4);
    unsigned sign = (x >> 16) & 0x8000u, exp = (x >> 23) & 0xFF, man = x & 0x7FFFFFu;
    if (exp == 0xFF) return (unsigned short)(sign | 0x7C00u | (man ? 0x200u | (man >> 13) : 0)); /* infinity, quiet NaN keeping the payload top */
    if (exp == 0 && man == 0) return (unsigned short)sign;
    int e = (int)exp - 127;                       /* unbiased; a denormal source is far below the half range */
    unsigned long long m = exp ? (man | 0x800000u) : man; /* 24-bit significand, value = m * 2^(e-23) */
    if (!exp) e = -126;
    int shift;                                     /* how many low bits of m are dropped */
    unsigned he;
    if (e >= -14) { shift = 13; he = (unsigned)(e + 15); }
    else { shift = 13 + (-14 - e); he = 0; }
    unsigned long long kept, rest, halfway;
    if (shift >= 64) { kept = 0; rest = m ? 1 : 0; halfway = 2; }
    else { kept = m >> shift; rest = m & ((1ULL << shift) - 1); halfway = 1ULL << (shift - 1); }
    int up = 0;
    switch (mode & 3) {
        case 0: up = shift >= 64 ? 0 : (rest > halfway || (rest == halfway && (kept & 1))); break;
        case 1: up = sign && rest; break;
        case 2: up = !sign && rest; break;
        default: up = 0;
    }
    unsigned long long r = kept + (unsigned long long)up;
    unsigned out;
    if (he == 0) out = (unsigned)r;                /* subnormal or zero; a carry into bit 10 makes the smallest normal */
    else {
        if (r == 0x800) { r = 0x400; he++; }       /* significand overflowed to 2.0 */
        out = (he << 10) | ((unsigned)r & 0x3FFu);
    }
    if (he >= 31) {                                /* overflow: infinity, or the largest finite value when rounding toward zero */
        int to_inf = (mode & 3) == 0 || ((mode & 3) == 1 && sign) || ((mode & 3) == 2 && !sign);
        out = to_inf ? 0x7C00u : 0x7BFFu;
    }
    return (unsigned short)(sign | out);
}

/* The lifted code names each operation with a string literal, and one instruction is executed many thousands of times
 * per frame. The name is classified once per call site: a small per-thread cache maps the literal's address to the
 * operation, and every hit is still confirmed by comparing the name with the cached operation's name (one comparison
 * instead of up to one per operation), so a caller that passes a reused buffer is classified correctly too. */
enum { LU_NONE = 0, LU_DPPS, LU_BLENDPS, LU_PMULLD, LU_SQRTPS, LU_RSQRTPS, LU_RCPPS, LU_RCPSS, LU_RSQRTSS, LU_MINPS, LU_MAXPS, LU_DIVPS, LU_DIVPD, LU_INSERTPS, LU_PMADDWD, LU_PACKSSDW, LU_PSHUFB, LU_PSHUFLW, LU_PSHUFHW, LU_PMOVZXWD, LU_PMOVSXWD, LU_PMOVZXBD, LU_PMOVZXBW, LU_PMOVSXDQ, LU_PABSD, LU_ROUNDPS, LU_MOVMSKPS, LU_MOVMSKPD, LU_VCVTPS2PH_F16C, LU_COUNT };
static const char *const lu_names[LU_COUNT] = {"", "dpps", "blendps", "pmulld", "sqrtps", "rsqrtps", "rcpps", "rcpss", "rsqrtss", "minps", "maxps", "divps", "divpd", "insertps", "pmaddwd", "packssdw", "pshufb", "pshuflw", "pshufhw", "pmovzxwd", "pmovsxwd", "pmovzxbd", "pmovzxbw", "pmovsxdq", "pabsd", "roundps", "movmskps", "movmskpd", "vcvtps2ph_f16c"};
static inline int lu_op_by_name(const char *op) {
    for (int i = 1; i < LU_COUNT; ++i)
        if (!strcmp(op, lu_names[i])) return i;
    return LU_NONE;
}
static inline int lu_op(const char *op) {
    static __thread struct { const char *name; int id; } cache[64];
    const unsigned slot = (unsigned)(((unsigned long long)(size_t)op >> 3) & 63);
    if (cache[slot].name == op && cache[slot].id && !strcmp(op, lu_names[cache[slot].id])) return cache[slot].id;
    const int id = lu_op_by_name(op);
    cache[slot].name = op;
    cache[slot].id = id;
    return id;
}

/* The lane code of one operation, chosen by its id. The translated pool calls this directly for its hottest operations
 * (the name is a literal there, so the choice is made when the pool is compiled: portable_instr.h, lift_rt.h); the
 * runtime's callother reaches it through lift_userop below. Same code, same results.
 * Always inlined: at the pool's call sites (lift_callother_inline) the id and the operand sizes are compile-time
 * constants, so the switch and the operand copies fold to the one operation; out of line it was a call, a jump table and
 * byte copies per SSE instruction (4.8 % of the Steam Deck's guest thread, 8.7 % of an Odin 3 job worker). */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
static inline int lift_userop_id(int id, void *out, int out_size, int nargs, const void **args) {
    if (nargs < 2 || !out) return 0;
    const unsigned char *size = (const unsigned char *)args[nargs];
    lift_v128 a = lu_arg(args[0], size[0]), b = lu_arg(args[1], size[1]), r;
    unsigned imm = 0;
    if (nargs > 2) memcpy(&imm, args[2], size[2] > 4 ? 4 : size[2]);
    imm &= 0xFF;
    memset(&r, 0, sizeof r);
    switch (id) {
    case LU_DPPS: {
        float t[4], sum;
        for (int i = 0; i < 4; ++i) t[i] = (imm >> (4 + i)) & 1 ? lu_f(&a, i) * lu_f(&b, i) : 0.0f;
        sum = (t[0] + t[1]) + (t[2] + t[3]);
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, (imm >> i) & 1 ? sum : 0.0f);
        break;
    }
    case LU_BLENDPS: {
        for (int i = 0; i < 4; ++i) lu_set32(&r, i, (imm >> i) & 1 ? lu_u32(&b, i) : lu_u32(&a, i));
        break;
    }
    case LU_PMULLD: {
        for (int i = 0; i < 4; ++i) lu_set32(&r, i, lu_u32(&a, i) * lu_u32(&b, i));
        break;
    }
    case LU_SQRTPS: {
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, __builtin_sqrtf(lu_f(&b, i)));
        break;
    }
    case LU_RSQRTPS: {
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, 1.0f / __builtin_sqrtf(lu_f(&b, i)));
        break;
    }
    case LU_RCPPS: {
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, 1.0f / lu_f(&b, i));
        break;
    }
    case LU_RCPSS: {
        r = a;
        lu_setf(&r, 0, 1.0f / lu_f(&b, 0));
        break;
    }
    case LU_RSQRTSS: {
        r = a;
        lu_setf(&r, 0, 1.0f / __builtin_sqrtf(lu_f(&b, 0)));
        break;
    }
    case LU_MINPS: { /* the second operand is returned when either is a NaN or both are zero */
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, lu_f(&a, i) < lu_f(&b, i) ? lu_f(&a, i) : lu_f(&b, i));
        break;
    }
    case LU_MAXPS: {
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, lu_f(&a, i) > lu_f(&b, i) ? lu_f(&a, i) : lu_f(&b, i));
        break;
    }
    case LU_DIVPS: {
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, lu_f(&a, i) / lu_f(&b, i));
        break;
    }
    case LU_DIVPD: {
        for (int i = 0; i < 2; ++i) lu_setd(&r, i, lu_d(&a, i) / lu_d(&b, i));
        break;
    }
    case LU_INSERTPS: { /* a 4-byte source is a memory operand: its only element is inserted */
        unsigned src = size[1] == 4 ? lu_u32(&b, 0) : lu_u32(&b, (int)(imm >> 6));
        r = a;
        lu_set32(&r, (int)((imm >> 4) & 3), src);
        for (int i = 0; i < 4; ++i)
            if ((imm >> i) & 1) lu_set32(&r, i, 0);
        break;
    }
    case LU_PMADDWD: {
        for (int i = 0; i < 4; ++i)
            lu_set32(&r, i, (unsigned)((int)(short)lu_u16(&a, 2 * i) * (int)(short)lu_u16(&b, 2 * i)) +
                                (unsigned)((int)(short)lu_u16(&a, 2 * i + 1) * (int)(short)lu_u16(&b, 2 * i + 1)));
        break;
    }
    case LU_PACKSSDW: {
        for (int i = 0; i < 8; ++i) {
            int v = (int)lu_u32(i < 4 ? &a : &b, i & 3);
            lu_set16(&r, i, (unsigned short)(short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v));
        }
        break;
    }
    case LU_PSHUFB: {
        for (int i = 0; i < 16; ++i) r.b[i] = b.b[i] & 0x80 ? 0 : a.b[b.b[i] & 15];
        break;
    }
    case LU_PSHUFLW: {
        r = b;
        for (int i = 0; i < 4; ++i) lu_set16(&r, i, lu_u16(&b, (int)((imm >> (2 * i)) & 3)));
        break;
    }
    case LU_PSHUFHW: {
        r = b;
        for (int i = 0; i < 4; ++i) lu_set16(&r, 4 + i, lu_u16(&b, 4 + (int)((imm >> (2 * i)) & 3)));
        break;
    }
    case LU_PMOVZXWD: {
        for (int i = 0; i < 4; ++i) lu_set32(&r, i, lu_u16(&b, i));
        break;
    }
    case LU_PMOVSXWD: {
        for (int i = 0; i < 4; ++i) lu_set32(&r, i, (unsigned)(int)(short)lu_u16(&b, i));
        break;
    }
    case LU_PMOVZXBD: {
        for (int i = 0; i < 4; ++i) lu_set32(&r, i, b.b[i]);
        break;
    }
    case LU_PMOVZXBW: {
        for (int i = 0; i < 8; ++i) lu_set16(&r, i, b.b[i]);
        break;
    }
    case LU_PMOVSXDQ: {
        for (int i = 0; i < 2; ++i) {
            long long v = (int)lu_u32(&b, i);
            memcpy(r.b + 8 * i, &v, 8);
        }
        break;
    }
    case LU_PABSD: {
        for (int i = 0; i < 4; ++i) {
            int v = (int)lu_u32(&b, i);
            lu_set32(&r, i, v < 0 ? 0u - (unsigned)v : (unsigned)v);
        }
        break;
    }
    case LU_ROUNDPS: {
        for (int i = 0; i < 4; ++i) lu_setf(&r, i, lu_round(lu_f(&b, i), imm & 4 ? 0 : (int)(imm & 3)));
        break;
    }
    case LU_MOVMSKPS: {
        unsigned m = 0;
        for (int i = 0; i < 4; ++i) m |= (lu_u32(&b, i) >> 31) << i;
        lu_set32(&r, 0, m);
        break;
    }
    case LU_MOVMSKPD: {
        unsigned m = (unsigned)(b.b[7] >> 7) | (unsigned)(b.b[15] >> 7) << 1;
        lu_set32(&r, 0, m);
        break;
    }
    case LU_VCVTPS2PH_F16C: { /* (source, imm8): four halves in the low quadword, the rest zero */
        unsigned m = 0;
        memcpy(&m, args[1], 1);
        for (int i = 0; i < 4; ++i) lu_set16(&r, i, lu_half(lu_f(&a, i), m & 4 ? 0 : (int)(m & 3)));
        break;
    }
    default: return 0;
    }
    memcpy(out, &r, out_size > 16 ? 16 : (size_t)out_size);
    return 1;
}
static inline int lift_userop(const char *op, void *out, int out_size, int nargs, const void **args) {
    if (nargs < 2 || !out) return 0;
    return lift_userop_id(lu_op(op), out, out_size, nargs, args);
}

#endif
