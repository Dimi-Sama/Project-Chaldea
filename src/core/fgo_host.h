/* Inline host services of owned code that runs on Windows and on POSIX systems: a monotonic tick counter, the current
 * thread's system identity and the process environment. Windows: QueryPerformanceCounter / GetCurrentThreadId; POSIX:
 * CLOCK_MONOTONIC in nanoseconds / the kernel thread id. */
#ifndef FGO_HOST_H
#define FGO_HOST_H
#include <stdint.h>
#include <stdlib.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
static inline uint64_t fgo_host_ticks(void) { LARGE_INTEGER q; QueryPerformanceCounter(&q); return (uint64_t)q.QuadPart; }
static inline uint64_t fgo_host_tick_hz(void) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (uint64_t)f.QuadPart; }
static inline uint32_t fgo_host_thread_id(void) { return (uint32_t)GetCurrentThreadId(); }
static inline void fgo_host_yield(void) { SwitchToThread(); }
static inline void fgo_host_name_thread(const char *name) { (void)name; }
static inline int fgo_host_setenv(const char *name, const char *value) { return _putenv_s(name, value) || !SetEnvironmentVariableA(name, value); }
/* removes the variable (an empty value would still be "set" for getenv on POSIX) */
static inline int fgo_host_unsetenv(const char *name) { return _putenv_s(name, "") || !SetEnvironmentVariableA(name, NULL); }
/* creates one directory level; an existing directory is success */
static inline int fgo_host_mkdir(const char *path) { return CreateDirectoryA(path, NULL) || GetLastError() == ERROR_ALREADY_EXISTS; }
/* replaces `to` by `from` in one step (a reader sees the old or the new file); on failure `from` is deleted */
static inline int fgo_host_replace_file(const char *from, const char *to) {
    /* a scanner that reads the new or the old file holds it for a moment */
    for (int tries = 0; tries < 25; ++tries) {
        if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING)) return 1;
        const DWORD e = GetLastError(); if (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION) break;
        Sleep(10);
    }
    DeleteFileA(from); return 0;
}
#else
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#ifdef FGO_PS4
/* PlayStation 4 (Orbis OS, FreeBSD-based; OpenOrbis toolchain): libkernel's pthread_getthreadid_np / pthread_set_name_np */
#include <pthread.h> /* pthread_set_name_np */
#ifdef __cplusplus
extern "C"
#endif
int pthread_getthreadid_np(void);
#else
#include <sys/syscall.h>
#include <sys/prctl.h>
#endif
static inline uint64_t fgo_host_ticks(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
static inline uint64_t fgo_host_tick_hz(void) { return 1000000000u; }
/* A thread's id never changes: ask the kernel once per thread. The Vulkan executor checks its owner thread on every
   stream operation, and an uncached gettid was a system call per guest GL command (measured on the Deck in battle). */
static inline uint32_t fgo_host_thread_id(void) {
    static __thread uint32_t id;
#ifdef FGO_PS4
    if (!id) id = (uint32_t)pthread_getthreadid_np();
#else
    if (!id) id = (uint32_t)syscall(SYS_gettid);
#endif
    return id;
}
static inline void fgo_host_yield(void) { sched_yield(); }
/* a name for this thread in ps/top/perf (at most 15 characters) */
#ifdef FGO_PS4
#ifdef FGO_PS5
#ifdef __cplusplus
extern "C"
#endif
int fgo_ps5_thread_setname(pthread_t, const char *); /* ps5_system.c */
static inline void fgo_host_name_thread(const char *name) { fgo_ps5_thread_setname(pthread_self(), name); }
#else
static inline void fgo_host_name_thread(const char *name) { pthread_set_name_np(pthread_self(), name); }
#endif
#else
static inline void fgo_host_name_thread(const char *name) { prctl(PR_SET_NAME, name, 0, 0, 0); }
#endif
static inline int fgo_host_setenv(const char *name, const char *value) { return setenv(name, value, 1); }
static inline int fgo_host_unsetenv(const char *name) { return unsetenv(name); }
static inline int fgo_host_mkdir(const char *path) { return !mkdir(path, 0777) || errno == EEXIST; }
static inline int fgo_host_replace_file(const char *from, const char *to) {
    if (!rename(from, to)) return 1;
    unlink(from); return 0;
}
#endif
/* seconds between two tick values */
static inline double fgo_host_seconds(uint64_t from, uint64_t to) { return (double)(to - from) / (double)fgo_host_tick_hz(); }
#endif
