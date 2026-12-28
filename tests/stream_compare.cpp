/* The whole guest executor: C++ against what the player gets (C++ and Rust). The same guest commands, drawn at random but
 * mostly meaningful, go to both over a driver that writes down what it is asked; the two logs, the results, the counters and
 * the files must be the same. Needs no GPU. stream_compare <empty dir> [first seed, last seed [notes | time]]; time: no comparison,
 * but how long the commands take in each version. */
#include "stream_compare.h"
#include "paper_driver.h"
#include "vk_window.h"
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <array>
#include "shaders_compare_sources.h"
#include "present_compare_shaders.h"
extern "C" {
#include "backend.h"
}
namespace fs = std::filesystem;
typedef uint64_t N;
static const StreamBackend BACKEND = {
    [](void *d, U bits, VkMemoryPropertyFlags r, VkMemoryPropertyFlags p) { return vk_memory_type((Device *)d, bits, r, p); },
    [](void *d, U pool, const VkMemoryRequirements *r, int type, void *out, bool address) { return vk_allocate((Device *)d, pool, *r, type, (Allocation *)out, address); }, [](void *d, void *a) { vk_free((Device *)d, *(Allocation *)a); },
    [](void *d, VkResult r, const char *op) { return (U)vk_result((Device *)d, r, op); }};
const StreamBackend *stream_backend() { return &BACKEND; }

/* the shaders of this test: vertices of every kind, the draw's number, every kind of unit, storage */
static const Owned FOR_DRAWS[] = {
    {"draws vertex", 0, R"glsl(#version 450
#extension GL_ARB_shader_draw_parameters : enable
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec4 a_list[3];
layout(location = 5) in ivec4 a_signed;
layout(location = 6) in uvec4 a_unsigned;
layout(location = 7) in vec2 a_pair;
layout(std140, binding = 1) uniform One { mat4 one; vec4 more[4]; };
layout(std140, binding = 4) uniform Two { vec4 two; };
uniform vec4 g_move; uniform float g_scale[5];
void main(){ gl_Position = one * a_position * g_scale[2] + a_list[1] * float(a_signed.x + int(a_unsigned.y)) + vec4(a_pair, 0.0, float(gl_DrawIDARB)) + g_move + two + more[2] + a_list[2] + a_list[0]; }
)glsl"},
    {"small vertex", 0, R"glsl(#version 450
layout(location = 0) in vec4 a_position;
layout(location = 2) in vec4 a_color;
uniform vec4 g_move;
void main(){ gl_Position = a_position + a_color + g_move; gl_ClipDistance[0] = 1.0; }
)glsl"},
    {"draws without inputs", 0, R"glsl(#version 450
void main(){ gl_Position = vec4(float(gl_VertexID & 1), float(gl_VertexID >> 1), 0.0, 1.0); }
)glsl"},
    {"units fragment", 4, R"glsl(#version 450
layout(binding = 0) uniform sampler2D g_color;
layout(binding = 1) uniform sampler2DArrayShadow g_shadow;
layout(binding = 2) uniform samplerCube g_cube;
layout(binding = 3) uniform sampler2D g_two[2];
layout(binding = 5) uniform usampler2D g_whole;
layout(binding = 6) uniform samplerBuffer g_texels;
layout(binding = 7) uniform isamplerBuffer g_numbers;
layout(std140, binding = 2) uniform Shade { vec4 shade; };
uniform vec4 g_tint;
layout(location = 0) out vec4 o; layout(location = 1) out vec4 o1;
void main(){ o = texture(g_color, vec2(0.5)) + texture(g_cube, vec3(1.0)) + texture(g_two[1], vec2(0.1)) + vec4(texture(g_whole, vec2(0.1))) + texelFetch(g_texels, 2) + vec4(texelFetch(g_numbers, 1)) + shade;
 o1 = g_tint * texture(g_shadow, vec4(0.5)); }
)glsl"},
    {"storage fragment", 4, R"glsl(#version 450
layout(std430, binding = 1) buffer Out { vec4 kept[]; };
layout(std430, binding = 3) readonly buffer In { vec4 given[]; };
layout(binding = 0) uniform sampler2D g_color;
layout(location = 0) out vec4 o;
void main(){ kept[1] = given[2]; o = given[0] + texture(g_color, vec2(0.0)); }
)glsl"},
    {"plain color", 4, R"glsl(#version 450
uniform vec4 g_tint; layout(location = 0) out vec4 o;
void main(){ o = g_tint; }
)glsl"},
    {"images compute", 5, R"glsl(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0, rgba8) uniform writeonly image2D g_out;
layout(binding = 1, r32f) uniform image2D g_both;
layout(binding = 0) uniform sampler2D g_color;
layout(std430, binding = 2) buffer Sum { uint sum[]; };
layout(std140, binding = 6) uniform How { vec4 how; };
uniform vec4 g_tint;
void main(){ imageStore(g_out, ivec2(gl_GlobalInvocationID.xy), texture(g_color, vec2(0.5)) * how + g_tint); imageStore(g_both, ivec2(0), imageLoad(g_both, ivec2(1))); sum[gl_LocalInvocationIndex] = 1u; }
)glsl"},
};
struct Source { std::string name; int stage; std::string text; };
static std::vector<Source> pool;
static const U SHADER_TYPES[] = {0x8B31, 0x8E88, 0x8E87, 0x8DD9, 0x8B30, 0x91B9};
static const char *const PAIRS[][2] = {{"draws vertex", "units fragment"}, {"draws vertex", "plain color"}, {"small vertex", "storage fragment"}, {"small vertex", "units fragment"}, {"draws without inputs", "plain color"}, {"draws vertex", "storage fragment"},
    {"plain vertex", "plain fragment"}, {"vertex with a sampler", "fragment without inputs"}, {"vertex with storage", "units fragment"}, {"small vertex", "handles"}, {"lit vertex", "lit fragment"}, {"texcoord vertex", "texcoord fragment"}, {"images compute", nullptr}, {"compute", nullptr}, {"draws vertex", "plain color"}};

/* what was reached, both versions together */
static N asked, unaddressed, commands, refused, not_there, drawn_seen, dispatched, presents, linked, not_linked, buffers_made, buffers_gone, sets_made, copies_made, uploads, pipelines, bindless, files_read, blits, clears, image_clears, depth_copies, image_copies, begun, counted, waited, statuses, restarts, none_seen, timed_seeds, censuses, dumps, skipped;
struct NoWindow : VkWindow {
    bool create(U, U, const char *) override { return true; } void client_size(U *a, U *b) override { *a = *b = 0; } bool minimized() override { return true; } bool close_requested() override { return false; }
    U pump(U) override { return 0; } fgo_status set_pointer_sink(fgo_pointer_sink, void *) override { return FGO_OK; } fgo_status set_input_sink(fgo_host_input_sink, void *) override { return FGO_OK; }
    fgo_status activate() override { return FGO_OK; } void place_scaled(U, U, bool) override {} fgo_status post_key(U, int) override { return FGO_OK; } void instance_extensions(std::vector<const char *> &) override {}
    VkResult create_surface(VkInstance, PFN_vkGetInstanceProcAddr, VkSurfaceKHR *) override { return VK_ERROR_UNKNOWN; } const char *name() const override { return "none"; } };
static N format_seed;
static VKAPI_ATTR void VKAPI_CALL f_FormatFeatures(VkPhysicalDevice, VkFormat f, VkFormatProperties *out) { say("FormatProperties", f); const N key[2] = {format_seed, (N)f}; const N h = hash(key, sizeof key) >> 11; *out = {}; out->optimalTilingFeatures = stage_game && h % 9 == 0 ? ~(U)VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT : ~0u; out->linearTilingFeatures = 0;
    const bool scaled = f == VK_FORMAT_R8G8B8A8_USCALED || f == VK_FORMAT_R8G8B8A8_SSCALED || f == VK_FORMAT_R16G16B16A16_USCALED || f == VK_FORMAT_R16G16B16A16_SSCALED || f == VK_FORMAT_R16G16_USCALED || f == VK_FORMAT_R16G16_SSCALED || f == VK_FORMAT_A2B10G10R10_USCALED_PACK32 || f == VK_FORMAT_A2B10G10R10_SSCALED_PACK32;
    out->bufferFeatures = (scaled ? h % 2 : h % 20 != 0) ? ~0u : 0; }
