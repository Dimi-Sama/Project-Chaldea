#include "indexed_snapshot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { \
    fprintf(stderr, "indexed snapshot check %u line %d: %s\n", checks, __LINE__, #x); \
    return 1; } } while (0)

/* Addresses of the captured PORTABLE call. */
#define STACK_BASE UINT64_C(0x16d79170000)
#define STACK_BYTES UINT64_C(0x100000)
#define CALLEE_SP UINT64_C(0x16d7926c9f8)
#define COUNT_AT UINT64_C(0x16d7926d270)
#define BASE_AT UINT64_C(0x16d7926ca70)
#define TABLE_AT UINT64_C(0x1414d86e0)
#define OTHER_STACK UINT64_C(0x16d7a000000)
#define HEAP_AT UINT64_C(0x22e00000000)
#define RANGE_BYTES UINT64_C(0xc000)
enum { MAX = FGO_INDEXED_SNAPSHOT_MAX, PAD = 64 };

/* .text, .rdata and .data of the image; only .data is writable. */
static const fgo_indexed_snapshot_section sections[] = {
    {UINT64_C(0x140001000), UINT64_C(0x12bf000), 0},
    {UINT64_C(0x1412c0000), UINT64_C(0x6bbe00), 0},
    {UINT64_C(0x14197c000), UINT64_C(0x5aa51c), 1}};

typedef struct {
    uint64_t address[3];
    uint32_t stored[3];              /* bytes of guest memory behind each address */
    uint32_t readable[3];            /* contiguous bytes the probe reports */
    uint8_t memory[3][8 * MAX + PAD], before[3][8 * MAX + PAD];
    uint16_t touched[3][8 * MAX + PAD];
    uint32_t probes, reads, max_read, out_of_bounds, fail_read, unmapped;
    uint64_t bytes;
    fgo_status probe_error;
} guest;

static void put32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8 * i));
}
static void put64(uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (8 * i));
}
static fgo_status probe(void *user, uint64_t address, uint32_t bytes,
                        fgo_indexed_diagnostic_span *out) {
    guest *g = user;
    ++g->probes;
    (void)bytes;
    for (unsigned i = 0; i < 3; ++i)
        if (address == g->address[i]) {
            if (g->probe_error != FGO_OK && i == 1) return g->probe_error;
            *out = (fgo_indexed_diagnostic_span){0};
            out->address = address;
            out->mapped = !(g->unmapped == i + 1);
            out->readable = out->mapped;
            out->contiguous_bytes = out->readable ? g->readable[i] : 0;
            out->page_size = 4096;
            return FGO_OK;
        }
    g->out_of_bounds = 1;
    return FGO_INVALID;
}
static fgo_status read(void *user, uint64_t address, uint8_t *out, uint32_t bytes) {
    guest *g = user;
    ++g->reads;
    if (bytes > g->max_read) g->max_read = bytes;
    if (g->fail_read && g->reads == g->fail_read) return FGO_IO_ERROR;
    for (unsigned i = 0; i < 3; ++i)
        if (address >= g->address[i] && bytes <= g->stored[i] &&
            address - g->address[i] <= g->stored[i] - bytes) {
            const uint64_t at = address - g->address[i];
            memcpy(out, g->memory[i] + at, bytes);
            for (uint32_t k = 0; k < bytes; ++k) ++g->touched[i][at + k];
            g->bytes += bytes;
            return FGO_OK;
        }
    g->out_of_bounds = 1;
    return FGO_IO_ERROR;
}

static int32_t count_of(uint32_t i) { return 6 * (int32_t)(1 + i % 3); }
static uint64_t offset_of(uint32_t i) { return 2 * (uint64_t)(i % 5); }
static int32_t base_of(uint32_t i) { return 480 + 4 * (int32_t)i; }

