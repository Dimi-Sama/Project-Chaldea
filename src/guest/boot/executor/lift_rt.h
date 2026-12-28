/* Runtime contract for C emitted by scripts/ghidra/LiftPcode.java.
 *
 * Guest CPU state is an explicit structure. Register bytes sit at the offsets of Ghidra's x86-64
 * register space (RAX 0x0, RCX 0x8, RDX 0x10, RBX 0x18, RSP 0x20, ... R8 0x80 ..., flags from 0x200,
 * XMM0 0x1200 in 0x40-byte steps); see regs.tsv written next to the emitted code.
 * Guest memory is reached through GADDR(). The default is the identity mapping, which is what
 * fixed-base hosting of the original data sections at 0x140000000 gives.
 * The file is freestanding: no libc headers, so it compiles for any little-endian clang target.
 */
#ifndef LIFT_RT_H
#define LIFT_RT_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef unsigned __int128 u128;
typedef signed char i8;
typedef short i16;
typedef int i32;
typedef long long i64;
typedef __int128 i128;
#ifndef LIFT_HAVE_STDINT
typedef u8 uint8_t;
#endif

typedef u8 __attribute__((may_alias)) u8_a;
typedef u16 __attribute__((may_alias, aligned(1))) u16_a;
typedef u32 __attribute__((may_alias, aligned(1))) u32_a;
typedef u64 __attribute__((may_alias, aligned(1))) u64_a;
typedef u128 __attribute__((may_alias, aligned(1))) u128_a;

#ifndef LIFT_REG_BYTES
#define LIFT_REG_BYTES 0x2000
#endif

/* A runtime may append per-thread guest state (for example exception dispatch state) to the CPU structure. */
#ifndef LIFT_CPU_EXTRA
#define LIFT_CPU_EXTRA
#endif

typedef struct cpu {
    u8 r[LIFT_REG_BYTES];
    LIFT_CPU_EXTRA
} cpu_t;

#ifndef GADDR
#define GADDR(a) ((u8 *)(unsigned long long)(a))
#endif

#define R8(o) (*(u8_a *)(s->r + (o)))
#define R16(o) (*(u16_a *)(s->r + (o)))
#define R32(o) (*(u32_a *)(s->r + (o)))
#define R64(o) (*(u64_a *)(s->r + (o)))
#define R128(o) (*(u128_a *)(s->r + (o)))
#define U8(o) (*(u8_a *)(u + (o)))
#define U16(o) (*(u16_a *)(u + (o)))
#define U32(o) (*(u32_a *)(u + (o)))
#define U64(o) (*(u64_a *)(u + (o)))
#define U128(o) (*(u128_a *)(u + (o)))
#define M8(a) (*(u8_a *)GADDR(a))
#define M16(a) (*(u16_a *)GADDR(a))
#define M32(a) (*(u32_a *)GADDR(a))
#define M64(a) (*(u64_a *)GADDR(a))
#define M128(a) (*(u128_a *)GADDR(a))

/* p-code shift semantics: a shift count of the operand width or more gives 0 (or the sign fill) */
#define SHL(T, a, b) ((u64)(b) >= sizeof(T) * 8 ? (T)0 : (T)((T)(a) << (b)))
#define SHR(T, a, b) ((u64)(b) >= sizeof(T) * 8 ? (T)0 : (T)((T)(a) >> (b)))
#define SAR(T, a, b) ((u64)(b) >= sizeof(T) * 8 ? (T)((T)(a) < 0 ? -1 : 0) : (T)((T)(a) >> (b)))

/* division by zero raises #DE on the guest; the hook decides what the host does */
void guest_fault(cpu_t *s, const char *what);
#define UDIV(a, b) ((b) == 0 ? (guest_fault(s, "div0"), (a)) : (a) / (b))
#define UREM(a, b) ((b) == 0 ? (guest_fault(s, "div0"), (a)) : (a) % (b))
#define SDIV(a, b) ((b) == 0 ? (guest_fault(s, "div0"), (a)) : (a) / (b))
#define SREM(a, b) ((b) == 0 ? (guest_fault(s, "div0"), (a)) : (a) % (b))

static inline u32 lift_popcnt(u128 x, int size) {
    (void)size;
    return (u32)(__builtin_popcountll((u64)x) + __builtin_popcountll((u64)(x >> 64)));
}
static inline u32 lift_lzcnt(u128 x, int size) {
    u32 n = 0;
    int bits = size * 8;
    for (int i = bits - 1; i >= 0; --i) {
        if ((x >> i) & 1) break;
        ++n;
    }
    return n;
}
#define POPCNT(x, size) lift_popcnt((u128)(x), (size))
#define LZCNT(x, size) lift_lzcnt((u128)(x), (size))

static inline float f32(u32 x) { float f; __builtin_memcpy(&f, &x, 4); return f; }
static inline double f64(u64 x) { double f; __builtin_memcpy(&f, &x, 8); return f; }
static inline u32 b32(float f) { u32 x; __builtin_memcpy(&x, &f, 4); return x; }
static inline u64 b64(double f) { u64 x; __builtin_memcpy(&x, &f, 8); return x; }

#define FABS32(x) __builtin_fabsf(x)
#define FABS64(x) __builtin_fabs(x)
#define FSQRT32(x) __builtin_sqrtf(x)
#define FSQRT64(x) __builtin_sqrt(x)
#define FCEIL32(x) __builtin_ceilf(x)
#define FCEIL64(x) __builtin_ceil(x)
#define FFLOOR32(x) __builtin_floorf(x)
#define FFLOOR64(x) __builtin_floor(x)
#define FROUND32(x) __builtin_rintf(x)
#define FROUND64(x) __builtin_rint(x)

