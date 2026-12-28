#include "thread_primitives.h"
#include "executor/guest_sync.h"
#include <cstdio>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"thread primitives line %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(int argc,char **argv){
    fgo_boot_thread_primitives *p=nullptr;
    if(argc>1&&!std::strcmp(argv[1],"--owned"))fgo_boot_thread_primitives_select_owned(1);
    CHECK(fgo_boot_thread_primitives_create(nullptr)==FGO_INVALID);
    // The portable event provider rejects bad arrays and preserves manual/auto-reset wait semantics.
    CHECK(gsync::wait_many(1,nullptr,false,0)==gsync::GS_WAIT_FAILED);
    const uint64_t auto_event=gsync::event_create(false,false),manual_event=gsync::event_create(true,true);
    const uint64_t events[2]={auto_event,manual_event};
    CHECK(gsync::wait_one(auto_event,0)==gsync::GS_WAIT_TIMEOUT);
    CHECK(gsync::wait_many(2,events,true,0)==gsync::GS_WAIT_TIMEOUT);
    CHECK(gsync::wait_one(manual_event,0)==gsync::GS_WAIT_OBJECT_0&&gsync::wait_one(manual_event,0)==gsync::GS_WAIT_OBJECT_0);
    CHECK(gsync::event_set(auto_event)&&gsync::wait_many(2,events,true,0)==gsync::GS_WAIT_OBJECT_0);
    CHECK(gsync::wait_one(auto_event,0)==gsync::GS_WAIT_TIMEOUT&&gsync::wait_one(manual_event,0)==gsync::GS_WAIT_OBJECT_0);
    CHECK(gsync::event_reset(manual_event)&&gsync::wait_one(manual_event,0)==gsync::GS_WAIT_TIMEOUT);
    CHECK(gsync::handle_close(auto_event)&&gsync::handle_close(manual_event));
    CHECK(gsync::wait_one(auto_event,0)==gsync::GS_WAIT_FAILED&&!gsync::handle_close(auto_event));
#ifndef _WIN32
    CHECK(fgo_boot_thread_primitives_owned_provider()==1);
