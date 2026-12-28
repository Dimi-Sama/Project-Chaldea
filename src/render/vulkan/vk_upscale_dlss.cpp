/* Vulkan renderer: NVIDIA DLSS Super Resolution as a temporal reconstruction backend (vk_upscale.h).
 *
 * The official NVIDIA DLSS SDK (github.com/NVIDIA/DLSS, release 310.9.16, NVIDIA RTX SDKs license; never committed) is
 * linked from FGO_DLSS_ROOT (cmake/fgo-dlss.cmake): the NGX static library and headers; the DLSS runtime
 * (nvngx_dlss.dll / libnvidia-ngx-dlss.so) is loaded by NGX from the executable's folder or FGO_DLSS_RUNTIME_DIR.
 * Direct NGX Vulkan (not Streamline), which the SDK also ships for native Linux x86-64.
 *
 * Identification: the SDK's custom-engine path, NVSDK_NGX_VULKAN_Init_with_ProjectID with NVSDK_NGX_ENGINE_TYPE_CUSTOM and
 * this project's own GUID-like project ID (generated for this project; not an NVIDIA-issued application ID, and no other
 * application's identity). NGX writes its logs to the run folder.
 *
 * Contract (nvsdk_ngx_helpers_vk.h, NVSDK_NGX_VK_DLSS_Eval_Params): colour, depth and motion at render resolution in the
 * render sub-rectangle at the origin (InRenderSubrectDimensions per frame, the feature created for the full size: dynamic
 * resolution); motion vectors previous minus current scaled to render pixels by InMVScale (the capture stores UV units);
 * jitter in render pixels; reversed depth -> NVSDK_NGX_DLSS_Feature_Flags_DepthInverted; the game's final LDR picture ->
 * no IsHDR. Inputs are moved to SHADER_READ_ONLY_OPTIMAL for the evaluation and back to GENERAL; the output stays GENERAL.
 * The feature is created on the recording thread, with the command buffer being recorded, at the first evaluation. */
#include "vk_upscale.h"
#include <string>
#ifdef FGO_HAS_DLSS
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_vk.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif
#endif

namespace fgovk {
static bool dlss_wanted(){const char *u=getenv("FGO_VK_UPSCALER");return u&&!strcmp(u,"dlss");}
#ifndef FGO_HAS_DLSS
UpscaleBackend *upscale_create_dlss(Device *,uint32_t,std::string *why){if(why)*why="this build has no NVIDIA DLSS (FGO_DLSS_ROOT was not set at configure time)";return nullptr;}
void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &,std::vector<const char*> &){}
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &,std::vector<const char*> &){}
#else
static const char *const kProjectId="22d42b31-5b8c-4a9f-ad12-b74599466440"; /* this project's own custom-engine project ID */
static void dlss_log(Device *d,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);}
static std::wstring widen(const std::string &s){
#ifdef _WIN32
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0);std::wstring w(n>0?n-1:0,L'\0');if(n>1)MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,&w[0],n);return w;
#else
    std::wstring w;for(unsigned char c:s)w.push_back((wchar_t)c);return w;
#endif
}
static std::string exe_dir(){
#ifdef _WIN32
    char b[2048];DWORD n=GetModuleFileNameA(nullptr,b,sizeof b);std::string s(b,n);size_t k=s.find_last_of("\\/");return k==std::string::npos?".":s.substr(0,k);
#else
    char b[2048];ssize_t n=readlink("/proc/self/exe",b,sizeof b-1);if(n<=0)return ".";std::string s(b,(size_t)n);size_t k=s.find_last_of('/');return k==std::string::npos?".":s.substr(0,k);
#endif
}
static const char *ngx_result(NVSDK_NGX_Result r){
    switch(r){case NVSDK_NGX_Result_Success:return "success";case NVSDK_NGX_Result_FAIL_FeatureNotSupported:return "feature not supported";
        case NVSDK_NGX_Result_FAIL_PlatformError:return "platform error";case NVSDK_NGX_Result_FAIL_FeatureAlreadyExists:return "feature already exists";
        case NVSDK_NGX_Result_FAIL_FeatureNotFound:return "feature not found";case NVSDK_NGX_Result_FAIL_InvalidParameter:return "invalid parameter";
        case NVSDK_NGX_Result_FAIL_ScratchBufferTooSmall:return "scratch buffer too small";case NVSDK_NGX_Result_FAIL_NotInitialized:return "not initialized";
        case NVSDK_NGX_Result_FAIL_UnsupportedInputFormat:return "unsupported input format";case NVSDK_NGX_Result_FAIL_RWFlagMissing:return "read/write flag missing";
        case NVSDK_NGX_Result_FAIL_MissingInput:return "missing input";case NVSDK_NGX_Result_FAIL_UnableToInitializeFeature:return "unable to initialize feature";
        case NVSDK_NGX_Result_FAIL_OutOfDate:return "out of date";case NVSDK_NGX_Result_FAIL_OutOfGPUMemory:return "out of GPU memory";
        case NVSDK_NGX_Result_FAIL_UnsupportedFormat:return "unsupported format";case NVSDK_NGX_Result_FAIL_UnableToWriteToAppDataPath:return "cannot write the app data path";
        case NVSDK_NGX_Result_FAIL_UnsupportedParameter:return "unsupported parameter";case NVSDK_NGX_Result_FAIL_Denied:return "denied";
        case NVSDK_NGX_Result_FAIL_NotImplemented:return "not implemented";default:return "failure";}
}
/* NGX's own Vulkan extensions, enabled at instance / device creation when DLSS is selected and the driver has them */
/* Enabled whenever DLSS is built in and the driver offers them (not only when DLSS is chosen at start), so the in-game
   menu can switch to DLSS live; FGO_VK_NGX_EXTENSIONS=0 keeps them off unless DLSS is chosen at start. */
