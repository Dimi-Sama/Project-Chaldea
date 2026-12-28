#include "gamepad_private.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef FGO_HAVE_PS4_PAD
#include "gamepad_ps4.h"
#endif
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

enum { KIND_NONE=1,KIND_CONTROLLED=2,KIND_XINPUT=3,KIND_IMPL=4 };
enum { XINPUT_SLOTS=4 };
#define REPROBE_NS UINT64_C(1000000000)
struct fgo_gamepad {
    uint32_t kind;
    fgo_gamepad_info info;
    fgo_gamepad_state controlled;
    fgo_gamepad_impl_ops ops;void *impl;
#ifdef _WIN32
    HMODULE library;
    DWORD (WINAPI *get_state)(DWORD,void *);
    int32_t slot;            /* device in use, -1 = none */
    uint64_t next_probe_ns;  /* earliest time empty slots are probed again */
    uint32_t probed;
#endif
};

static fgo_status create(uint32_t kind,const char *backend,fgo_gamepad **out) {
    if(!out)return FGO_INVALID;
    *out=NULL;
    fgo_gamepad *pad=calloc(1,sizeof *pad);
    if(!pad)return FGO_UNAVAILABLE;
    pad->kind=kind;snprintf(pad->info.backend,sizeof pad->info.backend,"%s",backend);
#ifdef _WIN32
    pad->slot=-1;
#endif
    *out=pad;return FGO_OK;
}
fgo_status fgo_gamepad_create_none(fgo_gamepad **out) { return create(KIND_NONE,"none",out); }
fgo_status fgo_gamepad_create_impl(const char *backend,const fgo_gamepad_impl_ops *ops,void *impl,fgo_gamepad **out) {
    if(!backend || !ops || !ops->poll || !ops->destroy || !impl)return FGO_INVALID;
    fgo_status status=create(KIND_IMPL,backend,out);
    if(status)return status;
    (*out)->ops=*ops;(*out)->impl=impl;return FGO_OK;
}

int fgo_gamepad_state_active(const fgo_gamepad_state *state) {
    if(!state || !state->connected)return 0;
    if(state->buttons)return 1;
    const float stick[2]={state->left_x*state->left_x+state->left_y*state->left_y,state->right_x*state->right_x+state->right_y*state->right_y};
    /* Written so that a non-finite value counts as idle. */
    return stick[0]>0.25f || stick[1]>0.25f || state->left_trigger>0.5f || state->right_trigger>0.5f;
}
int fgo_gamepad_arbiter_step(fgo_gamepad_arbiter *arbiter,const fgo_gamepad_state devices[FGO_GAMEPAD_DEVICES],fgo_gamepad_state *out) {
    if(out)memset(out,0,sizeof *out);
    if(!arbiter || !devices || !out || arbiter->active>FGO_GAMEPAD_DEVICES)return -1;
    if(arbiter->active && !devices[arbiter->active-1].connected){arbiter->active=0;return -1;}
    int busy=-1,first=-1;
    for(int i=0;i<FGO_GAMEPAD_DEVICES;++i){
        if(!devices[i].connected)continue;
        if(first<0)first=i;
        if(busy<0 && (uint32_t)i+1!=arbiter->active && fgo_gamepad_state_active(&devices[i]))busy=i;
    }
    if(!arbiter->active){
        if(first<0)return -1;
        arbiter->active=(uint32_t)(busy>=0?busy:first)+1;
    } else if(busy>=0 && !fgo_gamepad_state_active(&devices[arbiter->active-1])){
        arbiter->active=(uint32_t)busy+1;++arbiter->switches;
    }
    *out=devices[arbiter->active-1];out->connected=1;
    return (int)arbiter->active-1;
}
fgo_status fgo_gamepad_create_controlled(fgo_gamepad **out) { return create(KIND_CONTROLLED,"controlled",out); }
fgo_status fgo_gamepad_controlled_set(fgo_gamepad *pad,const fgo_gamepad_state *state) {
    if(!pad || pad->kind!=KIND_CONTROLLED)return FGO_INVALID;
    if(state && state->connected)pad->controlled=*state;else memset(&pad->controlled,0,sizeof pad->controlled);
    return FGO_OK;
}

