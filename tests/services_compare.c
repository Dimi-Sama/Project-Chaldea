/* The Rust services (src/runtime-rs: network_state, virtual_lan, cabinet_service, title_service, arcade_service) against the
   C ones: same answers, same errors, same events and counters, on random calls. No file or socket of the system is used. */
#define _CRT_SECURE_NO_WARNINGS
#include "virtual_lan.h"
#include "cabinet_service.h"
#include "title_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_network_state_configure)
ALSO_C(fgo_network_state_parse_lan)
ALSO_C(fgo_network_state_route)
ALSO_C(fgo_network_state_offline_datagram)
ALSO_C(fgo_network_state_offline_stream)
ALSO_C(fgo_virtual_lan_create)
ALSO_C(fgo_virtual_lan_destroy)
ALSO_C(fgo_virtual_lan_node_add)
ALSO_C(fgo_virtual_lan_stats_get)
ALSO_C(fgo_virtual_lan_interrupt)
ALSO_C(fgo_vlan_socket)
ALSO_C(fgo_vlan_close)
ALSO_C(fgo_vlan_bind)
ALSO_C(fgo_vlan_listen)
ALSO_C(fgo_vlan_connect)
ALSO_C(fgo_vlan_accept)
ALSO_C(fgo_vlan_send)
ALSO_C(fgo_vlan_receive)
ALSO_C(fgo_vlan_receive_from)
ALSO_C(fgo_vlan_send_to)
ALSO_C(fgo_vlan_select)
ALSO_C(fgo_vlan_option_set)
ALSO_C(fgo_vlan_option_get)
ALSO_C(fgo_vlan_keepalive_set)
ALSO_C(fgo_vlan_nonblocking_set)
ALSO_C(fgo_vlan_local_name)
ALSO_C(fgo_vlan_peer_name)
ALSO_C(fgo_vlan_shutdown)
ALSO_C(fgo_cabinet_service_create)
ALSO_C(fgo_cabinet_service_destroy)
ALSO_C(fgo_cabinet_service_query_boundary)
ALSO_C(fgo_cabinet_service_request_diagnostic_startup_dependency_skip)
ALSO_C(fgo_title_service_close)
ALSO_C(fgo_title_service_open)
ALSO_C(fgo_title_get_title_setting)
ALSO_C(fgo_title_dispatch)
ALSO_C(fgo_title_profile_open)
ALSO_C(fgo_title_profile_save)
ALSO_C(fgo_title_profile_load)
ALSO_C(fgo_title_profile_close)
ALSO_C(fgo_credit_configuration_validate)
ALSO_C(fgo_arcade_subsystem_class)
ALSO_C(fgo_arcade_subsystem_name)
ALSO_C(fgo_arcade_service_create)
ALSO_C(fgo_arcade_service_destroy)
ALSO_C(fgo_arcade_service_machine)
ALSO_C(fgo_arcade_service_request)
ALSO_C(fgo_arcade_service_stats_get)
ALSO_C(fgo_arcade_service_start_parameters)
ALSO_C(fgo_arcade_service_backup_layout)
ALSO_C(fgo_arcade_service_backup_read)
ALSO_C(fgo_arcade_service_backup_write)
ALSO_C(fgo_arcade_local_create)
static uint64_t seed = 0x9e3779b97f4a7c15u;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
#define SAME(test) do { if (!(test)) { fprintf(stderr, "C and Rust differ, line %d: %s\n", __LINE__, #test); exit(1); } } while (0)
static unsigned long good, bad;
static void count(int ok) { if (ok) ++good; else ++bad; }

