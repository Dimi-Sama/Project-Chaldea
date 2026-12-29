/* Vulkan renderer: AMD FSR SDK 2.4.0 upscaling through the FSR API (vk_upscale.h).
 *
 * The SDK's upscalers (FSR Upscaling 4.1.2, its ML technology; FidelityFX Super Resolution 3.1.6, analytical) exist only as
 * AMD's signed DLLs (Kits/FidelityFX/signedbin/amd_fidelityfx_loader_vk.dll + amd_fidelityfx_upscaler_vk.dll, binary
 * licence: redistribution allowed, no reverse engineering); the loader is loaded at run time from FGO_FFX_RUNTIME_DIR or
 * the executable's folder; headers come from FGO_FFX_ROOT (cmake/fgo-ffx.cmake); nothing of the SDK is committed.
 *
 * AMD has no Linux library. There, a library that answers the same API is loaded when the player has one:
 * amd_fidelityfx_upscaler_vk.so of fsr4up-vk (github.com/auz466/fsr4up-vk, MIT: FSR 4.1.2, on a Steam Deck its INT8 "Lite"
 * network), which each player builds from AMD's own DLL. It is in no package. It needs VK_KHR_compute_shader_derivatives and
 * a few features that the device enables when it has them.
 *
 * Which upscaler runs is the SDK's decision for this device: ffxQueryDescGetVersions lists the versions it offers here,
 * the context is created without a version override (the documented default), and ffxQueryGetProviderVersion reports the
 * one created. The label shown everywhere is that reported name, never an assumption about the hardware.
 *
 * Contract (ffx_upscale.h, docs/techniques/super-resolution-upscaler.md): the same captured inputs as FSR 2 (vk_temporal_
 * upscale.inc); inputs in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL for the dispatch (moved there and back to GENERAL),
 * output GENERAL; the colour is the game's display-encoded LDR picture (FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE with
 * FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB); motion in UV units scaled by the render size; reversed depth. */
#include "vk_upscale.h"
#include <string>
#include <vector>
#ifdef FGO_HAS_FFXAPI
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#define __declspec(x) /* the headers' own, for Windows */
#endif
#include "ffx_api.h"
#include "ffx_api_types.h"
#include "vk/ffx_api_vk.h"
#include "ffx_upscale.h"
#endif

