#ifndef FGO_DISPLAY_MODE_H
#define FGO_DISPLAY_MODE_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { const char *name; uint32_t width,height; } fgo_render_mode;
/* The original's 16:9 modes (table 15/16/17 and 12: hdtv720, hdtv1080, wqhd, wxga3), its 16:10-class modes (wxga,
   wuxga) and uhd (3840x2160, the wqhd entry resized: whole_boot.cpp portable_display_mode_apply). Auto retains 1080p on
   large displays, and selects the original 720p mode when either physical dimension is smaller. */
fgo_status fgo_render_mode_select(const char *request,uint32_t display_width,uint32_t display_height,fgo_render_mode *);
/* Main-thread SDL desktop probe, in physical pixels. No display mode is changed. */
fgo_status fgo_display_pixels(uint32_t *width,uint32_t *height);
#ifdef __cplusplus
}
#endif
#endif
