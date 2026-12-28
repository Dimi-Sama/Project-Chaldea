#include "indexed_diagnostic.h"
#include <stdio.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { \
    fprintf(stderr, "indexed diagnostic check %u line %d: %s\n", checks, __LINE__, #x); \
    return 1; } } while (0)
typedef struct {
    uint8_t counts[400], indices[800], bases[400];
    uint64_t addresses[3];
    uint32_t logical_lengths[3];
    uint32_t probes, reads, fault, partial_read, out_of_bounds, premature_read, max_read, dispatches;
    fgo_status probe_error;
} mock;

static void put32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8 * i));
}
static void put64(uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (8 * i));
}
static fgo_status probe(void *user, uint64_t address, uint32_t bytes,
                        fgo_indexed_diagnostic_span *out) {
    mock *m = user;
    unsigned index = m->probes++;
    if (index >= 3 || address != m->addresses[index] || bytes != m->logical_lengths[index]) {
        m->out_of_bounds = 1;
        return FGO_INVALID;
    }
    *out = (fgo_indexed_diagnostic_span){0};
    out->address = address;
    out->contiguous_bytes = bytes;
    out->region_base = address & ~UINT64_C(0xfff);
    out->region_bytes = 4096;
    out->allocation_base = out->region_base;
    out->mapped = out->readable = 1;
    out->page_size = 4096;
    out->protect = 4;
    out->region_class = FGO_INDEXED_REGION_UNKNOWN;
    if (index == 1) {
        if (m->probe_error != FGO_OK) return m->probe_error;
        switch (m->fault) {
        case 1: out->readable = 0; break;
        case 2: out->contiguous_bytes = bytes - 1; break;
        case 3: out->address = address + 1; break;
        case 4: out->region_base = address + 1; break;
        case 5: out->region_bytes = 0; break;
        case 6: out->page_size = 0; break;
        case 7: out->mapped = 2; break;
        case 8: out->region_class = 4; break;
        case 9: out->allocation_base = out->region_base + 1; break;
        case 10: out->contiguous_truncated = 2; break;
        case 11: out->region_base = UINT64_MAX - 100; out->region_bytes = 4096; break;
        case 12: out->contiguous_bytes = UINT64_MAX; break;
        case 13: out->contiguous_truncated = 1; break;
        case 14: out->region_bytes = 256; break;
        default: break;
        }
    }
    return FGO_OK;
}
static fgo_status read_bytes(void *user, uint64_t address, uint8_t *out, uint32_t bytes) {
    mock *m = user;
    ++m->reads;
    if (m->probes != 3) m->premature_read = 1;
    if (bytes > m->max_read) m->max_read = bytes;
    uint8_t *arrays[3] = {m->counts, m->indices, m->bases};
    static const uint32_t physical_lengths[3] = {400, 800, 400};
    for (unsigned i = 0; i < 3; ++i) {
        if (address >= m->addresses[i] && address - m->addresses[i] < m->logical_lengths[i]) {
            uint64_t offset = address - m->addresses[i];
            if (!bytes || bytes > 16 || bytes > m->logical_lengths[i] - offset ||
                offset >= physical_lengths[i] || bytes > physical_lengths[i] - offset) break;
            if (m->partial_read && m->reads == m->partial_read) {
                memcpy(out, arrays[i] + offset, bytes / 2);
                return FGO_IO_ERROR;
            }
            memcpy(out, arrays[i] + offset, bytes);
            return FGO_OK;
        }
    }
    m->out_of_bounds = 1;
    return FGO_INVALID;
}
static void seed(mock *m) {
    memset(m, 0, sizeof *m);
    m->addresses[0] = 0x1000;
    m->addresses[1] = 0x2000;
    m->addresses[2] = 0x3000;
    m->logical_lengths[0] = 400;
    m->logical_lengths[1] = 800;
    m->logical_lengths[2] = 400;
    for (unsigned i = 0; i < 100; ++i) {
        put32(m->counts + i * 4, i + 1);
        put64(m->indices + i * 8, UINT64_C(0xfedcba9800000000) + i * 0x1234);
        put32(m->bases + i * 4, UINT32_MAX - i);
    }
    put32(m->counts + 99 * 4, UINT32_C(0x80000000));
}

