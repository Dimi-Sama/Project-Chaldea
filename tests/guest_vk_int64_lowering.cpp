/* The 32-bit lowering of shader 64-bit integers (src/render/vulkan/vk_spirv_int64.h) executed on a real GPU.
 *
 * One compute shader computes, for each pair (a, b) of 64-bit inputs, every operation the lowering rewrites: add, sub, mul
 * (by a variable and by constants), negate, and / or / xor / not, shifts by a variable count and by 0, 1, 31, 32, 33 and 63
 * (logical and arithmetic), the ten comparisons, 32 <-> 64 conversions (zero / sign extension, truncation), conversion to
 * float (unsigned and signed), the uvec2 bitcasts, a 64-bit constant, and a store through a buffer reference made from a
 * 64-bit address plus a 64-bit offset (a pointer in the game's particle shaders). The same SPIR-V runs twice on a device that
 * has shaderInt64: as glslang produced it (native 64-bit integers) and after spirv_lower_int64 (no Int64 capability). Both
 * outputs must be identical word for word, and equal to a CPU reference of the same operations. Inputs: every pair of 22
 * edge values (0, 1, sign boundaries, word boundaries, float rounding boundaries ...) and 6000 random pairs of random sizes.
 *   guest_vk_int64_lowering_tests            exit 0 = all equal; 77 = no Vulkan device with shaderInt64 (skipped)
 */
#include "../src/render/vulkan/vk_glsl.h"
#include "../src/render/vulkan/vk_spirv_int64.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace fgovk;
static const unsigned K = 48; /* result words per input pair */

/* struct copies between a buffer layout and a function variable, which glslang writes as OpCopyLogical (SPIR-V 1.4+), with
   nested structs and arrays; spirv_expand_copy_logical must give the same bytes. One word is changed on the way. */
static const char *COPY_SHADER = R"(#version 460
layout(local_size_x = 64) in;
struct Inner { vec2 a; uint b[3]; };
struct S { vec4 p; Inner in2[2]; ivec3 q; float r; };
layout(std430, binding = 0) readonly buffer IA { S src[]; };
layout(std430, binding = 2) writeonly buffer O { S dst[]; };
layout(push_constant) uniform P { uint n; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= n) return;
    S t = src[i];
    t.in2[1].b[2] ^= 0x5a5a5a5au;
    Inner x[2] = t.in2;
    t.in2[0] = x[1]; t.in2[1] = x[0];
    dst[i] = t;
}
)";
static const unsigned COPY_WORDS = 20; /* sizeof(S) in std430 / 4 */

