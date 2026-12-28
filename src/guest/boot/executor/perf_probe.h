/* Opt-in frame profiler for the PORTABLE run (FGO_PERF=1). Off by default; when off the only cost is one
 * predictable branch at a few host entry points. Output is private run data in <work-dir>:
 *   perf_frames.tsv   one row per presented frame (wall ms, main-thread / process CPU ms, function entries,
 *                     guest GL calls and their host time, SwapBuffers time, slow-path memory operations)
 *   perf_samples.tsv  1 kHz instruction-pointer samples of the main guest thread, binned by module / 64-byte block
 * Nothing here changes guest behaviour: counters and a read-only sampler thread that suspends the main thread only
 * long enough to read its context (no allocation or locking while it is suspended). */
#ifndef FGO_PERF_PROBE_H
#define FGO_PERF_PROBE_H
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

extern "C" {
extern int fgo_perf_enabled;
void fgo_perf_gl_dump(const char *path,double tick_ms,unsigned frames);
extern uint64_t fgo_perf_gl_thunk_ticks, fgo_perf_gl_calls, fgo_perf_gl_draws, fgo_perf_gl_present_ticks, fgo_perf_gl_swap_ticks, fgo_perf_gl_capture_ticks, fgo_perf_gl_lookup_ticks, fgo_perf_gl_error_ticks, fgo_perf_gl_stream_ticks, fgo_perf_gl_error_drains;
}
#include "host_cpu.h"
static inline uint64_t perf_tsc(void){return fgo_cycle_counter();}
static int perf_on;
static uint64_t perf_wrap_gl_ticks,perf_wrap_gl_calls,perf_import_ticks,perf_import_calls;
static uint64_t perf_vq_ticks,perf_vq_calls,perf_bridge_ticks,perf_bridge_calls; /* VirtualQuery in the indexed snapshot; guest buffer bridge calls into the device */
template<class F,class... A> static inline auto perf_timed(F f,A... a){
    if(!perf_on)return f(a...);
    uint64_t t0=perf_tsc();auto r=f(a...);perf_bridge_ticks+=perf_tsc()-t0;++perf_bridge_calls;return r;
}

