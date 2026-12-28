#include "worker_host.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <xmmintrin.h>
#endif
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"worker host line %d: %s\n",__LINE__,#x);return 1;}}while(0)
struct Fixture {
    std::atomic<uint32_t> entered{0},exited{0},events[6]{};
    std::atomic<bool> release{false};
    std::atomic<bool> hold_join_observer{false},join_observed{false},observer_release{false};
    std::atomic<uint64_t> host_stack_bytes{0};
    std::atomic<uint32_t> initial_mxcsr{0};
    uint32_t result=42,mode=0;
};
static void observed(void *opaque,const fgo_boot_worker_event *e){
    auto f=static_cast<Fixture*>(opaque);
    if(e->version==1&&e->event>=1&&e->event<=5)++f->events[e->event];
    if(e->event==FGO_BOOT_WORKER_JOINED&&f->hold_join_observer){
        f->join_observed=true;while(!f->observer_release.load())std::this_thread::yield();
    }
}
static uint32_t entry(void *opaque,const fgo_boot_worker *control){
    auto f=static_cast<Fixture*>(opaque);
#ifndef _WIN32
    f->initial_mxcsr=_mm_getcsr();
    pthread_attr_t attributes;
    if(!pthread_getattr_np(pthread_self(),&attributes)){
        void *stack=nullptr;size_t size=0;
        if(!pthread_attr_getstack(&attributes,&stack,&size))f->host_stack_bytes=size;
        pthread_attr_destroy(&attributes);
    }
#endif
    ++f->entered;
    if(f->mode==2)throw std::runtime_error("owned callback failure fixture");
    if(f->mode==0)while(!fgo_boot_worker_stop_requested(control))std::this_thread::yield();
    if(f->mode==1)while(!f->release.load())std::this_thread::yield();
    ++f->exited;return f->result;
}
static bool await_entry(Fixture &f){
    auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while(!f.entered.load()&&std::chrono::steady_clock::now()<limit)std::this_thread::yield();
    return f.entered.load()!=0;
}
static fgo_boot_worker_desc descriptor(Fixture &f){
    fgo_boot_worker_desc d{};d.version=1;d.atomic_contract_ready=1;d.creator_rva=0x100;d.entry_rva=0x200;
    d.guest_stack_bytes=UINT64_C(1)<<20;d.host_stack_reserve_bytes=UINT64_C(64)<<20;
    d.entry=entry;d.entry_user=&f;d.observe=observed;d.observer_user=&f;return d;
}
struct Descendant {
    fgo_boot_worker_host *host=nullptr;
    Fixture child;
    std::atomic<bool> okay{false};
    std::atomic<uint64_t> child_id{0};
};
static uint32_t descendant_entry(void *opaque,const fgo_boot_worker *control){
    auto p=static_cast<Descendant*>(opaque);fgo_boot_worker_snapshot s{};
    bool okay=fgo_boot_worker_join(p->host,const_cast<fgo_boot_worker*>(control),0,&s)==FGO_INVALID&&
        fgo_boot_worker_host_destroy(p->host)==FGO_INVALID;
    p->child.mode=3;p->child.result=67;auto d=descriptor(p->child);d.creator_rva=0x300;d.entry_rva=0x400;
    fgo_boot_worker *child=nullptr;
    okay=okay&&fgo_boot_worker_create(p->host,&d,&child)==FGO_OK;
    if(child){
        okay=okay&&fgo_boot_worker_wait_ready(p->host,child,3000)==FGO_OK&&fgo_boot_worker_start(p->host,child)==FGO_OK;
        okay=okay&&fgo_boot_worker_join(p->host,child,3000,&s)==FGO_OK&&s.joined&&s.exit_code==67&&s.entry_executed;
        p->child_id=s.worker_id;
    }
    p->okay=okay;return okay?13:99;
}
static bool await_flag(std::atomic<bool> &flag){
    auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while(!flag.load()&&std::chrono::steady_clock::now()<limit)std::this_thread::yield();return flag.load();
}
int main(){
    fgo_boot_worker_host *host=nullptr;
    CHECK(fgo_boot_worker_host_create(nullptr)==FGO_INVALID);
    CHECK(fgo_boot_worker_host_create(&host)==FGO_OK);
    Fixture cooperative;auto d=descriptor(cooperative);fgo_boot_worker *w=nullptr;
    d.atomic_contract_ready=0;
    CHECK(fgo_boot_worker_create(host,&d,&w)==FGO_UNAVAILABLE&&w==nullptr&&cooperative.entered==0);
    d.atomic_contract_ready=1;d.version=2;
    CHECK(fgo_boot_worker_create(host,&d,&w)==FGO_INVALID);d.version=1;
    d.host_stack_reserve_bytes=0;CHECK(fgo_boot_worker_create(host,&d,&w)==FGO_INVALID);d=descriptor(cooperative);
#ifndef _WIN32
    const uint32_t saved_mxcsr=_mm_getcsr();_mm_setcsr(0x9fc0);
#endif
    CHECK(fgo_boot_worker_create(host,&d,&w)==FGO_OK&&w);
#ifndef _WIN32
    _mm_setcsr(saved_mxcsr);
#endif
    CHECK(fgo_boot_worker_wait_ready(host,w,3000)==FGO_OK);
    fgo_boot_worker_snapshot s{};
    CHECK(fgo_boot_worker_snapshot_read(host,w,&s)==FGO_OK&&s.host_ready&&!s.start_released&&!s.entry_executed&&s.host_thread_id);
    CHECK(s.creator_rva==0x100&&s.entry_rva==0x200&&s.guest_stack_bytes==(UINT64_C(1)<<20)&&s.host_stack_reserve_bytes==(UINT64_C(64)<<20));
    uint32_t previous=UINT32_MAX,again=UINT32_MAX,native_error=0;int32_t native_priority=0;
    CHECK(fgo_boot_worker_set_ideal_processor(host,w,0,&previous,&native_error)==FGO_OK&&previous!=UINT32_MAX);
    CHECK(fgo_boot_worker_set_ideal_processor(host,w,64,&again,&native_error)==FGO_OK&&again==0);
    CHECK(fgo_boot_worker_set_ideal_processor(host,w,0,&again,&native_error)==FGO_OK&&again==0);
    CHECK(fgo_boot_worker_set_ideal_processor(host,w,previous,&again,&native_error)==FGO_OK);
    CHECK(fgo_boot_worker_set_ideal_processor(host,w,UINT32_MAX,&again,&native_error)==FGO_DRIVER_ERROR&&again==UINT32_MAX&&native_error!=0);
#ifdef _WIN32
    SetLastError(1234);
#endif
    CHECK(fgo_boot_worker_set_priority(host,w,0,&native_priority,&native_error)==FGO_OK&&native_priority!=0);
#ifdef _WIN32
    CHECK(native_error==GetLastError()); // Provider reports actual caller-thread error state, not a manufactured zero.
#else
    CHECK(native_error==0);
    CHECK(fgo_boot_worker_set_priority(host,w,99,&native_priority,&native_error)==FGO_DRIVER_ERROR&&native_priority==0&&native_error==87);
#endif
    CHECK(cooperative.entered==0&&fgo_boot_worker_host_destroy(host)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_worker_wait_ready(host,w,UINT32_MAX)==FGO_INVALID);
    CHECK(fgo_boot_worker_start(host,w)==FGO_OK&&await_entry(cooperative));
#ifndef _WIN32
    CHECK(cooperative.host_stack_bytes>=(UINT64_C(64)<<20)&&cooperative.initial_mxcsr==0x1f80);
#endif
    CHECK(fgo_boot_worker_start(host,w)==FGO_INVALID);
    CHECK(fgo_boot_worker_join(host,w,0,&s)==FGO_UNAVAILABLE&&!s.joined);
    CHECK(fgo_boot_worker_request_stop(host,w)==FGO_OK&&fgo_boot_worker_request_stop(host,w)==FGO_OK);
    CHECK(fgo_boot_worker_join(host,w,3000,&s)==FGO_OK&&s.joined&&s.entry_executed&&s.stop_requested&&s.exit_code==42&&!s.callback_exception);
    CHECK(fgo_boot_worker_join(host,w,0,&s)==FGO_OK&&s.joined);
    CHECK(fgo_boot_worker_set_priority(host,w,0,&native_priority,&native_error)==FGO_DRIVER_ERROR&&native_priority==0&&native_error==6);
    CHECK(fgo_boot_worker_set_ideal_processor(host,w,0,&again,&native_error)==FGO_DRIVER_ERROR&&again==UINT32_MAX&&native_error==6);
    CHECK(cooperative.entered==1&&cooperative.exited==1&&cooperative.events[FGO_BOOT_WORKER_STOP_REQUESTED]==1&&cooperative.events[FGO_BOOT_WORKER_JOINED]==1);
    fgo_boot_worker_host *foreign=nullptr;CHECK(fgo_boot_worker_host_create(&foreign)==FGO_OK);
    CHECK(fgo_boot_worker_start(foreign,w)==FGO_INVALID&&fgo_boot_worker_snapshot_read(foreign,w,&s)==FGO_INVALID);
    native_error=1234;again=1234;
    CHECK(fgo_boot_worker_set_ideal_processor(foreign,w,0,&again,&native_error)==FGO_INVALID&&again==1234&&native_error==1234);
    CHECK(fgo_boot_worker_host_destroy(foreign)==FGO_OK);

    Fixture gated;d=descriptor(gated);fgo_boot_worker *cancelled=nullptr;
    CHECK(fgo_boot_worker_create(host,&d,&cancelled)==FGO_OK);
    CHECK(fgo_boot_worker_wait_ready(host,cancelled,3000)==FGO_OK);
    CHECK(fgo_boot_worker_request_stop(host,cancelled)==FGO_OK);
    CHECK(fgo_boot_worker_start(host,cancelled)==FGO_INVALID);
#ifndef _WIN32
    // Completion precedes native join. Its old numeric TID must never be used for a scheduling syscall.
    const auto finished_limit=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    do{CHECK(fgo_boot_worker_snapshot_read(host,cancelled,&s)==FGO_OK);if(s.finished)break;std::this_thread::yield();}while(std::chrono::steady_clock::now()<finished_limit);
    CHECK(s.finished&&!s.joined);
    CHECK(fgo_boot_worker_set_priority(host,cancelled,0,&native_priority,&native_error)==FGO_DRIVER_ERROR&&native_priority==0&&native_error==6);
    CHECK(fgo_boot_worker_set_ideal_processor(host,cancelled,0,&again,&native_error)==FGO_DRIVER_ERROR&&again==UINT32_MAX&&native_error==6);
#endif
    CHECK(fgo_boot_worker_join(host,cancelled,3000,&s)==FGO_OK&&s.joined&&!s.entry_executed&&s.stop_requested);
    CHECK(gated.entered==0&&gated.exited==0);

    // Non-cooperative entry remains live after a join timeout: no force kill/free.
    Fixture stubborn;stubborn.mode=1;d=descriptor(stubborn);fgo_boot_worker *retained=nullptr;
    CHECK(fgo_boot_worker_create(host,&d,&retained)==FGO_OK&&fgo_boot_worker_wait_ready(host,retained,3000)==FGO_OK);
    CHECK(fgo_boot_worker_start(host,retained)==FGO_OK&&await_entry(stubborn));
    CHECK(fgo_boot_worker_request_stop(host,retained)==FGO_OK);
    CHECK(fgo_boot_worker_join(host,retained,10,&s)==FGO_UNAVAILABLE&&!s.joined&&s.stop_requested);
    CHECK(fgo_boot_worker_host_destroy(host)==FGO_UNAVAILABLE);
    stubborn.release=true;CHECK(fgo_boot_worker_join(host,retained,3000,&s)==FGO_OK&&s.joined);

    Fixture fault;fault.mode=2;d=descriptor(fault);fgo_boot_worker *failed=nullptr;
    CHECK(fgo_boot_worker_create(host,&d,&failed)==FGO_OK&&fgo_boot_worker_wait_ready(host,failed,3000)==FGO_OK);
    CHECK(fgo_boot_worker_start(host,failed)==FGO_OK);
    CHECK(fgo_boot_worker_join(host,failed,3000,&s)==FGO_DRIVER_ERROR&&s.joined&&s.callback_exception&&s.entry_executed);
    CHECK(fgo_boot_worker_host_join_all(host,3000)==FGO_DRIVER_ERROR);
    fgo_boot_worker_host_stats stats{};
    CHECK(fgo_boot_worker_host_snapshot(host,&stats)==FGO_OK&&stats.workers_created==4&&stats.workers_started==3&&stats.workers_finished==4&&stats.workers_joined==4&&!stats.workers_retained&&stats.callback_exceptions==1);
    CHECK(fgo_boot_worker_host_destroy(host)==FGO_OK);

    CHECK(fgo_boot_worker_host_create(&host)==FGO_OK);
    Fixture first,second;fgo_boot_worker *a=nullptr,*b=nullptr;
    d=descriptor(first);CHECK(fgo_boot_worker_create(host,&d,&a)==FGO_OK);
    d=descriptor(second);CHECK(fgo_boot_worker_create(host,&d,&b)==FGO_OK);
    CHECK(fgo_boot_worker_wait_ready(host,a,3000)==FGO_OK&&fgo_boot_worker_wait_ready(host,b,3000)==FGO_OK);
    CHECK(fgo_boot_worker_start(host,a)==FGO_OK&&fgo_boot_worker_start(host,b)==FGO_OK);
    CHECK(await_entry(first)&&await_entry(second));
    CHECK(fgo_boot_worker_host_request_stop(host)==FGO_OK&&fgo_boot_worker_host_join_all(host,3000)==FGO_OK);
    CHECK(fgo_boot_worker_host_snapshot(host,&stats)==FGO_OK&&stats.workers_created==2&&stats.workers_joined==2&&!stats.workers_retained);
    // Admission closes before shutdown snapshots: a racing descendant cannot escape stop_all.
    Fixture late;d=descriptor(late);fgo_boot_worker *late_worker=nullptr;
    CHECK(fgo_boot_worker_create(host,&d,&late_worker)==FGO_UNAVAILABLE&&!late_worker);
    CHECK(fgo_boot_worker_host_destroy(host)==FGO_OK);

    // Two actual owned parent callbacks concurrently create/start/join children.
    CHECK(fgo_boot_worker_host_create(&host)==FGO_OK);
    Descendant parent_a,parent_b;parent_a.host=host;parent_b.host=host;
    d=descriptor(parent_a.child);d.entry=descendant_entry;d.entry_user=&parent_a;d.observe=nullptr;
    CHECK(fgo_boot_worker_create(host,&d,&a)==FGO_OK);
    d.entry_user=&parent_b;CHECK(fgo_boot_worker_create(host,&d,&b)==FGO_OK);
    CHECK(fgo_boot_worker_wait_ready(host,a,3000)==FGO_OK&&fgo_boot_worker_wait_ready(host,b,3000)==FGO_OK);
    CHECK(fgo_boot_worker_start(host,a)==FGO_OK&&fgo_boot_worker_start(host,b)==FGO_OK);
    CHECK(fgo_boot_worker_host_join_all(host,6000)==FGO_OK&&parent_a.okay&&parent_b.okay);
    CHECK(parent_a.child_id>=3&&parent_b.child_id>=3&&parent_a.child_id!=parent_b.child_id);
    CHECK(parent_a.child.entered==1&&parent_b.child.entered==1);
    CHECK(fgo_boot_worker_host_snapshot(host,&stats)==FGO_OK&&stats.workers_created==4&&stats.workers_joined==4&&!stats.workers_retained);
    CHECK(fgo_boot_worker_host_destroy(host)==FGO_OK);

    // One native handle may have only one joiner; metadata/observer lifetime also stays retained.
    CHECK(fgo_boot_worker_host_create(&host)==FGO_OK);
    Fixture contested;contested.mode=1;contested.hold_join_observer=true;d=descriptor(contested);
    CHECK(fgo_boot_worker_create(host,&d,&a)==FGO_OK&&fgo_boot_worker_wait_ready(host,a,3000)==FGO_OK);
    CHECK(fgo_boot_worker_start(host,a)==FGO_OK&&await_entry(contested));
    std::atomic<uint32_t> join_status{FGO_INVALID};
    std::thread joiner([&]{fgo_boot_worker_snapshot joined{};join_status=fgo_boot_worker_join(host,a,3000,&joined);});
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    do{CHECK(fgo_boot_worker_snapshot_read(host,a,&s)==FGO_OK);if(s.join_pending)break;std::this_thread::yield();}while(std::chrono::steady_clock::now()<deadline);
    CHECK(s.join_pending&&fgo_boot_worker_join(host,a,0,&s)==FGO_UNAVAILABLE&&s.join_pending&&!s.joined);
    CHECK(fgo_boot_worker_set_priority(host,a,0,&native_priority,&native_error)==FGO_OK&&native_priority!=0);
    CHECK(fgo_boot_worker_set_ideal_processor(host,a,0,&again,&native_error)==FGO_OK&&again!=UINT32_MAX);
    contested.release=true;CHECK(await_flag(contested.join_observed));
    CHECK(fgo_boot_worker_join(host,a,0,&s)==FGO_UNAVAILABLE&&s.join_pending&&!s.joined);
    CHECK(fgo_boot_worker_host_destroy(host)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_worker_set_priority(host,a,0,&native_priority,&native_error)==FGO_DRIVER_ERROR&&native_error==6);
    contested.observer_release=true;joiner.join();CHECK(join_status==FGO_OK);
    CHECK(fgo_boot_worker_join(host,a,0,&s)==FGO_OK&&s.joined&&!s.join_pending&&contested.events[FGO_BOOT_WORKER_JOINED]==1);
    CHECK(fgo_boot_worker_host_destroy(host)==FGO_OK&&fgo_boot_worker_host_destroy(nullptr)==FGO_INVALID);
    std::puts("owned worker gate/CRT entry/stop/join/timeout retention/exception/lifecycle tests passed; no original or translated guest executed");
    return 0;
}
