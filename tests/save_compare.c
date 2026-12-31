/* The Rust save modules (src/runtime-rs: arcade_storage, local_master, local_issue, profile_store) against the C ones:
   same status, same records, same files byte for byte, on random and damaged data.
   save_compare <absolute scratch directory>   both versions get their own Master slots in a new directory there */
#define _CRT_SECURE_NO_WARNINGS
#include "profile_store.h"
#include "local_issue.h"
#include "local_summon.h"
#include "card_pool.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_arcade_durable_create) ALSO_C(fgo_arcade_durable_stats_get) ALSO_C(fgo_arcade_durable_destroy)
ALSO_C(fgo_local_master_valid) ALSO_C(fgo_local_master_encode) ALSO_C(fgo_local_master_decode) ALSO_C(fgo_local_master_add_cards)
ALSO_C(fgo_local_master_save) ALSO_C(fgo_local_master_save_provisional)
ALSO_C(fgo_local_issue_encode) ALSO_C(fgo_local_issue_decode) ALSO_C(fgo_local_issue_confirm) ALSO_C(fgo_local_issue_pending)
ALSO_C(fgo_profile_id_valid) ALSO_C(fgo_profile_label_valid) ALSO_C(fgo_profile_list) ALSO_C(fgo_profile_inspect)
ALSO_C(fgo_profile_create) ALSO_C(fgo_profile_set_label) ALSO_C(fgo_profile_note_session) ALSO_C(fgo_profile_archive)
ALSO_C(fgo_profile_backup) ALSO_C(fgo_profile_backup_changed) ALSO_C(fgo_profile_backup_list) ALSO_C(fgo_profile_restore)
ALSO_C(fgo_profile_restore_new) ALSO_C(fgo_profile_import) ALSO_C(fgo_profile_lock_acquire) ALSO_C(fgo_profile_lock_release)
ALSO_C(fgo_profile_storage_open) ALSO_C(fgo_profile_storage_close)

static uint64_t seed = 0x9e3779b97f4a7c15u;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
#define SAME(test) do { if (!(test)) { fprintf(stderr, "C and Rust differ, line %d: %s\n", __LINE__, #test); exit(1); } } while (0)
static unsigned long good, bad;
static void tally(fgo_status s) { if (s == FGO_OK) ++good; else ++bad; }

