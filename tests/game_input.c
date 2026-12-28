/* Native gameplay input: the logical layer (keys, gamepad, focus, frame edges, bindings), the gamepad backends below it
   and the bridge onto the original game's input record above it. Owned code only; no game image, no device. */
#include "game_input.h"
#include "gamepad.h"
#include "portable_input.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { \
    fprintf(stderr, "game input check %u line %d: %s\n", checks, __LINE__, #x); \
    return 1; } } while (0)
#define NEAR(a, b) (fabsf((a) - (b)) < 1e-4f)
#define BIT(action) (1u << (action))

static void key(fgo_game_input *s, uint32_t code, int down) {
    const fgo_host_input_event e = {down ? FGO_HOST_KEY_DOWN : FGO_HOST_KEY_UP, code};
    fgo_game_input_host_sink(s, &e);
}
static void focus(fgo_game_input *s, int gained) {
    const fgo_host_input_event e = {gained ? FGO_HOST_FOCUS_GAINED : FGO_HOST_FOCUS_LOST, 0};
    fgo_game_input_host_sink(s, &e);
}
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int set_has(const uint8_t *record, uint32_t set, uint32_t button) { return (record[set + (button >> 3)] >> (button & 7)) & 1; }
static unsigned set_count(const uint8_t *record, uint32_t set) {
    unsigned n = 0;
    for (unsigned i = 0; i < 0x18 * 8; ++i) n += (record[set + (i >> 3)] >> (i & 7)) & 1;
    return n;
}

