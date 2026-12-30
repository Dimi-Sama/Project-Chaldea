/* Vulkan renderer: the whole screen of a PlayStation 5 (FGO_PS5). There is no window: the surface is VK_KHR_display's, from the driver that is linked
 * into the title (RADV), without a loader. The size is that of the game's own picture when the screen has it (3840x2160, 2560x1440, 1920x1080), else
 * the smallest that holds it. The controller and its touch pad do not come through here (gamepad_ps4.c, overlay.rs). */
#include "vk_window.h"
#include <stdio.h>
extern "C" {
PFN_vkVoidFunction vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
int sceSystemServiceHideSplashScreen(void);
}
namespace fgovk {
namespace {
struct Ps5Window final : VkWindow {
    uint32_t width = 3840, height = 2160; char problem[96] = "";
    bool create(uint32_t w, uint32_t h, const char *) override { choose(w, h); sceSystemServiceHideSplashScreen(); return true; }
    void choose(uint32_t w, uint32_t h) { if (w <= 1920 && h <= 1080) { width = 1920; height = 1080; } else if (w <= 2560 && h <= 1440) { width = 2560; height = 1440; } else { width = 3840; height = 2160; } }
    void client_size(uint32_t *w, uint32_t *h) override { *w = width; *h = height; }
    bool minimized() override { return false; }
    bool close_requested() override { return false; }
    uint32_t pump(uint32_t) override { return 0; }
    fgo_status set_pointer_sink(fgo_pointer_sink, void *) override { return FGO_OK; }
    /* the title has the whole screen: without this the game itself takes no controller, only the menus do */
    fgo_status set_input_sink(fgo_host_input_sink sink, void *user) override { if (sink) { const fgo_host_input_event gained = {FGO_HOST_FOCUS_GAINED, 0}; sink(user, &gained); } return FGO_OK; }
    fgo_status activate() override { return FGO_OK; }
    void place_scaled(uint32_t, uint32_t, bool) override {}
    bool monitor(uint32_t *w, uint32_t *h, uint32_t *ww, uint32_t *wh, uint32_t *hz) override { *w = *ww = width; *h = *wh = height; *hz = 60; return true; }
    fgo_status post_key(uint32_t, int) override { return FGO_UNAVAILABLE; }
    void instance_extensions(std::vector<const char *> &out) override { out.push_back("VK_KHR_surface"); out.push_back("VK_KHR_display"); }
    VkResult fail(const char *what, VkResult r) { snprintf(problem, sizeof problem, "%s: %d", what, (int)r); return r < 0 ? r : VK_ERROR_INITIALIZATION_FAILED; }
    VkResult create_surface(VkInstance i, PFN_vkGetInstanceProcAddr get, VkSurfaceKHR *surface) override {
#define F(name) const auto name = (PFN_##name)get(i, #name); if (!name) return fail(#name " is missing", VK_ERROR_EXTENSION_NOT_PRESENT)
        F(vkEnumeratePhysicalDevices); F(vkGetPhysicalDeviceDisplayPropertiesKHR); F(vkGetDisplayModePropertiesKHR); F(vkCreateDisplayPlaneSurfaceKHR);
#undef F
        uint32_t n = 1; VkPhysicalDevice gpu{}; VkResult r = vkEnumeratePhysicalDevices(i, &n, &gpu);
        if (r < 0 || !n) return fail("no graphics device", r);
        n = 1; VkDisplayPropertiesKHR display{}; r = vkGetPhysicalDeviceDisplayPropertiesKHR(gpu, &n, &display);
        if (r < 0 || !n) return fail("no display", r);
        n = 0; vkGetDisplayModePropertiesKHR(gpu, display.display, &n, nullptr);
        std::vector<VkDisplayModePropertiesKHR> modes(n); r = vkGetDisplayModePropertiesKHR(gpu, display.display, &n, modes.data()); modes.resize(n);
        const VkDisplayModePropertiesKHR *best = nullptr;
        /* 60 pictures a second: each size's fastest mode comes first, and the game is made for 60 */
        for (const auto &m : modes) {
            const VkExtent2D e = m.parameters.visibleRegion;
            fprintf(stderr, "[fgo.display] mode %ux%u %.2f Hz\n", e.width, e.height, m.parameters.refreshRate / 1000.0);
            if (e.width == width && e.height == height && (!best || m.parameters.refreshRate < best->parameters.refreshRate)) best = &m;
        }
        if (!best && !modes.empty()) { best = &modes[0]; width = best->parameters.visibleRegion.width; height = best->parameters.visibleRegion.height; }
        if (!best) return fail("no display mode", r);
        VkDisplaySurfaceCreateInfoKHR c{VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR};
        c.displayMode = best->displayMode; c.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; c.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR; c.globalAlpha = 1;
        c.imageExtent = best->parameters.visibleRegion;
        r = vkCreateDisplayPlaneSurfaceKHR(i, &c, nullptr, surface);
        return r == VK_SUCCESS ? r : fail("vkCreateDisplayPlaneSurfaceKHR", r);
    }
    PFN_vkGetInstanceProcAddr loader() override { return (PFN_vkGetInstanceProcAddr)vk_icdGetInstanceProcAddr; }
    const char *name() const override { return "ps5"; }
    const char *error() const override { return problem; }
};
}
VkWindow *vk_window_make(const char **why) { *why = ""; return new Ps5Window(); }
}
