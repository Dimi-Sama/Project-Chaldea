#ifndef FGO_INDEXED_DIAGNOSTIC_H
#define FGO_INDEXED_DIAGNOSTIC_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    FGO_INDEXED_DIAGNOSTIC_ARRAYS = 3,
    FGO_INDEXED_DIAGNOSTIC_ENTRIES = 100,
    FGO_INDEXED_DIAGNOSTIC_MAX_READ = 16,
    FGO_INDEXED_REGION_UNKNOWN = 0,
    FGO_INDEXED_REGION_STACK = 1,
    FGO_INDEXED_REGION_STATIC = 2,
    /* Set only when the runtime can prove guest-heap allocation ownership. */
    FGO_INDEXED_REGION_HEAP = 3
};

typedef struct {
    uint64_t address, contiguous_bytes, region_base, region_bytes, allocation_base;
    uint32_t mapped, readable, page_size, protect, region_class;
    /* 1: contiguous_bytes is a verified bounded prefix, not a maximal span. */
    uint32_t contiguous_truncated;
} fgo_indexed_diagnostic_span;
/* Probe the complete requested range without reading it. Region metadata
   describes the first address; contiguous_bytes covers all verified readable
   regions. No guess about heap ownership belongs in this module. */
typedef fgo_status (*fgo_indexed_diagnostic_probe)(void *, uint64_t address,
                                                uint32_t required_bytes,
                                                fgo_indexed_diagnostic_span *);
/* FGO_OK means all requested bytes were copied. Partial reads return an error;
   every call is bounded to at most FGO_INDEXED_DIAGNOSTIC_MAX_READ bytes. */
typedef fgo_status (*fgo_indexed_diagnostic_read)(void *, uint64_t address,
                                               uint8_t *out, uint32_t bytes);
typedef struct {
    void *user;
    fgo_indexed_diagnostic_probe probe;
    fgo_indexed_diagnostic_read read;
} fgo_indexed_diagnostic_callbacks;

typedef struct {
    uint32_t profile, mode, type, batch_count;
    /* Count i32, guest index address u64, base vertex i32, in that order. */
    uint64_t arrays[FGO_INDEXED_DIAGNOSTIC_ARRAYS];
    fgo_status blocked_outcome;
} fgo_indexed_diagnostic_request;
typedef struct {
    fgo_indexed_diagnostic_span span;
    uint32_t required_bytes, element_bytes, aligned, bytes_read;
    fgo_status probe_status, span_status, read_status;
} fgo_indexed_diagnostic_array;
typedef struct {
    fgo_status blocked_outcome, capture_status;
    uint32_t probe_calls, read_calls;
    fgo_indexed_diagnostic_array arrays[FGO_INDEXED_DIAGNOSTIC_ARRAYS];
    uint8_t count_raw[400], indices_raw[800], base_raw[400];
    int32_t count_i32[FGO_INDEXED_DIAGNOSTIC_ENTRIES];
    uint64_t indices_u64[FGO_INDEXED_DIAGNOSTIC_ENTRIES];
    int32_t base_i32[FGO_INDEXED_DIAGNOSTIC_ENTRIES];
} fgo_indexed_diagnostic;

/* Read-only diagnostics for rejected profile3/mode4/type0x1403 calls. Capture
   min(actual positive drawcount,100) entries; never read beyond that count.
   This API
   has no write, renderer or dispatch callback. It does not alter the separate
   live snapshot contract (indexed_snapshot.h) or its blocked outcome. All source
   spans are validated before the first read. Output describes partial failure;
   only bytes_read counts completed chunks, and decoded arrays are populated
   only on complete capture success. Unsupported profiles issue no I/O. */
fgo_status fgo_indexed_diagnostic_capture(const fgo_indexed_diagnostic_request *,
                                         const fgo_indexed_diagnostic_callbacks *,
                                         fgo_indexed_diagnostic *out);
#ifdef __cplusplus
}
#endif
#endif
