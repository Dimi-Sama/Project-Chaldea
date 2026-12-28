#include "indexed_snapshot.h"
#include <string.h>

static uint32_t little_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int32_t little_i32(const uint8_t *p) {
    uint32_t value = little_u32(p);
    /* Avoid implementation-defined conversion of values above INT32_MAX. */
    return value <= INT32_MAX ? (int32_t)value : -1 - (int32_t)(UINT32_MAX - value);
}
static uint64_t little_u64(const uint8_t *p) {
    return (uint64_t)little_u32(p) | ((uint64_t)little_u32(p + 4) << 32);
}
static int checked_mul(uint64_t a, uint64_t b, uint64_t *out) {
    if (a && b > UINT64_MAX / a) return 0;
    *out = a * b;
    return 1;
}
/* at..at+bytes lies inside base..base+size. No end address is formed. */
static int inside(uint64_t at, uint64_t bytes, uint64_t base, uint64_t size) {
    return at >= base && bytes <= size && at - base <= size - bytes;
}
static fgo_status refuse(fgo_indexed_snapshot *out, uint32_t reason, uint32_t array,
                         uint32_t entry) {
    memset(out->count, 0, sizeof out->count);
    memset(out->indices, 0, sizeof out->indices);
    memset(out->basevertex, 0, sizeof out->basevertex);
    out->total_indices = 0;
    out->reason = reason;
    out->array = array;
    out->entry = entry;
    out->status = reason == FGO_INDEXED_MODE_TYPE ? FGO_UNAVAILABLE : FGO_INVALID;
    return out->status;
}

