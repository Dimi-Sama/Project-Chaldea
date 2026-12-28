/* The Vulkan instance: the loader, the validation layer and what other programs put in this process (src/runtime-rs/src/vulkan/instance.rs is the Rust version). */
#include "vk_internal.h"
#include "vk_upscale.h"
#include <algorithm>
#ifdef _WIN32
#include <psapi.h>
#elif defined(FGO_PS4)
#include <unistd.h>
#else
#include <dlfcn.h>
#include <link.h>
#include <unistd.h>
#endif
using namespace fgovk;

/* The Vulkan layers active in this process, as evidence rather than inferred from the environment: every loaded library
   other than the loader and the drivers (vk_icdGetInstanceProcAddr) that exports a layer entry point (vkNegotiateLoaderLayerInterfaceVersion, or the older
   vkEnumerateInstanceLayerProperties) is a layer the loader has loaded (implicit layers such as overlays and capture
   tools included). File names, comma-separated; "" when none. */
static std::string loaded_layer_libraries() {
    std::string out;
    auto add = [&](const char *path) {
        const char *base = path; for (const char *p = path; *p; ++p) if (*p == '/' || *p == '\\') base = p + 1;
        if (!out.empty()) out += ",";
        out += base;
    };
#ifdef _WIN32
    HMODULE mods[1024]; DWORD bytes = 0;
    if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &bytes))
        for (DWORD i = 0; i < bytes / sizeof(HMODULE) && i < 1024; ++i)
            if (mods[i] != GetModuleHandleA("vulkan-1.dll") && !GetProcAddress(mods[i], "vk_icdGetInstanceProcAddr") &&
                (GetProcAddress(mods[i], "vkNegotiateLoaderLayerInterfaceVersion") || GetProcAddress(mods[i], "vkEnumerateInstanceLayerProperties"))) {
                char name[MAX_PATH]; if (GetModuleFileNameA(mods[i], name, sizeof name)) add(name); }
#elif defined(FGO_PS4)
    (void)add; /* the Vulkan implementation is linked into the program: no layer can be loaded */
#else
    struct Ctx { std::vector<std::string> paths; } ctx;
    dl_iterate_phdr([](struct dl_phdr_info *info, size_t, void *u) -> int {
        if (info->dlpi_name && *info->dlpi_name) ((Ctx *)u)->paths.push_back(info->dlpi_name); return 0; }, &ctx);
    for (auto &p : ctx.paths) {
        if (p.find("libvulkan.so") != std::string::npos) continue; /* the loader itself */
        if (void *h = dlopen(p.c_str(), RTLD_NOW | RTLD_NOLOAD)) {
            if (!dlsym(h, "vk_icdGetInstanceProcAddr") && (dlsym(h, "vkNegotiateLoaderLayerInterfaceVersion") || dlsym(h, "vkEnumerateInstanceLayerProperties"))) add(p.c_str());
            dlclose(h); }
    }
#endif
    return out;
}
/* Overlay and capture tools that hook the process by injecting a library rather than through a Vulkan layer (their
   environment switches such as DISABLE_RTSS_LAYER only turn off the layer): the known hook libraries present now. */
static std::string loaded_overlay_hooks() {
    std::string out;
#ifdef _WIN32
    static const char *const known[] = {"RTSSHooks64.dll", "RTSSVkLayer64.dll", "GameOverlayRenderer64.dll", "DiscordHook64.dll",
                                        "graphics-hook64.dll", "NvCamera64.dll", "obs-vulkan64.dll"};
    for (const char *k : known) if (GetModuleHandleA(k)) { if (!out.empty()) out += ","; out += k; }
#elif defined(FGO_PS4)
    /* no injected libraries on the console */
#else
    static const char *const known[] = {"libMangoHud.so", "libMangoHud_shim.so", "libvkbasalt.so", "libobs_vkcapture.so", "gameoverlayrenderer.so"};
    struct Ctx { std::vector<std::string> paths; } ctx;
    dl_iterate_phdr([](struct dl_phdr_info *info, size_t, void *u) -> int {
        if (info->dlpi_name && *info->dlpi_name) ((Ctx *)u)->paths.push_back(info->dlpi_name); return 0; }, &ctx);
    for (const char *k : known) for (auto &p : ctx.paths) if (p.find(k) != std::string::npos) { if (!out.empty()) out += ","; out += k; break; }
#endif
    return out;
}

