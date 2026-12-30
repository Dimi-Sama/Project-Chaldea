/* POSIX implementation of win32_compat.h (the executor's host services) and of the guest-visible kernel32 subset that
 * the Windows build passes through to the system (win32_posix_lookup). Linux only. See win32_compat.h for the model. */
#ifndef _WIN32
#include "win32_compat.h"
#include "guest_crt.h"
#include "guest_sync.h"
#include "../../../core/fgo_host.h"
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <sys/resource.h>
#include <sys/uio.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
typedef unsigned long long u64; /* the guest word (guest_crt.h's) */
#ifdef FGO_PS4
/* PlayStation 4 (Orbis OS): anonymous memory is direct memory through src/platform/ps4/ps4_memory.c (the kernel's own
   anonymous mmap draws on a small pool); no procfs, no memfd, no dladdr. FreeBSD signal numbers and context layout. */
#include "ps4_memory.h"
#define mmap fgo_ps4_mmap
#define munmap fgo_ps4_munmap
#define mprotect fgo_ps4_mprotect
#define madvise fgo_ps4_madvise
extern "C" int sceKernelGetCurrentCpu(void);
extern "C" int sceKernelVirtualQuery(const void *, int, void *, size_t);
#define sched_getcpu() sceKernelGetCurrentCpu()
#endif

/* ---------------------------------------------------------------- identity, errors, time */
static thread_local DWORD last_error;
extern "C" DWORD GetLastError(void) { return last_error; }
extern "C" void SetLastError(DWORD e) { last_error = e; }
extern "C" DWORD GetCurrentThreadId(void) { return gsync::thread_id(); }
extern "C" DWORD GetCurrentProcessId(void) { return (DWORD)getpid(); }
extern "C" HANDLE GetCurrentProcess(void) { return (HANDLE)(intptr_t)-1; }
extern "C" HANDLE GetCurrentThread(void) { return (HANDLE)(intptr_t)-2; }
extern "C" BOOL QueryPerformanceCounter(LARGE_INTEGER *v) { v->QuadPart = (LONGLONG)fgo_host_ticks(); return TRUE; }
extern "C" BOOL QueryPerformanceFrequency(LARGE_INTEGER *v) { v->QuadPart = (LONGLONG)fgo_host_tick_hz(); return TRUE; }
extern "C" ULONGLONG GetTickCount64(void) { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (ULONGLONG)t.tv_sec * 1000u + (ULONGLONG)t.tv_nsec / 1000000u; }
extern "C" DWORD GetTickCount(void) { return (DWORD)GetTickCount64(); }
/* FILETIME: 100 ns units since 1601-01-01 UTC */
static ULONGLONG filetime_now() {
    timespec t; clock_gettime(CLOCK_REALTIME, &t);
    return ((ULONGLONG)t.tv_sec + 11644473600ULL) * 10000000ULL + (ULONGLONG)t.tv_nsec / 100u;
}
extern "C" void GetSystemTimeAsFileTime(FILETIME *f) { const ULONGLONG v = filetime_now(); f->dwLowDateTime = (DWORD)v; f->dwHighDateTime = (DWORD)(v >> 32); }
static_assert(sizeof(SYSTEM_INFO) == 48, "SYSTEM_INFO (x64)");
extern "C" void GetSystemInfo(SYSTEM_INFO *i) {
    memset(i, 0, sizeof *i);
    long n = sysconf(_SC_NPROCESSORS_ONLN); if (n < 1) n = 1; if (n > 64) n = 64;
    i->wProcessorArchitecture = 9; /* PROCESSOR_ARCHITECTURE_AMD64 */
    i->dwPageSize = 4096; i->lpMinimumApplicationAddress = (LPVOID)0x10000; i->lpMaximumApplicationAddress = (LPVOID)0x7FFFFFFEFFFFULL;
    i->dwActiveProcessorMask = n == 64 ? ~0ULL : ((1ULL << n) - 1); i->dwNumberOfProcessors = (DWORD)n;
    i->dwProcessorType = 8664; /* PROCESSOR_AMD_X8664 */ i->dwAllocationGranularity = 65536;
    int r[4]; fgo_cpuidex(r, 1, 0);
    const unsigned family = ((unsigned)r[0] >> 8) & 0xf, model = ((unsigned)r[0] >> 4) & 0xf, ext_model = ((unsigned)r[0] >> 16) & 0xf, ext_family = ((unsigned)r[0] >> 20) & 0xff;
    i->wProcessorLevel = (WORD)(family == 0xf ? family + ext_family : family);
    i->wProcessorRevision = (WORD)((((family == 6 || family == 0xf) ? (ext_model << 4) + model : model) << 8) | ((unsigned)r[0] & 0xf));
}
extern "C" void Sleep(DWORD ms) {
    if (!ms) { sched_yield(); return; }
    timespec t{(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&t, &t) && errno == EINTR) {}
}
extern "C" BOOL SwitchToThread(void) { sched_yield(); return TRUE; }
extern "C" DWORD GetCurrentProcessorNumber(void) { const int c = sched_getcpu(); return c < 0 ? 0 : (DWORD)c; }