static const char *SHADER = R"(#version 460
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_buffer_reference : require
layout(local_size_x = 64) in;
layout(std430, set = 0, binding = 0) readonly buffer InA { uint64_t v[]; } in_a;
layout(std430, set = 0, binding = 1) readonly buffer InB { uint64_t v[]; } in_b;
layout(std430, set = 0, binding = 2) writeonly buffer Out { uint64_t v[]; } outr;
layout(buffer_reference, std430, buffer_reference_align = 4) buffer U32Ref { uint v; };
layout(push_constant) uniform PC { uint n; uint pad; uint64_t scratch; } pc;
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.n) return;
    uint64_t a = in_a.v[i], b = in_b.v[i];
    int64_t sa = int64_t(a), sb = int64_t(b);
    uint o = i * 48u;
    uint64_t s = b & 63ul;
    outr.v[o + 0] = a + b;
    outr.v[o + 1] = a - b;
    outr.v[o + 2] = a * b;
    outr.v[o + 3] = uint64_t(-sa);
    outr.v[o + 4] = a & b;
    outr.v[o + 5] = a | b;
    outr.v[o + 6] = a ^ b;
    outr.v[o + 7] = ~a;
    outr.v[o + 8] = a << s;
    outr.v[o + 9] = a >> s;
    outr.v[o + 10] = uint64_t(sa >> int64_t(s));
    outr.v[o + 11] = a << 1;
    outr.v[o + 12] = a << 31;
    outr.v[o + 13] = a << 32;
    outr.v[o + 14] = a << 33;
    outr.v[o + 15] = a << 63;
    outr.v[o + 16] = a >> 1;
    outr.v[o + 17] = a >> 31;
    outr.v[o + 18] = a >> 32;
    outr.v[o + 19] = a >> 33;
    outr.v[o + 20] = a >> 63;
    outr.v[o + 21] = uint64_t(sa >> 1);
    outr.v[o + 22] = uint64_t(sa >> 32);
    outr.v[o + 23] = uint64_t(sa >> 63);
    uint flags = 0u;
    if (a < b) flags |= 1u;   if (a <= b) flags |= 2u;   if (a > b) flags |= 4u;   if (a >= b) flags |= 8u;
    if (a == b) flags |= 16u; if (a != b) flags |= 32u;
    if (sa < sb) flags |= 64u; if (sa <= sb) flags |= 128u; if (sa > sb) flags |= 256u; if (sa >= sb) flags |= 512u;
    outr.v[o + 24] = uint64_t(flags);
    outr.v[o + 25] = uint64_t(floatBitsToUint(float(a)));
    outr.v[o + 26] = uint64_t(floatBitsToUint(float(sa)));
    outr.v[o + 27] = uint64_t(uint(a));
    outr.v[o + 28] = uint64_t(int64_t(int(a)));
    outr.v[o + 29] = uint64_t(uint(b >> 32));
    uvec2 w = unpackUint2x32(a);
    outr.v[o + 30] = packUint2x32(uvec2(w.y, w.x));
    outr.v[o + 31] = a * 8ul;
    outr.v[o + 32] = a + 0x100000000ul;
    outr.v[o + 33] = a * 0xfffffffful;
    outr.v[o + 34] = b - 0x8000000000000000ul;
    outr.v[o + 35] = 0x0123456789abcdeful;
    outr.v[o + 36] = (a > b) ? a : b;
    outr.v[o + 37] = uint64_t(sa < sb ? sa : sb);
    outr.v[o + 38] = uint64_t(uint(a) * 3u);
    outr.v[o + 39] = (a >> (s & 31ul)) ^ (b << (63ul - s));
    outr.v[o + 40] = uint64_t(sa * sb);
    outr.v[o + 41] = uint64_t(int(sb >> 40));
    outr.v[o + 42] = uint64_t(-1) - a;
    outr.v[o + 43] = (a & 0xfffful) | ((a >> 16) & 0xfffful) << 16 | ((a >> 32) & 0x3ul) << 32; /* the rain splash fields */
    outr.v[o + 44] = uint64_t(floatBitsToUint(float(a & 0xfffffful)));
    outr.v[o + 45] = uint64_t(floatBitsToUint(float(int64_t(a) >> 20)));
    U32Ref r = U32Ref(pc.scratch + uint64_t(i) * 4ul);
    r.v = uint(a ^ b);
    outr.v[o + 46] = uint64_t(r.v);
    outr.v[o + 47] = pc.scratch + uint64_t(i) * 4ul - pc.scratch;
}
)";

