/* The Rust devices, gamepads, game input, processor topology, display modes, sound helper and runtime lifecycle
   (src/runtime-rs) against the C ones: same status and same data on random calls. No device, window or sound is opened.
   devices_compare <absolute scratch directory> */
#define _CRT_SECURE_NO_WARNINGS
#include "runtime.h"
#include "guest.h"
#include "guest_extensions.h"
#include "device_service.h"
#include "gamepad_private.h"
#include "cpu_topology.h"
#include "display_mode.h"
#include "audio_output.h"
#include "host.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_input_create) ALSO_C(fgo_input_feed) ALSO_C(fgo_input_poll) ALSO_C(fgo_input_destroy) ALSO_C(fgo_deck_create) ALSO_C(fgo_deck_publish)
ALSO_C(fgo_deck_read) ALSO_C(fgo_deck_destroy) ALSO_C(fgo_cabinet_create) ALSO_C(fgo_cabinet_set_indicators) ALSO_C(fgo_cabinet_print)
ALSO_C(fgo_cabinet_destroy) ALSO_C(fgo_channel_create) ALSO_C(fgo_channel_send) ALSO_C(fgo_channel_receive) ALSO_C(fgo_channel_destroy)
ALSO_C(fgo_device_service_create) ALSO_C(fgo_device_service_begin) ALSO_C(fgo_device_service_poll) ALSO_C(fgo_device_service_status)
ALSO_C(fgo_device_service_read_touch) ALSO_C(fgo_device_service_set_leds) ALSO_C(fgo_device_service_read_reader) ALSO_C(fgo_device_service_print)
ALSO_C(fgo_device_service_stats_get) ALSO_C(fgo_device_service_stop) ALSO_C(fgo_device_service_destroy) ALSO_C(fgo_gamepad_create_none)
ALSO_C(fgo_gamepad_create_impl) ALSO_C(fgo_gamepad_state_active) ALSO_C(fgo_gamepad_arbiter_step) ALSO_C(fgo_gamepad_create_controlled)
ALSO_C(fgo_gamepad_controlled_set) ALSO_C(fgo_gamepad_from_xinput) ALSO_C(fgo_gamepad_create_sdl3) ALSO_C(fgo_gamepad_sdl3_available)
ALSO_C(fgo_gamepad_create_named) ALSO_C(fgo_gamepad_create_default) ALSO_C(fgo_gamepad_poll) ALSO_C(fgo_gamepad_get_info) ALSO_C(fgo_gamepad_destroy)
ALSO_C(fgo_game_key_name) ALSO_C(fgo_game_key_code) ALSO_C(fgo_game_bindings_default) ALSO_C(fgo_game_bindings_parse) ALSO_C(fgo_game_input_init)
ALSO_C(fgo_game_input_host_sink) ALSO_C(fgo_game_input_pad) ALSO_C(fgo_game_input_step) ALSO_C(fgo_cpu_topology_read)
ALSO_C(fgo_cpu_topology_top_mask) ALSO_C(fgo_cpu_topology_counts) ALSO_C(fgo_cpu_topology_describe) ALSO_C(fgo_render_mode_select)
ALSO_C(fgo_display_pixels) ALSO_C(fgo_audio_take_pair) ALSO_C(fgo_audio_output_open) ALSO_C(fgo_audio_output_start) ALSO_C(fgo_audio_output_stop)
ALSO_C(fgo_audio_output_submit) ALSO_C(fgo_audio_output_set_volume) ALSO_C(fgo_audio_output_stats_get) ALSO_C(fgo_audio_output_close)
ALSO_C(fgo_guest_span) ALSO_C(fgo_runtime_config_default) ALSO_C(fgo_runtime_config_parse) ALSO_C(fgo_runtime_config_load) ALSO_C(fgo_runtime_read)
ALSO_C(fgo_runtime_save_read) ALSO_C(fgo_runtime_save_replace) ALSO_C(fgo_runtime_write) ALSO_C(fgo_runtime_log) ALSO_C(fgo_runtime_monotonic_ns)
ALSO_C(fgo_runtime_create) ALSO_C(fgo_runtime_add_service) ALSO_C(fgo_runtime_start) ALSO_C(fgo_runtime_poll) ALSO_C(fgo_runtime_stop)
ALSO_C(fgo_runtime_destroy) ALSO_C(fgo_runtime_state) ALSO_C(fgo_runtime_configuration) ALSO_C(fgo_runtime_input) ALSO_C(fgo_runtime_deck)
ALSO_C(fgo_runtime_messages) ALSO_C(fgo_runtime_graphics) ALSO_C(fgo_runtime_guest_r4_extensions) ALSO_C(fgo_runtime_register_guest_r4_extensions)
ALSO_C(fgo_runtime_guest_r5_sax_extensions) ALSO_C(fgo_runtime_execute)
static uint64_t seed = 0x9e3779b97f4a7c15u;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
#define SAME(test) do { if (!(test)) { fprintf(stderr, "C and Rust differ, line %d: %s\n", __LINE__, #test); exit(1); } } while (0)
static unsigned long good, bad;
static fgo_status count(fgo_status s) { if (s) ++bad; else ++good; return s; }
static void fill(void *p, size_t n) { for (size_t i = 0; i < n; ++i) ((uint8_t *)p)[i] = (uint8_t)rnd(256); }