/* A well-formed call of n batches at the captured addresses. */
static void arrange(guest *g, fgo_indexed_snapshot_request *r, uint32_t n) {
    memset(g, 0, sizeof *g);
    g->address[0] = COUNT_AT; g->address[1] = TABLE_AT; g->address[2] = BASE_AT;
    for (unsigned a = 0; a < 3; ++a) {
        g->stored[a] = (a == 1 ? 8 : 4) * n;
        g->readable[a] = g->stored[a];
        memset(g->memory[a], 0xa5, sizeof g->memory[a]);
    }
    for (uint32_t i = 0; i < n; ++i) {
        put32(g->memory[0] + 4 * i, (uint32_t)count_of(i));
        put64(g->memory[1] + 8 * i, offset_of(i));
        put32(g->memory[2] + 4 * i, (uint32_t)base_of(i));
    }
    memcpy(g->before, g->memory, sizeof g->before);
    *r = (fgo_indexed_snapshot_request){0};
    r->mode = 4; r->type = 0x1403; r->drawcount_slot = n;
    r->count = COUNT_AT; r->indices = TABLE_AT; r->basevertex = BASE_AT;
    r->callee_sp = CALLEE_SP; r->stack_base = STACK_BASE; r->stack_bytes = STACK_BYTES;
    r->sections = sections; r->section_count = 3;
    r->element_range_known = 1; r->element_range_bytes = RANGE_BYTES;
}
static fgo_status take(guest *g, const fgo_indexed_snapshot_request *r, fgo_indexed_snapshot *s) {
    const fgo_indexed_diagnostic_callbacks callbacks = {g, probe, read};
    memset(s, 0x5a, sizeof *s);
    return fgo_indexed_snapshot_take(r, &callbacks, s);
}
/* Guest bytes are unchanged, and no mock address outside the arrays was used. */
static int untouched(const guest *g) {
    return !memcmp(g->before, g->memory, sizeof g->before) && !g->out_of_bounds;
}
static int empty(const fgo_indexed_snapshot *s) {
    for (unsigned i = 0; i < MAX; ++i)
        if (s->count[i] || s->indices[i] || s->basevertex[i]) return 0;
    return !s->total_indices;
}
/* Refused for this reason before any probe or read. */
static int refused_early(guest *g, const fgo_indexed_snapshot_request *r,
                         fgo_indexed_snapshot *s, uint32_t reason, uint32_t array) {
    fgo_status status = take(g, r, s);
    return status != FGO_OK && s->status == status && s->reason == reason && s->array == array &&
           !g->probes && !g->reads && !g->bytes && empty(s) && untouched(g);
}

static guest g;
static fgo_indexed_snapshot s;

