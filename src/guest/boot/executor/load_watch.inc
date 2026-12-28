/* ---- load watch (diagnostic) ----------------------------------
   Intermittent loading stalls (the start-up "Initializing data" screen that never ends; section 16.8) leave the main loop
   running while the data task waits for a dependency that never completes. This watch finds out which one, at no cost to a
   healthy session: a host thread wakes every 250 ms and reads, without stopping anything,
     - the start-up data task's state (TaskDataInit, object at 0x141c7bd08, state at +0x110; 12 = finished);
     - the main loop pass counter (entries of 0x279f50).
   When the task's state has not changed for FGO_LOAD_WATCH_SECONDS (default 40 s; a healthy state 9 lasts 7-15 s) it writes
   one report to <session>/load-watch.txt (and a summary line to the trace):
     - each loading predicate the task polls (src/native/diagnostics/load_watch.cpp, probe mode): calls, calls in the last
       5 s, and its last answer;
     - every guest thread: the import call it is inside right now (or none: it runs guest code), that call's first
       argument and the caller, its import-call and function-entry counts and how much they moved in the last 5 s
       (a thread blocked in a wait does not move; a spinning one does), the innermost watched frames;
     - the owned runtime's kernel events (signalled, waiters) and every in-situ mutex that is held / condition with a waiter.
   FGO_LOAD_WATCH_DUMP_AT=<s>[,<s>...] also writes a report at those session times (healthy reference runs).
   FGO_LOAD_WATCH=0 turns the watch off. Read-only: no guest state is written, no wait is shortened or skipped.
   The predicate probes are start-up functions: once the task reaches state 12 they are moved back to the plain entry path. */
extern "C" std::size_t fgo_load_watch_bindings(const std::uint32_t **rvas, const char *const **names);
#define LOAD_WATCH_TASK_GLOBAL 0x1c7bd08u
struct LoadWatchThreadSample { GT *t; u64 seq, enters; };
struct LoadWatch {
    std::atomic<bool> done{false};
    std::thread thread;
    FILE *out=nullptr;
    u64 start_ns=0;
    double stall_seconds=40.0;
    std::vector<double> dump_at;
    unsigned reports=0;
    /* five-second history (20 samples) of per-thread counters and predicate calls, for "moved in the last 5 s" */
    std::vector<std::vector<LoadWatchThreadSample>> thread_history;
    std::vector<std::vector<u64>> predicate_history;
};
static LoadWatch *load_watch;
/* a guest word read from this host thread, only where the mapping is committed and readable (the report may look at freed
   or never-written memory) */
