/* Translated-code side of tests/guest_memory_order.cpp: the exact LD / ST / LOCK-bracket macros the translated pool uses
   (memory_instr.h with FGO_LIFT_GENERATED_CODE), wrapped in small functions shaped like lowered instructions. */
#define FGO_LIFT_GENERATED_CODE 1
#include "memory_instr.h"

unsigned long long gmo_test_retries, gmo_test_unsupported, gmo_test_violations;
void fgo_lift_atomic_enter(cpu_t *s, u64 address, unsigned bytes, unsigned rva, unsigned kind) {
    (void)s; (void)rva; (void)kind;
    if (!fgo_guest_atomic_supported(address, bytes)) __atomic_fetch_add(&gmo_test_unsupported, 1, __ATOMIC_RELAXED);
}
void fgo_lift_atomic_retry(cpu_t *s) { (void)s; __atomic_fetch_add(&gmo_test_retries, 1, __ATOMIC_RELAXED); }
void fgo_lift_atomic_violation(cpu_t *s, u64 address, unsigned bytes) {
    (void)s; (void)address; (void)bytes;
    __atomic_fetch_add(&gmo_test_violations, 1, __ATOMIC_RELAXED);
}

/* ordinary accesses */
u64 gmo_load(u64 a, unsigned bytes) {
    cpu_t *s = 0; LIFT_ATOMIC_LOCALS (void)s; (void)lift_atomic_tx;
    switch (bytes) {
    case 1: return LD8(a);
    case 2: return LD16(a);
    case 4: return LD32(a);
    default: return LD64(a);
    }
}
void gmo_store(u64 a, unsigned bytes, u64 v) {
    cpu_t *s = 0; LIFT_ATOMIC_LOCALS (void)s; (void)lift_atomic_tx;
    switch (bytes) {
    case 1: ST8(a, v); break;
    case 2: ST16(a, v); break;
    case 4: ST32(a, v); break;
    default: ST64(a, v); break;
    }
}
u128 gmo_load128(u64 a) { return LD128(a); }
void gmo_store128(u64 a, u128 v) { ST128(a, v); }

/* LOCK XADD r/m, r: RAX := old value. One function per width, as the lowering emits them. */
#define GMO_XADD(N, T, LD, ST) \
    u64 gmo_lock_xadd##N(cpu_t *s, u64 a, u64 add) { \
        LIFT_ATOMIC_LOCALS \
        fgo_lift_atomic_begin(s, a, sizeof(T), 0x100##N, 0); \
        { T old = (T)LD(a); ST(a, (T)(old + (T)add)); R64(0) = old; } \
        fgo_lift_atomic_end(s); \
        return R64(0); \
    }
GMO_XADD(8, u8, LD8, ST8)
GMO_XADD(16, u16, LD16, ST16)
GMO_XADD(32, u32, LD32, ST32)
GMO_XADD(64, u64, LD64, ST64)
/* LOCK CMPXCHG r/m32, r32: ZF (returned) and RAX as the instruction leaves them; no store when not equal. */
int gmo_lock_cmpxchg32(cpu_t *s, u64 a, u32 expected, u32 desired) {
    LIFT_ATOMIC_LOCALS
    int zf;
    R32(0) = expected;
    fgo_lift_atomic_begin(s, a, 4, 0x2000, 0);
    { u32 cur = LD32(a); if (cur == R32(0)) { ST32(a, desired); zf = 1; } else { R32(0) = cur; zf = 0; } }
    fgo_lift_atomic_end(s);
    return zf;
}
/* XCHG r/m64, r64 */
u64 gmo_xchg64(cpu_t *s, u64 a, u64 v) {
    LIFT_ATOMIC_LOCALS
    fgo_lift_atomic_begin(s, a, 8, 0x3000, 2);
    { u64 old = LD64(a); ST64(a, v); R64(0) = old; }
    fgo_lift_atomic_end(s);
    return R64(0);
}
/* A store-only bracket (host XCHG without a read) */
void gmo_xchg_store32(cpu_t *s, u64 a, u32 v) {
    LIFT_ATOMIC_LOCALS
    fgo_lift_atomic_begin(s, a, 4, 0x4000, 2);
    ST32(a, v);
    fgo_lift_atomic_end(s);
}
/* LOCK OR [a], 0: the common x86 idiom for a full barrier */
void gmo_lock_or0(cpu_t *s, u64 a) {
    LIFT_ATOMIC_LOCALS
    fgo_lift_atomic_begin(s, a, 4, 0x5000, 0);
    { u32 v = LD32(a); ST32(a, v | 0); }
    fgo_lift_atomic_end(s);
}
int gmo_ordered_build(void) { return FGO_GUEST_ORDERED; }
