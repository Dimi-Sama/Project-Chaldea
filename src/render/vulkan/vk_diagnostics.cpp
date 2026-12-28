/* Measurements and diagnostics of the driver: the time of its calls, the objects still there at the end, a fault inside
 * vkDestroyDevice (src/runtime-rs/src/vulkan/diagnostics.rs is the Rust version). */
#include "vk_internal.h"
#ifdef _WIN32
#include <dbghelp.h>
#endif

namespace fgovk {
static void logf(Device *d,int level,const char *fmt,...){
    char b[2048];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);
}
/* An intermittent access violation inside vkDestroyDevice at the end of some sessions:
   while the device is destroyed, a first-chance fault is reported with the module it happened in (driver, an implicit
   layer, or this program), then handled as before: the handler never resumes or hides it. (Windows diagnostics) */
#ifdef _WIN32
static DWORD destroy_thread=0;
static wchar_t destroy_dump_path[4096];
static LONG destroy_dump_started=0;
static LONG CALLBACK destroy_fault_note(EXCEPTION_POINTERS *x){
    const EXCEPTION_RECORD *r=x->ExceptionRecord;
    if(r->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION)return EXCEPTION_CONTINUE_SEARCH;
    HMODULE m=nullptr;char name[MAX_PATH]="(no module)";
    if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)r->ExceptionAddress,&m)&&m)GetModuleFileNameA(m,name,sizeof name);
    fprintf(stderr,"[2] Vulkan release: access violation in vkDestroyDevice at %s+0x%llx (%s address 0x%llx)\n",name,
            (unsigned long long)((uintptr_t)r->ExceptionAddress-(uintptr_t)m),r->NumberParameters>1&&r->ExceptionInformation[0]?"writing":"reading",
            r->NumberParameters>1?(unsigned long long)r->ExceptionInformation[1]:0ull);
    /* the faulting thread's frames (module+offset), and whether it is the thread that called vkDestroyDevice */
    fprintf(stderr,"[2] Vulkan release: fault on thread %lu (vkDestroyDevice called on %lu)\n",GetCurrentThreadId(),destroy_thread);
    void *frames[24];USHORT n=RtlCaptureStackBackTrace(0,24,frames,nullptr);
    for(USHORT i=0;i<n;++i){HMODULE fm=nullptr;char fn[MAX_PATH]="?";
        if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)frames[i],&fm)&&fm)GetModuleFileNameA(fm,fn,sizeof fn);
        const char *base=strrchr(fn,'\\');fprintf(stderr,"[2]   #%u %s+0x%llx\n",i,base?base+1:fn,(unsigned long long)((uintptr_t)frames[i]-(uintptr_t)fm));}
    if(destroy_dump_path[0]&&InterlockedCompareExchange(&destroy_dump_started,1,0)==0){
        HMODULE helper=LoadLibraryExW(L"dbghelp.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto dump=helper?(decltype(&MiniDumpWriteDump))(void(*)())GetProcAddress(helper,"MiniDumpWriteDump"):nullptr;
        HANDLE file=dump?CreateFileW(destroy_dump_path,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr):INVALID_HANDLE_VALUE;
        BOOL written=FALSE;DWORD error=GetLastError();
        if(file!=INVALID_HANDLE_VALUE){
            MINIDUMP_EXCEPTION_INFORMATION info={GetCurrentThreadId(),x,FALSE};
            written=dump(GetCurrentProcess(),GetCurrentProcessId(),file,
                         (MINIDUMP_TYPE)(MiniDumpNormal|MiniDumpWithThreadInfo|MiniDumpWithUnloadedModules),&info,nullptr,nullptr);
            error=written?0:GetLastError();CloseHandle(file);
        }
        fprintf(stderr,"[2] Vulkan release: private minidump written=%d error=%lu path=\"%ls\"\n",(int)written,error,destroy_dump_path);
    }
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif
void vk_device_destroy(Device *d){
#ifdef _WIN32
        destroy_thread=GetCurrentThreadId();destroy_dump_started=0;destroy_dump_path[0]=0;
        if(!d->shutdown_dump_path.empty())MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,d->shutdown_dump_path.c_str(),-1,destroy_dump_path,4096);
        void *note=AddVectoredExceptionHandler(1,destroy_fault_note);
#endif
        d->fn.DestroyDevice(d->device,nullptr);
#ifdef _WIN32
        if(note)RemoveVectoredExceptionHandler(note);
#endif
}
/* FGO_VK_CALL_TIMING=1 (measurement only): the driver entry points of a group are replaced in the function table by
   wrappers that add their rdtsc time to the group's counter; the call sites do not change. Groups: command recording
   (vkCmd*), descriptor allocation / update, queue submission and presentation. */
