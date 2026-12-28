#ifndef FGO_GUEST_BOUNDARY_H
#define FGO_GUEST_BOUNDARY_H
#include "runtime.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Integration concepts only: caller-owned bytes, no PE loader/guest register ABI. */
typedef struct { uint8_t *bytes; uint64_t byte_count; uint32_t writable; } fgo_guest_memory;
typedef struct { fgo_runtime *runtime; fgo_guest_memory data; void *translated_user; } fgo_guest_context;
/* Bounded access to an OWNED byte image, not process memory or guest VA translation. */
fgo_status fgo_guest_span(const fgo_guest_memory *, uint64_t offset, uint64_t bytes, uint32_t write, uint8_t **out);
#ifdef __cplusplus
}
#endif
#endif
