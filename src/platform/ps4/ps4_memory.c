/* PS4 virtual memory on direct memory: see ps4_memory.h.
 *
 * Bookkeeping is a sorted table of runs (address, length, reservation base, physical offset or -1, protection, lazy) in
 * static storage: this code runs inside the C library's allocator (through __mmap) and in a fault handler, so it must not
 * allocate, print or take a lock that allocates. A spin lock protects the table.
 *
 * Demand commit. Windows and Linux give a committed range physical pages only when they are first touched; the game
 * commits large ranges it fills gradually (3.4 GB were committed by the first mode transition, beyond the console's
 * budget once loading continued). A committed anonymous range larger than EAGER is therefore only reserved ("lazy"),
 * and the fault handler (installed in front of the guest's exception handlers) commits the CHUNK around a first access
 * with the range's protection, zero-filled, then resumes the access. The kernel does not fault on behalf of a system
 * call: it fails with EFAULT, so the system calls that write into caller memory (read, readv, pread) commit their
 * destination first (ps4_posix.c).
 *
 * GPU access. The graphics layer (OpenGNM, the vulkan-ps4 driver) keeps GPU-read data in ordinary heap memory: command
 * buffers, shader code, fetch shaders, vertex buffer tables. Memory is therefore mapped GPU-readable and -writable along
 * with the CPU access (GPU address = CPU address), and anonymous mappings use 64 KiB granules (the GPU allocation
 * alignment the driver itself uses). */
#include "ps4_memory.h"
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/mman.h>

/* libkernel (declared here with their real signatures; the toolchain's orbis/libkernel.h differs for some) */
int sceKernelAllocateDirectMemory(off_t start, off_t end, size_t length, size_t alignment, int type, off_t *physical);
int sceKernelMapDirectMemory(void **address, size_t length, int prot, int flags, off_t physical, size_t alignment);
int sceKernelReleaseDirectMemory(off_t physical, size_t length);
int sceKernelReserveVirtualRange(void **address, size_t length, int flags, size_t alignment);
int sceKernelMunmap(void *address, size_t length);
int sceKernelMprotect(const void *address, size_t length, int prot);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAvailableDirectMemorySize(off_t start, off_t end, size_t alignment, off_t *physical, size_t *length);
int sceKernelAvailableFlexibleMemorySize(size_t *length);
#ifndef FGO_PS5
void *mmap(void *, size_t, int, int, int, off_t);
int munmap(void *, size_t);
int mprotect(void *, size_t, int);
#endif

#ifdef FGO_PS5
/* The program's own memory only: the graphics driver takes its memory itself. Where the kernel may choose, it begins to look at WISH, away from the
   heap (0x20_0000_0000) and the driver (0x40_0000_0000 and up). */
enum { K_WB_ONION = 12, K_GPU_RW = 0, CONTEXT = 64 };
#define WISH ((void *)(uintptr_t)0x1000000000ull)
#else
enum { K_WB_ONION = 0, K_GPU_RW = 0x30, CONTEXT = 16 };
#define WISH NULL
#endif
enum { K_MAP_FIXED = 0x10, MAX_RUNS = 65536, ALIGN_ANY = 65536 };
#define GRANULE ((uintptr_t)64 << 10) /* anonymous mappings and physical allocations: GPU-friendly granules */
#define PAGE ((uintptr_t)FGO_PS4_PAGE)
#define EAGER ((uintptr_t)256 << 10)  /* committed ranges up to this size get their memory at once */
#ifdef FGO_PS5
#define CHUNK ((uintptr_t)1 << 20)
#else
#define CHUNK ((uintptr_t)64 << 10)   /* what one first access commits */
#endif
#define ANON_FLAGS 0x1000 /* MAP_ANON: FreeBSD's value, in the headers and in the C library */
#define NORESERVE_FLAGS (0x4000 | 0x40)
#define NOREPLACE_FLAG 0x100000
enum { BSD_SIGBUS = 10, BSD_SIGSEGV = 11, BSD_SA_SIGINFO = 0x40, BSD_SA_NODEFER = 0x10 };

