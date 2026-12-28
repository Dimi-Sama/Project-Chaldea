#include "thread_primitives.h"
#include "executor/guest_sync.h"
#include <cstdlib>
#include <new>
#include <mutex>
#include <climits>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xthreads.h>
#include <xtimec.h>
/* Exact legacy declarations from installed MSVC14.44.35207 CRT sources:
   crt/src/stl/cond.cpp:24,38 and mutex.cpp:53,69. These ABI-preserved exports
   are no longer declared in xthreads.h. Types/conventions come from that SDK;
   no opaque object fields are copied or reconstructed here. */
extern "C" {
_CRTIMP2_PURE _Thrd_result __cdecl _Cnd_init(_Cnd_t*) noexcept;
_CRTIMP2_PURE void __cdecl _Cnd_destroy(_Cnd_t) noexcept;
_CRTIMP2_PURE _Thrd_result __cdecl _Mtx_init(_Mtx_t*,int) noexcept;
_CRTIMP2_PURE void __cdecl _Mtx_destroy(_Mtx_t) noexcept;
/* cond.cpp64 and xtime.cpp81 preserve these legacy exports; time.h supplies
   the actual host _timespec64 fields and TIME_UTC, not a guest ABI structure. */
_CRTIMP2_PURE _Thrd_result __cdecl _Cnd_timedwait(_Cnd_t,_Mtx_t,const _timespec64*) noexcept;
_CRTIMP2_PURE int __cdecl xtime_get(_timespec64*,int) noexcept;
}
#endif
/* Two providers of the objects: the system's msvcp140 (Windows, the historical default) and the owned implementation of
   executor/guest_sync.h (every other host; Windows when the executor runs its owned runtime). Both give the same
   _Thrd_result values; the registry and its accounting are shared. */
static bool owned_provider =
#ifdef _WIN32
    false;
#else
    true;
#endif
extern "C" void fgo_boot_thread_primitives_select_owned(int owned) {
#ifdef _WIN32
    owned_provider = owned != 0;
#else
    (void)owned;
#endif
}
extern "C" int fgo_boot_thread_primitives_owned_provider(void) { return owned_provider; }
enum { R_SUCCESS=0,R_NOMEM=1,R_TIMEDOUT=2,R_BUSY=3,R_ERROR=4 };
enum { M_PLAIN=1,M_TRY=2,M_TIMED=4,M_RECURSIVE=0x100 };
static int p_cnd_init(void **out) {
    if(owned_provider){void *c=calloc(1,gsync::CND_BYTES);if(!c)return R_NOMEM;gsync::cnd_init_in_situ(c);*out=c;return R_SUCCESS;}
#ifdef _WIN32
    _Cnd_t c=nullptr;int r=static_cast<int>(_Cnd_init(&c));*out=c;return r;
#else
    return R_ERROR;
#endif
}
static int p_mtx_init(void **out,int type) {
    if(owned_provider){void *m=calloc(1,gsync::MTX_BYTES);if(!m)return R_NOMEM;gsync::mtx_init_in_situ(m,type);*out=m;return R_SUCCESS;}
#ifdef _WIN32
    _Mtx_t m=nullptr;int r=static_cast<int>(_Mtx_init(&m,type));*out=m;return r;
#else
    return R_ERROR;
#endif
}
static void p_cnd_destroy(void *c){
    if(owned_provider){gsync::cnd_destroy_in_situ(c);free(c);return;}
#ifdef _WIN32
    _Cnd_destroy(static_cast<_Cnd_t>(c));
#endif
}
static void p_mtx_destroy(void *m){
    if(owned_provider){gsync::mtx_destroy_in_situ(m);free(m);return;}
#ifdef _WIN32
    _Mtx_destroy(static_cast<_Mtx_t>(m));
#endif
}
static int p_mtx_lock(void *m){
    if(owned_provider)return gsync::mtx_lock(m);
#ifdef _WIN32
    return static_cast<int>(_Mtx_lock(static_cast<_Mtx_t>(m)));
#else
    return R_ERROR;
#endif
}
static int p_mtx_trylock(void *m){
    if(owned_provider)return gsync::mtx_trylock(m);
#ifdef _WIN32
    return static_cast<int>(_Mtx_trylock(static_cast<_Mtx_t>(m)));
#else
    return R_ERROR;
#endif
}
static int p_mtx_unlock(void *m){
    if(owned_provider)return gsync::mtx_unlock(m);
#ifdef _WIN32
    return static_cast<int>(_Mtx_unlock(static_cast<_Mtx_t>(m)));
#else
    return R_ERROR;
#endif
}
static int p_mtx_current_owns(void *m){
    if(owned_provider)return gsync::mtx_current_owns(m);
#ifdef _WIN32
    return _Mtx_current_owns(static_cast<_Mtx_t>(m));
#else
    return 0;
#endif
}
static int p_cnd_wait(void *c,void *m){
    if(owned_provider)return gsync::cnd_wait(c,m);
#ifdef _WIN32
    return static_cast<int>(_Cnd_wait(static_cast<_Cnd_t>(c),static_cast<_Mtx_t>(m)));
#else
    return R_ERROR;
#endif
}
/* a wait bounded by milliseconds from now: R_TIMEDOUT when it ran out (the mutex is held again either way) */
static int p_cnd_wait_for(void *c,void *m,uint32_t milliseconds){
    if(owned_provider)return gsync::cnd_wait_for(c,m,milliseconds);
#ifdef _WIN32
    _timespec64 deadline={};
    if(xtime_get(&deadline,TIME_UTC)!=TIME_UTC || deadline.tv_nsec<0 || deadline.tv_nsec>=1000000000L)return -1;
    const long nanoseconds=deadline.tv_nsec+static_cast<long>(milliseconds%1000)*1000000L;
    const auto seconds=static_cast<__time64_t>(milliseconds/1000)+nanoseconds/1000000000L;
    if(deadline.tv_sec>LLONG_MAX-seconds)return -1;
    deadline.tv_sec+=seconds;deadline.tv_nsec=nanoseconds%1000000000L;
    return static_cast<int>(_Cnd_timedwait(static_cast<_Cnd_t>(c),static_cast<_Mtx_t>(m),&deadline));
#else
    return R_ERROR;
#endif
}
static int p_cnd_notify(void *c,bool all){
    if(owned_provider)return all?gsync::cnd_broadcast(c):gsync::cnd_signal(c);
#ifdef _WIN32
    return static_cast<int>(all?_Cnd_broadcast(static_cast<_Cnd_t>(c)):_Cnd_signal(static_cast<_Cnd_t>(c)));
#else
    return R_ERROR;
#endif
}

