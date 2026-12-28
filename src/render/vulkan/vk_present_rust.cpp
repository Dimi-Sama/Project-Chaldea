/* The guest stream's thread, the command recorder, the overlay's compositor, the presentation scaler and the window's
 * pictures (vk_async.cpp, vk_recorder.cpp, vk_overlay.cpp, vk_scale.cpp, vk_swapchain.cpp) in Rust (src/runtime-rs/src/vulkan): the same functions for the rest of the renderer, over the Rust ones.
 *
 * Rust reads Funcs as it is, and the device through fgo_vk_gpu, whose layout is View's in gpu.rs. */
#include "vk_gl.h"
#include "vk_upscale.h"
#include "vk_glsl.h"
#include "vk_rust.h"
#include "vk_window.h"
#include <type_traits>

using namespace fgovk;
static_assert(std::is_standard_layout<Funcs>::value && std::is_standard_layout<Allocation>::value, "read by Rust");

extern "C" {
const char *fgo_vk_function_name(size_t at);

Recorder *fgo_vk_recorder_start(Funcs *table, int inline_mode);
void fgo_vk_recorder_stop(Recorder *, Funcs *table, uint64_t counts[2]);
void fgo_vk_recorder_flush(Recorder *);
void fgo_vk_recorder_wait_submitted(Recorder *, uint64_t serial);
VkResult fgo_vk_recorder_failure(const Recorder *);
void fgo_vk_recorder_begin(Recorder *, VkDevice, VkCommandPool, VkCommandBuffer);
void fgo_vk_recorder_submit(Recorder *, VkCommandBuffer, uint64_t serial, VkQueue, VkSemaphore timeline, VkSemaphore wait, VkSemaphore signal);
void fgo_vk_recorder_external(Recorder *, void (*run)(void *, VkCommandBuffer, const Funcs *), void (*drop)(void *), void *user);

typedef uint32_t (*fgo_vk_execute)(void *executor, const char *name, const fgo_stream_args *, uint64_t *result);
AsyncStream *fgo_vk_stream_start(fgo_vk_execute, void *executor, uint64_t bytes, uint32_t spins);
int fgo_vk_stream_defer(AsyncStream *, const char *name, const fgo_stream_args *);
void fgo_vk_stream_drain(AsyncStream *);
int fgo_vk_stream_on_thread(void);
void fgo_vk_stream_presented(AsyncStream *, GLExec *);
uint32_t fgo_vk_stream_failure(const AsyncStream *, const char **name);
void fgo_vk_stream_stop(AsyncStream *, StreamCounts *);

Overlay *fgo_vk_overlay_new(void);
uint32_t fgo_vk_overlay_set(Overlay *, const fgo_overlay_frame *);
int fgo_vk_overlay_draw(Overlay *, const fgo_vk_gpu *, VkCommandBuffer, VkImage, int32_t x, int32_t y, uint32_t w, uint32_t h);
int fgo_vk_overlay_wants_capture(const Overlay *, uint64_t present);
VkImageLayout fgo_vk_overlay_capture(Overlay *, const fgo_vk_gpu *, VkCommandBuffer, VkImage, VkImageLayout, uint64_t present);
void fgo_vk_overlay_after_present(Overlay *, const fgo_vk_gpu *, const char *dir);
void fgo_vk_overlay_swapchain_released(Overlay *, const fgo_vk_gpu *);
void fgo_vk_overlay_destroy(Overlay *, const fgo_vk_gpu *);

Scaler *fgo_vk_scaler_new(const fgo_vk_gpu *, const char *capture_dir, const char *fsr1_dir);
VkImage fgo_vk_scaler_scale(Scaler *, const fgo_vk_gpu *, VkImage, VkFormat, uint32_t size[2], uint32_t target_w, uint32_t target_h);
void fgo_vk_scaler_after_submit(Scaler *, const fgo_vk_gpu *);
void fgo_vk_scaler_destroy(Scaler *, const fgo_vk_gpu *);
}