/* ---- network state ---- */
static void network(void) {
    good = bad = 0;
    for (unsigned k = 0; k < 200000; ++k) {
        static const uint8_t firsts[] = {10, 172, 192, 127, 0, 11}, seconds[] = {168, 16, 31, 15, 32, 0};
        char route[80], text[40]; fgo_network_state x, y; fgo_network_state_desc d = {rnd(20) ? 2 : rnd(4), rnd(10) ? 1 : rnd(3), rnd(4) ? route : NULL, {0}, 0};
        uint32_t n = rnd(10) ? rnd(12) : rnd(70); for (uint32_t i = 0; i < n; ++i) route[i] = rnd(400) ? "abcz019._-"[rnd(10)] : (char)rnd(256);
        route[n] = 0;
        if (rnd(4)) { d.lan_address[0] = firsts[rnd(6)]; d.lan_address[1] = rnd(3) ? seconds[rnd(6)] : (uint8_t)rnd(256); d.lan_address[2] = (uint8_t)rnd(256); d.lan_address[3] = rnd(5) ? (uint8_t)rnd(256) : rnd(2) ? 255 : 0; d.lan_prefix_bits = rnd(8) ? 8 + rnd(23) : rnd(40); }
        memset(&x, 0x5a, sizeof x); y = x;
        fgo_status st = c_fgo_network_state_configure(&d, &x); SAME(st == fgo_network_state_configure(&d, &y) && !memcmp(&x, &y, sizeof x)); count(!st);
        if (!st) {
            const char *p = NULL, *q = NULL; st = c_fgo_network_state_route(&x, &p); SAME(st == fgo_network_state_route(&y, &q) && (st || !strcmp(p, q)));
            x.mode = y.mode = rnd(2);
            for (int s = 0; s < 2; ++s) { const int32_t f = rnd(5) ? 2 : (int32_t)rnd(30), t = (int32_t)rnd(4), r = rnd(2) ? 0 : rnd(2) ? 6 : 17; uint64_t v = 1, w = 1; int32_t e = 3, g = 3;
                st = s ? c_fgo_network_state_offline_stream(&x, f, t, r, &v, &e) : c_fgo_network_state_offline_datagram(&x, f, t, r, &v, &e);
                SAME(st == (s ? fgo_network_state_offline_stream(&y, f, t, r, &w, &g) : fgo_network_state_offline_datagram(&y, f, t, r, &w, &g)) && v == w && e == g); count(!st); }
        }
        sprintf(text, "%u.%u.%u.%u/%u", rnd(300), rnd(256), rnd(256), rnd(256), rnd(34));
        for (uint32_t i = rnd(3); i; --i) text[rnd((uint32_t)strlen(text) + 1)] = rnd(6) ? "0123456789./ "[rnd(13)] : 0;
        { uint8_t a[4] = {9, 9, 9, 9}, b[4] = {9, 9, 9, 9}; uint32_t p = 7, q = 7; text[39] = 0; st = c_fgo_network_state_parse_lan(text, a, &p); SAME(st == fgo_network_state_parse_lan(text, b, &q) && !memcmp(a, b, 4) && p == q); count(!st); }
    }
    SAME(good > 50000 && bad > 50000); printf("network state: %lu good, %lu refused\n", good, bad);
}