/* ---------------------------------------------------------------- virtual memory */
static std::mutex vm_lock;
static std::map<uintptr_t, size_t> allocations; /* VirtualAlloc'd ranges: base -> bytes */
static int prot_of(DWORD protect) {
    switch (protect & 0xff) {
    case PAGE_NOACCESS: return PROT_NONE;
    case PAGE_READONLY: return PROT_READ;
    case PAGE_READWRITE: case PAGE_WRITECOPY: return PROT_READ | PROT_WRITE;
    case PAGE_EXECUTE: return PROT_EXEC;
    case PAGE_EXECUTE_READ: return PROT_READ | PROT_EXEC;
    case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY: return PROT_READ | PROT_WRITE | PROT_EXEC;
    default: return -1;
    }
}
static DWORD protect_of(bool r, bool w, bool x) {
    if (x) return w ? PAGE_EXECUTE_READWRITE : r ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
    return w ? PAGE_READWRITE : r ? PAGE_READONLY : PAGE_NOACCESS;
}
extern "C" LPVOID VirtualAlloc(LPVOID address, SIZE_T bytes, DWORD type, DWORD protect) {
    const int prot = prot_of(protect);
    if (!bytes || prot < 0 || !(type & (MEM_COMMIT | MEM_RESERVE))) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
    const size_t length = (bytes + 4095) & ~(size_t)4095;
    if (address && (type & MEM_COMMIT) && !(type & MEM_RESERVE)) {
        /* commit inside a range this process reserved: the pages are already mapped; give them the protection */
        if (mprotect((void *)((uintptr_t)address & ~(uintptr_t)4095), length, prot)) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
        return address;
    }
    /* a reservation without commit is mapped inaccessible until committed, as Windows reserves address space only */
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | (address ? MAP_FIXED_NOREPLACE : 0) | ((type & MEM_COMMIT) ? 0 : MAP_NORESERVE);
    void *p = mmap(address, length, (type & MEM_COMMIT) ? prot : PROT_NONE, flags, -1, 0);
    if (p == MAP_FAILED) { SetLastError(errno == ENOMEM ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_ADDRESS); return nullptr; }
    if (address && p != address) { munmap(p, length); SetLastError(ERROR_INVALID_ADDRESS); return nullptr; }
    std::lock_guard<std::mutex> l(vm_lock); allocations[(uintptr_t)p] = length;
    return p;
}
extern "C" BOOL VirtualFree(LPVOID address, SIZE_T bytes, DWORD type) {
    if (type == MEM_RELEASE) {
        size_t length;
        { std::lock_guard<std::mutex> l(vm_lock); auto it = allocations.find((uintptr_t)address);
          if (bytes || it == allocations.end()) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
          length = it->second; allocations.erase(it); }
        if (munmap(address, length)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
        return TRUE;
    }
    if (type == MEM_DECOMMIT) {
        /* decommitted pages read as zero when committed again and are inaccessible meanwhile */
        const uintptr_t a = (uintptr_t)address & ~(uintptr_t)4095; const size_t length = (bytes + ((uintptr_t)address - a) + 4095) & ~(size_t)4095;
        if (madvise((void *)a, length, MADV_DONTNEED) || mprotect((void *)a, length, PROT_NONE)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
        return TRUE;
    }
    SetLastError(ERROR_INVALID_PARAMETER); return FALSE;
}
/* Read this process's current mappings on every query. Allocators and drivers can change permissions or
   boundaries without calling our wrappers, so a cached table (even for mapped pages) is not authoritative. */
struct Region { uintptr_t begin, end; bool r, w, x, shared; };
#ifdef FGO_PS4
/* PS4: the runtime's own mappings from ps4_memory.c's table (a reserved-only run is reported as inaccessible); every
   other address (the program, system modules, thread stacks) from the kernel's sceKernelVirtualQuery */
struct KernelQueryInfo { uintptr_t start, end; off_t offset; int32_t protection, memory_type; uint32_t flags; char name[32]; };
static int region_of(uintptr_t a, Region *out, uintptr_t *gap_end) {
    fgo_ps4_region r; uintptr_t next = UINTPTR_MAX;
    if (fgo_ps4_vm_query(a, &r, &next)) {
        const int p = r.state == 2 ? r.prot : 0;
        *out = Region{r.begin, r.end, (p & 1) != 0, (p & 2) != 0, false, false}; return 1;
    }
    KernelQueryInfo k{};
    if (sceKernelVirtualQuery((const void *)a, 0, &k, sizeof k) >= 0 && k.start <= a && a < k.end) {
        *out = Region{k.start, k.end, (k.protection & 1) != 0, (k.protection & 2) != 0, (k.protection & 4) != 0, false}; return 1;
    }
    KernelQueryInfo n{}; /* the next mapping above a: 1 = SCE_KERNEL_VQ_FIND_NEXT */
    uintptr_t kernel_next = sceKernelVirtualQuery((const void *)a, 1, &n, sizeof n) >= 0 && n.start > a ? n.start : UINTPTR_MAX;
    *gap_end = next < kernel_next ? next : kernel_next; return 0;
}
#else
/* -1: unavailable mapping metadata; 0: verified gap; 1: mapped. */
static int region_of(uintptr_t a, Region *out, uintptr_t *gap_end) {
    FILE *f = fopen("/proc/self/maps", "re"); if (!f) return -1;
    int found = 0; uintptr_t next = UINTPTR_MAX; bool saw_mapping = false;
    char line[512];
    /* "begin-end perms ..." in hex, parsed directly (sscanf was a third of the cost on Android) */
    auto hex = [](const char *&p, unsigned long long *v) { int n = 0; *v = 0;
        for (;; ++p, ++n) { const char c = *p; const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) break; *v = *v << 4 | (unsigned)d; } return n > 0; };
    while (fgets(line, sizeof line, f)) {
        unsigned long long begin, end; char perms[8] = {0};
        const char *p = line;
        if (!hex(p, &begin) || *p++ != '-' || !hex(p, &end) || *p++ != ' ' || begin >= end) continue;
        for (int k = 0; k < 4 && p[k] && p[k] != ' '; ++k) perms[k] = p[k];
        saw_mapping = true;
        const Region r{(uintptr_t)begin, (uintptr_t)end, perms[0] == 'r', perms[1] == 'w', perms[2] == 'x', perms[3] == 's'};
        if (found) { /* Windows reports consecutive pages with the same attributes as one region; the kernel lists adjacent
                        mappings separately when their names differ (Android's heap: an 80-byte mutex across two entries) */
            if (r.begin == out->end && r.r == out->r && r.w == out->w && r.x == out->x && r.shared == out->shared) { out->end = r.end; continue; }
            break;
        }
        if (a >= r.begin && a < r.end) { *out = r; found = 1; continue; }
        if (r.begin > a && r.begin < next) next = r.begin;
    }
    bool failed = ferror(f) != 0;
    if (fclose(f)) failed = true;
    if (failed || !saw_mapping) return -1;
    *gap_end = next; return found;
}
#endif
extern "C" SIZE_T VirtualQuery(LPCVOID address, MEMORY_BASIC_INFORMATION *info, SIZE_T bytes) {
    if (!info || bytes < sizeof *info) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    const uintptr_t a = (uintptr_t)address & ~(uintptr_t)4095;
    if (a >= 0x7FFFFFFF0000ULL) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    Region r; uintptr_t gap_end = 0;
    const int mapped = region_of(a, &r, &gap_end);
    if (mapped < 0) { SetLastError(ERROR_ACCESS_DENIED); return 0; }
    memset(info, 0, sizeof *info);
    info->BaseAddress = (PVOID)a;
    if (mapped) {
        info->RegionSize = r.end - a;
        info->State = MEM_COMMIT;
        info->Protect = protect_of(r.r, r.w, r.x);
        info->Type = r.shared ? MEM_MAPPED : MEM_PRIVATE;
        uintptr_t base = r.begin;
        { std::lock_guard<std::mutex> v(vm_lock); auto it = allocations.upper_bound(a);
          if (it != allocations.begin()) { --it; if (a < it->first + it->second) base = it->first; } }
        info->AllocationBase = (PVOID)base; info->AllocationProtect = info->Protect;
    } else {
        info->RegionSize = (gap_end == UINTPTR_MAX ? 0x7FFFFFFF0000ULL : gap_end) - a;
        info->State = MEM_FREE; info->Protect = PAGE_NOACCESS;
    }
    return sizeof *info;
}
extern "C" BOOL VirtualProtect(LPVOID address, SIZE_T bytes, DWORD protect, DWORD *old) {
    const int prot = prot_of(protect);
    if (prot < 0 || !old) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    MEMORY_BASIC_INFORMATION before; if (!VirtualQuery(address, &before, sizeof before) || before.State != MEM_COMMIT) { SetLastError(ERROR_INVALID_ADDRESS); return FALSE; }
    const uintptr_t a = (uintptr_t)address & ~(uintptr_t)4095;
    const size_t length = (bytes + ((uintptr_t)address - a) + 4095) & ~(size_t)4095;
    if (mprotect((void *)a, length, prot)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    *old = before.Protect;
    return TRUE;
}
extern "C" BOOL ReadProcessMemory(HANDLE process, LPCVOID address, LPVOID out, SIZE_T bytes, SIZE_T *read) {
    if (process != GetCurrentProcess()) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
#ifdef FGO_PS4
    /* no process_vm_readv: copy the readable prefix of the range, checked against the mapping table first */
    ssize_t n = 0;
    for (uintptr_t a = (uintptr_t)address, end = a + bytes; a < end;) {
        Region r; uintptr_t gap = 0;
        if (region_of(a, &r, &gap) != 1 || !r.r) break;
        const uintptr_t stop = r.end < end ? r.end : end;
        memcpy((char *)out + (a - (uintptr_t)address), (const void *)a, stop - a); n += (ssize_t)(stop - a); a = stop;
    }
#else
    iovec local{out, bytes}, remote{(void *)address, bytes};
    const ssize_t n = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
#endif
    if (read) *read = n > 0 ? (SIZE_T)n : 0;
    if (n != (ssize_t)bytes) { SetLastError(299 /* ERROR_PARTIAL_COPY */); return FALSE; }
    return TRUE;
}
extern "C" BOOL GetProcessMemoryInfo(HANDLE process, PROCESS_MEMORY_COUNTERS *c, DWORD bytes) {
    if (process != GetCurrentProcess() || !c || bytes < sizeof(DWORD) * 2) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    /* /proc/self/statm: total, resident, shared, text, lib, data (+stack) pages. The working set is the resident set; the
       private commitment is the data size (writable private mappings), the nearest Linux measure of PrivateUsage. */
#ifdef FGO_PS4
    /* the direct memory this runtime has committed (its heap, the image, VirtualAlloc) */
    fgo_ps4_vm_stats vm; fgo_ps4_vm_get_stats(&vm);
    PROCESS_MEMORY_COUNTERS_EX ps4{}; ps4.cb = sizeof ps4;
    ps4.WorkingSetSize = ps4.PrivateUsage = ps4.PagefileUsage = (SIZE_T)vm.committed;
    ps4.PeakWorkingSetSize = ps4.PeakPagefileUsage = (SIZE_T)vm.committed_peak;
    memcpy(c, &ps4, bytes < sizeof ps4 ? bytes : sizeof ps4);
    return TRUE;
#endif
    unsigned long long total = 0, resident = 0, shared = 0, text = 0, lib = 0, data = 0;
    FILE *f = fopen("/proc/self/statm", "re");
    if (!f || fscanf(f, "%llu %llu %llu %llu %llu %llu", &total, &resident, &shared, &text, &lib, &data) != 6) { if (f) fclose(f); SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    fclose(f);
    PROCESS_MEMORY_COUNTERS_EX full{}; full.cb = sizeof full;
    full.WorkingSetSize = (SIZE_T)resident * 4096; full.PeakWorkingSetSize = full.WorkingSetSize;
    full.PagefileUsage = full.PrivateUsage = (SIZE_T)data * 4096; full.PeakPagefileUsage = full.PagefileUsage;
    rusage u; if (!getrusage(RUSAGE_SELF, &u)) { full.PeakWorkingSetSize = (SIZE_T)u.ru_maxrss * 1024; full.PageFaultCount = (DWORD)(u.ru_minflt + u.ru_majflt); }
    memcpy(c, &full, bytes < sizeof full ? bytes : sizeof full);
    return TRUE;
}

/* ---------------------------------------------------------------- handle objects (events are guest_sync.h's) */
struct Object {
    enum Kind { THREAD, TIMER, MUTEX, SECTION } kind;
    std::mutex m; std::condition_variable cv;
    /* thread */
    pthread_t thread{}; LPTHREAD_START_ROUTINE start = nullptr; void *argument = nullptr; DWORD exit_code = STILL_ACTIVE; bool finished = false;
    int suspended = 0; bool detached = false; DWORD tid = 0, ideal_processor = 64;
    /* timer */
    bool manual = false, armed = false; uint64_t due_ns = 0; LONG period_ms = 0;
    /* mutex */
    DWORD owner = 0; unsigned count = 0;
    /* section */
    int fd = -1; uint64_t size = 0;
    explicit Object(Kind k) : kind(k) {}
    ~Object() { if (fd >= 0) close(fd); }
};
static thread_local Object *current_thread_object = nullptr;
static std::mutex handles_lock;
static std::vector<std::shared_ptr<Object>> handles; /* handle = HANDLE_BASE + 4 * index */
static const uintptr_t HANDLE_BASE = 0x3f000000u;
static HANDLE handle_add(std::shared_ptr<Object> o) {
    std::lock_guard<std::mutex> l(handles_lock);
    size_t i = 0; while (i < handles.size() && handles[i]) ++i;
    if (i == handles.size()) handles.emplace_back();
    handles[i] = std::move(o);
    return (HANDLE)(HANDLE_BASE + 4 * i);
}
static std::shared_ptr<Object> object_of(HANDLE h) {
    const uintptr_t v = (uintptr_t)h;
    if (v < HANDLE_BASE || (v - HANDLE_BASE) & 3) return nullptr;
    std::lock_guard<std::mutex> l(handles_lock);
    const size_t i = (v - HANDLE_BASE) >> 2;
    return i < handles.size() ? handles[i] : nullptr;
}
static uint64_t monotonic_ns() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }

extern "C" HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCSTR) { return (HANDLE)(uintptr_t)gsync::event_create(manual != 0, initial != 0); }
extern "C" HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCWSTR) { return (HANDLE)(uintptr_t)gsync::event_create(manual != 0, initial != 0); }
extern "C" BOOL SetEvent(HANDLE h) { if (gsync::event_set((uint64_t)(uintptr_t)h)) return TRUE; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
extern "C" BOOL ResetEvent(HANDLE h) { if (gsync::event_reset((uint64_t)(uintptr_t)h)) return TRUE; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }

static DWORD wait_object(const std::shared_ptr<Object> &o, DWORD ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms == INFINITE ? 0 : ms);
    std::unique_lock<std::mutex> l(o->m);
    switch (o->kind) {
    case Object::THREAD:
        if (ms == INFINITE) o->cv.wait(l, [&] { return o->finished; });
        else if (!o->cv.wait_until(l, deadline, [&] { return o->finished; })) return WAIT_TIMEOUT;
        return WAIT_OBJECT_0;
    case Object::TIMER: {
        for (;;) {
            if (o->armed && monotonic_ns() >= o->due_ns) {
                if (o->period_ms > 0) o->due_ns += (uint64_t)o->period_ms * 1000000u; else if (!o->manual) o->armed = false;
                return WAIT_OBJECT_0;
            }
            /* sleep to the due time (or the end of the wait) without holding the lock: SetWaitableTimer may re-arm meanwhile */
            uint64_t until = o->armed ? o->due_ns : UINT64_MAX;
            if (ms != INFINITE) { const uint64_t end = monotonic_ns() + (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - std::chrono::steady_clock::now()).count(); if (end < until) until = end; }
            if (ms != INFINITE && std::chrono::steady_clock::now() >= deadline && !(o->armed && monotonic_ns() >= o->due_ns)) return WAIT_TIMEOUT;
            l.unlock();
            if (until == UINT64_MAX) { Sleep(10); }
            else { timespec t{(time_t)(until / 1000000000u), (long)(until % 1000000000u)}; while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr) == EINTR) {} }
            l.lock();
        }
    }
    case Object::MUTEX: {
        const DWORD me = GetCurrentThreadId();
        auto free_or_mine = [&] { return o->count == 0 || o->owner == me; };
        if (ms == INFINITE) o->cv.wait(l, free_or_mine);
        else if (!o->cv.wait_until(l, deadline, free_or_mine)) return WAIT_TIMEOUT;
        o->owner = me; ++o->count; return WAIT_OBJECT_0;
    }
    default: SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED;
    }
}
extern "C" DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    const uint64_t v = (uint64_t)(uintptr_t)h;
    if (gsync::is_event(v)) { const uint32_t r = gsync::wait_one(v, ms); if (r == gsync::GS_WAIT_FAILED) SetLastError(ERROR_INVALID_HANDLE); return r; }
    if (auto o = object_of(h)) return wait_object(o, ms);
    SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED;
}
extern "C" DWORD WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL) { return WaitForSingleObject(h, ms); } /* no APC is ever queued */
extern "C" DWORD WaitForMultipleObjects(DWORD count, const HANDLE *list, BOOL all, DWORD ms) {
    /* events only (the executor waits on several events and nothing else) */
    if (!list || !count || count > MAXIMUM_WAIT_OBJECTS) { SetLastError(ERROR_INVALID_PARAMETER); return WAIT_FAILED; }
    uint64_t v[MAXIMUM_WAIT_OBJECTS];
    for (DWORD i = 0; i < count; ++i) { v[i] = (uint64_t)(uintptr_t)list[i]; if (!gsync::is_event(v[i])) { SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED; } }
    const uint32_t r = gsync::wait_many(count, v, all != 0, ms);
    if (r == gsync::GS_WAIT_FAILED) SetLastError(ERROR_INVALID_HANDLE);
    return r;
}
extern "C" BOOL CloseHandle(HANDLE h) {
    const uint64_t v = (uint64_t)(uintptr_t)h;
    if (gsync::is_event(v)) return gsync::handle_close(v) ? TRUE : FALSE;
    std::shared_ptr<Object> o;
    { std::lock_guard<std::mutex> l(handles_lock);
      const uintptr_t x = (uintptr_t)h; const size_t i = (x - HANDLE_BASE) >> 2;
      if (x < HANDLE_BASE || (x - HANDLE_BASE) & 3 || i >= handles.size() || !handles[i]) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
      o = std::move(handles[i]); }
    if (o->kind == Object::THREAD) {
        /* closing the handle never ends the thread: a finished one is joined, a running one detached (its object lives on
           while the thread runs) */
        std::lock_guard<std::mutex> l(o->m);
        bool shared = false;
        { std::lock_guard<std::mutex> hl(handles_lock); for (auto &e : handles) if (e == o) shared = true; }
        if (!shared && !o->detached) { o->detached = true; if (o->finished) pthread_join(o->thread, nullptr); else pthread_detach(o->thread); }
    }
    return TRUE;
}
extern "C" BOOL DuplicateHandle(HANDLE source_process, HANDLE source, HANDLE target_process, HANDLE *target, DWORD, BOOL, DWORD options) {
    if (source_process != GetCurrentProcess() || target_process != GetCurrentProcess() || !target || !(options & DUPLICATE_SAME_ACCESS)) { SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
    if (auto o = object_of(source)) { *target = handle_add(o); return TRUE; }
    SetLastError(ERROR_INVALID_HANDLE); return FALSE; /* events are not duplicated by the executor */
}

/* threads */
static void *thread_main(void *p) {
    auto *keep = static_cast<std::shared_ptr<Object> *>(p);
    std::shared_ptr<Object> o = *keep; delete keep;
    current_thread_object = o.get();
    /* a Windows thread starts with the default floating-point state; a POSIX thread inherits its creator's */
    fgo_host_mxcsr_set(0x1F80);
    { std::unique_lock<std::mutex> l(o->m); o->tid = GetCurrentThreadId(); o->cv.notify_all(); o->cv.wait(l, [&] { return o->suspended == 0; }); }
    const DWORD code = o->start(o->argument);
    { std::lock_guard<std::mutex> l(o->m); o->exit_code = code; o->finished = true; }
    o->cv.notify_all();
    current_thread_object = nullptr;
    return nullptr;
}
extern "C" HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stack, LPTHREAD_START_ROUTINE start, LPVOID argument, DWORD flags, LPDWORD id) {
    auto o = std::make_shared<Object>(Object::THREAD);
    o->start = start; o->argument = argument; o->suspended = (flags & CREATE_SUSPENDED) ? 1 : 0;
    pthread_attr_t attr; pthread_attr_init(&attr);
#ifdef FGO_PS4
    /* FGO_PS4_THREAD_STACK_MB overrides the guest threads' stack reservation (64 MiB) on the console */
    if (const char *mb = getenv("FGO_PS4_THREAD_STACK_MB")) { const long v = atol(mb); if (v >= 1 && v <= 256) stack = (SIZE_T)v << 20; }
#endif
    if (stack) pthread_attr_setstacksize(&attr, stack < 65536 ? 65536 : (stack + 4095) & ~(SIZE_T)4095);
    auto *keep = new std::shared_ptr<Object>(o);
    const int r = pthread_create(&o->thread, &attr, thread_main, keep);
    pthread_attr_destroy(&attr);
    if (r) { delete keep; SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    { std::unique_lock<std::mutex> l(o->m); o->cv.wait(l, [&] { return o->tid != 0; }); if (id) *id = o->tid; }
    return handle_add(o);
}
extern "C" DWORD ResumeThread(HANDLE h) {
    auto o = object_of(h); if (!o || o->kind != Object::THREAD) { SetLastError(ERROR_INVALID_HANDLE); return (DWORD)-1; }
    std::lock_guard<std::mutex> l(o->m); const DWORD previous = (DWORD)o->suspended;
    if (o->suspended) --o->suspended;
    o->cv.notify_all(); return previous;
}
extern "C" BOOL GetExitCodeThread(HANDLE h, LPDWORD code) {
    auto o = object_of(h); if (!o || o->kind != Object::THREAD || !code) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    std::lock_guard<std::mutex> l(o->m); *code = o->finished ? o->exit_code : STILL_ACTIVE; return TRUE;
}
/* Scheduling preferences. Priority adjustments use the kernel's result; Linux has no ideal-processor hint, so that
   preference is recorded without imposing affinity. Win64 MAXIMUM_PROCESSORS (64) queries the previous preference. */
static DWORD scheduling_error(int error) {
    if (error == ESRCH) return ERROR_INVALID_HANDLE;
    if (error == EACCES || error == EPERM) return ERROR_ACCESS_DENIED;
    return ERROR_INVALID_PARAMETER;
}
extern "C" BOOL SetThreadPriority(HANDLE h, int priority) {
    auto apply = [&](DWORD tid) -> BOOL {
        if (!tid || !((priority >= -2 && priority <= 2) || priority == -15 || priority == 15)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
#ifdef FGO_PS4
        /* Orbis schedules by its own priority classes; the request is accepted and not applied (no nice values) */
        (void)scheduling_error; return TRUE;
#else
        const int nice = priority == -15 ? 19 : priority == 15 ? -20 : -5 * priority;
        if (setpriority(PRIO_PROCESS, (id_t)tid, nice)) { SetLastError(scheduling_error(errno)); return FALSE; }
        return TRUE;
#endif
    };
    if (h == GetCurrentThread()) return apply(GetCurrentThreadId());
    else if (auto o = object_of(h)) { if (o->kind != Object::THREAD) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; } std::lock_guard<std::mutex> l(o->m); if (o->finished) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; } return apply(o->tid); }
    else { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
}
extern "C" DWORD SetThreadIdealProcessor(HANDLE h, DWORD processor) {
    auto apply = [&](DWORD &preference) -> DWORD {
        const long n = sysconf(_SC_NPROCESSORS_CONF);
        if (processor != 64 && (processor >= 64 || n <= 0 || processor >= (DWORD)n)) { SetLastError(ERROR_INVALID_PARAMETER); return (DWORD)-1; }
        const DWORD previous = preference; if (processor != 64) preference = processor; return previous;
    };
    static thread_local DWORD current_preference = 64;
    if (h == GetCurrentThread()) {
        if (current_thread_object) { std::lock_guard<std::mutex> l(current_thread_object->m); return apply(current_thread_object->ideal_processor); }
        return apply(current_preference);
    }
    if (auto o = object_of(h)) { if (o->kind != Object::THREAD) { SetLastError(ERROR_INVALID_HANDLE); return (DWORD)-1; } std::lock_guard<std::mutex> l(o->m); if (o->finished) { SetLastError(ERROR_INVALID_HANDLE); return (DWORD)-1; } return apply(o->ideal_processor); }
    SetLastError(ERROR_INVALID_HANDLE); return (DWORD)-1;
}
extern "C" BOOL SetProcessAffinityMask(HANDLE process, DWORD_PTR mask) {
    if (process != GetCurrentProcess() || !mask) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
#ifdef FGO_PS4
    SetLastError(ERROR_NOT_SUPPORTED); return FALSE; /* no process-wide affinity on Orbis */
#else
    cpu_set_t set; CPU_ZERO(&set); for (int i = 0; i < 64; ++i) if (mask >> i & 1) CPU_SET(i, &set);
    /* every thread of the process (Windows' process affinity), and the threads created later inherit it */
    BOOL ok = TRUE;
    if (DIR *d = opendir("/proc/self/task")) {
        while (dirent *e = readdir(d)) { if (e->d_name[0] == '.') continue; if (sched_setaffinity((pid_t)atoi(e->d_name), sizeof set, &set)) ok = FALSE; }
        closedir(d);
    } else ok = sched_setaffinity(0, sizeof set, &set) == 0;
    if (!ok) SetLastError(ERROR_INVALID_PARAMETER);
    return ok;
#endif
}
extern "C" BOOL SetProcessInformation(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD) { SetLastError(ERROR_NOT_SUPPORTED); return FALSE; } /* power throttling: no Linux counterpart */

/* waitable timers */
extern "C" HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD flags, DWORD) {
    auto o = std::make_shared<Object>(Object::TIMER); o->manual = (flags & 1) != 0; /* CREATE_WAITABLE_TIMER_MANUAL_RESET */
    return handle_add(o);
}
extern "C" BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER *due, LONG period, void *, LPVOID, BOOL) {
    auto o = object_of(h); if (!o || o->kind != Object::TIMER || !due) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    std::lock_guard<std::mutex> l(o->m);
    const uint64_t now = monotonic_ns();
    if (due->QuadPart < 0) o->due_ns = now + (uint64_t)(-due->QuadPart) * 100u; /* relative, 100 ns units */
    else { const ULONGLONG ft = filetime_now(); o->due_ns = (ULONGLONG)due->QuadPart > ft ? now + ((ULONGLONG)due->QuadPart - ft) * 100u : now; } /* absolute FILETIME */
    o->period_ms = period; o->armed = true;
    o->cv.notify_all(); return TRUE;
}
/* mutexes */
extern "C" HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES, BOOL initial_owner, LPCWSTR) {
    auto o = std::make_shared<Object>(Object::MUTEX);
    if (initial_owner) { o->owner = GetCurrentThreadId(); o->count = 1; }
    return handle_add(o);
}
extern "C" BOOL ReleaseMutex(HANDLE h) {
    auto o = object_of(h); if (!o || o->kind != Object::MUTEX) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    std::lock_guard<std::mutex> l(o->m);
    if (!o->count || o->owner != GetCurrentThreadId()) { SetLastError(288 /* ERROR_NOT_OWNER */); return FALSE; }
    if (--o->count == 0) { o->owner = 0; o->cv.notify_all(); }
    return TRUE;
}
/* sections: anonymous shared memory of this process (memfd), every view of one section the same pages */
static std::mutex views_lock;
static std::map<uintptr_t, size_t> views;
extern "C" HANDLE CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES, DWORD protect, DWORD size_high, DWORD size_low, LPCWSTR) {
    const uint64_t size = ((uint64_t)size_high << 32) | size_low;
    if (file != INVALID_HANDLE_VALUE || !size || (protect & 0xff) != PAGE_READWRITE) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
#ifdef FGO_PS4
    SetLastError(ERROR_NOT_SUPPORTED); return nullptr; /* no memfd; the PORTABLE profile refuses sections before this */
#endif
#ifdef FGO_PS4
    const int fd = -1;
#else
    const int fd = (int)syscall(SYS_memfd_create, "fgo-section", 1u /* MFD_CLOEXEC */);
#endif
    if (fd < 0 || ftruncate(fd, (off_t)size)) { if (fd >= 0) close(fd); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    auto o = std::make_shared<Object>(Object::SECTION); o->fd = fd; o->size = size;
    return handle_add(o);
}
extern "C" LPVOID MapViewOfFile(HANDLE h, DWORD, DWORD offset_high, DWORD offset_low, SIZE_T bytes) {
    auto o = object_of(h); if (!o || o->kind != Object::SECTION) { SetLastError(ERROR_INVALID_HANDLE); return nullptr; }
    const uint64_t offset = ((uint64_t)offset_high << 32) | offset_low;
    if (offset >= o->size || (offset & 65535)) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
    const size_t length = bytes ? bytes : (size_t)(o->size - offset);
    void *p = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, o->fd, (off_t)offset);
    if (p == MAP_FAILED) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    std::lock_guard<std::mutex> l(views_lock); views[(uintptr_t)p] = length; return p;
}
extern "C" BOOL UnmapViewOfFile(LPCVOID view) {
    size_t length;
    { std::lock_guard<std::mutex> l(views_lock); auto it = views.find((uintptr_t)view); if (it == views.end()) { SetLastError(ERROR_INVALID_ADDRESS); return FALSE; } length = it->second; views.erase(it); }
    return munmap((void *)view, length) == 0;
}

