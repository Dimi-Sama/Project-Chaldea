#ifndef FGO_OVERLAY_H
#define FGO_OVERLAY_H
#include "graphics.h"
#include "host_input.h"
#include "game_input.h"
#include "settings_store.h"
#ifdef __cplusplus
extern "C" {
#endif
/* In-game overlay of FGO Arcade Portable: the settings menu, the FPS / performance overlay and the controller's virtual
   touch pointer. Platform neutral: it sees host input events (host_input.h, graphics.h pointer events, game_input.h
   gamepad states), draws premultiplied RGBA layers in software (ui_canvas.h) and hands them to the graphics device
   (fgo_surface_overlay), so a new platform needs only the device's quad compositor and its input backends.

   Input routing (the game's own controller mapping is never changed):
     - keyboard: F1 opens / closes the menu, F2 cycles the FPS overlay (each only while no game binding uses the key);
       while the menu is open every key goes to the menu and the game sees none (held keys are released first);
     - pointer (mouse / touch screen): goes to the game, except while the menu is open;
     - gamepad: passed to the game unchanged, except (a) while the menu is open (the game sees a neutral pad),
       (b) START opens the menu, (c) the virtual touch pointer below. START, BACK and the left trigger have no game
       action in the default mapping; a shortcut whose button a configured binding uses is switched off.
   Virtual touch pointer (optional, "Controls" page): hold the left trigger, move the pointer with the stick the game
   does not use for movement (the right one by default) and touch with A (A's own action is held back while the trigger
   is down); or press BACK for a pointer mode for menus (both sticks / d-pad move, A touches, B or BACK leaves; the
   game sees a neutral pad meanwhile). Touches reach the game through the same pointer path as the mouse.

   Owner thread only (the guest's main thread), no locks. */
typedef struct fgo_overlay fgo_overlay;

typedef struct {
    uint64_t now_ns;
    uint64_t sim_passes, render_passes;  /* cumulative: simulation (control) passes, guest frames rendered (SwapBuffers) */
    float work_ms;                       /* guest-thread time of this frame (end of the previous present to SwapBuffers) */
    uint32_t fps_cap;                    /* the selected frame-rate target (60, or the high-refresh target) */
    uint32_t render_w, render_h;         /* the game's own frame (its display mode) */
    uint32_t internal_w, internal_h;     /* the renderer's internal size */
    float drs_scale;                     /* the original controller's last value (RVA 1c50ab8), 0 = unknown */
    uint32_t vp3d_w, vp3d_h;             /* last measured viewport of the main 3D pass, 0 = not measured */
    uint32_t taa;                        /* the engine's TAA flag */
    uint32_t drs_mode, drs_branch, drs_reason; /* fgo_drs_mode; the original's choice (0 off, 1 fixed, 2 its controller, 3 not
                                            seen); the portable controller's last reason (fgo_drs_reason) */
    float drs_used, drs_game, drs_target_fps; /* the scale this frame used, the scale the original chose, the controller's frame target */
    float gpu_busy_ms, gpu_span_ms;      /* newest completed GPU frame: busy (sum of its submissions) and first-to-last span */
    uint32_t mode_main, mode_sub, mode_valid;
} fgo_overlay_stats;

typedef struct {
    void *user;
    /* settings that apply at once changed (render scale, volume, window mode, overlay): `what` = FGO_APPLY_NOW|DISPLAY */
    void (*apply)(void *user, const fgo_settings *, uint32_t what);
    /* virtual touch events for the game (the mouse pointer's path) */
    void (*touch)(void *user, const fgo_pointer_event *);
    /* the menu opened: release every key and touch the game holds */
    void (*release_game_input)(void *user);
    /* optional (NULL = no such menu item): "Quit" was confirmed - the platform ends the session through its normal close path */
    void (*quit)(void *user);
    /* optional (NULL = no such item): whether the game can end its session now (asked when the General page is built), and
       the confirmed "Return to main menu" (the host leads the game into its own session end) */
    int (*can_return_to_menu)(void *user);
    void (*return_to_menu)(void *user);
    /* optional: a semantic UI event of the menu (graphics.h fgo_ui_event: the host plays the game's own UI cue) */
    void (*ui_event)(void *user, uint32_t event);
} fgo_overlay_host;

typedef struct {
    const char *ini_path, *cfg_path;     /* settings files (settings_store.h); NULL = settings are not saved */
    const char *platform, *build;        /* shown on the General page */
    const char *notice;                  /* shown once at start (e.g. the failed-restart roll-back), may be NULL */
    const char *quit_label;              /* the quit item's text (NULL: "Quit to launcher") */
    const char *session_note;            /* an information row on the General page (NULL: none), e.g. how to reach the main menu */
    const fgo_game_bindings *bindings;   /* the game's active bindings */
    int upscalers_available;             /* the renderer has the presentation scaler (Vulkan): the Upscaling rows are offered */
    fgo_settings initial;                /* the values this session started with */
    fgo_overlay_host host;
} fgo_overlay_desc;

fgo_overlay *fgo_overlay_create(const fgo_overlay_desc *);
void fgo_overlay_destroy(fgo_overlay *);
const fgo_settings *fgo_overlay_settings(const fgo_overlay *);  /* effective values (saved, or previewed in the menu) */
int fgo_overlay_menu_open(const fgo_overlay *);
/* Opens the settings menu as F1 / Start do (the PC front end's Settings item). */
void fgo_overlay_open_menu(fgo_overlay *);
int fgo_overlay_advanced_telemetry(const fgo_overlay *);        /* 1: the runtime collects the advanced statistics */
/* Input: 1 = consumed by the overlay (do not forward to the game). */
int fgo_overlay_key(fgo_overlay *, const fgo_host_input_event *);
int fgo_overlay_pointer(fgo_overlay *, const fgo_pointer_event *);
/* Once per game input frame: what the game receives from the gamepad (identical to `in` unless a rule above applies). */
void fgo_overlay_pad(fgo_overlay *, uint64_t now_ns, const fgo_gamepad_state *in, fgo_gamepad_state *to_game);
/* Once per present, before it: statistics in, layers out (out->count 0 = nothing drawn). `target` is what the device
   reported for the previous present (sizes, presents shown, names, GPU time). */
void fgo_overlay_present(fgo_overlay *, const fgo_overlay_stats *, const fgo_overlay_target *target, fgo_overlay_frame *out);

typedef struct { uint64_t menu_opens, menu_redraws, fps_redraws, touch_taps, touch_moves, pad_frames_held_back, saves, save_errors;
                 double redraw_ms_max; } fgo_overlay_counters;
void fgo_overlay_get_counters(const fgo_overlay *, fgo_overlay_counters *);
/* Tests and scripted validation: what the overlay currently shows, as text (menu page and selected row, or the overlay
   lines), and its virtual pointer (normalised 0..65535, -1 when inactive). */
void fgo_overlay_describe(const fgo_overlay *, char *out, size_t bytes);

/* ---- The settings menu as data (PC Rebirth V0.2.6)
   A renderer that draws the menu with the original game's own UI (the runner's am2d option window) reads this view every
   pass; the overlay keeps the menu's logic, its keyboard / gamepad input, the live application and the settings files.
   With fgo_overlay_set_menu_external(o, 1) the overlay stops drawing its own menu layer (the counter, the start notice and
   the virtual pointer stay its own), and pointer actions on what the renderer drew come back through fgo_overlay_menu_action.
   fgo_overlay_set_layers_available(o, 0): the backend cannot composite the overlay's layers (OpenGL): the menu still works
   (drawn by the renderer), the counter and the virtual touch pointer, which would be invisible, are off. */
enum { FGO_MENU_VIEW_ROWS = 24, FGO_MENU_VIEW_TABS = 5, FGO_MENU_VIEW_BUTTONS = 3 };
typedef enum { FGO_MENU_ROW_INFO = 0, FGO_MENU_ROW_CHOICE = 1, FGO_MENU_ROW_RANGE = 2, FGO_MENU_ROW_ACTION = 3 } fgo_overlay_menu_row_kind;
typedef enum { FGO_MENU_BUTTON_APPLY = 0, FGO_MENU_BUTTON_CANCEL = 1, FGO_MENU_BUTTON_DEFAULTS = 2 } fgo_overlay_menu_button;
typedef struct {
    char label[96], value[160];
    uint8_t kind;              /* fgo_overlay_menu_row_kind */
    uint8_t apply;             /* settings_store.h FGO_APPLY_* (how a change takes effect) */
    uint8_t restart_changed;   /* a restart-class value that differs from this session's */
    uint8_t focused;
    uint8_t first, last;       /* a choice / range at its first / last value (the renderer dims that arrow) */
} fgo_overlay_menu_row;
typedef struct {
    int open, tab, tabs; char tab_name[FGO_MENU_VIEW_TABS][24];
    fgo_overlay_menu_row row[FGO_MENU_VIEW_ROWS]; int rows, focus;   /* focus == rows: the button row */
    char button[FGO_MENU_VIEW_BUTTONS][24]; int buttons, button_focus;
    /* Quit / Return to main menu asked once: the renderer shows it as a confirmation (Yes = activate again) */
    int confirm; char confirm_title[64], confirm_body[300];
    char status[200], hints[240], help[200];   /* status: the last result; help: what the focused row's change does */
    int pad_input;                              /* the last menu input came from a gamepad (the hints follow it) */
} fgo_overlay_menu_view;
void fgo_overlay_get_menu_view(const fgo_overlay *, fgo_overlay_menu_view *);
/* Pointer actions on the drawn menu: TAB (index = tab), ROW (index = row; dir -1 / +1 changes it, 0 only focuses; an action
   row is activated by any dir), BUTTON (index = fgo_overlay_menu_button), CLOSE (as Cancel), CONFIRM_YES / CONFIRM_NO. */
enum { FGO_MENU_ACT_TAB = 0, FGO_MENU_ACT_ROW, FGO_MENU_ACT_BUTTON, FGO_MENU_ACT_CLOSE, FGO_MENU_ACT_CONFIRM_YES, FGO_MENU_ACT_CONFIRM_NO };
void fgo_overlay_menu_action(fgo_overlay *, int action, int index, int dir);
void fgo_overlay_set_menu_external(fgo_overlay *, int on);
int fgo_overlay_menu_external(const fgo_overlay *);
void fgo_overlay_set_layers_available(fgo_overlay *, int available);
/* What the Advanced page names as the renderer when the backend reports no target (OpenGL). */
void fgo_overlay_set_renderer(fgo_overlay *, const char *name);
/* Closes the menu as Cancel does (the renderer could not show it). */
void fgo_overlay_close_menu(fgo_overlay *);
#ifdef __cplusplus
}
#endif
#endif
