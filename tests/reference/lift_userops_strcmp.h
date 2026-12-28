/* Instruction semantics the P-code of the image leaves opaque (CALLOTHER operations), implemented once for
 * every runner: the SSE2 / SSSE3 / SSE4.1 / F16C operations that occur in ago.exe.
 *
 *   int reference_lift_userop(const char *op, void *out, int out_size, int nargs, const void **args)
 *
 * returns 1 when it served the operation. args[i] points at operand i, args[nargs] at an array of the operand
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
#ifndef LIFT_USEROPS_REFERENCE_H
#define LIFT_USEROPS_REFERENCE_H

#include <string.h>

typedef struct reference_v128 { unsigned char b[16]; } reference_v128;

static inline reference_v128 ref_lu_arg(const void *p, int size) {
    reference_v128 v;
    memset(&v, 0, sizeof v);
    memcpy(&v, p, size > 16 ? 16 : (size_t)size);
    return v;
}
static inline float ref_lu_f(const reference_v128 *v, int i) { float f; memcpy(&f, v->b + 4 * i, 4); return f; }
static inline void ref_lu_setf(reference_v128 *v, int i, float f) { memcpy(v->b + 4 * i, &f, 4); }
static inline double ref_lu_d(const reference_v128 *v, int i) { double f; memcpy(&f, v->b + 8 * i, 8); return f; }
static inline void ref_lu_setd(reference_v128 *v, int i, double f) { memcpy(v->b + 8 * i, &f, 8); }
static inline unsigned ref_lu_u32(const reference_v128 *v, int i) { unsigned x; memcpy(&x, v->b + 4 * i, 4); return x; }
static inline void ref_lu_set32(reference_v128 *v, int i, unsigned x) { memcpy(v->b + 4 * i, &x, 4); }
static inline unsigned short ref_lu_u16(const reference_v128 *v, int i) { unsigned short x; memcpy(&x, v->b + 2 * i, 2); return x; }
static inline void ref_lu_set16(reference_v128 *v, int i, unsigned short x) { memcpy(v->b + 2 * i, &x, 2); }

static inline float ref_lu_round(float x, int mode) { /* 0 nearest-even, 1 toward -inf, 2 toward +inf, 3 toward zero */
    switch (mode & 3) {
        case 1: return __builtin_floorf(x);
        case 2: return __builtin_ceilf(x);
        case 3: return __builtin_truncf(x);
        default: return __builtin_rintf(x); /* the host rounding mode is nearest-even: nothing in the runner changes it */
    }
}

