/* The Win32 subset the executor's own host code uses, implemented on POSIX (Linux). Included instead of <windows.h>
 * (and <intrin.h>, <io.h>, <direct.h>) when _WIN32 is not defined; never on Windows.
 *
 * This is host code, not guest ABI: the guest's view of these services is built by the executor's adapters (and the
 * guest-visible kernel32 subset of win32_posix.cpp). The names keep their Win32 meaning so the executor's validated
 * Windows logic runs unchanged on Linux:
 *   - SRWLOCK, CRITICAL_SECTION (recursive), CONDITION_VARIABLE on pthreads;
 *   - kernel event handles are the owned events of guest_sync.h (one handle space with the guest's events); thread,
 *     waitable timer, mutex and section handles are objects of win32_posix.cpp; WaitForSingleObject and CloseHandle
 *     dispatch on the handle;
 *   - VirtualAlloc/VirtualFree/VirtualProtect/VirtualQuery on mmap/mprotect and the process's mapping table;
 *   - vectored exception handlers on sigaction (SIGSEGV, SIGBUS, SIGILL, SIGFPE): the handler sees an EXCEPTION_RECORD
 *     and a CONTEXT built from the signal, and EXCEPTION_CONTINUE_EXECUTION resumes with the CONTEXT it changed;
 *   - GetLastError/SetLastError per thread; GetCurrentThreadId = the kernel thread id (guest_sync.h's).
 * Anything a Windows-only diagnostic needs and Linux does not have (dbghelp, the loader's module list, unwind tables)
 * is reported unavailable rather than imitated. */
#ifndef FGO_WIN32_COMPAT_H
#define FGO_WIN32_COMPAT_H
#ifdef _WIN32
#error win32_compat.h is the POSIX implementation; include <windows.h> on Windows
#endif
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include "host_cpu.h"

