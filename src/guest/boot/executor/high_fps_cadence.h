/* High-FPS / High-Refresh Cadence Architecture for FGO Arcade Portable.
   Maintains strict 60 Hz simulation/control while presenting at 90/120/180 Hz
   with native camera interpolation, safe task filtering, and rational deadline pacing. */
#ifndef FGO_BOOT_HIGH_FPS_CADENCE_H
#define FGO_BOOT_HIGH_FPS_CADENCE_H

#include "guest_cadence.h"
#ifndef FGO_RUST_GUEST
#include "guest_cadence.inc"
#endif

/* The plan of each pass and the camera between steps are in Rust (guest_cadence.h); here: the clock, the wait, the game. */
static fgo_cadence high_fps_cadence;
static HANDLE high_fps_wait_timer;

static void high_fps_cadence_init() {
    const char *env = getenv("FGO_HIGH_FPS");
    if (!env || !*env) env = getenv("FGO_TARGET_FPS");
    if (!env || !*env) return;

    unsigned hz = (unsigned)strtoul(env, nullptr, 10);
    LARGE_INTEGER qpc, freq;
    QueryPerformanceCounter(&qpc);
    QueryPerformanceFrequency(&freq);
    if (!fgo_cadence_start(&high_fps_cadence, hz, freq.QuadPart, qpc.QuadPart)) return;
    high_fps_wait_timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* high resolution */, TIMER_ALL_ACCESS);
    if (!high_fps_wait_timer)
        high_fps_wait_timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    // The camera between two steps: guest_camera.h, made right after this.
    blogf("portable.high_fps: enabled high-refresh cadence %u Hz (sim=60 Hz, render up to %u Hz); camera seam on", hz, hz);
}

/* Called exactly once per original main-loop pass, on entry of the control call 0x279f50 from RVA 279774 (lift_enter_boot);
   lift_boot_semantic_override only reads current_pass. Waits for the next due axis, then plans the pass. */
static void high_fps_wait_for_deadline() {
    if (!high_fps_cadence.enabled) return;
    LARGE_INTEGER now, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);

    uint32_t next;
    while ((next = fgo_cadence_poll(&high_fps_cadence, (uint64_t)now.QuadPart)) == FGO_CADENCE_WAIT) {
        const uint64_t deadline = high_fps_cadence.current_due.next_deadline;
        const uint64_t us = (deadline - (uint64_t)now.QuadPart) * 1000000ULL / (uint64_t)freq.QuadPart;
        if (us > 1200 && high_fps_wait_timer) {
            LARGE_INTEGER wait;
            wait.QuadPart = -((LONGLONG)(us - 700)) * 10;
            SetWaitableTimer(high_fps_wait_timer, &wait, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(high_fps_wait_timer, 100);
        }
        do {
            YieldProcessor();
            QueryPerformanceCounter(&now);
        } while ((uint64_t)now.QuadPart < deadline);
    }
    if (next == FGO_CADENCE_STOPPED) // QPC went backwards or out of range: the original 60 Hz pass and pacer from here on.
        blogf("portable.high_fps: deadline clock invalid after %llu passes; back to the original 60 Hz pacing",
              (unsigned long long)high_fps_cadence.passes_planned);
    else if (next == FGO_CADENCE_FIRST)
        blogf("portable.high_fps: first main-loop pass runs control although only render was due (no render precedes the first control)");
}

static bool high_fps_should_skip_post_display_task(u64 target) {
    return fgo_cadence_skips(&high_fps_cadence, target - GUEST_IMAGE_BASE) != 0;
}

#endif