static int keyboard(void) {
    fgo_game_input s; fgo_game_input_frame f;
    CHECK(fgo_game_input_init(NULL, NULL) == FGO_INVALID);
    CHECK(fgo_game_input_init(&s, NULL) == FGO_OK);
    CHECK(fgo_game_input_step(&s, 1, NULL) == FGO_INVALID);
    focus(&s, 1);
    /* Nothing pressed: neutral. */
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK);
    CHECK(f.move_x == 0 && f.move_y == 0 && !f.held && !f.pressed && !f.released && !f.keyboard_active && !f.pad_active);
    /* W held: continuous forward movement, frame after frame, without any further event. */
    key(&s, FGO_KEY_W, 1);
    for (uint64_t frame = 2; frame < 8; ++frame) {
        CHECK(fgo_game_input_step(&s, frame, &f) == FGO_OK);
        CHECK(f.move_x == 0 && f.move_y == 1.0f && f.keyboard_active);
    }
    /* Simultaneous keys: W+D is a diagonal of length one, not 1.41. */
    key(&s, FGO_KEY_D, 1);
    CHECK(fgo_game_input_step(&s, 8, &f) == FGO_OK);
    CHECK(NEAR(f.move_x, 0.70710678f) && NEAR(f.move_y, 0.70710678f));
    CHECK(NEAR(f.move_x * f.move_x + f.move_y * f.move_y, 1.0f));
    /* Opposite keys cancel; the remaining axis is unaffected. */
    key(&s, FGO_KEY_S, 1);
    CHECK(fgo_game_input_step(&s, 9, &f) == FGO_OK);
    CHECK(f.move_x == 1.0f && f.move_y == 0);
    key(&s, FGO_KEY_S, 0); key(&s, FGO_KEY_D, 0); key(&s, FGO_KEY_W, 0);
    CHECK(fgo_game_input_step(&s, 10, &f) == FGO_OK);
    CHECK(f.move_x == 0 && f.move_y == 0 && !f.keyboard_active);
    /* The arrow keys are a second binding of the same movement; both together are still one deflection. */
    key(&s, FGO_KEY_LEFT, 1); key(&s, FGO_KEY_A, 1);
    CHECK(fgo_game_input_step(&s, 11, &f) == FGO_OK);
    CHECK(f.move_x == -1.0f && f.move_y == 0);
    key(&s, FGO_KEY_A, 0);
    CHECK(fgo_game_input_step(&s, 12, &f) == FGO_OK && f.move_x == -1.0f);
    key(&s, FGO_KEY_LEFT, 0);

    /* Pressed / held / released: one pressed edge however long the key is held. */
    key(&s, FGO_KEY_E, 1);
    CHECK(fgo_game_input_step(&s, 13, &f) == FGO_OK);
    CHECK(f.held == BIT(FGO_ACTION_ATTACK) && f.pressed == BIT(FGO_ACTION_ATTACK) && !f.released);
    for (uint64_t frame = 14; frame < 20; ++frame) {
        key(&s, FGO_KEY_E, 1); /* keyboard auto-repeat that got through: ignored */
        CHECK(fgo_game_input_step(&s, frame, &f) == FGO_OK);
        CHECK(f.held == BIT(FGO_ACTION_ATTACK) && !f.pressed && !f.released);
    }
    CHECK(s.ignored_repeats == 6);
    key(&s, FGO_KEY_E, 0);
    CHECK(fgo_game_input_step(&s, 20, &f) == FGO_OK);
    CHECK(!f.held && !f.pressed && f.released == BIT(FGO_ACTION_ATTACK));
    CHECK(fgo_game_input_step(&s, 21, &f) == FGO_OK && !f.held && !f.pressed && !f.released);
    /* Two keys of one action are one action: no second press, release only when both are up. */
    key(&s, FGO_KEY_E, 1);
    CHECK(fgo_game_input_step(&s, 22, &f) == FGO_OK && f.pressed == BIT(FGO_ACTION_ATTACK));
    key(&s, FGO_KEY_MOUSE_RIGHT, 1);
    CHECK(fgo_game_input_step(&s, 23, &f) == FGO_OK && f.held == BIT(FGO_ACTION_ATTACK) && !f.pressed);
    key(&s, FGO_KEY_E, 0);
    CHECK(fgo_game_input_step(&s, 24, &f) == FGO_OK && f.held == BIT(FGO_ACTION_ATTACK) && !f.released);
    key(&s, FGO_KEY_MOUSE_RIGHT, 0);
    CHECK(fgo_game_input_step(&s, 25, &f) == FGO_OK && f.released == BIT(FGO_ACTION_ATTACK));

    /* Frame drop: a tap that begins and ends between two frames is still one frame of "held" with its edges. */
    key(&s, FGO_KEY_SPACE, 1); key(&s, FGO_KEY_SPACE, 0);
    CHECK(fgo_game_input_step(&s, 40, &f) == FGO_OK);
    CHECK(f.held == BIT(FGO_ACTION_NOBLE_PHANTASM) && f.pressed == BIT(FGO_ACTION_NOBLE_PHANTASM));
    CHECK(fgo_game_input_step(&s, 41, &f) == FGO_OK);
    CHECK(!f.held && f.released == BIT(FGO_ACTION_NOBLE_PHANTASM));
    /* ... and so is a short movement tap. */
    key(&s, FGO_KEY_W, 1); key(&s, FGO_KEY_W, 0);
    CHECK(fgo_game_input_step(&s, 42, &f) == FGO_OK && f.move_y == 1.0f);
    CHECK(fgo_game_input_step(&s, 43, &f) == FGO_OK && f.move_y == 0);
    /* Frames skipped while a key is held: still held, no new press. A repeated frame number repeats the sample. */
    key(&s, FGO_KEY_LEFT_SHIFT, 1);
    CHECK(fgo_game_input_step(&s, 44, &f) == FGO_OK && f.pressed == BIT(FGO_ACTION_DASH));
    CHECK(fgo_game_input_step(&s, 300, &f) == FGO_OK && f.held == BIT(FGO_ACTION_DASH) && !f.pressed);
    fgo_game_input_frame again;
    CHECK(fgo_game_input_step(&s, 300, &again) == FGO_OK && !memcmp(&again, &f, sizeof f));
    CHECK(fgo_game_input_step(&s, 299, &again) == FGO_INVALID);

    /* Focus loss: nothing stays held, whatever was down, and no key-up was needed. */
    key(&s, FGO_KEY_W, 1); key(&s, FGO_KEY_E, 1);
    CHECK(fgo_game_input_step(&s, 301, &f) == FGO_OK && f.move_y == 1.0f && (f.held & BIT(FGO_ACTION_ATTACK)));
    focus(&s, 0);
    CHECK(fgo_game_input_step(&s, 302, &f) == FGO_OK);
    CHECK(f.move_x == 0 && f.move_y == 0 && !f.held && f.released == (BIT(FGO_ACTION_ATTACK) | BIT(FGO_ACTION_DASH)));
    CHECK(s.focus_losses == 1);
    /* The physical key is still down when focus returns; it does not act until it is pressed again. */
    focus(&s, 1);
    CHECK(fgo_game_input_step(&s, 303, &f) == FGO_OK && f.move_y == 0 && !f.held && !f.pressed);
    key(&s, FGO_KEY_W, 0); /* stale release: nothing to release */
    key(&s, FGO_KEY_W, 1);
    CHECK(fgo_game_input_step(&s, 304, &f) == FGO_OK && f.move_y == 1.0f);
    /* A press latched but not yet sampled is dropped by a focus loss too. */
    key(&s, FGO_KEY_SPACE, 1); focus(&s, 0); focus(&s, 1);
    CHECK(fgo_game_input_step(&s, 305, &f) == FGO_OK && !f.held && !f.pressed && f.move_y == 0);
    /* Unknown and out-of-range keys do nothing. */
    key(&s, 0, 1); key(&s, FGO_KEY_LIMIT, 1); key(&s, 0x7fffffff, 1); key(&s, FGO_KEY_Z, 1);
    CHECK(fgo_game_input_step(&s, 306, &f) == FGO_OK && !f.held && f.move_x == 0 && f.move_y == 0);
    /* Every action has its key. */
    key(&s, FGO_KEY_Q, 1); key(&s, FGO_KEY_C, 1);
    CHECK(fgo_game_input_step(&s, 307, &f) == FGO_OK && f.held == (BIT(FGO_ACTION_TARGET) | BIT(FGO_ACTION_CAMERA)));
    return 0;
}

