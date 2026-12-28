/* Owned indexed UI fixture. Native color readback verifies authored geometry,
   texture, blending and clip conversion. No game files or instructions. */
#include "guest_vk_indexed.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <limits.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define PTR(p) ((uint64_t)(uintptr_t)(p))
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "owned indexed draw line%d: %s\n", __LINE__, #x); goto failed; } ++checks; } while (0)
static int native_queue_unproven;
static PFN_vkGetDeviceProcAddr native_proc;
static PFN_vkWaitForFences native_wait;
static PFN_vkQueueWaitIdle native_idle;
static PFN_vkCmdBindVertexBuffers native_vertex;
static PFN_vkCmdBindIndexBuffer native_index;
static PFN_vkCmdDrawIndexed native_draw;
static uint32_t report_timeout, report_idle_failure, reported_timeouts, reported_idle_failures;
static uint32_t vertex_calls, index_calls, draw_calls, observed_first, observed_count;
static int32_t observed_base;
static VkBuffer observed_vertex, observed_index;
static VkDeviceSize observed_vertex_offset, observed_index_offset;
/* Project-owned provider fault simulation: forward the real driver first;
   change only its reported result, never device handles or GPU output. */
static VKAPI_ATTR VkResult VKAPI_CALL wait_forward(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout) {
    VkResult result = native_wait(d, n, f, all, timeout);
    if (result == VK_SUCCESS && report_timeout) { --report_timeout; ++reported_timeouts; return VK_TIMEOUT; }
    return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL idle_forward(VkQueue q) {
    VkResult result = native_idle(q);
    if (result == VK_SUCCESS && report_idle_failure) { --report_idle_failure; ++reported_idle_failures; return VK_ERROR_DEVICE_LOST; }
    return result;
}
static VKAPI_ATTR void VKAPI_CALL vertex_forward(VkCommandBuffer c, uint32_t first, uint32_t count, const VkBuffer *b, const VkDeviceSize *offset) {
    native_vertex(c, first, count, b, offset);
    if (first == 0 && count == 1) { ++vertex_calls; observed_vertex = b[0]; observed_vertex_offset = offset[0]; }
}
static VKAPI_ATTR void VKAPI_CALL index_forward(VkCommandBuffer c, VkBuffer b, VkDeviceSize offset, VkIndexType type) {
    native_index(c, b, offset, type);
    if (type == VK_INDEX_TYPE_UINT16) { ++index_calls; observed_index = b; observed_index_offset = offset; }
}
static VKAPI_ATTR void VKAPI_CALL draw_forward(VkCommandBuffer c, uint32_t count, uint32_t instances, uint32_t first, int32_t base, uint32_t instance) {
    native_draw(c, count, instances, first, base, instance);
    ++draw_calls; observed_first = first; observed_base = base; observed_count = count;
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL provider(VkDevice d, const char *name) {
    if (!strcmp(name, "vkWaitForFences")) return (PFN_vkVoidFunction)wait_forward;
    if (!strcmp(name, "vkQueueWaitIdle")) return (PFN_vkVoidFunction)idle_forward;
    if (!strcmp(name, "vkCmdBindVertexBuffers")) return (PFN_vkVoidFunction)vertex_forward;
    if (!strcmp(name, "vkCmdBindIndexBuffer")) return (PFN_vkVoidFunction)index_forward;
    if (!strcmp(name, "vkCmdDrawIndexed")) return (PFN_vkVoidFunction)draw_forward;
    return native_proc(d, name);
}
static void diagnostic(void *user, uint32_t severity, const char *message) {
    (void)user; if (severity) fprintf(stderr, "indexed[%u]: %s\n", severity, message);
}
static int owned_output(const char *input, char *path, size_t bytes) {
    if (!_fullpath(path, input, bytes)) return 0;
    for (char *p = path; *p; ++p) if (*p == '/') *p = '\\';
    int build = 0;
    for (char *p = path; *p; ++p) if (*p == '\\') {
        if (!_strnicmp(p, "\\build\\", 7)) build = 1;
        if (!_strnicmp(p, "\\reference\\", 11) || !_strnicmp(p, "\\games\\", 7)) return 0;
        if (p - path > 2) {
            char saved = *p; *p = 0; DWORD attributes = GetFileAttributesA(path); *p = saved;
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
        }
    }
    DWORD attributes = GetFileAttributesA(path);
    return build && attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}
static fgo_status resource(fgo_vk_guest_resources *r, const char *name, fgo_stream_args a, uint64_t *out) {
    uint64_t value = 0; uint32_t handled = 0;
    fgo_status status = fgo_vk_guest_resources_call(r, name, &a, &value, &handled);
    if (out) *out = value;
    return handled ? status : FGO_UNAVAILABLE;
}
static fgo_status shader(fgo_vk_guest_shaders *s, const char *name, fgo_stream_args a, uint64_t *out) {
    uint64_t value = 0; uint32_t handled = 0;
    fgo_status status = fgo_vk_guest_shaders_call(s, name, &a, &value, &handled);
    if (out) *out = value;
    return handled ? status : FGO_UNAVAILABLE;
}
static fgo_status compile(fgo_vk_guest_shaders *s, uint32_t stage, const char *text, uint32_t *id) {
    uint64_t value = 0; fgo_stream_args a = {{stage}, {0}};
    fgo_status status = shader(s, "glCreateShader", a, &value); if (status) return status; *id = (uint32_t)value;
    int32_t length = (int32_t)strlen(text);
    a = (fgo_stream_args){{*id, 1, PTR(&text), PTR(&length)}, {0}};
    status = shader(s, "glShaderSource", a, NULL); if (status) return status;
    a = (fgo_stream_args){{*id}, {0}};
    return shader(s, "glCompileShader", a, NULL);
}
static const char vertex_source[] =
    "#version 430\nlayout(binding=0,std140)uniform Common{mat4 owned_matrix;};\n"
    "layout(location=0)in vec3 owned_position;layout(location=1)in vec4 owned_color;layout(location=2)in vec2 owned_uv;\n"
    "out VertexData{vec4 color;vec2 texcoords[1];}vrt;\n"
    "void main(){vrt.color=owned_color/255.0;vrt.texcoords[0]=owned_uv;gl_Position=owned_matrix*vec4(owned_position,1.0);}\n";
static const char fragment_source[] =
    "#version 430\n#extension GL_NV_gpu_shader5:enable\n"
    "layout(location=0)uniform vec4 g_constants[1];\n"
    "in VertexData{vec4 color;vec2 texcoords[1];}frg;layout(location=0)out vec4 owned_output;\n"
    "void main(){vec4 result=frg.color;for(int i=0;i<1;++i){vec4 texel=textureLod(sampler2D(packUint2x32(floatBitsToUint(g_constants[i].xy))),frg.texcoords[i],0.0);"
    "if(floatBitsToUint(g_constants[i].z)==0u){result*=texel;}else{result+=texel;}}owned_output=result;}\n";
typedef struct { float xyz[3]; uint8_t rgba[4]; float uv[2]; } owned_vertex;
_Static_assert(sizeof(owned_vertex) == 24 && offsetof(owned_vertex, rgba) == 12 && offsetof(owned_vertex, uv) == 16, "Owned packed vertex contract");

/* Independent native GPU readback. Queue proof precedes mapping/destruction;
   uncertain submit failure retains every allocated native object. */
static int read_rgba(const fgo_vk_guest_environment *e, const fgo_vk_guest_texture *t, uint8_t out[256]) {
#define FN(n) PFN_vk##n n = (PFN_vk##n)e->get_device_proc(e->device, "vk" #n)
    FN(CreateBuffer); FN(DestroyBuffer); FN(GetBufferMemoryRequirements); FN(AllocateMemory); FN(FreeMemory);
    FN(BindBufferMemory); FN(MapMemory); FN(UnmapMemory); FN(CreateCommandPool); FN(DestroyCommandPool);
    FN(AllocateCommandBuffers); FN(BeginCommandBuffer); FN(EndCommandBuffer); FN(CmdPipelineBarrier);
    FN(CmdCopyImageToBuffer); FN(QueueSubmit); FN(QueueWaitIdle);
#undef FN
    if (!CreateBuffer || !DestroyBuffer || !GetBufferMemoryRequirements || !AllocateMemory || !FreeMemory || !BindBufferMemory ||
        !MapMemory || !UnmapMemory || !CreateCommandPool || !DestroyCommandPool || !AllocateCommandBuffers || !BeginCommandBuffer ||
        !EndCommandBuffer || !CmdPipelineBarrier || !CmdCopyImageToBuffer || !QueueSubmit || !QueueWaitIdle || t->width != 8 || t->height != 8 ||
        t->layers != 1 || t->format != VK_FORMAT_R8G8B8A8_UNORM || t->aspect != VK_IMAGE_ASPECT_COLOR_BIT || !t->image) return 0;
    VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkCommandPool pool = VK_NULL_HANDLE; VkCommandBuffer command = VK_NULL_HANDLE;
    int ok = 0, attempted = 0, completed = 0;
    VkBufferCreateInfo b = {0}; b.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; b.size = 256; b.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; b.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (CreateBuffer(e->device, &b, NULL, &buffer) != VK_SUCCESS) goto done;
    VkMemoryRequirements requirements; GetBufferMemoryRequirements(e->device, buffer, &requirements); uint32_t type;
    for (type = 0; type < e->memory.memoryTypeCount; ++type) if ((requirements.memoryTypeBits & (1u << type)) &&
        (e->memory.memoryTypes[type].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
        (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) break;
    if (type == e->memory.memoryTypeCount) goto done;
    VkMemoryAllocateInfo a = {0}; a.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO; a.allocationSize = requirements.size; a.memoryTypeIndex = type;
    if (AllocateMemory(e->device, &a, NULL, &memory) != VK_SUCCESS || BindBufferMemory(e->device, buffer, memory, 0) != VK_SUCCESS) goto done;
    VkCommandPoolCreateInfo p = {0}; p.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO; p.queueFamilyIndex = e->queue_family;
    if (CreateCommandPool(e->device, &p, NULL, &pool) != VK_SUCCESS) goto done;
    VkCommandBufferAllocateInfo ca = {0}; ca.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO; ca.commandPool = pool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    if (AllocateCommandBuffers(e->device, &ca, &command) != VK_SUCCESS) goto done;
    VkCommandBufferBeginInfo begin = {0}; begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (BeginCommandBuffer(command, &begin) != VK_SUCCESS) goto done;
    VkImageMemoryBarrier barrier = {0}; barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.oldLayout = t->layout; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; barrier.image = t->image;
    barrier.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
    VkBufferImageCopy region = {0}; region.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; region.imageExtent = (VkExtent3D){8, 8, 1};
    CmdCopyImageToBuffer(command, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; barrier.newLayout = t->layout;
    CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
    VkBufferMemoryBarrier host = {0}; host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; host.buffer = buffer; host.size = 256;
    CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &host, 0, NULL);
    if (EndCommandBuffer(command) != VK_SUCCESS) goto done;
    VkSubmitInfo submit = {0}; submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
    attempted = 1; VkResult submitted = QueueSubmit(e->queue, 1, &submit, VK_NULL_HANDLE);
    if (QueueWaitIdle(e->queue) != VK_SUCCESS) { native_queue_unproven = 1; goto done; } completed = 1;
    if (submitted != VK_SUCCESS) goto done;
    void *mapped = NULL; if (MapMemory(e->device, memory, 0, 256, 0, &mapped) != VK_SUCCESS) goto done;
    memcpy(out, mapped, 256); UnmapMemory(e->device, memory); ok = 1;
done:
    if (!attempted || completed) { if (pool) DestroyCommandPool(e->device, pool, NULL); if (buffer) DestroyBuffer(e->device, buffer, NULL); if (memory) FreeMemory(e->device, memory, NULL); }
    return ok;
}
static fgo_vk_guest_pipeline_state state(void) {
    fgo_vk_guest_pipeline_state s = {0}; s.version = 1; s.topology = 4; s.indexed_draw = 1;
    s.capabilities = (1u << 1) | (1u << 11); s.depth_function = 0x207; s.cull_face = 0x405; s.front_face = 0x901;
    s.polygon_mode = 0x1b02; s.blend_source_rgb = s.blend_source_alpha = 0x302;
    s.blend_target_rgb = s.blend_target_alpha = 0x303; s.blend_equation = 0x8006;
    s.stencil_function = 0x207; s.stencil_fail = s.stencil_depth_fail = s.stencil_pass = 0x1e00;
    s.color_mask = 15; s.line_width = 1; s.clip_origin = 0x8ca1; s.clip_depth = 0x935e; s.validation_vertex_format_count = 16;
    for (uint32_t i = 0; i < 16; ++i) s.vertex_formats[i] = (fgo_vk_guest_vertex_format){4, 0x1406, 0, 0, i};
    s.vertex_formats[0] = (fgo_vk_guest_vertex_format){3, 0x1406, 0, 0, 0};
    s.vertex_formats[1] = (fgo_vk_guest_vertex_format){4, 0x1401, 0, 12, 0};
    s.vertex_formats[2] = (fgo_vk_guest_vertex_format){2, 0x1406, 0, 16, 0}; s.vertex_strides[0] = 24;
    return s;
}
static int balanced(const fgo_vk_guest_indexed_stats *s) {
    return s->submitted == s->completed && !s->pending && !s->uncertain_submission && !s->buffer_pins_live &&
        s->descriptor_pools_created == s->descriptor_pools_released && s->uniform_buffers_created == s->uniform_buffers_released &&
        s->uniform_memories_created == s->uniform_memories_released && s->buffer_pins_started == s->buffer_pins_ended &&
        s->command_pools_created == s->command_pools_released && s->fences_created == s->fences_released;
}
static int trace_evidence(const char *output, uint32_t program, uint32_t texture, uint32_t sampler) {
    char path[2304], line[4096];
    int n = snprintf(path, sizeof path, "%s/vk-indexed-draws.tsv", output);
    if (n < 1 || (size_t)n >= sizeof path) return 0;
    FILE *file = fopen(path, "rb"); if (!file) return 0;
    unsigned state_seen = 0, binding_seen = 0, range_seen = 0;
    while (fgets(line, sizeof line, file)) {
        if (!strncmp(line, "# state\t", 8)) {
            unsigned mode, type, batches, instances, target, width, height, format, scissor;
            int vx, vy, vw, vh, sx, sy, sw, sh, submitted, waited;
            int fields = sscanf(line + 8, "%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%d\t%d\t%d\t%u\t%d\t%d\t%d\t%d\t%d\t%d",
                &mode, &type, &batches, &instances, &target, &width, &height, &format, &vx, &vy, &vw, &vh, &scissor, &sx, &sy, &sw, &sh, &submitted, &waited);
            if (fields != 19 || mode != 4 || type != 0x1403 || batches != 1 || instances != 1 || target || width != 8 || height != 8 ||
                format != VK_FORMAT_R8G8B8A8_UNORM || vx || vy || vw != 8 || vh != 8 || scissor || sx || sy || sw || sh || submitted || waited) goto invalid;
            state_seen = 1;
        } else if (!strncmp(line, "# binding\t", 10)) {
            unsigned p, set, binding, type, stage, tex, sam, format, aspect, width, height;
            unsigned long long bytes, revision, hash;
            int fields = sscanf(line + 10, "%u\t%u\t%u\t%u\t%u\t%llu\t%llu\t%llx\t%u\t%u\t%u\t%u\t%u\t%u",
                &p, &set, &binding, &type, &stage, &bytes, &revision, &hash, &tex, &sam, &format, &aspect, &width, &height);
            if (fields != 14 || p != program) goto invalid;
            if (set == 0 && binding == 0 && type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && stage == VK_SHADER_STAGE_VERTEX_BIT && bytes == 64 && !revision && !hash) binding_seen |= 1;
            else if (set == 3 && binding == 1 && type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && stage == VK_SHADER_STAGE_FRAGMENT_BIT && bytes == 16 && revision && hash) binding_seen |= 2;
            else if (set == 2 && binding == 96 && type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && stage == VK_SHADER_STAGE_FRAGMENT_BIT &&
                tex == texture && sam == sampler && format == VK_FORMAT_R8G8B8A8_UNORM && aspect == VK_IMAGE_ASPECT_COLOR_BIT && width == 8 && height == 8) binding_seen |= 4;
            else goto invalid;
        } else if (!strncmp(line, "# buffer\t", 9)) {
            unsigned role, resource; unsigned long long offset, length, generation, address;
            if (sscanf(line + 9, "%u\t%u\t%llu\t%llu\t%llu\t%llx", &role, &resource, &offset, &length, &generation, &address) != 6 ||
                role >= 3 || !resource || !length || (role < 2 && (!generation || !address))) goto invalid;
            if (role == 0 && offset != 16) goto invalid;
            if (role == 1 && offset != 8) goto invalid;
            if (role == 2 && (offset || length != 64 || generation)) goto invalid;
            range_seen |= 1u << role;
        }
    }
    fclose(file); return state_seen && binding_seen == 7 && range_seen == 7;
invalid:
    fclose(file); return 0;
}
int main(int argc, char **argv) {
    unsigned checks = 0; int result = 1; char output[2048];
    fgo_device *device = NULL; fgo_vk_guest_resources *resources = NULL; fgo_vk_guest_shaders *shaders = NULL;
    fgo_vk_guest_pipelines *pipelines = NULL; fgo_vk_guest_indexed *draws = NULL; fgo_id vb = 0, ib = 0, ub = 0;
    if (argc != 2 || !owned_output(argv[1], output, sizeof output)) { fprintf(stderr, "Existing owned build output directory required\n"); return 1; }
    fgo_device_desc desc = {8, 8, 4096, 4096, NULL, NULL, {diagnostic, NULL}};
    CHECK(fgo_device_create(2, &desc, &device) == FGO_OK);
    fgo_vk_guest_environment env = {0}; CHECK(fgo_vk2_guest_environment(fgo_device_backend(device), &env) == FGO_OK);
    native_proc = env.get_device_proc;
    native_wait = (PFN_vkWaitForFences)native_proc(env.device, "vkWaitForFences"); native_idle = (PFN_vkQueueWaitIdle)native_proc(env.device, "vkQueueWaitIdle");
    native_vertex = (PFN_vkCmdBindVertexBuffers)native_proc(env.device, "vkCmdBindVertexBuffers"); native_index = (PFN_vkCmdBindIndexBuffer)native_proc(env.device, "vkCmdBindIndexBuffer"); native_draw = (PFN_vkCmdDrawIndexed)native_proc(env.device, "vkCmdDrawIndexed");
    CHECK(native_wait && native_idle && native_vertex && native_index && native_draw);
    fgo_vk_guest_environment observed_env = env; observed_env.get_device_proc = provider;
    CHECK(fgo_vk_guest_resources_open(&env, device, &resources) == FGO_OK);
    CHECK(fgo_vk_guest_shaders_open(&env, output, &shaders) == FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env, &pipelines) == FGO_OK);
    CHECK(fgo_vk_guest_indexed_open(&observed_env, device, output, &draws) == FGO_OK);
    float clear[4] = {0, 0, 0, 0}; CHECK(fgo_vk_guest_resources_clear_default(resources, 0x4000, 15, 0, clear) == FGO_OK);
    fgo_vk_guest_target target = {0}; CHECK(fgo_vk_guest_resources_default_target(resources, &target) == FGO_OK && target.color_count == 1 && !target.has_depth && target.color_images[0]);
    uint32_t texture = 0, sampler = 0; fgo_stream_args a = {{0xde1, 1, PTR(&texture)}, {0}};
    CHECK(resource(resources, "glCreateTextures", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{texture, 1, 0x8058, 8, 8}, {0}}; CHECK(resource(resources, "glTextureStorage2D", a, NULL) == FGO_OK);
    uint8_t pixels[256], observed[256];
    for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 8; ++x) { unsigned i = (y * 8 + x) * 4; pixels[i] = (uint8_t)(20 + y * 20); pixels[i + 1] = (uint8_t)(30 + x * 20); pixels[i + 2] = (uint8_t)(40 + y * 8 + x * 4); pixels[i + 3] = 128; }
    a = (fgo_stream_args){{texture, 0, 0, 0, 8, 8, 0x1908, 0x1401, PTR(pixels)}, {0}}; CHECK(resource(resources, "glTextureSubImage2D", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{1, PTR(&sampler)}, {0}}; CHECK(resource(resources, "glCreateSamplers", a, NULL) == FGO_OK);
    const uint32_t parameters[][2] = {{0x2800, 0x2600}, {0x2801, 0x2600}, {0x2802, 0x812f}, {0x2803, 0x812f}, {0x884c, 0}};
    for (unsigned i = 0; i < sizeof parameters / sizeof *parameters; ++i) { a = (fgo_stream_args){{sampler, parameters[i][0], parameters[i][1]}, {0}}; CHECK(resource(resources, "glSamplerParameteri", a, NULL) == FGO_OK); }
    uint64_t token = 0; a = (fgo_stream_args){{texture, sampler}, {0}}; CHECK(resource(resources, "glGetTextureSamplerHandleNV", a, &token) == FGO_OK && token);
    a = (fgo_stream_args){{token}, {0}}; CHECK(resource(resources, "glMakeTextureHandleResidentNV", a, NULL) == FGO_OK);
    uint32_t vs = 0, fs = 0, program = 0; uint64_t value = 0;
    CHECK(compile(shaders, 0x8b31, vertex_source, &vs) == FGO_OK); CHECK(compile(shaders, 0x8b30, fragment_source, &fs) == FGO_OK);
    CHECK(shader(shaders, "glCreateProgram", (fgo_stream_args){0}, &value) == FGO_OK); program = (uint32_t)value;
    a = (fgo_stream_args){{program, vs}, {0}}; CHECK(shader(shaders, "glAttachShader", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{program, fs}, {0}}; CHECK(shader(shaders, "glAttachShader", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{program}, {0}}; CHECK(shader(shaders, "glLinkProgram", a, NULL) == FGO_OK);
    CHECK(fgo_vk_guest_shaders_prepare_link(shaders, program) == FGO_OK);
    VkPipelineShaderStageCreateInfo stages[6]; const char *paths[6]; uint32_t count = 0, path_count = 0;
    CHECK(fgo_vk_guest_shaders_stages(shaders, program, stages, 6, &count) == FGO_OK && count == 2);
    CHECK(fgo_vk_guest_shaders_layouts(shaders, program, paths, 6, &path_count) == FGO_OK && path_count == count);
    fgo_vk_guest_pipeline_state initial = state(), validation = initial; validation.indexed_draw = 0; validation.validation_only = 1;
    fgo_vk_guest_pipeline_receipt receipt = {0};
    CHECK(fgo_vk_guest_pipelines_validate(pipelines, program, stages, count, paths, &validation, env.default_render_pass, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, &receipt) == FGO_OK);
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders, program) == FGO_OK);
    uint8_t constants[16] = {0}; memcpy(constants, &token, 8);
    a = (fgo_stream_args){{0, 1, PTR(constants)}, {0}}; uint32_t handled = 0;
    CHECK(fgo_vk_guest_shaders_uniform_call(shaders, program, "glUniform4fv", &a, &value, &handled) == FGO_OK && handled);
    const owned_vertex vertices[5] = {
        {{0, 0, -0.5f}, {0, 0, 0, 0}, {0, 0}},
        {{-1, -1, -0.5f}, {255, 255, 255, 255}, {0, 0}}, {{1, -1, -0.5f}, {255, 255, 255, 255}, {1, 0}},
        {{1, 1, -0.5f}, {255, 255, 255, 255}, {1, 1}}, {{-1, 1, -0.5f}, {255, 255, 255, 255}, {0, 1}}
    };
    const uint16_t indices[6] = {0, 1, 2, 2, 3, 0};
    float matrix[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    fgo_buffer_desc bd = {16 + sizeof vertices, FGO_BUFFER_USAGE_VERTEX | FGO_BUFFER_USAGE_ADDRESSABLE, 1};
    CHECK(fgo_buffer_create(device, &bd, &vb) == FGO_OK); bd = (fgo_buffer_desc){24, FGO_BUFFER_USAGE_INDEX | FGO_BUFFER_USAGE_ADDRESSABLE, 1};
    CHECK(fgo_buffer_create(device, &bd, &ib) == FGO_OK); bd = (fgo_buffer_desc){64, FGO_BUFFER_USAGE_UNIFORM, 1}; CHECK(fgo_buffer_create(device, &bd, &ub) == FGO_OK);
    CHECK(fgo_buffer_write(device, vb, 16, vertices, sizeof vertices) == FGO_OK);
    CHECK(fgo_buffer_write(device, ib, 12, indices, sizeof indices) == FGO_OK); CHECK(fgo_buffer_write(device, ub, 0, matrix, sizeof matrix) == FGO_OK);
    CHECK(fgo_buffer_set_resident(device, vb, FGO_RESIDENT_READ) == FGO_OK); CHECK(fgo_buffer_set_resident(device, ib, FGO_RESIDENT_READ) == FGO_OK);
    fgo_buffer_address_info va = {0}, ia = {0}; CHECK(fgo_buffer_address(device, vb, &va) == FGO_OK); CHECK(fgo_buffer_address(device, ib, &ia) == FGO_OK);
    fgo_vk_guest_indexed_request request = {0}; request.program = program; request.mode = 4; request.index_type = 0x1403;
    request.batch_count = 1; request.enabled_attributes = 7; request.viewport[2] = request.viewport[3] = 8; request.pipeline = initial;
    request.vertex_range = (fgo_buffer_view){vb, 24, 16, sizeof vertices, va.generation}; request.index_range = (fgo_buffer_view){ib, 0, 8, 16, ia.generation};
    request.common_uniform = (fgo_buffer_view){ub, 0, 0, 64, 0}; request.batches[0] = (fgo_vk_guest_indexed_batch){6, 1, 4};
    VkBuffer expected_vb, expected_ib; uint64_t native_bytes; VkBufferUsageFlags native_usage;
    CHECK(env.buffer_native(env.user, device, vb, &expected_vb, &native_bytes, &native_usage) == FGO_OK);
    CHECK(env.buffer_native(env.user, device, ib, &expected_ib, &native_bytes, &native_usage) == FGO_OK);
    /* Ordinary map leases stay exclusive. Explicit persistent-write protocol
       is the only mapping that permits a native guest GPU read lease. */
    void *mapped = NULL; CHECK(fgo_buffer_map(device, vb, 0, 16, &mapped) == FGO_OK);
    CHECK(fgo_buffer_gpu_read_begin(device, vb) != FGO_OK); CHECK(fgo_buffer_unmap(device, vb) == FGO_OK);
    CHECK(fgo_buffer_map_persistent_write(device, vb, 0, 16, &mapped) == FGO_OK);
    CHECK(fgo_buffer_gpu_read_begin(device, vb) == FGO_OK); CHECK(fgo_buffer_unmap(device, vb) != FGO_OK);
    CHECK(fgo_buffer_gpu_read_end(device, vb) == FGO_OK); CHECK(fgo_buffer_unmap(device, vb) == FGO_OK);
    fgo_vk_guest_indexed_request wrong = request; wrong.batches[0].base_vertex = -1;
    CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &wrong) == FGO_INVALID);
    wrong = request; wrong.vertex_range.length = 24; CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &wrong) == FGO_INVALID);
    wrong = request; ++wrong.vertex_range.generation; CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &wrong) == FGO_INVALID);
    wrong = request; wrong.batches[0].index_byte_offset = 3; CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &wrong) == FGO_INVALID);
    wrong = request; wrong.batch_count = 2; CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &wrong) == FGO_UNAVAILABLE);
    wrong = request; wrong.pipeline.capabilities |= 1u << 8; CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &wrong) == FGO_UNAVAILABLE);
    CHECK(!draw_calls && !vertex_calls && !index_calls);
    CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &request) == FGO_OK);
    CHECK(draw_calls == 1 && vertex_calls == 1 && index_calls == 1 && observed_count == 6 && observed_first == 2 && observed_base == 1 &&
        observed_vertex == expected_vb && observed_index == expected_ib && observed_vertex_offset == 16 && observed_index_offset == 8);
    CHECK(trace_evidence(output, program, texture, sampler));
    fgo_vk_guest_texture color = {0}; CHECK(fgo_vk_guest_resources_default_color(resources, &color) == FGO_OK);
    CHECK(read_rgba(&env, &color, observed));
    for (unsigned i = 0; i < 256; ++i) {
        /* Native UNORM conversion permits either adjacent quantization result.
           Oracle uses the actual guest row, not its vertically flipped row. */
        unsigned low = (unsigned)pixels[i] * 128 / 255, high = ((unsigned)pixels[i] * 128 + 254) / 255;
        CHECK(observed[i] >= low && observed[i] <= high);
    }
    fgo_vk_guest_indexed_stats stats = {0}; CHECK(fgo_vk_guest_indexed_stats_read(draws, &stats) == FGO_OK && stats.submitted == 1 && stats.completed == 1 && !stats.buffer_pins_live);
    /* Valid negative baseVertex selects the same native vertices. */
    uint16_t shifted[6]; for (unsigned i = 0; i < 6; ++i) shifted[i] = (uint16_t)(indices[i] + 2);
    CHECK(fgo_buffer_write(device, ib, 12, shifted, sizeof shifted) == FGO_OK); request.batches[0].base_vertex = -1;
    CHECK(fgo_vk_guest_resources_clear_default(resources, 0x4000, 15, 0, clear) == FGO_OK);
    CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &request) == FGO_OK && observed_base == -1);
    CHECK(read_rgba(&env, &color, observed));
    for (unsigned i = 0; i < 256; ++i) { unsigned low = (unsigned)pixels[i] * 128 / 255, high = ((unsigned)pixels[i] * 128 + 254) / 255; CHECK(observed[i] >= low && observed[i] <= high); }
    report_timeout = 1;
    CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &request) == FGO_UNAVAILABLE && reported_timeouts == 1);
    CHECK(fgo_vk_guest_indexed_stats_read(draws, &stats) == FGO_OK && stats.pending && stats.retained_failure && stats.submitted == 3 && stats.completed == 2 && stats.buffer_pins_live == 3);
    CHECK(fgo_vk_guest_indexed_execute(draws, resources, shaders, pipelines, &request) == FGO_UNAVAILABLE);
    fgo_buffer_info info = {0}; CHECK(fgo_buffer_get_info(device, vb, &info) == FGO_OK && info.gpu_busy);
    CHECK(fgo_buffer_read(device, vb, 0, observed, 4) != FGO_OK); CHECK(fgo_buffer_write(device, vb, 0, observed, 4) != FGO_OK);
    CHECK(fgo_buffer_map(device, vb, 0, 4, &mapped) != FGO_OK); CHECK(fgo_buffer_flush(device, vb, 0, 4) != FGO_OK);
    CHECK(fgo_buffer_unmap(device, vb) != FGO_OK); CHECK(fgo_buffer_set_resident(device, vb, FGO_RESIDENT_NONE) != FGO_OK);
    CHECK(fgo_device_drain(device) != FGO_OK);
    /* destroy is a void legacy API; its guarded refusal must retain the
       still-queryable owner and live GPU lease rather than report success. */
    fgo_device_destroy(device);
    CHECK(fgo_buffer_get_info(device, vb, &info) == FGO_OK && info.gpu_busy);
    report_idle_failure = 1; CHECK(fgo_vk_guest_indexed_close_report(draws, &stats) == FGO_DRIVER_ERROR && reported_idle_failures == 1 && stats.buffer_pins_live == 3 && stats.pending);
    CHECK(fgo_vk_guest_indexed_close_report(draws, &stats) == FGO_OK); draws = NULL; CHECK(balanced(&stats) && stats.submitted == 3 && stats.completed == 3);
    CHECK(fgo_buffer_get_info(device, vb, &info) == FGO_OK && !info.gpu_busy);
    fgo_vk_guest_pipeline_stats ps = {0}; CHECK(fgo_vk_guest_pipelines_close_report(pipelines, &ps) == FGO_OK); pipelines = NULL;
    CHECK(!ps.live && ps.native_pipeline_handles_created == ps.native_pipeline_handles_released && ps.descriptor_layouts_created == ps.descriptor_layouts_released && ps.pipeline_layouts_created == ps.pipeline_layouts_released);
    fgo_vk_guest_resource_stats rs = {0}; CHECK(fgo_vk_guest_resources_close_report(resources, &rs) == FGO_OK); resources = NULL;
    CHECK(!rs.textures_live && !rs.samplers_live && rs.images_allocated == rs.images_released && rs.views_created == rs.views_released && rs.native_samplers_created == rs.native_samplers_released && rs.framebuffers_created == rs.framebuffers_released && rs.device_memories_allocated == rs.device_memories_released);
    fgo_vk_guest_shader_stats ss = {0}; CHECK(fgo_vk_guest_shaders_close_report(shaders, &ss) == FGO_OK); shaders = NULL;
    CHECK(!ss.modules_live && ss.modules_destroyed >= 3);
    CHECK(fgo_buffer_set_resident(device, vb, FGO_RESIDENT_NONE) == FGO_OK); CHECK(fgo_buffer_set_resident(device, ib, FGO_RESIDENT_NONE) == FGO_OK);
    CHECK(fgo_resource_release(device, vb) == FGO_OK); vb = 0; CHECK(fgo_resource_release(device, ib) == FGO_OK); ib = 0; CHECK(fgo_resource_release(device, ub) == FGO_OK); ub = 0;
    CHECK(fgo_device_drain(device) == FGO_OK); fgo_device_destroy(device); device = NULL;
    printf("PASS: %u checks; FIXTURE native indexed UI row identity, alpha blend, negative clip/baseVertex, buffer offsets and GPU lease retention; no game workload\n", checks); result = 0;
failed:
    if (native_queue_unproven) { fprintf(stderr, "Native readback completion unproven; ownership retained\n"); return 1; }
    if (draws && fgo_vk_guest_indexed_close(draws)) return 1;
    if (pipelines && fgo_vk_guest_pipelines_close(pipelines)) return 1;
    if (resources && fgo_vk_guest_resources_close(resources)) return 1;
    if (shaders && fgo_vk_guest_shaders_close(shaders)) return 1;
    if (device) {
        if (vb) { fgo_buffer_set_resident(device, vb, FGO_RESIDENT_NONE); fgo_resource_release(device, vb); }
        if (ib) { fgo_buffer_set_resident(device, ib, FGO_RESIDENT_NONE); fgo_resource_release(device, ib); }
        if (ub) fgo_resource_release(device, ub);
        if (fgo_device_drain(device) == FGO_OK) fgo_device_destroy(device);
    }
    return result;
}
