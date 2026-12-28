/* What stream_compare.cpp and its two sides share (stream_compare_side.cpp): the whole guest executor of each version. No
 * type of the renderer's namespace: the two sides have it under two names. */
#ifndef STREAM_COMPARE_H
#define STREAM_COMPARE_H
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <functional>
#include <string>
extern "C" {
#include "graphics.h"
}
struct StreamSide {
    void *(*open)(void *d, fgo_device *, const char *dir); uint32_t (*call)(void *e, const char *name, const fgo_stream_args *, uint64_t *result); uint32_t (*present)(void *e); void (*stats)(void *e, fgo_stream_stats *);
    uint64_t (*completed)(void *e); void (*close)(void *e);
    bool (*ring_start)(void *d); void (*ring_release)(void *d); uint32_t (*submit)(void *d); void (*poll)(void *d); void (*defer)(void *d, std::function<void()>); void (*run_deferred)(void *d);
    uint32_t (*buffer_create)(void *d, uint64_t bytes, bool cpu, void *out); uint32_t (*buffer_write)(void *d, void *, uint64_t, const void *, uint64_t); uint32_t (*buffer_read)(void *d, void *, uint64_t, void *, uint64_t);
    uint32_t (*buffer_copy)(void *d, void *, uint64_t, void *, uint64_t, uint64_t); uint64_t (*buffer_address)(void *d, void *);
};
/* the parts of the backend that both versions use (vk_backend.cpp, vk_memory) */
struct StreamBackend {
    int (*memory_type)(void *, uint32_t, VkMemoryPropertyFlags, VkMemoryPropertyFlags); bool (*allocate)(void *, uint32_t pool, const VkMemoryRequirements *, int type, void *out, bool address); void (*free)(void *, void *);
    uint32_t (*result)(void *, VkResult, const char *);
};
const StreamBackend *stream_backend();
void *stream_upscaler(int kind, uint32_t quality, std::string *why); const char *stream_upscaler_name(int kind); /* an UpscaleBackend, whose layout is the same in both */
const StreamSide *stream_side_cxx();
const StreamSide *stream_side_rust();
#endif