static Device *of(void *d) { return (Device *)d; }
static const fgo_vk_services SERVICES = {
    [](void *d) { return vk_cmd(of(d)); },
    [](void *d) { vk_end_rendering(of(d)); },
    [](void *d, VkPipelineStageFlags2 src, VkAccessFlags2 sa, VkPipelineStageFlags2 dst, VkAccessFlags2 da) { vk_barrier(of(d), src, sa, dst, da); },
    [](void *d) { return vk_recording_serial(of(d)); },
    [](void *d) { vk_poll(of(d)); },
    [](void *d, uint64_t serial) { return (uint32_t)vk_wait(of(d), serial, UINT64_MAX, nullptr); },
    [](void *d) { vk_recorder_flush(of(d)); of(d)->fn.DeviceWaitIdle(of(d)->device); },
    [](void *d, uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) { return vk_memory_type(of(d), bits, required, preferred); },
    [](void *d, uint32_t pool, const VkMemoryRequirements *needs, int type, Allocation *out, int address) {
        return (int)vk_allocate(of(d), pool, *needs, type, out, address != 0); },
    [](void *d, Allocation *a) { vk_free(of(d), *a); },
    [](void *p, VkBuffer b, const Allocation *a) { Device *d = of(p); Allocation m = *a;
        vk_defer(d, [d, b, m]() mutable { d->fn.DestroyBuffer(d->device, b, nullptr); vk_free(d, m); }); },
    [](void *d) { const fgo_status s = vk_submit(of(d), VK_NULL_HANDLE, VK_NULL_HANDLE); return (uint32_t)(s ? s : vk_wait(of(d), of(d)->serial, UINT64_MAX, nullptr)); },
    [](void *d, uint64_t bytes, uint64_t align, fgo_vk_place *p) { return (int)vk_ring_alloc(of(d), bytes, align, &p->buffer, &p->offset, &p->mapped); },
    [](void *d, void (*run)(void *), void *user) { vk_defer(of(d), [run, user] { run(user); }); }, [](void *d) { vk_drain_deferred(of(d)); },
    [](void *d) { return (uint32_t)vk_submit(of(d), VK_NULL_HANDLE, VK_NULL_HANDLE); },
    [](void *d, uint64_t serial, uint64_t timeout, int *late) { bool timed = false; const fgo_status s = vk_wait(of(d), serial, timeout, &timed); *late = timed; return (uint32_t)s; },
    [](void *d, VkObjectType type, uint64_t object, const char *name) { vk_name(of(d), type, object, name); },
};
namespace fgovk {
fgo_vk_gpu vk_rust_gpu(Device *d) {
    return {d, &d->fn, &SERVICES, d->device, d->log, &d->completed, &d->barriers,
            d->present_count, d->swap_format, d->swap_extent, d->swap_usage, d->props.limits.timestampPeriod};
}
}
#define gpu vk_rust_gpu

