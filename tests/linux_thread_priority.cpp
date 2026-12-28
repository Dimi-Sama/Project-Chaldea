/* Owned capability probe: one live, gated pthread in this process only.
   Default: setpriority only. --sdl explicitly opts into SDL's optional D-Bus/RealtimeKit fallback.
   --worker-host probes the real owned worker API, including its configured SDL fallback.
   No SDL subsystem is initialized and no scheduler policy, resource limit or system setting is changed.
   Exit 0 requires the selected probe to attain nice -10, restore nice 0, and join cleanly;
   exit 1 reports an unavailable/mismatched capability or fixture failure; exit 2 is invalid usage. */
#ifndef __linux__
#error This capability probe requires Linux.
#endif
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_system.h>
#include "worker_host.h"
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>

struct Gate {
    std::mutex mutex;
    std::condition_variable changed;
    pid_t tid=0;
    bool ready=false,released=false;
};
static void *worker(void *opaque) {
    auto &gate=*static_cast<Gate *>(opaque);
    std::unique_lock<std::mutex> lock(gate.mutex);
    gate.tid=static_cast<pid_t>(syscall(SYS_gettid));gate.ready=true;gate.changed.notify_one();
    gate.changed.wait(lock,[&]{return gate.released;});
    return nullptr;
}
struct NiceValue { int value,error; };
static NiceValue current_nice(pid_t tid) {
    errno=0;const int value=getpriority(PRIO_PROCESS,static_cast<id_t>(tid));
    return {value,errno}; // A nice value of -1 is valid when errno remains zero.
}
static uint32_t owned_entry(void *,const fgo_boot_worker *) { return 42; }
static int worker_host_probe() {
    fgo_boot_worker_host *host=nullptr;fgo_boot_worker *control=nullptr;
    fgo_status status=fgo_boot_worker_host_create(&host);
    if(status){std::printf("priority worker-host create_status=%u\n",status);return 1;}
    fgo_boot_worker_desc desc={};desc.version=1;desc.atomic_contract_ready=1;
    desc.guest_stack_bytes=UINT64_C(1)<<20;desc.host_stack_reserve_bytes=UINT64_C(64)<<20;desc.entry=owned_entry;
    status=fgo_boot_worker_create(host,&desc,&control);
    if(status){std::printf("priority worker-host worker_create_status=%u\n",status);fgo_boot_worker_host_destroy(host);return 1;}
    fgo_boot_worker_snapshot snapshot={};
    status=fgo_boot_worker_wait_ready(host,control,5000);
    bool setup_ok=!status&&!fgo_boot_worker_snapshot_read(host,control,&snapshot)&&snapshot.host_ready&&!snapshot.entry_executed&&
        snapshot.host_thread_id&&snapshot.host_thread_id!=static_cast<uint32_t>(syscall(SYS_gettid));
    bool achieved=false,restored=false,invalid_rejected=false;
    if(setup_ok){
        const pid_t tid=static_cast<pid_t>(snapshot.host_thread_id);
        const NiceValue initial=current_nice(tid);
        std::printf("priority worker-host same_process=true worker_live=true gated=true initial_nice=%d initial_errno=%d\n",initial.value,initial.error);
        setup_ok=initial.error==0;
        if(setup_ok){
            int32_t result=123;uint32_t error=123;
            status=fgo_boot_worker_set_priority(host,control,99,&result,&error);
            const NiceValue unchanged=current_nice(tid);
            invalid_rejected=status==FGO_DRIVER_ERROR&&!result&&error==87&&!unchanged.error&&unchanged.value==initial.value;
            std::printf("priority worker-host invalid_status=%u result=%d native_error=%u unchanged=%s\n",status,result,error,invalid_rejected?"true":"false");
            status=fgo_boot_worker_set_priority(host,control,2,&result,&error);
            const NiceValue observed=current_nice(tid);
            achieved=status==FGO_OK&&result!=0&&!error&&!observed.error&&observed.value<=-10;
            std::printf("priority worker-host requested=2 requested_nice=-10 status=%u result=%d native_error=%u observed_nice=%d query_errno=%d achieved=%s\n",
                status,result,error,observed.value,observed.error,achieved?"true":"false");
            const fgo_status restore=fgo_boot_worker_set_priority(host,control,0,&result,&error);
            const NiceValue after=current_nice(tid);
            restored=restore==FGO_OK&&result!=0&&!error&&!after.error&&after.value==0;
            std::printf("priority worker-host restore_requested=0 status=%u result=%d native_error=%u observed_nice=%d query_errno=%d restored=%s\n",
                restore,result,error,after.value,after.error,restored?"true":"false");
        }
    }
    const fgo_status started=setup_ok?fgo_boot_worker_start(host,control):fgo_boot_worker_request_stop(host,control);
    if(started)fgo_boot_worker_request_stop(host,control);
    const fgo_status joined=fgo_boot_worker_join(host,control,5000,&snapshot);
    bool retired_rejected=false;
    if(!joined&&snapshot.joined){
        int32_t result=123;uint32_t error=123;
        const fgo_status rejected=fgo_boot_worker_set_priority(host,control,2,&result,&error);
        retired_rejected=rejected==FGO_DRIVER_ERROR&&!result&&error==6;
        std::printf("priority worker-host retired_status=%u result=%d native_error=%u rejected=%s\n",rejected,result,error,retired_rejected?"true":"false");
    }
    const fgo_status destroyed=fgo_boot_worker_host_destroy(host);
    std::printf("priority worker-host capability achieved=%s restored=%s start_status=%u join_status=%u destroy_status=%u retired_rejected=%s\n",
        achieved?"true":"false",restored?"true":"false",started,joined,destroyed,retired_rejected?"true":"false");
    return setup_ok&&invalid_rejected&&achieved&&restored&&!started&&!joined&&!destroyed&&retired_rejected?0:1;
}
int main(int argc,char **argv) {
    const bool use_sdl=argc==2&&!std::strcmp(argv[1],"--sdl");
    const bool use_worker_host=argc==2&&!std::strcmp(argv[1],"--worker-host");
    if(argc!=1&&!use_sdl&&!use_worker_host){std::fprintf(stderr,"usage: %s [--sdl|--worker-host]\n",argv[0]);return 2;}
    if(use_worker_host)return worker_host_probe();
    Gate gate;pthread_t thread={};
    const int created=pthread_create(&thread,nullptr,worker,&gate);
    if(created){std::fprintf(stderr,"priority fixture pthread_create_error=%d\n",created);return 1;}
    pid_t tid=0;
    {std::unique_lock<std::mutex> lock(gate.mutex);gate.changed.wait(lock,[&]{return gate.ready;});tid=gate.tid;}
    bool achieved=false,setup_ok=tid>0&&tid!=static_cast<pid_t>(syscall(SYS_gettid));
    const int target=-10;
    if(setup_ok){
        const NiceValue initial=current_nice(tid);
        std::printf("priority fixture same_process=true worker_live=true initial_nice=%d initial_errno=%d sdl_requested=%s\n",
            initial.value,initial.error,use_sdl?"true":"false");
        setup_ok=initial.error==0;
        if(setup_ok){
            errno=0;const int native=setpriority(PRIO_PROCESS,static_cast<id_t>(tid),target);const int native_error=errno;
            const NiceValue observed=current_nice(tid);
            std::printf("priority native requested_nice=%d result=%d errno=%d observed_nice=%d query_errno=%d\n",
                target,native,native_error,observed.value,observed.error);
            achieved=native==0&&observed.error==0&&observed.value==target;
            if(use_sdl){
                SDL_ClearError();errno=0;
                const bool result=SDL_SetLinuxThreadPriority(static_cast<Sint64>(tid),target);const int sdl_errno=errno;
                const NiceValue after=current_nice(tid);
                std::printf("priority sdl requested_nice=%d result=%s errno=%d observed_nice=%d query_errno=%d error=\"%s\"\n",
                    target,result?"true":"false",sdl_errno,after.value,after.error,result?"":SDL_GetError());
                achieved=result&&after.error==0&&after.value==target;
            }
        }
    }else std::fputs("priority fixture invalid worker TID; no priority call made\n",stderr);
    bool restored=false;
    if(tid>0&&tid!=static_cast<pid_t>(syscall(SYS_gettid))){
        errno=0;const int result=setpriority(PRIO_PROCESS,static_cast<id_t>(tid),0);const int restore_error=errno;
        const NiceValue after=current_nice(tid);
        restored=result==0&&after.error==0&&after.value==0;
        std::printf("priority restore requested_nice=0 result=%d errno=%d observed_nice=%d query_errno=%d restored=%s\n",
            result,restore_error,after.value,after.error,restored?"true":"false");
    }
    {std::lock_guard<std::mutex> lock(gate.mutex);gate.released=true;}gate.changed.notify_one();
    const int joined=pthread_join(thread,nullptr);
    std::printf("priority capability target_nice=%d achieved=%s restored=%s join_error=%d\n",
        target,achieved?"true":"false",restored?"true":"false",joined);
    return setup_ok&&achieved&&restored&&!joined?0:1;
}
