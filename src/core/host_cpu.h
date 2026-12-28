#ifndef FGO_HOST_CPU_H
#define FGO_HOST_CPU_H
/* The few processor services the runtime uses that are x86 instructions on the validated hosts, with their AArch64
 * (Android) equivalents. C and C++.
 *
 *   fgo_cpu_relax()        spin-wait hint: PAUSE / YIELD
 *   fgo_cycle_counter()    measurement-only tick counter: RDTSC / CNTVCT_EL0 (different rate; only ever used for
 *                          relative timings or divided by a measured rate)
 *   fgo_host_cpuid()       the x86 CPUID answer the translated program receives: the host's own on x86-64, the
 *                          recorded profile of a validated machine elsewhere (host_cpuid_profile.h)
 *   fgo_host_xgetbv0()     XGETBV(0) consistent with that answer
 *   fgo_host_mxcsr_get/set the guest-visible SSE control/status register of the calling thread. x86-64: the real MXCSR
 *                          (the translated floating-point operations run on it). AArch64: mapped onto FPCR/FPSR, which
 *                          is what the translated operations run on there: rounding (RC <-> RMode), flush-to-zero
 *                          (FTZ or DAZ <-> FZ; AArch64 flushes inputs and outputs together), sticky exception flags
 *                          (IE/ZE/OE/UE/PE/DE <-> IOC/DZC/OFC/UFC/IXC/IDC). The exception masks are kept per thread
 *                          (AArch64 cores do not trap; every x86 configuration the game uses masks them all). */
#include <stdint.h>
#if defined(__x86_64__) || defined(_M_X64)
#ifdef _WIN32
#include <intrin.h> /* __cpuidex; clang's cpuid.h would redefine the MSVC __cpuid */
#else
#include <cpuid.h>
#endif
#include <immintrin.h>
#define FGO_HOST_X86 1
#else
#define FGO_HOST_X86 0
#include "host_cpuid_profile.h"
#endif

#ifdef __cplusplus
#define FGO_HOST_CPU_INLINE inline
#else
#define FGO_HOST_CPU_INLINE static inline
#endif

FGO_HOST_CPU_INLINE void fgo_cpu_relax(void) {
#if FGO_HOST_X86
    _mm_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#endif
}
FGO_HOST_CPU_INLINE uint64_t fgo_cycle_counter(void) {
#if FGO_HOST_X86
    return __rdtsc();
#elif defined(__aarch64__)
    uint64_t v;
    __asm__ __volatile__("isb; mrs %0, cntvct_el0" : "=r"(v) :: "memory");
    return v;
#else
    return 0;
#endif
}
FGO_HOST_CPU_INLINE void fgo_host_cpuid(int out[4], int leaf, int sub) {
#if FGO_HOST_X86 && defined(_WIN32)
    __cpuidex(out, leaf, sub);
#elif FGO_HOST_X86
    unsigned a, b, c, d;
    __cpuid_count((unsigned)leaf, (unsigned)sub, a, b, c, d);
    out[0] = (int)a; out[1] = (int)b; out[2] = (int)c; out[3] = (int)d;
#else
    const unsigned n = sizeof fgo_cpuid_profile / sizeof fgo_cpuid_profile[0];
    out[0] = out[1] = out[2] = out[3] = 0;
    for (unsigned i = 0; i < n; ++i)
        if (fgo_cpuid_profile[i][0] == (unsigned)leaf && (fgo_cpuid_profile[i][1] == 0xffffffffu || fgo_cpuid_profile[i][1] == (unsigned)sub)) {
            for (int k = 0; k < 4; ++k) out[k] = (int)fgo_cpuid_profile[i][2 + k];
            return;
        }
#endif
}
#if FGO_HOST_X86
__attribute__((target("xsave"))) FGO_HOST_CPU_INLINE uint64_t fgo_host_xgetbv0(void) { return _xgetbv(0); }
FGO_HOST_CPU_INLINE uint32_t fgo_host_mxcsr_get(void) { return _mm_getcsr(); }
FGO_HOST_CPU_INLINE void fgo_host_mxcsr_set(uint32_t v) { _mm_setcsr(v); }
#else
FGO_HOST_CPU_INLINE uint64_t fgo_host_xgetbv0(void) { return FGO_CPUID_PROFILE_XGETBV0; }
#if defined(__aarch64__)
/* Exception masks (MXCSR bits 7..12) of this thread: AArch64 has no per-exception mask the cores honour. */
#ifdef __cplusplus
inline thread_local uint32_t fgo_host_mxcsr_masks = 0x1F80;
#else
static _Thread_local uint32_t fgo_host_mxcsr_masks = 0x1F80;
#endif
FGO_HOST_CPU_INLINE uint32_t fgo_host_mxcsr_get(void) {
    uint64_t fpcr, fpsr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    __asm__ __volatile__("mrs %0, fpsr" : "=r"(fpsr));
    static const uint8_t rc_of_rmode[4] = {0, 2, 1, 3}; /* RN, RP(+inf), RM(-inf), RZ  ->  MXCSR RC 0, 2, 1, 3 */
    uint32_t v = fgo_host_mxcsr_masks & 0x1F80;
    v |= (uint32_t)rc_of_rmode[(fpcr >> 22) & 3] << 13;
    if (fpcr & (1u << 24)) v |= 0x8040; /* FZ: FTZ and DAZ */
    if (fpsr & 0x01) v |= 0x01; /* IOC -> IE */
    if (fpsr & 0x02) v |= 0x04; /* DZC -> ZE */
    if (fpsr & 0x04) v |= 0x08; /* OFC -> OE */
    if (fpsr & 0x08) v |= 0x10; /* UFC -> UE */
    if (fpsr & 0x10) v |= 0x20; /* IXC -> PE */
    if (fpsr & 0x80) v |= 0x02; /* IDC -> DE */
    return v;
}
FGO_HOST_CPU_INLINE void fgo_host_mxcsr_set(uint32_t v) {
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    static const uint8_t rmode_of_rc[4] = {0, 2, 1, 3};
    fpcr &= ~(uint64_t)((3u << 22) | (1u << 24));
    fpcr |= (uint64_t)rmode_of_rc[(v >> 13) & 3] << 22;
    if (v & 0x8040) fpcr |= 1u << 24;
    uint64_t fpsr = 0;
    if (v & 0x01) fpsr |= 0x01;
    if (v & 0x04) fpsr |= 0x02;
    if (v & 0x08) fpsr |= 0x04;
    if (v & 0x10) fpsr |= 0x08;
    if (v & 0x20) fpsr |= 0x10;
    if (v & 0x02) fpsr |= 0x80;
    __asm__ __volatile__("msr fpcr, %0" ::"r"(fpcr));
    __asm__ __volatile__("msr fpsr, %0" ::"r"(fpsr));
    fgo_host_mxcsr_masks = v & 0x1F80;
}
#else
FGO_HOST_CPU_INLINE uint32_t fgo_host_mxcsr_get(void) { return 0x1F80; }
FGO_HOST_CPU_INLINE void fgo_host_mxcsr_set(uint32_t v) { (void)v; }
#endif
#endif
#endif