namespace fgovk {
/* ---- recorder */
bool vk_recorder_start(Device *d, bool inline_mode) {
    Recorder *r = fgo_vk_recorder_start(&d->fn, inline_mode);
    if (r) d->rec = r;
    return r != nullptr;
}
void vk_recorder_stop(Device *d) {
    if (!d->rec) return;
    uint64_t n[2]; fgo_vk_recorder_stop(d->rec, &d->fn, n); d->rec = nullptr;
    char m[160]; snprintf(m, sizeof m, "Vulkan recording thread: %llu commands in %llu batches", (unsigned long long)n[0], (unsigned long long)n[1]);
    fgo_log(d->log, 0, m);
}
void vk_recorder_flush(Device *d) { if (d->rec) fgo_vk_recorder_flush(d->rec); }
void vk_recorder_wait_submitted(Device *d, uint64_t serial) { if (d->rec) fgo_vk_recorder_wait_submitted(d->rec, serial); }
VkResult vk_recorder_failure(Device *d) { return d->rec ? fgo_vk_recorder_failure(d->rec) : VK_SUCCESS; }
void vk_recorder_begin(Device *d, VkCommandPool pool, VkCommandBuffer cmd) { fgo_vk_recorder_begin(d->rec, d->device, pool, cmd); }
void vk_recorder_submit(Device *d, VkCommandBuffer cmd, uint64_t serial, VkSemaphore wait_binary, VkSemaphore signal_binary) {
    fgo_vk_recorder_submit(d->rec, cmd, serial, d->queue, d->timeline, wait_binary, signal_binary);
}
void vk_record_external(Device *d, std::function<void(VkCommandBuffer, const Funcs &)> f) {
    using F = std::function<void(VkCommandBuffer, const Funcs &)>;
    if (!d->rec) { f(vk_cmd(d), d->fn); return; }
    fgo_vk_recorder_external(d->rec, [](void *u, VkCommandBuffer cmd, const Funcs *fn) { (*(F *)u)(cmd, *fn); },
                             [](void *u) { delete (F *)u; }, new F(std::move(f)));
}

/* ---- the guest stream's thread */
/* For the guest's side (whole_boot.cpp): the queue of the process's one device, while there is one. */
static AsyncStream *lane_queue;
static bool stream_failure_named; /* one device per process */
void vk_stream_start(Device *d, GLExec *e, StreamCall call, size_t bytes) {
    /* FGO_VK_STREAM_SPIN: idle polls before the stream thread sleeps (default 2000, about 40 us; 0 sleeps at once) */
    const char *sp = getenv("FGO_VK_STREAM_SPIN"); const long spins = sp ? strtol(sp, nullptr, 10) : 2000;
    stream_failure_named = false;
    d->async = fgo_vk_stream_start((fgo_vk_execute)(void (*)(void))call, e, bytes, spins > 0 ? (uint32_t)spins : 0);
    lane_queue = d->async;
}
int vk_stream_defer(Device *d, const char *name, const fgo_stream_args *a) {
    return d->async && fgo_host_thread_id() == d->owner ? fgo_vk_stream_defer(d->async, name, a) : 0;
}
void vk_stream_drain(Device *d) { if (d->async) fgo_vk_stream_drain(d->async); }
void *vk_stream_lane_queue() { return lane_queue; }
void vk_stream_presented(Device *d, GLExec *e) { if (d->async) fgo_vk_stream_presented(d->async, e); }
bool vk_stream_on_thread(Device *d) { return d->async && fgo_vk_stream_on_thread(); }
fgo_status vk_stream_failure(Device *d, const char **name) {
    if (!d->async) return FGO_OK;
    const fgo_status s = (fgo_status)fgo_vk_stream_failure(d->async, name);
    if (s && stream_failure_named) *name = nullptr;
    if (s) stream_failure_named = true;
    return s;
}
void vk_stream_stop(Device *d, StreamCounts *c) { lane_queue = nullptr; fgo_vk_stream_stop(d->async, c); d->async = nullptr; }

/* ---- overlay */
static Overlay *overlay_of(Device *d) { if (!d->overlay) d->overlay = fgo_vk_overlay_new(); return d->overlay; }
fgo_status vk_overlay_set(Device *d, const fgo_overlay_frame *frame, fgo_overlay_target *target) {
    if (fgo_host_thread_id() != d->owner) return FGO_INVALID; /* the guest thread; no stream drain here */
    const fgo_status s = (fgo_status)fgo_vk_overlay_set(overlay_of(d), frame);
    if (s || !target) return s;
    *target = fgo_overlay_target{};
    target->view_width = d->overlay_view.width; target->view_height = d->overlay_view.height;
    target->swap_width = d->swap_extent.width; target->swap_height = d->swap_extent.height;
    target->frame_width = d->desc.width; target->frame_height = d->desc.height;
    target->presents = d->present_count; target->gpu_frame_ms = -1.0f;
    if (d->stream) target->gpu_frame_ms = d->stream->gpu_ms;
    snprintf(target->device, sizeof target->device, "%s", d->device_name.c_str());
    uint32_t mw = 0, mh = 0, ww = 0, wh = 0, hz = 0;
    if (d->win && d->win->monitor(&mw, &mh, &ww, &wh, &hz)) { target->display_width = mw; target->display_height = mh; target->display_hz = hz; }
    const uint32_t v = d->props.apiVersion;
    snprintf(target->api, sizeof target->api, "Vulkan %u.%u.%u", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
    snprintf(target->present_mode, sizeof target->present_mode, "%s",
             d->present_mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : d->present_mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : "fifo");
    return FGO_OK;
}
VkImageLayout vk_overlay_draw(Device *d, VkCommandBuffer cmd, VkImage dst, int32_t x, int32_t y, uint32_t w, uint32_t h) {
    d->overlay_view = {w, h};
    if (!d->overlay) return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    const fgo_vk_gpu g = gpu(d);
    if (!fgo_vk_overlay_draw(d->overlay, &g, cmd, dst, x, y, w, h)) return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    /* the executor must not believe its own pipeline is still bound in this command buffer */
    if (GLExec *e = d->stream) { e->bound_pipeline = VK_NULL_HANDLE; e->bound_layout = VK_NULL_HANDLE; for (auto &s : e->bound_sets) s = VK_NULL_HANDLE; }
    return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}
bool vk_overlay_wants_capture(Device *d, uint64_t present) { return d->overlay && fgo_vk_overlay_wants_capture(d->overlay, present); }
VkImageLayout vk_overlay_capture(Device *d, VkCommandBuffer cmd, VkImage dst, VkImageLayout layout, uint64_t present) {
    const fgo_vk_gpu g = gpu(d); return fgo_vk_overlay_capture(overlay_of(d), &g, cmd, dst, layout, present);
}
void vk_overlay_after_present(Device *d, const char *dir) { if (d->overlay) { const fgo_vk_gpu g = gpu(d); fgo_vk_overlay_after_present(d->overlay, &g, dir); } }
void vk_overlay_swapchain_released(Device *d) { if (d->overlay) { const fgo_vk_gpu g = gpu(d); fgo_vk_overlay_swapchain_released(d->overlay, &g); } }
void vk_overlay_destroy(Device *d) { if (d->overlay) { const fgo_vk_gpu g = gpu(d); fgo_vk_overlay_destroy(d->overlay, &g); d->overlay = nullptr; } }

/* ---- scaler */
bool vk_scaler_init(Device *d, const char *capture_dir) {
#ifdef FGO_HAS_FSR1
    const char *fsr1 = FGO_FSR1_DIR;
#else
    const char *fsr1 = nullptr;
#endif
    const fgo_vk_gpu g = gpu(d); d->scaler = fgo_vk_scaler_new(&g, capture_dir, fsr1); return d->scaler != nullptr;
}
VkImage vk_scaler_scale(Device *d, VkImage src, VkFormat fmt, uint32_t w, uint32_t h, uint32_t target_w, uint32_t target_h, uint32_t *out_w, uint32_t *out_h) {
    if (!d->scaler) return VK_NULL_HANDLE;
    const fgo_vk_gpu g = gpu(d); uint32_t size[2] = {w, h};
    const VkImage image = fgo_vk_scaler_scale(d->scaler, &g, src, fmt, size, target_w, target_h);
    if (image) { *out_w = size[0]; *out_h = size[1]; }
    return image;
}
void vk_scaler_after_submit(Device *d) { if (d->scaler) { const fgo_vk_gpu g = gpu(d); fgo_vk_scaler_after_submit(d->scaler, &g); } }
void vk_scaler_destroy(Device *d) { if (d->scaler) { const fgo_vk_gpu g = gpu(d); fgo_vk_scaler_destroy(d->scaler, &g); d->scaler = nullptr; } }

/* ---- the window's pictures */
struct fgo_vk_frame { VkImage image; VkFormat format; uint32_t width, height; };
extern "C" {
uint32_t fgo_vk_display_create(const fgo_vk_display *);
uint32_t fgo_vk_display_destroy(const fgo_vk_display *, int shutdown);
uint32_t fgo_vk_display_present(const fgo_vk_display *, const fgo_vk_frame *, int *presented);
}
static_assert(std::is_standard_layout<Swapchain>::value && sizeof(Swapchain) == 56 + 32 * 16 + 16 * 17 + 48, "as in swapchain.rs");
static const fgo_vk_display_services DISPLAY = {
    [](void *d, fgo_vk_window *w) { VkWindow *win = of(d)->win; win->client_size(&w->width, &w->height); w->minimized = win->minimized(); w->generation = win->surface_generation(); },
    [](void *p, VkSurfaceKHR *s) { Device *d = of(p); return d->win->create_surface(d->instance, d->fn.GetInstanceProcAddr, s); },
    [](void *p) { Device *d = of(p); vk_recorder_flush(d); return d->device ? d->fn.DeviceWaitIdle(d->device) : VK_SUCCESS; },
    [](void *d, VkSemaphore wait, VkSemaphore signal) { return (uint32_t)vk_submit(of(d), wait, signal); },
    [](void *d, uint64_t serial) { vk_recorder_wait_submitted(of(d), serial); return vk_recorder_failure(of(d)); },
    [](void *d, VkImage image, VkFormat format, uint32_t size[2], const uint32_t to[2]) { return vk_scaler_scale(of(d), image, format, size[0], size[1], to[0], to[1], &size[0], &size[1]); },
    [](void *p, VkCommandBuffer cmd, VkImage image, const VkRect2D *v) { Device *d = of(p);
        const VkImageLayout left = vk_overlay_draw(d, cmd, image, v->offset.x, v->offset.y, v->extent.width, v->extent.height);
        return vk_overlay_wants_capture(d, d->present_count + 1) ? vk_overlay_capture(d, cmd, image, left, d->present_count + 1) : left; },
    [](void *d) { vk_overlay_swapchain_released(of(d)); },
    [](void *p) { Device *d = of(p); vk_scaler_after_submit(d); d->present_count++; vk_overlay_after_present(d, d->capture_dir.c_str()); },
    [](void *d, uint32_t w, uint32_t h) { vk_swapchain_made(of(d), w, h); },
};
static fgo_vk_display display(Device *d, const fgo_vk_gpu *g) {
    return {d, g, &d->swap, &DISPLAY, d->instance, d->physical, d->queue, d->queue_family, d->preserve_aspect};
}
fgo_status vk_swapchain_create(Device *d) { const fgo_vk_gpu g = gpu(d); const fgo_vk_display v = display(d, &g); return (fgo_status)fgo_vk_display_create(&v); }
fgo_status vk_swapchain_destroy(Device *d, bool shutdown) { const fgo_vk_gpu g = gpu(d); const fgo_vk_display v = display(d, &g); return (fgo_status)fgo_vk_display_destroy(&v, shutdown); }
fgo_status vk_swapchain_present(Device *d, VkImage image, VkFormat format, uint32_t width, uint32_t height, bool *presented) {
    const fgo_vk_gpu g = gpu(d); const fgo_vk_display v = display(d, &g); const fgo_vk_frame f = {image, format, width, height}; int shown = 0;
    const fgo_status s = (fgo_status)fgo_vk_display_present(&v, &f, &shown); *presented = shown != 0; return s;
}
}
