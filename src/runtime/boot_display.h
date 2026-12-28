#ifndef FGO_BOOT_DISPLAY_H
#define FGO_BOOT_DISPLAY_H
#include "runtime.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_boot_display fgo_boot_display;
enum { FGO_BOOT_DISPLAY_VERSION=1, FGO_BOOT_DISPLAY_WINDOWED=1,
       FGO_BOOT_DISPLAY_EXCLUSIVE=2 };
typedef struct {
    uint32_t version;
    fgo_runtime *runtime; /* Borrowed through display destruction. */
    uint32_t client_width,client_height,mode; /* selected original guest drawable dimensions */
} fgo_boot_display_desc;
typedef struct {
    uint32_t version,backend,rgba8_unorm,triangle_indices_u16,max_instances;
    uint32_t explicit_buffer_ranges,frame_fences,owned_shader_pipeline;
    uint32_t legacy_gl_extension_namespace,compatibility_profile,robust_access;
    uint32_t guest_window_callbacks;
} fgo_boot_render_capabilities;
typedef struct {
    uint64_t semantic_frames,semantic_draws,pumps,unsupported_legacy_queries,cancelled_frames;
    uint32_t measured_client_width,measured_client_height;
} fgo_boot_display_stats;
/* Binds the runtime's ACTUAL measured presentation surface; does not return an
   opaque-success window token or create a fake graphics context. The runtime
   must already render at the requested original mode. A backend with real
   scaled presentation may show that target in different measured client pixels;
   info/snapshot retain those actual pixels rather than reporting the render size.
   Only windowed mode is implemented; exclusive mode is explicitly unavailable.
   No original Win32/WGL or guest procedure/message layout is exposed. */
fgo_status fgo_boot_display_create(const fgo_boot_display_desc *,fgo_boot_display **);
fgo_status fgo_boot_display_info(fgo_boot_display *,fgo_surface_info *);
fgo_status fgo_boot_display_pump(fgo_boot_display *,fgo_surface_info *);
fgo_status fgo_boot_display_capabilities(fgo_boot_display *,fgo_boot_render_capabilities *);
/* Direct semantic boundary. The owned target is RGBA8 with the renderer's
   existing depth attachment. Draw layouts are already-owned fgo_draw contracts,
   not original GL command arguments or unproven engine structures. */
fgo_status fgo_boot_display_begin(fgo_boot_display *,const float clear_rgba[4],float clear_depth);
fgo_status fgo_boot_display_draw(fgo_boot_display *,const fgo_draw *);
fgo_status fgo_boot_display_end(fgo_boot_display *);
/* Discards only an unsubmitted owned frame. Does not present or claim scene
   progress; failed/possibly partial native submission remains a hard error. */
fgo_status fgo_boot_display_cancel(fgo_boot_display *);
fgo_status fgo_boot_display_drain(fgo_boot_display *);
fgo_status fgo_boot_display_device(fgo_boot_display *,fgo_device **borrowed);
/* First reached C11 query: glGetIntegerv(GL_NUM_EXTENSIONS=0x821d).
   Renderer-002 has no implemented guest GL extension namespace. Query fails
   UNAVAILABLE and leaves output unchanged. No fake zero count, native vendor
   capability exposure, NVIDIA advertisement or 281 speculative shims. */
fgo_status fgo_boot_display_gl_integer(fgo_boot_display *,uint32_t pname,int32_t *);
fgo_status fgo_boot_display_gl_extension(fgo_boot_display *,uint32_t index,const char **);
fgo_status fgo_boot_display_snapshot(fgo_boot_display *,fgo_boot_display_stats *);
/* Drains and releases only this display's owned target; runtime/device stay
   borrowed. Failed destruction retains the owner context for explicit retry. */
fgo_status fgo_boot_display_destroy(fgo_boot_display *);
#ifdef __cplusplus
}
#endif
#endif
