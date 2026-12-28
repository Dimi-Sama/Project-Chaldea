#ifndef FGO_FORMATS_H
#define FGO_FORMATS_H
#include "graphics.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal evidence bridge only. Renderer descriptors take portable enums;
   the original table IDs have meaning only within the selected table. */
enum { FGO_OBS_TEXTURE=1, FGO_OBS_VERTEX=2, FGO_OBS_INDEX=3 };
enum { FGO_OBS_UNORM=1, FGO_OBS_FLOAT, FGO_OBS_SINT, FGO_OBS_UINT,
       FGO_OBS_SRGB, FGO_OBS_DEPTH, FGO_OBS_DEPTH_STENCIL,
       FGO_OBS_INTEGER_TO_FLOAT, FGO_OBS_SNORM };
typedef struct {
    const char *name;
    uint32_t category, components, component_bits;
    uint32_t block_width, block_height, bytes_per_block;
    uint32_t portable_format; /* 0: recorded but not mapped */
} fgo_observed_format;
uint32_t fgo_observed_format_count(uint32_t table);
const fgo_observed_format *fgo_observed_format_info(uint32_t table,uint32_t id);
/* Failed/unsupported mapping leaves *portable unchanged. Mapping is semantic
   metadata, not proof that a backend/device implements or accepts a format. */
fgo_status fgo_map_observed_format(uint32_t table,uint32_t id,uint32_t *portable);
#ifdef __cplusplus
}
#endif
#endif