/* ---- input, deck, cabinet, channel ---- */
typedef struct { uint64_t calls, last; fgo_status answer; fgo_device_service *own; int rust; } sink_;
static fgo_status leds(void *u, uint64_t v) {
    sink_ *s = u; ++s->calls; s->last = v; fgo_device_service_stats t;
    if (s->own) SAME((s->rust ? fgo_device_service_stats_get(s->own, &t) : c_fgo_device_service_stats_get(s->own, &t)) == FGO_INVALID); /* no call back in */
    return s->answer; }
static fgo_status print_(void *u, const fgo_image *i) { sink_ *s = u; ++s->calls; s->last = i->byte_count; return s->answer; }
static fgo_input_snapshot some_input(uint64_t sequence) {
    fgo_input_snapshot s; memset(&s, 0, sizeof s); s.sequence = sequence; s.buttons = rnd(30) ? rnd(256) : rnd(2000); s.touch_count = rnd(30) ? rnd(5) : rnd(8);
    for (uint32_t i = 0; i < 4; ++i) if (i < s.touch_count || !rnd(60)) s.touches[i] = (fgo_touch){rnd(20) ? 10 + i : rnd(3), rnd(40) ? 1 : rnd(3), (uint16_t)rnd(65536), (uint16_t)rnd(65536)};
    return s; }
static fgo_deck_snapshot some_deck(uint64_t sequence) {
    fgo_deck_snapshot s; memset(&s, 0, sizeof s); s.sequence = sequence; s.card_count = rnd(20) ? rnd(31) : rnd(50);
    for (uint32_t i = 0; i < 30; ++i) if (i < s.card_count ? rnd(400) : !rnd(400)) s.logical_ids[i] = 1 + rnd(1000);
    return s; }
