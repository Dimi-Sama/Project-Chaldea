/* DualShock 4 gamepad backend for the PlayStation 4 (libScePad), behind the standard fgo_gamepad_state of game_input.h:
 * the same positional mapping SDL3 gives a DualShock 4 on a PC, so the bindings, dead zone and game bridge above it are
 * unchanged. Cross / circle / square / triangle = A / B / X / Y (south / east / west / north), Options = Start, L1/R1 =
 * shoulders, L2/R2 = triggers (analog), L3/R3 = stick buttons.
 *
 * One platform binding differs from a PC: the Share button belongs to the system on a PS4 and is never delivered to an
 * application, so the touch pad click stands in for Back (the overlay's pointer mode). The PS button stays the system's.
 *
 * Hot-plug: the pad of the initial user is opened when it appears and re-probed about once a second while absent. */
#include "gamepad_private.h"
#include "gamepad_ps4.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#ifdef FGO_PS5
#define FGO_PAD_NAME "DualSense (user %d)"
#define FGO_PAD_TYPE "ps5"
int sceUserServiceInitialize(const void *);
#else
#define FGO_PAD_NAME "DualShock 4 (user %d)"
#define FGO_PAD_TYPE "ps4"
#endif
typedef struct { uint32_t buttons; uint8_t lx, ly, rx, ry, l2, r2; uint16_t padding; float quat[4], vel[3], accel[3];
                 uint8_t fingers, pad1[3]; uint32_t pad2; struct { uint16_t x, y; uint8_t id, pad[3]; } touch[2];
                 uint8_t connected; uint64_t timestamp; uint8_t ext[16]; uint8_t count; uint8_t unknown[15]; } ps4_pad_data;
int scePadInit(void);
int scePadOpen(int user, int type, int index, void *param);
int scePadClose(int handle);
int scePadReadState(int handle, ps4_pad_data *data);
int sceUserServiceGetInitialUser(int *user);
enum { B_L3 = 0x2, B_R3 = 0x4, B_OPTIONS = 0x8, B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80,
       B_L1 = 0x400, B_R1 = 0x800, B_TRIANGLE = 0x1000, B_CIRCLE = 0x2000, B_CROSS = 0x4000, B_SQUARE = 0x8000,
       B_TOUCH_PAD = 0x100000 };

typedef struct { int handle, user; uint64_t next_probe_ns; fgo_ps4_touch touch; } ps4_pad;
static uint64_t now_monotonic(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
static float stick(uint8_t raw) { const float v = ((float)raw - 128.0f) / 127.0f; return v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v; }

void fgo_gamepad_from_ps4(uint32_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, uint8_t l2, uint8_t r2, fgo_gamepad_state *out) {
    static const struct { uint32_t ps4, button; } map[] = {
        {B_CROSS, FGO_PAD_A}, {B_CIRCLE, FGO_PAD_B}, {B_SQUARE, FGO_PAD_X}, {B_TRIANGLE, FGO_PAD_Y},
        #ifndef FGO_PS5 /* there it is the touch of the pointer (overlay.rs) */
        {B_TOUCH_PAD, FGO_PAD_BACK},
#endif
        {B_OPTIONS, FGO_PAD_START}, {B_L3, FGO_PAD_LEFT_STICK}, {B_R3, FGO_PAD_RIGHT_STICK},
        {B_L1, FGO_PAD_LEFT_SHOULDER}, {B_R1, FGO_PAD_RIGHT_SHOULDER}, {B_UP, FGO_PAD_DPAD_UP}, {B_DOWN, FGO_PAD_DPAD_DOWN},
        {B_LEFT, FGO_PAD_DPAD_LEFT}, {B_RIGHT, FGO_PAD_DPAD_RIGHT}};
    memset(out, 0, sizeof *out);
    out->connected = 1;
    for (size_t i = 0; i < sizeof map / sizeof *map; ++i) if (buttons & map[i].ps4) out->buttons |= map[i].button;
    /* the pad's axes grow to the right and DOWN; the standard state's +y is up */
    out->left_x = stick(lx); out->left_y = -stick(ly); out->right_x = stick(rx); out->right_y = -stick(ry);
    out->left_trigger = (float)l2 / 255.0f; out->right_trigger = (float)r2 / 255.0f;
}

static void ps4_poll(void *impl, uint64_t now_ns, fgo_gamepad_info *info, fgo_gamepad_state *out) {
    ps4_pad *p = impl; (void)now_ns;
    memset(out, 0, sizeof *out);
    if (p->handle < 0) {
        const uint64_t now = now_monotonic();
        if (now < p->next_probe_ns) return;
        p->next_probe_ns = now + 1000000000u;
        p->handle = scePadOpen(p->user, 0, 0, NULL);
        if (p->handle < 0) return;
    }
    ps4_pad_data d; memset(&d, 0, sizeof d);
    if (scePadReadState(p->handle, &d) < 0 || !d.connected) {
        p->touch.fingers = 0; info->devices = 0; return;
    }
#ifdef FGO_PS5
    if (d.buttons & 0x80000000u) { p->touch.fingers = p->touch.click = 0; info->devices = 0; return; } /* the system has it, for its own menus */
#endif
    fgo_gamepad_from_ps4(d.buttons, d.lx, d.ly, d.rx, d.ry, d.l2, d.r2, out);
    p->touch.fingers = d.fingers > 2 ? 2 : d.fingers;
    for (uint32_t i = 0; i < 2; ++i) { p->touch.x[i] = d.touch[i].x; p->touch.y[i] = d.touch[i].y; p->touch.id[i] = d.touch[i].id; }
    p->touch.click = (d.buttons & B_TOUCH_PAD) != 0;
    info->devices = 1;
    if (!info->device[0]) { snprintf(info->device, sizeof info->device, FGO_PAD_NAME, p->user); snprintf(info->type, sizeof info->type, FGO_PAD_TYPE); }
}
static void ps4_destroy(void *impl) { ps4_pad *p = impl; if (p->handle >= 0) scePadClose(p->handle); free(p); }

static ps4_pad *current;
fgo_status fgo_gamepad_create_ps4(fgo_gamepad **out) {
    if (!out) return FGO_INVALID;
    *out = NULL;
    static int initialized;
#ifdef FGO_PS5
    if (!initialized) sceUserServiceInitialize(NULL);
#endif
    if (!initialized) { if (scePadInit() < 0) return FGO_UNAVAILABLE; initialized = 1; }
    ps4_pad *p = calloc(1, sizeof *p);
    if (!p) return FGO_UNAVAILABLE;
    p->handle = -1;
    if (sceUserServiceGetInitialUser(&p->user) < 0) { free(p); return FGO_UNAVAILABLE; }
    static const fgo_gamepad_impl_ops ops = {ps4_poll, ps4_destroy};
    if (fgo_gamepad_create_impl("ps4", &ops, p, out)) { free(p); return FGO_UNAVAILABLE; }
    current = p;
    return FGO_OK;
}
int fgo_gamepad_ps4_touch(fgo_ps4_touch *out) { if (!current || !out) return 0; *out = current->touch; return 1; }