/* ---- types */
typedef int BOOL;
typedef uint8_t BYTE, UCHAR, BOOLEAN;
typedef uint16_t WORD, USHORT;
typedef uint32_t DWORD, ULONG, UINT;
typedef int32_t LONG, INT;
typedef int16_t SHORT;
typedef char CHAR;
typedef float FLOAT;
typedef int64_t LONGLONG, LONG_PTR, INT_PTR;
typedef uint64_t ULONGLONG, DWORD64, DWORD_PTR, ULONG_PTR, UINT_PTR, SIZE_T;
typedef void VOID, *PVOID, *LPVOID, *HANDLE, *HMODULE, *HINSTANCE, *HWND, *HDC, *HGLRC, *HICON, *HCURSOR, *HBRUSH, *HMENU, *FARPROC;
typedef const void *LPCVOID;
typedef char *LPSTR;
typedef const char *LPCSTR;
typedef const char16_t *LPCWSTR;
typedef DWORD *LPDWORD, *PDWORD;
typedef LONG HRESULT;
typedef uint64_t WPARAM;
typedef int64_t LPARAM, LRESULT;
typedef union { struct { DWORD LowPart; LONG HighPart; }; struct { DWORD LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER;
typedef union { struct { DWORD LowPart; DWORD HighPart; }; ULONGLONG QuadPart; } ULARGE_INTEGER;
typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;
typedef struct { DWORD nLength; void *lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;
#define WINAPI
#define CALLBACK
#define APIENTRY
#define __stdcall
#define __cdecl
#define TRUE 1
#define FALSE 0
#define MAX_PATH 260
#define INFINITE 0xFFFFFFFFu
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define S_OK ((HRESULT)0)
#define E_NOTIMPL ((HRESULT)0x80004001)
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define E_POINTER ((HRESULT)0x80004003)
#define E_FAIL ((HRESULT)0x80004005)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)

/* ---- error codes (winerror.h) */
enum {
    ERROR_SUCCESS = 0, ERROR_INVALID_FUNCTION = 1, ERROR_FILE_NOT_FOUND = 2, ERROR_PATH_NOT_FOUND = 3, ERROR_ACCESS_DENIED = 5,
    ERROR_INVALID_HANDLE = 6, ERROR_NOT_ENOUGH_MEMORY = 8, ERROR_OUTOFMEMORY = 14, ERROR_NOT_SAME_DEVICE = 17, ERROR_HANDLE_EOF = 38,
    ERROR_NOT_SUPPORTED = 50, ERROR_FILE_EXISTS = 80, ERROR_INVALID_PARAMETER = 87, ERROR_DISK_FULL = 112, ERROR_INSUFFICIENT_BUFFER = 122,
    ERROR_INVALID_NAME = 123, ERROR_NEGATIVE_SEEK = 131, ERROR_ALREADY_EXISTS = 183, ERROR_NO_MORE_ITEMS = 259, ERROR_IO_INCOMPLETE = 996,
    ERROR_INVALID_ADDRESS = 487, ERROR_IO_PENDING = 997, ERROR_TIMEOUT = 1460,
};
/* ---- waits */
#define WAIT_OBJECT_0 0u
#define WAIT_ABANDONED 0x80u
#define WAIT_IO_COMPLETION 0xC0u
#define WAIT_TIMEOUT 0x102u
#define WAIT_FAILED 0xFFFFFFFFu
#define MAXIMUM_WAIT_OBJECTS 64
#define STATUS_WAIT_0 0u
/* ---- memory */
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_DECOMMIT 0x4000u
#define MEM_RELEASE 0x8000u
#define MEM_FREE 0x10000u
#define MEM_PRIVATE 0x20000u
#define MEM_MAPPED 0x40000u
#define MEM_IMAGE 0x1000000u
#define PAGE_NOACCESS 0x01u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define PAGE_WRITECOPY 0x08u
#define PAGE_EXECUTE 0x10u
#define PAGE_EXECUTE_READ 0x20u
#define PAGE_EXECUTE_READWRITE 0x40u
#define PAGE_EXECUTE_WRITECOPY 0x80u
#define PAGE_GUARD 0x100u
typedef struct {
    PVOID BaseAddress, AllocationBase;
    DWORD AllocationProtect; WORD PartitionId;
    SIZE_T RegionSize;
    DWORD State, Protect, Type;
} MEMORY_BASIC_INFORMATION, *PMEMORY_BASIC_INFORMATION;
/* ---- threads, processes */
#define CREATE_SUSPENDED 0x4u
#define STACK_SIZE_PARAM_IS_A_RESERVATION 0x10000u
#define THREAD_PRIORITY_NORMAL 0
#define THREAD_PRIORITY_ABOVE_NORMAL 1
#define THREAD_PRIORITY_HIGHEST 2
#define THREAD_PRIORITY_TIME_CRITICAL 15
#define STILL_ACTIVE 259u
#define DUPLICATE_SAME_ACCESS 0x2u
#define TIMER_ALL_ACCESS 0x1F0003u
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2u
typedef DWORD (*LPTHREAD_START_ROUTINE)(void *);
typedef struct {
    union { DWORD dwOemId; struct { WORD wProcessorArchitecture, wReserved; }; };
    DWORD dwPageSize; LPVOID lpMinimumApplicationAddress, lpMaximumApplicationAddress; DWORD_PTR dwActiveProcessorMask;
    DWORD dwNumberOfProcessors, dwProcessorType, dwAllocationGranularity; WORD wProcessorLevel, wProcessorRevision;
} SYSTEM_INFO, *LPSYSTEM_INFO;
typedef struct {
    DWORD cb, PageFaultCount; SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
    QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage, PrivateUsage;
} PROCESS_MEMORY_COUNTERS_EX;
typedef PROCESS_MEMORY_COUNTERS_EX PROCESS_MEMORY_COUNTERS;
typedef struct { LPVOID lpBaseOfDll; DWORD SizeOfImage; LPVOID EntryPoint; } MODULEINFO;
typedef int PROCESS_INFORMATION_CLASS;
typedef struct { ULONG Version, ControlMask, StateMask; } PROCESS_POWER_THROTTLING_STATE;
#define PROCESS_POWER_THROTTLING_CURRENT_VERSION 1
#define PROCESS_POWER_THROTTLING_EXECUTION_SPEED 0x1
#define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
/* ---- files (the executor's legacy diagnostic paths) */
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define OPEN_EXISTING 3u
#define FILE_FLAG_OVERLAPPED 0x40000000u
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define MOVEFILE_REPLACE_EXISTING 0x1u
#define MOVEFILE_WRITE_THROUGH 0x8u
typedef enum { GetFileExInfoStandard } GET_FILEEX_INFO_LEVELS;
typedef struct { DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow; } WIN32_FILE_ATTRIBUTE_DATA;
/* ---- modules */
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x2u
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 0x4u
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x800u
/* ---- exceptions */
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005u
#define EXCEPTION_ILLEGAL_INSTRUCTION 0xC000001Du
#define EXCEPTION_INT_DIVIDE_BY_ZERO 0xC0000094u
#define EXCEPTION_PRIV_INSTRUCTION 0xC0000096u
#define EXCEPTION_STACK_OVERFLOW 0xC00000FDu
#define EXCEPTION_CONTINUE_EXECUTION (-1)
#define EXCEPTION_CONTINUE_SEARCH 0
#define EXCEPTION_EXECUTE_HANDLER 1
#define EXCEPTION_MAXIMUM_PARAMETERS 15
typedef struct _EXCEPTION_RECORD {
    DWORD ExceptionCode, ExceptionFlags; struct _EXCEPTION_RECORD *ExceptionRecord; PVOID ExceptionAddress;
    DWORD NumberParameters; ULONG_PTR ExceptionInformation[EXCEPTION_MAXIMUM_PARAMETERS];
} EXCEPTION_RECORD;
/* the integer registers of the fault (the floating-point state stays in the signal frame) */
typedef struct {
    DWORD64 Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi, R8, R9, R10, R11, R12, R13, R14, R15, Rip;
    DWORD EFlags;
} CONTEXT;
typedef struct { EXCEPTION_RECORD *ExceptionRecord; CONTEXT *ContextRecord; } EXCEPTION_POINTERS;
typedef LONG (*PVECTORED_EXCEPTION_HANDLER)(EXCEPTION_POINTERS *);
/* ---- window messages the executor names */
#define WM_CREATE 0x0001u
#define WM_DESTROY 0x0002u
#define WM_CLOSE 0x0010u
#define WM_QUIT 0x0012u
#define SM_DIGITIZER 94
#define PM_REMOVE 0x1u
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
/* ---- sockets (the virtual LAN's Winsock-shaped values) */
typedef uint64_t SOCKET;
typedef struct { WORD wVersion, wHighVersion; unsigned short iMaxSockets, iMaxUdpDg; char *lpVendorInfo; char szDescription[257], szSystemStatus[129]; } WSADATA;
#define WSAENETDOWN 10050

/* ---- implementation (win32_posix.cpp) */
#ifdef __cplusplus
extern "C" {
#endif
DWORD GetLastError(void);
void SetLastError(DWORD);
DWORD GetCurrentThreadId(void);
DWORD GetCurrentProcessId(void);
HANDLE GetCurrentProcess(void);
HANDLE GetCurrentThread(void);
BOOL QueryPerformanceCounter(LARGE_INTEGER *);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *);
ULONGLONG GetTickCount64(void);
DWORD GetTickCount(void);
void GetSystemTimeAsFileTime(FILETIME *);
void GetSystemInfo(SYSTEM_INFO *);
void Sleep(DWORD ms);
BOOL SwitchToThread(void);
/* virtual memory */
LPVOID VirtualAlloc(LPVOID address, SIZE_T bytes, DWORD type, DWORD protect);
BOOL VirtualFree(LPVOID address, SIZE_T bytes, DWORD type);
BOOL VirtualProtect(LPVOID address, SIZE_T bytes, DWORD protect, DWORD *old);
SIZE_T VirtualQuery(LPCVOID address, MEMORY_BASIC_INFORMATION *info, SIZE_T bytes);
BOOL ReadProcessMemory(HANDLE process, LPCVOID address, LPVOID out, SIZE_T bytes, SIZE_T *read);
BOOL GetProcessMemoryInfo(HANDLE process, PROCESS_MEMORY_COUNTERS *counters, DWORD bytes);
/* handles: events (guest_sync.h), threads, waitable timers, mutexes, sections */
HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCSTR name);
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCWSTR name);
BOOL SetEvent(HANDLE);
BOOL ResetEvent(HANDLE);
DWORD WaitForSingleObject(HANDLE, DWORD ms);
DWORD WaitForSingleObjectEx(HANDLE, DWORD ms, BOOL alertable);
DWORD WaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL all, DWORD ms);
BOOL CloseHandle(HANDLE);
BOOL DuplicateHandle(HANDLE source_process, HANDLE source, HANDLE target_process, HANDLE *target, DWORD access, BOOL inherit, DWORD options);
HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stack, LPTHREAD_START_ROUTINE start, LPVOID argument, DWORD flags, LPDWORD id);
DWORD ResumeThread(HANDLE);
BOOL GetExitCodeThread(HANDLE, LPDWORD code);
BOOL SetThreadPriority(HANDLE, int priority);
DWORD SetThreadIdealProcessor(HANDLE, DWORD processor);
DWORD GetCurrentProcessorNumber(void);
BOOL SetProcessAffinityMask(HANDLE process, DWORD_PTR mask);
BOOL SetProcessInformation(HANDLE process, PROCESS_INFORMATION_CLASS kind, LPVOID data, DWORD bytes);
HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR name, DWORD flags, DWORD access);
BOOL SetWaitableTimer(HANDLE, const LARGE_INTEGER *due, LONG period, void *completion, LPVOID argument, BOOL resume);
HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES, BOOL initial_owner, LPCWSTR name);
BOOL ReleaseMutex(HANDLE);
HANDLE CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES, DWORD protect, DWORD size_high, DWORD size_low, LPCWSTR name);
LPVOID MapViewOfFile(HANDLE section, DWORD access, DWORD offset_high, DWORD offset_low, SIZE_T bytes);
BOOL UnmapViewOfFile(LPCVOID view);
/* vectored exception handlers */
PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER handler);
ULONG RemoveVectoredExceptionHandler(PVOID handle);
/* modules: the program and the shared objects of this process (dladdr); no Windows module ever exists */
BOOL GetModuleHandleExA(DWORD flags, LPCSTR name_or_address, HMODULE *module);
DWORD GetModuleFileNameA(HMODULE module, LPSTR out, DWORD bytes);
HMODULE GetModuleHandleA(LPCSTR name);
HMODULE GetModuleHandleW(LPCWSTR name);
FARPROC GetProcAddress(HMODULE module, LPCSTR name);
HMODULE LoadLibraryExA(LPCSTR name, HANDLE file, DWORD flags);
HMODULE LoadLibraryA(LPCSTR name);
BOOL GetModuleInformation(HANDLE process, HMODULE module, MODULEINFO *info, DWORD bytes);
/* files (host paths) */
DWORD GetFileAttributesA(LPCSTR path);
BOOL GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID out);
BOOL CreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES);
BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists);
#ifdef __cplusplus
}
#endif

