/* The bridge to the game's code: the C version and the Rust one on the same random game memory, answers and events. Every
   call back into the game, every result and every byte written must agree. */
#include "portable_bootstrap.h"
#include "portable_capabilities.h"
#include "portable_input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_portable_mode_read)
ALSO_C(fgo_portable_mode_tail_due)
ALSO_C(fgo_portable_options_validate)
ALSO_C(fgo_portable_tail_due)
ALSO_C(fgo_portable_run_tail)
ALSO_C(fgo_capability_record_validate)
ALSO_C(fgo_title_capability_record)
ALSO_C(fgo_portable_capability_record)
ALSO_C(fgo_portable_input_init)
ALSO_C(fgo_portable_input_pointer_sink)
ALSO_C(fgo_portable_input_frame)
ALSO_C(fgo_portable_input_raw)
ALSO_C(fgo_portable_input_gameplay)

static const char *part = "start"; static unsigned long step;
#define SAME(x) do { if (!(x)) { fprintf(stderr, "C and Rust differ, line %d (%s, step %lu): %s\n", __LINE__, part, step, #x); exit(1); } } while (0)
static uint64_t seed = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)((seed >> 20) % n); }

/* one side's game: its memory, what fails, and what was asked */
typedef struct { uint64_t base, task; uint8_t mode[0x60]; uint8_t title; uint64_t object, methods, second; uint32_t state; int fail_read, fail_call, bad; uint64_t log[600]; int n, reads, calls; } game;
static void logged(game *g, uint64_t v) { SAME(g->n < 600); g->log[g->n++] = v; }
static fgo_status rd(void *u, uint64_t a, void *out, uint32_t n) {
    game *g = u; logged(g, a); logged(g, n); if (++g->reads == g->fail_read) return (fgo_status)g->bad; memset(out, 0, n); const uint64_t c = g->base + 0x1c159f0;
    if (a >= c && a - c <= sizeof g->mode - n) memcpy(out, g->mode + (a - c), n);
    else if (a == g->base + 0x1c7bd08) memcpy(out, &g->task, 8); else if (a == g->task + 0x110) memcpy(out, &g->state, 4);
    else if (a == g->base + 0x1f1c611) *(uint8_t *)out = g->title; else if (a == g->object) memcpy(out, &g->methods, 8); else if (a == g->methods + 8) memcpy(out, &g->second, 8);
    return FGO_OK; }
static fgo_status cl(void *u, uint64_t a, const uint64_t *in, uint32_t n, uint64_t *out) {
    game *g = u; logged(g, a); logged(g, n); for (uint32_t i = 0; i < n; ++i) logged(g, in[i]); if (++g->calls == g->fail_call) return (fgo_status)g->bad; *out = a == g->base + 0xde1080 ? g->object : a ^ 0x55; return FGO_OK; }