static bool lw_read(u64 address,void *out,uint32_t bytes){
    MEMORY_BASIC_INFORMATION region={};
    if(!address||!VirtualQuery((void*)address,&region,sizeof region)||region.State!=MEM_COMMIT||(region.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    if((u64)region.BaseAddress+region.RegionSize<address+bytes)return false;
    return !fgo_boot_memory_read_bytes((void*)address,out,bytes);
}
/* The game's counting semaphore (wait: 0x2683a0 / 0x2c6d10, post: 0x267350): count, spin lock, ring capacity, sleeping
   waiters, ring head, ring of their events. A waiter registers its event under the lock and sleeps on it; a post adds to the
   count and wakes the oldest registered waiter. Asleep with a positive count = a lost wake-up. */
static void lw_semaphore(FILE *f,const char *what,u64 base){
    int32_t s[5]={};u64 ring=0;
    if(!lw_read(base,s,sizeof s)||!lw_read(base+0x18,&ring,8)){fprintf(f,"%s semaphore at %llx: unreadable\n",what,(unsigned long long)base);return;}
    fprintf(f,"%s semaphore at %llx: count=%d lock=%d capacity=%d sleeping=%d head=%d",what,(unsigned long long)base,s[0],s[1],s[2],s[3],s[4]);
    for(int k=0;k<s[3]&&k<8&&s[2]>0;++k){u64 h=0;if(lw_read(ring+8*(u64)((s[4]+k)%s[2]),&h,8))fprintf(f," ring[%d]=%llx",(s[4]+k)%s[2],(unsigned long long)h);}
    fputc('\n',f);
}
static void lw_request(FILE *f,const char *what,u64 holder){
    u64 req=0;if(!lw_read(holder,&req,8)){fprintf(f,"%s request holder %llx unreadable\n",what,(unsigned long long)holder);return;}
    u8 b[0xe0]={};if(!req||!lw_read(req,b,sizeof b)){fprintf(f,"%s request %llx (none or unreadable)\n",what,(unsigned long long)req);return;}
    fprintf(f,"%s request %llx: running(+0x68)=%u done(+0xd1)=%u words:",what,(unsigned long long)req,b[0x68],b[0xd1]);
    for(int k=0;k<0xe0;k+=8){u64 v;memcpy(&v,b+k,8);fprintf(f," %llx",(unsigned long long)v);}
    fputc('\n',f);
}
static u64 R64of(GT *t,unsigned off){u64 v;memcpy(&v,t->cpu.r+off,8);return v;} /* a register of a guest thread (RDI 0x38, RBX 0x18) */
static u64 load_watch_enters(GT *t){return __atomic_load_n(&t->n_enter,__ATOMIC_RELAXED)+__atomic_load_n(&t->cpu.eh.lean_enters,__ATOMIC_RELAXED);}
static void load_watch_report(LoadWatch *w,const char *why){
    if(!w->out){char path[1100];snprintf(path,sizeof path,"%s/load-watch.txt",work_dir);w->out=fopen(path,"ab");if(!w->out)return;}
    FILE *f=w->out;const double at=(fgo_runtime_monotonic_ns()-w->start_ns)/1e9;const u32 pass=hits?__atomic_load_n(&hits[0x279f50],__ATOMIC_RELAXED):0;
    ++w->reports;
    fprintf(f,"== load watch report %u at %.1f s (pass %u): %s\n",w->reports,at,pass,why);
    blogf("portable.load_watch report %u at %.1f s pass=%u: %s (details in load-watch.txt)",w->reports,at,pass,why);
    /* predicates */
    const std::uint32_t *rvas=nullptr;const char *const *names=nullptr;const size_t n=fgo_load_watch_bindings(&rvas,&names);
    const std::vector<u64> *old_calls=w->predicate_history.empty()?nullptr:&w->predicate_history.front();
    for(size_t i=0;i<n;++i){uint64_t calls=0,last=0;if(!fgo_native_probe_state(rvas[i],&calls,&last))continue;if(!calls)continue;
        const u64 before=old_calls&&i<old_calls->size()?(*old_calls)[i]:0;
        fprintf(f,"predicate %-22s %7x calls=%llu (+%llu in 5 s) last_al=%u\n",names[i],rvas[i],(unsigned long long)calls,(unsigned long long)(calls-before),(unsigned)(last&0xff));}
    /* threads */
    std::vector<GT*> threads;AcquireSRWLockShared(&threads_lock);threads=all_threads;ReleaseSRWLockShared(&threads_lock);
    const std::vector<LoadWatchThreadSample> *old_threads=w->thread_history.empty()?nullptr:&w->thread_history.front();
    for(GT *t:threads){
        const int imp=__atomic_load_n(&t->live_imp,__ATOMIC_RELAXED);const u64 seq=__atomic_load_n(&t->live_seq,__ATOMIC_RELAXED),enters=load_watch_enters(t);
        u64 seq0=seq,enters0=enters;if(old_threads)for(const auto &o:*old_threads)if(o.t==t){seq0=o.seq;enters0=o.enters;}
        char frames[160]="";int nf=__atomic_load_n(&t->n_shadow,__ATOMIC_RELAXED);if(nf>4096)nf=4096;
        for(int k=nf-1,shown=0;k>=0&&shown<6;--k,++shown){char one[16];snprintf(one,sizeof one," %x",t->shadow[k].rva);strncat(frames,one,sizeof frames-strlen(frames)-1);}
        fprintf(f,"thread %d host=%u%s in_guest=%d terminated=%d import=%s(rcx=%llx) from %llx imports=%llu (+%llu in 5 s) entries=%llu (+%llu in 5 s) cv_sleep=%llu cv_wake=%llu frames:%s\n",
                t->id,t->host_tid,portable_boot&&t==portable_boot->main?" (main)":"",t->in_guest,t->terminated,imp>=0&&imp<(int)N_IMPORTS?IMPORTS[imp].name:"-",
                (unsigned long long)__atomic_load_n(&t->live_arg,__ATOMIC_RELAXED),imp>=0?rva_or(t->cur_ret):0ULL,(unsigned long long)seq,(unsigned long long)(seq-seq0),
                (unsigned long long)enters,(unsigned long long)(enters-enters0),(unsigned long long)t->cv_sleep,(unsigned long long)t->cv_wake,frames);
    }
    /* the game's file and job threads: start function, argument, their semaphores; the font map request (data task state 1) */
    {std::vector<std::pair<u64,u64>> starts;{std::lock_guard<std::mutex> lock(portable_boot->worker_guard);
        for(auto w:portable_boot->worker_records)starts.push_back({w->guest.start,w->guest.arg});}
     for(size_t i=0;i<starts.size();++i){const u64 start=starts[i].first,arg=starts[i].second;const u32 rva=(u32)rva_or(start);
        if(rva==0x2683a0){fprintf(f,"worker %zu: file thread 0x2683a0 arg=%llx\n",i,(unsigned long long)arg);lw_semaphore(f,"  file thread",arg+0x18);
            u64 q[6]={};if(lw_read(arg+0x40,q,sizeof q))fprintf(f,"  file thread queue words +0x40: %llx %llx %llx %llx %llx %llx\n",(unsigned long long)q[0],(unsigned long long)q[1],(unsigned long long)q[2],(unsigned long long)q[3],(unsigned long long)q[4],(unsigned long long)q[5]);}
        else if(rva==0x2c6d10){u64 pool=0;if(lw_read(arg,&pool,8)){char what[48];snprintf(what,sizeof what,"  job worker %zu",i);lw_semaphore(f,what,pool+0x10);}}
        else fprintf(f,"worker %zu: start %llx arg=%llx\n",i,(unsigned long long)rva,(unsigned long long)arg);}}
    /* the file request completion queue (0x264bd0's object at 0x141c0d490: std::deque of finished reads, size at +0x40, mutex
       +0xa8, condition +0xf8, stop +0x140, pause +0x148) */
    {u64 size=0,head=0;u8 stop=0,pause=0;const u64 q=GUEST_IMAGE_BASE+0x1c0d490;
     if(lw_read(q+0x40,&size,8)&&lw_read(q+0x38,&head,8)&&lw_read(q+0x140,&stop,1)&&lw_read(q+0x148,&pause,1))
         fprintf(f,"completion queue %llx: queued=%llu head=%llu stop=%u pause=%u (condition waiters %u)\n",(unsigned long long)q,(unsigned long long)size,(unsigned long long)head,stop,pause,owned_runtime?gsync::cnd_waiters((void*)(q+0xf8)):0u);}
    /* semaphores through the registers of the threads waiting on them: the file thread (0x2683a0, its object in RDI, waiting at
       0x268475) and the job workers (0x2c6d10, the pool in RBX, waiting at 0x2c6dda) */
    for(GT *t:threads){const int imp=__atomic_load_n(&t->live_imp,__ATOMIC_RELAXED);if(imp<0)continue;const u64 ret=rva_or(t->cur_ret);
        char what[64];
        if(ret==0x268475){snprintf(what,sizeof what,"  file thread (thread %d)",t->id);lw_semaphore(f,what,R64of(t,0x38)+0x18);}
        else if(ret==0x2c6dda){snprintf(what,sizeof what,"  job worker (thread %d)",t->id);lw_semaphore(f,what,R64of(t,0x18)+0x10);}}
    fprintf(f,"_Cnd_wait slices returned as spurious wake-ups so far: %llu (FGO_CND_WAIT_RESUME=%s)\n",(unsigned long long)cnd_wait_slices_returned.load(),cnd_wait_resume()?"1":"0");
    {u64 font=0;if(lw_read(GUEST_IMAGE_BASE+0x1c11a28,&font,8)&&font){u8 loaded=0;lw_read(font+8,&loaded,1);fprintf(f,"font map object %llx loaded(+8)=%u\n",(unsigned long long)font,loaded);lw_request(f,"  font map",font);}}
    /* owned runtime objects */
    if(owned_runtime){
        gsync::EventInfo ev[512];const size_t ne=gsync::events_snapshot(ev,512);size_t signaled=0,waited=0;
        for(size_t i=0;i<ne&&i<512;++i){if(ev[i].signaled)++signaled;if(ev[i].waiters)++waited;
            if(ev[i].waiters||ev[i].signaled)fprintf(f,"event %llx manual=%d signaled=%d waiters=%u\n",(unsigned long long)ev[i].handle,ev[i].manual,ev[i].signaled,ev[i].waiters);}
        fprintf(f,"events live=%zu signaled=%zu with_waiters=%zu\n",ne,signaled,waited);
        std::vector<std::pair<void*,uint32_t>> objects;
#ifdef FGO_RUST_GUEST
        std::vector<fgo_guest_lock_entry> entries(fgo_guest_locks_snapshot(portable_boot->locks.list,nullptr,0)+64);
        entries.resize((std::min)(entries.size(),fgo_guest_locks_snapshot(portable_boot->locks.list,entries.data(),entries.size())));
        for(const auto &e:entries)objects.push_back({e.object,e.kind});
#else
        {std::lock_guard<std::mutex> lock(portable_boot->in_situ_guard);objects=portable_boot->in_situ;}
#endif
        size_t held=0,waiting=0;
        for(auto &o:objects){
            if(o.second==2){const int32_t owner=gsync::mtx_owner(o.first);if(owner==-1)continue;++held;
                int gid=-1;for(GT *t:threads)if((int32_t)t->host_tid==owner)gid=t->id;
                fprintf(f,"mutex %p held by host thread %d (guest thread %d) count=%d\n",o.first,owner,gid,gsync::mtx_count(o.first));}
            else if(o.second==1){const uint32_t n_wait=gsync::cnd_waiters(o.first);if(!n_wait)continue;++waiting;fprintf(f,"condition %p waiters=%u\n",o.first,n_wait);}
        }
        fprintf(f,"in-situ objects %zu: mutexes held %zu, conditions with waiters %zu\n",objects.size(),held,waiting);
    } else fprintf(f,"(system runtime: kernel events and MSVC mutexes are not inspected)\n");
    fflush(f);
}
static void load_watch_loop(LoadWatch *w){
    u32 state=~0u;u64 state_since=fgo_runtime_monotonic_ns();bool state_reported=false,finished=false;size_t next_dump=0;
    const std::uint32_t *rvas=nullptr;const size_t n=fgo_load_watch_bindings(&rvas,nullptr);
    while(!w->done.load()){
        Sleep(250);
        if(w->done.load()||portable_stopping)break;
        const u64 now=fgo_runtime_monotonic_ns();
        /* five-second history */
        {std::vector<GT*> threads;AcquireSRWLockShared(&threads_lock);threads=all_threads;ReleaseSRWLockShared(&threads_lock);
            std::vector<LoadWatchThreadSample> sample;for(GT *t:threads)sample.push_back({t,__atomic_load_n(&t->live_seq,__ATOMIC_RELAXED),load_watch_enters(t)});
            w->thread_history.push_back(std::move(sample));if(w->thread_history.size()>20)w->thread_history.erase(w->thread_history.begin());
            std::vector<u64> calls(n,0);for(size_t i=0;i<n;++i){uint64_t c=0,r=0;if(fgo_native_probe_state(rvas[i],&c,&r))calls[i]=c;}
            w->predicate_history.push_back(std::move(calls));if(w->predicate_history.size()>20)w->predicate_history.erase(w->predicate_history.begin());}
        if(!finished){
            const u64 task=M64(GUEST_IMAGE_BASE+LOAD_WATCH_TASK_GLOBAL);
            const u32 s=task?M32(task+0x110):~0u;
            if(task&&s==12){finished=true;
                /* the probes are start-up functions: back to the plain entry path */
                if(entry_class)for(size_t i=0;i<n;++i)if(rvas[i]<TEXT_LIMIT&&(entry_class[rvas[i]]==ENTRY_NATIVE||entry_class[rvas[i]]==ENTRY_NATIVE_LEAN))entry_class[rvas[i]]=ENTRY_PLAIN;
                blogf("portable.load_watch data task finished (state 12) after %.1f s; loading predicates back on the plain path",(now-w->start_ns)/1e9);}
            else if(s!=state){state=s;state_since=now;state_reported=false;}
            else if(task&&!state_reported&&(now-state_since)/1e9>w->stall_seconds){
                char why[160];snprintf(why,sizeof why,"STALL: data task state %u unchanged for %.0f s",s,(now-state_since)/1e9);
                load_watch_report(w,why);state_reported=true;}
        }
        if(next_dump<w->dump_at.size()&&(now-w->start_ns)/1e9>=w->dump_at[next_dump]){
            char why[96];snprintf(why,sizeof why,"requested at %.0f s (FGO_LOAD_WATCH_DUMP_AT)",w->dump_at[next_dump]);load_watch_report(w,why);++next_dump;}
    }
}
static void load_watch_start(){
    const char *on=getenv("FGO_LOAD_WATCH");if(on&&!strcmp(on,"0"))return;
    if(!game_portable())return;
    auto w=new LoadWatch;w->start_ns=fgo_runtime_monotonic_ns();
    if(const char *v=getenv("FGO_LOAD_WATCH_SECONDS")){double x=atof(v);if(x>0)w->stall_seconds=x;}
    if(const char *v=getenv("FGO_LOAD_WATCH_DUMP_AT"))for(const char *p=v;*p;){char *end=nullptr;double x=strtod(p,&end);if(end==p)break;if(x>0)w->dump_at.push_back(x);p=*end==','?end+1:end;}
    load_watch=w;w->thread=std::thread(load_watch_loop,w);
    blogf("portable.load_watch on: report after %.0f s without a data task state change%s",w->stall_seconds,w->dump_at.empty()?"":", plus requested reports");
}
static void load_watch_stop(){
    LoadWatch *w=load_watch;if(!w)return;
    w->done=true;if(w->thread.joinable())w->thread.join();
    if(w->out)fclose(w->out);
    load_watch=nullptr;delete w;
}
