/* PS4 virtual memory for the runtime (src/platform/ps4/ps4_memory.c).
 *
 * Orbis OS gives an application two kinds of memory: a small "flexible" pool behind ordinary anonymous mmap, and the
 * large "direct memory" budget (several GB) that is allocated physically and then mapped explicitly. The game's heap
 * (the guest's malloc is the host's), the image at its fixed base 0x140000000, the guest's VirtualAlloc reservations
 * and the executor's tables all need the large budget, so every anonymous mapping of the runtime goes through this
 * module instead of the kernel's mmap:
 *   - fgo_ps4_mmap with PROT_NONE + MAP_NORESERVE only reserves address space (sceKernelReserveVirtualRange); a later
 *     fgo_ps4_mprotect to an accessible protection commits it (direct memory allocated and mapped at that address);
 *   - every other anonymous mapping is committed at once; committed memory reads as zero;
 *   - fgo_ps4_madvise(MADV_DONTNEED) decommits (the range stays reserved; it reads as zero when committed again);
 *   - fgo_ps4_munmap releases address space and direct memory.
 * The page size is 16 KiB: ranges are widened to whole pages, as the kernel does for mprotect.
 * The C library's allocator reaches the same code through __mmap / __munmap / __mremap / __madvise (defined here). */
#ifndef FGO_PS4_MEMORY_H
#define FGO_PS4_MEMORY_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <signal.h>
/* FreeBSD has neither flag; they are this module's own (the runtime's mappings all go through fgo_ps4_mmap, never the
   kernel's mmap): reserve without committing, and "fixed, but never replacing a mapping". */
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0x4000
#endif
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_PS4_PAGE = 16384 };
void *fgo_ps4_mmap(void *address, size_t length, int prot, int flags, int fd, off_t offset);
int fgo_ps4_munmap(void *address, size_t length);
int fgo_ps4_mprotect(void *address, size_t length, int prot);
int fgo_ps4_madvise(void *address, size_t length, int advice);
/* What is at address a: state 0 = nothing tracked here (*next: the next tracked address, UINTPTR_MAX when none),
   1 = reserved, 2 = committed. begin/end: the run of equal state and protection around a; base: its reservation. */
typedef struct { uintptr_t base, begin, end; int state, prot; } fgo_ps4_region;
int fgo_ps4_vm_query(uintptr_t a, fgo_ps4_region *out, uintptr_t *next);
/* Demand commit (ps4_memory.c): committed ranges above 256 KiB get their memory on first access. A system call that
   writes into caller memory must have it committed first (fgo_ps4_vm_touch; the kernel fails with EFAULT, it does not
   fault). The fault handler runs first; any other fault goes to `next` (the guest's vectored exception handlers). */
int fgo_ps4_vm_touch(const void *address, size_t length);
extern int fgo_ps4_demand_commit; /* 1 (default) or 0: committed ranges get their memory at once */
void fgo_ps4_vm_set_fault_chain(void (*next)(int, siginfo_t *, void *));
/* the extent of the tracked mapping that begins at base (0 when none) */
size_t fgo_ps4_vm_extent(uintptr_t base);
typedef struct {
    uint64_t direct_total, direct_available, flexible_available; /* the kernel's figures at the time of the call */
    uint64_t committed, committed_peak, reserved, mappings, runs, failures, lazy_faults, lazy_touches;
    int last_error;                                                 /* the kernel's last error code (0x8002xxxx) */
} fgo_ps4_vm_stats;
void fgo_ps4_vm_get_stats(fgo_ps4_vm_stats *);
#ifdef __cplusplus
}
#endif
#endif
