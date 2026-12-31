/* The Rust save records (src/runtime-rs: local_profile, local_summon, local_sortie, local_quest, local_play, local_event,
   digital_deck) against the C ones: same status, same results, same stored bytes, on random and damaged data. */
#define _CRT_SECURE_NO_WARNINGS
#include "digital_deck.h"
#include "local_event.h"
#include "local_play.h"
#include "local_profile.h"
#include "local_quest.h"
#include "local_sortie.h"
#include "local_summon.h"
#include "card_pool.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_local_profile_open) ALSO_C(fgo_local_profile_identity) ALSO_C(fgo_local_profile_close) ALSO_C(fgo_local_identity_from_id) ALSO_C(fgo_local_identity_valid)
ALSO_C(fgo_local_reader_create) ALSO_C(fgo_local_reader_create_unbound) ALSO_C(fgo_local_reader_destroy) ALSO_C(fgo_local_reader_update) ALSO_C(fgo_local_reader_bind)
ALSO_C(fgo_local_reader_bound) ALSO_C(fgo_local_reader_active) ALSO_C(fgo_local_reader_ready) ALSO_C(fgo_local_reader_busy) ALSO_C(fgo_local_reader_connected)
ALSO_C(fgo_local_reader_has_error) ALSO_C(fgo_local_reader_error) ALSO_C(fgo_local_reader_error_detail) ALSO_C(fgo_local_reader_start) ALSO_C(fgo_local_reader_confirm_pending)
ALSO_C(fgo_local_reader_confirm_kind) ALSO_C(fgo_local_reader_confirm_answer) ALSO_C(fgo_local_reader_card) ALSO_C(fgo_local_reader_cancel) ALSO_C(fgo_local_reader_stats_get)
ALSO_C(fgo_summon_catalog_has) ALSO_C(fgo_summon_catalog_set) ALSO_C(fgo_summon_words_fit) ALSO_C(fgo_summon_card_valid) ALSO_C(fgo_summon_starter) ALSO_C(fgo_summon_first) ALSO_C(fgo_summon_first_presented)
ALSO_C(fgo_summon_local_stamp_source) ALSO_C(fgo_local_master_register) extern const fgo_summon_entry *c_fgo_summon_catalog; extern uint32_t c_fgo_summon_catalog_count;
ALSO_C(fgo_local_sortie_valid) ALSO_C(fgo_local_sortie_encode) ALSO_C(fgo_local_sortie_decode) ALSO_C(fgo_local_sortie_load) ALSO_C(fgo_sortie_draw) ALSO_C(fgo_sortie_begin)
ALSO_C(fgo_sortie_commit) ALSO_C(fgo_sortie_novelty)
ALSO_C(fgo_local_quest_valid) ALSO_C(fgo_local_quest_encode) ALSO_C(fgo_local_quest_decode) ALSO_C(fgo_local_quest_load) ALSO_C(fgo_local_quest_put) ALSO_C(fgo_local_quest_of) ALSO_C(fgo_local_quest_json)
ALSO_C(fgo_local_play_encode) ALSO_C(fgo_local_play_decode) ALSO_C(fgo_local_play_load) ALSO_C(fgo_local_play_put_master_exp)
ALSO_C(fgo_event_policy_parse) ALSO_C(fgo_event_singularity_of_set) ALSO_C(fgo_event_parse_quest_prop) ALSO_C(fgo_event_archive_build) ALSO_C(fgo_event_open_rows_json) ALSO_C(fgo_event_force_rows_json)
ALSO_C(fgo_digital_card_serial) ALSO_C(fgo_digital_deck_load)

static uint64_t seed = 0x243f6a8885a308d3u;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
#define SAME(test) do { if (!(test)) { fprintf(stderr, "C and Rust differ, line %d: %s\n", __LINE__, #test); exit(1); } } while (0)
static unsigned long good, bad;
static void tally(fgo_status s) { if (s == FGO_OK) ++good; else ++bad; }
static void part(const char *name, unsigned long g, unsigned long b) { printf("%s: %lu accepted, %lu refused\n", name, good, bad); SAME(good >= g && bad >= b); good = bad = 0; }
static uint32_t fnv(const uint8_t *p, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; } return h; }