/* ---------------------------------------------------------------- vectored exception handlers on signals */
static std::mutex veh_lock;
static std::vector<PVECTORED_EXCEPTION_HANDLER> veh_list;
static std::atomic<bool> veh_installed{false};
#ifdef FGO_PS4
/* Orbis delivers FreeBSD amd64 signal frames: ucontext_t starts with a 16-byte sigset_t, then mcontext_t (register_t
   fields mc_onstack, rdi, rsi, rdx, rcx, r8, r9, rax, rbx, rbp, r10..r15, then trapno/fs/gs, addr, flags/es/ds, err,
   rip, cs, rflags, rsp, ss). The toolchain's headers describe Linux's layout, so the offsets are spelled out here. Signal
   numbers are FreeBSD's (SIGBUS 10; the headers say 7). */
#ifdef FGO_PS5
#define FGO_CONTEXT 64 /* the console's own part of ucontext_t comes first */
#else
#define FGO_CONTEXT 16
#endif
struct BsdMcontext {
    int64_t onstack, rdi, rsi, rdx, rcx, r8, r9, rax, rbx, rbp, r10, r11, r12, r13, r14, r15;
    uint32_t trapno; uint16_t fs, gs; int64_t addr; uint32_t flags; uint16_t es, ds; int64_t err, rip, cs, rflags, rsp, ss;
};
static_assert(offsetof(BsdMcontext, rip) == 160 && offsetof(BsdMcontext, rsp) == 184, "FreeBSD amd64 mcontext");
enum { BSD_SIGILL = 4, BSD_SIGFPE = 8, BSD_SIGBUS = 10, BSD_SIGSEGV = 11, BSD_SA_SIGINFO = 0x40, BSD_SA_NODEFER = 0x10,
       BSD_FPE_INTDIV = 2, BSD_ILL_PRVOPC = 5 };
