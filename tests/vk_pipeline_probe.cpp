/* Headless Vulkan pipeline probe: does this device's driver accept a
 * pipeline made of the given SPIR-V stage? No window, no game data. For bring-up of a driver without running the game, and
 * for bisecting a refused pipeline (the Adreno 740 OpCopyLogical refusal was found with it).
 *   vk_pipeline_probe <module.spv | fragment.spv@vertex.spv> ...      one line per argument: accepted / REFUSED / skipped
 * The stage comes from the module's entry point:
 *   vertex     a graphics pipeline of the vertex stage alone (rasteriser discard dynamic), one vertex binding with an
 *              attribute per input location, formats from the input types;
 *   fragment   needs a vertex stage whose outputs match its inputs (`fragment.spv@vertex.spv`); one colour attachment per
 *              output location, formats from the output types;
 *   compute    a compute pipeline.
 * Descriptor set layouts are derived from the module's resources (uniform / storage buffers, sampled / storage images,
 * samplers, texel buffers, arrays); one push-constant range of the device's maximum size. The device enables the core
 * features the renderer requires (vk_required_features.h) when present, and VK_EXT_shader_atomic_float when available.
 * Exit 0 when every module was accepted, 1 otherwise, 77 without a Vulkan loader or device.
 * Built for Windows (vulkan-1.dll) and Android / Linux (libvulkan.so): scripts/android/build-pipeline-probe.sh. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

/* ---- what a module declares, read from its SPIR-V ---- */
struct Module {
    std::vector<uint32_t> w;
    int model = -1;                                                  /* 0 vertex, 4 fragment, 5 compute */
    std::map<std::pair<uint32_t, uint32_t>, std::pair<VkDescriptorType, uint32_t>> resources; /* (set, binding) -> type, count */
    std::map<uint32_t, VkFormat> inputs, outputs;                    /* location -> format (one per location slot) */
    std::map<uint32_t, bool> capability;                             /* OpCapability values declared */
};
static VkFormat scalar_format(int kind, uint32_t width, uint32_t comps) {   /* kind 0 float, 1 int, 2 uint */
    static const VkFormat f32[4] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT};
    static const VkFormat s32[4] = {VK_FORMAT_R32_SINT, VK_FORMAT_R32G32_SINT, VK_FORMAT_R32G32B32_SINT, VK_FORMAT_R32G32B32A32_SINT};
    static const VkFormat u32[4] = {VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT};
    if (width != 32 || comps < 1 || comps > 4) return VK_FORMAT_UNDEFINED;
    return kind == 0 ? f32[comps - 1] : kind == 1 ? s32[comps - 1] : u32[comps - 1];
}
static bool parse(Module &m) {
    const std::vector<uint32_t> &w = m.w;
    if (w.size() < 5 || w[0] != 0x07230203u) return false;
    std::map<uint32_t, std::vector<uint32_t>> type;                 /* id -> opcode + operands */
    std::map<uint32_t, uint32_t> set, binding, location, constant, var_type, var_class;
    std::map<uint32_t, bool> builtin, buffer_block, block;
    std::map<uint32_t, std::map<uint32_t, bool>> member_builtin;
    for (size_t i = 5; i < w.size();) {
        const uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (!wc || i + wc > w.size()) return false;
        const uint32_t *a = &w[i + 1]; const uint32_t n = wc - 1;
        if (op == 15 && m.model < 0) m.model = (int)a[0];          /* OpEntryPoint */
        if (op == 17 && n >= 1) m.capability[a[0]] = true;
        if (op == 71 && n >= 3 && a[1] == 34) set[a[0]] = a[2];
        if (op == 71 && n >= 3 && a[1] == 33) binding[a[0]] = a[2];
        if (op == 71 && n >= 3 && a[1] == 30) location[a[0]] = a[2];
        if (op == 71 && n >= 2 && a[1] == 11) builtin[a[0]] = true;
        if (op == 71 && n >= 2 && a[1] == 3) buffer_block[a[0]] = true;
        if (op == 71 && n >= 2 && a[1] == 2) block[a[0]] = true;
        if (op == 72 && n >= 3 && a[2] == 11) member_builtin[a[0]][a[1]] = true;
        if (op >= 19 && op <= 39 && n >= 1) { std::vector<uint32_t> v(1, op); v.insert(v.end(), a, a + n); type[a[0]] = v; } /* [op, id, ...] */
        if (op == 43 && n >= 3) constant[a[1]] = a[2];
        if (op == 59 && n >= 3) { var_type[a[1]] = a[0]; var_class[a[1]] = a[2]; }
        i += wc;
    }
    auto t = [&](uint32_t id) -> const std::vector<uint32_t> * { auto f = type.find(id); return f == type.end() ? nullptr : &f->second; };
    for (auto &v : var_class) {
        const uint32_t id = v.first, sc = v.second;
        const std::vector<uint32_t> *p = t(var_type[id]); if (!p || (*p)[0] != 32) continue;   /* OpTypePointer */
        uint32_t pointee = (*p)[3], count = 1;
        /* resources */
        if (set.count(id) && binding.count(id)) {
            const std::vector<uint32_t> *q = t(pointee);
            while (q && ((*q)[0] == 28 || (*q)[0] == 29)) {          /* OpTypeArray / OpTypeRuntimeArray */
                if ((*q)[0] == 28) count *= constant.count((*q)[3]) ? constant[(*q)[3]] : 1;
                pointee = (*q)[2]; q = t(pointee);
            }
            if (!q) continue;
            VkDescriptorType dt;
            if (sc == 12) dt = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            else if (sc == 2) dt = buffer_block[pointee] ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            else if ((*q)[0] == 27) dt = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;      /* OpTypeSampledImage */
            else if ((*q)[0] == 26) dt = VK_DESCRIPTOR_TYPE_SAMPLER;
            else if ((*q)[0] == 25) {                                                   /* OpTypeImage: id, sampled type, dim, depth, arrayed, ms, sampled */
                const bool buf = (*q)[3] == 5, storage = (*q)[7] == 2;
                dt = buf ? (storage ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER)
                         : (storage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
            } else if ((*q)[0] == 5341) dt = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            else continue;
            m.resources[{set[id], binding[id]}] = {dt, count};
            continue;
        }
        /* stage inputs (1) / outputs (3) with a location, one format per location slot */
        if ((sc != 1 && sc != 3) || builtin[id] || !location.count(id)) continue;
        auto &io = sc == 1 ? m.inputs : m.outputs;
        uint32_t loc = location[id], slots = 1, elem = pointee;
        const std::vector<uint32_t> *q = t(elem);
        if (q && (*q)[0] == 28) { slots = constant.count((*q)[3]) ? constant[(*q)[3]] : 1; elem = (*q)[2]; q = t(elem); }
        if (!q) continue;
        uint32_t comps = 1, cols = 1; const std::vector<uint32_t> *s = q;
        if ((*s)[0] == 24) { cols = (*s)[3]; s = t((*s)[2]); }      /* OpTypeMatrix: one slot per column */
        if (s && (*s)[0] == 23) { comps = (*s)[3]; s = t((*s)[2]); } /* OpTypeVector */
        if (!s) continue;
        const int kind = (*s)[0] == 22 ? 0 : (*s)[0] == 21 ? ((*s)[3] ? 1 : 2) : -1;
        if (kind < 0) continue;
        const VkFormat f = scalar_format(kind, (*s)[2], comps);
        for (uint32_t k = 0; k < slots * cols; ++k) io[loc + k] = f;
    }
    return m.model >= 0;
}

#ifdef _WIN32
#include <windows.h>
static void *open_vulkan() { return (void *)LoadLibraryA("vulkan-1.dll"); }
static void *symbol(void *lib, const char *name) { return (void *)GetProcAddress((HMODULE)lib, name); }
#else
#include <dlfcn.h>
static void *open_vulkan() { void *l = dlopen("libvulkan.so", RTLD_NOW); return l ? l : dlopen("libvulkan.so.1", RTLD_NOW); }
static void *symbol(void *lib, const char *name) { return dlsym(lib, name); }
#endif
static bool load(const char *path, Module &m) {
    FILE *f = fopen(path, "rb"); if (!f) return false;
    uint32_t x; while (fread(&x, 4, 1, f) == 1) m.w.push_back(x); fclose(f);
    return parse(m);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: vk_pipeline_probe <module.spv | fragment.spv@vertex.spv>...\n"); return 2; }
    void *lib = open_vulkan();
    if (!lib) { printf("no Vulkan loader\n"); return 77; }
    auto gipa = (PFN_vkGetInstanceProcAddr)symbol(lib, "vkGetInstanceProcAddr");
#define I(name) auto name = (PFN_##name)gipa(inst, #name)
    VkInstance inst = VK_NULL_HANDLE;
    auto vkCreateInstance = (PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
    if (vkCreateInstance(&ici, nullptr, &inst) != VK_SUCCESS) { printf("no instance\n"); return 77; }
    I(vkEnumeratePhysicalDevices); I(vkGetPhysicalDeviceProperties); I(vkCreateDevice); I(vkGetPhysicalDeviceFeatures2);
    I(vkGetDeviceProcAddr); I(vkEnumerateDeviceExtensionProperties);
    uint32_t n = 1; VkPhysicalDevice pd; vkEnumeratePhysicalDevices(inst, &n, &pd);
    if (!n) { printf("no device\n"); return 77; }
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pd, &pr);
    VkPhysicalDeviceShaderAtomicFloatFeaturesEXT af{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT};
    VkPhysicalDeviceVulkan13Features q13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features q12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES}; q12.pNext = &q13;
    VkPhysicalDeviceVulkan11Features q11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES}; q11.pNext = &q12;
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f2.pNext = &q11;
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(pd, nullptr, &ne, nullptr);
    std::vector<VkExtensionProperties> exts(ne); vkEnumerateDeviceExtensionProperties(pd, nullptr, &ne, exts.data());
    bool has_af = false; for (auto &e : exts) has_af |= !strcmp(e.extensionName, VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);
    if (has_af) q13.pNext = &af;
    vkGetPhysicalDeviceFeatures2(pd, &f2);
    printf("device: %s, driver 0x%x, shaderInt64 %d, atomic float %d\n", pr.deviceName, pr.driverVersion, (int)f2.features.shaderInt64, (int)has_af);
    /* the renderer's required features, each only when the device has it (a missing one is reported) */
    VkPhysicalDeviceFeatures2 e2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    VkPhysicalDeviceVulkan11Features e11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features e12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features e13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    e2.pNext = &e11; e11.pNext = &e12; e12.pNext = &e13;
