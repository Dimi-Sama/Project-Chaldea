/* Which GPU, and what is asked of it. vk_backend_rust.cpp has the same functions over the Rust ones. */
#include "vk_internal.h"
#include "vk_glsl.h"
#include "vk_required_features.h"
#include "vk_upscale.h"
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace fgovk {
static void logf(Device *d,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);}
#define CHECK(d,expr,op) do{VkResult r_=(expr);if(r_!=VK_SUCCESS)return vk_result(d,r_,op);}while(0)
static bool has_ext(const std::vector<VkExtensionProperties> &v,const char *n){for(auto &e:v)if(!strcmp(e.extensionName,n))return true;return false;}
static fgo_status fail_init(Device *d,const char *why){logf(d,3,"Vulkan device unavailable: %s",why);return FGO_UNAVAILABLE;}
/* the physical device, its queue family and features, and the device */
fgo_status vk_device_open(Device *d){
    uint32_t n=0;d->fn.EnumeratePhysicalDevices(d->instance,&n,nullptr);std::vector<VkPhysicalDevice> devs(n);d->fn.EnumeratePhysicalDevices(d->instance,&n,devs.data());
    if(!n)return fail_init(d,"no Vulkan physical device");
    /* FGO_VK_DEVICE=<index>|<name substring>; default: the first discrete GPU, else the first device */
    const char *want=getenv("FGO_VK_DEVICE");int pick=-1;
    for(uint32_t i=0;i<n;++i){VkPhysicalDeviceProperties pr;d->fn.GetPhysicalDeviceProperties(devs[i],&pr);
        logf(d,0,"Vulkan device %u: %s (vendor 0x%04x, device 0x%04x, API %u.%u.%u, type %d)",i,pr.deviceName,pr.vendorID,pr.deviceID,VK_API_VERSION_MAJOR(pr.apiVersion),VK_API_VERSION_MINOR(pr.apiVersion),VK_API_VERSION_PATCH(pr.apiVersion),(int)pr.deviceType);
        if(want&&*want){if((isdigit((unsigned char)want[0])&&(uint32_t)atoi(want)==i)||strstr(pr.deviceName,want))pick=(int)i;}
        else if(pick<0&&pr.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)pick=(int)i;}
    if(want&&*want&&pick<0)return fail_init(d,"FGO_VK_DEVICE names no device of this system");
    if(pick<0)pick=0;
    d->physical=devs[(uint32_t)pick];d->fn.GetPhysicalDeviceProperties(d->physical,&d->props);d->fn.GetPhysicalDeviceMemoryProperties(d->physical,&d->memory);
    d->device_name=d->props.deviceName;
    if(d->props.apiVersion<VK_API_VERSION_1_3)return fail_init(d,"the selected device does not support Vulkan 1.3");
    /* queue */
    uint32_t qn=0;d->fn.GetPhysicalDeviceQueueFamilyProperties(d->physical,&qn,nullptr);std::vector<VkQueueFamilyProperties> qf(qn);d->fn.GetPhysicalDeviceQueueFamilyProperties(d->physical,&qn,qf.data());
    int family=-1;for(uint32_t i=0;i<qn;++i){VkBool32 present=VK_FALSE;d->fn.GetPhysicalDeviceSurfaceSupportKHR(d->physical,i,d->surface,&present);
        if((qf[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)&&(qf[i].queueFlags&VK_QUEUE_COMPUTE_BIT)&&present&&qf[i].timestampValidBits){family=(int)i;break;}}
    if(family<0)return fail_init(d,"no queue family with graphics, compute, timestamps and presentation to the window");
    d->queue_family=(uint32_t)family;
    /* features: query, require what the original's renderer needs, enable optional ones that exist */
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT eds3{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    VkPhysicalDeviceCustomBorderColorFeaturesEXT cbc{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceShaderAtomicFloatFeaturesEXT af{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT};
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT u8{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT};
    VkPhysicalDeviceMaintenance5FeaturesKHR m5{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR};
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT sm1{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    uint32_t en=0;d->fn.EnumerateDeviceExtensionProperties(d->physical,nullptr,&en,nullptr);std::vector<VkExtensionProperties> dext(en);d->fn.EnumerateDeviceExtensionProperties(d->physical,nullptr,&en,dext.data());
    if(!has_ext(dext,VK_KHR_SWAPCHAIN_EXTENSION_NAME))return fail_init(d,"VK_KHR_swapchain missing");
    VkPhysicalDeviceVulkan13Features q13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features q12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};q12.pNext=&q13;
    VkPhysicalDeviceVulkan11Features q11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};q11.pNext=&q12;
    void *chain=&q11;
    if(has_ext(dext,VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME)){eds3.pNext=chain;chain=&eds3;}
    if(has_ext(dext,VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME)){cbc.pNext=chain;chain=&cbc;}
    if(has_ext(dext,VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME)){af.pNext=chain;chain=&af;}
    if(has_ext(dext,VK_EXT_INDEX_TYPE_UINT8_EXTENSION_NAME)){u8.pNext=chain;chain=&u8;}
    if(has_ext(dext,VK_KHR_MAINTENANCE_5_EXTENSION_NAME)){m5.pNext=chain;chain=&m5;}
    if(d->has_surface_maintenance1&&has_ext(dext,VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)){sm1.pNext=chain;chain=&sm1;}
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};f2.pNext=chain;d->fn.GetPhysicalDeviceFeatures2(d->physical,&f2);
    struct Need{VkBool32 v;const char *name;} needs[]={
#define FGO_VK_NEED(st,member) {st.member,#member},
        FGO_VK_REQUIRED_FEATURES(FGO_VK_NEED)
#undef FGO_VK_NEED
    };
    for(auto &x:needs)if(!x.v){char b[160];snprintf(b,sizeof b,"the device lacks the required feature %s",x.name);return fail_init(d,b);}
    /* 16-bit stage interfaces need storageInputOutput16 (optional, also in Vulkan 1.3); recorded for FGO_SHADER_OPT work, not enabled */
    logf(d,1,"Vulkan 16-bit features: storageInputOutput16 %d, shaderFloat16 %d, shaderInt16 %d, storageBuffer16BitAccess %d (16-bit stage interfaces %s)",
         (int)q11.storageInputOutput16,(int)q12.shaderFloat16,(int)f2.features.shaderInt16,(int)q11.storageBuffer16BitAccess,q11.storageInputOutput16?"possible":"not available");
    VkPhysicalDeviceFeatures2 e2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    VkPhysicalDeviceFeatures &e=e2.features;
    e.textureCompressionBC=VK_TRUE;e.geometryShader=VK_TRUE;e.tessellationShader=VK_TRUE;e.samplerAnisotropy=VK_TRUE;e.independentBlend=VK_TRUE;
    /* 64-bit integers in shaders: the device's own (shaderInt64), else the translator's 32-bit pairs (vk_spirv_int64.h);
       FGO_GLSL_NO_INT64=1 takes the 32-bit form on any device (comparison with the 64-bit path) */
    {const char *ni=getenv("FGO_GLSL_NO_INT64");const bool forced=ni&&*ni=='1';
     e.shaderInt64=f2.features.shaderInt64&&!forced?VK_TRUE:VK_FALSE;glsl_lower_int64=!e.shaderInt64;
     logf(d,0,"Vulkan shader 64-bit integers: %s",e.shaderInt64?"native (shaderInt64)":forced?"lowered to 32-bit pairs (FGO_GLSL_NO_INT64=1)":"lowered to 32-bit pairs (the device has no shaderInt64)");}
    e.fragmentStoresAndAtomics=VK_TRUE;e.vertexPipelineStoresAndAtomics=VK_TRUE;e.shaderStorageImageWriteWithoutFormat=VK_TRUE;e.shaderClipDistance=VK_TRUE;
    e.imageCubeArray=VK_TRUE;e.shaderImageGatherExtended=VK_TRUE;
    e.shaderInt16=f2.features.shaderInt16;e.shaderStorageImageExtendedFormats=f2.features.shaderStorageImageExtendedFormats;e.shaderStorageImageReadWithoutFormat=f2.features.shaderStorageImageReadWithoutFormat;e.depthClamp=f2.features.depthClamp;
    e.multiDrawIndirect=f2.features.multiDrawIndirect;e.drawIndirectFirstInstance=f2.features.drawIndirectFirstInstance;e.dualSrcBlend=f2.features.dualSrcBlend;
    e.fillModeNonSolid=f2.features.fillModeNonSolid;e.wideLines=f2.features.wideLines;e.largePoints=f2.features.largePoints;e.depthBounds=f2.features.depthBounds;
    e.shaderImageGatherExtended=VK_TRUE;e.sampleRateShading=f2.features.sampleRateShading;e.occlusionQueryPrecise=f2.features.occlusionQueryPrecise;
    /* FGO_VK_PASS_STATS=1 (diagnostic, with FGO_VK_PASS_CENSUS): pipeline statistics queries per render pass */
    {const char *ps=getenv("FGO_VK_PASS_STATS");if(ps&&*ps=='1')e.pipelineStatisticsQuery=f2.features.pipelineStatisticsQuery;}
    VkPhysicalDeviceVulkan11Features &e11=d->f11;e11={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};e11.shaderDrawParameters=VK_TRUE;
    VkPhysicalDeviceVulkan12Features &e12=d->f12;e12={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    e12.bufferDeviceAddress=VK_TRUE;e12.timelineSemaphore=VK_TRUE;e12.runtimeDescriptorArray=VK_TRUE;e12.descriptorBindingPartiallyBound=VK_TRUE;
    e12.descriptorBindingSampledImageUpdateAfterBind=VK_TRUE;e12.shaderSampledImageArrayNonUniformIndexing=VK_TRUE;e12.hostQueryReset=VK_TRUE;
    e12.descriptorIndexing=q12.descriptorIndexing;e12.shaderFloat16=q12.shaderFloat16;e12.shaderInt8=q12.shaderInt8;e12.descriptorBindingUpdateUnusedWhilePending=q12.descriptorBindingUpdateUnusedWhilePending;
    e12.storageBuffer8BitAccess=q12.storageBuffer8BitAccess;e12.scalarBlockLayout=q12.scalarBlockLayout;e12.vulkanMemoryModel=q12.vulkanMemoryModel;
    e12.vulkanMemoryModelDeviceScope=q12.vulkanMemoryModelDeviceScope;e12.shaderSubgroupExtendedTypes=q12.shaderSubgroupExtendedTypes;e12.samplerMirrorClampToEdge=q12.samplerMirrorClampToEdge;
    e12.uniformBufferStandardLayout=q12.uniformBufferStandardLayout;e12.shaderOutputLayer=q12.shaderOutputLayer;e12.shaderOutputViewportIndex=q12.shaderOutputViewportIndex;
    VkPhysicalDeviceVulkan13Features &e13=d->f13;e13={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};e13.dynamicRendering=VK_TRUE;e13.synchronization2=VK_TRUE;
    e13.maintenance4=q13.maintenance4;e13.shaderIntegerDotProduct=q13.shaderIntegerDotProduct; /* the FSR 4 networks for GPUs without 8-bit floats */
    e13.shaderDemoteToHelperInvocation=q13.shaderDemoteToHelperInvocation;
    e13.subgroupSizeControl=q13.subgroupSizeControl;e13.computeFullSubgroups=q13.computeFullSubgroups; /* FSR 2's wave64 pipelines (RDNA) */
    std::vector<const char*> enable={VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    e2.pNext=&e11;e11.pNext=&e12;e12.pNext=&e13;void **tail=&e13.pNext;
    /* FGO_VK_DISABLE=eds3,border,atomics,uint8 (diagnostics): leave those optional features off; each has the fallback other GPUs use */
    const char *dis=getenv("FGO_VK_DISABLE");auto off=[&](const char *n){return dis&&strstr(dis,n)!=nullptr;};
    if(dis&&*dis)logf(d,1,"FGO_VK_DISABLE=%s: optional device features left off for diagnostics",dis);
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT ee3{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    if(!off("eds3")&&eds3.extendedDynamicState3ColorBlendEnable&&eds3.extendedDynamicState3ColorBlendEquation&&eds3.extendedDynamicState3ColorWriteMask){
        ee3.extendedDynamicState3ColorBlendEnable=VK_TRUE;ee3.extendedDynamicState3ColorBlendEquation=VK_TRUE;ee3.extendedDynamicState3ColorWriteMask=VK_TRUE;
        enable.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);*tail=&ee3;tail=&ee3.pNext;d->has_eds3=true;}
    VkPhysicalDeviceCustomBorderColorFeaturesEXT ecb{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    if(!off("border")&&cbc.customBorderColors){ecb.customBorderColors=VK_TRUE;ecb.customBorderColorWithoutFormat=cbc.customBorderColorWithoutFormat;enable.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);*tail=&ecb;tail=&ecb.pNext;d->has_custom_border=true;}
    VkPhysicalDeviceShaderAtomicFloatFeaturesEXT eaf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT};
    if(!off("atomics")&&(af.shaderBufferFloat32AtomicAdd||af.shaderSharedFloat32AtomicAdd)){eaf=af;eaf.pNext=nullptr;enable.push_back(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);*tail=&eaf;tail=&eaf.pNext;d->has_atomic_float=true;d->float_atomic_add=af.shaderBufferFloat32AtomicAdd!=0;}
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT eu8{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT};
    if(!off("uint8")&&u8.indexTypeUint8){eu8.indexTypeUint8=VK_TRUE;enable.push_back(VK_EXT_INDEX_TYPE_UINT8_EXTENSION_NAME);*tail=&eu8;tail=&eu8.pNext;d->has_index_uint8=true;}
    /* maintenance5: a point whose shader writes no PointSize has size 1.0, which is GL's default glPointSize (the game never
       changes it); without it such point draws are undefined in Vulkan */
    VkPhysicalDeviceMaintenance5FeaturesKHR em5{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR};
    if(m5.maintenance5){em5.maintenance5=VK_TRUE;enable.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);*tail=&em5;tail=&em5.pNext;d->has_maintenance5=true;}
    else logf(d,1,"Vulkan: no maintenance5; point draws without a PointSize write keep their undefined size");
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT esm1{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    const char *present_fences=getenv("FGO_VK_PRESENT_FENCES");
    const bool allow_present_fences=!(present_fences&&!strcmp(present_fences,"0"));
    if(sm1.swapchainMaintenance1&&allow_present_fences){
        esm1.swapchainMaintenance1=VK_TRUE;enable.push_back(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
        *tail=&esm1;tail=&esm1.pNext;d->has_present_fences=true;
    }
    logf(d,d->has_present_fences?0:1,"Vulkan present completion: %s",d->has_present_fences?
         "VK_EXT_swapchain_maintenance1 per-image fences enabled":
         !allow_present_fences?"FGO_VK_PRESENT_FENCES=0 diagnostic control; legacy idle + swapchain-first fallback (presentation completion unproven)":
         "no swapchain maintenance1 feature/dependencies; legacy idle + swapchain-first fallback (presentation completion unproven)");
    if(has_ext(dext,VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)){enable.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);d->has_memory_budget=true;}
    /* FSR 4's own shaders (vk_upscale_ffx.cpp); the structure of the NVIDIA extension is the same one */
    VkPhysicalDeviceComputeShaderDerivativesFeaturesNV ecd{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_NV};
    for(const char *name:{"VK_KHR_compute_shader_derivatives",VK_NV_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME})if(has_ext(dext,name)){
        VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};q.pNext=&ecd;d->fn.GetPhysicalDeviceFeatures2(d->physical,&q);
        if(ecd.computeDerivativeGroupLinear){ecd.pNext=nullptr;enable.push_back(name);*tail=&ecd;tail=&ecd.pNext;}
        break;}
#ifdef VK_QCOM_tile_properties
    /* FGO_VK_TILE_PROPERTIES=1 (diagnostic, Qualcomm): the tile size the driver picks for a render pass, into the pass census */
    VkPhysicalDeviceTilePropertiesFeaturesQCOM etp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TILE_PROPERTIES_FEATURES_QCOM};
    {const char *t=getenv("FGO_VK_TILE_PROPERTIES");d->has_tiles=t&&*t=='1'&&has_ext(dext,VK_QCOM_TILE_PROPERTIES_EXTENSION_NAME);}
    if(d->has_tiles){etp.tileProperties=VK_TRUE;enable.push_back(VK_QCOM_TILE_PROPERTIES_EXTENSION_NAME);*tail=&etp;tail=&etp.pNext;}
#endif
    vk_upscale_device_extensions(dext,enable); /* a temporal upscaler's own (vk_upscale.h) */
    d->f10=e;
    float prio=1.0f;VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qi.queueFamilyIndex=d->queue_family;qi.queueCount=1;qi.pQueuePriorities=&prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};dci.pNext=&e2;dci.queueCreateInfoCount=1;dci.pQueueCreateInfos=&qi;dci.enabledExtensionCount=(uint32_t)enable.size();dci.ppEnabledExtensionNames=enable.data();
    CHECK(d,d->fn.CreateDevice(d->physical,&dci,nullptr,&d->device),"vkCreateDevice");
    logf(d,0,"Vulkan float32 atomic add: queried buffer=%s shared=%s; enabled buffer=%s shared=%s; buffer CAS emulation=%s",
         af.shaderBufferFloat32AtomicAdd?"yes":"no",af.shaderSharedFloat32AtomicAdd?"yes":"no",
         eaf.shaderBufferFloat32AtomicAdd?"yes":"no",eaf.shaderSharedFloat32AtomicAdd?"yes":"no",d->float_atomic_add?"no":"yes");
    return FGO_OK;
}
/* memory policy for guest buffers: the type, or -1 */
int vk_device_host_memory(Device *d){
    {VkMemoryPropertyFlags bar=VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
     int bt=vk_memory_type(d,~0u,bar,bar);uint64_t largest_local=0;
     for(uint32_t i=0;i<d->memory.memoryHeapCount;++i)if(d->memory.memoryHeaps[i].flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)largest_local=std::max(largest_local,(uint64_t)d->memory.memoryHeaps[i].size);
     bool rebar=bt>=0&&(d->memory.memoryTypes[bt].propertyFlags&bar)==bar&&d->memory.memoryHeaps[d->memory.memoryTypes[bt].heapIndex].size>=largest_local;
     const char *hb=getenv("FGO_VK_HOST_BUFFERS");bool vram=hb?!strcmp(hb,"vram"):rebar;
     const int type=vram&&bt>=0?bt:vk_memory_type(d,~0u,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
     logf(d,0,"Vulkan memory: host-visible guest buffers in %s memory (resizable BAR / unified: %s)",vram&&bt>=0?"device-local mapped":"system",rebar?"yes":"no");
     return type;}
}
}
