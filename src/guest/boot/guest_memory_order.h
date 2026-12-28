#ifndef FGO_GUEST_MEMORY_ORDER_H
#define FGO_GUEST_MEMORY_ORDER_H
/* Guest memory accesses with the x86-64 memory model on any host (C and C++; translated code, host adapters, tests).
 *
 * The translated image was compiled for x86-TSO: loads are not reordered with older loads, stores are not reordered
 * with older loads or stores, a store may become visible after a younger load (store buffer), every store is
 * multi-copy atomic, LOCK-prefixed instructions and XCHG are atomic and full barriers, and naturally aligned 1/2/4/8-byte
 * accesses (and any access that stays inside one cache line) are single-copy atomic.
 *
 * x86-64 host (FGO_GUEST_HOST_TSO): every guest access is one plain host access of the same width; the processor gives
 * the model by itself. This is the validated Windows / Linux / Steam Deck / PS4 path and is unchanged.
 *
 * Other hosts (AArch64; FGO_GUEST_ORDERED): the standard TSO mapping, per access, no global lock:
 *   load  -> load-acquire  (LDAR; LDAPR when built with +rcpc, whose RCpc semantics are exactly "a younger load may
 *            not pass this one, an older store-release may": TSO's single relaxation);
 *   store -> store-release (STLR): ordered after every older load and store;
 *   LOCK / XCHG -> sequentially consistent compare-and-swap / swap (CASAL / SWPAL with LSE, else LDAXR/STLXR), followed
 *            by a full DMB ISH so the instruction is a full barrier like on x86 (conservative);
 *   MFENCE and the "no store" end of a bracket -> DMB ISH.
 * Load-acquire / store-release require natural alignment on AArch64. An unaligned guest access is a plain access with
 * an explicit barrier on the ordering side (load: DMB ISHLD after; store: DMB ISH before), which gives the same ordering.
 * Its single-copy atomicity is that of the host: with FEAT_LSE2 (ARMv8.4) any access inside 16 bytes is atomic, as on
 * x86 inside a cache line; without it an unaligned access may tear. MSVC code places shared words at natural alignment.
 * 16-byte accesses: an aligned one is LDP/STP of two X registers (single-copy atomic with FEAT_LSE2, as SSE MOVAPS is on
 * current x86 processors); other ones are one Q-register access. Either way with the barrier of its side.
 * An unaligned LOCK operand that stays inside an aligned 8-byte (or 16-byte) word is committed by a CAS of that whole
 * word, exactly; one that crosses a 16-byte boundary has no exact host equivalent: fgo_guest_atomic_supported says so
 * and the caller stops with a diagnostic instead of executing it non-atomically.
 *
 * FGO_GUEST_ORDERED=1 can be forced on an x86-64 host: the code paths (alignment split, word CAS) then run on x86, which
 * is how the focused tests exercise them there; the barriers compile to nothing (x86 needs none). */
#include <stdint.h>

#if defined(__x86_64__) || defined(_M_X64)
#define FGO_GUEST_HOST_TSO 1
#else
#define FGO_GUEST_HOST_TSO 0
#endif
#ifndef FGO_GUEST_ORDERED
#if FGO_GUEST_HOST_TSO
#define FGO_GUEST_ORDERED 0
#else
#define FGO_GUEST_ORDERED 1
#endif
#endif

#define FGO_GMO_INLINE static inline __attribute__((always_inline))
typedef uint16_t __attribute__((may_alias, aligned(1))) fgo_gmo_u16a;
typedef uint32_t __attribute__((may_alias, aligned(1))) fgo_gmo_u32a;
typedef uint64_t __attribute__((may_alias, aligned(1))) fgo_gmo_u64a;
typedef long long fgo_gmo_vector __attribute__((vector_size(16), aligned(1), may_alias));
typedef unsigned __int128 fgo_gmo_u128;

/* Full barrier: x86 MFENCE / a LOCK instruction's ordering. */
FGO_GMO_INLINE void fgo_guest_full_fence(void) {
#if defined(__x86_64__)
    __asm__ __volatile__("lock; orq $0,(%%rsp)" ::: "memory", "cc");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

#define FGO_GMO_ALIGNED(p, n) __builtin_expect((((uintptr_t)(p)) & ((n)-1)) == 0, 1)
#if FGO_GUEST_ORDERED
#define FGO_GMO_ACCESS(N, T, TA) \
    FGO_GMO_INLINE T fgo_guest_load##N(const void *p) { \
        if (FGO_GMO_ALIGNED(p, sizeof(T))) return __atomic_load_n((const volatile T *)p, __ATOMIC_ACQUIRE); \
        T v = *(const volatile TA *)p; \
        __atomic_thread_fence(__ATOMIC_ACQUIRE); \
        return v; \
    } \
    FGO_GMO_INLINE void fgo_guest_store##N(void *p, T v) { \
        if (FGO_GMO_ALIGNED(p, sizeof(T))) { __atomic_store_n((volatile T *)p, v, __ATOMIC_RELEASE); return; } \
        __atomic_thread_fence(__ATOMIC_RELEASE); \
        *(volatile TA *)p = v; \
    }