/* CPU reference of the same operations (two's complement, shifts taken modulo 64, float conversion correctly rounded) */
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static void reference(uint64_t a, uint64_t b, uint64_t *r) {
    const int64_t sa = (int64_t)a, sb = (int64_t)b;
    const unsigned s = (unsigned)(b & 63);
    r[0] = a + b; r[1] = a - b; r[2] = a * b; r[3] = (uint64_t)(0 - a); r[4] = a & b; r[5] = a | b; r[6] = a ^ b; r[7] = ~a;
    r[8] = a << s; r[9] = a >> s; r[10] = (uint64_t)(sa >> s);
    r[11] = a << 1; r[12] = a << 31; r[13] = a << 32; r[14] = a << 33; r[15] = a << 63;
    r[16] = a >> 1; r[17] = a >> 31; r[18] = a >> 32; r[19] = a >> 33; r[20] = a >> 63;
    r[21] = (uint64_t)(sa >> 1); r[22] = (uint64_t)(sa >> 32); r[23] = (uint64_t)(sa >> 63);
    uint32_t f = 0;
    if (a < b) f |= 1; if (a <= b) f |= 2; if (a > b) f |= 4; if (a >= b) f |= 8; if (a == b) f |= 16; if (a != b) f |= 32;
    if (sa < sb) f |= 64; if (sa <= sb) f |= 128; if (sa > sb) f |= 256; if (sa >= sb) f |= 512;
    r[24] = f;
    r[25] = fbits((float)a); r[26] = fbits((float)sa);
    r[27] = (uint32_t)a; r[28] = (uint64_t)(int64_t)(int32_t)(uint32_t)a; r[29] = (uint32_t)(b >> 32);
    r[30] = (a >> 32) | (a << 32);
    r[31] = a * 8; r[32] = a + 0x100000000ull; r[33] = a * 0xffffffffull; r[34] = b - 0x8000000000000000ull; r[35] = 0x0123456789abcdefull;
    r[36] = a > b ? a : b; r[37] = (uint64_t)(sa < sb ? sa : sb); r[38] = (uint32_t)((uint32_t)a * 3u);
    r[39] = (a >> (s & 31)) ^ (b << (63 - s));
    r[40] = (uint64_t)((uint64_t)sa * (uint64_t)sb); r[41] = (uint64_t)(int64_t)(int32_t)(sb >> 40); r[42] = ~0ull - a;
    r[43] = (a & 0xffff) | ((a >> 16) & 0xffff) << 16 | ((a >> 32) & 3) << 32;
    r[44] = fbits((float)(a & 0xffffff)); r[45] = fbits((float)(sa >> 20));
    r[46] = (uint32_t)(a ^ b); r[47] = 0; /* filled with i * 4 by the caller */
}

#define VKF(name) static PFN_##name name
VKF(vkCreateInstance); VKF(vkEnumeratePhysicalDevices); VKF(vkGetPhysicalDeviceProperties); VKF(vkGetPhysicalDeviceFeatures2);
VKF(vkGetPhysicalDeviceQueueFamilyProperties); VKF(vkGetPhysicalDeviceMemoryProperties); VKF(vkCreateDevice); VKF(vkGetDeviceQueue);
VKF(vkCreateBuffer); VKF(vkGetBufferMemoryRequirements); VKF(vkAllocateMemory); VKF(vkBindBufferMemory); VKF(vkMapMemory);
VKF(vkCreateShaderModule); VKF(vkCreateDescriptorSetLayout); VKF(vkCreatePipelineLayout); VKF(vkCreateComputePipelines);
VKF(vkCreateDescriptorPool); VKF(vkAllocateDescriptorSets); VKF(vkUpdateDescriptorSets); VKF(vkCreateCommandPool);
VKF(vkAllocateCommandBuffers); VKF(vkBeginCommandBuffer); VKF(vkCmdBindPipeline); VKF(vkCmdBindDescriptorSets); VKF(vkCmdPushConstants);
VKF(vkCmdDispatch); VKF(vkEndCommandBuffer); VKF(vkQueueSubmit); VKF(vkQueueWaitIdle); VKF(vkGetBufferDeviceAddress);
VKF(vkDestroyDevice); VKF(vkDestroyInstance); VKF(vkResetCommandBuffer);

struct Buf { VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; void *p = nullptr; VkDeviceSize size = 0; };
static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memprops;
static bool make_buffer(Buf &out, VkDeviceSize size, bool address) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | (address ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0);
    if (vkCreateBuffer(dev, &bi, nullptr, &out.b) != VK_SUCCESS) return false;
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(dev, out.b, &req);
    uint32_t type = UINT32_MAX;
    for (uint32_t t = 0; t < memprops.memoryTypeCount; ++t)
        if ((req.memoryTypeBits & (1u << t)) && (memprops.memoryTypes[t].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                                                    (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) { type = t; break; }
    if (type == UINT32_MAX) return false;
    VkMemoryAllocateFlagsInfo fi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO}; fi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type; if (address) ai.pNext = &fi;
    if (vkAllocateMemory(dev, &ai, nullptr, &out.m) != VK_SUCCESS || vkBindBufferMemory(dev, out.b, out.m, 0) != VK_SUCCESS) return false;
    out.size = size;
    return vkMapMemory(dev, out.m, 0, size, 0, &out.p) == VK_SUCCESS;
}

