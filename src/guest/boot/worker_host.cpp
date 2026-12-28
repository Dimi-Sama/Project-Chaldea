#include "worker_host.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#else
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/resource.h>
#ifdef FGO_PS4
extern "C" int pthread_getthreadid_np(void);
#else
#include <sys/syscall.h>
#endif
#include "host_cpu.h"
#ifdef FGO_HAVE_SDL3_NATIVE_PRIORITY
#include <SDL3/SDL_system.h>
#endif
#endif

#ifndef _WIN32
static uint32_t scheduling_error(int error){
    if(error==ESRCH)return 6; /* ERROR_INVALID_HANDLE */
    if(error==EACCES||error==EPERM)return 5; /* ERROR_ACCESS_DENIED */
    return 87; /* ERROR_INVALID_PARAMETER */
}
static void scheduling_log(int priority,int requested,int applied,int query_error,int result,uint32_t native_error,int posix_error,const char *backend,int restore_error=-1,bool restored=false){
    static std::atomic<unsigned> lines{0};
    if(lines.fetch_add(1,std::memory_order_relaxed)>=16)return;
    char value[48]={};if(!query_error)std::snprintf(value,sizeof value," applied_nice=%d",applied);
    char restore[80]={};if(restore_error>=0)std::snprintf(restore,sizeof restore," restore_error=%u restored=%u",(unsigned)restore_error,restored?1u:0u);
    std::fprintf(stderr,"portable.scheduler operation=set-priority requested=%d requested_nice=%d%s result=%d native_error=%u posix_error=%u backend=%s%s\n",
        priority,requested,value,result,native_error,(unsigned)posix_error,backend,restore);
}
#endif