/* a store in memory, one per version, that can fail and be damaged the same way in both */
enum { KEYS = 8, ROOM = 14000 };
typedef struct { char key[KEYS][32]; uint8_t data[KEYS][ROOM]; uint64_t bytes[KEYS]; int used, fail_read, fail_write; unsigned reads, writes; } memory;
static memory ma, mb;
static fgo_status mem_read(void *u, const char *key, void *out, uint64_t capacity, uint64_t *bytes) {
    memory *m = u;
    if (!strcmp(key, "cards.local")) return FGO_UNAVAILABLE; /* the choice of the deck: only the Rust version has one */
    ++m->reads;
    if (m->fail_read) return (fgo_status)m->fail_read;
    for (int i = 0; i < m->used; ++i) if (!strcmp(m->key[i], key)) { if (m->bytes[i] > capacity) return FGO_INVALID; memcpy(out, m->data[i], (size_t)m->bytes[i]); *bytes = m->bytes[i]; return FGO_OK; }
    return FGO_UNAVAILABLE;
}
static fgo_status mem_write(void *u, const char *key, const void *data, uint64_t bytes) {
    memory *m = u; int i = 0; ++m->writes;
    if (m->fail_write && !--m->fail_write) return FGO_IO_ERROR;   /* the n-th write from now fails */
    while (i < m->used && strcmp(m->key[i], key)) ++i;
    if (i == m->used) { ++m->used; strcpy(m->key[i], key); }
    memset(m->data[i], 0, ROOM); memcpy(m->data[i], data, (size_t)bytes); m->bytes[i] = bytes; return FGO_OK;
}
static fgo_arcade_storage sa = {&ma, mem_read, mem_write}, sb = {&mb, mem_read, mem_write};
static void fresh(void) { memset(&ma, 0, sizeof ma); memset(&mb, 0, sizeof mb); }
static void same_store(void) {
    SAME(ma.used == mb.used && ma.reads == mb.reads && ma.writes == mb.writes && !memcmp(ma.key, mb.key, sizeof ma.key) && !memcmp(ma.bytes, mb.bytes, sizeof ma.bytes));
    for (int i = 0; i < ma.used; ++i) SAME(!memcmp(ma.data[i], mb.data[i], ROOM));
}
static uint64_t spoil(uint8_t *p, uint64_t n, uint64_t room) {
    if (rnd(3) == 0) { n = rnd(4) ? n + rnd(9) - 4 : rnd((uint32_t)room); if (n > room) n = 0; }
    if (n && rnd(2)) p[rnd(rnd(2) || n < 20 ? (uint32_t)n : 20)] = (uint8_t)(rnd(2) ? rnd(256) : rnd(3));
    if (n >= 4 && rnd(5)) { uint32_t h = fnv(p, (size_t)n - 4); for (int i = 0; i < 4; ++i) p[n - 4 + (unsigned)i] = (uint8_t)(h >> 8 * i); }
    return n;
}
static void accident(void) {
    ma.fail_read = mb.fail_read = rnd(25) ? 0 : (int)rnd(5); ma.fail_write = mb.fail_write = rnd(6) ? 0 : 1 + (int)rnd(3);
    if (ma.used && !rnd(15)) { int i = (int)rnd((uint32_t)ma.used); ma.bytes[i] = spoil(ma.data[i], ma.bytes[i], 200); mb.bytes[i] = ma.bytes[i]; memcpy(mb.data[i], ma.data[i], ROOM); }
}