static void ngx_extensions(bool device,const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable){
    {const char *x=getenv("FGO_VK_NGX_EXTENSIONS");if(x&&!strcmp(x,"0")&&!dlss_wanted())return;}
    unsigned int ic=0,dc=0;const char **ie=nullptr,**de=nullptr;
    if(NVSDK_NGX_VULKAN_RequiredExtensions(&ic,&ie,&dc,&de)!=NVSDK_NGX_Result_Success)return;
    const unsigned int n=device?dc:ic;const char **list=device?de:ie;
    for(unsigned int i=0;i<n;++i){const char *x=list[i];bool present=false,already=false;
        /* the device enables Vulkan 1.2's core bufferDeviceAddress: the EXT form must not be enabled with it (VUID 04748) */
        if(device&&!strcmp(x,"VK_EXT_buffer_device_address"))continue;
        for(auto &p:have)if(!strcmp(p.extensionName,x))present=true;for(const char *e:enable)if(!strcmp(e,x))already=true;
        if(present&&!already)enable.push_back(x);}
}
void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable){ngx_extensions(false,have,enable);}
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable){ngx_extensions(true,have,enable);}

struct DlssBackend : UpscaleBackend {
    Device *d=nullptr; bool ngx=false; NVSDK_NGX_Parameter *params=nullptr; NVSDK_NGX_Handle *feature=nullptr;
    NVSDK_NGX_PerfQuality_Value quality=NVSDK_NGX_PerfQuality_Value_MaxQuality; const char *quality_name="Quality";
    uint32_t want_w=0,want_h=0,disp_w=0,disp_h=0; bool want_inv=false,want_hdr=false;
    uint32_t made_w=0,made_h=0,made_dw=0,made_dh=0; bool made_inv=false,made_hdr=false;
    std::string label_text; float opt_scale=0; bool dlaa=false;
    float optimal_scale() const override{return opt_scale;}
    int kind() const override{return UPSCALER_DLSS;}
    const char *label() const override{return label_text.c_str();}
    bool ensure(uint32_t mw,uint32_t mh,uint32_t dw,uint32_t dh,bool inv,bool hdr,std::string *why) override{
        if(feature&&(mw!=made_w||mh!=made_h||dw!=made_dw||dh!=made_dh||inv!=made_inv||hdr!=made_hdr)){
            if(why)*why="the output size or the depth convention changed after the DLSS feature was created (restart to apply)";return false;}
        want_w=mw;want_h=mh;disp_w=dw;disp_h=dh;want_inv=inv;want_hdr=hdr;return true;
    }
    bool record(VkCommandBuffer cmd,const Funcs &fn,const UpscaleFrame &f,std::string *why) override{
        if(!feature){ /* created with the command buffer being recorded (the SDK records its initialisation into it) */
            NVSDK_NGX_DLSS_Create_Params cp{};cp.Feature.InWidth=want_w;cp.Feature.InHeight=want_h;cp.Feature.InTargetWidth=disp_w;cp.Feature.InTargetHeight=disp_h;
            cp.Feature.InPerfQualityValue=quality;
            cp.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_MVLowRes|(want_inv?NVSDK_NGX_DLSS_Feature_Flags_DepthInverted:0)|
                                    (want_hdr?NVSDK_NGX_DLSS_Feature_Flags_IsHDR|NVSDK_NGX_DLSS_Feature_Flags_AutoExposure:0);
            const NVSDK_NGX_Result r=NGX_VULKAN_CREATE_DLSS_EXT1(d->device,cmd,1,1,&feature,params,&cp);
            if(NVSDK_NGX_FAILED(r)){feature=nullptr;if(why)*why=std::string("DLSS feature creation: ")+ngx_result(r);return false;}
            made_w=want_w;made_h=want_h;made_dw=disp_w;made_dh=disp_h;made_inv=want_inv;made_hdr=want_hdr;}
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
        const VkImageSubresourceRange sr{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        NVSDK_NGX_Resource_VK rc=NVSDK_NGX_Create_ImageView_Resource_VK(f.color.view,f.color.image,sr,f.color.format,f.color.width,f.color.height,false);
        NVSDK_NGX_Resource_VK rd=NVSDK_NGX_Create_ImageView_Resource_VK(f.depth.view,f.depth.image,sr,f.depth.format,f.depth.width,f.depth.height,false);
        NVSDK_NGX_Resource_VK rm=NVSDK_NGX_Create_ImageView_Resource_VK(f.motion.view,f.motion.image,sr,f.motion.format,f.motion.width,f.motion.height,false);
        NVSDK_NGX_Resource_VK ro=NVSDK_NGX_Create_ImageView_Resource_VK(f.output.view,f.output.image,sr,f.output.format,f.output.width,f.output.height,true);
        NVSDK_NGX_VK_DLSS_Eval_Params ep{};ep.Feature.pInColor=&rc;ep.Feature.pInOutput=&ro;ep.pInDepth=&rd;ep.pInMotionVectors=&rm;
        ep.InJitterOffsetX=f.jitter_x;ep.InJitterOffsetY=f.jitter_y;ep.InRenderSubrectDimensions={f.render_w,f.render_h};ep.InReset=f.reset?1:0;
        ep.InMVScaleX=(float)f.render_w;ep.InMVScaleY=(float)f.render_h;ep.InFrameTimeDeltaInMsec=f.frame_ms;ep.InPreExposure=1.0f;ep.InExposureScale=1.0f;
        const NVSDK_NGX_Result r=NGX_VULKAN_EVALUATE_DLSS_EXT(cmd,feature,params,&ep);
        transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL);
        if(NVSDK_NGX_FAILED(r)){if(why)*why=std::string("DLSS evaluation: ")+ngx_result(r);return false;}
        return true;
    }
    void destroy() override{
        if(feature){NVSDK_NGX_VULKAN_ReleaseFeature(feature);feature=nullptr;}
        if(params){NVSDK_NGX_VULKAN_DestroyParameters(params);params=nullptr;}
        if(ngx){NVSDK_NGX_VULKAN_Shutdown1(d->device);ngx=false;}
    }
    ~DlssBackend() override{destroy();}
};