void fgo_gamepad_from_xinput(uint16_t buttons,uint8_t left_trigger,uint8_t right_trigger,
                             int16_t left_x,int16_t left_y,int16_t right_x,int16_t right_y,fgo_gamepad_state *out) {
    if(!out)return;
    /* XINPUT_GAMEPAD_*: d-pad up/down/left/right 1/2/4/8, start 0x10, back 0x20, thumbs 0x40/0x80,
       shoulders 0x100/0x200, guide 0x400 (only from the extended call), A/B/X/Y 0x1000..0x8000. */
    static const struct { uint16_t raw; uint32_t button; } map[]={
        {0x0001,FGO_PAD_DPAD_UP},{0x0002,FGO_PAD_DPAD_DOWN},{0x0004,FGO_PAD_DPAD_LEFT},{0x0008,FGO_PAD_DPAD_RIGHT},
        {0x0010,FGO_PAD_START},{0x0020,FGO_PAD_BACK},{0x0040,FGO_PAD_LEFT_STICK},{0x0080,FGO_PAD_RIGHT_STICK},
        {0x0100,FGO_PAD_LEFT_SHOULDER},{0x0200,FGO_PAD_RIGHT_SHOULDER},{0x0400,FGO_PAD_GUIDE},
        {0x1000,FGO_PAD_A},{0x2000,FGO_PAD_B},{0x4000,FGO_PAD_X},{0x8000,FGO_PAD_Y}};
    fgo_gamepad_state state={0};
    state.connected=1;
    for(size_t i=0;i<sizeof map/sizeof *map;++i)if(buttons&map[i].raw)state.buttons|=map[i].button;
    /* -32768..32767 to -1..1; XInput's +Y is already "up". */
    const int16_t raw[4]={left_x,left_y,right_x,right_y};
    float *axis[4]={&state.left_x,&state.left_y,&state.right_x,&state.right_y};
    for(unsigned i=0;i<4;++i)*axis[i]=raw[i]<0?(float)raw[i]/32768.0f:(float)raw[i]/32767.0f;
    state.left_trigger=(float)left_trigger/255.0f;state.right_trigger=(float)right_trigger/255.0f;
    *out=state;
}