enum { CND=1,MTX=2 };
struct Entry { void *object=nullptr; unsigned kind=0,active=0,depth=0,type=0; uint32_t owner=0; };
struct fgo_boot_thread_primitives {
    std::mutex guard;
    uint32_t owner=0;
    Entry entries[FGO_BOOT_THREAD_PRIMITIVES_CAPACITY];
    uint64_t allocated=0,released=0,waits=0,signals=0,broadcasts=0;
};
static uint32_t tid() { return gsync::thread_id(); }
static bool provider_available() {
#ifdef _WIN32
    return true;
#else
    return owned_provider;
#endif
}
static Entry *find(fgo_boot_thread_primitives *p,void *obj,unsigned kind) {
    if(!obj)return nullptr;
    for(auto &e:p->entries)if(e.object==obj&&e.kind==kind)return &e;
    return nullptr;
}
static Entry *free_slot(fgo_boot_thread_primitives *p) {for(auto &e:p->entries)if(!e.object)return &e;return nullptr;}
static fgo_status status(int r) {return r==R_SUCCESS?FGO_OK:FGO_DRIVER_ERROR;}
extern "C" fgo_status fgo_boot_thread_primitives_create(fgo_boot_thread_primitives **out) {
    if(!out)return FGO_INVALID;
    if(!provider_available())return FGO_UNAVAILABLE;
    void *bytes=calloc(1,sizeof(fgo_boot_thread_primitives));if(!bytes)return FGO_UNAVAILABLE;
    auto p=new(bytes) fgo_boot_thread_primitives;p->owner=tid();*out=p;return FGO_OK;
}
extern "C" fgo_status fgo_boot_thread_primitives_destroy(fgo_boot_thread_primitives *p) {
    if(!p)return FGO_INVALID;
    if(p->owner!=tid())return FGO_INVALID;
    {
        std::lock_guard<std::mutex> lock(p->guard);
        for(auto &e:p->entries)if(e.active||(e.depth&&e.owner!=tid()))return FGO_UNAVAILABLE;
        for(auto &e:p->entries)if(e.object) {
            if(e.kind==MTX) {
                while(e.depth) {if(p_mtx_unlock(e.object)!=R_SUCCESS)return FGO_DRIVER_ERROR;--e.depth;}
                p_mtx_destroy(e.object);
            } else p_cnd_destroy(e.object);
            e=Entry{};++p->released;
        }
    }
    p->~fgo_boot_thread_primitives();free(p);return FGO_OK;
}
/* guard held: releasing a mutex may wake a waiter, whose ledger update
   waits for guard. Never overwrite foreign ownership or destroy an object. */