/* x86 truncating conversions return the "integer indefinite" value when out of range or NaN */
static inline i32 lift_trunc32(double x) {
    if (!(x > -2147483649.0 && x < 2147483648.0)) return (i32)0x80000000u;
    return (i32)x;
}
static inline i64 lift_trunc64(double x) {
    if (!(x >= -9223372036854775808.0 && x < 9223372036854775808.0)) return (i64)0x8000000000000000ull;
    return (i64)x;
}
#define FTRUNC8(x) lift_trunc32((double)(x))
#define FTRUNC16(x) lift_trunc32((double)(x))
#define FTRUNC32(x) lift_trunc32((double)(x))
#define FTRUNC64(x) lift_trunc64((double)(x))

/* services the generated code needs from the runtime */
void call_indirect(cpu_t *s, u64 guest_target, u32 site_rva);   /* guest function pointer -> lifted function */
void import_call(cpu_t *s, u32 iat_slot_rva);                   /* statically identified import: host ABI adapter */
void gl_call(cpu_t *s, u32 slot_rva);                           /* late-bound graphics entry: backend adapter */
void unresolved_jump(cpu_t *s, u64 guest_target);               /* jump-table value outside the recovered case set */
void callother(cpu_t *s, const char *op, void *out, int out_size, int nargs, const void **args);
/* A forced include may wrap every call of an opaque operation. portable_instr.h does: the hottest SSE operations of a
 * battle (about 140,000 per frame on the main thread) are computed in place by the same lane code the runtime
 * uses (lift_userops.h), chosen when the pool is compiled; every other operation still calls the runtime. */
#ifdef LIFT_CALLOTHER
#ifdef FGO_LIFT_INLINE_USEROPS
#include "lift_userops.h"
static inline __attribute__((always_inline)) void lift_callother_inline(cpu_t *s, const char *op, void *out, int out_size, int nargs, const void **args) {
    int id = !__builtin_strcmp(op, "dpps") ? LU_DPPS : !__builtin_strcmp(op, "blendps") ? LU_BLENDPS : !__builtin_strcmp(op, "rsqrtps") ? LU_RSQRTPS :
             !__builtin_strcmp(op, "insertps") ? LU_INSERTPS : !__builtin_strcmp(op, "maxps") ? LU_MAXPS : !__builtin_strcmp(op, "minps") ? LU_MINPS :
             !__builtin_strcmp(op, "sqrtps") ? LU_SQRTPS : !__builtin_strcmp(op, "pshufb") ? LU_PSHUFB : LU_NONE;
    if (id != LU_NONE && lift_userop_id(id, out, out_size, nargs, args)) return;
    (callother)(s, op, out, out_size, nargs, args);
}
#endif
#define callother(s, op, out, out_size, nargs, args) LIFT_CALLOTHER(s, op, out, out_size, nargs, args)
#endif

/* Hooks. A runtime may predefine any of them (for example through a forced include) to instrument
 * execution; the defaults are the plain semantics. */
#ifndef LIFT_ENTER
#define LIFT_ENTER(rva)
#endif
#ifndef DCALL
#define DCALL(f, site) f(s)                                     /* direct guest call or tail call */
#endif
#ifndef CALL_IND
#define CALL_IND(s, t, site) call_indirect((s), (u64)(t), (site))
#endif
#ifndef TAILCALL_IND
#define TAILCALL_IND(s, t, site) call_indirect((s), (u64)(t), (site))
#endif
#ifndef LIFT_COND
#define LIFT_COND(c) (c)                                        /* condition of a guest conditional branch */
#endif
#ifndef LIFT_SWITCH
#define LIFT_SWITCH(site)                                       /* about to dispatch a recovered jump table */
#endif
#ifndef FR
#define FR(o) R8(o)                                             /* read of a guest flag byte */
#define FW(o) R8(o)                                             /* write (lvalue) of a guest flag byte */
#endif
#ifndef LD8
#define LD8(a) M8(a)
#define LD16(a) M16(a)
#define LD32(a) M32(a)
#define LD64(a) M64(a)
#define LD128(a) M128(a)
#define ST8(a, v) (M8(a) = (v))
#define ST16(a, v) (M16(a) = (v))
#define ST32(a, v) (M32(a) = (v))
#define ST64(a, v) (M64(a) = (v))
#define ST128(a, v) (M128(a) = (v))
#endif
#ifndef GR8
/* operands at a fixed guest address (globals): read value / write lvalue */
#define GR8(a) M8(a)
#define GR16(a) M16(a)
#define GR32(a) M32(a)
#define GR64(a) M64(a)
#define GR128(a) M128(a)
#define GW8(a) M8(a)
#define GW16(a) M16(a)
#define GW32(a) M32(a)
#define GW64(a) M64(a)
#define GW128(a) M128(a)
#endif
#ifndef IMPORT_CALL
#define IMPORT_CALL(s, slot) import_call((s), (slot))
#endif
#ifndef GL_CALL
#define GL_CALL(s, slot) gl_call((s), (slot))
#endif
#define UNRESOLVED_JUMP(s, t) unresolved_jump((s), (u64)(t))

/* Landing pad emitted at the end of every function (label lift_eh). A runtime with guest exception
 * handling makes every call site branch there while an exception is in flight; the frame then either
 * continues at one of its catch continuation addresses or returns to its caller. Without such a runtime
 * the pad is unreachable. */
#ifndef LIFT_EH_BEGIN
#define LIFT_EH_BEGIN(rva) switch ((u64)0) {
#define LIFT_EH_RESUME(va, label) case va: goto label;
#define LIFT_EH_END(rva) default: return; }
#endif

#endif
