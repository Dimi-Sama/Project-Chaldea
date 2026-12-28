/* The device's memory, the upload ring, the submissions and the guest's buffers (vk_memory.cpp, vk_ring.cpp, vk_submit.cpp,
 * vk_buffers.cpp) in Rust (src/runtime-rs/src/vulkan/memory.rs, ring.rs, submit.rs, buffers.rs): the same functions for the rest of the renderer. */
#include "vk_rust.h"
#include "vk_glsl.h"
#include "vk_upscale.h"
#include <type_traits>
namespace fgovk {
struct Memory;
extern "C" {
struct fgo_vk_memory_need { uint64_t bytes, align; uint32_t type, images, host, address; };
int fgo_vk_memory_type(const VkPhysicalDeviceMemoryProperties *, uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred);
Memory *fgo_vk_memory_new(void);
int fgo_vk_memory_allocate(Memory *, const Funcs *, VkDevice, const fgo_vk_memory_need *, Allocation *out);
void fgo_vk_memory_free(Memory *, const Funcs *, VkDevice, const Allocation *);
int fgo_vk_memory_has_address(const Memory *, const Allocation *);
void fgo_vk_memory_totals(const Memory *, uint64_t totals[3]);
uint64_t fgo_vk_memory_destroy(Memory *, const Funcs *, VkDevice);
struct fgo_vk_queue { Submissions *state; const Funcs *funcs; VkDevice device; VkQueue queue; Recorder *recorder; Ring *ring; fgo_diagnostics log; float timestamp_period; uint32_t family; };
void fgo_vk_queue_poll(const fgo_vk_queue *);
uint32_t fgo_vk_queue_wait(const fgo_vk_queue *, uint64_t serial, uint64_t timeout, int *timed_out);
VkCommandBuffer fgo_vk_queue_open(const fgo_vk_queue *);
uint32_t fgo_vk_queue_submit(const fgo_vk_queue *, VkSemaphore wait, VkSemaphore signal);
void fgo_vk_queue_collect(const fgo_vk_queue *);
uint32_t fgo_vk_queue_take(Submissions *, uint64_t serial, uint64_t *ns);
void fgo_vk_queue_defer(const fgo_vk_queue *, void (*run)(void *), void *user);
size_t fgo_vk_queue_deferred(const fgo_vk_queue *);
void fgo_vk_queue_run_deferred(const fgo_vk_queue *);
uint32_t fgo_vk_queue_start(const fgo_vk_queue *);
void fgo_vk_queue_release(const fgo_vk_queue *);
struct fgo_vk_opening {
    const Funcs *funcs; VkSurfaceKHR surface; fgo_diagnostics log;
    uint32_t (*upscalers)(const VkExtensionProperties *have, uint32_t have_count, const char **names, uint32_t count, uint32_t most); uint32_t surface_maintenance, zero;
};
struct fgo_vk_opened {
    VkPhysicalDevice physical; VkDevice device; VkPhysicalDeviceProperties properties; VkPhysicalDeviceMemoryProperties memory; VkPhysicalDeviceFeatures core;
    VkPhysicalDeviceVulkan11Features core11; VkPhysicalDeviceVulkan12Features core12; VkPhysicalDeviceVulkan13Features core13; uint32_t family;
    bool dynamic_blend, border_colors, float_atomics, float_atomic_add, byte_indices, maintenance5, present_fences, memory_budget, tiles;
};
uint32_t fgo_vk_device_open(const fgo_vk_opening *, VkInstance, fgo_vk_opened *);
int fgo_vk_device_host_memory(const VkPhysicalDeviceMemoryProperties *, const fgo_diagnostics *);
struct fgo_vk_asked {
    Funcs *funcs; fgo_diagnostics log; PFN_vkGetInstanceProcAddr loader; const char *const *extensions; uint32_t extension_count, zero;
    uint32_t (*upscalers)(const VkExtensionProperties *have, uint32_t have_count, const char **names, uint32_t count, uint32_t most); uint64_t *counts[2];
};
struct fgo_vk_instanced { VkInstance handle; Instance *state; void *library; bool surface_maintenance, validation; };
uint32_t fgo_vk_instance_open(const fgo_vk_asked *, fgo_vk_instanced *);
const char *fgo_vk_instance_libraries(const Instance *, int hooks);
int fgo_vk_instance_note_hooks(Instance *, const fgo_diagnostics *);
void fgo_vk_instance_close(Instance *, const Funcs *, const fgo_diagnostics *, VkInstance, VkSurfaceKHR);
const char *fgo_vk_device_functions(Funcs *, VkDevice);
void fgo_vk_name_object(const Funcs *, VkInstance, VkDevice, VkObjectType, uint64_t object, const char *name);
void fgo_vk_time_calls(Funcs *, uint64_t times[5], uint64_t calls[5]);
void fgo_vk_track_objects(Funcs *);
void fgo_vk_report_objects(const fgo_diagnostics *);
void fgo_vk_device_destroy(const Funcs *, VkDevice, const char *dump);
uint32_t fgo_vk_buffer_create(const fgo_vk_gpu *, uint64_t bytes, int cpu, VkMemoryPropertyFlags preferred, Buffer *);
uint32_t fgo_vk_buffer_write(const fgo_vk_gpu *, Buffer *, uint64_t offset, const void *from, uint64_t bytes);
uint32_t fgo_vk_buffer_read(const fgo_vk_gpu *, const Buffer *, uint64_t offset, void *to, uint64_t bytes);
uint32_t fgo_vk_buffer_copy(const fgo_vk_gpu *, Buffer *from, uint64_t at, Buffer *to, uint64_t to_at, uint64_t bytes);
uint64_t fgo_vk_buffer_address(const fgo_vk_gpu *, Buffer *);
int fgo_vk_ring_start(Ring *, const fgo_vk_gpu *, VkMemoryPropertyFlags preferred);
void fgo_vk_ring_release(Ring *, const fgo_vk_gpu *);
int fgo_vk_ring_take(Ring *, uint64_t bytes, uint64_t align, uint64_t serial, fgo_vk_place *);
int fgo_vk_ring_allocate(Ring *, const fgo_vk_gpu *, VkMemoryPropertyFlags preferred, uint64_t submitted, uint64_t bytes, uint64_t align, fgo_vk_place *);
}
static_assert(std::is_standard_layout<Allocation>::value && std::is_standard_layout<Ring>::value, "written by Rust");
static_assert(sizeof(RingChunk) == 88 && sizeof(Ring) == 64 * 88 + 16, "as in ring.rs");

int vk_memory_type(Device *d, uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) {
    return fgo_vk_memory_type(&d->memory, bits, required, preferred);
}
static void totals(Device *d) {
    uint64_t t[3]; fgo_vk_memory_totals(d->heap, t); d->allocated_bytes = t[0]; d->allocation_count = t[1]; d->allocated_high_water = t[2];
}
bool vk_allocate(Device *d, uint32_t pool, VkMemoryRequirements req, int type, Allocation *out, bool device_address) {
    if (type < 0 || !(req.memoryTypeBits & (1u << type))) return false;
    if (!d->heap) d->heap = fgo_vk_memory_new();
    uint64_t align = req.alignment ? req.alignment : 1;
    if (pool == POOL_IMAGE && d->props.limits.bufferImageGranularity > align) align = d->props.limits.bufferImageGranularity;
    const uint32_t host = (d->memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
    const fgo_vk_memory_need need = {req.size, align, (uint32_t)type, pool == POOL_IMAGE, host, device_address};
    const bool ok = fgo_vk_memory_allocate(d->heap, &d->fn, d->device, &need, out) != 0;
    totals(d); return ok;
}
void vk_free(Device *d, Allocation &a) {
    if (a.block) { fgo_vk_memory_free(d->heap, &d->fn, d->device, &a); totals(d); }
    a = Allocation();
}
bool vk_memory_has_address(Device *d, const Allocation &a) { return a.block && fgo_vk_memory_has_address(d->heap, &a); }
uint64_t vk_memory_release(Device *d) {
    if (!d->heap) return 0;
    const uint64_t used = fgo_vk_memory_destroy(d->heap, &d->fn, d->device); d->heap = nullptr; return used;
}

/* ---- ring */
static VkMemoryPropertyFlags staging(Device *d) {
    return d->staging_type >= 0 ? d->memory.memoryTypes[d->staging_type].propertyFlags : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}
bool vk_ring_start(Device *d) { const fgo_vk_gpu g = vk_rust_gpu(d); return fgo_vk_ring_start(&d->ring, &g, staging(d)) != 0; }
void vk_ring_release(Device *d) { const fgo_vk_gpu g = vk_rust_gpu(d); fgo_vk_ring_release(&d->ring, &g); }
bool vk_ring_alloc(Device *d, uint64_t bytes, uint64_t alignment, VkBuffer *buffer, uint64_t *offset, void **mapped) {
    if (!bytes) bytes = 1;
    if (alignment < 16) alignment = 16;
    fgo_vk_place p;
    if (!fgo_vk_ring_take(&d->ring, bytes, alignment, vk_recording_serial(d), &p)) {
        const fgo_vk_gpu g = vk_rust_gpu(d);
        if (!fgo_vk_ring_allocate(&d->ring, &g, staging(d), d->serial, bytes, alignment, &p)) return false;
    }
    *buffer = p.buffer; *offset = p.offset; *mapped = p.mapped; return true;
}

/* ---- submissions */
static_assert(std::is_standard_layout<Submissions>::value && sizeof(Submissions) == 24 + 32 * 8 + 8 + 24 + 8 + 16 * 264 + 8 + 24 + 8, "as in submit.rs");
static fgo_vk_queue queue(Device *d) {
    return {&d->sub, &d->fn, d->device, d->queue, d->rec, &d->ring, d->log, d->props.limits.timestampPeriod, d->queue_family};
}
void vk_poll(Device *d) { const fgo_vk_queue q = queue(d); fgo_vk_queue_poll(&q); }
fgo_status vk_wait(Device *d, uint64_t serial, uint64_t timeout_ns, bool *timed_out) {
    if (timed_out) *timed_out = false;
    if (serial <= d->completed) return FGO_OK;
    const fgo_vk_queue q = queue(d); int late = 0; const fgo_status s = (fgo_status)fgo_vk_queue_wait(&q, serial, timeout_ns, &late);
    if (timed_out) *timed_out = late != 0;
    return s;
}
VkCommandBuffer vk_cmd(Device *d) {
    if (d->sub.open_cmd) return d->sub.open_cmd;
    const fgo_vk_queue q = queue(d); return fgo_vk_queue_open(&q);
}
uint64_t vk_recording_serial(Device *d) { return d->sub.open_cmd ? d->sub.open_serial : d->serial + 1; }
fgo_status vk_submit(Device *d, VkSemaphore wait_binary, VkSemaphore signal_binary) {
    if (!d->sub.open_cmd) {
        if (!wait_binary && !signal_binary) return FGO_OK;
        if (!vk_cmd(d)) return FGO_DRIVER_ERROR;
    }
    vk_end_rendering(d);
    const fgo_vk_queue q = queue(d); return (fgo_status)fgo_vk_queue_submit(&q, wait_binary, signal_binary);
}
void vk_busy_collect(Device *d) { const fgo_vk_queue q = queue(d); fgo_vk_queue_collect(&q); }
uint32_t vk_busy_take(Device *d, uint64_t serial, uint64_t *ns) { return fgo_vk_queue_take(&d->sub, serial, ns); }
void vk_defer(Device *d, std::function<void()> f) {
    using F = std::function<void()>; const fgo_vk_queue q = queue(d);
    fgo_vk_queue_defer(&q, [](void *u) { F *f = (F *)u; (*f)(); delete f; }, new F(std::move(f)));
}
size_t vk_deferred_count(Device *d) { const fgo_vk_queue q = queue(d); return fgo_vk_queue_deferred(&q); }
void vk_run_deferred(Device *d) { const fgo_vk_queue q = queue(d); fgo_vk_queue_run_deferred(&q); }
fgo_status vk_submissions_start(Device *d) { const fgo_vk_queue q = queue(d); return (fgo_status)fgo_vk_queue_start(&q); }
void vk_submissions_release(Device *d) { const fgo_vk_queue q = queue(d); fgo_vk_queue_release(&q); }

/* ---- the guest's buffers */
static_assert(std::is_standard_layout<Buffer>::value && sizeof(Buffer) == 80, "as in buffers.rs");
fgo_status vk_buffer_create(Device *d, uint64_t bytes, bool cpu_visible, Buffer *b) {
    const fgo_vk_gpu g = vk_rust_gpu(d); const VkMemoryPropertyFlags best = d->host_buffer_type >= 0 ? d->memory.memoryTypes[d->host_buffer_type].propertyFlags : 0;
    return (fgo_status)fgo_vk_buffer_create(&g, bytes, cpu_visible, best, b);
}
fgo_status vk_buffer_write(Device *d, Buffer *b, uint64_t offset, const void *in, uint64_t bytes) {
    const fgo_vk_gpu g = vk_rust_gpu(d); return (fgo_status)fgo_vk_buffer_write(&g, b, offset, in, bytes);
}
fgo_status vk_buffer_copy(Device *d, Buffer *from, uint64_t from_offset, Buffer *to, uint64_t to_offset, uint64_t bytes) {
    const fgo_vk_gpu g = vk_rust_gpu(d); return (fgo_status)fgo_vk_buffer_copy(&g, from, from_offset, to, to_offset, bytes);
}
fgo_status vk_buffer_read(Device *d, Buffer *b, uint64_t offset, void *out, uint64_t bytes) {
    const fgo_vk_gpu g = vk_rust_gpu(d); return (fgo_status)fgo_vk_buffer_read(&g, b, offset, out, bytes);
}
uint64_t vk_buffer_address(Device *d, Buffer *b) { const fgo_vk_gpu g = vk_rust_gpu(d); return fgo_vk_buffer_address(&g, b); }

/* ---- the instance */
typedef void (*More)(const std::vector<VkExtensionProperties> &, std::vector<const char *> &);
template <More more> static uint32_t upscalers(const VkExtensionProperties *have, uint32_t have_count, const char **names, uint32_t count, uint32_t most) {
    std::vector<const char *> list(names, names + count); more({have, have + have_count}, list);
    if (list.size() > most) list.resize(most);
    for (size_t i = count; i < list.size(); ++i) names[i] = list[i];
    return (uint32_t)list.size();
}
fgo_status vk_instance_open(Device *d) {
    std::vector<const char *> extensions; d->win->instance_extensions(extensions);
    const fgo_vk_asked a = {&d->fn, d->log, d->win->loader(), extensions.data(), (uint32_t)extensions.size(), 0, upscalers<vk_upscale_instance_extensions>, {&d->validation_errors, &d->validation_warnings}};
    fgo_vk_instanced n;
    if (const fgo_status s = (fgo_status)fgo_vk_instance_open(&a, &n)) return s;
    d->instance = n.handle; d->kept = n.state; d->library = n.library; d->has_surface_maintenance1 = n.surface_maintenance; d->validation = n.validation;
    d->active_layers = fgo_vk_instance_libraries(d->kept, 0); d->overlay_hooks = fgo_vk_instance_libraries(d->kept, 1); return FGO_OK;
}
void vk_instance_close(Device *d) {
    if (d->kept) fgo_vk_instance_close(d->kept, &d->fn, &d->log, d->instance, d->surface);
    d->kept = nullptr; d->instance = VK_NULL_HANDLE; d->surface = VK_NULL_HANDLE;
}
void vk_note_hooks(Device *d) { if (d->kept && fgo_vk_instance_note_hooks(d->kept, &d->log)) d->overlay_hooks = fgo_vk_instance_libraries(d->kept, 1); }
const char *vk_device_functions(Device *d) { return fgo_vk_device_functions(&d->fn, d->device); }
void vk_name(Device *d, VkObjectType type, uint64_t handle, const char *name) { if (d->validation && handle) fgo_vk_name_object(&d->fn, d->instance, d->device, type, handle, name); }

/* ---- diagnostics */
uint64_t vk_call_ticks[5], vk_call_counts[5], vk_call_tsc0; int64_t vk_call_qpc0;
void vk_time_calls(Device *d) {
    fgo_vk_time_calls(&d->fn, vk_call_ticks, vk_call_counts); vk_call_qpc0 = (int64_t)fgo_host_ticks(); vk_call_tsc0 = __rdtsc(); d->call_timing = true;
    fgo_log(d->log, 1, "FGO_VK_CALL_TIMING=1: driver call time is measured (measurement run)");
}
void vk_track_objects(Device *d) { fgo_vk_track_objects(&d->fn); fgo_log(d->log, 1, "FGO_VK_TRACK_OBJECTS=1: device objects are tracked (diagnostics)"); }
void vk_report_objects(Device *d) { fgo_vk_report_objects(&d->log); }
void vk_device_destroy(Device *d) { fgo_vk_device_destroy(&d->fn, d->device, d->shutdown_dump_path.empty() ? nullptr : d->shutdown_dump_path.c_str()); }

/* ---- the device */
fgo_status vk_device_open(Device *d) {
    const fgo_vk_opening o = {&d->fn, d->surface, d->log, upscalers<vk_upscale_device_extensions>, d->has_surface_maintenance1, 0}; fgo_vk_opened n;
    if (const fgo_status s = (fgo_status)fgo_vk_device_open(&o, d->instance, &n)) return s;
    d->physical = n.physical; d->device = n.device; d->props = n.properties; d->memory = n.memory; d->device_name = n.properties.deviceName; d->queue_family = n.family;
    d->f10 = n.core; d->f11 = n.core11; d->f12 = n.core12; d->f13 = n.core13; glsl_lower_int64 = !n.core.shaderInt64;
    d->has_eds3 = n.dynamic_blend; d->has_custom_border = n.border_colors; d->has_atomic_float = n.float_atomics; d->float_atomic_add = n.float_atomic_add; d->has_index_uint8 = n.byte_indices;
    d->has_maintenance5 = n.maintenance5; d->has_present_fences = n.present_fences; d->has_memory_budget = n.memory_budget; d->has_tiles = n.tiles;
    return FGO_OK;
}
int vk_device_host_memory(Device *d) { return fgo_vk_device_host_memory(&d->memory, &d->log); }
}
