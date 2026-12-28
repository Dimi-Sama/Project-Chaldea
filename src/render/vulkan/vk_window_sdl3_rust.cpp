/* The SDL3 window behind vk_window.h: Rust (src/runtime-rs/src/window_sdl3.rs). vk_window_sdl3.cpp is the C++ version. */
#include "vk_window.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <stdlib.h>
#include <string.h>
struct fgo_sdl_window;
extern "C" {
fgo_sdl_window *fgo_sdl_window_make(void); void fgo_sdl_window_destroy(fgo_sdl_window *);
bool fgo_sdl_window_create(fgo_sdl_window *, uint32_t, uint32_t, const char *); void fgo_sdl_window_client(fgo_sdl_window *, uint32_t *, uint32_t *);
bool fgo_sdl_window_minimized(fgo_sdl_window *); bool fgo_sdl_window_closed(fgo_sdl_window *); uint32_t fgo_sdl_window_pump(fgo_sdl_window *, uint32_t);
fgo_status fgo_sdl_window_set_pointer_sink(fgo_sdl_window *, fgo_pointer_sink, void *); fgo_status fgo_sdl_window_set_input_sink(fgo_sdl_window *, fgo_host_input_sink, void *);
fgo_status fgo_sdl_window_activate(fgo_sdl_window *); void fgo_sdl_window_place(fgo_sdl_window *, uint32_t, uint32_t, bool); fgo_status fgo_sdl_window_set_mode(fgo_sdl_window *, uint32_t, uint32_t, uint32_t);
bool fgo_sdl_window_monitor(fgo_sdl_window *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *); fgo_status fgo_sdl_window_post_key(fgo_sdl_window *, uint32_t, bool);
VkResult fgo_sdl_window_surface(fgo_sdl_window *, VkInstance, VkSurfaceKHR *);
}
namespace fgovk {
namespace {
struct Sdl3Window final : VkWindow {
    fgo_sdl_window *const w = fgo_sdl_window_make();
    ~Sdl3Window() override { fgo_sdl_window_destroy(w); }
    bool create(uint32_t width, uint32_t height, const char *title) override { return fgo_sdl_window_create(w, width, height, title); }
    void client_size(uint32_t *cw, uint32_t *ch) override { fgo_sdl_window_client(w, cw, ch); }
    bool minimized() override { return fgo_sdl_window_minimized(w); }
    bool close_requested() override { return fgo_sdl_window_closed(w); }
    uint32_t pump(uint32_t limit) override { return fgo_sdl_window_pump(w, limit); }
    fgo_status set_pointer_sink(fgo_pointer_sink s, void *u) override { return fgo_sdl_window_set_pointer_sink(w, s, u); }
    fgo_status set_input_sink(fgo_host_input_sink s, void *u) override { return fgo_sdl_window_set_input_sink(w, s, u); }
    fgo_status activate() override { return fgo_sdl_window_activate(w); }
    void place_scaled(uint32_t rw, uint32_t rh, bool fill) override { fgo_sdl_window_place(w, rw, rh, fill); }
    bool monitor(uint32_t *mw, uint32_t *mh, uint32_t *ww, uint32_t *wh, uint32_t *hz) override { return fgo_sdl_window_monitor(w, mw, mh, ww, wh, hz); }
    fgo_status set_mode(uint32_t mode, uint32_t rw, uint32_t rh) override { return fgo_sdl_window_set_mode(w, mode, rw, rh); }
    fgo_status post_key(uint32_t code, int down) override { return fgo_sdl_window_post_key(w, code, down != 0); }
    void instance_extensions(std::vector<const char *> &out) override { Uint32 n = 0; if (const char *const *names = SDL_Vulkan_GetInstanceExtensions(&n)) out.insert(out.end(), names, names + n); }
    VkResult create_surface(VkInstance instance, PFN_vkGetInstanceProcAddr, VkSurfaceKHR *out) override { return fgo_sdl_window_surface(w, instance, out); }
    PFN_vkGetInstanceProcAddr loader() override { return (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr(); }
    const char *name() const override { return "sdl3"; }
    const char *error() const override { return SDL_GetError(); }
};
}
VkWindow *vk_window_sdl3_make() { return new Sdl3Window(); }
#ifndef _WIN32
VkWindow *vk_window_make(const char **why) {
    const char *v = getenv("FGO_HOST_WINDOW"); *why = "";
    if (v && *v && strcmp(v, "sdl3")) { *why = "FGO_HOST_WINDOW: only sdl3 exists on this platform"; return nullptr; }
    return new Sdl3Window();
}
#endif
}
