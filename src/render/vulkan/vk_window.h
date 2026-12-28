/* Vulkan renderer: the presentation window, behind one interface so the backend does not depend on the host's window
 * system. Two implementations:
 *  - Win32 (vk_window_win32.cpp): the project's own window module (experiments/renderer-001/window_win32.c), the default
 *    on Windows and the one every earlier sprint validated;
 *  - SDL3 (vk_window_sdl3.cpp, when the full SDL3 of scripts/fetch-sdl3.sh is configured): the portable one, the only one
 *    on Linux, selectable on Windows with FGO_HOST_WINDOW=sdl3.
 * Every call happens on the device's owner thread. Pointer positions reach the sink normalised to the client area
 * (0..65535), keys as USB HID usages (host_input.h), exactly as the Win32 module reports them. */
#ifndef FGO_VK_WINDOW_H
#define FGO_VK_WINDOW_H
#include <vulkan/vulkan.h>
#include <vector>
extern "C" {
#include "graphics.h"
#include "host_input.h"
}
namespace fgovk {
struct VkWindow {
    virtual ~VkWindow() {}
    virtual bool create(uint32_t width,uint32_t height,const char *title)=0;
    /* the client area in pixels (0 x 0 when it has none) */
    virtual void client_size(uint32_t *w,uint32_t *h)=0;
    virtual bool minimized()=0;
    /* the player closed the window (or it no longer exists) */
    virtual bool close_requested()=0;
    /* delivers pending window events to the sinks; returns how many were handled (at most `limit`) */
    virtual uint32_t pump(uint32_t limit)=0;
    virtual fgo_status set_pointer_sink(fgo_pointer_sink,void *user)=0;
    virtual fgo_status set_input_sink(fgo_host_input_sink,void *user)=0;
    /* interactive session: placed, shown, focused (FGO_UNAVAILABLE when the system refuses the focus) */
    virtual fgo_status activate()=0;
    /* scaled presentation placement (see fgo_window_place_scaled) */
    virtual void place_scaled(uint32_t render_w,uint32_t render_h,bool fill)=0;
    /* window mode chosen by the player (graphics.h fgo_surface_window_mode): 0 original placement, 1 framed, 2 full screen */
    virtual fgo_status set_mode(uint32_t mode,uint32_t render_w,uint32_t render_h) { (void)mode;(void)render_w;(void)render_h;return FGO_UNAVAILABLE; }
    /* the window's monitor in physical pixels (whole and work area) and its refresh rate (0: unknown); false when unknown */
    virtual bool monitor(uint32_t *w,uint32_t *h,uint32_t *work_w,uint32_t *work_h,uint32_t *hz) { (void)w;(void)h;(void)work_w;(void)work_h;(void)hz;return false; }
    /* aspect-kept scaled presentation: the frame's size, so pointer positions are normalised to the content rectangle */
    virtual void set_content(uint32_t frame_w,uint32_t frame_h) { (void)frame_w;(void)frame_h; }
    /* validation only: a press or release of a physical key, delivered by the next pump like a real one */
    virtual fgo_status post_key(uint32_t code,int down)=0;
    /* the instance extensions the surface needs, and the surface */
    virtual void instance_extensions(std::vector<const char*> &out)=0;
    virtual VkResult create_surface(VkInstance,PFN_vkGetInstanceProcAddr,VkSurfaceKHR *)=0;
    /* changes when the window system replaced the native window the surface was made for (Android: the activity came back
       from the background with a new surface); the backend then makes a new surface and swapchain */
    virtual uint32_t surface_generation() { return 0; }
    /* the Vulkan loader's entry point when the window system loads the loader itself (SDL3); nullptr: the backend loads it */
    virtual PFN_vkGetInstanceProcAddr loader() { return nullptr; }
    virtual const char *name() const=0;
    /* why the last call failed, when the window system says so */
    virtual const char *error() const { return ""; }
};
/* FGO_HOST_WINDOW=sdl3|win32 (default: win32 on Windows, sdl3 elsewhere); nullptr when the choice is not built in */
VkWindow *vk_window_make(const char **why);
}
#endif