fgo_status fgo_indexed_snapshot_take(const fgo_indexed_snapshot_request *request,
                                     const fgo_indexed_diagnostic_callbacks *callbacks,
                                     fgo_indexed_snapshot *out) {
    static const uint64_t widths[3] = {4, 8, 4};
    if (!out) return FGO_INVALID;
    out->status = FGO_INVALID;
    out->reason = FGO_INDEXED_BAD_REQUEST;
    out->array = FGO_INDEXED_SNAPSHOT_NO_ARRAY;
    out->entry = 0;
    out->drawcount = 0;
    out->probe_calls = out->read_calls = 0;
    out->bytes_read = out->total_indices = 0;
    if (!request) return refuse(out, FGO_INDEXED_BAD_REQUEST, FGO_INDEXED_SNAPSHOT_NO_ARRAY, 0);

    /* 1. Only the combination the sprite producer emits is covered. */
    if (request->mode != FGO_INDEXED_SNAPSHOT_MODE || request->type != FGO_INDEXED_SNAPSHOT_TYPE)
        return refuse(out, FGO_INDEXED_MODE_TYPE, FGO_INDEXED_SNAPSHOT_NO_ARRAY, 0);

    /* 2. drawcount is the signed low half of the slot. */
    const uint32_t low = (uint32_t)(request->drawcount_slot & UINT32_MAX);
    if (low > FGO_INDEXED_SNAPSHOT_MAX) {
        out->drawcount = low <= INT32_MAX ? (int32_t)low : -1 - (int32_t)(UINT32_MAX - low);
        return refuse(out, FGO_INDEXED_DRAWCOUNT, FGO_INDEXED_SNAPSHOT_NO_ARRAY, 0);
    }
    const uint32_t n = low;
    out->drawcount = (int32_t)n;
    if (!n) {
        out->status = FGO_OK;
        out->reason = FGO_INDEXED_ACCEPTED;
        return FGO_OK;
    }
    if (!callbacks || !callbacks->probe || !callbacks->read ||
        (request->section_count && !request->sections))
        return refuse(out, FGO_INDEXED_BAD_REQUEST, FGO_INDEXED_SNAPSHOT_NO_ARRAY, 0);

    /* 3. Span sizes, computed only after the range check. */
    const uint64_t address[3] = {request->count, request->indices, request->basevertex};
    uint64_t bytes[3];
    for (unsigned i = 0; i < 3; ++i)
        if (!checked_mul(n, widths[i], &bytes[i]) || bytes[i] > UINT32_MAX)
            return refuse(out, FGO_INDEXED_SPAN_OVERFLOW, i, 0);

    /* 4. Addresses. */
    for (unsigned i = 0; i < 3; ++i) {
        if (!address[i]) return refuse(out, FGO_INDEXED_NULL_ARRAY, i, 0);
        if (address[i] % widths[i]) return refuse(out, FGO_INDEXED_UNALIGNED, i, 0);
        if (address[i] > UINT64_MAX - bytes[i])
            return refuse(out, FGO_INDEXED_ADDRESS_OVERFLOW, i, 0);
    }

    /* 5. Ownership. count[] and basevertex[] live in a caller frame of the
       calling guest thread; indices[] is immutable image data. */
    if (!request->stack_base || !request->stack_bytes ||
        request->stack_base > UINT64_MAX - request->stack_bytes ||
        !inside(request->callee_sp, 8, request->stack_base, request->stack_bytes))
        return refuse(out, FGO_INDEXED_STACK_DOMAIN, FGO_INDEXED_SNAPSHOT_NO_ARRAY, 0);
    for (unsigned i = 0; i < 3; i += 2) {
        if (!inside(address[i], bytes[i], request->stack_base, request->stack_bytes))
            return refuse(out, FGO_INDEXED_STACK_DOMAIN, i, 0);
        if (address[i] < request->callee_sp)
            return refuse(out, FGO_INDEXED_BELOW_STACK_POINTER, i, 0);
    }
    const fgo_indexed_snapshot_section *section = NULL;
    for (uint32_t i = 0; i < request->section_count && !section; ++i) {
        const fgo_indexed_snapshot_section *candidate = &request->sections[i];
        if (candidate->bytes && candidate->base <= UINT64_MAX - candidate->bytes &&
            inside(address[1], bytes[1], candidate->base, candidate->bytes))
            section = candidate;
    }
    if (!section)
        return refuse(out, FGO_INDEXED_IMAGE_DOMAIN, FGO_INDEXED_SNAPSHOT_INDICES, 0);
    if (section->writable)
        return refuse(out, FGO_INDEXED_WRITABLE_SECTION, FGO_INDEXED_SNAPSHOT_INDICES, 0);

    /* 6. Every span is readable for its full length before the first read. */
    for (unsigned i = 0; i < 3; ++i) {
        fgo_indexed_diagnostic_span span = {0};
        ++out->probe_calls;
        if (callbacks->probe(callbacks->user, address[i], (uint32_t)bytes[i], &span) != FGO_OK ||
            span.address != address[i] || span.mapped != 1 || span.readable != 1 ||
            span.contiguous_bytes < bytes[i])
            return refuse(out, FGO_INDEXED_UNREADABLE, i, 0);
    }

    /* One pass over each span. Guest memory is not read again after this. */
    for (unsigned i = 0; i < 3; ++i) {
        for (uint64_t offset = 0; offset < bytes[i]; offset += FGO_INDEXED_DIAGNOSTIC_MAX_READ) {
            uint64_t chunk = bytes[i] - offset;
            if (chunk > FGO_INDEXED_DIAGNOSTIC_MAX_READ) chunk = FGO_INDEXED_DIAGNOSTIC_MAX_READ;
            uint8_t copied[FGO_INDEXED_DIAGNOSTIC_MAX_READ] = {0};
            ++out->read_calls;
            if (callbacks->read(callbacks->user, address[i] + offset, copied, (uint32_t)chunk) != FGO_OK)
                return refuse(out, FGO_INDEXED_READ_FAILED, i, (uint32_t)(offset / widths[i]));
            const uint64_t first = offset / widths[i];
            for (uint64_t k = 0; k < chunk / widths[i]; ++k) {
                if (i == FGO_INDEXED_SNAPSHOT_COUNT) out->count[first + k] = little_i32(copied + 4 * k);
                else if (i == FGO_INDEXED_SNAPSHOT_INDICES) out->indices[first + k] = little_u64(copied + 8 * k);
                else out->basevertex[first + k] = little_i32(copied + 4 * k);
            }
            out->bytes_read += chunk;
        }
    }

    /* 7 and 8, on the copies. */
    uint64_t total = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (out->count[i] < 0) return refuse(out, FGO_INDEXED_NEGATIVE_COUNT, FGO_INDEXED_SNAPSHOT_COUNT, i);
        total += (uint64_t)out->count[i];
    }
    if (total > UINT32_MAX) return refuse(out, FGO_INDEXED_COUNT_SUM, FGO_INDEXED_SNAPSHOT_COUNT, 0);
    if (!request->element_range_known)
        return refuse(out, FGO_INDEXED_NO_ELEMENT_RANGE, FGO_INDEXED_SNAPSHOT_INDICES, 0);
    for (uint32_t i = 0; i < n; ++i) {
        const uint64_t offset = out->indices[i];
        const uint64_t needed = FGO_INDEXED_SNAPSHOT_INDEX_BYTES * (uint64_t)out->count[i];
        if (offset % FGO_INDEXED_SNAPSHOT_INDEX_BYTES)
            return refuse(out, FGO_INDEXED_ODD_OFFSET, FGO_INDEXED_SNAPSHOT_INDICES, i);
        if (offset > request->element_range_bytes || needed > request->element_range_bytes - offset)
            return refuse(out, FGO_INDEXED_ELEMENT_RANGE, FGO_INDEXED_SNAPSHOT_INDICES, i);
    }
    out->total_indices = total;
    out->status = FGO_OK;
    out->reason = FGO_INDEXED_ACCEPTED;
    return FGO_OK;
}
