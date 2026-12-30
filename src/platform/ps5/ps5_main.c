/* The start of the program on a PlayStation 5: a homebrew title, whose folder is /app0. It holds
 *   game/      the player's own copy (App/ago.exe and the rest)
 *   data/      the program's data
 *   user/      made here: settings, Masters, sessions, prepared shaders, the log (latest.log, previous.log)
 *   fgo.ini    optional: FGO_NAME=value, one a line, over what is set below
 * The messages go to the log: a title's own first descriptors lead nowhere, and it may not lead them elsewhere (dup2 is refused). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#include <xmmintrin.h>
#include "ps4_memory.h"

#define ROOT "/app0"
#define USER ROOT "/user"
#define GAME ROOT "/game"
#define PROFILES USER "/profiles"
#define OUTPUT USER "/isolated"

int fgo_program_main(int argc, char **argv); /* session.c */
int sceSystemServiceLoadExec(const char *path, const char *const *args);
int sceSystemServiceHideSplashScreen(void);
int sceKernelUsleep(unsigned);

static int log_to = -1;
/* What Rust writes to the first two descriptors (scripts/ps5/kit.sh leads it here); C and C++ have a stream of their own on the same file. */
ssize_t fgo_ps5_rust_write(int to, const void *from, size_t size) {
    return write((to == 1 || to == 2) && log_to >= 0 ? log_to : to, from, size);
}
ssize_t fgo_ps5_rust_writev(int to, const struct iovec *parts, int count) {
    return writev((to == 1 || to == 2) && log_to >= 0 ? log_to : to, parts, count);
}
static void open_log(void) {
    rename(USER "/latest.log", USER "/previous.log");
    log_to = open(USER "/latest.log", O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
    /* whole lines: a line that is lost at the end is the one that would say why */
    if (freopen(USER "/latest.log", "a", stderr)) setvbuf(stderr, NULL, _IOLBF, 1 << 12);
    if (freopen(USER "/latest.log", "a", stdout)) setvbuf(stdout, NULL, _IOLBF, 1 << 12);
}
static void leave(void) {
    fflush(NULL);
    /* the only end that the system does not show as an error */
    sceSystemServiceLoadExec("exit", NULL);
    for (;;) sceKernelUsleep(100000);
}
static void settings(void) {
    FILE *f = fopen(ROOT "/fgo.ini", "r");
    char line[1024];
    while (f && fgets(line, sizeof line, f)) {
        char *value = strchr(line, '=');
        if (strncmp(line, "FGO_", 4) || !value) continue;
        *value++ = 0; value[strcspn(value, "\r\n")] = 0;
        if (*value) setenv(line, value, 1); else unsetenv(line);
        fprintf(stderr, "[ps5] %s=%s\n", line, value);
    }
    if (f) fclose(f);
}
/* What the system lets a title do with files: one line in the log, so that one start tells about all of them. */
#include <dirent.h>
#include <sys/file.h>
#include <sys/mman.h>
static void tell(const char *what, int failed) { const int why = errno; if (failed) fprintf(stderr, " %s:%d", what, why); else fprintf(stderr, " %s:ok", what); }
static void try_files(void) {
    static const char *const seen[] = {"/", ROOT, ROOT "/game", GAME "/App/ago.exe", ROOT "/data", USER};
    struct stat st; char byte = 1;
    fprintf(stderr, "[ps5] files:");
    for (size_t i = 0; i < sizeof seen / sizeof *seen; ++i) tell(seen[i], stat(seen[i], &st));
    tell("lstat", lstat(USER, &st)); tell("fstatat", fstatat(AT_FDCWD, USER, &st, AT_SYMLINK_NOFOLLOW));
    DIR *d = opendir(USER); tell("opendir", !d); if (d) { tell("readdir", !readdir(d)); closedir(d); }
    int f = open(USER, O_RDONLY | O_DIRECTORY | O_NOFOLLOW); tell("open-folder", f < 0); if (f >= 0) { tell("fsync-folder", fsync(f)); close(f); }
    f = open(USER "/try", O_RDWR | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600); tell("open", f < 0);
    if (f >= 0) {
        tell("write", write(f, &byte, 1) != 1); tell("pwrite", pwrite(f, &byte, 1, 1) != 1); tell("pread", pread(f, &byte, 1, 0) != 1);
        tell("fstat", fstat(f, &st)); tell("ftruncate", ftruncate(f, 16384)); tell("fsync", fsync(f)); tell("flock", flock(f, LOCK_EX | LOCK_NB));
        struct flock whole = {.l_type = F_WRLCK, .l_whence = SEEK_SET}; tell("fcntl-lock", fcntl(f, F_SETLK, &whole) == -1);
        void *m = mmap(NULL, 16384, PROT_READ, MAP_SHARED, f, 0); tell("mmap-file", m == MAP_FAILED); if (m != MAP_FAILED) munmap(m, 16384);
        close(f);
    }
    f = open(USER "/try2", O_WRONLY | O_CREAT | O_EXCL, 0600); tell("open-new", f < 0); if (f >= 0) close(f);
    tell("rename-over", rename(USER "/try", USER "/try2")); tell("link", link(USER "/try2", USER "/try3")); unlink(USER "/try3");
    tell("chmod", chmod(USER "/try2", 0600)); tell("unlink", unlink(USER "/try2")); tell("mkdir", mkdir(USER "/try4", 0700)); tell("mkdir-again", mkdir(USER "/try4", 0700)); tell("rmdir", rmdir(USER "/try4"));
    fprintf(stderr, "\n");
}
/* Where the memory goes, every ten seconds while it changes: a title that runs out of it just ends. */
void fgo_ps5_heap_size(size_t *mapped, size_t *blocks); /* ps5_lazy.c */
static void memory_line(void) {
    static uint64_t before;
    fgo_ps4_vm_stats vm; size_t heap = 0, blocks = 0;
    fgo_ps4_vm_get_stats(&vm); fgo_ps5_heap_size(&heap, &blocks);
    const uint64_t now = (vm.direct_available >> 26) ^ (vm.committed >> 26 << 20) ^ ((uint64_t)heap >> 26 << 40);
    if (now == before) return;
    before = now;
    fprintf(stderr, "[ps5] memory in MiB: largest free part %llu; game and program %llu used of %llu asked for (%zu large blocks, %llu first accesses, %llu refused, 0x%08x); heap %zu; flexible free %llu\n",
        (unsigned long long)(vm.direct_available >> 20), (unsigned long long)(vm.committed >> 20), (unsigned long long)(vm.reserved >> 20), blocks,
        (unsigned long long)vm.lazy_faults, (unsigned long long)vm.failures, (unsigned)vm.last_error, heap >> 20, (unsigned long long)(vm.flexible_available >> 20));
}
static void *watch_memory(void *p) { for (;;) { memory_line(); sceKernelUsleep(10000000); } return p; }
typedef struct { int argc; char **argv; int result; } arguments;
static void *game(void *p) { arguments *a = p; a->result = fgo_program_main(a->argc, a->argv); return NULL; }

int main(void) {
    _mm_setcsr(0x1f80);
    static const char *const folders[] = {USER, PROFILES, USER "/shaders", OUTPUT, OUTPUT "/build", OUTPUT "/build/boot-p2"};
    for (size_t i = 0; i < sizeof folders / sizeof *folders; ++i) mkdir(folders[i], 0777);
    open_log();
    fgo_ps4_vm_stats vm; fgo_ps4_vm_get_stats(&vm);
    fprintf(stderr, "[ps5] Project Chaldea, build %s; direct memory %llu MiB, largest free part %llu MiB, flexible %llu MiB\n", FGO_PS5_COMMIT,
        (unsigned long long)(vm.direct_total >> 20), (unsigned long long)(vm.direct_available >> 20), (unsigned long long)(vm.flexible_available >> 20));
    static const char *const values[][2] = {
        {"FGO_WORK_ROOT", GAME}, {"FGO_OUTPUT_ROOT", OUTPUT}, {"FGO_SHADER_CACHE", USER "/shaders"}, {"FGO_SETTINGS_FILE", USER "/settings.ini"},
        {"FGO_PORTABLE_PROFILES_ROOT", PROFILES}, {"FGO_RENDER_MODE", "uhd"}, {"FGO_RENDERER_FALLBACK", "0"}, {"FGO_PORTABLE_PLAY", "1"}, {"FGO_PORTABLE_LOCAL_SUMMON", "1"},
        {"FGO_BOOT_FRAMES", "0"}, {"FGO_BOOT_STARTUP_PASSES", "0"}, {"FGO_BOOT_UNWIND_SELFTEST", "0"}, {"FGO_VK_PRESENT", "fifo"}, {"FGO_LANGUAGE", "en"},
        {"FGO_FSR2_NO_WAVE64", "1"}, {"FGO_FSR2_NO_FP16", "1"}, /* the GPU stopped in FSR 2 with them; fgo.ini: FGO_X= takes a setting away */
        {"FGO_PS4_THREAD_STACK_MB", "16"}, {"HOME", USER}, {"TMPDIR", USER},
    };
    for (size_t i = 0; i < sizeof values / sizeof *values; ++i) setenv(values[i][0], values[i][1], 1);
    settings();
    try_files();
    { const char *lazy = getenv("FGO_PS4_DEMAND_COMMIT"); fgo_ps4_demand_commit = !lazy || strcmp(lazy, "0"); }
    /* the game has a fixed address: nothing else may be there */
    void *at = fgo_ps4_mmap((void *)(uintptr_t)0x140000000ull, 0x2039000, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    fgo_ps4_vm_get_stats(&vm);
    fprintf(stderr, "[ps5] the game's address: %s (kernel 0x%08x)\n", at == MAP_FAILED ? "TAKEN" : "free", (unsigned)vm.last_error);
    if (at != MAP_FAILED) fgo_ps4_munmap(at, 0x2039000);
    char session[256], sub[300];
    const time_t now = time(NULL);
    snprintf(session, sizeof session, OUTPUT "/build/boot-p2/portable-play-%lld", (long long)now);
    mkdir(session, 0777);
    static const char *const parts[] = {"state", "cache", "log"};
    for (int i = 0; i < 3; ++i) { snprintf(sub, sizeof sub, "%s/%s", session, parts[i]); mkdir(sub, 0777); }
    char *argv[] = {(char *)"eboot.bin", (char *)"portable", (char *)"vulkan", (char *)GAME "/App/ago.exe", (char *)ROOT "/data", session, NULL};
    arguments a = {6, argv, 1};
    pthread_attr_t how; pthread_t thread;
    pthread_attr_init(&how);
    pthread_attr_setstacksize(&how, (size_t)256 << 20); /* the game's calls are the program's own, and deep */
    const int error = pthread_create(&thread, &how, game, &a);
    pthread_t watcher; pthread_create(&watcher, NULL, watch_memory, NULL);
    if (error) fprintf(stderr, "[ps5] no thread for the game: %d\n", error);
    else pthread_join(thread, NULL);
    memory_line();
    fprintf(stderr, "[ps5] the game ended: %d\n", a.result);
    sceSystemServiceHideSplashScreen();
    leave();
}
