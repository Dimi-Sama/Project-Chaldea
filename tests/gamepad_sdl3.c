/* SDL3 gamepad backend (src/runtime/gamepad_sdl3.c), driven through SDL's own virtual joysticks: devices that SDL
   creates inside this process and reports through exactly the code path a controller's driver uses above the HID
   layer. So detection, hot-plug, the position mapping, the axis conventions, device identity and the choice among
   several devices are tested on the real backend, deterministically and without hardware.

   It is NOT a hardware test: no USB or Bluetooth controller, no HID driver and no vendor report format is involved.
   For that, run this program by hand with a controller attached:

       gamepad_sdl3_tests --watch [seconds]      (default 30)
       gamepad_sdl3_tests --bench [polls]        (default 600) what one poll costs with the attached controllers

   which prints the device SDL found (name, family, vendor:product) and every change of its buttons, sticks and
   triggers, next to the game action the default bindings give it. */
#include "gamepad.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { checks++; if (!(test)) { fprintf(stderr, "gamepad sdl3 contract line %d: %s\n", __LINE__, #test); return 1; } } while (0)
#define NEAR(a, b) (fabsf((a) - (b)) < 0.002f)
#define BIT(action) (1u << (action))
static unsigned checks;
static uint64_t now_ns;
static fgo_gamepad_state poll_pad(fgo_gamepad *pad) {
    fgo_gamepad_state g; memset(&g, 0, sizeof g);
    now_ns += UINT64_C(16666667);
    if (fgo_gamepad_poll(pad, now_ns, &g) != FGO_OK) memset(&g, 0xff, sizeof g);
    return g;
}
/* A virtual standard gamepad: SDL's own layout, button n = SDL_GamepadButton n, axis n = SDL_GamepadAxis n. */
static SDL_JoystickID attach(const char *name, Uint16 vendor, Uint16 product) {
    SDL_VirtualJoystickDesc desc; SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD; desc.naxes = SDL_GAMEPAD_AXIS_COUNT; desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.vendor_id = vendor; desc.product_id = product; desc.name = name;
    return SDL_AttachVirtualJoystick(&desc);
}
static const char *const action_names[FGO_ACTION_COUNT] = {"attack", "dash", "switch target", "Noble Phantasm", "centre camera"};

static int watch(int seconds) {
    fgo_gamepad *pad = NULL; fgo_gamepad_info info; fgo_game_input input; fgo_game_input_frame frame;
    if (fgo_gamepad_create_sdl3(&pad) != FGO_OK) { fprintf(stderr, "SDL3 gamepad backend could not start\n"); return 1; }
    fgo_game_input_init(&input, NULL);
    fgo_host_input_event focus = {FGO_HOST_FOCUS_GAINED, 0}; fgo_game_input_host_sink(&input, &focus);
    printf("SDL %d.%d.%d gamepad backend. Watching for %d s: plug in / press / move. Ctrl+C to stop.\n",
           SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()), SDL_VERSIONNUM_MICRO(SDL_GetVersion()), seconds);
    fgo_gamepad_state last; memset(&last, 0, sizeof last);
    char device[64] = ""; int last_x = 0, last_y = 0; uint32_t last_held = 0;
    for (uint64_t tick = 0; tick < (uint64_t)seconds * 60; ++tick) {
        fgo_gamepad_state g = poll_pad(pad);
        fgo_gamepad_get_info(pad, &info);
        if (g.connected && strcmp(device, info.device)) {
            snprintf(device, sizeof device, "%s", info.device);
            printf("CONNECTED  \"%s\"  family=%s  vendor:product=%04x:%04x  (gamepads present: %u)\n", info.device, info.type, info.vendor, info.product, info.devices);
        }
        if (!g.connected && last.connected) { printf("DISCONNECTED\n"); device[0] = 0; }
        if (g.connected && g.buttons != last.buttons) printf("  buttons 0x%05x\n", g.buttons);
        fgo_game_input_pad(&input, &g);
        if (fgo_game_input_step(&input, tick + 1, &frame) == FGO_OK) {
            const int x = (int)lroundf(frame.move_x * 10.0f), y = (int)lroundf(frame.move_y * 10.0f);
            if (x != last_x || y != last_y) printf("  move (%+.1f, %+.1f)   raw left stick (%+.2f, %+.2f)\n", (double)frame.move_x, (double)frame.move_y, (double)g.left_x, (double)g.left_y);
            last_x = x; last_y = y;
            for (unsigned a = 0; a < FGO_ACTION_COUNT; ++a) {
                if (frame.pressed & BIT(a)) printf("  %-14s pressed\n", action_names[a]);
                if (frame.released & BIT(a)) printf("  %-14s released\n", action_names[a]);
            }
            last_held = frame.held;
        }
        last = g;
        fflush(stdout);
        SDL_Delay(16);
    }
    (void)last_held;
    fgo_gamepad_get_info(pad, &info);
    printf("done: polls=%llu connects=%llu disconnects=%llu device switches=%llu\n", (unsigned long long)info.polls,
           (unsigned long long)info.connects, (unsigned long long)info.disconnects, (unsigned long long)info.switches);
    fgo_gamepad_destroy(pad);
    return 0;
}