/* phys >= 0: committed. phys < 0: lazy (committed, memory on first access, protection prot) or reserved (no access) */
typedef struct { uintptr_t va, len, base; off_t phys; int prot, lazy; } run;
static run runs[MAX_RUNS];
static size_t run_count;
static atomic_flag lock_flag = ATOMIC_FLAG_INIT;
static uint64_t committed, committed_peak, reserved_bytes, mapping_count, failures, lazy_faults, lazy_touches;
static int last_error;
int fgo_ps4_demand_commit = 1; /* FGO_PS4_DEMAND_COMMIT=0 (ps4_main.c): every committed range gets its memory at once */

static void lock(void) { while (atomic_flag_test_and_set_explicit(&lock_flag, memory_order_acquire)) sched_yield(); }
static void unlock(void) { atomic_flag_clear_explicit(&lock_flag, memory_order_release); }
static uintptr_t down(uintptr_t a) { return a & ~(PAGE - 1); }
static uintptr_t up(uintptr_t a) { return (a + PAGE - 1) & ~(PAGE - 1); }
static int fail(int kernel_error, int posix_error) { if (kernel_error) last_error = kernel_error; ++failures; errno = posix_error; return -1; }

/* index of the first run whose end is above a */
static size_t lower(uintptr_t a) {
    size_t lo = 0, hi = run_count;
    while (lo < hi) { size_t mid = lo + (hi - lo) / 2; if (runs[mid].va + runs[mid].len <= a) lo = mid + 1; else hi = mid; }
    return lo;
}
static int insert_at(size_t i, run r) {
    if (run_count == MAX_RUNS) return 0;
    memmove(&runs[i + 1], &runs[i], (run_count - i) * sizeof *runs);
    runs[i] = r; ++run_count; return 1;
}
static void remove_at(size_t i) { memmove(&runs[i], &runs[i + 1], (run_count - i - 1) * sizeof *runs); --run_count; }
/* make x a run boundary (x inside a run is split there) */
static int split(uintptr_t x) {
    size_t i = lower(x);
    if (i == run_count || runs[i].va >= x) return 1;
    run tail = runs[i]; tail.va = x; tail.len = runs[i].va + runs[i].len - x;
    if (tail.phys >= 0) tail.phys += (off_t)(x - runs[i].va);
    runs[i].len = x - runs[i].va;
    return insert_at(i + 1, tail);
}
static int overlaps(uintptr_t a, uintptr_t end) { size_t i = lower(a); return i < run_count && runs[i].va < end; }
static int cpu_prot(int prot) { return prot & 7; }
/* the kernel protection: the CPU's, plus GPU read/write whenever the CPU has access */
static int kernel_prot(int prot) { return cpu_prot(prot) ? cpu_prot(prot) | K_GPU_RW : 0; }
static int accessible(const run *r) { return r->phys >= 0 || r->lazy; }

/* direct memory for one run without memory: allocated, mapped at the run's address over the reservation, zeroed */
static int commit_run(run *r, int prot) {
    off_t phys = 0;
    const size_t align = (r->len & (GRANULE - 1)) || (r->va & (GRANULE - 1)) ? PAGE : GRANULE;
    int e = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), r->len, align, K_WB_ONION, &phys);
    if (e < 0) return fail(e, ENOMEM);
    void *at = (void *)r->va;