static void veh_signal(int sig, siginfo_t *info, void *raw) {
    BsdMcontext *m = (BsdMcontext *)((char *)raw + FGO_CONTEXT);
    EXCEPTION_RECORD rec{}; CONTEXT ctx{};
    ctx.Rax = m->rax; ctx.Rcx = m->rcx; ctx.Rdx = m->rdx; ctx.Rbx = m->rbx; ctx.Rsp = m->rsp; ctx.Rbp = m->rbp;
    ctx.Rsi = m->rsi; ctx.Rdi = m->rdi; ctx.R8 = m->r8; ctx.R9 = m->r9; ctx.R10 = m->r10; ctx.R11 = m->r11;
    ctx.R12 = m->r12; ctx.R13 = m->r13; ctx.R14 = m->r14; ctx.R15 = m->r15; ctx.Rip = m->rip; ctx.EFlags = (DWORD)m->rflags;
    rec.ExceptionAddress = (PVOID)ctx.Rip;
    const int code = info ? info->si_code : 0;
    if (sig == BSD_SIGSEGV || sig == BSD_SIGBUS) {
        rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION; rec.NumberParameters = 2;
        const uintptr_t at = info ? (uintptr_t)info->si_addr : (uintptr_t)m->addr;
        rec.ExceptionInformation[0] = (m->err & 0x10) || at == ctx.Rip ? 8 : (m->err & 0x2) ? 1 : 0;
        rec.ExceptionInformation[1] = (ULONG_PTR)at;
    } else if (sig == BSD_SIGFPE) rec.ExceptionCode = code == BSD_FPE_INTDIV ? EXCEPTION_INT_DIVIDE_BY_ZERO : 0xC0000090u;
    else if (sig == BSD_SIGILL) rec.ExceptionCode = code == BSD_ILL_PRVOPC ? EXCEPTION_PRIV_INSTRUCTION : EXCEPTION_ILLEGAL_INSTRUCTION;
    EXCEPTION_POINTERS ptrs{&rec, &ctx};
    std::vector<PVECTORED_EXCEPTION_HANDLER> list;
    { std::lock_guard<std::mutex> l(veh_lock); list = veh_list; }
    for (auto h : list) {
        if (h(&ptrs) == EXCEPTION_CONTINUE_EXECUTION) {
            m->rax = ctx.Rax; m->rcx = ctx.Rcx; m->rdx = ctx.Rdx; m->rbx = ctx.Rbx; m->rsp = ctx.Rsp; m->rbp = ctx.Rbp;
            m->rsi = ctx.Rsi; m->rdi = ctx.Rdi; m->r8 = ctx.R8; m->r9 = ctx.R9; m->r10 = ctx.R10; m->r11 = ctx.R11;
            m->r12 = ctx.R12; m->r13 = ctx.R13; m->r14 = ctx.R14; m->r15 = ctx.R15; m->rip = ctx.Rip; m->rflags = ctx.EFlags;
            return;
        }
    }
    signal(sig, SIG_DFL);
}
#elif defined(__aarch64__)
/* AArch64 Linux / Android. The handlers are the runner's own (whole_boot.cpp boot_veh, the renderer's fault note): they read
   the exception record and the faulting host program counter / stack pointer and may move the program counter (a host call
   into the non-executable guest image is sent to the native-to-guest bridge, which, like on x86-64, takes the call's
   arguments in the argument registers and returns through the link register the call left). The x86 general registers of
   CONTEXT have no host meaning here and stay zero. The access kind comes from the ESR record the kernel appends to the
   signal frame (data abort: WnR, bit 6). */
