#ifndef FGO_BOOT_RENDERER_BRIDGE_H
#define FGO_BOOT_RENDERER_BRIDGE_H
#include "boot_display.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_BOOT_RENDERER_BRIDGE_VERSION=1, FGO_BOOT_RENDERER_STATE_BYTES=0x7ac };
typedef struct {
    uint32_t version,width,height,filter_minmax_supported;
    uint32_t measured_surface,owned_device,guest_window_callbacks;
} fgo_boot_renderer_surface;
typedef struct {
    uint32_t version,guest_state_bytes_reset,owned_frame_begun;
    uint32_t legacy_gl_calls_emulated,guest_draws_executed;
} fgo_boot_renderer_reset_result;
/* RR01/RR02 binding receipt for the actual existing surface. No native handles
   escape this API. Unsupported min/max filtering is the proven uint32 false.
   This does not register/deliver a guest WndProc or advertise a GL profile. */
fgo_status fgo_boot_renderer_prepare(fgo_boot_display *,uint32_t width,uint32_t height,fgo_boot_renderer_surface *);
/* Exact final memory projection of c16b40, excluding its stack/register state.
   Byte span remains opaque. Padding and bytes beyond 0x7ac stay unchanged.
   Derived from boot/pool/chunk_0101.c f_c16b40, labels c12c37..c13161;
   no generated original code is included. No C++ object ABI is invented. */
fgo_status fgo_boot_renderer_reset_bytes(void *writable_state,uint64_t bytes);
/* Applies that projection after a real owned frame/pass begin succeeds.
   Pending frame must be cancelled if a later requirement is unsupported.
   Native GL/NV calls are NOT emulated; empty bindings/default logical state are
   represented by the owned renderer's per-draw contract. Does not draw/submit.
   This is a semantic replacement, not execution of translated c16b40. */
fgo_status fgo_boot_renderer_reset(fgo_boot_display *,void *writable_state,uint64_t bytes,fgo_boot_renderer_reset_result *);
#ifdef __cplusplus
}
#endif
#endif
