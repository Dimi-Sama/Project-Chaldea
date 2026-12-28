/* The first reached UI draw: actual guest-owned native buffers, checked index
   ranges and immutable shader/resource snapshots. No substitute geometry. */
#include "guest_vk_indexed.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#define FUNCTIONS(X) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(QueueSubmit) X(QueueWaitIdle) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdSetViewport) X(CmdSetScissor) X(CmdDrawIndexed)
struct fgo_vk_guest_indexed {
    fgo_vk_guest_environment env;
    fgo_device *device;
    fgo_vk_guest_indexed_stats stats;
#define DECLARE(n) PFN_vk##n n;
    FUNCTIONS(DECLARE)
#undef DECLARE
    VkCommandPool pool;
    VkCommandBuffer command;
    VkFence fence;
    VkDescriptorPool descriptors;
    VkBuffer uniform;
    VkDeviceMemory memory;
    fgo_id pins[3];
    uint32_t pin_count, pending, uncertain, failed, closing;
    FILE *trace;
};
static fgo_status native(fgo_vk_guest_indexed *g, VkResult v, const char *operation) {
    if (v == VK_SUCCESS) return FGO_OK;
    char message[160];
    snprintf(message, sizeof message, "Vulkan indexed draw %s: VkResult%d", operation, v);
    fgo_log(g->env.diagnostics, 2, message);
    return v == VK_TIMEOUT ? FGO_UNAVAILABLE : FGO_DRIVER_ERROR;
}
static uint64_t fingerprint(const uint8_t *bytes, uint64_t count) {
    uint64_t hash = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < count; ++i) { hash ^= bytes[i]; hash *= UINT64_C(1099511628211); }
    return hash;
}
/* Called only before submission, or after actual fence/queue completion. Keep
   any failed core release in its original slot so close can retry safely. */
