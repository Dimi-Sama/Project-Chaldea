/* The whole Vulkan backend (fgo_vk3_create and everything it gives the core), C++ against Rust, from the loader to the
 * last release: the same scenarios over a driver, GPUs and a window on paper, which write down every call. Needs no GPU.
 *   backend_compare <dir> [first] [last] */
#include "backend_compare.h"
#include "paper_gpu.h"
#include "vk_upscale.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#endif
extern "C" fgo_status fgo_vk3_create_cxx(const fgo_device_desc *, void **, fgo_semantic_ops *);
namespace fgovk { extern uint64_t vk_call_counts[5]; }
typedef uint64_t N;

static N opened, refused_opens, asked, no_loader, layers_refused, spoken, faults, dumps, closed_by_player, streams, queued_commands, timed_calls, tracked, lacking, frames_shown;
#define S(x) (unsigned long long)(x)

/* ---- the upscalers of the program, for the C++ side too */
const BackendUpscalers *backend_upscalers() { static const BackendUpscalers u = {vk_upscale_instance_extensions, vk_upscale_device_extensions, upscale_built, upscale_ffx_runtime_present}; return &u; }

/* ---- the loader */
static std::string missing, missing_too; /* functions nobody has */ static U loader_version; static std::vector<VkExtensionProperties> instance_extensions; static VkResult instance_result, extensions_result, messenger_result; static bool with_layers, faulty;
static PFN_vkDebugUtilsMessengerCallbackEXT speaks; static void *speaks_to;
static void speak(bool error, const char *name, const char *message) { if (!speaks) return; ++spoken; VkDebugUtilsMessengerCallbackDataEXT d{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT}; d.pMessageIdName = name; d.pMessage = message;
    if (speaks(error ? VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT : VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, &d, speaks_to)) put("the call is not to be made\n"); }
static void messenger(const VkDebugUtilsMessengerCreateInfoEXT *m) { say(" messenger", m->flags, m->messageSeverity, m->messageType, m->pfnUserCallback != nullptr, m->pUserData != nullptr); }
FAKE(VkResult, CreateInstance, const VkInstanceCreateInfo *i, const VkAllocationCallbacks *a, VkInstance *out) { say("CreateInstance", i->sType, i->flags, a, i->enabledLayerCount, i->enabledExtensionCount); auto &p = *i->pApplicationInfo;
    put(" %s %u %s %u %x\n", p.pApplicationName, p.applicationVersion, p.pEngineName, p.engineVersion, p.apiVersion); for (U k = 0; k < i->enabledLayerCount; ++k) put(" layer %s\n", i->ppEnabledLayerNames[k]); for (U k = 0; k < i->enabledExtensionCount; ++k) put(" extension %s\n", i->ppEnabledExtensionNames[k]);
    for (auto *s = (const VkBaseInStructure *)i->pNext; s; s = s->pNext) { if (s->sType == VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT) { auto *m = (const VkDebugUtilsMessengerCreateInfoEXT *)s; messenger(m); speaks = m->pfnUserCallback; speaks_to = m->pUserData; speak(false, "at-creation", "hello"); speaks = nullptr; }
        else if (s->sType == VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT) { auto *f = (const VkValidationFeaturesEXT *)s; say(" features", f->enabledValidationFeatureCount, *f->pEnabledValidationFeatures, f->disabledValidationFeatureCount); } else put(" unknown structure\n"); }
    if (i->enabledLayerCount && !with_layers) { ++layers_refused; *out = VK_NULL_HANDLE; return one_in(2) ? VK_ERROR_LAYER_NOT_PRESENT : VK_ERROR_EXTENSION_NOT_PRESENT; } if (instance_result) { *out = VK_NULL_HANDLE; return instance_result; } *out = (VkInstance)(uintptr_t)0x11; return VK_SUCCESS; }
