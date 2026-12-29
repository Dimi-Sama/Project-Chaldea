/* Vulkan renderer: NVIDIA DLSS Super Resolution as a temporal reconstruction backend (vk_upscale.h).
 *
 * No NVIDIA code is in this program. All of it is in the DLSS module (modules/dlss, chaldea_dlss.h: a file and a licence
 * of its own), loaded here at run time when it is present: from FGO_DLSS_MODULE, the executable's folder or
 * <package>/lib/dlss. NVIDIA's DLSS runtime (nvngx_dlss.dll / libnvidia-ngx-dlss.so.<version>) is a second file, which the
 * launcher downloads from NVIDIA; NGX looks for it in FGO_DLSS_RUNTIME_DIR and in the same folders.
 *
 * Identification: NGX's custom-engine path with this project's own GUID-like project ID (generated for this project; not an
 * NVIDIA-issued application ID, and no other application's identity). NGX writes its logs to the run folder.
 *
 * Contract: colour, depth and motion at render resolution in the render sub-rectangle at the origin (dynamic resolution);
 * motion vectors previous minus current scaled to render pixels (the capture stores UV units); jitter in render pixels; the
 * game's final LDR picture -> not HDR. Inputs are moved to SHADER_READ_ONLY_OPTIMAL for the evaluation and back to GENERAL;
 * the output stays GENERAL. The feature is created on the recording thread, with the command buffer being recorded, at the
 * first evaluation. */