/* ---- pool, sorties, registration, deck ---- */
static fgo_master_card pool_card(void) { fgo_master_card c = {fgo_summon_catalog[rnd(rnd(3) ? 6 : fgo_summon_catalog_count)].trading_card_id, (uint16_t)(rnd(12) ? 0 : rnd(40))}; if (!rnd(40)) c.word0 = (uint16_t)rnd(65536); return c; }
static void pool(void) {
    SAME(c_fgo_summon_catalog_count == fgo_summon_catalog_count && !memcmp(c_fgo_summon_catalog, fgo_summon_catalog, 4 * fgo_summon_catalog_count));
    for (uint32_t i = 0; i < 65536; ++i) { fgo_master_card c = {(uint16_t)i, (uint16_t)rnd(40)}; SAME(c_fgo_summon_catalog_has(c.word0) == fgo_summon_catalog_has(c.word0) && c_fgo_summon_words_fit(c.word0, c.word1) == fgo_summon_words_fit(c.word0, c.word1) && c_fgo_summon_card_valid(&c) == fgo_summon_card_valid(&c)); }
    for (int i = 0; i < 100000; ++i) {
        fgo_master_card x[12], y[12]; uint32_t a = (uint32_t)seed, n = rnd(12), p = rnd(3) ? fgo_summon_catalog[rnd(120)].trading_card_id : rnd(3) ? rnd(20000) : a, u = 1, v = 1; uint8_t sx[12], sy[12]; fgo_status st;
        uint8_t code[10] = {0xb8, (uint8_t)a, (uint8_t)(a >> 8), 0, 0, 0x66, 0x89, 0x44, 0x24, 0x30};
        memset(x, 1, sizeof x); memcpy(y, x, sizeof y);
        st = c_fgo_summon_starter(a, n, x); SAME(st == fgo_summon_starter(a, n, y)); tally(st); SAME(!memcmp(x, y, sizeof x));
        { uint32_t q = rnd(5000); st = c_fgo_sortie_draw(a, q, n, x); SAME(st == fgo_sortie_draw(a, q, n, y)); } SAME(!memcmp(x, y, sizeof x));
        n = rnd(8) ? 1 : rnd(3); st = c_fgo_summon_first(p, n, x); SAME(st == fgo_summon_first(p, n, y)); tally(st); SAME(!memcmp(x, y, sizeof x));
        if (rnd(2)) code[rnd(10)] ^= (uint8_t)rnd(256);
        SAME(c_fgo_summon_first_presented(code, &u) == fgo_summon_first_presented(code, &v) && u == v);
        c_fgo_summon_local_stamp_source(a, sx); fgo_summon_local_stamp_source(a, sy); SAME(!memcmp(sx, sy, 12));
        c_fgo_digital_card_serial(a, p, i & 1 ? x : NULL, sx); fgo_digital_card_serial(a, p, i & 1 ? x : NULL, sy); SAME(!memcmp(sx, sy, 12));
    }
    part("pool", 100000, 20000);
}
static void sorties(void) {
    for (int round = 0; round < 6000; ++round) {
        const uint32_t id = 0x10000000u + rnd(1000); fgo_master_card last[12]; uint32_t last_count = 0; int fill = !rnd(5);
        fresh();
        for (int step = 0; step < 20; ++step) {
            fgo_master_card x[12], y[12]; fgo_status st = FGO_OK; uint32_t n = rnd(4) ? 1 : rnd(12), who = rnd(30) ? id : id + 1; int o = 9, p = 9;
            memset(x, 1, sizeof x); memcpy(y, x, sizeof y); accident();
            switch (step == 0 ? 0 : step == 1 ? 1 : 2 + rnd(7)) {
            case 0: { int k; uint32_t g = rnd(2); ma.fail_write = mb.fail_write = 0; SAME(fgo_local_master_save_provisional(&sa, "Mash", g, &k) == fgo_local_master_save_provisional(&sb, "Mash", g, &k)); break; }
            case 1: case 2: for (unsigned i = 0; i < 12; ++i) x[i] = pool_card(); st = c_fgo_local_master_register(&sa, x, n, &o); SAME(st == fgo_local_master_register(&sb, x, n, &p)); break;
            case 3: case 4: { fgo_sortie_outcome a = 9, b = 9; n = fill ? 10 : n; st = c_fgo_sortie_begin(&sa, who, 7, 8, n, x, &a); SAME(st == fgo_sortie_begin(&sb, who, 7, 8, n, y, &b)); SAME(a == b); SAME(st || !memcmp(x, y, sizeof x)); if (!st) { memcpy(last, x, sizeof last); last_count = n; } break; }
            case 5: case 6: { fgo_sortie_outcome a = 9, b = 9; if (!last_count) { memset(last, 0, sizeof last); last_count = 1; } if (!rnd(12)) last[rnd(last_count)] = pool_card(); st = c_fgo_sortie_commit(&sa, who, last, last_count, &a); SAME(st == fgo_sortie_commit(&sb, who, last, last_count, &b)); SAME(a == b); break; }
            case 7: { fgo_local_master m; fgo_master_card c = pool_card(); fgo_issue_outcome a, b; st = fgo_local_master_load(&sa, &m); SAME(st == fgo_local_master_load(&sb, &m)); if (st) break;
                      { int q, r; const fgo_local_master *of = rnd(9) ? &m : NULL; c_fgo_sortie_novelty(of, &c, &o, &p); fgo_sortie_novelty(of, &c, &q, &r); SAME(o == q && p == r); } o = p = 0;
                      if (m.card_count) { c = m.cards[rnd(m.card_count)]; SAME(fgo_local_issue_confirm(&sa, &c, &a) == fgo_local_issue_confirm(&sb, &c, &b)); } break; }
            default: { fgo_digital_deck a, b; memset(&a, 1, sizeof a); memset(&b, 2, sizeof b); st = c_fgo_digital_deck_load(&sa, id, &a); SAME(st == fgo_digital_deck_load(&sb, id, &b)); SAME(!memcmp(&a, &b, sizeof a)); }
            }
            tally(st); SAME(o == p); same_store();
        }
    }
    part("sorties", 30000, 5000);
    for (int i = 0; i < 100000; ++i) {
        fgo_local_sortie r, u, v; uint8_t a[90] = {0}, b[90] = {0}; uint64_t na = 0, nb = 0, room = rnd(9) ? sizeof a : rnd(80); fgo_status st;
        memset(&r, 0, sizeof r); r.profile_id = (uint32_t)seed; r.sequence = rnd(99); r.pending = (uint8_t)(rnd(20) ? rnd(3) != 0 : 2);
        if (r.pending || !rnd(9)) { r.count = (uint8_t)(rnd(20) ? 1 + rnd(10) : rnd(14)); r.base_count = (uint16_t)rnd(125); r.quest_id = rnd(9); r.lineup_id = rnd(9); for (unsigned k = 0; k < 10; ++k) if (k < r.count) { r.cards[k] = pool_card(); if (rnd(8)) r.cards[k].word1 = 0; } }
        SAME(c_fgo_local_sortie_valid(&r) == fgo_local_sortie_valid(&r));
        st = c_fgo_local_sortie_encode(&r, a, room, &na); SAME(st == fgo_local_sortie_encode(&r, b, room, &nb)); SAME(na == nb && !memcmp(a, b, sizeof a)); tally(st);
        na = spoil(a, na, 80); memset(&u, 0, sizeof u); v = u;
        st = c_fgo_local_sortie_decode(a, na, &u); SAME(st == fgo_local_sortie_decode(a, na, &v)); tally(st);
        SAME(!memcmp(&u, &v, sizeof u));
    }
    part("sortie records", 40000, 30000);
}