static fgo_gamepad_state pad_state(float lx, float ly, uint32_t buttons) {
    fgo_gamepad_state g; memset(&g, 0, sizeof g);
    g.connected = 1; g.left_x = lx; g.left_y = ly; g.buttons = buttons;
    return g;
}
static int gamepad(void) {
    fgo_game_input s; fgo_game_input_frame f; fgo_gamepad_state g;
    CHECK(fgo_game_input_init(&s, NULL) == FGO_OK);
    focus(&s, 1);
    /* Detection: connecting is counted once, the pad contributes from the next frame. */
    g = pad_state(0, 0, 0); fgo_game_input_pad(&s, &g); fgo_game_input_pad(&s, &g);
    CHECK(s.pad_connects == 1 && s.pad.connected);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.move_x == 0 && f.move_y == 0 && !f.pad_active);
    /* Dead zone (default 0.24): inside it there is no movement at all, on any axis, including stick drift. */
    g = pad_state(0.20f, 0.10f, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 2, &f) == FGO_OK && f.move_x == 0 && f.move_y == 0 && !f.pad_active);
    g = pad_state(-0.17f, -0.16f, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 3, &f) == FGO_OK && f.move_x == 0 && f.move_y == 0);
    /* Just outside: movement starts near zero (rescaled), it does not jump to the raw value. */
    g = pad_state(0.25f, 0, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 4, &f) == FGO_OK && f.move_x > 0 && f.move_x < 0.03f && f.move_y == 0 && f.pad_active);
    /* Analog normalisation: half way between the dead zone and the outer limit is half speed. */
    g = pad_state(0, (0.24f + 0.95f) / 2, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 5, &f) == FGO_OK && f.move_x == 0 && NEAR(f.move_y, 0.5f));
    /* Direction is preserved, magnitude is radial. */
    g = pad_state(-0.3f, 0.4f, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 6, &f) == FGO_OK);
    CHECK(NEAR(f.move_x / f.move_y, -0.75f) && NEAR(sqrtf(f.move_x * f.move_x + f.move_y * f.move_y), (0.5f - 0.24f) / (0.95f - 0.24f)));
    /* Full deflection, and a square-gate corner, never exceed length one. */
    g = pad_state(1.0f, 0, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 7, &f) == FGO_OK && f.move_x == 1.0f && f.move_y == 0);
    g = pad_state(1.0f, -1.0f, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 8, &f) == FGO_OK && NEAR(f.move_x, 0.70710678f) && NEAR(f.move_y, -0.70710678f));
    /* Hostile values from a backend: clamped, never NaN in the game. */
    g = pad_state(7.0f, -9.0f, 0xffffffffu); g.left_trigger = NAN; g.right_x = INFINITY; fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 9, &f) == FGO_OK && NEAR(f.move_x, 0.70710678f) && NEAR(f.move_y, -0.70710678f));
    CHECK(f.held == (BIT(FGO_ACTION_ATTACK) | BIT(FGO_ACTION_DASH) | BIT(FGO_ACTION_TARGET) | BIT(FGO_ACTION_NOBLE_PHANTASM) | BIT(FGO_ACTION_CAMERA)));
    g = pad_state(NAN, NAN, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 10, &f) == FGO_OK && f.move_x == 0 && f.move_y == 0 && !f.held);

    /* Button mapping (defaults) and edges. */
    g = pad_state(0, 0, FGO_PAD_X); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 11, &f) == FGO_OK && f.held == BIT(FGO_ACTION_ATTACK) && f.pressed == BIT(FGO_ACTION_ATTACK) && f.pad_active);
    CHECK(fgo_game_input_step(&s, 12, &f) == FGO_OK && f.held == BIT(FGO_ACTION_ATTACK) && !f.pressed);
    g = pad_state(0, 0, FGO_PAD_A | FGO_PAD_Y); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 13, &f) == FGO_OK);
    CHECK(f.held == (BIT(FGO_ACTION_DASH) | BIT(FGO_ACTION_NOBLE_PHANTASM)) && f.pressed == f.held && f.released == BIT(FGO_ACTION_ATTACK));
    g = pad_state(0, 0, FGO_PAD_B | FGO_PAD_RIGHT_STICK); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 14, &f) == FGO_OK && f.held == (BIT(FGO_ACTION_TARGET) | BIT(FGO_ACTION_CAMERA)));
    /* Buttons with no action (start, back) do nothing. */
    g = pad_state(0, 0, FGO_PAD_START | FGO_PAD_BACK | FGO_PAD_GUIDE | FGO_PAD_LEFT_STICK); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 15, &f) == FGO_OK && !f.held && !f.pad_active);
    /* Triggers are digital at the threshold (default 0.25); a backend cannot set the derived trigger bits itself. */
    g = pad_state(0, 0, FGO_PAD_RIGHT_TRIGGER | FGO_PAD_LEFT_TRIGGER); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 16, &f) == FGO_OK && !f.held);
    g = pad_state(0, 0, 0); g.right_trigger = 0.24f; fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 17, &f) == FGO_OK && !f.held);
    g.right_trigger = 0.26f; fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 18, &f) == FGO_OK && f.held == BIT(FGO_ACTION_ATTACK) && f.pressed == BIT(FGO_ACTION_ATTACK));
    /* The d-pad moves digitally, diagonals normalised. */
    g = pad_state(0, 0, FGO_PAD_DPAD_UP | FGO_PAD_DPAD_LEFT); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 19, &f) == FGO_OK && NEAR(f.move_x, -0.70710678f) && NEAR(f.move_y, 0.70710678f));

    /* Keyboard and gamepad together: an action held on both is one action, with one press and one release. */
    g = pad_state(0, 0, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 20, &f) == FGO_OK && !f.held && f.move_x == 0 && f.move_y == 0);
    key(&s, FGO_KEY_E, 1);
    CHECK(fgo_game_input_step(&s, 21, &f) == FGO_OK && f.pressed == BIT(FGO_ACTION_ATTACK) && f.keyboard_active && !f.pad_active);
    g = pad_state(0, 0, FGO_PAD_X); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 22, &f) == FGO_OK && f.held == BIT(FGO_ACTION_ATTACK) && !f.pressed && f.keyboard_active && f.pad_active);
    key(&s, FGO_KEY_E, 0);
    CHECK(fgo_game_input_step(&s, 23, &f) == FGO_OK && f.held == BIT(FGO_ACTION_ATTACK) && !f.released);
    g = pad_state(0, 0, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 24, &f) == FGO_OK && !f.held && f.released == BIT(FGO_ACTION_ATTACK));
    /* Movement from two devices never adds up: the larger deflection wins. */
    key(&s, FGO_KEY_W, 1); g = pad_state(0, 1.0f, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 25, &f) == FGO_OK && f.move_x == 0 && f.move_y == 1.0f);
    g = pad_state(1.0f, 0, 0); fgo_game_input_pad(&s, &g); /* equal size: the keyboard is kept, not a 1.41 diagonal */
    CHECK(fgo_game_input_step(&s, 26, &f) == FGO_OK && f.move_x == 0 && f.move_y == 1.0f);
    g = pad_state(0.5f, 0, 0); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 27, &f) == FGO_OK && f.move_x == 0 && f.move_y == 1.0f);
    key(&s, FGO_KEY_W, 0);
    CHECK(fgo_game_input_step(&s, 28, &f) == FGO_OK && f.move_x > 0.3f && f.move_y == 0);

    /* Disconnect while moving and holding a button: everything is released at once, with the release edge. */
    g = pad_state(0, 1.0f, FGO_PAD_A); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 29, &f) == FGO_OK && f.move_y == 1.0f && f.held == BIT(FGO_ACTION_DASH));
    fgo_game_input_pad(&s, NULL);
    CHECK(s.pad_disconnects == 1 && !s.pad.connected);
    CHECK(fgo_game_input_step(&s, 30, &f) == FGO_OK && f.move_x == 0 && f.move_y == 0 && !f.held && f.released == BIT(FGO_ACTION_DASH) && !f.pad_active);
    g = pad_state(0, 1.0f, FGO_PAD_A); g.connected = 0; fgo_game_input_pad(&s, &g); /* connected=0 with stale values */
    CHECK(fgo_game_input_step(&s, 31, &f) == FGO_OK && f.move_y == 0 && !f.held && s.pad_disconnects == 1);
    /* Hot-plug: it comes back and works; a button already held at that moment is a normal press. */
    g = pad_state(0, 0, FGO_PAD_X); fgo_game_input_pad(&s, &g);
    CHECK(s.pad_connects == 2);
    CHECK(fgo_game_input_step(&s, 32, &f) == FGO_OK && f.pressed == BIT(FGO_ACTION_ATTACK));

    /* Focus: an unfocused window ignores the gamepad (no ghost input into a background game) ... */
    g = pad_state(0, 1.0f, FGO_PAD_X); fgo_game_input_pad(&s, &g);
    focus(&s, 0);
    CHECK(fgo_game_input_step(&s, 33, &f) == FGO_OK && f.move_y == 0 && !f.held && f.released == BIT(FGO_ACTION_ATTACK));
    focus(&s, 1);
    CHECK(fgo_game_input_step(&s, 34, &f) == FGO_OK && f.move_y == 1.0f && f.pressed == BIT(FGO_ACTION_ATTACK));
    /* ... unless background input is asked for. */
    fgo_game_bindings b; fgo_game_bindings_default(&b); b.pad_background = 1;
    CHECK(fgo_game_input_init(&s, &b) == FGO_OK);
    fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && !s.focused && f.move_y == 1.0f && f.held == BIT(FGO_ACTION_ATTACK));
    /* Gamepad disabled / right stick selected / d-pad movement off. */
    fgo_game_bindings_default(&b); b.pad_enabled = 0;
    CHECK(fgo_game_input_init(&s, &b) == FGO_OK); focus(&s, 1); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.move_y == 0 && !f.held);
    fgo_game_bindings_default(&b); b.pad_move_stick = 1; b.pad_dpad_moves = 0;
    CHECK(fgo_game_input_init(&s, &b) == FGO_OK); focus(&s, 1);
    g = pad_state(1.0f, 0, FGO_PAD_DPAD_UP); g.right_y = -1.0f; fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.move_x == 0 && f.move_y == -1.0f);
    /* Keyboard disabled. */
    fgo_game_bindings_default(&b); b.keyboard_enabled = 0;
    CHECK(fgo_game_input_init(&s, &b) == FGO_OK); focus(&s, 1); key(&s, FGO_KEY_W, 1); key(&s, FGO_KEY_E, 1);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.move_y == 0 && !f.held);
    return 0;
}