/* ---- SRW locks, critical sections, condition variables (inline: they are on hot paths) */
typedef struct { pthread_rwlock_t lock; } SRWLOCK, *PSRWLOCK;
#define SRWLOCK_INIT { PTHREAD_RWLOCK_INITIALIZER }
static inline void InitializeSRWLock(SRWLOCK *l) { pthread_rwlock_init(&l->lock, NULL); }
static inline void AcquireSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_wrlock(&l->lock); }
static inline void ReleaseSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_unlock(&l->lock); }
static inline void AcquireSRWLockShared(SRWLOCK *l) { pthread_rwlock_rdlock(&l->lock); }
static inline void ReleaseSRWLockShared(SRWLOCK *l) { pthread_rwlock_unlock(&l->lock); }
static inline BOOLEAN TryAcquireSRWLockExclusive(SRWLOCK *l) { return pthread_rwlock_trywrlock(&l->lock) == 0; }
static inline BOOLEAN TryAcquireSRWLockShared(SRWLOCK *l) { return pthread_rwlock_tryrdlock(&l->lock) == 0; }
/* OwningThread and RecursionCount as Windows keeps them (the owner's thread id as a HANDLE value), written only by the
   owner while it holds the mutex */
typedef struct { pthread_mutex_t mutex; HANDLE OwningThread; LONG RecursionCount; } CRITICAL_SECTION, *LPCRITICAL_SECTION;
static inline void InitializeCriticalSection(CRITICAL_SECTION *c) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&c->mutex, &a); pthread_mutexattr_destroy(&a);
    c->OwningThread = NULL; c->RecursionCount = 0;
}
static inline BOOL InitializeCriticalSectionAndSpinCount(CRITICAL_SECTION *c, DWORD spin) { (void)spin; InitializeCriticalSection(c); return TRUE; }
static inline BOOL InitializeCriticalSectionEx(CRITICAL_SECTION *c, DWORD spin, DWORD flags) { (void)spin; (void)flags; InitializeCriticalSection(c); return TRUE; }
static inline void EnterCriticalSection(CRITICAL_SECTION *c) {
    pthread_mutex_lock(&c->mutex); c->OwningThread = (HANDLE)(uintptr_t)GetCurrentThreadId(); c->RecursionCount++;
}
static inline void LeaveCriticalSection(CRITICAL_SECTION *c) { if (--c->RecursionCount == 0) c->OwningThread = NULL; pthread_mutex_unlock(&c->mutex); }
static inline BOOL TryEnterCriticalSection(CRITICAL_SECTION *c) {
    if (pthread_mutex_trylock(&c->mutex)) return FALSE;
    c->OwningThread = (HANDLE)(uintptr_t)GetCurrentThreadId(); c->RecursionCount++; return TRUE;
}
static inline void DeleteCriticalSection(CRITICAL_SECTION *c) { pthread_mutex_destroy(&c->mutex); }
typedef struct { pthread_cond_t cond; } CONDITION_VARIABLE, *PCONDITION_VARIABLE;
#define CONDITION_VARIABLE_INIT { PTHREAD_COND_INITIALIZER }
static inline void InitializeConditionVariable(CONDITION_VARIABLE *v) { pthread_cond_init(&v->cond, NULL); }
static inline void WakeConditionVariable(CONDITION_VARIABLE *v) { pthread_cond_signal(&v->cond); }
static inline void WakeAllConditionVariable(CONDITION_VARIABLE *v) { pthread_cond_broadcast(&v->cond); }
/* FALSE with ERROR_TIMEOUT when the time ran out (the CONDITION_VARIABLE's clock is CLOCK_REALTIME, as a statically
   initialised pthread_cond_t's is) */