static fgo_image some_image(void) { static const uint8_t p[4]; fgo_image i = {rnd(20), 1 + rnd(20), rnd(12) ? p : NULL, 0}; i.byte_count = (uint64_t)i.width * i.height * 4 + (rnd(8) ? 0 : 4); return i; }
static void devices(void) {
    good = bad = 0;
    for (int round = 0; round < 300; ++round) {
        fgo_input *ic, *ir; fgo_deck *dc, *dr; fgo_channel *cc, *cr; uint64_t at = 1;
        SAME(!c_fgo_input_create(&ic) && !fgo_input_create(&ir) && !c_fgo_deck_create(&dc) && !fgo_deck_create(&dr) && !c_fgo_channel_create(&cc) && !fgo_channel_create(&cr));
        sink_ sc = {0}, sr = {0}; sr.rust = 1; fgo_cabinet *bc, *br; fgo_cabinet_config k = {rnd(256), rnd(5) ? leds : NULL, rnd(5) ? print_ : NULL, &sc};
        SAME(!c_fgo_cabinet_create(&k, &bc)); k.user = &sr; SAME(!fgo_cabinet_create(&k, &br));
        fgo_device_service *vc = NULL, *vr = NULL; fgo_device_service_desc d; memset(&d, 0, sizeof d);
        d.interface_version = rnd(30) ? 1 : 2; d.device_mask = rnd(30) ? rnd(32) : rnd(70); d.touch_width = rnd(20) ? 1920 : rnd(2) ? 0 : 70000; d.touch_height = 1080; d.led_mask = rnd(8) ? 255 : 0;
        d.set_owned_leds = rnd(4) ? leds : NULL; d.print_owned_image = rnd(4) ? print_ : NULL; d.input = ic; d.deck = rnd(20) ? dc : NULL; d.output_user = &sc;
        fgo_status st = c_fgo_device_service_create(&d, &vc); d.input = ir; if (d.deck) d.deck = dr; d.output_user = &sr; SAME(count(st) == fgo_device_service_create(&d, &vr) && !vc == !vr);
        sc.own = vc; sr.own = vr;
        for (int n = 0; n < 300; ++n) {
            sc.answer = sr.answer = rnd(12) ? FGO_OK : 1 + rnd(4);
            const uint64_t sequence = rnd(8) ? ++at : rnd(50);
            switch (rnd(8)) {
            case 0: { const fgo_input_snapshot s = some_input(sequence); SAME(count(c_fgo_input_feed(ic, &s)) == fgo_input_feed(ir, &s)); break; }
            case 1: { fgo_input_snapshot x, y; memset(&x, 7, sizeof x); y = x; SAME(count(c_fgo_input_poll(ic, &x)) == fgo_input_poll(ir, &y) && !memcmp(&x, &y, sizeof x)); break; }
            case 2: { const fgo_deck_snapshot s = some_deck(sequence); SAME(count(c_fgo_deck_publish(dc, &s)) == fgo_deck_publish(dr, &s)); break; }
            case 3: { fgo_deck_snapshot x, y; memset(&x, 7, sizeof x); y = x; SAME(count(c_fgo_deck_read(dc, &x)) == fgo_deck_read(dr, &y) && !memcmp(&x, &y, sizeof x)); break; }
            case 4: { const uint64_t v = rnd(300); const fgo_image i = some_image(); sc.own = sr.own = NULL;
                SAME(count(c_fgo_cabinet_set_indicators(bc, v)) == fgo_cabinet_set_indicators(br, v) && count(c_fgo_cabinet_print(bc, &i)) == fgo_cabinet_print(br, &i)); sc.own = vc; sr.own = vr; break; }
            case 5: { fgo_message m, x, y; memset(&m, 0, sizeof m); m.version = rnd(20) ? 1 : 2; m.type = rnd(20) ? 1 + rnd(4) : rnd(7); m.payload_size = rnd(20) ? rnd(257) : rnd(400); m.sequence = rnd(1000); fill(m.payload, sizeof m.payload);
                memset(&x, 7, sizeof x); y = x;
                if (rnd(2)) SAME(count(c_fgo_channel_send(cc, &m)) == fgo_channel_send(cr, &m)); else SAME(count(c_fgo_channel_receive(cc, &x)) == fgo_channel_receive(cr, &y) && !memcmp(&x, &y, sizeof x)); break; }
            default: { if (!vc) break; const uint32_t id = rnd(30) ? rnd(5) : 5; fgo_device_service_stats p, q; fgo_device_status a, b; memset(&a, 0, sizeof a); b = a;
                switch (rnd(8)) {
                case 0: SAME(count(c_fgo_device_service_begin(vc, id)) == fgo_device_service_begin(vr, id)); break;
                case 1: case 2: SAME(count(c_fgo_device_service_poll(vc, id)) == fgo_device_service_poll(vr, id)); break;
                case 3: { fgo_input_snapshot x, y; memset(&x, 7, sizeof x); y = x; SAME(count(c_fgo_device_service_read_touch(vc, &x)) == fgo_device_service_read_touch(vr, &y) && !memcmp(&x, &y, sizeof x)); break; }
                case 4: { const uint64_t v = rnd(300); SAME(count(c_fgo_device_service_set_leds(vc, v)) == fgo_device_service_set_leds(vr, v)); break; }
                case 5: { fgo_device_reader_snapshot x, y; memset(&x, 7, sizeof x); y = x; SAME(count(c_fgo_device_service_read_reader(vc, id, &x)) == fgo_device_service_read_reader(vr, id, &y) && !memcmp(&x, &y, sizeof x)); break; }
                case 6: { const fgo_image i = some_image(); SAME(count(c_fgo_device_service_print(vc, &i)) == fgo_device_service_print(vr, &i)); break; }
                default: if (!rnd(6)) SAME(c_fgo_device_service_stop(vc) == fgo_device_service_stop(vr)); }
                SAME(c_fgo_device_service_status(vc, id, &a) == fgo_device_service_status(vr, id, &b) && !memcmp(&a, &b, sizeof a));
                SAME(!c_fgo_device_service_stats_get(vc, &p) && !fgo_device_service_stats_get(vr, &q) && !memcmp(&p, &q, sizeof p)); }
            }
            SAME(sc.calls == sr.calls && sc.last == sr.last);
        }
        if (vc) SAME(!c_fgo_device_service_destroy(vc) && !fgo_device_service_destroy(vr));
        c_fgo_input_destroy(ic); fgo_input_destroy(ir); c_fgo_deck_destroy(dc); fgo_deck_destroy(dr); c_fgo_channel_destroy(cc); fgo_channel_destroy(cr); c_fgo_cabinet_destroy(bc); fgo_cabinet_destroy(br);
    }
    SAME(good > 20000 && bad > 5000); printf("devices: %lu good, %lu refused\n", good, bad);
}

/* ---- gamepads and the game's controls ---- */
static float some_axis(void) { switch (rnd(40)) { case 0: return NAN; case 1: return INFINITY; case 2: return -1e31f; case 3: return 5.0f; case 4: case 5: case 6: return 0; default: return (float)((int)rnd(2201) - 1100) / 1000.0f; } }
static fgo_gamepad_state some_pad(void) {
    fgo_gamepad_state s = {rnd(12) != 0, rnd(3) ? 1u << rnd(20) : rnd(1 << 20), some_axis(), some_axis(), some_axis(), some_axis(), fabsf(some_axis()), fabsf(some_axis())};
    if (!rnd(3)) { s.buttons = 0; s.left_x = s.left_y = s.right_x = s.right_y = s.left_trigger = s.right_trigger = 0; }
    return s; }
