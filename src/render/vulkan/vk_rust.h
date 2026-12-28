/* What the Rust pieces see of the C++ device (src/runtime-rs/src/vulkan/gpu.rs: Services, View). */
#ifndef FGO_VK_RUST_H
#define FGO_VK_RUST_H
#include "vk_internal.h"
extern "C" {
struct fgo_vk_place { VkBuffer buffer; uint64_t offset; void *mapped; }; /* of the upload ring */
struct fgo_vk_services {
    VkCommandBuffer (*cmd)(void *d);
    void (*end_rendering)(void *d);
    void (*barrier)(void *d, VkPipelineStageFlags2 src, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access);
    uint64_t (*recording_serial)(void *d);
    void (*poll)(void *d);
    uint32_t (*wait)(void *d, uint64_t serial);
    void (*idle)(void *d);
    int (*memory_type)(void *d, uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred);
    int (*allocate)(void *d, uint32_t pool, const VkMemoryRequirements *needs, int type, fgovk::Allocation *out, int address);
    void (*free)(void *d, fgovk::Allocation *);
    void (*retire)(void *d, VkBuffer, const fgovk::Allocation *);
    uint32_t (*finish)(void *d);
    int (*staging)(void *d, uint64_t bytes, uint64_t align, fgo_vk_place *);
    void (*defer)(void *d, void (*run)(void *), void *user);
    void (*drain)(void *d);
    uint32_t (*submit)(void *d);
    uint32_t (*wait_within)(void *d, uint64_t serial, uint64_t timeout, int *late);
    void (*name)(void *d, VkObjectType, uint64_t object, const char *);
};
struct fgo_vk_gpu {
    void *owner; const fgovk::Funcs *funcs; const fgo_vk_services *services;
    VkDevice device; fgo_diagnostics log; const uint64_t *completed; uint64_t *barriers;
    uint64_t presents; VkFormat swap_format; VkExtent2D swap_extent; VkImageUsageFlags swap_usage; float timestamp_period;
};
struct fgo_vk_window { uint32_t width, height, minimized, generation; };
struct fgo_vk_display_services {
    void (*window)(void *d, fgo_vk_window *);
    VkResult (*new_surface)(void *d, VkSurfaceKHR *);
    VkResult (*idle)(void *d);
    uint32_t (*submit)(void *d, VkSemaphore wait, VkSemaphore signal);
    VkResult (*submitted)(void *d, uint64_t serial);
    VkImage (*scale)(void *d, VkImage, VkFormat, uint32_t size[2], const uint32_t to[2]);
    VkImageLayout (*overlay)(void *d, VkCommandBuffer, VkImage, const VkRect2D *view);
    void (*released)(void *d);
    void (*shown)(void *d);
    void (*made)(void *d, uint32_t width, uint32_t height);
};
struct fgo_vk_display {
    void *owner; const fgo_vk_gpu *gpu; fgovk::Swapchain *state; const fgo_vk_display_services *services;
    VkInstance instance; VkPhysicalDevice physical; VkQueue queue; uint32_t family, keep_aspect;
};
}
namespace fgovk { fgo_vk_gpu vk_rust_gpu(Device *); }
#endif
