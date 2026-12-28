/* Vulkan renderer: the Win32 presentation window (the project's window module, experiments/renderer-001/window_win32.c). */
#ifdef _WIN32
#include "vk_window.h"
#include <vulkan/vulkan_win32.h>
#include <string.h>
#include <stdlib.h>
extern "C" {
#include "window_win32.h"
}
#ifdef FGO_HAVE_SDL3_VIDEO
namespace fgovk { VkWindow *vk_window_sdl3_make(); }
#endif

namespace fgovk {
namespace {
struct Win32Window final : VkWindow {
    fgo_window w{};
    bool created=false;
    ~Win32Window() override { if(created)fgo_window_destroy(&w); }
    bool create(uint32_t width,uint32_t height,const char *title) override { created=fgo_window_create(&w,width,height,title)!=0; return created; }
    void client_size(uint32_t *cw,uint32_t *ch) override {
        RECT c;if(!IsWindow(w.window)||!GetClientRect(w.window,&c)||c.right<=c.left||c.bottom<=c.top){*cw=*ch=0;return;}
        *cw=(uint32_t)(c.right-c.left);*ch=(uint32_t)(c.bottom-c.top);
    }
    bool minimized() override { return IsIconic(w.window)!=0; }
    bool close_requested() override { return w.close_requested||!IsWindow(w.window); }
    uint32_t pump(uint32_t limit) override {
        uint32_t count=0;MSG msg;
        while(count<limit&&IsWindow(w.window)&&PeekMessageA(&msg,w.window,0,0,PM_REMOVE)){
            count++;if(msg.message==WM_QUIT){w.close_requested=1;break;}TranslateMessage(&msg);DispatchMessageA(&msg);}
        if(count<limit)fgo_window_pump(); /* thread messages (not addressed to the window) */
        return count;
    }
    fgo_status set_pointer_sink(fgo_pointer_sink s,void *u) override { return fgo_window_set_pointer_sink(&w,s,u); }
    fgo_status set_input_sink(fgo_host_input_sink s,void *u) override { return fgo_window_set_input_sink(&w,s,u); }
    fgo_status activate() override { return fgo_window_activate(&w); }
    void place_scaled(uint32_t rw,uint32_t rh,bool fill) override { fgo_window_place_scaled(&w,rw,rh,fill?1:0); }
    bool monitor(uint32_t *mw,uint32_t *mh,uint32_t *ww,uint32_t *wh,uint32_t *hz) override { return fgo_window_monitor(&w,mw,mh,ww,wh,hz)!=0; }
    void set_content(uint32_t fw,uint32_t fh) override { fgo_window_set_content(&w,fw,fh); }
    /* V0.3.2: the window modes of the in-game menu (the backend presents scaled, aspect kept, while one is chosen):
       0 the original placement, 1 a framed window (the frame's size when it fits), 2 borderless full screen */
    fgo_status set_mode(uint32_t mode,uint32_t rw,uint32_t rh) override {
        if(!IsWindow(w.window)||mode>2)return FGO_INVALID;
        const int ok=mode==2?fgo_window_fill_monitor(&w):mode==1?fgo_window_place_framed(&w,rw,rh):fgo_window_place_scaled(&w,rw,rh,0);
        return ok?FGO_OK:FGO_UNAVAILABLE;
    }
    fgo_status post_key(uint32_t code,int down) override { return fgo_window_post_key(&w,code,down); }
    void instance_extensions(std::vector<const char*> &out) override { out.push_back(VK_KHR_SURFACE_EXTENSION_NAME);out.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME); }
    VkResult create_surface(VkInstance instance,PFN_vkGetInstanceProcAddr gipa,VkSurfaceKHR *out) override {
        auto create=(PFN_vkCreateWin32SurfaceKHR)gipa(instance,"vkCreateWin32SurfaceKHR");if(!create)return VK_ERROR_EXTENSION_NOT_PRESENT;
        VkWin32SurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};sci.hinstance=GetModuleHandleW(nullptr);sci.hwnd=w.window;
        return create(instance,&sci,nullptr,out);
    }
    const char *name() const override { return "win32"; }
};
}
VkWindow *vk_window_make(const char **why){
    const char *v=getenv("FGO_HOST_WINDOW");*why="";
    if(v&&!strcmp(v,"sdl3")){
#ifdef FGO_HAVE_SDL3_VIDEO
        return vk_window_sdl3_make();
#else
        *why="FGO_HOST_WINDOW=sdl3 but this build has no SDL3 video (sh scripts/fetch-sdl3.sh full, then configure FGO_SDL3_ROOT with it)";return nullptr;
#endif
    }
    if(v&&*v&&strcmp(v,"win32")){*why="FGO_HOST_WINDOW is sdl3 or win32";return nullptr;}
    return new Win32Window();
}
}
#endif