static size_t some_settings(char *out) {
    static const char *const names[] = {"move.up", "move.down", "move.left", "move.right", "attack", "dash", "target", "noble_phantasm", "camera", "pad.attack", "pad.dash", "pad.target", "pad.noble_phantasm", "pad.camera",
        "pad.move", "pad.dpad_moves", "pad.enabled", "pad.background", "keyboard.enabled", "pad.deadzone", "pad.outer", "pad.trigger_threshold", "pad.", "sound", ""};
    static const char *const words[] = {"w", "left_shift", "mouse_right", "none", "a", "x", "right_trigger", "dpad_up", "l1", "cross", "kp_5", "f12", "mouse_x2", "nothing"};
    static const char *const numbers[] = {"0", "1", "0.24", ".5", "0.", "1.0", ".", "0.95", "1.5", "0.05", "2", "0.1.2", "1e-1", "0.90000000000000000000000000000000001"};
    char *p = out; for (uint32_t lines = rnd(5); lines; --lines) {
        const uint32_t which = rnd(60) ? rnd(22) : rnd(25);
        p += sprintf(p, "%s%s%s", rnd(4) ? "" : " \t", names[which], rnd(30) ? rnd(2) ? " = " : "=" : " ");
        if (which == 14) p += sprintf(p, "%s", rnd(9) ? rnd(2) ? "left_stick" : "right_stick" : "stick");
        else if (which >= 15 && which < 22) p += sprintf(p, "%s", numbers[rnd(20) ? which < 19 ? rnd(2) : rnd(10) : rnd(14)]);
        else for (uint32_t w = 1 + rnd(3); w; --w) p += sprintf(p, "%s%s", words[rnd(20) ? which >= 9 ? 4 + rnd(6) : rnd(14) : rnd(14)], rnd(2) ? " " : ", ");
        p += sprintf(p, "%s%s", rnd(5) ? "" : " # x = y", rnd(6) ? "\n" : "\r\n"); }
    if (rnd(3) == 0 && p > out) --p;
    for (uint32_t i = rnd(12) ? 0 : 1 + rnd(3); i && p > out; --i) out[rnd((uint32_t)(p - out))] = (char)(rnd(2) ? rnd(256) : "=#\n ,"[rnd(5)]);
    return (size_t)(p - out); }
