/* Vulkan renderer: the SDL3 presentation window (portable host layer; the only window on Linux, FGO_HOST_WINDOW=sdl3 on
 * Windows). Same contract as the Win32 module: the left mouse button is the pointer (normalised to the client area, held
 * with mouse capture), the other buttons and the keyboard are host keys (SDL scancodes are USB HID usages, the codes of
 * host_input.h), auto-repeat is filtered, focus changes are reported, and closing the window hides it and is reported as
 * a close request. SDL's Vulkan loader is used, so this file needs no platform loading code.
 * Android: fingers are the pointer directly (the first finger down is the game's single touch contact; SDL's mouse
 * emulation of touches is off), the Back button opens the in-game menu (it is the F1 key), and the activity's background
 * / foreground transitions hide the window (no presents) and give it a new surface generation (the native window is new). */
#ifdef FGO_HAVE_SDL3_VIDEO
#ifdef __ANDROID__
#define VK_USE_PLATFORM_ANDROID_KHR 1 /* the surface of a launcher-chosen driver is made through that driver's own loader */
#endif
#include "vk_window.h"
#include "presentation.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#ifdef __ANDROID__
extern "C" void *fgo_android_custom_vulkan_gipa(void); /* android_main.c: the vkGetInstanceProcAddr of the driver the launcher chose, NULL = the system loader */
#endif
namespace fgovk {
namespace {
struct Sdl3Window final : VkWindow {
    SDL_Window *win=nullptr; SDL_WindowID id=0; bool video=false;
    uint32_t want_w=0,want_h=0;
    fgo_pointer_sink pointer=nullptr; void *pointer_user=nullptr; bool down=false; uint16_t px=0,py=0;
    fgo_host_input_sink input=nullptr; void *input_user=nullptr; uint32_t aux=0;
    bool closed=false;
    bool background=false; uint32_t generation=0;          /* Android activity lifecycle */
    bool finger_active=false; SDL_FingerID finger=0;        /* the finger that is the pointer */
    unsigned finger_notes=0;                                /* the first finger downs are logged (input diagnosis) */

    void metrics(const char *stage,unsigned status=0){
        int lw=0,lh=0,pw=0,ph=0;SDL_GetWindowSize(win,&lw,&lh);SDL_GetWindowSizeInPixels(win,&pw,&ph);
        const SDL_DisplayMode *mode=SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(win));
        uint32_t dw=0,dh=0;if(mode)fgo_presentation_pixels(mode->w,mode->h,mode->pixel_density,&dw,&dh);
        const char *driver=SDL_GetCurrentVideoDriver();
        if(!driver||(strcmp(driver,"x11")&&strcmp(driver,"wayland")&&strcmp(driver,"windows")))driver="other";
        const float density=SDL_GetWindowPixelDensity(win);
        fprintf(stderr,"[fgo.display] stage=%s driver=%s render=%ux%u logical=%dx%d pixels=%dx%d display_pixels=%ux%u density=%.3f fullscreen=%u status=%u\n",
            stage,driver,want_w,want_h,lw,lh,pw,ph,dw,dh,isfinite(density)&&density>0?density:0.0f,
            (unsigned)((SDL_GetWindowFlags(win)&SDL_WINDOW_FULLSCREEN)!=0),status);
    }

    ~Sdl3Window() override {
        if(win)SDL_DestroyWindow(win);
        if(video)SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    bool create(uint32_t width,uint32_t height,const char *title) override {
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS,"1");
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN,"0"); /* like the Win32 window: shown without taking the focus */
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH,"1");
#ifdef __ANDROID__
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS,"0");      /* fingers arrive as fingers, not as an emulated mouse */
        SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON,"1"); /* Back is a key for the in-game menu, not "finish the activity" */
