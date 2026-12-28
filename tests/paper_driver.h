/* A Vulkan driver that only writes down what it is asked, and a device over it: for the tests that run the C++ and the Rust
 * renderer on the same scenarios and want the same text (present_compare.cpp, stream_compare.cpp). Needs no GPU. */
#ifndef PAPER_DRIVER_H
#define PAPER_DRIVER_H
#include "vk_gl.h"
#include <stdio.h>
#include <algorithm>
#include <map>
#include <set>
#include <thread>
using namespace fgovk;

/* ---- the two versions' log */
static std::string text;
static uint64_t calls, failures_seen, draws, files;
static bool quiet; /* nothing is written down: to measure time */
static void put(const char *f, ...) { if (quiet) return; char b[1200]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); text += b; }
static uint64_t hash(const void *p, size_t n) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; ++i) h = (h ^ ((const uint8_t *)p)[i]) * 1099511628211ull; return h; }
template <class T> static uint64_t bits(T v) { uint64_t n = 0; static_assert(sizeof v <= 8, ""); memcpy(&n, &v, sizeof v); return n; }
static void args() {}
template <class T, class... A> static void args(T v, A... rest) { put(" %llx", (unsigned long long)bits(v)); args(rest...); }
template <class... A> static void say(const char *name, A... a) { ++calls; if (quiet) return; put("%s", name); args(a...); put("\n"); }
/* values without holes */
template <class T> static void many(const char *what, const T *p, size_t n) { if (quiet) return; /* where nothing is read it does not matter */ if (!n) p = nullptr; put("  %s x%zu %s %016llx\n", what, n, p ? "" : "null", (unsigned long long)(p ? hash(p, n * sizeof(T)) : 0)); }

/* ---- the driver */
static uint64_t next_handle, signaled;
static int fail_at; /* the creation that fails; 0 none */
static int creations;
static std::set<uint64_t> live;
static std::thread::id recording; static bool check_thread;
static bool unread; /* mapped memory is only an address */
static std::map<uint64_t, uint8_t *> memory; static std::map<uint64_t, uint64_t> memory_bytes;
struct Bound { uint64_t bytes, memory, offset; };
static std::map<uint64_t, Bound> buffers; static std::map<uint64_t, uint64_t> set_buffer;
static uint64_t bound_set; static uint32_t pushed[32]; static bool stage_game; /* its dispatches are not the scaler's */
template <class H> static uint64_t id(H h) { return bits(h); }
template <class H> static VkResult create(H *out, const char *name) {
    if (++creations == fail_at) { ++failures_seen; put("%s fails\n", name); *out = VK_NULL_HANDLE; return VK_ERROR_OUT_OF_DEVICE_MEMORY; }
    const uint64_t h = ++next_handle * 16; memcpy(out, &h, sizeof h); live.insert(h); return VK_SUCCESS; }
static void gone(const char *name, uint64_t h) { if (!h) return; if (!live.erase(h)) put("%s of an object that is not there\n", name); say(name, h); }
static uint8_t *bytes_of(uint64_t buffer) { const Bound &b = buffers[buffer]; return b.memory ? memory[b.memory] + b.offset : nullptr; }

#define NEW(Name, Info, H) static VKAPI_ATTR VkResult VKAPI_CALL f_Create##Name(VkDevice, const Info *i, const VkAllocationCallbacks *, H *out)
#define END(Name, H) static VKAPI_ATTR void VKAPI_CALL f_Destroy##Name(VkDevice, H h, const VkAllocationCallbacks *) { gone("Destroy" #Name, id(h)); }
END(Buffer, VkBuffer) END(Image, VkImage) END(ImageView, VkImageView) END(DescriptorSetLayout, VkDescriptorSetLayout) END(PipelineLayout, VkPipelineLayout)
END(CommandPool, VkCommandPool) END(Semaphore, VkSemaphore) END(DescriptorPool, VkDescriptorPool) END(Sampler, VkSampler) END(QueryPool, VkQueryPool) END(Pipeline, VkPipeline) END(ShaderModule, VkShaderModule)
NEW(Buffer, VkBufferCreateInfo, VkBuffer) { say("CreateBuffer", i->sType, i->flags, i->size, i->usage, i->sharingMode, i->pNext);
    VkResult r = create(out, "CreateBuffer"); if (!r) buffers[id(*out)] = {i->size, 0, 0}; return r; }
NEW(Image, VkImageCreateInfo, VkImage) { say("CreateImage", i->sType, i->flags, i->imageType, i->format, i->extent.width, i->extent.height, i->extent.depth, i->mipLevels, i->arrayLayers,
    i->samples, i->tiling, i->usage, i->sharingMode, i->initialLayout, i->pNext); return create(out, "CreateImage"); }
