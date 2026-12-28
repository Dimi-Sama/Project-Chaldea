/* The paper driver's window system and GPUs (present_compare.cpp, backend_compare.cpp): every answer a driver can give. */
#ifndef PAPER_GPU_H
#define PAPER_GPU_H
#include "paper_driver.h"
#include "vk_window.h"
#include "vk_required_features.h"

/* ---- the window's pictures */
static VkSurfaceCapabilitiesKHR caps; static std::vector<VkSurfaceFormatKHR> formats; static std::vector<VkPresentModeKHR> modes; static U pictures, next_picture; static VkResult acquire_result, present_result, fence_result, idle_result, asked_result; static VkBool32 supported;
static std::map<uint64_t, U> lent; /* pictures of each swapchain */ static std::map<uint64_t, int> fences; /* 0 neither, 1 a presentation will signal it, 2 signalled */ static uint64_t shown_frames, hidden_frames, refused_frames, made_swapchains, misused;

static void misuse(const char *what) { ++misused; put("MISUSE: %s\n", what); }
#define FAKE(R, Name, ...) static VKAPI_ATTR R VKAPI_CALL f_##Name(__VA_ARGS__)
FAKE(VkResult, GetPhysicalDeviceSurfaceCapabilitiesKHR, VkPhysicalDevice p, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *c) { say("Capabilities", p, s); *c = caps; return asked_result; }
FAKE(VkResult, GetPhysicalDeviceSurfaceFormatsKHR, VkPhysicalDevice p, VkSurfaceKHR s, U *n, VkSurfaceFormatKHR *f) { say("Formats", p, s, f != nullptr && *n); if (f) memcpy((void *)f, formats.data(), *n * sizeof *f); *n = (U)formats.size(); return VK_SUCCESS; }
FAKE(VkResult, GetPhysicalDeviceSurfacePresentModesKHR, VkPhysicalDevice p, VkSurfaceKHR s, U *n, VkPresentModeKHR *f) { say("Modes", p, s, f != nullptr && *n); if (f) memcpy((void *)f, modes.data(), *n * sizeof *f); *n = (U)modes.size(); return VK_SUCCESS; }
FAKE(VkResult, GetPhysicalDeviceSurfaceSupportKHR, VkPhysicalDevice p, U family, VkSurfaceKHR s, VkBool32 *ok) { say("Support", p, family, s); *ok = supported; return VK_SUCCESS; }
FAKE(VkResult, CreateSwapchainKHR, VkDevice, const VkSwapchainCreateInfoKHR *i, const VkAllocationCallbacks *, VkSwapchainKHR *out) { say("CreateSwapchain", i->sType, i->pNext, i->flags, i->surface, i->minImageCount, i->imageFormat, i->imageColorSpace,
    i->imageExtent.width, i->imageExtent.height, i->imageArrayLayers, i->imageUsage, i->imageSharingMode, i->preTransform, i->compositeAlpha, i->presentMode, i->clipped, i->oldSwapchain); ++made_swapchains; return create(out, "CreateSwapchain"); }
END(SwapchainKHR, VkSwapchainKHR)
FAKE(void, DestroySurfaceKHR, VkInstance, VkSurfaceKHR s, const VkAllocationCallbacks *) { gone("DestroySurface", id(s)); }
FAKE(VkResult, GetSwapchainImagesKHR, VkDevice, VkSwapchainKHR s, U *n, VkImage *out) { say("Images", s, out != nullptr); if (out) for (U k = 0; k < *n; ++k) out[k] = (VkImage)(uintptr_t)(id(s) * 100 + k); *n = lent[id(s)] = out ? lent[id(s)] : pictures; return ++creations == fail_at ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; }
FAKE(VkResult, CreateFence, VkDevice, const VkFenceCreateInfo *i, const VkAllocationCallbacks *, VkFence *out) { say("CreateFence", i->sType, i->pNext, i->flags); const VkResult r = create(out, "CreateFence"); if (!r) fences[id(*out)] = 0; return r; }
FAKE(void, DestroyFence, VkDevice, VkFence f, const VkAllocationCallbacks *) { gone("DestroyFence", id(f)); fences.erase(id(f)); }
FAKE(VkResult, WaitForFences, VkDevice, U n, const VkFence *f, VkBool32 all, uint64_t t) { say("WaitForFences", n, *f, all, t); if (!fences[id(*f)]) misuse("a wait for a fence nothing signals"); if (fence_result) return fence_result; fences[id(*f)] = 2; return VK_SUCCESS; }
FAKE(VkResult, ResetFences, VkDevice, U n, const VkFence *f) { say("ResetFences", n, *f); if (fences[id(*f)] == 1) misuse("a fence in use is reset"); fences[id(*f)] = 0; return VK_SUCCESS; }
FAKE(VkResult, AcquireNextImageKHR, VkDevice, VkSwapchainKHR s, uint64_t t, VkSemaphore g, VkFence f, U *at) { if (!live.count(id(s)) || !live.count(id(g))) misuse("an object that is not there"); *at = next_picture++ % std::max(1u, lent[id(s)]); say("Acquire", s, t, g, f, *at); return acquire_result; }
FAKE(VkResult, QueuePresentKHR, VkQueue q, const VkPresentInfoKHR *i) { auto *f = (const VkSwapchainPresentFenceInfoEXT *)i->pNext; say("Present", q, i->sType, i->waitSemaphoreCount, *i->pWaitSemaphores, i->swapchainCount, *i->pSwapchains, *i->pImageIndices, i->pResults != nullptr);
    if (f) { say(" fence", f->sType, f->pNext, f->swapchainCount, *f->pFences); if (fences[id(*f->pFences)]) misuse("a presentation with a fence in use"); if (present_result == VK_SUCCESS || present_result == VK_SUBOPTIMAL_KHR || present_result == VK_ERROR_OUT_OF_DATE_KHR || present_result == VK_ERROR_SURFACE_LOST_KHR) fences[id(*f->pFences)] = 1; }
    return present_result; }