/* ---- virtual LAN: every call is made on both segments; the events of both must be the same ---- */
typedef struct { uint64_t hash; unsigned long events; fgo_vlan_event last; } log_;
static void on_event(void *user, const fgo_vlan_event *e) {
    log_ *l = user; const uint8_t *p = (const uint8_t *)e; for (size_t i = 0; i < sizeof *e; ++i) l->hash = (l->hash ^ p[i]) * 1099511628211u; ++l->events; l->last = *e;
}
static fgo_vlan_endpoint somewhere(void) {
    static const uint8_t to[][4] = {{0, 0, 0, 0}, {127, 0, 0, 1}, {127, 3, 2, 1}, {192, 168, 92, 11}, {192, 168, 92, 12}, {192, 168, 92, 255}, {255, 255, 255, 255}, {192, 168, 92, 77}, {10, 0, 0, 1}};
    fgo_vlan_endpoint e; memcpy(e.address, to[rnd(4) ? rnd(6) : rnd(9)], 4); e.port = (uint16_t)(rnd(12) ? 30000 + rnd(4) : rnd(2) ? 0 : 49152 + rnd(6)); return e;
}
#define BOTH(type, name, ...) type vc = c_##name(c, __VA_ARGS__, &ec), vr = name(r, __VA_ARGS__, &er); SAME(vc == vr && ec == er); count(!ec)
static void lan(void) {
    unsigned long events = 0; uint64_t accepted = 0, received = 0, moved = 0; good = bad = 0;
    for (unsigned round = 0; round < 60; ++round) {
        log_ lc = {14695981039346656037u, 0, {0}}, lr = lc; fgo_virtual_lan *c = NULL, *r = NULL; uint64_t s[160]; uint32_t ns = 0;
        fgo_virtual_lan_desc d = {1, {192, 168, 92, 0}, 24, on_event, &lc}; SAME(!c_fgo_virtual_lan_create(&d, &c)); d.trace_user = &lr; SAME(!fgo_virtual_lan_create(&d, &r));
        for (uint8_t n = 11; n < 13; ++n) { const uint8_t a[4] = {192, 168, 92, n}; uint32_t x, y; SAME(!c_fgo_virtual_lan_node_add(c, a, &x) && !fgo_virtual_lan_node_add(r, a, &y) && x == y); }
        for (unsigned k = 0; k < 6000; ++k) {
            int32_t ec = 0, er = 0; static uint8_t data[70000], x[70000], y[70000]; const uint64_t h = ns && rnd(200) ? s[rnd(ns)] : rnd(2) ? 0 : 0x100 + 4 * rnd(100);
            const int32_t bytes = (int32_t)(rnd(12) ? rnd(200) : rnd(70000)), room = (int32_t)(rnd(3) ? sizeof x : rnd(120));
            data[rnd(200)] = (uint8_t)rnd(256);
            switch (rnd(20)) {
            case 0: case 1: { if (ns >= 24 && rnd(30)) break; const int32_t f = rnd(30) ? 2 : 23, t = (int32_t)(rnd(30) ? 1 + rnd(2) : rnd(5)), p = rnd(10) ? 0 : rnd(2) ? 6 : 17; const uint32_t node = rnd(30) ? rnd(2) : 5;
                BOTH(uint64_t, fgo_vlan_socket, node, f, t, p); if (vc != UINT64_MAX && ns < 150) { s[ns++] = vc; SAME(!c_fgo_vlan_nonblocking_set(c, vc, 1, &ec) && !fgo_vlan_nonblocking_set(r, vc, 1, &er)); } break; }
            case 2: { if (rnd(4)) break; BOTH(int32_t, fgo_vlan_close, h); for (uint32_t i = 0; i < ns; ++i) if (s[i] == h) { s[i] = s[--ns]; break; } break; }
            case 3: { const fgo_vlan_endpoint e = somewhere(); BOTH(int32_t, fgo_vlan_bind, h, &e); break; }
            case 4: { const int32_t depth = (int32_t)rnd(6) - 1; BOTH(int32_t, fgo_vlan_listen, h, depth); break; }
            case 5: case 6: case 7: { const fgo_vlan_endpoint e = somewhere(); BOTH(int32_t, fgo_vlan_connect, h, &e); break; }
            case 8: case 9: { fgo_vlan_endpoint p = {{1}, 1}, q = p; const uint64_t vc = c_fgo_vlan_accept(c, h, &p, &ec), vr = fgo_vlan_accept(r, h, &q, &er); SAME(vc == vr && ec == er && !memcmp(&p, &q, sizeof p)); count(!ec);
                if (vc != UINT64_MAX && ns < 150) { s[ns++] = vc; SAME(!c_fgo_vlan_nonblocking_set(c, vc, 1, &ec) && !fgo_vlan_nonblocking_set(r, vc, 1, &er)); } break; }
            case 10: case 11: { BOTH(int32_t, fgo_vlan_send, h, data, bytes); break; }
            case 12: case 13: { memset(x, 0, 200); memset(y, 0, 200); const int32_t vc = c_fgo_vlan_receive(c, h, x, room, &ec), vr = fgo_vlan_receive(r, h, y, room, &er); SAME(vc == vr && ec == er && !memcmp(x, y, vc > 200 ? (size_t)vc : 200)); count(!ec); break; }
            case 14: case 15: { const fgo_vlan_endpoint e = somewhere(); BOTH(int32_t, fgo_vlan_send_to, h, data, bytes, &e); break; }
            case 16: { fgo_vlan_endpoint p = {{1}, 1}, q = p; memset(x, 0, 200); memset(y, 0, 200); const int32_t vc = c_fgo_vlan_receive_from(c, h, x, room, &p, &ec), vr = fgo_vlan_receive_from(r, h, y, room, &q, &er); SAME(vc == vr && ec == er && !memcmp(&p, &q, sizeof p) && !memcmp(x, y, vc > 200 ? (size_t)vc : 200)); count(!ec); break; }
            case 17: { static const int32_t options[] = {FGO_VLAN_OPT_KEEPALIVE, FGO_VLAN_OPT_BROADCAST, FGO_VLAN_OPT_BROADCAST, FGO_VLAN_OPT_SEND_BUFFER, FGO_VLAN_OPT_RECEIVE_BUFFER, 4};
                const int32_t level = rnd(20) ? 0xffff : 6, o = options[rnd(6)]; const uint32_t v = o == FGO_VLAN_OPT_RECEIVE_BUFFER ? (rnd(10) ? 1 + rnd(3000) : rnd(2) ? 0 : 2000000) : rnd(3); uint32_t p = 3, q = 3;
                BOTH(int32_t, fgo_vlan_option_set, h, level, o, v); ec = er = 0;
                SAME(c_fgo_vlan_option_get(c, h, level, o, &p, &ec) == fgo_vlan_option_get(r, h, level, o, &q, &er) && ec == er && p == q);
                SAME(c_fgo_vlan_keepalive_set(c, h, v, 5000, 3000, &ec) == fgo_vlan_keepalive_set(r, h, v, 5000, 3000, &er) && ec == er); break; }
            case 18: { if (rnd(3)) { fgo_vlan_endpoint p = {{1}, 1}, q = p; const int peer = (int)rnd(2);
                    SAME((peer ? c_fgo_vlan_peer_name(c, h, &p, &ec) : c_fgo_vlan_local_name(c, h, &p, &ec)) == (peer ? fgo_vlan_peer_name(r, h, &q, &er) : fgo_vlan_local_name(r, h, &q, &er)) && ec == er && !memcmp(&p, &q, sizeof p)); count(!ec); break; }
                const int32_t how = rnd(10) ? (int32_t)rnd(3) : 7; BOTH(int32_t, fgo_vlan_shutdown, h, how); break; }
            default: { uint64_t a[2][64], b[2][64]; uint32_t n[2], m[2]; for (int w = 0; w < 2; ++w) { n[w] = m[w] = rnd(ns < 60 ? ns + 1 : 60); for (uint32_t i = 0; i < n[w]; ++i) a[w][i] = b[w][i] = rnd(400) ? s[rnd(ns)] : 1; }
                const uint64_t wait = rnd(300) ? 0 : 1000000;
                const int32_t vc = c_fgo_vlan_select(c, a[0], &n[0], a[1], &n[1], wait, &ec), vr = fgo_vlan_select(r, b[0], &m[0], b[1], &m[1], wait, &er); SAME(vc == vr && ec == er && n[0] == m[0] && n[1] == m[1]);
                for (int w = 0; w < 2; ++w) SAME(!memcmp(a[w], b[w], 8 * n[w])); count(!ec); }
            }
            if (lc.hash != lr.hash) for (int w = 0; w < 2; ++w) { const fgo_vlan_event *e = w ? &lr.last : &lc.last;
                fprintf(stderr, "%s event %lu: kind %u result %d error %d bytes %u of %u other %llu\n", w ? "Rust" : "C", w ? lr.events : lc.events, e->kind, e->result, e->error, e->data_bytes, e->bytes, (unsigned long long)e->other_socket); }
            SAME(lc.events == lr.events && lc.hash == lr.hash);
        }
        fgo_virtual_lan_stats x, y; int32_t ec = 0, er = 0; uint64_t fc, fr; memset(&x, 0, sizeof x); memset(&y, 0, sizeof y);
        /* a stopped segment: a wait ends at once */
        fc = c_fgo_vlan_socket(c, 0, 2, 2, 0, &ec); fr = fgo_vlan_socket(r, 0, 2, 2, 0, &er); SAME(fc == fr);
        c_fgo_virtual_lan_interrupt(c); fgo_virtual_lan_interrupt(r);
        if (fc != UINT64_MAX) { const fgo_vlan_endpoint own = {{0}, 0}; uint8_t byte; SAME(c_fgo_vlan_bind(c, fc, &own, &ec) == fgo_vlan_bind(r, fr, &own, &er) && c_fgo_vlan_receive(c, fc, &byte, 1, &ec) == fgo_vlan_receive(r, fr, &byte, 1, &er) && ec == er && er == FGO_VLAN_EINTR); }
        SAME(!c_fgo_virtual_lan_stats_get(c, &x) && !fgo_virtual_lan_stats_get(r, &y) && !memcmp(&x, &y, sizeof x));
        { uint32_t p = 0, q = 0; SAME(!c_fgo_virtual_lan_destroy(c, &p) && !fgo_virtual_lan_destroy(r, &q) && p == q); }
        events += lr.events;
        accepted += y.streams_accepted; received += y.datagrams_received; moved += y.stream_bytes_received;
    }
    printf("virtual LAN: %lu calls done, %lu failed, %lu events; %llu streams accepted, %llu datagrams and %llu stream bytes received\n", good, bad, events,
           (unsigned long long)accepted, (unsigned long long)received, (unsigned long long)moved);
    SAME(good > 50000 && bad > 50000 && accepted > 300 && received > 300 && moved > 100000);
}

