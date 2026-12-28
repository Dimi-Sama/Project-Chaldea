/* Portable dynamic resolution controller (src/runtime/drs): behaviour against a GPU-time model g(s) = fixed + var * s^2,
   with the measurement arriving three frames late (the frames in flight), as on the devices. */
#include "../src/runtime/drs/drs_controller.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { float fixed, var, interval; } scene;
/* runs n frames; returns the scale after them; *changes_tail counts changes in the last quarter (oscillation) */
static float run(fgo_drs_state *st, const scene *sc, int n, uint64_t *seq, unsigned *changes_tail) {
    float hist[4] = {st->scale, st->scale, st->scale, st->scale};
    unsigned before = 0;
    for (int i = 0; i < n; ++i) {
        if (i == n * 3 / 4) before = st->changes;
        const float s_then = hist[i & 3];
        const float g = sc->fixed + sc->var * s_then * s_then;
        const float s = fgo_drs_step(st, ++*seq, g, sc->interval > 0 ? sc->interval : 16.7f);
        hist[i & 3] = s;
    }
    if (changes_tail) *changes_tail = st->changes - before;
    return st->scale;
}

int main(void) {
    fgo_drs_config c; fgo_drs_state st; uint64_t seq = 0; unsigned tail;

    /* GPU-bound: 23 ms at full scale, 60 FPS target (balanced: GPU target 14.2 ms) -> converges below the target, stays */
    fgo_drs_config_for(FGO_DRS_BALANCED, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    const scene heavy = {3.0f, 20.0f, 0};
    float s = run(&st, &heavy, 1200, &seq, &tail);
    float g = heavy.fixed + heavy.var * s * s;
    CHECK(s < 1.0f && s >= c.min_scale, "heavy scene scale %.3f", s);
    CHECK(g <= 1000.0f / 60 * c.gpu_share * 1.02f, "heavy scene GPU %.2f ms at scale %.3f over the target", g, s);
    CHECK(s >= 0.70f, "heavy scene undershoot: scale %.3f (needed ~0.747)", s);
    CHECK(tail == 0, "heavy scene still changing at the end (%u changes): oscillation", tail);
    printf("heavy: scale %.3f, GPU %.2f ms, changes %u, reason %s\n", s, g, st.changes, fgo_drs_reason_name(st.reason));

    /* the load goes away: restored to 1.0, slowly */
    const scene light = {2.0f, 6.0f, 0};
    unsigned changes_before = st.changes;
    s = run(&st, &light, 60, &seq, NULL);
    CHECK(s < 1.0f, "restoration too fast: %.3f after 60 frames", s);
    s = run(&st, &light, 3000, &seq, &tail);
    CHECK(s == 1.0f, "light scene not restored: %.3f", s);
    printf("recovery: scale %.3f after %u changes\n", s, st.changes - changes_before);

    /* CPU-bound: 25 ms frames, GPU only 9 ms: never lowers the image */
    fgo_drs_config_for(FGO_DRS_PERFORMANCE, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    const scene cpu = {3.0f, 6.0f, 25.0f};
    s = run(&st, &cpu, 2000, &seq, NULL);
    CHECK(s == 1.0f, "CPU-bound scene lowered the scale to %.3f", s);
    CHECK(st.reason == FGO_DRS_R_CPU_BOUND || st.reason == FGO_DRS_R_AT_LIMIT, "CPU-bound reason %s", fgo_drs_reason_name(st.reason));

    /* CPU-bound after a GPU-bound phase at a reduced scale: quality comes back */
    fgo_drs_config_for(FGO_DRS_BALANCED, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    run(&st, &heavy, 600, &seq, NULL);
    CHECK(st.scale < 1.0f, "precondition: reduced");
    s = run(&st, &cpu, 4000, &seq, NULL);
    CHECK(s == 1.0f, "CPU-bound phase did not restore quality: %.3f", s);

    /* single spikes (shader compilation, loading) change nothing */
    fgo_drs_config_for(FGO_DRS_PERFORMANCE, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    for (int i = 0; i < 2000; ++i) fgo_drs_step(&st, ++seq, (i % 97 == 50) ? 120.0f : 8.0f, 16.7f);
    CHECK(st.scale == 1.0f && st.spikes > 0, "spikes moved the scale to %.3f (spikes %u)", st.scale, st.spikes);

    /* no GPU timestamps: holds the maximum */
    fgo_drs_init(&st, &c);
    for (int i = 0; i < 1000; ++i) fgo_drs_step(&st, 0, 0, 30.0f);
    CHECK(st.scale == c.max_scale && st.reason == FGO_DRS_R_NO_GPU_DATA, "no data: scale %.3f reason %s", st.scale, fgo_drs_reason_name(st.reason));

    /* 90 FPS target: a scene that fits 60 but not 90 is lowered only for 90 */
    const scene mid = {2.0f, 10.0f, 0};
    fgo_drs_config_for(FGO_DRS_BALANCED, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    CHECK(run(&st, &mid, 1500, &seq, NULL) == 1.0f, "60 FPS: mid scene should stay at 1.0");
    fgo_drs_config_for(FGO_DRS_BALANCED, 90, 0, 0, &c); fgo_drs_init(&st, &c);
    s = run(&st, &mid, 1500, &seq, NULL);
    CHECK(s < 1.0f && 2.0f + 10.0f * s * s <= 1000.0f / 90 * c.gpu_share * 1.02f, "90 FPS: mid scene scale %.3f", s);

    /* geometry-bound GPU (Odin 3, Orleans: 38 ms at 1.0, ~36 ms at 0.6): a lower scale buys nothing, the image stays */
    fgo_drs_config_for(FGO_DRS_BALANCED, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    const scene geometry = {33.0f, 5.0f, 38.0f};
    s = run(&st, &geometry, 3000, &seq, &tail);
    CHECK(s >= 0.9f, "geometry-bound scene lowered to %.3f (no gain expected)", s);
    CHECK(st.no_gain > 0, "geometry-bound scene: no no-gain verdict");
    CHECK(tail <= 2, "geometry-bound scene keeps changing (%u changes in the last quarter)", tail);
    printf("geometry-bound: scale %.3f, no-gain verdicts %u, changes %u, reason %s\n", s, st.no_gain, st.changes, fgo_drs_reason_name(st.reason));
    /* the pixel-bound case still converges with the probe (the reductions there do pay) */
    fgo_drs_init(&st, &c);
    s = run(&st, &heavy, 1200, &seq, NULL);
    CHECK(s < 0.8f && st.no_gain == 0, "pixel-bound scene with probes: scale %.3f, no-gain %u", s, st.no_gain);

    /* power-shared APU (Steam Deck): the GPU clocks down, so its busy time barely falls, but the frame gets shorter.
       Balanced judges on GPU time only (the interval also follows scene changes) and keeps the image; performance (FPS
       first) takes the reductions. Model: busy time nearly flat, interval follows the pixels. */
    for (int mode = FGO_DRS_BALANCED; mode <= FGO_DRS_PERFORMANCE; ++mode) {
        fgo_drs_config_for((uint32_t)mode, 60, 0, 0, &c); fgo_drs_init(&st, &c);
        float hist[4] = {1, 1, 1, 1};
        for (int i = 0; i < 3000; ++i) { const float sc = hist[i & 3];
            hist[i & 3] = fgo_drs_step(&st, ++seq, 15.0f + 1.5f * sc * sc, 14.0f + 4.0f * sc * sc); }
        if (mode == FGO_DRS_BALANCED) CHECK(st.scale >= 0.9f, "power-shared APU, balanced: scale %.3f (expected near native)", st.scale);
        else CHECK(st.scale < 0.8f, "power-shared APU, performance: scale %.3f (expected the reductions)", st.scale);
        printf("power-shared, %s: scale %.3f, changes %u, reason %s\n", fgo_drs_mode_name((uint32_t)mode), st.scale, st.changes, fgo_drs_reason_name(st.reason)); }

    /* the Odin 3 in Orleans, from the measurements: GPU 21 + 14.9 s^2 ms (35.9 at 1.0, ~28 at 0.7), CPU 31 ms, the frame
       the slower of the two plus 2 ms. A lower scale pays only until the CPU limits: balanced must stop there, not at 0.6. */
    fgo_drs_config_for(FGO_DRS_BALANCED, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    {   float hist[4] = {1, 1, 1, 1};
        for (int i = 0; i < 4000; ++i) { const float sc = hist[i & 3], g = 21.0f + 14.9f * sc * sc;
            hist[i & 3] = fgo_drs_step(&st, ++seq, g, (g > 31.0f ? g : 31.0f) + 2.0f); }
        CHECK(st.scale >= 0.8f && st.scale < 1.0f, "Odin Orleans model: scale %.3f (expected one paying step, then a floor)", st.scale);
        printf("odin-orleans model: scale %.3f, no-gain %u, changes %u, reason %s\n", st.scale, st.no_gain, st.changes, fgo_drs_reason_name(st.reason)); }

    /* performance is FPS first: the same Odin model goes on lowering while the frame does not get worse */
    fgo_drs_config_for(FGO_DRS_PERFORMANCE, 60, 0, 0, &c); fgo_drs_init(&st, &c);
    {   float hist[4] = {1, 1, 1, 1};
        for (int i = 0; i < 4000; ++i) { const float sc = hist[i & 3], g = 21.0f + 14.9f * sc * sc;
            hist[i & 3] = fgo_drs_step(&st, ++seq, g, (g > 31.0f ? g : 31.0f) + 2.0f); }
        CHECK(st.scale <= 0.7f, "performance on the Odin model: scale %.3f (expected FPS first)", st.scale);
        printf("odin-orleans model, performance: scale %.3f, no-gain %u\n", st.scale, st.no_gain); }

    /* bounds and modes */
    fgo_drs_config_for(FGO_DRS_CUSTOM, 72, 0.3f, 0.9f, &c);
    CHECK(c.min_scale == 0.5f && c.max_scale == 0.9f && c.target_fps == 72, "custom bounds %.2f..%.2f @%.0f", c.min_scale, c.max_scale, c.target_fps);
    fgo_drs_init(&st, &c);
    const scene extreme = {10.0f, 60.0f, 0};
    s = run(&st, &extreme, 1000, &seq, NULL);
    CHECK(s == c.min_scale && st.reason == FGO_DRS_R_AT_LIMIT, "extreme scene: %.3f %s", s, fgo_drs_reason_name(st.reason));
    uint32_t m = 99;
    CHECK(fgo_drs_mode_parse("balanced", &m) && m == FGO_DRS_BALANCED, "parse balanced");
    CHECK(fgo_drs_mode_parse("dynamic", &m) && m == FGO_DRS_ORIGINAL, "parse dynamic");
    CHECK(fgo_drs_mode_parse("native", &m) && m == FGO_DRS_NATIVE, "parse native");
    CHECK(!fgo_drs_mode_parse("fast", &m), "parse unknown");

    printf(failures ? "drs_controller: %d failure(s)\n" : "drs_controller: all checks passed\n", failures);
    return failures != 0;
}