static int accepted_sizes(void) {
    static const uint32_t sizes[] = {0, 1, 64, 65, 100, 511, 512};
    for (unsigned k = 0; k < sizeof sizes / sizeof *sizes; ++k) {
        const uint32_t n = sizes[k];
        fgo_indexed_snapshot_request r;
        arrange(&g, &r, n);
        CHECK(take(&g, &r, &s) == FGO_OK && s.status == FGO_OK && s.reason == FGO_INDEXED_ACCEPTED);
        CHECK(s.drawcount == (int32_t)n && untouched(&g));
        CHECK(g.probes == (n ? 3u : 0u) && s.probe_calls == g.probes);
        CHECK(g.bytes == 16ull * n && s.bytes_read == g.bytes);
        CHECK(g.reads == (4 * n + 15) / 16 * 2 + (8 * n + 15) / 16 && s.read_calls == g.reads);
        CHECK(g.max_read <= FGO_INDEXED_DIAGNOSTIC_MAX_READ);
        /* Each byte of each span is read exactly once; nothing beyond it. */
        for (unsigned a = 0; a < 3; ++a)
            for (uint32_t b = 0; b < sizeof g.touched[a] / sizeof *g.touched[a]; ++b)
                CHECK(g.touched[a][b] == (b < g.stored[a] ? 1 : 0));
        /* Values and order are those of the guest arrays. */
        uint64_t total = 0;
        for (uint32_t i = 0; i < n; ++i) {
            CHECK(s.count[i] == count_of(i) && s.indices[i] == offset_of(i) && s.basevertex[i] == base_of(i));
            total += (uint64_t)count_of(i);
        }
        CHECK(s.total_indices == total);
    }
    return 0;
}
static int drawcount_range(void) {
    static const uint64_t refused[] = {513, 0xffffffffu, 0x80000000u, 0x7fffffffu, UINT64_C(0xffffffff00000201)};
    fgo_indexed_snapshot_request r;
    for (unsigned k = 0; k < sizeof refused / sizeof *refused; ++k) {
        arrange(&g, &r, 100);
        r.drawcount_slot = refused[k];
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_DRAWCOUNT, FGO_INDEXED_SNAPSHOT_NO_ARRAY));
    }
    arrange(&g, &r, 100); r.drawcount_slot = 0xffffffffu;
    CHECK(take(&g, &r, &s) != FGO_OK && s.drawcount == -1);
    /* The stale upper half of the stack slot is not part of the argument. */
    arrange(&g, &r, 100); r.drawcount_slot = UINT64_C(0xdeadbeef00000064);
    CHECK(take(&g, &r, &s) == FGO_OK && s.drawcount == 100 && s.total_indices && untouched(&g));
    /* Zero batches: nothing is validated, probed or read. */
    arrange(&g, &r, 0); r.count = r.indices = r.basevertex = 0; r.element_range_known = 0;
    r.stack_base = r.stack_bytes = r.callee_sp = 0; r.sections = NULL; r.section_count = 0;
    CHECK(fgo_indexed_snapshot_take(&r, NULL, &s) == FGO_OK && s.drawcount == 0 && !s.probe_calls && !s.read_calls);
    return 0;
}
static int mode_and_type(void) {
    fgo_indexed_snapshot_request r;
    arrange(&g, &r, 100); r.mode = 5;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_MODE_TYPE, FGO_INDEXED_SNAPSHOT_NO_ARRAY) && s.status == FGO_UNAVAILABLE);
    arrange(&g, &r, 100); r.type = 0x1405;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_MODE_TYPE, FGO_INDEXED_SNAPSHOT_NO_ARRAY));
    /* The contract check precedes the drawcount check. */
    arrange(&g, &r, 100); r.type = 0x1401; r.drawcount_slot = 513;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_MODE_TYPE, FGO_INDEXED_SNAPSHOT_NO_ARRAY));
    return 0;
}
static int addresses(void) {
    fgo_indexed_snapshot_request r;
    for (unsigned a = 0; a < 3; ++a) {
        uint64_t *field;
        arrange(&g, &r, 100); field = a == 0 ? &r.count : a == 1 ? &r.indices : &r.basevertex;
        *field = 0;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_NULL_ARRAY, a));
        arrange(&g, &r, 100); field = a == 0 ? &r.count : a == 1 ? &r.indices : &r.basevertex;
        *field += a == 1 ? 4 : 2;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_UNALIGNED, a));
        arrange(&g, &r, 100); field = a == 0 ? &r.count : a == 1 ? &r.indices : &r.basevertex;
        *field += 1;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_UNALIGNED, a));
        /* The last aligned address: the span would wrap. */
        arrange(&g, &r, 100); field = a == 0 ? &r.count : a == 1 ? &r.indices : &r.basevertex;
        *field = UINT64_MAX - (a == 1 ? 7 : 3);
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_ADDRESS_OVERFLOW, a));
        /* The first aligned address above UINT64_MAX - bytes wraps; the one
           below it does not, and is refused by the ownership rule instead. */
        const uint64_t limit = UINT64_MAX - (a == 1 ? 800 : 400), width = a == 1 ? 8 : 4;
        arrange(&g, &r, 100); field = a == 0 ? &r.count : a == 1 ? &r.indices : &r.basevertex;
        *field = limit / width * width + width;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_ADDRESS_OVERFLOW, a));
        arrange(&g, &r, 100); field = a == 0 ? &r.count : a == 1 ? &r.indices : &r.basevertex;
        *field = limit / width * width;
        CHECK(refused_early(&g, &r, &s, a == 1 ? FGO_INDEXED_IMAGE_DOMAIN : FGO_INDEXED_STACK_DOMAIN, a));
    }
    return 0;
}
static int stack_domain(void) {
    fgo_indexed_snapshot_request r;
    for (unsigned a = 0; a < 3; a += 2) {
        uint64_t *field;
#define FIELD (a == 0 ? &r.count : &r.basevertex)
        /* Below the callee stack pointer: a dead frame. */
        arrange(&g, &r, 100); field = FIELD; *field = CALLEE_SP - 0x400;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_BELOW_STACK_POINTER, a));
        arrange(&g, &r, 100); field = FIELD; *field = CALLEE_SP - 4;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_BELOW_STACK_POINTER, a));
        /* Escaping the allocation at its top by one element. */
        arrange(&g, &r, 100); field = FIELD; *field = STACK_BASE + STACK_BYTES - 396;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, a));
        arrange(&g, &r, 100); field = FIELD; *field = STACK_BASE + STACK_BYTES;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, a));
        /* Below the allocation, another thread's stack, the heap, the image. */
        arrange(&g, &r, 100); field = FIELD; *field = STACK_BASE - 4;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, a));
        arrange(&g, &r, 100); field = FIELD; *field = OTHER_STACK + 0x8000;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, a));
        arrange(&g, &r, 100); field = FIELD; *field = HEAP_AT;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, a));
        arrange(&g, &r, 100); field = FIELD; *field = TABLE_AT;
        CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, a));
