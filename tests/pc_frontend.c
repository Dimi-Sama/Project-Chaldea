#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#define _CRT_SECURE_NO_WARNINGS
/* Contract of the PC front end (PC Rebirth): the profile metadata it keeps, recoverable deletion, the reader without a
   profile, the Master session service (bind / unbind of a slot while the game runs) and the menu's state machine,
   driven through its input functions and the original game's modes as the runner feeds them. */
#include "pc_frontend.h"
#include "master_session.h"
#include "profile_store.h"
#include "local_profile.h"
#include "local_master.h"
#include "local_summon.h"
#include "card_pool.h"
#include "ui_canvas.h"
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
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"pc_frontend check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

static uint64_t counter = UINT64_C(0x5eed00000001);
static uint64_t entropy(void *u) { (void)u; return counter += UINT64_C(0x10001); }
static const char NAME[] = "\xe3\x82\xb7\xe3\x82\xad"; /* シキ */

/* host of the menu under test: the real profile store and session service */
typedef struct { const char *root; fgo_master_session *session; int ended, settings, quits, plays; char last_play[FGO_PROFILE_ID_BYTES]; } host;
static fgo_status h_list(void *u, fgo_profile_info *out, uint32_t cap, uint32_t *count) { return fgo_profile_list(((host *)u)->root, out, cap, count); }
static fgo_status h_play(void *u, const char *id, char *why, size_t n) {
    host *h = u; fgo_master_binding b; const fgo_status st = fgo_master_session_bind(h->session, id, 1000, (uint64_t)time(NULL), &b);
    if (st) snprintf(why, n, "status %d", (int)st); else { ++h->plays; snprintf(h->last_play, sizeof h->last_play, "%s", id); }
    return st;
}
static fgo_status h_create(void *u, char id[FGO_PROFILE_ID_BYTES]) { return fgo_master_session_create_slot(((host *)u)->session, (uint64_t)time(NULL), id); }
static fgo_status h_remove(void *u, const char *id, char *where, size_t n) {
    char path[FGO_PROFILE_PATH_BYTES]; const fgo_status st = fgo_profile_archive(((host *)u)->root, id, (uint64_t)time(NULL), path);
    snprintf(where, n, "%s", path); return st;
}
static void h_ended(void *u) { host *h = u; ++h->ended; fgo_master_session_unbind(h->session, 5000000000ull); }
static void h_settings(void *u) { ++((host *)u)->settings; }
static void h_quit(void *u) { ++((host *)u)->quits; }
/* Master creation host (V0.2): the game's name check answered by the test, creation = a slot bound as the runner binds it */
typedef struct { host *base; fgo_frontend *f; int checks, creates, answer_now; fgo_name_problem answer; char checked[64], name[64], slot[FGO_PROFILE_ID_BYTES]; uint32_t look; } chost;
static chost ch;
static void h_check(void *u, const char *name) { (void)u; ++ch.checks; snprintf(ch.checked, sizeof ch.checked, "%s", name); if (ch.answer_now) fgo_frontend_name_checked(ch.f, 1, ch.answer); }
static fgo_status h_create_master(void *u, const char *slot, const char *name, uint32_t look, char out[FGO_PROFILE_ID_BYTES], char *why, size_t n) {
    host *h = u; char id[FGO_PROFILE_ID_BYTES] = ""; fgo_master_binding b; fgo_status st = FGO_OK;
    if (slot && slot[0]) snprintf(id, sizeof id, "%s", slot); else st = fgo_master_session_create_slot(h->session, (uint64_t)time(NULL), id);
    if (!st) st = fgo_master_session_bind(h->session, id, 1000, (uint64_t)time(NULL), &b);
    if (st) { snprintf(why, n, "status %d", (int)st); return st; }
    ++ch.creates; snprintf(ch.name, sizeof ch.name, "%s", name); snprintf(ch.slot, sizeof ch.slot, "%s", id); ch.look = look;
    snprintf(out, FGO_PROFILE_ID_BYTES, "%s", id); return FGO_OK;
}
static void text(fgo_frontend *f, uint32_t cp) { fgo_host_input_event e = {FGO_HOST_TEXT, cp}; fgo_frontend_key(f, 1, &e); }
static void pad_press(fgo_frontend *f, uint32_t buttons) { static uint64_t t = 1000; fgo_gamepad_state pad = {0}; pad.connected = 1; pad.buttons = buttons; fgo_frontend_pad(f, ++t, &pad); pad.buttons = 0; fgo_frontend_pad(f, ++t, &pad); }
static void key(fgo_frontend *f, uint32_t code) { fgo_host_input_event e = {FGO_HOST_KEY_DOWN, code}, up = {FGO_HOST_KEY_UP, code}; fgo_frontend_key(f, 1, &e); fgo_frontend_key(f, 1, &up); }
static int describes(const fgo_frontend *f, const char *what) { char d[1200]; fgo_frontend_describe(f, d, sizeof d); return strstr(d, what) != NULL; }