#ifdef _WIN32
namespace perfp {
struct State {
    FILE *frames=nullptr; std::string dir;
    LARGE_INTEGER qpf={},qpc_last={},qpc_start={}; uint64_t tsc_last=0,tsc_start=0;
    HANDLE main=nullptr; DWORD main_id=0; HANDLE sampler=nullptr; volatile LONG stop=0;
    std::vector<uint64_t> rips; std::vector<uint32_t> rframe; std::vector<uint64_t> rets; std::vector<uint32_t> fn1,fn2; GT *main_gt=nullptr; size_t nrips=0; volatile LONG cur_frame=0;
    uint64_t gl_ticks=0,gl_calls=0,thunk=0,draws=0,present=0,swap=0,capture=0,wrap=0,wrapc=0,imp=0,impc=0,slow=0,enters=0,lookup=0,err=0,stream=0,drains=0,vq=0,vqc=0,br=0,brc=0;
    uint64_t kern_last=0,user_last=0,mkern_last=0,muser_last=0;
    uint64_t frame=0;
};
static State g;
/* What every other guest thread is executing at each sample of the main thread: innermost translated function per thread
   (read without stopping those threads: a statistical view, good enough to see who holds what the main thread waits for). */
static std::mutex others_guard;
static std::map<std::pair<int,uint32_t>,uint64_t> others;
static uint64_t others_samples;
static void sample_others() {
    std::lock_guard<std::mutex> lock(others_guard);
    AcquireSRWLockShared(&threads_lock);
    for(GT *gt:all_threads){
        if(gt==g.main_gt)continue;
        const int n=gt->n_shadow;
        others[{gt->id,(n>0&&n<=4096)?gt->shadow[n-1].rva:0u}]++;
    }
    ReleaseSRWLockShared(&threads_lock);
    ++others_samples;
}
static void dump_others(const std::string &path) {
    std::lock_guard<std::mutex> lock(others_guard);
    if(!others_samples)return;
    std::vector<std::pair<uint64_t,std::pair<int,uint32_t>>> rows;for(auto&e:others)rows.push_back({e.second,e.first});
    std::sort(rows.begin(),rows.end(),[](auto&a,auto&b){return a.first>b.first;});
    if(FILE *f=fopen(path.c_str(),"w")){
        fprintf(f,"# innermost translated function of the other guest threads at %llu samples of the main thread (rva 0: no guest frame)\n# thread\trva\tsamples\tshare_of_samples\n",(unsigned long long)others_samples);
        for(size_t i=0;i<rows.size()&&i<60;++i)fprintf(f,"%d\t%x\t%llu\t%.1f%%\n",rows[i].second.first,rows[i].second.second,(unsigned long long)rows[i].first,100.0*rows[i].first/others_samples);
        fclose(f);
    }
    others.clear();others_samples=0;
}
static uint64_t ft(const FILETIME &f){return ((uint64_t)f.dwHighDateTime<<32)|f.dwLowDateTime;}
static DWORD WINAPI sampler_main(LPVOID) {
    while(!g.stop){
        Sleep(1);
        if(g.nrips>=g.rips.size())continue;
        if(SuspendThread(g.main)==(DWORD)-1)continue;
        CONTEXT c={};c.ContextFlags=CONTEXT_CONTROL;
        BOOL ok=GetThreadContext(g.main,&c);
        ResumeThread(g.main);
        sample_others();
        if(ok){uint64_t ret=0;SIZE_T got=0;if(!ReadProcessMemory(GetCurrentProcess(),(LPCVOID)c.Rsp,&ret,8,&got)||got!=8)ret=0;
            {GT *gt=g.main_gt;int ns=gt?gt->n_shadow:0;g.fn1[g.nrips]=(ns>0&&ns<=4096)?gt->shadow[ns-1].rva:0;g.fn2[g.nrips]=(ns>1&&ns<=4096)?gt->shadow[ns-2].rva:0;}
            g.rets[g.nrips]=ret;g.rframe[g.nrips]=(uint32_t)g.cur_frame;g.rips[g.nrips++]=c.Rip;}
    }
    return 0;
}
static void dump_window(uint64_t from_frame,const std::string &out_path,size_t limit);
static void dump_samples() {
    dump_window(0,g.dir+"/perf_samples.tsv",600);
    if(g.frame>=50)dump_window(g.frame-50,g.dir+"/perf_recent_"+std::to_string(g.frame)+".tsv",200);
    dump_others(g.dir+"/perf_threads_"+std::to_string(g.frame)+".tsv");
}
static void dump_window(uint64_t from_frame,const std::string &out_path,size_t limit) {
    if(!g.nrips)return;
    struct Key{std::string module;uint64_t block;bool operator<(const Key&o)const{return module<o.module||(module==o.module&&block<o.block);}};
    std::map<Key,uint64_t> bins;std::map<std::string,uint64_t> by_module;
    std::map<uint64_t,std::pair<std::string,uint64_t>> cache; /* module base -> name */
    std::map<std::string,uint64_t> detail; /* system-DLL samples: exact address <- the caller found at [rsp] (syscall stubs) */
    std::map<std::pair<uint32_t,uint32_t>,uint64_t> guest_fns; /* innermost / caller translated function (RVA) of every sample */
    auto resolve=[&](uint64_t a,uint64_t *rva)->std::string{
        HMODULE m=nullptr;char nm[MAX_PATH]="?";
        if(a && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)a,&m)&&m){
            auto it=cache.find((uint64_t)m);
            if(it==cache.end()){GetModuleFileNameA(m,nm,sizeof nm);const char *b=strrchr(nm,'\\');cache[(uint64_t)m]={b?b+1:nm,(uint64_t)m};it=cache.find((uint64_t)m);}
            *rva=a-(uint64_t)m;return it->second.first;
        }
        *rva=a;return "(unmapped)";
    };
    size_t total=g.nrips,n=0;
    for(size_t i=0;i<total;++i){
        if(g.rframe[i]<from_frame)continue;++n;
        guest_fns[{g.fn1[i],g.fn2[i]}]++;
        HMODULE m=nullptr;char name[MAX_PATH]="?";
        if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)g.rips[i],&m)&&m){
            auto it=cache.find((uint64_t)m);
            if(it==cache.end()){GetModuleFileNameA(m,name,sizeof name);const char *b=strrchr(name,'\\');cache[(uint64_t)m]={b?b+1:name,(uint64_t)m};it=cache.find((uint64_t)m);}
            bins[{it->second.first,(g.rips[i]-(uint64_t)m)>>6}]++;by_module[it->second.first]++;
            if(it->second.first!="runtime-diagnostic-boot.exe"){
                uint64_t r1=0,r2=0;std::string a=resolve(g.rips[i],&r1),c=resolve(g.rets[i],&r2);char buf[256];
                snprintf(buf,sizeof buf,"%s+%llx <- %s+%llx in guest %x<-%x",a.c_str(),(unsigned long long)r1,c.c_str(),(unsigned long long)(r2>>3<<3),g.fn1[i],g.fn2[i]);detail[buf]++;
            }
        } else {bins[{"(unmapped/jit)",g.rips[i]>>12}]++;by_module["(unmapped/jit)"]++;}
    }
    std::vector<std::pair<uint64_t,Key>> rows;for(auto&e:bins)rows.push_back({e.second,e.first});
    std::sort(rows.begin(),rows.end(),[](auto&a,auto&b){return a.first>b.first;});
    FILE *f=fopen(out_path.c_str(),"w");if(!f)return;
    fprintf(f,"# samples=%zu (1 kHz target; main guest thread)\n# module\tsamples\tshare\n",n);
    for(auto&m:by_module)fprintf(f,"M\t%s\t%llu\t%.2f%%\n",m.first.c_str(),(unsigned long long)m.second,100.0*m.second/n);
    {std::vector<std::pair<uint64_t,std::string>> d;for(auto&e:detail)d.push_back({e.second,e.first});
     std::sort(d.begin(),d.end(),[](auto&a,auto&b){return a.first>b.first;});
     for(size_t i=0;i<d.size()&&i<40;++i)fprintf(f,"X\t%s\t%llu\t%.2f%%\n",d[i].second.c_str(),(unsigned long long)d[i].first,100.0*d[i].first/n);}
    {std::vector<std::pair<uint64_t,std::pair<uint32_t,uint32_t>>> d;for(auto&e:guest_fns)d.push_back({e.second,e.first});
     std::sort(d.begin(),d.end(),[](auto&a,auto&b){return a.first>b.first;});
     for(size_t i=0;i<d.size()&&i<40;++i)fprintf(f,"G\t%x\t%x\t%llu\t%.2f%%\n",d[i].second.first,d[i].second.second,(unsigned long long)d[i].first,100.0*d[i].first/n);}
    fprintf(f,"# rank\tmodule\trva64\tsamples\tshare\n");
    for(size_t i=0;i<rows.size()&&i<limit;++i)fprintf(f,"B\t%s\t%llx\t%llu\t%.3f%%\n",rows[i].second.module.c_str(),(unsigned long long)(rows[i].second.block<<6),(unsigned long long)rows[i].first,100.0*rows[i].first/n);
    fclose(f);
}
/* CPU time of every thread of the process over the last window (perf_cpu_<frame>.tsv): guest threads by guest id and entry
   function, the others (graphics driver, sound device, host) by the module of their start address. Read only: the threads are
   neither stopped nor changed; OpenThread asks for query rights on this process's own threads. */