#ifdef FGO_PS5
    /* zeroed at another address: another thread may use the memory as soon as it is at its own, and what it writes has to stay */
    void *apart = WISH;
    e = sceKernelMapDirectMemory(&apart, r->len, 3, 0, phys, align);
    if (e < 0) { sceKernelReleaseDirectMemory(phys, r->len); return fail(e, ENOMEM); }
    memset(apart, 0, r->len);
    if ((e = sceKernelMunmap(apart, r->len)) < 0) last_error = e;
    e = sceKernelMapDirectMemory(&at, r->len, kernel_prot(prot), K_MAP_FIXED, phys, 0);
    if (e < 0 || at != (void *)r->va) { sceKernelReleaseDirectMemory(phys, r->len); return fail(e, ENOMEM); }
#else
    /* mapped writable first: the pages are zeroed before they get the caller's protection */
    e = sceKernelMapDirectMemory(&at, r->len, 3 | K_GPU_RW, K_MAP_FIXED, phys, 0);
    if (e < 0 || at != (void *)r->va) { sceKernelReleaseDirectMemory(phys, r->len); return fail(e, ENOMEM); }
    memset(at, 0, r->len);
    if (cpu_prot(prot) != 3 && (e = sceKernelMprotect(at, r->len, kernel_prot(prot))) < 0) last_error = e;
#endif
    r->phys = phys; r->prot = prot; r->lazy = 0;
    committed += r->len; if (committed > committed_peak) committed_peak = committed;
    return 0;
}
/* a committed or lazy run made lazy-or-reserved again: the range stays reserved, the direct memory is returned */
static int release_memory(run *r) {
    if (r->phys < 0) return 0;
    int e = sceKernelMunmap((void *)r->va, r->len);
    if (e < 0) return fail(e, EINVAL);
    void *at = (void *)r->va;
    e = sceKernelReserveVirtualRange(&at, r->len, K_MAP_FIXED, 0);
    if (e < 0) last_error = e; /* the range is free now; a later commit maps it again */
    sceKernelReleaseDirectMemory(r->phys, r->len);
    committed -= r->len; r->phys = -1;
    return 0;
}
/* give memory to the lazy parts of [a, end) (lock held) */
static int commit_lazy(uintptr_t a, uintptr_t end) {
    if (!split(a) || !split(end)) return fail(0, ENOMEM);
    for (size_t i = lower(a); i < run_count && runs[i].va < end; ++i)
        if (runs[i].lazy && runs[i].phys < 0 && commit_run(&runs[i], runs[i].prot)) return -1;
    return 0;
}

/* ------------------------------------------------------------------ fault handler */
static void (*fault_chain)(int, siginfo_t *, void *);
static atomic_int handler_installed;
/* a first access to a lazy range: its chunk is committed. 1 = handled (the access is retried) */
static int lazy_fault(uintptr_t at, uint64_t error) {
    lock();
    size_t i = lower(at);
    if (i < run_count && runs[i].va <= at && runs[i].phys >= 0) {
        /* there by now: another thread's access came first. Repeated, unless its protection forbids this one (bit 1: a write, bit 4: an
           instruction) or it does not help */
        static uintptr_t before; static unsigned again;
        const int need = error & 16 ? PROT_EXEC : error & 2 ? PROT_WRITE : PROT_READ, may = (runs[i].prot & need) != 0;
        again = before == at ? again + 1 : 0; before = at;
        const int repeat = may && again < 10000;
        unlock(); return repeat;
    }
    if (i == run_count || runs[i].va > at || !runs[i].lazy || !(runs[i].prot & (error & 16 ? PROT_EXEC : error & 2 ? PROT_WRITE : PROT_READ))) { unlock(); return 0; }
    uintptr_t a = at & ~(CHUNK - 1), end = a + CHUNK;
    if (a < runs[i].va) a = runs[i].va;
    if (end > runs[i].va + runs[i].len) end = runs[i].va + runs[i].len;
    const int ok = commit_lazy(a, end) == 0;
    if (ok) ++lazy_faults;
    unlock();
    return ok;
}
/* the faulting address: siginfo's si_addr, and the same in the FreeBSD mcontext (mc_addr, offset 136 after the 16-byte
   signal mask), as the PS4 kernel reports them */