namespace fgovk {
static void logf(Device *d,int level,const char *fmt,...){
    char b[2048];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);
}
void vk_name(Device *d,VkObjectType type,uint64_t handle,const char *name){
    if(!d->validation||!handle)return;
    const PFN_vkSetDebugUtilsObjectNameEXT set=(PFN_vkSetDebugUtilsObjectNameEXT)d->fn.GetInstanceProcAddr(d->instance,"vkSetDebugUtilsObjectNameEXT");
    if(!set)return;VkDebugUtilsObjectNameInfoEXT n{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};n.objectType=type;n.objectHandle=handle;n.pObjectName=name;set(d->device,&n);
}
/* Khronos validation layer messages: every one is counted by its id; the first 200 are logged in full. */
static VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,VkDebugUtilsMessageTypeFlagsEXT,
                                                         const VkDebugUtilsMessengerCallbackDataEXT *data,void *user){
    Device *d=(Device*)user;if(!d||!data)return VK_FALSE;
    const bool error=(severity&VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)!=0;
    bool log=false;
    {std::lock_guard<std::mutex> lk(d->validation_mutex);
     if(error)d->validation_errors++;else d->validation_warnings++;
     d->validation_ids[std::string(error?"E ":"W ")+(data->pMessageIdName?data->pMessageIdName:"?")]++;
     log=d->validation_logged<200;if(log)d->validation_logged++;}
    if(log){std::string m=std::string("Vulkan validation ")+(error?"error":"warning")+": "+(data->pMessage?data->pMessage:"");
        if(m.size()>1500)m.resize(1500);fgo_log(d->log,error?2:1,m.c_str());}
    return VK_FALSE;
}
static bool has_ext(const std::vector<VkExtensionProperties> &v,const char *n){for(auto &e:v)if(!strcmp(e.extensionName,n))return true;return false;}
static fgo_status fail_init(Device *d,const char *why){logf(d,3,"Vulkan device unavailable: %s",why);return FGO_UNAVAILABLE;}
fgo_status vk_instance_open(Device *d){
    {const char *v=getenv("FGO_VK_VALIDATION"),*lp=getenv("FGO_VK_LAYER_PATH");
     if(v&&(!strcmp(v,"1")||!strcmp(v,"sync"))&&lp&&*lp)fgo_host_setenv("VK_ADD_LAYER_PATH",lp);}
    /* the loader: the window system's (SDL3 loads it itself), else vulkan-1.dll from System32 (Windows) or libvulkan.so.1 */
    if(PFN_vkGetInstanceProcAddr gipa=d->win->loader())d->fn.GetInstanceProcAddr=gipa;
    else{
#ifdef _WIN32
        d->library=LoadLibraryExW(L"vulkan-1.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!d->library)return fail_init(d,"the Vulkan loader (vulkan-1.dll) is not installed");
        d->fn.GetInstanceProcAddr=(PFN_vkGetInstanceProcAddr)(void(*)(void))GetProcAddress((HMODULE)d->library,"vkGetInstanceProcAddr");}
#elif defined(FGO_PS4)
        return fail_init(d,"the PS4 presentation window supplies no Vulkan entry point");}
#else
        d->library=dlopen("libvulkan.so.1",RTLD_NOW|RTLD_LOCAL);
        if(!d->library)return fail_init(d,"the Vulkan loader (libvulkan.so.1) is not installed");
        d->fn.GetInstanceProcAddr=(PFN_vkGetInstanceProcAddr)dlsym(d->library,"vkGetInstanceProcAddr");}