static std::mutex thread_names_guard;
static std::map<DWORD,std::pair<int,uint32_t>> thread_names;                 /* OS thread id -> (guest id, entry rva) */
static void note_thread(int guest_id,DWORD os_id,uint32_t entry_rva){std::lock_guard<std::mutex> lock(thread_names_guard);thread_names[os_id]={guest_id,entry_rva};}
static std::map<DWORD,uint64_t> thread_cpu_last;
static uint64_t thread_cpu_qpc_last;
static void dump_thread_cpu(){
    typedef LONG (WINAPI *query_fn)(HANDLE,ULONG,PVOID,ULONG,PULONG);
    static query_fn query=(query_fn)GetProcAddress(GetModuleHandleA("ntdll.dll"),"NtQueryInformationThread");
    LARGE_INTEGER now;QueryPerformanceCounter(&now);
    const double window_ms=thread_cpu_qpc_last?(double)(now.QuadPart-thread_cpu_qpc_last)*1000.0/g.qpf.QuadPart:0;thread_cpu_qpc_last=now.QuadPart;
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);if(snap==INVALID_HANDLE_VALUE)return;
    struct Row{double ms;DWORD tid;std::string label;};std::vector<Row> rows;double total=0;
    THREADENTRY32 te={};te.dwSize=sizeof te;const DWORD pid=GetCurrentProcessId();
    for(BOOL ok=Thread32First(snap,&te);ok;ok=Thread32Next(snap,&te)){
        if(te.th32OwnerProcessID!=pid)continue;
        HANDLE h=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,te.th32ThreadID);if(!h)continue;
        FILETIME c,e,k,u;uint64_t cpu=0;if(GetThreadTimes(h,&c,&e,&k,&u))cpu=ft(k)+ft(u);
        std::string label;
        {std::lock_guard<std::mutex> lock(thread_names_guard);auto it=thread_names.find(te.th32ThreadID);
         if(te.th32ThreadID==g.main_id)label="guest 0 (main)";
         else if(it!=thread_names.end()){char b[64];snprintf(b,sizeof b,"guest %d entry %x",it->second.first,it->second.second);label=b;}}
        if(label.empty()){void *start=nullptr;HMODULE m=nullptr;char nm[MAX_PATH]="?";
            if(query&&!query(h,9 /* ThreadQuerySetWin32StartAddress */,&start,sizeof start,nullptr)&&start&&
               GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)start,&m)&&m){
                GetModuleFileNameA(m,nm,sizeof nm);const char *b=strrchr(nm,'\\');char t[300];snprintf(t,sizeof t,"host %s+%llx",b?b+1:nm,(unsigned long long)((uint64_t)start-(uint64_t)m));label=t;}
            else label="host ?";}
        CloseHandle(h);
        auto last=thread_cpu_last.find(te.th32ThreadID);const double ms=last!=thread_cpu_last.end()&&cpu>=last->second?(double)(cpu-last->second)/10000.0:0.0;
        thread_cpu_last[te.th32ThreadID]=cpu;
        if(ms>0){rows.push_back({ms,te.th32ThreadID,label});total+=ms;}
    }
    CloseHandle(snap);
    if(window_ms<=0)return;
    std::sort(rows.begin(),rows.end(),[](const Row&a,const Row&b){return a.ms>b.ms;});
    std::string path=g.dir+"/perf_cpu_"+std::to_string(g.frame)+".tsv";FILE *f=fopen(path.c_str(),"w");if(!f)return;
    fprintf(f,"# CPU time per thread over the last 50 frames (%.1f ms wall); all threads together %.1f ms = %.2f cores\n# os_thread\tcpu_ms_per_frame\tshare_of_one_core\tthread\n",window_ms,total,total/window_ms);
    for(auto &r:rows)fprintf(f,"%lu\t%.2f\t%.1f%%\t%s\n",(unsigned long)r.tid,r.ms/50.0,100.0*r.ms/window_ms,r.label.c_str());
    fclose(f);
}
/* FGO_PERF: special instructions served by callother on the main thread, per operation (perf_callother_<frame>.tsv). */
static thread_local std::map<std::string,uint64_t> *callother_counts;
static void count_callother(const char *op){if(!callother_counts)callother_counts=new std::map<std::string,uint64_t>;
    static thread_local const char *last_op;static thread_local uint64_t *last_slot;
    if(op!=last_op){last_op=op;last_slot=&(*callother_counts)[op];}++*last_slot;}