static void fault(int sig, siginfo_t *info, void *context) {
    if (sig == BSD_SIGSEGV || sig == BSD_SIGBUS) {
        uint64_t mc_addr = 0, mc_err = 0; /* the processor's own error word is 16 bytes after the address */
        if (context) { memcpy(&mc_addr, (const char *)context + CONTEXT + 136, 8); memcpy(&mc_err, (const char *)context + CONTEXT + 152, 8); }
        if (info && lazy_fault((uintptr_t)info->si_addr, mc_err)) return;
        if (mc_addr && (!info || mc_addr != (uintptr_t)info->si_addr) && lazy_fault((uintptr_t)mc_addr, mc_err)) return;
    }
    if (fault_chain) { fault_chain(sig, info, context); return; }
    signal(sig, SIG_DFL); /* the access repeats and ends the process with the signal */
}
static void install_handler(void) {
    if (atomic_exchange(&handler_installed, 1)) return;
    struct sigaction sa; memset(&sa, 0, sizeof sa);
#ifdef FGO_PS5
    sa.sa_sigaction = fault;
#else
    sa.__sa_handler.__sa_sigaction = fault;
#endif
    sigemptyset(&sa.sa_mask); sa.sa_flags = BSD_SA_SIGINFO | BSD_SA_NODEFER;
    sigaction(BSD_SIGSEGV, &sa, NULL); sigaction(BSD_SIGBUS, &sa, NULL);
}
void fgo_ps4_vm_set_fault_chain(void (*next)(int, siginfo_t *, void *)) { install_handler(); fault_chain = next; }
int fgo_ps4_vm_touch(const void *address, size_t length) {
    if (!length) return 0;
    const uintptr_t a = down((uintptr_t)address), end = up((uintptr_t)address + length);
    lock();
    int r = 0;
    if (overlaps(a, end)) {
        int any = 0;
        for (size_t i = lower(a); i < run_count && runs[i].va < end; ++i) if (runs[i].lazy && runs[i].phys < 0) { any = 1; break; }
        if (any) { r = commit_lazy(a, end); ++lazy_touches; }
    }
    unlock();
    return r;
}