#undef FIELD
    }
    /* The last span that still fits is accepted. */
    arrange(&g, &r, 100); r.count = g.address[0] = STACK_BASE + STACK_BYTES - 400;
    CHECK(take(&g, &r, &s) == FGO_OK && untouched(&g));
    /* A stack pointer outside the thread's allocation establishes nothing. */
    arrange(&g, &r, 100); r.callee_sp = OTHER_STACK + 0x8000;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, FGO_INDEXED_SNAPSHOT_NO_ARRAY));
    arrange(&g, &r, 100); r.stack_base = 0;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, FGO_INDEXED_SNAPSHOT_NO_ARRAY));
    arrange(&g, &r, 100); r.stack_bytes = UINT64_MAX - STACK_BASE + 1;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_STACK_DOMAIN, FGO_INDEXED_SNAPSHOT_NO_ARRAY));
    return 0;
}
static int image_domain(void) {
    fgo_indexed_snapshot_request r;
    /* Outside the image: heap, the caller's own stack, a gap between sections. */
    arrange(&g, &r, 100); r.indices = HEAP_AT;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_IMAGE_DOMAIN, FGO_INDEXED_SNAPSHOT_INDICES));
    arrange(&g, &r, 100); r.indices = COUNT_AT + 0x1000;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_IMAGE_DOMAIN, FGO_INDEXED_SNAPSHOT_INDICES));
    arrange(&g, &r, 100); r.indices = UINT64_C(0x14197be00);
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_IMAGE_DOMAIN, FGO_INDEXED_SNAPSHOT_INDICES));
    /* Straddling the end of .rdata by one entry; the last fitting span passes. */
    arrange(&g, &r, 100); r.indices = UINT64_C(0x14197be00) - 792;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_IMAGE_DOMAIN, FGO_INDEXED_SNAPSHOT_INDICES));
    arrange(&g, &r, 100); r.indices = g.address[1] = UINT64_C(0x14197be00) - 800;
    CHECK(take(&g, &r, &s) == FGO_OK && untouched(&g));
    /* Writable image data. */
    arrange(&g, &r, 100); r.indices = UINT64_C(0x14197c000);
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_WRITABLE_SECTION, FGO_INDEXED_SNAPSHOT_INDICES));
    /* The same table, in a section whose live protection became writable. */
    fgo_indexed_snapshot_section live[3];
    memcpy(live, sections, sizeof live); live[1].writable = 1;
    arrange(&g, &r, 100); r.sections = live;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_WRITABLE_SECTION, FGO_INDEXED_SNAPSHOT_INDICES));
    arrange(&g, &r, 100); r.section_count = 0;
    CHECK(refused_early(&g, &r, &s, FGO_INDEXED_IMAGE_DOMAIN, FGO_INDEXED_SNAPSHOT_INDICES));
    return 0;
}
static int readability(void) {
    fgo_indexed_snapshot_request r;
    for (unsigned a = 0; a < 3; ++a) {
        /* Readable span one byte short, and half the span. */
        arrange(&g, &r, 100); g.readable[a] -= 1;
        CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_UNREADABLE && s.array == a);
        CHECK(!g.reads && !g.bytes && empty(&s) && untouched(&g));
        arrange(&g, &r, 512); g.readable[a] /= 2;
        CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_UNREADABLE && s.array == a && !g.reads);
        arrange(&g, &r, 100); g.unmapped = a + 1;
        CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_UNREADABLE && s.array == a && !g.reads);
    }
    arrange(&g, &r, 100); g.probe_error = FGO_IO_ERROR;
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_UNREADABLE && s.array == 1 && !g.reads);
    /* All three spans are probed before the first read. */
    arrange(&g, &r, 100); g.readable[2] = 0;
    CHECK(take(&g, &r, &s) != FGO_OK && g.probes == 3 && !g.reads);
    /* A read that fails part-way leaves no array data behind. */
    static const uint32_t failing[] = {1, 13, 25, 26, 60, 76, 100};
    for (unsigned k = 0; k < sizeof failing / sizeof *failing; ++k) {
        arrange(&g, &r, 100); g.fail_read = failing[k];
        CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_READ_FAILED && empty(&s) && untouched(&g));
        CHECK(g.reads == failing[k] && s.array == (failing[k] <= 25 ? 0u : failing[k] <= 75 ? 1u : 2u));
    }
    /* Guest memory shorter than the probe promised: the short read refuses. */
    arrange(&g, &r, 100); g.stored[1] = 792;
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_READ_FAILED && s.array == 1 && empty(&s));
    return 0;
}
static int values(void) {
    fgo_indexed_snapshot_request r;
    arrange(&g, &r, 100); put32(g.memory[0] + 4 * 37, (uint32_t)-6); memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_NEGATIVE_COUNT && s.entry == 37 && empty(&s) && untouched(&g));
    arrange(&g, &r, 3); for (unsigned i = 0; i < 3; ++i) put32(g.memory[0] + 4 * i, 0x7ffffffe);
    memcpy(g.before, g.memory, sizeof g.before); r.element_range_bytes = UINT64_MAX;
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_COUNT_SUM && empty(&s));
    arrange(&g, &r, 100); put64(g.memory[1] + 8 * 99, 3); memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_ODD_OFFSET && s.entry == 99 && empty(&s));
    /* No element address range is current: the index source is not established. */
    arrange(&g, &r, 100); r.element_range_known = 0;
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_NO_ELEMENT_RANGE && empty(&s) && untouched(&g));
    /* offset + 2 * count against the range, to the byte. Entry 2 has offset 4, count 18. */
    arrange(&g, &r, 5); r.element_range_bytes = 40;
    CHECK(take(&g, &r, &s) == FGO_OK && s.total_indices == 6 + 12 + 18 + 6 + 12);
    arrange(&g, &r, 5); r.element_range_bytes = 39;
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_ELEMENT_RANGE && s.entry == 2 && empty(&s));
    arrange(&g, &r, 100); put64(g.memory[1] + 8 * 50, RANGE_BYTES); memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_ELEMENT_RANGE && s.entry == 50);
    arrange(&g, &r, 100); put64(g.memory[1] + 8 * 50, UINT64_C(0xfffffffffffffffe)); memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_ELEMENT_RANGE && s.entry == 50);
    arrange(&g, &r, 1); put32(g.memory[0], 0x6001); memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) != FGO_OK && s.reason == FGO_INDEXED_ELEMENT_RANGE && s.entry == 0);
    arrange(&g, &r, 1); put32(g.memory[0], 0x6000); put64(g.memory[1], 0); memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) == FGO_OK && s.total_indices == 0x6000);
    return 0;
}
static int captured_calls(void) {
    fgo_indexed_snapshot_request r;
    /* The measured 100-batch call: 100 one-quad entities. */
    arrange(&g, &r, 100);
    for (uint32_t i = 0; i < 100; ++i) { put32(g.memory[0] + 4 * i, 6); put64(g.memory[1] + 8 * i, 0); }
    memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) == FGO_OK && s.drawcount == 100 && s.total_indices == 600 && untouched(&g));
    CHECK(g.probes == 3 && g.reads == 100 && g.bytes == 1600);
    for (uint32_t i = 0; i < 100; ++i)
        CHECK(s.count[i] == 6 && s.indices[i] == 0 && s.basevertex[i] == 480 + 4 * (int32_t)i);
    CHECK(s.basevertex[0] == 480 && s.basevertex[99] == 876);
    /* The earlier accepted call, as every profile issues it: one entity of 20 quads. */
    arrange(&g, &r, 1); put32(g.memory[0], 120); put64(g.memory[1], 0); put32(g.memory[2], 0);
    memcpy(g.before, g.memory, sizeof g.before);
    CHECK(take(&g, &r, &s) == FGO_OK && s.drawcount == 1 && s.total_indices == 120 && untouched(&g));
    CHECK(s.count[0] == 120 && s.indices[0] == 0 && s.basevertex[0] == 0 && g.reads == 3 && g.bytes == 16);
    return 0;
}
static int bad_requests(void) {
    fgo_indexed_snapshot_request r;
    arrange(&g, &r, 100);
    CHECK(fgo_indexed_snapshot_take(&r, NULL, NULL) == FGO_INVALID);
    CHECK(fgo_indexed_snapshot_take(NULL, NULL, &s) == FGO_INVALID && s.reason == FGO_INDEXED_BAD_REQUEST);
    CHECK(fgo_indexed_snapshot_take(&r, NULL, &s) == FGO_INVALID && s.reason == FGO_INDEXED_BAD_REQUEST && empty(&s));
    fgo_indexed_diagnostic_callbacks partial = {&g, probe, NULL};
    CHECK(fgo_indexed_snapshot_take(&r, &partial, &s) == FGO_INVALID && !g.probes && !g.reads);
    arrange(&g, &r, 100); r.sections = NULL;
    CHECK(take(&g, &r, &s) == FGO_INVALID && s.reason == FGO_INDEXED_BAD_REQUEST && !g.probes);
    return 0;
}

int main(void) {
    if (accepted_sizes() || drawcount_range() || mode_and_type() || addresses() || stack_domain() ||
        image_domain() || readability() || values() || captured_calls() || bad_requests())
        return 1;
    printf("indexed snapshot contract: %u checks passed\n", checks);
    return 0;
}