uint64_t vk_call_ticks[5]={},vk_call_counts[5]={},vk_call_tsc0=0;int64_t vk_call_qpc0=0; /* [4]: inside gl_call (executor + driver) */
uint64_t vk_call_window[2][5][2]={}; /* FGO_VK_CALL_TIMING_FROM / _TO presents: [start|end][group][ticks|count] */
template<typename T> struct CallTimer;
template<typename R,typename... A> struct CallTimer<R (VKAPI_PTR*)(A...)> {
    template<typename Tag,int G> struct Slot {
        static inline R (VKAPI_PTR *real)(A...)=nullptr;
        static R VKAPI_PTR call(A... a){const uint64_t t0=__rdtsc();
            if constexpr(std::is_void_v<R>){real(a...);vk_call_ticks[G]+=__rdtsc()-t0;vk_call_counts[G]++;}
            else{R r=real(a...);vk_call_ticks[G]+=__rdtsc()-t0;vk_call_counts[G]++;return r;}}
    };
};
#define FGO_TIME_CALL(name,group) {struct Tag;using S=CallTimer<PFN_vk##name>::Slot<Tag,group>;S::real=d->fn.name;if(S::real)d->fn.name=S::call;}
void vk_time_calls(Device *d){
/* inline (not through FGO_TIME_CALL): a second macro would expand Windows' CreateSemaphore-style names before pasting */
#define FGO_TIME_CMD(name) if(!strncmp(#name,"Cmd",3)){struct Tag;using S=CallTimer<PFN_vk##name>::Slot<Tag,0>;S::real=d->fn.name;if(S::real)d->fn.name=S::call;}
    FGO_VK_DEVICE_FUNCTIONS(FGO_TIME_CMD)
#undef FGO_TIME_CMD
    FGO_TIME_CALL(CmdSetColorBlendEnableEXT,0) FGO_TIME_CALL(CmdSetColorBlendEquationEXT,0) FGO_TIME_CALL(CmdSetColorWriteMaskEXT,0)
    FGO_TIME_CALL(AllocateDescriptorSets,1) FGO_TIME_CALL(UpdateDescriptorSets,1)
    FGO_TIME_CALL(QueueSubmit2,2) FGO_TIME_CALL(QueuePresentKHR,3) FGO_TIME_CALL(AcquireNextImageKHR,3)
    {vk_call_qpc0=(int64_t)fgo_host_ticks();vk_call_tsc0=__rdtsc();}
    d->call_timing=true;logf(d,1,"FGO_VK_CALL_TIMING=1: driver call time is measured (measurement run)");
}
/* FGO_VK_TRACK_OBJECTS=1 (diagnostics): every device-level object created or destroyed through the function table is
   recorded by type; whatever is still alive just before vkDestroyDevice is logged (an owned stand-in for the validation
   layer's leak report). */
enum { TK_BUFFER, TK_IMAGE, TK_IMAGE_VIEW, TK_BUFFER_VIEW, TK_SAMPLER, TK_SHADER, TK_PIPELINE_LAYOUT, TK_PIPELINE, TK_PIPELINE_CACHE,
       TK_SET_LAYOUT, TK_DESCRIPTOR_POOL, TK_QUERY_POOL, TK_SEMAPHORE, TK_FENCE, TK_COMMAND_POOL, TK_MEMORY, TK_SWAPCHAIN, TK_COUNT };
static const char *const tk_names[TK_COUNT]={"buffer","image","image view","buffer view","sampler","shader module","pipeline layout","pipeline",
    "pipeline cache","descriptor set layout","descriptor pool","query pool","semaphore","fence","command pool","device memory","swapchain"};
static std::mutex tk_mutex;static std::map<uint64_t,uint32_t> tk_live;static bool tk_on;
static void tk_add(int t,uint64_t h){std::lock_guard<std::mutex> lk(tk_mutex);tk_live[h]=(uint32_t)t;}
static void tk_remove(uint64_t h){std::lock_guard<std::mutex> lk(tk_mutex);tk_live.erase(h);}
template<typename Info,typename H,int T,typename Tag> struct TrackCreate {
    static inline VkResult (VKAPI_PTR *real)(VkDevice,const Info*,const VkAllocationCallbacks*,H*)=nullptr;
    static VkResult VKAPI_PTR call(VkDevice dv,const Info *i,const VkAllocationCallbacks *a,H *h){VkResult r=real(dv,i,a,h);if(r==VK_SUCCESS&&h&&*h)tk_add(T,(uint64_t)*h);return r;}
};
template<typename H,typename Tag> struct TrackDestroy {
    static inline void (VKAPI_PTR *real)(VkDevice,H,const VkAllocationCallbacks*)=nullptr;
    static void VKAPI_PTR call(VkDevice dv,H h,const VkAllocationCallbacks *a){if(h)tk_remove((uint64_t)h);real(dv,h,a);}
};
template<typename Info,typename Tag> struct TrackPipelines {
    static inline VkResult (VKAPI_PTR *real)(VkDevice,VkPipelineCache,uint32_t,const Info*,const VkAllocationCallbacks*,VkPipeline*)=nullptr;
    static VkResult VKAPI_PTR call(VkDevice dv,VkPipelineCache c,uint32_t n,const Info *i,const VkAllocationCallbacks *a,VkPipeline *p){
        VkResult r=real(dv,c,n,i,a,p);if(r==VK_SUCCESS&&p)for(uint32_t k=0;k<n;++k)if(p[k])tk_add(TK_PIPELINE,(uint64_t)p[k]);return r;}
};
#define FGO_TRACK_PAIR(slot_create,slot_destroy,Info,H,T) \
    {struct TagC;struct TagD;using C=TrackCreate<Info,H,T,TagC>;using D=TrackDestroy<H,TagD>; \
     C::real=d->fn.slot_create;d->fn.slot_create=C::call;D::real=d->fn.slot_destroy;d->fn.slot_destroy=D::call;}