/* IEEE binary32 -> binary16 with the given rounding (0 nearest-even, 1 down, 2 up, 3 toward zero) */
static inline unsigned short ref_lu_half(float f, int mode) {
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

static inline int reference_lift_userop(const char *op, void *out, int out_size, int nargs, const void **args) {
    if (nargs < 2 || !out) return 0;
    const unsigned char *size = (const unsigned char *)args[nargs];
    reference_v128 a = ref_lu_arg(args[0], size[0]), b = ref_lu_arg(args[1], size[1]), r;
    unsigned imm = 0;
    if (nargs > 2) memcpy(&imm, args[2], size[2] > 4 ? 4 : size[2]);
    imm &= 0xFF;
    memset(&r, 0, sizeof r);
    if (!strcmp(op, "dpps")) {
        float t[4], sum;
        for (int i = 0; i < 4; ++i) t[i] = (imm >> (4 + i)) & 1 ? ref_lu_f(&a, i) * ref_lu_f(&b, i) : 0.0f;
        sum = (t[0] + t[1]) + (t[2] + t[3]);
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, (imm >> i) & 1 ? sum : 0.0f);
    } else if (!strcmp(op, "blendps")) {
        for (int i = 0; i < 4; ++i) ref_lu_set32(&r, i, (imm >> i) & 1 ? ref_lu_u32(&b, i) : ref_lu_u32(&a, i));
    } else if (!strcmp(op, "pmulld")) {
        for (int i = 0; i < 4; ++i) ref_lu_set32(&r, i, ref_lu_u32(&a, i) * ref_lu_u32(&b, i));
    } else if (!strcmp(op, "sqrtps")) {
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, __builtin_sqrtf(ref_lu_f(&b, i)));
    } else if (!strcmp(op, "rsqrtps")) {
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, 1.0f / __builtin_sqrtf(ref_lu_f(&b, i)));
    } else if (!strcmp(op, "rcpps")) {
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, 1.0f / ref_lu_f(&b, i));
    } else if (!strcmp(op, "rcpss")) {
        r = a;
        ref_lu_setf(&r, 0, 1.0f / ref_lu_f(&b, 0));
    } else if (!strcmp(op, "rsqrtss")) {
        r = a;
        ref_lu_setf(&r, 0, 1.0f / __builtin_sqrtf(ref_lu_f(&b, 0)));
    } else if (!strcmp(op, "minps")) { /* the second operand is returned when either is a NaN or both are zero */
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, ref_lu_f(&a, i) < ref_lu_f(&b, i) ? ref_lu_f(&a, i) : ref_lu_f(&b, i));
    } else if (!strcmp(op, "maxps")) {
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, ref_lu_f(&a, i) > ref_lu_f(&b, i) ? ref_lu_f(&a, i) : ref_lu_f(&b, i));
    } else if (!strcmp(op, "divps")) {
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, ref_lu_f(&a, i) / ref_lu_f(&b, i));
    } else if (!strcmp(op, "divpd")) {
        for (int i = 0; i < 2; ++i) ref_lu_setd(&r, i, ref_lu_d(&a, i) / ref_lu_d(&b, i));
    } else if (!strcmp(op, "insertps")) { /* a 4-byte source is a memory operand: its only element is inserted */
        unsigned src = size[1] == 4 ? ref_lu_u32(&b, 0) : ref_lu_u32(&b, (int)(imm >> 6));
        r = a;
        ref_lu_set32(&r, (int)((imm >> 4) & 3), src);
        for (int i = 0; i < 4; ++i)
            if ((imm >> i) & 1) ref_lu_set32(&r, i, 0);
    } else if (!strcmp(op, "pmaddwd")) {
        for (int i = 0; i < 4; ++i)
            ref_lu_set32(&r, i, (unsigned)((int)(short)ref_lu_u16(&a, 2 * i) * (int)(short)ref_lu_u16(&b, 2 * i)) +
                                (unsigned)((int)(short)ref_lu_u16(&a, 2 * i + 1) * (int)(short)ref_lu_u16(&b, 2 * i + 1)));
    } else if (!strcmp(op, "packssdw")) {
        for (int i = 0; i < 8; ++i) {
            int v = (int)ref_lu_u32(i < 4 ? &a : &b, i & 3);
            ref_lu_set16(&r, i, (unsigned short)(short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v));
        }
    } else if (!strcmp(op, "pshufb")) {
        for (int i = 0; i < 16; ++i) r.b[i] = b.b[i] & 0x80 ? 0 : a.b[b.b[i] & 15];
    } else if (!strcmp(op, "pshuflw")) {
        r = b;
        for (int i = 0; i < 4; ++i) ref_lu_set16(&r, i, ref_lu_u16(&b, (int)((imm >> (2 * i)) & 3)));
    } else if (!strcmp(op, "pshufhw")) {
        r = b;
        for (int i = 0; i < 4; ++i) ref_lu_set16(&r, 4 + i, ref_lu_u16(&b, 4 + (int)((imm >> (2 * i)) & 3)));
    } else if (!strcmp(op, "pmovzxwd")) {
        for (int i = 0; i < 4; ++i) ref_lu_set32(&r, i, ref_lu_u16(&b, i));
    } else if (!strcmp(op, "pmovsxwd")) {
        for (int i = 0; i < 4; ++i) ref_lu_set32(&r, i, (unsigned)(int)(short)ref_lu_u16(&b, i));
    } else if (!strcmp(op, "pmovzxbd")) {
        for (int i = 0; i < 4; ++i) ref_lu_set32(&r, i, b.b[i]);
    } else if (!strcmp(op, "pmovzxbw")) {
        for (int i = 0; i < 8; ++i) ref_lu_set16(&r, i, b.b[i]);
    } else if (!strcmp(op, "pmovsxdq")) {
        for (int i = 0; i < 2; ++i) {
            long long v = (int)ref_lu_u32(&b, i);
            memcpy(r.b + 8 * i, &v, 8);
        }
    } else if (!strcmp(op, "pabsd")) {
        for (int i = 0; i < 4; ++i) {
            int v = (int)ref_lu_u32(&b, i);
            ref_lu_set32(&r, i, v < 0 ? 0u - (unsigned)v : (unsigned)v);
        }
    } else if (!strcmp(op, "roundps")) {
        for (int i = 0; i < 4; ++i) ref_lu_setf(&r, i, ref_lu_round(ref_lu_f(&b, i), imm & 4 ? 0 : (int)(imm & 3)));
    } else if (!strcmp(op, "movmskps")) {
        unsigned m = 0;
        for (int i = 0; i < 4; ++i) m |= (ref_lu_u32(&b, i) >> 31) << i;
        ref_lu_set32(&r, 0, m);
    } else if (!strcmp(op, "movmskpd")) {
        unsigned m = (unsigned)(b.b[7] >> 7) | (unsigned)(b.b[15] >> 7) << 1;
        ref_lu_set32(&r, 0, m);
    } else if (!strcmp(op, "vcvtps2ph_f16c")) { /* (source, imm8): four halves in the low quadword, the rest zero */
        unsigned m = 0;
        memcpy(&m, args[1], 1);
        for (int i = 0; i < 4; ++i) ref_lu_set16(&r, i, ref_lu_half(ref_lu_f(&a, i), m & 4 ? 0 : (int)(m & 3)));
    } else return 0;
    memcpy(out, &r, out_size > 16 ? 16 : (size_t)out_size);
    return 1;
}

#endif