static void nt(void *u, uint32_t a, uint32_t b) { logged(u, 0xabc000000ull + a * 16 + b); }
static void start(void) {
    part = "start of the game"; unsigned long done = 0, failed = 0, early = 0, invalid = 0;
    for (step = 0; step < 200000; ++step) { static game x, y; memset(&x, 0, sizeof x); x.base = rnd(50) ? 0x140000000ull : UINT64_MAX - 0x1c10000 - rnd(0x400000);
        for (int i = 0; i < 0x60; ++i) x.mode[i] = rnd(400) ? 0 : (uint8_t)rnd(4); if (rnd(20)) x.mode[0x54] = 2;
        x.task = rnd(20) ? 0x7000000 + rnd(1000) : rnd(2) ? 0 : UINT64_MAX - rnd(0x200); x.state = rnd(20) ? 12 : rnd(14); x.title = !rnd(20);
        x.object = rnd(15) ? 0x9000000 : 0; x.methods = rnd(15) ? 0x9100000 : rnd(2) ? 0 : UINT64_MAX - rnd(12); x.second = rnd(15) ? 0x9200000 : 0; x.fail_read = rnd(4) ? 0 : 1 + (int)rnd(13); x.fail_call = rnd(3) ? 0 : 1 + (int)rnd(13); x.bad = 1 + (int)rnd(4); y = x;
        fgo_portable_guest a = {{x.base, &x, rnd(200) ? rd : NULL}, rnd(200) ? cl : NULL, rnd(5) ? nt : NULL}, b = a; b.memory.executor = &y;
        fgo_portable_mode_view v, w; memset(&v, 7, sizeof v); w = v; SAME(c_fgo_portable_mode_read(&a.memory, &v) == fgo_portable_mode_read(&b.memory, &w)); SAME(!memcmp(&v, &w, sizeof v)); SAME(!c_fgo_portable_mode_tail_due(&v) == !fgo_portable_mode_tail_due(&w));
        if (rnd(2)) x.reads = y.reads = 0; fgo_portable_tail t = {0}, u; t.started = !rnd(100); u = t; uint32_t p = 9, q = 9; const fgo_portable_options o = {rnd(20) ? rnd(2) : 2, !rnd(50)};
        SAME(c_fgo_portable_options_validate(&o) == fgo_portable_options_validate(&o)); if (a.memory.read) { SAME(c_fgo_portable_tail_due(&a, &t, &p) == fgo_portable_tail_due(&b, &u, &q)); SAME(p == q); } if (rnd(3)) x.reads = y.reads = 0;
        const fgo_status r = c_fgo_portable_run_tail(&a, &o, &t); SAME(r == fgo_portable_run_tail(&b, &o, &u)); SAME(!memcmp(&t, &u, sizeof t)); SAME(x.n == y.n && !memcmp(x.log, y.log, sizeof x.log[0] * (size_t)x.n));
        if (t.completed) ++done; else if (t.failed) ++failed; else if (r == FGO_UNAVAILABLE) ++early; else ++invalid;
        SAME(c_fgo_portable_run_tail(&a, &o, &t) == fgo_portable_run_tail(&b, &o, &u)); SAME(!memcmp(&t, &u, sizeof t)); }
    printf("start: %lu finished, %lu failed, %lu too early, %lu refused\n", done, failed, early, invalid); SAME(done > 5000 && failed > 5000 && early > 5000 && invalid > 5000);
}
static void capabilities(void) {
    part = "capabilities"; unsigned long good = 0;
    for (step = 0; step < 300000; ++step) { fgo_capability_record r, x, y; uint8_t *b = (uint8_t *)&r; for (int i = 0; i < 12; ++i) b[i] = (uint8_t)(rnd(60) ? rnd(2) : rnd(256)); x = y = r;
        SAME(c_fgo_capability_record_validate(&r) == fgo_capability_record_validate(&r)); fgo_title_settings s = {(uint8_t)rnd(3)}; SAME(c_fgo_title_capability_record(&s, &x) == fgo_title_capability_record(&s, &y)); SAME(!memcmp(&x, &y, 12));
        x = y = r; const fgo_portable_capabilities p = {1 + !rnd(20), 3 - !rnd(20)}; const fgo_status t = c_fgo_portable_capability_record(&x, &p, &x); SAME(t == fgo_portable_capability_record(&y, &p, &y)); SAME(!memcmp(&x, &y, 12)); if (!t) { ++good; for (int i = 1; i < 9; ++i) SAME(!((uint8_t *)&y)[i]); } }
    SAME(!fgo_capability_record_validate(NULL) == 0 && !fgo_portable_capability_record(NULL, NULL, NULL) == 0); printf("capabilities: %lu of %lu accepted\n", good, step); SAME(good > 100000);
}
static void pointer(void) {
    part = "pointer"; unsigned long full = 0, edges = 0, refused = 0, raws = 0;
    for (int round = 0; round < 3000; ++round) { step = (unsigned long)round; fgo_input *i = NULL, *j = NULL; SAME(!fgo_input_create(&i) && !fgo_input_create(&j)); fgo_input_snapshot f = {0}; f.sequence = 1 + rnd(50);
        if (rnd(2)) { f.buttons = rnd(256); if (!rnd(10)) { f.touch_count = 1; f.touches[0] = (fgo_touch){7, 1, 5, 6}; } SAME(!fgo_input_feed(i, &f) && !fgo_input_feed(j, &f)); }
        fgo_portable_input a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); const uint32_t w = rnd(20) ? 1 + rnd(4096) : rnd(2) * 4097, h = rnd(20) ? 1 + rnd(4096) : 0;
        const fgo_status s = c_fgo_portable_input_init(&a, i, w, h); SAME(s == fgo_portable_input_init(&b, j, w, h)); uint64_t frame = rnd(5); const uint32_t busy = rnd(3) ? 3 : 1;
        for (int k = 0; k < 160; ++k) {
            if (rnd(busy + 1)) { const fgo_pointer_event e = {rnd(700) ? 1 + rnd(4) : rnd(7), (uint16_t)rnd(65536), (uint16_t)rnd(65536)}; const fgo_pointer_event *at = rnd(3000) ? &e : NULL; c_fgo_portable_input_pointer_sink(&a, at); fgo_portable_input_pointer_sink(&b, at); }
            if (!rnd(busy)) { frame += rnd(8) ? 1 : rnd(3); if (!rnd(200) && frame) --frame; const fgo_status t = c_fgo_portable_input_frame(&a, frame); SAME(t == fgo_portable_input_frame(&b, frame)); if (t) ++refused; }
            if (!rnd(120)) { f.sequence = a.sequence + 1 + rnd(3); f.buttons = rnd(256); f.touch_count = rnd(3); memset(f.touches, 0, sizeof f.touches); for (uint32_t q = 0; q < f.touch_count; ++q) f.touches[q] = (fgo_touch){1 + q + !rnd(4) * 5, 1, 9, 9}; SAME(fgo_input_feed(i, &f) == fgo_input_feed(j, &f)); }
            uint8_t p[0x160], q[0x160]; memset(p, 0xa5, sizeof p); memset(q, 0xa5, sizeof q); const uint32_t n = rnd(50) ? 0x150 : 0x14f; const fgo_status t = c_fgo_portable_input_raw(&a, p, n); SAME(t == fgo_portable_input_raw(&b, q, n)); SAME(!memcmp(p, q, sizeof p)); raws += !t;
            b.input = a.input; SAME(!memcmp(&a, &b, sizeof a)); b.input = a.input ? j : NULL; }
        fgo_input_snapshot x, y; const fgo_status t = fgo_input_poll(i, &x); SAME(t == fgo_input_poll(j, &y)); if (!t) SAME(!memcmp(&x, &y, sizeof x)); full += a.overflows; edges += a.up_edges; fgo_input_destroy(i); fgo_input_destroy(j); }
    printf("pointer: %lu releases, %lu full queues, %lu frames refused, %lu records\n", edges, full, refused, raws); SAME(edges > 5000 && full > 100 && refused > 1000 && raws > 50000);
}
static void play(void) {
    part = "play"; unsigned long good = 0;
    for (step = 0; step < 500000; ++step) { fgo_game_input_frame f = {0}; f.held = rnd(32); f.pressed = rnd(8) ? f.held & rnd(32) : rnd(40); f.released = rnd(8) ? ~f.held & rnd(32) : rnd(40);
        float *m[2] = {&f.move_x, &f.move_y}; for (int i = 0; i < 2; ++i) *m[i] = rnd(3) ? ((float)rnd(200001) - 100000.0f) / (rnd(60) ? 100000.0f : 90000.0f) : (float)rnd(3) - 1.0f; if (!rnd(200)) { const uint32_t nan = 0x7fc00000; memcpy(m[rnd(2)], &nan, 4); } if (!rnd(9)) f.move_x = ((float)rnd(4001) - 2000.0f) / 2000.0f;
        uint8_t p[0x160], q[0x160]; memset(p, 0xa5, sizeof p); memset(q, 0xa5, sizeof q); const uint32_t n = rnd(90) ? 0x150 : 0x100; const fgo_status t = c_fgo_portable_input_gameplay(&f, p, n); SAME(t == fgo_portable_input_gameplay(&f, q, n)); SAME(!memcmp(p, q, sizeof p)); good += !t; }
    printf("play: %lu of %lu frames written\n", good, step); SAME(good > 100000 && step - good > 20000);
}
int main(void) { setvbuf(stdout, NULL, _IONBF, 0); start(); capabilities(); pointer(); play(); puts("portable: C and Rust agree"); return 0; }