typedef struct { fgo_gamepad_state s; } fake; static int destroyed;
static void fake_poll(void *u, uint64_t now, fgo_gamepad_info *i, fgo_gamepad_state *o) { *o = ((fake *)u)->s; i->vendor = (uint32_t)now; i->devices = 2; strcpy(i->device, "fake"); strcpy(i->type, "ps5"); }
static void fake_destroy(void *u) { (void)u; ++destroyed; }
static void input(void) {
    good = bad = 0; static const char *const named[] = {"none", "ps4", "", "XINPUT", "none "};
    for (uint32_t c = 0; c < 400; ++c) { const char *a = c_fgo_game_key_name(c), *b = fgo_game_key_name(c); SAME(!a == !b && (!a || (!strcmp(a, b) && fgo_game_key_code(b, strlen(b)) == c && c_fgo_game_key_code(a, strlen(a) - 1) == fgo_game_key_code(b, strlen(b) - 1)))); }
    for (int i = 0; i < 5; ++i) { fgo_gamepad *a = NULL, *b = NULL; SAME(c_fgo_gamepad_create_named(named[i], &a) == fgo_gamepad_create_named(named[i], &b) && !a == !b); c_fgo_gamepad_destroy(a); fgo_gamepad_destroy(b); }
    for (int round = 0; round < 6000; ++round) {
        fgo_game_bindings bc, br; c_fgo_game_bindings_default(&bc); fgo_game_bindings_default(&br); SAME(!memcmp(&bc, &br, sizeof bc));
        for (int i = 0; i < 5; ++i) { static char text[4096]; char ec[80], er[80]; memset(ec, 5, sizeof ec); memcpy(er, ec, sizeof er); const size_t n = some_settings(text), room = rnd(5) ? sizeof ec : rnd(30);
            if (!rnd(50)) bc.pad_outer = br.pad_outer = some_axis();
            SAME(count(c_fgo_game_bindings_parse(&bc, text, n, ec, room)) == fgo_game_bindings_parse(&br, text, n, er, room) && !memcmp(&bc, &br, sizeof bc) && !memcmp(ec, er, sizeof ec)); }
        fgo_game_input gc, gr; memset(&gc, 0, sizeof gc); memset(&gr, 0, sizeof gr); const fgo_game_bindings *use = rnd(5) ? &bc : NULL;
        const fgo_status st = c_fgo_game_input_init(&gc, use); SAME(st == fgo_game_input_init(&gr, use == &bc ? &br : NULL)); if (st) continue;
        uint64_t frame = 0; fgo_gamepad *pc, *pr; SAME(!c_fgo_gamepad_create_controlled(&pc) && !fgo_gamepad_create_controlled(&pr));
        for (int i = 0; i < 60; ++i) {
            for (uint32_t e = rnd(4); e; --e) { const uint16_t *keys = bc.move_keys[0]; const fgo_host_input_event ev = {rnd(8) ? 1 + rnd(2) : rnd(7), rnd(4) ? keys[rnd(27)] : rnd(300)}; c_fgo_game_input_host_sink(&gc, &ev); fgo_game_input_host_sink(&gr, &ev); }
            if (rnd(3) == 0) { const fgo_gamepad_state s = some_pad(); const fgo_gamepad_state *p = rnd(10) ? &s : NULL; SAME(!c_fgo_gamepad_controlled_set(pc, p) && !fgo_gamepad_controlled_set(pr, p) && c_fgo_gamepad_state_active(&s) == fgo_gamepad_state_active(&s)); }
            fgo_gamepad_state x, y; fgo_gamepad_info ix, iy; memset(&ix, 0, sizeof ix); iy = ix;
            SAME(!c_fgo_gamepad_poll(pc, i, &x) && !fgo_gamepad_poll(pr, i, &y) && !memcmp(&x, &y, sizeof x) && !c_fgo_gamepad_get_info(pc, &ix) && !fgo_gamepad_get_info(pr, &iy) && !memcmp(&ix, &iy, sizeof ix));
            c_fgo_game_input_pad(&gc, &x); fgo_game_input_pad(&gr, &y);
            fgo_game_input_frame fc, fr; memset(&fc, 9, sizeof fc); fr = fc; if (rnd(8)) ++frame; const uint64_t f = rnd(30) || !frame ? frame : frame - 1;
            SAME(count(c_fgo_game_input_step(&gc, f, &fc)) == fgo_game_input_step(&gr, f, &fr) && !memcmp(&fc, &fr, sizeof fc) && !memcmp(&gc, &gr, sizeof gc));
        }
        c_fgo_gamepad_destroy(pc); fgo_gamepad_destroy(pr);
    }
    for (int round = 0; round < 200; ++round) { /* several devices, one player */
        fgo_gamepad_arbiter a = {rnd(20) ? 0 : 9, 0}, b = a; fgo_gamepad_state s[4], x, y;
        for (int i = 0; i < 4; ++i) s[i] = some_pad();
        for (int i = 0; i < 200; ++i) { if (rnd(3)) { const int k = (int)rnd(4); s[k] = some_pad(); if (rnd(2)) s[k].connected = rnd(3); } SAME(c_fgo_gamepad_arbiter_step(&a, s, &x) == fgo_gamepad_arbiter_step(&b, s, &y) && a.active == b.active && a.switches == b.switches && !memcmp(&x, &y, sizeof x)); } }
    { const fgo_gamepad_impl_ops ops = {fake_poll, fake_destroy}; fake f = {{0}}; fgo_gamepad *a, *b; fgo_gamepad_state x, y; fgo_gamepad_info ix, iy; SAME(!c_fgo_gamepad_create_impl("a backend with a long name", &ops, &f, &a) && !fgo_gamepad_create_impl("a backend with a long name", &ops, &f, &b));
      for (int i = 0; i < 500; ++i) { f.s = some_pad(); memset(&ix, 0, sizeof ix); iy = ix; SAME(!c_fgo_gamepad_poll(a, i, &x) && !fgo_gamepad_poll(b, i, &y) && !memcmp(&x, &y, sizeof x) && !c_fgo_gamepad_get_info(a, &ix) && !fgo_gamepad_get_info(b, &iy) && !memcmp(&ix, &iy, sizeof ix)); }
      c_fgo_gamepad_destroy(a); fgo_gamepad_destroy(b); SAME(destroyed == 2); }
    for (int i = 0; i < 100000; ++i) { fgo_gamepad_state x, y; const uint16_t b = (uint16_t)rnd(65536); int16_t v[4]; fill(v, sizeof v); if (!rnd(9)) v[0] = -32768; const uint8_t l = (uint8_t)rnd(256), r = (uint8_t)rnd(256);
        c_fgo_gamepad_from_xinput(b, l, r, v[0], v[1], v[2], v[3], &x); fgo_gamepad_from_xinput(b, l, r, v[0], v[1], v[2], v[3], &y); SAME(!memcmp(&x, &y, sizeof x)); }
    SAME(good > 100000 && bad > 5000); printf("input: %lu good, %lu refused\n", good, bad);
}