/* ---- arcade service ---- */
static uint64_t the_time;
static uint64_t clock_(void *user) { (void)user; return the_time; }
static void arcade(void) {
    good = bad = 0;
    for (unsigned round = 0; round < 3000; ++round) {
        fgo_arcade_service *c = NULL, *r = NULL; static const char *const texts[] = {NULL, "", "jpn", "SDEJ", "too long for any of them", "a\nb"};
        fgo_arcade_local_desc d; memset(&d, 0, sizeof d);
        d.interface_version = rnd(60) ? 1 : 2; d.boot_clock = rnd(60); d.player_count = rnd(40) ? 1 + rnd(4) : rnd(9); d.language = texts[rnd(20) ? rnd(3) : rnd(6)]; d.game_id = texts[rnd(20) ? 3 : rnd(6)];
        d.display_width = rnd(60) ? 1920 : 0; d.display_height = 1080; if (rnd(3)) d.monotonic_ns = clock_;
        if (rnd(2)) { d.network.version = 2; d.network.mode = rnd(2); d.network.local_title_route = rnd(2) ? "local" : NULL; }
        if (rnd(3)) { d.credit_configuration.version = 1; d.credit_configuration.coin_to_credit = 1 + rnd(rnd(20) ? 2 : 4); d.credit_configuration.free_play = rnd(8) ? 1 : 0; d.credit_configuration.game_cost = rnd(11); }
        d.local_play_session = rnd(3); d.local_free_play = rnd(20) ? d.credit_configuration.free_play : rnd(3);
        fgo_status st = c_fgo_arcade_local_create(&d, &c); SAME(st == fgo_arcade_local_create(&d, &r)); count(!st);
        SAME(c_fgo_credit_configuration_validate(&d.credit_configuration) == fgo_credit_configuration_validate(&d.credit_configuration));
        if (st) continue;
        for (unsigned k = 0; k < 120; ++k) {
            uint8_t info[600]; fgo_arcade_request q = {rnd(6) ? (uint32_t[]){0, 1, 2, 2, 7, 8, 8}[rnd(7)] : rnd(19), rnd(4), info, rnd(4) ? 8 : rnd(3) ? 4 : rnd(12)}; fgo_arcade_reply p = {77}, a = {77};
            for (uint32_t i = 0; i < sizeof info; ++i) info[i] = rnd(3) ? (uint8_t)rnd(3) : rnd(40) ? 0 : (uint8_t)rnd(256);
            the_time += (uint64_t)rnd(20) * 1000000000u;
            if (q.subsystem == 2 && rnd(3)) { /* a set-up that is mostly right */
                const uint32_t n = 1 + rnd(rnd(8) ? 6 : 66); q.task = 0; memset(info, 0, 16); info[0] = "SGa"[rnd(20) ? rnd(2) : 2]; info[2] = '1'; if (rnd(2)) info[4] = 'X'; memcpy(info + 12, &n, 4); q.info_bytes = 16 + 8 * n - (rnd(20) ? 0 : 1);
                for (uint32_t i = 0; i < n; ++i) { uint32_t size = rnd(300) ? 1 + rnd(40) : 0; memcpy(info + 16 + 8 * i + 4, &size, 4); } }
            st = c_fgo_arcade_service_request(c, &q, &p); SAME(st == fgo_arcade_service_request(r, &q, &a) && p.succeeded == a.succeeded); count(!st);
            uint32_t n = 9, m = 9, sizes[64], other[64]; memset(sizes, 0, sizeof sizes); memset(other, 0, sizeof other);
            st = c_fgo_arcade_service_backup_layout(c, &n, sizes); SAME(st == fgo_arcade_service_backup_layout(r, &m, other) && n == m && n <= 64 && !memcmp(sizes, other, 4 * n)); /* C leaves sizes of an older, longer set-up after them */
            if (n) { uint8_t x[64] = {0}, y[64] = {0}; const uint32_t i = rnd(20) ? rnd(n) : rnd(70), bytes = i < 64 && sizes[i] <= 64 && rnd(20) ? sizes[i] : rnd(64);
                st = rnd(2) ? c_fgo_arcade_service_backup_write(c, i, info, bytes) : 99; if (st != 99) SAME(st == fgo_arcade_service_backup_write(r, i, info, bytes));
                st = c_fgo_arcade_service_backup_read(c, i, x, bytes); SAME(st == fgo_arcade_service_backup_read(r, i, y, bytes) && !memcmp(x, y, sizeof x)); count(!st); }
            if (!rnd(6)) {
                static const char *const pieces[] = {"{\"lan_install\":{\"enable\":true,\"server\":true}}", "{\"a\":[1,2,{\"b\":\"x\\\"y\"}],\"lan_install\" : { \"server\":false, \"enable\":true , \"z\":null}, \"c\":-1.5e3}",
                    "{\"lan_install\":{\"enable\":false}}", "{}", " { } ", "{\"lan_install\":{}}", "{\"allnet_auth\":{\"enable\":true}}", "{\"lan_install\":{\"enable\":true},\"lan_install\":{\"enable\":true}}", "[1]"};
                char json[200]; strcpy(json, pieces[rnd(9)]); const uint32_t len = (uint32_t)strlen(json);
                if (rnd(2)) for (uint32_t i = 1 + rnd(2); i; --i) json[rnd(len)] = "{}[]\":,\\ tae1\n"[rnd(14)];
                const uint64_t take = rnd(10) ? len : rnd(len + 1);
                st = c_fgo_arcade_service_start_parameters(c, json, take); SAME(st == fgo_arcade_service_start_parameters(r, json, take)); count(!st); }
            { fgo_arcade_machine x, y; memset(&x, 0, sizeof x); memset(&y, 0, sizeof y); SAME(!c_fgo_arcade_service_machine(c, &x) && !fgo_arcade_service_machine(r, &y) && !memcmp(&x, &y, sizeof x));
              SAME(!y.machine_identity_available && !y.network_authentication_available); }
            { fgo_arcade_service_stats x, y; memset(&x, 0, sizeof x); memset(&y, 0, sizeof y); SAME(!c_fgo_arcade_service_stats_get(c, &x) && !fgo_arcade_service_stats_get(r, &y) && !memcmp(&x, &y, sizeof x)); }
        }
        SAME(!c_fgo_arcade_service_destroy(c) && !fgo_arcade_service_destroy(r));
    }
    for (uint32_t i = 0; i < 20; ++i) { const char *x = c_fgo_arcade_subsystem_name(i), *y = fgo_arcade_subsystem_name(i); SAME(c_fgo_arcade_subsystem_class(i) == fgo_arcade_subsystem_class(i) && !x == !y && (!x || !strcmp(x, y))); }
    /* the protected ones are refused whatever is asked */
    { fgo_arcade_local_desc d; fgo_arcade_service *r = NULL; memset(&d, 0, sizeof d); d.interface_version = 1; d.boot_clock = 1; d.player_count = 1; d.display_width = d.display_height = 1; SAME(!fgo_arcade_local_create(&d, &r));
      for (uint32_t i = 0; i < 17; ++i) if (fgo_arcade_subsystem_class(i) == FGO_ARCADE_CLASS_PROTECTED) for (uint32_t t = 0; t < 50; ++t) { const uint8_t info[64] = {1}; const fgo_arcade_request q = {i, t, info, 64}; fgo_arcade_reply a = {77}; SAME(fgo_arcade_service_request(r, &q, &a) == FGO_UNAVAILABLE && a.succeeded == 77); }
      SAME(!fgo_arcade_service_destroy(r)); }
    SAME(good > 100000 && bad > 50000); printf("arcade service: %lu answered, %lu refused\n", good, bad);
}