struct fgo_boot_worker {
    std::mutex guard;
    std::condition_variable changed;
    std::atomic<bool> stop{false};
    fgo_boot_worker_desc desc{};
    uint64_t id=0;
    uint32_t thread_id=0,exit_code=0;
    bool ready=false,released=false,entered=false,finished=false,joined=false,exception=false,joining=false;
#ifdef _WIN32
    HANDLE handle=nullptr;
#else
    pthread_t thread{};
    bool has_thread=false;
    uint32_t ideal_processor=64; /* Win64 MAXIMUM_PROCESSORS: no preference yet; Linux has no per-thread ideal hint. */
#endif
};
struct fgo_boot_worker_host {
    std::mutex guard;
    uint32_t owner=0,count=0;
    bool admission_closed=false;
    fgo_boot_worker *workers[FGO_BOOT_WORKER_HOST_CAPACITY]{};
};
static thread_local const fgo_boot_worker *active_worker=nullptr;
static bool timeout_valid(uint32_t ms){return ms<=60000;}
static uint32_t current_thread() {
#ifdef _WIN32
    return GetCurrentThreadId();
#else
#ifdef FGO_PS4
    static thread_local const uint32_t id=static_cast<uint32_t>(pthread_getthreadid_np()); /* once per thread */
#else
    static thread_local const uint32_t id=static_cast<uint32_t>(syscall(SYS_gettid)); /* once per thread */
#endif
    return id;
#endif
}
static bool member_locked(fgo_boot_worker_host *h,const fgo_boot_worker *w){
    for(uint32_t i=0;i<h->count;++i)if(h->workers[i]==w)return true;
    return false;
}
static bool member(fgo_boot_worker_host *h,const fgo_boot_worker *w){
    if(!h||!w)return false;
    std::lock_guard<std::mutex> lock(h->guard);return member_locked(h,w);
}
static fgo_boot_worker_snapshot snapshot_locked(const fgo_boot_worker *w){
    fgo_boot_worker_snapshot s{};s.version=1;s.host_ready=w->ready;s.start_released=w->released;
    s.entry_executed=w->entered;s.finished=w->finished;s.joined=w->joined;
    s.stop_requested=w->stop.load(std::memory_order_acquire);s.callback_exception=w->exception;
    s.exit_code=w->exit_code;s.host_thread_id=w->thread_id;s.worker_id=w->id;
    s.join_pending=w->joining;
    s.guest_stack_bytes=w->desc.guest_stack_bytes;s.host_stack_reserve_bytes=w->desc.host_stack_reserve_bytes;
    s.creator_rva=w->desc.creator_rva;s.entry_rva=w->desc.entry_rva;return s;
}
static void observe(fgo_boot_worker *w,uint32_t event){
    if(!w->desc.observe)return;
    fgo_boot_worker_event e{};
    {std::lock_guard<std::mutex> lock(w->guard);e.version=1;e.event=event;e.creator_rva=w->desc.creator_rva;
        e.entry_rva=w->desc.entry_rva;e.host_thread_id=w->thread_id;e.worker_id=w->id;e.entry_executed=w->entered;
        e.exit_code=w->exit_code;e.callback_exception=w->exception;}
    try {w->desc.observe(w->desc.observer_user,&e);}catch(...){
        std::lock_guard<std::mutex> lock(w->guard);w->exception=true;w->stop.store(true,std::memory_order_release);
        w->changed.notify_all();
    }
}
static uint32_t worker_body(fgo_boot_worker *w){
    active_worker=w;
    {std::lock_guard<std::mutex> lock(w->guard);w->thread_id=current_thread();w->ready=true;}
    w->changed.notify_all();observe(w,FGO_BOOT_WORKER_READY);
    bool enter=false;
    {std::unique_lock<std::mutex> lock(w->guard);w->changed.wait(lock,[&]{return w->released||w->stop.load(std::memory_order_acquire);});
        enter=!w->stop.load(std::memory_order_acquire);w->entered=enter;}
    uint32_t code=0;
    if(enter){
        observe(w,FGO_BOOT_WORKER_ENTERED);
        try {code=w->desc.entry(w->desc.entry_user,w);}catch(...){
            std::lock_guard<std::mutex> lock(w->guard);w->exception=true;w->stop.store(true,std::memory_order_release);
        }
    }
    {std::lock_guard<std::mutex> lock(w->guard);w->exit_code=code;w->finished=true;}
    w->changed.notify_all();observe(w,FGO_BOOT_WORKER_EXITED);
    return code;
}
#ifdef _WIN32
static unsigned int __stdcall worker_main(void *argument){
    return worker_body(static_cast<fgo_boot_worker*>(argument)); /* CRT _beginthreadex owns native CRT teardown; join waits beyond this point. */
}
#else
static void *worker_main(void *argument){
    /* A Windows thread starts with the default floating-point state (MXCSR 0x1F80: all exceptions masked, round to
       nearest, no flush to zero); a POSIX thread inherits its creator's, which the guest may have changed with _controlfp_s. */
    fgo_host_mxcsr_set(0x1F80);
    auto w=static_cast<fgo_boot_worker*>(argument);
    const uint32_t code=worker_body(w);
    return reinterpret_cast<void*>(static_cast<uintptr_t>(code));
}
#endif
extern "C" fgo_status fgo_boot_worker_host_create(fgo_boot_worker_host **out){
    if(!out)return FGO_INVALID;
#ifdef _WIN32
    void *bytes=calloc(1,sizeof(fgo_boot_worker_host));if(!bytes)return FGO_UNAVAILABLE;
    auto h=new(bytes) fgo_boot_worker_host;h->owner=current_thread();*out=h;return FGO_OK;
#else
    void *bytes=calloc(1,sizeof(fgo_boot_worker_host));if(!bytes)return FGO_UNAVAILABLE;
    auto h=new(bytes) fgo_boot_worker_host;h->owner=current_thread();*out=h;return FGO_OK;
#endif
}
extern "C" fgo_status fgo_boot_worker_create(fgo_boot_worker_host *h,const fgo_boot_worker_desc *d,fgo_boot_worker **out){
    if(!h||!d||!out||d->version!=1||!d->entry||d->atomic_contract_ready>1||
       !d->guest_stack_bytes||d->guest_stack_bytes>(UINT64_C(64)<<20)||
       d->host_stack_reserve_bytes<(UINT64_C(1)<<20)||d->host_stack_reserve_bytes>(UINT64_C(256)<<20))return FGO_INVALID;
    if(!d->atomic_contract_ready)return FGO_UNAVAILABLE;
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(h->guard);if(h->admission_closed||h->count==FGO_BOOT_WORKER_HOST_CAPACITY)return FGO_UNAVAILABLE;
    void *bytes=calloc(1,sizeof(fgo_boot_worker));if(!bytes)return FGO_UNAVAILABLE;
    auto w=new(bytes) fgo_boot_worker;w->desc=*d;w->id=h->count+1;
    unsigned native_id=0;
    uintptr_t raw=_beginthreadex(nullptr,static_cast<unsigned>(d->host_stack_reserve_bytes),worker_main,w,
        STACK_SIZE_PARAM_IS_A_RESERVATION,&native_id);
    if(!raw){w->~fgo_boot_worker();free(w);return FGO_DRIVER_ERROR;}
    w->handle=reinterpret_cast<HANDLE>(raw);
    h->workers[h->count++]=w;*out=w;return FGO_OK;
#else
    std::lock_guard<std::mutex> lock(h->guard);if(h->admission_closed||h->count==FGO_BOOT_WORKER_HOST_CAPACITY)return FGO_UNAVAILABLE;
    void *bytes=calloc(1,sizeof(fgo_boot_worker));if(!bytes)return FGO_UNAVAILABLE;
    auto w=new(bytes) fgo_boot_worker;w->desc=*d;w->id=h->count+1;
    pthread_attr_t attr;
    if(pthread_attr_init(&attr)){w->~fgo_boot_worker();free(w);return FGO_DRIVER_ERROR;}
    const int failed=pthread_attr_setstacksize(&attr,static_cast<size_t>(d->host_stack_reserve_bytes))||pthread_create(&w->thread,&attr,worker_main,w);
    pthread_attr_destroy(&attr);
    if(failed){w->~fgo_boot_worker();free(w);return FGO_DRIVER_ERROR;}
    w->has_thread=true;
    h->workers[h->count++]=w;*out=w;return FGO_OK;
#endif
}
extern "C" fgo_status fgo_boot_worker_wait_ready(fgo_boot_worker_host *h,fgo_boot_worker *w,uint32_t ms){
    if(!timeout_valid(ms)||!member(h,w))return FGO_INVALID;
    std::unique_lock<std::mutex> lock(w->guard);
    if(!w->changed.wait_for(lock,std::chrono::milliseconds(ms),[&]{return w->ready;}))return FGO_UNAVAILABLE;
    return w->exception?FGO_DRIVER_ERROR:FGO_OK;
}
extern "C" fgo_status fgo_boot_worker_start(fgo_boot_worker_host *h,fgo_boot_worker *w){
    if(!h||!w)return FGO_INVALID;
    {std::lock_guard<std::mutex> host_lock(h->guard);if(!member_locked(h,w))return FGO_INVALID;
        if(h->admission_closed)return FGO_UNAVAILABLE;
        std::lock_guard<std::mutex> lock(w->guard);
        if(!w->ready||w->released||w->finished||w->stop.load(std::memory_order_acquire))return FGO_INVALID;
        w->released=true;}
    w->changed.notify_all();return FGO_OK;
}
extern "C" fgo_status fgo_boot_worker_request_stop(fgo_boot_worker_host *h,fgo_boot_worker *w){
    if(!member(h,w))return FGO_INVALID;
    if(!w->stop.exchange(true,std::memory_order_acq_rel))observe(w,FGO_BOOT_WORKER_STOP_REQUESTED);
    w->changed.notify_all();return FGO_OK;
}
extern "C" fgo_status fgo_boot_worker_host_request_stop(fgo_boot_worker_host *h){
    if(!h)return FGO_INVALID;
    fgo_boot_worker *list[FGO_BOOT_WORKER_HOST_CAPACITY]{};uint32_t count;
    {std::lock_guard<std::mutex> lock(h->guard);h->admission_closed=true;count=h->count;for(uint32_t i=0;i<count;++i)list[i]=h->workers[i];}
    for(uint32_t i=0;i<count;++i){fgo_status r=fgo_boot_worker_request_stop(h,list[i]);if(r)return r;}
    return FGO_OK;
}
extern "C" uint32_t fgo_boot_worker_stop_requested(const fgo_boot_worker *w){return w&&w->stop.load(std::memory_order_acquire);}
extern "C" fgo_status fgo_boot_worker_snapshot_read(fgo_boot_worker_host *h,fgo_boot_worker *w,fgo_boot_worker_snapshot *out){
    if(!out||!member(h,w))return FGO_INVALID;
    std::lock_guard<std::mutex> lock(w->guard);*out=snapshot_locked(w);return FGO_OK;
}
extern "C" fgo_status fgo_boot_worker_host_snapshot(fgo_boot_worker_host *h,fgo_boot_worker_host_stats *out){
    if(!h||!out)return FGO_INVALID;
    std::lock_guard<std::mutex> lock(h->guard);fgo_boot_worker_host_stats s{};s.version=1;s.workers_created=h->count;
    for(uint32_t i=0;i<h->count;++i){auto w=h->workers[i];std::lock_guard<std::mutex> wl(w->guard);
        s.workers_started+=w->entered;s.workers_finished+=w->finished;s.workers_joined+=w->joined;
        s.workers_retained+=!w->joined||w->joining;s.callback_exceptions+=w->exception;}
    *out=s;return FGO_OK;
}
extern "C" fgo_status fgo_boot_worker_set_ideal_processor(fgo_boot_worker_host *h,fgo_boot_worker *w,uint32_t processor,uint32_t *previous,uint32_t *native_error){
    if(!previous||!native_error||!member(h,w))return FGO_INVALID;
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(w->guard);
    if(!w->handle){*previous=UINT32_MAX;*native_error=ERROR_INVALID_HANDLE;return FGO_DRIVER_ERROR;}
    DWORD value=SetThreadIdealProcessor(w->handle,processor),error=GetLastError();
    *previous=value;*native_error=error;return value==UINT32_MAX?FGO_DRIVER_ERROR:FGO_OK;
#else
    /* SetThreadIdealProcessor is a scheduling preference, never a restriction; Linux has no such per-thread hint (an
       affinity mask would restrict the thread), so the preference is recorded and the previous one returned */
    std::lock_guard<std::mutex> lock(w->guard);
    const long cpus=sysconf(_SC_NPROCESSORS_CONF);
    if(!w->has_thread||w->finished){*previous=UINT32_MAX;*native_error=6 /* ERROR_INVALID_HANDLE */;return FGO_DRIVER_ERROR;}
    if(processor==64){*previous=w->ideal_processor;*native_error=0;return FGO_OK;} /* Win64 MAXIMUM_PROCESSORS: query only. */
    if(processor>=64||cpus<=0||processor>=static_cast<uint32_t>(cpus)){*previous=UINT32_MAX;*native_error=87 /* ERROR_INVALID_PARAMETER */;return FGO_DRIVER_ERROR;}
    *previous=w->ideal_processor;*native_error=0;
    w->ideal_processor=processor;
    return FGO_OK;
#endif
}
extern "C" fgo_status fgo_boot_worker_set_priority(fgo_boot_worker_host *h,fgo_boot_worker *w,int32_t priority,int32_t *native_result,uint32_t *native_error){
    if(!native_result||!native_error||!member(h,w))return FGO_INVALID;
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(w->guard);
    if(!w->handle){*native_result=0;*native_error=ERROR_INVALID_HANDLE;return FGO_DRIVER_ERROR;}
    BOOL value=SetThreadPriority(w->handle,priority);DWORD error=GetLastError();
    *native_result=value;*native_error=error;return value?FGO_OK:FGO_DRIVER_ERROR;
#else
    /* Windows priorities map to per-thread nice values. An optional SDL fallback uses the existing desktop's
       RealtimeKit route after a permission denial; only the kernel's observed nice value establishes success. */
    std::lock_guard<std::mutex> lock(w->guard);
    /* A finished pthread's numeric TID can be reused before pthread_join; never address it after completion. */
    if(!w->has_thread||w->finished){*native_result=0;*native_error=6;return FGO_DRIVER_ERROR;}
    if(!w->thread_id||!((priority>=-2&&priority<=2)||priority==-15||priority==15)){*native_result=0;*native_error=87;return FGO_DRIVER_ERROR;}
#ifdef FGO_PS4
    /* Orbis has no per-thread nice values: the request is reported as not supported (ERROR_NOT_SUPPORTED) */
    *native_result=0;*native_error=50;return FGO_DRIVER_ERROR;
#endif
    const int nice=priority==-15?19:priority==15?-20:-5*priority;
    const id_t tid=static_cast<id_t>(w->thread_id);
    errno=0;const int previous=getpriority(PRIO_PROCESS,tid);const int previous_error=errno;
    errno=0;bool accepted=setpriority(PRIO_PROCESS,tid,nice)==0;const int posix_error=accepted?0:errno;
    bool tried_sdl=false;
#if defined(FGO_HAVE_SDL3_NATIVE_PRIORITY) && !defined(__ANDROID__) /* SDL's Linux-only RealtimeKit path */
    if(!accepted&&(posix_error==EACCES||posix_error==EPERM)){
        tried_sdl=true;accepted=SDL_SetLinuxThreadPriority(static_cast<Sint64>(w->thread_id),nice);
    }
#endif
    errno=0;int applied=getpriority(PRIO_PROCESS,tid);int query_error=errno;
    if(accepted&&!query_error&&applied<=nice){
        *native_result=1;*native_error=0;
        scheduling_log(priority,nice,applied,query_error,1,0,posix_error,tried_sdl?"sdl":"posix");return FGO_OK;
    }
    const int error=!accepted?posix_error:query_error?query_error:EACCES;
    /* SDL may clamp to a less urgent nice value. Reject that result and restore the captured prior value;
       if restoration fails, the final query/log retains the actual value instead of claiming a rollback. */
    int restore_error=-1;bool restored=false;
    if(!previous_error&&(accepted||tried_sdl)){
        errno=0;const int result=setpriority(PRIO_PROCESS,tid,previous);restore_error=result?errno:0;
        errno=0;applied=getpriority(PRIO_PROCESS,tid);query_error=errno;
        restored=!result&&!query_error&&applied==previous;
        if(!restore_error&&query_error)restore_error=query_error;
    }
    *native_result=0;*native_error=scheduling_error(error);
    scheduling_log(priority,nice,applied,query_error,0,*native_error,posix_error,tried_sdl?"sdl":"posix",restore_error,restored);return FGO_DRIVER_ERROR;
#endif
}
extern "C" fgo_status fgo_boot_worker_join(fgo_boot_worker_host *h,fgo_boot_worker *w,uint32_t ms,fgo_boot_worker_snapshot *out){
    if(!h||!out||!timeout_valid(ms)||!member(h,w))return FGO_INVALID;
#ifdef _WIN32
    {std::lock_guard<std::mutex> lock(w->guard);
        if(w==active_worker)return FGO_INVALID;
        if(w->joining){*out=snapshot_locked(w);return FGO_UNAVAILABLE;}
        if(w->joined){*out=snapshot_locked(w);return w->exception?FGO_DRIVER_ERROR:FGO_OK;}
        w->joining=true;}
    DWORD wait=WaitForSingleObject(w->handle,ms);
    if(wait!=WAIT_OBJECT_0){std::lock_guard<std::mutex> lock(w->guard);w->joining=false;*out=snapshot_locked(w);return wait==WAIT_TIMEOUT?FGO_UNAVAILABLE:FGO_DRIVER_ERROR;}
    {std::lock_guard<std::mutex> lock(w->guard);DWORD code=0;
        if(!GetExitCodeThread(w->handle,&code)||!CloseHandle(w->handle)){w->joining=false;*out=snapshot_locked(w);return FGO_IO_ERROR;}
        w->handle=nullptr;w->exit_code=code;}
    observe(w,FGO_BOOT_WORKER_JOINED);
    {std::lock_guard<std::mutex> lock(w->guard);w->joined=true;w->joining=false;*out=snapshot_locked(w);}
    return out->callback_exception?FGO_DRIVER_ERROR:FGO_OK;
#else
    {std::lock_guard<std::mutex> lock(w->guard);
        if(w==active_worker)return FGO_INVALID;
        if(w->joining){*out=snapshot_locked(w);return FGO_UNAVAILABLE;}
        if(w->joined){*out=snapshot_locked(w);return w->exception?FGO_DRIVER_ERROR:FGO_OK;}
        w->joining=true;}
    timespec deadline{};clock_gettime(CLOCK_REALTIME,&deadline);
    deadline.tv_sec+=ms/1000;deadline.tv_nsec+=static_cast<long>(ms%1000)*1000000L;
    if(deadline.tv_nsec>=1000000000L){deadline.tv_sec+=1;deadline.tv_nsec-=1000000000L;}
#if defined(FGO_PS4) || defined(__ANDROID__)
    /* no pthread_timedjoin_np on Orbis or bionic: wait for the worker's own finished mark (set as its last step), then join */
    int joined=0;
    for(const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(ms);;){
        {std::lock_guard<std::mutex> lock(w->guard);if(w->finished)break;}
        if(std::chrono::steady_clock::now()>=until){joined=ETIMEDOUT;break;}
        timespec pause{0,1000000};nanosleep(&pause,nullptr);
    }
    void *result=nullptr;if(!joined)joined=pthread_join(w->thread,&result);
#else
    void *result=nullptr;const int joined=pthread_timedjoin_np(w->thread,&result,&deadline);
#endif
    if(joined){std::lock_guard<std::mutex> lock(w->guard);w->joining=false;*out=snapshot_locked(w);return joined==ETIMEDOUT?FGO_UNAVAILABLE:FGO_DRIVER_ERROR;}
    {std::lock_guard<std::mutex> lock(w->guard);w->has_thread=false;w->exit_code=static_cast<uint32_t>(reinterpret_cast<uintptr_t>(result));}
    observe(w,FGO_BOOT_WORKER_JOINED);
    {std::lock_guard<std::mutex> lock(w->guard);w->joined=true;w->joining=false;*out=snapshot_locked(w);}
    return out->callback_exception?FGO_DRIVER_ERROR:FGO_OK;
#endif
}
extern "C" fgo_status fgo_boot_worker_host_join_all(fgo_boot_worker_host *h,uint32_t ms){
    if(!h||h->owner!=current_thread()||!timeout_valid(ms))return FGO_INVALID;
    auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(ms);fgo_status total=FGO_OK;
    for(uint32_t i=0;;++i){fgo_boot_worker *w;
        {std::lock_guard<std::mutex> lock(h->guard);if(i>=h->count)break;w=h->workers[i];}
        auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
        fgo_boot_worker_snapshot s{};fgo_status r=fgo_boot_worker_join(h,w,remaining>0?static_cast<uint32_t>(remaining):0,&s);
        if(!s.joined)return r?r:FGO_UNAVAILABLE;if(r)total=r;}
    return total;
}
extern "C" fgo_status fgo_boot_worker_host_destroy(fgo_boot_worker_host *h){
    if(!h||h->owner!=current_thread())return FGO_INVALID;
    {std::lock_guard<std::mutex> lock(h->guard);for(uint32_t i=0;i<h->count;++i){std::lock_guard<std::mutex> wl(h->workers[i]->guard);if(!h->workers[i]->joined||h->workers[i]->joining)return FGO_UNAVAILABLE;}
        for(uint32_t i=0;i<h->count;++i){auto w=h->workers[i];w->~fgo_boot_worker();free(w);}h->count=0;}
    h->~fgo_boot_worker_host();free(h);return FGO_OK;
}
