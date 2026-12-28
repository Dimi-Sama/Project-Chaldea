/* SDL3 Gamepad backend. The only file of the project that includes SDL; built when FGO_SDL3_ROOT is configured.
   SDL is used as a device library and nothing else: no SDL window, renderer, audio or main loop exists, and the
   owned window keeps its own message pump. Everything above gamepad.h is unchanged by this file. */
#include "gamepad_private.h"
#define SDL_MAIN_HANDLED   /* this process has its own main: SDL_main.h only declares SDL_SetMainReady here */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { SDL_JoystickID id; SDL_Gamepad *pad; } sdl_device;
typedef struct {
    sdl_device devices[FGO_GAMEPAD_DEVICES];
    fgo_gamepad_arbiter arbiter;
    int reported;                  /* slot whose identity is in the info block, -1 = none */
} sdl_backend;

int fgo_gamepad_sdl3_available(void) { return 1; }

static float stick(Sint16 raw) { return raw<0?(float)raw/32768.0f:(float)raw/32767.0f; }
static float trigger(Sint16 raw) { return raw<=0?0.0f:(float)raw/32767.0f; }
static void read_state(SDL_Gamepad *pad,fgo_gamepad_state *out) {
    /* By position: SDL's south / east / west / north are the standard layout's A / B / X / Y whatever the
       controller prints on them (cross / circle / square / triangle on a PlayStation pad). */
    static const struct { SDL_GamepadButton sdl; uint32_t button; } map[]={
        {SDL_GAMEPAD_BUTTON_SOUTH,FGO_PAD_A},{SDL_GAMEPAD_BUTTON_EAST,FGO_PAD_B},{SDL_GAMEPAD_BUTTON_WEST,FGO_PAD_X},
        {SDL_GAMEPAD_BUTTON_NORTH,FGO_PAD_Y},{SDL_GAMEPAD_BUTTON_BACK,FGO_PAD_BACK},{SDL_GAMEPAD_BUTTON_GUIDE,FGO_PAD_GUIDE},
        {SDL_GAMEPAD_BUTTON_START,FGO_PAD_START},{SDL_GAMEPAD_BUTTON_LEFT_STICK,FGO_PAD_LEFT_STICK},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK,FGO_PAD_RIGHT_STICK},{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,FGO_PAD_LEFT_SHOULDER},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,FGO_PAD_RIGHT_SHOULDER},{SDL_GAMEPAD_BUTTON_DPAD_UP,FGO_PAD_DPAD_UP},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN,FGO_PAD_DPAD_DOWN},{SDL_GAMEPAD_BUTTON_DPAD_LEFT,FGO_PAD_DPAD_LEFT},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT,FGO_PAD_DPAD_RIGHT}};
    memset(out,0,sizeof *out);
    out->connected=1;
    for(size_t i=0;i<sizeof map/sizeof *map;++i)if(SDL_GetGamepadButton(pad,map[i].sdl))out->buttons|=map[i].button;
    /* SDL's stick axes grow to the right and DOWN; the standard state's +y is up. */
    out->left_x=stick(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTX));
    out->left_y=-stick(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTY));
    out->right_x=stick(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHTX));
    out->right_y=-stick(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHTY));
    out->left_trigger=trigger(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    out->right_trigger=trigger(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
}
static void sdl_poll(void *impl,uint64_t now_ns,fgo_gamepad_info *info,fgo_gamepad_state *out) {
    sdl_backend *b=impl;(void)now_ns;
    /* Update the devices here and keep SDL's queue from growing. With an SDL window (the portable host layer's
       vk_window_sdl3.cpp) the window owns the other events, so only joystick and gamepad events are dropped. */
    SDL_PumpEvents();
    if(SDL_WasInit(SDL_INIT_VIDEO))SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION,SDL_EVENT_FINGER_DOWN-1);
    else SDL_FlushEvents(SDL_EVENT_FIRST,SDL_EVENT_LAST);
    /* Adopt devices that appeared, into slots that were empty before this poll. A slot emptied below stays
       empty until the next poll, so the arbiter always sees the disconnect of the device it was using. */
    int count=0;SDL_JoystickID *ids=SDL_GetGamepads(&count);
    for(int i=0;ids && i<count;++i){
        int known=0,empty=-1;
        for(int s=0;s<FGO_GAMEPAD_DEVICES;++s){
            if(b->devices[s].pad && b->devices[s].id==ids[i])known=1;
            if(!b->devices[s].pad && empty<0)empty=s;
        }
        if(known || empty<0)continue;
        SDL_Gamepad *pad=SDL_OpenGamepad(ids[i]);
        if(pad){b->devices[empty].pad=pad;b->devices[empty].id=ids[i];}
    }
    if(ids)SDL_free(ids);
    fgo_gamepad_state states[FGO_GAMEPAD_DEVICES];memset(states,0,sizeof states);
    uint32_t present=0;
    for(int s=0;s<FGO_GAMEPAD_DEVICES;++s){
        sdl_device *d=&b->devices[s];
        if(!d->pad)continue;
        if(!SDL_GamepadConnected(d->pad)){SDL_CloseGamepad(d->pad);d->pad=NULL;d->id=0;continue;}
        read_state(d->pad,&states[s]);++present;
    }
    const int chosen=fgo_gamepad_arbiter_step(&b->arbiter,states,out);
    info->devices=present;info->switches=b->arbiter.switches;
    if(chosen>=0 && chosen!=b->reported){
        SDL_Gamepad *pad=b->devices[chosen].pad;
        const char *name=SDL_GetGamepadName(pad),*type=SDL_GetGamepadStringForType(SDL_GetGamepadType(pad));
        snprintf(info->device,sizeof info->device,"%s",name&&*name?name:"SDL gamepad");
        snprintf(info->type,sizeof info->type,"%s",type&&*type?type:"unknown");
        info->vendor=SDL_GetGamepadVendor(pad);info->product=SDL_GetGamepadProduct(pad);info->slot=(uint32_t)chosen;
    }
    b->reported=chosen;
}
static void sdl_destroy(void *impl) {
    sdl_backend *b=impl;
    for(int s=0;s<FGO_GAMEPAD_DEVICES;++s)if(b->devices[s].pad)SDL_CloseGamepad(b->devices[s].pad);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    free(b);
}
fgo_status fgo_gamepad_create_sdl3(fgo_gamepad **out) {
    if(!out)return FGO_INVALID;
    *out=NULL;
    /* This process has its own main and its own window. SDL gets a private thread for device notifications
       (Windows delivers them to a hidden window that someone has to pump), reports devices whatever window has
       the focus (the logical layer decides what focus means) and installs no signal handlers. */
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD,"1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS,"1");
    if(!SDL_InitSubSystem(SDL_INIT_GAMEPAD))return FGO_UNAVAILABLE;
    sdl_backend *b=calloc(1,sizeof *b);
    static const fgo_gamepad_impl_ops ops={sdl_poll,sdl_destroy};
    if(!b || fgo_gamepad_create_impl("sdl3",&ops,b,out)){free(b);SDL_QuitSubSystem(SDL_INIT_GAMEPAD);*out=NULL;return FGO_UNAVAILABLE;}
    b->reported=-1;
    return FGO_OK;
}