FAKE(void, DestroyInstance, VkInstance i, const VkAllocationCallbacks *) { say("DestroyInstance", i); }
FAKE(VkResult, EnumerateInstanceExtensionProperties, const char *layer, U *n, VkExtensionProperties *out) { if (layer) put("a layer\n"); if (out) std::copy(instance_extensions.begin(), instance_extensions.begin() + *n, out); *n = (U)instance_extensions.size(); return extensions_result; }
FAKE(VkResult, EnumerateInstanceVersion, U *v) { *v = loader_version; return VK_SUCCESS; }
FAKE(VkResult, EnumerateInstanceLayerProperties, U *n, VkLayerProperties *out) { const char *const names[] = {"VK_LAYER_other", "VK_LAYER_KHRONOS_validation"}; if (out) for (U k = 0; k < *n; ++k) { out[k] = {}; snprintf(out[k].layerName, sizeof out[k].layerName, "%s", names[k]); out[k].specVersion = VK_MAKE_API_VERSION(0, 1, 4, 300 + k); out[k].implementationVersion = 7 + k; } *n = 2; return VK_SUCCESS; }
FAKE(VkResult, CreateDebugUtilsMessengerEXT, VkInstance i, const VkDebugUtilsMessengerCreateInfoEXT *m, const VkAllocationCallbacks *, VkDebugUtilsMessengerEXT *out) { say("CreateMessenger", i, m->sType, m->pNext); messenger(m); if (messenger_result) return messenger_result; speaks = m->pfnUserCallback; speaks_to = m->pUserData; return create(out, "CreateMessenger"); }
FAKE(void, DestroyDebugUtilsMessengerEXT, VkInstance i, VkDebugUtilsMessengerEXT m, const VkAllocationCallbacks *) { say("in", i); speak(false, "at-the-end", "bye"); gone("DestroyMessenger", id(m)); speaks = nullptr; }
FAKE(VkResult, SetDebugUtilsObjectNameEXT, VkDevice d, const VkDebugUtilsObjectNameInfoEXT *n) { say("SetName", d, n->sType, n->pNext, n->objectType, n->objectHandle); put(" %s\n", n->pObjectName); return VK_SUCCESS; }
/* ---- what the other tests' devices do not ask */
static VkPhysicalDeviceMemoryProperties gpu_memory;
FAKE(void, GpuMemory, VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *out) { *out = gpu_memory; }
FAKE(void, GetPhysicalDeviceProperties2, VkPhysicalDevice p, VkPhysicalDeviceProperties2 *o) { o->properties = gpu_of(p).props;
    if (o->pNext) switch ((int)((VkBaseOutStructure *)o->pNext)->sType) {
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES: ((VkPhysicalDeviceSubgroupProperties *)o->pNext)->subgroupSize = 64; break;
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES: { auto *d = (VkPhysicalDeviceDriverProperties *)o->pNext; d->driverID = VK_DRIVER_ID_MESA_RADV; snprintf(d->driverName, sizeof d->driverName, "paper"); snprintf(d->driverInfo, sizeof d->driverInfo, "Mesa 24.3"); break; }
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES: { auto *i = (VkPhysicalDeviceDescriptorIndexingProperties *)o->pNext; i->maxPerStageDescriptorUpdateAfterBindSamplers = i->maxPerStageDescriptorUpdateAfterBindSampledImages = i->maxDescriptorSetUpdateAfterBindSamplers = i->maxDescriptorSetUpdateAfterBindSampledImages = 4096; break; }
    default: put("an unknown question %d\n", (int)((VkBaseOutStructure *)o->pNext)->sType); } }
FAKE(void, GetPhysicalDeviceFormatProperties, VkPhysicalDevice, VkFormat, VkFormatProperties *f) { *f = {~0u, ~0u, ~0u}; }
FAKE(void, GetDeviceQueue, VkDevice d, U family, U at, VkQueue *q) { say("GetDeviceQueue", d, family, at); *q = QUEUE; }
#ifdef _WIN32
static LONG fault_filter(EXCEPTION_POINTERS *x) { return x->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH; }
static void fault() { __try { const ULONG_PTR how[2] = {below(2), 0x1234}; RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, below(3), how); } __except (fault_filter(GetExceptionInformation())) {} } /* one that something handles */
#else
static void fault() {}
#endif
FAKE(void, DestroyDevice, VkDevice d, const VkAllocationCallbacks *) { if (faulty) { ++faults; fault(); } gone("DestroyDevice", id(d)); }
FAKE(VkResult, CreatePipelineCache, VkDevice, const VkPipelineCacheCreateInfo *i, const VkAllocationCallbacks *, VkPipelineCache *out) { say("CreatePipelineCache", i->sType, i->initialDataSize); return create(out, "CreatePipelineCache"); }
END(PipelineCache, VkPipelineCache)
FAKE(VkResult, GetPipelineCacheData, VkDevice, VkPipelineCache, size_t *n, void *) { *n = 0; return VK_SUCCESS; }
FAKE(VkResult, ResetDescriptorPool, VkDevice, VkDescriptorPool p, VkDescriptorPoolResetFlags f) { say("ResetDescriptorPool", p, f); return VK_SUCCESS; }
FAKE(VkResult, QueueWaitIdle, VkQueue) { return VK_SUCCESS; } FAKE(VkResult, GetFenceStatus, VkDevice, VkFence) { return VK_SUCCESS; }
static void unasked() { put("a function that is never called\n"); }

