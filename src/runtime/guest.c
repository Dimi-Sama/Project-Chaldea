#include "guest.h"
#include <stddef.h>
fgo_status fgo_guest_span(const fgo_guest_memory *m, uint64_t offset, uint64_t bytes, uint32_t write, uint8_t **out) {
    if (!m || !out || write>1 || m->writable>1 || (m->byte_count && !m->bytes) ||
        m->byte_count>SIZE_MAX || offset>m->byte_count || bytes>m->byte_count-offset || (write && !m->writable)) return FGO_INVALID;
    *out=m->bytes ? m->bytes+(size_t)offset : NULL; return FGO_OK;
}
