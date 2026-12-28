/* Portable dynamic 3D resolution controller (Windows, Linux / Steam Deck, Android).

   The original decides its 3D scale per frame in the render-camera function (RVA 693a40): its own controller (RVA 68df00)
   runs only in the scenes whose render settings select "automatic" (table 0x141c510a0, slot flag 2); every other scene,
   the Fuyuki and Orleans battles included, renders at exactly 1.0. When a portable mode is selected, this controller is the
   one owner of that decision: the runner answers the original controller (so it never runs beside this one) and hands the
   scale to the original's own clamps, viewports and composite at the single point where 693a40 passes it on.

   Input: the GPU busy time of completed frames (sum of the frame's command-buffer spans, never the span from the first to
   the last timestamp, which contains the GPU's idle time while it waits for a CPU-bound frame). The decision only lowers
   the scale when the GPU itself exceeds its share of the frame budget, so a CPU-bound frame never costs image quality; it
   restores quality slowly while the GPU has headroom. No GPU data: the scale holds (or stays at the maximum). */
#ifndef FGO_DRS_CONTROLLER_H
#define FGO_DRS_CONTROLLER_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* renderScale (launcher / in-game settings, FGO_RENDER_SCALE): the first two keep their old meaning and values */
enum fgo_drs_mode {
    FGO_DRS_ORIGINAL = 0,     /* "dynamic": the original decides (1.0 in most scenes, its own controller in the others) */
    FGO_DRS_NATIVE = 1,       /* "native": 1.0 everywhere (locked; image-quality comparisons and benchmarks) */
    FGO_DRS_QUALITY = 2,      /* lowers the scale only on a sustained GPU overload, small range */
    FGO_DRS_BALANCED = 3,
    FGO_DRS_PERFORMANCE = 4,  /* reacts fast, wide range */
    FGO_DRS_CUSTOM = 5,       /* balanced dynamics, target FPS and bounds from the settings */
    FGO_DRS_MODE_COUNT = 6
};
const char *fgo_drs_mode_name(uint32_t mode);          /* "dynamic", "native", "quality", ... */
int fgo_drs_mode_parse(const char *text, uint32_t *mode); /* 1 when the text names a mode */

typedef struct fgo_drs_config {
    float target_fps;       /* frame budget = 1000 / target_fps ms */
    float min_scale, max_scale;
    float gpu_share;        /* the GPU may use this share of the budget (headroom for the CPU-side present and spikes) */
    float restore_below;    /* raise the scale only while the GPU stays under this share of its own target */
    uint32_t down_samples;  /* consecutive over-target samples before a reduction */
    uint32_t up_samples;    /* consecutive under-target samples before a restoration step */
    float max_down_step, max_up_step; /* largest change of one adjustment (scale units) */
    float quantum;          /* the scale moves in these steps (avoids sub-pixel viewport churn) */
    float min_gpu_gain;     /* a reduction is kept when the GPU time fell by this share of what the pixel count predicts (0: unless it rose) */
    float min_frame_gain;   /* ... or the present interval got this much shorter (1 = not used: quality and balanced judge on GPU time) */
} fgo_drs_config;
/* defaults of a mode for a frame target (60, or the high-refresh rate); custom bounds/target override when > 0 */
void fgo_drs_config_for(uint32_t mode, float target_fps, float custom_min, float custom_max, fgo_drs_config *out);

enum fgo_drs_reason {
    FGO_DRS_R_NONE = 0, FGO_DRS_R_WARMUP, FGO_DRS_R_NO_GPU_DATA, FGO_DRS_R_SPIKE_IGNORED, FGO_DRS_R_GPU_OVER, FGO_DRS_R_GPU_OVER_HOLD,
    FGO_DRS_R_HEADROOM, FGO_DRS_R_HEADROOM_HOLD, FGO_DRS_R_STEADY, FGO_DRS_R_CPU_BOUND, FGO_DRS_R_AT_LIMIT, FGO_DRS_R_RESET,
    FGO_DRS_R_PROBE,        /* a reduction is being measured */
    FGO_DRS_R_NO_GAIN       /* the last reduction did not lower the GPU time as pixels predict (geometry-bound): undone, held */
};
const char *fgo_drs_reason_name(uint32_t reason);

typedef struct fgo_drs_state {
    fgo_drs_config cfg;
    float scale;            /* current decision */
    float gpu_ms_avg;       /* smoothed GPU busy time of recent frames (at their own scale) */
    float gpu_ms_last, interval_ms_last;
    uint32_t over, under;   /* consecutive samples above / below the target */
    uint32_t samples, spikes, changes, reason, warmup;
    uint64_t last_seq;      /* GPU sample sequence already consumed */
    uint32_t frames_without_data;
    uint32_t spike_run;     /* consecutive over-long samples: isolated ones are ignored, a run is real load */
    /* every reduction is checked: GPU time before it and the scale it came from; judged probe_wait samples later. A GPU whose
       time does not follow the pixel count (vertex / geometry bound) gets its image back and a floor for floor_hold samples. */
    float probe_from_scale, probe_from_gpu, probe_from_interval, floor_scale;
    float interval_avg;     /* smoothed present interval: a reduction also pays when it shortens the frame (on a power-shared
                               APU the GPU clocks down instead, and the CPU gets the power: the Steam Deck) */
    uint32_t probe_wait, floor_hold, no_gain;
    float probe_interval_sum; uint32_t probe_interval_n; /* the interval over the probe's last samples (a plain mean) */
    float recent_interval[8]; uint32_t recent_pos, recent_n; /* the last 8 intervals: the "before" side of a probe */
} fgo_drs_state;

void fgo_drs_init(fgo_drs_state *, const fgo_drs_config *);
/* the next frame's scale. gpu_seq / gpu_busy_ms: the newest completed frame's GPU busy time and its sequence number (the
   same sequence twice = no new sample); interval_ms: the last present interval (diagnostic: CPU-bound classification) */
float fgo_drs_step(fgo_drs_state *, uint64_t gpu_seq, float gpu_busy_ms, float interval_ms);
/* scene transition / loading: forget the history, keep the scale (the next scene starts from it, re-measured) */
void fgo_drs_reset_history(fgo_drs_state *);

/* GPU input: fgo_gpu_frame_latest (src/core/graphics.h) */

#ifdef __cplusplus
}
#endif
#endif
