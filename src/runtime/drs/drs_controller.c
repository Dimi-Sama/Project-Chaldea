/* Portable dynamic 3D resolution controller: see drs_controller.h. */
#include "drs_controller.h"
#include <math.h>
#include <string.h>

static const char *const mode_names[FGO_DRS_MODE_COUNT] = {"dynamic", "native", "quality", "balanced", "performance", "custom"};
const char *fgo_drs_mode_name(uint32_t mode) { return mode < FGO_DRS_MODE_COUNT ? mode_names[mode] : "?"; }
int fgo_drs_mode_parse(const char *text, uint32_t *mode) {
    if (!text) return 0;
    for (uint32_t i = 0; i < FGO_DRS_MODE_COUNT; ++i) if (!strcmp(text, mode_names[i])) { *mode = i; return 1; }
    if (!strcmp(text, "original")) { *mode = FGO_DRS_ORIGINAL; return 1; }
    if (!strcmp(text, "locked")) { *mode = FGO_DRS_NATIVE; return 1; }
    return 0;
}
static const char *const reason_names[] = {"none", "warmup", "no-gpu-data", "spike-ignored", "gpu-over", "gpu-over-hold",
                                           "headroom", "headroom-hold", "steady", "cpu-bound", "at-limit", "reset", "probe", "no-gain"};
const char *fgo_drs_reason_name(uint32_t r) { return r < sizeof reason_names / sizeof *reason_names ? reason_names[r] : "?"; }

/* After a change the next samples were rendered at the old scale (two to three frames in flight): they are not judged. */
enum { SETTLE_SAMPLES = 4, WARMUP_SAMPLES = 30, NO_DATA_FRAMES = 120, PROBE_SAMPLES = 12, FLOOR_HOLD_SAMPLES = 1800 };

void fgo_drs_config_for(uint32_t mode, float target_fps, float custom_min, float custom_max, fgo_drs_config *c) {
    memset(c, 0, sizeof *c);
    c->target_fps = target_fps > 0 ? target_fps : 60.0f;
    c->quantum = 1.0f / 40.0f; /* 32 pixels of a 1280-wide target */
    c->max_scale = 1.0f;
    switch (mode) {
    case FGO_DRS_QUALITY:
        c->min_scale = 0.75f; c->gpu_share = 0.90f; c->restore_below = 0.80f; c->down_samples = 8; c->up_samples = 45;
        c->max_down_step = 0.05f; c->max_up_step = 0.025f; c->min_gpu_gain = 0.50f; c->min_frame_gain = 1.0f; break; /* GPU time only */
    case FGO_DRS_PERFORMANCE:
        c->min_scale = 0.5f; c->gpu_share = 0.80f; c->restore_below = 0.70f; c->down_samples = 2; c->up_samples = 60;
        c->max_down_step = 0.15f; c->max_up_step = 0.025f; c->min_gpu_gain = 0.0f; c->min_frame_gain = 0.0f; break; /* FPS first: undone only when worse */
    case FGO_DRS_BALANCED: case FGO_DRS_CUSTOM: default:
        c->min_scale = 0.6f; c->gpu_share = 0.85f; c->restore_below = 0.75f; c->down_samples = 4; c->up_samples = 30;
        c->max_down_step = 0.10f; c->max_up_step = 0.025f; c->min_gpu_gain = 0.40f; c->min_frame_gain = 1.0f; break; /* GPU time only: the interval follows scene changes (battle intro) */
    }
    if (mode == FGO_DRS_CUSTOM) {
        if (custom_min > 0) c->min_scale = custom_min;
        if (custom_max > 0) c->max_scale = custom_max;
    }
    if (c->min_scale < 0.5f) c->min_scale = 0.5f;      /* the original's own smallest path (-lq_rendering) is 0.5 */
    if (c->max_scale > 1.0f) c->max_scale = 1.0f;      /* the 3D targets are allocated at the output size */
    if (c->min_scale > c->max_scale) c->min_scale = c->max_scale;
}

