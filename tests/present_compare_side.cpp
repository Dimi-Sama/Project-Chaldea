/* One version of the recorder, the overlay's compositor and the scaler, for present_compare.cpp. Compiled twice: as it is
 * (Rust, through vk_present_rust.cpp), and with -Dfgovk=fgovk_cxx -DREFERENCE beside the C++ files compiled the same way,
 * whose calls to the backend go to the one real backend: both versions see the same device structure. */
#include "present_compare.h"
#include "vk_gl.h"
#include "vk_upscale.h"
#include "vk_glsl.h"
using namespace fgovk;
#ifdef REFERENCE
#define B compare_backend()
namespace fgovk {
void vk_end_rendering(Device *d) { B->end_rendering(d); }
void vk_barrier(Device *d, VkPipelineStageFlags2 a, VkAccessFlags2 b, VkPipelineStageFlags2 c, VkAccessFlags2 e) { B->barrier(d, a, b, c, e); }
int vk_memory_type(Device *d, uint32_t bits, VkMemoryPropertyFlags r, VkMemoryPropertyFlags p) { return B->memory_type(d, bits, r, p); }
bool vk_allocate(Device *d, uint32_t pool, VkMemoryRequirements req, int type, Allocation *out, bool address) { return B->allocate(d, pool, &req, type, out, address); }
void vk_free(Device *d, Allocation &a) { B->free(d, &a); }
fgo_status vk_result(Device *d, VkResult r, const char *op) { return (fgo_status)B->result(d, r, op); }
void gl_note(GLExec *e, const char *reason, const char *f, ...) { char b[900]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); B->note(e, reason, b); }
void vk_drain_deferred(Device *d) { if (d->sub.open_cmd) vk_submit(d, VK_NULL_HANDLE, VK_NULL_HANDLE); vk_recorder_flush(d); d->fn.DeviceWaitIdle(d->device); vk_poll(d); vk_run_deferred(d); } /* vk_backend.cpp */
fgo_status gl_fail(GLExec *e, const char *what) { return (fgo_status)B->fail(e, what); }
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &have, std::vector<const char *> &enable) { B->upscalers(have, enable); }
void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &, std::vector<const char *> &) {}
void vk_swapchain_made(Device *d, uint32_t w, uint32_t h) { B->made(d, w, h); }
}
#define SIDE compare_side_cxx
#else
#define SIDE compare_side_rust
namespace fgovk { void *vk_stream_lane_queue(); }
extern "C" int fgo_vk_stream_lane(void *, const char *, uint32_t, uint64_t, uint64_t, uint64_t, uint64_t, const uint64_t *);
#endif
static Device *D(void *d) { return (Device *)d; }
static GLExec *E(void *e) { return (GLExec *)e; }
const Side *SIDE() {
    static const Side side = {
        [](void *d, bool *pairs) { const fgo_status s = vk_device_open(D(d)); *pairs = glsl_lower_int64; return (uint32_t)s; }, [](void *d) { return vk_device_host_memory(D(d)); },
        [](void *d) { return (uint32_t)vk_swapchain_create(D(d)); }, [](void *d, bool end) { return (uint32_t)vk_swapchain_destroy(D(d), end); },
        [](void *d, VkImage i, VkFormat f, uint32_t w, uint32_t h, bool *shown) { return (uint32_t)vk_swapchain_present(D(d), i, f, w, h, shown); },
        [](void *d, uint64_t n, bool cpu, void *b) { return (uint32_t)vk_buffer_create(D(d), n, cpu, (Buffer *)b); },
        [](void *d, void *b, uint64_t o, const void *in, uint64_t n) { return (uint32_t)vk_buffer_write(D(d), (Buffer *)b, o, in, n); },
        [](void *d, void *a, uint64_t o, void *b, uint64_t t, uint64_t n) { return (uint32_t)vk_buffer_copy(D(d), (Buffer *)a, o, (Buffer *)b, t, n); },
        [](void *d, void *b, uint64_t o, void *out, uint64_t n) { return (uint32_t)vk_buffer_read(D(d), (Buffer *)b, o, out, n); }, [](void *d, void *b) { return vk_buffer_address(D(d), (Buffer *)b); },
        [](void *d) { return (uint32_t)vk_submissions_start(D(d)); }, [](void *d) { vk_submissions_release(D(d)); }, [](void *d) { return vk_cmd(D(d)); },
        [](void *d, VkSemaphore w, VkSemaphore g) { return (uint32_t)vk_submit(D(d), w, g); }, [](void *d) { vk_poll(D(d)); },
        [](void *d, uint64_t s, uint64_t t, bool *late) { return (uint32_t)vk_wait(D(d), s, t, late); }, [](void *d) { return vk_recording_serial(D(d)); },
        [](void *d, std::function<void()> f) { vk_defer(D(d), std::move(f)); }, [](void *d) { return vk_deferred_count(D(d)); }, [](void *d) { vk_run_deferred(D(d)); },
        [](void *d) { vk_busy_collect(D(d)); }, [](void *d, uint64_t s, uint64_t *ns) { return vk_busy_take(D(d), s, ns); },
        [](void *d) { return vk_ring_start(D(d)); }, [](void *d, uint64_t n, uint64_t a, VkBuffer *b, uint64_t *o, void **m) { return vk_ring_alloc(D(d), n, a, b, o, m); }, [](void *d) { vk_ring_release(D(d)); },
        [](void *d, void *e, Execute f, size_t n) { vk_stream_start(D(d), (GLExec *)e, (StreamCall)(void (*)(void))f, n); },
        [](void *d, const char *n, const fgo_stream_args *a) { return vk_stream_defer(D(d), n, a); },
#ifdef REFERENCE
        [](void *d, const char *n, uint32_t, const uint64_t *i) { fgo_stream_args a{}; memcpy(a.i, i, sizeof a.i); return vk_stream_defer(D(d), n, &a); },
#else
        [](void *, const char *n, uint32_t arguments, const uint64_t *i) { return fgo_vk_stream_lane(vk_stream_lane_queue(), n, arguments, i[0], i[1], i[2], i[3], i + 4); },
#endif
        [](void *d) { vk_stream_drain(D(d)); },
        [](void *d) { return vk_stream_on_thread(D(d)); }, [](void *d, const char **n) { return (uint32_t)vk_stream_failure(D(d), n); },
        [](void *d, uint64_t *c) { vk_stream_stop(D(d), (StreamCounts *)c); },
        [](void *d, bool in) { return vk_recorder_start(D(d), in); }, [](void *d) { vk_recorder_stop(D(d)); }, [](void *d) { vk_recorder_flush(D(d)); },
        [](void *d, uint64_t s) { vk_recorder_wait_submitted(D(d), s); }, [](void *d) { return vk_recorder_failure(D(d)); },
        [](void *d, VkCommandPool p, VkCommandBuffer c) { vk_recorder_begin(D(d), p, c); },
        [](void *d, VkCommandBuffer c, uint64_t s, VkSemaphore w, VkSemaphore g) { vk_recorder_submit(D(d), c, s, w, g); },
        [](void *d, External f, int n) { std::vector<int> owned(3, n); /* the function is destroyed after its call */
            vk_record_external(D(d), [f, owned](VkCommandBuffer c, const Funcs &fn) { f(c, &fn, owned[2]); }); },
        [](void *d, const fgo_overlay_frame *f, fgo_overlay_target *t) { return (uint32_t)vk_overlay_set(D(d), f, t); },
        [](void *d, VkCommandBuffer c, VkImage i, int32_t x, int32_t y, uint32_t w, uint32_t h) { return vk_overlay_draw(D(d), c, i, x, y, w, h); },
        [](void *d, uint64_t p) { return vk_overlay_wants_capture(D(d), p); },
        [](void *d, VkCommandBuffer c, VkImage i, VkImageLayout l, uint64_t p) { return vk_overlay_capture(D(d), c, i, l, p); },
        [](void *d, const char *dir) { vk_overlay_after_present(D(d), dir); }, [](void *d) { vk_overlay_swapchain_released(D(d)); },
        [](void *d) { vk_overlay_destroy(D(d)); },
        [](void *d, const char *dir) { return vk_scaler_init(D(d), dir); },
        [](void *d, VkImage i, VkFormat f, uint32_t w, uint32_t h, uint32_t tw, uint32_t th, uint32_t *ow, uint32_t *oh) { return vk_scaler_scale(D(d), i, f, w, h, tw, th, ow, oh); },
        [](void *d) { vk_scaler_after_submit(D(d)); }, [](void *d) { vk_scaler_destroy(D(d)); },
        [](uint32_t f, bool *a, bool *b, bool *c, bool *d) { return vk_format_of(f, a, b, c, d); }, [](void *e) { return obj_init(E(e)); }, [](void *e) { obj_shutdown(E(e)); },
        [](void *e, uint32_t n) { return (void *)tex_get(E(e), n); }, [](void *e, uint32_t n, uint32_t t) { return (void *)tex_create(E(e), n, t); }, [](void *e, uint32_t n) { return tex_delete(E(e), n); },
        [](void *e, void *t, uint32_t n, uint32_t f, uint32_t w, uint32_t h, uint32_t d) { return (uint32_t)tex_storage(E(e), (Texture *)t, n, f, w, h, d); },
        [](void *e, void *t, uint32_t n, const int32_t at[3], const uint32_t s[3], uint32_t f, uint32_t k, const void *p, uint64_t b, bool c) {
            return (uint32_t)image_upload(E(e), (Texture *)t, n, at[0], at[1], at[2], s[0], s[1], s[2], f, k, p, b, c); },
        [](void *e, uint32_t n, uint32_t t, uint32_t o, uint32_t f, uint32_t l, uint32_t ln, uint32_t a, uint32_t an) { return (uint32_t)tex_show(E(e), n, t, o, f, l, ln, a, an); },
        [](void *e, void *t, uint32_t l, uint32_t ln, uint32_t a, uint32_t an, VkImageViewType k, VkImageAspectFlags p, VkFormat f) { return tex_view(E(e), (Texture *)t, l, ln, a, an, k, p, f); },
        [](void *e, void *t) { return tex_sampled_view(E(e), (Texture *)t); }, [](void *e, void *t) { tex_invalidate_view(E(e), (Texture *)t); },
        [](void *e, void *t, VkBuffer b, uint64_t n, uint64_t g) { return tex_texels(E(e), (Texture *)t, b, n, g); }, [](void *e, void *t) { tex_drop_texels(E(e), (Texture *)t); },
        [](void *e, uint32_t dim, bool a, bool s, uint32_t b) { return (void *)dummy_texture(E(e), dim, a, s, b); },
        [](void *e, uint32_t n) { sampler_create(E(e), n); }, [](void *e, uint32_t n) { return sampler_delete(E(e), n); }, [](void *e, uint32_t n) { return (void *)sampler_get(E(e), n); },
        [](void *e, const void *s, bool n) { return sampler_for(E(e), *(const SamplerState *)s, n); }, [](void *e, uint32_t t, uint32_t s) { return handle_get(E(e), t, s); },
        [](void *e, uint64_t h, bool r) { return (uint32_t)handle_resident(E(e), h, r); }, [](void *e, uint64_t h, void *out) { return handle_at(E(e), h, (TextureHandle *)out); }, [](void *e) { return handle_count(E(e)); },
        [](const char *cache, bool a, bool b, int h, int r) { glsl_init(); glsl_set_cache_dir(cache); glsl_emulate_float_atomics = a; glsl_lower_int64 = b; glsl_uniform_handles = h; glsl_shader_opt = r; }, [](void *e) { programs_init(E(e)); }, [](void *e) { programs_shutdown(E(e)); },
        [](void *e, uint32_t n) { return (void *)shader_get(E(e), n); }, [](void *e, uint32_t n, uint32_t t) { return (void *)shader_create(E(e), n, t); }, [](void *e, void *s, const std::string &t) { shader_source(E(e), (Shader *)s, t); },
        [](void *e, void *s) { return (uint32_t)shader_compile(E(e), (Shader *)s); }, [](void *e, uint32_t n) { return shader_delete(E(e), n); },
        [](void *e, uint32_t n) { return (void *)program_get(E(e), n); }, [](void *e, uint32_t n) { return (void *)program_create(E(e), n); }, [](void *e, uint32_t n) { return program_delete(E(e), n); },
        [](void *e) { std::vector<void *> all; for (Program *p : program_list(E(e))) all.push_back(p); return all; },
        [](void *e, void *p, void *s) { return program_attach(E(e), (Program *)p, (Shader *)s); }, [](void *e, void *p, uint32_t s) { program_detach(E(e), (Program *)p, s); }, [](void *e, void *p) { return (uint32_t)program_link(E(e), (Program *)p); },
        [](const void *p, const char *n) { return program_uniform_location((const Program *)p, n); }, [](void *e, void *p, int32_t l, uint32_t n, uint32_t c, uint32_t b, const void *v) { program_set_uniform(E(e), (Program *)p, l, n, c, b, v); },
        [](const void *p, const char *n, void *out, uint32_t *count) { return program_uniform_place((const Program *)p, n, (UniformDest *)out, count); },
        [](void *e) { state_open(E(e)); }, [](void *e) { state_close(E(e)); }, [](const char *n) { return (Command)(void (*)(void))state_command(n); },
        [](void *e, void *p, const std::string &k, const void *g) { return pipeline_get(E(e), (Program *)p, k, *(const GraphicsDesc *)g); }, [](void *e, void *p) { return compute_pipeline_get(E(e), (Program *)p); },
    };
    return &side;
}