#include "vk_upscale.h"
#include "../../../modules/dlss/chaldea_dlss.h"
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace fgovk {
static bool dlss_wanted(){const char *u=getenv("FGO_VK_UPSCALER");return u&&!strcmp(u,"dlss");}
static const char *const kProjectId="22d42b31-5b8c-4a9f-ad12-b74599466440"; /* this project's own custom-engine project ID */
static void dlss_log(Device *d,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);}
#ifdef _WIN32
static std::wstring widen(const std::string &s){
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0);std::wstring w(n>0?n-1:0,L'\0');if(n>1)MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,&w[0],n);return w;
}
static std::string narrow(const std::wstring &s){
    int n=WideCharToMultiByte(CP_UTF8,0,s.c_str(),-1,nullptr,0,nullptr,nullptr);std::string r(n>0?n-1:0,'\0');if(n>1)WideCharToMultiByte(CP_UTF8,0,s.c_str(),-1,&r[0],n,nullptr,nullptr);return r;
}
#endif
static std::string exe_dir(){
#ifdef _WIN32
    wchar_t b[2048];DWORD n=GetModuleFileNameW(nullptr,b,2048);std::string s=narrow(std::wstring(b,n));size_t k=s.find_last_of("\\/");return k==std::string::npos?".":s.substr(0,k);
#else
    char b[2048];ssize_t n=readlink("/proc/self/exe",b,sizeof b-1);if(n<=0)return ".";std::string s(b,(size_t)n);size_t k=s.find_last_of('/');return k==std::string::npos?".":s.substr(0,k);
#endif
}
/* found from the executable's own location, never the working directory */
static std::vector<std::string> dlss_dirs(const char *first){std::vector<std::string> v;if(first)v.push_back(first);v.push_back(exe_dir());v.push_back(exe_dir()+"/../lib/dlss");return v;}
static bool dlss_runtime_in(const std::string &dir){
#ifdef _WIN32
    return GetFileAttributesW(widen(dir+"/nvngx_dlss.dll").c_str())!=INVALID_FILE_ATTRIBUTES;
#else
    bool found=false;if(DIR *d=opendir(dir.c_str())){while(dirent *e=readdir(d))if(!strncmp(e->d_name,"libnvidia-ngx-dlss.so",21))found=true;closedir(d);}return found;
#endif
}
/* The module, loaded once and kept until the process ends (NGX's threads may outlive a feature). */
static const chaldea_dlss_api *dlss_module(std::string *why=nullptr){
    static std::string problem;
    static const chaldea_dlss_api *const api=[]()->const chaldea_dlss_api*{
        std::vector<std::string> files;if(const char *p=getenv("FGO_DLSS_MODULE"))files.push_back(p);
#ifdef _WIN32
        for(auto &d:dlss_dirs(nullptr))files.push_back(d+"\\chaldea_dlss.dll");
#else
        for(auto &d:dlss_dirs(nullptr))files.push_back(d+"/libchaldea_dlss.so");
#endif
        problem="this package has no DLSS module";
        for(auto &f:files){chaldea_dlss_get_fn get=nullptr;
#ifdef _WIN32
            HMODULE m=LoadLibraryExW(widen(f).c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
            if(!m){const DWORD e=GetLastError();if(e!=ERROR_MOD_NOT_FOUND&&e!=ERROR_PATH_NOT_FOUND)problem="the DLSS module cannot be loaded (error "+std::to_string(e)+")";continue;}
            get=(chaldea_dlss_get_fn)GetProcAddress(m,CHALDEA_DLSS_ENTRY);
#else
            if(access(f.c_str(),F_OK))continue;
            void *m=dlopen(f.c_str(),RTLD_NOW|RTLD_LOCAL);if(!m){const char *e=dlerror();problem=std::string("the DLSS module cannot be loaded: ")+(e?e:"?");continue;}
            get=(chaldea_dlss_get_fn)dlsym(m,CHALDEA_DLSS_ENTRY);
#endif
            const chaldea_dlss_api *a=get?get(CHALDEA_DLSS_ABI):nullptr;
            if(a&&a->abi==CHALDEA_DLSS_ABI&&a->size>=sizeof(chaldea_dlss_api)){problem.clear();return a;}
            problem="the DLSS module is of another version";}
        return nullptr;}();
    if(!api&&why)*why=problem;
    return api;
}
bool upscale_dlss_module_present(){return dlss_module()!=nullptr;}

/* NGX's own Vulkan extensions: enabled whenever the module is there and the driver offers them (not only when DLSS is chosen
   at start), so the in-game menu can switch to DLSS live; FGO_VK_NGX_EXTENSIONS=0 keeps them off unless DLSS is chosen at start. */
static void ngx_extensions(bool device,const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable){
    {const char *x=getenv("FGO_VK_NGX_EXTENSIONS");if(x&&!strcmp(x,"0")&&!dlss_wanted())return;}
    const chaldea_dlss_api *api=dlss_module();const char *const *list=nullptr;uint32_t n=0;
    if(!api||!api->extensions(device,&list,&n))return;
    for(uint32_t i=0;i<n;++i){const char *x=list[i];bool present=false,already=false;
        /* the device enables Vulkan 1.2's core bufferDeviceAddress: the EXT form must not be enabled with it (VUID 04748) */
        if(device&&!strcmp(x,"VK_EXT_buffer_device_address"))continue;
        for(auto &p:have)if(!strcmp(p.extensionName,x))present=true;for(const char *e:enable)if(!strcmp(e,x))already=true;
        if(present&&!already)enable.push_back(x);}
}
void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable){ngx_extensions(false,have,enable);}
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable){ngx_extensions(true,have,enable);}

struct DlssBackend : UpscaleBackend {
    Device *d=nullptr; const chaldea_dlss_api *api=nullptr; chaldea_dlss *dlss=nullptr; bool made=false;
    chaldea_dlss_feature_info want{},have{}; std::string label_text; float opt_scale=0;
    float optimal_scale() const override{return opt_scale;}
    int kind() const override{return UPSCALER_DLSS;}
    const char *label() const override{return label_text.c_str();}
    bool ensure(uint32_t mw,uint32_t mh,uint32_t dw,uint32_t dh,bool inv,bool hdr,std::string *why) override{
        want={mw,mh,dw,dh,inv?1u:0u,hdr?1u:0u};
        if(made&&memcmp(&want,&have,sizeof want)){
            if(why)*why="the output size or the depth convention changed after the DLSS feature was created (restart to apply)";return false;}
        return true;
    }
    bool record(VkCommandBuffer cmd,const Funcs &fn,const UpscaleFrame &f,std::string *why) override{
        char reason[256]="";
        if(!made){ /* created with the command buffer being recorded (the SDK records its initialisation into it) */
            if(!api->create(dlss,cmd,&want,reason,sizeof reason)){if(why)*why=reason;return false;}
            made=true;have=want;}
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
        auto image=[](const UpscaleImage &i){return chaldea_dlss_image{i.image,i.view,i.format,i.width,i.height};};
        chaldea_dlss_frame q{};q.color=image(f.color);q.depth=image(f.depth);q.motion=image(f.motion);q.output=image(f.output);
        q.render_width=f.render_w;q.render_height=f.render_h;q.jitter_x=f.jitter_x;q.jitter_y=f.jitter_y;
        q.motion_scale_x=(float)f.render_w;q.motion_scale_y=(float)f.render_h;q.frame_ms=f.frame_ms;q.reset=f.reset?1:0;
        const bool ok=api->evaluate(dlss,cmd,&q,reason,sizeof reason)!=0;
        transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL);
        if(!ok&&why)*why=reason;
        return ok;
    }
    void destroy() override{if(dlss){api->close(dlss);dlss=nullptr;made=false;}}
    ~DlssBackend() override{destroy();}
};