static float quantize(const fgo_drs_config *c, float s, int up) {
    float q = c->quantum > 0 ? (up ? ceilf(s / c->quantum - 1e-4f) : floorf(s / c->quantum + 1e-4f)) * c->quantum : s;
    if (q < c->min_scale) q = c->min_scale;
    if (q > c->max_scale) q = c->max_scale;
    return q;
}

void fgo_drs_init(fgo_drs_state *st, const fgo_drs_config *cfg) {
    memset(st, 0, sizeof *st);
    st->cfg = *cfg;
    st->scale = cfg->max_scale;
    st->warmup = WARMUP_SAMPLES;
    st->reason = FGO_DRS_R_WARMUP;
}

void fgo_drs_reset_history(fgo_drs_state *st) {
    st->over = st->under = 0; st->gpu_ms_avg = 0; st->warmup = WARMUP_SAMPLES; st->reason = FGO_DRS_R_RESET;
    st->probe_wait = 0; st->floor_hold = 0; st->floor_scale = 0; /* a new scene is measured from scratch */
}

float fgo_drs_step(fgo_drs_state *st, uint64_t seq, float gpu_ms, float interval_ms) {
    const fgo_drs_config *c = &st->cfg;
    const float budget = 1000.0f / c->target_fps, target = budget * c->gpu_share;
    if (seq == st->last_seq || !(gpu_ms > 0)) {
        if (++st->frames_without_data > NO_DATA_FRAMES) st->reason = FGO_DRS_R_NO_GPU_DATA; /* hold the current scale */
        return st->scale;
    }
    st->last_seq = seq; st->frames_without_data = 0; st->samples++;
    if (interval_ms > 0 && interval_ms < 250.0f) {
        st->interval_avg = st->interval_avg > 0 ? st->interval_avg + 0.1f * (interval_ms - st->interval_avg) : interval_ms;
        st->recent_interval[st->recent_pos++ & 7] = interval_ms; if (st->recent_n < 8) st->recent_n++;
    }
    st->gpu_ms_last = gpu_ms; st->interval_ms_last = interval_ms;
    /* loading, shader compilation, a scene change: one long frame says nothing about the next ones */
    if (gpu_ms > 3.0f * budget) {
        if (++st->spike_run < 3) { st->spikes++; st->over = st->under = 0; st->reason = FGO_DRS_R_SPIKE_IGNORED; return st->scale; }
        gpu_ms = 3.0f * budget; /* a sustained overload: real, but bounded so one huge frame does not dominate the average */
    } else st->spike_run = 0;
    if (st->gpu_ms_avg <= 0 || st->warmup) st->gpu_ms_avg = st->gpu_ms_avg <= 0 ? gpu_ms : st->gpu_ms_avg + 0.5f * (gpu_ms - st->gpu_ms_avg);
    else st->gpu_ms_avg += 0.25f * (gpu_ms - st->gpu_ms_avg);
    if (st->warmup) { st->warmup--; st->reason = FGO_DRS_R_WARMUP; return st->scale; }

    const float g = st->gpu_ms_avg;
    if (st->floor_hold && !--st->floor_hold) st->floor_scale = 0;
    /* the last reduction, measured: GPU time ~ fixed + pixels, so a reduction from s0 to s1 should save up to
       g0 * (1 - s1^2 / s0^2). Less than 30 % of that (and the saving was worth measuring): the scale is not what limits
       the GPU; the image is restored and kept at least there for a while */
    if (st->probe_wait) {
        if (st->probe_wait <= 8 && interval_ms > 0 && interval_ms < 250.0f) { st->probe_interval_sum += interval_ms; st->probe_interval_n++; }
        if (--st->probe_wait) { st->reason = FGO_DRS_R_PROBE; return st->scale; }
        const float s0 = st->probe_from_scale, g0 = st->probe_from_gpu;
        const float predicted_saving = g0 * (1.0f - (st->scale * st->scale) / (s0 * s0)), saving = g0 - g;
        /* samples are capped at 3 budgets (sustained overload): a capped measurement cannot show a saving */
        const int saturated = g0 >= 2.9f * budget || g >= 2.9f * budget;
        const float i1 = st->probe_interval_n ? st->probe_interval_sum / (float)st->probe_interval_n : 0.0f;
        const float i0 = st->probe_from_interval, faster = i0 > 0 && i1 > 0 ? (i0 - i1) / i0 : 0.0f;
        if (!saturated && predicted_saving > 0.5f && saving < c->min_gpu_gain * predicted_saving && faster < c->min_frame_gain) {
            st->scale = s0; st->floor_scale = s0; st->floor_hold = FLOOR_HOLD_SAMPLES; st->no_gain++; st->changes++;
            st->warmup = SETTLE_SAMPLES; st->over = st->under = 0; st->reason = FGO_DRS_R_NO_GAIN; return st->scale;
        }
    }
    if (g > target) {
        st->under = 0;
        const float lowest = st->floor_scale > c->min_scale ? st->floor_scale : c->min_scale;
        if (st->scale <= lowest) { st->over = 0; st->reason = st->floor_scale > 0 && st->scale <= st->floor_scale ? FGO_DRS_R_NO_GAIN : FGO_DRS_R_AT_LIMIT; return st->scale; }
        if (++st->over < c->down_samples) { st->reason = FGO_DRS_R_GPU_OVER_HOLD; return st->scale; }
        /* GPU time ~ pixels: the scale that would meet the target, at most one bounded step (larger when far over) */
        float wanted = st->scale * sqrtf(target / g), step = g > 1.3f * target ? 1.5f * c->max_down_step : c->max_down_step;
        if (wanted < st->scale - step) wanted = st->scale - step;
        float next = quantize(c, wanted, 0);
        if (next < lowest) next = lowest;
        st->over = 0;
        if (next < st->scale) {
            st->probe_from_scale = st->scale; st->probe_from_gpu = g; st->probe_from_interval = 0; st->probe_wait = PROBE_SAMPLES;
            for (uint32_t k = 0; k < st->recent_n; ++k) st->probe_from_interval += st->recent_interval[k] / (float)st->recent_n;
            st->probe_interval_sum = 0; st->probe_interval_n = 0;
            st->scale = next; st->changes++; st->warmup = SETTLE_SAMPLES; st->reason = FGO_DRS_R_GPU_OVER; }
        else st->reason = FGO_DRS_R_AT_LIMIT;
        return st->scale;
    }
    st->over = 0;
    /* the frame is late but the GPU is within its share: the CPU (or the cap) sets the pace, the scale is not the cause */
    const int cpu_bound = interval_ms > budget * 1.05f;
    if (g < c->restore_below * target && st->scale < c->max_scale) {
        if (++st->under < c->up_samples) { st->reason = cpu_bound ? FGO_DRS_R_CPU_BOUND : FGO_DRS_R_HEADROOM_HOLD; return st->scale; }
        /* one step up, only if the estimate at the new scale still fits the target */
        const float next = quantize(c, st->scale + c->max_up_step, 1);
        const float predicted = g * (next * next) / (st->scale * st->scale);
        st->under = 0;
        if (next > st->scale && predicted < target) { st->scale = next; st->changes++; st->warmup = SETTLE_SAMPLES; st->reason = FGO_DRS_R_HEADROOM; }
        else st->reason = FGO_DRS_R_STEADY;
        return st->scale;
    }
    st->under = 0;
    st->reason = cpu_bound ? FGO_DRS_R_CPU_BOUND : st->scale >= c->max_scale ? FGO_DRS_R_AT_LIMIT : FGO_DRS_R_STEADY;
    return st->scale;
}