#define WANT(s, field, e) if (s.field) e.field = VK_TRUE; else printf("feature %s not available\n", #field);
    WANT(f2.features, textureCompressionBC, e2.features) WANT(f2.features, geometryShader, e2.features)
    WANT(f2.features, tessellationShader, e2.features) WANT(f2.features, samplerAnisotropy, e2.features)
    WANT(f2.features, independentBlend, e2.features) WANT(f2.features, fragmentStoresAndAtomics, e2.features)
    WANT(f2.features, vertexPipelineStoresAndAtomics, e2.features) WANT(f2.features, shaderStorageImageWriteWithoutFormat, e2.features)
    WANT(f2.features, shaderClipDistance, e2.features) WANT(f2.features, imageCubeArray, e2.features)
    WANT(f2.features, shaderImageGatherExtended, e2.features) WANT(f2.features, shaderInt64, e2.features)
    WANT(q11, shaderDrawParameters, e11) WANT(q12, bufferDeviceAddress, e12) WANT(q12, timelineSemaphore, e12)
    WANT(q12, runtimeDescriptorArray, e12) WANT(q12, descriptorBindingPartiallyBound, e12)
    WANT(q12, descriptorBindingSampledImageUpdateAfterBind, e12) WANT(q12, shaderSampledImageArrayNonUniformIndexing, e12)
    WANT(q12, hostQueryReset, e12) WANT(q12, uniformBufferStandardLayout, e12) WANT(q12, scalarBlockLayout, e12)
    WANT(q13, dynamicRendering, e13) WANT(q13, synchronization2, e13)
    VkPhysicalDeviceShaderAtomicFloatFeaturesEXT eaf = af; eaf.pNext = nullptr;
    std::vector<const char *> enable;
    if (has_af) { e13.pNext = &eaf; enable.push_back(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME); }
    float prio = 1;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qci.queueFamilyIndex = 0; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dci.pNext = &e2; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = (uint32_t)enable.size(); dci.ppEnabledExtensionNames = enable.data();
    VkDevice dev;
    if (vkCreateDevice(pd, &dci, nullptr, &dev) != VK_SUCCESS) { printf("vkCreateDevice failed\n"); return 1; }