/* ---- small ones ---- */
static void small(void) {
    fgo_cpu_topology a, b; memset(&a, 0, sizeof a); b = a; char x[300], y[300]; SAME(c_fgo_cpu_topology_read(&a) == fgo_cpu_topology_read(&b) && !memcmp(&a, &b, sizeof a));
    c_fgo_cpu_topology_describe(&a, x, sizeof x); fgo_cpu_topology_describe(&b, y, sizeof y); SAME(!strcmp(x, y)); puts(y);
    for (int i = 0; i < 2000; ++i) { memset(&a, 0, sizeof a); a.count = rnd(65); a.cores = rnd(64); a.ignored = rnd(2); a.classes = (uint8_t)rnd(4); a.top_class = (uint8_t)rnd(3); for (uint32_t k = 0; k < a.count; ++k) a.cpu[k] = (fgo_cpu_logical){(uint8_t)k, (uint8_t)(k / 2), (uint8_t)rnd(3), (uint8_t)rnd(2)};
        uint32_t p[3], q[3]; c_fgo_cpu_topology_counts(&a, p, p + 1, p + 2); fgo_cpu_topology_counts(&a, q, q + 1, q + 2); const uint32_t room = 1 + rnd(200);
        memset(x, 0, sizeof x); memset(y, 0, sizeof y); c_fgo_cpu_topology_describe(&a, x, room); fgo_cpu_topology_describe(&a, y, room);
        SAME(!memcmp(p, q, sizeof p) && !strcmp(x, y) && c_fgo_cpu_topology_top_mask(&a, 0) == fgo_cpu_topology_top_mask(&a, 0) && c_fgo_cpu_topology_top_mask(&a, 1) == fgo_cpu_topology_top_mask(&a, 1)); }
    static const char *const modes[] = {NULL, "", "auto", "hdtv720", "hdtv1080", "wqhd", "wxga3", "uhd", "wxga", "wuxga", "4k"}; static const uint32_t sizes[] = {0, 720, 800, 1079, 1080, 1280, 1919, 1920, 2160, 3840};
    for (int m = 0; m < 11; ++m) for (int w = 0; w < 10; ++w) for (int h = 0; h < 10; ++h) { fgo_render_mode p = {"", 0, 0}, q = p; SAME(c_fgo_render_mode_select(modes[m], sizes[w], sizes[h], &p) == fgo_render_mode_select(modes[m], sizes[w], sizes[h], &q) && !strcmp(p.name, q.name) && p.width == q.width && p.height == q.height); }
    for (int i = 0; i < 3000; ++i) { static int16_t in[4 * 256], p[512], q[512]; fill(in, sizeof in); if (rnd(2)) in[rnd(512)] = -32768; const uint32_t ch = rnd(9) ? 2 + 2 * rnd(2) : rnd(6), n = rnd(257), pair = rnd(2), v = rnd(4) ? rnd(101) : rnd(2) ? 100 : 101;
        memset(p, 0, sizeof p); memset(q, 0, sizeof q); SAME(c_fgo_audio_take_pair(in, ch, n, pair, v, p) == fgo_audio_take_pair(in, ch, n, pair, v, q) && !memcmp(p, q, sizeof p)); }
    for (int i = 0; i < 3000; ++i) { static uint8_t bytes[64]; fgo_guest_memory m = {rnd(5) ? bytes : NULL, rnd(5) ? 64 : 0, rnd(20) ? rnd(2) : 2}; uint8_t *p = NULL, *q = NULL; const uint64_t at = rnd(9) ? rnd(80) : UINT64_MAX - rnd(3), n = rnd(9) ? rnd(80) : UINT64_MAX - rnd(80); const uint32_t w = rnd(20) ? rnd(2) : 2;
        SAME(c_fgo_guest_span(&m, at, n, w, &p) == fgo_guest_span(&m, at, n, w, &q) && p == q); }
    puts("processor, display modes, sound, guest span: same");
}

/* ---- runtime ---- */
typedef struct { int rust; fgo_runtime *r; uint32_t id, answers[3]; uint64_t *trace; } service_;
static uint64_t traces[2]; static uint32_t logged[2];
#define R(s, f) ((s)->rust ? fgo_runtime_##f : c_fgo_runtime_##f)
static void note(service_ *s, uint32_t what) { *s->trace = *s->trace * 31 + s->id * 8 + what + 1;
    if (s->r) SAME(R(s, start)(s->r) == FGO_INVALID && R(s, poll)(s->r) == FGO_INVALID && R(s, stop)(s->r) == FGO_INVALID && R(s, destroy)(s->r) == FGO_INVALID); }
static fgo_status s_start(void *u) { service_ *s = u; note(s, 0); return s->answers[0]; }
static fgo_status s_ready(void *u) { service_ *s = u; note(s, 1); if (s->answers[1]) { --s->answers[1]; return FGO_UNAVAILABLE; } return s->answers[2]; }
static void s_stop(void *u) { note(u, 2); }
static void s_log(void *u, uint32_t severity, const char *m) { const int i = *(int *)u; ++logged[i]; for (; *m; ++m) traces[i] = traces[i] * 33 + (uint8_t)*m; traces[i] += severity; }
static fgo_status e_boot(void *u, fgo_runtime *r) { service_ *s = u; (void)r; note(s, 3); return s->answers[0]; }
static fgo_status e_step(void *u, fgo_runtime *r, uint32_t *next) { service_ *s = u; (void)r; note(s, 4); *next = s->answers[1] ? s->answers[1]-- > 40 ? 2 : 1 : 0; return s->answers[1] ? FGO_OK : s->answers[2]; }
static void e_shutdown(void *u, fgo_runtime *r) { (void)r; note(u, 5); }
static size_t body(const char *root, const char *name, char *out, size_t room) { /* a log without its times */
    char path[FGO_HOST_PATH_CAPACITY]; snprintf(path, sizeof path, "%s/%s", root, name); FILE *f = fopen(path, "rb"); size_t n = 0; if (!f) return 0; int c, in = 0, first = 1;
    while ((c = getc(f)) != EOF && n < room) { if (first && c == '[') in = 1; first = c == '\n'; if (!in) out[n++] = (char)c; if (c == ']') in = 0; } fclose(f); return n; }