static int backends(void) {
    fgo_gamepad *pad = NULL; fgo_gamepad_state g; fgo_gamepad_info info;
    CHECK(fgo_gamepad_create_none(NULL) == FGO_INVALID);
    CHECK(fgo_gamepad_create_none(&pad) == FGO_OK && pad);
    memset(&g, 0xa5, sizeof g);
    CHECK(fgo_gamepad_poll(pad, 0, &g) == FGO_OK && !g.connected && !g.buttons && g.left_x == 0);
    CHECK(fgo_gamepad_poll(pad, 0, NULL) == FGO_INVALID && fgo_gamepad_poll(NULL, 0, &g) == FGO_INVALID);
    CHECK(fgo_gamepad_controlled_set(pad, &g) == FGO_INVALID); /* not a controlled pad */
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && !strcmp(info.backend, "none") && info.polls == 1 && !info.connected);
    fgo_gamepad_destroy(pad); fgo_gamepad_destroy(NULL);

    /* Controlled stand-in: plug, hold, unplug, re-plug, as seen through the same poll a device backend serves. */
    CHECK(fgo_gamepad_create_controlled(&pad) == FGO_OK);
    CHECK(fgo_gamepad_poll(pad, 0, &g) == FGO_OK && !g.connected);
    fgo_gamepad_state set = pad_state(0.5f, -0.25f, FGO_PAD_A);
    CHECK(fgo_gamepad_controlled_set(pad, &set) == FGO_OK);
    CHECK(fgo_gamepad_poll(pad, 1, &g) == FGO_OK && g.connected && g.left_x == 0.5f && g.left_y == -0.25f && g.buttons == FGO_PAD_A);
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && info.connected && info.connects == 1 && !strcmp(info.backend, "controlled") && info.device[0]);
    CHECK(fgo_gamepad_controlled_set(pad, NULL) == FGO_OK);
    CHECK(fgo_gamepad_poll(pad, 2, &g) == FGO_OK && !g.connected && !g.buttons && g.left_x == 0);
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && !info.connected && info.disconnects == 1 && !info.device[0]);
    CHECK(fgo_gamepad_controlled_set(pad, &set) == FGO_OK && fgo_gamepad_poll(pad, 3, &g) == FGO_OK && g.connected);
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && info.connects == 2 && info.polls == 4);
    /* End to end below the game: backend -> logical layer -> disconnect is safe. */
    fgo_game_input s; fgo_game_input_frame f;
    CHECK(fgo_game_input_init(&s, NULL) == FGO_OK); focus(&s, 1);
    fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.move_x > 0 && f.move_y < 0 && f.held == BIT(FGO_ACTION_DASH));
    CHECK(fgo_gamepad_controlled_set(pad, NULL) == FGO_OK && fgo_gamepad_poll(pad, 4, &g) == FGO_OK);
    fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 2, &f) == FGO_OK && f.move_x == 0 && f.move_y == 0 && f.released == BIT(FGO_ACTION_DASH));
    fgo_gamepad_destroy(pad);

    /* XInput field conversion: buttons, signed sticks with +Y up, 8-bit triggers. */
    fgo_gamepad_from_xinput(0, 0, 0, 0, 0, 0, 0, &g);
    CHECK(g.connected == 1 && !g.buttons && g.left_x == 0 && g.left_y == 0 && g.left_trigger == 0);
    fgo_gamepad_from_xinput(0x1000 | 0x4000 | 0x0001 | 0x0200, 255, 64, 32767, -32768, -16384, 16384, &g);
    CHECK(g.buttons == (FGO_PAD_A | FGO_PAD_X | FGO_PAD_DPAD_UP | FGO_PAD_RIGHT_SHOULDER));
    CHECK(g.left_x == 1.0f && g.left_y == -1.0f && g.right_x == -0.5f && NEAR(g.right_y, 16384.0f / 32767.0f));
    CHECK(g.left_trigger == 1.0f && NEAR(g.right_trigger, 64.0f / 255.0f));
    fgo_gamepad_from_xinput(0xffff, 0, 0, 0, 0, 0, 0, &g);
    CHECK(g.buttons == (FGO_PAD_BUTTON_MASK & ~(FGO_PAD_LEFT_TRIGGER | FGO_PAD_RIGHT_TRIGGER)));
    /* XInput's own recommended left-stick dead zone (7849 of 32767) lies inside the default dead zone. */
    fgo_gamepad_from_xinput(0, 0, 0, 7849, 0, 0, 0, &g);
    CHECK(fgo_game_input_init(&s, NULL) == FGO_OK); focus(&s, 1); fgo_game_input_pad(&s, &g);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.move_x == 0 && f.move_y == 0);

    /* Several devices, one player: the arbiter hands on one device's state, never a sum. */
    {
        fgo_gamepad_arbiter a; memset(&a, 0, sizeof a);
        fgo_gamepad_state d[FGO_GAMEPAD_DEVICES], o; memset(d, 0, sizeof d);
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == -1 && !o.connected && !a.active);          /* nothing plugged in */
        CHECK(fgo_gamepad_arbiter_step(NULL, d, &o) == -1 && fgo_gamepad_arbiter_step(&a, NULL, &o) == -1);
        d[2] = pad_state(0, 0, 0);
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == 2 && o.connected && a.active == 3);         /* the only device */
        d[0] = pad_state(0, 0, 0);
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == 2);                                         /* a new idle device changes nothing */
        d[0] = pad_state(0.3f, 0.3f, 0);
        CHECK(!fgo_gamepad_state_active(&d[0]) && fgo_gamepad_arbiter_step(&a, d, &o) == 2);     /* stick drift is not a deliberate input */
        d[0] = pad_state(0, 0.9f, 0); d[2] = pad_state(0, 0, FGO_PAD_A);
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == 2 && o.buttons == FGO_PAD_A && o.left_y == 0);   /* the device in use is busy: it stays */
        d[2] = pad_state(0, 0, 0);
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == 0 && o.left_y == 0.9f && !o.buttons && a.switches == 1);   /* idle: the other takes over */
        d[2] = pad_state(0, 0, FGO_PAD_B);
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == 0 && !o.buttons);                           /* and now it is the one that stays */
        /* The device in use disappears while holding: one poll of "disconnected" (the logical layer releases), then the other one. */
        d[0].connected = 0;
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == -1 && !o.connected && !o.buttons && !a.active);
        CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == 2 && o.buttons == FGO_PAD_B && a.switches == 1);
        /* With nothing in use, a device being used is preferred to an idle one in a lower slot. */
        memset(&a, 0, sizeof a); memset(d, 0, sizeof d);
        d[1] = pad_state(0, 0, 0); d[3] = pad_state(0, 0, 0); d[3].right_trigger = 0.8f;
        CHECK(fgo_gamepad_state_active(&d[3]) && fgo_gamepad_arbiter_step(&a, d, &o) == 3);
        a.active = 9; CHECK(fgo_gamepad_arbiter_step(&a, d, &o) == -1);                          /* corrupt state is refused */
        /* Through the logical layer: switching devices never leaves an action held or presses it twice. */
        memset(&a, 0, sizeof a); memset(d, 0, sizeof d);
        CHECK(fgo_game_input_init(&s, NULL) == FGO_OK); focus(&s, 1);
        d[0] = pad_state(0, 1.0f, FGO_PAD_X); d[1] = pad_state(0, 0, 0);
        fgo_gamepad_arbiter_step(&a, d, &o); fgo_game_input_pad(&s, &o);
        CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.pressed == BIT(FGO_ACTION_ATTACK) && f.move_y == 1.0f);
        d[0].connected = 0; d[1] = pad_state(0, 0, FGO_PAD_X);
        fgo_gamepad_arbiter_step(&a, d, &o); fgo_game_input_pad(&s, &o);
        CHECK(fgo_game_input_step(&s, 2, &f) == FGO_OK && f.released == BIT(FGO_ACTION_ATTACK) && !f.held && f.move_y == 0);
        fgo_gamepad_arbiter_step(&a, d, &o); fgo_game_input_pad(&s, &o);
        CHECK(fgo_game_input_step(&s, 3, &f) == FGO_OK && f.pressed == BIT(FGO_ACTION_ATTACK) && f.held == BIT(FGO_ACTION_ATTACK));
    }
    /* Backends by name. */
    CHECK(fgo_gamepad_create_named(NULL, &pad) == FGO_INVALID && fgo_gamepad_create_named("auto", NULL) == FGO_INVALID);
    CHECK(fgo_gamepad_create_named("joystick", &pad) == FGO_INVALID && !pad);
    CHECK(fgo_gamepad_create_named("none", &pad) == FGO_OK && fgo_gamepad_get_info(pad, &info) == FGO_OK && !strcmp(info.backend, "none"));
    fgo_gamepad_destroy(pad); pad = NULL;
    if (fgo_gamepad_sdl3_available()) {
        CHECK(fgo_gamepad_create_named("sdl3", &pad) == FGO_OK && fgo_gamepad_get_info(pad, &info) == FGO_OK && !strcmp(info.backend, "sdl3"));
        fgo_gamepad_destroy(pad); pad = NULL;
    } else CHECK(fgo_gamepad_create_named("sdl3", &pad) == FGO_UNAVAILABLE && !pad);
    printf("  SDL3 gamepad backend built in: %s\n", fgo_gamepad_sdl3_available() ? "yes" : "no");

    /* The platform default never fails for a missing device: it polls as "not connected" (or as whatever is plugged in). */
    CHECK(fgo_gamepad_create_default(&pad) == FGO_OK && pad);
    for (uint64_t t = 0; t < 4; ++t) CHECK(fgo_gamepad_poll(pad, t * UINT64_C(600000000), &g) == FGO_OK && g.connected <= 1);
    CHECK(fgo_gamepad_get_info(pad, &info) == FGO_OK && info.polls == 4 && info.backend[0]);
    printf("  default gamepad backend: %s, connected=%u%s%s\n", info.backend, info.connected, info.connected ? ", device " : "", info.device);
    fgo_gamepad_destroy(pad);
    return 0;
}