/* ---- cabinet boundary ---- */
static void cabinet(void) {
    good = bad = 0; static char full[200]; memset(full, 'x', 120);
    for (uint32_t len = 0; len < 100; ++len) for (uint32_t mode = 0; mode < 5; ++mode) for (uint32_t version = 0; version < 3; ++version) for (int label = 0; label < 3; ++label) {
        char text[200]; memcpy(text, full, sizeof text); text[len] = 0; if (label == 1 && len) text[len / 2] = '\n';
        fgo_cabinet_service *c = NULL, *r = NULL; const fgo_cabinet_service_desc d = {version, mode, label == 2 ? NULL : text};
        fgo_status st = c_fgo_cabinet_service_create(&d, &c); SAME(st == fgo_cabinet_service_create(&d, &r)); count(!st); if (st) continue;
        fgo_cabinet_boundary_report x, y; SAME(c_fgo_cabinet_service_query_boundary(c, &x) == FGO_UNAVAILABLE && fgo_cabinet_service_query_boundary(r, &y) == FGO_UNAVAILABLE && !memcmp(&x, &y, sizeof x) && !y.realDependencySatisfied);
        for (uint32_t scope = 0; scope < 3; ++scope) { const fgo_cabinet_diagnostic_request q = {1 + (len & 1), scope}; fgo_cabinet_diagnostic_decision a, b; memset(&a, 1, sizeof a); b = a;
            st = c_fgo_cabinet_service_request_diagnostic_startup_dependency_skip(c, &q, &a); SAME(st == fgo_cabinet_service_request_diagnostic_startup_dependency_skip(r, &q, &b) && !memcmp(&a, &b, sizeof a)); }
        SAME(!c_fgo_cabinet_service_destroy(c) && !fgo_cabinet_service_destroy(r));
    }
    SAME(good > 100 && bad > 1000); printf("cabinet boundary: %lu made, %lu refused\n", good, bad);
}

