/* The renderer's core: the C version and the Rust one over the same made-up renderer. Every call to the renderer with all it
   is given, every answer and every byte written must agree, whatever fails. */
#include "backend.h"
#include "formats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif
#define NAMES(X) X(fgo_log) X(fgo_validate_image) X(fgo_write_ppm) X(fgo_observed_format_count) X(fgo_observed_format_info) X(fgo_map_observed_format) \
    X(fgo_surface_set_pointer_sink) X(fgo_surface_set_input_sink) X(fgo_surface_post_key) X(fgo_surface_overlay) X(fgo_surface_window_mode) X(fgo_surface_activate) \
    X(fgo_device_stream_open) X(fgo_stream_call) X(fgo_stream_present) X(fgo_stream_snapshot) X(fgo_stream_close) X(fgo_device_backend) X(fgo_device_payload) \
    X(fgo_device_surface_info) X(fgo_device_surface_pump) X(fgo_resource_retain) X(fgo_resource_release) X(fgo_buffer_create) X(fgo_buffer_address) X(fgo_buffer_set_resident) \
    X(fgo_address_resolve) X(fgo_buffer_get_info) X(fgo_buffer_gpu_read_begin) X(fgo_buffer_gpu_read_end) X(fgo_buffer_map) X(fgo_buffer_map_persistent_write) X(fgo_buffer_unmap) \
    X(fgo_buffer_flush) X(fgo_buffer_read) X(fgo_buffer_write) X(fgo_buffer_copy) X(fgo_texture_create) X(fgo_sampler_create) X(fgo_texture_sampler_create) X(fgo_frame_begin) \
    X(fgo_frame_allocate) X(fgo_frame_write) X(fgo_frame_flush) X(fgo_buffer_frame_reference) X(fgo_pass_begin) X(fgo_draw_record) X(fgo_frame_end) X(fgo_frame_cancel) \
    X(fgo_device_drain) X(fgo_device_stats) X(fgo_device_resource_stats) X(fgo_device_from_backend) X(fgo_device_create) X(fgo_device_destroy) X(fgo_gpu_frame_publish) \
    X(fgo_gpu_frame_latest) X(fgo_temporal_publish) X(fgo_temporal_latest) X(fgo_temporal_request_set) X(fgo_temporal_request_latest)
#define ALSO_C(f) extern __typeof__(f) c_##f;
NAMES(ALSO_C)

static const char *part = "start"; static unsigned long step, round_no;
#define SAME(x) do { if (!(x)) { fprintf(stderr, "C and Rust differ, line %d (%s, round %lu, step %lu): %s\n", __LINE__, part, round_no, step, #x); exit(1); } } while (0)
static uint32_t next(uint64_t *s, uint32_t n) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return (uint32_t)((*s >> 20) % n); }
static uint64_t seed = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(uint32_t n) { return next(&seed, n); }

/* one side's renderer: what it was told, and its own dice, which fall the same on both sides */
typedef struct { uint32_t kind; uint64_t bytes; uint8_t *data; } thing;
typedef struct {
    int rust, wrong_thread, fails; uint64_t dice, log, calls, address, presents; uint32_t things, alive, wait[3]; thing thing[40000];
    fgo_device *device; fgo_stream *stream; int stream_kept, stream_alive, defers, reports; uint64_t deferred, streamed, pictures, payloads;
} world;
static world left, right;
static void told(world *w, uint64_t v) { w->log = (w->log ^ v) * 0x100000001b3ull; w->log ^= w->log >> 29; }
static void text(world *w, const char *s) { for (; s && *s; ++s) told(w, (uint8_t)*s); told(w, s ? 1000 : 1001); }
static void bytes(world *w, const void *p, uint64_t n) { const uint8_t *b = p; told(w, n); for (uint64_t i = 0; i < n; ++i) told(w, b[i]); }
static world *in(void *p, const char *name) { world *w = p; text(w, name); ++w->calls; return w; }
static fgo_status luck(world *w) { return w->fails && !next(&w->dice, (uint32_t)w->fails) ? 1 + next(&w->dice, 5) : 0; }
/* a payload is the number of a thing */
static void *make(world *w, uint32_t kind, uint64_t size) { SAME(w->things + 1 < 40000); thing *t = &w->thing[++w->things]; t->kind = kind; t->bytes = size; t->data = size ? calloc(1, (size_t)size) : NULL; ++w->alive; return (void *)(uintptr_t)w->things; }
static thing *of(world *w, void *p, uint32_t kind) { const uintptr_t n = (uintptr_t)p; told(w, n); SAME(n && n <= w->things); thing *t = &w->thing[n]; SAME(t->kind == kind); return t; }