NEW(ImageView, VkImageViewCreateInfo, VkImageView) { say("CreateImageView", i->sType, i->flags, i->image, i->viewType, i->format, i->pNext != nullptr);
    if (i->pNext) { auto *u = (const VkImageViewUsageCreateInfo *)i->pNext; say(" uses", u->sType, u->pNext, u->usage); } many("components", &i->components, 1);
    many("range", &i->subresourceRange, 1); return create(out, "CreateImageView"); }
NEW(DescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout) { say("CreateDescriptorSetLayout", i->sType, i->flags, i->bindingCount, i->pNext != nullptr); if (auto *b = (const VkDescriptorSetLayoutBindingFlagsCreateInfo *)i->pNext) { say(" next", b->sType, b->pNext, b->bindingCount); many("flags", b->pBindingFlags, b->bindingCount); }
    for (uint32_t k = 0; k < i->bindingCount; ++k) { auto &b = i->pBindings[k]; say(" binding", b.binding, b.descriptorType, b.descriptorCount, b.stageFlags, b.pImmutableSamplers); }
    return create(out, "CreateDescriptorSetLayout"); }
NEW(PipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout) { say("CreatePipelineLayout", i->sType, i->flags, i->setLayoutCount, i->pushConstantRangeCount, i->pNext);
    many("sets", i->pSetLayouts, i->setLayoutCount); many("push", i->pPushConstantRanges, i->pushConstantRangeCount); return create(out, "CreatePipelineLayout"); }
NEW(DescriptorPool, VkDescriptorPoolCreateInfo, VkDescriptorPool) { say("CreateDescriptorPool", i->sType, i->flags, i->maxSets, i->poolSizeCount, i->pNext);
    many("sizes", i->pPoolSizes, i->poolSizeCount); return create(out, "CreateDescriptorPool"); }
NEW(Sampler, VkSamplerCreateInfo, VkSampler) { say("CreateSampler", i->sType, i->pNext != nullptr, i->flags); if (auto *b = (const VkSamplerCustomBorderColorCreateInfoEXT *)i->pNext) { say(" border", b->sType, b->pNext, b->format); many("color", b->customBorderColor.uint32, 4); } many("rest", &i->magFilter, (sizeof *i - offsetof(VkSamplerCreateInfo, magFilter)) / 4 - 1);
    return create(out, "CreateSampler"); }
NEW(QueryPool, VkQueryPoolCreateInfo, VkQueryPool) { say("CreateQueryPool", i->sType, i->pNext, i->flags, i->queryType, i->queryCount, i->pipelineStatistics); return create(out, "CreateQueryPool"); }
NEW(CommandPool, VkCommandPoolCreateInfo, VkCommandPool) { say("CreateCommandPool", i->sType, i->pNext, i->flags, i->queueFamilyIndex); return create(out, "CreateCommandPool"); }
NEW(Semaphore, VkSemaphoreCreateInfo, VkSemaphore) { auto *t = (const VkSemaphoreTypeCreateInfo *)i->pNext; say("CreateSemaphore", i->sType, i->flags); if (t) say(" type", t->sType, t->pNext, t->semaphoreType, t->initialValue); return create(out, "CreateSemaphore"); }
static VKAPI_ATTR VkResult VKAPI_CALL f_AllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo *i, VkCommandBuffer *out) { say("AllocateCommandBuffers", i->sType, i->pNext, i->commandPool, i->level, i->commandBufferCount);
    const VkResult r = create(out, "AllocateCommandBuffers"); live.erase(id(*out)); return r; } /* they go with their pool */
NEW(ShaderModule, VkShaderModuleCreateInfo, VkShaderModule) { say("CreateShaderModule", i->sType, i->pNext, i->flags, i->codeSize); many("code", i->pCode, i->codeSize / 4); return create(out, "CreateShaderModule"); }
static void stage(const VkPipelineShaderStageCreateInfo &s) { say(" stage", s.sType, s.pNext, s.flags, s.stage, s.module, s.pSpecializationInfo != nullptr); put("  %s\n", s.pName);
    if (auto *c = s.pSpecializationInfo) { say("  constants", c->mapEntryCount, c->dataSize); many("entries", c->pMapEntries, c->mapEntryCount); many("values", (const uint8_t *)c->pData, c->dataSize); } }
static int refusals; static VkResult refusal; static uint64_t pipelines_refused; /* the next pipelines the driver does not make */
static bool refuse() { if (refusals <= 0) return false; --refusals; ++pipelines_refused; put("refused: %d\n", refusal); return true; }
static VKAPI_ATTR VkResult VKAPI_CALL f_CreateComputePipelines(VkDevice, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *, VkPipeline *out) {
    say("CreateComputePipelines", c, n, i->sType, i->pNext, i->flags, i->layout, i->basePipelineHandle); stage(i->stage); if (refuse()) return refusal; return create(out, "CreateComputePipelines"); }