static fgo_status release_data(fgo_vk_guest_indexed *g) {
    if (g->descriptors) {
        g->DestroyDescriptorPool(g->env.device, g->descriptors, NULL);
        g->descriptors = VK_NULL_HANDLE;
        ++g->stats.descriptor_pools_released;
    }
    if (g->uniform) {
        g->DestroyBuffer(g->env.device, g->uniform, NULL);
        g->uniform = VK_NULL_HANDLE;
        ++g->stats.uniform_buffers_released;
    }
    if (g->memory) {
        g->FreeMemory(g->env.device, g->memory, NULL);
        g->memory = VK_NULL_HANDLE;
        ++g->stats.uniform_memories_released;
    }
    for (uint32_t i = 0; i < g->pin_count; ++i) {
        if (!g->pins[i]) continue;
        fgo_status status = fgo_buffer_gpu_read_end(g->device, g->pins[i]);
        if (status) return status;
        g->pins[i] = 0;
        ++g->stats.buffer_pins_ended;
    }
    g->pin_count = 0;
    return FGO_OK;
}
static fgo_status pin(fgo_vk_guest_indexed *g, fgo_id id) {
    for (uint32_t i = 0; i < g->pin_count; ++i) if (g->pins[i] == id) return FGO_OK;
    if (g->pin_count == 3) return FGO_INVALID;
    fgo_status status = fgo_buffer_gpu_read_begin(g->device, id);
    if (status) return status;
    g->pins[g->pin_count++] = id;
    ++g->stats.buffer_pins_started;
    return FGO_OK;
}
static fgo_status range(fgo_vk_guest_indexed *g, const fgo_buffer_view *v, uint32_t usage, int resident) {
    fgo_buffer_info info = {0};
    fgo_status status = fgo_buffer_get_info(g->device, v->resource, &info);
    if (status) return status;
    if (!v->length || v->offset > info.bytes || v->length > info.bytes - v->offset ||
        !(info.usage & usage) || info.gpu_busy) return FGO_INVALID;
    if (!resident) return FGO_OK;
    fgo_buffer_address_info a = {0};
    status = fgo_buffer_address(g->device, v->resource, &a);
    if (status) return status;
    if (!v->generation || v->generation != a.generation || !(a.resident & FGO_RESIDENT_READ) ||
        v->offset > UINT64_MAX - a.address) return FGO_INVALID;
    fgo_buffer_view resolved = {0};
    status = fgo_address_resolve(g->device, a.address + v->offset, v->length, &resolved);
    if (status) return status;
    return resolved.resource == v->resource && resolved.offset == v->offset &&
        resolved.length == v->length && resolved.generation == v->generation ? FGO_OK : FGO_INVALID;
}
static fgo_status copy_uniform(fgo_vk_guest_indexed *g, const uint8_t bytes[16]) {
    VkBufferCreateInfo b = {0};
    b.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    b.size = 16;
    b.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    b.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    fgo_status status = native(g, g->CreateBuffer(g->env.device, &b, NULL, &g->uniform), "uniform buffer");
    if (g->uniform) ++g->stats.uniform_buffers_created;
    if (status) return status;
    VkMemoryRequirements requirements;
    g->GetBufferMemoryRequirements(g->env.device, g->uniform, &requirements);
    uint32_t type;
    for (type = 0; type < g->env.memory.memoryTypeCount; ++type) {
        VkMemoryPropertyFlags flags = g->env.memory.memoryTypes[type].propertyFlags;
        if ((requirements.memoryTypeBits & (1u << type)) &&
            (flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
            (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) break;
    }
    if (type == g->env.memory.memoryTypeCount) return FGO_UNAVAILABLE;
    VkMemoryAllocateInfo a = {0};
    a.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    a.allocationSize = requirements.size;
    a.memoryTypeIndex = type;
    status = native(g, g->AllocateMemory(g->env.device, &a, NULL, &g->memory), "uniform memory");
    if (g->memory) ++g->stats.uniform_memories_created;
    if (status) return status;
    status = native(g, g->BindBufferMemory(g->env.device, g->uniform, g->memory, 0), "uniform backing");
    if (status) return status;
    void *mapped = NULL;
    status = native(g, g->MapMemory(g->env.device, g->memory, 0, 16, 0, &mapped), "uniform map");
    if (status) return status;
    memcpy(mapped, bytes, 16);
    g->UnmapMemory(g->env.device, g->memory);
    return FGO_OK;
}
/* SPIR-V proves a float sampler. These are the already supported normalized,
   float and BC color formats; integer/depth interpretation is not substituted. */
static int sampled_color(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16: case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
    case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_R16G16_SFLOAT: case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT: case VK_FORMAT_R32G32_SFLOAT: case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
    case VK_FORMAT_BC3_UNORM_BLOCK: case VK_FORMAT_BC4_UNORM_BLOCK:
    case VK_FORMAT_BC5_UNORM_BLOCK: case VK_FORMAT_BC7_UNORM_BLOCK: return 1;
    default: return 0;
    }
}
fgo_status fgo_vk_guest_indexed_open(const fgo_vk_guest_environment *e, fgo_device *device,
                                  const char *directory, fgo_vk_guest_indexed **out) {
    if (!e || !device || !directory || !out || !e->owner_thread || !e->owner_thread(e->user) ||
        !e->buffer_native || !e->get_device_proc || !e->get_format_properties) return FGO_INVALID;
    *out = NULL;
    fgo_vk_guest_indexed *g = calloc(1, sizeof *g);
    if (!g) return FGO_UNAVAILABLE;
    g->env = *e;
    g->device = device;
#define LOAD(n) g->n = (PFN_vk##n)e->get_device_proc(e->device, "vk" #n); if (!g->n) { free(g); return FGO_UNAVAILABLE; }
    FUNCTIONS(LOAD)
#undef LOAD
    char path[2304];
    int n = snprintf(path, sizeof path, "%s/vk-indexed-draws.tsv", directory);
    if (n < 1 || (size_t)n >= sizeof path) { free(g); return FGO_INVALID; }
    g->trace = fopen(path, "wb");
    if (!g->trace) { free(g); return FGO_IO_ERROR; }
    fprintf(g->trace, "program\tbatch\tcount\tindexBytes\tbaseVertex\tminVertex\tmaxVertex\tpipelineKey\tsubmitted\tcompleted\n");
    VkCommandPoolCreateInfo p = {0};
    p.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    p.queueFamilyIndex = e->queue_family;
    fgo_status status = native(g, g->CreateCommandPool(e->device, &p, NULL, &g->pool), "command pool");
    if (g->pool) ++g->stats.command_pools_created;
    VkCommandBufferAllocateInfo a = {0};
    a.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    a.commandPool = g->pool;
    a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    a.commandBufferCount = 1;
    if (!status) status = native(g, g->AllocateCommandBuffers(e->device, &a, &g->command), "command buffer");
    VkFenceCreateInfo f = {0};
    f.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (!status) status = native(g, g->CreateFence(e->device, &f, NULL, &g->fence), "fence");
    if (g->fence) ++g->stats.fences_created;
    if (status) {
        if (g->fence) g->DestroyFence(e->device, g->fence, NULL);
        if (g->pool) g->DestroyCommandPool(e->device, g->pool, NULL);
        fclose(g->trace); free(g); return status;
    }
    *out = g;
    return FGO_OK;
}
fgo_status fgo_vk_guest_indexed_execute(fgo_vk_guest_indexed *g, fgo_vk_guest_resources *resources,
    fgo_vk_guest_shaders *shaders, fgo_vk_guest_pipelines *pipelines, const fgo_vk_guest_indexed_request *r) {
    if (!g || !resources || !shaders || !pipelines || !r || !g->env.owner_thread(g->env.user)) return FGO_INVALID;
    ++g->stats.requested;
    /* One reached batch. Separate draws cannot reproduce an unproved
       gl_DrawID consumer across multiple MDE batches. */
    if (g->failed || g->closing || g->pending || r->mode != 4 || r->index_type != 0x1403 ||
        r->batch_count != 1 || !r->program || r->enabled_attributes != 7 || r->uniform_by_address) return FGO_UNAVAILABLE;
    const fgo_vk_guest_indexed_batch *batch = &r->batches[0];
    if (batch->count < 0 || batch->index_byte_offset % 2 || r->index_range.offset % 2 ||
        r->vertex_range.offset % 4 || r->pipeline.vertex_strides[0] != 24) return FGO_INVALID;
    fgo_status status = range(g, &r->vertex_range, FGO_BUFFER_USAGE_VERTEX, 1);
    if (!status) status = range(g, &r->index_range, FGO_BUFFER_USAGE_INDEX, 1);
    if (!status) status = range(g, &r->common_uniform, FGO_BUFFER_USAGE_UNIFORM, 0);
    if (status) return status;
    if (r->common_uniform.length < 64 || r->common_uniform.offset % g->env.properties.limits.minUniformBufferOffsetAlignment ||
        batch->index_byte_offset / 2 > UINT32_MAX || batch->index_byte_offset > r->index_range.length ||
        (uint64_t)batch->count * 2 > r->index_range.length - batch->index_byte_offset) return FGO_INVALID;
    if (!batch->count) { ++g->stats.zero_batches; return FGO_OK; }
    /* Addresses are queried through the existing read-only contract, never
       dereferenced. They stay in private evidence; public reports redact them. */
    uint64_t addresses[3] = {0};
    const fgo_buffer_view *views[3] = {&r->vertex_range, &r->index_range, &r->common_uniform};
    for (uint32_t i = 0; i < 3; ++i) {
        fgo_buffer_address_info a = {0};
        if (fgo_buffer_address(g->device, views[i]->resource, &a) == FGO_OK &&
            views[i]->offset <= UINT64_MAX - a.address) addresses[i] = a.address + views[i]->offset;
    }
    uint8_t indices[4096];
    uint64_t min_vertex = UINT64_MAX, max_vertex = 0;
    for (uint64_t start = 0; start < (uint64_t)batch->count; ) {
        uint64_t count = (uint64_t)batch->count - start;
        if (count > sizeof indices / 2) count = sizeof indices / 2;
        status = fgo_buffer_read(g->device, r->index_range.resource,
            r->index_range.offset + batch->index_byte_offset + start * 2, indices, count * 2);
        if (status) return status;
        for (uint64_t j = 0; j < count; ++j) {
            uint32_t raw = indices[j * 2] | ((uint32_t)indices[j * 2 + 1] << 8);
            if ((r->pipeline.capabilities & (1u << 8)) && raw == 0xffff) return FGO_UNAVAILABLE;
            int64_t adjusted = (int64_t)raw + batch->base_vertex;
            if (adjusted < 0) return FGO_INVALID;
            if ((uint64_t)adjusted < min_vertex) min_vertex = (uint64_t)adjusted;
            if ((uint64_t)adjusted > max_vertex) max_vertex = (uint64_t)adjusted;
        }
        start += count;
    }
    const uint32_t widths[3] = {12, 4, 8};
    for (uint32_t i = 0; i < 3; ++i) {
        const fgo_vk_guest_vertex_format *f = &r->pipeline.vertex_formats[i];
        uint64_t end = max_vertex * 24 + f->relative_offset + widths[i];
        if (f->binding || end > r->vertex_range.length) return FGO_INVALID;
    }
    fgo_vk_guest_target target = {0};
    status = fgo_vk_guest_resources_default_target(resources, &target);
    if (status) return status;
    int32_t vx = r->viewport[0], vy = r->viewport[1], vw = r->viewport[2], vh = r->viewport[3];
    const VkPhysicalDeviceLimits *limits = &g->env.properties.limits;
    if (vw <= 0 || vh <= 0 || (uint32_t)vw > limits->maxViewportDimensions[0] ||
        (uint32_t)vh > limits->maxViewportDimensions[1] || vx < limits->viewportBoundsRange[0] ||
        vy < limits->viewportBoundsRange[0] || (double)vx + vw > limits->viewportBoundsRange[1] ||
        (double)vy + vh > limits->viewportBoundsRange[1]) return FGO_UNAVAILABLE;
    VkPipelineShaderStageCreateInfo stages[6]; const char *paths[6]; uint32_t stage_count = 0;
    status = fgo_vk_guest_shaders_draw_stages(shaders, r->program, r->pipeline.clip_depth, stages, paths, 6, &stage_count);
    if (status) return status;
    fgo_vk_guest_pipeline_receipt receipt = {0};
    status = fgo_vk_guest_pipelines_prepare_indexed(pipelines, r->program, stages, stage_count, paths, &r->pipeline, &target, &receipt);
    if (status) return status;
    if (!receipt.draw_ready || receipt.validation_only || receipt.pipeline_kind != FGO_VK_GUEST_PIPELINE_INDEXED_COLOR ||
        receipt.bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS || receipt.binding_count != 3 || receipt.texture64_preflight_count != 1) return FGO_UNAVAILABLE;
    fgo_vk_guest_uniform_storage u = {0};
    status = fgo_vk_guest_shaders_uniforms(shaders, r->program, VK_SHADER_STAGE_FRAGMENT_BIT, &u);
    if (status) return status;
    const fgo_vk_guest_texture64_preflight *proof = &receipt.texture64_preflight[0];
    if (!u.initialized || !u.data || u.set != 3 || u.binding != 1 || !u.native_descriptor_present ||
        u.native_byte_count != 16 || u.byte_count < 16 || proof->storage_kind != FGO_VK_GUEST_TOKEN_NATIVE_UBO ||
        proof->uniform_set != 3 || proof->uniform_binding != 1 || proof->uniform_offset || proof->token_bytes != 8 ||
        proof->array_stride != 16 || proof->stage != VK_SHADER_STAGE_FRAGMENT_BIT) return FGO_UNAVAILABLE;
    uint8_t loose[16]; memcpy(loose, u.data, sizeof loose);
    uint64_t token = 0; memcpy(&token, loose, 8);
    fgo_vk_guest_texture texture = {0}; VkSampler sampler = VK_NULL_HANDLE; uint32_t slot = 0;
    status = fgo_vk_guest_resources_handle(resources, token, &texture, &sampler, &slot);
    if (status) return status;
    uint32_t texture_name = 0, sampler_name = 0;
    status = fgo_vk_guest_resources_handle_identity(resources, token, &texture_name, &sampler_name);
    if (status) return status;
    if (texture.target != 0xde1 || texture.layers != 1 || texture.aspect != VK_IMAGE_ASPECT_COLOR_BIT ||
        !texture.image || !texture.view || !sampler || !sampled_color(texture.format) ||
        texture.image == target.color_images[0]) return FGO_UNAVAILABLE;
    uint32_t compare = 0, linear = 0;
    status = fgo_vk_guest_resources_sampler_state(resources, sampler, &compare, &linear);
    if (status) return status;
    VkFormatProperties properties = {0};
    g->env.get_format_properties(g->env.physical, texture.format, &properties);
    if (compare || !(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
        (linear && !(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))) return FGO_UNAVAILABLE;
    uint32_t sampled_proofs = 0;
    for (uint32_t i = 0; i < receipt.sampled_image_count; ++i) {
        const fgo_vk_guest_sampled_image *p = &receipt.sampled_images[i];
        if (p->set == 2 && p->binding == 96 && p->dimension == 1 && !p->arrayed && !p->multisampled &&
            !p->depth && p->scalar_kind == FGO_VK_GUEST_SAMPLED_FLOAT && p->scalar_bytes == 4) ++sampled_proofs;
    }
    if (sampled_proofs != 1) return FGO_UNAVAILABLE;
    status = pin(g, r->vertex_range.resource);
    if (!status) status = pin(g, r->index_range.resource);
    if (!status) status = pin(g, r->common_uniform.resource);
    if (status) goto failed;
    VkBuffer vertex = VK_NULL_HANDLE, index = VK_NULL_HANDLE, common = VK_NULL_HANDLE;
    uint64_t native_bytes = 0; VkBufferUsageFlags usage = 0;
    status = g->env.buffer_native(g->env.user, g->device, r->vertex_range.resource, &vertex, &native_bytes, &usage);
    if (!status && (!(usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) || native_bytes < r->vertex_range.offset + r->vertex_range.length)) status = FGO_INVALID;
    if (!status) status = g->env.buffer_native(g->env.user, g->device, r->index_range.resource, &index, &native_bytes, &usage);
    if (!status && (!(usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) || native_bytes < r->index_range.offset + r->index_range.length)) status = FGO_INVALID;
    if (!status) status = g->env.buffer_native(g->env.user, g->device, r->common_uniform.resource, &common, &native_bytes, &usage);
    if (!status && (!(usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) || native_bytes < r->common_uniform.offset + 64)) status = FGO_INVALID;
    if (status) goto failed;
    status = copy_uniform(g, loose);
    if (status) goto failed;
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
    VkDescriptorPoolCreateInfo dp = {0}; dp.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dp.maxSets = 4; dp.poolSizeCount = 2; dp.pPoolSizes = sizes;
    status = native(g, g->CreateDescriptorPool(g->env.device, &dp, NULL, &g->descriptors), "descriptor pool");
    if (g->descriptors) ++g->stats.descriptor_pools_created;
    if (status) goto failed;
    VkDescriptorSet sets[4]; VkDescriptorSetAllocateInfo da = {0}; da.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    da.descriptorPool = g->descriptors; da.descriptorSetCount = 4; da.pSetLayouts = receipt.descriptor_layouts;
    status = native(g, g->AllocateDescriptorSets(g->env.device, &da, sets), "descriptor sets");
    if (status) goto failed;
    VkDescriptorBufferInfo bi[2] = {{common, r->common_uniform.offset, 64}, {g->uniform, 0, 16}};
    VkDescriptorImageInfo image = {sampler, texture.view, texture.layout}; VkWriteDescriptorSet writes[3] = {{0}};
    uint32_t seen = 0;
    for (uint32_t i = 0; i < 3; ++i) {
        const fgo_vk_guest_pipeline_binding *b = &receipt.bindings[i];
        VkWriteDescriptorSet *w = &writes[i]; w->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        if (b->set >= 4 || b->count != 1) { status = FGO_UNAVAILABLE; goto failed; }
        w->dstSet = sets[b->set]; w->dstBinding = b->binding; w->descriptorCount = 1; w->descriptorType = b->type;
        if (b->set == 0 && b->binding == 0 && b->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && b->minimum_bytes <= 64 && b->stages == VK_SHADER_STAGE_VERTEX_BIT) { w->pBufferInfo = &bi[0]; seen |= 1; }
        else if (b->set == 3 && b->binding == 1 && b->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && b->minimum_bytes == 16 && b->stages == VK_SHADER_STAGE_FRAGMENT_BIT) { w->pBufferInfo = &bi[1]; seen |= 2; }
        else if (b->set == 2 && b->binding == 96 && b->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && b->stages == VK_SHADER_STAGE_FRAGMENT_BIT) { w->pImageInfo = &image; seen |= 4; }
        else { status = FGO_UNAVAILABLE; goto failed; }
    }
    if (seen != 7) { status = FGO_UNAVAILABLE; goto failed; }
    g->UpdateDescriptorSets(g->env.device, 3, writes, 0, NULL);
    status = native(g, g->ResetCommandPool(g->env.device, g->pool, 0), "reset pool");
    VkCommandBufferBeginInfo begin = {0}; begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!status) status = native(g, g->BeginCommandBuffer(g->command, &begin), "begin");
    if (status) goto failed;
    VkRenderPassBeginInfo pass = {0}; pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = target.render_pass; pass.framebuffer = target.framebuffer; pass.renderArea = (VkRect2D){{0, 0}, {target.width, target.height}};
    g->CmdBeginRenderPass(g->command, &pass, VK_SUBPASS_CONTENTS_INLINE);
    g->CmdBindPipeline(g->command, VK_PIPELINE_BIND_POINT_GRAPHICS, receipt.pipeline);
    g->CmdBindDescriptorSets(g->command, VK_PIPELINE_BIND_POINT_GRAPHICS, receipt.layout, 0, 4, sets, 0, NULL);
    VkDeviceSize offset = r->vertex_range.offset;
    g->CmdBindVertexBuffers(g->command, 0, 1, &vertex, &offset);
    g->CmdBindIndexBuffer(g->command, index, r->index_range.offset, VK_INDEX_TYPE_UINT16);
    /* Upload, sample and target storage all keep native row0=GL logical row0.
       Presentation performs the separate bottom-to-top conversion. */
    VkViewport viewport = {(float)vx, (float)vy, (float)vw, (float)vh, 0, 1};
    VkRect2D scissor = {{0, 0}, {target.width, target.height}};
    g->CmdSetViewport(g->command, 0, 1, &viewport); g->CmdSetScissor(g->command, 0, 1, &scissor);
    g->CmdDrawIndexed(g->command, (uint32_t)batch->count, 1, (uint32_t)(batch->index_byte_offset / 2), batch->base_vertex, 0);
    ++g->stats.draws; g->stats.indices += (uint32_t)batch->count;
    g->CmdEndRenderPass(g->command);
    status = native(g, g->EndCommandBuffer(g->command), "end");
    if (!status) status = native(g, g->ResetFences(g->env.device, 1, &g->fence), "reset fence");
    if (status) goto failed;
    VkSubmitInfo submit = {0}; submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; submit.commandBufferCount = 1; submit.pCommandBuffers = &g->command;
    VkResult submit_result = g->QueueSubmit(g->env.queue, 1, &submit, g->fence);
    status = native(g, submit_result, "submit");
    if (status) { g->uncertain = g->failed = 1; goto failed; }
    g->pending = 1; ++g->stats.submitted;
    VkResult wait_result = g->WaitForFences(g->env.device, 1, &g->fence, VK_TRUE, UINT64_C(5000000000));
    status = native(g, wait_result, "completion");
    if (status) { g->failed = 1; goto failed; }
    g->pending = 0; ++g->stats.completed;
    fprintf(g->trace, "%u\t0\t%d\t%llu\t%d\t%llu\t%llu\t%016llx\t1\t1\n", r->program, batch->count,
        (unsigned long long)batch->index_byte_offset, batch->base_vertex, (unsigned long long)min_vertex,
        (unsigned long long)max_vertex, (unsigned long long)receipt.cache_key);
    for (uint32_t i = 0; i < 3; ++i) fprintf(g->trace, "# buffer\t%u\t%u\t%llu\t%llu\t%llu\t%016llx\n", i, views[i]->resource,
        (unsigned long long)views[i]->offset, (unsigned long long)views[i]->length, (unsigned long long)views[i]->generation,
        (unsigned long long)addresses[i]);
    fprintf(g->trace, "# state\t%u\t%u\t%u\t1\t0\t%u\t%u\t%u\t%d\t%d\t%d\t%d\t%u\t%d\t%d\t%d\t%d\t%d\t%d\n",
        r->mode, r->index_type, r->batch_count, target.width, target.height, target.color_formats[0], vx, vy, vw, vh,
        (r->pipeline.capabilities >> 3) & 1u, r->scissor[0], r->scissor[1], r->scissor[2], r->scissor[3], submit_result, wait_result);
    fprintf(g->trace, "# target-depth\t%u\t%u\t%u\n", target.has_depth, target.depth_format, target.depth_aspect);
    /* Revision/fingerprint0 means not applicable for an object-backed Common
       descriptor; the actual validated range is recorded in role2 above. */
    fprintf(g->trace, "# binding\t%u\t0\t0\t%u\t%u\t64\t0\t0000000000000000\t0\t0\t0\t0\t0\t0\n",
        r->program, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_VERTEX_BIT);
    fprintf(g->trace, "# binding\t%u\t3\t1\t%u\t%u\t16\t%llu\t%016llx\t0\t0\t0\t0\t0\t0\n",
        r->program, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT, (unsigned long long)u.revision,
        (unsigned long long)fingerprint(loose, sizeof loose));
    fprintf(g->trace, "# binding\t%u\t2\t96\t%u\t%u\t0\t0\t0000000000000000\t%u\t%u\t%u\t%u\t%u\t%u\n",
        r->program, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT, texture_name, sampler_name,
        texture.format, texture.aspect, texture.width, texture.height);
    fprintf(g->trace, "# native-scissor\t0\t0\t%u\t%u\n", target.width, target.height);
    fprintf(g->trace, "# descriptors\tCommon0/0=64\tFS3/1=16\tTexture2/96=%u\tuniformRevision=%llu\n", slot, (unsigned long long)u.revision);
    for (uint32_t i = 0; i < stage_count; ++i) fprintf(g->trace, "# shader\t%u\t%s\n", stages[i].stage, paths[i]);
    fflush(g->trace);
    status = release_data(g);
    if (status) g->failed = 1;
    return status;
failed:
    ++g->stats.failed;
    if (!g->failed && !g->pending && !g->uncertain) {
        fgo_status cleanup = release_data(g);
        if (cleanup) { g->failed = 1; return cleanup; }
    }
    return status;
}
fgo_status fgo_vk_guest_indexed_stats_read(fgo_vk_guest_indexed *g, fgo_vk_guest_indexed_stats *out) {
    if (!g || !out) return FGO_INVALID;
    *out = g->stats; out->pending = g->pending; out->uncertain_submission = g->uncertain;
    out->retained_failure = g->failed; out->buffer_pins_live = g->stats.buffer_pins_started - g->stats.buffer_pins_ended;
    return FGO_OK;
}
fgo_status fgo_vk_guest_indexed_close_report(fgo_vk_guest_indexed *g, fgo_vk_guest_indexed_stats *out) {
    if (!g || !g->env.owner_thread(g->env.user)) return FGO_INVALID;
    g->closing = 1;
    fgo_status status = native(g, g->QueueWaitIdle(g->env.queue), "close completion");
    if (status) { if (out) fgo_vk_guest_indexed_stats_read(g, out); return status; }
    if (g->pending) { g->pending = 0; ++g->stats.completed; }
    g->uncertain = 0;
    status = release_data(g);
    if (status) { g->failed = 1; if (out) fgo_vk_guest_indexed_stats_read(g, out); return status; }
    if (g->fence) { g->DestroyFence(g->env.device, g->fence, NULL); ++g->stats.fences_released; }
    if (g->pool) { g->DestroyCommandPool(g->env.device, g->pool, NULL); ++g->stats.command_pools_released; }
    g->failed = 0;
    if (out) fgo_vk_guest_indexed_stats_read(g, out);
    fclose(g->trace); free(g);
    return FGO_OK;
}
fgo_status fgo_vk_guest_indexed_close(fgo_vk_guest_indexed *g) { return fgo_vk_guest_indexed_close_report(g, NULL); }
