#ifndef FGO_PC_FRONTEND_H
#define FGO_PC_FRONTEND_H
#include "graphics.h"
#include "host_input.h"
#include "game_input.h"
#include "profile_store.h"
#include "master_create.h"
#ifdef __cplusplus
extern "C" {
#endif

/* PC front end of FGO Arcade (PC Rebirth): the game's own main menu, drawn in the game window over the original
   game's attract screens (its title art and movies stay visible behind the menu).

   Platform neutral (Windows, Linux, any backend with the overlay compositor): it sees host input events, gamepad
   states and the original game's mode (main / sub mode of the image's mode table: 0 STARTUP, 1 ADVERTISE = attract,
   2 GAME = a player's session, 6 SHUTDOWN), draws one premultiplied RGBA layer in software (ui_canvas.h) and asks its
   host to do everything else: list the Master slots, start a session with one (the host binds the slot and leads the
   original game from its title to its card-read step), create or delete a slot, open the settings menu, quit.

   Session lifecycle, all driven by the original game's own modes:
     MENU      the game is starting or in its attract mode; the menu takes all input.
     STARTING  a Master was chosen and bound; the host leads the game from its title screen into its session (the
               menu shows "Starting..."; Back cancels while the game has not left its attract mode). For a registered
               Master the panel also covers the original selector's card read and returning-player confirmation, which
               the host answers by itself, until the host reports the selector finished (at most 20 s). For a Master
               created in the PC creation screen the panel covers the original registration, which the host answers
               with the player's choices, until the host reports it reached the first summon (at most 90 s).
     IN_GAME   the game is in its session (mode 2): the front end draws nothing and takes no input.
               When the game returns to its attract mode by itself (the session ended: the player chose the game's own
               End Game, or a session timer of the original ran out), the host releases the slot and the menu comes back.
   Owner thread only (the guest's main thread), no locks. */
typedef struct fgo_frontend fgo_frontend;

/* The longest time the Starting panel covers a registered Master's selector (sub mode 7) before the game is shown anyway. */
#define FGO_FRONTEND_SELECTOR_COVER_NS UINT64_C(20000000000)
/* The longest time it covers the original registration of a Master created in the PC creation screen. */
#define FGO_FRONTEND_REGISTRATION_COVER_NS UINT64_C(90000000000)
/* Master appearance: the game's gender word (player record + 0x88; the original selection's two choices). */
enum { FGO_MASTER_LOOK_MALE = 0, FGO_MASTER_LOOK_FEMALE = 1 };
typedef enum { FGO_FRONTEND_MENU = 0, FGO_FRONTEND_STARTING = 1, FGO_FRONTEND_IN_GAME = 2, FGO_FRONTEND_CLOSING = 3 } fgo_frontend_phase;

typedef struct {
    void *user;
    /* the Master slots (profile_store.h fgo_profile_list) */
    fgo_status (*list)(void *user, fgo_profile_info *out, uint32_t capacity, uint32_t *count);
    /* bind slot `id` for a session; on failure `why` says why in a sentence for the player */
    fgo_status (*play)(void *user, const char *id, char *why, size_t why_bytes);
    /* a new empty slot */
    fgo_status (*create)(void *user, char id_out[FGO_PROFILE_ID_BYTES]);
    /* recoverable deletion (profile_store.h fgo_profile_archive); `where` receives the archive directory */
    fgo_status (*remove)(void *user, const char *id, char *where, size_t where_bytes);
    /* the session is over (the game is back in its attract mode, or a start was cancelled): release the slot */
    void (*session_ended)(void *user);
    /* optional (NULL = no Settings item) */
    void (*open_settings)(void *user);
    /* the platform's normal close path */
    void (*quit)(void *user);
    /* optional: the game's own name checks (NG words, refused characters, blank) for a name that passed master_create's
       rules. The host answers later with fgo_frontend_name_checked (it may answer from inside the call). NULL = no check. */
    void (*check_name)(void *user, const char *name_utf8);
    /* optional: create a Master from the PC creation screen. slot_id = an EMPTY slot to use, or "" for a new slot (its id is
       written to slot_out). The host binds the slot and answers the original registration with name / look; on failure
       `why` says why for the player. NULL = New Game falls back to the original registration screens. */
    fgo_status (*create_master)(void *user, const char *slot_id, const char *name_utf8, uint32_t look,
                                char slot_out[FGO_PROFILE_ID_BYTES], char *why, size_t why_bytes);
    /* optional: a semantic UI event (graphics.h fgo_ui_event: the host plays the game's own UI cue) */
    void (*ui_event)(void *user, uint32_t event);
} fgo_frontend_host;

typedef struct {
    const char *platform, *build;  /* shown in About and in the footer */
    const char *profiles_root;     /* shown in About (where saves live) */
    fgo_frontend_host host;
} fgo_frontend_desc;

fgo_frontend *fgo_frontend_create(const fgo_frontend_desc *);
void fgo_frontend_destroy(fgo_frontend *);
fgo_frontend_phase fgo_frontend_get_phase(const fgo_frontend *);
/* 1 while the front end is on screen and takes input (MENU, STARTING). */
int fgo_frontend_visible(const fgo_frontend *);
/* 1 while the host should lead the game from its title screen into its session (STARTING). */
int fgo_frontend_wants_start(const fgo_frontend *);
/* The game's position, once per present (valid = 0: not readable this time). */
void fgo_frontend_game(fgo_frontend *, uint64_t now_ns, uint32_t valid, uint32_t main_mode, uint32_t sub_mode);
/* The host saw the original selector finish (its own state 18: the Terminal follows). A selector covered by the Starting
   panel is shown from now on. The Terminal is part of the selector sub mode, so the sub mode alone cannot tell. */
void fgo_frontend_session_ready(fgo_frontend *, uint64_t now_ns);
/* The state of the original selector while a session starts (FGO_FRONTEND_NO_STATE: not known): the Starting panel tells the
   player from it what the game is doing. */
void fgo_frontend_progress(fgo_frontend *, uint32_t selector_state);
/* The host's answer to check_name: FGO_NAME_OK, or FGO_NAME_GAME_WORD / _GAME_CHARACTER / _GAME_BLANK. */
void fgo_frontend_name_checked(fgo_frontend *, uint64_t now_ns, fgo_name_problem result);
/* Input while visible: 1 = consumed (the game does not see it). FGO_HOST_TEXT events carry typed characters. */
int fgo_frontend_key(fgo_frontend *, uint64_t now_ns, const fgo_host_input_event *);
int fgo_frontend_pointer(fgo_frontend *, uint64_t now_ns, const fgo_pointer_event *);
void fgo_frontend_pad(fgo_frontend *, uint64_t now_ns, const fgo_gamepad_state *);
/* The pad's held buttons become the reference without acting on them (after another menu had the pad). */
void fgo_frontend_pad_sync(fgo_frontend *, const fgo_gamepad_state *);
/* Once per present: the full-view layer (layer->w = 0: nothing to draw). view = the content rectangle in pixels. */
void fgo_frontend_present(fgo_frontend *, uint64_t now_ns, uint32_t view_w, uint32_t view_h, fgo_overlay_layer *layer);
/* ---- Loading screen (PC Rebirth V0.3.3)
   While the game starts (its start-up data task, then its attract mode, then the PC menu's own windows) the front end draws an
   opaque loading screen in place of the menu, so that the original's raw "Initializing data" screen and the half-ready menu
   are never seen: the launcher's artwork, the step the start-up is at and a bar of four segments (game started, graphics
   ready, game data, main menu). The first two are complete whenever this screen can be drawn at all. The third fills with
   the original start-up task's own state word (0..12, the game's stage counter: it advances unevenly and stands still while
   one long stage runs); the fourth is complete when the menu opens. Nothing here is a timer: the host reports `active` and the
   state on every present. While it is active the front end consumes all input and starts nothing. */
#define FGO_FRONTEND_NO_STATE UINT32_MAX
void fgo_frontend_loading(fgo_frontend *, int active, uint32_t task_state);
int fgo_frontend_is_loading(const fgo_frontend *);
/* 1 once the original game has left its start-up mode (it showed its attract screens, so the menu can follow). */
int fgo_frontend_game_started(const fgo_frontend *);
/* The animated bar as a small second layer (layer->w = 0 unless loading). Drawn at the bar's place in the full layer. */
void fgo_frontend_present_bar(fgo_frontend *, uint64_t now_ns, uint32_t view_w, uint32_t view_h, fgo_overlay_layer *layer);
/* Tests and scripted validation: the screen, focus and notice as text. */
void fgo_frontend_describe(const fgo_frontend *, char *out, size_t bytes);
/* ---- The screens as data (PC Rebirth V0.2.5)
   A renderer that draws the front end with the original game's own UI (the runner's am2d windows) reads this view every pass
   and draws it; the front end keeps all logic and keyboard / gamepad input. Pointer actions on what the renderer drew come
   back through fgo_frontend_view_pointer. With fgo_frontend_set_external(f, 1) fgo_frontend_present draws its own layer only
   for a view marked native = 0 (screens the renderer does not draw yet: the development fallback). */
enum { FGO_VIEW_ROWS = 8, FGO_VIEW_BUTTONS = 3 };
typedef enum { FGO_VIEW_HIDDEN = 0, FGO_VIEW_MAIN, FGO_VIEW_LOAD, FGO_VIEW_ABOUT, FGO_VIEW_CREATE_SLOT, FGO_VIEW_CREATE_NAME,
               FGO_VIEW_CREATE_LOOK, FGO_VIEW_CREATE_CONFIRM, FGO_VIEW_STARTING } fgo_frontend_view_screen;
/* what a button does (a renderer picks the original button art of that meaning) */
typedef enum { FGO_VB_OK = 0, FGO_VB_CANCEL, FGO_VB_BACK, FGO_VB_EXIT, FGO_VB_DELETE, FGO_VB_PLAY, FGO_VB_CREATE, FGO_VB_NEXT } fgo_frontend_view_button_kind;
typedef struct { char label[96]; char detail[200]; uint8_t enabled, focused, selected; } fgo_frontend_view_row;
typedef struct { char label[40]; uint8_t kind, enabled, focused; } fgo_frontend_view_button;
typedef struct {
    int screen, native, step, steps;          /* step / steps: the creation screen's position (1-based) */
    char title[96], body[720];
    fgo_frontend_view_row row[FGO_VIEW_ROWS]; int rows, first, total;   /* rows first .. first + rows - 1 of total */
    fgo_frontend_view_button button[FGO_VIEW_BUTTONS]; int buttons;
    int dialog; char dialog_title[96], dialog_body[480]; fgo_frontend_view_button dialog_button[2]; int dialog_buttons;
    int covered;                              /* STARTING over original screens the panel hides (an opaque background is needed) */
    char notice[240], hints[200];
    /* FGO_VIEW_CREATE_NAME: the name field and the on-screen keyboard (master_create.h fgo_osk_cell gives the characters) */
    char name[FGO_MASTER_NAME_UTF8_BYTES], name_before[FGO_MASTER_NAME_UTF8_BYTES], name_help[240];
    int name_chars, field_focused, checking, problem;   /* problem: name_help is a refusal */
    int osk_page, osk_rows, osk_row, osk_col;          /* osk_row == osk_rows: the action row (osk_col = its action) */
    char osk_action[4][40];
} fgo_frontend_view;
void fgo_frontend_get_view(const fgo_frontend *, fgo_frontend_view *);
/* a pointer action on the drawn view: target 0 = row (index in 0 .. total - 1), 1 = button, 2 = dialog button,
   3 = keyboard key (row * FGO_OSK_COLUMNS + column), 4 = keyboard action (0 page, 1 space, 2 delete, 3 done), 5 = the name field */
void fgo_frontend_view_pointer(fgo_frontend *, uint64_t now, int target, int index);
void fgo_frontend_set_external(fgo_frontend *, int on);
/* the settings menu cannot open any more (a graphics backend without the overlay compositor): its item and prompts go */
void fgo_frontend_set_settings_available(fgo_frontend *, int available);
int fgo_frontend_external(const fgo_frontend *);

typedef struct { uint64_t redraws, sessions_started, sessions_ended, starts_cancelled, slots_created, slots_removed, play_refusals,
                 masters_created, names_refused, registrations_unfinished; double redraw_ms_max; } fgo_frontend_counters;
void fgo_frontend_get_counters(const fgo_frontend *, fgo_frontend_counters *);

#ifdef __cplusplus
}
#endif
#endif