/* A PNG of a layer with the bar layer composited over it (uncompressed deflate; for looking at the artwork, FGO_LOADING_PNG_DIR). */
static uint32_t crc_table[256];
static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n) {
    if (!crc_table[1]) for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; crc_table[i] = c; }
    crc = ~crc; while (n--) crc = crc_table[(crc ^ *p++) & 255] ^ (crc >> 8); return ~crc;
}
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static int png_chunk(FILE *f, const char *type, const uint8_t *data, size_t n) {
    uint8_t head[8]; put32(head, (uint32_t)n); memcpy(head + 4, type, 4);
    uint32_t crc = crc32_update(0, head + 4, 4); crc = crc32_update(crc, data, n);
    uint8_t tail[4]; put32(tail, crc);
    return fwrite(head, 1, 8, f) == 8 && (!n || fwrite(data, 1, n, f) == n) && fwrite(tail, 1, 4, f) == 4;
}
static int write_png_with_bar(const char *path, const fgo_overlay_layer *full, const fgo_overlay_layer *bar) {
    const size_t w = full->w, h = full->h, row = w * 3 + 1, raw = row * h;
    uint8_t *img = malloc(raw); if (!img) return 0;
    for (size_t y = 0; y < h; ++y) {
        img[y * row] = 0;
        for (size_t x = 0; x < w; ++x) {
            uint32_t px = full->pixels[y * w + x];
            if (bar && bar->w && (int32_t)x >= bar->x && (int32_t)y >= bar->y && x < (size_t)bar->x + bar->w && y < (size_t)bar->y + bar->h) {
                const uint32_t s = bar->pixels[(y - (size_t)bar->y) * bar->w + (x - (size_t)bar->x)], k = 255 - (s >> 24);
                const uint32_t r = (s & 255) + ((px & 255) * k + 127) / 255, g = ((s >> 8) & 255) + (((px >> 8) & 255) * k + 127) / 255, b = ((s >> 16) & 255) + (((px >> 16) & 255) * k + 127) / 255;
                px = (r > 255 ? 255 : r) | ((g > 255 ? 255 : g) << 8) | ((b > 255 ? 255 : b) << 16);
            }
            img[y * row + 1 + x * 3] = (uint8_t)(px & 255); img[y * row + 2 + x * 3] = (uint8_t)((px >> 8) & 255); img[y * row + 3 + x * 3] = (uint8_t)((px >> 16) & 255);
        }
    }
    size_t blocks = (raw + 65534) / 65535, zn = 2 + raw + blocks * 5 + 4; uint8_t *z = malloc(zn); if (!z) { free(img); return 0; }
    size_t at = 0; z[at++] = 0x78; z[at++] = 0x01; uint32_t a1 = 1, a2 = 0;
    for (size_t off = 0; off < raw; off += 65535) {
        const size_t n = raw - off < 65535 ? raw - off : 65535;
        z[at++] = off + n >= raw; z[at++] = (uint8_t)n; z[at++] = (uint8_t)(n >> 8); z[at++] = (uint8_t)~n; z[at++] = (uint8_t)(~n >> 8);
        memcpy(z + at, img + off, n); at += n;
    }
    for (size_t i = 0; i < raw; ++i) { a1 = (a1 + img[i]) % 65521; a2 = (a2 + a1) % 65521; }
    put32(z + at, (a2 << 16) | a1); at += 4;
    uint8_t ihdr[13]; put32(ihdr, (uint32_t)w); put32(ihdr + 4, (uint32_t)h); ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    FILE *f = fopen(path, "wb"); int ok = f != NULL;
    if (ok) { static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10}; ok = fwrite(sig, 1, 8, f) == 8 && png_chunk(f, "IHDR", ihdr, 13) && png_chunk(f, "IDAT", z, at) && png_chunk(f, "IEND", NULL, 0); fclose(f); }
    free(img); free(z); return ok;
}

