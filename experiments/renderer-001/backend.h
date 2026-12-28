#ifndef FGO_BACKEND_H
#define FGO_BACKEND_H
#include "renderer.h"
typedef struct {
    fgo_status (*buffer)(void *, uint32_t, const void *, uint64_t, fgo_resource *);
    fgo_status (*texture)(void *, const fgo_image *, fgo_resource *);
    fgo_status (*shader)(void *, uint32_t, fgo_resource *);
    fgo_status (*draw)(void *, fgo_resource, fgo_resource, fgo_resource, fgo_resource, uint32_t);
    fgo_status (*synchronize)(void *);
    fgo_status (*present)(void *, uint8_t *, uint64_t);
    void (*destroy)(void *);
} fgo_backend_ops;
fgo_status fgo_gl_create(uint32_t, uint32_t, fgo_diagnostics, void **, fgo_backend_ops *);
fgo_status fgo_vk_create(uint32_t, uint32_t, fgo_diagnostics, void **, fgo_backend_ops *);
#endif