FGO_GMO_INLINE uint8_t fgo_guest_load8(const void *p) { return __atomic_load_n((const volatile uint8_t *)p, __ATOMIC_ACQUIRE); }
FGO_GMO_INLINE void fgo_guest_store8(void *p, uint8_t v) { __atomic_store_n((volatile uint8_t *)p, v, __ATOMIC_RELEASE); }
#else
#define FGO_GMO_ACCESS(N, T, TA) \
    FGO_GMO_INLINE T fgo_guest_load##N(const void *p) { return *(const volatile TA *)p; } \
    FGO_GMO_INLINE void fgo_guest_store##N(void *p, T v) { *(volatile TA *)p = v; }
FGO_GMO_INLINE uint8_t fgo_guest_load8(const void *p) { return *(const volatile uint8_t *)p; }
FGO_GMO_INLINE void fgo_guest_store8(void *p, uint8_t v) { *(volatile uint8_t *)p = v; }
#endif
FGO_GMO_ACCESS(16, uint16_t, fgo_gmo_u16a)
FGO_GMO_ACCESS(32, uint32_t, fgo_gmo_u32a)
FGO_GMO_ACCESS(64, uint64_t, fgo_gmo_u64a)
#undef FGO_GMO_ACCESS

/* 16 bytes as one access (see the header comment). A volatile 128-bit integer access would be split into two 8-byte
   halves by the compiler; the vector type keeps it one instruction (observed on x86: start-up loads that never complete). */
FGO_GMO_INLINE fgo_gmo_u128 fgo_guest_load128(const void *p) {
    fgo_gmo_u128 value;
#if defined(__aarch64__)
    if (FGO_GMO_ALIGNED(p, 16)) {
        uint64_t lo, hi;
        __asm__ __volatile__("ldp %0, %1, [%2]" : "=r"(lo), "=r"(hi) : "r"(p) : "memory");
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        return (fgo_gmo_u128)lo | ((fgo_gmo_u128)hi << 64);
    }
#endif
    const fgo_gmo_vector vector = *(const volatile fgo_gmo_vector *)p;
#if FGO_GUEST_ORDERED
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
    __builtin_memcpy(&value, &vector, 16);
    return value;
}
FGO_GMO_INLINE void fgo_guest_store128(void *p, fgo_gmo_u128 value) {
#if FGO_GUEST_ORDERED
    __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
#if defined(__aarch64__)
    if (FGO_GMO_ALIGNED(p, 16)) {
        const uint64_t lo = (uint64_t)value, hi = (uint64_t)(value >> 64);
        __asm__ __volatile__("stp %0, %1, [%2]" ::"r"(lo), "r"(hi), "r"(p) : "memory");
        return;
    }
#endif
    fgo_gmo_vector vector;
    __builtin_memcpy(&vector, &value, 16);
    *(volatile fgo_gmo_vector *)p = vector;
}