/* ---- quests and Master EXP ---- */
static fgo_quest_record quest(void) {
    fgo_quest_record r; memset(&r, 0, sizeof r);
    r.singularity_id = (int32_t)rnd(4) - 1; r.quest_id = rnd(60) ? 1 + rnd(rnd(3) ? 40 : 2000) : (uint32_t)seed; r.is_opened = (uint8_t)rnd(2); r.is_mission_all_clear = (uint8_t)rnd(2); r.is_qp_appear = (uint8_t)rnd(2); r.is_get_first_clear_reward = (uint8_t)rnd(2);
    r.best_result = (int16_t)((int)rnd(9) - 1); r.now_mission_no = (int16_t)rnd(65536); r.quest_clear_for_mission = (int32_t)(uint32_t)seed; r.clear_time = (int32_t)rnd(90000); r.result_rank = (int32_t)rnd(6); r.best_clear_time = -(int32_t)rnd(5); r.best_result_rank = (int32_t)rnd(6);
    if (!rnd(300)) r.is_qp_appear = 2;
    if (!rnd(300)) r.best_result = -2;
    if (!rnd(300)) r.quest_id = 0;
    return r;
}
static void quests(void) {
    static fgo_local_quest x, y; static fgo_quest_record some[420], out[2][420]; static char ja[300000], jb[300000];
    for (int round = 0; round < 1500; ++round) {
        const int big = !rnd(12); fresh();
        for (int step = 0; step < 14; ++step) {
            uint32_t n = big ? rnd(402) : rnd(12), cap, la, lb; fgo_status st; int32_t which = (int32_t)rnd(4) - 1;
            for (uint32_t i = 0; i < n; ++i) { some[i] = quest(); if (big) some[i].quest_id = 1 + i * 3 + (uint32_t)step; else if (rnd(4)) some[i].quest_id = 1 + i * 5 + rnd(5); }
            accident();
            st = c_fgo_local_quest_put(&sa, some, n); SAME(st == fgo_local_quest_put(&sb, some, n)); tally(st); same_store();
            memset(&x, 0, sizeof x); memset(&y, 0, sizeof y);
            st = c_fgo_local_quest_load(&sa, &x); SAME(st == fgo_local_quest_load(&sb, &y)); SAME(x.count == y.count && !memcmp(x.records, y.records, sizeof x.records)); same_store();
            SAME(c_fgo_local_quest_valid(&x) == fgo_local_quest_valid(&y));
            memset(out, 0, sizeof out); cap = rnd(20); la = c_fgo_local_quest_of(&x, which, out[0], cap); lb = fgo_local_quest_of(&y, which, out[1], cap); SAME(la == lb && !memcmp(out[0], out[1], sizeof out[0]));
            cap = rnd(4) ? sizeof ja : rnd(6000); la = c_fgo_local_quest_json(some, n, ja, cap); lb = fgo_local_quest_json(some, n, jb, cap); SAME(la == lb && (!la || !memcmp(ja, jb, la + 1)));
            if (la) SAME(!c_fgo_local_quest_json(some, n, ja, la) && !fgo_local_quest_json(some, n, jb, la) && c_fgo_local_quest_json(some, n, ja, la + 1) == la && fgo_local_quest_json(some, n, jb, la + 1) == la);
        }
    }
    part("quests", 5000, 1000);
    for (int i = 0; i < 60000; ++i) {
        static uint8_t a[700], b[700]; uint64_t na = 0, nb = 0; fgo_status st; uint32_t n = rnd(12);
        memset(a, 0, sizeof a); memset(b, 0, sizeof b); memset(&x, 0, sizeof x); x.count = (uint16_t)n;
        for (uint32_t k = 0; k < n; ++k) { x.records[k] = quest(); if (rnd(30)) x.records[k].quest_id = 1 + k * 4 + rnd(4); }
        st = c_fgo_local_quest_encode(&x, a, sizeof a, &na); SAME(st == fgo_local_quest_encode(&x, b, sizeof b, &nb)); SAME(na == nb && !memcmp(a, b, sizeof a)); tally(st);
        na = spoil(a, na, 500); memset(&x, 0, sizeof x); memset(&y, 0, sizeof y);
        st = c_fgo_local_quest_decode(a, na, &x); SAME(st == fgo_local_quest_decode(a, na, &y)); SAME(x.count == y.count && !memcmp(x.records, y.records, sizeof x.records)); tally(st);
    }
    part("quest records", 20000, 20000);
}
static void play(void) {
    for (int round = 0; round < 20000; ++round) {
        fresh();
        for (int step = 0; step < 6; ++step) {
            fgo_play_outcome o = 9, p = 9; fgo_local_play x = {5}, y = {5}; uint32_t exp = rnd(4); fgo_status st; uint8_t a[20] = {0}, b[20] = {0}; uint64_t na = 0, nb = 0, room = rnd(20);
            accident(); st = c_fgo_local_play_put_master_exp(&sa, exp, &o); SAME(st == fgo_local_play_put_master_exp(&sb, exp, &p)); SAME(o == p); tally(st);
            st = c_fgo_local_play_load(&sa, &x); SAME(st == fgo_local_play_load(&sb, &y)); SAME(x.master_exp == y.master_exp); same_store();
            st = c_fgo_local_play_encode(&x, a, room, &na); SAME(st == fgo_local_play_encode(&x, b, room, &nb)); SAME(na == nb && !memcmp(a, b, sizeof a));
        }
    }
    part("Master EXP", 50000, 1000);
}

