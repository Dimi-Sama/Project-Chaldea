#ifndef FGO_GUEST_WINDOWS_H
#define FGO_GUEST_WINDOWS_H
#include <stdint.h>
#include "overlay.h"
#include "pc_frontend.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The PC's menu and the settings menu as windows of the game: built, drawn, animated and heard with its own 2D code (am2d), as
   it builds its option window (what every function of the game does is told in guest_windows.inc). Those
   menus keep all their logic (pc_frontend.h, overlay.h): here they are shown, and the player's pointer finds what it is on.
   One thread: the game's main thread. */
typedef struct {
    void (*log)(const char *text);
    uint32_t (*passes)(void);                                 /* of the game, until now */
    uint64_t (*now)(void);                                    /* ns */
    /* The function of the image at RVA, with up to 8 whole numbers; and *REAL, if any, in the vector register VECTOR. The
       processor's registers come back as they were. */
    uint64_t (*call)(void *cpu,uint64_t rva,const uint64_t *args,uint32_t count,const float *real,uint32_t vector);
    uint32_t (*layers)(void);                                 /* the device can put the overlay's own menu over the image */
    const uint32_t *ready;                                    /* the game has loaded the pictures that its screens share */
    fgo_overlay *const *overlay;                              /* what is there now, or null */
    fgo_frontend *const *frontend;
} fgo_windows_host;
typedef struct fgo_windows fgo_windows;
/* FGO_PC_UI: 1 the game's windows ("am2d", or unset), 0 the menus' own pictures ("overlay"), 2 one window ("poc") and 3 a grid
   of the game's pictures ("gallery"), both for tests */
uint32_t fgo_windows_mode(void);
fgo_windows *fgo_windows_create(const fgo_windows_host *);
void fgo_windows_destroy(fgo_windows *);                      /* the game's own objects are given back by the shutdown */
void fgo_windows_event(fgo_windows *,uint32_t event);         /* FGO_UI_EVENT_*: heard in the next pass */
/* A press on the PC's menu, or on the SETTINGS over the game. 1: it is for these windows */
uint32_t fgo_windows_pointer(fgo_windows *,uint32_t settings,const fgo_pointer_event *);
uint32_t fgo_windows_external(const fgo_windows *);           /* the PC's menu is shown as windows of the game */
void fgo_windows_pass(fgo_windows *,void *cpu);               /* once per pass of the game */
void fgo_windows_shutdown(fgo_windows *,void *cpu);           /* the game ends its own 2D code next */
#ifdef __cplusplus
}
#endif
#endif