#endif
    CHECK(fgo_boot_thread_primitives_create(&p)==FGO_OK);
    void *condition=nullptr,*mutex=nullptr;int32_t r=123;
    CHECK(fgo_boot_cnd_init(p,&condition,&r)==FGO_OK&&r==0&&condition);
    CHECK(fgo_boot_mtx_init(p,2,&mutex,&r)==FGO_OK&&r==0&&mutex);
    CHECK(fgo_boot_thread_primitives_owns(p,condition,FGO_BOOT_THREAD_OBJECT_CND)==1);
    CHECK(fgo_boot_thread_primitives_owns(p,mutex,FGO_BOOT_THREAD_OBJECT_MTX)==1);
    CHECK(!fgo_boot_thread_primitives_owns(p,condition,FGO_BOOT_THREAD_OBJECT_MTX));
    CHECK(!fgo_boot_thread_primitives_owns(p,mutex,3)&&!fgo_boot_thread_primitives_owns(nullptr,mutex,2));
    CHECK(!fgo_boot_thread_primitives_owns(p,reinterpret_cast<void*>(uintptr_t(1)),1));
    void *saved=condition;r=123;
    CHECK(fgo_boot_cnd_init(p,&condition,&r)==FGO_INVALID&&condition==saved&&r==123);
    CHECK(fgo_boot_mtx_destroy(p,condition)==FGO_INVALID);
    CHECK(fgo_boot_cnd_destroy(p,mutex)==FGO_INVALID);
    CHECK(fgo_boot_cnd_destroy(p,reinterpret_cast<void*>(uintptr_t(1)))==FGO_INVALID);
    CHECK(fgo_boot_mtx_unlock(p,mutex,&r)==FGO_INVALID);
    CHECK(fgo_boot_cnd_wait(p,condition,mutex,&r)==FGO_INVALID);
    CHECK(fgo_boot_mtx_current_owns(p,mutex,&r)==FGO_OK&&r==0);
    CHECK(fgo_boot_mtx_lock(p,mutex,&r)==FGO_OK&&r==0);
    CHECK(fgo_boot_mtx_current_owns(p,mutex,&r)==FGO_OK&&r==1);
    CHECK(fgo_boot_mtx_destroy(p,mutex)==FGO_UNAVAILABLE);
    std::atomic<bool> good{false};
    std::thread attempt([&]{int32_t own=123,busy=123;
        good=fgo_boot_mtx_current_owns(p,mutex,&own)==FGO_OK&&own==0&&
            fgo_boot_mtx_trylock(p,mutex,&busy)==FGO_DRIVER_ERROR&&busy==3&&
            fgo_boot_mtx_unlock(p,mutex,&own)==FGO_INVALID;});
    attempt.join();CHECK(good.load());
    bool signalled=false;good=false;
    std::thread notifier([&]{int32_t n=123;
        if(fgo_boot_mtx_lock(p,mutex,&n)!=FGO_OK)return;
        fgo_boot_thread_primitives_stats s={};
        bool ok=fgo_boot_thread_primitives_snapshot(p,&s)==FGO_OK&&s.operations_active>=2&&
            fgo_boot_cnd_destroy(p,condition)==FGO_UNAVAILABLE;
        signalled=true;
        ok=ok&&fgo_boot_cnd_signal(p,condition,&n)==FGO_OK&&n==0;
        ok=ok&&fgo_boot_mtx_unlock(p,mutex,&n)==FGO_OK;
        good=ok;
    });
    while(!signalled)CHECK(fgo_boot_cnd_wait(p,condition,mutex,&r)==FGO_OK&&r==0);
    CHECK(fgo_boot_mtx_current_owns(p,mutex,&r)==FGO_OK&&r==1);
    CHECK(fgo_boot_mtx_unlock(p,mutex,&r)==FGO_OK);notifier.join();CHECK(good.load());
    CHECK(fgo_boot_cnd_broadcast(p,condition,&r)==FGO_OK&&r==0);
    fgo_boot_thread_primitives_stats stats={};
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK);
    CHECK(stats.version==1&&stats.conditions_live==1&&stats.mutexes_live==1&&!stats.operations_active&&stats.waits>=1&&stats.signals==1&&stats.broadcasts==1);
    // A foreign ownership query races real lock/unlock transitions without reading a non-atomic recursion count.
    std::atomic<bool> churning{true};good=true;
    std::thread churn([&]{int32_t n=123;
        for(unsigned i=0;i<5000;++i)if(fgo_boot_mtx_lock(p,mutex,&n)!=FGO_OK||fgo_boot_mtx_unlock(p,mutex,&n)!=FGO_OK){good=false;break;}
        churning=false;
    });
    while(churning.load()){int32_t owns=123;CHECK(fgo_boot_mtx_current_owns(p,mutex,&owns)==FGO_OK&&owns==0);}
    churn.join();CHECK(good.load());
    std::atomic<bool> holding{false},release{false};good=false;
    std::thread holder([&]{int32_t n=123;if(fgo_boot_mtx_lock(p,mutex,&n)!=FGO_OK)return;holding=true;
        while(!release.load())std::this_thread::yield();good=fgo_boot_mtx_unlock(p,mutex,&n)==FGO_OK;});
    while(!holding.load())std::this_thread::yield();
    CHECK(fgo_boot_thread_primitives_release_current_locks(p)==FGO_OK);
    CHECK(fgo_boot_mtx_trylock(p,mutex,&r)==FGO_DRIVER_ERROR && r==3); // Foreign owner's lock survives.
    CHECK(fgo_boot_thread_primitives_destroy(p)==FGO_UNAVAILABLE);release=true;holder.join();CHECK(good.load());
    CHECK(fgo_boot_cnd_destroy(p,condition)==FGO_OK);
    CHECK(!fgo_boot_thread_primitives_owns(p,condition,FGO_BOOT_THREAD_OBJECT_CND));
    CHECK(fgo_boot_cnd_destroy(p,condition)==FGO_INVALID);
    CHECK(fgo_boot_mtx_destroy(p,mutex)==FGO_OK);
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK&&stats.allocated==2&&stats.released==2);
    // Capacity exhaustion preserves all objects for owner cleanup after an abort.
    void *objects[FGO_BOOT_THREAD_PRIMITIVES_CAPACITY]={};
    for(auto &object:objects)CHECK(fgo_boot_cnd_init(p,&object,&r)==FGO_OK);
    condition=nullptr;CHECK(fgo_boot_cnd_init(p,&condition,&r)==FGO_UNAVAILABLE&&r==1&&!condition);
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK&&stats.conditions_live==256);
    CHECK(fgo_boot_thread_primitives_destroy(p)==FGO_OK);
    CHECK(fgo_boot_thread_primitives_create(&p)==FGO_OK);
    mutex=nullptr;condition=nullptr;
    CHECK(fgo_boot_mtx_init(p,0x102,&mutex,&r)==FGO_OK);
    CHECK(fgo_boot_cnd_init(p,&condition,&r)==FGO_OK);
    CHECK(fgo_boot_mtx_lock(p,mutex,&r)==FGO_OK&&fgo_boot_mtx_lock(p,mutex,&r)==FGO_OK);
    CHECK(fgo_boot_thread_primitives_destroy(p)==FGO_OK); // Releases owner-held recursive orphan plus idle condition.
    // Aborted creator holding the waiter's recursive mutex: release only the
    // creator's recursion, broadcast the real native condition, then join.
    CHECK(fgo_boot_thread_primitives_create(&p)==FGO_OK);
    mutex=nullptr;condition=nullptr;
    CHECK(fgo_boot_mtx_init(p,0x102,&mutex,&r)==FGO_OK);
    CHECK(fgo_boot_cnd_init(p,&condition,&r)==FGO_OK);
    std::atomic<bool> entering{false},stopping{false},waiter_exited{false};good=true;
    std::thread waiter([&]{int32_t n=123;
        if(fgo_boot_mtx_lock(p,mutex,&n)!=FGO_OK){good=false;entering=true;return;}
        entering=true;
        while(!stopping.load())if(fgo_boot_cnd_wait(p,condition,mutex,&n)!=FGO_OK){good=false;break;}
        if(fgo_boot_thread_primitives_release_current_locks(p)!=FGO_OK)good=false;
        if(fgo_boot_mtx_current_owns(p,mutex,&n)!=FGO_OK || n!=0)good=false;
        waiter_exited=true;
    });
    const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!entering.load() && std::chrono::steady_clock::now()<limit)std::this_thread::yield();
    if(!entering.load()){std::fputs("owned stop waiter failed to initialize\n",stderr);std::abort();}
    CHECK(fgo_boot_mtx_lock(p,mutex,&r)==FGO_OK && fgo_boot_mtx_lock(p,mutex,&r)==FGO_OK);
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK && stats.operations_active>=2);
    std::atomic<fgo_status> foreign_stop{FGO_OK};
    std::thread nonowner([&]{foreign_stop=fgo_boot_thread_primitives_prepare_stop(p);});nonowner.join();
    CHECK(foreign_stop==FGO_INVALID);
    stopping=true;
    CHECK(fgo_boot_thread_primitives_prepare_stop(p)==FGO_OK);
    CHECK(fgo_boot_mtx_current_owns(p,mutex,&r)==FGO_OK && r==0);
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK && stats.conditions_live==1 && stats.mutexes_live==1 && stats.allocated==2 && stats.released==0 && stats.broadcasts==1);
    const auto join_limit=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!waiter_exited.load()&&std::chrono::steady_clock::now()<join_limit)std::this_thread::yield();
    if(!waiter_exited.load()){std::fputs("owned stop waiter failed to wake within 5 s\n",stderr);std::abort();}
    waiter.join();CHECK(good.load());
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK && !stats.operations_active);
    CHECK(fgo_boot_thread_primitives_destroy(p)==FGO_OK);
    CHECK(fgo_boot_thread_primitives_prepare_stop(nullptr)==FGO_INVALID && fgo_boot_thread_primitives_release_current_locks(nullptr)==FGO_INVALID);
    // Native absolute-deadline wait: timeout2 retains ownership, and a real
    // subsequent signal succeeds. No timeout is presented as guest success.
    CHECK(fgo_boot_thread_primitives_create(&p)==FGO_OK);
    condition=nullptr;mutex=nullptr;
    CHECK(fgo_boot_cnd_init(p,&condition,&r)==FGO_OK && fgo_boot_mtx_init(p,2,&mutex,&r)==FGO_OK);
    CHECK(fgo_boot_mtx_lock(p,mutex,&r)==FGO_OK);
    r=123;CHECK(fgo_boot_cnd_wait_for(p,condition,mutex,UINT32_MAX,&r)==FGO_INVALID && r==123);
    // A native condition variable permits WinAPI-internal spurious wakeups
    // (also documented by the installed MSVC condition_variable wait_for).
    // Require a genuine timeout, retaining ownership after every wake; never
    // count success as a timeout. Keep retries bounded even under host load.
    unsigned timeout_attempts=0;fgo_status timeout_status=FGO_OK;
    do {
        timeout_status=fgo_boot_cnd_wait_for(p,condition,mutex,20,&r);++timeout_attempts;
        if(timeout_status==FGO_OK){
            CHECK(r==0);int32_t owns=0;CHECK(fgo_boot_mtx_current_owns(p,mutex,&owns)==FGO_OK && owns==1);
        }
    }while(timeout_status==FGO_OK && timeout_attempts<25);
    if(timeout_status!=FGO_DRIVER_ERROR||r!=2)std::fprintf(stderr,"timed wait status=%u native=%d attempts=%u\n",timeout_status,r,timeout_attempts);
    CHECK(timeout_status==FGO_DRIVER_ERROR && r==2);
    CHECK(fgo_boot_mtx_current_owns(p,mutex,&r)==FGO_OK && r==1);
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK && !stats.operations_active && stats.waits==timeout_attempts);
    good=false;
    std::thread timed_notifier([&]{int32_t n=123;if(fgo_boot_mtx_lock(p,mutex,&n)!=FGO_OK)return;
        bool ok=fgo_boot_cnd_signal(p,condition,&n)==FGO_OK && n==0;
        good=ok && fgo_boot_mtx_unlock(p,mutex,&n)==FGO_OK;});
    const auto timed_result=fgo_boot_cnd_wait_for(p,condition,mutex,5000,&r);
    const auto native_timed_result=r;
    CHECK(fgo_boot_mtx_unlock(p,mutex,&r)==FGO_OK);timed_notifier.join();
    CHECK(timed_result==FGO_OK && native_timed_result==0 && good.load());
    CHECK(fgo_boot_thread_primitives_snapshot(p,&stats)==FGO_OK && !stats.operations_active && stats.waits==timeout_attempts+1 && stats.signals==1);
    CHECK(fgo_boot_thread_primitives_destroy(p)==FGO_OK);
    CHECK(fgo_boot_thread_primitives_destroy(nullptr)==FGO_INVALID);
    std::printf("C17 %s allocation/lifecycle/ownership/wait/contention checks passed; no guest threads started\n",fgo_boot_thread_primitives_owned_provider()?"owned":"MSVC");
    return 0;
}