/* What one poll of the backend costs with the controllers that are attached now: the game polls once per pass. */
static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static int bench(int polls) {
    fgo_gamepad *pad = NULL; fgo_gamepad_info info; static uint64_t cost[20000]; uint64_t sum = 0;
    if (polls > 20000) polls = 20000;
    if (fgo_gamepad_create_sdl3(&pad) != FGO_OK) { fprintf(stderr, "SDL3 gamepad backend could not start\n"); return 1; }
    for (int i = 0; i < 60; ++i) { poll_pad(pad); SDL_Delay(16); }          /* let the devices be adopted */
    for (int i = 0; i < polls; ++i) {
        const uint64_t before = SDL_GetTicksNS();
        poll_pad(pad);
        cost[i] = SDL_GetTicksNS() - before; sum += cost[i];
        SDL_Delay(16);
    }
    fgo_gamepad_get_info(pad, &info);
    qsort(cost, (size_t)polls, sizeof *cost, cmp_u64);
    printf("SDL3 backend poll cost over %d polls, 16 ms apart, device \"%s\" (gamepads present: %u):\n", polls, info.device, info.devices);
    printf("  mean %.1f us  median %.1f us  p95 %.1f us  p99 %.1f us  max %.1f us\n", (double)sum / polls / 1000.0, (double)cost[polls / 2] / 1000.0,
           (double)cost[polls * 95 / 100] / 1000.0, (double)cost[polls * 99 / 100] / 1000.0, (double)cost[polls - 1] / 1000.0);
    fgo_gamepad_destroy(pad);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "--watch")) return watch(argc >= 3 && atoi(argv[2]) > 0 ? atoi(argv[2]) : 30);
    if (argc >= 2 && !strcmp(argv[1], "--bench")) return bench(argc >= 3 && atoi(argv[2]) > 0 ? atoi(argv[2]) : 600);

    fgo_gamepad *pad = NULL; fgo_gamepad_info info; fgo_gamepad_state g;
    CHECK(fgo_gamepad_sdl3_available() == 1);
    CHECK(fgo_gamepad_create_sdl3(NULL) == FGO_INVALID);
    CHECK(fgo_gamepad_create_sdl3(&pad) == FGO_OK && pad);
    for (int i = 0; i < 3; ++i) g = poll_pad(pad);
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && !strcmp(info.backend, "sdl3") && info.polls == 3);
    if (g.connected || info.devices) {
        /* The deterministic part needs to know every device. Say so instead of guessing around a real controller. */
        printf("SKIP gamepad sdl3 contract: a physical gamepad is attached (\"%s\", %s, %04x:%04x, %u present).\n"
               "     Unplug it for the automated contract, or use --watch to test the controller itself.\n",
               info.device, info.type, info.vendor, info.product, info.devices);
        fgo_gamepad_destroy(pad);
        return 0;
    }
    CHECK(!info.connected && !info.connects && !info.device[0]);
    /* This test owns the virtual devices, so it keeps SDL's device subsystem alive itself: destroying the backend
       further down must not take the devices with it. */
    CHECK(SDL_InitSubSystem(SDL_INIT_GAMEPAD));

    /* ---- detection: a device that appears is picked up by polling alone ---- */
    SDL_JoystickID first = attach("Owned Virtual Pad One", 0x1209, 0x0001);
    CHECK(first != 0);
    SDL_Joystick *one = SDL_OpenJoystick(first);
    CHECK(one != NULL);
    g = poll_pad(pad);
    CHECK(g.connected == 1 && !g.buttons);
    CHECK(g.left_x == 0 && g.left_y == 0 && g.right_x == 0 && g.right_y == 0 && g.left_trigger == 0 && g.right_trigger == 0);
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && info.connected && info.connects == 1 && info.devices == 1);
    CHECK(!strcmp(info.device, "Owned Virtual Pad One") && info.vendor == 0x1209 && info.product == 0x0001 && info.type[0]);
    printf("  virtual device as SDL reports it: \"%s\" family=%s %04x:%04x\n", info.device, info.type, info.vendor, info.product);

    /* ---- axes: extremes, sign conventions (+x right, +y UP), triggers 0..1 ---- */
    CHECK(SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTX, 32767) && SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTY, -32768));
    g = poll_pad(pad);
    CHECK(g.left_x == 1.0f && g.left_y == 1.0f);                       /* SDL's "up" is negative; the standard state's is positive */
    CHECK(SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTX, -32768) && SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTY, 32767));
    CHECK(SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_RIGHTX, 16384) && SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_RIGHTY, -16384));
    g = poll_pad(pad);
    CHECK(g.left_x == -1.0f && g.left_y == -1.0f && NEAR(g.right_x, 16384.0f / 32767.0f) && g.right_y == 0.5f);
    CHECK(SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767) && SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768));
    g = poll_pad(pad);
    CHECK(g.right_trigger == 1.0f && g.left_trigger == 0.0f);
    for (int axis = 0; axis < SDL_GAMEPAD_AXIS_COUNT; ++axis)
        CHECK(SDL_SetJoystickVirtualAxis(one, axis, axis >= SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? -32768 : 0));
    g = poll_pad(pad);
    CHECK(g.left_x == 0 && g.left_y == 0 && g.right_x == 0 && g.right_y == 0 && g.left_trigger == 0 && g.right_trigger == 0);

    /* ---- buttons by position: one at a time, every standard button, and nothing for the extra ones ---- */
    static const struct { SDL_GamepadButton sdl; uint32_t button; } map[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, FGO_PAD_A}, {SDL_GAMEPAD_BUTTON_EAST, FGO_PAD_B}, {SDL_GAMEPAD_BUTTON_WEST, FGO_PAD_X},
        {SDL_GAMEPAD_BUTTON_NORTH, FGO_PAD_Y}, {SDL_GAMEPAD_BUTTON_BACK, FGO_PAD_BACK}, {SDL_GAMEPAD_BUTTON_GUIDE, FGO_PAD_GUIDE},
        {SDL_GAMEPAD_BUTTON_START, FGO_PAD_START}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, FGO_PAD_LEFT_STICK},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, FGO_PAD_RIGHT_STICK}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, FGO_PAD_LEFT_SHOULDER},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, FGO_PAD_RIGHT_SHOULDER}, {SDL_GAMEPAD_BUTTON_DPAD_UP, FGO_PAD_DPAD_UP},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, FGO_PAD_DPAD_DOWN}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, FGO_PAD_DPAD_LEFT},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, FGO_PAD_DPAD_RIGHT}};
    for (size_t i = 0; i < sizeof map / sizeof *map; ++i) {
        CHECK(SDL_SetJoystickVirtualButton(one, map[i].sdl, true));
        g = poll_pad(pad); CHECK(g.connected && g.buttons == map[i].button);
        CHECK(SDL_SetJoystickVirtualButton(one, map[i].sdl, false));
        g = poll_pad(pad); CHECK(g.connected && g.buttons == 0);
    }
    for (int extra = SDL_GAMEPAD_BUTTON_MISC1; extra < SDL_GAMEPAD_BUTTON_COUNT; ++extra) {
        CHECK(SDL_SetJoystickVirtualButton(one, extra, true));
        g = poll_pad(pad); CHECK(g.buttons == 0);                      /* paddles, touchpad, share: not part of the standard state */
        CHECK(SDL_SetJoystickVirtualButton(one, extra, false));
    }

    /* ---- through the logical layer: dead zone, press / hold / release, exactly as for any other backend ---- */
    fgo_game_input input; fgo_game_input_frame frame; uint64_t tick = 0;
    CHECK(fgo_game_input_init(&input, NULL) == FGO_OK);
    fgo_host_input_event gained = {FGO_HOST_FOCUS_GAINED, 0}; fgo_game_input_host_sink(&input, &gained);
    CHECK(SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTX, 6553));          /* 20 %: inside the 24 % dead zone */
    g = poll_pad(pad); fgo_game_input_pad(&input, &g);
    CHECK(fgo_game_input_step(&input, ++tick, &frame) == FGO_OK && frame.move_x == 0 && frame.move_y == 0 && !frame.pad_active);
    CHECK(SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTX, 0) && SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTY, -32768));
    CHECK(SDL_SetJoystickVirtualButton(one, SDL_GAMEPAD_BUTTON_WEST, true));       /* west = attack: X on an Xbox pad, square on a DualSense */
    g = poll_pad(pad); fgo_game_input_pad(&input, &g);
    CHECK(fgo_game_input_step(&input, ++tick, &frame) == FGO_OK && frame.move_x == 0 && frame.move_y == 1.0f);
    CHECK(frame.pressed == BIT(FGO_ACTION_ATTACK) && frame.held == BIT(FGO_ACTION_ATTACK) && frame.pad_active);
    g = poll_pad(pad); fgo_game_input_pad(&input, &g);
    CHECK(fgo_game_input_step(&input, ++tick, &frame) == FGO_OK && !frame.pressed && frame.held == BIT(FGO_ACTION_ATTACK));

    /* ---- disconnect while moving and holding: neutral and released on the next frame ---- */
    CHECK(SDL_DetachVirtualJoystick(first));
    g = poll_pad(pad);
    CHECK(!g.connected && !g.buttons && g.left_y == 0);
    fgo_game_input_pad(&input, &g);
    CHECK(fgo_game_input_step(&input, ++tick, &frame) == FGO_OK && frame.move_y == 0 && !frame.held && frame.released == BIT(FGO_ACTION_ATTACK));
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && !info.connected && info.disconnects == 1 && !info.device[0] && !info.type[0] && info.devices == 0);
    SDL_CloseJoystick(one); one = NULL;
    for (int i = 0; i < 3; ++i) { g = poll_pad(pad); CHECK(!g.connected); }

    /* ---- reconnection ---- */
    first = attach("Owned Virtual Pad One", 0x1209, 0x0001);
    CHECK(first != 0 && (one = SDL_OpenJoystick(first)) != NULL);
    g = poll_pad(pad);
    CHECK(g.connected && !g.buttons && fgo_gamepad_get_info(pad, &info) == FGO_OK && info.connects == 2 && !strcmp(info.device, "Owned Virtual Pad One"));

    /* ---- two devices: one state, the idle device yields to the one being used, nothing is summed ---- */
    SDL_JoystickID second = attach("Owned Virtual Pad Two", 0x1209, 0x0002);
    CHECK(second != 0);
    SDL_Joystick *two = SDL_OpenJoystick(second);
    CHECK(two != NULL);
    g = poll_pad(pad);
    CHECK(g.connected && fgo_gamepad_get_info(pad, &info) == FGO_OK && info.devices == 2 && info.product == 0x0001 && info.switches == 0);
    CHECK(SDL_SetJoystickVirtualAxis(one, SDL_GAMEPAD_AXIS_LEFTX, 9830));          /* pad one drifts at 30 %: not a deliberate input */
    CHECK(SDL_SetJoystickVirtualButton(two, SDL_GAMEPAD_BUTTON_SOUTH, true));
    g = poll_pad(pad);
    CHECK(g.connected && g.buttons == FGO_PAD_A && g.left_x == 0);                 /* pad two's state alone */
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && info.switches == 1 && info.product == 0x0002 && !strcmp(info.device, "Owned Virtual Pad Two"));
    CHECK(SDL_SetJoystickVirtualButton(one, SDL_GAMEPAD_BUTTON_NORTH, true));      /* pad two is busy: pad one cannot take over or add to it */
    g = poll_pad(pad);
    CHECK(g.buttons == FGO_PAD_A && fgo_gamepad_get_info(pad, &info) == FGO_OK && info.switches == 1);
    /* The device in use is unplugged while its button is held: released first, then the other device is used. */
    CHECK(SDL_DetachVirtualJoystick(second));
    g = poll_pad(pad);
    CHECK(!g.connected && !g.buttons);
    g = poll_pad(pad);
    CHECK(g.connected && g.buttons == FGO_PAD_Y && NEAR(g.left_x, 9830.0f / 32767.0f));
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && info.product == 0x0001 && info.devices == 1 && info.connects == 3 && info.disconnects == 2);
    SDL_CloseJoystick(two);

    /* ---- shutdown and restart of the backend with a device present ---- */
    fgo_gamepad_destroy(pad); pad = NULL;
    CHECK(fgo_gamepad_create_named("sdl3", &pad) == FGO_OK);
    g = poll_pad(pad);
    CHECK(g.connected && g.buttons == FGO_PAD_Y);
    CHECK(SDL_DetachVirtualJoystick(first));
    SDL_CloseJoystick(one);
    g = poll_pad(pad); CHECK(!g.connected);
    fgo_gamepad_destroy(pad);
    /* The default backend is this one when it is built in. */
    CHECK(fgo_gamepad_create_default(&pad) == FGO_OK && fgo_gamepad_get_info(pad, &info) == FGO_OK && !strcmp(info.backend, "sdl3"));
    fgo_gamepad_destroy(pad);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    SDL_Quit();

    printf("PASS gamepad sdl3: %u checks on SDL %d.%d.%d virtual devices (detection, axes, positional buttons, dead zone, edges, "
           "disconnect while held, reconnection, two devices, restart). No physical controller was involved.\n",
           checks, SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()), SDL_VERSIONNUM_MICRO(SDL_GetVersion()));
    return 0;
}
