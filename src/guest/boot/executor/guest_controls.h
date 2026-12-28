#ifndef FGO_GUEST_CONTROLS_H
#define FGO_GUEST_CONTROLS_H
#include <stdint.h>
#include "pc_frontend.h"
#include "overlay.h"
#include "portable_input.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The player's keys, pointer and gamepad on their way: to the PC's menu, the settings menu over the game, or the game's own
   record of its controls. And the script of a test (FGO_OVERLAY_SCRIPT) that stands in for them. One thread: the game's main
   thread. */
typedef struct {
    void (*log)(const char *text);
    uint32_t (*passes)(void);                                         /* of the game, until now */
    uint64_t (*presents)(void);                                       /* images shown until now */
    uint64_t (*now)(void);                                            /* ns */
    fgo_status (*post_key)(uint32_t code,uint32_t down);              /* a key of the window, as if it was pressed */
    uint32_t (*pad)(uint64_t now_ns,fgo_gamepad_state *);             /* the gamepad now. 0: none */
    uint32_t (*drawn)(uint32_t settings,const fgo_pointer_event *);   /* the menu, or the settings, as windows of the game: 1 when they take it */
    uint32_t (*write)(uint64_t at,const void *from,uint32_t bytes);   /* into the game's record, at most 16 bytes. 0: impossible */
    fgo_overlay *const *overlay;                                      /* what is there now, or null */
    fgo_frontend *const *frontend;
    fgo_game_input *keys;
    fgo_portable_input *pointer;
} fgo_controls_host;
typedef struct {
    uint64_t lever,buttons,keyboard,gamepad;                          /* passes in which the player used them */
    uint64_t pressed[FGO_ACTION_COUNT];
} fgo_controls_facts;
enum { FGO_CONTROLS_DONE=0,FGO_CONTROLS_NO_FRAME,FGO_CONTROLS_NO_BUTTONS,FGO_CONTROLS_NO_LEVER,FGO_CONTROLS_NO_TOUCH };
typedef struct fgo_controls fgo_controls;
fgo_controls *fgo_controls_create(const fgo_controls_host *);
void fgo_controls_destroy(fgo_controls *);
void fgo_controls_pointer(void *controls,const fgo_pointer_event *);  /* the window's events */
void fgo_controls_key(void *controls,const fgo_host_input_event *);
void fgo_controls_release(fgo_controls *);                            /* the game lets go of everything it holds */
uint32_t fgo_controls_steps(const fgo_controls *);                    /* of the script */
void fgo_controls_script(fgo_controls *);                             /* before an image */
/* Into the game's record (0x150 bytes) at `record`, once per pass. FGO_CONTROLS_* */
uint32_t fgo_controls_touch(fgo_controls *,uint64_t record);
uint32_t fgo_controls_play(fgo_controls *,uint64_t record);
void fgo_controls_get(const fgo_controls *,fgo_controls_facts *);
#ifdef __cplusplus
}
#endif
#endif