static std::map<std::string, PFN_vkVoidFunction> functions; static bool told_missing;
static void functions_made() { Device d; setup(d); d.owner = 0;
#define F(name) d.fn.name = f_##name;
    F(GetPhysicalDeviceSurfaceCapabilitiesKHR) F(GetPhysicalDeviceSurfaceFormatsKHR) F(GetPhysicalDeviceSurfacePresentModesKHR) F(CreateSwapchainKHR) F(DestroySwapchainKHR) F(DestroySurfaceKHR) F(GetSwapchainImagesKHR) F(CreateFence) F(DestroyFence) F(WaitForFences) F(ResetFences) F(AcquireNextImageKHR) F(QueuePresentKHR)
    F(EnumeratePhysicalDevices) F(GetPhysicalDeviceProperties) F(GetPhysicalDeviceQueueFamilyProperties) F(EnumerateDeviceExtensionProperties) F(GetPhysicalDeviceFeatures2) F(CreateDevice) F(DestroyDevice) F(DestroyInstance) F(GetPhysicalDeviceProperties2) F(GetPhysicalDeviceFormatProperties) F(GetDeviceQueue)
    F(CreatePipelineCache) F(DestroyPipelineCache) F(GetPipelineCacheData) F(ResetDescriptorPool) F(QueueWaitIdle) F(GetFenceStatus) F(GetBufferDeviceAddress) F(CreateBufferView) F(DestroyBufferView)
#undef F
    d.fn.GetPhysicalDeviceSurfaceSupportKHR = f_FamilyPresents; d.fn.GetPhysicalDeviceMemoryProperties = f_GpuMemory;
#define F(name) functions["vk" #name] = d.fn.name ? (PFN_vkVoidFunction)d.fn.name : unasked;
    FGO_VK_INSTANCE_FUNCTIONS(F) FGO_VK_DEVICE_FUNCTIONS(F) F(CmdSetColorBlendEnableEXT) F(CmdSetColorBlendEquationEXT) F(CmdSetColorWriteMaskEXT)
#undef F
#define F(name) functions["vk" #name] = (PFN_vkVoidFunction)f_##name;
    F(CreateInstance) F(EnumerateInstanceExtensionProperties) F(EnumerateInstanceVersion) F(EnumerateInstanceLayerProperties) F(CreateDebugUtilsMessengerEXT) F(DestroyDebugUtilsMessengerEXT) F(SetDebugUtilsObjectNameEXT)
#undef F
}
static PFN_vkVoidFunction find(const char *name) { if (missing == name || missing_too == name) { ++lacking; return nullptr; } const auto f = functions.find(name); if (f == functions.end()) { put("no function %s\n", name); return nullptr; } return f->second; }
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL f_GetDeviceProcAddr(VkDevice, const char *name) { return find(name); }
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL f_GetInstanceProcAddr(VkInstance, const char *name) { return find(name); }

/* ---- the window; it is deleted by the backend that asked for it */
static struct { U w, h, generation, mode; bool hidden, closing, made, there, own_loader, monitor; std::string name; std::vector<const char *> extensions; VkResult surface; } screen;
struct Window : PaperWindow {
    ~Window() override { put("the window is gone\n"); }
    bool create(U w, U h, const char *title) override { put("window %u %u %s\n", w, h, title); return screen.made; } void client_size(U *w, U *h) override { *w = screen.w; *h = screen.h; } bool minimized() override { return screen.hidden; } bool close_requested() override { return screen.closing; }
    U pump(U most) override { put("pump %u\n", most); return 3; } fgo_status set_pointer_sink(fgo_pointer_sink f, void *u) override { say("pointer", f != nullptr, u); return FGO_OK; } fgo_status set_input_sink(fgo_host_input_sink f, void *u) override { say("input", f != nullptr, u); return FGO_UNAVAILABLE; }
    fgo_status activate() override { put("activate\n"); return screen.hidden ? FGO_UNAVAILABLE : FGO_OK; } void place_scaled(U w, U h, bool fill) override { put("place %u %u %d\n", w, h, fill); } fgo_status set_mode(U mode, U w, U h) override { put("mode %u %u %u\n", mode, w, h); return mode > 2 ? FGO_INVALID : FGO_OK; }
    bool monitor(U *w, U *h, U *ww, U *wh, U *hz) override { *w = 1920; *h = 1080; *ww = 1900; *wh = 1000; *hz = 60; return screen.monitor; } void set_content(U w, U h) override { put("content %u %u\n", w, h); } fgo_status post_key(U code, int down) override { put("key %u %d\n", code, down); return FGO_OK; }
    void instance_extensions(std::vector<const char *> &out) override { out = screen.extensions; } VkResult create_surface(VkInstance i, PFN_vkGetInstanceProcAddr get, VkSurfaceKHR *s) override { say("CreateSurface", i, get == f_GetInstanceProcAddr); if (screen.surface) return screen.surface; return ::create(s, "CreateSurface"); }
    U surface_generation() override { return screen.generation; } PFN_vkGetInstanceProcAddr loader() override { return screen.own_loader ? f_GetInstanceProcAddr : nullptr; } const char *name() const override { return screen.name.c_str(); } const char *error() const override { return "no display"; } };
