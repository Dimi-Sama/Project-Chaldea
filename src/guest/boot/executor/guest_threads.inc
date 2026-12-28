/* The image's threads and waits (see whole_boot.cpp, which includes this without the Rust library; tests/waits_compare.cpp
   compares it with src/runtime-rs/src/guest/threads.rs). */
static void portable_thrd_start(GT *t,cpu_t *s){
    u64 out=R64(RCX);if(!out)guest_abort(s,"_Thrd_start null output",0);
    auto w=portable_worker_create_guest(t,s,R64(RDX),R64(R8_),UINT64_C(67108864));
    fgo_boot_worker_snapshot info={};fgo_boot_worker_snapshot_read(portable_boot->workers,w->control,&info);
    _Thrd_t value={};value._Hnd=(void*)w->control;value._Id=info.host_thread_id;
    if(fgo_boot_memory_write_bytes((void*)out,&value,sizeof value))guest_abort(s,"_Thrd_start output write failed",out);R64(RAX)=0;
}
static void portable_beginthread(GT *t,cpu_t *s){
    /* import_call already popped the return address: stack arg5 is +0x20. */
    u32 flags=M32(R64(RSP)+0x20);u64 id=M64(R64(RSP)+0x28);
    if(R64(RCX)||flags)guest_abort(s,"_beginthreadex security/flags unsupported",flags);
    if(R32(RDX))guest_abort(s,"nondefault guest stack request needs explicit allocation policy",R32(RDX));
    auto w=portable_worker_create_guest(t,s,R64(R8_),R64(R9_),UINT64_C(67108864));
    fgo_boot_worker_snapshot info={};fgo_boot_worker_snapshot_read(portable_boot->workers,w->control,&info);
    if(id)M32(id)=info.host_thread_id;R64(RAX)=(u64)w->control;
}
static void portable_thrd_join(GT *t,cpu_t *s){
    _Thrd_t thr={};if(fgo_boot_memory_read_bytes((void*)R64(RCX),&thr,sizeof thr))guest_abort(s,"_Thrd_join ABI span",0);
    auto w=portable_worker_find((u64)thr._Hnd);if(!w||w->closed)guest_abort(s,"_Thrd_join unknown handle",0);
    fgo_boot_worker_snapshot info={};fgo_status joined;
    fgo_boot_worker_snapshot_read(portable_boot->workers,w->control,&info);
    fgo_closing_cue cue;const bool diagnostic=closing_of_thread(t,(u64)thr._Hnd,cue);
    const u64 diagnostic_start=diagnostic?fgo_runtime_monotonic_ns():0;bool diagnostic_wait=false;
    if(diagnostic)closing_tell(cue,FGO_CLOSING_JOINS,0,(u64)w->control);
    do{if(!info.joined&&(portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline))guest_abort(s,"cooperative _Thrd_join stop",0);
        joined=fgo_boot_worker_join(portable_boot->workers,w->control,100,&info);
        if(joined!=FGO_UNAVAILABLE&&joined!=FGO_OK)guest_abort(s,"_Thrd_join unavailable",0);
        if(diagnostic&&!info.joined&&!diagnostic_wait&&fgo_runtime_monotonic_ns()-diagnostic_start>=UINT64_C(1000000000)){
            diagnostic_wait=true;closing_tell(cue,FGO_CLOSING_WAITS,(int)joined,(u64)w->control);}
    }while(!info.joined);
    if(R64(RDX))M32(R64(RDX))=info.exit_code;w->closed=true;R64(RAX)=0;
    if(diagnostic)closing_tell(cue,FGO_CLOSING_JOINED,(int)joined,(u64)w->control);
}
static void portable_wait_single(GT *,cpu_t *s){
    auto w=portable_worker_find(R64(RCX));
    if(!w){
        uint32_t timeout=R32(RDX);uint64_t until=fgo_runtime_monotonic_ns()+(uint64_t)timeout*1000000;
        do{if(portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline)guest_abort(s,"cooperative native event wait stop",0);
            uint32_t slice=timeout==UINT32_MAX?100:timeout>100?100:timeout;
            if(owned_runtime){R64(RAX)=gsync::wait_one(R64(RCX),slice);if(R64(RAX)==gsync::GS_WAIT_FAILED)SetLastError(ERROR_INVALID_HANDLE);}
            else R64(RAX)=WaitForSingleObject((HANDLE)R64(RCX),slice);
            if(R64(RAX)!=WAIT_TIMEOUT||timeout==0)return;
            if(timeout!=UINT32_MAX){uint64_t now=fgo_runtime_monotonic_ns();if(now>=until)return;timeout=(uint32_t)((until-now+999999)/1000000);}
        }while(1);
    }
    if(w->closed){SetLastError(ERROR_INVALID_HANDLE);R64(RAX)=WAIT_FAILED;return;}
    fgo_boot_worker_snapshot info={};fgo_boot_worker_snapshot_read(portable_boot->workers,w->control,&info);if(info.joined){R64(RAX)=WAIT_OBJECT_0;return;}
    uint32_t requested=R32(RDX);uint64_t until=fgo_runtime_monotonic_ns()+(uint64_t)requested*1000000;
    do{if(portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline)guest_abort(s,"cooperative worker wait stop",0);
        uint32_t slice=requested==UINT32_MAX?100:requested>100?100:requested;
        if(requested!=UINT32_MAX){uint64_t now=fgo_runtime_monotonic_ns();
            uint32_t remaining=now>=until?0:(uint32_t)((until-now+999999)/1000000);
            if(slice>remaining)slice=remaining;}
        fgo_status status=fgo_boot_worker_join(portable_boot->workers,w->control,slice,&info);
        if(info.joined){R64(RAX)=WAIT_OBJECT_0;return;}if(status!=FGO_UNAVAILABLE){R64(RAX)=WAIT_FAILED;return;}
        if(requested!=UINT32_MAX&&fgo_runtime_monotonic_ns()>=until){R64(RAX)=WAIT_TIMEOUT;return;}
    }while(1);
}
static void portable_wait_single_ex(GT *t,cpu_t *s){
    if(portable_worker_find(R64(RCX))){
        if(R32(R8_))portable_worker_operation_unavailable(t,s,"WaitForSingleObjectEx-alertable");
        portable_wait_single(t,s);return; /* Non-alertable wait uses the proved token route. */
    }
    uint32_t timeout=R32(RDX);const BOOL alertable=R32(R8_)!=0;
    uint64_t until=fgo_runtime_monotonic_ns()+(uint64_t)timeout*1000000;
    do{
        if((portable_current_worker||portable_guest_executing)&&
           (portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline))
            guest_abort(s,"cooperative native alertable event wait stop",0);
        uint32_t slice=timeout==UINT32_MAX?100:timeout>100?100:timeout;
        DWORD result,error;
        if(owned_runtime){result=gsync::wait_one(R64(RCX),slice);error=result==gsync::GS_WAIT_FAILED?ERROR_INVALID_HANDLE:0;} /* no APC is ever queued to a guest thread */
        else{result=WaitForSingleObjectEx((HANDLE)R64(RCX),slice,alertable);error=GetLastError();}
        R64(RAX)=result;
        if(result!=WAIT_TIMEOUT||timeout==0){SetLastError(error);return;}
        if(timeout!=UINT32_MAX){uint64_t now=fgo_runtime_monotonic_ns();if(now>=until){SetLastError(error);return;}
            timeout=(uint32_t)((until-now+999999)/1000000);}
    }while(1);
}
static void portable_wait_multiple(GT *t,cpu_t *s){
    const DWORD count=R32(RCX);HANDLE handles[MAXIMUM_WAIT_OBJECTS]={};
    if(!count||count>MAXIMUM_WAIT_OBJECTS){
        stop.ret=t->cur_ret;snprintf(stop.symbol,sizeof stop.symbol,"C08.WaitForMultipleObjects.handle-span");
        guest_abort(s,"multiple wait count/handle-array span unsupported",0);
    }
    for(DWORD i=0;i<count;++i)if(fgo_boot_memory_read_bytes((void*)(R64(RDX)+(u64)i*sizeof(HANDLE)),&handles[i],sizeof(HANDLE))){
        stop.ret=t->cur_ret;snprintf(stop.symbol,sizeof stop.symbol,"C08.WaitForMultipleObjects.handle-span");
        guest_abort(s,"multiple wait handle-array element span unsupported",0);
    }
    for(DWORD i=0;i<count;++i)if(portable_worker_find((u64)handles[i]))
        portable_worker_operation_unavailable(t,s,"WaitForMultipleObjects");
    /* Existing native event path only; the copied bounded array contains no
       live, closed or wrong-kind virtual worker token. */
    uint32_t timeout=R32(R9_);const BOOL wait_all=R32(R8_)!=0;
    uint64_t until=fgo_runtime_monotonic_ns()+(uint64_t)timeout*1000000;
    do{
        if((portable_current_worker||portable_guest_executing)&&
           (portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline))
            guest_abort(s,"cooperative native multiple-event wait stop",0);
        uint32_t slice=timeout==UINT32_MAX?100:timeout>100?100:timeout;
        DWORD result,error;
        if(owned_runtime){uint64_t hs[MAXIMUM_WAIT_OBJECTS];for(DWORD i=0;i<count;++i)hs[i]=(uint64_t)(uintptr_t)handles[i];
            result=gsync::wait_many(count,hs,wait_all!=0,slice);error=result==gsync::GS_WAIT_FAILED?ERROR_INVALID_HANDLE:0;}
        else{result=WaitForMultipleObjects(count,handles,wait_all,slice);error=GetLastError();}
        R64(RAX)=result;
        if(result!=WAIT_TIMEOUT||timeout==0){SetLastError(error);return;}
        if(timeout!=UINT32_MAX){uint64_t now=fgo_runtime_monotonic_ns();if(now>=until){SetLastError(error);return;}
            timeout=(uint32_t)((until-now+999999)/1000000);}
    }while(1);
}
static void portable_thread_priority(GT *t,cpu_t *s){
    if(auto w=portable_worker_find(R64(RCX))){
        if(w->closed){SetLastError(ERROR_INVALID_HANDLE);R64(RAX)=0;return;}
        int32_t result=0;uint32_t error=0;
        fgo_status status=fgo_boot_worker_set_priority(portable_boot->workers,w->control,(int32_t)R32(RDX),&result,&error);
        if(status!=FGO_OK&&status!=FGO_DRIVER_ERROR)portable_worker_operation_unavailable(t,s,"SetThreadPriority");
        SetLastError(error);R64(RAX)=(u32)result;return;
    }
    R64(RAX)=(u32)SetThreadPriority((HANDLE)R64(RCX),(int32_t)R32(RDX));
}
static void portable_thread_ideal_processor(GT *t,cpu_t *s){
    if(auto w=portable_worker_find(R64(RCX))){
        if(w->closed){SetLastError(ERROR_INVALID_HANDLE);R64(RAX)=UINT32_MAX;return;}
        uint32_t previous=UINT32_MAX,error=0;
        fgo_status status=fgo_boot_worker_set_ideal_processor(portable_boot->workers,w->control,R32(RDX),&previous,&error);
        if(status!=FGO_OK&&status!=FGO_DRIVER_ERROR)portable_worker_operation_unavailable(t,s,"SetThreadIdealProcessor");
        SetLastError(error);R64(RAX)=previous;return;
    }
    R64(RAX)=SetThreadIdealProcessor((HANDLE)R64(RCX),R32(RDX));
}
static void portable_close_handle(GT *,cpu_t *s){
    if(portable_file_token(R64(RCX))){R64(RAX)=portable_file_close(R64(RCX));return;}
    if(owned_runtime&&gsync::is_event(R64(RCX))){R64(RAX)=gsync::handle_close(R64(RCX));return;}
    auto w=portable_worker_find(R64(RCX));if(!w){R64(RAX)=CloseHandle((HANDLE)R64(RCX))!=0;return;}
    if(w->closed){R64(RAX)=0;return;}
    fgo_boot_worker_snapshot info={};fgo_boot_worker_snapshot_read(portable_boot->workers,w->control,&info);
    /* Service retains a live native thread independently of the guest handle;
       root joins it before destroying the borrowed CPU/image. */
    w->closed=true;R64(RAX)=1;
}
