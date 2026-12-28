#ifndef FGO_BOOT_ATOMIC_MEMORY_H
#define FGO_BOOT_ATOMIC_MEMORY_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Atomic operations of host adapters on guest bytes (x86-64 host).
 *
 * Each operation is the host processor's own atomic instruction applied to the guest bytes at the address the guest
 * chose, at any alignment, width 1/2/4/8. This is the same mechanism the translated code uses (memory_instr.h: ordinary
 * guest accesses are single host loads/stores, guest LOCK/XCHG instructions commit with a host `lock cmpxchg`), so
 * adapters and translated code are coherent with each other without any lock table. Caller validates mapped
 * readable/writable spans and their lifetime; these APIs cannot validate arbitrary host pointers. Byte order is guest
 * little-endian. Loads, stores and read-modify-write operations here are sequentially consistent; ordinary accesses of
 * the translated code have the x86 total-store-order model of the original program.
 * Result/input buffers must be caller-private objects, not shared guest spans. */
fgo_status fgo_boot_memory_load(const void *address,uint32_t width,uint64_t *value);
fgo_status fgo_boot_memory_store(void *address,uint32_t width,uint64_t value);
fgo_status fgo_boot_memory_exchange(void *address,uint32_t width,uint64_t value,uint64_t *observed);
fgo_status fgo_boot_memory_compare_exchange(void *address,uint32_t width,uint64_t expected,uint64_t desired,uint64_t *observed,uint32_t *exchanged);
fgo_status fgo_boot_memory_fetch_add(void *address,uint32_t width,uint64_t value,uint64_t *observed);
enum { FGO_BOOT_MEMORY_AND=1,FGO_BOOT_MEMORY_OR=2,FGO_BOOT_MEMORY_XOR=3 };
fgo_status fgo_boot_memory_fetch_logic(void *address,uint32_t width,uint32_t operation,uint64_t value,uint64_t *observed);
/* Bounded byte copies (at most 16 bytes) also cover SIMD representations. 1/2/4/8 bytes are one atomic access; other
 * sizes are a plain copy, as they would be on the processor. No 128-bit atomic guest instruction is implemented. */
fgo_status fgo_boot_memory_read_bytes(const void *address,void *out,uint32_t bytes);
fgo_status fgo_boot_memory_write_bytes(void *address,const void *in,uint32_t bytes);
/* Explicit unsupported seam: no 128-bit atomic guest semantics established. */
fgo_status fgo_boot_memory_compare_exchange128(void *address,const uint64_t expected[2],const uint64_t desired[2],uint64_t observed[2],uint32_t *exchanged);
uint64_t fgo_boot_memory_unsupported128_count(void);
#ifdef __cplusplus
}
#endif
#endif
