/* One version of the guest executor for stream_compare.cpp. Compiled twice: as it is (what the player gets: C++ and Rust),
 * and with -Dfgovk=fgovk_cxx -DREFERENCE beside the C++ files compiled the same way. */
#include "stream_compare.h"
#include "vk_gl.h"
#include "vk_upscale.h"
using namespace fgovk;
#ifdef REFERENCE
#define B stream_backend()
namespace fgovk {
/* vk_backend.cpp, for this namespace */
static EndRenderingFn end_rendering_fn;
void vk_set_end_rendering(Device *, EndRenderingFn f) { end_rendering_fn = f; }
void vk_end_rendering(Device *d) { if (end_rendering_fn && d->stream) end_rendering_fn(d->stream); }
void vk_barrier(Device *d, VkPipelineStageFlags2 src, VkAccessFlags2 sa, VkPipelineStageFlags2 dst, VkAccessFlags2 da) {
    VkCommandBuffer cmd = vk_cmd(d); if (!cmd) return; vk_end_rendering(d); VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2}; mb.srcStageMask = src; mb.srcAccessMask = sa; mb.dstStageMask = dst; mb.dstAccessMask = da;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; di.memoryBarrierCount = 1; di.pMemoryBarriers = &mb; d->fn.CmdPipelineBarrier2(cmd, &di); d->barriers++; }
void vk_drain_deferred(Device *d) { if (d->sub.open_cmd) vk_submit(d, VK_NULL_HANDLE, VK_NULL_HANDLE); vk_recorder_flush(d); d->fn.DeviceWaitIdle(d->device); vk_poll(d); vk_run_deferred(d); }
Buffer *vk_buffer_of(Device *, fgo_device *dev, fgo_id id) { return (Buffer *)fgo_device_payload(dev, id, FGO_KIND_BUFFER); }
fgo_status vk_present_image(Device *d, VkImage image, VkFormat format, uint32_t w, uint32_t h, bool *shown) { return vk_swapchain_present(d, image, format, w, h, shown); }
void vk_swapchain_made(Device *, uint32_t, uint32_t) {}
int vk_memory_type(Device *d, uint32_t bits, VkMemoryPropertyFlags r, VkMemoryPropertyFlags p) { return B->memory_type(d, bits, r, p); }
bool vk_allocate(Device *d, uint32_t pool, VkMemoryRequirements req, int type, Allocation *out, bool address) { return B->allocate(d, pool, &req, type, out, address); }
void vk_free(Device *d, Allocation &a) { B->free(d, &a); }
fgo_status vk_result(Device *d, VkResult r, const char *op) { return (fgo_status)B->result(d, r, op); }
/* the test's upscaler, not the vendors' */
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &, std::vector<const char *> &) {}
void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &, std::vector<const char *> &) {}
const char *upscaler_name(int kind) { return stream_upscaler_name(kind); }
UpscaleBackend *upscale_create_fsr2(Device *, std::string *w) { return (UpscaleBackend *)stream_upscaler(UPSCALER_FSR2, 0, w); }
UpscaleBackend *upscale_create_ffx(Device *, std::string *w) { return (UpscaleBackend *)stream_upscaler(UPSCALER_FFX, 0, w); }
UpscaleBackend *upscale_create_dlss(Device *, uint32_t q, std::string *w) { return (UpscaleBackend *)stream_upscaler(UPSCALER_DLSS, q, w); }
}
#define SIDE stream_side_cxx
#else
#define SIDE stream_side_rust
#endif
static Device *D(void *d) { return (Device *)d; }
static GLExec *E(void *e) { return (GLExec *)e; }
const StreamSide *SIDE() {
    static const StreamSide side = {
        [](void *d, fgo_device *dev, const char *dir) { return (void *)gl_open(D(d), dev, dir); }, [](void *e, const char *n, const fgo_stream_args *a, uint64_t *r) { return (uint32_t)gl_call(E(e), n, a, r); },
        [](void *e) { return (uint32_t)gl_present(E(e)); }, [](void *e, fgo_stream_stats *s) { gl_stats(E(e), s); }, [](void *e) { return gl_completed_presents(E(e)); }, [](void *e) { gl_close(E(e)); },
        [](void *d) { return vk_ring_start(D(d)); }, [](void *d) { vk_ring_release(D(d)); }, [](void *d) { return (uint32_t)vk_submit(D(d), VK_NULL_HANDLE, VK_NULL_HANDLE); }, [](void *d) { vk_poll(D(d)); },
        [](void *d, std::function<void()> f) { vk_defer(D(d), std::move(f)); }, [](void *d) { vk_run_deferred(D(d)); },
        [](void *d, uint64_t n, bool cpu, void *b) { return (uint32_t)vk_buffer_create(D(d), n, cpu, (Buffer *)b); }, [](void *d, void *b, uint64_t o, const void *in, uint64_t n) { return (uint32_t)vk_buffer_write(D(d), (Buffer *)b, o, in, n); },
        [](void *d, void *b, uint64_t o, void *out, uint64_t n) { return (uint32_t)vk_buffer_read(D(d), (Buffer *)b, o, out, n); },
        [](void *d, void *a, uint64_t o, void *b, uint64_t t, uint64_t n) { return (uint32_t)vk_buffer_copy(D(d), (Buffer *)a, o, (Buffer *)b, t, n); }, [](void *d, void *b) { return vk_buffer_address(D(d), (Buffer *)b); },
    };
    return &side;
}