static uint64_t veh_fault_esr(const ucontext_t *uc) {
    const unsigned char *p = (const unsigned char *)uc->uc_mcontext.__reserved, *end = p + sizeof uc->uc_mcontext.__reserved;
    while (p + 8 <= end) {
        uint32_t magic, size; memcpy(&magic, p, 4); memcpy(&size, p + 4, 4);
        if (!magic || size < 8) break;
        if (magic == 0x45535201u && size >= 16) { uint64_t esr; memcpy(&esr, p + 8, 8); return esr; } /* ESR_MAGIC */
        p += size;
    }
    return 0;
}
static void veh_signal(int sig, siginfo_t *info, void *raw) {
    ucontext_t *uc = (ucontext_t *)raw;
    EXCEPTION_RECORD rec{}; CONTEXT ctx{};
    ctx.Rip = uc->uc_mcontext.pc; ctx.Rsp = uc->uc_mcontext.sp;
    rec.ExceptionAddress = (PVOID)ctx.Rip;
    if (sig == SIGSEGV || sig == SIGBUS) {
        rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION; rec.NumberParameters = 2;
        const uint64_t esr = veh_fault_esr(uc), ec = esr >> 26;
        const uintptr_t at = (uintptr_t)info->si_addr;
        /* EC 0x20/0x21: instruction abort; 0x24/0x25: data abort, WnR = bit 6 */
        rec.ExceptionInformation[0] = ec == 0x20 || ec == 0x21 || at == ctx.Rip ? 8 : ((ec == 0x24 || ec == 0x25) && (esr & 0x40)) ? 1 : 0;
        rec.ExceptionInformation[1] = (ULONG_PTR)at;
    } else if (sig == SIGFPE) rec.ExceptionCode = info->si_code == FPE_INTDIV ? EXCEPTION_INT_DIVIDE_BY_ZERO : 0xC0000090u;
    else if (sig == SIGILL) rec.ExceptionCode = info->si_code == ILL_PRVOPC ? EXCEPTION_PRIV_INSTRUCTION : EXCEPTION_ILLEGAL_INSTRUCTION;
    EXCEPTION_POINTERS ptrs{&rec, &ctx};
    std::vector<PVECTORED_EXCEPTION_HANDLER> list;
    { std::lock_guard<std::mutex> l(veh_lock); list = veh_list; }
    for (auto h : list) {
        if (h(&ptrs) == EXCEPTION_CONTINUE_EXECUTION) {
            uc->uc_mcontext.pc = ctx.Rip; uc->uc_mcontext.sp = ctx.Rsp;
            return;
        }
    }
    signal(sig, SIG_DFL);
}
#else
static void veh_signal(int sig, siginfo_t *info, void *raw) {
    ucontext_t *uc = (ucontext_t *)raw; greg_t *g = uc->uc_mcontext.gregs;
    EXCEPTION_RECORD rec{}; CONTEXT ctx{};
    ctx.Rax = g[REG_RAX]; ctx.Rcx = g[REG_RCX]; ctx.Rdx = g[REG_RDX]; ctx.Rbx = g[REG_RBX]; ctx.Rsp = g[REG_RSP]; ctx.Rbp = g[REG_RBP];
    ctx.Rsi = g[REG_RSI]; ctx.Rdi = g[REG_RDI]; ctx.R8 = g[REG_R8]; ctx.R9 = g[REG_R9]; ctx.R10 = g[REG_R10]; ctx.R11 = g[REG_R11];
    ctx.R12 = g[REG_R12]; ctx.R13 = g[REG_R13]; ctx.R14 = g[REG_R14]; ctx.R15 = g[REG_R15]; ctx.Rip = g[REG_RIP]; ctx.EFlags = (DWORD)g[REG_EFL];
    rec.ExceptionAddress = (PVOID)ctx.Rip;
    if (sig == SIGSEGV || sig == SIGBUS) {
        rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION; rec.NumberParameters = 2;
        /* the page-fault error code: bit 1 a write, bit 4 an instruction fetch (Windows: 1 write, 8 execute, 0 read) */
        const greg_t err = g[REG_ERR];
        rec.ExceptionInformation[0] = (err & 0x10) || (uintptr_t)info->si_addr == ctx.Rip ? 8 : (err & 0x2) ? 1 : 0;
        rec.ExceptionInformation[1] = (ULONG_PTR)info->si_addr;
    } else if (sig == SIGFPE) rec.ExceptionCode = info->si_code == FPE_INTDIV ? EXCEPTION_INT_DIVIDE_BY_ZERO : 0xC0000090u /* FLT_INVALID_OPERATION */;
    else if (sig == SIGILL) rec.ExceptionCode = info->si_code == ILL_PRVOPC ? EXCEPTION_PRIV_INSTRUCTION : EXCEPTION_ILLEGAL_INSTRUCTION;
    EXCEPTION_POINTERS ptrs{&rec, &ctx};
    std::vector<PVECTORED_EXCEPTION_HANDLER> list;
    { std::lock_guard<std::mutex> l(veh_lock); list = veh_list; } /* a handler may leave by longjmp: the lock is not held then */
    for (auto h : list) {
        if (h(&ptrs) == EXCEPTION_CONTINUE_EXECUTION) {
            g[REG_RAX] = ctx.Rax; g[REG_RCX] = ctx.Rcx; g[REG_RDX] = ctx.Rdx; g[REG_RBX] = ctx.Rbx; g[REG_RSP] = ctx.Rsp; g[REG_RBP] = ctx.Rbp;
            g[REG_RSI] = ctx.Rsi; g[REG_RDI] = ctx.Rdi; g[REG_R8] = ctx.R8; g[REG_R9] = ctx.R9; g[REG_R10] = ctx.R10; g[REG_R11] = ctx.R11;
            g[REG_R12] = ctx.R12; g[REG_R13] = ctx.R13; g[REG_R14] = ctx.R14; g[REG_R15] = ctx.R15; g[REG_RIP] = ctx.Rip; g[REG_EFL] = ctx.EFlags;
            return;
        }
    }
    /* no handler resumed: the default action (the process ends with the signal) */
    signal(sig, SIG_DFL);
}
#endif
extern "C" PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER handler) {
    { std::lock_guard<std::mutex> l(veh_lock); if (first) veh_list.insert(veh_list.begin(), handler); else veh_list.push_back(handler); }
    if (!veh_installed.exchange(true)) {
#ifdef FGO_PS4
        struct sigaction sa{};
#ifdef FGO_PS5
        sa.sa_sigaction = veh_signal;
#else
        sa.__sa_handler.__sa_sigaction = veh_signal;
#endif
        sigemptyset(&sa.sa_mask); /* the header's sa_sigaction macro names a missing member */
#else
        struct sigaction sa{}; sa.sa_sigaction = veh_signal; sigemptyset(&sa.sa_mask);
#endif
        /* SA_NODEFER: a handler may leave the signal by longjmp (the guest runtime's abort) without the signal staying blocked */
#ifdef FGO_PS4
        sa.sa_flags = BSD_SA_SIGINFO | BSD_SA_NODEFER;
        /* access faults reach these handlers after the demand-commit handler of ps4_memory.c has declined them */
        fgo_ps4_vm_set_fault_chain(veh_signal);
        for (int s : {BSD_SIGILL, BSD_SIGFPE}) sigaction(s, &sa, nullptr);
#else
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE}) sigaction(s, &sa, nullptr);
#endif
    }
    return (PVOID)handler;
}
extern "C" ULONG RemoveVectoredExceptionHandler(PVOID handle) {
    std::lock_guard<std::mutex> l(veh_lock);
    for (auto it = veh_list.begin(); it != veh_list.end(); ++it) if ((PVOID)*it == handle) { veh_list.erase(it); return 1; }
    return 0;
}

