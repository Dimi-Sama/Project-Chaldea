/* The lists of a multi-draw: indexed_diagnostic.c, indexed_snapshot.c and indexed_probe_win32.cpp against the Rust ones
 * (src/runtime-rs/src/guest/drawing.rs), on random calls that are mostly good and wrong in one place or two. The memory is
 * made up for the first two; the probe asks the system about pages with every protection. */
#include "indexed_diagnostic.h"
#include "indexed_snapshot.h"
#include "indexed_probe_win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
fgo_status c_indexed_diagnostic_capture(const fgo_indexed_diagnostic_request *, const fgo_indexed_diagnostic_callbacks *, fgo_indexed_diagnostic *);
fgo_status c_indexed_snapshot_take(const fgo_indexed_snapshot_request *, const fgo_indexed_diagnostic_callbacks *, fgo_indexed_snapshot *);
fgo_status c_indexed_probe_win32(void *, uint64_t, uint32_t, fgo_indexed_diagnostic_span *);
fgo_status c_indexed_probe_span_win32(void *, uint64_t, uint32_t, fgo_indexed_diagnostic_span *);
fgo_status c_indexed_read_win32(void *, uint64_t, uint8_t *, uint32_t);

static uint64_t state;
static uint64_t next(void) { uint64_t z = state += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static int chance(unsigned percent) { return below(100) < percent; }
static uint64_t odd(void) { static const uint64_t v[] = {0, 1, 2, 7, 512, 513, 0x7fffffff, 0x80000000, 0xffffffff, 0x100000000ull, UINT64_MAX, UINT64_MAX - 7, UINT64_MAX - 4095}; return chance(60) ? v[below(13)] : next() >> below(64); }

/* the made-up memory: what a list holds follows from the seed; the log is what was asked for */
static uint64_t world, line[4096]; static unsigned lines;
static struct { uint64_t base; uint32_t bytes, width; } list[3];
static int bad_values, bad_answers;
static void note(uint64_t v) { if (lines < 4096) line[lines++] = v; }
static uint64_t mix(uint64_t a) { uint64_t s = state, r; state = world ^ a * 0x2545F4914F6CDD1Dull; r = next(); state = s; return r; }
static uint32_t probe(void *user, uint64_t at, uint32_t bytes, fgo_indexed_diagnostic_span *s) {
    const uint64_t r = mix(at + 1);
    note(0xA); note((uint64_t)user); note(at); note(bytes); note(s->address); note(s->mapped);
    memset(s, 0, sizeof *s);
    s->address = at; s->mapped = s->readable = 1; s->page_size = 4096; s->region_base = at & ~4095ull; s->region_bytes = (at - s->region_base) + bytes + r % 5000; s->allocation_base = s->region_base;
    s->contiguous_bytes = s->region_bytes - (at - s->region_base); s->region_class = (uint32_t)(r >> 13) % 4; s->contiguous_truncated = r >> 20 & 1;
    if (!bad_answers || r >> 33 & 1) return FGO_OK;
    switch ((r >> 40) % 16) {
        case 0: s->address ^= 8; break; case 1: s->mapped = 0; break; case 2: s->readable = 0; break; case 3: s->mapped = 2; break; case 4: s->readable = 3; break;
        case 5: s->contiguous_bytes = bytes - 1; break; case 6: s->region_class = 4; break; case 7: s->contiguous_truncated = 2; break; case 8: s->page_size = 0; break;
        case 9: s->region_base = at + 1; break; case 10: s->region_bytes = at - s->region_base; break; case 11: s->allocation_base = r >> 50 & 1 ? 0 : s->region_base + 1; break;
        case 12: s->contiguous_bytes = UINT64_MAX - at + (r >> 51 & 1); break; case 13: s->region_bytes = r >> 50 & 1 ? 0 : UINT64_MAX; break; case 14: s->region_base = 0; break;
        default: return (uint32_t)(r >> 45) % 7;
    }
    return FGO_OK;
}
static uint32_t read(void *user, uint64_t at, uint8_t *out, uint32_t bytes) {
    note(0xB); note((uint64_t)user); note(at); note(bytes);
    for (uint32_t i = 0; i < 16; ++i) note(out[i]);
    if (bad_answers && mix(at + 3) % 60 == 0) return 1 + (uint32_t)(mix(at + 5) % 7);
    for (int i = 0; i < 3; ++i) if (at - list[i].base < list[i].bytes) for (uint32_t k = 0; k < bytes; k += list[i].width) {
        const uint64_t r = mix(at + k + 9); uint64_t v = i == 0 ? r % 60 : i == 1 ? 2 * (r % 2000) : r % 100000 - 500;
        if (bad_values && r >> 40 & 1 ? (r >> 50) % 40 == 0 : 0) v = (r >> 44) % 4 == 0 ? 0x7fffffff : (r >> 44) % 4 == 1 ? r : (r >> 44) % 4 == 2 ? 2 * (r % 5000) + 1 : 0x80000000u;
        memcpy(out + k, &v, list[i].width);
    }
    return FGO_OK;
}
static int differ(const char *what, uint64_t seed) { printf("FAIL %s, scenario %llu\n", what, (unsigned long long)seed); return 1; }
static unsigned reasons[100], statuses[8], taken;

static int play(uint64_t seed) {
    static fgo_indexed_snapshot a, b; static fgo_indexed_diagnostic da, db; static uint64_t first[4096]; unsigned n;
    state = seed; world = next();
    const uint64_t stack = 0x700000000ull + 16 * below(1000), size = 0x10000 - 8 * below(100); bad_values = chance(50); bad_answers = chance(40);
    fgo_indexed_snapshot_section sections[3] = {{0x140001000ull, 0x5000, 1}, {0x140006000ull, 0x4000, 0}, {0x14000a000ull, 0x4000, chance(20)}};
    const uint32_t draws = chance(10) ? 512 : chance(30) ? 65 + below(448) : chance(8) ? 0 : 1 + below(140);
    fgo_indexed_snapshot_request q = {4, 0x1403, draws | next() << 32, 0, 0, 0, stack + 8 * below(200), stack, size, sections, 3, !chance(3), 2 * (2000 + 40 + below(60))};
    q.count = q.callee_sp + 16 + 4 * below(500); q.basevertex = q.count + 2048 + 4 * below(20); q.indices = 0x140006000ull + 8 * below(1400);
    if (chance(35)) for (unsigned i = 1 + below(2); i > 0; --i) switch (below(20)) {
        case 0: q.mode = (uint32_t)odd(); break; case 1: q.type = chance(50) ? 0x1405 : (uint32_t)odd(); break; case 2: q.drawcount_slot = odd(); break; case 3: q.count = odd(); break;
        case 4: q.indices = odd(); break; case 5: q.basevertex = odd(); break; case 6: q.count += 1 + below(3); break; case 7: q.indices += 4; break; case 8: q.count = q.callee_sp - 4 * (1 + below(3)); break;
        case 9: q.callee_sp = chance(50) ? stack + size - 7 : odd(); break; case 10: q.stack_base = odd(); break; case 11: q.stack_bytes = odd(); break; case 12: q.section_count = below(3); break;
        case 13: q.sections = NULL; if (chance(50)) q.section_count = 0; break; case 14: q.indices = 0x140001000ull + 8 * below(2500); break; case 15: q.basevertex = stack + size - 4 * draws + 4 * below(2); break;
        case 16: q.indices = 0x14000e000ull - 8 * draws + 8 * below(2); break; case 17: q.element_range_bytes = odd(); break; case 18: sections[1].bytes = odd(); break; default: sections[1].base = odd(); break; }
    const uint32_t shown = draws < 100 ? draws : 100;
    fgo_indexed_diagnostic_callbacks cb = {(void *)(uintptr_t)next(), probe, read}, *use = chance(2) ? NULL : &cb;
    if (chance(3)) cb.probe = NULL; if (chance(3)) cb.read = NULL;
    memset(&a, (int)next(), sizeof a); b = a;
    list[0].base = q.count; list[1].base = q.indices; list[2].base = q.basevertex; for (int i = 0; i < 3; ++i) { list[i].width = i == 1 ? 8 : 4; list[i].bytes = draws * list[i].width; }
    const fgo_indexed_snapshot_request *given = chance(1) ? NULL : &q;
    lines = 0; const fgo_status sa = c_indexed_snapshot_take(given, use, &a); memcpy(first, line, sizeof line); n = lines;
    lines = 0; const fgo_status sb = fgo_indexed_snapshot_take(given, use, &b);
    if (sa != sb || memcmp(&a, &b, sizeof a)) return differ("snapshot", seed);
    if (n != lines || memcmp(first, line, 8 * n)) return differ("snapshot's calls", seed);
    ++reasons[a.reason]; if (!sa) ++taken;

    fgo_indexed_diagnostic_request d = {3, 4, 0x1403, draws, {q.count, q.indices, q.basevertex}, below(9)};
    if (chance(10)) d.profile = below(5); if (chance(5)) d.mode = below(7); if (chance(5)) d.type = below(3) + 0x1402; if (chance(8)) d.batch_count = (uint32_t)odd();
    for (int i = 0; i < 3; ++i) list[i].bytes = (d.batch_count < 100 ? d.batch_count : 100) * list[i].width; (void)shown;
    memset(&da, 0x5a, sizeof da); db = da;
    const fgo_indexed_diagnostic_request *asked = chance(1) ? NULL : &d;
    lines = 0; const fgo_status ua = c_indexed_diagnostic_capture(asked, use, &da); memcpy(first, line, sizeof line); n = lines;
    lines = 0; const fgo_status ub = fgo_indexed_diagnostic_capture(asked, use, &db);
    if (ua != ub || memcmp(&da, &db, sizeof da)) return differ("diagnostic", seed);
    if (n != lines || memcmp(first, line, 8 * n)) return differ("diagnostic's calls", seed);
    ++statuses[ua < 8 ? ua : 7];
    return 0;
}
static unsigned asked[2][5], read_statuses[5], cut, joined;
static int ask(void) {
    enum { PAGES = 400 };
    static const DWORD protections[] = {PAGE_READONLY, PAGE_READWRITE, PAGE_NOACCESS, PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE, PAGE_EXECUTE, PAGE_READWRITE | PAGE_GUARD};
    uint8_t *memory = VirtualAlloc(NULL, PAGES * 4096, MEM_RESERVE, PAGE_READWRITE); DWORD old;
    if (!memory) return 1;
    for (unsigned at = 0; at < PAGES;) {
        unsigned n = 1 + below(at < 200 ? 2 : 6); if (at + n > PAGES) n = PAGES - at;
        const int hole = at > 180 && chance(12);
        if (!hole) { VirtualAlloc(memory + 4096 * at, 4096 * n, MEM_COMMIT, PAGE_READWRITE); memset(memory + 4096 * at, (int)(at * 7 + 1), 4096 * n);
            VirtualProtect(memory + 4096 * at, 4096 * n, at < 180 ? protections[at % 2 ? 0 : 1] : protections[below(7)], &old); }
        at += n;
    }
    for (int i = 0; i < 60000; ++i) {
        uint64_t at = (uint64_t)(uintptr_t)memory + (chance(50) ? below(PAGES * 4096) : 4096 * below(PAGES) + 4096 - below(24));
        if (chance(1)) at = odd(); uint32_t bytes = chance(5) ? (uint32_t)odd() : chance(70) ? 1 + below(20) : below(80000);
        for (int narrow = 0; narrow < 2; ++narrow) {
            fgo_indexed_diagnostic_span a, b; memset(&a, 0x33, sizeof a); b = a;
            const fgo_status x = (narrow ? c_indexed_probe_span_win32 : c_indexed_probe_win32)(NULL, at, bytes, &a), y = (narrow ? fgo_indexed_probe_span_win32 : fgo_indexed_probe_win32)(NULL, at, bytes, &b);
            if (x != y || memcmp(&a, &b, sizeof a)) return differ(narrow ? "narrow probe" : "probe", (uint64_t)i);
            ++asked[narrow][x]; if (!narrow) { cut += a.contiguous_truncated; joined += a.contiguous_bytes > a.region_bytes; }
        }
        uint8_t a[24], b[24]; memset(a, 0x44, 24); memcpy(b, a, 24);
        /* only what the probe above has shown safe: a guard page would be used up by the first of the two */
        const uint32_t size = below(18); const fgo_status x = c_indexed_read_win32(NULL, at, a, size), y = fgo_indexed_read_win32(NULL, at, b, size);
        if (x != y || memcmp(a, b, 24)) return differ("read", (uint64_t)i);
        ++read_statuses[x];
    }
    if (fgo_indexed_probe_win32(NULL, 1, 1, NULL) != FGO_INVALID || fgo_indexed_read_win32(NULL, (uint64_t)(uintptr_t)memory, NULL, 4) != FGO_INVALID ||
        fgo_indexed_snapshot_take(NULL, NULL, NULL) != FGO_INVALID || fgo_indexed_diagnostic_capture(NULL, NULL, NULL) != FGO_INVALID) return differ("nothing given", 0);
    return 0;
}
int main(void) {
    enum { SCENARIOS = 300000 }; int poor = 0; unsigned kinds = 0;
    for (uint64_t i = 0; i < SCENARIOS; ++i) if (play(i * 77 + 5)) return 1;
    for (int i = 0; i < 12; ++i) if (ask()) return 1;
    for (int i = 1; i < 100; ++i) if (reasons[i]) { ++kinds; if (reasons[i] < 40) poor = 1; }
    printf("drawing: %d calls, 0 differences; %u taken, refused for %u reasons; reports: %u whole, %u invalid, %u unavailable, %u other\n", SCENARIOS, taken, kinds, statuses[0], statuses[1], statuses[2], statuses[3] + statuses[4] + statuses[5] + statuses[6]);
    printf("  probes: %u good, %u invalid, %u failed, %u cut, %u over several regions; reads: %u good, %u invalid, %u unreadable\n", asked[0][0], asked[0][1], asked[0][4], cut, joined, read_statuses[0], read_statuses[1], read_statuses[2]);
    if (poor || kinds != 17 || taken < 20000 || statuses[0] < 20000 || statuses[1] < 1000 || statuses[2] < 1000 || cut < 1000 || joined < 1000 || read_statuses[2] < 1000 || asked[0][4] < 5) { printf("FAIL too little was played\n"); return 1; }
    return 0;
}
