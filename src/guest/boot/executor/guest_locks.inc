/* The image's mutexes and conditions (see whole_boot.cpp, which includes this without the Rust library;
   tests/locks_compare.cpp compares it with src/runtime-rs/src/guest/locks.rs). */
static thread_local std::vector<std::pair<void*,unsigned>> portable_in_situ_owned;
static void portable_release_in_situ_owned(){
    /* only the mutexes this thread still holds: an entry whose count reached 0 may name memory the image has freed */
    if(owned_runtime_flag()){for(auto &entry:portable_in_situ_owned)if(entry.second){gsync::mtx_release_all(entry.first);entry.second=0;}portable_in_situ_owned.clear();return;}
    HMODULE h=GetModuleHandleA("msvcp140.dll");auto unlock=h?GetProcAddress(h,"_Mtx_unlock"):nullptr;
    if(unlock)for(auto &entry:portable_in_situ_owned)while(entry.second){
        if(((int(*)(_Mtx_t))unlock)((_Mtx_t)entry.first)){portable_in_situ_release_failed=true;break;}--entry.second;}
    if(!unlock&&!portable_in_situ_owned.empty())portable_in_situ_release_failed=true;
    portable_in_situ_owned.clear();
}
static void portable_cnd_init(GT *t,cpu_t *s) {
    int32_t r=-1;void *object=nullptr;
    fgo_status st=fgo_boot_cnd_init(portable_boot->thread_primitives,&object,&r);
    if(st!=FGO_OK&&st!=FGO_DRIVER_ERROR)portable_unavailable(t,s);
    if(R64(RCX))M64(R64(RCX))=(u64)object;else portable_unavailable(t,s);
    R64(RAX)=(u32)r;
}
static void portable_mtx_init(GT *t,cpu_t *s) {
    int32_t r=-1;void *object=nullptr;
    fgo_status st=fgo_boot_mtx_init(portable_boot->thread_primitives,(int32_t)R32(RDX),&object,&r);
    if(st!=FGO_OK&&st!=FGO_DRIVER_ERROR)portable_unavailable(t,s);
    if(R64(RCX))M64(R64(RCX))=(u64)object;else portable_unavailable(t,s);
    R64(RAX)=(u32)r;
}
static void portable_cnd_destroy(GT *t,cpu_t *s) {if(fgo_boot_cnd_destroy(portable_boot->thread_primitives,(void*)R64(RCX)))portable_unavailable(t,s);}
static void portable_mtx_destroy(GT *t,cpu_t *s) {if(fgo_boot_mtx_destroy(portable_boot->thread_primitives,(void*)R64(RCX)))portable_unavailable(t,s);}
static bool portable_in_situ_known(void *object,uint32_t kind) {
    std::lock_guard<std::mutex> lock(portable_boot->in_situ_guard);
    for(auto &entry:portable_boot->in_situ)if(entry.first==object&&entry.second==kind)return true;
    return false;
}
static void portable_in_situ(GT *t,cpu_t *s,uint32_t kind,bool destroy) {
    void *object=(void*)R64(RCX);
    size_t size=kind==1?sizeof(_Cnd_internal_imp_t):sizeof(_Mtx_internal_imp_t);
    const char *name=kind==1?(destroy?"_Cnd_destroy_in_situ":"_Cnd_init_in_situ"):(destroy?"_Mtx_destroy_in_situ":"_Mtx_init_in_situ");
    const uint32_t type=kind==2&&!destroy?R32(RDX):0;
    MEMORY_BASIC_INFORMATION info={};
    SIZE_T queried=0;const char *rejection=nullptr;
#ifndef _WIN32
    const bool verified=object&&insitu_recently_verified((uintptr_t)object,size);
#else
    const bool verified=false;
#endif
    if(!verified){
        queried=object?VirtualQuery(object,&info,sizeof info):0;
        const uintptr_t offset=(uintptr_t)object-(uintptr_t)info.BaseAddress;
        rejection=!object?"null-object":!queried?"query-failed":info.State!=MEM_COMMIT?"not-committed":
            (info.Protect!=PAGE_READWRITE&&info.Protect!=PAGE_WRITECOPY)?"not-writable":
            offset>info.RegionSize?"outside-region":size>info.RegionSize-offset?"short-region":nullptr;
#ifndef _WIN32
        if(!rejection)insitu_remember((uintptr_t)info.BaseAddress,(uintptr_t)info.BaseAddress+info.RegionSize);
#endif
    }
    if(rejection)portable_in_situ_reject(t,s,name,rejection,object,size,queried,info,type);
    /* a later rejection reports the authoritative mapping as well */
    auto fresh=[&]{if(!queried&&object)queried=VirtualQuery(object,&info,sizeof info);};
    if(destroy&&!portable_in_situ_known(object,kind)){fresh();portable_in_situ_reject(t,s,name,"unknown-object",object,size,queried,info,type);}
    if(!destroy){
        if(portable_in_situ_known(object,1)||portable_in_situ_known(object,2))
            {fresh();portable_in_situ_reject(t,s,name,"already-in-situ",object,size,queried,info,type);}
        if(fgo_boot_thread_primitives_owns(portable_boot->thread_primitives,object,1)||fgo_boot_thread_primitives_owns(portable_boot->thread_primitives,object,2))
            {fresh();portable_in_situ_reject(t,s,name,"already-dynamic",object,size,queried,info,type);}
    }
    if(owned_runtime){
        if(kind==2&&!destroy)gsync::mtx_init_in_situ(object,(int)R32(RDX));
        else if(kind==2)gsync::mtx_destroy_in_situ(object);
        else if(!destroy)gsync::cnd_init_in_situ(object);
        else gsync::cnd_destroy_in_situ(object);
    } else {
    HMODULE h=GetModuleHandleA("msvcp140.dll");auto fn=h?GetProcAddress(h,name):nullptr;
    if(!fn){fresh();portable_in_situ_reject(t,s,name,"native-export-unavailable",object,size,queried,info,type);}
    if(kind==2&&!destroy)((void(*)(_Mtx_t,int))fn)((_Mtx_t)object,(int)R32(RDX));
    else if(kind==2)((void(*)(_Mtx_t))fn)((_Mtx_t)object);
    else ((void(*)(_Cnd_t))fn)((_Cnd_t)object);
    }
    {std::lock_guard<std::mutex> lock(portable_boot->in_situ_guard);
    if(!destroy)portable_boot->in_situ.push_back({object,kind});
    else for(auto i=portable_boot->in_situ.begin();i!=portable_boot->in_situ.end();++i)if(i->first==object){portable_boot->in_situ.erase(i);break;}}
}
static void portable_mtx_in_situ_init(GT *t,cpu_t *s){portable_in_situ(t,s,2,false);}
static void portable_mtx_in_situ_destroy(GT *t,cpu_t *s){portable_in_situ(t,s,2,true);}
static void portable_cnd_in_situ_init(GT *t,cpu_t *s){portable_in_situ(t,s,1,false);}
static void portable_cnd_in_situ_destroy(GT *t,cpu_t *s){portable_in_situ(t,s,1,true);}
/* Existing BOOT-R1 in-situ objects still use the exact native MSVCP path.
   Only registry-created dynamic objects acquire the new ownership accounting. */