#define D(name) auto name = (PFN_##name)vkGetDeviceProcAddr(dev, #name)
    D(vkCreateShaderModule); D(vkCreatePipelineLayout); D(vkCreateGraphicsPipelines); D(vkCreateComputePipelines); D(vkDestroyPipeline);
    D(vkDestroyShaderModule); D(vkCreateDescriptorSetLayout); D(vkDestroyDescriptorSetLayout); D(vkDestroyPipelineLayout);
    VkPushConstantRange pc{VK_SHADER_STAGE_ALL, 0, pr.limits.maxPushConstantsSize};
    int failures = 0, accepted = 0, skipped = 0;
    for (int a = 1; a < argc; ++a) {
        std::string arg = argv[a], vs_path; const size_t at = arg.find('@');
        if (at != std::string::npos) { vs_path = arg.substr(at + 1); arg.resize(at); }
        Module m, v;
        if (!load(arg.c_str(), m)) { printf("%s: cannot read or parse\n", arg.c_str()); ++failures; continue; }
        if (m.model != 0 && m.model != 4 && m.model != 5) { printf("%s: skipped (execution model %d)\n", arg.c_str(), m.model); ++skipped; continue; }
        if (m.model == 4 && (vs_path.empty() || !load(vs_path.c_str(), v))) { printf("%s: skipped (fragment stage without a vertex stage)\n", arg.c_str()); ++skipped; continue; }
        /* a module that needs a feature this device lacks is not a driver refusal: the renderer translates it otherwise */
        const char *missing = nullptr;
        if (m.capability.count(11) && !f2.features.shaderInt64) missing = "shaderInt64";
        if (m.capability.count(6033) && !af.shaderBufferFloat32AtomicAdd) missing = "shaderBufferFloat32AtomicAdd";
        if (missing) { printf("%s: skipped (needs %s, which this device lacks)\n", arg.c_str(), missing); ++skipped; continue; }
        /* layout: the resources of every stage of the pipeline */
        auto res = m.resources; for (auto &r : v.resources) res.insert(r);
        uint32_t sets = 0; for (auto &r : res) if (r.first.first + 1 > sets) sets = r.first.first + 1;
        std::vector<VkDescriptorSetLayout> sl(sets);
        for (uint32_t s = 0; s < sets; ++s) { std::vector<VkDescriptorSetLayoutBinding> b;
            for (auto &r : res) if (r.first.first == s) b.push_back({r.first.second, r.second.first, r.second.second, VK_SHADER_STAGE_ALL, nullptr});
            VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; di.bindingCount = (uint32_t)b.size(); di.pBindings = b.data();
            vkCreateDescriptorSetLayout(dev, &di, nullptr, &sl[s]); }
        VkPipelineLayoutCreateInfo lj{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; lj.setLayoutCount = sets; lj.pSetLayouts = sl.data();
        lj.pushConstantRangeCount = 1; lj.pPushConstantRanges = &pc;
        VkPipelineLayout layout; vkCreatePipelineLayout(dev, &lj, nullptr, &layout);
        VkShaderModule sm = VK_NULL_HANDLE, vm = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = m.w.size() * 4; mi.pCode = m.w.data();
        VkResult r = vkCreateShaderModule(dev, &mi, nullptr, &sm);
        if (r == VK_SUCCESS && m.model == 4) { mi.codeSize = v.w.size() * 4; mi.pCode = v.w.data(); r = vkCreateShaderModule(dev, &mi, nullptr, &vm); }
        VkPipeline pl = VK_NULL_HANDLE;
        if (r == VK_SUCCESS && m.model == 5) {
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; ci.layout = layout;
            ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main", nullptr};
            r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &pl);
        } else if (r == VK_SUCCESS) {
            VkPipelineShaderStageCreateInfo st[2] = {};
            for (auto &s : st) { s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; s.pName = "main"; }
            st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = m.model == 4 ? vm : sm;
            st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = sm;
            const Module &vert = m.model == 4 ? v : m;
            std::vector<VkVertexInputAttributeDescription> attrs; uint32_t offset = 0;
            for (auto &in : vert.inputs) { attrs.push_back({in.first, 0, in.second, offset}); offset += 16; }
            VkVertexInputBindingDescription vb{0, offset ? offset : 16, VK_VERTEX_INPUT_RATE_VERTEX};
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            if (!attrs.empty()) { vi.vertexBindingDescriptionCount = 1; vi.pVertexBindingDescriptions = &vb;
                vi.vertexAttributeDescriptionCount = (uint32_t)attrs.size(); vi.pVertexAttributeDescriptions = attrs.data(); }
            VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            ia.topology = m.model == 0 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = 1; vp.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; rs.lineWidth = 1;
            VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            /* colour attachments: one per fragment output location (vertex-only: one RGBA16F); gaps are VK_FORMAT_UNDEFINED */
            std::vector<VkFormat> colors; std::vector<VkPipelineColorBlendAttachmentState> blends;
            if (m.model == 4) { for (auto &o : m.outputs) { if (o.first >= 8) continue; if (colors.size() <= o.first) colors.resize(o.first + 1, VK_FORMAT_UNDEFINED);
                    const VkFormat f = o.second;   /* float outputs -> RGBA16F, integer ones -> RGBA32 of their signedness */
                    colors[o.first] = f == VK_FORMAT_R32_SINT || f == VK_FORMAT_R32G32_SINT || f == VK_FORMAT_R32G32B32_SINT || f == VK_FORMAT_R32G32B32A32_SINT
                                          ? VK_FORMAT_R32G32B32A32_SINT
                                      : f == VK_FORMAT_R32_UINT || f == VK_FORMAT_R32G32_UINT || f == VK_FORMAT_R32G32B32_UINT || f == VK_FORMAT_R32G32B32A32_UINT
                                          ? VK_FORMAT_R32G32B32A32_UINT : VK_FORMAT_R16G16B16A16_SFLOAT; } }
            else colors.push_back(VK_FORMAT_R16G16B16A16_SFLOAT);
            for (size_t k = 0; k < colors.size(); ++k) { VkPipelineColorBlendAttachmentState b{}; b.colorWriteMask = 0xf; blends.push_back(b); }
            VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            cb.attachmentCount = (uint32_t)blends.size(); cb.pAttachments = blends.data();
            VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE};
            VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dy.dynamicStateCount = 3; dy.pDynamicStates = dyn;
            VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            ri.colorAttachmentCount = (uint32_t)colors.size(); ri.pColorAttachmentFormats = colors.data(); ri.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
            VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; ci.pNext = &ri;
            ci.stageCount = m.model == 4 ? 2 : 1; ci.pStages = st;
            ci.pVertexInputState = &vi; ci.pInputAssemblyState = &ia; ci.pViewportState = &vp; ci.pRasterizationState = &rs; ci.pMultisampleState = &ms;
            ci.pDepthStencilState = &ds; ci.pColorBlendState = &cb; ci.pDynamicState = &dy; ci.layout = layout;
            r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &pl);
        }
        printf("%s: %s (VkResult %d)\n", arg.c_str(), r == VK_SUCCESS ? "accepted" : "REFUSED", (int)r);
        if (r != VK_SUCCESS) ++failures; else ++accepted;
        if (pl) vkDestroyPipeline(dev, pl, nullptr);
        if (sm) vkDestroyShaderModule(dev, sm, nullptr);
        if (vm) vkDestroyShaderModule(dev, vm, nullptr);
        vkDestroyPipelineLayout(dev, layout, nullptr);
        for (auto s : sl) vkDestroyDescriptorSetLayout(dev, s, nullptr);
        fflush(stdout);
    }
    printf("accepted %d, refused %d, skipped %d\n", accepted, failures, skipped);
    return failures ? 1 : 0;
}