#endif
    if(!d->fn.GetInstanceProcAddr)return fail_init(d,"the Vulkan loader has no vkGetInstanceProcAddr");
    d->fn.CreateInstance=(PFN_vkCreateInstance)d->fn.GetInstanceProcAddr(nullptr,"vkCreateInstance");
    d->fn.EnumerateInstanceExtensionProperties=(PFN_vkEnumerateInstanceExtensionProperties)d->fn.GetInstanceProcAddr(nullptr,"vkEnumerateInstanceExtensionProperties");
    PFN_vkEnumerateInstanceVersion version_fn=(PFN_vkEnumerateInstanceVersion)d->fn.GetInstanceProcAddr(nullptr,"vkEnumerateInstanceVersion");
    uint32_t iv=VK_API_VERSION_1_0;if(version_fn)version_fn(&iv);
    if(iv<VK_API_VERSION_1_3)return fail_init(d,"the Vulkan loader is older than 1.3");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.pApplicationName="FGO Arcade Portable";app.pEngineName="fgoac-portable";app.apiVersion=VK_API_VERSION_1_3;
    std::vector<const char*> exts;d->win->instance_extensions(exts); /* the window system's surface extensions */
    uint32_t extension_count=0;std::vector<VkExtensionProperties> instance_extensions;
    if(d->fn.EnumerateInstanceExtensionProperties(nullptr,&extension_count,nullptr)==VK_SUCCESS){
        instance_extensions.resize(extension_count);
        if(d->fn.EnumerateInstanceExtensionProperties(nullptr,&extension_count,instance_extensions.data())==VK_SUCCESS){
            instance_extensions.resize(extension_count);
            if(has_ext(instance_extensions,VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)&&
               has_ext(instance_extensions,VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)){
                for(const char *extension:{VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME,VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME})
                    if(std::find_if(exts.begin(),exts.end(),[&](const char *enabled){return !strcmp(enabled,extension);})==exts.end())exts.push_back(extension);
                d->has_surface_maintenance1=true;
            }
        }
    }
    vk_upscale_instance_extensions(instance_extensions,exts); /* a temporal upscaler's own (vk_upscale.h) */
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ici.pApplicationInfo=&app;ici.enabledExtensionCount=(uint32_t)exts.size();ici.ppEnabledExtensionNames=exts.data();
    /* FGO_VK_VALIDATION=1: the Khronos validation layer (development correctness runs; never for benchmarks);
       FGO_VK_VALIDATION=sync adds synchronization validation. The layer is found through FGO_VK_LAYER_PATH (the project's
       pinned build, scripts/fetch-vulkan-validation.sh), given to the loader of this process only as VK_ADD_LAYER_PATH. */
    const char *layer="VK_LAYER_KHRONOS_validation";const char *v=getenv("FGO_VK_VALIDATION");
    const bool want_validation=v&&(!strcmp(v,"1")||!strcmp(v,"sync"));
    std::vector<const char*> vexts=exts;vexts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    VkValidationFeatureEnableEXT sync_feature=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    VkValidationFeaturesEXT vf{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};vf.enabledValidationFeatureCount=1;vf.pEnabledValidationFeatures=&sync_feature;
    VkDebugUtilsMessengerCreateInfoEXT mci{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    mci.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    mci.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    mci.pfnUserCallback=validation_message;mci.pUserData=d;
    if(want_validation){ici.enabledLayerCount=1;ici.ppEnabledLayerNames=&layer;ici.enabledExtensionCount=(uint32_t)vexts.size();ici.ppEnabledExtensionNames=vexts.data();
        ici.pNext=&mci;if(!strcmp(v,"sync")){mci.pNext=&vf;}}
    VkResult r=d->fn.CreateInstance(&ici,nullptr,&d->instance);
    if(want_validation&&(r==VK_ERROR_LAYER_NOT_PRESENT||r==VK_ERROR_EXTENSION_NOT_PRESENT)){
        logf(d,2,"FGO_VK_VALIDATION=%s but the Khronos validation layer was not found (FGO_VK_LAYER_PATH=%s): running without it",v,getenv("FGO_VK_LAYER_PATH")?getenv("FGO_VK_LAYER_PATH"):"");
        ici.enabledLayerCount=0;ici.enabledExtensionCount=(uint32_t)exts.size();ici.ppEnabledExtensionNames=exts.data();ici.pNext=nullptr;r=d->fn.CreateInstance(&ici,nullptr,&d->instance);}
    else if(want_validation&&r==VK_SUCCESS){
        auto create=(PFN_vkCreateDebugUtilsMessengerEXT)d->fn.GetInstanceProcAddr(d->instance,"vkCreateDebugUtilsMessengerEXT");
        mci.pNext=nullptr;if(create&&create(d->instance,&mci,nullptr,&d->messenger)==VK_SUCCESS)d->validation=true;
        logf(d,1,"Vulkan validation layer enabled%s (development run: not for benchmarks)",!strcmp(v,"sync")?" with synchronization validation":"");
        /* evidence that the layer really runs in this process: its library, as loaded, and its reported versions */
        char path[1024]="(not loaded)";
#ifdef _WIN32
        if(HMODULE m=GetModuleHandleA("VkLayer_khronos_validation.dll"))GetModuleFileNameA(m,path,sizeof path);
#elif !defined(FGO_PS4) && !defined(__ANDROID__) /* bionic has no dlinfo */
        if(void *m=dlopen("libVkLayer_khronos_validation.so",RTLD_NOW|RTLD_NOLOAD)){struct link_map *lm=nullptr;if(!dlinfo(m,RTLD_DI_LINKMAP,&lm)&&lm&&lm->l_name)snprintf(path,sizeof path,"%s",lm->l_name);dlclose(m);}
#endif
        auto enum_layers=(PFN_vkEnumerateInstanceLayerProperties)d->fn.GetInstanceProcAddr(nullptr,"vkEnumerateInstanceLayerProperties");
        uint32_t n=0;std::vector<VkLayerProperties> lp;if(enum_layers&&enum_layers(&n,nullptr)==VK_SUCCESS){lp.resize(n);enum_layers(&n,lp.data());}
        for(auto &l:lp)if(!strcmp(l.layerName,layer))logf(d,1,"Vulkan validation layer: %s spec %u.%u.%u, implementation %u, library %s",l.layerName,
            VK_API_VERSION_MAJOR(l.specVersion),VK_API_VERSION_MINOR(l.specVersion),VK_API_VERSION_PATCH(l.specVersion),l.implementationVersion,path);}
    if(want_validation){
        /* the loader ignores VK_ADD_LAYER_PATH in an elevated process: the token is logged with the result */
#ifdef _WIN32
        HANDLE tok=nullptr;TOKEN_ELEVATION el{};DWORD len=0;char integrity[16]="?";
        if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&tok)){
            GetTokenInformation(tok,TokenElevation,&el,sizeof el,&len);
            unsigned char buf[64];if(GetTokenInformation(tok,TokenIntegrityLevel,buf,sizeof buf,&len)){
                PSID sid=((TOKEN_MANDATORY_LABEL*)buf)->Label.Sid;DWORD rid=*GetSidSubAuthority(sid,*GetSidSubAuthorityCount(sid)-1);
                snprintf(integrity,sizeof integrity,"%s",rid>=0x4000?"system":rid>=0x3000?"high":rid>=0x2000?"medium":"low");}
            CloseHandle(tok);}
        BOOL admin=FALSE;SID_IDENTIFIER_AUTHORITY nt=SECURITY_NT_AUTHORITY;PSID admins=nullptr;
        if(AllocateAndInitializeSid(&nt,2,SECURITY_BUILTIN_DOMAIN_RID,DOMAIN_ALIAS_RID_ADMINS,0,0,0,0,0,0,&admins)){CheckTokenMembership(nullptr,admins,&admin);FreeSid(admins);}
        logf(d,1,"Vulkan validation request: process token %s, integrity %s, Administrators group %s; layer %s",el.TokenIsElevated?"elevated":"not elevated",
             integrity,admin?"active":"not active",d->validation?"loaded":"NOT loaded");
