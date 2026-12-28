/* The plan of the game's passes at more than 60 images a second: guest_cadence.inc against the Rust one
 * (src/runtime-rs/src/guest/cadence.rs). Both live the same time, seen late, early, in a jump or backwards, and get the same
 * cameras; after each call everything the host can read must be the same. */
#include <cstdio>
#include <cstring>
#define fgo_cadence_start old_start
#define fgo_cadence_poll old_poll
#define fgo_cadence_skips old_skips
#define fgo_cadence_camera old_camera
#include "guest_cadence.inc"
#undef fgo_cadence_start
#undef fgo_cadence_poll
#undef fgo_cadence_skips
#undef fgo_cadence_camera
extern "C" {
uint32_t fgo_cadence_start(fgo_cadence *, uint32_t, uint64_t, uint64_t);
uint32_t fgo_cadence_poll(fgo_cadence *, uint64_t);
uint32_t fgo_cadence_skips(const fgo_cadence *, uint64_t);
uint32_t fgo_cadence_camera(fgo_cadence *, const float *, float *);
}
static uint64_t state;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull; }
static bool one_in(unsigned n) { return any() % n == 0; }
static uint64_t differences, answers[4], drawn, kept, cuts, apart, skipped;
static bool same_numbers(const float *a, const float *b) {
    for (int n = 0; n < 9; ++n) if (memcmp(a + n, b + n, 4) && !(a[n] != a[n] && b[n] != b[n])) return false;
    return true;
}
/* not the clock's own numbers: the C++ clock keeps them to itself */
static bool same(const fgo_cadence &a, const fgo_cadence &b) {
    return !memcmp(&a.current_due, &b.current_due, sizeof a.current_due) && !memcmp(&a.current_pass, &b.current_pass, sizeof a.current_pass) && a.enabled == b.enabled &&
           a.is_extra_render == b.is_extra_render && a.has_prev_camera == b.has_prev_camera && a.target_hz == b.target_hz && a.controls_run == b.controls_run && a.passes_planned == b.passes_planned &&
           a.forced_first_controls == b.forced_first_controls && a.extra_renders_executed == b.extra_renders_executed && a.control_only_passes == b.control_only_passes &&
           a.camera_interpolations == b.camera_interpolations && !memcmp(&a.current_alpha, &b.current_alpha, 8) && a.last_camera_control == b.last_camera_control &&
           a.prev_camera_control == b.prev_camera_control && same_numbers(a.curr_camera, b.curr_camera) && same_numbers(a.prev_camera, b.prev_camera);
}
static void scenario(uint64_t seed) {
    state = seed * 0x9e3779b97f4a7c15ull | 1;
    for (int n = 0; n < 4; ++n) any();
    static const uint32_t RATES[] = {90, 120, 144, 180, 120, 90, 60, 0, 61, 1000};
    static const uint64_t CLOCKS[] = {10000000, 10000019, 1000000, 3579545, 1000000000, 180, 100, 0, ~0ull / 1001, ~0ull / 1001 + 1};
    const uint32_t hz = RATES[any() % (one_in(4) ? 10 : 6)]; const uint64_t frequency = CLOCKS[any() % (one_in(8) ? 10 : 5)];
    uint64_t now = one_in(6) ? ~0ull - any() % 1000000000 : any() >> (8 + any() % 40);
    fgo_cadence a{}, b{}; float camera[9]{};
    auto fault = [&](const char *what) { if (++differences <= 20) printf("scenario %llu (%u Hz): %s\n", (unsigned long long)seed, hz, what); };
    if (old_start(&a, hz, frequency, now) != fgo_cadence_start(&b, hz, frequency, now) || !same(a, b)) return fault("start");
    if (!a.enabled) { float out[9]; if (old_camera(&a, camera, out) != fgo_cadence_camera(&b, camera, out) || !same(a, b)) fault("camera when it is off"); return; }
    if (one_in(2)) now += frequency / 1000 * (any() % 20000); /* the game starts long after */
    int unseen = 0;
    for (int step = 0; step < 1500; ++step) {
        if (one_in(3000)) a.controls_run = b.controls_run = 0; /* as if no step had run yet */
        const uint32_t x = old_poll(&a, now), y = fgo_cadence_poll(&b, now);
        if (x != y || !same(a, b)) return fault("poll");
        ++answers[x & 3];
        if (x == FGO_CADENCE_STOPPED) { if (old_skips(&a, 0xa64fe0) || fgo_cadence_skips(&b, 0xa64fe0)) fault("a task is left out after the end"); return; }
        if (x == FGO_CADENCE_WAIT) { now = one_in(9) ? now + (a.current_due.next_deadline - now) / 2 : a.current_due.next_deadline + (one_in(3) ? any() % (frequency / 2000 + 1) : 0); continue; }
        static const uint64_t TASKS[] = {0xa64fe0, 0xe01b70, 0x183150, 0xa64fe1, 0, 0x100a61260};
        for (uint64_t task : TASKS) { const uint32_t s = old_skips(&a, task); if (s != fgo_cadence_skips(&b, task)) return fault("task"); skipped += s; }
        if (one_in(400)) unseen = (int)(any() % 14); /* images without this camera: the two that are known get apart */
        if (unseen) --unseen;
        else if (a.current_pass.render && !one_in(40)) {
            const float pace = one_in(30) ? 90.0f : one_in(4) ? 3.0f : 0.05f;
            for (float &v : camera) v += pace * ((float)(any() % 2001) / 1000.0f - 1.0f);
            if (one_in(200)) { static const float ODD[] = {1e30f, -0.0f, 1e-42f, 3.0e38f}; camera[any() % 9] = ODD[any() % 4]; }
            if (one_in(300)) { const uint32_t bits = 0x7f800000u | (uint32_t)(any() & 0x400000); memcpy(&camera[any() % 9], &bits, 4); }
            if (one_in(20)) for (float &v : camera) if (!(v > -1e6f && v < 1e6f)) v = 0;
            float p[9], q[9]; memset(p, 0x5a, sizeof p); memset(q, 0x5a, sizeof q);
            const uint32_t s = old_camera(&a, camera, p), r = fgo_cadence_camera(&b, camera, q);
            if (s != r || !same(a, b) || !same_numbers(p, q)) return fault("camera");
            if (s) { ++drawn; apart += a.last_camera_control - a.prev_camera_control > 1; } else if (a.is_extra_render) { ++kept; cuts += a.has_prev_camera && a.current_alpha > 0.001; }
        }
        now += frequency / 100000 * (any() % (one_in(12) ? 8000 : 900));  /* the work of the pass: up to 9 ms, or 80 */
        if (one_in(4000)) now += frequency * (any() % 100000);            /* the computer slept */
        if (one_in(6000)) now -= any() % (frequency + 1);                 /* a clock that goes back */
    }
}
int main() {
    if (sizeof(fgo_cadence) != 248) { printf("fgo_cadence has %zu bytes\n", sizeof(fgo_cadence)); ++differences; }
    for (uint64_t seed = 1; seed <= 4000; ++seed) scenario(seed);
    printf("%llu passes planned, %llu waits, %llu first steps, %llu ends; %llu cameras between steps (%llu over more than one), %llu left as they are (%llu cuts); %llu tasks left out\n",
           (unsigned long long)answers[0], (unsigned long long)answers[1], (unsigned long long)answers[2], (unsigned long long)answers[3], (unsigned long long)drawn, (unsigned long long)apart,
           (unsigned long long)kept, (unsigned long long)cuts, (unsigned long long)skipped);
    if (answers[0] < 1000000 || answers[1] < 500000 || answers[2] < 500 || answers[3] < 500 || drawn < 200000 || apart < 15000 || kept < 5000 || cuts < 2000 || skipped < 500000) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", (unsigned long long)differences); return differences != 0;
}