/* ---------------------------------------------------------------- modules */
extern "C" BOOL GetModuleHandleExA(DWORD flags, LPCSTR name_or_address, HMODULE *module) {
    if (!module) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    *module = nullptr;
    if (!(flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)) { SetLastError(126 /* ERROR_MOD_NOT_FOUND */); return FALSE; }
#ifdef FGO_PS4
    (void)name_or_address; SetLastError(126); return FALSE; /* no dladdr (diagnostic names only) */
#endif
    Dl_info info; if (!dladdr((const void *)name_or_address, &info) || !info.dli_fbase) { SetLastError(126); return FALSE; }
    *module = (HMODULE)info.dli_fbase; return TRUE;
}
extern "C" DWORD GetModuleFileNameA(HMODULE module, LPSTR out, DWORD bytes) {
    if (!out || !bytes) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    char path[4096] = "";
#ifdef FGO_PS4
    snprintf(path, sizeof path, "/app0/eboot.bin"); (void)module;
#else
    Dl_info info;
    if (module && dladdr((const void *)module, &info) && info.dli_fname && *info.dli_fname && strcmp(info.dli_fname, "")) snprintf(path, sizeof path, "%s", info.dli_fname);
    if (!*path || !module) { const ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1); if (n <= 0) { SetLastError(ERROR_FILE_NOT_FOUND); return 0; } path[n] = 0; }
