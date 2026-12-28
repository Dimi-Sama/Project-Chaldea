/* The image's mutexes and conditions in Rust (guest_locks.h). Included by whole_boot.cpp instead of guest_locks.inc. */
static void portable_release_in_situ_owned(){if(!fgo_guest_locks_release_mine(owned_runtime?1u:0u))portable_in_situ_release_failed=true;}
static void portable_wake_in_situ(fgo_whole_boot *p){fgo_guest_locks_wake(p->locks.list,owned_runtime?1u:0u);}
static const char *locks_region(const void *object,size_t size,SIZE_T &queried,MEMORY_BASIC_INFORMATION &info){
    if(!object)return "null-object";
    queried=VirtualQuery(object,&info,sizeof info);if(!queried)return "query-failed";
    const uintptr_t offset=(uintptr_t)object-(uintptr_t)info.BaseAddress;
    return info.State!=MEM_COMMIT?"not-committed":(info.Protect!=PAGE_READWRITE&&info.Protect!=PAGE_WRITECOPY)?"not-writable":
        offset>info.RegionSize?"outside-region":size>info.RegionSize-offset?"short-region":nullptr;
}
static const char *locks_unwritable(const void *object,uint32_t size){
#ifndef _WIN32
    if(object&&insitu_recently_verified((uintptr_t)object,size))return nullptr;
#endif
    MEMORY_BASIC_INFORMATION info={};SIZE_T queried=0;const char *reason=locks_region(object,size,queried,info);
#ifndef _WIN32
    if(!reason)insitu_remember((uintptr_t)info.BaseAddress,(uintptr_t)info.BaseAddress+info.RegionSize);
#endif
    return reason;
}
static_assert(sizeof(std::atomic<u64>)==sizeof(uint64_t)&&sizeof(_Mtx_internal_imp_t)==80&&sizeof(_Cnd_internal_imp_t)==72,"what guest/locks.rs counts on");
template<unsigned Call> static void lock_call(GT *t,cpu_t *s){
    static_assert(Call<=FGO_GUEST_LOCK_CND_WAIT,"a call of guest_locks.h");
    const fgo_guest_locks_host host={portable_boot->locks.list,portable_boot->thread_primitives,locks_unwritable,
        []{return portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline?1u:0u;},(uint64_t*)&cnd_wait_slices_returned,
        owned_runtime?1u:0u,cnd_wait_resume()?1u:0u};
    const char *reason=nullptr;
    switch(fgo_guest_locks_call(Call,s,&host,&reason)){
    case FGO_GUEST_LOCK_DONE:return;
    case FGO_GUEST_LOCK_STOPPING:guest_abort(s,"cooperative guest condition stop",t->cur_ret);
    case FGO_GUEST_LOCK_REJECTED:{
        const bool mutex=Call==FGO_GUEST_LOCK_MTX_INIT_IN_SITU||Call==FGO_GUEST_LOCK_MTX_DESTROY_IN_SITU;
        const bool destroy=Call==FGO_GUEST_LOCK_CND_DESTROY_IN_SITU||Call==FGO_GUEST_LOCK_MTX_DESTROY_IN_SITU;
        void *object=(void*)R64(RCX);const size_t size=mutex?sizeof(_Mtx_internal_imp_t):sizeof(_Cnd_internal_imp_t);
        MEMORY_BASIC_INFORMATION info={};SIZE_T queried=0;locks_region(object,size,queried,info);
        portable_in_situ_reject(t,s,mutex?(destroy?"_Mtx_destroy_in_situ":"_Mtx_init_in_situ"):(destroy?"_Cnd_destroy_in_situ":"_Cnd_init_in_situ"),
            reason,object,size,queried,info,mutex&&!destroy?R32(RDX):0);}
    }
    portable_unavailable(t,s);
}
static constexpr adapter portable_cnd_init=lock_call<FGO_GUEST_LOCK_CND_INIT>,portable_cnd_destroy=lock_call<FGO_GUEST_LOCK_CND_DESTROY>,
    portable_mtx_init=lock_call<FGO_GUEST_LOCK_MTX_INIT>,portable_mtx_destroy=lock_call<FGO_GUEST_LOCK_MTX_DESTROY>,
    portable_cnd_in_situ_init=lock_call<FGO_GUEST_LOCK_CND_INIT_IN_SITU>,portable_cnd_in_situ_destroy=lock_call<FGO_GUEST_LOCK_CND_DESTROY_IN_SITU>,
    portable_mtx_in_situ_init=lock_call<FGO_GUEST_LOCK_MTX_INIT_IN_SITU>,portable_mtx_in_situ_destroy=lock_call<FGO_GUEST_LOCK_MTX_DESTROY_IN_SITU>,
    portable_mtx_lock_now=lock_call<FGO_GUEST_LOCK_MTX_LOCK>,portable_mtx_trylock=lock_call<FGO_GUEST_LOCK_MTX_TRYLOCK>,
    portable_mtx_unlock=lock_call<FGO_GUEST_LOCK_MTX_UNLOCK>,portable_mtx_owns=lock_call<FGO_GUEST_LOCK_MTX_OWNS>,
    portable_cnd_signal=lock_call<FGO_GUEST_LOCK_CND_SIGNAL>,portable_cnd_broadcast=lock_call<FGO_GUEST_LOCK_CND_BROADCAST>,
    portable_cnd_wait=lock_call<FGO_GUEST_LOCK_CND_WAIT>;
