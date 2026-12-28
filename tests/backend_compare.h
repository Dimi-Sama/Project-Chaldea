/* What backend_compare.cpp and the C++ side share (backend_compare_side.cpp). No type of the renderer's namespace. */
#ifndef BACKEND_COMPARE_H
#define BACKEND_COMPARE_H
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vector>
#include "graphics.h"
struct BackendUpscalers {
    void (*instance)(const std::vector<VkExtensionProperties> &, std::vector<const char *> &); void (*device)(const std::vector<VkExtensionProperties> &, std::vector<const char *> &); bool (*built)(int); bool (*runtime)();
};
const BackendUpscalers *backend_upscalers();
void *backend_window(const char **why); /* a VkWindow, whose layout is the same in both */
void backend_name_cxx(void *d, VkObjectType, uint64_t handle, const char *name); uint64_t *backend_calls_cxx();
void backend_track_cxx(void *table, fgo_diagnostics); void backend_report_cxx(fgo_diagnostics); /* Funcs, which has one layout */
#endif
