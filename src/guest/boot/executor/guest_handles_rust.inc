/* The image's Win32 file handles, global blocks and sort in Rust (guest_handles.h). Included by whole_boot.cpp instead of
   guest_handles.inc. */
template<unsigned Call> static void handle_call(GT *t,cpu_t *s){
    static_assert(Call<FGO_GUEST_HANDLE_CALLS,"a call of guest_handles.h");
    const u64 flags=R64(RCX);
    const fgo_guest_handles_host host={portable_boot->handles.list,portable_boot->desc.files,
        [](void *m,uint32_t take){if(take)((std::mutex*)m)->lock();else ((std::mutex*)m)->unlock();},&portable_boot->file_guard,
        [](void *thread,const char *text){blogf("%s (from %llx)",text,rva_or(((GT*)thread)->cur_ret));},
        [](uint32_t error){SetLastError(error);},[](uint64_t event){return guest_event_set(event)?1u:0u;},
        [](void *cpu,void *thread,uint64_t function,uint64_t a,uint64_t b){
            const u64 ret=((GT*)thread)->cur_ret;u64 r=0;
            if(geh_callback((cpu_t*)cpu,ret,function,a,b,0,0,&r)){snprintf(stop.symbol,sizeof stop.symbol,"qsort");stop.ret=ret;guest_abort((cpu_t*)cpu,"guest comparator threw across qsort",0);}
            return (int32_t)r;}};
    switch(fgo_guest_handles_call(Call,s,t,&host)){
    case FGO_GUEST_HANDLE_DONE:return;
    case FGO_GUEST_HANDLE_OTHER_OPEN:portable_file_stop(t,s,"C18 file open other than read-only existing is not served yet");
    case FGO_GUEST_HANDLE_UNKNOWN:portable_file_stop(t,s,"C18 ReadFile on a handle the file backend did not open");
    case FGO_GUEST_HANDLE_NO_EVENT:portable_file_stop(t,s,"C18 completion event of a positioned read is not a live event");
    case FGO_GUEST_HANDLE_NO_MEMORY_THERE:portable_memory_failure(s,"file read target span unavailable",0);
    case FGO_GUEST_HANDLE_MOVEABLE:snprintf(stop.symbol,sizeof stop.symbol,"KERNEL32.dll!GlobalAlloc");stop.ret=t->cur_ret;guest_abort(s,"moveable or discardable global block is not served",(u32)flags);
    case FGO_GUEST_HANDLE_BAD_SORT:snprintf(stop.symbol,sizeof stop.symbol,"qsort");stop.ret=t->cur_ret;guest_abort(s,"qsort arguments outside the served contract",0);
    }
    portable_unavailable(t,s);
}
static constexpr adapter portable_create_file_a=handle_call<FGO_GUEST_HANDLE_OPEN>,portable_read_file=handle_call<FGO_GUEST_HANDLE_READ>,
    portable_get_overlapped_result=handle_call<FGO_GUEST_HANDLE_RESULT>,portable_get_file_size_ex=handle_call<FGO_GUEST_HANDLE_SIZE_EX>,
    portable_get_file_size=handle_call<FGO_GUEST_HANDLE_SIZE>,portable_set_file_pointer_ex=handle_call<FGO_GUEST_HANDLE_SEEK>,
    portable_global_alloc=handle_call<FGO_GUEST_HANDLE_GLOBAL_ALLOC>,portable_global_free=handle_call<FGO_GUEST_HANDLE_GLOBAL_FREE>,
    portable_global_size=handle_call<FGO_GUEST_HANDLE_GLOBAL_SIZE>,portable_qsort=handle_call<FGO_GUEST_HANDLE_SORT>;
static bool portable_file_token(u64 handle){return fgo_guest_handles_token(handle)!=0;}
static bool portable_file_close(u64 handle){std::lock_guard<std::mutex> lock(portable_boot->file_guard);return fgo_guest_handles_close(portable_boot->handles.list,handle)!=0;}
static void portable_files_end(fgo_whole_boot *p){std::lock_guard<std::mutex> lock(p->file_guard);fgo_guest_handles_destroy(p->handles.list);p->handles.list=nullptr;}
