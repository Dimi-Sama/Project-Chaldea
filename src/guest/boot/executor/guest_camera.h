/* The camera of each image (src/runtime-rs/src/guest/camera.rs): the log of FGO_TIMING_CAMERAS=1, and with more images than the
 * game's 60 steps the camera between two steps (guest_cadence.h), put where the game is about to draw from.
 *
 * On the thread that owns the session only. The game's own functions make the matrices, on the unused part of its stack; they
 * may come back here (fgo_camera_frustum), or leave by a longjmp. */
#ifndef FGO_GUEST_CAMERA_H
#define FGO_GUEST_CAMERA_H
#include <stdint.h>
#include "guest_cadence.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_CAMERA_LOG=1,FGO_CAMERA_REBUILD=2 };
typedef struct {
    const char *directory;                    /* where timing-cameras.tsv goes */
    uint64_t image,image_bytes,stack_bytes;   /* the image's address and size; the size of the thread's stack */
    uint64_t origin,hz;                       /* the clock's value at time 0, and its steps per second */
    uint64_t (*now)(void);
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);  /* at most 16 bytes of the game's memory; 0: not readable */
    uint32_t (*read_only)(uint64_t at,uint64_t bytes);      /* the whole span is mapped and read-only */
    /* Calls a function of the game with its stack pointer at SP; SCALAR, if there is one, is the low part of XMM2. All registers
       are as before afterwards. */
    uint64_t (*call)(void *user,uint64_t rva,uint64_t sp,const uint64_t arguments[4],uint32_t count,const uint32_t *scalar);
    fgo_cadence *cadence;
    uint32_t flags;                           /* LOG: nothing is counted without it. REBUILD: also test the way matrices are made */
} fgo_camera_host;
/* What the timing log has counted (guest_timing.h), if it is on, and the game's mode as last seen. */
typedef struct { uint64_t controls,renders,presents; uint32_t counted,mode_observed,mode_main,mode_sub; } fgo_camera_moment;
/* The game calls something: its stack, and which of its functions are under way: where their callers' stack ended, or 0. */
typedef struct {
    uint64_t sp,stack;
    uint32_t in_render,unused;
    uint64_t make,configure;                  /* the two that make a camera's record */
} fgo_camera_place;
typedef struct fgo_camera fgo_camera;
fgo_camera *fgo_camera_create(const fgo_camera_host *);
void fgo_camera_destroy(fgo_camera *);
/* A render begins. */
void fgo_camera_render(fgo_camera *);
/* The task manager's display, or the pass after it. */
void fgo_camera_display(fgo_camera *,uint32_t post);
/* The six planes of a camera are about to be made: the camera, where they go, and what they are made with. */
void fgo_camera_frustum(fgo_camera *,const fgo_camera_place *,uint64_t camera,uint64_t planes,uint32_t scalar,uint32_t flag);
/* The render is about to take COUNT records of cameras at RECORDS. USER: for the host's call. */
void fgo_camera_install(fgo_camera *,void *user,const fgo_camera_place *,uint64_t records,uint32_t count,const fgo_camera_moment *);
/* A display callback is called from SITE, through a table of functions. */
void fgo_camera_callback(fgo_camera *,uint64_t sp,uint64_t stack,uint64_t table,uint64_t target,uint32_t site,const fgo_camera_moment *);
/* Writes the log; nothing counts after it. */
void fgo_camera_finish(fgo_camera *);
/* The JSON object of a part of the report: 0 the cameras, 1 the test of the matrices. Good until the next one. */
const char *fgo_camera_report(fgo_camera *,uint32_t part);
#ifdef __cplusplus
}
#endif
#endif