/* ---- the file format, on files in memory ---- */
enum { FILES = 8, FILE_MAX = 600 };
typedef struct { char name[FILES][160]; uint8_t data[FILES][FILE_MAX]; uint64_t bytes[FILES]; int used, fail_read, fail_write, over; } disk;
static int find(disk *d, const char *name) { for (int i = 0; i < d->used; ++i) if (!strcmp(d->name[i], name)) return i; return -1; }
static fgo_status disk_read(void *u, const char *name, void *out, uint64_t capacity, uint64_t *bytes) {
    disk *d = u; int i = find(d, name);
    if (d->fail_read) return (fgo_status)d->fail_read;
    if (i < 0) return FGO_UNAVAILABLE;
    if (d->over) { *bytes = capacity + 1; return FGO_OK; }
    if (d->bytes[i] > capacity) return FGO_INVALID;
    memcpy(out, d->data[i], (size_t)d->bytes[i]); *bytes = d->bytes[i]; return FGO_OK;
}
static fgo_status disk_replace(void *u, const char *name, const void *data, uint64_t bytes) {
    disk *d = u; int i = find(d, name);
    if (d->fail_write) return (fgo_status)d->fail_write;
    if (i < 0) { i = d->used++; strcpy(d->name[i], name); }
    memset(d->data[i], 0, FILE_MAX); memcpy(d->data[i], data, (size_t)bytes); d->bytes[i] = bytes; return FGO_OK;
}
static uint32_t crc(const uint8_t *p, uint64_t n) {
    uint32_t c = UINT32_MAX;
    for (uint64_t i = 0; i < n; ++i) { c ^= i >= 44 && i < 48 ? 0 : p[i]; for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
    return ~c;
}
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
/* the same accident to both disks; often with a right checksum, so that the fields behind it are judged */
static void damage(disk *a, disk *b) {
    if (!a->used) return;
    int i = (int)rnd((uint32_t)a->used); uint8_t *p = a->data[i];
    switch (rnd(6)) {
    case 0: a->bytes[i] = rnd((uint32_t)a->bytes[i] + 1); break;
    case 1: p[rnd(FILE_MAX)] ^= (uint8_t)(1u << rnd(8)); break;
    case 2: { static const uint8_t at[] = {0, 8, 12, 16, 23, 24, 32, 36, 40, 48, 56, 57, 60}; p[at[rnd(sizeof at)]] ^= (uint8_t)(1u << rnd(8)); if (a->bytes[i] >= 48) put32(p + 44, crc(p, a->bytes[i])); break; }
    case 3: memset(p + 16, 0xff, 8); if (a->bytes[i] >= 48) put32(p + 44, crc(p, a->bytes[i])); break;
    case 4: { int k = (int)rnd((uint32_t)a->used); memcpy(a->data[i], a->data[k], FILE_MAX); a->bytes[i] = a->bytes[k]; break; }
    default: --a->used; break;
    }
    *b = *a;
}
static void storage_round(void) {
    static disk a, b; static const char *const keys[] = {"master.local", "a", "x_y-1.z", "Bad", "", "a/b", "0123456789012345678901234567890123456789012345678901234567890123"};
    static const char *const names[] = {"master", "cabinet", ".", "..", "", "UP", "0123456789012345678901234567890", "01234567890123456789012345678901"};
    fgo_arcade_durable_storage *sa = NULL, *sb = NULL; fgo_arcade_storage ia, ib; fgo_arcade_durable_stats ta, tb;
    fgo_arcade_durable_desc da = {rnd(30) ? 1 : 2, rnd(20) ? 1 : 0, names[rnd(3) ? rnd(2) : rnd(8)], rnd(3) ? 300 : rnd(2) ? 0 : (uint64_t)rnd(4) << 23, {rnd(30) ? 1 : 0, &a, rnd(30) ? disk_read : NULL, rnd(30) ? disk_replace : NULL}}, db = da;
    memset(&a, 0, sizeof a); b = a; db.host.user = &b;
    fgo_status st = c_fgo_arcade_durable_create(&da, &sa, &ia);
    SAME(st == fgo_arcade_durable_create(&db, &sb, &ib)); tally(st);
    SAME(!sa == !sb && !ia.read == !ib.read && !ia.user == !ib.user);
    if (st) return;
    for (int step = 0; step < 24; ++step) {
        uint8_t x[512], y[512]; uint64_t nx = 77, ny = 77, n = rnd(8) ? rnd(200) : rnd(330); const char *key = keys[rnd(4) ? rnd(3) : rnd(7)];
        a.fail_read = b.fail_read = rnd(25) ? 0 : (int)rnd(5); a.fail_write = b.fail_write = rnd(20) ? 0 : (int)rnd(5); a.over = b.over = !rnd(40);
        for (uint64_t i = 0; i < n; ++i) x[i] = (uint8_t)rnd(256);
        if (rnd(3) == 0) damage(&a, &b);
        if (rnd(2)) { st = ia.write(ia.user, key, x, n); SAME(st == ib.write(ib.user, key, x, n)); }
        else {
            memset(x, 7, sizeof x); memset(y, 7, sizeof y); n = rnd(3) ? sizeof x : n;
            st = ia.read(ia.user, key, x, n, &nx); SAME(st == ib.read(ib.user, key, y, n, &ny)); SAME(nx == ny && !memcmp(x, y, sizeof x));
        }
        tally(st);
        SAME(a.used == b.used && !memcmp(a.name, b.name, sizeof a.name) && !memcmp(a.bytes, b.bytes, sizeof a.bytes) && !memcmp(a.data, b.data, sizeof a.data));
        SAME(!c_fgo_arcade_durable_stats_get(sa, &ta) && !fgo_arcade_durable_stats_get(sb, &tb) && !memcmp(&ta, &tb, sizeof ta));
    }
    SAME(ia.read(ia.user, NULL, NULL, 0, NULL) == ib.read(ib.user, NULL, NULL, 0, NULL) && ia.write(ia.user, "a", NULL, 5) == ib.write(ib.user, "a", NULL, 5));
    c_fgo_arcade_durable_destroy(sa); fgo_arcade_durable_destroy(sb);
}

/* ---- the Master record and the issue ledger ---- */
static void random_master(fgo_local_master *m) {
    static const char *const names[] = {"A", "\xe5\xb2\xb8\xe6\xb3\xa2", "123456789012", "1234567890123", "", "a\x01", "\xc3", "\xc2\x85", "\xed\xa0\x80", "\xf0\x9f\x98\x80", "\xc0\x80", "\x7f"};
    memset(m, 0, sizeof *m);
    strcpy(m->name, names[rnd(3) ? rnd(3) : rnd(12)]);
    m->gender = (uint8_t)(rnd(30) ? rnd(2) : rnd(256)); m->registration = (uint8_t)(rnd(5) ? 1 : rnd(3));
    m->card_count = (uint16_t)(rnd(4) ? rnd(6) : rnd(20) ? rnd(121) : FGO_LOCAL_MASTER_MAX_CARDS + 1 + rnd(9));
    for (unsigned i = 0; i < FGO_LOCAL_MASTER_MAX_CARDS; ++i) if (i < m->card_count) { m->cards[i].word0 = (uint16_t)(1 + rnd(5)); m->cards[i].word1 = (uint16_t)rnd(2); }
    if (!rnd(50)) memset(m->name, 'a', sizeof m->name);
}
static uint32_t fnv(const uint8_t *p, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; } return h; }
static uint64_t spoil(uint8_t *p, uint64_t n, uint64_t room) {
    if (rnd(3) == 0) { n = rnd(4) ? n + rnd(9) - 4 : rnd((uint32_t)room); if (n > room) n = room; }
    if (n && rnd(2)) p[rnd(rnd(2) ? (uint32_t)n : n < 16 ? (uint32_t)n : 16)] = (uint8_t)rnd(256);
    if (n >= 4 && rnd(5)) put32(p + n - 4, fnv(p, (size_t)n - 4));
    return n;
}
static void record_round(void) {
    fgo_local_master m, x, y; fgo_local_issue l, u, v; uint8_t a[700], b[700]; uint64_t na = 0, nb = 0, room = rnd(4) ? sizeof a : rnd(200); fgo_status st;
    memset(a, 0, sizeof a); memset(b, 0, sizeof b);
    random_master(&m);
    SAME(c_fgo_local_master_valid(&m) == fgo_local_master_valid(&m));
    st = c_fgo_local_master_encode(&m, a, room, &na); SAME(st == fgo_local_master_encode(&m, b, room, &nb)); SAME(na == nb && !memcmp(a, b, sizeof a)); tally(st);
    na = spoil(a, na, 560); memset(&x, 5, sizeof x); y = x;
    st = c_fgo_local_master_decode(a, na, &x); SAME(st == fgo_local_master_decode(a, na, &y)); tally(st);
    SAME(st || !memcmp(&x, &y, sizeof x));
    x = y = m; { uint32_t n = rnd(13); fgo_master_card c[13]; memset(c, 3, sizeof c); st = c_fgo_local_master_add_cards(&x, c, n); SAME(st == fgo_local_master_add_cards(&y, c, n)); SAME(!memcmp(&x, &y, sizeof x)); }
    memset(&l, 0, sizeof l); l.count = (uint16_t)(rnd(20) ? rnd(9) : 118 + rnd(5));
    for (unsigned i = 0; i < 120 && i < l.count; ++i) { l.cards[i].word0 = (uint16_t)(rnd(60) ? 1 + rnd(0x3fff) : rnd(65536)); l.cards[i].word1 = (uint16_t)(rnd(60) ? rnd(32) : rnd(65536)); }
    na = nb = 0; memset(a, 0, sizeof a); memset(b, 0, sizeof b);
    st = c_fgo_local_issue_encode(&l, a, room, &na); SAME(st == fgo_local_issue_encode(&l, b, room, &nb)); SAME(na == nb && !memcmp(a, b, sizeof a)); tally(st);
    na = spoil(a, na, 500); memset(&u, 5, sizeof u); v = u;
    st = c_fgo_local_issue_decode(a, na, &u); SAME(st == fgo_local_issue_decode(a, na, &v)); SAME(!memcmp(&u, &v, sizeof u)); tally(st);
}
/* Registration, summons and issues, each version on its own store; the files must stay the same. */
static void play_round(void) {
    static disk a, b; fgo_arcade_durable_storage *sa, *sb; fgo_arcade_storage ia, ib;
    fgo_arcade_durable_desc d = {1, 1, "master", 0, {1, &a, disk_read, disk_replace}};
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    SAME(!c_fgo_arcade_durable_create(&d, &sa, &ia)); d.host.user = &b; SAME(!fgo_arcade_durable_create(&d, &sb, &ib));
    for (int step = 0; step < 16; ++step) {
        fgo_local_master m; fgo_status st = FGO_OK; int ka = 9, kb = 9;
        if (!rnd(12)) damage(&a, &b);
        switch (rnd(5)) {
        case 0: random_master(&m); m.name[48] = 0; { uint32_t g = rnd(3); st = c_fgo_local_master_save_provisional(&ia, m.name, g, &ka); SAME(st == fgo_local_master_save_provisional(&ib, m.name, g, &kb)); SAME(ka == kb); } break;
        case 1: random_master(&m); m.card_count %= 20; st = c_fgo_local_master_save(&ia, &m); SAME(st == fgo_local_master_save(&ib, &m)); break;
        case 2: case 3: { fgo_master_card c = {(uint16_t)rnd(7), (uint16_t)rnd(2)}; fgo_issue_outcome oa = 9, ob = 9; st = c_fgo_local_issue_confirm(&ia, &c, &oa); SAME(st == fgo_local_issue_confirm(&ib, &c, &ob)); SAME(oa == ob); break; }
        default: { fgo_master_card x[8], y[8]; uint32_t na = 5, nb = 5; memset(x, 0, sizeof x); memset(y, 0, sizeof y); st = c_fgo_local_issue_pending(&ia, x, 8, &na); SAME(st == fgo_local_issue_pending(&ib, y, 8, &nb)); SAME(na == nb && !memcmp(x, y, sizeof x)); }
        }
        tally(st);
        SAME(a.used == b.used && !memcmp(a.bytes, b.bytes, sizeof a.bytes) && !memcmp(a.data, b.data, sizeof a.data));
    }
    c_fgo_arcade_durable_destroy(sa); fgo_arcade_durable_destroy(sb);
}