static fgo_status release_current_locked(fgo_boot_thread_primitives *p) {
    fgo_status outcome=FGO_OK;const auto caller=tid();
    for(auto &e:p->entries)if(e.kind==MTX && e.object && e.depth && e.owner==caller) {
        while(e.depth) {
            if(!p_mtx_current_owns(e.object)){outcome=FGO_DRIVER_ERROR;break;}
            if(p_mtx_unlock(e.object)!=R_SUCCESS){outcome=FGO_DRIVER_ERROR;break;}
            --e.depth;
        }
        if(!e.depth)e.owner=0;
    }
    return outcome;
}
extern "C" fgo_status fgo_boot_thread_primitives_release_current_locks(fgo_boot_thread_primitives *p) {
    if(!p)return FGO_INVALID;
    try {std::lock_guard<std::mutex> lock(p->guard);return release_current_locked(p);}
    catch(...){return FGO_DRIVER_ERROR;}
}
extern "C" fgo_status fgo_boot_thread_primitives_prepare_stop(fgo_boot_thread_primitives *p) {
    if(!p)return FGO_INVALID;
    if(p->owner!=tid())return FGO_INVALID;
    try {
        std::lock_guard<std::mutex> lock(p->guard);
        auto outcome=release_current_locked(p);
        for(auto &e:p->entries)if(e.kind==CND && e.object) {
            if(p_cnd_notify(e.object,true)==R_SUCCESS)++p->broadcasts;
            else outcome=FGO_DRIVER_ERROR;
        }
        return outcome;
    } catch(...){return FGO_DRIVER_ERROR;}
}
extern "C" fgo_status fgo_boot_thread_primitives_snapshot(fgo_boot_thread_primitives *p,fgo_boot_thread_primitives_stats *out) {
    if(!p||!out)return FGO_INVALID;
    std::lock_guard<std::mutex> lock(p->guard);
    fgo_boot_thread_primitives_stats s={};s.version=1;s.allocated=p->allocated;s.released=p->released;
    s.waits=p->waits;s.signals=p->signals;s.broadcasts=p->broadcasts;
    for(auto &e:p->entries){if(e.kind==CND)++s.conditions_live;if(e.kind==MTX)++s.mutexes_live;s.operations_active+=e.active;}
    *out=s;return FGO_OK;
}
extern "C" uint32_t fgo_boot_thread_primitives_owns(fgo_boot_thread_primitives *p,const void *object,uint32_t kind) {
    if(!p||!object||(kind!=CND&&kind!=MTX))return 0;
    std::lock_guard<std::mutex> lock(p->guard);
    for(const auto &e:p->entries)if(e.object==object&&e.kind==kind)return 1;
    return 0;
}
static fgo_status initialize(fgo_boot_thread_primitives *p,unsigned kind,int32_t type,void **out,int32_t *native) {
    if(!p||!out||!native)return FGO_INVALID;
    std::lock_guard<std::mutex> lock(p->guard);
    for(auto &e:p->entries)if(e.object&&e.object==*out)return FGO_INVALID;
    if(kind==MTX){int base=type&~M_RECURSIVE;if(base!=M_PLAIN&&base!=M_TRY&&base!=M_TIMED&&base!=(M_TRY|M_TIMED)){*native=R_ERROR;return FGO_UNAVAILABLE;}}
    Entry *e=free_slot(p);if(!e){*native=R_NOMEM;return FGO_UNAVAILABLE;}
    void *object=nullptr;
    const int r=kind==CND?p_cnd_init(&object):p_mtx_init(&object,type);
    *native=r;*out=object;
    if(r!=R_SUCCESS)return status(r);
    if(!object)return FGO_DRIVER_ERROR;
    *e=Entry{object,kind,0,0,static_cast<unsigned>(type),0};++p->allocated;return FGO_OK;
}
extern "C" fgo_status fgo_boot_cnd_init(fgo_boot_thread_primitives *p,void **out,int32_t *r){return initialize(p,CND,0,out,r);}
extern "C" fgo_status fgo_boot_mtx_init(fgo_boot_thread_primitives *p,int32_t type,void **out,int32_t *r){return initialize(p,MTX,type,out,r);}
static fgo_status remove_object(fgo_boot_thread_primitives *p,void *object,unsigned kind){
    if(!p)return FGO_INVALID;
    std::lock_guard<std::mutex> lock(p->guard);Entry *e=find(p,object,kind);if(!e)return FGO_INVALID;
    if(e->active||e->depth)return FGO_UNAVAILABLE;
    if(kind==CND)p_cnd_destroy(object);else p_mtx_destroy(object);
    *e=Entry{};++p->released;return FGO_OK;
}
extern "C" fgo_status fgo_boot_cnd_destroy(fgo_boot_thread_primitives *p,void *o){return remove_object(p,o,CND);}
extern "C" fgo_status fgo_boot_mtx_destroy(fgo_boot_thread_primitives *p,void *o){return remove_object(p,o,MTX);}
static fgo_status lock_object(fgo_boot_thread_primitives *p,void *o,int32_t *native,bool attempt){
    if(!p||!native)return FGO_INVALID;
    Entry *e;
    {std::lock_guard<std::mutex> lock(p->guard);e=find(p,o,MTX);if(!e)return FGO_INVALID;
        if(e->active==UINT_MAX||e->depth==UINT_MAX)return FGO_UNAVAILABLE;
        if(attempt&&!(e->type&(M_TRY|M_TIMED))){*native=R_ERROR;return FGO_UNAVAILABLE;}
        ++e->active;}
    const int r=attempt?p_mtx_trylock(o):p_mtx_lock(o);
    {std::lock_guard<std::mutex> lock(p->guard);--e->active;if(r==R_SUCCESS){++e->depth;e->owner=tid();}}
    *native=r;return status(r);
}
extern "C" fgo_status fgo_boot_mtx_lock(fgo_boot_thread_primitives *p,void *o,int32_t *r){return lock_object(p,o,r,false);}
extern "C" fgo_status fgo_boot_mtx_trylock(fgo_boot_thread_primitives *p,void *o,int32_t *r){return lock_object(p,o,r,true);}
extern "C" fgo_status fgo_boot_mtx_unlock(fgo_boot_thread_primitives *p,void *o,int32_t *native){
    if(!p||!native)return FGO_INVALID;
    std::lock_guard<std::mutex> lock(p->guard);Entry *e=find(p,o,MTX);if(!e||!e->depth||e->owner!=tid())return FGO_INVALID;
    const int r=p_mtx_unlock(o);if(r==R_SUCCESS){if(!--e->depth)e->owner=0;}
    *native=r;return status(r);
}
extern "C" fgo_status fgo_boot_mtx_current_owns(fgo_boot_thread_primitives *p,void *o,int32_t *native){
    if(!p||!native)return FGO_INVALID;
    std::lock_guard<std::mutex> lock(p->guard);if(!find(p,o,MTX))return FGO_INVALID;
    *native=p_mtx_current_owns(o);return FGO_OK;
}
static fgo_status wait_object(fgo_boot_thread_primitives *p,void *c,void *m,uint32_t milliseconds,bool timed,int32_t *native){
    if(!p||!native)return FGO_INVALID;
    Entry *ce,*me;
    if(timed && milliseconds>static_cast<uint32_t>(INT_MAX-1))return FGO_INVALID;
    {std::lock_guard<std::mutex> lock(p->guard);ce=find(p,c,CND);me=find(p,m,MTX);
        if(!ce||!me||me->depth!=1||me->owner!=tid())return FGO_INVALID;
        if(ce->active==UINT_MAX||me->active==UINT_MAX)return FGO_UNAVAILABLE;
        ++ce->active;++me->active;me->depth=0;me->owner=0;++p->waits;}
    const int r=timed?p_cnd_wait_for(c,m,milliseconds):p_cnd_wait(c,m);
    {std::lock_guard<std::mutex> lock(p->guard);--ce->active;--me->active;me->depth=1;me->owner=tid();}
    if(r<0){*native=R_ERROR;return FGO_DRIVER_ERROR;}
    *native=r;return status(r);
}
extern "C" fgo_status fgo_boot_cnd_wait(fgo_boot_thread_primitives *p,void *c,void *m,int32_t *r){return wait_object(p,c,m,0,false,r);}
extern "C" fgo_status fgo_boot_cnd_wait_for(fgo_boot_thread_primitives *p,void *c,void *m,uint32_t milliseconds,int32_t *r){return wait_object(p,c,m,milliseconds,true,r);}
static fgo_status notify(fgo_boot_thread_primitives *p,void *c,int32_t *native,bool all){
    if(!p||!native)return FGO_INVALID;
    std::lock_guard<std::mutex> lock(p->guard);if(!find(p,c,CND))return FGO_INVALID;
    const int r=p_cnd_notify(c,all);
    if(r==R_SUCCESS){if(all)++p->broadcasts;else ++p->signals;}
    *native=r;return status(r);
}
extern "C" fgo_status fgo_boot_cnd_signal(fgo_boot_thread_primitives *p,void *c,int32_t *r){return notify(p,c,r,false);}
extern "C" fgo_status fgo_boot_cnd_broadcast(fgo_boot_thread_primitives *p,void *c,int32_t *r){return notify(p,c,r,true);}