/* ---- LOCK / XCHG operands (1, 2, 4 or 8 bytes) ---- */
FGO_GMO_INLINE uint64_t fgo_gmo_mask(unsigned bytes) { return bytes >= 8 ? ~(uint64_t)0 : (((uint64_t)1 << (8 * bytes)) - 1); }
/* Can this host execute a LOCK instruction on this operand exactly? */
FGO_GMO_INLINE int fgo_guest_atomic_supported(uint64_t address, unsigned bytes) {
#if FGO_GUEST_ORDERED && !FGO_GUEST_HOST_TSO
    return (address & 15) + bytes <= 16;
#else
    (void)address; (void)bytes;
    return 1; /* x86 executes any alignment (a cache-line split is a slow but atomic split lock) */
#endif
}
#if FGO_GUEST_ORDERED
/* The operand inside its containing aligned word: 8 bytes when it fits, else 16. */
FGO_GMO_INLINE int fgo_gmo_in_word(uint64_t a, unsigned bytes) { return (a & 7) + bytes <= 8; }
FGO_GMO_INLINE uint64_t fgo_guest_atomic_read(const void *p, unsigned bytes) {
    const uint64_t a = (uint64_t)(uintptr_t)p;
    if ((a & (bytes - 1)) == 0) {
        switch (bytes) {
        case 1: return __atomic_load_n((const volatile uint8_t *)p, __ATOMIC_SEQ_CST);
        case 2: return __atomic_load_n((const volatile uint16_t *)p, __ATOMIC_SEQ_CST);
        case 4: return __atomic_load_n((const volatile uint32_t *)p, __ATOMIC_SEQ_CST);
        default: return __atomic_load_n((const volatile uint64_t *)p, __ATOMIC_SEQ_CST);
        }
    }
    if (fgo_gmo_in_word(a, bytes)) {
        const uint64_t w = __atomic_load_n((const volatile uint64_t *)(uintptr_t)(a & ~(uint64_t)7), __ATOMIC_SEQ_CST);
        return (w >> (8 * (a & 7))) & fgo_gmo_mask(bytes);
    }
    /* crosses 8 bytes, inside 16 (fgo_guest_atomic_supported): the containing 16-byte word, read by an atomic RMW */
    fgo_gmo_u128 *w = (fgo_gmo_u128 *)(uintptr_t)(a & ~(uint64_t)15);
    fgo_gmo_u128 cur = 0;
    __atomic_compare_exchange_n(w, &cur, cur, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); /* cur := current value */
    return (uint64_t)(cur >> (8 * (a & 15))) & fgo_gmo_mask(bytes);
}
/* Compare-and-swap of the operand; returns 1 when it held `expected` and now holds `desired`. *seen := value found. */
FGO_GMO_INLINE int fgo_guest_atomic_cas(void *p, unsigned bytes, uint64_t expected, uint64_t desired, uint64_t *seen) {
    const uint64_t a = (uint64_t)(uintptr_t)p, m = fgo_gmo_mask(bytes);
    expected &= m; desired &= m;
#define FGO_GMO_CAS(T) do { T e = (T)expected; \
        const int ok = __atomic_compare_exchange_n((T *)p, &e, (T)desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); \
        if (seen) *seen = (uint64_t)e; return ok; } while (0)
    if ((a & (bytes - 1)) == 0) {
        switch (bytes) {
        case 1: FGO_GMO_CAS(uint8_t);
        case 2: FGO_GMO_CAS(uint16_t);
        case 4: FGO_GMO_CAS(uint32_t);
        default: FGO_GMO_CAS(uint64_t);
        }
    }
#undef FGO_GMO_CAS
    if (fgo_gmo_in_word(a, bytes)) {
        uint64_t *w = (uint64_t *)(uintptr_t)(a & ~(uint64_t)7);
        const unsigned sh = 8 * (unsigned)(a & 7);
        uint64_t cur = __atomic_load_n(w, __ATOMIC_SEQ_CST);
        for (;;) { /* only a change of the operand's own bytes fails; a neighbour's change is retried */
            const uint64_t mine = (cur >> sh) & m;
            if (seen) *seen = mine;
            if (mine != expected) return 0;
            if (__atomic_compare_exchange_n(w, &cur, (cur & ~(m << sh)) | (desired << sh), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return 1;
        }
    }
    {
        fgo_gmo_u128 *w = (fgo_gmo_u128 *)(uintptr_t)(a & ~(uint64_t)15);
        const unsigned sh = 8 * (unsigned)(a & 15);
        const fgo_gmo_u128 mm = (fgo_gmo_u128)m << sh;
        fgo_gmo_u128 cur = 0;
        __atomic_compare_exchange_n(w, &cur, cur, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        for (;;) {
            const uint64_t mine = (uint64_t)(cur >> sh) & m;
            if (seen) *seen = mine;
            if (mine != expected) return 0;
            if (__atomic_compare_exchange_n(w, &cur, (cur & ~mm) | ((fgo_gmo_u128)desired << sh), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return 1;
        }
    }
}
/* Unconditional swap of the operand (XCHG); returns the old value. */
FGO_GMO_INLINE uint64_t fgo_guest_atomic_exchange(void *p, unsigned bytes, uint64_t value) {
    const uint64_t a = (uint64_t)(uintptr_t)p;
    if ((a & (bytes - 1)) == 0) {
        switch (bytes) {
        case 1: return __atomic_exchange_n((uint8_t *)p, (uint8_t)value, __ATOMIC_SEQ_CST);
        case 2: return __atomic_exchange_n((uint16_t *)p, (uint16_t)value, __ATOMIC_SEQ_CST);
        case 4: return __atomic_exchange_n((uint32_t *)p, (uint32_t)value, __ATOMIC_SEQ_CST);
        default: return __atomic_exchange_n((uint64_t *)p, value, __ATOMIC_SEQ_CST);
        }
    }
    uint64_t old = fgo_guest_atomic_read(p, bytes);
    while (!fgo_guest_atomic_cas(p, bytes, old, value, &old)) {}
    return old;
}
#endif
#endif
