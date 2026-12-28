#include "backend.h"
#include <stdlib.h>
struct fgo_renderer { void *backend; fgo_backend_ops ops; uint32_t width, height; };
fgo_status fgo_renderer_create(uint32_t kind, uint32_t w, uint32_t h, fgo_diagnostics log, fgo_renderer **out) {
    if (!out) return FGO_INVALID;
    *out = NULL;
    if (!w || !h || w > 4096 || h > 4096) return FGO_INVALID;
    fgo_renderer *r = calloc(1, sizeof(*r));
    if (!r) return FGO_UNAVAILABLE;
    fgo_status s = FGO_UNAVAILABLE;
#ifdef FGO_HAS_GL
    if (kind == FGO_BACKEND_OPENGL) s = fgo_gl_create(w, h, log, &r->backend, &r->ops);
#endif
#ifdef FGO_HAS_VK
    if (kind == FGO_BACKEND_VULKAN) s = fgo_vk_create(w, h, log, &r->backend, &r->ops);
#endif
    if (s) { free(r); return s; }
    r->width = w; r->height = h; *out = r; return FGO_OK;
}
fgo_status fgo_renderer_buffer(fgo_renderer *r, uint32_t usage, const void *data, uint64_t bytes, fgo_resource *out) {
    if (!r || !data || !out || !bytes || bytes > SIZE_MAX || (usage != FGO_BUFFER_VERTEX && usage != FGO_BUFFER_INDEX_U16)) return FGO_INVALID;
    return r->ops.buffer(r->backend, usage, data, bytes, out);
}
fgo_status fgo_renderer_texture(fgo_renderer *r, const fgo_image *image, fgo_resource *out) {
    if (!r || !out || fgo_validate_image(image)) return FGO_INVALID;
    return r->ops.texture(r->backend, image, out);
}
fgo_status fgo_renderer_shader(fgo_renderer *r, uint32_t kind, fgo_resource *out) {
    if (!r || !out || kind != FGO_SHADER_TEXTURED_RGBA) return FGO_INVALID;
    return r->ops.shader(r->backend, kind, out);
}
fgo_status fgo_renderer_draw_indexed(fgo_renderer *r, fgo_resource v, fgo_resource i, fgo_resource t, fgo_resource s, uint32_t count) {
    if (!r || !v || !i || !t || !s || !count) return FGO_INVALID;
    return r->ops.draw(r->backend, v, i, t, s, count);
}
fgo_status fgo_renderer_synchronize(fgo_renderer *r) { return r ? r->ops.synchronize(r->backend) : FGO_INVALID; }
fgo_status fgo_renderer_present(fgo_renderer *r, uint8_t *rgba, uint64_t bytes) {
    if (!r || !rgba || bytes != (uint64_t)r->width * r->height * 4) return FGO_INVALID;
    return r->ops.present(r->backend, rgba, bytes);
}
void fgo_renderer_destroy(fgo_renderer *r) { if (r) { r->ops.destroy(r->backend); free(r); } }