static void runtime(const char *scratch) {
    static char base[3000], root[2][3200], data[3200]; good = bad = 0; SAME(!fgo_host_root(scratch, base));
    snprintf(data, sizeof data, "%s/%d/data", base, (int)getpid()); SAME(!fgo_host_directory(data, 1));
    { char path[3300]; snprintf(path, sizeof path, "%s/a.cfg", data); const char *text = "renderer.width=64\r\n\ttiming.target_fps=75 \n# x\nrenderer.backend=0"; SAME(!fgo_host_write(path, text, strlen(text), 0)); }
    for (int i = 0; i < 40000; ++i) { static const char *const names[] = {"runtime.version", "renderer.width", "renderer.height", "renderer.backend", "timing.target_fps", "x", ""}, *const values[] = {"1", "64", "4096", "4097", "3", "60", "99999999999", "4294967297", "", "-1", "0064"};
        char text[400]; char *p = text; for (uint32_t n = rnd(4); n; --n) p += sprintf(p, "%s%s%s%s%s%s", rnd(5) ? "" : " \t", names[rnd(30) ? rnd(5) : rnd(7)], rnd(40) ? "=" : " = ", values[rnd(6) ? rnd(6) : rnd(11)], rnd(6) ? "" : " ", rnd(6) ? "\n" : rnd(2) ? "\r\n" : "\n#c\n");
        if (!rnd(30)) { memset(p, 'a', 126 + rnd(4)); p += 126 + rnd(4); } if (p > text && !rnd(10)) text[rnd((uint32_t)(p - text))] = (char)rnd(256);
        fgo_runtime_config a = {0}, b = {0}; SAME(count(c_fgo_runtime_config_parse(text, (uint32_t)(p - text), &a)) == fgo_runtime_config_parse(text, (uint32_t)(p - text), &b) && !memcmp(&a, &b, sizeof a)); }
    for (int round = 0; round < 60; ++round) {
        fgo_runtime *r[2] = {NULL, NULL}; service_ s[2][9]; int which[2] = {0, 1}; memset(s, 0, sizeof s); traces[0] = traces[1] = 0; const uint32_t odd = rnd(12), slow = rnd(8);
        for (int k = 0; k < 2; ++k) { fgo_runtime_desc d; memset(&d, 0, sizeof d); snprintf(root[k], sizeof root[k], "%s/%d/%d%c", base, (int)getpid(), round, "cr"[k]);
            d.data_root_utf8 = data; d.writable_root_utf8 = odd == 1 ? data : odd == 2 ? "relative" : root[k]; d.config = (fgo_runtime_config){1, 128, 128, 0, odd == 3 ? 10 : 60}; d.startup_timeout_ns = odd == 4 ? 0 : slow ? UINT64_C(60000000000) : 1; d.diagnostics = (fgo_diagnostics){s_log, &which[k]};
            const fgo_status st = k ? fgo_runtime_create(&d, &r[1]) : c_fgo_runtime_create(&d, &r[0]); if (k) SAME(count(st) == (r[0] ? FGO_OK : FGO_INVALID)); }
        SAME(!r[0] == !r[1]); if (!r[0]) continue;
        const uint32_t services = rnd(10); int used = 0;
        for (uint32_t i = 0; i < services && i < 9; ++i) { const uint32_t a = rnd(15) ? 0 : 1 + rnd(4), n = rnd(3), z = rnd(15) ? 0 : 1 + rnd(4); fgo_status st[2]; char name[80]; sprintf(name, "s%u", rnd(20) ? i : 0); if (!rnd(40)) memset(name, 'n', 70), name[70] = 0;
            for (int k = 0; k < 2; ++k) { s[k][i] = (service_){k, r[k], i, {a, n, z}, &traces[k]}; const fgo_service v = {name, &s[k][i], s_start, s_ready, rnd(60) || 1 ? s_stop : NULL}; st[k] = R(&s[k][i], add_service)(r[k], &v); } SAME(count(st[0]) == st[1]); used += !st[0]; }
        for (int i = 0; i < 40; ++i) { fgo_status st[2]; static uint8_t x[2][300]; uint64_t n[2] = {7, 7}; static const char *const names[] = {"a.bin", "b/c.bin", "a.cfg", "../x", "NUL", "com1.txt", "com0.txt", "CONX", "con", "a//b", "a/", "/a", "a.", "a b", "q?", "", "aux.c", "lpt9", "lpt99", "\x7f"};
            const char *name = names[rnd(3) ? rnd(3) : rnd(20)]; const uint32_t place = rnd(20) ? rnd(4) : 9, what = rnd(8), size = rnd(300); memset(x, 0, sizeof x); fill(x[0], size); memcpy(x[1], x[0], size);
            char m[900], sub[70]; const uint32_t ml = rnd(9) ? rnd(60) : 760 + rnd(20), sl = rnd(9) ? 1 + rnd(9) : rnd(70); for (uint32_t c = 0; c < ml; ++c) m[c] = (char)(1 + rnd(255)); m[ml] = 0; for (uint32_t c = 0; c < sl; ++c) sub[c] = "abC9-_"[rnd(6)]; sub[sl] = 0; if (!rnd(20)) sub[0] = ' ';
            for (int k = 0; k < 2; ++k) { service_ *v = &s[k][0]; v->rust = k; st[k] = what == 0 ? R(v, write)(r[k], place, name, x[k], size) : what == 1 ? R(v, read)(r[k], place, name, x[k], size, &n[k]) : what == 2 ? R(v, save_read)(r[k], name, x[k], size, &n[k]) : what == 3 ? R(v, save_replace)(r[k], name, x[k], size) : what == 4 ? R(v, log)(r[k], place, sub, m) :
                what == 5 ? (i == 5 ? R(v, start)(r[k]) : R(v, poll)(r[k])) : R(v, poll)(r[k]); }
            SAME(count(st[0]) == st[1] && n[0] == n[1] && !memcmp(x[0], x[1], 300) && traces[0] == traces[1] && c_fgo_runtime_state(r[0]) == fgo_runtime_state(r[1]) && logged[0] == logged[1]);
            if (i == 8) SAME(count(c_fgo_runtime_start(r[0])) == fgo_runtime_start(r[1]) && traces[0] == traces[1]); }
        for (int i = 0; i < 6; ++i) { fgo_status st[2]; uint32_t steps[2] = {5, 5}; const uint32_t a = rnd(6) ? 0 : 1 + rnd(4), n = rnd(9) ? rnd(8) : 45, z = rnd(4) ? 0 : 2, max = rnd(12);
            for (int k = 0; k < 2; ++k) { service_ e = {k, r[k], 20, {a, n, z}, &traces[k]}; const fgo_core_api core = {1, &e, e_boot, e_step, e_shutdown}; st[k] = R(&e, execute)(r[k], &core, max, &steps[k]); } SAME(count(st[0]) == st[1] && steps[0] == steps[1] && traces[0] == traces[1]); }
        SAME(!memcmp(c_fgo_runtime_configuration(r[0]), fgo_runtime_configuration(r[1]), sizeof(fgo_runtime_config)) && fgo_runtime_input(r[1]) && fgo_runtime_deck(r[1]) && fgo_runtime_messages(r[1]) && !fgo_runtime_graphics(r[1]));
        { static fgo_guest_r4_extensions t; t.interface_version = 4; SAME(c_fgo_runtime_register_guest_r4_extensions(r[0], &t) == fgo_runtime_register_guest_r4_extensions(r[1], &t)); void **f = (void **)((char *)&t + 8); for (int i = 0; i < 9; ++i) f[i] = (void *)s_stop;
          SAME(sizeof t == 80 && c_fgo_runtime_register_guest_r4_extensions(r[0], &t) == fgo_runtime_register_guest_r4_extensions(r[1], &t) && c_fgo_runtime_guest_r4_extensions(r[0]) == fgo_runtime_guest_r4_extensions(r[1]));
          const fgo_status st = fgo_runtime_guest_r4_extensions(r[1]) ? FGO_UNAVAILABLE : 9; if (st != 9) SAME(c_fgo_runtime_destroy(r[0]) == st && fgo_runtime_destroy(r[1]) == st);
          SAME(!c_fgo_runtime_register_guest_r4_extensions(r[0], NULL) && !fgo_runtime_register_guest_r4_extensions(r[1], NULL)); }
        if (rnd(2)) SAME(c_fgo_runtime_stop(r[0]) == fgo_runtime_stop(r[1]) && c_fgo_runtime_state(r[0]) == fgo_runtime_state(r[1]));
        SAME(c_fgo_runtime_destroy(r[0]) == fgo_runtime_destroy(r[1]) && traces[0] == traces[1] && logged[0] == logged[1]);
        static char x[1 << 18], y[1 << 18]; const size_t a = body(root[0], "log/runtime.log", x, sizeof x), b = body(root[1], "log/runtime.log", y, sizeof y); SAME(a == b && a > 40 && !memcmp(x, y, a));
    }
    { fgo_runtime_config a = {0}, b = {0}; SAME(!c_fgo_runtime_config_load(data, "a.cfg", &a) && !fgo_runtime_config_load(data, "a.cfg", &b) && !memcmp(&a, &b, sizeof a) && b.target_fps == 75); SAME(c_fgo_runtime_config_load(data, "none", &a) == fgo_runtime_config_load(data, "none", &b) && c_fgo_runtime_config_load(NULL, "a.cfg", &a) == fgo_runtime_config_load(NULL, "a.cfg", &b)); }
    SAME(good > 5000 && bad > 5000); printf("runtime: %lu good, %lu refused\n", good, bad);
}
int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: devices_compare <absolute scratch directory>\n"); return 2; }
    devices(); input(); small(); runtime(argv[1]); puts("devices: C and Rust agree"); return 0;
}
