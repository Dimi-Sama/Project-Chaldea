#ifndef FGO_RENDERER_H
#define FGO_RENDERER_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_renderer fgo_renderer;
typedef uint32_t fgo_resource;
enum { FGO_BACKEND_OPENGL = 1, FGO_BACKEND_VULKAN = 2 };
enum { FGO_BUFFER_VERTEX = 1, FGO_BUFFER_INDEX_U16 = 2 };
enum { FGO_SHADER_TEXTURED_RGBA = 1 };
/* Single owning thread, one renderer and one frame per process in experiment 001.
   Resource IDs are local to a renderer and live until destroy.
   Vertices are xy/uv floats; clip XY is [-1,1], +Y up; captured rows are top first.
   This deliberately small contract contains no guest ABI or driver handles. */
fgo_status fgo_renderer_create(uint32_t backend, uint32_t width, uint32_t height,
                               fgo_diagnostics diagnostics, fgo_renderer **out);
fgo_status fgo_renderer_buffer(fgo_renderer *, uint32_t usage, const void *, uint64_t bytes, fgo_resource *out);
fgo_status fgo_renderer_texture(fgo_renderer *, const fgo_image *, fgo_resource *out);
fgo_status fgo_renderer_shader(fgo_renderer *, uint32_t kind, fgo_resource *out);
fgo_status fgo_renderer_draw_indexed(fgo_renderer *, fgo_resource vertices, fgo_resource indices,
                                    fgo_resource texture, fgo_resource shader, uint32_t index_count);
fgo_status fgo_renderer_synchronize(fgo_renderer *);
/* Capture the rendered image before presentation; byte count must equal W*H*4. */
fgo_status fgo_renderer_present(fgo_renderer *, uint8_t *rgba, uint64_t bytes);
void fgo_renderer_destroy(fgo_renderer *);
#ifdef __cplusplus
}
#endif
#endif
