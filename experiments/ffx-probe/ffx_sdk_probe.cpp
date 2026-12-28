/* AMD FSR SDK 2.4 capability probe. Standalone Windows program, no game code: it
 * creates a Vulkan 1.3 device, asks AMD's signed loader (amd_fidelityfx_loader_vk.dll, from FFXP_RUNTIME_DIR or the
 * executable's folder) which upscaler versions it offers for that device, creates an upscale context for each of them
 * and for the SDK's default choice, reports the provider the SDK really created and its GPU memory, and dispatches it on
 * synthetic inputs (1280x720 -> 1920x1080, timestamp-timed) so a version that only exists on paper shows up as a failure.
 * It never overrides the SDK's decision about the device, never changes the GPU identity and never patches the DLLs.
 *   ffx-sdk-probe.exe [frames]      FFXP_DEVICE=<substring of the device name> picks the GPU; FFXP_SIZE=853x480:1280x720
 * Output: plain "key: value" lines on stdout; exit 0 when the query worked (whatever it offered), 1 otherwise. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include "ffx_api.h"
#include "ffx_api_types.h"
#include "vk/ffx_api_vk.h"
#include "ffx_upscale.h"

static PFN_vkGetInstanceProcAddr gipa;
#define IFN(n) auto n=(PFN_vk##n)gipa(inst,"vk" #n)
#define DFN(n) auto n=(PFN_vk##n)gdpa(dev,"vk" #n)
static void message(uint32_t type,const wchar_t *m){
    char b[1024];size_t n=0;for(;m&&m[n]&&n<sizeof b-1;++n)b[n]=(char)(m[n]<128?m[n]:'?');b[n]=0;
    printf("sdk-%s: %s\n",type==FFX_API_MESSAGE_TYPE_ERROR?"error":"warning",b);fflush(stdout);
}
static std::wstring runtime_dir(){
    wchar_t b[MAX_PATH];DWORD n=GetEnvironmentVariableW(L"FFXP_RUNTIME_DIR",b,MAX_PATH);if(n&&n<MAX_PATH)return b;
    GetModuleFileNameW(nullptr,b,MAX_PATH);wchar_t *s=wcsrchr(b,L'\\');if(s)*s=0;return b;
}
struct Image{VkImage image=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};};

int main(int argc,char **argv){
    const int frames=argc>1?atoi(argv[1]):16;
    setvbuf(stdout,nullptr,_IONBF,0);
    HMODULE vk=LoadLibraryW(L"vulkan-1.dll");if(!vk){printf("error: vulkan-1.dll not found\n");return 1;}
    gipa=(PFN_vkGetInstanceProcAddr)GetProcAddress(vk,"vkGetInstanceProcAddr");VkInstance inst=VK_NULL_HANDLE;
    auto CreateInstance=(PFN_vkCreateInstance)gipa(nullptr,"vkCreateInstance");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.pApplicationName="ffx-sdk-probe";app.apiVersion=VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ici.pApplicationInfo=&app;
    if(CreateInstance(&ici,nullptr,&inst)!=VK_SUCCESS){printf("error: vkCreateInstance\n");return 1;}
    IFN(EnumeratePhysicalDevices);IFN(GetPhysicalDeviceProperties2);IFN(GetPhysicalDeviceFeatures2);IFN(EnumerateDeviceExtensionProperties);
    IFN(GetPhysicalDeviceQueueFamilyProperties);IFN(CreateDevice);IFN(GetPhysicalDeviceMemoryProperties);IFN(DestroyInstance);
    auto gdpa=(PFN_vkGetDeviceProcAddr)gipa(inst,"vkGetDeviceProcAddr");
    uint32_t n=0;EnumeratePhysicalDevices(inst,&n,nullptr);std::vector<VkPhysicalDevice> pds(n);EnumeratePhysicalDevices(inst,&n,pds.data());
    const char *want=getenv("FFXP_DEVICE");VkPhysicalDevice pd=VK_NULL_HANDLE;
    VkPhysicalDeviceShaderIntegerDotProductProperties dot{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_PROPERTIES};
    VkPhysicalDeviceDriverProperties drv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};drv.pNext=&dot;
    VkPhysicalDeviceProperties2 pr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};pr.pNext=&drv;
    for(VkPhysicalDevice p:pds){GetPhysicalDeviceProperties2(p,&pr);
        printf("device-listed: %s (vendor 0x%04x device 0x%04x type %d)\n",pr.properties.deviceName,pr.properties.vendorID,pr.properties.deviceID,(int)pr.properties.deviceType);
        if(!pd&&(!want||strstr(pr.properties.deviceName,want)))pd=p;}
    if(!pd){printf("error: no Vulkan device%s%s\n",want?" matching ":"",want?want:"");return 1;}
    GetPhysicalDeviceProperties2(pd,&pr);
    printf("device: %s\nvendor: 0x%04x\ndevice-id: 0x%04x\napi: %u.%u.%u\ndriver: %s %s\n",pr.properties.deviceName,pr.properties.vendorID,pr.properties.deviceID,
           VK_API_VERSION_MAJOR(pr.properties.apiVersion),VK_API_VERSION_MINOR(pr.properties.apiVersion),VK_API_VERSION_PATCH(pr.properties.apiVersion),drv.driverName,drv.driverInfo);
    printf("int-dot-4x8-packed: signed %u unsigned %u mixed %u\n",dot.integerDotProduct4x8BitPackedSignedAccelerated,dot.integerDotProduct4x8BitPackedUnsignedAccelerated,dot.integerDotProduct4x8BitPackedMixedSignednessAccelerated);
    printf("int-dot-8bit: signed %u unsigned %u mixed %u\n",dot.integerDotProduct8BitSignedAccelerated,dot.integerDotProduct8BitUnsignedAccelerated,dot.integerDotProduct8BitMixedSignednessAccelerated);
    /* every core 1.0 - 1.3 feature the device has, and the optional extensions an ML upscaler could use */
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};f12.pNext=&f13;
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};f11.pNext=&f12;
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};f2.pNext=&f11;GetPhysicalDeviceFeatures2(pd,&f2);
    printf("features: shaderFloat16 %u shaderInt8 %u shaderInt16 %u storageBuffer8BitAccess %u subgroupSizeControl %u computeFullSubgroups %u shaderIntegerDotProduct %u\n",
           f12.shaderFloat16,f12.shaderInt8,f2.features.shaderInt16,f12.storageBuffer8BitAccess,f13.subgroupSizeControl,f13.computeFullSubgroups,f13.shaderIntegerDotProduct);
    EnumerateDeviceExtensionProperties(pd,nullptr,&n,nullptr);std::vector<VkExtensionProperties> ex(n);EnumerateDeviceExtensionProperties(pd,nullptr,&n,ex.data());
    static const char *const optional[]={"VK_KHR_cooperative_matrix","VK_NV_cooperative_matrix2","VK_KHR_shader_bfloat16","VK_EXT_shader_float8",
        "VK_KHR_shader_expect_assume","VK_KHR_maintenance5","VK_KHR_shader_subgroup_uniform_control_flow","VK_AMD_shader_core_properties2",
        "VK_KHR_shader_float_controls2","VK_EXT_shader_replicated_composites","VK_KHR_shader_relaxed_extended_instruction"};
    std::vector<const char*> on;
    for(const char *o:optional){bool has=false;for(auto &e:ex)if(!strcmp(e.extensionName,o))has=true;printf("extension %s: %s\n",o,has?"present, enabled":"absent");if(has)on.push_back(o);}
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR};
    for(const char *o:on)if(!strcmp(o,"VK_KHR_cooperative_matrix")){cm.pNext=f2.pNext;f2.pNext=&cm;GetPhysicalDeviceFeatures2(pd,&f2);printf("cooperativeMatrix: %u\n",cm.cooperativeMatrix);}
    GetPhysicalDeviceQueueFamilyProperties(pd,&n,nullptr);std::vector<VkQueueFamilyProperties> qf(n);GetPhysicalDeviceQueueFamilyProperties(pd,&n,qf.data());
    uint32_t family=0;for(uint32_t i=0;i<n;++i)if((qf[i].queueFlags&(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT))==(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT)){family=i;break;}
    float prio=1.0f;VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qci.queueFamilyIndex=family;qci.queueCount=1;qci.pQueuePriorities=&prio;
    f2.features.robustBufferAccess=VK_FALSE;  /* full-speed shaders, as a game device would */
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};dci.pNext=&f2;dci.queueCreateInfoCount=1;dci.pQueueCreateInfos=&qci;
    dci.enabledExtensionCount=(uint32_t)on.size();dci.ppEnabledExtensionNames=on.data();
    VkDevice dev=VK_NULL_HANDLE;VkResult vr=CreateDevice(pd,&dci,nullptr,&dev);
    if(vr!=VK_SUCCESS){printf("error: vkCreateDevice %d\n",(int)vr);return 1;}
    DFN(GetDeviceQueue);DFN(CreateImage);DFN(GetImageMemoryRequirements);DFN(AllocateMemory);DFN(BindImageMemory);DFN(CreateCommandPool);
    DFN(AllocateCommandBuffers);DFN(BeginCommandBuffer);DFN(EndCommandBuffer);DFN(QueueSubmit);DFN(QueueWaitIdle);DFN(CmdPipelineBarrier);
    DFN(CmdClearColorImage);DFN(CmdClearDepthStencilImage);DFN(CreateQueryPool);DFN(CmdResetQueryPool);DFN(CmdWriteTimestamp);DFN(GetQueryPoolResults);
    DFN(ResetCommandPool);DFN(DestroyImage);DFN(FreeMemory);DFN(DestroyCommandPool);DFN(DestroyQueryPool);DFN(DestroyDevice);DFN(DeviceWaitIdle);
    VkQueue queue;GetDeviceQueue(dev,family,0,&queue);

    const std::wstring loader=runtime_dir()+L"\\amd_fidelityfx_loader_vk.dll";
    HMODULE m=LoadLibraryExW(loader.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
    if(!m){printf("error: amd_fidelityfx_loader_vk.dll not loaded (%lu)\n",GetLastError());return 1;}
    auto create=(PfnFfxCreateContext)GetProcAddress(m,"ffxCreateContext");auto destroy=(PfnFfxDestroyContext)GetProcAddress(m,"ffxDestroyContext");
    auto query=(PfnFfxQuery)GetProcAddress(m,"ffxQuery");auto dispatch=(PfnFfxDispatch)GetProcAddress(m,"ffxDispatch");
    if(!create||!destroy||!query||!dispatch){printf("error: the loader lacks its entry points\n");return 1;}
    VkDeviceContext dc{dev,pd,gdpa};
    uint64_t count=0;ffxQueryDescGetVersions q{};q.header.type=FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;q.createDescType=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;q.device=&dc;q.outputCount=&count;
    ffxReturnCode_t r=query(nullptr,&q.header);
    printf("versions-query: return %u count %llu\n",(unsigned)r,(unsigned long long)count);
    if(r!=FFX_API_RETURN_OK)return 1;
    std::vector<uint64_t> ids(count);std::vector<const char*> names(count);q.versionIds=ids.data();q.versionNames=names.data();query(nullptr,&q.header);
    for(uint64_t i=0;i<count;++i)printf("version-offered: %s (id %llx)\n",names[i]?names[i]:"?",(unsigned long long)ids[i]);

    uint32_t rw=1280,rh=720,ow=1920,oh=1080;  /* FFXP_SIZE=<render w>x<h>:<output w>x<h> */
    if(const char *sz=getenv("FFXP_SIZE"))if(sscanf(sz,"%ux%u:%ux%u",&rw,&rh,&ow,&oh)!=4||!rw||!rh||ow<rw||oh<rh){printf("error: FFXP_SIZE=%s\n",sz);return 1;}
    printf("size: %ux%u -> %ux%u\n",rw,rh,ow,oh);
    VkPhysicalDeviceMemoryProperties mp;GetPhysicalDeviceMemoryProperties(pd,&mp);
    auto make=[&](Image &im,VkFormat f,uint32_t w,uint32_t h,VkImageUsageFlags u){
        im.ci.imageType=VK_IMAGE_TYPE_2D;im.ci.format=f;im.ci.extent={w,h,1};im.ci.mipLevels=1;im.ci.arrayLayers=1;im.ci.samples=VK_SAMPLE_COUNT_1_BIT;
        im.ci.tiling=VK_IMAGE_TILING_OPTIMAL;im.ci.usage=u|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        if(CreateImage(dev,&im.ci,nullptr,&im.image)!=VK_SUCCESS)return false;
        VkMemoryRequirements mr;GetImageMemoryRequirements(dev,im.image,&mr);uint32_t t=0;
        for(;t<mp.memoryTypeCount;++t)if((mr.memoryTypeBits&(1u<<t))&&(mp.memoryTypes[t].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))break;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=mr.size;ai.memoryTypeIndex=t;
        return AllocateMemory(dev,&ai,nullptr,&im.memory)==VK_SUCCESS&&BindImageMemory(dev,im.image,im.memory,0)==VK_SUCCESS;};
    Image color,depth,motion,out;
    if(!make(color,VK_FORMAT_R8G8B8A8_UNORM,rw,rh,0)||!make(depth,VK_FORMAT_D32_SFLOAT,rw,rh,0)||!make(motion,VK_FORMAT_R16G16_SFLOAT,rw,rh,0)||
       !make(out,VK_FORMAT_R8G8B8A8_UNORM,ow,oh,VK_IMAGE_USAGE_STORAGE_BIT)){printf("error: test images\n");return 1;}
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pci.queueFamilyIndex=family;VkCommandPool pool;CreateCommandPool(dev,&pci,nullptr,&pool);
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};cai.commandPool=pool;cai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;cai.commandBufferCount=1;
    VkCommandBuffer cmd;AllocateCommandBuffers(dev,&cai,&cmd);
    VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qpi.queryType=VK_QUERY_TYPE_TIMESTAMP;qpi.queryCount=2;VkQueryPool qp;CreateQueryPool(dev,&qpi,nullptr,&qp);
    auto barrier=[&](VkImage i,VkImageAspectFlags a,VkImageLayout from,VkImageLayout to){
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;b.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout=from;b.newLayout=to;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=i;b.subresourceRange={a,0,1,0,1};
        CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&b);};
    auto submit=[&](){EndCommandBuffer(cmd);VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.commandBufferCount=1;si.pCommandBuffers=&cmd;
        VkResult s=QueueSubmit(queue,1,&si,VK_NULL_HANDLE);if(s==VK_SUCCESS)s=QueueWaitIdle(queue);ResetCommandPool(dev,pool,0);return s;};
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    BeginCommandBuffer(cmd,&bi);  /* synthetic inputs: a grey picture, far depth, no motion; output GENERAL */
    barrier(color.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    barrier(motion.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    barrier(depth.image,VK_IMAGE_ASPECT_DEPTH_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue grey{{0.5f,0.5f,0.5f,1.0f}},zero{};VkClearDepthStencilValue far0{0.0f,0};
    VkImageSubresourceRange cr{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},dr{VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
    CmdClearColorImage(cmd,color.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&grey,1,&cr);CmdClearColorImage(cmd,motion.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&zero,1,&cr);
    CmdClearDepthStencilImage(cmd,depth.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&far0,1,&dr);
    barrier(color.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    barrier(motion.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    barrier(depth.image,VK_IMAGE_ASPECT_DEPTH_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    barrier(out.image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL);
    if(submit()!=VK_SUCCESS){printf("error: input preparation\n");return 1;}
    auto res=[](const Image &i,uint32_t state){return ffxApiGetResourceVK((void*)i.image,ffxApiGetImageResourceDescriptionVK(i.image,i.ci,0),state);};

    /* -1: the SDK's default choice (no override), then every offered version explicitly */
    int failures=0;
    for(int64_t k=-1;k<(int64_t)count;++k){
        const char *asked=k<0?"default":names[k];
        ffxCreateContextDescUpscale cd{};cd.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        cd.flags=FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION|FFX_UPSCALE_ENABLE_DEPTH_INVERTED|FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
        cd.maxRenderSize={rw,rh};cd.maxUpscaleSize={ow,oh};cd.fpMessage=message;
        ffxCreateBackendVKDesc bd{};bd.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;bd.deviceContext=dc;
        ffxOverrideVersion ov{};ov.header.type=FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        cd.header.pNext=&bd.header;if(k>=0){ov.versionId=ids[k];bd.header.pNext=&ov.header;}
        ffxContext ctx=nullptr;r=create(&ctx,&cd.header,nullptr);
        if(r!=FFX_API_RETURN_OK||!ctx){printf("context[%s]: create returned %u\n",asked,(unsigned)r);++failures;continue;}
        ffxQueryGetProviderVersion pv{};pv.header.type=FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;query(&ctx,&pv.header);
        FfxApiEffectMemoryUsage mu{};ffxQueryDescUpscaleGetGPUMemoryUsage mq{};mq.header.type=FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE;mq.gpuMemoryUsageUpscaler=&mu;
        const ffxReturnCode_t mr=query(&ctx,&mq.header);
        printf("context[%s]: provider \"%s\" (id %llx); GPU memory %.1f MiB (aliasable %.1f MiB, query %u)\n",asked,pv.versionName?pv.versionName:"?",
               (unsigned long long)pv.versionId,mu.totalUsageInBytes/1048576.0,mu.aliasableUsageInBytes/1048576.0,(unsigned)mr);
        double sum=0,best=1e9;int ok=0;
        for(int i=0;i<frames;++i){
            BeginCommandBuffer(cmd,&bi);CmdResetQueryPool(cmd,qp,0,2);CmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,qp,0);
            ffxDispatchDescUpscale dd{};dd.header.type=FFX_API_DISPATCH_DESC_TYPE_UPSCALE;dd.commandList=(void*)cmd;
            dd.color=res(color,FFX_API_RESOURCE_STATE_COMPUTE_READ);dd.depth=res(depth,FFX_API_RESOURCE_STATE_COMPUTE_READ);
            dd.motionVectors=res(motion,FFX_API_RESOURCE_STATE_COMPUTE_READ);dd.output=res(out,FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
            dd.jitterOffset={0.0f,0.0f};dd.motionVectorScale={(float)rw,(float)rh};dd.renderSize={rw,rh};dd.upscaleSize={ow,oh};
            dd.frameTimeDelta=16.6f;dd.preExposure=1.0f;dd.reset=i==0;dd.cameraNear=0.05f;dd.cameraFar=6000.0f;dd.cameraFovAngleVertical=0.563f;
            dd.viewSpaceToMetersFactor=1.0f;dd.flags=FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
            r=dispatch(&ctx,&dd.header);
            CmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,qp,1);
            const VkResult s=submit();
            if(r!=FFX_API_RETURN_OK||s!=VK_SUCCESS){printf("context[%s]: dispatch %d returned %u, submit %d\n",asked,i,(unsigned)r,(int)s);break;}
            uint64_t t[2]={};if(GetQueryPoolResults(dev,qp,0,2,sizeof t,t,8,VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT)==VK_SUCCESS&&i>0){
                const double ms=(t[1]-t[0])*pr.properties.limits.timestampPeriod/1e6;sum+=ms;if(ms<best)best=ms;}
            ++ok;
        }
        if(ok==frames)printf("context[%s]: %d dispatches ok; GPU time mean %.3f ms, best %.3f ms (%ux%u -> %ux%u, first frame excluded)\n",asked,ok,frames>1?sum/(frames-1):0.0,best,rw,rh,ow,oh);
        else ++failures;
        DeviceWaitIdle(dev);destroy(&ctx,nullptr);
    }
    for(Image *i:{&color,&depth,&motion,&out}){DestroyImage(dev,i->image,nullptr);FreeMemory(dev,i->memory,nullptr);}
    DestroyQueryPool(dev,qp,nullptr);DestroyCommandPool(dev,pool,nullptr);DestroyDevice(dev,nullptr);DestroyInstance(inst,nullptr);FreeLibrary(m);
    printf("result: %s\n",failures?"some contexts failed (see above)":"every context created and dispatched");
    return 0;
}