#endif
    const size_t n = strlen(path);
    if (n >= bytes) { memcpy(out, path, bytes - 1); out[bytes - 1] = 0; SetLastError(ERROR_INSUFFICIENT_BUFFER); return bytes; }
    memcpy(out, path, n + 1); return (DWORD)n;
}
extern "C" HMODULE GetModuleHandleA(LPCSTR) { SetLastError(126); return nullptr; }
extern "C" HMODULE GetModuleHandleW(LPCWSTR) { SetLastError(126); return nullptr; }
extern "C" FARPROC GetProcAddress(HMODULE, LPCSTR) { SetLastError(127 /* ERROR_PROC_NOT_FOUND */); return nullptr; }
extern "C" HMODULE LoadLibraryExA(LPCSTR, HANDLE, DWORD) { SetLastError(126); return nullptr; }
extern "C" HMODULE LoadLibraryA(LPCSTR) { SetLastError(126); return nullptr; }
extern "C" BOOL GetModuleInformation(HANDLE, HMODULE, MODULEINFO *, DWORD) { SetLastError(126); return FALSE; }

/* ---------------------------------------------------------------- files (host paths) */
extern "C" DWORD GetFileAttributesA(LPCSTR path) {
    struct stat st; if (stat(path, &st)) { SetLastError(errno == ENOTDIR ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND); return INVALID_FILE_ATTRIBUTES; }
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
extern "C" BOOL GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS, LPVOID out) {
    struct stat st; if (stat(path, &st)) { SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }
    WIN32_FILE_ATTRIBUTE_DATA *d = (WIN32_FILE_ATTRIBUTE_DATA *)out; memset(d, 0, sizeof *d);
    d->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    d->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32); d->nFileSizeLow = (DWORD)st.st_size;
    return TRUE;
}
extern "C" BOOL CreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES) {
    if (!mkdir(path, 0777)) return TRUE;
    SetLastError(errno == EEXIST ? ERROR_ALREADY_EXISTS : ERROR_PATH_NOT_FOUND); return FALSE;
}
extern "C" BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists) {
    const int in = open(from, O_RDONLY | O_CLOEXEC); if (in < 0) { SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }
    const int out = open(to, O_WRONLY | O_CREAT | O_CLOEXEC | (fail_if_exists ? O_EXCL : O_TRUNC), 0666);
    if (out < 0) { close(in); SetLastError(errno == EEXIST ? ERROR_FILE_EXISTS : ERROR_ACCESS_DENIED); return FALSE; }
    char buf[65536]; ssize_t n; bool ok = true;
    while ((n = read(in, buf, sizeof buf)) > 0) if (write(out, buf, (size_t)n) != n) { ok = false; break; }
    if (n < 0) ok = false;
    close(in); if (close(out)) ok = false;
    if (!ok) { unlink(to); SetLastError(ERROR_DISK_FULL); }
    return ok;
}