struct PaperWindow : VkWindow {
    U w = 0, h = 0, generation = 1; bool hidden = false;
    bool create(U, U, const char *) override { return true; } void client_size(U *a, U *b) override { *a = w; *b = h; } bool minimized() override { return hidden; } bool close_requested() override { return false; }
    U pump(U) override { return 0; } fgo_status set_pointer_sink(fgo_pointer_sink, void *) override { return FGO_OK; } fgo_status set_input_sink(fgo_host_input_sink, void *) override { return FGO_OK; }
    fgo_status activate() override { return FGO_OK; } void place_scaled(U, U, bool) override {} fgo_status post_key(U, int) override { return FGO_OK; } void instance_extensions(std::vector<const char *> &) override {}
    VkResult create_surface(VkInstance i, PFN_vkGetInstanceProcAddr, VkSurfaceKHR *s) override { say("CreateSurface", i); return ::create(s, "CreateSurface"); } U surface_generation() override { return generation; } const char *name() const override { return "paper"; } };

/* ---- GPUs with and without each thing the renderer can use */
struct PaperGpu { VkPhysicalDeviceProperties props; std::vector<VkQueueFamilyProperties> families; std::vector<U> presents; std::vector<VkExtensionProperties> extensions; uint64_t seed; U lacks; };
static std::vector<PaperGpu> gpus; static uint64_t devices_made, devices_refused;
static PaperGpu &gpu_of(VkPhysicalDevice p) { return gpus[(size_t)((uintptr_t)p - 0x100)]; }
static size_t feature_bytes(VkStructureType t) { switch ((int)t) {
#define SIZE(e, T, last) case e: return offsetof(T, last) + 4; /* without the padding after it */
    SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, VkPhysicalDeviceFeatures2, features.inheritedQueries) SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, VkPhysicalDeviceVulkan11Features, shaderDrawParameters) SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, VkPhysicalDeviceVulkan12Features, subgroupBroadcastDynamicId)
    SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, VkPhysicalDeviceVulkan13Features, maintenance4) SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT, VkPhysicalDeviceExtendedDynamicState3FeaturesEXT, extendedDynamicState3ShadingRateImageEnable)
    SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT, VkPhysicalDeviceCustomBorderColorFeaturesEXT, customBorderColorWithoutFormat) SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT, VkPhysicalDeviceShaderAtomicFloatFeaturesEXT, sparseImageFloat32AtomicAdd)
    SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT, VkPhysicalDeviceIndexTypeUint8FeaturesEXT, indexTypeUint8) SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR, VkPhysicalDeviceMaintenance5FeaturesKHR, maintenance5)
    SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT, VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT, swapchainMaintenance1) SIZE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TILE_PROPERTIES_FEATURES_QCOM, VkPhysicalDeviceTilePropertiesFeaturesQCOM, tileProperties)
#undef SIZE
    default: return 0; } }