void *backend_window(const char **why) { if (!screen.there) { *why = "no window system"; return nullptr; } return static_cast<VkWindow *>(new Window()); }
namespace fgovk { VkWindow *vk_window_make(const char **why) { return (VkWindow *)backend_window(why); } }

/* ---- the objects, asked directly: several pipelines at once, and a driver that writes a handle and refuses */
static VkResult direct; static N direct_from;
FAKE(VkResult, DirectBuffer, VkDevice, const VkBufferCreateInfo *, const VkAllocationCallbacks *, VkBuffer *out) { *out = (VkBuffer)++direct_from; return direct; }
FAKE(VkResult, DirectPipelines, VkDevice, VkPipelineCache, U count, const VkGraphicsPipelineCreateInfo *, const VkAllocationCallbacks *, VkPipeline *out) { for (U k = 0; k < count; ++k) out[k] = k == 1 ? VK_NULL_HANDLE : (VkPipeline)++direct_from; return direct; }
static std::string objects(bool cxx) { { Device d; setup(d); } Device d; d.log = {said, nullptr}; d.fn.CreateBuffer = f_DirectBuffer; d.fn.CreateGraphicsPipelines = f_DirectPipelines; d.fn.DestroyPipeline = [](VkDevice, VkPipeline p, const VkAllocationCallbacks *) { say("DestroyPipeline", p); };
    cxx ? backend_track_cxx(&d.fn, d.log) : vk_track_objects(&d); direct_from = 0x900000; const auto report = [&] { cxx ? backend_report_cxx(d.log) : vk_report_objects(&d); }; report(); VkBuffer b = VK_NULL_HANDLE; VkPipeline p[12] = {};
    for (VkResult r : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_SUCCESS}) { direct = r; put("%d\n", d.fn.CreateBuffer(DEVICE, nullptr, nullptr, &b)); put("%d\n", d.fn.CreateGraphicsPipelines(DEVICE, VK_NULL_HANDLE, 12, nullptr, nullptr, p)); report(); }
    d.fn.DestroyPipeline(DEVICE, p[3], nullptr); d.fn.DestroyPipeline(DEVICE, VK_NULL_HANDLE, nullptr); report(); return text; }

/* ---- a session */
static N notes_read; /* of what goes to the error stream */
static std::atomic<bool> elsewhere; /* the stream's thread may be writing */
static void heard(void *, U severity, const char *message) { std::string m = message; for (const char *end : {" ownership checks", ": %s", "(first in", " ms)"}) { const size_t at = m.find(end); if (at != std::string::npos) m.resize(at); } /* times, and how often a thread waited */
    if (m.find("Vulkan stream thread:") == 0) { const size_t at = m.find("payload bytes)"); if (at != std::string::npos) m.resize(at); } said(nullptr, severity, m.c_str()); if (m.size() > 1000) put("of %zu\n", m.size()); }
