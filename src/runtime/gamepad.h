#ifndef FGO_GAMEPAD_H
#define FGO_GAMEPAD_H
#include "game_input.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Gamepad device backends. A backend turns whatever the platform offers into the standard
   fgo_gamepad_state of game_input.h and nothing more: no bindings, no dead zone, no game
   knowledge. The logical layer (game_input) only ever sees that state, so adding a backend
   (SDL3 Gamepad, evdev, Android) changes no gameplay code.

   Polling is owner-thread, non-blocking and safe every frame. Hot-plug is part of the
   contract: poll reports connected=0 while no device is present and picks up a device that
   appears later; a device that disappears is reported disconnected on the next poll. */
typedef struct fgo_gamepad fgo_gamepad;
typedef struct {
    uint64_t polls,connects,disconnects;
    uint32_t connected,slot;       /* slot: backend-specific index of the device in use */
    char backend[16],device[64];   /* e.g. "xinput", "XInput controller 0"; "sdl3", the device's own name */
    /* Identity of the device in use, when the backend knows it (SDL3): the controller family as the backend
       names it ("xboxone", "ps5", "ps4", "switchpro", "standard", ...) and its USB vendor / product ids. */
    char type[24];
    uint32_t vendor,product;
    uint32_t devices;              /* gamepads present at the last poll */
    uint64_t switches;             /* times the device in use changed to another connected device */
} fgo_gamepad_info;

/* Several gamepads, one player. A backend that sees more than one device hands the logical layer exactly one
   state, never a sum: the device in use stays in use while it is connected and being used; when it is idle and
   another connected device shows a deliberate input, that device takes over (so picking up the other controller
   just works, and nothing held is ever carried from one device to the other). A device in use that disappears
   is reported as a disconnect for one poll, so everything it held is released, before another one is adopted.
   Pure state machine: no device API, used by the SDL3 backend and tested without one. */
enum { FGO_GAMEPAD_DEVICES=4 };
typedef struct { uint32_t active; uint64_t switches; } fgo_gamepad_arbiter;   /* active: device index + 1, 0 = none */
/* A deliberate input on a raw state: any button, a stick beyond half its travel, a trigger beyond half. */
int fgo_gamepad_state_active(const fgo_gamepad_state *);
/* devices[i].connected = 0 for an empty slot. Returns the index of the device whose state is in *out, or -1
   with *out disconnected. */
int fgo_gamepad_arbiter_step(fgo_gamepad_arbiter *,const fgo_gamepad_state devices[FGO_GAMEPAD_DEVICES],fgo_gamepad_state *out);

/* No device, ever (headless runs, tests, platforms without a backend). */
fgo_status fgo_gamepad_create_none(fgo_gamepad **);
/* A gamepad whose state is set by the program: unit tests and labelled validation fixtures.
   It is a device stand-in below the logical layer, so everything above it (bindings, dead
   zone, edges, the bridge into the game) runs exactly as for hardware. It is not evidence
   that any physical controller works. */
fgo_status fgo_gamepad_create_controlled(fgo_gamepad **);
fgo_status fgo_gamepad_controlled_set(fgo_gamepad *,const fgo_gamepad_state *state_or_null_for_unplugged);
#ifdef _WIN32
/* XInput (the system component; loaded at run time, no link dependency): Xbox controllers and
   every pad that presents itself as one. The first connected of the four slots is used; an
   empty slot is re-probed about once a second, not every frame. UNAVAILABLE when the system
   has no XInput library. */
fgo_status fgo_gamepad_create_xinput(fgo_gamepad **);
#endif
/* SDL3 Gamepad (built when the project is configured with FGO_SDL3_ROOT; fgo_gamepad_sdl3_available() says
   whether it was): every controller SDL's gamepad database and HID drivers know, on every platform SDL runs on.
   Xbox controllers, DualSense and DualShock 4 over USB or Bluetooth without a wrapper, Switch Pro, and generic
   pads with a database mapping. Buttons are reported by position (south / east / west / north = A / B / X / Y),
   so no code above this file knows what is printed on them. Up to FGO_GAMEPAD_DEVICES are open at once, one is
   in use (fgo_gamepad_arbiter). UNAVAILABLE when the backend is not built in or SDL cannot start. */
fgo_status fgo_gamepad_create_sdl3(fgo_gamepad **);
int fgo_gamepad_sdl3_available(void);
/* The platform's default backend: SDL3 when built in, else XInput on Windows, else none. Never fails for a
   missing device or library: it falls back down that list. */
fgo_status fgo_gamepad_create_default(fgo_gamepad **);
/* By name: "auto" (the default backend), "sdl3", "xinput", "none". INVALID for another name, UNAVAILABLE when
   that backend is not built in or cannot start (no fallback: the caller asked for it by name). */
fgo_status fgo_gamepad_create_named(const char *name,fgo_gamepad **);

/* now_ns: any monotonic clock; used only to pace re-probing of absent devices. */
fgo_status fgo_gamepad_poll(fgo_gamepad *,uint64_t now_ns,fgo_gamepad_state *out);
fgo_status fgo_gamepad_get_info(const fgo_gamepad *,fgo_gamepad_info *);
void fgo_gamepad_destroy(fgo_gamepad *);

/* Test seam of the XInput backend: the raw XINPUT_GAMEPAD fields to the standard state
   (buttons, signed 16-bit sticks, 8-bit triggers). Pure function. */
void fgo_gamepad_from_xinput(uint16_t buttons,uint8_t left_trigger,uint8_t right_trigger,
                             int16_t left_x,int16_t left_y,int16_t right_x,int16_t right_y,fgo_gamepad_state *out);
#ifdef __cplusplus
}
#endif
#endif