namespace fgovk {
#ifndef FGO_HAS_FFXAPI
UpscaleBackend *upscale_create_ffx(Device *,std::string *why){
    if(why)*why="this build has no AMD FSR SDK headers (FGO_FFX_ROOT was not set at configure time)";
    return nullptr;}
bool upscale_ffx_runtime_present(){return false;}
#else
static void ffx_log(Device *d,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);}
#ifdef _WIN32
typedef HMODULE FfxLibrary;
static std::wstring ffx_dir(){
    if(const char *p=getenv("FGO_FFX_RUNTIME_DIR")){int n=MultiByteToWideChar(CP_UTF8,0,p,-1,nullptr,0);std::wstring w(n>0?n-1:0,L'\0');if(n>1)MultiByteToWideChar(CP_UTF8,0,p,-1,&w[0],n);return w;}
    wchar_t b[2048];DWORD n=GetModuleFileNameW(nullptr,b,2048);std::wstring s(b,n);size_t k=s.find_last_of(L"\\/");return k==std::wstring::npos?L".":s.substr(0,k);
}
bool upscale_ffx_runtime_present(){return GetFileAttributesW((ffx_dir()+L"\\amd_fidelityfx_loader_vk.dll").c_str())!=INVALID_FILE_ATTRIBUTES;}
static FfxLibrary ffx_open(std::string *why){
    HMODULE m=LoadLibraryExW((ffx_dir()+L"\\amd_fidelityfx_loader_vk.dll").c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
    if(!m&&why)*why="AMD's FSR files are not here yet: choose AMD FSR 4.1 / 3.1 in the launcher's Settings, it downloads them";
    return m;
}
static void *ffx_entry(FfxLibrary m,const char *name){return (void*)GetProcAddress(m,name);}
static void ffx_close(FfxLibrary m){FreeLibrary(m);}
#else
typedef void *FfxLibrary;
static std::string ffx_file(){
    const char *name="/amd_fidelityfx_upscaler_vk.so";
    if(const char *p=getenv("FGO_FFX_RUNTIME_DIR"))return std::string(p)+name;
    char b[2048];ssize_t n=readlink("/proc/self/exe",b,sizeof b-1);std::string s(b,n>0?(size_t)n:0);size_t k=s.find_last_of('/');
    return (k==std::string::npos?std::string("."):s.substr(0,k))+"/../lib/fsr"+name;
}
bool upscale_ffx_runtime_present(){return access(ffx_file().c_str(),R_OK)==0;}
static FfxLibrary ffx_open(std::string *why){
    const std::string file=ffx_file();
    if(access(file.c_str(),R_OK)){if(why)*why="AMD has no FSR 4 / 3.1 library for Linux, and "+file+" (fsr4up-vk) is not there";return nullptr;}
    void *m=dlopen(file.c_str(),RTLD_NOW|RTLD_LOCAL);
    if(!m&&why){const char *e=dlerror();*why=std::string("the FSR library cannot be loaded: ")+(e?e:"?");}
    return m;
}
static void *ffx_entry(FfxLibrary m,const char *name){return dlsym(m,name);}
static void ffx_close(FfxLibrary){} /* it stays: opening it again reads 72 MB */
#endif
static Device *g_ffx_device=nullptr;
static void ffx_message(uint32_t type,const wchar_t *message){
    if(!g_ffx_device||!message)return;char b[512];size_t n=0;for(;message[n]&&n<sizeof b-1;++n)b[n]=(char)(message[n]<128?message[n]:'?');b[n]=0;
    ffx_log(g_ffx_device,type==FFX_API_MESSAGE_TYPE_ERROR?3:2,"AMD FSR SDK: %s",b);
}
struct FfxBackend : UpscaleBackend {
    Device *d=nullptr; FfxLibrary dll=nullptr;
    PfnFfxCreateContext create=nullptr; PfnFfxDestroyContext destroy_fn=nullptr; PfnFfxQuery query=nullptr; PfnFfxDispatch dispatch=nullptr;
    ffxContext ctx=nullptr; uint32_t mw=0,mh=0,dw=0,dh=0; bool inv=false,hdr_in=false; std::string label_text="AMD FSR (SDK 2.4)";
    int kind() const override{return UPSCALER_FFX;}
    const char *label() const override{return label_text.c_str();}
    bool ensure(uint32_t w,uint32_t h,uint32_t ow,uint32_t oh,bool depth_inverted,bool hdr,std::string *why) override{
        if(ctx&&w==mw&&h==mh&&ow==dw&&oh==dh&&depth_inverted==inv&&hdr==hdr_in)return true;
        if(ctx){vk_recorder_flush(d);d->fn.DeviceWaitIdle(d->device);destroy_fn(&ctx,nullptr);ctx=nullptr;}
        ffxCreateContextDescUpscale cd{};cd.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        cd.flags=FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION|(depth_inverted?FFX_UPSCALE_ENABLE_DEPTH_INVERTED:0)|
                 (hdr?FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE|FFX_UPSCALE_ENABLE_AUTO_EXPOSURE:FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE);
        if(getenv("FGO_FFX_DEBUG_CHECKING"))cd.flags|=FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
        cd.maxRenderSize={w,h};cd.maxUpscaleSize={ow,oh};cd.fpMessage=ffx_message;
        ffxCreateBackendVKDesc bd{};bd.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        bd.deviceContext={d->device,d->physical,d->fn.GetDeviceProcAddr};
        ffxCreateContextDescUpscaleVersion vd{};vd.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;vd.version=FFX_UPSCALER_VERSION;
        cd.header.pNext=&bd.header;bd.header.pNext=&vd.header;
        g_ffx_device=d;
        const ffxReturnCode_t r=create(&ctx,&cd.header,nullptr);
        if(r!=FFX_API_RETURN_OK||!ctx){ctx=nullptr;if(why){char m[96];snprintf(m,sizeof m,"ffxCreateContext (upscale) returned %u",(unsigned)r);*why=m;}return false;}
        ffxQueryGetProviderVersion pv{};pv.header.type=FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if(query(&ctx,&pv.header)==FFX_API_RETURN_OK&&pv.versionName)label_text=std::string("AMD FSR ")+pv.versionName;
        mw=w;mh=h;dw=ow;dh=oh;inv=depth_inverted;hdr_in=hdr;
        ffx_log(d,1,"AMD FSR SDK 2.4: context created for up to %ux%u -> %ux%u; provider \"%s\" (id %llx)",w,h,ow,oh,pv.versionName?pv.versionName:"?",(unsigned long long)pv.versionId);
        return true;
    }
    static FfxApiResource res(const UpscaleImage &i,uint32_t state,bool storage){
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.imageType=VK_IMAGE_TYPE_2D;ci.format=i.format;ci.extent={i.width,i.height,1};ci.mipLevels=1;ci.arrayLayers=1;
        ci.usage=VK_IMAGE_USAGE_SAMPLED_BIT|(storage?VK_IMAGE_USAGE_STORAGE_BIT:0);
        return ffxApiGetResourceVK((void*)i.image,ffxApiGetImageResourceDescriptionVK(i.image,ci,0),state);
    }
    bool record(VkCommandBuffer cmd,const Funcs &fn,const UpscaleFrame &f,std::string *why) override{
        if(!ctx){if(why)*why="no context";return false;}
        VkImageMemoryBarrier2 b[3]={};const UpscaleImage *in[3]={&f.color,&f.depth,&f.motion};
        auto transition=[&](VkImageLayout from,VkImageLayout to){
            for(int k=0;k<3;++k){VkImageMemoryBarrier2 &q=b[k];q={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
                q.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;q.srcAccessMask=VK_ACCESS_2_MEMORY_WRITE_BIT|VK_ACCESS_2_MEMORY_READ_BIT;
                q.dstStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;q.dstAccessMask=VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_MEMORY_WRITE_BIT;
                q.oldLayout=from;q.newLayout=to;q.image=in[k]->image;q.srcQueueFamilyIndex=q.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
                q.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};}
            VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};mb.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;mb.srcAccessMask=VK_ACCESS_2_MEMORY_WRITE_BIT;
            mb.dstStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;mb.dstAccessMask=VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_MEMORY_WRITE_BIT;
            VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.memoryBarrierCount=1;di.pMemoryBarriers=&mb;di.imageMemoryBarrierCount=3;di.pImageMemoryBarriers=b;fn.CmdPipelineBarrier2(cmd,&di);};
        transition(VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        ffxDispatchDescUpscale dd{};dd.header.type=FFX_API_DISPATCH_DESC_TYPE_UPSCALE;dd.commandList=(void*)cmd;
        dd.color=res(f.color,FFX_API_RESOURCE_STATE_COMPUTE_READ,false);dd.depth=res(f.depth,FFX_API_RESOURCE_STATE_COMPUTE_READ,false);
        dd.motionVectors=res(f.motion,FFX_API_RESOURCE_STATE_COMPUTE_READ,false);dd.output=res(f.output,FFX_API_RESOURCE_STATE_UNORDERED_ACCESS,true);
        dd.jitterOffset={f.jitter_x,f.jitter_y};dd.motionVectorScale={(float)f.render_w,(float)f.render_h};
        dd.renderSize={f.render_w,f.render_h};dd.upscaleSize={f.display_w,f.display_h};
        dd.enableSharpening=f.sharpness>0.0f;dd.sharpness=f.sharpness;dd.frameTimeDelta=f.frame_ms;dd.preExposure=1.0f;dd.reset=f.reset;
        dd.cameraNear=f.near_plane;dd.cameraFar=f.far_plane;dd.cameraFovAngleVertical=f.fov_y;dd.viewSpaceToMetersFactor=1.0f;
        dd.flags=hdr_in?0u:(uint32_t)FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
        const ffxReturnCode_t r=dispatch(&ctx,&dd.header);
        transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL);
        if(r!=FFX_API_RETURN_OK){if(why){char m[80];snprintf(m,sizeof m,"ffxDispatch (upscale) returned %u",(unsigned)r);*why=m;}return false;}
        return true;
    }
    void destroy() override{if(ctx){destroy_fn(&ctx,nullptr);ctx=nullptr;}}
    ~FfxBackend() override{destroy();if(dll)ffx_close(dll);}
};
UpscaleBackend *upscale_create_ffx(Device *d,std::string *why){
    const FfxLibrary m=ffx_open(why);if(!m)return nullptr;
    FfxBackend *b=new FfxBackend();b->d=d;b->dll=m;
    b->create=(PfnFfxCreateContext)ffx_entry(m,"ffxCreateContext");b->destroy_fn=(PfnFfxDestroyContext)ffx_entry(m,"ffxDestroyContext");
    b->query=(PfnFfxQuery)ffx_entry(m,"ffxQuery");b->dispatch=(PfnFfxDispatch)ffx_entry(m,"ffxDispatch");
    if(!b->create||!b->destroy_fn||!b->query||!b->dispatch){if(why)*why="the FSR API loader lacks its entry points";delete b;return nullptr;}
    /* the versions the SDK offers for this device (its own capability decision) */
    VkDeviceContext dc{d->device,d->physical,d->fn.GetDeviceProcAddr};
    uint64_t count=0;ffxQueryDescGetVersions q{};q.header.type=FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;q.createDescType=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;q.device=&dc;q.outputCount=&count;
    if(b->query(nullptr,&q.header)!=FFX_API_RETURN_OK||!count){if(why)*why="the FSR SDK offers no upscaler version for this device";delete b;return nullptr;}
    std::vector<uint64_t> ids(count);std::vector<const char*> names(count);q.versionIds=ids.data();q.versionNames=names.data();
    b->query(nullptr,&q.header);
    std::string list;for(uint64_t i=0;i<count;++i){list+=i?", ":"";list+=names[i]?names[i]:"?";}
    ffx_log(d,1,"AMD FSR SDK 2.4: upscaler versions offered for %s: %s ; the created one is logged with the context",d->device_name.c_str(),list.c_str());
    return b;
}
#endif
}
