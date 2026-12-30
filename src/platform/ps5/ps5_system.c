/* What the runtime's C, C++ and Rust code asks a desktop's C library for and a title of the PlayStation 5 has otherwise.
 *
 * Threads. The console takes stacks from a small pool that some twenty big ones use up. Stacks from 2 MiB on come from malloc here, which in a
 * title is the large direct memory (ps5platform/heap.h); a stack is used again when its thread has really ended. So threads are always made
 * joinable, and those that nobody waits for are joined here later. Each begins with the usual floating-point rules (MXCSR 0x1f80): a title starts
 * with very small numbers cut to zero, and the game's code counts on the others.
 * scripts/ps5/kit.sh leads the Rust library's calls here, fgo-ps5.cmake those of the C and C++ files. */
#define FGO_PS5_SYSTEM 1
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <xmmintrin.h>

#define PAGE ((size_t)0x4000)
typedef struct thread {
    struct thread *next;
    pthread_t id;
    char *stack;
    size_t size;
    void *(*run)(void *);
    void *with, *answer;
    int left, over, free; /* nobody waits for it; its function has returned; only the stack is of use */
} thread;
/* A stack has its memory from the start (ps5_lazy.c would give it at the first access, which needs a stack to handle). */
int eager_memalign(void **to, size_t alignment, size_t size) __asm__("__wrap_posix_memalign");
static pthread_mutex_t threads_lock = PTHREAD_MUTEX_INITIALIZER;
static thread *threads;

static void *begin(void *p) {
    thread *t = p;
    _mm_setcsr(0x1f80);
    t->answer = t->run(t->with);
    __atomic_store_n(&t->over, 1, __ATOMIC_RELEASE);
    return t->answer;
}
/* With the lock: a stack of this size, used before or new. */
static thread *take(size_t size) {
    for (thread *t = threads; t; t = t->next) {
        if (!t->free && t->left && __atomic_load_n(&t->over, __ATOMIC_ACQUIRE) && !pthread_join(t->id, NULL)) t->free = 1;
        if (t->free && t->size == size) return t;
    }
    thread *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    if (eager_memalign((void **)&t->stack, PAGE, size)) { free(t); return NULL; }
    mprotect(t->stack, PAGE, PROT_NONE); /* running out of it stops the program instead of writing over something else */
    t->size = size; t->free = 1; t->next = threads; threads = t;
    return t;
}
int fgo_ps5_thread_create(pthread_t *out, const pthread_attr_t *how, void *(*run)(void *), void *with) {
    size_t size = 0; int detached = PTHREAD_CREATE_JOINABLE;
    if (how) { pthread_attr_getstacksize(how, &size); pthread_attr_getdetachstate(how, &detached); }
    size = ((size < ((size_t)2 << 20) ? (size_t)2 << 20 : size) + PAGE - 1) & ~(PAGE - 1);
    pthread_attr_t own;
    int answer = pthread_attr_init(&own);
    if (answer) return answer;
    pthread_mutex_lock(&threads_lock);
    thread *t = take(size);
    answer = t ? pthread_attr_setstack(&own, t->stack, size) : EAGAIN;
    if (!answer) {
        t->run = run; t->with = with; t->left = detached == PTHREAD_CREATE_DETACHED; t->over = 0; t->answer = NULL;
        answer = pthread_create(&t->id, &own, begin, t);
        if (!answer) { t->free = 0; *out = t->id; }
    }
    pthread_mutex_unlock(&threads_lock);
    pthread_attr_destroy(&own);
    return answer;
}
static thread *find(pthread_t id) {
    thread *t = threads;
    while (t && (t->free || !pthread_equal(t->id, id))) t = t->next;
    return t;
}
int fgo_ps5_thread_detach(pthread_t id) {
    pthread_mutex_lock(&threads_lock);
    thread *t = find(id);
    if (t) t->left = 1;
    pthread_mutex_unlock(&threads_lock);
    return t ? 0 : ESRCH;
}
int fgo_ps5_thread_join(pthread_t id, void **value) {
    /* found before, because a new thread can get the same number right after */
    pthread_mutex_lock(&threads_lock);
    thread *t = find(id);
    pthread_mutex_unlock(&threads_lock);
    const int answer = pthread_join(id, value);
    if (answer || !t) return answer;
    pthread_mutex_lock(&threads_lock);
    t->free = 1;
    pthread_mutex_unlock(&threads_lock);
    return 0;
}
/* Until a time of the wall clock. The function's end is looked at every millisecond; then the join is short. */
int fgo_ps5_timedjoin(pthread_t id, void **value, const struct timespec *until) {
    pthread_mutex_lock(&threads_lock);
    thread *t = find(id);
    pthread_mutex_unlock(&threads_lock);
    if (!t) return ESRCH;
    while (!__atomic_load_n(&t->over, __ATOMIC_ACQUIRE)) {
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        if (now.tv_sec > until->tv_sec || (now.tv_sec == until->tv_sec && now.tv_nsec >= until->tv_nsec)) return ETIMEDOUT;
        const struct timespec one = {0, 1000000};
        nanosleep(&one, NULL);
    }
    return fgo_ps5_thread_join(id, value);
}
int scePthreadRename(void *, const char *);
int fgo_ps5_thread_setname(pthread_t id, const char *name) { return scePthreadRename((void *)id, name); }