static void portable_sync(GT *t,cpu_t *s,const char *name,uint32_t kind,
    fgo_status (*operation)(fgo_boot_thread_primitives*,void*,int32_t*)) {
    void *object=(void*)R64(RCX);int32_t r=-1;
    if(fgo_boot_thread_primitives_owns(portable_boot->thread_primitives,object,kind)) {
        fgo_status st=operation(portable_boot->thread_primitives,object,&r);
        if(st!=FGO_OK&&st!=FGO_DRIVER_ERROR)portable_unavailable(t,s);R64(RAX)=(u32)r;
    } else {
        if(!portable_in_situ_known(object,kind))portable_unavailable(t,s);
        int32_t result;
        if(owned_runtime){
            if(!strcmp(name,"_Mtx_lock"))result=gsync::mtx_lock(object);else if(!strcmp(name,"_Mtx_trylock"))result=gsync::mtx_trylock(object);
            else if(!strcmp(name,"_Mtx_unlock"))result=gsync::mtx_unlock(object);else if(!strcmp(name,"_Mtx_current_owns"))result=gsync::mtx_current_owns(object);
            else if(!strcmp(name,"_Cnd_signal"))result=gsync::cnd_signal(object);else if(!strcmp(name,"_Cnd_broadcast"))result=gsync::cnd_broadcast(object);
            else {portable_unavailable(t,s);return;}
            R64(RAX)=(u32)result;
            if(!strcmp(name,"_Mtx_current_owns"))return; /* a query, not an ownership change */
        } else {
        HMODULE h=GetModuleHandleA("msvcp140.dll");auto fn=h?GetProcAddress(h,name):nullptr;
        if(!fn)portable_unavailable(t,s);result=((int32_t(*)(void*))fn)(object);R64(RAX)=(u32)result;
        }
        if(!result&&kind==2){
            bool found=false;for(auto &entry:portable_in_situ_owned)if(entry.first==object){found=true;
                if(!strcmp(name,"_Mtx_unlock")){if(entry.second)--entry.second;}
                else if(!strcmp(name,"_Mtx_lock")||!strcmp(name,"_Mtx_trylock"))++entry.second;break;}
            if(!found&&(!strcmp(name,"_Mtx_lock")||!strcmp(name,"_Mtx_trylock")))portable_in_situ_owned.push_back({object,1});
        }
    }
}
static void portable_mtx_lock_now(GT *t,cpu_t *s){portable_sync(t,s,"_Mtx_lock",2,fgo_boot_mtx_lock);}
static void portable_mtx_trylock(GT *t,cpu_t *s){portable_sync(t,s,"_Mtx_trylock",2,fgo_boot_mtx_trylock);}
static void portable_mtx_unlock(GT *t,cpu_t *s){portable_sync(t,s,"_Mtx_unlock",2,fgo_boot_mtx_unlock);}
static void portable_mtx_owns(GT *t,cpu_t *s){portable_sync(t,s,"_Mtx_current_owns",2,fgo_boot_mtx_current_owns);}
static void portable_cnd_signal(GT *t,cpu_t *s){portable_sync(t,s,"_Cnd_signal",1,fgo_boot_cnd_signal);}
static void portable_cnd_broadcast(GT *t,cpu_t *s){portable_sync(t,s,"_Cnd_broadcast",1,fgo_boot_cnd_broadcast);}
static void portable_cnd_wait(GT *t,cpu_t *s) {
    /* A new wait requires matching dynamic ownership of both objects. The old
       independently supplied in-situ pair retains the pinned native path. */
    void *c=(void*)R64(RCX),*m=(void*)R64(RDX);int32_t r=-1;
    const bool resume=cnd_wait_resume();
    auto slice_done=[&]{if(r!=2||!resume)return r!=2;cnd_wait_slices_returned.fetch_add(1,std::memory_order_relaxed);r=0;return true;};
    uint32_t co=fgo_boot_thread_primitives_owns(portable_boot->thread_primitives,c,1),mo=fgo_boot_thread_primitives_owns(portable_boot->thread_primitives,m,2);
    if(co||mo){if(!co||!mo)portable_unavailable(t,s);
        do{if(portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline)guest_abort(s,"cooperative guest condition stop",t->cur_ret);
            fgo_status st=fgo_boot_cnd_wait_for(portable_boot->thread_primitives,c,m,100,&r);if(st!=FGO_OK&&st!=FGO_DRIVER_ERROR)portable_unavailable(t,s);
        }while(!slice_done());
    }
    else if(owned_runtime){if(!portable_in_situ_known(c,1)||!portable_in_situ_known(m,2))portable_unavailable(t,s);
        do{if(portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline)guest_abort(s,"cooperative guest condition stop",t->cur_ret);
            r=gsync::cnd_wait_for(c,m,100);
        }while(!slice_done());
    }
    else {if(!portable_in_situ_known(c,1)||!portable_in_situ_known(m,2))portable_unavailable(t,s);HMODULE h=GetModuleHandleA("msvcp140.dll");auto fn=h?GetProcAddress(h,"_Cnd_timedwait"):nullptr;auto get=h?GetProcAddress(h,"xtime_get"):nullptr;if(!fn||!get)portable_unavailable(t,s);
        do{if(portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline)guest_abort(s,"cooperative guest condition stop",t->cur_ret);
            _timespec64 when={};if(((int(*)(_timespec64*,int))get)(&when,1)!=1)portable_unavailable(t,s);when.tv_nsec+=100000000;if(when.tv_nsec>=1000000000){++when.tv_sec;when.tv_nsec-=1000000000;}
            r=((int32_t(*)(_Cnd_t,_Mtx_t,const _timespec64*))fn)((_Cnd_t)c,(_Mtx_t)m,&when);
        }while(!slice_done());
    }
    R64(RAX)=(u32)r;
}
/* the end of a stopped run: whoever waits on a condition of the image wakes up */
static void portable_wake_in_situ(fgo_whole_boot *p){
    {std::lock_guard<std::mutex> lock(p->in_situ_guard);
        if(owned_runtime){for(auto &entry:p->in_situ)if(entry.second==1&&gsync::cnd_is_owned(entry.first))gsync::cnd_broadcast(entry.first);}
        else{HMODULE h=GetModuleHandleA("msvcp140.dll");auto fn=h?GetProcAddress(h,"_Cnd_broadcast"):nullptr;
        if(fn)for(auto &entry:p->in_situ)if(entry.second==1)((int(*)(_Cnd_t))fn)((_Cnd_t)entry.first);}}
}
