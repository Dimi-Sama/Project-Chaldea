#include "indexed_diagnostic.h"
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
static int range_end(uint64_t at, uint64_t bytes, uint64_t *end) {
    if (!at || !bytes || bytes > UINT64_MAX - at) return 0;
    *end = at + bytes;
    return 1;
}
static fgo_status span_validate(const fgo_indexed_diagnostic_span *span,
                                uint64_t at, uint32_t bytes) {
    uint64_t end, region_end;
    if (span->mapped > 1 || span->readable > 1 || span->contiguous_truncated > 1 ||
        span->region_class > FGO_INDEXED_REGION_HEAP || span->address != at)
        return FGO_INVALID;
    if (!span->mapped || !span->readable) return FGO_UNAVAILABLE;
    if (!range_end(at, bytes, &end) ||
        !range_end(span->region_base, span->region_bytes, &region_end) ||
        !span->page_size || !span->allocation_base ||
        span->allocation_base > span->region_base || span->region_base > at ||
        at >= region_end || span->contiguous_bytes < bytes ||
        span->contiguous_bytes > UINT64_MAX - at)
        return FGO_INVALID;
    return FGO_OK;
}

fgo_status fgo_indexed_diagnostic_capture(const fgo_indexed_diagnostic_request *request,
                                         const fgo_indexed_diagnostic_callbacks *callbacks,
                                         fgo_indexed_diagnostic *out) {
    if (!request || !out) return FGO_INVALID;
    fgo_indexed_diagnostic result = {0};
    result.blocked_outcome = request->blocked_outcome;
    result.capture_status = FGO_UNAVAILABLE;
    const uint32_t entries = request->batch_count < FGO_INDEXED_DIAGNOSTIC_ENTRIES ?
        request->batch_count : FGO_INDEXED_DIAGNOSTIC_ENTRIES;
    const uint32_t bytes[3] = {entries * 4, entries * 8, entries * 4};
    static const uint32_t widths[3] = {4, 8, 4};
    for (unsigned i = 0; i < 3; ++i) {
        result.arrays[i].span.address = request->arrays[i];
        result.arrays[i].required_bytes = bytes[i];
        result.arrays[i].element_bytes = widths[i];
        result.arrays[i].aligned = request->arrays[i] % widths[i] == 0;
        result.arrays[i].probe_status = FGO_UNAVAILABLE;
        result.arrays[i].span_status = FGO_UNAVAILABLE;
        result.arrays[i].read_status = FGO_UNAVAILABLE;
    }
    if (request->profile != 3 || request->mode != 4 || request->type != 0x1403 ||
        request->batch_count <= 64 || request->batch_count > INT32_MAX) {
        *out = result;
        return FGO_UNAVAILABLE;
    }
    if (!callbacks || !callbacks->probe || !callbacks->read) {
        result.capture_status = FGO_INVALID;
        *out = result;
        return FGO_INVALID;
    }
    /* Validate all arithmetic before invoking any callback. */
    for (unsigned i = 0; i < 3; ++i) {
        uint64_t end;
        if (!range_end(request->arrays[i], bytes[i], &end)) {
            result.capture_status = FGO_INVALID;
            *out = result;
            return FGO_INVALID;
        }
    }
    fgo_status failure = FGO_OK;
    for (unsigned i = 0; i < 3; ++i) {
        fgo_indexed_diagnostic_array *array = &result.arrays[i];
        ++result.probe_calls;
        array->probe_status = callbacks->probe(callbacks->user, request->arrays[i],
                                               bytes[i], &array->span);
        array->span_status = array->probe_status == FGO_OK ?
            span_validate(&array->span, request->arrays[i], bytes[i]) : array->probe_status;
        if (failure == FGO_OK && array->span_status != FGO_OK) failure = array->span_status;
    }
    if (failure != FGO_OK) {
        result.capture_status = failure;
        *out = result;
        return failure;
    }
    uint8_t *raw[3] = {result.count_raw, result.indices_raw, result.base_raw};
    for (unsigned i = 0; i < 3; ++i) {
        fgo_indexed_diagnostic_array *array = &result.arrays[i];
        for (uint32_t offset = 0; offset < bytes[i]; offset += FGO_INDEXED_DIAGNOSTIC_MAX_READ) {
            uint32_t chunk = bytes[i] - offset;
            if (chunk > FGO_INDEXED_DIAGNOSTIC_MAX_READ) chunk = FGO_INDEXED_DIAGNOSTIC_MAX_READ;
            uint8_t copied[FGO_INDEXED_DIAGNOSTIC_MAX_READ] = {0};
            ++result.read_calls;
            array->read_status = callbacks->read(callbacks->user, request->arrays[i] + offset,
                                                 copied, chunk);
            if (array->read_status != FGO_OK) {
                result.capture_status = array->read_status;
                *out = result;
                return array->read_status;
            }
            memcpy(raw[i] + offset, copied, chunk);
            array->bytes_read += chunk;
        }
    }
    for (unsigned i = 0; i < entries; ++i) {
        result.count_i32[i] = little_i32(result.count_raw + i * 4);
        result.indices_u64[i] = little_u64(result.indices_raw + i * 8);
        result.base_i32[i] = little_i32(result.base_raw + i * 4);
    }
    result.capture_status = FGO_OK;
    *out = result;
    return FGO_OK;
}
