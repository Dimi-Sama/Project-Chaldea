#ifndef FGO_GUEST_LAYER_H
#define FGO_GUEST_LAYER_H
#include <stdint.h>
#include "graphics.h"
#include "overlay.h"
#include "pc_frontend.h"
#include "guest_controls.h"
#include "guest_scale.h"
#ifdef __cplusplus
extern "C" {
#endif
/* What is shown over the game: the settings menu with the FPS counter (overlay.h), and the PC's menu (pc_frontend.h) when the
   game was started without a Master. Their life, what the settings change while the game runs, and the numbers of every image.
   One thread: the game's main thread. */
typedef struct {
    void (*log)(const char *text);
    void (*report)(const char *line);                         /* stderr */
    uint32_t (*passes)(void);                                 /* of the game, until now */
    uint64_t (*presents)(void);                               /* images shown until now */
    uint64_t (*now)(void);                                    /* ns */
    uint64_t (*date)(void);                                   /* seconds since 1970 */
    uint32_t (*pace)(uint64_t *simulated);                    /* images a second that are aimed at; the passes that moved the game */
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);    /* of any address, at most 16 bytes. 0: it cannot be read */
    uint32_t (*mode)(uint32_t main_sub[2]);                   /* of the game. 0: unknown */
    void (*scale)(fgo_scale_state *);                         /* guest_scale.h */
    void (*select)(const fgo_scale_choice *,const char *why);
    fgo_status (*volume)(uint32_t percent);
    fgo_status (*window)(uint32_t mode);                      /* fgo_surface_window_mode */
    void (*upscale)(uint32_t upscaler,uint32_t quality,uint32_t sharpness);        /* fgo_temporal_request_set */
    fgo_status (*show)(const fgo_overlay_frame *,fgo_overlay_target *);            /* fgo_surface_overlay */
    void (*touch)(const fgo_pointer_event *);                 /* to the game */
    uint32_t (*can_leave)(void);                              /* the game's own End Game button is live */
    void (*leave)(void);                                      /* and is to be pressed */
    fgo_frontend *(*menu)(const char *platform,const char *build);
    void (*draw_menu)(uint64_t now_ns,uint32_t layers,uint32_t view_w,uint32_t view_h,fgo_overlay_frame *);
    void (*quit)(void);
    void (*ui_event)(uint32_t event);
    fgo_controls *controls;
    fgo_overlay **overlay;                                    /* this module's to fill and to empty: others look at them */
    fgo_frontend **frontend;
    const fgo_game_bindings *bindings;
    const char *enabled,*settings,*config,*notice,*statistics; /* FGO_OVERLAY, _SETTINGS_FILE, _LAUNCHER_CONFIG, _INGAME_NOTICE, _OVERLAY_STATS_LOG; or null */
    const char *quit_label;                                   /* of the settings menu; null: "Quit to launcher" */
    uint32_t vulkan;                                          /* the renderer can scale the image, and changes how at once */
    uint32_t master;                                          /* the PC's menu is wanted */
    uint32_t screens;                                         /* 1: it is drawn as windows of the game */
} fgo_layer_host;
typedef struct fgo_layer fgo_layer;
fgo_layer *fgo_layer_create(const fgo_layer_host *);
void fgo_layer_destroy(fgo_layer *);                          /* with the overlay and the front end */
void fgo_layer_started(const fgo_layer *);                    /* the log is open */
/* Before an image, at BEGIN, in ticks of which FREQUENCY make a second. 1: the size of the main 3D pass is wanted */
uint32_t fgo_layer_present(fgo_layer *,uint64_t begin,uint64_t frequency);
void fgo_layer_shown(fgo_layer *,uint64_t end);               /* after it */
uint32_t fgo_layer_over(const fgo_layer *);                 /* 0: the device puts nothing over the image (OpenGL) */
void fgo_layer_end(const fgo_layer *,uint32_t returned);      /* the game ended; RETURNED: by itself */
#ifdef __cplusplus
}
#endif
#endif