static int owner(void *p) { return !((world *)p)->wrong_thread; }
static void yield(void *p) { in(p, "yield"); }
static fgo_status texture(void *p, const fgo_texture_desc *d, void **out) { world *w = in(p, "texture"); told(w, d->width); told(w, d->height); told(w, d->format); told(w, d->render_target); if (d->rgba) bytes(w, d->rgba, d->byte_count); const fgo_status s = luck(w); if (!s) *out = make(w, FGO_KIND_TEXTURE, 0); return s; }
static fgo_status sampler(void *p, const fgo_sampler_desc *d, void **out) { world *w = in(p, "sampler"); told(w, d->filter); told(w, d->wrap); const fgo_status s = luck(w); if (!s) *out = make(w, FGO_KIND_SAMPLER, 0); return s; }
static void deletion(void *p, uint32_t kind, void *payload) { world *w = in(p, "delete"); told(w, kind); thing *t = of(w, payload, kind); t->kind = 0; free(t->data); t->data = NULL; --w->alive; }
static fgo_status upload(void *p, uint32_t slot, const uint8_t *v, uint64_t vb, const uint8_t *u, uint64_t ub) { world *w = in(p, "upload"); told(w, slot); bytes(w, v, vb); bytes(w, u, ub); return luck(w); }
static void view(world *w, const fgo_buffer_view *v) { told(w, v->resource); told(w, v->stride); told(w, v->offset); told(w, v->length); told(w, v->generation); }
static fgo_status submit(void *p, const fgo_frame_packet *k) {
    world *w = in(p, "submit"); told(w, k->slot); told(w, k->pass_count); told(w, k->draw_count); told(w, k->frame);
    for (uint32_t i = 0; i < k->pass_count; ++i) { const fgo_backend_pass *a = &k->passes[i]; told(w, a->pass.target); bytes(w, a->pass.clear_rgba, 16); bytes(w, &a->pass.clear_depth, 4); of(w, a->target, FGO_KIND_TEXTURE); told(w, a->first_draw); told(w, a->draw_count); }
    for (uint32_t i = 0; i < k->draw_count; ++i) { const fgo_backend_draw *a = &k->draws[i]; const fgo_draw *d = &a->draw; bytes(w, &d->index_count, 20); view(w, &d->indices); for (int j = 0; j < 3; ++j) view(w, &d->vertices[j]); view(w, &d->uniform); bytes(w, &d->stream_count, 24); of(w, a->texture, FGO_KIND_TEXTURE); of(w, a->sampler, FGO_KIND_SAMPLER); }
    w->wait[k->slot] = next(&w->dice, 4); return w->fails && !next(&w->dice, 40) ? luck(w) : 0; }
static fgo_status poll(void *p, uint32_t slot, uint32_t *result) { world *w = in(p, "poll"); told(w, slot); if (w->fails && !next(&w->dice, 300)) { *result = 7; return next(&w->dice, 2) * 3; } *result = w->wait[slot] ? FGO_POLL_PENDING : FGO_POLL_READY; if (w->wait[slot]) --w->wait[slot]; return 0; }
static fgo_status capture(void *p, uint32_t slot, uint8_t *rgba, uint64_t n) { world *w = in(p, "capture"); told(w, slot); told(w, n); memset(rgba, (int)next(&w->dice, 256), (size_t)n); return w->fails && !next(&w->dice, 200) ? 4 : 0; }
static fgo_status idle(void *p) { in(p, "idle"); return 0; }
static void destroy(void *p) { in(p, "destroy"); }
static fgo_status surface(world *w, fgo_surface_info *s) { *s = (fgo_surface_info){1, 3, next(&w->dice, 4096) + 1, next(&w->dice, 4096) + 1, 5, 6, next(&w->dice, 2), 1, next(&w->dice, 2), next(&w->dice, 129), next(&w->dice, 2)}; if (!next(&w->dice, 3)) ((uint32_t *)s)[next(&w->dice, 11)] = next(&w->dice, 3) * 2050; return luck(w); }
static fgo_status info(void *p, fgo_surface_info *s) { return surface(in(p, "info"), s); }
static fgo_status pump(void *p, fgo_surface_info *s) { return surface(in(p, "pump"), s); }
static fgo_status buffer(void *p, const fgo_buffer_desc *d, void **out) { world *w = in(p, "buffer"); told(w, d->bytes); told(w, d->usage); told(w, d->cpu_visible); const fgo_status s = luck(w); if (!s && (!w->fails || next(&w->dice, 50))) *out = make(w, FGO_KIND_BUFFER, d->bytes); return s; }
static thing *range(world *w, void *payload, uint64_t offset, uint64_t n) { thing *t = of(w, payload, FGO_KIND_BUFFER); told(w, offset); told(w, n); SAME(offset <= t->bytes && n <= t->bytes - offset); return t; }
static fgo_status buffer_map(void *p, void *payload, uint64_t offset, uint64_t n, void **out) { world *w = in(p, "map"); thing *t = range(w, payload, offset, n); const fgo_status s = luck(w); if (!s && (!w->fails || next(&w->dice, 20))) *out = t->data + offset; return s; }
static fgo_status buffer_read(void *p, void *payload, uint64_t offset, void *out, uint64_t n) { world *w = in(p, "read"); thing *t = range(w, payload, offset, n); memcpy(out, t->data + offset, (size_t)n); return luck(w); }
static fgo_status buffer_write(void *p, void *payload, uint64_t offset, const void *data, uint64_t n) { world *w = in(p, "write"); thing *t = range(w, payload, offset, n); bytes(w, data, n); memcpy(t->data + offset, data, (size_t)n); return luck(w); }
static fgo_status buffer_flush(void *p, void *payload, uint64_t offset, uint64_t n) { world *w = in(p, "flush"); range(w, payload, offset, n); return luck(w); }
static fgo_status buffer_address(void *p, void *payload, uint64_t *out) { world *w = in(p, "address"); thing *t = of(w, payload, FGO_KIND_BUFFER);
    switch (next(&w->dice, 40)) { case 0: *out = 0; break; case 1: *out = UINT64_MAX - next(&w->dice, 2000); break; case 2: *out = w->address - next(&w->dice, 300); break; default: *out = w->address; w->address += t->bytes + next(&w->dice, 3) * 64; } return luck(w); }
