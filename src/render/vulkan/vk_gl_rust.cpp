/* The parts of the guest executor that are Rust (src/runtime-rs/src/vulkan: images, objects, programs, state, draws, descriptors, passes, watch, frame), behind vk_gl.h. */
#include "vk_gl.h"
#include "vk_rust.h"
#include "vk_upscale.h"
#include "vk_glsl_rules.h"
extern "C" {
extern unsigned fgo_gl_capture_burst, fgo_gl_capture_stride;
struct fgo_vk_gl {
    const fgo_vk_gpu *gpu; void *executor; VkPhysicalDevice physical; fgo_stream_stats *stats;
    float most_lod_bias, most_anisotropy; fgovk::ObjectState *objects; uint32_t border_colors, most_texels, update_unused, can;
    fgovk::ProgramState *programs; fgo_glsl_rules rules; uint32_t most_uniform_blocks, most_storage_blocks;
    fgovk::DrawState *drawing; const struct fgo_vk_watch_hooks *hooks; fgo_device *device; fgovk::Ring *ring; const uint64_t *buffer_epoch, *submitted; uint64_t *stage_ticks;
    uint64_t uniform_align, storage_align; uint32_t most_uniform_range, zero; fgovk::PassState *passing; fgovk::WatchState *watching; fgovk::FrameState *frame; const struct fgo_vk_host *host;
};
struct fgo_vk_facts { /* for the report */
    const char *device, *driver, *layers, *overlays; const uint64_t *ticks, *calls; uint64_t since; double seconds, wait_ms, compile_ms, pipeline_ms;
    uint64_t numbers[30]; uint32_t vendor, device_id, api; int32_t present_mode; uint32_t validation, zero;
};
struct fgo_vk_watch_hooks { /* what the diagnostics need of C++ */
    bool (*tiles)(void *e, const VkRenderingInfo *, uint32_t size[2]); bool (*wanted)(); void (*facts)(void *e, fgo_vk_facts *);
};
struct fgo_vk_host { /* the device, and what is C++ still, for the frames */
    const VkPhysicalDeviceProperties *properties; const VkPhysicalDeviceMemoryProperties *memory; const uint64_t *allocated; const char *device, *driver; uint64_t *ticks, *calls; uint32_t size[2], timing, zero;
    uint32_t (*present)(void *e); void (*collect)(void *e); uint32_t (*busy)(void *e, uint64_t serial, uint64_t *ns); void (*pump)(void *e);
    const struct fgo_vk_upscalers *upscalers;
};
enum { WHY = 1024 }; /* room for a reason */
struct fgo_vk_upscalers { /* the vendors' upscalers (vk_upscale.h) */
    const char *(*name)(uint32_t kind); void *(*create)(void *e, uint32_t kind, uint32_t quality, char *why); const char *(*label)(void *b); float (*optimal_scale)(void *b);
    bool (*ensure)(void *b, uint32_t width, uint32_t height, bool inverted, char *why); void (*record)(void *e, void *b, const fgovk::UpscaleFrame *, void (*refused)(void *to, const char *why), void *to); void (*destroy)(void *b);
};
enum { CAN_DEPTH_CLAMP = 1, CAN_DEPTH_BOUNDS = 2, CAN_DYNAMIC_BLEND = 4, CAN_BUFFER_FLOAT_ADD = 8, CAN_FLOAT_ATOMICS = 16, CAN_POLYGON_LINES = 32, CAN_WIDE_LINES = 64, CAN_BYTE_INDICES = 128, CAN_PRECISE_OCCLUSION = 256, CAN_PIPELINE_STATISTICS = 512, CAN_MEMORY_BUDGET = 1024 };
struct fgo_vk_texels { uint32_t level; int32_t at[3]; uint32_t size[3], format, type, compressed; const void *pixels; uint64_t compressed_bytes; uint32_t alignment, row_length, skip_rows, skip_pixels, image_height, zero; };
struct fgo_vk_part { uint32_t level, levels, layer, layers; VkImageViewType type; VkImageAspectFlags aspect; VkFormat format; };
/* what of OpenGL's state is part of a pipeline (GraphicsDesc) */
struct fgo_vk_pipeline {
    const char *key; uint64_t key_bytes; const VkVertexInputBindingDescription *bindings; const VkVertexInputAttributeDescription *attributes;
    uint32_t binding_count, attribute_count, topology, patch_points, color_count; VkFormat colors[8], depth, stencil; fgovk::BlendState blend[8];
    uint32_t polygon_mode, clip_mask, int_unsigned, int_signed; bool alpha_to_coverage, depth_clamp, constant; uint8_t zero;
};
/* these take `ProgramState::programs` */
fgovk::Shader *fgo_vk_shader(const void *, uint32_t name); fgovk::Shader *fgo_vk_shader_create(const void *, uint32_t name, uint32_t type); bool fgo_vk_shader_delete(const void *, uint32_t name);
fgovk::Program *fgo_vk_program(const void *, uint32_t name); fgovk::Program *fgo_vk_program_create(const void *, uint32_t name); size_t fgo_vk_program_list(const void *, fgovk::Program **, size_t room);
bool fgo_vk_program_attach(const void *, fgovk::Program *, uint32_t shader);
void fgo_vk_shader_source(fgovk::Shader *, const char *, size_t); void fgo_vk_program_detach(fgovk::Program *, uint32_t shader);
int32_t fgo_vk_uniform_location(const fgovk::Program *, const char *name); bool fgo_vk_uniform_place(const fgovk::Program *, const char *name, fgovk::UniformDest *, uint32_t *count);
bool fgo_vk_uniform_set(fgovk::Program *, uint32_t location, uint32_t count, uint32_t components, uint32_t base, const void *data);
void fgo_vk_blend_equation(const fgovk::BlendState *, VkColorBlendEquationEXT *);
void fgo_vk_programs_init(const fgo_vk_gl *); void fgo_vk_programs_shutdown(const fgo_vk_gl *);
void fgo_vk_shader_compile(const fgo_vk_gl *, fgovk::Shader *); bool fgo_vk_program_delete(const fgo_vk_gl *, uint32_t name); void fgo_vk_program_link(const fgo_vk_gl *, fgovk::Program *);
void fgo_vk_uniform_unknown(const fgo_vk_gl *, const fgovk::Program *, int32_t location);
VkPipeline fgo_vk_pipeline_get(const fgo_vk_gl *, fgovk::Program *, const fgo_vk_pipeline *); VkPipeline fgo_vk_compute_pipeline_get(const fgo_vk_gl *, fgovk::Program *);
fgovk::Handler fgo_vk_command(const char *name); 
void fgo_vk_draws_forget(const fgo_vk_gl *, fgovk::Program *, bool again);
uint32_t fgo_vk_draw_arrays(fgovk::CallState *, uint32_t mode, int32_t first, uint32_t count, uint32_t instances); uint32_t fgo_vk_draw_failure(fgovk::CallState *);
bool fgo_vk_buffer_named(fgovk::CallState *, uint32_t name, uint64_t offset, fgovk::BufRef *); bool fgo_vk_buffer_addressed(fgovk::CallState *, uint64_t address, uint64_t bytes, fgovk::BufRef *);
bool fgo_vk_frame_open(fgovk::CallState *); void fgo_vk_frame_close(fgovk::CallState *); uint32_t fgo_vk_frame_call(fgovk::CallState *, const char *name, const fgo_stream_args *, uint64_t *); uint32_t fgo_vk_frame_present(fgovk::CallState *);
uint64_t fgo_vk_frames_completed(fgovk::CallState *); void fgo_vk_frame_forget(const fgo_vk_gl *); void fgo_vk_noted(const fgo_vk_gl *, const char *reason, const char *text); uint32_t fgo_vk_mistaken(const fgo_vk_gl *, const char *what);
bool fgo_vk_framebuffer_colors(const fgo_vk_gl *, uint32_t name, uint32_t textures[8], uint32_t *count);
VkCommandBuffer fgo_vk_pass_cmd(fgovk::CallState *); bool fgo_vk_pass_begin(fgovk::CallState *); void fgo_vk_pass_end(fgovk::CallState *);
VkFormat fgo_vk_format(uint32_t internal, bool parts[4]);
uint32_t fgo_vk_image_upload(const fgo_vk_gl *, const fgovk::Texture *, const fgo_vk_texels *);
bool fgo_vk_objects_init(const fgo_vk_gl *, uint32_t width, uint32_t height); void fgo_vk_objects_shutdown(const fgo_vk_gl *);
/* these take `ObjectState::objects` */
fgovk::Texture *fgo_vk_texture(const void *, uint32_t name); fgovk::Texture *fgo_vk_texture_create(const void *, uint32_t name, uint32_t target);
fgovk::SamplerState *fgo_vk_sampler(const void *, uint32_t name); void fgo_vk_sampler_create(const void *, uint32_t name);
bool fgo_vk_handle_at(const void *, uint64_t handle, fgovk::TextureHandle *); uint64_t fgo_vk_handle_count(const void *);
bool fgo_vk_texture_delete(const fgo_vk_gl *, uint32_t name);
uint32_t fgo_vk_texture_storage(const fgo_vk_gl *, fgovk::Texture *, uint32_t levels, uint32_t internal, const uint32_t size[3]);
uint32_t fgo_vk_texture_show(const fgo_vk_gl *, uint32_t name, uint32_t target, uint32_t of, uint32_t internal, const uint32_t levels[2], const uint32_t layers[2]);
VkImageView fgo_vk_texture_view(const fgo_vk_gl *, fgovk::Texture *, const fgo_vk_part *); VkImageView fgo_vk_texture_sampled_view(const fgo_vk_gl *, fgovk::Texture *);
void fgo_vk_texture_forget_view(const fgo_vk_gl *, fgovk::Texture *);
VkBufferView fgo_vk_texture_texels(const fgo_vk_gl *, fgovk::Texture *, VkBuffer, uint64_t bytes, uint64_t generation); void fgo_vk_texture_drop_texels(const fgo_vk_gl *, fgovk::Texture *);
fgovk::Texture *fgo_vk_texture_stand_in(const fgo_vk_gl *, uint32_t dim, bool array, bool shadow, uint32_t base);
bool fgo_vk_sampler_delete(const fgo_vk_gl *, uint32_t name); VkSampler fgo_vk_sampler_for(const fgo_vk_gl *, const fgovk::SamplerState *, bool integer);
uint64_t fgo_vk_handle(const fgo_vk_gl *, uint32_t texture, uint32_t sampler); uint32_t fgo_vk_handle_resident(const fgo_vk_gl *, uint64_t handle, bool resident);
}
namespace fgovk {
static_assert(sizeof(Texture) == 264 && sizeof(SamplerState) == 60 && offsetof(fgo_stream_stats, samplers) == 12 * 8 && offsetof(fgo_stream_stats, images) == 16 * 8 && offsetof(fgo_stream_stats, texture_upload_bytes) == 19 * 8, "images.rs");
static_assert(sizeof(ObjectState) == 104 && sizeof(TextureHandle) == 12, "objects.rs");
static_assert(sizeof(State) == 5008 && offsetof(State, stencil) == 4844 && sizeof(CallState) == 5040 && offsetof(CallState, active_program) == 5016, "state.rs");
static_assert(sizeof(DrawState) == 184 && offsetof(DrawState, render_color_count) == 132 && sizeof(BufRef) == 32 && sizeof(Drawn) == 56 && sizeof(ProgramBlocks) == 168 && offsetof(fgo_stream_stats, draws) == 3 * 8, "draws.rs");
static_assert(sizeof(PassState) == 56 && offsetof(PassState, frame_ts_pool) == 32 && sizeof(AttachmentRef) == 16 && sizeof(WatchState) == 32 && sizeof(FrameState) == 16 && sizeof(fgo_vk_facts) == 6 * 8 + 5 * 8 + 30 * 8 + 24 && offsetof(fgo_stream_stats, targets) == 13 * 8 && offsetof(fgo_stream_stats, image_copies) == 20 * 8, "passes.rs");
uint64_t vk_draw_stage_ticks[6] = {};
extern uint64_t vk_call_ticks[5], vk_call_counts[5], vk_call_tsc0; extern int64_t vk_call_qpc0;
static void facts(GLExec *e, fgo_vk_facts *f) {
    const Device *d = e->d; const fgo_stream_stats &s = e->stats;
    uint64_t hits = 0, misses = 0; glsl_cache_stats(&hits, &misses);
    *f = {d->device_name.c_str(), d->driver_info.c_str(), d->active_layers.c_str(), d->overlay_hooks.c_str(), vk_call_ticks, vk_call_counts, vk_call_tsc0,
          fgo_host_seconds((uint64_t)vk_call_qpc0, fgo_host_ticks()), d->wait_ns / 1e6, e->compile_ms, e->pipeline_ms,
          {d->swap_recreations, s.calls, s.unavailable, s.errors, s.draws, s.presents, s.stages_compiled, s.stages_failed, s.programs_linked, s.programs_failed, e->pipelines_created, e->descriptor_sets, e->uniform_uploads, e->uniform_bytes, e->misaligned_ubo_copies,
           e->neg_one_depth_draws, e->masked_clears, d->submissions, d->barriers, d->waits, d->allocated_bytes, d->allocated_high_water, d->allocation_count, s.texture_uploads, s.texture_upload_bytes, handle_count(e), d->validation_errors, d->validation_warnings, hits, misses},
          d->props.vendorID, d->props.deviceID, d->props.apiVersion, (int32_t)d->present_mode, d->validation, 0};
}
static bool tiles(GLExec *e, const VkRenderingInfo *info, uint32_t size[2]) {
#ifdef VK_QCOM_tile_properties
    const Device *d = e->d; VkTilePropertiesQCOM t{VK_STRUCTURE_TYPE_TILE_PROPERTIES_QCOM};
    if (d->tile_properties && ((PFN_vkGetDynamicRenderingTilePropertiesQCOM)d->tile_properties)(d->device, info, &t) == VK_SUCCESS) { size[0] = t.tileSize.width; size[1] = t.tileSize.height; return true; }
#endif
    (void)e; (void)info; (void)size; return false;
}
static const fgo_vk_watch_hooks HOOKS = {
    [](void *e, const VkRenderingInfo *i, uint32_t size[2]) { return tiles((GLExec *)e, i, size); },
    []() { return fgo_gl_capture_burst && fgo_gl_capture_burst-- % (fgo_gl_capture_stride ? fgo_gl_capture_stride : 1) == 0; }, [](void *e, fgo_vk_facts *f) { facts((GLExec *)e, f); }};
static_assert(sizeof(UpscaleImage) == 32 && sizeof(UpscaleFrame) == 184 && offsetof(UpscaleFrame, depth_inverted) == 164 && offsetof(UpscaleFrame, sharpness) == 176, "upscale.rs");
static UpscaleBackend *B(void *b) { return (UpscaleBackend *)b; }
static const fgo_vk_upscalers UPSCALERS = {
    [](uint32_t kind) { return upscaler_name((int)kind); },
    [](void *e, uint32_t kind, uint32_t quality, char *why) { Device *d = ((GLExec *)e)->d; std::string w;
        UpscaleBackend *b = kind == UPSCALER_FSR2 ? upscale_create_fsr2(d, &w) : kind == UPSCALER_FFX ? upscale_create_ffx(d, &w) : upscale_create_dlss(d, quality, &w); snprintf(why, WHY, "%s", w.c_str()); return (void *)b; },
    [](void *b) { return B(b)->label(); }, [](void *b) { return B(b)->optimal_scale(); },
    [](void *b, uint32_t w, uint32_t h, bool inverted, char *why) { std::string s; const bool ok = B(b)->ensure(w, h, w, h, inverted, false, &s); snprintf(why, WHY, "%s", s.c_str()); return ok; },
    [](void *e, void *b, const UpscaleFrame *f, void (*refused)(void *, const char *), void *to) {
        vk_record_external(((GLExec *)e)->d, [b, f = *f, refused, to](VkCommandBuffer cmd, const Funcs &fn) { std::string why; if (!B(b)->record(cmd, fn, f, &why)) refused(to, why.c_str()); }); },
    [](void *b) { B(b)->destroy(); delete B(b); }};
struct Executor { /* what the Rust functions see of it, for one call */
    fgo_vk_gpu gpu; fgo_vk_gl gl; fgo_vk_host host;
    explicit Executor(GLExec *e) : gpu(vk_rust_gpu(e->d)) {
        const Device *d = e->d; const VkPhysicalDeviceLimits &most = d->props.limits;
        gl = {&gpu, e, d->physical, &e->stats,
              most.maxSamplerLodBias, most.maxSamplerAnisotropy, e, d->has_custom_border, most.maxTexelBufferElements, d->f12.descriptorBindingUpdateUnusedWhilePending,
              (d->f10.depthClamp ? CAN_DEPTH_CLAMP : 0u) | (d->f10.depthBounds ? CAN_DEPTH_BOUNDS : 0u) | (d->has_eds3 ? CAN_DYNAMIC_BLEND : 0u) | (d->float_atomic_add ? CAN_BUFFER_FLOAT_ADD : 0u) | (d->has_atomic_float ? CAN_FLOAT_ATOMICS : 0u) | (d->f10.fillModeNonSolid ? CAN_POLYGON_LINES : 0u) | (d->f10.wideLines ? CAN_WIDE_LINES : 0u) |
                  (d->has_index_uint8 ? CAN_BYTE_INDICES : 0u) | (d->f10.occlusionQueryPrecise ? CAN_PRECISE_OCCLUSION : 0u) | (d->f10.pipelineStatisticsQuery ? CAN_PIPELINE_STATISTICS : 0u) | (d->has_memory_budget ? CAN_MEMORY_BUDGET : 0u),
              e, glsl_rules(), most.maxDescriptorSetUniformBuffersDynamic, most.maxDescriptorSetStorageBuffersDynamic, e, &HOOKS, e->dev, &e->d->ring, &d->buffer_epoch, &d->serial,
              vk_draw_stage_ticks, most.minUniformBufferOffsetAlignment, most.minStorageBufferOffsetAlignment, most.maxUniformBufferRange, 0, e, e, e, &host};
        host = {&d->props, &d->memory, &d->allocated_bytes, d->device_name.c_str(), d->driver_info.c_str(), vk_call_ticks, vk_call_counts, {d->desc.width, d->desc.height}, d->call_timing, 0,
                [](void *x) { GLExec *e = (GLExec *)x; bool shown = false; return (uint32_t)vk_present_image(e->d, e->fb0_color->image, e->fb0_color->format, e->fb0_width, e->fb0_height, &shown); },
                [](void *x) { vk_busy_collect(((GLExec *)x)->d); }, [](void *x, uint64_t serial, uint64_t *ns) { return vk_busy_take(((GLExec *)x)->d, serial, ns); }, [](void *x) { ((GLExec *)x)->d->win->pump(UINT32_MAX); }, &UPSCALERS};
    }
    Executor(const Executor &) = delete;
    operator const fgo_vk_gl *() const { return &gl; }
};
typedef Executor X;
VkFormat vk_format_of(uint32_t internal, bool *depth, bool *stencil, bool *compressed, bool *rgba4) {
    bool parts[4]; const VkFormat f = fgo_vk_format(internal, parts); if (f == VK_FORMAT_UNDEFINED) return f;
    bool *const out[4] = {depth, stencil, compressed, rgba4}; for (int k = 0; k < 4; ++k) if (out[k]) *out[k] = parts[k];
    return f;
}
fgo_status image_upload(GLExec *e, Texture *t, uint32_t level, int32_t x, int32_t y, int32_t z, uint32_t w, uint32_t h, uint32_t d, uint32_t format, uint32_t type, const void *pixels, uint64_t csize, bool compressed) {
    const State &s = e->s;
    const fgo_vk_texels p = {level, {x, y, z}, {w, h, d}, format, type, compressed, pixels, csize, s.unpack_alignment, s.unpack_row_length, s.unpack_skip_rows, s.unpack_skip_pixels, s.unpack_image_height, 0};
    return (fgo_status)fgo_vk_image_upload(X(e), t, &p);
}
bool obj_init(GLExec *e) { return fgo_vk_objects_init(X(e), e->d->desc.width, e->d->desc.height); }
void obj_shutdown(GLExec *e) { fgo_vk_objects_shutdown(X(e)); }
Texture *tex_get(GLExec *e, uint32_t name) { return fgo_vk_texture(e->objects, name); }
Texture *tex_create(GLExec *e, uint32_t name, uint32_t target) { return fgo_vk_texture_create(e->objects, name, target); }
bool tex_delete(GLExec *e, uint32_t name) { return fgo_vk_texture_delete(X(e), name); }
fgo_status tex_storage(GLExec *e, Texture *t, uint32_t levels, uint32_t internal, uint32_t w, uint32_t h, uint32_t d) {
    const uint32_t size[3] = {w, h, d}; return (fgo_status)fgo_vk_texture_storage(X(e), t, levels, internal, size);
}
fgo_status tex_show(GLExec *e, uint32_t name, uint32_t target, uint32_t of, uint32_t internal, uint32_t level, uint32_t levels, uint32_t layer, uint32_t layers) {
    const uint32_t a[2] = {level, levels}, b[2] = {layer, layers}; return (fgo_status)fgo_vk_texture_show(X(e), name, target, of, internal, a, b);
}
VkImageView tex_view(GLExec *e, Texture *t, uint32_t level, uint32_t levels, uint32_t layer, uint32_t layers, VkImageViewType type, VkImageAspectFlags aspect, VkFormat format) {
    const fgo_vk_part p = {level, levels, layer, layers, type, aspect, format}; return fgo_vk_texture_view(X(e), t, &p);
}
VkImageView tex_sampled_view(GLExec *e, Texture *t) { return !t || !t->allocated ? VK_NULL_HANDLE : t->view ? t->view : fgo_vk_texture_sampled_view(X(e), t); }
void tex_invalidate_view(GLExec *e, Texture *t) { fgo_vk_texture_forget_view(X(e), t); }
VkBufferView tex_texels(GLExec *e, Texture *t, VkBuffer b, uint64_t bytes, uint64_t generation) { return fgo_vk_texture_texels(X(e), t, b, bytes, generation); }
void tex_drop_texels(GLExec *e, Texture *t) { fgo_vk_texture_drop_texels(X(e), t); }
Texture *dummy_texture(GLExec *e, uint32_t dim, bool arrayed, bool shadow, uint32_t base) { return fgo_vk_texture_stand_in(X(e), dim, arrayed, shadow, base); }
void sampler_create(GLExec *e, uint32_t name) { fgo_vk_sampler_create(e->objects, name); }
bool sampler_delete(GLExec *e, uint32_t name) { return fgo_vk_sampler_delete(X(e), name); }
SamplerState *sampler_get(GLExec *e, uint32_t name) { return fgo_vk_sampler(e->objects, name); }
VkSampler sampler_for(GLExec *e, const SamplerState &s, bool integer) { return fgo_vk_sampler_for(X(e), &s, integer); }
uint64_t handle_get(GLExec *e, uint32_t texture, uint32_t sampler) { return fgo_vk_handle(X(e), texture, sampler); }
fgo_status handle_resident(GLExec *e, uint64_t handle, bool resident) { return (fgo_status)fgo_vk_handle_resident(X(e), handle, resident); }
bool handle_at(GLExec *e, uint64_t handle, TextureHandle *out) { return fgo_vk_handle_at(e->objects, handle, out); }
uint64_t handle_count(GLExec *e) { return fgo_vk_handle_count(e->objects); }

void draws_forget(GLExec *e, Program *p, bool again) { fgo_vk_draws_forget(X(e), p, again); }
fgo_status draw_arrays(GLExec *e, uint32_t mode, int32_t first, uint32_t count, uint32_t instances) { return (fgo_status)fgo_vk_draw_arrays(e, mode, first, count, instances); }
fgo_status draw_failure(GLExec *e) { return (fgo_status)fgo_vk_draw_failure(e); }
bool by_name(GLExec *e, uint32_t id, uint64_t offset, BufRef *r) { return fgo_vk_buffer_named(e, id, offset, r); }
bool by_address(GLExec *e, uint64_t address, uint64_t length, BufRef *r) { return fgo_vk_buffer_addressed(e, address, length, r); }
bool framebuffer_colors(GLExec *e, uint32_t name, uint32_t textures[8], uint32_t *count) { return fgo_vk_framebuffer_colors(X(e), name, textures, count); }
VkCommandBuffer cmd_of(GLExec *e) { return fgo_vk_pass_cmd(e); }
bool begin_rendering(GLExec *e) { return fgo_vk_pass_begin(e); }
void end_pass(GLExec *e, const char *reason) { if (!e->rendering) return; if (reason && !e->end_reason) e->end_reason = reason; fgo_vk_pass_end(e); }
Handler state_command(const char *name) { return fgo_vk_command(name); }
bool frame_open(GLExec *e) { return fgo_vk_frame_open(e); }
void frame_close(GLExec *e) { fgo_vk_frame_close(e); }
void frame_forget(GLExec *e) { fgo_vk_frame_forget(X(e)); }
fgo_status gl_call(GLExec *e, const char *name, const fgo_stream_args *a, uint64_t *r) { return (fgo_status)fgo_vk_frame_call(e, name, a, r); }
fgo_status gl_present(GLExec *e) { return (fgo_status)fgo_vk_frame_present(e); }
uint64_t gl_completed_presents(GLExec *e) { return fgo_vk_frames_completed(e); }
void gl_noted(GLExec *e, const char *reason, const char *text) { fgo_vk_noted(X(e), reason, text); }
fgo_status gl_fail(GLExec *e, const char *what) { return (fgo_status)fgo_vk_mistaken(X(e), what); }
void state_open(GLExec *e) { if ((void *)static_cast<CallState *>(e) != (void *)e) abort(); /* Rust has the address of both */ e->view = &(new Executor(e))->gl; }
void state_close(GLExec *e) { if (e->view) delete (Executor *)((char *)e->view - offsetof(Executor, gl)); e->view = nullptr; }
void programs_init(GLExec *e) { fgo_vk_programs_init(X(e)); }
void programs_shutdown(GLExec *e) { fgo_vk_programs_shutdown(X(e)); }
Shader *shader_get(GLExec *e, uint32_t name) { return fgo_vk_shader(e->programs, name); }
Shader *shader_create(GLExec *e, uint32_t name, uint32_t type) { return fgo_vk_shader_create(e->programs, name, type); }
void shader_source(GLExec *, Shader *s, const std::string &text) { fgo_vk_shader_source(s, text.data(), text.size()); }
fgo_status shader_compile(GLExec *e, Shader *s) { fgo_vk_shader_compile(X(e), s); return FGO_OK; }
bool shader_delete(GLExec *e, uint32_t name) { return fgo_vk_shader_delete(e->programs, name); }
Program *program_get(GLExec *e, uint32_t name) { return fgo_vk_program(e->programs, name); }
Program *program_create(GLExec *e, uint32_t name) { return fgo_vk_program_create(e->programs, name); }
bool program_delete(GLExec *e, uint32_t name) { return fgo_vk_program_delete(X(e), name); }
std::vector<Program *> program_list(GLExec *e) { std::vector<Program *> all(fgo_vk_program_list(e->programs, nullptr, 0)); fgo_vk_program_list(e->programs, all.data(), all.size()); return all; }
bool program_attach(GLExec *e, Program *p, Shader *s) { return fgo_vk_program_attach(e->programs, p, s->name); }
void program_detach(GLExec *, Program *p, uint32_t shader) { fgo_vk_program_detach(p, shader); }
fgo_status program_link(GLExec *e, Program *p) { fgo_vk_program_link(X(e), p); return FGO_OK; }
int32_t program_uniform_location(const Program *p, const char *name) { return p && p->linked && name ? fgo_vk_uniform_location(p, name) : -1; }
bool program_uniform_place(const Program *p, const char *name, UniformDest *out, uint32_t *count) { return fgo_vk_uniform_place(p, name, out, count); }
void program_set_uniform(GLExec *e, Program *p, int32_t location, uint32_t count, uint32_t components, uint32_t base, const void *data) {
    if (p && location >= 0 && data && !fgo_vk_uniform_set(p, (uint32_t)location, count, components, base, data)) fgo_vk_uniform_unknown(X(e), p, location);
}
VkPipeline pipeline_get(GLExec *e, Program *p, const std::string &key, const GraphicsDesc &g) {
    fgo_vk_pipeline d = {key.data(), key.size(), g.bindings.data(), g.attributes.data(), (uint32_t)g.bindings.size(), (uint32_t)g.attributes.size(), g.topology, g.patch_points, g.color_count, {}, g.depth, g.stencil, {},
                         g.polygon_mode, g.clip_mask, g.int_inputs_unsigned, g.int_inputs_signed, g.alpha_to_coverage, g.depth_clamp, g.diag_trivial_fs, 0};
    memcpy(d.colors, g.colors, sizeof d.colors); std::copy(g.blend, g.blend + 8, d.blend);
    return fgo_vk_pipeline_get(X(e), p, &d);
}
VkColorBlendEquationEXT blend_equation(const BlendState &b) { VkColorBlendEquationEXT q; fgo_vk_blend_equation(&b, &q); return q; }
VkPipeline compute_pipeline_get(GLExec *e, Program *p) { return fgo_vk_compute_pipeline_get(X(e), p); }
}