static void dump_callother(){
    if(!callother_counts)return;std::vector<std::pair<uint64_t,std::string>> rows;uint64_t total=0;
    for(auto &e:*callother_counts){if(e.second){rows.push_back({e.second,e.first});total+=e.second;}e.second=0;}
    std::sort(rows.begin(),rows.end(),[](auto&a,auto&b){return a.first>b.first;});
    std::string path=g.dir+"/perf_callother_"+std::to_string(g.frame)+".tsv";FILE *f=fopen(path.c_str(),"w");if(!f)return;
    fprintf(f,"# main-thread callother operations in the last 50 frames: total=%llu (%.0f per frame)\n",(unsigned long long)total,total/50.0);
    for(auto &r:rows)fprintf(f,"%llu\t%.0f\t%s\n",(unsigned long long)r.first,r.first/50.0,r.second.c_str());fclose(f);
}
static std::vector<uint64_t> imp_last;
static void import_window(GT *t) {
    if(!t||!t->imp_calls)return;
    if(imp_last.size()!=N_IMPORTS)imp_last.assign(N_IMPORTS,0);
    std::vector<std::pair<uint64_t,unsigned>> rows;uint64_t total=0;
    for(unsigned i=0;i<N_IMPORTS;++i){uint64_t d=t->imp_calls[i]-imp_last[i];imp_last[i]=t->imp_calls[i];if(d){rows.push_back({d,i});total+=d;}}
    std::sort(rows.begin(),rows.end(),[](auto&a,auto&b){return a.first>b.first;});
    std::string path=g.dir+"/perf_imports_"+std::to_string(g.frame)+".tsv";FILE *f=fopen(path.c_str(),"w");if(!f)return;
    fprintf(f,"# main-thread import calls in the last 50 frames: total=%llu\n",(unsigned long long)total);
    for(size_t i=0;i<rows.size()&&i<40;++i)fprintf(f,"%llu\t%s!%s\n",(unsigned long long)rows[i].first,IMPORTS[rows[i].second].mod,IMPORTS[rows[i].second].name);
    fclose(f);
}
static void begin(const char *work_dir,GT *main_thread) {
    g.main_gt=main_thread;
    g.dir=work_dir;std::string path=g.dir+"/perf_frames.tsv";g.frames=fopen(path.c_str(),"w");if(!g.frames)return;
    QueryPerformanceFrequency(&g.qpf);QueryPerformanceCounter(&g.qpc_last);g.qpc_start=g.qpc_last;g.tsc_last=g.tsc_start=perf_tsc();
    DuplicateHandle(GetCurrentProcess(),GetCurrentThread(),GetCurrentProcess(),&g.main,THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,0);
    g.main_id=GetCurrentThreadId();g.rips.resize(1u<<21);g.rframe.resize(1u<<21);g.rets.resize(1u<<21);g.fn1.resize(1u<<21);g.fn2.resize(1u<<21);
    const char *hz=getenv("FGO_PERF_SAMPLER");if(!hz||*hz!='0')g.sampler=CreateThread(nullptr,0,sampler_main,nullptr,0,nullptr);
    fprintf(g.frames,"frame\tt_ms\twall_ms\tmain_cpu_ms\tproc_cpu_ms\tmain_enters\tgl_calls\tgl_host_ms\tgl_thunk_ms\tgl_draws\tpresent_ms\tswap_ms\tcapture_ms\timport_calls\timport_ms\tlock_ops\tsamples\tgl_lookup_ms\tgl_stream_ms\tgl_err_ms\tgl_drains\tvq_ms\tvq_calls\tbridge_ms\tbridge_calls\n");
}
/* Called at every guest SwapBuffers on the main guest thread. */
static void frame(uint64_t main_enters,GT *main_gt) {
    if(!g.frames)return;
    LARGE_INTEGER now;QueryPerformanceCounter(&now);uint64_t tsc=perf_tsc();
    double wall=(double)(now.QuadPart-g.qpc_last.QuadPart)*1000.0/g.qpf.QuadPart;
    double tick_ms=wall>0?wall/(double)(tsc-g.tsc_last):0;                       /* ms per TSC tick, calibrated over this frame */
    FILETIME c,e,k,u,pc,pe,pk,pu;GetThreadTimes(g.main,&c,&e,&k,&u);GetProcessTimes(GetCurrentProcess(),&pc,&pe,&pk,&pu);
    uint64_t mk=ft(k),mu=ft(u),pks=ft(pk),pus=ft(pu);
    double main_cpu=(double)((mk-g.mkern_last)+(mu-g.muser_last))/10000.0,proc_cpu=(double)((pks-g.kern_last)+(pus-g.user_last))/10000.0;
    g.mkern_last=mk;g.muser_last=mu;g.kern_last=pks;g.user_last=pus;
    uint64_t calls=fgo_perf_gl_calls,draws=fgo_perf_gl_draws;
    fprintf(g.frames,"%llu\t%.1f\t%.2f\t%.2f\t%.2f\t%llu\t%llu\t%.3f\t%.3f\t%llu\t%.3f\t%.3f\t%.3f\t%llu\t%.3f\t%llu\t%zu\t%.3f\t%.3f\t%.3f\t%llu\t%.3f\t%llu\t%.3f\t%llu\n",
        (unsigned long long)(g.cur_frame=(LONG)++g.frame),(double)(now.QuadPart-g.qpc_start.QuadPart)*1000.0/g.qpf.QuadPart,wall,main_cpu,proc_cpu,
        (unsigned long long)(main_enters-g.enters),(unsigned long long)(calls-g.gl_calls),(perf_wrap_gl_ticks-g.wrap)*tick_ms,(fgo_perf_gl_thunk_ticks-g.thunk)*tick_ms,
        (unsigned long long)(draws-g.draws),(fgo_perf_gl_present_ticks-g.present)*tick_ms,(fgo_perf_gl_swap_ticks-g.swap)*tick_ms,(fgo_perf_gl_capture_ticks-g.capture)*tick_ms,
        (unsigned long long)(perf_import_calls-g.impc),(perf_import_ticks-g.imp)*tick_ms,(unsigned long long)((main_gt?main_gt->n_lock:0)-g.slow),g.nrips,(fgo_perf_gl_lookup_ticks-g.lookup)*tick_ms,(fgo_perf_gl_stream_ticks-g.stream)*tick_ms,(fgo_perf_gl_error_ticks-g.err)*tick_ms,(unsigned long long)(fgo_perf_gl_error_drains-g.drains),(perf_vq_ticks-g.vq)*tick_ms,(unsigned long long)(perf_vq_calls-g.vqc),(perf_bridge_ticks-g.br)*tick_ms,(unsigned long long)(perf_bridge_calls-g.brc));
    g.enters=main_enters;g.gl_calls=calls;g.draws=draws;g.thunk=fgo_perf_gl_thunk_ticks;g.present=fgo_perf_gl_present_ticks;g.swap=fgo_perf_gl_swap_ticks;g.capture=fgo_perf_gl_capture_ticks;
    g.wrap=perf_wrap_gl_ticks;g.imp=perf_import_ticks;g.impc=perf_import_calls;g.slow=main_gt?main_gt->n_lock:0;g.lookup=fgo_perf_gl_lookup_ticks;g.stream=fgo_perf_gl_stream_ticks;g.err=fgo_perf_gl_error_ticks;g.drains=fgo_perf_gl_error_drains;g.vq=perf_vq_ticks;g.vqc=perf_vq_calls;g.br=perf_bridge_ticks;g.brc=perf_bridge_calls;
    g.qpc_last=now;g.tsc_last=tsc;
    if((g.frame%50)==0){fflush(g.frames);dump_samples();import_window(main_gt);dump_thread_cpu();dump_callother();
        std::string path=g.dir+"/perf_gl_"+std::to_string(g.frame)+".tsv";fgo_perf_gl_dump(path.c_str(),tick_ms,50);}
}
}
#else
/* Linux: the counters above are kept (FGO_PERF still times the bridges); the sampler and the per-frame table are the
   Windows profiler's (thread suspension, GetThreadTimes) and are not provided here. */
namespace perfp {
static void begin(const char *,GT *) { fprintf(stderr, "FGO_PERF: the frame profiler is a Windows diagnostic; on this host only its counters run\n"); }
static void frame(uint64_t,GT *) {}
static void note_thread(int,unsigned,uint32_t) {}
static void count_callother(const char *) {}
}
#endif
#endif