#endif
        if(!SDL_InitSubSystem(SDL_INIT_VIDEO))return false;
        video=true;
        if(!SDL_Vulkan_LoadLibrary(nullptr))return false;
        want_w=width;want_h=height;
        win=SDL_CreateWindow(title,(int)width,(int)height,SDL_WINDOW_VULKAN|SDL_WINDOW_HIGH_PIXEL_DENSITY|SDL_WINDOW_HIDDEN);
        if(!win)return false;
        id=SDL_GetWindowID(win);
        /* SDL sizes are logical coordinates; the render target is physical pixels.
           Synchronise requests before measuring them, then let placement fit the
           host display. A compositor can legitimately choose a different size. */
        bool synced=SDL_SyncWindow(win);
        int pw=0,ph=0;SDL_GetWindowSizeInPixels(win,&pw,&ph);
        if(pw>0&&ph>0&&((uint32_t)pw!=width||(uint32_t)ph!=height)){
            const float density=SDL_GetWindowPixelDensity(win);
            const float scale=isfinite(density)&&density>0?density:1.0f;
            synced=SDL_SetWindowSize(win,(int)lround(width/scale),(int)lround(height/scale))&&synced;
            synced=SDL_SyncWindow(win)&&synced;}
        metrics("created",synced?0:2);
#ifndef __ANDROID__
        /* typed text for the PC front end's name field (host_input.h FGO_HOST_TEXT); no on-screen keyboard is asked for:
           the front end draws its own for controllers */
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD,"0");
        SDL_StartTextInput(win);