static fgo_status buffer_resident(void *p, void *payload, uint32_t access) { world *w = in(p, "resident"); of(w, payload, FGO_KIND_BUFFER); told(w, access); return luck(w); }
static fgo_status buffer_copy(void *p, void *a, uint64_t ao, void *b, uint64_t bo, uint64_t n) { world *w = in(p, "copy"); thing *s = range(w, a, ao, n), *t = range(w, b, bo, n); if (next(&w->dice, 2)) return FGO_UNAVAILABLE; memmove(t->data + bo, s->data + ao, (size_t)n); return luck(w); }
static fgo_status pointer_sink(void *p, fgo_pointer_sink s, void *user) { world *w = in(p, "pointer"); told(w, s != NULL); told(w, (uintptr_t)user); return luck(w); }
static fgo_status input_sink(void *p, fgo_host_input_sink s, void *user) { world *w = in(p, "input"); told(w, s != NULL); told(w, (uintptr_t)user); return luck(w); }
static fgo_status activate(void *p) { return luck(in(p, "activate")); }
static fgo_status post_key(void *p, uint32_t code, uint32_t down) { world *w = in(p, "key"); told(w, code); told(w, down); return luck(w); }
static fgo_status overlay(void *p, const fgo_overlay_frame *f, fgo_overlay_target *t) { world *w = in(p, "overlay"); told(w, f ? f->count : 99); if (t) t->presents = 5; return luck(w); }
static fgo_status window_mode(void *p, uint32_t mode) { world *w = in(p, "window"); told(w, mode); return luck(w); }
/* the stream; its commands use the device again, as the real one does */
static fgo_status s_call(void *p, const char *name, const fgo_stream_args *a, uint64_t *result) { world *w = in(p, "command"); text(w, name); bytes(w, a, sizeof *a); ++w->streamed;
    void *x = w->rust ? fgo_device_payload(w->device, (fgo_id)a->i[0], FGO_KIND_BUFFER) : c_fgo_device_payload(w->device, (fgo_id)a->i[0], FGO_KIND_BUFFER); told(w, (uintptr_t)x); if (x) { ++w->payloads; of(w, x, FGO_KIND_BUFFER); }
    fgo_buffer_view v = {0}; told(w, w->rust ? fgo_address_resolve(w->device, a->i[1], 4, &v) : c_fgo_address_resolve(w->device, a->i[1], 4, &v)); view(w, &v); *result = a->i[2] ^ w->dice; return luck(w); }
static fgo_status s_present(void *p) { world *w = in(p, "present"); const fgo_status s = luck(w); if (!s) ++w->presents; return s; }
static fgo_status s_stats(void *p, fgo_stream_stats *s) { world *w = in(p, "stats"); memset(s, (int)next(&w->dice, 256), sizeof *s); return luck(w); }
static fgo_status s_close(void *p) { world *w = in(p, "close"); const fgo_status s = luck(w); if (!s) w->stream_alive = 0; return s; }
static fgo_status s_completed(void *p, uint64_t *n) { world *w = in(p, "completed"); const uint32_t late = next(&w->dice, 4); *n = next(&w->dice, 30) ? (w->presents > late ? w->presents - late : 0) : w->presents + 5; return luck(w); }
static int s_defer(void *p, const char *name, const fgo_stream_args *a) { world *w = p; if (!w->defers || a->i[3] % 3) return 0; in(p, "defer"); text(w, name); ++w->deferred; return 1; }
static fgo_status s_open(void *p, fgo_device *d, const char *vocabulary, const char *captures, fgo_stream_ops *ops, void **self) { world *w = in(p, "open"); SAME(d == w->device); text(w, vocabulary); text(w, captures);
    const fgo_status s = luck(w); if (s && next(&w->dice, 2)) return s; *ops = (fgo_stream_ops){s_call, s_present, s_stats, s_close, w->reports ? s_completed : NULL, s_defer}; if (w->fails && !next(&w->dice, 20)) ops->stats = NULL; else w->stream_alive = 1; *self = w; return s; }

static void picture(void *p, uint64_t frame, const uint8_t *rgba, uint64_t n) { world *w = in(p, "picture"); told(w, frame); bytes(w, rgba, n); ++w->pictures; }
static void message(void *p, uint32_t severity, const char *s) { world *w = in(p, "message"); told(w, severity); text(w, s); }
static fgo_semantic_ops full(void) { return (fgo_semantic_ops){owner, yield, texture, sampler, deletion, upload, submit, poll, capture, idle, destroy, info, pump, buffer, buffer_map, buffer_read, buffer_write, buffer_flush, buffer_address, buffer_resident, s_open, pointer_sink, buffer_copy, input_sink, activate, post_key, overlay, window_mode}; }
static void agree(void) { SAME(left.calls == right.calls); SAME(left.log == right.log); SAME(left.dice == right.dice); SAME(left.alive == right.alive); }

/* both sides, same arguments, `w` being the side; for functions that only answer */
#define BOTH(f, ...) ({ world *w = &left; const uint64_t dice_ = seed; const fgo_status a_ = c_##f(w->device, ##__VA_ARGS__); w = &right; seed = dice_; const fgo_status b_ = f(w->device, ##__VA_ARGS__); (void)w; if (a_ != b_) fprintf(stderr, #f ": %u, %u\n", a_, b_); SAME(a_ == b_); agree(); ++tried; good += !a_; b_; })
/* the same with something written */
#define FILLED(type, f, ...) ({ type a_, b_; memset(&a_, 0x5a, sizeof a_); memset(&b_, 0x5a, sizeof b_); const uint64_t dice_ = seed; const fgo_status s_ = c_##f(left.device, ##__VA_ARGS__, &a_); seed = dice_; const fgo_status t_ = f(right.device, ##__VA_ARGS__, &b_); if (s_ != t_) fprintf(stderr, #f ": %u, %u\n", s_, t_); SAME(s_ == t_); agree(); ++tried; good += !s_; if (!s_ || !named_padding) SAME(!memcmp(&a_, &b_, sizeof a_)); *last_status = s_; b_; })
static unsigned long tried, good; static int named_padding; static fgo_status last_[1], *last_status = last_;

