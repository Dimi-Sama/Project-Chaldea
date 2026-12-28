/* The renderer-wide globals of the OpenGL executor (experiments/renderer-002/guest_gl.c) for a build that has no OpenGL
 * renderer (Linux: Vulkan only). The executor and the Vulkan renderer share them; they mean the same here:
 *   fgo_gl_capture_burst / _stride  validation captures of the next presents (honoured by the Vulkan renderer);
 *   fgo_frame_pacing                the runtime paces presents itself (the OpenGL swap-interval rule; no effect here);
 *   fgo_perf_*                      FGO_PERF counters of the OpenGL executor (stay zero: no OpenGL calls exist).
 * fgo_gl_gpu_timing reports the OpenGL timer queries; with no OpenGL renderer there are none (the Vulkan renderer's GPU
 * times are in vulkan-runtime.json). */
#include <stdint.h>
int fgo_perf_enabled;
int fgo_frame_pacing;
uint64_t fgo_perf_gl_thunk_ticks, fgo_perf_gl_calls, fgo_perf_gl_draws, fgo_perf_gl_present_ticks, fgo_perf_gl_swap_ticks, fgo_perf_gl_capture_ticks;
uint64_t fgo_perf_gl_lookup_ticks, fgo_perf_gl_error_ticks, fgo_perf_gl_stream_ticks, fgo_perf_gl_error_drains;
unsigned fgo_gl_capture_burst, fgo_gl_capture_stride;
void fgo_gl_gpu_timing(uint64_t *frames, uint64_t *skipped, uint64_t *over_16ms, double *latency_ms_sum, double *latency_ms_max, double *interval_ms_sum) {
    *frames = 0; *skipped = 0; *over_16ms = 0; *latency_ms_sum = 0; *latency_ms_max = 0; *interval_ms_sum = 0;
}
void fgo_perf_gl_dump(const char *path, double tick_ms, unsigned frames) { (void)path; (void)tick_ms; (void)frames; }
