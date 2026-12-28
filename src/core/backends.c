/* The renderers this program was built with, for fgo_device_create (graphics.c, or src/runtime-rs/src/graphics). */
#include "backend.h"
fgo_status fgo_backend_create(uint32_t kind, const fgo_device_desc *desc, void **backend, fgo_semantic_ops *ops) {
    (void)desc; (void)backend; (void)ops; /* also builds without any renderer */
    switch (kind) {
#ifdef FGO_HAS_GL2
    case 1: return fgo_gl2_create(desc, backend, ops);
#endif
#ifdef FGO_HAS_VK2
    case 2: return fgo_vk2_create(desc, backend, ops);
#endif
#ifdef FGO_HAS_VK3
    case 3: return fgo_vk3_create(desc, backend, ops);
#endif
    default: return FGO_UNAVAILABLE;
    }
}