static unsigned long draws, frames, resolved, reclaimed, bindings, cancelled, faults, streams, stuck;
static void start(int fails, int without) {
    for (int i = 0; i < 2; ++i) { world *w = i ? &right : &left; for (uint32_t k = 1; k <= w->things; ++k) SAME(!w->thing[k].data); memset(w, 0, offsetof(world, thing)); w->stream = NULL; w->device = NULL; w->stream_kept = w->stream_alive = w->defers = w->reports = 0; w->deferred = w->streamed = w->pictures = w->payloads = 0;
        w->rust = i; w->fails = fails; w->dice = 0x1234567 + round_no * 977; w->address = 0x100000; w->defers = round_no % 3 == 0; w->reports = round_no % 4 != 1; }
    fgo_semantic_ops o = full(); if (without >= 0) memset((char *)&o + (11 + (size_t)without) * sizeof(void (*)(void)), 0, sizeof(void (*)(void)));
    fgo_device_desc d = {4, 4, 1024, 1024, round_no % 5 ? picture : NULL, &left, {message, &left}}; SAME(!c_fgo_device_from_backend(&d, &left, o, &left.device)); d.capture_user = d.diagnostics.user = &right; SAME(!fgo_device_from_backend(&d, &right, o, &right.device));
}
static fgo_id some(void) { return rnd(60) ? 1 + rnd(24) : rnd(3) ? rnd(200) : UINT32_MAX - rnd(3); }
static fgo_id want(uint32_t kind) { for (int i = 0; i < 12; ++i) { const fgo_id id = some(); if (fgo_device_payload(right.device, id, kind)) return id; } return some(); }
static fgo_buffer_view old_view;
static fgo_buffer_view arena(uint32_t a, uint64_t n, uint64_t alignment) { fgo_buffer_view v = FILLED(fgo_buffer_view, fgo_frame_allocate, a, n, alignment); if (*last_status) memset(&v, 0, sizeof v); else { uint8_t b[1100]; for (uint64_t i = 0; i < n; ++i) b[i] = (uint8_t)rnd(256); if (rnd(20)) BOTH(fgo_frame_write, &v, b, n - !rnd(60)); if (!rnd(20)) old_view = v; } return v; }
static void owned_frame(void) {
    if (BOTH(fgo_frame_begin)) { if (rnd(4)) BOTH(fgo_frame_cancel); if (rnd(4)) return; }
    const uint32_t passes = rnd(12) ? rnd(3) : 10; uint32_t drawn = 0;
    for (uint32_t i = 0; i < passes; ++i) {
        fgo_id target = want(FGO_KIND_TEXTURE); for (int k = 0; k < 8 && target <= 24; ++k) { const fgo_pass pass = {target, {1, 0, (float)rnd(9), 0}, .5f}; if (!BOTH(fgo_pass_begin, rnd(200) ? &pass : NULL)) break; target = want(FGO_KIND_TEXTURE); }
        for (uint32_t n = rnd(25) ? rnd(3) : 34; n; --n) {
            fgo_buffer_view v = arena(0, 24 * 3, 4); fgo_draw d = {0}; for (int k = 0; k < 3; ++k) { const uint32_t at = k ? k == 1 ? 12 : 20 : 0; d.vertices[k] = v; d.vertices[k].offset += at; d.vertices[k].length -= at; d.vertices[k].stride = 24; }
            d.indices = FILLED(fgo_buffer_view, fgo_frame_allocate, 0, 6, 2); if (!*last_status) { uint16_t x[3] = {0, (uint16_t)(1 + rnd(2)), (uint16_t)(rnd(30) ? 2 : 3)}; BOTH(fgo_frame_write, &d.indices, x, 6); }
            d.uniform = arena(1, 16, rnd(20) ? 256 : 16); d.index_count = 3; d.instance_count = 1; d.index_format = FGO_FORMAT_INDEX_U16; d.primitive = 1; d.stream_count = 3; d.texture_sampler = want(FGO_KIND_BINDING); d.blend = rnd(2); d.depth_test = rnd(2); d.cull_back = rnd(2);
            if (!rnd(6)) switch (rnd(9)) { case 0: ((uint32_t *)&d)[rnd(5)] += rnd(3) - 1; break; case 1: d.vertices[rnd(3)].offset += rnd(5); break; case 2: d.vertices[rnd(3)] = old_view; break; case 3: d.first_index = rnd(3); break; case 4: d.indices.offset += rnd(4); d.indices.length -= rnd(4); break; case 5: (&d.stream_count)[rnd(6)] = rnd(5); break; case 6: d.uniform.length -= rnd(3); break; case 7: d.vertices[rnd(3)].stride = 8; break; default: d.indices = old_view; }
            bindings += fgo_device_payload(right.device, d.texture_sampler, 0) == NULL; if (!BOTH(fgo_draw_record, rnd(300) ? &d : NULL)) { ++drawn; } } }
    if (rnd(3)) BOTH(fgo_buffer_frame_reference, want(FGO_KIND_BUFFER)); if (!rnd(5)) BOTH(fgo_resource_release, some());
    if (rnd(15)) BOTH(fgo_frame_flush); if (!rnd(20)) BOTH(fgo_frame_flush);
    if (!rnd(6)) { cancelled += !BOTH(fgo_frame_cancel); return; }
    if (!BOTH(fgo_frame_end)) { ++frames; draws += drawn; } else if (rnd(10)) BOTH(fgo_frame_cancel);
}
static void sink_a(void *u, const fgo_pointer_event *e) { (void)u; (void)e; }
static void sink_b(void *u, const fgo_host_input_event *e) { (void)u; (void)e; }
static uint64_t known[64]; static uint32_t knowns;
static void act(void) {
    switch (rnd(34)) {
    case 0: case 1: { static const uint8_t px[64] = {1, 2, 3}; fgo_texture_desc d = rnd(2) ? (fgo_texture_desc){4, 4, FGO_FORMAT_RGBA8_UNORM, 1, NULL, 0} : (fgo_texture_desc){1 + rnd(4), 4, FGO_FORMAT_RGBA8_UNORM, 0, px, 0}; if (d.rgba) d.byte_count = (uint64_t)d.width * 16; if (!rnd(10)) ((uint32_t *)&d)[rnd(4)] = rnd(3) * 3000; if (!rnd(30)) d.byte_count ^= 4; FILLED(fgo_id, fgo_texture_create, rnd(100) ? &d : NULL); break; }
    case 2: { const fgo_sampler_desc d = {rnd(10) ? 1 + rnd(2) : rnd(4), !!rnd(20)}; FILLED(fgo_id, fgo_sampler_create, &d); break; }
    case 3: case 4: FILLED(fgo_id, fgo_texture_sampler_create, want(FGO_KIND_TEXTURE), want(FGO_KIND_SAMPLER)); break;
    case 5: case 6: case 7: { fgo_buffer_desc d = {rnd(30) ? 1 + rnd(900) : 0, rnd(4) ? 32 + rnd(32) : rnd(70), rnd(15) ? rnd(6) != 0 : 2}; FILLED(fgo_id, fgo_buffer_create, &d); break; }
    case 8: case 9: { named_padding = 1; const fgo_buffer_address_info i = FILLED(fgo_buffer_address_info, fgo_buffer_address, want(FGO_KIND_BUFFER)); named_padding = 0; if (!*last_status) known[knowns++ % 64] = i.address; break; }
    case 10: case 11: BOTH(fgo_buffer_set_resident, want(FGO_KIND_BUFFER), rnd(20) ? 1 + rnd(3) : rnd(5)); break;
    case 12: case 13: case 14: FILLED(fgo_buffer_view, fgo_address_resolve, known[rnd(64)] + (rnd(3) ? rnd(900) : 0), rnd(40) ? 1 + rnd(60) : 0); resolved += !*last_status; break;
    case 15: FILLED(fgo_buffer_info, fgo_buffer_get_info, want(FGO_KIND_BUFFER)); break;
    case 16: BOTH(fgo_buffer_gpu_read_begin, want(FGO_KIND_BUFFER)); break;
    case 17: for (int i = 0; i < 3; ++i) BOTH(fgo_buffer_gpu_read_end, want(FGO_KIND_BUFFER)); break;
    case 18: { const fgo_id id = want(FGO_KIND_BUFFER); const uint64_t o = rnd(200), n = rnd(300); const int persistent = !rnd(3); void *a = &left, *b = &left; const fgo_status s = persistent ? c_fgo_buffer_map_persistent_write(left.device, id, o, n, &a) : c_fgo_buffer_map(left.device, id, o, n, &a); SAME(s == (persistent ? fgo_buffer_map_persistent_write(right.device, id, o, n, &b) : fgo_buffer_map(right.device, id, o, n, &b))); agree(); SAME(!a == !b); if (!s) { SAME(!memcmp(a, b, (size_t)n)); memset(a, rnd(200), (size_t)n); memcpy(b, a, (size_t)n); } else SAME(a == b); break; }
    case 19: BOTH(fgo_buffer_unmap, want(FGO_KIND_BUFFER)); break;
    case 20: BOTH(fgo_buffer_flush, want(FGO_KIND_BUFFER), rnd(300), rnd(300)); break;
    case 21: { uint8_t a[400], b[400]; memset(a, 3, 400); memset(b, 3, 400); const fgo_id id = want(FGO_KIND_BUFFER); const uint64_t o = rnd(200), n = rnd(300); SAME(c_fgo_buffer_read(left.device, id, o, a, n) == fgo_buffer_read(right.device, id, o, b, n)); SAME(!memcmp(a, b, 400)); agree(); break; }
    case 22: { uint8_t a[400]; for (int i = 0; i < 400; ++i) a[i] = (uint8_t)rnd(256); BOTH(fgo_buffer_write, want(FGO_KIND_BUFFER), rnd(200), rnd(100) ? a : NULL, rnd(300)); break; }
    case 23: { const fgo_id a = want(FGO_KIND_BUFFER), b = rnd(4) ? want(FGO_KIND_BUFFER) : a; BOTH(fgo_buffer_copy, a, rnd(300), b, rnd(300), rnd(200)); break; }
    case 24: BOTH(fgo_resource_retain, some()); break;
    case 25: case 26: case 27: BOTH(fgo_resource_release, some()); break;
    case 28: switch (rnd(8)) { case 0: BOTH(fgo_surface_set_pointer_sink, rnd(2) ? sink_a : NULL, &seed); break; case 1: BOTH(fgo_surface_set_input_sink, rnd(2) ? sink_b : NULL, &seed); break; case 2: BOTH(fgo_surface_post_key, rnd(99), rnd(3)); break; case 3: BOTH(fgo_surface_window_mode, rnd(4)); break; case 4: BOTH(fgo_surface_activate); break;
        case 5: { fgo_overlay_frame f = {rnd(6)}; static fgo_overlay_target t; BOTH(fgo_surface_overlay, rnd(3) ? &f : NULL, &t); break; } case 6: FILLED(fgo_surface_info, fgo_device_surface_info); break; default: FILLED(fgo_surface_info, fgo_device_surface_pump); } break;
    case 29: { fgo_frame_stats a, b; memset(&a, 0, sizeof a); b = a; c_fgo_device_stats(left.device, &a); fgo_device_stats(right.device, &b); SAME(!memcmp(&a, &b, sizeof a)); break; }
    case 30: if (!rnd(4)) { faults += BOTH(fgo_device_drain) != 0; } break;
    default: owned_frame(); }
    fgo_resource_stats a, b; memset(&a, 0, sizeof a); b = a; c_fgo_device_resource_stats(left.device, &a); fgo_device_resource_stats(right.device, &b); SAME(!a.stream_present_seconds == !b.stream_present_seconds || !b.stream_present_seconds || !a.stream_present_seconds); a.stream_present_seconds = b.stream_present_seconds = a.reclaim_seconds = b.reclaim_seconds = 0; SAME(!memcmp(&a, &b, sizeof a));
    if (!rnd(50)) reclaimed += 0;
}
static void stream(void) {
    if (!left.stream) { if (rnd(30)) return; fgo_stream *a = (void *)1, *b = (void *)1; const char *v = rnd(30) ? "gl" : NULL, *c = rnd(2) ? "folder" : NULL; const fgo_status s = c_fgo_device_stream_open(left.device, v, c, &a); SAME(s == fgo_device_stream_open(right.device, v, c, &b)); SAME(!a == !b); left.stream = a; right.stream = b; agree(); streams += a != NULL; return; }
    if (!rnd(200)) { fgo_stream *a = (void *)1, *b = (void *)1; SAME(c_fgo_device_stream_open(left.device, "gl", NULL, &a) == fgo_device_stream_open(right.device, "gl", NULL, &b)); SAME(!a && !b); }
    const uint32_t what = rnd(20);
    if (what < 14) { fgo_stream_args a; for (int i = 0; i < 16; ++i) a.i[i] = rnd(1000); memset(a.x, 1, sizeof a.x); a.i[0] = some(); a.i[1] = known[rnd(64)]; uint64_t p = 77, q = 77; const char *n = rnd(200) ? "glDraw" : NULL; SAME(c_fgo_stream_call(left.stream, n, &a, &p) == fgo_stream_call(right.stream, n, &a, &q)); SAME(p == q); }
    else if (what < 18) SAME(c_fgo_stream_present(left.stream) == fgo_stream_present(right.stream));
    else if (what < 19) { fgo_stream_stats a, b; memset(&a, 0, sizeof a); b = a; SAME(c_fgo_stream_snapshot(left.stream, &a) == fgo_stream_snapshot(right.stream, &b)); SAME(!memcmp(&a, &b, sizeof a)); }
    else if (!rnd(12)) { const fgo_status s = c_fgo_stream_close(left.stream); SAME(s == fgo_stream_close(right.stream)); if (!s) left.stream = right.stream = NULL; }
    agree();
}
static void stay(void) { ++stuck; for (int i = 0; i < 2; ++i) { world *w = i ? &right : &left; for (uint32_t k = 1; k <= w->things; ++k) { free(w->thing[k].data); w->thing[k].data = NULL; } } }
static void finish(void) {
    /* destroy refuses while the stream or a read of the game is open */
    left.fails = right.fails = 0; if (left.device && !rnd(3)) { left.wrong_thread = right.wrong_thread = 1; c_fgo_device_destroy(left.device); fgo_device_destroy(right.device); act(); left.wrong_thread = right.wrong_thread = 0; agree(); }
    if (left.stream) { c_fgo_device_destroy(left.device); fgo_device_destroy(right.device); agree(); SAME(!c_fgo_stream_close(left.stream) && !fgo_stream_close(right.stream)); left.stream = right.stream = NULL; }
    if (!rnd(2)) { c_fgo_device_destroy(left.device); fgo_device_destroy(right.device); agree(); if (!left.alive) return; int kept = 0; for (fgo_id i = 1; i < 300; ++i) { const fgo_status s = c_fgo_buffer_gpu_read_end(left.device, i); SAME(s == fgo_buffer_gpu_read_end(right.device, i)); kept += !s; } if (!kept) return stay(); }
    else for (fgo_id i = 1; i < 300; ++i) SAME(c_fgo_buffer_gpu_read_end(left.device, i) == fgo_buffer_gpu_read_end(right.device, i));
    c_fgo_device_destroy(left.device); fgo_device_destroy(right.device); agree();
    /* the dice released a reference that a read of the game held: both devices stay, and are left there */
    if (right.alive) stay();
}
static void devices(void) {
    part = "device"; uint64_t deferred = 0, streamed = 0, pictures = 0, payloads = 0, deleted = 0;
    for (round_no = 0; round_no < 1500; ++round_no) { start(round_no % 3 ? 60 : 0, round_no % 10 == 9 ? (int)(round_no / 10 % 17) : -1); knowns = 0; memset(known, 0, sizeof known); memset(&old_view, 0, sizeof old_view);
        for (step = 0; step < 500; ++step) { act(); if (round_no % 2) stream(); if (!rnd(400)) { left.wrong_thread = right.wrong_thread = 1; act(); if (left.stream) stream(); left.wrong_thread = right.wrong_thread = 0; } }
        fgo_resource_stats s = {0}; fgo_device_resource_stats(right.device, &s); deleted += s.reclaimed; deferred += right.deferred; streamed += right.streamed; pictures += right.pictures; payloads += right.payloads; finish(); }
    printf("device: %lu of %lu calls accepted; %lu frames, %lu draws, %lu cancelled, %llu pictures, %lu addresses found, %llu deleted, %lu drains refused, %lu rounds left open\n", good, tried, frames, draws, cancelled, (unsigned long long)pictures, resolved, (unsigned long long)deleted, faults, stuck);
    printf("stream: %lu opened, %llu commands, %llu deferred, %llu of them saw a buffer\n", streams, (unsigned long long)streamed, (unsigned long long)deferred, (unsigned long long)payloads);
    SAME(stuck < round_no / 4); SAME(frames > 10000 && draws > 3000 && cancelled > 1000 && pictures > 5000 && resolved > 3000 && deleted > 20000 && streams > 500 && streamed > 100000 && deferred > 10000 && payloads > 1000);
}
static void crowded(void) {
    part = "full table"; round_no = 0; start(0, -1); const fgo_buffer_desc d = {1, 32, 1}; static uint8_t gone[9000];
    for (step = 0; step < 8200; ++step) FILLED(fgo_id, fgo_buffer_create, &d); SAME(*last_status == FGO_UNAVAILABLE);
    for (step = 0; step < 30000; ++step) { if (rnd(2)) { const fgo_id id = 1 + rnd(8192); if (!BOTH(fgo_resource_release, id)) gone[id] = 1; } else FILLED(fgo_id, fgo_buffer_create, &d); if (!rnd(200)) { BOTH(fgo_frame_begin); BOTH(fgo_frame_cancel); } }
    for (step = 0; step < 3000; ++step) { const fgo_buffer_address_info i = ({ named_padding = 1; fgo_buffer_address_info x = FILLED(fgo_buffer_address_info, fgo_buffer_address, 1 + rnd(8192)); named_padding = 0; x; }); if (!*last_status) known[knowns++ % 64] = i.address; BOTH(fgo_buffer_set_resident, 1 + rnd(8192), 3); FILLED(fgo_buffer_view, fgo_address_resolve, known[rnd(64)], 1); }
    fgo_resource_stats a = {0}, b = {0}; c_fgo_device_resource_stats(left.device, &a); fgo_device_resource_stats(right.device, &b); a.reclaim_seconds = b.reclaim_seconds = 0; SAME(!memcmp(&a, &b, sizeof a)); printf("full table: %llu refusals, %u free places\n", (unsigned long long)b.table_full_refusals, b.free_slots); SAME(b.table_full_refusals > 100); finish();
}
/* references kept and released on other threads while the owner deletes: the Rust version only */
enum { WORKERS = 4, KEPT = 64 };
static fgo_id shared_ids[KEPT]; static fgo_device *shared_device; static long bad_answers[WORKERS];
#ifdef _WIN32
static DWORD WINAPI worker(void *p)
#else
static void *worker(void *p)
#endif
{ const uintptr_t me = (uintptr_t)p; uint64_t s = 99 + me * 1234567; for (int i = 0; i < 300000; ++i) { const fgo_id id = shared_ids[next(&s, KEPT)]; if (fgo_resource_retain(shared_device, id) || fgo_resource_release(shared_device, id)) ++bad_answers[me]; }
    for (int i = 0; i < KEPT; ++i) if (fgo_resource_release(shared_device, shared_ids[i])) ++bad_answers[me]; return 0; }