static inline BOOL fgo_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex, pthread_rwlock_t *rw, DWORD ms) {
    (void)rw;
    if (ms == INFINITE) { pthread_cond_wait(cond, mutex); return TRUE; }
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    if (pthread_cond_timedwait(cond, mutex, &t) == ETIMEDOUT) { SetLastError(ERROR_TIMEOUT); return FALSE; }
    return TRUE;
}
/* the critical section is entered once by the caller (as Windows requires); its owner fields follow the release and the
   re-acquisition inside the wait */
static inline BOOL SleepConditionVariableCS(CONDITION_VARIABLE *v, CRITICAL_SECTION *c, DWORD ms) {
    const LONG count = c->RecursionCount; HANDLE owner = c->OwningThread;
    c->RecursionCount = 0; c->OwningThread = NULL;
    const BOOL r = fgo_cond_wait(&v->cond, &c->mutex, NULL, ms);
    c->RecursionCount = count; c->OwningThread = owner;
    return r;
}

/* ---- Interlocked and compiler intrinsics of <intrin.h> the executor uses */
static inline LONG InterlockedIncrement(volatile LONG *p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedDecrement(volatile LONG *p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedExchange(volatile LONG *p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG cmp) { __atomic_compare_exchange_n(p, &cmp, v, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return cmp; }
#define _InterlockedIncrement InterlockedIncrement
#define _InterlockedDecrement InterlockedDecrement
#define _InterlockedExchange InterlockedExchange
#define _InterlockedCompareExchange InterlockedCompareExchange
static inline void _ReadWriteBarrier(void) { __atomic_signal_fence(__ATOMIC_SEQ_CST); }
#define MemoryBarrier() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define YieldProcessor() fgo_cpu_relax()
static inline void fgo_cpuidex(int out[4], int leaf, int sub) { fgo_host_cpuid(out, leaf, sub); }
#define __cpuidex(out, leaf, sub) fgo_cpuidex((out), (leaf), (sub))
#ifndef __cpuid_msvc_defined
#define __cpuid_msvc_defined
#endif
static inline unsigned char _BitScanForward(unsigned long *index, unsigned long mask) { if (!mask) return 0; *index = (unsigned long)__builtin_ctzl(mask); return 1; }
static inline unsigned char _BitScanReverse(unsigned long *index, unsigned long mask) { if (!mask) return 0; *index = 63u - (unsigned long)__builtin_clzl(mask); return 1; }
static inline unsigned char _BitScanForward64(unsigned long *index, unsigned long long mask) { if (!mask) return 0; *index = (unsigned long)__builtin_ctzll(mask); return 1; }
static inline unsigned char _BitScanReverse64(unsigned long *index, unsigned long long mask) { if (!mask) return 0; *index = 63u - (unsigned long)__builtin_clzll(mask); return 1; }
#define _byteswap_ushort __builtin_bswap16
#define _byteswap_ulong __builtin_bswap32
#define _byteswap_uint64 __builtin_bswap64

/* ---- CRT names of <io.h>, <direct.h>, <string.h> (host side) */
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _strdup strdup
#define _access access
#define _getpid getpid
#define _snprintf snprintf
#define _vsnprintf vsnprintf
static inline int _mkdir(const char *path) { return mkdir(path, 0777); }
#define _rmdir rmdir
#define _unlink unlink
#define _fseeki64 fseeko
#define _ftelli64 ftello
#define _fileno fileno
#define _isatty isatty
#define _O_BINARY 0
#define _O_TEXT 0
#define __debugbreak() __builtin_trap()
static inline int *_errno(void) { return &errno; }
/* the executor's legacy (pre-PORTABLE) file adapters, shadowed by the PORTABLE ones: the Windows CRT structures they
   would fill have no host counterpart here, so they report that the function is not available */
struct _stat64;
struct __finddata64_t;
static inline int _stat64(const char *, struct _stat64 *) { errno = ENOSYS; return -1; }
static inline intptr_t _findfirst64(const char *, struct __finddata64_t *) { errno = ENOSYS; return -1; }
static inline int _findnext64(intptr_t, struct __finddata64_t *) { errno = ENOSYS; return -1; }
static inline int _findclose(intptr_t) { errno = ENOSYS; return -1; }

/* ---- <xthreads.h> types of the msvcp140 thread support, for the executor's native-library branches (never taken on
   this host: no msvcp140 module exists, GetModuleHandleA("msvcp140.dll") is NULL) and the sizes it checks */
struct _Mtx_internal_imp_t { unsigned char bytes[80]; };
struct _Cnd_internal_imp_t { unsigned char bytes[72]; };
typedef struct _Mtx_internal_imp_t *_Mtx_t;
typedef struct _Cnd_internal_imp_t *_Cnd_t;
typedef struct { void *_Hnd; unsigned int _Id; } _Thrd_t;
typedef struct { int64_t tv_sec; long tv_nsec; } _timespec64;
#endif
