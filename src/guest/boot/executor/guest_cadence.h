/* More images than the game's 60 steps a second: which of its passes step, which only draw, and the camera of those between
 * two steps (src/runtime-rs/src/guest/cadence.rs). No side effect: the host reads the clock, waits, and calls the game. */
#ifndef FGO_GUEST_CADENCE_H
#define FGO_GUEST_CADENCE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* One question to the clock: what is due now. The clock has two independent rows of deadlines, whole numbers without drift: the
 * game's 60 steps and the wanted images. A late question gives one step and one image, and how many were passed over; the game
 * catches up on its own. */
typedef struct {
    uint64_t control_slot,render_slot,control_late_slots,render_late_slots,next_deadline;
    uint8_t control,render,valid,unused[5];
} fgo_cadence_due;
typedef struct { uint8_t control,render,forced_first_control,degraded; } fgo_cadence_pass;
typedef struct {
    uint64_t frequency,origin,control_next,render_next,last; /* the clock */
    uint32_t rate; uint8_t clock_valid,enabled,is_extra_render,has_prev_camera;
    fgo_cadence_due current_due;
    fgo_cadence_pass current_pass;
    uint32_t target_hz;
    uint64_t controls_run,passes_planned,forced_first_controls,extra_renders_executed,control_only_passes,camera_interpolations;
    double current_alpha; /* the part of a step that passed since the last one */
    uint64_t last_camera_control,prev_camera_control; /* which steps the cameras below belong to */
    float curr_camera[9],prev_camera[9];              /* eye, target, up */
} fgo_cadence;
/* 1: from now on so many images a second. 0: 60, or a number that is not offered. */
uint32_t fgo_cadence_start(fgo_cadence *,uint32_t hz,uint64_t frequency,uint64_t now);
/* Once per pass of the game's main loop, and again after each wait. The next question has to come at current_due.next_deadline;
 * or the pass is planned (FIRST: it steps although only an image was due, since no image can come before the first step);
 * or the clock cannot go on: the original's 60 from here on. */
enum { FGO_CADENCE_PLANNED=0,FGO_CADENCE_WAIT=1,FGO_CADENCE_FIRST=2,FGO_CADENCE_STOPPED=3 };
uint32_t fgo_cadence_poll(fgo_cadence *,uint64_t now);
/* Whether a task of the game's list after the display is left out: the ones that count images, in an image between steps. */
uint32_t fgo_cadence_skips(const fgo_cadence *,uint64_t rva);
/* The camera (eye, target, up) that the game made for this image. 1: it is drawn with the one in out. */
uint32_t fgo_cadence_camera(fgo_cadence *,const float camera[9],float out[9]);
#ifdef __cplusplus
}
#endif
#endif
