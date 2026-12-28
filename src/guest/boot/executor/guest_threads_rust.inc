/* The image's threads and waits in Rust (guest_threads.h). Included by whole_boot.cpp instead of guest_threads.inc. */
static_assert(sizeof(std::atomic<bool>)==1&&sizeof(_Thrd_t)==16,"what guest/threads.rs counts on");
static void thread_joining(void *thread,fgo_boot_worker *control,uint32_t phase,uint32_t status){
    static thread_local struct { fgo_closing_cue cue; bool on,waited; u64 start; } at;
    auto t=(GT*)thread;const u64 handle=(u64)control;
    if(phase==FGO_GUEST_THREAD_JOIN_BEGINS){
        at.on=closing_of_thread(t,handle,at.cue);at.waited=false;
        if(at.on){at.start=fgo_runtime_monotonic_ns();closing_tell(at.cue,FGO_CLOSING_JOINS,0,handle);}
    }else if(at.on&&phase==FGO_GUEST_THREAD_JOIN_ENDS)closing_tell(at.cue,FGO_CLOSING_JOINED,(int)status,handle);
    else if(at.on&&!at.waited&&fgo_runtime_monotonic_ns()-at.start>=UINT64_C(1000000000)){
        at.waited=true;closing_tell(at.cue,FGO_CLOSING_WAITS,(int)status,handle);}
}
template<unsigned Call> static void thread_call(GT *t,cpu_t *s){
    static_assert(Call<FGO_GUEST_THREAD_CALLS,"a call of guest_threads.h");
    const fgo_guest_threads_host host={portable_boot->workers,
        [](void *cpu,void *thread,uint64_t entry,uint64_t argument){return portable_worker_create_guest((GT*)thread,(cpu_t*)cpu,entry,argument,UINT64_C(67108864))->control;},
        [](uint64_t handle,uint8_t **closed)->fgo_boot_worker*{auto w=portable_worker_find(handle);if(!w)return nullptr;*closed=(uint8_t*)&w->closed;return w->control;},
        [](uint32_t in_game){return (!in_game||portable_current_worker||portable_guest_executing)&&(portable_stopping||fgo_runtime_monotonic_ns()>portable_boot->deadline)?1u:0u;},
        thread_joining,
        [](uint64_t handle,uint32_t *closed){if(!portable_file_token(handle))return 0u;*closed=portable_file_close(handle);return 1u;},
        [](uint32_t what,uint64_t handle,uint32_t value)->uint64_t{
            return what==FGO_GUEST_THREAD_SYSTEM_PRIORITY?(u32)SetThreadPriority((HANDLE)handle,(int32_t)value):
                what==FGO_GUEST_THREAD_SYSTEM_PROCESSOR?SetThreadIdealProcessor((HANDLE)handle,value):(u64)(CloseHandle((HANDLE)handle)!=0);},
        [](uint32_t error){SetLastError(error);},owned_runtime?1u:0u,0};
    fgo_guest_threads_stop why={};if(fgo_guest_threads_call(Call,s,t,&host,&why))return;
    if(why.kind==1)portable_worker_operation_unavailable(t,s,why.symbol);
    if(why.kind==2){stop.ret=t->cur_ret;snprintf(stop.symbol,sizeof stop.symbol,"%s",why.symbol);}
    guest_abort(s,why.reason,why.detail);
}
static constexpr adapter portable_thrd_start=thread_call<FGO_GUEST_THREAD_START>,portable_beginthread=thread_call<FGO_GUEST_THREAD_BEGIN>,
    portable_thrd_join=thread_call<FGO_GUEST_THREAD_JOIN>,portable_wait_single=thread_call<FGO_GUEST_THREAD_WAIT>,
    portable_wait_single_ex=thread_call<FGO_GUEST_THREAD_WAIT_EX>,portable_wait_multiple=thread_call<FGO_GUEST_THREAD_WAIT_MANY>,
    portable_thread_priority=thread_call<FGO_GUEST_THREAD_PRIORITY>,portable_thread_ideal_processor=thread_call<FGO_GUEST_THREAD_PROCESSOR>,
    portable_close_handle=thread_call<FGO_GUEST_THREAD_CLOSE>;