/* ---- events ---- */
static void events(void) {
    static const char *const words[] = {"all", "off", "0", "none", "8021", ",", "8022", "99999", "100000", " 7", "+3", "-1", "x", "99999999999999999999", ",,"};
    static const char *const lines[] = {"quest_id=", "singular_point_id=", "quest_type=", "xquest_id=", "EVENT", "MAIN", "\n", "\r\n", "8021", " 12", "0", "-3", "99999", "16777216", "+5", "a", "00000000000000000000000000000007", "=", "99999999999999999999999"};
    static fgo_event_descriptor d[80]; static fgo_event_quest q[200]; static fgo_event_archive a, b; static char ja[80000], jb[80000];
    for (int i = 0; i < 200000; ++i) {
        char t[400] = ""; fgo_event_policy x, y; fgo_event_quest u, v; uint32_t n = rnd(6); size_t len; fgo_status st;
        while (n--) strcat(t, words[rnd(3) ? 4 + rnd(3) : rnd(15)]);
        st = c_fgo_event_policy_parse(t, &x);
        SAME(st == fgo_event_policy_parse(t, &y)); SAME(!memcmp(&x, &y, sizeof x)); tally(st);
        strcpy(t, "QST_SING_"); for (n = rnd(3) ? 4 : rnd(6); n; --n) { char c[2] = {(char)('0' + rnd(rnd(9) ? 10 : 14)), 0}; strcat(t, c); } if (!rnd(9)) t[rnd(9)] = 'x';
        SAME(c_fgo_event_singularity_of_set(t) == fgo_event_singularity_of_set(t));
        if (rnd(2)) snprintf(t, sizeof t, "a=1\r\nquest_id=%s\r\n%ssingular_point_id=%s\nquest_type=%s\n", lines[8 + rnd(11)], rnd(5) ? "" : "x", lines[8 + rnd(11)], lines[4 + rnd(2)]);
        else { t[0] = 0; for (n = rnd(14); n; --n) strcat(t, lines[rnd(19)]); }
        len = strlen(t); if (len && !rnd(9)) t[rnd((uint32_t)len)] = 0; if (len && !rnd(9)) len = rnd((uint32_t)len);
        memset(&u, 0, sizeof u); memset(&v, 0, sizeof v); n = (uint32_t)c_fgo_event_parse_quest_prop(t, len, &u); SAME((int)n == fgo_event_parse_quest_prop(t, len, &v)); SAME(!memcmp(&u, &v, sizeof u));
        if (n) ++good; else ++bad;
    }
    part("event texts", 50000, 100000);
    for (int i = 0; i < 20000; ++i) {
        uint32_t nd = rnd(rnd(9) ? 12 : 80), nq = rnd(200), spread = rnd(4) ? 8 : 90, cap, la, lb; fgo_event_policy p; fgo_status st;
        memset(d, 0, sizeof d); memset(q, 0, sizeof q); memset(&p, 0, sizeof p); p.all = rnd(3) != 0; p.count = rnd(5); for (uint32_t k = 0; k < p.count; ++k) p.singularity[k] = (int32_t)rnd(spread);
        for (uint32_t k = 0; k < nd; ++k) { d[k].event_id = (int32_t)rnd(60) - 5; d[k].image_data_set_id = (int32_t)rnd(20) - 1; d[k].shop_id = (int32_t)rnd(9) - 1; d[k].singularity_id = (int32_t)rnd(spread) - 1; d[k].direct_quest_list = rnd(6) != 0; }
        for (uint32_t k = 0; k < nq; ++k) { q[k].quest_id = 1 + rnd(9999); q[k].singularity_id = (int32_t)rnd(spread); q[k].is_event = rnd(3) != 0; }
        if (!rnd(40)) { nd = 62 + rnd(6); nq = 200; p.all = 1; for (uint32_t k = 0; k < nd; ++k) { d[k].event_id = (int32_t)rnd(60); d[k].image_data_set_id = d[k].shop_id = 1; d[k].singularity_id = (int32_t)k; d[k].direct_quest_list = 1; } for (uint32_t k = 0; k < nq; ++k) { q[k].quest_id = k + 1; q[k].singularity_id = (int32_t)k % 80; q[k].is_event = 1; } }   /* around the most events */
        memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
        st = c_fgo_event_archive_build(d, nd, q, nq, &p, &a); SAME(st == fgo_event_archive_build(d, nd, q, nq, &p, &b)); tally(st); if (st) continue;   /* refused: the content means nothing */
        SAME(!memcmp(&a, &b, sizeof a));
        cap = rnd(2) ? sizeof ja : rnd(9000); la = c_fgo_event_open_rows_json(&a, ja, cap); lb = fgo_event_open_rows_json(&b, jb, cap); SAME(la == lb && (!la || !memcmp(ja, jb, la + 1)));
        if (la) SAME(!c_fgo_event_open_rows_json(&a, ja, la) && !fgo_event_open_rows_json(&b, jb, la) && c_fgo_event_open_rows_json(&a, ja, la + 1) == la && fgo_event_open_rows_json(&b, jb, la + 1) == la);
        la = c_fgo_event_force_rows_json(&a, q, nq, ja, cap); lb = fgo_event_force_rows_json(&b, q, nq, jb, cap); SAME(la == lb && (!la || !memcmp(ja, jb, la + 1)));
        if (la) SAME(!c_fgo_event_force_rows_json(&a, q, nq, ja, la) && !fgo_event_force_rows_json(&b, q, nq, jb, la) && c_fgo_event_force_rows_json(&a, q, nq, ja, la + 1) == la && fgo_event_force_rows_json(&b, q, nq, jb, la + 1) == la);
    }
    part("events", 15000, 1);
}

