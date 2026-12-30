/* Memory that is only there once it is used, for the program's large blocks and the calls that hand them to the kernel.
 *
 * The game takes blocks of more than a gigabyte and uses a small part of them. On a PC that costs nothing; the title's heap gives real memory at
 * once, and with the pictures of 4K the console's 12 GiB were gone before the first menu. So blocks from BIG on come from ps4_memory.c, which gives
 * memory at the first access. The kernel does not do that for itself: a read into such a block fails (EFAULT), so it is given memory first here.
 * scripts/ps5/kit.sh leads the program's calls (malloc, read, ...) to these; the graphics driver and the system's libraries keep their own.
 * Compiled there, apart from the program: what is called here is the real function. */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>
#include <malloc_np.h>
#include "ps5platform/heap.h"

void *fgo_ps4_mmap(void *address, size_t length, int prot, int flags, int file, off_t offset);
int fgo_ps4_munmap(void *address, size_t length);
int fgo_ps4_vm_touch(const void *address, size_t length);

#define BIG ((size_t)4 << 20)
#define ALIGNED ((size_t)64 << 10) /* what ps4_memory.c gives */
enum { MOST = 1024 };
static struct { uintptr_t at; size_t size; } big[MOST];
static size_t count;
static _Atomic uintptr_t lowest = UINTPTR_MAX, highest;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void *take(size_t size) {
    pthread_mutex_lock(&lock);
    void *p = count < MOST ? fgo_ps4_mmap(NULL, size, 3, 0x1002 /* private, anonymous */, -1, 0) : (void *)-1;
    if (p != (void *)-1) {
        const uintptr_t at = (uintptr_t)p;
        big[count].at = at; big[count++].size = size;
        if (at < atomic_load(&lowest)) atomic_store(&lowest, at);
        if (at > atomic_load(&highest)) atomic_store(&highest, at);
    }
    pthread_mutex_unlock(&lock);
    return p == (void *)-1 ? NULL : p;
}
/* The size of a block of ours, 0 for any other; `leave`: it is given back. */
static size_t ours(void *p, int leave) {
    const uintptr_t at = (uintptr_t)p;
    if (!p || at % ALIGNED || at < atomic_load(&lowest) || at > atomic_load(&highest)) return 0;
    size_t size = 0;
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < count; ++i)
        if (big[i].at == at) {
            size = big[i].size;
            if (leave) { big[i] = big[--count]; fgo_ps4_munmap(p, size); }
            break;
        }
    pthread_mutex_unlock(&lock);
    return size;
}
void *fgo_ps5_malloc(size_t size) { void *p = size >= BIG ? take(size) : NULL; return p ? p : malloc(size); }
void *fgo_ps5_calloc(size_t n, size_t each) {
    size_t size;
    if (__builtin_mul_overflow(n, each, &size)) { errno = ENOMEM; return NULL; }
    void *p = size >= BIG ? take(size) : NULL;
    return p ? p : calloc(n, each);
}
void fgo_ps5_free(void *p) { if (!ours(p, 1)) free(p); }
size_t fgo_ps5_malloc_usable_size(void *p) { const size_t size = ours(p, 0); return size ? size : malloc_usable_size(p); }
void *fgo_ps5_realloc(void *p, size_t size) {
    const size_t old = ours(p, 0);
    if (!old && (size < BIG || !p)) return p ? realloc(p, size) : fgo_ps5_malloc(size);
    if (old && size && size <= old && size >= old / 2) return p;
    if (!size) { fgo_ps5_free(p); return NULL; }
    void *to = fgo_ps5_malloc(size);
    if (!to) return NULL;
    const size_t had = old ? old : malloc_usable_size(p);
    memcpy(to, p, had < size ? had : size);
    fgo_ps5_free(p);
    return to;
}
int fgo_ps5_posix_memalign(void **to, size_t alignment, size_t size) {
    void *p = size >= BIG && alignment <= ALIGNED ? take(size) : NULL;
    if (p) { *to = p; return 0; }
    return posix_memalign(to, alignment, size);
}
void *fgo_ps5_aligned_alloc(size_t alignment, size_t size) {
    void *p = size >= BIG && alignment <= ALIGNED ? take(size) : NULL;
    return p ? p : aligned_alloc(alignment, size);
}

static void touch(const struct iovec *parts, int n) { for (int i = 0; i < n; ++i) fgo_ps4_vm_touch(parts[i].iov_base, parts[i].iov_len); }
ssize_t fgo_ps5_read(int file, void *to, size_t size) { fgo_ps4_vm_touch(to, size); return read(file, to, size); }
ssize_t fgo_ps5_pread(int file, void *to, size_t size, off_t at) { fgo_ps4_vm_touch(to, size); return pread(file, to, size, at); }
ssize_t fgo_ps5_readv(int file, const struct iovec *parts, int n) { touch(parts, n); return readv(file, parts, n); }
ssize_t fgo_ps5_write(int file, const void *from, size_t size) { fgo_ps4_vm_touch(from, size); return write(file, from, size); }
ssize_t fgo_ps5_pwrite(int file, const void *from, size_t size, off_t at) { fgo_ps4_vm_touch(from, size); return pwrite(file, from, size, at); }
ssize_t fgo_ps5_writev(int file, const struct iovec *parts, int n) { touch(parts, n); return writev(file, parts, n); }
size_t fgo_ps5_fread(void *to, size_t each, size_t n, FILE *file) { fgo_ps4_vm_touch(to, each * n); return fread(to, each, n, file); }
size_t fgo_ps5_fwrite(const void *from, size_t each, size_t n, FILE *file) { fgo_ps4_vm_touch(from, each * n); return fwrite(from, each, n, file); }

void fgo_ps5_heap_size(size_t *mapped, size_t *blocks) {
    struct ps5_heap_stats s;
    ps5_heap_stats(&s);
    *mapped = s.mapped_bytes;
    pthread_mutex_lock(&lock); *blocks = count; pthread_mutex_unlock(&lock);
}
