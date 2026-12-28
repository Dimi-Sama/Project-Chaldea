#ifndef FGO_MOVIE_CONTRACT_H
#define FGO_MOVIE_CONTRACT_H
#include "graphics.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Contract only: no decoder, protected media or D3D/WGL adapter is implemented.
   A producer owns decoded storage until completion/release. A device-owner copy
   creates/updates an engine-owned RGBA8 texture; dimensions/format/colour-space
   and orientation must be explicitly supplied, not inferred from a native handle.
   CPU frames may be owned fixtures; future opaque imports are adapter-private. */
enum { FGO_MOVIE_ROWS_TOP_FIRST=1,FGO_MOVIE_COLOUR_LINEAR=1,FGO_MOVIE_COLOUR_SRGB=2 };
typedef struct {
    uint32_t width,height,format,row_order,colour_space;
    uint64_t row_pitch,byte_count,presentation_time_ns;
    const uint8_t *rgba;
    void (*release)(void *);void *producer;
} fgo_decoded_frame;
typedef struct { fgo_id engine_texture;uint32_t width,height,format;uint64_t generation; } fgo_movie_image;
typedef uint64_t fgo_movie_completion;
typedef struct {
    const fgo_decoded_frame *decoded;
    fgo_movie_image destination;
    uint32_t source_x,source_y,width,height;
} fgo_movie_copy_request;
typedef struct { fgo_movie_image engine_owned;fgo_movie_completion completion; } fgo_movie_copy_result;
typedef fgo_status (*fgo_movie_copy_boundary)(fgo_device *,const fgo_movie_copy_request *,fgo_movie_copy_result *);
/* Future copy/import boundary returns a completion token; producer storage may
   be released only after it signals. Consumers see only engine_texture.
   Full-frame first implementation uses source_x=source_y=0 and decoded width/height;
   allocation/recreation belongs to the device owner and the output is RGBA8.
   These types specify a future boundary; no decoder/copy implementation exists.
   No GL/D3D surface names, device pointers or WGL registrations enter this ABI. */
#ifdef __cplusplus
}
#endif
#endif