/* ---- title lists and record ---- */
typedef struct { uint8_t data[4000]; uint64_t bytes; int busy_seen; fgo_title_profile_repository *own; int rust; } shelf;
static fgo_status shelf_read(void *u, const char *key, void *out, uint64_t capacity, uint64_t *bytes) {
    shelf *s = u; uint64_t n; SAME(!strcmp(key, "title.profile"));
    s->busy_seen += (s->rust ? fgo_title_profile_load(s->own, out, 1, &n) : c_fgo_title_profile_load(s->own, out, 1, &n)) == FGO_INVALID; /* no call back in */
    if (!s->bytes) return FGO_UNAVAILABLE;
    if (s->bytes > capacity) return FGO_INVALID;
    memcpy(out, s->data, s->bytes); *bytes = s->bytes; return FGO_OK;
}
static fgo_status shelf_write(void *u, const char *key, const void *data, uint64_t bytes) { shelf *s = u; SAME(!strcmp(key, "title.profile")); if (bytes > sizeof s->data) return FGO_IO_ERROR; memcpy(s->data, data, bytes); s->bytes = bytes; return FGO_OK; }
static void same_list(const fgo_title_list *x, const fgo_title_list *y) { SAME(x->count == y->count && !x->rows == !y->rows); for (uint32_t i = 0; i < x->count; ++i) SAME(x->rows[i].bytes == y->rows[i].bytes && !memcmp(x->rows[i].data, y->rows[i].data, x->rows[i].bytes)); }
static void title(void) {
    static fgo_title_row rows[1300]; static uint8_t text[5000]; good = bad = 0;
    for (size_t i = 0; i < sizeof text; ++i) text[i] = (uint8_t)rnd(256);
    for (unsigned k = 0; k < 3000; ++k) {
        for (uint32_t i = 0; i < 1300; ++i) rows[i] = (fgo_title_row){text + rnd(4000), 1 + rnd(40)};
        if (!rnd(8)) rows[rnd(600)] = (fgo_title_row){rnd(2) ? NULL : text, rnd(3) ? 0 : 70000};
        fgo_title_desc d = {rnd(40) ? 1 : 2, 1, rnd(20) ? "2026-12-24 00:00:00" : (const char *[]){NULL, "", "a\tb", "0123456789012345678901234567890123456789012345678901234567890123456789"}[rnd(4)], {{0}}};
        for (int t = 0; t < 3; ++t) d.tables[t] = (fgo_title_table){rnd(60) ? 1 : rnd(3), rnd(40) ? rnd(1300) : 0, rnd(80) ? rows : NULL};
        fgo_title_service *c = NULL, *r = NULL; fgo_status st = c_fgo_title_service_open(&d, &c); SAME(st == fgo_title_service_open(&d, &r) && !c == !r); count(!st); if (st) continue;
        for (int i = 0; i < 20; ++i) { fgo_title_setting_request q; memset(&q, 0, sizeof q); q.req_title_type = (int32_t)rnd(5) - 1; q.received_size = rnd(10) ? (int64_t)rnd(1400) : -(int64_t)rnd(9); fgo_title_setting_response x, y;
            const char *command = rnd(10) ? "get_title_setting" : "login"; memset(&x, 0, sizeof x); memset(&y, 0, sizeof y);
            st = c_fgo_title_dispatch(c, command, &q, &x); SAME(st == fgo_title_dispatch(r, command, &q, &y) && x.cmd_result == y.cmd_result && x.is_completed == y.is_completed && !x.last_cache_load_time == !y.last_cache_load_time);
            if (!st) SAME(!strcmp(x.last_cache_load_time, y.last_cache_load_time));
            same_list(&x.title_word_setting_list, &y.title_word_setting_list); same_list(&x.title_plate_setting_list, &y.title_plate_setting_list); same_list(&x.title_integrated_setting_list, &y.title_integrated_setting_list); }
        c_fgo_title_service_close(c); fgo_title_service_close(r);
    }
    for (unsigned k = 0; k < 3000; ++k) {
        static shelf a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); b.rust = 1;
        fgo_title_profile_desc d = {rnd(40) ? 1 : 2, rnd(40), rnd(20) ? rnd(3000) : 2000000, {&a, shelf_read, rnd(40) ? shelf_write : NULL}};
        fgo_status st = c_fgo_title_profile_open(&d, &a.own); d.storage.user = &b; SAME(st == fgo_title_profile_open(&d, &b.own)); count(!st); if (st) continue;
        for (int i = 0; i < 10; ++i) { static uint8_t x[5000], y[5000]; uint64_t n = 5, m = 5; const uint64_t size = rnd(3500), room = rnd(4) ? 5000 : rnd(3000); memset(x, 0, sizeof x); memset(y, 0, sizeof y);
            st = c_fgo_title_profile_save(a.own, size ? text : NULL, size); SAME(st == fgo_title_profile_save(b.own, size ? text : NULL, size) && a.bytes == b.bytes && !memcmp(a.data, b.data, a.bytes)); count(!st);
            if (a.bytes && !rnd(3)) { const uint32_t at = rnd(rnd(2) ? 24 : (uint32_t)a.bytes); a.data[at] = b.data[at] = (uint8_t)(a.data[at] ^ (1 + rnd(255))); }
            st = c_fgo_title_profile_load(a.own, x, room, &n); SAME(st == fgo_title_profile_load(b.own, y, room, &m) && n == m && !memcmp(x, y, sizeof x) && a.busy_seen == b.busy_seen); count(!st); }
        SAME(b.busy_seen == 10 && !c_fgo_title_profile_close(a.own) && !fgo_title_profile_close(b.own));
    }
    SAME(good > 10000 && bad > 5000); printf("title service: %lu good, %lu refused\n", good, bad);
}

int main(void) { network(); lan(); arcade(); cabinet(); title(); puts("services: C and Rust agree"); return 0; }