int main() {
    /* the module: native, and lowered */
    std::vector<uint32_t> native, lowered;
    std::string log;
    if (!glsl_compile_vulkan_compute(SHADER, native, log)) { fprintf(stderr, "compile failed: %s\n", log.c_str()); return 1; }
    lowered = native;
    Int64Lowering info;
    if (!spirv_lower_int64(lowered, info, log)) { fprintf(stderr, "lowering refused: %s\n", log.c_str()); return 1; }
    if (spirv_free_of_int64(native) || !spirv_free_of_int64(lowered) || !info.changed) { fprintf(stderr, "lowering: 64-bit integers not as expected\n"); return 1; }
    printf("module: %zu words native, %zu words lowered, %u instructions rewritten\n", native.size(), lowered.size(), info.lowered);

    HMODULE vk = LoadLibraryA("vulkan-1.dll");
    if (!vk) { printf("no Vulkan loader: skipped\n"); return 77; }
    auto gipa = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(vk, "vkGetInstanceProcAddr");
    vkCreateInstance = (PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_3; app.pApplicationName = "int64-lowering";
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
    VkInstance inst;
    if (vkCreateInstance(&ici, nullptr, &inst) != VK_SUCCESS) { printf("no Vulkan instance: skipped\n"); return 77; }
#define VKI(name) name = (PFN_##name)gipa(inst, #name)
    VKI(vkEnumeratePhysicalDevices); VKI(vkGetPhysicalDeviceProperties); VKI(vkGetPhysicalDeviceFeatures2); VKI(vkGetPhysicalDeviceQueueFamilyProperties);
    VKI(vkGetPhysicalDeviceMemoryProperties); VKI(vkCreateDevice); VKI(vkGetDeviceQueue); VKI(vkCreateBuffer); VKI(vkGetBufferMemoryRequirements);
    VKI(vkAllocateMemory); VKI(vkBindBufferMemory); VKI(vkMapMemory); VKI(vkCreateShaderModule); VKI(vkCreateDescriptorSetLayout);
    VKI(vkCreatePipelineLayout); VKI(vkCreateComputePipelines); VKI(vkCreateDescriptorPool); VKI(vkAllocateDescriptorSets); VKI(vkUpdateDescriptorSets);
    VKI(vkCreateCommandPool); VKI(vkAllocateCommandBuffers); VKI(vkBeginCommandBuffer); VKI(vkCmdBindPipeline); VKI(vkCmdBindDescriptorSets);
    VKI(vkCmdPushConstants); VKI(vkCmdDispatch); VKI(vkEndCommandBuffer); VKI(vkQueueSubmit); VKI(vkQueueWaitIdle); VKI(vkGetBufferDeviceAddress);
    VKI(vkDestroyDevice); VKI(vkDestroyInstance); VKI(vkResetCommandBuffer);
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, nullptr); std::vector<VkPhysicalDevice> pds(n); vkEnumeratePhysicalDevices(inst, &n, pds.data());
    VkPhysicalDevice pd = VK_NULL_HANDLE; VkPhysicalDeviceProperties props{};
    for (auto p : pds) {
        VkPhysicalDeviceVulkan12Features q12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f2.pNext = &q12;
        vkGetPhysicalDeviceFeatures2(p, &f2); VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(p, &pr);
        if (f2.features.shaderInt64 && q12.bufferDeviceAddress && pr.apiVersion >= VK_API_VERSION_1_2) {
            if (!pd || pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { pd = p; props = pr; }
        }
    }
    if (!pd) { printf("no device with shaderInt64 and bufferDeviceAddress: skipped\n"); vkDestroyInstance(inst, nullptr); return 77; }
    printf("device: %s\n", props.deviceName);
    vkGetPhysicalDeviceMemoryProperties(pd, &memprops);
    uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, nullptr); std::vector<VkQueueFamilyProperties> qf(qn); vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf.data());
    uint32_t family = UINT32_MAX; for (uint32_t q = 0; q < qn; ++q) if (qf[q].queueFlags & VK_QUEUE_COMPUTE_BIT) { family = q; break; }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qci.queueFamilyIndex = family; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkPhysicalDeviceVulkan12Features e12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES}; e12.bufferDeviceAddress = VK_TRUE;
    VkPhysicalDeviceFeatures2 e2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; e2.features.shaderInt64 = VK_TRUE; e2.pNext = &e12;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dci.pNext = &e2; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    if (vkCreateDevice(pd, &dci, nullptr, &dev) != VK_SUCCESS) { fprintf(stderr, "vkCreateDevice failed\n"); return 1; }
    VkQueue queue; vkGetDeviceQueue(dev, family, 0, &queue);

    /* inputs */
    static const uint64_t edges[] = {0, 1, 2, 0x7f, 0x80, 0xff, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, 0x100000000ull, 0x100000001ull,
                                     0x1000001, 0x20000003ull, 0x1fffffffffffffull, 0x20000000000001ull, 0x0123456789abcdefull, 0xfedcba9876543210ull,
                                     0x7fffffffffffffffull, 0x8000000000000000ull, 0xfffffffffffffffeull, 0xffffffffffffffffull};
    const size_t ne = sizeof edges / sizeof *edges;
    std::vector<uint64_t> A, B;
    for (size_t x = 0; x < ne; ++x) for (size_t y = 0; y < ne; ++y) { A.push_back(edges[x]); B.push_back(edges[y]); }
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    auto rnd = [&] { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
    for (int k = 0; k < 6000; ++k) { const unsigned wa = (unsigned)(rnd() % 65), wb = (unsigned)(rnd() % 65);
        uint64_t a = rnd(), b = rnd(); if (wa < 64) a &= (1ull << wa) - 1; if (wb < 64) b &= (1ull << wb) - 1;
        if (rnd() & 1) a = ~a + 1; A.push_back(a); B.push_back(b); }
    const uint32_t count = (uint32_t)A.size();
    Buf ia, ib, out[2], scratch;
    if (!make_buffer(ia, 8ull * count, false) || !make_buffer(ib, 8ull * count, false) || !make_buffer(out[0], 8ull * K * count, false) ||
        !make_buffer(out[1], 8ull * K * count, false) || !make_buffer(scratch, 4ull * count, true)) { fprintf(stderr, "buffers failed\n"); return 1; }
    memcpy(ia.p, A.data(), 8ull * count); memcpy(ib.p, B.data(), 8ull * count);
    VkBufferDeviceAddressInfo bda{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO}; bda.buffer = scratch.b;
    const uint64_t scratch_address = vkGetBufferDeviceAddress(dev, &bda);

    VkDescriptorSetLayoutBinding binds[3] = {};
    for (uint32_t k = 0; k < 3; ++k) { binds[k].binding = k; binds[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; binds[k].descriptorCount = 1; binds[k].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; dl.bindingCount = 3; dl.pBindings = binds;
    VkDescriptorSetLayout layout; vkCreateDescriptorSetLayout(dev, &dl, nullptr, &layout);
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pl.setLayoutCount = 1; pl.pSetLayouts = &layout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pcr;
    VkPipelineLayout playout; vkCreatePipelineLayout(dev, &pl, nullptr, &playout);
    VkPipeline pipes[2];
    const std::vector<uint32_t> *mods[2] = {&native, &lowered};
    for (int v = 0; v < 2; ++v) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = mods[v]->size() * 4; mi.pCode = mods[v]->data();
        VkShaderModule sm; if (vkCreateShaderModule(dev, &mi, nullptr, &sm) != VK_SUCCESS) { fprintf(stderr, "module %d refused\n", v); return 1; }
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; ci.layout = playout;
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main", nullptr};
        if (vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &pipes[v]) != VK_SUCCESS) { fprintf(stderr, "pipeline %d refused\n", v); return 1; }
    }
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp.maxSets = 2; dp.poolSizeCount = 1; dp.pPoolSizes = &ps;
    VkDescriptorPool pool; vkCreateDescriptorPool(dev, &dp, nullptr, &pool);
    VkDescriptorSetLayout layouts[2] = {layout, layout};
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; da.descriptorPool = pool; da.descriptorSetCount = 2; da.pSetLayouts = layouts;
    VkDescriptorSet sets[2]; vkAllocateDescriptorSets(dev, &da, sets);
    for (int v = 0; v < 2; ++v) {
        VkDescriptorBufferInfo infos[3] = {{ia.b, 0, VK_WHOLE_SIZE}, {ib.b, 0, VK_WHOLE_SIZE}, {out[v].b, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet w[3] = {};
        for (uint32_t k = 0; k < 3; ++k) { w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[k].dstSet = sets[v]; w[k].dstBinding = k; w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[k].pBufferInfo = &infos[k]; }
        vkUpdateDescriptorSets(dev, 3, w, 0, nullptr);
    }
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; cp.queueFamilyIndex = family; cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool cpool; vkCreateCommandPool(dev, &cp, nullptr, &cpool);
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool = cpool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    VkCommandBuffer cb; vkAllocateCommandBuffers(dev, &ca, &cb);
    struct { uint32_t n, pad; uint64_t scratch; } pc{count, 0, scratch_address};
    for (int v = 0; v < 2; ++v) {
        memset(out[v].p, 0xcd, 8ull * K * count); memset(scratch.p, 0, 4ull * count);
        vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer(cb, &bi);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipes[v]);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &sets[v], 0, nullptr);
        vkCmdPushConstants(cb, playout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, &pc);
        vkCmdDispatch(cb, (count + 63) / 64, 1, 1);
        vkEndCommandBuffer(cb);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cb;
        if (vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS || vkQueueWaitIdle(queue) != VK_SUCCESS) { fprintf(stderr, "submit failed\n"); return 1; }
    }
    /* compare: lowered against native word for word, both against the CPU */
    const uint64_t *rn = (const uint64_t *)out[0].p, *rl = (const uint64_t *)out[1].p;
    uint64_t lowered_vs_native = 0, native_vs_cpu = 0, lowered_vs_cpu = 0; unsigned shown = 0;
    std::vector<uint64_t> ref(K);
    for (uint32_t i = 0; i < count; ++i) {
        reference(A[i], B[i], ref.data()); ref[47] = (uint64_t)i * 4;
        for (unsigned k = 0; k < K; ++k) {
            const uint64_t x = rn[(size_t)i * K + k], y = rl[(size_t)i * K + k];
            if (x != y) { ++lowered_vs_native; if (shown++ < 12) printf("DIFF pair %u (a=%016llx b=%016llx) result %u: native %016llx lowered %016llx cpu %016llx\n", i,
                (unsigned long long)A[i], (unsigned long long)B[i], k, (unsigned long long)x, (unsigned long long)y, (unsigned long long)ref[k]); }
            if (x != ref[k]) ++native_vs_cpu;
            if (y != ref[k]) { ++lowered_vs_cpu; if (x == y && shown++ < 12) printf("CPU pair %u (a=%016llx b=%016llx) result %u: gpu %016llx cpu %016llx\n", i,
                (unsigned long long)A[i], (unsigned long long)B[i], k, (unsigned long long)y, (unsigned long long)ref[k]); }
        }
    }
    printf("%u pairs x %u results: lowered vs native %llu differences, native vs CPU %llu, lowered vs CPU %llu\n", count, K,
           (unsigned long long)lowered_vs_native, (unsigned long long)native_vs_cpu, (unsigned long long)lowered_vs_cpu);

    /* OpCopyLogical expansion: the copy shader as compiled and expanded, same inputs (ia as an array of S) */
    uint64_t copy_diffs = 0;
    {
        std::vector<uint32_t> cn, ce; std::string clog;
        if (!glsl_compile_vulkan_compute(COPY_SHADER, cn, clog)) { fprintf(stderr, "copy shader compile failed: %s\n", clog.c_str()); return 1; }
        ce = cn; unsigned expanded = 0;
        if (!spirv_expand_copy_logical(ce, expanded, clog) || !expanded) { fprintf(stderr, "copy expansion: %u expanded %s\n", expanded, clog.c_str()); return 1; }
        for (size_t i = 5; i < ce.size(); i += ce[i] >> 16) if ((ce[i] & 0xffff) == 400) { fprintf(stderr, "copy expansion left an OpCopyLogical\n"); return 1; }
        const uint32_t items = (uint32_t)(8ull * count / (4 * COPY_WORDS));
        uint32_t *in = (uint32_t *)ia.p;
        for (uint32_t w = 0; w < items * COPY_WORDS; ++w) in[w] = (uint32_t)rnd() & 0x3fffffffu;   /* finite floats */
        VkPipeline cp_pipes[2]; const std::vector<uint32_t> *cmods[2] = {&cn, &ce};
        for (int v = 0; v < 2; ++v) {
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = cmods[v]->size() * 4; mi.pCode = cmods[v]->data();
            VkShaderModule sm; if (vkCreateShaderModule(dev, &mi, nullptr, &sm) != VK_SUCCESS) { fprintf(stderr, "copy module %d refused\n", v); return 1; }
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; ci.layout = playout;
            ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main", nullptr};
            if (vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &cp_pipes[v]) != VK_SUCCESS) { fprintf(stderr, "copy pipeline %d refused\n", v); return 1; }
        }
        struct { uint32_t n, pad; uint64_t scratch; } cpc{items, 0, 0};
        for (int v = 0; v < 2; ++v) {
            memset(out[v].p, 0xcd, 8ull * K * count);
            vkResetCommandBuffer(cb, 0);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer(cb, &bi);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, cp_pipes[v]);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &sets[v], 0, nullptr);
            vkCmdPushConstants(cb, playout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, &cpc);
            vkCmdDispatch(cb, (items + 63) / 64, 1, 1);
            vkEndCommandBuffer(cb);
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cb;
            if (vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS || vkQueueWaitIdle(queue) != VK_SUCCESS) { fprintf(stderr, "copy submit failed\n"); return 1; }
        }
        /* expected: in2[0] and in2[1] (6 words each from word 4; Inner is 2 + 3 words, padded to 6) swapped, the changed word
           (in2[1].b[2], word 4 + 6 + 4) ending in in2[0] */
        const uint32_t *o0 = (const uint32_t *)out[0].p, *o1 = (const uint32_t *)out[1].p;
        for (uint32_t it = 0; it < items; ++it) {
            const uint32_t *s = in + (size_t)it * COPY_WORDS; uint32_t e[COPY_WORDS];
            memcpy(e, s, sizeof e);
            for (unsigned k = 0; k < 6; ++k) { e[4 + k] = s[10 + k]; e[10 + k] = s[4 + k]; }
            e[4 + 4] ^= 0x5a5a5a5au;
            const unsigned padding[] = {9, 15};   /* the padding word of each Inner: not written meaningfully */
            for (unsigned k = 0; k < COPY_WORDS; ++k) {
                bool pad = false; for (unsigned p : padding) pad |= p == k;
                if (pad) continue;
                const uint32_t x = o0[(size_t)it * COPY_WORDS + k], y = o1[(size_t)it * COPY_WORDS + k];
                if (x != y || y != e[k]) { if (copy_diffs++ < 8) printf("COPY item %u word %u: compiled %08x expanded %08x expected %08x\n", it, k, x, y, e[k]); }
            }
        }
        printf("OpCopyLogical expansion: %u copies expanded, %u items x %u words: %llu differences\n", expanded, items, COPY_WORDS, (unsigned long long)copy_diffs);
    }
    vkDestroyDevice(dev, nullptr); vkDestroyInstance(inst, nullptr);
    return lowered_vs_native == 0 && lowered_vs_cpu == 0 && copy_diffs == 0 ? 0 : 1;
}