/* ---------------------------------------------------------------- guest-visible kernel32 subset
   The kernel32 functions the Windows build passes through to the system (process-local services that take no guest code
   pointer), with the guest's x64 calling convention: integer arguments in, an integer (or nothing) out. */
static u64 k_get_current_process() { return (u64)(intptr_t)-1; }
static u64 k_get_current_thread() { return (u64)(intptr_t)-2; }
static u64 k_get_current_process_id() { return (u64)GetCurrentProcessId(); }
static u64 k_get_current_thread_id() { return (u64)GetCurrentThreadId(); }
static u64 k_get_current_processor_number() { return (u64)GetCurrentProcessorNumber(); }
static u64 k_get_last_error() { return (u64)GetLastError(); }
static u64 k_set_last_error(u64 e) { SetLastError((DWORD)e); return 0; }
static u64 k_get_system_info(u64 out) { GetSystemInfo((SYSTEM_INFO *)(uintptr_t)out); return 0; }
static u64 k_get_system_time_as_file_time(u64 out) { GetSystemTimeAsFileTime((FILETIME *)(uintptr_t)out); return 0; }
static u64 k_qpc(u64 out) { return (u64)QueryPerformanceCounter((LARGE_INTEGER *)(uintptr_t)out); }
static u64 k_qpf(u64 out) { return (u64)QueryPerformanceFrequency((LARGE_INTEGER *)(uintptr_t)out); }
static u64 k_switch_to_thread() { return (u64)SwitchToThread(); }
static u64 k_initialize_slist_head(u64 head) { memset((void *)(uintptr_t)head, 0, 16); return 0; } /* SLIST_HEADER: 16 bytes, aligned */
/* HeapSetInformation(heap, class, info, length): the image enables heap termination on corruption (class 1) and the
   low-fragmentation heap (class 0, value 2); both are properties of the system heap that hold for this host's heap */
static u64 k_heap_set_information(u64, u64 kind, u64, u64) { return kind <= 1 ? 1 : (SetLastError(ERROR_INVALID_PARAMETER), 0); }
/* HeapQueryInformation(heap, HeapCompatibilityInformation, ULONG *out, length, SIZE_T *returned): 2 (the
   low-fragmentation heap, the Windows default) */
static u64 k_heap_query_information(u64, u64 kind, u64 out, u64 length, u64 returned) {
    if (kind != 0 || length < 4) { SetLastError(kind != 0 ? ERROR_INVALID_PARAMETER : ERROR_INSUFFICIENT_BUFFER); return 0; }
    *(ULONG *)(uintptr_t)out = 2; if (returned) *(SIZE_T *)(uintptr_t)returned = 4; return 1;
}
#define K(name, fn) {name, gcrt::INTEGER, (void *)fn}
static const gcrt::Entry KERNEL32_POSIX[] = {
    K("GetCurrentProcess", k_get_current_process), K("GetCurrentThread", k_get_current_thread), K("GetCurrentProcessId", k_get_current_process_id),
    K("GetCurrentThreadId", k_get_current_thread_id), K("GetCurrentProcessorNumber", k_get_current_processor_number),
    K("GetLastError", k_get_last_error), K("SetLastError", k_set_last_error), K("GetSystemInfo", k_get_system_info),
    K("GetSystemTimeAsFileTime", k_get_system_time_as_file_time), K("QueryPerformanceCounter", k_qpc), K("QueryPerformanceFrequency", k_qpf),
    K("SwitchToThread", k_switch_to_thread), K("InitializeSListHead", k_initialize_slist_head),
    K("HeapSetInformation", k_heap_set_information), K("HeapQueryInformation", k_heap_query_information),
};
#undef K
const gcrt::Entry *win32_posix_lookup(const char *name) {
    for (const gcrt::Entry &e : KERNEL32_POSIX) if (!strcmp(e.name, name)) return &e;
    return nullptr;
}
#endif