/* ------------------------------------------------------------------ the POSIX-shaped calls */
void *fgo_ps4_mmap(void *address, size_t length, int prot, int flags, int fd, off_t offset) {
    if (!(flags & ANON_FLAGS) || fd != -1) return mmap(address, length, prot, flags, fd, offset); /* a file: the kernel's */
    if (!length) { errno = EINVAL; return MAP_FAILED; }
    const int fixed = (flags & (K_MAP_FIXED | NOREPLACE_FLAG)) != 0;
    const uintptr_t len = fixed ? up(length) : (length + GRANULE - 1) & ~(GRANULE - 1);
    if (fixed && ((uintptr_t)address & (PAGE - 1))) { errno = EINVAL; return MAP_FAILED; }
    const int reserve_only = prot == PROT_NONE && (flags & NORESERVE_FLAGS);
    const int lazy = !reserve_only && len > EAGER && fgo_ps4_demand_commit;
    if (lazy) install_handler();
    lock();
    if (fixed && overlaps((uintptr_t)address, (uintptr_t)address + len)) {
        if (flags & NOREPLACE_FLAG) { unlock(); fail(0, EEXIST); return MAP_FAILED; }
        unlock(); fgo_ps4_munmap(address, len); lock();
    }
    void *at = fixed ? address : WISH;
    int e = sceKernelReserveVirtualRange(&at, len, fixed ? K_MAP_FIXED : 0, fixed ? 0 : ALIGN_ANY);
    if (e < 0 || (fixed && at != address)) { unlock(); fail(e, fixed ? EEXIST : ENOMEM); return MAP_FAILED; }
    run r = { (uintptr_t)at, len, (uintptr_t)at, -1, reserve_only ? PROT_NONE : prot, lazy };
    if (!reserve_only && !lazy && commit_run(&r, prot)) { sceKernelMunmap(at, len); unlock(); return MAP_FAILED; }
    if (!insert_at(lower(r.va), r)) {
        if (r.phys >= 0) { sceKernelMunmap(at, len); sceKernelReleaseDirectMemory(r.phys, len); committed -= len; }
        else sceKernelMunmap(at, len);
        unlock(); fail(0, ENOMEM); return MAP_FAILED;
    }
    reserved_bytes += len; ++mapping_count;
    unlock();
    return at;
}
int fgo_ps4_munmap(void *address, size_t length) {
    const uintptr_t a = down((uintptr_t)address);
    uintptr_t end = up((uintptr_t)address + length);
    lock();
    if (!overlaps(a, end)) { unlock(); return munmap(address, length); } /* not ours (the kernel's own mappings) */
    { /* the rounding tail of a granule-sized reservation goes with it (callers pass the length they asked for) */
        size_t i = lower(end - 1), j = lower(a);
        const uintptr_t g = (end + GRANULE - 1) & ~(GRANULE - 1);
        if (g != end && i < run_count && j < run_count && runs[i].base == runs[j].base) {
            uintptr_t at = end;
            for (size_t k = lower(end); k < run_count && runs[k].va == at && runs[k].base == runs[j].base && at < g; ++k) at = runs[k].va + runs[k].len;
            if (at >= g) end = g;
        }
    }
    if (!split(a) || !split(end)) { unlock(); return fail(0, ENOMEM); }
    for (size_t i = lower(a); i < run_count && runs[i].va < end;) {
        run *r = &runs[i];
        if (sceKernelMunmap((void *)r->va, r->len) < 0) ++failures;
        if (r->phys >= 0) { sceKernelReleaseDirectMemory(r->phys, r->len); committed -= r->len; }
        reserved_bytes -= r->len;
        if (r->va == r->base) --mapping_count;
        remove_at(i);
    }
    unlock();
    return 0;
}
int fgo_ps4_mprotect(void *address, size_t length, int prot) {
    const uintptr_t a = down((uintptr_t)address), end = up((uintptr_t)address + length);
    lock();
    if (!overlaps(a, end)) { unlock(); return mprotect((void *)a, end - a, prot); }
    /* every page of the range must be tracked (as mprotect fails on unmapped pages) */
    uintptr_t at = a;
    for (size_t i = lower(a); i < run_count && runs[i].va < end; ++i) { if (runs[i].va > at) break; at = runs[i].va + runs[i].len; }
    if (at < end) { unlock(); return fail(0, ENOMEM); }
    if (!split(a) || !split(end)) { unlock(); return fail(0, ENOMEM); }
    int result = 0;
    for (size_t i = lower(a); i < run_count && runs[i].va < end; ++i) {
        run *r = &runs[i];
        if (r->phys < 0) { /* no memory yet: reserved becomes lazy (or small: committed), lazy takes the new protection */
            if (prot == PROT_NONE) { r->lazy = 0; r->prot = PROT_NONE; continue; }
            if (!r->lazy && (r->len <= EAGER || !fgo_ps4_demand_commit)) { if (commit_run(r, prot)) { result = -1; break; } continue; }
            if (!r->lazy) install_handler();
            r->lazy = 1; r->prot = prot; continue;
        }
        if (r->prot == prot) continue;
        int e = sceKernelMprotect((void *)r->va, r->len, kernel_prot(prot));
        if (e < 0) { result = fail(e, EACCES); break; }
        r->prot = prot;
    }
    unlock();
    return result;
}
/* MADV_DONTNEED: the memory is returned; the range reads as zero on its next access (lazy again), as on Linux */
int fgo_ps4_madvise(void *address, size_t length, int advice) {
    if (advice != 4 /* MADV_DONTNEED */) return 0;
    const uintptr_t a = down((uintptr_t)address), end = up((uintptr_t)address + length);
    lock();
    if (!overlaps(a, end)) { unlock(); return 0; }
    if (!split(a) || !split(end)) { unlock(); return fail(0, ENOMEM); }
    int result = 0;
    for (size_t i = lower(a); i < run_count && runs[i].va < end; ++i) {
        run *r = &runs[i];
        if (r->phys < 0) continue;
        if (!fgo_ps4_demand_commit) continue; /* eager mode: the memory stays (the range keeps its contents) */
        if (release_memory(r)) { result = -1; continue; }
        r->lazy = 1; install_handler();
    }
    unlock();
    return result;
}
int fgo_ps4_vm_query(uintptr_t a, fgo_ps4_region *out, uintptr_t *next) {
    lock();
    size_t i = lower(a);
    if (i == run_count || runs[i].va > a) {
        if (next) *next = i < run_count ? runs[i].va : UINTPTR_MAX;
        unlock(); memset(out, 0, sizeof *out); return 0;
    }
    const run r = runs[i];
    const int state = accessible(&r) ? 2 : 1;
    uintptr_t begin = r.va, end = r.va + r.len;
    for (size_t j = i; j > 0; --j) { const run *p = &runs[j - 1]; if (p->va + p->len != begin || p->base != r.base || accessible(p) != (state == 2) || p->prot != r.prot) break; begin = p->va; }
    for (size_t j = i + 1; j < run_count; ++j) { const run *n = &runs[j]; if (n->va != end || n->base != r.base || accessible(n) != (state == 2) || n->prot != r.prot) break; end = n->va + n->len; }
    unlock();
    out->base = r.base; out->begin = begin; out->end = end; out->state = state; out->prot = r.prot;
    return state;
}
size_t fgo_ps4_vm_extent(uintptr_t base) {
    lock();
    size_t i = lower(base), length = 0;
    if (i < run_count && runs[i].va == base && runs[i].base == base)
        for (uintptr_t at = base; i < run_count && runs[i].base == base && runs[i].va == at; ++i) { length += runs[i].len; at += runs[i].len; }
    unlock();
    return length;
}
void fgo_ps4_vm_get_stats(fgo_ps4_vm_stats *s) {
    memset(s, 0, sizeof *s);
    s->direct_total = sceKernelGetDirectMemorySize();
    off_t start = 0; size_t largest = 0;
    if (sceKernelAvailableDirectMemorySize(0, (off_t)s->direct_total, 0, &start, &largest) >= 0) s->direct_available = largest;
    size_t flexible = 0; if (sceKernelAvailableFlexibleMemorySize(&flexible) >= 0) s->flexible_available = flexible;
    lock();
    s->committed = committed; s->committed_peak = committed_peak; s->reserved = reserved_bytes; s->mappings = mapping_count;
    s->runs = run_count; s->failures = failures; s->last_error = last_error; s->lazy_faults = lazy_faults; s->lazy_touches = lazy_touches;
    unlock();
}

#ifndef FGO_PS5
/* The C library's allocator (musl): its heap and its large blocks come from here. musl's __madvise use (giving back the
   pages of a large free chunk it keeps) is honoured as a decommit: the chunk is lazy again, so a later reuse reads zero
   pages exactly as on Linux. __mremap declines, so realloc of a large block copies it. */
void *__mmap(void *address, size_t length, int prot, int flags, int fd, off_t offset) { return fgo_ps4_mmap(address, length, prot, flags, fd, offset); }
int __munmap(void *address, size_t length) { return fgo_ps4_munmap(address, length); }
void *__mremap(void *old, size_t old_length, size_t new_length, int flags, ...) { (void)old; (void)old_length; (void)new_length; (void)flags; errno = ENOMEM; return MAP_FAILED; }
int __madvise(void *address, size_t length, int advice) { return fgo_ps4_madvise(address, length, advice); }
#endif