UpscaleBackend *upscale_create_dlss(Device *d,uint32_t quality,std::string *why){
    if(d->props.vendorID!=0x10DE){if(why)*why="not an NVIDIA GPU";return nullptr;}
    DlssBackend *b=new DlssBackend();b->d=d;
    const std::string data=d->capture_dir.empty()?std::string("."):d->capture_dir;const std::wstring wdata=widen(data);
    /* where NGX looks for the DLSS runtime besides the executable's folder */
    /* FGO_DLSS_RUNTIME_DIR (a developer override), then the runtime bundled with the package: <package>/lib/dlss, found from
       the executable's own location (never the working directory), then the executable's folder */
    std::vector<std::wstring> paths;if(const char *p=getenv("FGO_DLSS_RUNTIME_DIR"))paths.push_back(widen(p));
    paths.push_back(widen(exe_dir()+"/../lib/dlss"));paths.push_back(widen(exe_dir()));
    std::vector<const wchar_t*> ptrs;for(auto &p:paths)ptrs.push_back(p.c_str());
    NVSDK_NGX_FeatureCommonInfo fi{};fi.PathListInfo.Path=ptrs.data();fi.PathListInfo.Length=(unsigned int)ptrs.size();
    NVSDK_NGX_Result r=NVSDK_NGX_VULKAN_Init_with_ProjectID(kProjectId,NVSDK_NGX_ENGINE_TYPE_CUSTOM,"0.3.1",wdata.c_str(),d->instance,d->physical,d->device,
                                                            d->fn.GetInstanceProcAddr,d->fn.GetDeviceProcAddr,&fi);
    if(NVSDK_NGX_FAILED(r)){if(why)*why=std::string("NGX initialisation: ")+ngx_result(r);delete b;return nullptr;}
    b->ngx=true;
    r=NVSDK_NGX_VULKAN_GetCapabilityParameters(&b->params);
    if(NVSDK_NGX_FAILED(r)||!b->params){if(why)*why=std::string("NGX capability parameters: ")+ngx_result(r);delete b;return nullptr;}
    int available=0,needs_driver=0,init_result=0;
    NVSDK_NGX_Parameter_GetI(b->params,NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,&needs_driver);
    if(NVSDK_NGX_FAILED(NVSDK_NGX_Parameter_GetI(b->params,NVSDK_NGX_Parameter_SuperSampling_Available,&available))||!available){
        NVSDK_NGX_Parameter_GetI(b->params,NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult,&init_result);
        if(why){char m[200];snprintf(m,sizeof m,"DLSS Super Resolution not available (feature init result 0x%x%s)",(unsigned)init_result,needs_driver?", the driver needs an update":"");*why=m;}
        delete b;return nullptr;}
    /* quality: the settings' preset; native = DLAA, NVIDIA's native-resolution mode (input = output size, its own
       PerfQuality value; not Quality at a reduced size) */
    if(quality==1){b->quality=NVSDK_NGX_PerfQuality_Value_DLAA;b->quality_name="DLAA";}
    else if(quality==3){b->quality=NVSDK_NGX_PerfQuality_Value_Balanced;b->quality_name="Balanced";}
    else if(quality==4){b->quality=NVSDK_NGX_PerfQuality_Value_MaxPerf;b->quality_name="Performance";}
    else if(quality==5){b->quality=NVSDK_NGX_PerfQuality_Value_UltraPerformance;b->quality_name="Ultra Performance";}
    b->label_text=quality==1?std::string("NVIDIA DLAA (DLSS, native resolution)"):std::string("NVIDIA DLSS Super Resolution (")+b->quality_name+")";
    /* the SDK's own render size for this output and preset: the 3D scale the preset uses (optimal_scale). A preset the
       runtime cannot serve (no optimal size, e.g. DLAA on a runtime without it) makes the backend unavailable, so the
       previous mode stays and the menu shows the reason. */
    {unsigned ow=0,oh=0,xw=0,xh=0,nw=0,nh=0;float sh=0;const unsigned W=d->desc.width,H=d->desc.height;
     const NVSDK_NGX_Result r=NGX_DLSS_GET_OPTIMAL_SETTINGS(b->params,W,H,b->quality,&ow,&oh,&xw,&xh,&nw,&nh,&sh);
     if(NVSDK_NGX_FAILED(r)||!ow||!oh){if(why)*why=std::string("NVIDIA DLSS: no ")+b->quality_name+" render size for this output ("+ngx_result(r)+")";delete b;return nullptr;}
     if(quality==1&&(ow!=W||oh!=H)){if(why){char m[160];snprintf(m,sizeof m,"NVIDIA DLAA: the runtime recommends %ux%u, not the native %ux%u",ow,oh,W,H);*why=m;}delete b;return nullptr;}
     if(quality)b->opt_scale=(float)ow/(float)W;
     dlss_log(d,1,"NVIDIA DLSS: %s for %ux%u renders %ux%u (dynamic range %ux%u..%ux%u): 3D scale %.4f",b->quality_name,W,H,ow,oh,nw,nh,xw,xh,(double)((float)ow/(float)W));
     /* DLAA offered by this runtime (the menu's DLAA entry) */
     unsigned aw=0,ah=0;if(NVSDK_NGX_SUCCEED(NGX_DLSS_GET_OPTIMAL_SETTINGS(b->params,W,H,NVSDK_NGX_PerfQuality_Value_DLAA,&aw,&ah,&xw,&xh,&nw,&nh,&sh))&&aw==W&&ah==H)b->dlaa=true;}
    dlss_log(d,1,"NVIDIA DLSS Super Resolution available (NGX, custom engine project ID %s; logs in %s); DLAA at %ux%u offered by the runtime: %s",
             kProjectId,data.c_str(),d->desc.width,d->desc.height,b->dlaa?"yes":"no");
    return b;
}
#endif
}