/* a driver's saved pipelines: 0 this one's, 1 of another vendor, 2 cut short, 3 of another build */
static std::string saved_pipelines(int kind) { const uint32_t head[8] = {32, 1, kind == 1 ? 0x10DEu : 0x1002u, 0x163F, 0x01020304, 0x05060708, 0x090A0B0C, kind == 3 ? 1u : 0x0D0E0F10u}; return std::string((const char *)head, kind == 2 ? 20 : 32) + (kind == 2 ? "" : "pipelines"); }
static bool choosy; /* the driver takes no saved pipelines */
static VKAPI_ATTR VkResult VKAPI_CALL f_CreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo *i, const VkAllocationCallbacks *, VkPipelineCache *out) { say("CreatePipelineCache", i->sType, i->pNext, i->flags, i->initialDataSize, i->pInitialData != nullptr); if (choosy && i->initialDataSize) { *out = VK_NULL_HANDLE; return VK_ERROR_INITIALIZATION_FAILED; } return create(out, "CreatePipelineCache"); }
static VKAPI_ATTR void VKAPI_CALL f_DestroyPipelineCache(VkDevice, VkPipelineCache c, const VkAllocationCallbacks *) { gone("DestroyPipelineCache", id(c)); }
static VKAPI_ATTR VkResult VKAPI_CALL f_GetPipelineCacheData(VkDevice, VkPipelineCache c, size_t *n, void *out) { say("GetPipelineCacheData", c, out != nullptr); const std::string all = saved_pipelines(0) + std::to_string(creations); if (out) memcpy(out, all.data(), std::min(*n, all.size())); *n = all.size(); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL f_ResetDescriptorPool(VkDevice, VkDescriptorPool p, VkDescriptorPoolResetFlags f) { say("ResetDescriptorPool", p, f); return VK_SUCCESS; }

/* ---- a device of the core over one version */
struct Paper { Device d; const StreamSide *s = nullptr; void *e = nullptr; NoWindow window; };
static Paper *P(void *p) { return (Paper *)p; }
static Buffer *BUF(void *b) { return (Buffer *)b; }
static const fgo_status OK = FGO_OK, NOT_HERE = FGO_UNAVAILABLE, BROKEN = FGO_DRIVER_ERROR;
static fgo_semantic_ops operations() {
    fgo_semantic_ops o{}; o.owner_thread = [](void *) { return 1; }; o.yield_thread = [](void *) {};
    o.texture = [](void *, const fgo_texture_desc *, void **) { return NOT_HERE; }; o.sampler = [](void *, const fgo_sampler_desc *, void **) { return NOT_HERE; };
    o.delete_resource = [](void *p, U kind, void *b) { if (kind != FGO_KIND_BUFFER) return; Paper *t = P(p); ++t->d.buffer_epoch; ++buffers_gone; t->s->defer(&t->d, [t, b] { t->d.fn.DestroyBuffer(t->d.device, BUF(b)->handle, nullptr); vk_free(&t->d, BUF(b)->mem); delete BUF(b); }); };
    o.upload = [](void *, U, const uint8_t *, N, const uint8_t *, N) { return OK; }; o.submit = [](void *, const fgo_frame_packet *) { return OK; }; o.poll = [](void *, U, U *r) { *r = FGO_POLL_READY; return OK; };
    o.capture = [](void *, U, uint8_t *, N) { return NOT_HERE; }; o.wait_idle = [](void *) { return OK; }; o.destroy = [](void *) {};
    o.surface_info = [](void *, fgo_surface_info *) { return NOT_HERE; }; o.surface_pump = [](void *, fgo_surface_info *) { return NOT_HERE; };
    o.buffer = [](void *p, const fgo_buffer_desc *i, void **out) { auto *b = new Buffer(); const U s = P(p)->s->buffer_create(&P(p)->d, i->bytes, i->cpu_visible != 0, b); if (s) delete b; else *out = b; return (fgo_status)s; };
    o.buffer_map = [](void *, void *b, N at, N, void **out) { if (!BUF(b)->host_visible) return NOT_HERE; *out = (uint8_t *)BUF(b)->mem.mapped + at; return OK; };
    o.buffer_read = [](void *p, void *b, N at, void *out, N n) { return (fgo_status)P(p)->s->buffer_read(&P(p)->d, b, at, out, n); }; o.buffer_write = [](void *p, void *b, N at, const void *in, N n) { return (fgo_status)P(p)->s->buffer_write(&P(p)->d, b, at, in, n); };
    o.buffer_flush = [](void *, void *, N, N) { return OK; }; o.buffer_address = [](void *p, void *b, N *out) { *out = P(p)->s->buffer_address(&P(p)->d, b); return *out ? OK : BROKEN; }; o.buffer_resident = [](void *, void *, U) { return OK; };
    o.buffer_copy = [](void *p, void *a, N x, void *b, N y, N n) { return (fgo_status)P(p)->s->buffer_copy(&P(p)->d, a, x, b, y, n); };
    o.stream_open = [](void *p, fgo_device *dev, const char *, const char *where, fgo_stream_ops *ops, void **self) {
        Paper *t = P(p); t->e = t->s->open(&t->d, dev, where); if (!t->e) return BROKEN; t->d.stream = (GLExec *)t->e; *self = t; *ops = {};
        ops->call = [](void *q, const char *n, const fgo_stream_args *a, N *r) { return (fgo_status)P(q)->s->call(P(q)->e, n, a, r); }; ops->present = [](void *q) { return (fgo_status)P(q)->s->present(P(q)->e); };
        ops->stats = [](void *q, fgo_stream_stats *o) { P(q)->s->stats(P(q)->e, o); return OK; }; ops->completed = [](void *q, N *n) { *n = P(q)->s->completed(P(q)->e); return OK; };
        ops->close = [](void *q) { P(q)->s->close(P(q)->e); P(q)->d.stream = nullptr; return OK; }; return OK; };
    return o;
}

/* how long each command took, in the processor's ticks: the shortest of the times it was played, so that what else the computer does
 * hardly counts */
namespace fgovk { extern uint64_t vk_draw_stage_ticks[6]; } namespace fgovk_cxx { extern uint64_t vk_draw_stage_ticks[6]; }
static std::vector<N> *ticks; static size_t tick_at; static std::vector<std::string> tick_names;

/* ---- a game on paper */
static float real() { return pick<float>({0, 1, -1, 0.5f, 100, 1e-3f, 3}) * (one_in(3) ? 1 + (float)below(50) : 1); }
struct Game {
    Paper &p; fgo_device *dev; fgo_stream *stream = nullptr; U failures = 0;
    struct Mine { fgo_id id; N bytes, address; bool cpu; }; std::vector<Mine> buffers; std::vector<U> textures, targets, texel_textures, samplers, programs, framebuffers, queries; std::vector<N> handles, syncs; std::vector<uint8_t> data;
    U unified = 0;
    Game(Paper &a, fgo_device *b) : p(a), dev(b), data(300000) {}
    N call(const char *name, std::initializer_list<N> i = {}, std::initializer_list<float> x = {}) {
        fgo_stream_args a{}; size_t k = 0; for (N v : i) a.i[k++] = v; k = 0; for (float v : x) { U b; memcpy(&b, &v, 4); a.x[k++] = b; }
        const N before = p.d.barriers; N r = 0x5A; const N since = ticks ? __rdtsc() : 0; const fgo_status s = fgo_stream_call(stream, name, &a, &r); ++commands;
        if (ticks) { const N took = __rdtsc() - since; if (tick_at == ticks->size()) ticks->push_back(took); else (*ticks)[tick_at] = std::min((*ticks)[tick_at], took); if (tick_at == tick_names.size()) tick_names.push_back(s ? std::string(name) + " (refused)" : name); ++tick_at; } put("%s: %u %llx\n", name, s, (unsigned long long)(strcmp(name, "glGetString") ? r : !!r)); refused += s == FGO_UNAVAILABLE; failures += s && s != FGO_UNAVAILABLE; (void)before; return r; }
    static N at(const void *q) { return (N)(uintptr_t)q; }
    Mine &buffer() { return buffers[below((U)buffers.size())]; }
    Mine &addressed() { for (int k = 0; k < 100; ++k) if (Mine &m = buffer(); m.address) return m; return buffer(); }
    U texture() { return one_in(40) ? 0 : textures[below((U)textures.size())]; }
    void fill(size_t n) { for (size_t k = 0; k < n; ++k) data[k] = (uint8_t)rnd(); }
    void make_buffer() {
        const fgo_buffer_desc i{(N)(one_in(3) ? 300 + below(3000) : 20000 + below(200000)), 63, one_in(2) ? 1u : 0u}; fgo_id n = 0; const fgo_status s = fgo_buffer_create(dev, &i, &n); put("buffer %u\n", s); if (s) return; ++buffers_made;
        if (one_in(3) && std::count_if(buffers.begin(), buffers.end(), [](const Mine &m) { return m.address != 0; }) >= 4) { buffers.push_back({n, i.bytes, 0, i.cpu_visible != 0}); ++unaddressed; return; } /* known by its name only */
        fgo_buffer_address_info a{}; const fgo_status t = fgo_buffer_address(dev, n, &a); put("address %u %llx\n", t, (unsigned long long)a.address); put("resident %u\n", fgo_buffer_set_resident(dev, n, 3)); fill((size_t)std::min<N>(i.bytes, 2000)); put("write %u\n", fgo_buffer_write(dev, n, 0, data.data(), std::min<N>(i.bytes, 2000)));
        buffers.push_back({n, i.bytes, a.address, i.cpu_visible != 0}); }
    N place(const Mine &b, U step) { const N most = b.bytes / step; return one_in(60) ? b.bytes : one_in(3) ? 0 : (rnd() % most) * step; }
    U make_texture(U target, U format, U w, U h, U depth, U levels) { U n = 0; call("glCreateTextures", {target, 1, at(&n)}); if (depth) call("glTextureStorage3D", {n, levels, format, w, h, depth}); else call("glTextureStorage2D", {n, levels, format, w, h}); return n; }
    void parameters(const char *name, U n) { call(name, {n, 0x2801, pick<U>({0x2600, 0x2601, 0x2703})}); call(name, {n, 0x2800, pick<U>({0x2600, 0x2601})}); call(name, {n, 0x2802, pick<U>({0x2901, 0x812F, 0x812D})}); if (one_in(3)) { call(name, {n, 0x884C, 0x884E}); call(name, {n, 0x884D, pick<U>({0x203, 0x206})}); } }
    U make_program() {
        const N n = call("glCreateProgram"); const U which = below(24); const auto put_in = [&](const Source &x) { const N s = call("glCreateShader", {SHADER_TYPES[x.stage]}); const char *text = x.text.c_str(); call("glShaderSource", {s, 1, at(&text), 0}); call("glCompileShader", {s}); call("glAttachShader", {n, s}); if (one_in(2)) call("glDeleteShader", {s}); };
        const auto named = [&](const char *w) { for (auto &x : pool) if (x.name == w) return put_in(x); };
        if (which < std::size(PAIRS)) for (const char *w : PAIRS[which]) { if (w) named(w); }
        else if (which < 21) { named(pick<const char *>({"draws vertex", "small vertex", "draws without inputs"})); named(pick<const char *>({"plain color", "units fragment", "storage fragment"})); }
        else if (which == 21) { named("plain vertex"); named("control"); named("evaluation"); named("fragment without inputs"); }
        else for (int k = 0; k < 2; ++k) put_in(pool[below((U)pool.size())]);
        call("glLinkProgram", {n}); int32_t ok = 0; call("glGetProgramiv", {n, 0x8B82, at(&ok)}); put("linked %d\n", ok); ++(ok ? linked : not_linked); if (one_in(2)) call("glUseProgram", {n}); return (U)n; }
    void uniforms() {
        if (programs.empty()) return; int32_t now = 0; call("glGetIntegerv", {0x8B8D, at(&now)}); if (!now) return;
        for (const char *n : {"g_move", "g_tint", "g_scale", "g_shared", "g_list", "g_rows", "g_matrix"}) if (one_in(2)) { const int32_t l = (int32_t)call("glGetUniformLocation", {(N)now, at(n)}); if (l < 0) continue; float v[20]; for (float &x : v) x = real(); const bool one = !strcmp(n, "g_scale") || !strcmp(n, "g_list");
            call(one ? "glUniform1fv" : "glUniform4fv", {(N)l, one ? 5u : 1u, at(v)}); } }
    void attribute() {
        const U i = below(11), b = one_in(3) ? below(15) : i; static const U TYPES[] = {0x1406, 0x1406, 0x1406, 0x140B, 0x1401, 0x1400, 0x1403, 0x1402, 0x1405, 0x1404, 0x8D9F, 0x8368, 0x8C3B, 0x1234}; const U size = 1 + below(4), type = one_in(4) ? pick(TYPES) : 0x1406, whole = one_in(2);
        if (one_in(3)) call("glVertexAttribFormat", {i, size, type, whole, 4 * below(9)}); else if (one_in(2)) call("glVertexAttribFormatNV", {i, size, type, whole, 16 * below(5)}); else if (one_in(2)) { call("glBindBuffer", {0x8892, buffer().id}); call("glVertexAttribIPointer", {i, size, pick<U>({0x1405, 0x1404, 0x1401, 0x1402}), 16, 4 * below(9)}); }
        else { call("glVertexArrayAttribFormat", {0, i, size, type, whole, 4 * below(9)}); }
        call("glVertexAttribBinding", {i, b}); call(one_in(5) ? "glDisableVertexArrayAttrib" : "glEnableVertexArrayAttrib", {0, i}); if (one_in(6)) call("glVertexBindingDivisor", {b, below(2)}); }
    void good_attributes() { for (U i = 0; i < 11; ++i) { if (i == 5 || i == 6 || i == 8 || i == 9) { call("glBindBuffer", {0x8892, buffer().id}); call("glVertexAttribIPointer", {i, 4, i == 5 || i == 9 ? 0x1404u : 0x1405u, 16, 0}); } else call("glVertexAttribFormatNV", {i, 4, 0x1406, 0, 16}); call("glVertexAttribBinding", {i, i}); call("glEnableVertexArrayAttrib", {0, i}); } }
    void vertex_buffer(U b) { Mine &m = buffer(); const N o = place(m, 4); call("glBindVertexBuffer", {b, m.id, o, pick<U>({0, 12, 16, 32, 64})}); Mine &n = addressed(); const N a = place(n, 4); call("glBufferAddressRangeNV", {0x8F20, b, one_in(80) ? 0 : n.address + a, one_in(30) ? n.bytes : n.bytes - a}); }
    void element_buffer() { Mine &m = buffer(); call("glBindBuffer", {0x8893, one_in(60) ? 0 : m.id}); Mine &n = addressed(); const N a = place(n, 4); call("glBufferAddressRangeNV", {0x8F29, 0, n.address + a, n.bytes - a}); }
    void blocks() {
        if (one_in(2)) { const U b = below(8); Mine &m = buffer(); const N o = place(m, one_in(4) ? 16 : 256); if (one_in(6)) call("glBindBufferBase", {0x8A11, b, one_in(4) ? 0 : m.id}); else call("glBindBufferRange", {0x8A11, b, m.id, o, one_in(4) ? 0 : 16 * (1 + below(40))}); }
        else if (one_in(2)) { const U b = below(8); Mine &m = addressed(); const N o = place(m, one_in(5) ? 16 : 256); call("glBufferAddressRangeNV", {0x936F, b, one_in(12) ? 0 : m.address + o, std::min<N>(m.bytes - o, 848)}); }
        else { const U b = below(10); Mine &m = buffer(); const N o = place(m, one_in(25) ? 4 : 256); if (one_in(4)) call("glBindBufferBase", {0x90D2, b, one_in(3) ? 0 : m.id}); else call("glBindBufferRange", {0x90D2, b, m.id, o, one_in(3) ? 0 : 64 * (1 + below(9))}); } }
    void units() {
        switch (below(7)) {
        case 0: case 1: { const U n = texture(); U k = 0; for (; k < textures.size() && textures[k] != n; ++k) {} call("glBindMultiTextureEXT", {0x84C0 + below(9), targets.empty() ? 0x0DE1 : targets[k < targets.size() ? k : 0], n}); break; }
        case 2: { const U list[3] = {texture(), texture(), texture()}; call("glBindTextures", {below(8), 3, at(list)}); break; }
        case 3: call("glBindSampler", {below(9), one_in(3) ? 0 : samplers[below((U)samplers.size())]}); break;
        case 4: { const U n = texture(); if (n) parameters("glTextureParameteri", n); break; }
        case 5: { const U unit = below(3); call("glBindImageTexture", {unit, one_in(20) ? 0 : images()[below(2)], 0, one_in(2), 0, 0x88BA, unit == 1 ? 0x822Eu : one_in(3) ? 0u : 0x8058u}); break; }
        case 6: call("glBindMultiTextureEXT", {0x84C0 + pick<U>({6, 7}), 0x8C2A, texel_textures[below((U)texel_textures.size())]}); } }
    U *images() { return textures.data(); }
    void state() {
        static const U CAPS[] = {0x0BE2, 0x0B71, 0x0B44, 0x0C11, 0x0B90, 0x8D69, 0x8F9D, 0x8C89, 0x809E, 0x864F, 0x8890, 0x3000, 0x0BD0, 0x8037, 0x9999};
        static const U FACTORS[] = {0, 1, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307, 0x8001, 0x8003}; static const U OPS[] = {0x1E00, 0, 0x1E01, 0x1E02, 0x1E03, 0x150A, 0x8507, 0x8508}; const auto where = [] { return pick<U>({0x404, 0x405, 0x408}); };
        switch (below(24)) {
        case 0: case 1: case 2: case 3: case 4: call(one_in(2) ? "glEnable" : "glDisable", {CAPS[one_in(4) ? below((U)std::size(CAPS)) : below(5)]}); break;
        case 5: call(one_in(2) ? "glEnablei" : "glDisablei", {0x0BE2, below(8)}); break;
        case 6: case 7: { const bool odd = one_in(9); call("glViewport", {odd ? (N)-5 : below(9), below(9), odd ? 0 : 320 - below(20), 180 - below(20)}); break; }
        case 8: case 9: call("glScissor", {one_in(5) ? (N)-7 : below(100), below(100), below(400), one_in(9) ? 0 : below(300)}); break;
        case 10: call("glDepthFunc", {0x200 + below(9)}); break;
        case 11: call("glDepthMask", {below(2)}); break;
        case 12: call("glColorMask", {below(2), 1, below(2), 1}); break;
        case 13: call("glColorMaski", {below(8), below(2), 1, 1, below(2)}); break;
        case 14: call("glBlendFuncSeparate", {pick(FACTORS), pick(FACTORS), pick(FACTORS), pick(FACTORS)}); break;
        case 15: call("glBlendEquationSeparate", {0x8006 + below(3), pick<U>({0x8006, 0x800A, 0x800B})}); break;
        case 16: call("glStencilFuncSeparate", {where(), 0x200 + below(8), below(300), below(300)}); break;
        case 17: call("glStencilOpSeparate", {where(), pick(OPS), pick(OPS), pick(OPS)}); break;
        case 18: call("glStencilMaskSeparate", {where(), below(300)}); break;
        case 19: call("glCullFace", {where()}); call("glFrontFace", {0x900 + below(2)}); break;
        case 20: call("glPolygonMode", {0x408, one_in(3) ? 0x1B01u : 0x1B02u}); break;
        case 21: call("glLineWidth", {}, {1 + (float)below(3)}); break;
        case 22: call("glClipControl", {0x8CA1, pick<U>({0x935E, 0x935F})}); break;
        case 23: { double lo = 0.25 * below(3), hi = 1; fgo_stream_args a{}; memcpy(&a.x[0], &lo, 8); memcpy(&a.x[1], &hi, 8); N r = 0; put("bounds %u\n", fgo_stream_call(stream, "glDepthBoundsEXT", &a, &r)); } } }
    U mode() { return one_in(150) ? 0x77 : one_in(4) ? pick<U>({0, 1, 3, 4, 5, 6, 10, 11, 12, 13, 14}) : pick<U>({4, 4, 5}); }
    void draw() {
        const U type = one_in(90) ? 0x1234 : pick<U>({0x1403, 0x1403, 0x1405, 0x1401}), size = type == 0x1405 ? 4 : type == 0x1403 ? 2 : 1, n = one_in(50) ? 0 : 3 * (1 + below(200)), many_ = one_in(3) ? below(5) : 1; const N at_ = one_in(90) ? 1 : size * below(500); const int32_t base = (int32_t)below(100) - 50;
        const int32_t counts[4] = {(int32_t)n, 6, one_in(3) ? 0 : 30, 9}, bases[4] = {base, 0, 4, -9}, firsts[4] = {0, 3, 9, (int32_t)below(100)}; const N places[4] = {at_, 0, size * 12ull, one_in(40) ? 3ull : 64ull};
        switch (below(17)) {
        case 0: case 1: case 2: call("glDrawArrays", {mode(), below(50), n}); break;
        case 3: call("glDrawArraysInstanced", {mode(), below(50), n, many_}); break;
        case 4: case 5: case 6: call("glDrawElements", {mode(), n, type, at_}); break;
        case 7: call("glDrawElementsInstanced", {mode(), n, type, at_, many_}); break;
        case 8: call("glDrawElementsBaseVertex", {mode(), n, type, at_, (N)(int64_t)base}); break;
        case 9: call("glDrawElementsInstancedBaseVertex", {mode(), n, type, at_, many_, (N)(int64_t)base}); break;
        case 10: call("glDrawRangeElements", {mode(), 0, 99, n, type, at_}); break;
        case 11: call("glMultiDrawElementsBaseVertex", {mode(), one_in(60) ? 0 : at(counts), type, at(places), below(5), one_in(6) ? 0 : at(bases)}); break;
        case 12: call("glMultiDrawElements", {mode(), at(counts), type, at(places), below(5)}); break;
        case 13: call("glMultiDrawArrays", {mode(), at(firsts), one_in(60) ? 0 : at(counts), below(5)}); break;
        case 14: case 15: { const bool elements = one_in(3) ? false : true; const U vb = below(4), head = elements ? 24 : 16, ptr = 24, stride = head + ptr * (vb + (elements ? 1 : 0)) + (one_in(3) ? 8 : 0), times = below(4); std::vector<uint8_t> c(stride * 4 + 64);
            for (U k = 0; k < 4; ++k) { uint8_t *q = c.data() + k * stride; const U words[5] = {n, one_in(6) ? 0 : 1 + below(3), 3 * below(9), elements ? (U)base : below(4), below(4)}; memcpy(q, words, elements ? 20 : 16); q += head;
                for (U v = 0; v < vb + (elements ? 1 : 0); ++v, q += ptr) { Mine &m = addressed(); const N o = place(m, 4); const U index = one_in(4) ? below(15) : v; const N address = one_in(150) ? 5 : m.address + o, length = m.bytes - o; memcpy(q, &index, 4); memcpy(q + 8, &address, 8); memcpy(q + 16, &length, 8); } }
            const U s = stride == head + ptr * (vb + (elements ? 1 : 0)) && one_in(2) ? 0 : stride; ++bindless; if (one_in(50)) call("glBindBuffer", {0x8F3F, buffer().id});
            if (elements) call("glMultiDrawElementsIndirectBindlessNV", {mode(), type, one_in(80) ? 0 : at(c.data()), times, s, vb}); else call("glMultiDrawArraysIndirectBindlessNV", {mode(), one_in(80) ? 0 : at(c.data()), times, s, vb}); call("glBindBuffer", {0x8F3F, 0}); break; }
        case 16: if (one_in(3) || programs.empty()) call("glDispatchCompute", {1 + below(9), 1 + below(9), 1}); else { for (U k = 0; k < 4; ++k) { int32_t now = 0; call("glGetIntegerv", {0x8B8D, at(&now)}); call("glUseProgram", {compute[below((U)compute.size())]}); call("glDispatchCompute", {1 + below(9), 1 + below(9), 1}); call("glUseProgram", {(N)now}); if (one_in(2)) break; } } } }
    std::vector<U> compute;
    void passes() {
        const float c[4] = {real(), real(), 0, 1}; const int32_t w[4] = {1, 2, 3, 4};
        switch (below(15)) {
        case 0: case 1: case 2: case 3: call("glBindFramebuffer", {pick<U>({0x8D40, 0x8CA9, 0x8CA8, 0x8D40}), one_in(4) ? 0 : framebuffers[below((U)framebuffers.size())]}); break;
        case 4: call("glClear", {pick<U>({0x4000, 0x100, 0x400, 0x4500})}); break;
        case 5: call("glClearBufferfv", {0x1800, below(3), at(c)}); break;
        case 6: call("glClearBufferfv", {0x1801, 0, at(c)}); break;
        case 7: call("glClearBufferiv", {0x1802, 0, at(w)}); break;
        case 8: call("glBlitFramebuffer", {0, 0, 64, 64, below(20), 0, 64 + below(2) * 64, 64, pick<U>({0x4000, 0x4000, 0x100}), 0x2600}); break;
        case 9: { const U n = framebuffers[below((U)framebuffers.size())], b[2] = {0x8CE0, one_in(2) ? 0u : 0x8CE1u}; call("glNamedFramebufferDrawBuffers", {n, 1 + below(2), at(b)}); break; }
        case 10: call("glNamedFramebufferTexture", {framebuffers[below((U)framebuffers.size())], 0x8CE0 + below(2), one_in(6) ? 0 : images()[pick<U>({0, 2, 3})], 0}); break;
        case 11: { const U a = images()[0], b = images()[2]; call("glCopyImageSubData", {a, 0x0DE1, 0, 0, 0, 0, b, 0x0DE1, 0, 0, 0, 0, 16, 16, 1}); break; }
        case 12: call(one_in(2) ? "glTextureBarrierNV" : "glMemoryBarrier", {0xFFFFFFFF}); break;
        case 13: call("glClearColor", {}, {c[0], c[1], c[2], c[3]}); break;
        case 14: { const U n = images()[pick<U>({0, 2, 4})]; fill(4 * 16 * 16); call("glTextureSubImage2D", {n, 0, below(8), below(8), 16, 16, 0x1908, 0x1401, at(data.data())}); if (one_in(4)) call("glGenerateTextureMipmap", {n}); } } }
    /* what the game does less often with framebuffers, on images of all kinds, and what no game should do */
    std::vector<U> all_images, more_framebuffers;
    U image() { return one_in(25) ? pick<U>({0, 99999}) : one_in(3) ? textures[below((U)textures.size())] : all_images[below((U)all_images.size())]; }
    U framebuffer() { return one_in(25) ? 99999 : one_in(8) ? 0 : one_in(3) ? framebuffers[below((U)framebuffers.size())] : more_framebuffers[below((U)more_framebuffers.size())]; }
    U more_framebuffer() { return one_in(25) ? 99999 : more_framebuffers[below((U)more_framebuffers.size())]; }
    static U point() { return pick<U>({0x8CE0, 0x8CE0, 0x8CE1, 0x8CE2, 0x8CE7, 0x8D00, 0x8D00, 0x8D20, 0x821A, 0x821A, one_in(9) ? 0x8CE8u : 0x8CE0u}); }
    void attach() { const U f = more_framebuffer(), p_ = point(), t = one_in(8) ? 0 : image(), level = below(3); if (one_in(2)) call("glNamedFramebufferTexture", {f, p_, t, level}); else call("glNamedFramebufferTextureLayer", {f, p_, t, level, below(4)}); }
    void more_images() {
        const auto view = [&](U target, U of, U format, U level, U levels, U layer, U layers) { U n = 0; call("glGenTextures", {1, at(&n)}); call("glTextureView", {n, target, of, format, level, levels, layer, layers}); return n; };
        const U array = make_texture(0x8C1A, 0x8058, 64, 64, 4, 3), depths = make_texture(0x8C1A, 0x88F0, 64, 64, 4, 1); U bare = 0; call("glCreateTextures", {0x0DE1, 1, at(&bare)});
        all_images = {array, depths, make_texture(0x0DE1, 0x81A5, 64, 64, 0, 1), make_texture(0x0DE1, 0x8CAD, 64, 64, 0, 1), make_texture(0x0DE1, 0x8CAC, 64, 64, 0, 1), bare, view(0x0DE1, array, 0x8058, 1, 1, 3, 1), view(0x8C1A, array, 0x8058, 0, 2, 1, 2), view(0x0DE1, depths, 0x88F0, 0, 1, 2, 1), view(0x0DE1, textures[4], 0x8058, 2, 2, 0, 1)};
        for (U format : {0x8C3A, 0x8059, 0x8814, 0x822F, 0x8229, 0x822B, 0x8C43, 0x822D, 0x822C, 0x822E}) all_images.push_back(make_texture(0x0DE1, format, 64, 64, 0, 1));
        for (int k = 0; k < 5; ++k) { U f = 0; call("glCreateFramebuffers", {1, at(&f)}); more_framebuffers.push_back(f); }
        const U *f = more_framebuffers.data(); call("glNamedFramebufferTexture", {f[0], 0x8CE0, all_images[7], 1}); call("glNamedFramebufferTexture", {f[1], 0x821A, all_images[8], 0}); call("glNamedFramebufferTexture", {f[2], 0x821A, all_images[3], 0}); call("glNamedFramebufferTextureLayer", {f[3], 0x8CE0, array, 0, 2}); call("glNamedFramebufferTexture", {f[3], 0x8D00, all_images[4], 0}); }
    void more_passes() {
        const float c[4] = {real(), one_in(9) ? NAN : real(), 0.25f, 1}; const int32_t w[4] = {(int32_t)rnd(), 2, 3, 4}; const N value = one_in(40) ? 0 : at(c), whole = one_in(40) ? 0 : at(w); U drawn = 0; call("glGetIntegerv", {0x8CA6, at(&drawn)});
        switch (below(23)) {
        case 22: { const U n = image(); const N h = call("glGetTextureHandleARB", {n}); call(one_in(6) ? "glMakeTextureHandleNonResidentARB" : "glMakeTextureHandleResidentARB", {one_in(20) ? 9999 : h}); break; }
        case 0: call("glClearNamedFramebufferfv", {framebuffer(), pick<U>({0x1800, 0x1800, 0x1801, 0x1802}), one_in(8) ? (N)-1 : below(3), value}); break;
        case 1: call("glClearNamedFramebufferfi", {framebuffer(), one_in(12) ? 0x1801u : 0x84F9u, 0, 0, below(300)}, {0, 0, 0, c[1]}); break;
        case 2: call("glClearBufferuiv", {one_in(12) ? 0x1801u : 0x1800u, below(3), whole}); break;
        case 3: call("glClearBufferiv", {pick<U>({0x1800, 0x1802, 0x1801}), below(3), whole}); break;
        case 4: call("glClearBufferfi", {one_in(12) ? 0x1801u : 0x84F9u, 0, 0, below(300)}, {0, 0, c[1]}); break;
        case 5: case 6: call("glEnable", {0x0C11}); call("glScissor", {one_in(3) ? (N)-9 : below(90), below(90), below(100), below(100)}); call("glClear", {pick<U>({0x4000, 0x4500, 0x100})}); if (one_in(2)) call("glDisable", {0x0C11}); break;
        case 7: call("glColorMaski", {below(3), below(2), 0, 0, below(2)}); call("glStencilMaskSeparate", {0x0408, pick<U>({0, 255, 15})}); call("glClear", {0x4500}); call("glColorMask", {1, 1, 1, 1}); call("glStencilMaskSeparate", {0x0408, 255}); break;
        case 8: case 9: { const U type = pick<U>({0x1406, 0x1401, 0x1405, 0x1404, one_in(5) ? 0x140Bu : 0x1406u}); call("glClearTexImage", {image(), below(2), pick<U>({0x1903, 0x8227, 0x1907, 0x1908, 0x8D94, 0x8228, 0x1902}), type, one_in(5) ? 0 : type == 0x1406 ? at(c) : at(w)}); break; }
        case 10: { const U k = below((U)more_framebuffers.size()); U n[2] = {more_framebuffers[k], 99999}; if (one_in(2)) call("glBindFramebuffer", {0x8D40, n[0]}); call("glIsFramebuffer", {n[0]}); if (one_in(9)) call("glDeleteFramebuffers", {2, 0}); call("glDeleteFramebuffers", {2, at(n)}); call("glIsFramebuffer", {n[0]}); call("glCreateFramebuffers", {1, at(n)}); more_framebuffers[k] = n[0]; for (int j = 0; j < 3; ++j) attach(); break; }
        case 11: call("glCheckNamedFramebufferStatus", {framebuffer(), 0x8D40}); ++statuses; break;
        case 12: { const U b[8] = {0x8CE0, pick<U>({0, 0x8CE1, 0x8CE2, 0x0405}), 0x8CE2, 0, 0, 0, 0, 0x8CE7}; call(one_in(2) ? "glDrawBuffers" : "glNamedFramebufferDrawBuffers", {one_in(2) ? 1 : below(10), at(b)}); break; }
        case 13: { const U b[8] = {0x8CE0, pick<U>({0, 0x8CE1, 0x8CE2, 0x0405}), 0x8CE2, 0, 0, 0, 0, 0x8CE7}; call("glNamedFramebufferDrawBuffers", {more_framebuffer(), one_in(20) ? (N)(U)-1 : below(10), one_in(20) ? 0 : at(b)}); break; }
        case 14: call("glReadBuffer", {pick<U>({0x8CE0, 0x8CE0, 0x8CE1, 0})}); break;
        case 15: { const U b[1] = {0x8CE0}; call("glInvalidateNamedFramebufferData", {framebuffer(), 1, at(b)}); break; }
        case 16: case 17: case 18: { const U from = framebuffer(), to = framebuffer(), s = one_in(4) ? 32 : 64, x = below(9); const bool flip = one_in(5), empty = one_in(9), both = flip && one_in(2); call("glBindFramebuffer", {0x8CA8, from}); call("glBindFramebuffer", {0x8CA9, to});
            call("glBlitFramebuffer", {x, flip ? (N)s : 0, x + s, flip ? 0u : s, 0, both ? s : 0u, empty ? 0u : both ? s : 64u, both ? 0u : 64u, pick<U>({0x4000, 0x100, 0x100, 0x500, 0x400, 0x4500, 0}), one_in(2) ? 0x2601u : 0x2600u}); break; }
        case 19: call("glCopyImageSubData", {image(), 0, below(2), below(8), 0, below(3), image(), 0, below(2), 0, below(8), below(3), 16, 8, 1 + below(2)}); break;
        case 20: attach(); break;
        case 21: { const U n = image(); if (one_in(3)) call("glTextureParameteri", {n, one_in(2) ? 0x813Cu : 0x813Du, below(3)}); call("glGenerateTextureMipmap", {n}); if (one_in(6)) call("glTextureStorage2D", {n, 1, 0x8058, 16, 16}); } }
        if (one_in(2)) call("glBindFramebuffer", {0x8D40, drawn}); }
    void more_timing() {
        const U q = one_in(12) ? 99999 : queries[below((U)queries.size())]; N out[2] = {7, 7};
        switch (below(8)) {
        case 0: case 1: call("glBeginQuery", {pick<U>({0x8914, 0x8C2F, 0x8D6A, one_in(4) ? 0x88BFu : 0x8C2Fu}), q}); if (one_in(4)) call("glBeginQuery", {0x8914, queries[0]}); draw(); if (one_in(6)) call("glQueryCounter", {q, 0x8E28}); if (one_in(6)) call("glDeleteQueries", {1, at(&q)}); if (one_in(3)) passes(); draw(); if (one_in(6)) call("glGetQueryObjectuiv", {q, 0x8866, at(out)}); call("glEndQuery", {0x8914}); break;
        case 2: call("glEndQuery", {0x8914}); break;
        case 3: case 4: call(one_in(2) ? "glGetQueryObjectiv" : "glGetQueryObjectuiv", {q, pick<U>({0x8866, 0x8867, 0x9194, one_in(4) ? 0x8865u : 0x8866u}), one_in(30) ? 0 : at(out)}); put("result %llx\n", (unsigned long long)out[0]); break;
        case 5: { const U k = below((U)queries.size()); U n[2] = {queries[k], 99999}; call("glIsQuery", {n[0]}); call("glDeleteQueries", {2, one_in(20) ? 0 : at(n)}); call("glIsQuery", {queries[k]}); call("glGenQueries", {1, at(n)}); queries[k] = n[0]; break; }
        case 6: call("glClientWaitSync", {one_in(2) || syncs.empty() ? 5 : syncs.back(), 1, one_in(2) ? 0u : 5u}); break;
        case 7: call("glFenceSync", {one_in(3) ? 0 : 0x9117u, 0}); if (one_in(3)) call("glQueryCounter", {q, 0x8914}); if (one_in(3)) call("glCreateFramebuffers", {1, 0}); if (one_in(3)) call("glGenQueries", {1, 0}); break; } }
    void timing() {
        switch (below(6)) {
        case 0: { const U q = queries[below((U)queries.size())]; if (one_in(2)) call("glQueryCounter", {q, 0x8E28}); else { call("glBeginQuery", {0x8914, q}); draw(); if (one_in(8)) draw(); call("glEndQuery", {0x8914}); } break; }
        case 1: { N out[2] = {}; call("glGetQueryObjectui64v", {queries[below((U)queries.size())], pick<U>({0x8866, 0x8867, 0x9194}), at(out)}); put("result %llx\n", (unsigned long long)out[0]); break; }
        case 2: { const N h = call("glFenceSync", {0x9117, 0}); if (h) syncs.push_back(h); break; }
        case 3: if (!syncs.empty()) call("glClientWaitSync", {syncs[below((U)syncs.size())], 1, one_in(2) ? 0u : 1000000u}); break;
        case 4: if (!syncs.empty() && one_in(2)) { call("glDeleteSync", {syncs.back()}); syncs.pop_back(); } break;
        case 5: if (one_in(12)) call("glFinish"); } }
    void every_image() { /* in a frame that may be dumped */
        U drawn = 0; call("glGetIntegerv", {0x8CA6, at(&drawn)}); call("glBindFramebuffer", {0x8D40, more_framebuffers[4]});
        for (U n : all_images) { call("glNamedFramebufferTexture", {more_framebuffers[4], 0x8CE0, n, 0}); for (int k = 0; k < 3; ++k) draw(); } call("glBindFramebuffer", {0x8D40, drawn}); }
    void questions() {
        int32_t out[4] = {-7, -7, -7, -7}; const U what = pick<U>({0x8A34, 0x90DF, 0x0D33, 0x8A30, 0x8872, 0x8B4D, 0x8869, 0x821B, 0x821C, 0x8CDF, 0x8824, 0x84FF, 0x8CA6, 0x8CAA, 0x8B8D, 0x0BA2, 0x9047, 0x9048, 0x9049, 0x904A, 0x904B, 0x0C01});
        call("glGetIntegerv", {what, one_in(30) ? 0 : at(out)}); many("integers", out, 4); ++asked;
        if (one_in(3)) { const N text = call("glGetString", {pick<U>({0x1F00, 0x1F01, 0x1F02, 0x8B8C, 0x1F03})}); put("string %s\n", text ? (const char *)(uintptr_t)text : "none"); }
        if (one_in(3)) { call("wglSwapIntervalEXT", {below(3)}); call("wglGetSwapIntervalEXT"); } if (one_in(2)) call("glGetError"); if (one_in(4)) call("glNobodyKnowsThis"); }
    void present() { signaled = std::max(signaled, p.d.serial - below((U)std::min<N>(p.d.serial, 4) + 1)); const fgo_status s = fgo_stream_present(stream); ++presents; put("present %u\n", s); fgo_stream_stats t; if (!fgo_stream_snapshot(stream, &t)) many("counters", (const N *)&t, sizeof t / 8);
        if (t.presents == 2 || t.presents == 8) every_image(); }
    void begin() {
        for (int k = 0; k < 9; ++k) make_buffer(); while (buffers.empty()) make_buffer();
        textures = {make_texture(0x0DE1, 0x8058, 64, 64, 0, 3), make_texture(0x0DE1, 0x822E, 64, 64, 0, 1), make_texture(0x0DE1, 0x881A, 64, 64, 0, 1), make_texture(0x0DE1, 0x8058, 128, 64, 0, 1), make_texture(0x0DE1, 0x8058, 32, 32, 0, 6),
            make_texture(0x8C1A, 0x8CAC, 64, 64, 4, 1), make_texture(0x8513, 0x8058, 32, 32, 0, 2), make_texture(0x0DE1, 0x8236, 16, 16, 0, 1), make_texture(0x0DE1, 0x8CAC, 64, 64, 0, 1), make_texture(0x0DE1, 0x88F0, 64, 64, 0, 1), make_texture(0x806F, 0x8058, 8, 8, 8, 1)};
        targets = {0x0DE1, 0x0DE1, 0x0DE1, 0x0DE1, 0x0DE1, 0x8C1A, 0x8513, 0x0DE1, 0x0DE1, 0x0DE1, 0x806F}; for (U k = 0; k < 9; ++k) call("glBindMultiTextureEXT", {0x84C0 + k, targets[k], textures[k]});
        for (int k = 0; k < 3; ++k) { U n = 0; call("glCreateTextures", {0x8C2A, 1, at(&n)}); call("glTextureBuffer", {n, k == 1 ? 0x8D82u : 0x8814u, buffer().id}); texel_textures.push_back(n); call("glBindMultiTextureEXT", {0x84C0 + 5 + (N)k, 0x8C2A, n}); }
        for (int k = 0; k < 3; ++k) { U n = 0; call("glGenSamplers", {1, at(&n)}); parameters("glSamplerParameteri", n); samplers.push_back(n); }
        call("glBindImageTexture", {0, textures[0], 0, 0, 0, 0x88BA, 0x8058}); call("glBindImageTexture", {1, textures[1], 0, 0, 0, 0x88BA, 0x822E}); call("glBindImageTexture", {2, textures[3], 0, 0, 0, 0x88BA, 0});
        U f[4]; call("glCreateFramebuffers", {4, at(f)}); framebuffers.assign(f, f + 4); call("glNamedFramebufferTexture", {f[0], 0x8CE0, textures[0], 0}); call("glNamedFramebufferTexture", {f[0], 0x8D00, textures[8], 0}); call("glNamedFramebufferTexture", {f[1], 0x8CE0, textures[2], 0}); call("glNamedFramebufferTexture", {f[1], 0x8CE1, textures[0], 0});
        { const U b[2] = {0x8CE0, 0x8CE1}; call("glNamedFramebufferDrawBuffers", {f[1], 2, at(b)}); } call("glNamedFramebufferTexture", {f[1], 0x821A, textures[9], 0}); call("glNamedFramebufferTextureLayer", {f[2], 0x8D00, textures[5], 0, 2}); call("glNamedFramebufferTexture", {f[3], 0x8CE0, textures[3], 0});
        { U q[6]; call("glGenQueries", {6, at(q)}); queries.assign(q, q + 6); } more_images(); good_attributes(); for (U b = 0; b < 15; ++b) vertex_buffer(b); element_buffer(); for (int k = 0; k < 12; ++k) blocks(); call("glViewport", {0, 0, 320, 180});
        for (int k = 0; k < 2; ++k) { const N n = call("glCreateProgram"), s = call("glCreateShader", {0x91B9}); for (auto &x : pool) if (x.name == (k ? "compute" : "images compute")) { const char *text = x.text.c_str(); call("glShaderSource", {s, 1, at(&text), 0}); } call("glCompileShader", {s}); call("glAttachShader", {n, s}); call("glLinkProgram", {n}); compute.push_back((U)n); }
        for (int k = 0; k < 6; ++k) programs.push_back(make_program()); if (one_in(2)) { call("glEnableClientState", {0x8F1E}); call("glEnableClientState", {0x8F1F + 0}); } if (one_in(3)) for (U c : {0x8F1Eu, 0x8F1Fu, 0x936Eu}) call("glEnableClientState", {c}); }
    void step() {
        const U what = below(100);
        if (what < 44) draw(); else if (what < 62) state(); else if (what < 65) attribute(); else if (what < 68) vertex_buffer(below(15)); else if (what == 68) element_buffer(); else if (what < 74) blocks(); else if (what < 79) units(); else if (what < 84) uniforms();
        else if (what < 89) call("glUseProgram", {one_in(60) ? 0 : programs[below((U)programs.size())]}); else if (what < 94) { if (one_in(2)) passes(); else more_passes(); } else if (what < 96) { if (one_in(2)) timing(); else more_timing(); } else if (what == 96) { if (one_in(3)) good_attributes(); else questions(); }
        else if (what == 97) { const U n = below(8); if (n == 0) { const U k = below((U)programs.size()); if (one_in(3)) call("glLinkProgram", {programs[k]}); else { call("glDeleteProgram", {programs[k]}); programs[k] = make_program(); } } else if (n == 1 && buffers.size() > 4) { const U k = below((U)buffers.size()); put("released %u\n", fgo_resource_release(dev, buffers[k].id)); buffers.erase(buffers.begin() + k); make_buffer(); for (U b = 0; b < 15; ++b) vertex_buffer(b); element_buffer(); } else if (n < 4) call(one_in(2) ? "glEnableClientState" : "glDisableClientState", {pick<U>({0x8F1E, 0x8F1F, 0x936E})}); }
        else if (what == 98) { Mine &m = buffer(); fill(400); if (one_in(3)) { Mine &o = buffer(); const N n = std::min<N>(std::min(m.bytes, o.bytes) / 2, 400); call("glCopyNamedBufferSubData", {m.id, one_in(40) ? 0x7fffff : o.id, one_in(40) ? m.bytes : 0, one_in(2) ? 0 : o.bytes / 2 & ~255ull, n}); } else if (one_in(2)) call("glNamedBufferSubData", {one_in(40) ? 0x7fffff : m.id, one_in(40) ? m.bytes : one_in(2) ? 0 : m.bytes / 2 & ~255ull, one_in(20) ? 0 : 1 + below((U)std::min<N>(m.bytes / 2, 400)), at(data.data())}); else put("write %u\n", fgo_buffer_write(dev, m.id, one_in(2) ? 0 : m.bytes / 2 & ~255ull, data.data(), std::min<N>(m.bytes / 2, 400))); }
        else if (one_in(2)) present(); }
};
#include "stream_compare_stage.h"
/* the files a run leaves; what holds times is not looked at */
static N reports, measured, saved_seen;
static std::vector<size_t> translations;
static void written(const fs::path &where, bool timed) {
    std::vector<fs::path> list; if (!fs::exists(where)) return; for (auto &f : fs::recursive_directory_iterator(where)) if (f.is_regular_file()) list.push_back(f.path()); std::sort(list.begin(), list.end());
    for (auto &f : list) { const std::string name = f.filename().string(), rel = fs::relative(f, where).generic_string(); std::ifstream in(f, std::ios::binary); std::string b(std::istreambuf_iterator<char>(in), {}); ++files_read;
        /* all of the report but how long things took, and the shader cache, which is the process's */
        if (fs::path(name).extension() == ".spv") { translations.push_back(b.size()); continue; } /* their names hold which translator made them */
        if (name == "vulkan-runtime.json") {
            for (const char *key : {"\"driverCallMsPerFrame\":", "\"executorMsPerFrame\":", "\"msPerFrame\":", "\"drawStagesMsPerFrame\":"}) if (const size_t at = b.find(key); timed && at != std::string::npos) { size_t n = at + strlen(key); const char end = b[n] == '{' ? '}' : ','; for (; n < b.size() && b[n] != end; ++n) if (isdigit((unsigned char)b[n])) b[n] = '0'; while ((n = b.find("00", at)) < b.find(end, at)) b.erase(n, 1); }
            for (const char *key : {"\"cpuWaitMs\":", "\"compileMs\":", "\"pipelineMs\":", "\"spirvCacheHits\":", "\"spirvCacheMisses\":"}) if (const size_t at = b.find(key); at != std::string::npos) { const size_t from = at + strlen(key); b.erase(from, b.find_first_of(",}", from) - from); }
            text += b; ++reports; }
        if (name == "frame-content.tsv") { std::string kept; size_t at = 0; while (at < b.size()) { size_t end = b.find('\n', at); end = end == std::string::npos ? b.size() : end + 1; const std::string line = b.substr(at, end - at); at = end; size_t tab[4] = {}, k = 0; for (size_t n = 0; n < line.size() && k < 4; ++n) if (line[n] == '\t') tab[k++] = n; kept += k == 4 ? line.substr(0, tab[0]) + line.substr(tab[1], tab[2] - tab[1]) + line.substr(tab[3]) : line; ++measured; } b = kept; }
        if (name == "vulkan-calls.tsv") { std::vector<std::string> l; size_t at = 0; while (at < b.size()) { const size_t end = b.find('\n', at); l.push_back(b.substr(at, end - at)); at = end == std::string::npos ? b.size() : end + 1; } std::sort(l.begin(), l.end()); b.clear(); for (auto &x : l) b += x + "\n"; }
        /* the guest's arrays are where the test has them */
        if (name == "index.tsv") { std::string kept; size_t at = 0; while (at < b.size()) { size_t end = b.find('\n', at); end = end == std::string::npos ? b.size() : end + 1; const std::string line = b.substr(at, end - at); kept += line.compare(0, 17, "# call glMultiDra") ? line : "# several draws\n"; at = end; } b = kept; }
        put("file %s: %zu %016llx\n", rel.c_str(), b.size(), (unsigned long long)hash(b.data(), b.size())); if (f.extension() == ".tsv" || f.extension() == ".txt") { text += b; } } }
static bool tell; static std::map<std::string, N> notes; /* what is said, counted: stream_compare <dir> <first> <last> notes */
static std::string play(const StreamSide *s, N seed, bool cxx, bool stage = false, bool asks = false) {
    stage_game = stage; if (stage) { stage_settings(seed); fgo_temporal_status none{}; fgo_temporal_publish(&none); if (asks) { fgo_temporal_request_set(7, 7, (U)seed % 2 + cxx * 2); fgo_temporal_request_set(pick_kind(seed), 1 + (U)seed % 5, (U)seed % 11); } }
    rng = seed * 7919; auto made = std::make_unique<Paper>(); Paper &p = *made; Device &d = p.d; setup(d); p.s = s; d.win = &p.window; d.desc.width = 320; d.desc.height = 180; copying = true; format_seed = seed; fail_at = 0;
    d.fn.GetBufferDeviceAddress = f_GetBufferDeviceAddress; d.fn.CreateBufferView = f_CreateBufferView; d.fn.DestroyBufferView = f_DestroyBufferView; d.fn.GetPhysicalDeviceFormatProperties = f_FormatFeatures; d.fn.CreatePipelineCache = f_CreatePipelineCache; d.fn.DestroyPipelineCache = f_DestroyPipelineCache;
    d.fn.GetPipelineCacheData = f_GetPipelineCacheData; d.fn.ResetDescriptorPool = f_ResetDescriptorPool; d.fn.GetPhysicalDeviceProperties2 = [](VkPhysicalDevice, VkPhysicalDeviceProperties2 *o) { auto *i = (VkPhysicalDeviceDescriptorIndexingProperties *)o->pNext; i->maxPerStageDescriptorUpdateAfterBindSamplers = i->maxPerStageDescriptorUpdateAfterBindSampledImages = i->maxDescriptorSetUpdateAfterBindSamplers = i->maxDescriptorSetUpdateAfterBindSampledImages = 4096; };
    auto &l = d.props.limits; l.minUniformBufferOffsetAlignment = pick<U>({64, 256, 16}); l.minStorageBufferOffsetAlignment = pick<U>({16, 64, 256}); l.maxUniformBufferRange = one_in(4) ? 256 : 65536; l.maxDescriptorSetUniformBuffersDynamic = one_in(4) ? 8 : 72; l.maxDescriptorSetStorageBuffersDynamic = 16; l.maxSamplerAnisotropy = 16; l.maxImageDimension2D = 8192;
    d.has_eds3 = !one_in(3); d.has_index_uint8 = !one_in(3); d.f10.depthBounds = one_in(2); d.f10.depthClamp = one_in(2); d.f10.wideLines = one_in(2); d.f10.fillModeNonSolid = one_in(2); d.f10.occlusionQueryPrecise = one_in(2); d.f10.pipelineStatisticsQuery = seed % 16 != 9; d.f10.samplerAnisotropy = VK_TRUE; d.call_timing = seed % 5 == 0 && (!quiet || seed % 2 == 0); timed_seeds += d.call_timing; d.host_buffer_type = (int)below(4) - 1;
    const fs::path where = fs::path(dir) / "stream-run", cache = fs::path(dir) / (cxx ? "stream-cache-cxx" : "stream-cache-rust"); std::error_code held; fs::remove_all(where, held); fs::create_directories(where); fs::create_directories(cache);
    const auto each_saved = [&](auto f) { std::vector<fs::path> all; for (auto &x : fs::recursive_directory_iterator(cache)) if (x.path().extension() == ".bin" || x.path().extension() == ".tmp") if (x.path().filename().string().rfind("vulkan-pipelines", 0) == 0) all.push_back(x.path()); std::sort(all.begin(), all.end()); for (auto &x : all) f(x); };
    each_saved([](const fs::path &x) { fs::remove(x); }); fs::remove_all(cache / "drivers", held); if (seed % 5) std::ofstream(cache / "vulkan-pipelines.bin", std::ios::binary) << saved_pipelines(seed % 5 - 1);
    { const uint32_t id[4] = {0x01020304, 0x05060708, 0x090A0B0C, 0x0D0E0F10}; memcpy(d.props.pipelineCacheUUID, id, 16); d.props.vendorID = 0x1002; d.props.deviceID = 0x163F; choosy = seed % 10 == 1; }
    d.memory.memoryHeapCount = 3; d.memory.memoryHeaps[0] = {3ull << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}; d.memory.memoryHeaps[1] = {64ull << 30, 0}; d.memory.memoryHeaps[2] = {(seed % 2 ? 9000ull : 3ull) << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}; d.has_memory_budget = seed % 3 != 0;
    d.fn.GetPhysicalDeviceMemoryProperties2 = [](VkPhysicalDevice, VkPhysicalDeviceMemoryProperties2 *o) { auto *b = (VkPhysicalDeviceMemoryBudgetPropertiesEXT *)o->pNext; for (uint64_t k = 0; k < 3; ++k) { b->heapBudget[k] = (k + 2) << 30; b->heapUsage[k] = signaled % 5 == 0 ? 9ull << 30 : signaled * 12345 + k; } };
    const struct { const char *name, *value; } vars[] = {{"FGO_VK_DRIVER_ID", seed % 4 == 1 ? "system" : seed % 4 == 2 ? "turnip v24.3/x_y-z, and a name that is longer than what is kept of it" : ""}, {"FGO_SHADER_CACHE", seed % 9 == 4 ? "" : nullptr}, {"FGO_VK_DISABLE", seed % 3 == 0 ? "scaled" : ""}, {"FGO_VK_DIAG", seed % 6 == 1 ? "scissor:1,nofrag:2,discard:3" : ""}, {"FGO_VK_PASS_CENSUS", seed % 4 == 1 ? "3" : ""}, {"FGO_VK_PASS_STATS", seed % 8 == 1 ? "1" : ""}, {"FGO_VK_CONTENT_FRAMES", seed % 6 == 2 ? "5" : ""}, {"FGO_VK_CONTENT_FROM", seed % 12 == 2 ? "7" : ""}, {"FGO_VK_DUMP_RAW", seed % 14 == 3 ? "1" : ""},
        {"FGO_GL_CAPTURE_EVERY", seed % 4 == 0 ? "5" : ""}, {"FGO_GL_CAPTURE_FROM", seed % 8 == 0 ? "11" : ""}, {"FGO_GL_CAPTURE_TO", seed % 8 == 0 ? "26" : ""}, {"FGO_CAPTURE_PERIODIC", seed % 3 == 0 ? "0" : ""},
        {"FGO_VK_RENDER_CENSUS", seed % 4 == 2 ? "2" : ""}, {"FGO_VK_DUMP_FRAME", seed % 7 == 3 ? seed % 2 ? "3,4" : "9,12" : ""}, {"FGO_VK_CALL_TIMING_FROM", seed % 5 == 0 ? quiet ? "0" : "2" : ""}, {"FGO_VK_CALL_TIMING_TO", seed % 5 == 0 ? quiet ? "999999" : "6" : ""}};
    for (auto &v : vars) set(v.name, v.value ? v.value : cache.string().c_str()); censuses += seed % 4 == 1; dumps += seed % 7 == 3;
    s->ring_start(&d); fgo_device_desc desc{}; desc.width = 320; desc.height = 180; desc.vertex_segment_bytes = desc.uniform_segment_bytes = 1024; desc.diagnostics = d.log; fgo_device *dev = nullptr; put("device %u\n", fgo_device_from_backend(&desc, &p, operations(), &dev));
    { StageGame g(p, dev); const std::string at = where.string(); const fgo_status o = fgo_device_stream_open(dev, "guest", at.c_str(), &g.stream); put("stream %u\n", o);
        if (g.stream && !o) { g.begin(); if (stage) { g.begin_stage(); g.breaks = seed % 2 == 0; for (int n = 0; n < 160; ++n) { if (seed % 3 == 1 && one_in(12)) fail_at = creations + 1 + (int)below(5); if (n == 80 && seed % 3) { g.W = 256; g.H = 144; g.begin_stage(); } g.stage_frame(asks); } } const int steps = stage ? 0 : 8000; for (int n = 0; n < steps; ++n) { const bool failing = seed % 3 == 1; if (failing && one_in(60)) fail_at = creations + 1 + (int)below(3); if (seed % 4 == 3 && one_in(50)) { refusals = 1 + (int)below(3); refusal = pick<VkResult>({VK_ERROR_UNKNOWN, VK_ERROR_INITIALIZATION_FAILED, one_in(3) ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_ERROR_UNKNOWN}); } g.step(); fail_at = 0; refusals = 0; if (one_in(200)) signaled = d.serial; }
            for (int k = 0; k < 6; ++k) { g.draw(); g.present(); } }
        if (g.stream) { signaled = d.serial; put("closed %u\n", fgo_stream_close(g.stream)); } for (auto &b : g.buffers) fgo_resource_release(dev, b.id); }
    fgo_device_destroy(dev); s->submit(&d); signaled = d.serial; s->poll(&d); s->run_deferred(&d); s->ring_release(&d); put("memory in use %llu\n", (unsigned long long)vk_memory_release(&d)); put("left behind: %zu\n", live.size());
    each_saved([&](const fs::path &x) { std::ifstream in(x, std::ios::binary); const std::string b((std::istreambuf_iterator<char>(in)), {}); put("saved %s ", fs::relative(x, cache).generic_string().c_str()); many("pipelines", b.data(), b.size()); ++saved_seen; });
    translations.clear(); written(where, d.call_timing); std::sort(translations.begin(), translations.end()); many("translations", translations.data(), translations.size()); for (auto &v : vars) set(v.name, ""); for (const char *v : STAGE_SETTINGS) set(v, ""); if (stage) stage_said(text); copying = false; d.win = nullptr;
    const auto times = [&](const char *w) { N n = 0; for (size_t k = 0; (k = text.find(w, k)) != std::string::npos; ++k) ++n; return n; };
    drawn_seen += times("\nDraw ") + times("\nDrawIndexed "); dispatched += times("\nDispatch "); sets_made += times("\nAllocateDescriptorSets "); copies_made += times("\nCopyBuffer "); pipelines += times("\nCreateGraphicsPipelines "); restarts += times("the rendering ended while"); not_there += times("placeholder") + times("in an image unit"); skipped += times("draw(s) skipped"); uploads += times("\nBindDescriptorSets ");
    blits += times("\nBlitImage "); clears += times("\nClearAttachments "); image_clears += times("\nClearColorImage ") + times("\nClearDepthStencilImage "); image_copies += times("\nCopyImage "); depth_copies += times("\nCopyImageToBuffer "); begun += times("\nBeginRendering "); counted += times("\nBeginQuery "); waited += times("\nWaitSemaphores ");
    if (tell && !cxx) for (size_t at = 0; at < text.size();) { const size_t end = text.find('\n', at); std::string l = text.substr(at, end - at); at = end == std::string::npos ? text.size() : end + 1; if (l[0] == '[') { for (char &c : l) if (isdigit((unsigned char)c)) c = '#'; ++notes[l.substr(0, 150)]; } }
    for (size_t at = 0; (at = text.find(cxx ? "stream-cache-cxx" : "stream-cache-rust", at)) != std::string::npos;) text.replace(at, cxx ? 16 : 17, "stream-cache"); /* each has its own */
    return settled(text); }
int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0); dir = argc > 1 ? argv[1] : "."; const N from = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1, to = argc > 3 ? strtoull(argv[3], nullptr, 10) : 24; fs::create_directories(dir); tell = argc > 4 && !strcmp(argv[4], "notes");
    for (const char *c : {"/stream-cache-cxx", "/stream-cache-rust"}) fs::remove_all(dir + c);
    for (auto &o : OWNED) pool.push_back({o.name, o.stage, o.source}); for (auto &o : FOR_PROGRAMS) pool.push_back({o.name, o.stage, o.source}); for (auto &o : FOR_DRAWS) pool.push_back({o.name, o.stage, o.source});
    if (argc > 4 && !strcmp(argv[4], "time")) { /* a table of the commands that take the most, C++ and Rust, in ticks each time */
        quiet = true; std::map<std::string, std::array<N, 3>> all; std::array<N, 3> sum{};
        for (N seed = from; seed <= to; ++seed) { std::vector<N> t[2]; tick_names.clear(); for (int n = 0; n < 5; ++n) for (int k = 0; k < 2; ++k) { ticks = &t[k]; tick_at = 0; play(k ? stream_side_rust() : stream_side_cxx(), seed, !k); }
            if (t[0].size() != t[1].size() || t[0].size() != tick_names.size()) { printf("not the same commands\n"); return 1; }
            for (size_t n = 0; n < t[0].size(); ++n) { auto &a = all[tick_names[n]]; a[0] += t[0][n]; a[1] += t[1][n]; ++a[2]; } }
        std::vector<std::pair<std::string, std::array<N, 3>>> list(all.begin(), all.end()); std::sort(list.begin(), list.end(), [](auto &a, auto &b) { return a.second[0] > b.second[0]; });
        printf("%-42s %9s %9s %9s %7s\n", "command", "times", "C++", "Rust", "ratio"); for (auto &x : list) for (int k = 0; k < 3; ++k) sum[k] += x.second[k]; if (list.size() > 24) list.resize(24); list.push_back({"all", sum});
        for (auto &x : list) printf("%-42s %9llu %9.0f %9.0f %7.2f\n", x.first.c_str(), (unsigned long long)x.second[2], (double)x.second[0] / x.second[2], (double)x.second[1] / x.second[2], (double)x.second[1] / (double)x.second[0]);
        /* with a seed that 10 divides: the stages of the draws */
        static const char *const STAGES[] = {"state and key", "pipeline", "dynamic state", "descriptors", "vertex buffers", "index buffer"};
        if (fgovk::vk_draw_stage_ticks[0]) for (int k = 0; k < 6; ++k) printf("%-42s %9s %9llu %9llu %7.2f\n", STAGES[k], "", (unsigned long long)fgovk_cxx::vk_draw_stage_ticks[k] / 1000, (unsigned long long)fgovk::vk_draw_stage_ticks[k] / 1000, (double)fgovk::vk_draw_stage_ticks[k] / (double)fgovk_cxx::vk_draw_stage_ticks[k]);
        return 0; }
    const bool only_stage = argc > 4 && !strcmp(argv[4], "stage"); if (!only_stage) for (N seed = from; seed <= to; ++seed) { const std::string a = play(stream_side_cxx(), seed, true), b = play(stream_side_rust(), seed, false); char what[64]; snprintf(what, sizeof what, "game %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leaves something behind\n", what); ++differences; } }
    /* first the games that only have what the environment asks for: after a request there is always one */
    for (int asks = 0; asks < 2; ++asks) for (N seed = from; seed <= to; ++seed) { const std::string a = play(stream_side_cxx(), seed, true, true, asks), b = play(stream_side_rust(), seed, false, true, asks); char what[64]; snprintf(what, sizeof what, "stage %llu%s", (unsigned long long)seed, asks ? " with requests" : ""); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leaves something behind\n", what); ++differences; } }
    for (auto &x : notes) printf("%7llu %s\n", (unsigned long long)x.second, x.first.c_str());
    printf("%llu commands (%llu not performed), %llu draws, %llu dispatches, %llu presents, %llu programs linked, %llu refused, %llu bindless draws\n", commands, refused, drawn_seen, dispatched, presents, linked, not_linked, bindless);
    printf("%llu buffers made, %llu gone, %llu descriptor sets, %llu bound, %llu buffer copies, %llu pipelines, %llu draws begun again, %llu skipped, %llu files, %llu driver calls\n", buffers_made, buffers_gone, sets_made, uploads, copies_made, pipelines, restarts, skipped, files_read, compared);
    printf("%llu passes, %llu clears, %llu blits, %llu images cleared, %llu copied, %llu by a buffer, %llu passes counted, %llu waits, %llu statuses, %llu reports, %llu frames measured, %llu questions, %llu saved pipelines\n", begun, clears, blits, image_clears, image_copies, depth_copies, counted, waited, statuses, reports, measured, asked, saved_seen);
    printf("%llu frames with a stage: %llu upscaled, %llu upscalers made, %llu gone, %llu not started, %llu refusals, %llu requests; left to the game:\n", stage_frames, upscaled, upscalers_made, upscalers_gone, not_started, upscaler_refused, live_requests); for (auto &x : left_to_the_game) printf("%7llu %s\n", (unsigned long long)x.second, x.first.c_str()); for (auto &x : stage_words) printf("%7llu times \"%s\"\n", (unsigned long long)x.second, x.first.c_str());
    /* what twelve games must have had, or the comparison says little */
    const struct { const char *name; N seen, wanted; } least[] = {{"commands", commands, 250000}, {"draws", drawn_seen, 25000}, {"dispatches", dispatched, 3000}, {"presents", presents, 800}, {"programs", linked, 200}, {"refused programs", not_linked, 5}, {"bindless draws", bindless, 6000},
        {"buffers gone", buffers_gone, 300}, {"buffers without an address", unaddressed, 40}, {"descriptor sets", sets_made, 8000}, {"buffer copies", copies_made, 4000}, {"pipelines", pipelines, 6000}, {"draws begun again", restarts, 12}, {"skipped draws", skipped, 6}, {"files", files_read, 220}, {"passes", begun, 9000}, {"clears", clears, 300}, {"blits", blits, 350}, {"images cleared", image_clears, 300}, {"images copied", image_copies, 300}, {"copies by a buffer", depth_copies, 150}, {"passes counted", counted, 350}, {"waits", waited, 250}, {"statuses", statuses, 120}, {"reports", reports, 16}, {"frames measured", measured, 16}, {"questions", asked, 400}, {"saved pipelines", saved_seen, 20}};
    /* what the stage must have gone through at least once in twelve seeds */
    if (to >= from + 11) { for (const char *why : {"an input is not allocated", "camera projection not recognised", "depth range not recognised", "no camera velocity this frame", "no depth resolve this frame", "render scale out of range", "the TAA draw does not cover the 3D region", "the frame copy does not cover its target", "the frame copy does not read the composite", "unknown TAA revision", "no frame copy after the TAA", "no composite before the frame copy"}) if (!left_to_the_game[why]) { printf("never left to the game: %s\n", why); ++differences; }
        for (auto &x : stage_words) if (!x.second && x.first != "could not start") { printf("never said: %s\n", x.first.c_str()); ++differences; } if (upscaled < 600 || upscalers_made < 40 || live_requests < 60) { printf("the upscalers were not tried enough\n"); ++differences; } }
    if (to >= from + 11 && !only_stage) for (auto &l : least) if (l.seen * 12 < l.wanted * (to - from + 1)) { printf("too few %s: %llu\n", l.name, (unsigned long long)l.seen); ++differences; }
    printf("%s: %d differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