static int configuration(void) {
    fgo_game_bindings b, before; char error[96];
    fgo_game_bindings_default(&b);
    CHECK(b.move_keys[FGO_MOVE_UP][0] == FGO_KEY_W && b.move_keys[FGO_MOVE_UP][1] == FGO_KEY_UP);
    CHECK(b.action_keys[FGO_ACTION_DASH][0] == FGO_KEY_LEFT_SHIFT && b.action_keys[FGO_ACTION_NOBLE_PHANTASM][0] == FGO_KEY_SPACE);
    CHECK(b.action_keys[FGO_ACTION_ATTACK][0] == FGO_KEY_MOUSE_RIGHT && b.pad_deadzone == 0.24f);
    static const char text[] =
        "# my layout\r\n"
        "move.up = i\n"
        "move.left=j , left\n"
        "attack = mouse_x1 k   # two keys\n"
        "\n"
        "camera = none\n"
        "pad.attack = right_trigger, x\n"
        "pad.dash = none\n"
        "pad.move = right_stick\n"
        "pad.deadzone = 0.3\n"
        "pad.outer = 0.9\n"
        "pad.trigger_threshold = 0.5\n"
        "pad.dpad_moves = 0\n"
        "pad.background = 1\n";
    CHECK(fgo_game_bindings_parse(&b, text, sizeof text - 1, error, sizeof error) == FGO_OK && !error[0]);
    CHECK(b.move_keys[FGO_MOVE_UP][0] == FGO_KEY_I && b.move_keys[FGO_MOVE_UP][1] == 0);
    CHECK(b.move_keys[FGO_MOVE_LEFT][0] == FGO_KEY_J && b.move_keys[FGO_MOVE_LEFT][1] == FGO_KEY_LEFT);
    CHECK(b.move_keys[FGO_MOVE_DOWN][0] == FGO_KEY_S); /* not named: default kept */
    CHECK(b.action_keys[FGO_ACTION_ATTACK][0] == FGO_KEY_MOUSE_X1 && b.action_keys[FGO_ACTION_ATTACK][1] == FGO_KEY_K);
    CHECK(!b.action_keys[FGO_ACTION_CAMERA][0] && !b.action_keys[FGO_ACTION_CAMERA][1]);
    CHECK(b.action_pad[FGO_ACTION_ATTACK] == (FGO_PAD_RIGHT_TRIGGER | FGO_PAD_X) && b.action_pad[FGO_ACTION_DASH] == 0);
    CHECK(b.pad_move_stick == 1 && NEAR(b.pad_deadzone, 0.3f) && NEAR(b.pad_outer, 0.9f) && NEAR(b.trigger_threshold, 0.5f));
    CHECK(!b.pad_dpad_moves && b.pad_background == 1 && b.pad_enabled == 1);
    /* The parsed bindings drive the layer. */
    fgo_game_input s; fgo_game_input_frame f;
    CHECK(fgo_game_input_init(&s, &b) == FGO_OK); focus(&s, 1);
    key(&s, FGO_KEY_I, 1); key(&s, FGO_KEY_K, 1); key(&s, FGO_KEY_W, 1); key(&s, FGO_KEY_C, 1);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && f.move_y == 1.0f && f.held == BIT(FGO_ACTION_ATTACK));
    /* Errors name their line and change nothing. */
    static const struct { const char *text; const char *reason; } bad[] = {
        {"attack = e\nfly = space\n", "line 2: unknown setting"},
        {"attack = hyperspace\n", "line 1: invalid value"},
        {"attack = a b c d\n", "line 1: invalid value"},
        {"attack\n", "line 1: expected name = value"},
        {"pad.attack = w\n", "line 1: invalid value"},
        {"pad.deadzone = 1.5\n", "line 1: invalid value"},
        {"pad.deadzone = -0.1\n", "line 1: invalid value"},
        {"pad.deadzone = 0.95\n", "line 1: settings out of range"},
        {"pad.outer = 0.2\n", "line 1: settings out of range"},
        {"\n\npad.dpad_moves = 2\n", "line 3: invalid value"},
        {"pad.move = middle\n", "line 1: invalid value"},
        {"attack = \n", "line 1: invalid value"}};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        before = b; error[0] = 'x';
        CHECK(fgo_game_bindings_parse(&b, bad[i].text, strlen(bad[i].text), error, sizeof error) == FGO_INVALID);
        if (strncmp(error, bad[i].reason, strlen(bad[i].reason))) { fprintf(stderr, "case %u: \"%s\"\n", i, error); CHECK(0); }
        CHECK(!memcmp(&b, &before, sizeof b));
    }
    CHECK(fgo_game_bindings_parse(NULL, text, 4, NULL, 0) == FGO_INVALID);
    CHECK(fgo_game_bindings_parse(&b, NULL, 4, NULL, 0) == FGO_INVALID);
    CHECK(fgo_game_bindings_parse(&b, "", 0, NULL, 0) == FGO_OK);
    /* Every key name round-trips; out-of-range bindings are refused by init. */
    unsigned named = 0;
    for (uint32_t code = 1; code < FGO_KEY_LIMIT; ++code) {
        const char *name = fgo_game_key_name(code);
        if (name) { ++named; CHECK(fgo_game_key_code(name, strlen(name)) == code); }
    }
    CHECK(named >= 100 && !fgo_game_key_name(0) && !fgo_game_key_code("nope", 4) && !fgo_game_key_code(NULL, 0));
    fgo_game_bindings_default(&b); b.pad_deadzone = 2.0f; CHECK(fgo_game_input_init(&s, &b) == FGO_INVALID);
    fgo_game_bindings_default(&b); b.action_keys[0][0] = FGO_KEY_LIMIT; CHECK(fgo_game_input_init(&s, &b) == FGO_INVALID);
    fgo_game_bindings_default(&b); b.action_pad[1] = 1u << 20; CHECK(fgo_game_input_init(&s, &b) == FGO_INVALID);
    return 0;
}

