#ifndef FGO_GUEST_SCALE_H
#define FGO_GUEST_SCALE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* The size at which the game draws its 3D scenes, decided once per frame at the one place where the game itself does: its own
   choice, 1, the portable controller's (drs_controller.h) or a temporal upscaler's; and the game's own TAA switch, which an
   upscaler needs. One thread: the game's main thread. */
typedef struct {
    void (*log)(const char *text);
    uint64_t (*now_ns)(void);
    uint32_t (*passes)(void);                                          /* of the game, until now */
    uint32_t (*function)(uint64_t at);                                 /* the function of the image that holds this address */
    void (*request)(uint32_t upscaler,uint32_t quality,uint32_t sharpness); /* fgo_temporal_request_set */
} fgo_scale_host;
typedef struct {
    uint32_t rate;                                                     /* images a second, above 60; 0: the game's own 60 */
    uint32_t width,height;                                             /* of the game's image */
} fgo_scale_screen;
typedef struct { uint32_t mode,fps,min_percent,max_percent; } fgo_scale_choice;   /* FGO_DRS_*; the rest for "custom" */
typedef struct {
    uint32_t mode,reason;                                              /* the mode that decides; FGO_DRS_R_* */
    uint32_t branch;                                                   /* the scene's setting: 0 off, 1 a fixed value, 2 automatic, 3 none seen */
    float used,game;                                                   /* the last frame's scale; the one that the game had chosen */
    float target_fps,gpu_busy,gpu_span;
    uint32_t view_width,view_height;                                   /* of the main 3D pass, as last measured */
} fgo_scale_state;
typedef struct fgo_scale fgo_scale;
fgo_scale *fgo_scale_create(const fgo_scale_host *);
void fgo_scale_destroy(fgo_scale *);
void fgo_scale_select(fgo_scale *,const fgo_scale_choice *,const char *why);          /* why: for the log; null before there is one */
/* RVA 0xba8b90 is entered from 0x693f38: the scale is chosen (xmm6) */
void fgo_scale_frame(fgo_scale *,void *cpu,const fgo_scale_screen *);
/* RVA 0x68df00, the game's own controller, is entered. 1: it was answered (xmm0, and it has returned) */
uint32_t fgo_scale_controller(fgo_scale *,void *cpu,const fgo_scale_screen *);
/* RVA 0xc1c8f0, a viewport, is entered. MEASURE: the main 3D pass's size is wanted */
void fgo_scale_viewport(fgo_scale *,void *cpu,uint32_t measure);
void fgo_scale_get(const fgo_scale *,const fgo_scale_screen *,fgo_scale_state *);
#ifdef __cplusplus
}
#endif
#endif
