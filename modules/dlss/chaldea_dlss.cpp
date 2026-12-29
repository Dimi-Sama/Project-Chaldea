/* SPDX-License-Identifier: MIT
 * The DLSS module (chaldea_dlss.h): NVIDIA DLSS Super Resolution and DLAA through NGX for Vulkan.
 *
 * Built with the official NVIDIA DLSS SDK (github.com/NVIDIA/DLSS, release 310.9.16, NVIDIA RTX SDKs license; never
 * committed): its headers and the NGX static library. NVIDIA's DLSS runtime itself (nvngx_dlss.dll /
 * libnvidia-ngx-dlss.so.<version>) is a file of its own that NGX loads from the folders the caller names.
 *
 * Contract (nvsdk_ngx_helpers_vk.h, NVSDK_NGX_VK_DLSS_Eval_Params): colour, depth and motion in the sub-rectangle at the
 * origin (InRenderSubrectDimensions per frame, the feature created for the full size: dynamic resolution). */
#include "chaldea_dlss.h"
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_vk.h"
#ifdef _WIN32
#include <windows.h>
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C" __attribute__((visibility("default")))
#endif

struct chaldea_dlss {
    VkDevice device=VK_NULL_HANDLE;bool ngx=false;NVSDK_NGX_Parameter *params=nullptr;NVSDK_NGX_Handle *feature=nullptr;
    NVSDK_NGX_PerfQuality_Value quality=NVSDK_NGX_PerfQuality_Value_MaxQuality;
};

namespace {
int refuse(char *why,size_t size,const char *format,...){if(why&&size){va_list a;va_start(a,format);vsnprintf(why,size,format,a);va_end(a);}return 0;}
std::wstring widen(const std::string &s){
#ifdef _WIN32
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0);std::wstring w(n>0?n-1:0,L'\0');if(n>1)MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,&w[0],n);return w;
#else
    std::wstring w;for(unsigned char c:s)w.push_back((wchar_t)c);return w;