#else
        /* the loader ignores VK_ADD_LAYER_PATH in a set-user-id process (secure_getenv) */
        logf(d,1,"Vulkan validation request: process uid %u, effective uid %u; layer %s",(unsigned)getuid(),(unsigned)geteuid(),d->validation?"loaded":"NOT loaded");
#endif
        }
    if(r!=VK_SUCCESS)return vk_result(d,r,"vkCreateInstance");
    d->active_layers=loaded_layer_libraries();
    logf(d,0,"Vulkan layers loaded in this process: %s",d->active_layers.empty()?"none":d->active_layers.c_str());
    d->overlay_hooks=loaded_overlay_hooks();
    logf(d,0,"overlay/capture hook libraries in this process: %s",d->overlay_hooks.empty()?"none":d->overlay_hooks.c_str());
#define FGO_VK_LOAD_I(name) d->fn.name=(PFN_vk##name)d->fn.GetInstanceProcAddr(d->instance,"vk" #name);
    FGO_VK_INSTANCE_FUNCTIONS(FGO_VK_LOAD_I)
#undef FGO_VK_LOAD_I
    return FGO_OK;
}
const char *vk_device_functions(Device *d){ /* all of them, so that a device that lacks one can still be released */
    const char *missing=nullptr;
#define FGO_VK_LOAD_D(name) d->fn.name=(PFN_vk##name)d->fn.GetDeviceProcAddr(d->device,"vk" #name);if(!d->fn.name&&!missing)missing=#name;
    FGO_VK_DEVICE_FUNCTIONS(FGO_VK_LOAD_D)
#undef FGO_VK_LOAD_D
    return missing;
}
void vk_note_hooks(Device *d){
    {const std::string hooks=loaded_overlay_hooks();
     if(hooks!=d->overlay_hooks){logf(d,0,"overlay/capture hook libraries at release: %s (at creation: %s)",hooks.empty()?"none":hooks.c_str(),d->overlay_hooks.empty()?"none":d->overlay_hooks.c_str());d->overlay_hooks=hooks;}}
}
void vk_instance_close(Device *d){
    if(d->validation){
        std::lock_guard<std::mutex> lk(d->validation_mutex);
        logf(d,d->validation_errors?2:0,"Vulkan validation summary: %llu error(s), %llu warning(s), %zu distinct message id(s)",(unsigned long long)d->validation_errors,(unsigned long long)d->validation_warnings,d->validation_ids.size());
        for(auto &x:d->validation_ids)logf(d,0,"Vulkan validation  %8llu  %s",(unsigned long long)x.second,x.first.c_str());}
    if(d->messenger){auto destroy=(PFN_vkDestroyDebugUtilsMessengerEXT)d->fn.GetInstanceProcAddr(d->instance,"vkDestroyDebugUtilsMessengerEXT");if(destroy)destroy(d->instance,d->messenger,nullptr);d->messenger=VK_NULL_HANDLE;}
    if(d->surface){d->fn.DestroySurfaceKHR(d->instance,d->surface,nullptr);d->surface=VK_NULL_HANDLE;}
    if(d->instance)d->fn.DestroyInstance(d->instance,nullptr);
    d->instance=VK_NULL_HANDLE;
}
}