static VKAPI_ATTR VkResult VKAPI_CALL f_CreateGraphicsPipelines(VkDevice, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *i, const VkAllocationCallbacks *, VkPipeline *out) {
    say("CreateGraphicsPipelines", c, n, i->sType, i->flags, i->stageCount, i->layout, i->renderPass, i->subpass, i->pTessellationState != nullptr, i->basePipelineHandle);
    if (auto *t = i->pTessellationState) say(" patches", t->sType, t->pNext, t->flags, t->patchControlPoints);
    for (uint32_t k = 0; k < i->stageCount; ++k) stage(i->pStages[k]);
    auto &r = *(const VkPipelineRenderingCreateInfo *)i->pNext; say(" rendering", r.sType, r.pNext, r.viewMask, r.colorAttachmentCount, r.depthAttachmentFormat, r.stencilAttachmentFormat); for (uint32_t k = 0; k < r.colorAttachmentCount; ++k) say("  color", r.pColorAttachmentFormats[k]);
    auto &v = *i->pVertexInputState; say(" vertices", v.sType, v.pNext, v.flags, v.vertexBindingDescriptionCount, v.vertexAttributeDescriptionCount);
    for (uint32_t k = 0; k < v.vertexBindingDescriptionCount; ++k) many("binding", v.pVertexBindingDescriptions + k, 1); for (uint32_t k = 0; k < v.vertexAttributeDescriptionCount; ++k) many("attribute", v.pVertexAttributeDescriptions + k, 1);
    auto &a = *i->pInputAssemblyState; say(" assembly", a.sType, a.pNext, a.flags, a.topology, a.primitiveRestartEnable);
    auto &p = *i->pViewportState; say(" viewport", p.sType, p.pNext, p.flags, p.viewportCount, p.pViewports, p.scissorCount, p.pScissors);
    auto &s = *i->pRasterizationState; say(" raster", s.sType, s.pNext, s.flags, s.depthClampEnable, s.rasterizerDiscardEnable, s.polygonMode, s.cullMode, s.frontFace, s.depthBiasEnable,
        s.depthBiasConstantFactor, s.depthBiasClamp, s.depthBiasSlopeFactor, s.lineWidth);
    auto &m = *i->pMultisampleState; say(" samples", m.sType, m.pNext, m.flags, m.rasterizationSamples, m.sampleShadingEnable, m.minSampleShading, m.pSampleMask, m.alphaToCoverageEnable, m.alphaToOneEnable);
    auto &d = *i->pDepthStencilState; say(" depth", d.sType, d.pNext, d.flags, d.depthTestEnable, d.depthWriteEnable, d.depthCompareOp, d.depthBoundsTestEnable, d.stencilTestEnable, d.minDepthBounds, d.maxDepthBounds);
    many("stencil", &d.front, 2);
    auto &b = *i->pColorBlendState; say(" blend", b.sType, b.pNext, b.flags, b.logicOpEnable, b.logicOp, b.attachmentCount); if (b.attachmentCount) many("attachments", b.pAttachments, b.attachmentCount); many("constants", b.blendConstants, 4);
    auto &y = *i->pDynamicState; say(" dynamic", y.sType, y.pNext, y.flags, y.dynamicStateCount); many("states", y.pDynamicStates, y.dynamicStateCount);
    if (refuse()) return refusal; return create(out, "CreateGraphicsPipelines"); }
static VKAPI_ATTR VkResult VKAPI_CALL f_AllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo *i, VkDescriptorSet *out) {
    say("AllocateDescriptorSets", i->sType, i->pNext, i->descriptorPool, i->descriptorSetCount); many("layouts", i->pSetLayouts, i->descriptorSetCount);
    if (++creations == fail_at) { ++failures_seen; return VK_ERROR_OUT_OF_POOL_MEMORY; }
    for (uint32_t k = 0; k < i->descriptorSetCount; ++k) { const uint64_t h = ++next_handle * 16; memcpy(&out[k], &h, 8); } return VK_SUCCESS; }
static VKAPI_ATTR void VKAPI_CALL f_UpdateDescriptorSets(VkDevice, uint32_t n, const VkWriteDescriptorSet *w, uint32_t m, const VkCopyDescriptorSet *) {
    say("UpdateDescriptorSets", n, m);
    for (uint32_t k = 0; k < n; ++k) { say(" write", w[k].sType, w[k].pNext, w[k].dstSet, w[k].dstBinding, w[k].dstArrayElement, w[k].descriptorCount, w[k].descriptorType, w[k].pTexelBufferView ? *w[k].pTexelBufferView : VkBufferView(VK_NULL_HANDLE));
        if (auto *b = w[k].pBufferInfo) { say("  buffer", b->buffer, b->offset, b->range); set_buffer[id(w[k].dstSet)] = id(b->buffer); }
        if (auto *i = w[k].pImageInfo) say("  image", i->sampler, i->imageView, i->imageLayout); } }