#ifdef _WIN32
typedef struct { uint32_t packet; uint16_t buttons; uint8_t left_trigger,right_trigger; int16_t left_x,left_y,right_x,right_y; } xinput_state;
fgo_status fgo_gamepad_create_xinput(fgo_gamepad **out) {
    fgo_status status=create(KIND_XINPUT,"xinput",out);
    if(status)return status;
    fgo_gamepad *pad=*out;
    static const char *const names[]={"xinput1_4.dll","xinput1_3.dll","xinput9_1_0.dll"};
    for(size_t i=0;i<sizeof names/sizeof *names && !pad->library;++i)
        pad->library=LoadLibraryExA(names[i],NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(pad->library)pad->get_state=(DWORD (WINAPI *)(DWORD,void *))(void *)GetProcAddress(pad->library,"XInputGetState");
    if(!pad->get_state){fgo_gamepad_destroy(pad);*out=NULL;return FGO_UNAVAILABLE;}
    return FGO_OK;
}
static int xinput_read(fgo_gamepad *pad,int32_t slot,fgo_gamepad_state *out) {
    xinput_state raw;memset(&raw,0,sizeof raw);
    if(pad->get_state((DWORD)slot,&raw)!=ERROR_SUCCESS)return 0;
    fgo_gamepad_from_xinput(raw.buttons,raw.left_trigger,raw.right_trigger,raw.left_x,raw.left_y,raw.right_x,raw.right_y,out);
    return 1;
}
static void xinput_poll(fgo_gamepad *pad,uint64_t now_ns,fgo_gamepad_state *out) {
    if(pad->slot>=0){
        if(xinput_read(pad,pad->slot,out))return;
        /* Unplugged (or asleep): report it now, look for a device again right away. */
        pad->slot=-1;pad->next_probe_ns=0;pad->probed=0;
    }
    /* Asking an empty slot is slow on some systems, so empty slots are probed about once a second. */
    if(pad->probed && now_ns<pad->next_probe_ns)return;
    pad->probed=1;pad->next_probe_ns=now_ns+REPROBE_NS;
    for(int32_t slot=0;slot<XINPUT_SLOTS;++slot)
        if(xinput_read(pad,slot,out)){
            pad->slot=slot;pad->info.slot=(uint32_t)slot;
            snprintf(pad->info.device,sizeof pad->info.device,"XInput controller %d",slot);
            return;
        }
}
#endif

#ifndef FGO_HAVE_SDL3
fgo_status fgo_gamepad_create_sdl3(fgo_gamepad **out) { if(out)*out=NULL;return FGO_UNAVAILABLE; }
int fgo_gamepad_sdl3_available(void) { return 0; }
#endif
fgo_status fgo_gamepad_create_named(const char *name,fgo_gamepad **out) {
    if(out)*out=NULL;
    if(!name || !out)return FGO_INVALID;
    if(!strcmp(name,"auto"))return fgo_gamepad_create_default(out);
    if(!strcmp(name,"none"))return fgo_gamepad_create_none(out);
    if(!strcmp(name,"sdl3"))return fgo_gamepad_create_sdl3(out);
#ifdef FGO_HAVE_PS4_PAD
    if(!strcmp(name,"ps4"))return fgo_gamepad_create_ps4(out);
#endif
#ifdef _WIN32
    if(!strcmp(name,"xinput"))return fgo_gamepad_create_xinput(out);
#else
    if(!strcmp(name,"xinput"))return FGO_UNAVAILABLE;
#endif
    return FGO_INVALID;
}
fgo_status fgo_gamepad_create_default(fgo_gamepad **out) {
#ifdef FGO_HAVE_PS4_PAD
    if(fgo_gamepad_create_ps4(out)==FGO_OK)return FGO_OK;
#endif
    if(fgo_gamepad_create_sdl3(out)==FGO_OK)return FGO_OK;
#ifdef _WIN32
    if(fgo_gamepad_create_xinput(out)==FGO_OK)return FGO_OK;
#endif
    return fgo_gamepad_create_none(out);
}
fgo_status fgo_gamepad_poll(fgo_gamepad *pad,uint64_t now_ns,fgo_gamepad_state *out) {
    if(!pad || !out)return FGO_INVALID;
    fgo_gamepad_state state={0};
    (void)now_ns;
    if(pad->kind==KIND_CONTROLLED)state=pad->controlled;
    else if(pad->kind==KIND_IMPL)pad->ops.poll(pad->impl,now_ns,&pad->info,&state);
#ifdef _WIN32
    else if(pad->kind==KIND_XINPUT)xinput_poll(pad,now_ns,&state);
#endif
    ++pad->info.polls;
    if(state.connected && !pad->info.connected)++pad->info.connects;
    if(!state.connected && pad->info.connected){++pad->info.disconnects;pad->info.device[0]=0;pad->info.type[0]=0;pad->info.vendor=pad->info.product=0;}
    if(state.connected && pad->kind==KIND_CONTROLLED && !pad->info.device[0])
        snprintf(pad->info.device,sizeof pad->info.device,"controlled gamepad");
    pad->info.connected=state.connected?1:0;
    *out=state;return FGO_OK;
}
fgo_status fgo_gamepad_get_info(const fgo_gamepad *pad,fgo_gamepad_info *out) {
    if(!pad || !out)return FGO_INVALID;
    *out=pad->info;return FGO_OK;
}
void fgo_gamepad_destroy(fgo_gamepad *pad) {
    if(!pad)return;
    if(pad->kind==KIND_IMPL)pad->ops.destroy(pad->impl);
#ifdef _WIN32
    if(pad->library)FreeLibrary(pad->library);
#endif
    free(pad);
}