#endif
}
const char *result(NVSDK_NGX_Result r){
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

int extensions(int device,const char *const **names,uint32_t *count){
    unsigned int ic=0,dc=0;const char **ie=nullptr,**de=nullptr;
    if(NVSDK_NGX_VULKAN_RequiredExtensions(&ic,&ie,&dc,&de)!=NVSDK_NGX_Result_Success)return 0;
    *names=device?de:ie;*count=device?dc:ic;return 1;
}

void close(chaldea_dlss *d){
    if(!d)return;
    if(d->feature)NVSDK_NGX_VULKAN_ReleaseFeature(d->feature);
    if(d->params)NVSDK_NGX_VULKAN_DestroyParameters(d->params);
    if(d->ngx)NVSDK_NGX_VULKAN_Shutdown1(d->device);
    delete d;
}

chaldea_dlss *open(const chaldea_dlss_open_info *o,chaldea_dlss_sizes *sizes,char *why,size_t why_size){
    chaldea_dlss *d=new chaldea_dlss();d->device=o->device;
    auto fail=[&](const std::string &text){refuse(why,why_size,"%s",text.c_str());close(d);return (chaldea_dlss*)nullptr;};
    std::vector<std::wstring> dirs;for(uint32_t i=0;i<o->runtime_dir_count;++i)dirs.push_back(widen(o->runtime_dirs[i]));
    std::vector<const wchar_t*> list;for(auto &p:dirs)list.push_back(p.c_str());
    const std::wstring logs=widen(o->log_dir);
    NVSDK_NGX_FeatureCommonInfo info{};info.PathListInfo.Path=list.data();info.PathListInfo.Length=(unsigned int)list.size();
    NVSDK_NGX_Result r=NVSDK_NGX_VULKAN_Init_with_ProjectID(o->project_id,NVSDK_NGX_ENGINE_TYPE_CUSTOM,o->engine_version,logs.c_str(),
        o->instance,o->physical,o->device,o->get_instance_proc,o->get_device_proc,&info);
    if(NVSDK_NGX_FAILED(r))return fail(std::string("NGX initialisation: ")+result(r));
    d->ngx=true;
    r=NVSDK_NGX_VULKAN_GetCapabilityParameters(&d->params);
    if(NVSDK_NGX_FAILED(r)||!d->params)return fail(std::string("NGX capability parameters: ")+result(r));
    int available=0,old_driver=0,init=0;
    NVSDK_NGX_Parameter_GetI(d->params,NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,&old_driver);
    if(NVSDK_NGX_FAILED(NVSDK_NGX_Parameter_GetI(d->params,NVSDK_NGX_Parameter_SuperSampling_Available,&available))||!available){
        NVSDK_NGX_Parameter_GetI(d->params,NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult,&init);
        char m[200];snprintf(m,sizeof m,"DLSS Super Resolution not available (feature init result 0x%x%s)",(unsigned)init,old_driver?", the driver needs an update":"");
        return fail(m);}
    /* native = DLAA, NVIDIA's native-resolution mode with a value of its own */
    const char *name="Quality";
    if(o->quality==CHALDEA_DLSS_NATIVE){d->quality=NVSDK_NGX_PerfQuality_Value_DLAA;name="DLAA";}
    else if(o->quality==CHALDEA_DLSS_BALANCED){d->quality=NVSDK_NGX_PerfQuality_Value_Balanced;name="Balanced";}
    else if(o->quality==CHALDEA_DLSS_PERFORMANCE){d->quality=NVSDK_NGX_PerfQuality_Value_MaxPerf;name="Performance";}
    else if(o->quality==CHALDEA_DLSS_ULTRA_PERFORMANCE){d->quality=NVSDK_NGX_PerfQuality_Value_UltraPerformance;name="Ultra Performance";}
    const unsigned W=o->output_width,H=o->output_height;unsigned w=0,h=0,xw=0,xh=0,nw=0,nh=0;float sharpness=0;
    r=NGX_DLSS_GET_OPTIMAL_SETTINGS(d->params,W,H,d->quality,&w,&h,&xw,&xh,&nw,&nh,&sharpness);
    /* a preset the runtime cannot serve, such as DLAA on a runtime without it */
    if(NVSDK_NGX_FAILED(r)||!w||!h)return fail(std::string("NVIDIA DLSS: no ")+name+" render size for this output ("+result(r)+")");
    if(o->quality==CHALDEA_DLSS_NATIVE&&(w!=W||h!=H)){
        char m[160];snprintf(m,sizeof m,"NVIDIA DLAA: the runtime recommends %ux%u, not the native %ux%u",w,h,W,H);return fail(m);}
    *sizes={w,h,nw,nh,xw,xh,0};
    sizes->native_offered=NVSDK_NGX_SUCCEED(NGX_DLSS_GET_OPTIMAL_SETTINGS(d->params,W,H,NVSDK_NGX_PerfQuality_Value_DLAA,&w,&h,&xw,&xh,&nw,&nh,&sharpness))&&w==W&&h==H;
    return d;
}

int create(chaldea_dlss *d,VkCommandBuffer cmd,const chaldea_dlss_feature_info *f,char *why,size_t why_size){
    if(d->feature)return refuse(why,why_size,"the DLSS feature exists already");
    NVSDK_NGX_DLSS_Create_Params p{};p.Feature.InWidth=f->render_width;p.Feature.InHeight=f->render_height;
    p.Feature.InTargetWidth=f->output_width;p.Feature.InTargetHeight=f->output_height;p.Feature.InPerfQualityValue=d->quality;
    p.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_MVLowRes|(f->depth_inverted?NVSDK_NGX_DLSS_Feature_Flags_DepthInverted:0)|
                           (f->hdr?NVSDK_NGX_DLSS_Feature_Flags_IsHDR|NVSDK_NGX_DLSS_Feature_Flags_AutoExposure:0);
    const NVSDK_NGX_Result r=NGX_VULKAN_CREATE_DLSS_EXT1(d->device,cmd,1,1,&d->feature,d->params,&p);
    if(NVSDK_NGX_FAILED(r)){d->feature=nullptr;return refuse(why,why_size,"DLSS feature creation: %s",result(r));}
    return 1;
}

int evaluate(chaldea_dlss *d,VkCommandBuffer cmd,const chaldea_dlss_frame *f,char *why,size_t why_size){
    if(!d->feature)return refuse(why,why_size,"no DLSS feature");
    auto wrap=[](const chaldea_dlss_image &i,bool write){
        return NVSDK_NGX_Create_ImageView_Resource_VK(i.view,i.image,VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},i.format,i.width,i.height,write);};
    NVSDK_NGX_Resource_VK color=wrap(f->color,false),depth=wrap(f->depth,false),motion=wrap(f->motion,false),output=wrap(f->output,true);
    NVSDK_NGX_VK_DLSS_Eval_Params p{};p.Feature.pInColor=&color;p.Feature.pInOutput=&output;p.pInDepth=&depth;p.pInMotionVectors=&motion;
    p.InJitterOffsetX=f->jitter_x;p.InJitterOffsetY=f->jitter_y;p.InRenderSubrectDimensions={f->render_width,f->render_height};p.InReset=f->reset?1:0;
    p.InMVScaleX=f->motion_scale_x;p.InMVScaleY=f->motion_scale_y;p.InFrameTimeDeltaInMsec=f->frame_ms;p.InPreExposure=1.0f;p.InExposureScale=1.0f;
    const NVSDK_NGX_Result r=NGX_VULKAN_EVALUATE_DLSS_EXT(cmd,d->feature,d->params,&p);
    return NVSDK_NGX_FAILED(r)?refuse(why,why_size,"DLSS evaluation: %s",result(r)):1;
}

const chaldea_dlss_api api={CHALDEA_DLSS_ABI,(uint32_t)sizeof(chaldea_dlss_api),extensions,open,create,evaluate,close};
}

EXPORT const chaldea_dlss_api *chaldea_dlss_get(uint32_t abi){return abi==CHALDEA_DLSS_ABI?&api:nullptr;}
