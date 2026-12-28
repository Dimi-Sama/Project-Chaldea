/* FGO_TIMING=1: when the parts of the game's own frame loop run, and with FGO_TIMING_TASKS and FGO_TIMING_POSE which task
 * callbacks and which skeleton uploads (src/runtime-rs/src/guest/timing.rs).
 *
 * It only watches: nothing of the game is written and no pace is chosen. The numbers are entries and requests, not finished
 * images. Only the thread that owns the session counts; what others do is ignored, and counted as such where it matters. */
#ifndef FGO_GUEST_TIMING_H
#define FGO_GUEST_TIMING_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_TIMING_ON=1,FGO_TIMING_FROM_TUTORIAL=2,FGO_TIMING_WITH_TASKS=4,FGO_TIMING_WITH_POSES=8 };
typedef struct {
    const char *directory;                    /* where timing-phases.tsv and timing-pose.tsv go */
    uint64_t image,image_bytes,stack_bytes;   /* the image's address and size; the size of a guest thread's stack */
    uint64_t origin,hz;                       /* the clock's value at time 0, and its steps per second */
    uint64_t (*now)(void);
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);  /* at most 16 bytes of the game's memory; 0: not readable */
    uint32_t (*read_only)(uint64_t at,uint64_t bytes);      /* the whole span is mapped and read-only */
    uint32_t flags;                           /* FGO_TIMING_*; nothing counts without FGO_TIMING_ON */
} fgo_timing_host;
/* Who calls, and the game's mode as last seen. */
typedef struct { uint32_t owner,mode_observed,mode_main,mode_sub; } fgo_timing_moment;
enum { FGO_TIMING_CONTROL=1,FGO_TIMING_TICKS,FGO_TIMING_RENDER,FGO_TIMING_DISPLAY,FGO_TIMING_POST_DISPLAY,FGO_TIMING_ACCUMULATOR=16 };
/* A call the game is about to make through a table of functions: the calling thread's stack and stack pointer. */
typedef struct { uint64_t sp,stack,table,target; uint32_t site; } fgo_timing_call;
typedef struct fgo_timing fgo_timing;
fgo_timing *fgo_timing_create(const fgo_timing_host *);
void fgo_timing_destroy(fgo_timing *);
/* A part of the loop begins. VALUE: with TICKS, the engine's ticks as a signed number; with ACCUMULATOR, whether it is the
   engine's own accumulator. */
void fgo_timing_phase(fgo_timing *,uint32_t part,int32_t value,const fgo_timing_moment *);
void fgo_timing_present(fgo_timing *,uint32_t status,const fgo_timing_moment *);
void fgo_timing_tutorial(fgo_timing *,uint32_t phase,uint32_t step,float dt,float seconds_left,const fgo_timing_moment *);
void fgo_timing_task_visit(fgo_timing *,uint32_t post,const fgo_timing_moment *);
void fgo_timing_task_call(fgo_timing *,const fgo_timing_call *,const fgo_timing_moment *);
void fgo_timing_pose_frame(fgo_timing *,const fgo_timing_moment *);
void fgo_timing_pose_upload(fgo_timing *,uint64_t sp,uint64_t stack,const fgo_timing_moment *);
/* Control passes, renders and presents so far. */
void fgo_timing_counts(fgo_timing *,uint64_t out[3]);
/* Writes what is left; nothing counts after it. */
void fgo_timing_finish(fgo_timing *,uint32_t owner);
/* The JSON object of a part of the report: 0 the loop, 1 the tasks, 2 the poses. Good until the next one. */
const char *fgo_timing_report(fgo_timing *,uint32_t part,uint32_t owner);
#ifdef __cplusplus
}
#endif
#endif