static VKAPI_ATTR void VKAPI_CALL f_GetBufferMemoryRequirements(VkDevice, VkBuffer b, VkMemoryRequirements *r) { *r = {(buffers[id(b)].bytes + 255) & ~255ull, 256, 0x7}; }
static VKAPI_ATTR void VKAPI_CALL f_GetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements *r) { *r = {40ull << 20, 4096, 0x7}; }
static VKAPI_ATTR VkResult VKAPI_CALL f_AllocateMemory(VkDevice, const VkMemoryAllocateInfo *i, const VkAllocationCallbacks *, VkDeviceMemory *out) {
    say("AllocateMemory", i->allocationSize, i->memoryTypeIndex, i->pNext != nullptr); VkResult r = create(out, "AllocateMemory");
    if (!r) memory_bytes[id(*out)] = i->allocationSize; return r; }
static VKAPI_ATTR void VKAPI_CALL f_FreeMemory(VkDevice, VkDeviceMemory m, const VkAllocationCallbacks *) { gone("FreeMemory", id(m)); free(memory[id(m)]); memory.erase(id(m)); }
static VKAPI_ATTR VkResult VKAPI_CALL f_MapMemory(VkDevice, VkDeviceMemory m, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void **out) { if (unread) { *out = (void *)(uintptr_t)(id(m) << 32); return VK_SUCCESS; } *out = memory[id(m)] = (uint8_t *)calloc(1, (size_t)memory_bytes[id(m)]); return VK_SUCCESS; }
static VKAPI_ATTR void VKAPI_CALL f_UnmapMemory(VkDevice, VkDeviceMemory) {}
static VKAPI_ATTR VkResult VKAPI_CALL f_BindBufferMemory(VkDevice, VkBuffer b, VkDeviceMemory m, VkDeviceSize o) { say("BindBufferMemory", b, m, o); buffers[id(b)].memory = id(m); buffers[id(b)].offset = o; return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL f_BindImageMemory(VkDevice, VkImage b, VkDeviceMemory m, VkDeviceSize o) { say("BindImageMemory", b, m, o); return VK_SUCCESS; }
static VkResult wait_result;
static VKAPI_ATTR VkResult VKAPI_CALL f_DeviceWaitIdle(VkDevice) { say("DeviceWaitIdle"); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL f_GetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t *v) { *v = signaled; return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL f_WaitSemaphores(VkDevice, const VkSemaphoreWaitInfo *i, uint64_t t) { say("WaitSemaphores", i->sType, i->pNext, i->flags, i->semaphoreCount, i->pSemaphores[0], i->pValues[0], t); if (wait_result) return wait_result; signaled = std::max(signaled, i->pValues[0]); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL f_GetQueryPoolResults(VkDevice, VkQueryPool p, uint32_t a, uint32_t n, size_t bytes, void *out, VkDeviceSize stride, VkQueryResultFlags f) {
    say("GetQueryPoolResults", p, a, n, bytes, stride, f); if (a % 5 == 4) return VK_NOT_READY; ((uint64_t *)out)[0] = 1000; if (bytes >= 16) ((uint64_t *)out)[1] = a == 12 && signaled % 2 ? 999 : 1000 + 77777ull * (a + 1) + signaled; for (size_t k = 2; k < bytes / 8; ++k) ((uint64_t *)out)[k] = 31 * k + a; return VK_SUCCESS; }
static VKAPI_ATTR void VKAPI_CALL f_ResetQueryPool(VkDevice, VkQueryPool p, uint32_t a, uint32_t n) { say("ResetQueryPool", p, a, n); }
/* submission; the recorder's failures */
static VkResult begin_result, submit_result;
static VKAPI_ATTR VkResult VKAPI_CALL f_ResetCommandPool(VkDevice d, VkCommandPool p, VkCommandPoolResetFlags f) { say("ResetCommandPool", d, p, f); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL f_BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo *i) { say("BeginCommandBuffer", c, i->sType, i->pNext, i->flags, i->pInheritanceInfo); return begin_result; }
static VKAPI_ATTR VkResult VKAPI_CALL f_EndCommandBuffer(VkCommandBuffer c) { say("EndCommandBuffer", c); return VK_SUCCESS; }
static void semaphores(uint32_t n, const VkSemaphoreSubmitInfo *s) { for (uint32_t k = 0; k < n; ++k) say(" semaphore", s[k].sType, s[k].pNext, s[k].semaphore, s[k].value, s[k].stageMask, s[k].deviceIndex); }
static VKAPI_ATTR VkResult VKAPI_CALL f_QueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *i, VkFence f) {
    say("QueueSubmit2", q, n, f, i->sType, i->pNext, i->flags, i->waitSemaphoreInfoCount, i->commandBufferInfoCount, i->signalSemaphoreInfoCount);
    semaphores(i->waitSemaphoreInfoCount, i->pWaitSemaphoreInfos); semaphores(i->signalSemaphoreInfoCount, i->pSignalSemaphoreInfos);
    auto &c = *i->pCommandBufferInfos; say(" buffer", c.sType, c.pNext, c.commandBuffer, c.deviceMask); return submit_result; }
/* commands */
#define CMD(Name, ...) static VKAPI_ATTR void VKAPI_CALL f_Cmd##Name(VkCommandBuffer cmd, ##__VA_ARGS__)
template <class... A> static void command(const char *name, VkCommandBuffer cmd, A... a) {
    if (check_thread && std::this_thread::get_id() == recording) put("on the wrong thread: "); say(name, cmd, a...); }
#define U uint32_t
#define PLAIN1(Name, A) CMD(Name, A a) { command(#Name, cmd, a); }
#define PLAIN2(Name, A, B) CMD(Name, A a, B b) { command(#Name, cmd, a, b); }
#define PLAIN3(Name, A, B, C) CMD(Name, A a, B b, C c) { command(#Name, cmd, a, b, c); }
#define PLAIN4(Name, A, B, C, D) CMD(Name, A a, B b, C c, D d) { command(#Name, cmd, a, b, c, d); }
#define PLAIN5(Name, A, B, C, D, E) CMD(Name, A a, B b, C c, D d, E e) { command(#Name, cmd, a, b, c, d, e); }
#define FLAGS(X) X(SetCullMode, VkCullModeFlags) X(SetFrontFace, VkFrontFace) X(SetPrimitiveTopology, VkPrimitiveTopology) X(SetDepthTestEnable, VkBool32) X(SetDepthWriteEnable, VkBool32) \
 X(SetDepthCompareOp, VkCompareOp) X(SetStencilTestEnable, VkBool32) X(SetPrimitiveRestartEnable, VkBool32) X(SetRasterizerDiscardEnable, VkBool32) X(SetDepthBiasEnable, VkBool32) \
 X(SetLineWidth, float) X(SetDepthBoundsTestEnable, VkBool32)
FLAGS(PLAIN1)
CMD(Draw, U a, U b, U c, U d) { command("Draw", cmd, a, b, c, d); ++draws;
    if (const uint8_t *px = stage_game ? nullptr : bytes_of(set_buffer[bound_set])) many("pixels", px + 4ull * pushed[4], 4ull * pushed[2] * pushed[3]); }
PLAIN5(DrawIndexed, U, U, U, int32_t, U) PLAIN3(Dispatch, U, U, U) PLAIN2(BindPipeline, VkPipelineBindPoint, VkPipeline) PLAIN3(BindIndexBuffer, VkBuffer, VkDeviceSize, VkIndexType)
CMD(EndRendering) { command("EndRendering", cmd); }
PLAIN5(SetStencilOp, VkStencilFaceFlags, VkStencilOp, VkStencilOp, VkStencilOp, VkCompareOp) PLAIN2(SetStencilCompareMask, VkStencilFaceFlags, U) PLAIN2(SetStencilWriteMask, VkStencilFaceFlags, U)
PLAIN2(SetStencilReference, VkStencilFaceFlags, U) PLAIN2(SetDepthBounds, float, float) PLAIN3(WriteTimestamp2, VkPipelineStageFlags2, VkQueryPool, U) PLAIN3(BeginQuery, VkQueryPool, U, VkQueryControlFlags)
PLAIN2(EndQuery, VkQueryPool, U) PLAIN3(ResetQueryPool, VkQueryPool, U, U) PLAIN4(FillBuffer, VkBuffer, VkDeviceSize, VkDeviceSize, U)
CMD(SetBlendConstants, const float v[4]) { command("SetBlendConstants", cmd); many("v", v, 4); }
CMD(SetViewport, U a, U n, const VkViewport *v) { command("SetViewport", cmd, a, n); many("v", v, n); }
CMD(SetScissor, U a, U n, const VkRect2D *v) { command("SetScissor", cmd, a, n); many("v", v, n); }
CMD(BindVertexBuffers2, U a, U n, const VkBuffer *b, const VkDeviceSize *o, const VkDeviceSize *s, const VkDeviceSize *t) { command("BindVertexBuffers2", cmd, a, n); many("b", b, n); many("o", o, n); many("s", s, n); many("t", t, n); }
CMD(BindDescriptorSets, VkPipelineBindPoint p, VkPipelineLayout l, U a, U n, const VkDescriptorSet *s, U m, const U *y) { command("BindDescriptorSets", cmd, p, l, a, n, m); many("s", s, n); many("y", y, m); bound_set = s ? id(s[0]) : 0; }
CMD(PushConstants, VkPipelineLayout l, VkShaderStageFlags s, U o, U n, const void *v) { command("PushConstants", cmd, l, s, o, n); many("v", (const uint8_t *)v, n); if (n <= sizeof pushed) memcpy(pushed, v, n); }
CMD(UpdateBuffer, VkBuffer b, VkDeviceSize o, VkDeviceSize n, const void *v) { command("UpdateBuffer", cmd, b, o, n); many("v", (const uint8_t *)v, (size_t)n); }
static bool copying; /* copies happen when they are recorded; the memory the CPU does not see is made here */
static uint8_t *contents(uint64_t buffer) { const Bound &b = buffers[buffer]; uint8_t *&m = memory[b.memory]; if (!m) m = (uint8_t *)calloc(1, (size_t)memory_bytes[b.memory]); return m + b.offset; }
CMD(CopyBuffer, VkBuffer a, VkBuffer b, U n, const VkBufferCopy *r) { command("CopyBuffer", cmd, a, b, n); many("r", r, n);
    if (copying) memmove(contents(id(b)) + r->dstOffset, contents(id(a)) + r->srcOffset, (size_t)r->size); }
static VkBuffer staged_in; static uint64_t staged_at;
CMD(CopyBufferToImage, VkBuffer a, VkImage b, VkImageLayout l, U n, const VkBufferImageCopy *r) { staged_in = a; staged_at = n ? r->bufferOffset : 0; command("CopyBufferToImage", cmd, a, b, l, n); many("r", r, n); }
CMD(CopyImageToBuffer, VkImage a, VkImageLayout l, VkBuffer b, U n, const VkBufferImageCopy *r) { command("CopyImageToBuffer", cmd, a, l, b, n); many("r", r, n);
    if (uint8_t *p = bytes_of(id(b))) for (uint64_t k = 0; k < buffers[id(b)].bytes; ++k) p[k] = calls % 7 == 3 ? 0 : (uint8_t)(k * 31 + (k >> 9) + calls); }
CMD(CopyImage, VkImage a, VkImageLayout l, VkImage b, VkImageLayout m, U n, const VkImageCopy *r) { command("CopyImage", cmd, a, l, b, m, n); many("r", r, n); }
CMD(BlitImage, VkImage a, VkImageLayout l, VkImage b, VkImageLayout m, U n, const VkImageBlit *r, VkFilter f) { command("BlitImage", cmd, a, l, b, m, n, f); many("r", r, n); }
CMD(ClearColorImage, VkImage i, VkImageLayout l, const VkClearColorValue *v, U n, const VkImageSubresourceRange *r) { command("ClearColorImage", cmd, i, l, n); many("v", v, 1); many("r", r, n); }
CMD(ClearDepthStencilImage, VkImage i, VkImageLayout l, const VkClearDepthStencilValue *v, U n, const VkImageSubresourceRange *r) { command("ClearDepthStencilImage", cmd, i, l, n); many("v", v, 1); many("r", r, n); }
CMD(ClearAttachments, U n, const VkClearAttachment *a, U m, const VkClearRect *r) { command("ClearAttachments", cmd, n, m); many("a", a, n); many("r", r, m); }
CMD(SetColorBlendEnableEXT, U a, U n, const VkBool32 *v) { command("SetColorBlendEnableEXT", cmd, a, n); many("v", v, n); }
CMD(SetColorBlendEquationEXT, U a, U n, const VkColorBlendEquationEXT *v) { command("SetColorBlendEquationEXT", cmd, a, n); many("v", v, n); }
CMD(SetColorWriteMaskEXT, U a, U n, const VkColorComponentFlags *v) { command("SetColorWriteMaskEXT", cmd, a, n); many("v", v, n); }
CMD(PipelineBarrier2, const VkDependencyInfo *i) { command("PipelineBarrier2", cmd, i->sType, i->pNext, i->dependencyFlags, i->memoryBarrierCount, i->bufferMemoryBarrierCount, i->imageMemoryBarrierCount);
    for (U k = 0; k < i->memoryBarrierCount; ++k) { auto &b = i->pMemoryBarriers[k]; say(" memory", b.sType, b.pNext, b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask); }
    for (U k = 0; k < i->bufferMemoryBarrierCount; ++k) { auto &b = i->pBufferMemoryBarriers[k]; say(" buffer", b.sType, b.pNext, b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask, b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.buffer, b.offset, b.size); }
    for (U k = 0; k < i->imageMemoryBarrierCount; ++k) { auto &b = i->pImageMemoryBarriers[k]; say(" image", b.sType, b.pNext, b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask, b.oldLayout, b.newLayout, b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.image);
        many("range", &b.subresourceRange, 1); } }
static void attachment(const char *what, const VkRenderingAttachmentInfo *a) { if (!a) { put(" %s none\n", what); return; }
    say(what, a->sType, a->pNext, a->imageView, a->imageLayout, a->resolveMode, a->resolveImageView, a->resolveImageLayout, a->loadOp, a->storeOp); many("clear", &a->clearValue, 1); }
CMD(BeginRendering, const VkRenderingInfo *i) { command("BeginRendering", cmd, i->sType, i->pNext, i->flags, i->renderArea.offset.x, i->renderArea.offset.y, i->renderArea.extent.width, i->renderArea.extent.height, i->layerCount, i->viewMask, i->colorAttachmentCount);
    for (U k = 0; k < i->colorAttachmentCount; ++k) attachment(" color", &i->pColorAttachments[k]); attachment(" depth", i->pDepthAttachment); attachment(" stencil", i->pStencilAttachment); }
#define COMMANDS(X) X(Draw) X(DrawIndexed) X(Dispatch) X(BindPipeline) X(BindIndexBuffer) X(EndRendering) X(SetCullMode) X(SetFrontFace) X(SetPrimitiveTopology) X(SetDepthTestEnable) \
 X(SetDepthWriteEnable) X(SetDepthCompareOp) X(SetStencilTestEnable) X(SetStencilOp) X(SetStencilCompareMask) X(SetStencilWriteMask) X(SetStencilReference) X(SetPrimitiveRestartEnable) \
 X(SetRasterizerDiscardEnable) X(SetDepthBiasEnable) X(SetLineWidth) X(SetDepthBounds) X(SetDepthBoundsTestEnable) X(SetBlendConstants) X(WriteTimestamp2) X(BeginQuery) X(EndQuery) \
 X(ResetQueryPool) X(FillBuffer) X(SetViewport) X(SetScissor) X(BindVertexBuffers2) X(BindDescriptorSets) X(PushConstants) X(UpdateBuffer) X(CopyBuffer) X(CopyBufferToImage) \
 X(CopyImageToBuffer) X(CopyImage) X(BlitImage) X(ClearColorImage) X(ClearDepthStencilImage) X(ClearAttachments) X(PipelineBarrier2) X(BeginRendering) X(SetColorBlendEnableEXT) \
 X(SetColorBlendEquationEXT) X(SetColorWriteMaskEXT)

/* ---- the device */
static void said(void *, uint32_t severity, const char *message) {
    std::string m = message; const size_t at = m.find(" commands in "); if (at != std::string::npos) m.resize(at); /* a batch's size is not the same in both */
    put("[%u] %s\n", severity, m.c_str()); }
static VkQueue QUEUE = (VkQueue)0x51; static VkDevice DEVICE = (VkDevice)0x52;
static void setup(Device &d) {
    text.clear(); next_handle = 100; signaled = 0; creations = 0; live.clear(); memory_bytes.clear(); buffers.clear(); set_buffer.clear(); bound_set = 0; memset(pushed, 0, sizeof pushed);
    calls = 0; begin_result = submit_result = wait_result = VK_SUCCESS; check_thread = false;
#define F(name) d.fn.name = f_##name;
    F(CreateBuffer) F(DestroyBuffer) F(CreateImage) F(DestroyImage) F(CreateImageView) F(DestroyImageView) F(CreateDescriptorSetLayout) F(DestroyDescriptorSetLayout) F(CreatePipelineLayout) F(DestroyPipelineLayout)
    F(CreateDescriptorPool) F(DestroyDescriptorPool) F(CreateSampler) F(DestroySampler) F(CreateQueryPool) F(DestroyQueryPool) F(DestroyPipeline) F(CreateShaderModule) F(DestroyShaderModule)
    F(CreateComputePipelines) F(CreateGraphicsPipelines) F(AllocateDescriptorSets) F(UpdateDescriptorSets) F(GetBufferMemoryRequirements) F(GetImageMemoryRequirements) F(AllocateMemory) F(FreeMemory) F(MapMemory)
    F(UnmapMemory) F(BindBufferMemory) F(BindImageMemory) F(DeviceWaitIdle) F(GetSemaphoreCounterValue) F(WaitSemaphores) F(GetQueryPoolResults) F(ResetQueryPool) F(ResetCommandPool) F(BeginCommandBuffer)
    F(EndCommandBuffer) F(QueueSubmit2) F(CreateSemaphore) F(DestroySemaphore) F(CreateCommandPool) F(DestroyCommandPool) F(AllocateCommandBuffers)
#undef F
#define F(name) d.fn.Cmd##name = f_Cmd##name;
    COMMANDS(F)
#undef F
    d.log = {said, nullptr}; d.owner = fgo_host_thread_id(); d.device = DEVICE; d.queue = QUEUE; d.timeline = (VkSemaphore)(uintptr_t)0x53; d.props.limits.timestampPeriod = 1.5f;
    d.props.apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 290); d.device_name = "a driver on paper"; d.desc.width = 1920; d.desc.height = 1080;
    d.memory.memoryTypeCount = 3; d.memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    d.memory.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    d.memory.memoryTypes[2].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    d.sub.count = 4; for (int i = 0; i < 4; ++i) { d.sub.contexts[i].pool = (VkCommandPool)(uintptr_t)(0x60 + i); d.sub.contexts[i].cmd = (VkCommandBuffer)(uintptr_t)(0x70 + i); }
}
static int differences; static uint64_t compared;
static uint64_t rng;
static uint32_t rnd() { rng = rng * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(rng >> 33); }
static uint32_t below(uint32_t n) { return rnd() % n; }
static bool one_in(uint32_t n) { return below(n) == 0; }
/* any bytes; a structure's holes are not looked at */
template <class T> struct Any { std::vector<T> v; explicit Any(size_t n) : v(n) { for (auto &x : v) for (size_t i = 0; i < sizeof x; ++i) ((uint8_t *)&x)[i] = (uint8_t)rnd(); }
    ~Any() { memset((void *)v.data(), 0xdd, v.size() * sizeof(T)); } /* what a version kept a pointer to would show */
    const T *p() { return v.empty() ? nullptr : v.data(); } };
template <class T> static T any() { T v; for (size_t i = 0; i < sizeof v; ++i) ((uint8_t *)&v)[i] = (uint8_t)rnd(); return v; }
template <class T, size_t N> static T pick(const T (&a)[N]) { return a[below((U)N)]; }
static VKAPI_ATTR VkDeviceAddress VKAPI_CALL f_GetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo *i) { say("GetBufferDeviceAddress", i->sType, i->pNext, i->buffer); return id(i->buffer) % 5 ? id(i->buffer) << 20 : 0; }
static VKAPI_ATTR VkResult VKAPI_CALL f_CreateBufferView(VkDevice, const VkBufferViewCreateInfo *i, const VkAllocationCallbacks *, VkBufferView *out) { say("CreateBufferView", i->sType, i->pNext, i->flags, i->buffer, i->format, i->offset, i->range); return create(out, "CreateBufferView"); }
static VKAPI_ATTR void VKAPI_CALL f_DestroyBufferView(VkDevice, VkBufferView v, const VkAllocationCallbacks *) { gone("DestroyBufferView", id(v)); }
/* ---- settings and results */
static void set(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    if (*value) setenv(name, value, 1); else unsetenv(name);
#endif
}
static std::string dir;
/* what goes together goes in any order: neither version keeps its views or textures in one */
static std::string settled(const std::string &a) {
    std::string out; std::vector<std::string> run; auto flush = [&] { std::sort(run.begin(), run.end()); for (auto &l : run) out += l; run.clear(); };
    for (size_t at = 0; at < a.size();) { size_t end = a.find('\n', at); end = end == std::string::npos ? a.size() : end + 1; std::string line = a.substr(at, end - at); at = end; if (!line.compare(0, 7, "Destroy") || !line.compare(0, 10, "FreeMemory")) run.push_back(line); else { flush(); out += line; } }
    flush(); return out; }
static bool compare(const std::string &a, const std::string &b, const char *what) {
    compared += calls; if (a == b) return true;
    if (!differences) for (const auto &t : {std::pair<const char *, const std::string *>{"/first-cxx.txt", &a}, {"/first-rust.txt", &b}}) if (FILE *f = fopen((dir + t.first).c_str(), "wb")) { fwrite(t.second->data(), 1, t.second->size(), f); fclose(f); }
    if (++differences <= 6) { size_t at = 0; while (at < a.size() && at < b.size() && a[at] == b[at]) ++at; size_t from = a.rfind('\n', at ? at - 1 : 0); for (int k = 0; k < 3 && from != std::string::npos && from; ++k) from = a.rfind('\n', from - 1); if (from == std::string::npos) from = 0;
        printf("DIFFERENT %s\n--- C++%s\n--- Rust%s\n\n", what, a.substr(from, 700).c_str(), b.substr(from, 700).c_str()); }
    return false; }
#endif