int main(void) {
    mock m;
    seed(&m);
    const uint8_t *source_arrays[3] = {m.counts, m.indices, m.bases};
    uint8_t unchanged[1600];
    memcpy(unchanged, m.counts, 400);
    memcpy(unchanged + 400, m.indices, 800);
    memcpy(unchanged + 1200, m.bases, 400);
    fgo_indexed_diagnostic_request request = {3, 4, 0x1403, 100, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE};
    const fgo_indexed_diagnostic_request request_before = request;
    fgo_indexed_diagnostic_callbacks callbacks = {&m, probe, read_bytes};
    fgo_indexed_diagnostic result;
    /* A diagnostic capture does not change the original live wrapper guard. */
    const uint32_t unchanged_live_snapshot_limit = 64;
    CHECK(request.batch_count > unchanged_live_snapshot_limit);
    CHECK(fgo_indexed_diagnostic_capture(&request, &callbacks, &result) == FGO_OK);
    CHECK(result.capture_status == FGO_OK && result.blocked_outcome == FGO_UNAVAILABLE);
    CHECK(result.probe_calls == 3 && result.read_calls == 100 && m.probes == 3 && m.reads == 100);
    CHECK(!m.dispatches && !m.premature_read && !m.out_of_bounds && m.max_read == 16);
    CHECK(!memcmp(&request, &request_before, sizeof request));
    CHECK(!memcmp(m.counts, unchanged, 400));
    CHECK(!memcmp(m.indices, unchanged + 400, 800));
    CHECK(!memcmp(m.bases, unchanged + 1200, 400));
    CHECK(!memcmp(result.count_raw, source_arrays[0], 400));
    CHECK(!memcmp(result.indices_raw, source_arrays[1], 800));
    CHECK(!memcmp(result.base_raw, source_arrays[2], 400));
    for (unsigned i = 0; i < 100; ++i) {
        CHECK(result.count_i32[i] == (i == 99 ? INT32_MIN : (int32_t)(i + 1)));
        CHECK(result.indices_u64[i] == UINT64_C(0xfedcba9800000000) + i * 0x1234);
        CHECK(result.base_i32[i] == -1 - (int32_t)i);
    }
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(result.arrays[i].probe_status == FGO_OK && result.arrays[i].span_status == FGO_OK && result.arrays[i].read_status == FGO_OK);
        CHECK(result.arrays[i].bytes_read == (i == 1 ? 800u : 400u));
        CHECK(result.arrays[i].element_bytes == (i == 1 ? 8u : 4u) && result.arrays[i].aligned);
        CHECK(result.arrays[i].span.region_class == FGO_INDEXED_REGION_UNKNOWN);
    }

    /* Actual calls can exceed the unchanged live limit without being exactly100.
       The probe/read mock exposes only the selected logical prefix, so reading
       beyond96 (or65) fails even though the owned backing array is larger. */
    static const uint32_t actual_counts[] = {65, 96, 101, INT32_MAX};
    static const uint32_t widths[3] = {4, 8, 4};
    for (unsigned trial = 0; trial < sizeof actual_counts / sizeof actual_counts[0]; ++trial) {
        seed(&m);
        fgo_indexed_diagnostic_request actual = request;
        actual.batch_count = actual_counts[trial];
        actual.blocked_outcome = FGO_DRIVER_ERROR;
        const fgo_indexed_diagnostic_request actual_before = actual;
        uint32_t entries = actual.batch_count < 100 ? actual.batch_count : 100;
        uint32_t expected_reads = 0;
        for (unsigned i = 0; i < 3; ++i) {
            m.logical_lengths[i] = entries * widths[i];
            expected_reads += (m.logical_lengths[i] + 15) / 16;
        }
        CHECK(fgo_indexed_diagnostic_capture(&actual, &callbacks, &result) == FGO_OK);
        CHECK(result.capture_status == FGO_OK && result.blocked_outcome == FGO_DRIVER_ERROR);
        CHECK(result.probe_calls == 3 && result.read_calls == expected_reads && m.reads == expected_reads);
        CHECK(!m.out_of_bounds && !m.premature_read && !m.dispatches && m.max_read <= 16);
        CHECK(!memcmp(&actual, &actual_before, sizeof actual));
        CHECK(!memcmp(m.counts, unchanged, 400) && !memcmp(m.indices, unchanged + 400, 800) && !memcmp(m.bases, unchanged + 1200, 400));
        for (unsigned i = 0; i < 3; ++i) {
            CHECK(result.arrays[i].required_bytes == m.logical_lengths[i]);
            CHECK(result.arrays[i].bytes_read == m.logical_lengths[i]);
            CHECK(result.arrays[i].read_status == FGO_OK);
        }
        for (unsigned i = 0; i < 100; ++i) {
            if (i < entries) {
                CHECK(result.count_i32[i] == (i == 99 ? INT32_MIN : (int32_t)(i + 1)));
                CHECK(result.indices_u64[i] == UINT64_C(0xfedcba9800000000) + i * 0x1234);
                CHECK(result.base_i32[i] == -1 - (int32_t)i);
            } else {
                CHECK(result.count_i32[i] == 0);
                CHECK(result.indices_u64[i] == 0);
                CHECK(result.base_i32[i] == 0);
            }
        }
        CHECK(!memcmp(result.count_raw, m.counts, entries * 4));
        CHECK(!memcmp(result.indices_raw, m.indices, entries * 8));
        CHECK(!memcmp(result.base_raw, m.bases, entries * 4));
        for (unsigned i = entries * 4; i < 400; ++i) {
            CHECK(result.count_raw[i] == 0);
            CHECK(result.base_raw[i] == 0);
        }
        for (unsigned i = entries * 8; i < 800; ++i) CHECK(result.indices_raw[i] == 0);
    }
    seed(&m);

    CHECK(fgo_indexed_diagnostic_capture(NULL, &callbacks, &result) == FGO_INVALID);
    CHECK(fgo_indexed_diagnostic_capture(&request, &callbacks, NULL) == FGO_INVALID);
    CHECK(fgo_indexed_diagnostic_capture(&request, NULL, &result) == FGO_INVALID);
    CHECK(!result.probe_calls && !result.read_calls && result.blocked_outcome == FGO_UNAVAILABLE);
    fgo_indexed_diagnostic_callbacks bad_callbacks = callbacks;
    bad_callbacks.probe = NULL;
    CHECK(fgo_indexed_diagnostic_capture(&request, &bad_callbacks, &result) == FGO_INVALID);
    bad_callbacks = callbacks;
    bad_callbacks.read = NULL;
    CHECK(fgo_indexed_diagnostic_capture(&request, &bad_callbacks, &result) == FGO_INVALID);

    const fgo_indexed_diagnostic_request unsupported[] = {
        {1, 4, 0x1403, 100, {0x1000, 0x2000, 0x3000}, FGO_DRIVER_ERROR},
        {2, 4, 0x1403, 100, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {0, 4, 0x1403, 100, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {3, 3, 0x1403, 100, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {3, 4, 0x1405, 100, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {3, 4, 0x1403, 64, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {3, 4, 0x1403, 0, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {3, 4, 0x1403, 63, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {3, 4, 0x1403, (uint32_t)INT32_MAX + 1, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE},
        {3, 4, 0x1403, UINT32_MAX, {0x1000, 0x2000, 0x3000}, FGO_UNAVAILABLE}
    };
    for (unsigned i = 0; i < sizeof unsupported / sizeof unsupported[0]; ++i) {
        seed(&m);
        CHECK(fgo_indexed_diagnostic_capture(&unsupported[i], &callbacks, &result) == FGO_UNAVAILABLE);
        CHECK(!m.probes && !m.reads && !m.dispatches);
        CHECK(result.capture_status == FGO_UNAVAILABLE && result.blocked_outcome == unsupported[i].blocked_outcome);
    }

    for (unsigned field = 0; field < 3; ++field) {
        seed(&m);
        fgo_indexed_diagnostic_request malformed = request;
        malformed.arrays[field] = 0;
        CHECK(fgo_indexed_diagnostic_capture(&malformed, &callbacks, &result) == FGO_INVALID);
        CHECK(!m.probes && !m.reads);
        for(unsigned i=0;i<3;++i)CHECK(result.arrays[i].span.address==malformed.arrays[i]);
        malformed.arrays[field] = UINT64_MAX - 100;
        CHECK(fgo_indexed_diagnostic_capture(&malformed, &callbacks, &result) == FGO_INVALID);
        CHECK(!m.probes && !m.reads);
        for(unsigned i=0;i<3;++i)CHECK(result.arrays[i].span.address==malformed.arrays[i]);
    }
    for (unsigned fault = 1; fault <= 12; ++fault) {
        seed(&m);
        m.fault = fault;
        CHECK(fgo_indexed_diagnostic_capture(&request, &callbacks, &result) == (fault == 1 ? FGO_UNAVAILABLE : FGO_INVALID));
        CHECK(m.probes == 3 && !m.reads && !m.dispatches && !m.out_of_bounds);
        CHECK(result.arrays[1].probe_status == FGO_OK && result.arrays[1].span_status != FGO_OK && !result.arrays[1].bytes_read);
        CHECK(result.blocked_outcome == FGO_UNAVAILABLE);
    }
    seed(&m);
    m.probe_error = FGO_IO_ERROR;
    CHECK(fgo_indexed_diagnostic_capture(&request, &callbacks, &result) == FGO_IO_ERROR);
    CHECK(result.arrays[1].probe_status == FGO_IO_ERROR && !m.reads);

    /* Alignment is diagnostic metadata: byte reads safely handle unaligned data.
       A bounded contiguous prefix can suffice without claiming a maximal span. */
    seed(&m);
    m.fault = 13;
    fgo_indexed_diagnostic_request unaligned = request;
    for (unsigned i = 0; i < 3; ++i) ++m.addresses[i], ++unaligned.arrays[i];
    CHECK(fgo_indexed_diagnostic_capture(&unaligned, &callbacks, &result) == FGO_OK);
    CHECK(!result.arrays[0].aligned && !result.arrays[1].aligned && !result.arrays[2].aligned);
    CHECK(result.arrays[1].span.contiguous_truncated == 1 && !m.out_of_bounds);
    CHECK(result.count_i32[99] == INT32_MIN && result.base_i32[99] == -100);
    seed(&m);
    m.fault = 14;
    CHECK(fgo_indexed_diagnostic_capture(&request, &callbacks, &result) == FGO_OK);
    CHECK(result.arrays[1].span.region_bytes < result.arrays[1].required_bytes);
    CHECK(result.arrays[1].span.contiguous_bytes >= result.arrays[1].required_bytes);

    /* Fail a partial second-array chunk: discard even bytes the failing callback
       copied, keep completed bytes explicitly counted, decode no partial set. */
    seed(&m);
    m.partial_read = 27;
    CHECK(fgo_indexed_diagnostic_capture(&request, &callbacks, &result) == FGO_IO_ERROR);
    CHECK(result.capture_status == FGO_IO_ERROR && result.blocked_outcome == FGO_UNAVAILABLE);
    CHECK(result.arrays[0].bytes_read == 400 && result.arrays[1].bytes_read == 16 && !result.arrays[2].bytes_read);
    CHECK(result.arrays[1].read_status == FGO_IO_ERROR && result.read_calls == 27 && !m.out_of_bounds);
    for (unsigned i = 16; i < 800; ++i) CHECK(result.indices_raw[i] == 0);
    for (unsigned i = 0; i < 100; ++i) CHECK(result.indices_u64[i] == 0);
    CHECK(!memcmp(m.counts, unchanged, 400) && !memcmp(m.indices, unchanged + 400, 800) && !memcmp(m.bases, unchanged + 1200, 400));
    CHECK(!m.dispatches && unchanged_live_snapshot_limit == 64);
    printf("PASS indexed diagnostic: %u checks; read-only65/96/100 prefixes, full-span probes, LE decoding and original blocked outcome retained\n", checks);
    return 0;
}