/* There are no libraries to load: what looks for one finds none. */
void *fgo_ps5_dlopen(const char *name, int flags) { (void)name; (void)flags; return NULL; }
void *fgo_ps5_dlsym(void *library, const char *name) { (void)library; (void)name; return NULL; }
int fgo_ps5_dlclose(void *library) { (void)library; return -1; }
char *fgo_ps5_dlerror(void) { return (char *)"no libraries on this system"; }
int fgo_ps5_dlinfo(void *library, int request, void *to) { (void)library; (void)request; (void)to; return -1; }
int fgo_ps5_dladdr(const void *address, void *info) { (void)address; (void)info; return 0; }
int dl_iterate_phdr(int (*tell)(void *, size_t, void *), void *data) { (void)tell; (void)data; return 0; }

/* Paths. Links are not used there, and the system's own answer for them is refused to a title. */
char *fgo_ps5_realpath(const char *path, char *resolved) {
    char out[1024]; size_t len = 0;
    if (!path || *path != '/') { errno = path && *path ? EINVAL : ENOENT; return NULL; }
    if (strlen(path) >= sizeof out) { errno = ENAMETOOLONG; return NULL; }
    for (const char *p = path; *p;) {
        while (*p == '/') ++p;
        const size_t n = strcspn(p, "/");
        if (!n) break;
        if (n == 2 && p[0] == '.' && p[1] == '.') { while (len && out[--len] != '/') {} }
        else if (n != 1 || *p != '.') { out[len++] = '/'; memcpy(out + len, p, n); len += n; }
        p += n;
    }
    if (!len) out[len++] = '/';
    out[len] = 0;
    struct stat st;
    if (stat(out, &st)) return NULL;
    if (!resolved && !(resolved = malloc(len + 1))) return NULL;
    return memcpy(resolved, out, len + 1);
}

/* Rust's standard library is built for FreeBSD 12 and later, whose file numbers have 64 bits; the console has the structures from before. */
#include <dirent.h>
struct stat12 {
    uint64_t dev, ino, nlink; uint16_t mode; int16_t pad0; uint32_t uid, gid; int32_t pad1; uint64_t rdev;
    struct timespec accessed, modified, changed, born; int64_t size, blocks; int32_t block; uint32_t flags; uint64_t gen, spare[10];
};
_Static_assert(sizeof(struct stat12) == 224, "as in FreeBSD 12");
struct dirent12 { uint64_t number; int64_t offset; uint16_t length; uint8_t type, pad0; uint16_t name_length, pad1; char name[256]; };
_Static_assert(sizeof(struct dirent12) == 280, "as in FreeBSD 12");
static int widen(int answer, const struct stat *s, struct stat12 *to) {
    if (answer) return answer;
    *to = (struct stat12){.dev = s->st_dev, .ino = s->st_ino, .nlink = s->st_nlink, .mode = s->st_mode, .uid = s->st_uid, .gid = s->st_gid, .rdev = s->st_rdev,
        .accessed = s->st_atim, .modified = s->st_mtim, .changed = s->st_ctim, .born = s->st_birthtim, .size = s->st_size, .blocks = s->st_blocks,
        .block = s->st_blksize, .flags = s->st_flags, .gen = s->st_gen};
    return 0;
}
int fgo_ps5_rust_stat(const char *path, struct stat12 *to) { struct stat s; return widen(stat(path, &s), &s, to); }
/* lstat is refused to a title (EPERM); there are no links to tell apart. */
int fgo_ps5_lstat(const char *path, struct stat *to) { return stat(path, to); }
int fgo_ps5_rust_lstat(const char *path, struct stat12 *to) { return fgo_ps5_rust_stat(path, to); }
int fgo_ps5_rust_fstat(int file, struct stat12 *to) { struct stat s; return widen(fstat(file, &s), &s, to); }
int fgo_ps5_rust_fstatat(int folder, const char *path, struct stat12 *to, int flags) {
    struct stat s;
    int answer = fstatat(folder, path, &s, flags);
    if (answer && errno == EPERM && *path == '/') answer = stat(path, &s);
    return widen(answer, &s, to);
}
/* Good until the next call on the same thread; Rust copies it before that, and passes over entries without a number. */
struct dirent12 *fgo_ps5_rust_readdir(DIR *folder) {
    static _Thread_local struct dirent12 to;
    const struct dirent *from = readdir(folder);
    if (!from) return NULL;
    memset(&to, 0, sizeof to);
    to.number = from->d_fileno ? from->d_fileno : 1; to.length = sizeof to; to.type = from->d_type;
    to.name_length = (uint16_t)strnlen(from->d_name, sizeof to.name - 1);
    memcpy(to.name, from->d_name, to.name_length);
    return &to;
}
/* libc++ asks it for the longest path; the system offers it to its own programs only. */
__attribute__((visibility("hidden"))) long pathconf(const char *path, int what) { (void)path; (void)what; return 1024; }