#endif
        place(width,height,false);bool shown=SDL_ShowWindow(win);synced=SDL_SyncWindow(win);
        pump(256);metrics("placed",shown&&synced?0:2);
        return true;
    }
    void client_size(uint32_t *w,uint32_t *h) override {
        int pw=0,ph=0;if(!win||!SDL_GetWindowSizeInPixels(win,&pw,&ph)||pw<=0||ph<=0){*w=*h=0;return;}
        *w=(uint32_t)pw;*h=(uint32_t)ph;
    }
    bool minimized() override { return background||(win&&(SDL_GetWindowFlags(win)&SDL_WINDOW_MINIMIZED)); }
    uint32_t surface_generation() override { return generation; }
    bool close_requested() override { return closed||!win; }

    void emit_pointer(uint32_t kind){fgo_pointer_event e={kind,px,py};if(pointer)pointer(pointer_user,&e);}
    void emit_input(uint32_t kind,uint32_t code){fgo_host_input_event e={kind,code};if(input)input(input_user,&e);}
    bool position(float x,float y,bool clamp=false){
        int lw=0,lh=0,pw=0,ph=0;
        if(!SDL_GetWindowSize(win,&lw,&lh)||!SDL_GetWindowSizeInPixels(win,&pw,&ph)||lw<=0||lh<=0||pw<=0||ph<=0)return false;
        return fgo_presentation_pointer(fgo_presentation_fit(want_w,want_h,(uint32_t)pw,(uint32_t)ph),
            (double)x*pw/lw,(double)y*ph/lh,clamp,&px,&py)!=0;
    }
    void pointer_reset(){finger_active=false;if(!down)return;down=false;if(!aux)SDL_CaptureMouse(false);emit_pointer(FGO_POINTER_RESET);}
    /* a finger position (0..1 of the window) in the window's logical coordinates, the mouse's */
    bool finger_position(float fx,float fy,bool clamp=false){
        int lw=0,lh=0;if(!SDL_GetWindowSize(win,&lw,&lh)||lw<=0||lh<=0)return false;
        return position(fx*(float)lw,fy*(float)lh,clamp);
    }
    void aux_button(uint32_t code,bool press){
        const uint32_t bit=1u<<(code-FGO_KEY_MOUSE_RIGHT);
        if(press){if(aux&bit)return;if(!aux&&!down)SDL_CaptureMouse(true);aux|=bit;emit_input(FGO_HOST_KEY_DOWN,code);}
        else{if(!(aux&bit))return;aux&=~bit;emit_input(FGO_HOST_KEY_UP,code);if(!aux&&!down)SDL_CaptureMouse(false);}
    }
    static uint32_t aux_code(uint8_t button){
        switch(button){case SDL_BUTTON_RIGHT:return FGO_KEY_MOUSE_RIGHT;case SDL_BUTTON_MIDDLE:return FGO_KEY_MOUSE_MIDDLE;
            case SDL_BUTTON_X1:return FGO_KEY_MOUSE_X1;case SDL_BUTTON_X2:return FGO_KEY_MOUSE_X2;default:return 0;}
    }
    void handle(const SDL_Event &e){
        switch(e.type){
        case SDL_EVENT_QUIT:closed=true;break;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if(e.window.windowID==id){
                closed=true;
                /* Match the Win32 process-local diagnostic. Native window and
                   Vulkan destruction still follow the ordinary close path. */
                const char *hide=getenv("FGO_WINDOW_CLOSE_HIDE");
                if(!hide||strcmp(hide,"0"))SDL_HideWindow(win);
            }
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:if(e.window.windowID==id&&input)emit_input(FGO_HOST_FOCUS_GAINED,0);break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            if(e.window.windowID!=id)break;
            pointer_reset();
            if(aux){aux=0;SDL_CaptureMouse(false);}
            if(input)emit_input(FGO_HOST_FOCUS_LOST,0);
            break;
        case SDL_EVENT_WILL_ENTER_BACKGROUND:case SDL_EVENT_DID_ENTER_BACKGROUND:
            if(background)break;
            background=true;pointer_reset();
            if(aux){aux=0;SDL_CaptureMouse(false);}
            if(input)emit_input(FGO_HOST_FOCUS_LOST,0);
            fprintf(stderr,"[fgo.display] stage=background generation=%u\n",generation);
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            if(!background)break;
            background=false;
#ifdef __ANDROID__
            ++generation; /* the activity's surface was destroyed in the background: the renderer makes a new one */
#endif
            if(input)emit_input(FGO_HOST_FOCUS_GAINED,0);
            fprintf(stderr,"[fgo.display] stage=foreground generation=%u\n",generation);
            break;
        case SDL_EVENT_FINGER_DOWN:
            if(finger_notes<8){++finger_notes;fprintf(stderr,"[fgo.input] finger down id=%llu x=%.3f y=%.3f window=%u/%u sink=%u pointer_down=%u\n",
                (unsigned long long)e.tfinger.fingerID,e.tfinger.x,e.tfinger.y,(unsigned)e.tfinger.windowID,(unsigned)id,pointer?1u:0u,down?1u:0u);}
            if(!pointer||down||(e.tfinger.windowID&&e.tfinger.windowID!=id))break;
            if(finger_position(e.tfinger.x,e.tfinger.y)){finger_active=true;finger=e.tfinger.fingerID;down=true;emit_pointer(FGO_POINTER_DOWN);}
            break;
        case SDL_EVENT_FINGER_MOTION:
            if(pointer&&down&&finger_active&&e.tfinger.fingerID==finger&&finger_position(e.tfinger.x,e.tfinger.y,true))emit_pointer(FGO_POINTER_MOVE);
            break;
        case SDL_EVENT_FINGER_UP:
            if(!down||!finger_active||e.tfinger.fingerID!=finger)break;
            if(!finger_position(e.tfinger.x,e.tfinger.y,true)){pointer_reset();break;}
            finger_active=false;down=false;emit_pointer(FGO_POINTER_UP);
            break;
        case SDL_EVENT_FINGER_CANCELED:
            if(finger_active&&e.tfinger.fingerID==finger)pointer_reset();
            break;
        case SDL_EVENT_KEY_DOWN:case SDL_EVENT_KEY_UP:{
            if(!input||e.key.windowID!=id)break;
            uint32_t code=(uint32_t)e.key.scancode; /* USB HID usage, page 7 */
#ifdef __ANDROID__
            if(e.key.scancode==SDL_SCANCODE_AC_BACK)code=SDL_SCANCODE_F1; /* the in-game menu key */
#endif
            if(!code||code>=FGO_KEY_MOUSE_RIGHT)break;
            if(e.type==SDL_EVENT_KEY_DOWN){if(!e.key.repeat)emit_input(FGO_HOST_KEY_DOWN,code);}else emit_input(FGO_HOST_KEY_UP,code);
            break;}
        case SDL_EVENT_TEXT_INPUT:{
            if(!input||e.text.windowID!=id||!e.text.text)break;
            /* UTF-8 -> one FGO_HOST_TEXT per character */
            for(const unsigned char *t=(const unsigned char*)e.text.text;*t;){
                uint32_t cp=*t;int n=cp<0x80?0:cp>=0xf0?3:cp>=0xe0?2:cp>=0xc0?1:-1;
                if(n<0){++t;continue;}
                cp&=n?0x3f>>n:0x7f;++t;bool ok=true;
                for(int i=0;i<n;++i){if((*t&0xc0)!=0x80){ok=false;break;}cp=cp<<6|(*t++&0x3f);}
                if(ok&&cp>=0x20&&cp!=0x7f)emit_input(FGO_HOST_TEXT,cp);
            }
            break;}
        case SDL_EVENT_MOUSE_BUTTON_DOWN:case SDL_EVENT_MOUSE_BUTTON_UP:{
            if(e.button.windowID!=id)break;
            const bool press=e.type==SDL_EVENT_MOUSE_BUTTON_DOWN;
            if(e.button.button==SDL_BUTTON_LEFT){
                if(!pointer)break;
                if(press){if(!down&&position(e.button.x,e.button.y)){down=true;SDL_CaptureMouse(true);emit_pointer(FGO_POINTER_DOWN);}}
                else if(down){if(!position(e.button.x,e.button.y,true)){pointer_reset();break;}down=false;if(!aux)SDL_CaptureMouse(false);emit_pointer(FGO_POINTER_UP);}
            }else if(input){const uint32_t code=aux_code(e.button.button);if(code)aux_button(code,press);}
            break;}
        case SDL_EVENT_MOUSE_MOTION:
            if(pointer&&down&&e.motion.windowID==id&&position(e.motion.x,e.motion.y,true))emit_pointer(FGO_POINTER_MOVE);
            break;
        default:break;
        }
    }
    uint32_t pump(uint32_t limit) override {
        uint32_t n=0;SDL_Event e;
        SDL_PumpEvents();
        /* window, keyboard and mouse events only: joystick and gamepad events stay for the gamepad backend */
        while(n<limit&&SDL_PeepEvents(&e,1,SDL_GETEVENT,SDL_EVENT_FIRST,SDL_EVENT_JOYSTICK_AXIS_MOTION-1)==1){handle(e);++n;}
        while(n<limit&&SDL_PeepEvents(&e,1,SDL_GETEVENT,SDL_EVENT_FINGER_DOWN,SDL_EVENT_LAST)==1){handle(e);++n;}
        return n;
    }
    fgo_status set_pointer_sink(fgo_pointer_sink s,void *u) override {
        if(!win)return s?FGO_INVALID:FGO_OK;
        pointer=nullptr;pointer_user=nullptr;if(down){down=false;if(!aux)SDL_CaptureMouse(false);}px=py=0;
        pointer_user=s?u:nullptr;pointer=s;return FGO_OK;
    }
    fgo_status set_input_sink(fgo_host_input_sink s,void *u) override {
        if(!win)return s?FGO_INVALID:FGO_OK;
        input=nullptr;input_user=nullptr;if(aux){aux=0;if(!down)SDL_CaptureMouse(false);}
        input_user=s?u:nullptr;input=s;
        if(s)emit_input((SDL_GetWindowFlags(win)&SDL_WINDOW_INPUT_FOCUS)?FGO_HOST_FOCUS_GAINED:FGO_HOST_FOCUS_LOST,0);
        return FGO_OK;
    }
    /* framed and centred in the usable area when the render size fits it, otherwise borderless over the whole display */
    void place(uint32_t rw,uint32_t rh,bool fill){
#ifdef __ANDROID__
        { (void)rw;(void)rh;(void)fill; /* the activity's window is the whole screen: immersive full screen, no system bars */
          bool ok=SDL_SetWindowFullscreen(win,true);ok=SDL_SyncWindow(win)&&ok;metrics("placed",ok?0:2);return; }
#endif
        SDL_DisplayID disp=SDL_GetDisplayForWindow(win);SDL_Rect usable{};
        if(!disp||!SDL_GetDisplayUsableBounds(disp,&usable)){metrics("placed",2);return;}
        int top=0,left=0,bottom=0,right=0;SDL_GetWindowBordersSize(win,&top,&left,&bottom,&right);
        const float density=SDL_GetWindowPixelDensity(win);
        const float scale=isfinite(density)&&density>0?density:1.0f;
        const int lw=(int)lround(rw/scale),lh=(int)lround(rh/scale);
        bool ok;
        if(fill||lw+left+right>usable.w||lh+top+bottom>usable.h){ok=SDL_SetWindowFullscreenMode(win,nullptr);ok=SDL_SetWindowFullscreen(win,true)&&ok;}
        else{ok=SDL_SetWindowFullscreen(win,false);ok=SDL_SyncWindow(win)&&ok;
            ok=SDL_SetWindowSize(win,lw,lh)&&ok;
            ok=SDL_SetWindowPosition(win,usable.x+(usable.w-lw)/2,usable.y+(usable.h-lh)/2)&&ok;}
        ok=SDL_SyncWindow(win)&&ok;
        metrics("placed",ok?0:2);
    }
    fgo_status activate() override {
        if(!win)return FGO_INVALID;
        place(want_w,want_h,false);bool ok=SDL_ShowWindow(win);ok=SDL_RaiseWindow(win)&&ok;ok=SDL_SyncWindow(win)&&ok;pump(256);
        const fgo_status status=ok&&SDL_GetKeyboardFocus()==win?FGO_OK:FGO_UNAVAILABLE;metrics("activated",status);return status;
    }
    void place_scaled(uint32_t rw,uint32_t rh,bool fill) override { if(win)place(rw,rh,fill); }
    bool monitor(uint32_t *mw,uint32_t *mh,uint32_t *ww,uint32_t *wh,uint32_t *hz) override {
        if(!win)return false;SDL_DisplayID disp=SDL_GetDisplayForWindow(win);if(!disp)return false;
        const SDL_DisplayMode *mode=SDL_GetCurrentDisplayMode(disp);if(!mode)return false;
        uint32_t pw=0,ph=0;if(!fgo_presentation_pixels(mode->w,mode->h,mode->pixel_density,&pw,&ph))return false;
        if(mw)*mw=pw;if(mh)*mh=ph;
        SDL_Rect usable{};if(SDL_GetDisplayUsableBounds(disp,&usable)){uint32_t uw=0,uh=0;fgo_presentation_pixels(usable.w,usable.h,mode->pixel_density,&uw,&uh);if(ww)*ww=uw;if(wh)*wh=uh;}
        else{if(ww)*ww=pw;if(wh)*wh=ph;}
        if(hz)*hz=mode->refresh_rate>1.0f?(uint32_t)lroundf(mode->refresh_rate):0;return true;
    }
    fgo_status set_mode(uint32_t mode,uint32_t rw,uint32_t rh) override {
        if(!win||mode>2)return FGO_INVALID;
        bool ok=true;
        if(mode==0)place(rw,rh,false);                                   /* the original placement */
        else if(mode==2){ok=SDL_SetWindowFullscreenMode(win,nullptr);ok=SDL_SetWindowFullscreen(win,true)&&ok;ok=SDL_SyncWindow(win)&&ok;metrics("mode",ok?0:2);}
        else{ /* framed: the render size when it fits the usable area, otherwise the largest 16:9 window that does */
            SDL_DisplayID disp=SDL_GetDisplayForWindow(win);SDL_Rect usable{};if(!disp||!SDL_GetDisplayUsableBounds(disp,&usable))return FGO_UNAVAILABLE;
            int top=0,left=0,bottom=0,right=0;ok=SDL_SetWindowFullscreen(win,false);ok=SDL_SyncWindow(win)&&ok;SDL_GetWindowBordersSize(win,&top,&left,&bottom,&right);
            const float density=SDL_GetWindowPixelDensity(win);const float scale=isfinite(density)&&density>0?density:1.0f;
            int lw=(int)lround(rw/scale),lh=(int)lround(rh/scale);const int aw=usable.w-left-right,ah=usable.h-top-bottom;
            if(lw>aw||lh>ah){const double kw=(double)aw/lw,kh=(double)ah/lh,k=kw<kh?kw:kh;lw=(int)(lw*k);lh=(int)(lh*k);}
            ok=SDL_SetWindowSize(win,lw,lh)&&ok;ok=SDL_SetWindowPosition(win,usable.x+(usable.w-lw)/2,usable.y+(usable.h-lh)/2)&&ok;ok=SDL_SyncWindow(win)&&ok;metrics("mode",ok?0:2);}
        return ok?FGO_OK:FGO_UNAVAILABLE;
    }
    fgo_status post_key(uint32_t code,int down_) override {
        if(!win||!code||code>=FGO_KEY_LIMIT)return FGO_INVALID;
        SDL_Event e;SDL_zero(e);
        if(code>=FGO_KEY_MOUSE_RIGHT){
            static const uint8_t buttons[4]={SDL_BUTTON_RIGHT,SDL_BUTTON_MIDDLE,SDL_BUTTON_X1,SDL_BUTTON_X2};
            if(code>FGO_KEY_MOUSE_X2)return FGO_INVALID;
            e.type=down_?SDL_EVENT_MOUSE_BUTTON_DOWN:SDL_EVENT_MOUSE_BUTTON_UP;e.button.windowID=id;e.button.button=buttons[code-FGO_KEY_MOUSE_RIGHT];e.button.down=down_!=0;
        }else{
            e.type=down_?SDL_EVENT_KEY_DOWN:SDL_EVENT_KEY_UP;e.key.windowID=id;e.key.scancode=(SDL_Scancode)code;e.key.down=down_!=0;
        }
        return SDL_PushEvent(&e)?FGO_OK:FGO_UNAVAILABLE;
    }
    void instance_extensions(std::vector<const char*> &out) override {
        Uint32 n=0;const char *const *names=SDL_Vulkan_GetInstanceExtensions(&n);
        for(Uint32 i=0;names&&i<n;++i)out.push_back(names[i]);
    }
    VkResult create_surface(VkInstance instance,PFN_vkGetInstanceProcAddr gipa,VkSurfaceKHR *out) override {
#ifdef __ANDROID__
        if(fgo_android_custom_vulkan_gipa()){ /* SDL's surface call belongs to the system loader; this instance came from the custom one */
            void *native=SDL_GetPointerProperty(SDL_GetWindowProperties(win),SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER,nullptr);
            auto create=gipa?(PFN_vkCreateAndroidSurfaceKHR)gipa(instance,"vkCreateAndroidSurfaceKHR"):nullptr;
            if(!native||!create)return VK_ERROR_INITIALIZATION_FAILED;
            VkAndroidSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};ci.window=(struct ANativeWindow*)native;
            return create(instance,&ci,nullptr,out);
        }
#else
        (void)gipa;
#endif
        return SDL_Vulkan_CreateSurface(win,instance,nullptr,out)?VK_SUCCESS:VK_ERROR_INITIALIZATION_FAILED;
    }
    PFN_vkGetInstanceProcAddr loader() override {
#ifdef __ANDROID__
        if(void *custom=fgo_android_custom_vulkan_gipa())return (PFN_vkGetInstanceProcAddr)custom;
#endif
        return (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr(); }
    const char *name() const override { return "sdl3"; }
    const char *error() const override { return SDL_GetError(); }
};
}
VkWindow *vk_window_sdl3_make(){ return new Sdl3Window(); }
#ifndef _WIN32
VkWindow *vk_window_make(const char **why){
    const char *v=getenv("FGO_HOST_WINDOW");*why="";
    if(v&&*v&&strcmp(v,"sdl3")){*why="FGO_HOST_WINDOW: only sdl3 exists on this platform";return nullptr;}
    return new Sdl3Window();
}
#endif
}
#endif