/* the structures of a chain by type: their order says nothing */
static std::map<int, VkBaseOutStructure *> chain_of(const void *first) { std::map<int, VkBaseOutStructure *> all; for (auto *s = (VkBaseOutStructure *)first; s; s = s->pNext) { if (!feature_bytes(s->sType)) put("an unknown structure %d\n", (int)s->sType); if (!all.emplace((int)s->sType, s).second) put("twice the structure %d\n", (int)s->sType); } return all; }
static void show(const char *what, const VkBaseOutStructure *s) { const size_t n = feature_bytes(s->sType); if (n > 16) many(what, (const uint32_t *)(s + 1), (n - 16) / 4); }
FAKE(VkResult, EnumeratePhysicalDevices, VkInstance, U *n, VkPhysicalDevice *out) { if (out) for (U k = 0; k < *n; ++k) out[k] = (VkPhysicalDevice)(uintptr_t)(0x100 + k); *n = (U)gpus.size(); return VK_SUCCESS; }
FAKE(void, GetPhysicalDeviceProperties, VkPhysicalDevice p, VkPhysicalDeviceProperties *out) { *out = gpu_of(p).props; }
FAKE(void, GetPhysicalDeviceMemoryProperties, VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties *out) { *out = {}; out->memoryTypeCount = 1 + (U)(uintptr_t)p % 3; }
FAKE(void, GetPhysicalDeviceQueueFamilyProperties, VkPhysicalDevice p, U *n, VkQueueFamilyProperties *out) { auto &f = gpu_of(p).families; if (out) std::copy(f.begin(), f.begin() + *n, out); *n = (U)f.size(); }
static VKAPI_ATTR VkResult VKAPI_CALL f_FamilyPresents(VkPhysicalDevice p, U family, VkSurfaceKHR s, VkBool32 *ok) { say("Presents", p, family, s); *ok = gpu_of(p).presents[family]; return VK_SUCCESS; }
FAKE(VkResult, EnumerateDeviceExtensionProperties, VkPhysicalDevice p, const char *layer, U *n, VkExtensionProperties *out) { auto &e = gpu_of(p).extensions; if (layer) put("a layer\n"); if (out) std::copy(e.begin(), e.begin() + *n, out); *n = (U)e.size(); return VK_SUCCESS; }
FAKE(void, GetPhysicalDeviceFeatures2, VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *f) { const PaperGpu &g = gpu_of(p); const uint64_t kept = rng;
    for (auto &x : chain_of(f)) { put("asked %d\n", x.first); rng = g.seed * 977 + (uint64_t)x.first; const size_t n = feature_bytes(x.second->sType); U *v = (U *)(x.second + 1); for (size_t k = 0; k < (n - 16) / 4; ++k) v[k] = !one_in(4); }
    rng = kept;
    /* a device with all that is required, or without one of them */
    VkPhysicalDeviceVulkan11Features no11{}, &q11 = chain_of(f).count(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) ? *(VkPhysicalDeviceVulkan11Features *)chain_of(f)[VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES] : no11;
    VkPhysicalDeviceVulkan12Features no12{}, &q12 = chain_of(f).count(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) ? *(VkPhysicalDeviceVulkan12Features *)chain_of(f)[VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES] : no12;
    VkPhysicalDeviceVulkan13Features no13{}, &q13 = chain_of(f).count(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) ? *(VkPhysicalDeviceVulkan13Features *)chain_of(f)[VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES] : no13;
    VkPhysicalDeviceFeatures2 &f2 = *f; U at = 0;
#define NEEDED(st, member) st.member = ++at != g.lacks;
    FGO_VK_REQUIRED_FEATURES(NEEDED)
#undef NEEDED
}
FAKE(VkResult, CreateDevice, VkPhysicalDevice p, const VkDeviceCreateInfo *i, const VkAllocationCallbacks *, VkDevice *out) { say("CreateDevice", p, i->sType, i->flags, i->queueCreateInfoCount, i->enabledLayerCount, i->pEnabledFeatures != nullptr);
    auto &q = *i->pQueueCreateInfos; say(" queue", q.sType, q.pNext, q.flags, q.queueFamilyIndex, q.queueCount); many("priority", q.pQueuePriorities, 1); for (U k = 0; k < i->enabledExtensionCount; ++k) put(" extension %s\n", i->ppEnabledExtensionNames[k]);
    for (auto &x : chain_of(i->pNext)) { put(" feature %d", x.first); show("on", x.second); } ++devices_made; return create(out, "CreateDevice"); }
static void make_gpus() {
    gpus.assign(one_in(30) ? 0 : 1 + below(3), {}); U number = 0;
    for (auto &g : gpus) { g.seed = ((uint64_t)rnd() << 20) + rnd(); g.lacks = one_in(8) ? 1 + below(22) : 0; snprintf(g.props.deviceName, sizeof g.props.deviceName, "%s %u", one_in(2) ? "Paper GeForce" : "Radeon \xc2\xb5", number++); g.props.vendorID = rnd(); g.props.deviceID = below(70000);
        g.props.apiVersion = one_in(15) ? VK_API_VERSION_1_2 : VK_MAKE_API_VERSION(0, 1, 3 + below(2), below(300)); g.props.deviceType = (VkPhysicalDeviceType)below(5); g.props.limits.timestampPeriod = 1.0f;
        for (U n = 1 + below(4); n; --n) { VkQueueFamilyProperties f{}; f.queueFlags = one_in(4) ? below(8) : 3 + 4 * below(2); f.queueCount = 1; f.timestampValidBits = one_in(6) ? 0 : 64; g.families.push_back(f); g.presents.push_back(!one_in(5)); }
        for (const char *e : {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME, VK_EXT_INDEX_TYPE_UINT8_EXTENSION_NAME, VK_KHR_MAINTENANCE_5_EXTENSION_NAME, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME,
                              VK_EXT_MEMORY_BUDGET_EXTENSION_NAME, VK_QCOM_TILE_PROPERTIES_EXTENSION_NAME, "VK_NVX_binary_import", "VK_NVX_image_view_handle", "VK_KHR_push_descriptor", "VK_KHR_something_else"}) if (!one_in(e == std::string(VK_KHR_SWAPCHAIN_EXTENSION_NAME) ? 25 : 5)) { VkExtensionProperties x{}; snprintf(x.extensionName, sizeof x.extensionName, "%s", e); g.extensions.push_back(x); } }
}
#endif