/* ---- local profile and reader ---- */
static uint64_t given(void *u) { return *(uint64_t *)u; }
static int same_card(const fgo_local_card *x, const fgo_local_card *y) { return !memcmp(x, y, sizeof *x); }
static void profiles(void) {
    for (int round = 0; round < 40000; ++round) {
        uint64_t x = seed, now = 0; fgo_local_profile_desc da = {1, sa, given, &x}, db = {1, sb, given, &x}; fgo_local_identity i = {0}, j = {0};
        fresh(); if (!rnd(20)) da.entropy = db.entropy = NULL; if (!rnd(40)) da.interface_version = db.interface_version = 2;
        for (int again = 0; again < 3; ++again) {
            fgo_local_profile *a = NULL, *b = NULL; fgo_status st; if (again || !rnd(5)) accident();
            st = c_fgo_local_profile_open(&da, &a); SAME(st == fgo_local_profile_open(&db, &b)); SAME(!a == !b); tally(st); same_store();
            if (!st) { SAME(!c_fgo_local_profile_identity(a, &i) && !fgo_local_profile_identity(b, &j)); SAME(!memcmp(&i, &j, sizeof i)); c_fgo_local_profile_close(a); fgo_local_profile_close(b); }
        }
        { uint32_t n = rnd(3) ? (uint32_t)seed : rnd(2) ? 0x10000000u - rnd(2) : 0x7fffffffu - rnd(3); memset(&i, 0, sizeof i); c_fgo_local_identity_from_id(n, &i); fgo_local_identity_from_id(n, &j); SAME(!memcmp(&i, &j, sizeof i)); if (!rnd(4)) i.code[rnd(10)] ^= 1; SAME(c_fgo_local_identity_valid(&i) == fgo_local_identity_valid(&i)); }
        if (round & 3) continue;
        fgo_local_reader_policy p = {rnd(30) ? 1 : 2, rnd(6) ? rnd(40) : rnd(2) ? 0 : UINT64_MAX}; fgo_local_reader *a = NULL, *b = NULL; fgo_status st; const int bound = rnd(2) != 0;
        st = bound ? c_fgo_local_reader_create(&i, &p, &a) : c_fgo_local_reader_create_unbound(&p, &a); SAME(st == (bound ? fgo_local_reader_create(&i, &p, &b) : fgo_local_reader_create_unbound(&p, &b))); SAME(!a == !b);
        for (int step = 0; !st && step < 60; ++step) {
            fgo_local_card u, v; fgo_local_reader_stats t, w; now = rnd(9) ? now + rnd(12) : now - (now > 9 ? rnd(9) : 0);
            memset(&u, 0, sizeof u); memset(&v, 0, sizeof v); memset(&t, 0, sizeof t); memset(&w, 0, sizeof w);
#define ASK(f) SAME(c_fgo_local_reader_##f(a, now) == fgo_local_reader_##f(b, now)); break
            switch (rnd(17)) {
            case 0: ASK(active); case 1: ASK(ready); case 2: ASK(busy); case 3: ASK(connected); case 4: ASK(has_error); case 5: ASK(error); case 6: ASK(error_detail);
            case 7: ASK(confirm_pending); case 8: ASK(confirm_kind); case 9: ASK(cancel);
            case 10: SAME(c_fgo_local_reader_confirm_answer(a, 1, now) == fgo_local_reader_confirm_answer(b, 1, now)); break;
            case 11: { const fgo_local_identity *id = rnd(3) ? &j : NULL; SAME(c_fgo_local_reader_bind(a, id, now) == fgo_local_reader_bind(b, id, now)); break; }
            case 12: c_fgo_local_reader_update(a, now); fgo_local_reader_update(b, now); break;
            default: SAME(c_fgo_local_reader_start(a, 1, now) == fgo_local_reader_start(b, 1, now)); break;
            }
            c_fgo_local_reader_stats_get(a, &t); fgo_local_reader_stats_get(b, &w); SAME(!memcmp(&t, &w, sizeof t) && c_fgo_local_reader_bound(a) == fgo_local_reader_bound(b));
            if (rnd(2)) { c_fgo_local_reader_card(a, now, &u); fgo_local_reader_card(b, now, &v); SAME(same_card(&u, &v)); }
        }
        c_fgo_local_reader_destroy(a); fgo_local_reader_destroy(b);
    }
    part("profiles", 50000, 5000);
}
int main(void) {
    SAME(sizeof(fgo_local_sortie) == 64 && sizeof(fgo_quest_record) == 36 && sizeof(fgo_local_card) == 40 && sizeof(fgo_event_descriptor) == 20 && sizeof(fgo_digital_card) == 18);
    SAME(test_card_pool(fgo_summon_catalog_set) == FGO_OK && test_card_pool(c_fgo_summon_catalog_set) == FGO_OK);
    pool(); sorties(); quests(); play(); events(); profiles();
    printf("records_compare: C and Rust agree\n");
    return 0;
}