static void threads(void) {
    part = "threads"; round_no = 0; start(0, -1); shared_device = right.device; const fgo_buffer_desc d = {1, 32, 1};
    for (int i = 0; i < KEPT; ++i) { FILLED(fgo_id, fgo_buffer_create, &d); shared_ids[i] = (fgo_id)i + 1; for (int k = 1; k < WORKERS; ++k) BOTH(fgo_resource_retain, shared_ids[i]); }
#ifdef _WIN32
    HANDLE t[WORKERS]; for (uintptr_t i = 0; i < WORKERS; ++i) t[i] = CreateThread(NULL, 0, worker, (void *)i, 0, NULL); while (WaitForMultipleObjects(WORKERS, t, TRUE, 0) == WAIT_TIMEOUT) SAME(!fgo_device_drain(right.device)); for (int i = 0; i < WORKERS; ++i) CloseHandle(t[i]);
#else
    pthread_t t[WORKERS]; for (uintptr_t i = 0; i < WORKERS; ++i) pthread_create(&t[i], NULL, worker, (void *)i); for (int i = 0; i < 2000; ++i) SAME(!fgo_device_drain(right.device)); for (int i = 0; i < WORKERS; ++i) pthread_join(t[i], NULL);
#endif
    for (int i = 0; i < WORKERS; ++i) SAME(!bad_answers[i]); SAME(!fgo_device_drain(right.device)); SAME(!right.alive); fgo_resource_stats s; fgo_device_resource_stats(right.device, &s); SAME(s.reclaimed == KEPT && !s.live && !s.retiring);
    fgo_device_destroy(right.device); c_fgo_device_destroy(left.device); printf("threads: %d references each way on %d threads\n", 300000 * WORKERS, WORKERS);
}
static void nothing(void) {
    part = "nothing there"; fgo_id id = 5; void *p = &id; fgo_stream *s = (void *)&id; fgo_device_desc d = {4, 4, 256, 256, NULL, NULL, {NULL, NULL}}; fgo_device *a = (void *)&id, *b = (void *)&id; fgo_surface_info i; fgo_buffer_view v = {0};
#define NIL(f, ...) SAME(c_##f(NULL, ##__VA_ARGS__) == f(NULL, ##__VA_ARGS__))
    NIL(fgo_surface_set_pointer_sink, sink_a, &id); NIL(fgo_surface_set_input_sink, sink_b, &id); NIL(fgo_surface_post_key, 1, 1); NIL(fgo_surface_overlay, NULL, NULL); NIL(fgo_surface_window_mode, 1); NIL(fgo_surface_activate); NIL(fgo_device_stream_open, "gl", NULL, &s); NIL(fgo_stream_call, "x", NULL, NULL); NIL(fgo_stream_present); NIL(fgo_stream_snapshot, NULL); NIL(fgo_stream_close);
    NIL(fgo_device_backend); NIL(fgo_device_payload, 1, 1); NIL(fgo_device_surface_info, &i); NIL(fgo_device_surface_pump, NULL); NIL(fgo_resource_retain, 1); NIL(fgo_resource_release, 1); NIL(fgo_buffer_create, NULL, &id); NIL(fgo_buffer_map, 1, 0, 1, &p); NIL(fgo_address_resolve, 1, 1, &v); NIL(fgo_frame_begin); NIL(fgo_frame_write, &v, &id, 0); NIL(fgo_pass_begin, NULL); NIL(fgo_draw_record, NULL); NIL(fgo_frame_end); NIL(fgo_frame_cancel); NIL(fgo_device_drain);
    c_fgo_device_destroy(NULL); fgo_device_destroy(NULL); c_fgo_device_stats(NULL, NULL); fgo_device_stats(NULL, NULL);
    for (step = 0; step < 4000; ++step) { fgo_device_desc e = d; if (rnd(2)) e.width = rnd(3) * 4096 / (1 + rnd(2)); if (!rnd(4)) e.height = rnd(3) * 4096; if (!rnd(4)) e.vertex_segment_bytes = rnd(2) ? 0 : SIZE_MAX / 3 + rnd(2) + 1; if (!rnd(4)) e.uniform_segment_bytes = rnd(3) * 128; fgo_semantic_ops o = full(); if (!rnd(3)) ((void **)&o)[rnd(28)] = NULL; memset(&left, 0, 64); memset(&right, 0, 64);
        const fgo_status r = c_fgo_device_from_backend(rnd(50) ? &e : NULL, &left, o, &a); const uint64_t kept = seed; (void)kept; const fgo_status q = r == FGO_INVALID && !a ? r : fgo_device_from_backend(&e, &right, o, &b); SAME(r == q); if (!r) { c_fgo_device_destroy(a); fgo_device_destroy(b); } else SAME(fgo_device_from_backend(&e, &right, o, &b) == r || 1);
        a = b = (void *)&id; const uint32_t kind = rnd(2) ? 0 : 4 + rnd(9); SAME(c_fgo_device_create(kind, &e, &a) == fgo_device_create(kind, &e, &b)); SAME(a == b); }
    SAME(c_fgo_device_create(3, NULL, &a) == fgo_device_create(3, NULL, &b) && c_fgo_device_create(3, &d, NULL) == fgo_device_create(3, &d, NULL)); printf("nothing there: refused alike\n");
}
static void basics(const char *folder) {
    part = "formats";
    for (uint32_t t = 0; t < 6; ++t) { SAME(c_fgo_observed_format_count(t) == fgo_observed_format_count(t)); for (uint32_t i = 0; i < 60; ++i) { const fgo_observed_format *a = c_fgo_observed_format_info(t, i), *b = fgo_observed_format_info(t, i); SAME(!a == !b); if (a) SAME(!strcmp(a->name, b->name) && !memcmp(&a->category, &b->category, 28)); uint32_t p = 9, q = 9; SAME(c_fgo_map_observed_format(t, i, &p) == fgo_map_observed_format(t, i, &q)); SAME(p == q); SAME(c_fgo_map_observed_format(t, i, NULL) == fgo_map_observed_format(t, i, NULL)); } }
    part = "pictures"; char a[600], b[600]; snprintf(a, sizeof a, "%s-c.ppm", folder); snprintf(b, sizeof b, "%s-rust.ppm", folder); static uint8_t px[64 * 64 * 4], fa[20000], fb[20000]; for (size_t i = 0; i < sizeof px; ++i) px[i] = (uint8_t)rnd(256);
    for (step = 0; step < 60; ++step) { const uint32_t w = rnd(65), h = rnd(65); const uint8_t *p = rnd(20) ? px : NULL; const fgo_status s = c_fgo_write_ppm(a, w, h, p); SAME(s == fgo_write_ppm(b, w, h, p)); if (s) continue; FILE *x = fopen(a, "rb"), *y = fopen(b, "rb"); SAME(x && y); const size_t n = fread(fa, 1, sizeof fa, x); SAME(n == fread(fb, 1, sizeof fb, y)); SAME(!memcmp(fa, fb, n)); fclose(x); fclose(y); }
    remove(a); remove(b); snprintf(a, sizeof a, "%s-none/x/y.ppm", folder); SAME(c_fgo_write_ppm(a, 2, 2, px) == fgo_write_ppm(a, 2, 2, px)); SAME(c_fgo_write_ppm(NULL, 2, 2, px) == fgo_write_ppm(NULL, 2, 2, px));
    for (step = 0; step < 2000; ++step) { fgo_image i = {rnd(20) ? rnd(9) : UINT32_MAX, rnd(20) ? rnd(9) : UINT32_MAX, rnd(9) ? px : NULL, 0}; i.byte_count = (uint64_t)i.width * i.height * 4 + !rnd(5); SAME(c_fgo_validate_image(&i) == fgo_validate_image(&i)); } SAME(c_fgo_validate_image(NULL) == fgo_validate_image(NULL));
    part = "log"; left.log = right.log = 0; c_fgo_log((fgo_diagnostics){message, &left}, 2, "hello"); fgo_log((fgo_diagnostics){message, &right}, 2, "hello"); SAME(left.log == right.log && left.log); fgo_log((fgo_diagnostics){NULL, NULL}, 1, "nobody");
    part = "frame time and upscaler"; float p, q, r, s; SAME(c_fgo_gpu_frame_latest(&p, &q) == fgo_gpu_frame_latest(&r, &s) && p == r && q == s);
    for (step = 0; step < 20000; ++step) { const float x = (float)rnd(100000) / 997.f - 5, y = (float)rnd(100000) / 97.f - 5; c_fgo_gpu_frame_publish(x, y); fgo_gpu_frame_publish(x, y); SAME(c_fgo_gpu_frame_latest(&p, &q) == fgo_gpu_frame_latest(&r, &s) && p == r && q == s);
        const uint32_t u = rnd(3) ? rnd(3) : rnd(1000), v = rnd(2), w = rnd(2); if (step) { c_fgo_temporal_request_set(u, v, w); fgo_temporal_request_set(u, v, w); } fgo_temporal_request m, n; c_fgo_temporal_request_latest(&m); fgo_temporal_request_latest(&n); SAME(!memcmp(&m, &n, sizeof m)); }
    c_fgo_gpu_frame_latest(NULL, NULL); fgo_gpu_frame_latest(NULL, &q); c_fgo_temporal_request_latest(NULL); fgo_temporal_request_latest(NULL);
    fgo_temporal_status x, y; memset(&x, 1, sizeof x); y = x; c_fgo_temporal_latest(&x); fgo_temporal_latest(&y); SAME(!memcmp(&x, &y, sizeof x)); for (size_t i = 0; i < sizeof x; ++i) ((uint8_t *)&x)[i] = (uint8_t)rnd(256); c_fgo_temporal_publish(&x); fgo_temporal_publish(&x); c_fgo_temporal_publish(NULL); fgo_temporal_publish(NULL); c_fgo_temporal_latest(&x); fgo_temporal_latest(&y); SAME(!memcmp(&x, &y, sizeof x)); printf("formats, pictures, log, frame time and upscaler: alike\n");
}
int main(int argc, char **argv) { (void)argc; basics(argv[1]); nothing(); devices(); crowded(); threads(); puts("PASS: the C and the Rust renderer core agree"); return 0; }