UpscaleBackend *upscale_create_dlss(Device *d,uint32_t quality,std::string *why){
    if(d->props.vendorID!=0x10DE){if(why)*why="not an NVIDIA GPU";return nullptr;}
    const chaldea_dlss_api *api=dlss_module(why);if(!api)return nullptr;
    const std::string data=d->capture_dir.empty()?std::string("."):d->capture_dir;
    const std::vector<std::string> dirs=dlss_dirs(getenv("FGO_DLSS_RUNTIME_DIR"));
    std::vector<const char*> list;bool runtime=false;for(auto &p:dirs){list.push_back(p.c_str());runtime|=dlss_runtime_in(p);}
    /* the settings' presets: 0 follows the 3D scale (Quality), 1 native, 2 quality, 3 balanced, 4 performance, 5 ultra */
    static const struct{uint32_t value;const char *name;} presets[]={{CHALDEA_DLSS_QUALITY,"Quality"},{CHALDEA_DLSS_NATIVE,"DLAA"},{CHALDEA_DLSS_QUALITY,"Quality"},
        {CHALDEA_DLSS_BALANCED,"Balanced"},{CHALDEA_DLSS_PERFORMANCE,"Performance"},{CHALDEA_DLSS_ULTRA_PERFORMANCE,"Ultra Performance"}};
    const auto &preset=presets[quality<=5?quality:0];const uint32_t W=d->desc.width,H=d->desc.height;
    chaldea_dlss_open_info o{};o.instance=d->instance;o.physical=d->physical;o.device=d->device;
    o.get_instance_proc=d->fn.GetInstanceProcAddr;o.get_device_proc=d->fn.GetDeviceProcAddr;
    o.project_id=kProjectId;o.engine_version="0.3.1";o.log_dir=data.c_str();o.runtime_dirs=list.data();o.runtime_dir_count=(uint32_t)list.size();
    o.output_width=W;o.output_height=H;o.quality=preset.value;
    chaldea_dlss_sizes s{};char reason[256]="";chaldea_dlss *made=api->open(&o,&s,reason,sizeof reason);
    /* A preset the runtime cannot serve makes the backend unavailable, so the previous mode stays and the menu shows the reason. */
    if(!made){if(why)*why=runtime?reason:"NVIDIA's DLSS file is not here yet: choose DLSS in the launcher's Settings, it downloads it";return nullptr;}
    DlssBackend *b=new DlssBackend();b->d=d;b->api=api;b->dlss=made;
    b->label_text=quality==1?std::string("NVIDIA DLAA (DLSS, native resolution)"):std::string("NVIDIA DLSS Super Resolution (")+preset.name+")";
    /* the SDK's own render size for this output and preset: the 3D scale the preset uses */
    if(quality)b->opt_scale=(float)s.width/(float)W;
    dlss_log(d,1,"NVIDIA DLSS: %s for %ux%u renders %ux%u (dynamic range %ux%u..%ux%u): 3D scale %.4f",preset.name,W,H,s.width,s.height,
             s.min_width,s.min_height,s.max_width,s.max_height,(double)((float)s.width/(float)W));
    dlss_log(d,1,"NVIDIA DLSS Super Resolution available (NGX, custom engine project ID %s; logs in %s); DLAA at %ux%u offered by the runtime: %s",
             kProjectId,data.c_str(),W,H,s.native_offered?"yes":"no");
    return b;
}
}