int main(int argc, char **argv) {
    if (test_card_pool(fgo_summon_catalog_set) != FGO_OK) return 2;
    unsigned checks = 0;
    char root[FGO_PROFILE_PATH_BYTES], dir[FGO_PROFILE_PATH_BYTES], where[FGO_PROFILE_PATH_BYTES];
    char a[FGO_PROFILE_ID_BYTES], b[FGO_PROFILE_ID_BYTES];
    static fgo_profile_info info, list[8]; uint32_t count = 0;
    const uint64_t now = UINT64_C(1793577600); /* 2026-11-02 00:00:00 UTC */
    if (argc != 2) { fprintf(stderr, "usage: pc_frontend_tests <absolute scratch directory>\n"); return 2; }
    snprintf(root, sizeof root, "%s/run-%lld-%d/profiles", argv[1], (long long)time(NULL), (int)getpid());

    /* ---- text: UTF-8, kana, wide cells, fitting ---- */
    { fgo_ui_font font = {0}; CHECK(fgo_ui_font_scale(&font, 1.0f));
      CHECK(fgo_ui_text_width(&font, "AB") == 16);
      CHECK(fgo_ui_text_width(&font, NAME) == 32);                          /* two wide katakana */
      CHECK(fgo_ui_text_width(&font, "\xc3\xa9t\xc3\xa9") == 24);           /* été: Latin-1 is narrow */
      CHECK(fgo_ui_text_width(&font, "\xff") == 8);                         /* malformed byte: one narrow cell */
      char fitted[64]; const int32_t w = fgo_ui_text_fit(&font, "Fujimaru Ritsuka", 80, fitted, sizeof fitted);
      CHECK(w <= 80 && strlen(fitted) < strlen("Fujimaru Ritsuka") + 3 && strstr(fitted, "\xe2\x80\xa6"));
      CHECK(fgo_ui_text_fit(&font, "short", 80, fitted, sizeof fitted) == 40 && !strcmp(fitted, "short"));
      uint32_t px[64 * 20] = {0}; fgo_ui_canvas c = {px, 64, 20, 64};
      CHECK(fgo_ui_text(&c, &font, 0, 0, NAME, fgo_ui_rgba(255, 255, 255, 255)) == 32);
      unsigned lit = 0; for (unsigned i = 0; i < 64 * 20; ++i) lit += px[i] != 0; CHECK(lit > 20);
      fgo_ui_font_free(&font); }

    /* ---- profile metadata and recoverable deletion ---- */
    CHECK(fgo_profile_create(root, "", UINT64_C(0xaaaa00000001), now, a) == FGO_OK);
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.last_played_unix == 0 && info.play_seconds == 0);
    CHECK(fgo_profile_note_session(root, a, now + 60, 0) == FGO_OK);
    CHECK(fgo_profile_note_session(root, a, now + 60, 125) == FGO_OK);
    CHECK(fgo_profile_note_session(root, a, now + 30, 5) == FGO_OK);         /* an older start never moves last_played back */
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.last_played_unix == now + 60 && info.play_seconds == 130 && info.created_unix == now);
    CHECK(fgo_profile_set_label(root, a, "Main") == FGO_OK);                 /* a label change keeps the session keys */
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && !strcmp(info.label, "Main") && info.play_seconds == 130);
    CHECK(fgo_profile_note_session(root, "..", now, 1) == FGO_INVALID && fgo_profile_note_session(root, "m-ffffffffffff", now, 1) == FGO_UNAVAILABLE);
    { fgo_profile_lock *lock = NULL; CHECK(fgo_profile_dir(root, a, dir) == FGO_OK && fgo_profile_lock_acquire(dir, &lock) == FGO_OK);
      CHECK(fgo_profile_archive(root, a, now, where) == FGO_UNAVAILABLE);   /* in use: refused, nothing moved */
      fgo_profile_lock_release(lock); }
    CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 1);
    CHECK(fgo_profile_archive(root, a, now, where) == FGO_OK && strstr(where, ".deleted") && strstr(where, a));
    CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 0);  /* not listed any more */
    CHECK(fgo_host_directory(where, 0) == FGO_OK);                          /* but kept */
    CHECK(fgo_profile_archive(root, a, now, where) == FGO_UNAVAILABLE);

    /* ---- the reader without a profile ---- */
    { fgo_local_reader *r = NULL; fgo_local_reader_policy pol = {1, 1000}; fgo_local_card card; fgo_local_identity who;
      CHECK(fgo_local_reader_create_unbound(&pol, &r) == FGO_OK && !fgo_local_reader_bound(r));
      CHECK(fgo_local_reader_start(r, 0, 10) == 1);
      fgo_local_reader_card(r, 1000000, &card); CHECK(card.aime_id == 0xffffffffu && fgo_local_reader_busy(r, 1000000)); /* waits, no card */
      fgo_local_identity_from_id(0x12345678u, &who);
      CHECK(fgo_local_reader_bind(r, &who, 2000000) == FGO_OK && fgo_local_reader_bound(r));
      fgo_local_reader_card(r, 2000500, &card); CHECK(card.aime_id == 0xffffffffu);   /* the delay counts from the bind */
      fgo_local_reader_card(r, 2001000, &card); CHECK(card.aime_id == 0x12345678u && !fgo_local_reader_busy(r, 2001000));
      CHECK(fgo_local_reader_bind(r, NULL, 3000000) == FGO_OK && !fgo_local_reader_bound(r));
      CHECK(fgo_local_reader_start(r, 0, 3000001) == 1); fgo_local_reader_card(r, 9000000, &card); CHECK(card.aime_id == 0xffffffffu);
      fgo_local_reader_stats st; fgo_local_reader_stats_get(r, &st); CHECK(st.binds == 1 && st.presentations == 1);
      fgo_local_reader_destroy(r); }

    /* ---- the Master session service ---- */
    fgo_local_reader *reader = NULL; fgo_local_reader_policy policy = {1, 0}; fgo_master_session *ms = NULL; fgo_arcade_storage store;
    CHECK(fgo_local_reader_create_unbound(&policy, &reader) == FGO_OK);
    { fgo_master_session_desc bad = {FGO_MASTER_SESSION_VERSION, "relative/profiles", reader, entropy, NULL};
      CHECK(fgo_master_session_create(&bad, &ms, &store) == FGO_INVALID && !ms); }
    fgo_master_session_desc sd = {FGO_MASTER_SESSION_VERSION, root, reader, entropy, NULL};
    CHECK(fgo_master_session_create(&sd, &ms, &store) == FGO_OK && ms && !fgo_master_session_bound(ms)[0]);
    { uint8_t buf[64]; uint64_t n = 0; CHECK(store.read(store.user, FGO_LOCAL_MASTER_KEY, buf, sizeof buf, &n) == FGO_UNAVAILABLE);
      CHECK(store.write(store.user, "x.local", buf, 4) == FGO_UNAVAILABLE); }       /* nothing bound: nothing reached */
    CHECK(fgo_master_session_create_slot(ms, now, a) == FGO_OK);
    CHECK(fgo_master_session_create_slot(ms, now + 1, b) == FGO_OK && strcmp(a, b));
    fgo_master_binding bound;
    CHECK(fgo_master_session_bind(ms, a, 100, now + 100, &bound) == FGO_OK && !strcmp(fgo_master_session_bound(ms), a));
    CHECK(bound.profile_id != 0 && bound.info.state == FGO_PROFILE_EMPTY && !bound.backup[0]);
    CHECK(fgo_local_reader_bound(reader));
    CHECK(fgo_master_session_bind(ms, b, 100, now, &bound) == FGO_INVALID);           /* one slot at a time */
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.in_use == 1 && info.last_played_unix == now + 100);
    CHECK(fgo_profile_archive(root, a, now, where) == FGO_UNAVAILABLE);              /* a bound slot cannot be deleted */
    /* the game registers a Master through the forwarding store */
    { int kept = 0; fgo_master_card card; CHECK(fgo_local_master_save_provisional(&store, NAME, 0, &kept) == FGO_OK);
      CHECK(fgo_summon_starter(7, 1, &card) == FGO_OK && fgo_local_master_register(&store, &card, 1, &kept) == FGO_OK); }
    const uint32_t first_identity = bound.profile_id;
    CHECK(fgo_master_session_unbind(ms, 100 + 61000000000ull) == FGO_OK && !fgo_master_session_bound(ms)[0] && !fgo_local_reader_bound(reader));
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.in_use == 0 && info.state == FGO_PROFILE_REGISTERED && !strcmp(info.master_name, NAME));
    CHECK(info.play_seconds == 61);
    { uint8_t buf[64]; uint64_t n = 0; CHECK(store.read(store.user, FGO_LOCAL_MASTER_KEY, buf, sizeof buf, &n) == FGO_UNAVAILABLE); }
    /* the second Master in the same process: its own identity, its own records */
    CHECK(fgo_master_session_bind(ms, b, 200, now + 200, &bound) == FGO_OK && bound.profile_id != first_identity);
    { static fgo_local_master m; CHECK(fgo_local_master_load(&store, &m) == FGO_UNAVAILABLE); }   /* nothing of Master A leaks in */
    CHECK(fgo_master_session_unbind(ms, 300) == FGO_OK);
    /* back to A: the same identity as before, a session backup of its now registered records */
    CHECK(fgo_master_session_bind(ms, a, 400, now + 400, &bound) == FGO_OK && bound.profile_id == first_identity && bound.backup[0]);
    { static fgo_local_master m; CHECK(fgo_local_master_load(&store, &m) == FGO_OK && m.registration == FGO_MASTER_REGISTERED); }
    CHECK(fgo_master_session_unbind(ms, 500) == FGO_OK);
    CHECK(fgo_master_session_bind(ms, a, 600, now + 600, &bound) == FGO_OK && !bound.backup[0]);   /* unchanged: no second backup */
    CHECK(fgo_master_session_unbind(ms, 700) == FGO_OK);
    CHECK(fgo_master_session_bind(ms, "m-ffffffffffff", 800, now, &bound) == FGO_UNAVAILABLE && !fgo_master_session_bound(ms)[0]);
    { fgo_profile_lock *lock = NULL; CHECK(fgo_profile_dir(root, b, dir) == FGO_OK && fgo_profile_lock_acquire(dir, &lock) == FGO_OK);
      CHECK(fgo_master_session_bind(ms, b, 900, now, &bound) == FGO_UNAVAILABLE && !fgo_local_reader_bound(reader)); /* another process */
      fgo_profile_lock_release(lock); }
    { fgo_master_session_stats st; fgo_master_session_stats_get(ms, &st); CHECK(st.binds == 4 && st.unbinds == 4 && st.bind_failures == 2); }

    /* ---- the menu ---- */
    host h = {root, ms, 0, 0, 0, 0, ""};
    fgo_frontend_desc fd = {"Test platform", "test build", root, {&h, h_list, h_play, h_create, h_remove, h_ended, h_settings, h_quit}};
    fgo_frontend *f = fgo_frontend_create(&fd);
    CHECK(f && fgo_frontend_visible(f) && fgo_frontend_get_phase(f) == FGO_FRONTEND_MENU);
    CHECK(describes(f, "screen=main") && describes(f, "focus=\"Continue\"") && describes(f, "slots=2"));
    { char want[64]; snprintf(want, sizeof want, "continue=%s", a); CHECK(describes(f, want)); }   /* the registered Master, last played */
    fgo_overlay_layer layer;
    fgo_frontend_present(f, 2, 1280, 720, &layer);
    CHECK(layer.w == 1280 && layer.h == 720 && layer.pixels && layer.version > 0);
    { const uint64_t v = layer.version; fgo_frontend_present(f, 3, 1280, 720, &layer); CHECK(layer.version == v); } /* no change, no redraw */
    /* navigation wraps and skips nothing enabled */
    key(f, FGO_KEY_DOWN); CHECK(describes(f, "focus=\"New Game\""));
    key(f, FGO_KEY_UP); key(f, FGO_KEY_UP); CHECK(describes(f, "focus=\"Exit Game\""));
    key(f, FGO_KEY_ENTER); CHECK(describes(f, "dialog=exit") && describes(f, "dialog_focus=1"));   /* Cancel is the default */
    key(f, FGO_KEY_ENTER); CHECK(describes(f, "dialog=none") && h.quits == 0);
    key(f, FGO_KEY_DOWN); key(f, FGO_KEY_DOWN); key(f, FGO_KEY_DOWN); key(f, FGO_KEY_DOWN);    /* Exit -> Continue -> New -> Load -> Settings */
    CHECK(describes(f, "focus=\"Settings\"")); key(f, FGO_KEY_ENTER); CHECK(h.settings == 1);
    key(f, FGO_KEY_DOWN); key(f, FGO_KEY_ENTER); CHECK(describes(f, "screen=about")); key(f, FGO_KEY_ESCAPE); CHECK(describes(f, "screen=main"));
    /* Load: a slot list, the "new Master" row, Delete with confirmation */
    key(f, FGO_KEY_UP); key(f, FGO_KEY_UP); CHECK(describes(f, "focus=\"Load Game\"")); key(f, FGO_KEY_ENTER);
    CHECK(describes(f, "screen=load") && describes(f, "slot=") && describes(f, "button=Play"));
    /* gamepad: B goes back, A opens Load again */
    { fgo_gamepad_state pad = {0}; pad.connected = 1; pad.buttons = FGO_PAD_B; fgo_frontend_pad(f, 10, &pad); pad.buttons = 0; fgo_frontend_pad(f, 11, &pad);
      CHECK(describes(f, "screen=main")); pad.buttons = FGO_PAD_A; fgo_frontend_pad(f, 12, &pad); pad.buttons = 0; fgo_frontend_pad(f, 13, &pad);
      CHECK(describes(f, "screen=load")); }
    /* every key went to the menu while it is visible */
    { fgo_host_input_event e = {FGO_HOST_KEY_DOWN, FGO_KEY_E}; CHECK(fgo_frontend_key(f, 20, &e) == 1); }
    /* the slot list is oldest first: a, b; focus starts on the Continue slot (a) */
    { char want[32]; snprintf(want, sizeof want, "slot=0/2"); CHECK(describes(f, want)); }
    key(f, FGO_KEY_DOWN); key(f, FGO_KEY_DELETE); CHECK(describes(f, "dialog=delete") && describes(f, "dialog_focus=1"));
    key(f, FGO_KEY_LEFT); CHECK(describes(f, "dialog_focus=0")); key(f, FGO_KEY_ENTER);
    CHECK(describes(f, "dialog=none") && describes(f, "slots=1") && describes(f, "notice="));
    /* play the remaining Master: STARTING until the game is in its session, then nothing drawn and no input taken */
    key(f, FGO_KEY_UP); CHECK(describes(f, "slot=0/1")); key(f, FGO_KEY_ENTER);
    CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING && fgo_frontend_wants_start(f) && h.plays == 1 && !strcmp(h.last_play, a));
    fgo_frontend_present(f, 30, 1280, 720, &layer); CHECK(layer.w == 1280);
    fgo_frontend_game(f, 31, 1, 1, 5); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING);
    fgo_frontend_game(f, 32, 1, 2, 7); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING && fgo_frontend_visible(f)); /* the selector stays covered */
    { fgo_host_input_event e = {FGO_HOST_KEY_DOWN, FGO_KEY_ESCAPE}; fgo_frontend_key(f, 32, &e); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING && h.ended == 0); } /* no cancel in mode 2 */
    fgo_frontend_session_ready(f, 33); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_IN_GAME && !fgo_frontend_visible(f) && !fgo_frontend_wants_start(f));
    fgo_frontend_present(f, 33, 1280, 720, &layer); CHECK(layer.w == 0);
    { fgo_host_input_event e = {FGO_HOST_KEY_DOWN, FGO_KEY_E}; CHECK(fgo_frontend_key(f, 34, &e) == 0); }
    { fgo_pointer_event e = {FGO_POINTER_DOWN, 100, 100}; CHECK(fgo_frontend_pointer(f, 35, &e) == 0); }
    fgo_frontend_game(f, 36, 0, 1, 5); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_IN_GAME);   /* unreadable: no change */
    fgo_frontend_game(f, 37, 1, 2, 8); CHECK(h.ended == 0);
    /* the original ends the session (back to its attract): the slot is released and the menu returns */
    fgo_frontend_game(f, 38, 1, 1, 4);
    CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_MENU && h.ended == 1 && !fgo_master_session_bound(ms)[0] && describes(f, "Session ended"));
    CHECK(describes(f, "screen=main") && describes(f, "focus=\"Continue\""));
    /* a start can be cancelled while the game has not left its attract */
    key(f, FGO_KEY_ENTER); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING && h.plays == 2);
    key(f, FGO_KEY_ESCAPE); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_MENU && h.ended == 2 && !fgo_master_session_bound(ms)[0]);
    /* New Game: a new slot, bound, STARTING */
    key(f, FGO_KEY_DOWN); CHECK(describes(f, "focus=\"New Game\"")); key(f, FGO_KEY_ENTER); CHECK(describes(f, "dialog=new"));
    key(f, FGO_KEY_ENTER); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING && h.plays == 3 && strcmp(h.last_play, a));
    fgo_frontend_game(f, 40, 1, 1, 5); fgo_frontend_game(f, 41, 1, 2, 7);
    CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_IN_GAME);  /* a new Master sees the selector at once: its registration is there */
    fgo_frontend_game(f, 42, 1, 1, 4); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_MENU && h.ended == 3);
    /* a registered Master's selector is shown anyway after the cover time */
    key(f, FGO_KEY_HOME); CHECK(describes(f, "focus=\"Continue\"")); key(f, FGO_KEY_ENTER); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING);
    fgo_frontend_session_ready(f, 99); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING);   /* still in the attract: no effect */
    fgo_frontend_game(f, 100, 1, 2, 7); fgo_frontend_game(f, 100 + FGO_FRONTEND_SELECTOR_COVER_NS - 1, 1, 2, 7); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_STARTING);
    fgo_frontend_game(f, 100 + FGO_FRONTEND_SELECTOR_COVER_NS, 1, 2, 7); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_IN_GAME);
    { fgo_frontend_counters c; fgo_frontend_get_counters(f, &c); CHECK(c.slots_created == 1 && c.slots_removed == 1 && c.sessions_started == 3 && c.sessions_ended == 2 && c.starts_cancelled == 1); }
    /* the game shutting down hides the menu */
    fgo_frontend_game(f, 50, 1, 6, 50); CHECK(fgo_frontend_get_phase(f) == FGO_FRONTEND_CLOSING && !fgo_frontend_visible(f));
    /* pointer: a menu at 1920x1080 is hit-tested in view pixels */
    { fgo_frontend *g = fgo_frontend_create(&fd); fgo_frontend_present(g, 1, 1920, 1080, &layer); CHECK(layer.w == 1920);
      fgo_pointer_event outside = {FGO_POINTER_DOWN, 65000, 30000}; CHECK(fgo_frontend_pointer(g, 2, &outside) == 1 && describes(g, "screen=main"));
      fgo_frontend_destroy(g); }
    /* the screens as data (an engine renderer draws them; PC Rebirth V0.2.5) */
    fgo_master_session_unbind(ms, 9000000000ull);   /* the first menu's session (that menu is closing) */
    { fgo_frontend *g = fgo_frontend_create(&fd); static fgo_frontend_view v;
      fgo_frontend_get_view(g, &v);
      CHECK(v.screen == FGO_VIEW_MAIN && v.native && v.rows == 6 && v.total == 6 && v.buttons == 0 && !v.dialog && !strcmp(v.row[0].label, "Continue"));
      CHECK(v.row[0].focused && v.row[0].enabled && v.row[0].detail[0] && !v.row[1].focused && v.hints[0]);   /* the Continue Master's name and cards */
      /* the renderer draws: the front end's own layer is not drawn, input is unchanged */
      fgo_frontend_set_external(g, 1); CHECK(fgo_frontend_external(g)); fgo_frontend_present(g, 3, 1920, 1080, &layer); CHECK(layer.w == 0);
      key(g, FGO_KEY_DOWN); fgo_frontend_get_view(g, &v); CHECK(v.row[1].focused && !v.row[0].focused);
      /* a pointer on row 2 (Load Game) of the drawn view */
      fgo_frontend_view_pointer(g, 4, 0, 2); fgo_frontend_get_view(g, &v);
      CHECK(v.screen == FGO_VIEW_LOAD && v.total >= 2 && v.rows == v.total && v.buttons == 3 && v.button[0].kind == FGO_VB_PLAY && v.button[0].focused &&
            v.button[1].kind == FGO_VB_DELETE && v.button[2].kind == FGO_VB_BACK && !strcmp(v.row[v.rows - 1].label, "+  Create a new Master"));
      fgo_frontend_view_pointer(g, 5, 1, 2); fgo_frontend_get_view(g, &v); CHECK(v.screen == FGO_VIEW_MAIN);   /* Back */
      /* Exit: a dialog over the screen, Cancel focused; its Cancel through the pointer */
      key(g, FGO_KEY_ESCAPE); key(g, FGO_KEY_ENTER); fgo_frontend_get_view(g, &v);
      CHECK(v.dialog && v.dialog_buttons == 2 && v.dialog_button[0].kind == FGO_VB_EXIT && v.dialog_button[1].focused && !strcmp(v.dialog_title, "Exit Game"));
      fgo_frontend_view_pointer(g, 6, 0, 0); fgo_frontend_get_view(g, &v); CHECK(v.dialog);       /* rows are not reachable under a dialog */
      fgo_frontend_view_pointer(g, 7, 2, 1); fgo_frontend_get_view(g, &v); CHECK(!v.dialog && h.quits == 0);
      /* About: text and Back */
      key(g, FGO_KEY_UP); key(g, FGO_KEY_ENTER); fgo_frontend_get_view(g, &v);
      CHECK(v.screen == FGO_VIEW_ABOUT && v.body[0] && v.buttons == 1 && v.button[0].kind == FGO_VB_BACK);
      fgo_frontend_view_pointer(g, 8, 1, 0); fgo_frontend_get_view(g, &v); CHECK(v.screen == FGO_VIEW_MAIN);
      /* STARTING: Cancel while in the attract; nothing drawn in a session */
      key(g, FGO_KEY_UP); key(g, FGO_KEY_UP); key(g, FGO_KEY_UP); key(g, FGO_KEY_UP); key(g, FGO_KEY_ENTER); fgo_frontend_get_view(g, &v);
      CHECK(v.screen == FGO_VIEW_STARTING && v.buttons == 1 && v.button[0].enabled && !v.covered);
      fgo_frontend_view_pointer(g, 9, 1, 0); CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_MENU);
      fgo_frontend_set_external(g, 0); fgo_frontend_present(g, 10, 1920, 1080, &layer); CHECK(layer.w == 1920);
      /* a backend without the settings menu: the item is disabled and the prompts do not offer it */
      fgo_frontend_get_view(g, &v); CHECK(v.row[3].enabled && strstr(v.hints, "Settings"));
      fgo_frontend_set_settings_available(g, 0); fgo_frontend_get_view(g, &v); CHECK(!v.row[3].enabled && !strstr(v.hints, "Settings"));
      fgo_frontend_destroy(g); }
    { static fgo_frontend_view v; fgo_frontend_get_view(f, &v); CHECK(v.screen == FGO_VIEW_HIDDEN); }   /* closing: nothing */
    fgo_frontend_destroy(f);

    /* ---- Master creation: the name and its rules (master_create.h) ---- */
    { fgo_name_field n; char u[FGO_MASTER_NAME_UTF8_BYTES]; uint32_t bad = 1;
      fgo_name_clear(&n); CHECK(fgo_name_check(&n, &bad) == FGO_NAME_EMPTY && bad == 0);
      CHECK(fgo_name_insert(&n, 'S') == 1 && fgo_name_insert(&n, 'k') == 1 && n.len == 2 && n.cursor == 2);
      fgo_name_move(&n, -1); CHECK(fgo_name_insert(&n, 'h') == 1 && n.cursor == 2); fgo_name_end(&n);    /* "Shk": inserted at the caret */
      CHECK(fgo_name_utf8(&n, u, sizeof u) == 3 && !strcmp(u, "Shk"));
      CHECK(fgo_name_insert(&n, 0xe9) == 1);                     /* é: Latin-1 letters are kept as typed */
      CHECK(fgo_name_insert(&n, 0x4e00) == -1 && n.len == 4);    /* a kanji: refused, nothing changes */
      CHECK(fgo_name_insert(&n, 0x07) == -1 && fgo_name_insert(&n, 0xd7) == -1 && fgo_name_insert(&n, 0x1f600) == -1);
      fgo_name_backspace(&n); fgo_name_home(&n); fgo_name_delete(&n); CHECK(fgo_name_utf8(&n, u, sizeof u) == 2 && !strcmp(u, "hk") && n.cursor == 0);
      fgo_name_backspace(&n); CHECK(n.len == 2);                 /* nothing before the caret */
      fgo_name_clear(&n); for (int i = 0; i < 12; ++i) CHECK(fgo_name_insert(&n, 0x30a2 + (uint32_t)i % 3) == 1);
      CHECK(fgo_name_insert(&n, 0x30a2) == 0 && n.len == FGO_MASTER_NAME_MAX_CHARS);   /* 12 characters, the original's limit */
      CHECK(fgo_name_utf8(&n, u, sizeof u) == 36 && fgo_name_check(&n, NULL) == FGO_NAME_OK);
      fgo_name_clear(&n); CHECK(fgo_name_insert_utf8(&n, NAME, &bad) == 2 && bad == 0 && fgo_name_check(&n, NULL) == FGO_NAME_OK);
      CHECK(fgo_name_utf8(&n, u, sizeof u) == 6 && !strcmp(u, NAME));
      fgo_name_clear(&n); CHECK(fgo_name_insert_utf8(&n, "A\xe6\xbc\xa2" "B", &bad) == 2 && bad == 0x6f22); /* 漢 refused, the rest kept */
      fgo_name_clear(&n); CHECK(fgo_name_insert_utf8(&n, "A\xff\xfe" "B", &bad) == 2 && bad == 0xfffd);      /* malformed bytes refused */
      fgo_name_clear(&n); fgo_name_insert(&n, ' '); fgo_name_insert(&n, 0x3000); CHECK(fgo_name_check(&n, NULL) == FGO_NAME_BLANK);
      fgo_name_insert(&n, 'x'); CHECK(fgo_name_check(&n, NULL) == FGO_NAME_OK);
      CHECK(fgo_name_problem_text(FGO_NAME_GAME_WORD)[0] && fgo_name_problem_text(FGO_NAME_EMPTY)[0]);
      /* the on-screen keyboard: every key types an accepted character; the katakana page is the hiragana page + 0x60 */
      CHECK(fgo_osk_rows(FGO_OSK_HIRAGANA) == 9 && fgo_osk_rows(FGO_OSK_LATIN) == 7 && fgo_osk_rows(FGO_OSK_ACCENTED) == 6 && fgo_osk_rows(FGO_OSK_PAGES) == 0);
      CHECK(fgo_osk_cell(FGO_OSK_HIRAGANA, 0, 0) == 0x3042 && fgo_osk_cell(FGO_OSK_KATAKANA, 0, 0) == 0x30a2 && fgo_osk_cell(FGO_OSK_LATIN, 0, 0) == 'A');
      CHECK(fgo_osk_cell(FGO_OSK_HIRAGANA, 4, 6) == 0x30fc && fgo_osk_cell(FGO_OSK_KATAKANA, 4, 6) == 0x30fc && fgo_osk_cell(FGO_OSK_HIRAGANA, 4, 8) == 0);
      CHECK(fgo_osk_cell(FGO_OSK_HIRAGANA, 9, 0) == 0 && fgo_osk_cell(FGO_OSK_HIRAGANA, 0, 10) == 0);
      { unsigned keys = 0, ok = 1; for (int p = 0; p < FGO_OSK_PAGES; ++p) for (int r = 0; r < fgo_osk_rows(p); ++r) for (int k = 0; k < FGO_OSK_COLUMNS; ++k) {
            const uint32_t cp = fgo_osk_cell(p, r, k); if (cp) { ++keys; ok &= (unsigned)fgo_name_char_allowed(cp); } }
        CHECK(ok && keys > 200); } }

    /* ---- Master creation: the screen ---- */
    fgo_master_session_unbind(ms, 6000000000ull);   /* the last session above ended with the game's shutdown */
    { fgo_frontend_desc cd = fd; cd.host.check_name = h_check; cd.host.create_master = h_create_master;
      ch.base = &h; ch.answer_now = 0;
      fgo_frontend *g = fgo_frontend_create(&cd); ch.f = g; CHECK(g != NULL);
      fgo_frontend_present(g, 1, 1280, 800, &layer); CHECK(layer.w == 1280 && layer.h == 800);   /* the Steam Deck's 16:10 view */
      CHECK(describes(g, "focus=\"Continue\"") && describes(g, "slots=2"));   /* a (registered) + the empty slot New Game made */
      key(g, FGO_KEY_DOWN); key(g, FGO_KEY_ENTER); CHECK(describes(g, "screen=create") && describes(g, "step=slot") && describes(g, "create_slot=-1/1"));
      fgo_frontend_present(g, 2, 1280, 800, &layer); CHECK(layer.w == 1280);
      /* an occupied slot cannot be chosen: an existing Master is never overwritten */
      key(g, FGO_KEY_UP); key(g, FGO_KEY_ENTER); CHECK(describes(g, "dialog=message") && describes(g, "step=slot") && ch.creates == 0);
      key(g, FGO_KEY_ENTER); key(g, FGO_KEY_DOWN); key(g, FGO_KEY_DOWN); CHECK(describes(g, "create_slot=-1/2"));   /* the "new save slot" row */
      key(g, FGO_KEY_ENTER); CHECK(describes(g, "step=name") && describes(g, "create_slot=-1/2") && describes(g, "field=1"));
      fgo_frontend_present(g, 3, 1280, 800, &layer); CHECK(layer.w == 1280);
      /* typing: text events edit the name; letter keys do not navigate */
      text(g, 'S'); text(g, 'h'); text(g, 'i'); text(g, 'k'); text(g, 'i'); CHECK(describes(g, "name=\"Shiki\" cursor=5"));
      key(g, FGO_KEY_W); key(g, FGO_KEY_A); CHECK(describes(g, "step=name") && describes(g, "name=\"Shiki\""));
      text(g, 0x4e00); CHECK(describes(g, "name=\"Shiki\"") && describes(g, "problem="));
      key(g, FGO_KEY_LEFT); key(g, FGO_KEY_BACKSPACE); CHECK(describes(g, "name=\"Shii\" cursor=3"));
      key(g, FGO_KEY_END); key(g, FGO_KEY_BACKSPACE); text(g, 'k'); text(g, 'i'); CHECK(describes(g, "name=\"Shiki\""));
      for (int i = 0; i < 9; ++i) text(g, 'x');
      CHECK(describes(g, "name=\"Shikixxxxxxx\"") && describes(g, "at most 12"));   /* 12 characters */
      for (int i = 0; i < 7; ++i) key(g, FGO_KEY_BACKSPACE);
      /* back to the slot step keeps the name; Next asks the game's checks, which may refuse */
      key(g, FGO_KEY_ESCAPE); CHECK(describes(g, "step=slot")); key(g, FGO_KEY_ENTER); CHECK(describes(g, "step=name") && describes(g, "name=\"Shiki\""));
      key(g, FGO_KEY_ENTER); CHECK(ch.checks == 1 && !strcmp(ch.checked, "Shiki") && describes(g, " checking"));
      text(g, 'z'); CHECK(describes(g, "name=\"Shiki\""));            /* no editing while the game checks */
      fgo_frontend_name_checked(g, 4, FGO_NAME_GAME_WORD); CHECK(describes(g, "step=name") && describes(g, "refused words") && !describes(g, " checking"));
      ch.answer_now = 1; ch.answer = FGO_NAME_OK;
      key(g, FGO_KEY_ENTER); CHECK(ch.checks == 2 && describes(g, "step=appearance") && describes(g, "look=Male"));
      fgo_frontend_present(g, 5, 1280, 800, &layer); CHECK(layer.w == 1280);
      key(g, FGO_KEY_RIGHT); CHECK(describes(g, "look=Female")); key(g, FGO_KEY_ENTER); CHECK(describes(g, "step=confirm") && describes(g, "button=0"));
      fgo_frontend_present(g, 6, 1280, 800, &layer); CHECK(layer.w == 1280);
      key(g, FGO_KEY_RIGHT); key(g, FGO_KEY_ENTER); CHECK(describes(g, "step=appearance") && ch.creates == 0);   /* Back */
      key(g, FGO_KEY_ENTER); key(g, FGO_KEY_ENTER);
      CHECK(ch.creates == 1 && !strcmp(ch.name, "Shiki") && ch.look == FGO_MASTER_LOOK_FEMALE && fgo_frontend_get_phase(g) == FGO_FRONTEND_STARTING);
      CHECK(!strcmp(fgo_master_session_bound(ms), ch.slot));
      /* the original registration stays behind the panel whatever its sub mode, until the host reports the first summon */
      fgo_frontend_game(g, 10, 1, 1, 5); fgo_frontend_game(g, 11, 1, 2, 7); fgo_frontend_game(g, 12, 1, 2, 8);
      CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_STARTING && fgo_frontend_visible(g));
      fgo_frontend_session_ready(g, 13); CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_IN_GAME);
      fgo_frontend_game(g, 14, 1, 1, 4); CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_MENU && !fgo_master_session_bound(ms)[0]);
      /* a registration that ran out before it was shown: the menu returns, the save is kept */
      { fgo_profile_info l[8]; uint32_t n = 0; CHECK(fgo_profile_list(root, l, 8, &n) == FGO_OK && n == 3); }
      while (!describes(g, "focus=\"New Game\"")) key(g, FGO_KEY_DOWN);
      key(g, FGO_KEY_ENTER); CHECK(describes(g, "step=slot"));
      key(g, FGO_KEY_ENTER); CHECK(describes(g, "step=name") && describes(g, "create_slot=1/"));   /* the first empty slot is reused */
      /* the controller: the on-screen keyboard types, Y changes its page, X erases */
      pad_press(g, FGO_PAD_DPAD_DOWN); CHECK(describes(g, "field=0 osk=0:0,0"));
      pad_press(g, FGO_PAD_A); CHECK(describes(g, "name=\"\xe3\x81\x82\""));            /* あ */
      pad_press(g, FGO_PAD_Y); pad_press(g, FGO_PAD_A); CHECK(describes(g, "name=\"\xe3\x81\x82\xe3\x82\xa2\""));   /* ア */
      pad_press(g, FGO_PAD_X); CHECK(describes(g, "name=\"\xe3\x81\x82\""));
      pad_press(g, FGO_PAD_DPAD_RIGHT); pad_press(g, FGO_PAD_A); CHECK(describes(g, "name=\"\xe3\x81\x82\xe3\x82\xa4\""));  /* イ */
      for (int i = 0; i < 9; ++i) pad_press(g, FGO_PAD_DPAD_DOWN);   /* down to the action row: Page Space Delete Done */
      CHECK(describes(g, "osk=1:9,"));
      pad_press(g, FGO_PAD_DPAD_RIGHT); pad_press(g, FGO_PAD_DPAD_RIGHT); pad_press(g, FGO_PAD_DPAD_RIGHT); CHECK(describes(g, "osk=1:9,3"));
      ch.answer_now = 0; pad_press(g, FGO_PAD_A); CHECK(ch.checks == 3 && describes(g, " checking"));
      fgo_frontend_name_checked(g, 20, FGO_NAME_OK); CHECK(describes(g, "step=appearance"));
      pad_press(g, FGO_PAD_A); pad_press(g, FGO_PAD_A); CHECK(ch.creates == 2 && ch.look == FGO_MASTER_LOOK_MALE && fgo_frontend_get_phase(g) == FGO_FRONTEND_STARTING);
      fgo_frontend_game(g, 30, 1, 2, 7); fgo_frontend_game(g, 31, 1, 1, 4);
      CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_MENU && describes(g, "did not finish") && !fgo_master_session_bound(ms)[0]);
      /* Load Game on a save without a registered Master opens the creation screen for that save */
      while (!describes(g, "focus=\"Load Game\"")) key(g, FGO_KEY_DOWN);
      key(g, FGO_KEY_ENTER); CHECK(describes(g, "screen=load"));
      while (!describes(g, "slot=1/")) key(g, FGO_KEY_DOWN);
      key(g, FGO_KEY_ENTER); CHECK(describes(g, "screen=create") && describes(g, "step=name") && describes(g, "create_slot=1/"));
      key(g, FGO_KEY_ESCAPE); CHECK(describes(g, "screen=load"));
      /* the cover time of a registration */
      key(g, FGO_KEY_ESCAPE); while (!describes(g, "focus=\"New Game\"")) key(g, FGO_KEY_DOWN);
      key(g, FGO_KEY_ENTER); key(g, FGO_KEY_ENTER); text(g, 'Q'); ch.answer_now = 1; key(g, FGO_KEY_ENTER); key(g, FGO_KEY_ENTER); key(g, FGO_KEY_ENTER);
      CHECK(ch.creates == 3 && fgo_frontend_get_phase(g) == FGO_FRONTEND_STARTING);
      fgo_frontend_game(g, 40, 1, 2, 7); fgo_frontend_game(g, 40 + FGO_FRONTEND_REGISTRATION_COVER_NS - 1, 1, 2, 8); CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_STARTING);
      fgo_frontend_game(g, 40 + FGO_FRONTEND_REGISTRATION_COVER_NS, 1, 2, 8); CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_IN_GAME);
      fgo_frontend_game(g, 50, 1, 1, 4); CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_MENU);
      { fgo_frontend_counters c; fgo_frontend_get_counters(g, &c); CHECK(c.masters_created == 3 && c.names_refused == 1 && c.registrations_unfinished == 1); }
      /* 720p and 4K layouts draw */
      fgo_frontend_present(g, 60, 1280, 720, &layer); CHECK(layer.w == 1280); fgo_frontend_present(g, 61, 3840, 2160, &layer); CHECK(layer.w == 3840);
      fgo_frontend_destroy(g); }
    /* the loading screen (V0.3.3): opaque, honest about what it knows, takes no input, gives way to the menu */
    { fgo_frontend *g = fgo_frontend_create(&fd); static fgo_frontend_view v; fgo_overlay_layer full = {0}, bar = {0}, bar2 = {0};
      fgo_host_input_event enter = {FGO_HOST_KEY_DOWN, FGO_KEY_ENTER};
      fgo_frontend_loading(g, 1, FGO_FRONTEND_NO_STATE);
      CHECK(fgo_frontend_is_loading(g) && !fgo_frontend_game_started(g) && describes(g, "loading=step3/4 task_state=-1"));
      fgo_frontend_present(g, 100, 1280, 720, &full); CHECK(full.w == 1280 && full.h == 720 && full.pixels);
      { size_t opaque = 0; for (size_t i = 0; i < 1280u * 720u; ++i) opaque += (full.pixels[i] >> 24) == 255; CHECK(opaque == 1280u * 720u); }
      fgo_frontend_present_bar(g, 100, 1280, 720, &bar); CHECK(bar.w > 100 && bar.h > 4 && bar.x > 0 && bar.y > 0 && bar.pixels);
      CHECK(bar.x + (int32_t)bar.w < 1280 && bar.y + (int32_t)bar.h < 720);
      fgo_frontend_present_bar(g, 100 + 850000000ull, 1280, 720, &bar2); CHECK(bar2.version != bar.version);   /* it animates */
      /* the data segment follows the game's task state, never backwards, clamped to the state word's range */
      fgo_frontend_loading(g, 1, 3); CHECK(describes(g, "task_state=3"));
      fgo_frontend_loading(g, 1, 2); CHECK(describes(g, "task_state=3"));
      fgo_frontend_loading(g, 1, 99); CHECK(describes(g, "task_state=12"));
      /* no input reaches the menu or the game */
      CHECK(fgo_frontend_key(g, 101, &enter) == 1 && fgo_frontend_get_phase(g) == FGO_FRONTEND_MENU && describes(g, "screen=main"));
      { fgo_pointer_event tap = {FGO_POINTER_DOWN, 20000, 30000}; CHECK(fgo_frontend_pointer(g, 102, &tap) == 1 && fgo_frontend_get_phase(g) == FGO_FRONTEND_MENU); }
      { fgo_gamepad_state pad = {0}; pad.connected = 1; pad.buttons = FGO_PAD_A; fgo_frontend_pad(g, 103, &pad); CHECK(fgo_frontend_get_phase(g) == FGO_FRONTEND_MENU); }
      /* the menu underneath is real: an engine renderer opens its windows from this view while the screen is up */
      fgo_frontend_get_view(g, &v); CHECK(v.screen == FGO_VIEW_MAIN && v.native);
      /* the original left its start-up mode: step 4 */
      fgo_frontend_game(g, 300, 1, 1, 4); CHECK(fgo_frontend_game_started(g) && describes(g, "loading=step4/4"));
      /* the host ends it: the menu is drawn again, no bar */
      fgo_frontend_loading(g, 0, FGO_FRONTEND_NO_STATE); CHECK(!fgo_frontend_is_loading(g));
      fgo_frontend_present(g, 400, 1280, 720, &full); CHECK(full.w == 1280 && !describes(g, "loading="));
      fgo_frontend_present_bar(g, 400, 1280, 720, &bar); CHECK(bar.w == 0);
      fgo_frontend_destroy(g); }
    { /* the artwork at the sizes in use; FGO_LOADING_PNG_DIR writes it out for inspection */
      static const struct { const char *name; uint32_t w, h; } sizes[] = {{"loading-720p", 1280, 720}, {"loading-1080p", 1920, 1080}, {"loading-4k", 3840, 2160}};
      const char *png_dir = getenv("FGO_LOADING_PNG_DIR");
      for (int i = 0; i < 3; ++i) {
          fgo_frontend *g = fgo_frontend_create(&fd); fgo_overlay_layer full = {0}, bar = {0}; fgo_frontend_loading(g, 1, 9);
          fgo_frontend_present(g, 1, sizes[i].w, sizes[i].h, &full); fgo_frontend_present_bar(g, 1, sizes[i].w, sizes[i].h, &bar);
          CHECK(full.w == sizes[i].w && bar.w > 0);
          if (png_dir) { char path[600]; snprintf(path, sizeof path, "%s/%s.png", png_dir, sizes[i].name); CHECK(write_png_with_bar(path, &full, &bar)); }
          fgo_frontend_destroy(g);
      } }
    fgo_master_session_destroy(ms);
    fgo_local_reader_destroy(reader);
    printf("pc_frontend contract: %u checks passed\n", checks);
    return 0;
}