void vk_track_objects(Device *d){
    FGO_TRACK_PAIR(CreateBuffer,DestroyBuffer,VkBufferCreateInfo,VkBuffer,TK_BUFFER)
    FGO_TRACK_PAIR(CreateImage,DestroyImage,VkImageCreateInfo,VkImage,TK_IMAGE)
    FGO_TRACK_PAIR(CreateImageView,DestroyImageView,VkImageViewCreateInfo,VkImageView,TK_IMAGE_VIEW)
    FGO_TRACK_PAIR(CreateBufferView,DestroyBufferView,VkBufferViewCreateInfo,VkBufferView,TK_BUFFER_VIEW)
    FGO_TRACK_PAIR(CreateSampler,DestroySampler,VkSamplerCreateInfo,VkSampler,TK_SAMPLER)
    FGO_TRACK_PAIR(CreateShaderModule,DestroyShaderModule,VkShaderModuleCreateInfo,VkShaderModule,TK_SHADER)
    FGO_TRACK_PAIR(CreatePipelineLayout,DestroyPipelineLayout,VkPipelineLayoutCreateInfo,VkPipelineLayout,TK_PIPELINE_LAYOUT)
    FGO_TRACK_PAIR(CreatePipelineCache,DestroyPipelineCache,VkPipelineCacheCreateInfo,VkPipelineCache,TK_PIPELINE_CACHE)
    FGO_TRACK_PAIR(CreateDescriptorSetLayout,DestroyDescriptorSetLayout,VkDescriptorSetLayoutCreateInfo,VkDescriptorSetLayout,TK_SET_LAYOUT)
    FGO_TRACK_PAIR(CreateDescriptorPool,DestroyDescriptorPool,VkDescriptorPoolCreateInfo,VkDescriptorPool,TK_DESCRIPTOR_POOL)
    FGO_TRACK_PAIR(CreateQueryPool,DestroyQueryPool,VkQueryPoolCreateInfo,VkQueryPool,TK_QUERY_POOL)
    FGO_TRACK_PAIR(CreateSemaphore,DestroySemaphore,VkSemaphoreCreateInfo,VkSemaphore,TK_SEMAPHORE)
    FGO_TRACK_PAIR(CreateFence,DestroyFence,VkFenceCreateInfo,VkFence,TK_FENCE)
    FGO_TRACK_PAIR(CreateCommandPool,DestroyCommandPool,VkCommandPoolCreateInfo,VkCommandPool,TK_COMMAND_POOL)
    FGO_TRACK_PAIR(AllocateMemory,FreeMemory,VkMemoryAllocateInfo,VkDeviceMemory,TK_MEMORY)
    FGO_TRACK_PAIR(CreateSwapchainKHR,DestroySwapchainKHR,VkSwapchainCreateInfoKHR,VkSwapchainKHR,TK_SWAPCHAIN)
    {struct TagG;using G=TrackPipelines<VkGraphicsPipelineCreateInfo,TagG>;G::real=d->fn.CreateGraphicsPipelines;d->fn.CreateGraphicsPipelines=G::call;}
    {struct TagP;using P=TrackPipelines<VkComputePipelineCreateInfo,TagP>;P::real=d->fn.CreateComputePipelines;d->fn.CreateComputePipelines=P::call;}
    {struct TagX;using X=TrackDestroy<VkPipeline,TagX>;X::real=d->fn.DestroyPipeline;d->fn.DestroyPipeline=X::call;}
    tk_on=true;logf(d,1,"FGO_VK_TRACK_OBJECTS=1: device objects are tracked (diagnostics)");
}
#undef FGO_TRACK_PAIR
void vk_report_objects(Device *d){
    if(!tk_on)return;std::lock_guard<std::mutex> lk(tk_mutex);
    uint32_t counts[TK_COUNT]={};for(auto &x:tk_live)counts[x.second]++;
    logf(d,tk_live.empty()?0:2,"Vulkan objects alive before vkDestroyDevice: %zu",tk_live.size());
    for(int t=0;t<TK_COUNT;++t)if(counts[t]){std::string hs;int shown=0;for(auto &x:tk_live)if((int)x.second==t&&shown<8){char b[24];snprintf(b,sizeof b," %llx",(unsigned long long)x.first);hs+=b;++shown;}
        logf(d,2,"  %u %s(s):%s",counts[t],tk_names[t],hs.c_str());}
}
}