static const char *const SETTINGS[] = {"FGO_VK_VALIDATION", "FGO_VK_LAYER_PATH", "FGO_VK_CALL_TIMING", "FGO_VK_TRACK_OBJECTS", "FGO_VK_THREADED_RECORD", "FGO_VK_ASYNC_STREAM", "FGO_VK_SCALER", "FGO_VK_SURFACE_FIRST", "FGO_VK_CLOSE_AT_PRESENT", "FGO_VK_WINDOW_FILL", "FGO_VK_HOST_BUFFERS", "FGO_SHADER_CACHE"};
typedef fgo_status (*Create)(const fgo_device_desc *, void **, fgo_semantic_ops *);
static std::string session(bool cxx, N seed) {
    namespace fs = std::filesystem; const Create make = cxx ? fgo_vk3_create_cxx : fgo_vk3_create; { Device d; setup(d); } rng = seed * 104729; unread = false; fences.clear(); lent.clear(); speaks = nullptr;
    const fs::path where = fs::path(dir) / "backend-run"; std::error_code held; fs::remove_all(where, held); fs::create_directories(where); const std::string at = where.string();
    /* the settings */
    set("FGO_VK_VALIDATION", pick({"", "", "", "1", "sync", "0"})); set("FGO_VK_LAYER_PATH", one_in(3) ? "somewhere" : ""); set("FGO_VK_CALL_TIMING", one_in(3) ? "1" : ""); set("FGO_VK_TRACK_OBJECTS", one_in(3) ? "1" : ""); set("FGO_VK_THREADED_RECORD", one_in(2) ? "inline" : "0"); const bool async = one_in(3); set("FGO_VK_ASYNC_STREAM", async ? "1" : "0");
    set("FGO_VK_SCALER", one_in(5) ? "bilinear" : ""); set("FGO_VK_SURFACE_FIRST", one_in(4) ? "1" : ""); set("FGO_VK_CLOSE_AT_PRESENT", one_in(4) ? "2" : ""); set("FGO_VK_WINDOW_FILL", one_in(3) ? "1" : ""); set("FGO_VK_HOST_BUFFERS", pick({"", "", "vram", "sysmem"})); const bool timing = !strcmp(getenv("FGO_VK_CALL_TIMING") ? getenv("FGO_VK_CALL_TIMING") : "", "1");
    /* the computer */
    make_gpus(); if (!one_in(6)) { if (gpus.empty()) gpus.assign(1, {}); for (auto &g : gpus) { g.lacks = 0; g.props.apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 280); g.props.vendorID %= 4000; VkQueueFamilyProperties f{}; f.queueFlags = 7; f.queueCount = 1; f.timestampValidBits = 64; g.families.assign(1, f); g.presents.assign(1, 1);
        bool swap = false; for (auto &e : g.extensions) swap |= !strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME); if (!swap) { VkExtensionProperties x{}; snprintf(x.extensionName, sizeof x.extensionName, "%s", VK_KHR_SWAPCHAIN_EXTENSION_NAME); g.extensions.push_back(x); } } }
    for (auto &g : gpus) { auto &l = g.props.limits; l.minUniformBufferOffsetAlignment = 64; l.minStorageBufferOffsetAlignment = 16; l.maxUniformBufferRange = 65536; l.maxDescriptorSetUniformBuffersDynamic = 72; l.maxDescriptorSetStorageBuffersDynamic = 16; l.maxSamplerAnisotropy = 16; l.maxImageDimension2D = 8192; for (U k = 0; k < 16; ++k) g.props.pipelineCacheUUID[k] = (uint8_t)rnd(); }
    gpu_memory = {}; gpu_memory.memoryHeapCount = 2; gpu_memory.memoryHeaps[0] = {4ull << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}; gpu_memory.memoryHeaps[1] = {16ull << 30, 0}; gpu_memory.memoryTypeCount = 3; gpu_memory.memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
    gpu_memory.memoryTypes[1] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 1}; gpu_memory.memoryTypes[2] = {(VkMemoryPropertyFlags)(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | (one_in(2) ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT : 0)), 0};
    caps = {}; caps.minImageCount = 2; caps.maxImageCount = 8; caps.currentExtent = {640, 360}; caps.minImageExtent = {1, 1}; caps.maxImageExtent = {8192, 8192}; caps.maxImageArrayLayers = 1; caps.supportedTransforms = caps.currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; caps.supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; caps.supportedUsageFlags = 0x1f;
    formats = {{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}}; modes = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR}; pictures = 3; next_picture = 0; acquire_result = present_result = fence_result = idle_result = asked_result = VK_SUCCESS; supported = 1;
    instance_extensions.clear(); for (const char *e : {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, "VK_KHR_external_memory_capabilities", "VK_KHR_get_physical_device_properties2"}) if (!one_in(4)) { VkExtensionProperties x{}; snprintf(x.extensionName, sizeof x.extensionName, "%s", e); instance_extensions.push_back(x); }
    loader_version = one_in(20) ? VK_API_VERSION_1_2 : VK_MAKE_API_VERSION(0, 1, 3 + below(2), 200); instance_result = one_in(20) ? pick<VkResult>({VK_ERROR_INCOMPATIBLE_DRIVER, VK_ERROR_OUT_OF_HOST_MEMORY}) : VK_SUCCESS; extensions_result = one_in(20) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; messenger_result = one_in(6) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; with_layers = !one_in(4); faulty = one_in(12);
    missing = one_in(8) ? pick<const char *>({"vkEnumerateInstanceVersion", "vkCreateDebugUtilsMessengerEXT", "vkCmdSetColorBlendEquationEXT", "vkCmdDraw", "vkQueueSubmit2", "vkCreateFence", "vkSetDebugUtilsObjectNameEXT", "vkEnumerateInstanceLayerProperties", "vkCmdResetQueryPool"}) : ""; missing_too = !missing.empty() && one_in(2) ? "vkCmdDispatch" : "";
    screen = {640, 360, 1, 0, false, false, !one_in(25), !one_in(25), true, !one_in(4), pick<const char *>({"win32", "win32", "sdl3", "paper"}), {VK_KHR_SURFACE_EXTENSION_NAME, "VK_KHR_paper_surface"}, one_in(25) ? VK_ERROR_NATIVE_WINDOW_IN_USE_KHR : VK_SUCCESS}; if (one_in(3)) screen.extensions.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
    if (seed % 40 == 39) { screen.own_loader = false; ++no_loader; } /* this computer's, which has no such surface */
    fail_at = one_in(8) ? 1 + (int)below(40) : 0; signaled = 0; memset(backend_calls_cxx(), 0, 40); memset(vk_call_counts, 0, 40);

    fgo_device_desc desc{}; desc.width = one_in(4) ? 2560 : 640; desc.height = one_in(4) ? 1440 : 360; desc.vertex_segment_bytes = desc.uniform_segment_bytes = 1024; desc.diagnostics = {heard, nullptr}; void *b = nullptr; fgo_semantic_ops o{};
    if (one_in(30)) desc.width = one_in(2) ? 0 : 4097; const fgo_status made = make(&desc, &b, &o); put("made %u\n", made); fgo_temporal_status ts{}; fgo_temporal_latest(&ts); put("offered %u %s\n", ts.available, ts.dlss_reason);
    const auto over = [&] { fail_at = 0; for (const char *n : SETTINGS) set(n, ""); put("left behind: %zu\n", live.size()); const N *n = cxx ? backend_calls_cxx() : vk_call_counts; if (timing) { many("timed", n, 4); timed_calls += n[0]; } if (text.find("Vulkan objects alive") != std::string::npos) ++tracked;
        if (fs::exists(where / "vulkan-shutdown.dmp")) { put("a dump %d\n", fs::file_size(where / "vulkan-shutdown.dmp") > 10000); ++dumps; }
        /* what a fault says, without where the test itself is */
        fflush(stderr); { std::ifstream notes(dir + "/backend.txt", std::ios::binary); notes.seekg((std::streamoff)notes_read); std::string line; while (std::getline(notes, line)) { notes_read += line.size() + 1; if (!line.empty() && line.back() == '\r') line.pop_back(); if (line.find("Vulkan release:") == std::string::npos && line.find("[2]   #") != 0) continue; if (line.find("[2]   #0") == 0 || line.find("backend_compare") != std::string::npos) line = line.substr(0, line.find(" path=")).substr(0, 60).find("minidump") != std::string::npos ? line.substr(0, line.find(" path=")) : "a place of the test"; put("%s\n", line.c_str()); } }
        return text; };
    if (made) { ++refused_opens; return over(); } ++opened;
    fgo_device *dev = nullptr; put("device %u\n", fgo_device_from_backend(&desc, b, o, &dev));
    std::vector<void *> all, shown; std::vector<N> sizes; fgo_stream_ops so{}; void *stream = nullptr; const auto cpu = [&] { return !one_in(3); }; std::vector<uint8_t> bytes(5000); for (auto &x : bytes) x = (uint8_t)rnd();
    for (int n = 0; n < 220; ++n) { ++asked; const U what = below(27); put("- %u\n", what); const size_t i = all.empty() ? 0 : below((U)all.size()); void *const one = all.empty() || one_in(40) ? nullptr : all[i]; const N size = all.empty() ? 0 : sizes[i], from = one_in(10) ? size + below(9) : below((U)size + 1), some = one_in(12) ? size + 1 : below((U)std::min<N>(size - std::min(from, size), 4000) + 1);
        switch (what) {
        case 0: case 1: case 2: { const fgo_buffer_desc d = {one_in(20) ? 0u : 1 + below(100000), one_in(2) ? 1u : 0u, cpu()}; void *x = nullptr; const fgo_status s = o.buffer(b, &d, &x); put("buffer %u %d\n", s, x != nullptr); if (!s) { all.push_back(x); sizes.push_back(d.bytes); } break; }
        case 3: { void *p = nullptr; const fgo_status s = o.buffer_map(b, one, from, some, &p); put("map %u %d\n", s, p != nullptr); if (!s && some) memset(p, (int)n, (size_t)some); break; }
        case 4: put("flush %u\n", o.buffer_flush(b, one, from, some)); break;
        case 5: case 6: put("write %u\n", o.buffer_write(b, one, from, one_in(30) ? nullptr : bytes.data(), some)); break;
        case 7: { std::vector<uint8_t> got(5000); signaled = ~0ull >> 1; put("read %u\n", o.buffer_read(b, one, from, got.data(), std::min<N>(some, 5000))); many("bytes", got.data(), got.size()); break; }
        case 8: put("copy %u\n", o.buffer_copy(b, one, from, all.empty() ? nullptr : all[below((U)all.size())], below(200), std::min<N>(some, 200))); break;
        case 9: { N a = 0; put("address %u ", o.buffer_address(b, one, one_in(30) ? nullptr : &a)); put("%llx\n", S(a)); break; }
        case 10: put("resident %u\n", o.buffer_resident(b, one, 1)); break;
        case 11: if (one) { o.delete_resource(b, FGO_KIND_BUFFER, one); all.erase(all.begin() + (long)i); sizes.erase(sizes.begin() + (long)i); } else o.delete_resource(b, FGO_KIND_BUFFER, nullptr); break;
        case 12: { fgo_texture_desc d{}; d.width = one_in(10) ? 0 : 64; d.height = 32; d.format = one_in(6) ? (decltype(d.format))99 : FGO_FORMAT_RGBA8_UNORM; void *x = nullptr; const fgo_status s = o.texture(b, &d, &x); put("texture %u %d\n", s, x != nullptr); if (!s) shown.push_back(x); fgo_sampler_desc q{}; put("sampler %u\n", o.sampler(b, &q, &x)); break; }
        case 13: { auto p = std::make_unique<fgo_frame_packet>(); memset((void *)p.get(), 0, sizeof *p); p->pass_count = below(3); p->draw_count = one_in(8); for (U k = 0; k < p->pass_count; ++k) { p->passes[k].target = shown.empty() ? nullptr : shown[below((U)shown.size())]; p->passes[k].pass.clear_rgba[0] = 0.5f; } put("submit %u\n", o.submit(b, one_in(20) ? nullptr : p.get())); break; }
        case 14: if (!shown.empty()) { o.delete_resource(b, FGO_KIND_TEXTURE, shown.back()); shown.pop_back(); } break;
        case 15: { if (one_in(2)) signaled = 1000000; U r = 9; const fgo_status s = o.poll(b, 0, &r); put("poll %u %u\n", s, r); break; }
        case 16: put("others %u %u\n", o.capture(b, 0, bytes.data(), 4), o.upload(b, 0, nullptr, below(2), nullptr, 0)); o.yield_thread(b); put("owner %d\n", o.owner_thread(b)); { int other = 7; std::thread([&] { other = o.owner_thread(b); }).join(); put("elsewhere %d\n", other); } break;
        case 17: case 18: { fgo_surface_info m{}; const fgo_status s = one_in(2) ? o.surface_info(b, one_in(20) ? nullptr : &m) : o.surface_pump(b, &m); put("surface %u: ", s); say("", m.version, m.backend, m.client_width, m.client_height, m.render_width, m.render_height, m.windowed, m.presentable, m.close_requested, m.messages_pumped, m.scaled_presentation); closed_by_player += m.close_requested; break; }
        case 19: { screen.closing = one_in(6); screen.hidden = one_in(5); if (one_in(3)) { screen.w = one_in(5) ? 0 : 300 + below(900); screen.h = 200 + below(500); caps.currentExtent = {screen.w, screen.h}; } break; }
        case 20: put("sinks %u %u\n", o.pointer_sink(b, nullptr, nullptr), o.input_sink(b, nullptr, nullptr)); put("key %u\n", o.post_key(b, below(200), below(2))); break;
        case 21: put("mode %u\n", o.window_mode(b, below(4))); put("activate %u\n", o.surface_activate(b)); break;
        case 22: { static U pixels[64 * 4]; fgo_overlay_frame f{}; f.count = below(2); f.layer[0] = {3, 4, 16, 16, pixels, 1 + (N)below(3)}; fgo_overlay_target t{}; const fgo_status s = o.overlay(b, one_in(5) ? nullptr : &f, one_in(5) ? nullptr : &t); put("overlay %u %u %u %u %u %u %u %llu %s %s %s %u %u %u\n", s, t.view_width, t.view_height, t.swap_width, t.swap_height, t.frame_width, t.frame_height, S(t.presents), t.device, t.api, t.present_mode, t.display_width, t.display_height, t.display_hz); break; }
        case 23: { const bool error = one_in(2); const std::string longest(one_in(4) ? 3000 : 20, 'x'); for (U k = one_in(20) ? 250 : 1; k; --k) speak(error, pick<const char *>({"VUID-1", "VUID-2", nullptr}), one_in(6) ? nullptr : longest.c_str()); (cxx ? backend_name_cxx : [](void *d, VkObjectType t, N h, const char *w) { vk_name((Device *)d, t, h, w); })(b, VK_OBJECT_TYPE_IMAGE, below(3), "a picture"); break; }
        case 24: if (!stream) { fgo_stream_ops x{}; void *self = nullptr; if (one_in(4)) { put("stream %u\n", o.stream_open(b, dev, "another", nullptr, &x, &self)); break; } const fgo_status s = o.stream_open(b, dev, "guest-gl45", at.c_str(), &x, &self); put("stream %u defers %d\n", s, x.defer != nullptr); if (!s) { so = x; stream = self; ++streams; } }
            else { fgo_stream_ops x{}; void *self = nullptr; put("a second %u\n", o.stream_open(b, dev, "guest-gl45", at.c_str(), &x, &self)); } break;
        case 25: if (stream) { const bool now = !so.defer || one_in(3); fgo_stream_args a{}; N r = 0; a.i[0] = pick<U>({0x0B71, 0x0BE2, 0x1F01}); const char *const name = pick<const char *>({"glEnable", "glDisable", "glDisable", "glFlush", one_in(9) ? "glNothing" : "glEnable"}); if (now) put("call %u\n", so.call(stream, name, &a, &r)); else { const int took = so.defer(stream, name, &a); (void)o.owner_thread(b); put("deferred %d\n", took); ++queued_commands; }
                if (one_in(3)) { if (one_in(5)) { signaled = 1000000; } put("present %u\n", so.present(stream)); } } break;
        case 26: if (stream) { N done = 0; put("completed %u ", so.completed(stream, &done)); put("%llu\n", S(done)); fgo_stream_stats q{}; put("stats %u ", so.stats(stream, &q)); put("%llu %llu %llu\n", S(q.calls), S(q.errors), S(q.presents)); frames_shown += q.presents; if (one_in(4)) { signaled = 1000000; put("close %u\n", so.close(stream)); stream = nullptr; } } break;
        } }
    fail_at = 0; signaled = ~0ull >> 1; if (stream) put("close %u\n", so.close(stream)); if (!one_in(6)) for (void *x : all) o.delete_resource(b, FGO_KIND_BUFFER, x); for (void *x : shown) o.delete_resource(b, FGO_KIND_TEXTURE, x);
    put("idle %u\n", o.wait_idle(b)); fgo_device_destroy(dev); return over(); }

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0); dir = argc > 1 ? argv[1] : "."; const N first = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1, last = argc > 3 ? strtoull(argv[3], nullptr, 10) : 400; std::filesystem::create_directories(dir);
    FILE *notes = freopen((dir + "/backend.txt").c_str(), "w", stderr); (void)notes; setvbuf(stderr, nullptr, _IONBF, 0); functions_made(); functions["vkGetDeviceProcAddr"] = (PFN_vkVoidFunction)f_GetDeviceProcAddr; char what[80];
    for (N seed = first; seed <= last; ++seed) { const std::string a = session(true, seed), b = session(false, seed); snprintf(what, sizeof what, "session %llu", S(seed)); compare(a, b, what); }
    compare(objects(true), objects(false), "objects");
    printf("%llu sessions, %llu not opened; %llu requests, %llu streams, %llu frames; %llu messages of the layer, not there %llu times\n", S(opened), S(refused_opens), S(asked), S(streams), S(frames_shown), S(spoken), S(layers_refused));
    printf("%llu times this computer's loader, %llu functions lacking, %llu faults, %llu dumps, %llu commands timed, %llu reports of objects, %llu commands queued, %llu windows closed\n", S(no_loader), S(lacking), S(faults), S(dumps), S(timed_calls), S(tracked), S(queued_commands), S(closed_by_player));
    if (last - first >= 199 && (opened < 170 || refused_opens < 60 || streams < 200 || spoken < 400 || layers_refused < 10 || no_loader < 4 || lacking < 20 || faults < 8 || timed_calls < 1000 || tracked < 40 || queued_commands < 120 || closed_by_player < 200)) { puts("the backend was not tried enough"); ++differences; }
    printf("%s: %d differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