/* ---- slots on the real disk ---- */
static char ra[2048], rb[2048], ids[64][32]; static int id_count;
static void same_file(const char *relative) {
    static uint8_t x[8192], y[8192]; char p[4096], q[4096]; uint64_t nx = 0, ny = 0;
    snprintf(p, sizeof p, "%s/%s", ra, relative); snprintf(q, sizeof q, "%s/%s", rb, relative);
    fgo_status st = fgo_host_save_read(p, x, sizeof x, &nx);
    SAME(st == fgo_host_save_read(q, y, sizeof y, &ny)); SAME(st || (nx == ny && !memcmp(x, y, (size_t)nx)));
}
static void same_info(const fgo_profile_info *x, const fgo_profile_info *y) { SAME(!memcmp(x, y, sizeof *x)); }
static void same_slots(void) {
    static fgo_profile_info x[64], y[64]; uint32_t nx = 0, ny = 0; static const char *const keys[] = {"master.local", "issue.local", "quest.local"};
    SAME(!c_fgo_profile_list(ra, x, 64, &nx) && !fgo_profile_list(rb, y, 64, &ny) && nx == ny && nx <= 64);
    for (uint32_t i = 0; i < nx; ++i) {
        char names[40][48], more[40][48], r[512]; uint32_t n = 0, k = 0;
        same_info(&x[i], &y[i]);
        snprintf(r, sizeof r, "%s/profile.meta", x[i].id); same_file(r);
        SAME(!c_fgo_profile_backup_list(ra, x[i].id, names, 40, &n) && !fgo_profile_backup_list(rb, x[i].id, more, 40, &k) && n == k);
        for (int key = 0; key < 3; ++key) for (int g = 0; g < 2; ++g) {
            snprintf(r, sizeof r, "%s/save/arcade/master/blob.%s.%d.fgs", x[i].id, keys[key], g); same_file(r);
            for (uint32_t b = 0; b < n && b < 40; ++b) { SAME(!strcmp(names[b], more[b])); snprintf(r, sizeof r, "%s/backups/%s/arcade/master/blob.%s.%d.fgs", x[i].id, names[b], keys[key], g); same_file(r); }
        }
    }
}
static void both_write(const char *relative, const void *data, uint64_t n) {
    char p[4096]; snprintf(p, sizeof p, "%s/%s", ra, relative); SAME(!fgo_host_write(p, data, n, 0)); snprintf(p, sizeof p, "%s/%s", rb, relative); SAME(!fgo_host_write(p, data, n, 0));
}
static void slot_step(uint64_t now) {
    static const char *const labels[] = {"", "Ana\xc3\xafs", "Master 2", "bad\n", "\xff", NULL}; static const char *const tags[] = {NULL, "", "auto", "x1", "Bad", "12345678901234567"};
    const char *id = id_count && rnd(20) ? ids[rnd((uint32_t)id_count)] : rnd(2) ? "m-000000000000" : "../x"; const char *label = labels[rnd(6)], *tag = tags[rnd(6)];
    char x[4096] = "unset", y[4096] = "unset", dir[4096], names[8][48]; uint32_t n = 0; fgo_status st = FGO_OK;
    switch (rnd(12)) {
    case 0: case 1: { uint64_t e = id_count && !rnd(4) ? 0x100u : seed; if (id_count >= 40) break; st = c_fgo_profile_create(ra, label, e, now, x); SAME(st == fgo_profile_create(rb, label, e, now, y)); if (!st) strcpy(ids[id_count++], x); break; }
    case 2: st = c_fgo_profile_set_label(ra, id, label); SAME(st == fgo_profile_set_label(rb, id, label)); break;
    case 3: st = c_fgo_profile_note_session(ra, id, now, 60); SAME(st == fgo_profile_note_session(rb, id, now, 60)); break;
    case 4: st = c_fgo_profile_backup(ra, id, tag, now, x); SAME(st == fgo_profile_backup(rb, id, tag, now, y)); break;
    case 5: st = c_fgo_profile_backup_changed(ra, id, "auto", now, x); SAME(st == fgo_profile_backup_changed(rb, id, "auto", now, y)); break;
    case 6: st = c_fgo_profile_backup_list(ra, id, names, 8, &n); { const char *from = !st && n ? names[rnd(n < 8 ? n : 8)] : "none"; st = c_fgo_profile_restore(ra, id, from, now, x); SAME(st == fgo_profile_restore(rb, id, from, now, y)); } break;
    case 7: st = c_fgo_profile_backup_list(ra, id, names, 8, &n); { const char *from = !st && n ? names[0] : "Bad"; uint64_t e = seed; if (id_count >= 40) break; st = c_fgo_profile_restore_new(ra, id, from, label, e, now, x); SAME(st == fgo_profile_restore_new(rb, id, from, label, e, now, y)); if (!st) strcpy(ids[id_count++], x); } break;
    case 8: if (rnd(4)) break; st = c_fgo_profile_archive(ra, id, now, x); SAME(st == fgo_profile_archive(rb, id, now, y)); SAME(!st == (strlen(x) > strlen(ra))); if (!st) SAME(!strcmp(x + strlen(ra), y + strlen(rb))); x[0] = y[0] = 0; break;
    default: { /* a session of the game, sometimes with an accident */
        fgo_profile_storage *sa = NULL, *sb = NULL; fgo_arcade_storage ia, ib; fgo_local_master m; fgo_profile_lock *la = NULL, *lb = NULL, *no = NULL; char db[4096];
        snprintf(dir, sizeof dir, "%s/%s", ra, id); snprintf(db, sizeof db, "%s/%s", rb, id);
        st = c_fgo_profile_storage_open(dir, &sa, &ia); SAME(st == fgo_profile_storage_open(db, &sb, &ib));
        if (st) break;
        /* the lock of either version holds the other off */
        SAME(!c_fgo_profile_lock_acquire(dir, &la) && !fgo_profile_lock_acquire(db, &lb));
        SAME(fgo_profile_lock_acquire(dir, &no) == FGO_UNAVAILABLE && c_fgo_profile_lock_acquire(db, &no) == FGO_UNAVAILABLE);
        SAME(c_fgo_profile_backup(ra, id, NULL, now, x) == FGO_UNAVAILABLE && fgo_profile_backup(rb, id, NULL, now, y) == FGO_UNAVAILABLE);
        { fgo_profile_info p, q; SAME(!c_fgo_profile_inspect(ra, id, &p) && !fgo_profile_inspect(rb, id, &q)); SAME(p.in_use == 1); same_info(&p, &q); }
        do random_master(&m); while (!fgo_local_master_valid(&m));
        st = c_fgo_local_master_save(&ia, &m); SAME(st == fgo_local_master_save(&ib, &m));
        for (unsigned i = 0; i < 3; ++i) if (m.card_count) { fgo_issue_outcome o, p; SAME(c_fgo_local_issue_confirm(&ia, &m.cards[0], &o) == fgo_local_issue_confirm(&ib, &m.cards[0], &p) && o == p); }
        SAME(ia.write(ia.user, "quest.local", &now, 8) == ib.write(ib.user, "quest.local", &now, 8));
        c_fgo_profile_lock_release(la); fgo_profile_lock_release(lb); c_fgo_profile_storage_close(sa); fgo_profile_storage_close(sb);
        if (!rnd(6)) { char r[512]; snprintf(r, sizeof r, "%s/save/arcade/master/blob.master.local.%u.fgs", id, rnd(2)); both_write(r, "torn", 4); }
        if (!rnd(10)) { static const char odd[] = "label=x\nplay_seconds= 12abc\nlabel=\x01\ncreated=99999999999999999999999\nother=1\nlast_played="; char r[512]; snprintf(r, sizeof r, "%s/profile.meta", id); both_write(r, odd, sizeof odd - 1); }
        strcpy(y, x); }
    }
    tally(st); SAME(!strcmp(x, y));
}
/* developer sessions, imported by each version */
static char session[4096];
static fgo_status session_read(void *u, const char *name, void *out, uint64_t capacity, uint64_t *bytes) { char p[8192]; (void)u; snprintf(p, sizeof p, "%s/%s", session, name); return fgo_host_save_read(p, out, capacity, bytes); }
static fgo_status session_replace(void *u, const char *name, const void *data, uint64_t bytes) { char p[8192]; (void)u; snprintf(p, sizeof p, "%s/%s", session, name); return fgo_host_save_replace(p, data, bytes); }
static void import_round(const char *base) {
    int made = 0;
    for (int i = 0; i < 12; ++i) {
        fgo_arcade_durable_desc d = {1, 1, "cabinet", 0, {1, NULL, session_read, session_replace}}; fgo_arcade_durable_storage *s; fgo_arcade_storage io; fgo_local_master m; char x[4096] = "", y[4096] = "", p[8192]; fgo_status st;
        snprintf(session, sizeof session, "%s/session-%d", base, i);
        if (i) {
            SAME(!fgo_host_directory(session, 1) && !c_fgo_arcade_durable_create(&d, &s, &io));
            do random_master(&m); while (!fgo_local_master_valid(&m) || (i > 2 && m.registration != 1));
            if (i > 1) SAME(!c_fgo_local_master_save(&io, &m) && !io.write(io.user, "play.local", "abc", 3));
            c_fgo_arcade_durable_destroy(s);
            if (i == 3) { snprintf(p, sizeof p, "%s/arcade/cabinet/blob.master.local.0.fgs", session); SAME(!fgo_host_write(p, "torn", 4, 0)); }
        }
        st = c_fgo_profile_import(ra, session, "session", seed + (uint64_t)i, 1735000000u, x);
        SAME(st == fgo_profile_import(rb, session, "session", seed + (uint64_t)i, 1735000000u, y)); SAME(!strcmp(x, y));
        made += !st;
    }
    SAME(made >= 8);
}
int main(int argc, char **argv) {
    if (test_card_pool(fgo_summon_catalog_set) != FGO_OK) return 2;
    char base[4096]; unsigned long g; fgo_status st;
    if (argc != 2) { fprintf(stderr, "usage: save_compare <absolute scratch directory>\n"); return 2; }
    snprintf(base, sizeof base, "%s/run-%lld-%d", argv[1], (long long)time(NULL), (int)getpid());
    SAME(sizeof(fgo_profile_info) == 352 && sizeof(fgo_local_master) == 54 + 4 * FGO_LOCAL_MASTER_MAX_CARDS && sizeof(fgo_local_issue) == 2 + 4 * FGO_LOCAL_MASTER_MAX_CARDS);
    for (int i = 0; i < 4000; ++i) storage_round();
    printf("format: %lu accepted, %lu refused\n", good, bad); good = bad = 0;
    for (int i = 0; i < 200000; ++i) record_round();
    for (int i = 0; i < 1500; ++i) play_round();
    printf("records: %lu accepted, %lu refused\n", good, bad); g = good; good = bad = 0;
    for (int i = 0; i < 100000; ++i) {
        char t[40]; uint32_t n = rnd(rnd(2) ? 6 : 36); for (uint32_t k = 0; k < n; ++k) t[k] = (char)(rnd(3) ? "ab0-z9"[rnd(6)] : 1 + (int)rnd(255)); t[n] = 0;
        SAME(c_fgo_profile_id_valid(t) == fgo_profile_id_valid(t) && !c_fgo_profile_label_valid(t) == !fgo_profile_label_valid(t));
    }
    snprintf(ra, sizeof ra, "%s/c", base); snprintf(rb, sizeof rb, "%s/rust", base);
    for (int i = 0; i < 500; ++i) { slot_step(1735000000u + (uint64_t)i / 3 * 86400u * 37 % 9000000000u); if (i % 10 == 0) same_slots(); }
    same_slots();
    printf("slots: %lu accepted, %lu refused, %d made\n", good, bad, id_count);
    import_round(base);
    same_slots();
    SAME(g > 1000 && good > 100 && bad > 50 && id_count > 10);
    printf("save_compare: C and Rust agree\n");
    return 0;
}