/* The bridge: a logical frame onto the fields of the original game's input record. */
static int bridge(void) {
    uint8_t record[FGO_PORTABLE_INPUT_RAW_BYTES + 16], saved[sizeof record];
    fgo_game_input_frame f; memset(&f, 0, sizeof f);
    memset(record, 0xa5, sizeof record); memcpy(saved, record, sizeof record);
    CHECK(fgo_portable_input_gameplay(NULL, record, sizeof record) == FGO_INVALID);
    CHECK(fgo_portable_input_gameplay(&f, NULL, sizeof record) == FGO_INVALID);
    CHECK(fgo_portable_input_gameplay(&f, record, FGO_PORTABLE_INPUT_RAW_BYTES - 1) == FGO_INVALID);
    CHECK(!memcmp(record, saved, sizeof record));
    /* Neutral frame: the three sets and the lever words are zero, every other byte of the record is untouched. */
    CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
    for (unsigned i = 0; i < sizeof record; ++i) {
        const int owned = i < 0x48 || (i >= 0x80 && i < 0x88);
        CHECK(record[i] == (owned ? 0 : 0xa5));
    }
    /* Each logical action is exactly one of the game's own button numbers, in the set its state belongs to. */
    static const struct { uint32_t action, button; } map[] = {
        {FGO_ACTION_ATTACK, 7}, {FGO_ACTION_DASH, 4}, {FGO_ACTION_TARGET, 3}, {FGO_ACTION_NOBLE_PHANTASM, 8}, {FGO_ACTION_CAMERA, 10}};
    for (unsigned i = 0; i < 5; ++i) {
        memset(&f, 0, sizeof f); f.held = f.pressed = BIT(map[i].action);
        CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
        CHECK(set_has(record, 0x00, map[i].button) && set_has(record, 0x30, map[i].button));
        CHECK(set_count(record, 0x00) == 1 && set_count(record, 0x18) == 0 && set_count(record, 0x30) == 1);
        f.pressed = 0;
        CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
        CHECK(set_count(record, 0x00) == 0 && set_count(record, 0x18) == 0 && set_has(record, 0x30, map[i].button));
        f.held = 0; f.released = BIT(map[i].action);
        CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
        CHECK(set_count(record, 0x00) == 0 && set_has(record, 0x18, map[i].button) && set_count(record, 0x18) == 1 && set_count(record, 0x30) == 0);
    }
    /* All five held: five bits, none of them an operator switch (test 0, service 1) or anything above the game's range. */
    memset(&f, 0, sizeof f); f.held = 31;
    CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
    CHECK(set_count(record, 0x30) == 5 && !set_has(record, 0x30, 0) && !set_has(record, 0x30, 1));
    CHECK(get32(record + 0x30) == ((1u << 3) | (1u << 4) | (1u << 7) | (1u << 8) | (1u << 10)) && get32(record + 0x34) == 0);
    /* Lever: thousandths of full deflection, signed, in analog words 14 and 15. */
    memset(&f, 0, sizeof f); f.move_x = 1.0f; f.move_y = -1.0f;
    CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
    CHECK((int32_t)get32(record + 0x48 + 14 * 4) == 1000 * FGO_ORIGINAL_LEVER_RIGHT_SIGN);
    CHECK((int32_t)get32(record + 0x48 + 15 * 4) == -1000 * FGO_ORIGINAL_LEVER_FORWARD_SIGN);
    f.move_x = -0.5f; f.move_y = 0.3664f;
    CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
    CHECK((int32_t)get32(record + 0x80) == -500 * FGO_ORIGINAL_LEVER_RIGHT_SIGN && (int32_t)get32(record + 0x84) == 366 * FGO_ORIGINAL_LEVER_FORWARD_SIGN);
    f.move_x = 0.0004f; f.move_y = -0.0004f; /* below one thousandth: no deflection, not a stuck 1 */
    CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK && get32(record + 0x80) == 0 && get32(record + 0x84) == 0);
    /* Inconsistent or out-of-range frames are refused and leave the record alone. */
    memcpy(saved, record, sizeof record);
    memset(&f, 0, sizeof f); f.move_x = 1.5f; CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_INVALID);
    memset(&f, 0, sizeof f); f.move_y = NAN; CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_INVALID);
    memset(&f, 0, sizeof f); f.held = 32; CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_INVALID);
    memset(&f, 0, sizeof f); f.pressed = 1; CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_INVALID);
    memset(&f, 0, sizeof f); f.held = f.released = 1; CHECK(fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_INVALID);
    CHECK(!memcmp(record, saved, sizeof record));

    /* Whole chain: keys -> logical frame -> record, over a press, a hold and a release. */
    fgo_game_input s; CHECK(fgo_game_input_init(&s, NULL) == FGO_OK); focus(&s, 1);
    key(&s, FGO_KEY_W, 1); key(&s, FGO_KEY_LEFT_SHIFT, 1);
    CHECK(fgo_game_input_step(&s, 1, &f) == FGO_OK && fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
    CHECK((int32_t)get32(record + 0x80) == 0 && (int32_t)get32(record + 0x84) == 1000 * FGO_ORIGINAL_LEVER_FORWARD_SIGN);
    CHECK(set_has(record, 0x00, 4) && set_has(record, 0x30, 4) && !set_has(record, 0x18, 4));
    CHECK(fgo_game_input_step(&s, 2, &f) == FGO_OK && fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
    CHECK(!set_has(record, 0x00, 4) && set_has(record, 0x30, 4) && (int32_t)get32(record + 0x84) == 1000 * FGO_ORIGINAL_LEVER_FORWARD_SIGN);
    key(&s, FGO_KEY_W, 0); key(&s, FGO_KEY_LEFT_SHIFT, 0);
    CHECK(fgo_game_input_step(&s, 3, &f) == FGO_OK && fgo_portable_input_gameplay(&f, record, sizeof record) == FGO_OK);
    CHECK(set_has(record, 0x18, 4) && !set_has(record, 0x30, 4) && get32(record + 0x84) == 0);
    return 0;
}

/* The shipped example file documents the defaults: parsing it must change nothing. */
static int example(const char *path) {
    static char text[16384];
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    const size_t bytes = fread(text, 1, sizeof text, file);
    CHECK(feof(file) && !fclose(file) && bytes > 200);
    fgo_game_bindings parsed, defaults; char error[96];
    fgo_game_bindings_default(&parsed); fgo_game_bindings_default(&defaults);
    if (fgo_game_bindings_parse(&parsed, text, bytes, error, sizeof error) != FGO_OK) { fprintf(stderr, "%s: %s\n", path, error); CHECK(0); }
    CHECK(!memcmp(&parsed, &defaults, sizeof parsed));
    return 0;
}

int main(int argc, char **argv) {
    if (keyboard() || gamepad() || backends() || configuration() || bridge()) return 1;
    if (argc > 1 && example(argv[1])) return 1;
    printf("PASS game input: %u checks; keyboard, gamepad mapping, dead zone, focus loss, disconnect, bindings, original record bridge\n", checks);
    return 0;
}
