#ifndef FGO_GAME_INPUT_H
#define FGO_GAME_INPUT_H
#include "portable.h"
#include "host_input.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Native PC gameplay input: host devices -> typed logical game controls.

   The logical controls are the ones the original game itself names on its input test page
   (io.MOVE_X / io.MOVE_Y, io.ATTACK, io.SPEED_UP, io.TARGET, io.NP, io.CAMERA) and nothing
   else: no action is invented to fill a conventional PC layout. This layer knows keys, mouse
   buttons and a standard gamepad; it knows nothing about the game image, cabinet boards,
   switch wiring or analog voltages. The projection onto the original game's input record is
   portable_input.h (fgo_portable_input_gameplay), which is the only place game identifiers
   appear. Platform device code lives behind host_input.h (surface events) and gamepad.h.

   Owner-thread only, no allocation, no I/O. */
enum { FGO_ACTION_ATTACK=0,FGO_ACTION_DASH,FGO_ACTION_TARGET,FGO_ACTION_NOBLE_PHANTASM,FGO_ACTION_CAMERA,
       FGO_ACTION_COUNT };
enum { FGO_MOVE_UP=0,FGO_MOVE_DOWN,FGO_MOVE_LEFT,FGO_MOVE_RIGHT,FGO_MOVE_COUNT };
enum { FGO_GAME_BINDING_KEYS=3 };

/* Standard gamepad (the common Xbox / PlayStation layout). Axes are -1..1 with +x right and
   +y UP (away from the player), triggers 0..1. A backend reports raw stick values; dead zones
   belong to the bindings below. */
enum { FGO_PAD_A=1u<<0,FGO_PAD_B=1u<<1,FGO_PAD_X=1u<<2,FGO_PAD_Y=1u<<3,FGO_PAD_BACK=1u<<4,FGO_PAD_GUIDE=1u<<5,
       FGO_PAD_START=1u<<6,FGO_PAD_LEFT_STICK=1u<<7,FGO_PAD_RIGHT_STICK=1u<<8,FGO_PAD_LEFT_SHOULDER=1u<<9,
       FGO_PAD_RIGHT_SHOULDER=1u<<10,FGO_PAD_DPAD_UP=1u<<11,FGO_PAD_DPAD_DOWN=1u<<12,FGO_PAD_DPAD_LEFT=1u<<13,
       FGO_PAD_DPAD_RIGHT=1u<<14,
       /* Derived by this layer from the analog triggers and trigger_threshold; a backend never sets them. */
       FGO_PAD_LEFT_TRIGGER=1u<<15,FGO_PAD_RIGHT_TRIGGER=1u<<16,FGO_PAD_BUTTON_MASK=(1u<<17)-1 };
typedef struct {
    uint32_t connected,buttons;
    float left_x,left_y,right_x,right_y,left_trigger,right_trigger;
} fgo_gamepad_state;

typedef struct {
    uint16_t move_keys[FGO_MOVE_COUNT][FGO_GAME_BINDING_KEYS];     /* FGO_KEY_*, 0 = unused */
    uint16_t action_keys[FGO_ACTION_COUNT][FGO_GAME_BINDING_KEYS];
    uint32_t action_pad[FGO_ACTION_COUNT];                         /* any of these FGO_PAD_* buttons */
    uint32_t pad_enabled,keyboard_enabled;
    uint32_t pad_move_stick;      /* 0 left stick, 1 right stick */
    uint32_t pad_dpad_moves;      /* the d-pad also moves (digital) */
    uint32_t pad_background;      /* accept the gamepad while the surface is not focused */
    float pad_deadzone;           /* radial, 0..0.9 of full deflection */
    float pad_outer;              /* deflection that already counts as full, deadzone+0.05..1 */
    float trigger_threshold;      /* 0.05..0.95 */
} fgo_game_bindings;
void fgo_game_bindings_default(fgo_game_bindings *);
/* Text configuration, one "name = value" per line, '#' starts a comment:
     move.up / move.down / move.left / move.right, attack, dash, target, noble_phantasm, camera
         = up to three key names separated by spaces or commas ("w", "left_shift", "mouse_right", "none")
     pad.attack / pad.dash / pad.target / pad.noble_phantasm / pad.camera
         = gamepad buttons ("a", "x", "right_shoulder", "right_trigger", "dpad_up", "none"). The face buttons are
           positions: a / b / x / y = south / east / west / north = cross / circle / square / triangle;
           l1 r1 l2 r2 l3 r3 are the shoulders, triggers and stick clicks
     pad.move = left_stick | right_stick      pad.dpad_moves, pad.enabled, pad.background, keyboard.enabled = 0 | 1
     pad.deadzone, pad.outer, pad.trigger_threshold = decimal fraction
   Names that are not listed keep their value in *bindings. On error nothing is changed and
   error (optional) receives "line N: reason". */
fgo_status fgo_game_bindings_parse(fgo_game_bindings *bindings,const char *text,size_t bytes,char *error,size_t error_bytes);
/* Key name of the configuration syntax, or NULL. fgo_game_key_code returns 0 for an unknown name. */
const char *fgo_game_key_name(uint32_t code);
uint32_t fgo_game_key_code(const char *name,size_t length);

typedef struct {
    float move_x,move_y;                 /* +x right, +y forward/up; length never exceeds 1 */
    uint32_t held,pressed,released;      /* bit = 1u << FGO_ACTION_* */
    uint32_t keyboard_active,pad_active; /* which device family contributed this frame */
} fgo_game_input_frame;
typedef struct {
    fgo_game_bindings bindings;
    uint8_t down[FGO_KEY_LIMIT/8],latched[FGO_KEY_LIMIT/8];
    fgo_gamepad_state pad;
    uint32_t focused,initialized,previous_held,frame_ready;
    uint64_t last_frame;
    fgo_game_input_frame last;
    uint64_t key_events,ignored_repeats,focus_losses,pad_connects,pad_disconnects,frames;
} fgo_game_input;

fgo_status fgo_game_input_init(fgo_game_input *,const fgo_game_bindings *bindings_or_null);
/* The surface sink of host_input.h (user = fgo_game_input *). A repeated DOWN of a key that is
   already down is ignored; FOCUS_LOST releases every key. */
void fgo_game_input_host_sink(void *,const fgo_host_input_event *);
/* Latest gamepad sample; NULL or connected=0 = no gamepad (everything it held is released). */
void fgo_game_input_pad(fgo_game_input *,const fgo_gamepad_state *);
/* One logical sample per strictly advancing game frame. A key pressed and released between
   two frames is still reported held for one frame, so short taps survive long frames; a held
   key produces exactly one pressed edge however long the frame was. A repeated call for the
   same frame returns the same sample. */
fgo_status fgo_game_input_step(fgo_game_input *,uint64_t frame,fgo_game_input_frame *out);
#ifdef __cplusplus
}
#endif
#endif
