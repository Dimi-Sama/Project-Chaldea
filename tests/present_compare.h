/* What present_compare.cpp and its two sides share (present_compare_side.cpp). No type of the renderer's namespace: the
 * two sides have it under two names. */
#ifndef PRESENT_COMPARE_H
#define PRESENT_COMPARE_H
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <functional>
#include <string>
#include <vector>
extern "C" {
#include "graphics.h"
}
typedef void (*External)(VkCommandBuffer, const void *funcs, int);
typedef uint32_t (*Execute)(void *executor, const char *name, const fgo_stream_args *, uint64_t *result);
typedef uint32_t (*Command)(void *executor, const fgo_stream_args *, uint64_t *result);
struct Side {
    uint32_t (*device_open)(void *, bool *pairs); int (*host_memory)(void *);
    uint32_t (*display_create)(void *); uint32_t (*display_destroy)(void *, bool); uint32_t (*display_present)(void *, VkImage, VkFormat, uint32_t, uint32_t, bool *);
    uint32_t (*buffer_create)(void *, uint64_t bytes, bool cpu, void *out); uint32_t (*buffer_write)(void *, void *, uint64_t, const void *, uint64_t); uint32_t (*buffer_copy)(void *, void *, uint64_t, void *, uint64_t, uint64_t);
    uint32_t (*buffer_read)(void *, void *, uint64_t, void *, uint64_t); uint64_t (*buffer_address)(void *, void *);
    uint32_t (*submissions_start)(void *); void (*submissions_release)(void *); VkCommandBuffer (*cmd)(void *); uint32_t (*submit)(void *, VkSemaphore wait, VkSemaphore signal); void (*poll)(void *);
    uint32_t (*wait)(void *, uint64_t serial, uint64_t timeout, bool *late); uint64_t (*recording_serial)(void *); void (*defer)(void *, std::function<void()>); size_t (*deferred)(void *); void (*run_deferred)(void *);
    void (*collect)(void *); uint32_t (*take)(void *, uint64_t serial, uint64_t *ns);
    bool (*ring_start)(void *); bool (*ring_alloc)(void *, uint64_t bytes, uint64_t align, VkBuffer *, uint64_t *offset, void **mapped); void (*ring_release)(void *);
    void (*stream_start)(void *, void *executor, Execute, size_t bytes); int (*stream_defer)(void *, const char *, const fgo_stream_args *); int (*stream_lane)(void *, const char *, uint32_t arguments, const uint64_t *); /* C++: the ordinary way */ void (*stream_drain)(void *);
    bool (*stream_on_thread)(void *); uint32_t (*stream_failure)(void *, const char **); void (*stream_stop)(void *, uint64_t counts[6]);
    bool (*recorder_start)(void *, bool inline_mode); void (*recorder_stop)(void *); void (*recorder_flush)(void *);
    void (*recorder_wait_submitted)(void *, uint64_t); VkResult (*recorder_failure)(void *);
    void (*recorder_begin)(void *, VkCommandPool, VkCommandBuffer);
    void (*recorder_submit)(void *, VkCommandBuffer, uint64_t, VkSemaphore, VkSemaphore); void (*external)(void *, External, int);
    uint32_t (*overlay_set)(void *, const fgo_overlay_frame *, fgo_overlay_target *);
    VkImageLayout (*overlay_draw)(void *, VkCommandBuffer, VkImage, int32_t, int32_t, uint32_t, uint32_t);
    bool (*overlay_wants)(void *, uint64_t); VkImageLayout (*overlay_capture)(void *, VkCommandBuffer, VkImage, VkImageLayout, uint64_t);
    void (*overlay_after)(void *, const char *dir); void (*overlay_released)(void *); void (*overlay_destroy)(void *);
    bool (*scaler_init)(void *, const char *dir);
    VkImage (*scaler_scale)(void *, VkImage, VkFormat, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, uint32_t *);
    void (*scaler_after)(void *); void (*scaler_destroy)(void *);
    /* the guest's objects (vk_gl.h); `e` is an executor, `t` a texture of it */
    VkFormat (*format)(uint32_t internal, bool *depth, bool *stencil, bool *compressed, bool *rgba4); bool (*objects_init)(void *e); void (*objects_shutdown)(void *e);
    void *(*texture)(void *e, uint32_t name); void *(*texture_create)(void *e, uint32_t name, uint32_t target); bool (*texture_delete)(void *e, uint32_t name);
    uint32_t (*texture_storage)(void *e, void *t, uint32_t levels, uint32_t internal, uint32_t w, uint32_t h, uint32_t d);
    uint32_t (*texture_upload)(void *e, void *t, uint32_t level, const int32_t at[3], const uint32_t size[3], uint32_t format, uint32_t type, const void *pixels, uint64_t compressed_bytes, bool compressed);
    uint32_t (*texture_show)(void *e, uint32_t name, uint32_t target, uint32_t of, uint32_t internal, uint32_t level, uint32_t levels, uint32_t layer, uint32_t layers);
    VkImageView (*texture_view)(void *e, void *t, uint32_t level, uint32_t levels, uint32_t layer, uint32_t layers, VkImageViewType, VkImageAspectFlags, VkFormat); VkImageView (*texture_sampled_view)(void *e, void *t); void (*texture_invalidate)(void *e, void *t);
    VkBufferView (*texture_texels)(void *e, void *t, VkBuffer, uint64_t bytes, uint64_t generation); void (*texture_drop_texels)(void *e, void *t); void *(*texture_dummy)(void *e, uint32_t dim, bool arrayed, bool shadow, uint32_t base);
    void (*sampler_create)(void *e, uint32_t name); bool (*sampler_delete)(void *e, uint32_t name); void *(*sampler)(void *e, uint32_t name); VkSampler (*sampler_for)(void *e, const void *state, bool integer);
    uint64_t (*handle)(void *e, uint32_t texture, uint32_t sampler); uint32_t (*handle_resident)(void *e, uint64_t handle, bool resident); bool (*handle_at)(void *e, uint64_t handle, void *out); uint64_t (*handle_count)(void *e);
    /* the guest's programs; `p` is a program of it, `g` a GraphicsDesc */
    void (*translation)(const char *cache, bool float_atomics, bool int64, int handles, int rewrites); void (*programs_init)(void *e); void (*programs_shutdown)(void *e);
    void *(*shader)(void *e, uint32_t name); void *(*shader_create)(void *e, uint32_t name, uint32_t type); void (*shader_source)(void *e, void *s, const std::string &); uint32_t (*shader_compile)(void *e, void *s); bool (*shader_delete)(void *e, uint32_t name);
    void *(*program)(void *e, uint32_t name); void *(*program_create)(void *e, uint32_t name); bool (*program_delete)(void *e, uint32_t name); std::vector<void *> (*program_list)(void *e);
    bool (*program_attach)(void *e, void *p, void *s); void (*program_detach)(void *e, void *p, uint32_t shader); uint32_t (*program_link)(void *e, void *p);
    int32_t (*uniform_location)(const void *p, const char *name); void (*uniform_set)(void *e, void *p, int32_t location, uint32_t count, uint32_t components, uint32_t base, const void *data); bool (*uniform_place)(const void *p, const char *name, void *out, uint32_t *count);
    /* the commands that only change state; `command` gives what runs one, or null */
    void (*state_open)(void *e); void (*state_close)(void *e); Command (*command)(const char *name);
    VkPipeline (*pipeline)(void *e, void *p, const std::string &key, const void *g); VkPipeline (*compute_pipeline)(void *e, void *p);
};
struct Backend {
    void (*end_rendering)(void *);
    void (*barrier)(void *, VkPipelineStageFlags2, VkAccessFlags2, VkPipelineStageFlags2, VkAccessFlags2);
    int (*memory_type)(void *, uint32_t, VkMemoryPropertyFlags, VkMemoryPropertyFlags);
    bool (*allocate)(void *, uint32_t pool, const VkMemoryRequirements *, int type, void *out, bool address); void (*free)(void *, void *);
    void (*upscalers)(const std::vector<VkExtensionProperties> &, std::vector<const char *> &); uint32_t (*result)(void *, VkResult, const char *); void (*made)(void *, uint32_t, uint32_t);
    void (*note)(void *executor, const char *reason, const char *text); uint32_t (*fail)(void *executor, const char *what);
};
const Backend *compare_backend();
const Side *compare_side_cxx();
const Side *compare_side_rust();
#endif
