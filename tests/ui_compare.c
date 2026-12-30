/* The Rust menus, settings files, resolution controller and Master session (src/runtime-rs) against the C ones: the same
   random input gives the same text, the same calls to the host, the same files and the same pixels.
   ui_compare <absolute scratch directory> */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#define _CRT_SECURE_NO_WARNINGS
#include "graphics.h"
#include "overlay.h"
#include "ui_canvas.h"
#include "settings_store.h"
#include "drs/drs_controller.h"
#include "pc_frontend.h"
#include "master_session.h"
#include "local_summon.h"
#include "card_pool.h"
#include "host.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#define setenv(n, v, o) _putenv_s(n, v)
#define unsetenv(n) _putenv_s(n, "")
#else
#include <unistd.h>
#endif
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_ui_rgba) ALSO_C(fgo_ui_clear) ALSO_C(fgo_ui_fill_rect) ALSO_C(fgo_ui_fill_round) ALSO_C(fgo_ui_frame_round) ALSO_C(fgo_ui_ring)
ALSO_C(fgo_ui_disc) ALSO_C(fgo_ui_line) ALSO_C(fgo_ui_glow) ALSO_C(fgo_ui_font_scale) ALSO_C(fgo_ui_font_free) ALSO_C(fgo_ui_text_width)
ALSO_C(fgo_ui_text) ALSO_C(fgo_ui_text_shadow) ALSO_C(fgo_ui_text_fit) ALSO_C(fgo_ini_parse) ALSO_C(fgo_ini_read) ALSO_C(fgo_ini_free)
ALSO_C(fgo_ini_get) ALSO_C(fgo_ini_set) ALSO_C(fgo_ini_remove) ALSO_C(fgo_ini_text) ALSO_C(fgo_ini_write) ALSO_C(fgo_settings_default)
ALSO_C(fgo_settings_valid) ALSO_C(fgo_settings_load) ALSO_C(fgo_settings_session) ALSO_C(fgo_settings_apply_class) ALSO_C(fgo_settings_restart_differs) ALSO_C(fgo_settings_save)
ALSO_C(fgo_settings_environment) ALSO_C(fgo_settings_boot_guard) ALSO_C(fgo_settings_confirm) ALSO_C(fgo_settings_clean_exit)
ALSO_C(fgo_overlay_create) ALSO_C(fgo_overlay_destroy) ALSO_C(fgo_overlay_settings) ALSO_C(fgo_overlay_menu_open) ALSO_C(fgo_overlay_open_menu)
ALSO_C(fgo_overlay_advanced_telemetry) ALSO_C(fgo_overlay_get_counters) ALSO_C(fgo_overlay_key) ALSO_C(fgo_overlay_pointer) ALSO_C(fgo_overlay_pad)
ALSO_C(fgo_overlay_present) ALSO_C(fgo_overlay_get_menu_view) ALSO_C(fgo_overlay_menu_action) ALSO_C(fgo_overlay_set_menu_external)
ALSO_C(fgo_overlay_menu_external) ALSO_C(fgo_overlay_set_layers_available) ALSO_C(fgo_overlay_set_renderer) ALSO_C(fgo_overlay_close_menu)
ALSO_C(fgo_overlay_describe) ALSO_C(fgo_drs_mode_name) ALSO_C(fgo_drs_mode_parse) ALSO_C(fgo_drs_reason_name) ALSO_C(fgo_drs_config_for)
ALSO_C(fgo_drs_init) ALSO_C(fgo_drs_reset_history) ALSO_C(fgo_drs_step) ALSO_C(fgo_frontend_name_checked) ALSO_C(fgo_frontend_create)
ALSO_C(fgo_frontend_destroy) ALSO_C(fgo_frontend_get_phase) ALSO_C(fgo_frontend_visible) ALSO_C(fgo_frontend_wants_start)
ALSO_C(fgo_frontend_get_counters) ALSO_C(fgo_frontend_session_ready) ALSO_C(fgo_frontend_progress) ALSO_C(fgo_frontend_game) ALSO_C(fgo_frontend_key) ALSO_C(fgo_frontend_pointer)
ALSO_C(fgo_frontend_pad_sync) ALSO_C(fgo_frontend_pad) ALSO_C(fgo_frontend_loading) ALSO_C(fgo_frontend_is_loading) ALSO_C(fgo_frontend_game_started)
ALSO_C(fgo_frontend_present_bar) ALSO_C(fgo_frontend_set_settings_available) ALSO_C(fgo_frontend_get_view) ALSO_C(fgo_frontend_view_pointer)
ALSO_C(fgo_frontend_set_external) ALSO_C(fgo_frontend_external) ALSO_C(fgo_frontend_present) ALSO_C(fgo_frontend_describe)
ALSO_C(fgo_master_session_create) ALSO_C(fgo_master_session_destroy) ALSO_C(fgo_master_session_bound) ALSO_C(fgo_master_session_root)
ALSO_C(fgo_master_session_stats_get) ALSO_C(fgo_master_session_bind) ALSO_C(fgo_master_session_unbind) ALSO_C(fgo_master_session_create_slot)
ALSO_C(fgo_utf8_put) ALSO_C(fgo_name_char_allowed) ALSO_C(fgo_name_clear) ALSO_C(fgo_name_insert) ALSO_C(fgo_name_insert_utf8)
ALSO_C(fgo_name_backspace) ALSO_C(fgo_name_delete) ALSO_C(fgo_name_move) ALSO_C(fgo_name_home) ALSO_C(fgo_name_end) ALSO_C(fgo_name_utf8_prefix)
ALSO_C(fgo_name_utf8) ALSO_C(fgo_name_check) ALSO_C(fgo_name_problem_text) ALSO_C(fgo_osk_page_name) ALSO_C(fgo_osk_rows) ALSO_C(fgo_osk_cell)
static uint64_t seed = 0x9e3779b97f4a7c15u;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
static int line_of; static char shown[3000]; static const char *part = "";
#define SAME(test) do { if (!(test)) { fprintf(stderr, "C and Rust differ, line %d (%s, case %d): %s\n", __LINE__, part, line_of, #test); exit(1); } } while (0)
#define PICK(list) (list)[rnd(sizeof(list) / sizeof *(list))]
static char dir[2][3400];   /* C, Rust */
static float real(float low, float high) { return low + (high - low) * (float)rnd(100001) / 100000.0f; }
static void same_text(const char *a, const char *b) { if (strcmp(a, b)) { fprintf(stderr, "C:    %s\nRust: %s\n", a, b); SAME(!"same text"); } }
static void write_file(const char *path, const char *text, size_t n) { FILE *f = fopen(path, "wb"); SAME(f && fwrite(text, 1, n, f) == n && !fclose(f)); }
static size_t read_file(const char *path, char *out, size_t room) { FILE *f = fopen(path, "rb"); if (!f) return (size_t)-1; const size_t n = fread(out, 1, room, f); fclose(f); return n; }
static void same_file(const char *name) {
    static char x[1 << 17], y[1 << 17]; char p[2][3500]; for (int i = 0; i < 2; ++i) snprintf(p[i], sizeof p[i], "%s/%s", dir[i], name);
    const size_t a = read_file(p[0], x, sizeof x), b = read_file(p[1], y, sizeof y);
    if (a != b || (a != (size_t)-1 && memcmp(x, y, a))) { fprintf(stderr, "%s\nC (%zu):\n%.*s\nRust (%zu):\n%.*s\n", name, a, a == (size_t)-1 ? 0 : (int)a, x, b, b == (size_t)-1 ? 0 : (int)b, y); SAME(!"same file"); }
}
static void both_files(const char *name, const char *text, size_t n) { for (int i = 0; i < 2; ++i) { char p[3500]; snprintf(p, sizeof p, "%s/%s", dir[i], name); write_file(p, text, n); } }
static unsigned long nearly;
static void same_layer(const fgo_overlay_layer *a, const fgo_overlay_layer *b) {
    if (a->x != b->x || a->y != b->y || a->w != b->w || a->h != b->h || a->version != b->version) fprintf(stderr, "C: %d,%d %ux%u version %llu; Rust: %d,%d %ux%u version %llu\n", a->x, a->y, a->w, a->h, (unsigned long long)a->version, b->x, b->y, b->w, b->h, (unsigned long long)b->version);
    SAME(a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h && a->version == b->version && !a->pixels == !b->pixels);
    if (!a->pixels || !a->w) return;
    const size_t n = (size_t)a->w * a->h;
    if (!memcmp(a->pixels, b->pixels, n * 4)) return;
    size_t k = 0, first = n; int far = 0; /* the C compiler works out some cosines itself, with another last digit: a few pixels are one level apart */
    for (size_t i = 0; i < n; ++i) if (a->pixels[i] != b->pixels[i]) { if (first == n) first = i; ++k; for (int c = 0; c < 32; c += 8) far |= abs((int)(a->pixels[i] >> c & 255) - (int)(b->pixels[i] >> c & 255)) > 1; }
    if (far || k > 40) { fprintf(stderr, "%ux%u: pixel %zu,%zu is %08x in C, %08x in Rust; %zu differ\n", a->w, a->h, first % a->w, first / a->w, a->pixels[first], b->pixels[first], k); fprintf(stderr, "%s\n", shown); SAME(!"same pixels"); }
    ++nearly;
}

/* ---- text ---- */
static const char *const pieces[] = {"A", "fgo", " ", "\xc3\xa9", "\xe3\x82\xb7", "\xe3\x82\xad", "\xef\xbc\xa1", "\xe2\x80\xa6", "\xf0\x9f\x98\x80", "\xe4\xb8\xad", "\x01", "\x02", "\x07", "Master", "...", "\xe2\x86\x92", "0123", "-", "\xc2\xb7"};
static void some_text(char *out, uint32_t most, int broken) { *out = 0; for (uint32_t n = rnd(most + 1); n; --n) strcat(out, broken && !rnd(8) ? rnd(2) ? "\xe3\x82" : "\xff" : PICK(pieces)); }
static void text(void) {
    part = "text"; static uint32_t p[2][300 * 60];
    for (int i = 0; i < 4000; ++i) { line_of = i;
        static fgo_ui_font f, g; if (i % 100 == 0) { fgo_ui_font_free(&g); c_fgo_ui_font_free(&f); memset(&f, 0, sizeof f); g = f; const float s = rnd(9) ? real(0.75f, 3) : real(-1, 8); SAME(c_fgo_ui_font_scale(&f, s) == fgo_ui_font_scale(&g, s) && f.cell_w == g.cell_w && f.wide_w == g.wide_w && f.cell_h == g.cell_h && f.scale == g.scale); }
        char t[400], a[64], b[64]; some_text(t, 14, 1); SAME(c_fgo_ui_text_width(&f, t) == fgo_ui_text_width(&g, t));
        const size_t room = rnd(4) ? sizeof a : 4 + rnd(20) /* under 4 the C one writes past the end */; const int32_t most = (int32_t)rnd(400) - 5; memset(a, 7, sizeof a); memcpy(b, a, sizeof a);
        SAME(c_fgo_ui_text_fit(&f, t, most, a, room) == fgo_ui_text_fit(&g, t, most, b, room)); same_text(a, b);
        const uint32_t c = fgo_ui_rgba(rnd(256), rnd(256), rnd(256), rnd(256)); fgo_ui_canvas x = {p[0], 300, 60, 300}, y = {p[1], 300, 60, 300}; const int32_t left = (int32_t)rnd(340) - 40, top = (int32_t)rnd(90) - 30;
        if (rnd(2)) SAME(c_fgo_ui_text(&x, &f, left, top, t, c) == fgo_ui_text(&y, &g, left, top, t, c)); else SAME(c_fgo_ui_text_shadow(&x, &f, left, top, t, c) == fgo_ui_text_shadow(&y, &g, left, top, t, c));
        SAME(!memcmp(p[0], p[1], sizeof p[0])); if (!rnd(9)) { c_fgo_ui_clear(&x, c); fgo_ui_clear(&y, c); }
        const uint32_t q = rnd(300), r = rnd(256); SAME(c_fgo_ui_rgba(q, r, 9, r) == fgo_ui_rgba(q, r, 9, r)); }
    puts("text: 4000 texts");
}

/* ---- the settings files ---- */
static const char *const sections[] = {"", "graphics", "audio", "ingame", "ingame-fallback", "General", "Graphics"};
static const char *const keys[] = {"targetFps", "taa", "shadowResolution", "bloom", "depthOfField", "motionBlur", "volume", "sound", "renderScale", "drsTargetFps", "drsMinScale", "drsMaxScale", "upscaler", "fsrSharpness", "upscalerQuality",
    "upscalerSharpness", "vsync", "render_mode", "language", "fpsOverlay", "overlayCorner", "uiScale", "safeArea", "telemetry", "menuOnStart", "displayMode", "touchEnabled", "touchHoldLt", "touchToggleBack", "touchSpeed", "touchDeadzone",
    "trialPending", "trialBoots", "x"};
static const char *const values[] = {"0", "1", "true", "false", "60", "90", "120", "144", "180", "native", "off", "on", "dynamic", "quality", "balanced", "performance", "custom", "1024", "2048", "4096", "100", "50", "75", "5", "10", "20", "", "-1", "1.5",
    "fsr1", "fsr2", "fsr", "dlss", "follow", "ultra", "ja", "en", "hdtv720", "wxga3", "hdtv1080", "wqhd", "uhd", "auto", "compact", "advanced", "windowed", "fullscreen", "top-left", "topRight", "bottom-right", "99999999999", "\"5\"", " 7 ", "\xc3\xa9", "nonsense text longer than sixteen"};
static size_t some_ini(char *out, int plain) {
    char *p = out; const char *end = rnd(4) ? "\n" : "\r\n"; if (!rnd(20)) p += sprintf(p, "\xef\xbb\xbf");
    for (uint32_t n = rnd(45); n; --n) switch (rnd(plain ? 9 : 12)) {
        case 0: p += sprintf(p, "%s", end); break;
        case 1: p += sprintf(p, "%s some = words%s", rnd(2) ? ";" : "#", end); break;
        case 2: if (!rnd(6)) { p += sprintf(p, "no equals sign%s", end); break; } /* fall through */
        default: p += sprintf(p, "%s%s%s%s%s", rnd(12) ? "" : "  ", PICK(keys), rnd(12) ? "=" : " = ", PICK(values), end); break;
        case 9: case 10: case 11: p += sprintf(p, "%s[%s]%s%s", rnd(20) ? "" : " ", PICK(sections), rnd(20) ? "" : " ", end); }
    if (!rnd(4) && p > out && p[-1] == '\n') --p;
    *p = 0; return (size_t)(p - out); }
static const char *const variables[] = {"FGO_VK_SCALER", "FGO_VK_FSR_SHARPNESS", "FGO_VK_UPSCALER", "FGO_UPSCALER_QUALITY", "FGO_VK_UPSCALER_SHARPNESS", "FGO_VK_PRESENT", "FGO_HIGH_FPS", "FGO_TAA", "FGO_SHADOW_RESOLUTION", "FGO_BLOOM", "FGO_DEPTH_OF_FIELD",
    "FGO_MOTION_BLUR", "FGO_RENDER_SCALE", "FGO_AUDIO_VOLUME", "FGO_AUDIO", "FGO_LANGUAGE", "FGO_RENDER_MODE", "FGO_DRS_TARGET_FPS", "FGO_DRS_MIN", "FGO_DRS_MAX", "FGO_DISPLAY_MODE"};
enum { VARIABLES = sizeof variables / sizeof *variables };
static void get_env(char out[VARIABLES][64]) { for (int i = 0; i < VARIABLES; ++i) { const char *v = getenv(variables[i]); snprintf(out[i], 64, "%s", v ? v : "(none)"); } }
static void put_env(char in[VARIABLES][64]) { for (int i = 0; i < VARIABLES; ++i) if (strcmp(in[i], "(none)")) setenv(variables[i], in[i], 1); else unsetenv(variables[i]); }
static void some_settings(fgo_settings *s) {
    static char t[8192]; char p[2][3500]; both_files("s.ini", t, some_ini(t, 0)); both_files("s.cfg", t, some_ini(t, 1));
    snprintf(p[0], sizeof p[0], "%s/s.ini", dir[0]); snprintf(p[1], sizeof p[1], "%s/s.cfg", dir[0]); c_fgo_settings_load(s, p[0], p[1]); }
static void settings(void) {
    part = "settings"; static char t[8192]; char ini[2][3500], cfg[2][3500]; unsigned long wrong = 0, back = 0, saved = 0;
    for (int i = 0; i < 2; ++i) { snprintf(ini[i], sizeof ini[i], "%s/launcher-qt.ini", dir[i]); snprintf(cfg[i], sizeof cfg[i], "%s/launcher.cfg", dir[i]); }
    for (int i = 0; i < 6000; ++i) { line_of = i; const size_t n = some_ini(t, 0);
        fgo_ini *a = c_fgo_ini_parse(t, n), *b = fgo_ini_parse(t, n); SAME(a && b);
        for (int k = 0; k < 12; ++k) { const char *s = PICK(sections), *key = PICK(keys), *v = PICK(values); if (rnd(2)) SAME(c_fgo_ini_set(a, s, key, v) == fgo_ini_set(b, s, key, v)); else if (!rnd(3)) SAME(c_fgo_ini_remove(a, s, key) == fgo_ini_remove(b, s, key));
            const char *x = c_fgo_ini_get(a, s, key), *y = fgo_ini_get(b, s, key); SAME(!x == !y); if (x) same_text(x, y); }
        size_t na = 0, nb = 0; char *x = c_fgo_ini_text(a, &na), *y = fgo_ini_text(b, &nb); SAME(x && y && na == nb); same_text(x, y); free(x); free(y); c_fgo_ini_free(a); fgo_ini_free(b); }
    char none[VARIABLES][64], env[3][VARIABLES][64]; get_env(none);
    for (int i = 0; i < 500; ++i) { line_of = i;
        if (rnd(12)) both_files("launcher-qt.ini", t, some_ini(t, 0)); else { remove(ini[0]); remove(ini[1]); }
        if (rnd(12)) both_files("launcher.cfg", t, some_ini(t, 1)); else { remove(cfg[0]); remove(cfg[1]); }
        fgo_settings a, b, c, d; memset(&a, 1, sizeof a); b = a; const int no_ini = !rnd(20), no_cfg = !rnd(20);
        const uint32_t w = c_fgo_settings_load(&a, no_ini ? NULL : ini[0], no_cfg ? NULL : cfg[0]); SAME(w == fgo_settings_load(&b, no_ini ? NULL : ini[1], no_cfg ? NULL : cfg[1]) && !memcmp(&a, &b, sizeof a)); wrong += w;
        for (int trial = 0; trial < 3; ++trial) {
            some_settings(&c); if (!rnd(5)) ((uint32_t *)&c)[rnd(sizeof c / 4 - 8)] = rnd(300);
            SAME(c_fgo_settings_valid(&c) == fgo_settings_valid(&c) && c_fgo_settings_restart_differs(&a, &c) == fgo_settings_restart_differs(&a, &c));
            const fgo_settings *before = rnd(8) ? &a : NULL; const int x = c_fgo_settings_save(before, &c, ini[0], cfg[0]); SAME(x == fgo_settings_save(before, &c, ini[1], cfg[1])); saved += !x; same_file("launcher-qt.ini"); same_file("launcher.cfg");
            /* what the launcher prepared, then the start: rolled back when the start before never confirmed */
            for (int k = 0; k < VARIABLES; ++k) if (rnd(3)) snprintf(env[0][k], 64, "%s", rnd(8) ? PICK(values) : ""), env[0][k][0] ? (void)0 : (void)strcpy(env[0][k], "(none)"); else strcpy(env[0][k], "(none)");
            char note[2][200]; memset(note, 0, sizeof note); const size_t room = rnd(6) ? 200 : 1 + rnd(30); int r[2];
            put_env(env[0]); r[0] = c_fgo_settings_boot_guard(ini[0], cfg[0], note[0], room); c_fgo_settings_environment(&c, i & 1); get_env(env[1]);
            put_env(env[0]); r[1] = fgo_settings_boot_guard(ini[1], cfg[1], note[1], room); fgo_settings_environment(&c, i & 1); get_env(env[2]);
            SAME(r[0] == r[1]); same_text(note[0], note[1]); for (int k = 0; k < VARIABLES; ++k) same_text(env[1][k], env[2][k]); back += r[0] == 1; same_file("launcher-qt.ini"); same_file("launcher.cfg");
            if (!rnd(3)) { c_fgo_settings_confirm(ini[0]); fgo_settings_confirm(ini[1]); } else if (!rnd(3)) { c_fgo_settings_clean_exit(ini[0]); fgo_settings_clean_exit(ini[1]); }
            same_file("launcher-qt.ini"); c_fgo_settings_load(&d, ini[0], cfg[0]); a = d; } }
    /* what a session runs with: the files, then the environment */
    static const char *const more[] = {"FGO_DRS_MIN_SCALE", "FGO_DRS_MAX_SCALE", "FGO_AA", "FGO_FPS_OVERLAY"}; unsigned long moved = 0;
    static const char *const odd[] = {"0.7", "2.5", "-3", "30", "61x", " 75", "+90", "0.05", "1e1", "0.25abc", "4294967386", ".5", "abc", "fifo", "-0.4"};
    for (int i = 0; i < 4000; ++i) { line_of = i; if (i % 20 == 0) { both_files("s.ini", t, some_ini(t, 0)); both_files("s.cfg", t, some_ini(t, 1)); }
        for (int k = 0; k < VARIABLES + 4; ++k) { const char *name = k < VARIABLES ? variables[k] : more[k - VARIABLES]; if (rnd(3)) setenv(name, rnd(4) ? PICK(values) : PICK(odd), 1); else unsetenv(name); }
        char q[2][3500]; snprintf(q[0], sizeof q[0], "%s/s.ini", dir[0]); snprintf(q[1], sizeof q[1], "%s/s.cfg", dir[0]); const int no_ini = !rnd(20), no_cfg = !rnd(20);
        fgo_settings a, b, c; memset(&a, 1, sizeof a); b = c = a; const uint32_t x = c_fgo_settings_session(&a, no_ini ? NULL : q[0], no_cfg ? NULL : q[1]), y = fgo_settings_session(&b, no_ini ? NULL : q[0], no_cfg ? NULL : q[1]); SAME(x == y);
        same_text(a.render_mode, b.render_mode); same_text(a.language, b.language); /* C leaves what stood behind a shorter text */
        for (size_t k = 0; k < offsetof(fgo_settings, render_mode) / 4; ++k) if (((uint32_t *)&a)[k] != ((uint32_t *)&b)[k]) { fprintf(stderr, "number %zu of the settings: C %u, Rust %u\n", k, ((uint32_t *)&a)[k], ((uint32_t *)&b)[k]); SAME(!"same settings"); }
        c_fgo_settings_load(&c, no_ini ? NULL : q[0], no_cfg ? NULL : q[1]); moved += memcmp(&a, &c, sizeof a) != 0; }
    SAME(moved > 3000); for (int k = 0; k < 4; ++k) unsetenv(more[k]);
    put_env(none); for (size_t i = 0; i < sizeof(fgo_settings) + 8; ++i) SAME(c_fgo_settings_apply_class(i) == fgo_settings_apply_class(i));
    fgo_settings a, b; memset(&a, 0, sizeof a); b = a; c_fgo_settings_default(&a); fgo_settings_default(&b); SAME(!memcmp(&a, &b, sizeof a));
    SAME(wrong > 500 && back > 25 && saved > 1000); printf("settings: %lu refused values, %lu saves, %lu roll-backs\n", wrong, saved, back);
}

/* ---- the resolution controller ---- */
static void resolution(void) {
    part = "resolution"; unsigned long moved = 0, reasons = 0;
    for (uint32_t i = 0; i < 20; ++i) { same_text(c_fgo_drs_mode_name(i), fgo_drs_mode_name(i)); same_text(c_fgo_drs_reason_name(i), fgo_drs_reason_name(i)); }
    for (int i = 0; i < 400; ++i) { char t[64]; some_text(t, 3, 0); const char *w = rnd(3) ? PICK(values) : t; uint32_t a = 77, b = 77; SAME(c_fgo_drs_mode_parse(w, &a) == fgo_drs_mode_parse(w, &b) && a == b); }
    for (int i = 0; i < 1500; ++i) { line_of = i; fgo_drs_config p, q; memset(&p, 0, sizeof p); q = p; const uint32_t mode = rnd(7); const float fps = rnd(9) ? PICK(((const float[]){60, 90, 120, 144, 180})) : real(-10, 400), low = rnd(2) ? 0 : real(-0.2f, 1.3f), high = rnd(2) ? 0 : real(-0.2f, 1.3f);
        c_fgo_drs_config_for(mode, fps, low, high, &p); fgo_drs_config_for(mode, fps, low, high, &q); SAME(!memcmp(&p, &q, sizeof p));
        fgo_drs_state a, b; memset(&a, 0, sizeof a); b = a; c_fgo_drs_init(&a, &p); fgo_drs_init(&b, &p); uint64_t at = 0; float load = real(2, 30), follows = real(0, 1);
        for (int k = 0; k < 900; ++k) { if (!rnd(200)) load = real(1, 40); at += rnd(12) != 0; const float gpu = !rnd(150) ? rnd(2) ? 0 : real(30, 400) : load * (1 - follows + follows * a.scale * a.scale) * real(0.93f, 1.07f), wait = rnd(80) ? fmaxf(gpu, 16.6f) * real(0.95f, 1.1f) : real(0, 200), was = a.scale;
            const float x = c_fgo_drs_step(&a, at, gpu, wait), y = fgo_drs_step(&b, at, gpu, wait); SAME(!memcmp(&x, &y, 4) && !memcmp(&a, &b, sizeof a)); moved += a.scale != was; reasons |= 1ul << a.reason; if (!rnd(400)) { c_fgo_drs_reset_history(&a); fgo_drs_reset_history(&b); SAME(!memcmp(&a, &b, sizeof a)); } } }
    unsigned kinds = 0; for (; reasons; reasons &= reasons - 1) ++kinds; SAME(moved > 5000 && kinds >= 10); printf("resolution: %lu changes of scale, %u reasons\n", moved, kinds);
}

/* ---- the Master's name and the on-screen keyboard ---- */
static void names(void) {
    part = "names"; unsigned long full = 0, refused = 0, problems[8] = {0};
    for (uint32_t cp = 0; cp < 0x11100; ++cp) { char a[4] = {9, 9, 9, 9}, b[4] = {9, 9, 9, 9}; SAME(c_fgo_name_char_allowed(cp) == fgo_name_char_allowed(cp) && c_fgo_utf8_put(cp, a) == fgo_utf8_put(cp, b) && !memcmp(a, b, 4)); }
    for (int p = -2; p < 6; ++p) { SAME(c_fgo_osk_rows(p) == fgo_osk_rows(p)); same_text(c_fgo_osk_page_name(p), fgo_osk_page_name(p)); for (int r = -1; r < 12; ++r) for (int c = -1; c < 12; ++c) SAME(c_fgo_osk_cell(p, r, c) == fgo_osk_cell(p, r, c)); }
    for (int p = 0; p < 9; ++p) same_text(c_fgo_name_problem_text((fgo_name_problem)p), fgo_name_problem_text((fgo_name_problem)p));
    fgo_name_field a, b; c_fgo_name_clear(&a); fgo_name_clear(&b);
    for (int i = 0; i < 400000; ++i) { line_of = i;
        switch (rnd(14)) {
        case 0: c_fgo_name_backspace(&a); fgo_name_backspace(&b); break;
        case 1: c_fgo_name_delete(&a); fgo_name_delete(&b); break;
        case 2: { const int by = (int)rnd(7) - 3; c_fgo_name_move(&a, by); fgo_name_move(&b, by); break; }
        case 3: if (rnd(2)) { c_fgo_name_home(&a); fgo_name_home(&b); } else { c_fgo_name_end(&a); fgo_name_end(&b); } break;
        case 4: if (!rnd(5)) { c_fgo_name_clear(&a); fgo_name_clear(&b); } break;
        case 5: { char t[200]; uint32_t x = 5, y = 5; some_text(t, 4, 0); SAME(c_fgo_name_insert_utf8(&a, t, &x) == fgo_name_insert_utf8(&b, t, &y) && x == y); refused += x != 0; break; }
        default: { const uint32_t cp = rnd(12) ? rnd(3) ? 0x3041 + rnd(0xb0) : rnd(2) ? 0x20 : 0x3000 : rnd(0x3200); const int x = c_fgo_name_insert(&a, cp); SAME(x == fgo_name_insert(&b, cp)); full += !x; refused += x < 0; } }
        char x[64], y[64]; const size_t room = rnd(9) ? sizeof x : 1 + rnd(12); const uint32_t n = rnd(14); uint32_t p = 3, q = 3;
        SAME(a.len == b.len && a.cursor == b.cursor && !memcmp(a.cp, b.cp, a.len * 4) && c_fgo_name_utf8(&a, x, room) == fgo_name_utf8(&b, y, room)); same_text(x, y);
        SAME(c_fgo_name_utf8_prefix(&a, n, x, room) == fgo_name_utf8_prefix(&b, n, y, room)); same_text(x, y); const fgo_name_problem z = c_fgo_name_check(&a, &p); SAME(z == fgo_name_check(&b, &q) && p == q); ++problems[z]; }
    SAME(full > 5000 && refused > 5000 && problems[0] && problems[1] > 100 && problems[2] > 100); printf("names: %lu full, %lu refused characters\n", full, refused);
}

/* ---- the in-game menu ---- */
typedef struct { uint64_t hash; unsigned long calls[8]; int can_return; } log_; static log_ logs[2];
static char steps[2][4000]; /* the calls of this step, for the message */
static void told(log_ *l, uint32_t what, const void *data, size_t n) { static char other[4000]; char *t = l == &logs[0] ? steps[0] : l == &logs[1] ? steps[1] : other; other[0] = 0; const size_t at = strlen(t); if (at < 3900) { int w = sprintf(t + at, " %u:", what); for (size_t i = 0; i < n && i < 24; ++i) w += sprintf(t + at + w, "%02x", ((const uint8_t *)data)[i]); } ++l->calls[what]; l->hash = (l->hash ^ what) * 0x100000001b3u; for (size_t i = 0; i < n; ++i) l->hash = (l->hash ^ ((const uint8_t *)data)[i]) * 0x100000001b3u; }
static fgo_settings applied[2]; /* the last ones that each menu gave its host */
static unsigned long questions[2]; /* whether one can go back: a question without effect, which one of them may ask again */
static void same_calls(void) { for (int i = 0; i < 2; ++i) { questions[i] += logs[i].calls[4]; logs[i].calls[4] = 0; } if (memcmp(&logs[0], &logs[1], sizeof logs[0])) { same_text(steps[0], steps[1]); for (int i = 0; i < 8; ++i) if (logs[0].calls[i] != logs[1].calls[i]) fprintf(stderr, "call %d: %lu times in C, %lu in Rust\n", i, logs[0].calls[i], logs[1].calls[i]);
        for (size_t i = 0; i < sizeof applied[0] / 4; ++i) if (((uint32_t *)&applied[0])[i] != ((uint32_t *)&applied[1])[i]) fprintf(stderr, "setting %zu was applied as %u in C, %u in Rust\n", i, ((uint32_t *)&applied[0])[i], ((uint32_t *)&applied[1])[i]); } SAME(!memcmp(&logs[0], &logs[1], sizeof logs[0])); steps[0][0] = steps[1][0] = 0; }
/* without what an earlier, longer text left behind the NUL */
static fgo_settings tidy(const fgo_settings *s) { fgo_settings t = *s; memset(t.render_mode, 0, sizeof t.render_mode); memset(t.language, 0, sizeof t.language); strcpy(t.render_mode, s->render_mode); strcpy(t.language, s->language); return t; }
static void o_apply(void *u, const fgo_settings *s, uint32_t what) { const fgo_settings t = tidy(s); applied[u == &logs[1]] = t; told(u, 0, &t, sizeof t); told(u, 0, &what, 4); }
static void o_touch(void *u, const fgo_pointer_event *e) { const uint32_t v[3] = {e->kind, e->x, e->y}; told(u, 1, v, sizeof v); }
static void o_release(void *u) { told(u, 2, "", 0); }
static void o_quit(void *u) { told(u, 3, "", 0); }
static int o_can(void *u) { ++((log_ *)u)->calls[4]; /* a question: the Rust menu asks it before it reports the events of the same step */ return ((log_ *)u)->can_return; }
static void o_return(void *u) { told(u, 5, "", 0); }
static void o_event(void *u, uint32_t e) { told(u, 6, &e, 4); }
static const uint32_t menu_keys[] = {FGO_KEY_F1, FGO_KEY_F2, FGO_KEY_UP, FGO_KEY_DOWN, FGO_KEY_LEFT, FGO_KEY_RIGHT, FGO_KEY_ENTER, FGO_KEY_ESCAPE, FGO_KEY_TAB, FGO_KEY_W, FGO_KEY_A, FGO_KEY_S, FGO_KEY_D, FGO_KEY_DOWN, FGO_KEY_DOWN, FGO_KEY_RIGHT, FGO_KEY_RIGHT, FGO_KEY_PAGE_UP,
    FGO_KEY_PAGE_DOWN, FGO_KEY_HOME, FGO_KEY_END, FGO_KEY_SPACE, FGO_KEY_BACKSPACE, FGO_KEY_DELETE, FGO_KEY_KP_ENTER, FGO_KEY_Q, FGO_KEY_E, FGO_KEY_R};
static fgo_host_input_event some_key(void) { fgo_host_input_event e = {rnd(9) ? FGO_HOST_KEY_DOWN : 1 + rnd(5), PICK(menu_keys)}; if (e.kind == FGO_HOST_TEXT) e.code = rnd(5) ? 0x20 + rnd(0x60) : rnd(0x3100); return e; }
static fgo_gamepad_state some_pad(void) {
    static fgo_gamepad_state s; static const uint32_t one[] = {FGO_PAD_A, FGO_PAD_A, FGO_PAD_B, FGO_PAD_X, FGO_PAD_Y, FGO_PAD_BACK, FGO_PAD_START, FGO_PAD_LEFT_SHOULDER, FGO_PAD_RIGHT_SHOULDER, FGO_PAD_DPAD_UP, FGO_PAD_DPAD_DOWN, FGO_PAD_DPAD_DOWN, FGO_PAD_DPAD_LEFT, FGO_PAD_DPAD_RIGHT};
    if (rnd(3)) { s.connected = rnd(40) != 0; s.buttons = rnd(3) ? PICK(one) : 0; if (!rnd(20)) s.buttons |= rnd(1 << 17);
        s.left_x = rnd(4) ? 0 : real(-1, 1); s.left_y = rnd(4) ? 0 : real(-1, 1); s.right_x = rnd(3) ? 0 : real(-1, 1); s.right_y = rnd(3) ? 0 : real(-1, 1); s.left_trigger = rnd(3) ? s.left_trigger : real(0, 1); s.right_trigger = rnd(9) ? 0 : real(0, 1); }
    return s; }
static const uint32_t views[][2] = {{1280, 720}, {1280, 720}, {1280, 800}, {800, 600}, {1920, 1080}, {640, 360}};
static void ingame(void) {
    part = "overlay"; unsigned long drawn = 0, opened = 0, held = 0, saved = 0;
    static const char *const devices[] = {"NVIDIA GeForce RTX 4060 Laptop GPU", "AMD Custom GPU 0405", "", "a very long device name that does not fit in the row of the menu at all, truly not (TM)"};
    for (int round = 0; round < 60; ++round) { line_of = round * 1000; static char t[8192]; both_files("menu.ini", t, some_ini(t, 0)); both_files("menu.cfg", t, some_ini(t, 1));
        char ini[2][3500], cfg[2][3500]; fgo_overlay *o[2]; fgo_overlay_desc d; memset(&d, 0, sizeof d); fgo_game_bindings bind; fgo_game_bindings_default(&bind); memset(logs, 0, sizeof logs); logs[0].can_return = logs[1].can_return = (int)rnd(2);
        if (!rnd(4)) bind.action_pad[rnd(FGO_ACTION_COUNT)] |= PICK(((const uint32_t[]){FGO_PAD_START, FGO_PAD_BACK, FGO_PAD_LEFT_TRIGGER}));
        if (!rnd(5)) bind.action_keys[rnd(FGO_ACTION_COUNT)][0] = rnd(2) ? FGO_KEY_F1 : FGO_KEY_F2;
        d.platform = rnd(5) ? "Windows" : NULL; d.build = rnd(5) ? "0.3.4" : NULL; d.notice = rnd(3) ? NULL : "The last settings did not start: they were put back."; d.quit_label = rnd(2) ? NULL : "Quit to desktop"; d.session_note = rnd(2) ? NULL : "End Game in the terminal"; d.bindings = &bind; d.upscalers_available = (int)rnd(2);
        d.host = (fgo_overlay_host){NULL, o_apply, o_touch, o_release, rnd(4) ? o_quit : NULL, rnd(4) ? o_can : NULL, o_return, o_event};
        const int no_files = !rnd(8); for (int i = 0; i < 2; ++i) { snprintf(ini[i], sizeof ini[i], "%s/menu.ini", dir[i]); snprintf(cfg[i], sizeof cfg[i], "%s/menu.cfg", dir[i]); }
        c_fgo_settings_load(&d.initial, ini[0], cfg[0]);
        for (int i = 0; i < 2; ++i) { d.host.user = &logs[i]; d.ini_path = no_files ? NULL : ini[i]; d.cfg_path = no_files ? NULL : cfg[i]; o[i] = i ? fgo_overlay_create(&d) : c_fgo_overlay_create(&d); SAME(o[i]); }
        uint64_t now = 1000000000; fgo_overlay_stats s; memset(&s, 0, sizeof s); fgo_overlay_target target; memset(&target, 0, sizeof target); const uint32_t *view = views[rnd(6)]; const int first_target = rnd(8) ? (int)rnd(20) : 1000; /* the device has none at first, OpenGL never */
        for (int k = 0; k < 420; ++k) { ++line_of; now += rnd(30) ? 16666667u + rnd(3000000) : rnd(3000000000u); const uint32_t action = rnd(16);
            switch (action) {
            case 0: case 1: case 2: case 3: { const fgo_host_input_event e = some_key(); SAME(c_fgo_overlay_key(o[0], &e) == fgo_overlay_key(o[1], &e)); break; }
            case 4: case 5: case 6: { const fgo_pointer_event e = {1 + rnd(4), (uint16_t)rnd(65536), (uint16_t)rnd(65536)}; SAME(c_fgo_overlay_pointer(o[0], &e) == fgo_overlay_pointer(o[1], &e)); break; }
            case 7: { const int act = (int)rnd(8) - 1, index = (int)rnd(22) - 1, way = (int)rnd(3) - 1; c_fgo_overlay_menu_action(o[0], act, index, way); fgo_overlay_menu_action(o[1], act, index, way); break; }
            case 8: if (!rnd(6)) { const int on = (int)rnd(2); c_fgo_overlay_set_menu_external(o[0], on); fgo_overlay_set_menu_external(o[1], on); } else if (!rnd(8)) { const int on = rnd(3) != 0; c_fgo_overlay_set_layers_available(o[0], on); fgo_overlay_set_layers_available(o[1], on); }
                else if (!rnd(6)) { c_fgo_overlay_set_renderer(o[0], "OpenGL"); fgo_overlay_set_renderer(o[1], "OpenGL"); } else if (rnd(2)) { c_fgo_overlay_open_menu(o[0]); fgo_overlay_open_menu(o[1]); } else if (!rnd(4)) { c_fgo_overlay_close_menu(o[0]); fgo_overlay_close_menu(o[1]); } break;
            default: { const fgo_gamepad_state p = some_pad(); fgo_gamepad_state x = p, y = p; c_fgo_overlay_pad(o[0], now, &p, &x); fgo_overlay_pad(o[1], now, &p, &y); SAME(!memcmp(&x, &y, sizeof x)); held += memcmp(&x, &p, sizeof x) != 0; } }
            char a[2000], b[2000]; c_fgo_overlay_describe(o[0], a, sizeof a); fgo_overlay_describe(o[1], b, sizeof b); same_text(a, b);
            static fgo_overlay_menu_view p, q; c_fgo_overlay_get_menu_view(o[0], &p); fgo_overlay_get_menu_view(o[1], &q);
            for (int i = 0; i < FGO_MENU_VIEW_ROWS; ++i) { same_text(p.row[i].label, q.row[i].label); same_text(p.row[i].value, q.row[i].value); } same_text(p.help, q.help); same_text(p.status, q.status); same_text(p.hints, q.hints); SAME(!memcmp(&p, &q, sizeof p));
            SAME(c_fgo_overlay_menu_open(o[0]) == fgo_overlay_menu_open(o[1]) && c_fgo_overlay_menu_external(o[0]) == fgo_overlay_menu_external(o[1]) && c_fgo_overlay_advanced_telemetry(o[0]) == fgo_overlay_advanced_telemetry(o[1]));
            { const fgo_settings v[2] = {tidy(c_fgo_overlay_settings(o[0])), tidy(fgo_overlay_settings(o[1]))}; const uint32_t *f = (const uint32_t *)&v[0], *g = (const uint32_t *)&v[1]; for (size_t i = 0; i < sizeof(fgo_settings) / 4; ++i) if (f[i] != g[i]) { fprintf(stderr, "action %u, menu %s\nsetting %zu: %u in C, %u in Rust, %u at the start\n", action, a, i, f[i], g[i], ((const uint32_t *)&d.initial)[i]); SAME(!"same settings"); } } same_calls();
            opened += p.open; if (k % 3) continue;
            if (!rnd(60)) view = views[rnd(6)];
            s.now_ns = now; s.sim_passes += 1 + rnd(2); s.render_passes += 1 + rnd(2); s.work_ms = real(4, 30); s.fps_cap = rnd(9) ? 60 : 120; s.render_w = 1920; s.render_h = 1080; s.internal_w = 1280 + rnd(3) * 320; s.internal_h = 720; s.drs_scale = rnd(3) ? 1 : real(0, 1); s.vp3d_w = rnd(3) * 640; s.vp3d_h = 720; s.taa = rnd(2);
            s.drs_mode = rnd(6); s.drs_branch = rnd(4); s.drs_reason = rnd(14); s.drs_used = real(0.5f, 1); s.drs_game = 1; s.drs_target_fps = 60; s.gpu_busy_ms = rnd(5) ? real(1, 20) : 0; s.gpu_span_ms = s.gpu_busy_ms * 1.2f; s.mode_main = rnd(8); s.mode_sub = rnd(20); s.mode_valid = rnd(5) != 0;
            target.view_width = view[0]; target.view_height = view[1]; target.swap_width = view[0]; target.swap_height = view[1]; target.frame_width = 1920; target.frame_height = 1080; target.presents += 1 + rnd(2); target.gpu_frame_ms = rnd(5) ? real(1, 20) : -1; if (!rnd(50)) snprintf(target.device, sizeof target.device, "%s", PICK(devices));
            strcpy(target.api, "Vulkan 1.3"); strcpy(target.present_mode, rnd(2) ? "FIFO" : "MAILBOX"); target.display_width = 2560; target.display_height = 1600; target.display_hz = rnd(2) * 165;
            fgo_overlay_frame x, y; memset(&x, 0, sizeof x); y = x; const fgo_overlay_target *seen = k >= first_target ? &target : NULL; c_fgo_overlay_present(o[0], &s, seen, &x); fgo_overlay_present(o[1], &s, seen, &y); SAME(x.count == y.count); for (uint32_t i = 0; i < x.count; ++i) same_layer(&x.layer[i], &y.layer[i]); drawn += x.count; }
        fgo_overlay_counters a, b; c_fgo_overlay_get_counters(o[0], &a); fgo_overlay_get_counters(o[1], &b); SAME(!memcmp(&a, &b, offsetof(fgo_overlay_counters, redraw_ms_max))); saved += (unsigned long)a.saves;
        c_fgo_overlay_destroy(o[0]); fgo_overlay_destroy(o[1]); same_file("menu.ini"); same_file("menu.cfg"); }
    SAME(questions[0] > 100 && questions[1] > 100 && drawn > 3000 && opened > 5000 && held > 1000 && saved > 20); printf("overlay: %lu layers, %lu steps in the menu, %lu pad frames changed, %lu saves\n", drawn, opened, held, saved);
}

/* ---- the Master session ---- */
static uint64_t drawn_numbers[2]; static uint64_t entropy(void *u) { uint64_t *n = u; *n += 0x1000100010001u; return *n / 3; } /* three slots in a row get the same id */
static void session(void) {
    part = "session"; const uint64_t day = 1793577600; unsigned long bound = 0, refused = 0, backups = 0; char root[2][3500]; fgo_local_reader *reader[2]; fgo_master_session *m[2]; fgo_arcade_storage store[2]; const fgo_local_reader_policy policy = {1, 1000};
    for (int i = 0; i < 2; ++i) { snprintf(root[i], sizeof root[i], "%s/profiles", dir[i]); SAME(!fgo_local_reader_create_unbound(&policy, &reader[i])); fgo_master_session_desc d = {1, root[i], reader[i], entropy, &drawn_numbers[i]}; SAME(!(i ? fgo_master_session_create : c_fgo_master_session_create)(&d, &m[i], &store[i]));
        same_text(i ? fgo_master_session_root(m[1]) : c_fgo_master_session_root(m[0]), root[i]);
        for (int k = 0; k < 6; ++k) { fgo_master_session_desc e = d; fgo_master_session *none = NULL; fgo_arcade_storage unused; if (k == 0) e.interface_version = 2; if (k == 1) e.profiles_root = "a/b"; if (k == 2) e.reader = NULL; if (k == 3) e.entropy = NULL; if (k == 4) e.profiles_root = NULL; SAME((i ? fgo_master_session_create : c_fgo_master_session_create)(&e, &none, k == 5 ? NULL : &unused) == FGO_INVALID && !none); } }
    char ids[40][FGO_PROFILE_ID_BYTES]; int n = 0;
    for (int i = 0; i < 900; ++i) { line_of = i; const uint64_t at = day + (uint64_t)i * 37, ns = (uint64_t)i * 40000000000u; const char *id = n && rnd(12) ? ids[rnd((uint32_t)n)] : PICK(((const char *const[]){"m-ffffffffffff", "..", "", "Bad"}));
        switch (rnd(9)) {
        case 0: if (n < 40) { char a[FGO_PROFILE_ID_BYTES], b[FGO_PROFILE_ID_BYTES]; memset(a, 0, sizeof a); memcpy(b, a, sizeof a); const fgo_status x = c_fgo_master_session_create_slot(m[0], at, a); SAME(x == fgo_master_session_create_slot(m[1], at, b)); same_text(a, b); if (!x) strcpy(ids[n++], a); } break;
        case 1: case 2: case 3: { static fgo_master_binding a, b; memset(&a, 3, sizeof a); memset(&b, 3, sizeof b); fgo_profile_lock *l[2] = {0}; char d[FGO_PROFILE_PATH_BYTES]; const int taken = !rnd(12); if (taken) for (int k = 0; k < 2; ++k) if (!fgo_profile_dir(root[k], id, d)) fgo_profile_lock_acquire(d, &l[k]);
            const fgo_status x = c_fgo_master_session_bind(m[0], id, ns, at, &a), y = fgo_master_session_bind(m[1], id, ns, at, &b); for (int k = 0; k < 2; ++k) if (l[k]) fgo_profile_lock_release(l[k]);
            SAME(x == y && !memcmp(&a, &b, sizeof a)); if (x) ++refused; else ++bound; backups += !x && a.backup[0] != 0; break; }
        case 4: case 5: SAME(c_fgo_master_session_unbind(m[0], ns) == fgo_master_session_unbind(m[1], ns)); break;
        case 6: { int k[2] = {0, 0}; fgo_status x[2]; for (int j = 0; j < 2; ++j) { fgo_master_card card; x[j] = fgo_local_master_save_provisional(&store[j], "\xe3\x82\xb7\xe3\x82\xad", (uint8_t)(i & 1), &k[j]); if (!x[j] && i % 3) { SAME(!fgo_summon_starter(7, 1, &card)); x[j] = fgo_local_master_register(&store[j], &card, 1, &k[j]); } } SAME(x[0] == x[1] && k[0] == k[1]); break; }
        case 7: { char junk[2] = {(char)rnd(200), 3}; if (rnd(6)) break; SAME(store[0].write(store[0].user, FGO_LOCAL_MASTER_KEY, junk, 2) == store[1].write(store[1].user, FGO_LOCAL_MASTER_KEY, junk, 2)); break; }
        default: { uint8_t a[4096], b[4096]; uint64_t p = 0, q = 0; const char *key = rnd(2) ? FGO_LOCAL_MASTER_KEY : "profile.local"; const fgo_status x = store[0].read(store[0].user, key, a, sizeof a, &p); SAME(x == store[1].read(store[1].user, key, b, sizeof b, &q) && p == q && (x || !memcmp(a, b, p))); } }
        same_text(c_fgo_master_session_bound(m[0]), fgo_master_session_bound(m[1])); SAME(fgo_local_reader_bound(reader[0]) == fgo_local_reader_bound(reader[1]));
        fgo_master_session_stats a, b; c_fgo_master_session_stats_get(m[0], &a); fgo_master_session_stats_get(m[1], &b); SAME(!memcmp(&a, &b, sizeof a));
        static fgo_profile_info p, q; memset(&p, 0, sizeof p); q = p; const fgo_status x = fgo_profile_inspect(root[0], id, &p); SAME(x == fgo_profile_inspect(root[1], id, &q) && !memcmp(&p, &q, sizeof p)); }
    fgo_local_reader_stats a, b; c_fgo_master_session_destroy(m[0]); fgo_master_session_destroy(m[1]); fgo_local_reader_stats_get(reader[0], &a); fgo_local_reader_stats_get(reader[1], &b); SAME(!memcmp(&a, &b, sizeof a) && !fgo_local_reader_bound(reader[1])); for (int i = 0; i < 2; ++i) fgo_local_reader_destroy(reader[i]);
    SAME(bound > 50 && refused > 50 && backups > 5 && n > 5); printf("session: %d slots, %lu binds, %lu refused, %lu backups\n", n, bound, refused, backups);
}

/* ---- the front end ---- */
static fgo_profile_info slots[40]; static uint32_t slot_count, answer, name_answer; static int answer_now; static fgo_frontend *front[2]; static uint64_t clock_; static unsigned long starts, checked;
static int which(void *u) { return u == &logs[1]; }
static fgo_status f_list(void *u, fgo_profile_info *out, uint32_t room, uint32_t *count) { told(u, 0, &room, 4); if (answer % 50 == 49) return FGO_IO_ERROR; *count = slot_count; memcpy(out, slots, sizeof *slots * (slot_count < room ? slot_count : room)); return FGO_OK; }
static fgo_status f_play(void *u, const char *id, char *why, size_t n) { told(u, 1, id, strlen(id)); if (answer % 6) { ++starts; return FGO_OK; } if (answer % 12) snprintf(why, n, "Its lock is held (%s).", id); return FGO_UNAVAILABLE; }
static fgo_status f_create(void *u, char id[FGO_PROFILE_ID_BYTES]) { told(u, 2, "", 0); if (answer % 5 == 0) return FGO_IO_ERROR; snprintf(id, FGO_PROFILE_ID_BYTES, "%s", slot_count && answer % 5 > 1 ? slots[slot_count - 1].id : "m-000000000000"); return FGO_OK; }
static fgo_status f_remove(void *u, const char *id, char *where, size_t n) { told(u, 3, id, strlen(id)); if (answer % 3 == 0) return FGO_UNAVAILABLE; snprintf(where, n, "C:/Saves/.deleted/%s", id); return FGO_OK; }
static void f_ended(void *u) { told(u, 4, "", 0); }
static void f_settings(void *u) { told(u, 5, "", 0); }
static void f_quit(void *u) { told(u, 5, "q", 1); }
static log_ asked[2]; /* apart: the Rust front end asks when the call that led to it is over */
static void f_check(void *u, const char *name) { told(&asked[which(u)], 7, name, strlen(name)); ++checked; if (answer_now) (which(u) ? fgo_frontend_name_checked : c_fgo_frontend_name_checked)(front[which(u)], clock_, (fgo_name_problem)name_answer); }
static fgo_status f_master(void *u, const char *slot, const char *name, uint32_t look, char out[FGO_PROFILE_ID_BYTES], char *why, size_t n) { told(u, 7, slot, strlen(slot)); told(u, 7, name, strlen(name)); told(u, 7, &look, 4); if (answer % 4 == 0) { if (answer % 8) snprintf(why, n, "No room."); return FGO_IO_ERROR; } snprintf(out, FGO_PROFILE_ID_BYTES, "%s", *slot ? slot : "m-00000000abcd"); return FGO_OK; }
static void f_event(void *u, uint32_t e) { told(u, 6, &e, 4); }
static void some_slots(void) {
    slot_count = rnd(8) ? rnd(12) : rnd(38); memset(slots, 0, sizeof slots);
    for (uint32_t i = 0; i < slot_count && i < 40; ++i) { fgo_profile_info *s = &slots[i]; snprintf(s->id, sizeof s->id, "m-%012x", 0x1000 + i); if (!rnd(3)) some_text(s->label, 6, 0); s->created_unix = rnd(20) ? 1793577600u + rnd(9000000) : 0; s->state = (fgo_profile_state)(rnd(3) ? rnd(3) : rnd(4)); if (s->state == FGO_PROFILE_PROVISIONAL || s->state == FGO_PROFILE_REGISTERED) strcpy(s->master_name, rnd(3) ? "Ritsuka" : "\xe3\x82\xb7\xe3\x82\xad");
        s->card_count = (uint16_t)rnd(30); s->issued_count = (uint16_t)rnd(9); s->in_use = !rnd(9); if (s->state == FGO_PROFILE_DAMAGED && rnd(2)) strcpy(s->problem, "master.local does not verify"); if (rnd(2)) { s->last_played_unix = 1793577600u + rnd(20000000); s->play_seconds = rnd(3) ? rnd(90000) : rnd(80); } } }
/* What the rounds reached. In parts, each part writes its own file, and the last test adds the files up. */
enum { REACHED = 24 };
static void enough(const unsigned long long *n) {
    static const unsigned least[REACHED] = {100, 100, 100, 100, 100, 100, 100, 100, 100, 40, 40, 40, 40, 1500, 25, 10, 5, 50, 50, 5, 20, 3, 1000};
    for (int i = 0; i < 23; ++i) if (n[i] <= least[i]) { fprintf(stderr, "count %d is %llu: more than %u wanted\n", i, n[i], least[i]); exit(1); }
}
static void counts(const char *scratch, int quarter, unsigned long long *n, const char *mode) {
    char path[600]; snprintf(path, sizeof path, "%s.counts%d", scratch, quarter); FILE *f = fopen(path, mode); SAME(f);
    SAME((*mode == 'w' ? fwrite(n, sizeof *n, REACHED, f) : fread(n, sizeof *n, REACHED, f)) == REACHED); SAME(!fclose(f)); if (*mode == 'r') remove(path);
}
static void menu(int first, int rounds, unsigned long long *reached) {
    part = "front end"; double slowest[2] = {0}; unsigned long redrawn = 0, seen[9] = {0}, dialogs[5] = {0}, loads = 0; fgo_frontend_counters total = {0};
    const char *only = getenv("UI_COMPARE_ROUND"); for (int round = only ? atoi(only) : first; round < first + rounds; ++round) { line_of = round * 1000; seed = 0x9e3779b97f4a7c15u * (uint64_t)(round + 1); memset(logs, 0, sizeof logs); memset(asked, 0, sizeof asked); some_slots(); answer = rnd(100); clock_ = 1000000000;
        fgo_frontend_desc d; memset(&d, 0, sizeof d); d.platform = rnd(6) ? "Windows" : NULL; d.build = rnd(6) ? "0.3.4 (rust)" : NULL; d.profiles_root = rnd(6) ? "C:/Users/\xc3\x89lo\xc3\xafse/Documents/FGO Arcade/a folder with quite a long name indeed/profiles" : NULL;
        d.host = (fgo_frontend_host){NULL, f_list, f_play, f_create, f_remove, f_ended, rnd(6) ? f_settings : NULL, f_quit, rnd(6) ? f_check : NULL, rnd(6) ? f_master : NULL, f_event};
        for (int i = 0; i < 2; ++i) { d.host.user = &logs[i]; front[i] = i ? fgo_frontend_create(&d) : c_fgo_frontend_create(&d); SAME(front[i]); }
        fgo_frontend *const a = front[0], *const b = front[1]; const uint32_t *view = views[rnd(6)]; uint32_t mode = 0, sub = 0;
        for (int k = 0; k < 500; ++k) { ++line_of; clock_ += rnd(30) ? 16666667u + rnd(3000000) : rnd(3000000000u); const uint64_t now = clock_; answer = rnd(100); name_answer = rnd(3) ? 0 : 3 + rnd(5); answer_now = (int)rnd(2);
            static fgo_frontend_view p, q; c_fgo_frontend_get_view(a, &p);
            /* every other round goes on through Master creation instead of leaving it again */
            const int on = round & 1 && !p.dialog && p.screen >= FGO_VIEW_CREATE_SLOT && p.screen <= FGO_VIEW_CREATE_CONFIRM && rnd(3) == 0, target = p.screen == FGO_VIEW_CREATE_CONFIRM ? 1 : p.screen == FGO_VIEW_CREATE_NAME ? 4 : 0, index = p.screen == FGO_VIEW_CREATE_NAME ? 3 : p.screen == FGO_VIEW_CREATE_SLOT ? p.total - 1 : 0;
            if (on) { c_fgo_frontend_view_pointer(a, now, target, index); fgo_frontend_view_pointer(b, now, target, index); }
            else if (round & 1 && !p.dialog && p.screen == FGO_VIEW_MAIN && !rnd(4)) { c_fgo_frontend_view_pointer(a, now, 0, 1); fgo_frontend_view_pointer(b, now, 0, 1); }
            else if (p.dialog == 2 && !rnd(4)) { c_fgo_frontend_view_pointer(a, now, 2, 0); fgo_frontend_view_pointer(b, now, 2, 0); }
            else if (!(round & 1) && !p.dialog && p.screen == FGO_VIEW_LOAD && !rnd(12)) { c_fgo_frontend_view_pointer(a, now, 1, 1); fgo_frontend_view_pointer(b, now, 1, 1); }
            else switch (rnd(24)) {
            case 0: case 1: case 2: case 3: case 4: case 5: { const fgo_host_input_event e = some_key(); SAME(c_fgo_frontend_key(a, now, &e) == fgo_frontend_key(b, now, &e)); break; }
            case 6: case 7: { const fgo_host_input_event e = {FGO_HOST_TEXT, rnd(12) ? rnd(3) ? 0x3041 + rnd(0x50) : 0x20 + rnd(0x5f) : rnd(0x5000)}; SAME(c_fgo_frontend_key(a, now, &e) == fgo_frontend_key(b, now, &e)); break; }
            case 8: case 9: case 10: { const fgo_pointer_event e = {rnd(4) ? 1 : 1 + rnd(4), (uint16_t)rnd(rnd(2) ? 65536 : 40000), (uint16_t)rnd(65536)}; SAME(c_fgo_frontend_pointer(a, now, &e) == fgo_frontend_pointer(b, now, &e)); break; }
            case 11: case 12: case 13: { const int target = (int)rnd(8) - 1, index = target == 3 ? (int)rnd(95) - 1 : (int)rnd(9) - 1; c_fgo_frontend_view_pointer(a, now, target, index); fgo_frontend_view_pointer(b, now, target, index); break; }
            case 14: { if (rnd(3) == 0) { mode = rnd(12) ? 1 + rnd(2) : rnd(8); sub = rnd(4) ? 7 : rnd(10); } const uint32_t valid = rnd(10) != 0; c_fgo_frontend_game(a, now, valid, mode, sub); fgo_frontend_game(b, now, valid, mode, sub); break; }
            case 15: { const uint32_t p = rnd(4) ? rnd(20) : FGO_FRONTEND_NO_STATE; c_fgo_frontend_progress(a, p); fgo_frontend_progress(b, p); } if (!rnd(3)) { c_fgo_frontend_session_ready(a, now); fgo_frontend_session_ready(b, now); } else { c_fgo_frontend_name_checked(a, now, (fgo_name_problem)name_answer); fgo_frontend_name_checked(b, now, (fgo_name_problem)name_answer); } break;
            case 16: if (!rnd(5)) { const int on = !rnd(3); const uint32_t state = rnd(5) ? rnd(15) : FGO_FRONTEND_NO_STATE; c_fgo_frontend_loading(a, on, state); fgo_frontend_loading(b, on, state); } else if (!rnd(12)) some_slots(); else if (!rnd(30)) { const int on = (int)rnd(2); c_fgo_frontend_set_external(a, on); fgo_frontend_set_external(b, on); } else if (!rnd(60)) { c_fgo_frontend_set_settings_available(a, 0); fgo_frontend_set_settings_available(b, 0); }
                else if (!rnd(9)) { const fgo_gamepad_state p = some_pad(); c_fgo_frontend_pad_sync(a, &p); fgo_frontend_pad_sync(b, &p); } break;
            default: { const fgo_gamepad_state p = some_pad(); c_fgo_frontend_pad(a, now, &p); fgo_frontend_pad(b, now, &p); } }
            char x[3000], y[3000]; c_fgo_frontend_describe(a, x, sizeof x); fgo_frontend_describe(b, y, sizeof y); same_text(x, y); strcpy(shown, x);
            c_fgo_frontend_get_view(a, &p); fgo_frontend_get_view(b, &q); same_text(p.body, q.body); same_text(p.notice, q.notice); same_text(p.hints, q.hints); same_text(p.name_help, q.name_help); same_text(p.dialog_body, q.dialog_body); for (int i = 0; i < FGO_VIEW_ROWS; ++i) { same_text(p.row[i].label, q.row[i].label); same_text(p.row[i].detail, q.row[i].detail); }
            SAME(!memcmp(&p, &q, sizeof p)); ++seen[p.screen]; ++dialogs[p.dialog]; loads += (unsigned)c_fgo_frontend_is_loading(a);
            same_calls(); SAME(!memcmp(&asked[0], &asked[1], sizeof asked[0])); SAME(c_fgo_frontend_get_phase(a) == fgo_frontend_get_phase(b) && c_fgo_frontend_visible(a) == fgo_frontend_visible(b) && c_fgo_frontend_wants_start(a) == fgo_frontend_wants_start(b));
            SAME(c_fgo_frontend_is_loading(a) == fgo_frontend_is_loading(b) && c_fgo_frontend_game_started(a) == fgo_frontend_game_started(b) && c_fgo_frontend_external(a) == fgo_frontend_external(b));
            if (k % 6) continue;
            if (!rnd(60)) view = views[rnd(6)];
            fgo_overlay_layer l, m; memset(&l, 0, sizeof l); m = l; c_fgo_frontend_present(a, now, view[0], view[1], &l); fgo_frontend_present(b, now, view[0], view[1], &m); same_layer(&l, &m); c_fgo_frontend_present_bar(a, now, view[0], view[1], &l); fgo_frontend_present_bar(b, now, view[0], view[1], &m); same_layer(&l, &m); }
        fgo_frontend_counters x, y; c_fgo_frontend_get_counters(a, &x); fgo_frontend_get_counters(b, &y); SAME(!memcmp(&x, &y, offsetof(fgo_frontend_counters, redraw_ms_max)));
        if (y.redraw_ms_max > slowest[1]) slowest[1] = y.redraw_ms_max; if (x.redraw_ms_max > slowest[0]) slowest[0] = x.redraw_ms_max; redrawn += (unsigned long)x.redraws; total.sessions_started += x.sessions_started; total.masters_created += x.masters_created; total.names_refused += x.names_refused; total.slots_removed += x.slots_removed; total.starts_cancelled += x.starts_cancelled; total.registrations_unfinished += x.registrations_unfinished;
        c_fgo_frontend_destroy(a); fgo_frontend_destroy(b); }
    printf("front end: %lu redraws (slowest %.1f ms in C, %.1f in Rust), screens", redrawn, slowest[0], slowest[1]); for (int i = 0; i < 9; ++i) printf(" %lu", seen[i]); printf(", dialogs"); for (int i = 1; i < 5; ++i) printf(" %lu", dialogs[i]);
    printf("; %lu layers with pixels one level apart; %lu starts, %llu sessions, %llu Masters, %llu names refused, %lu checked, %llu removed, %llu cancelled, %llu unfinished, %lu loading\n", nearly, starts / 2, (unsigned long long)total.sessions_started, (unsigned long long)total.masters_created, (unsigned long long)total.names_refused, checked / 2, (unsigned long long)total.slots_removed, (unsigned long long)total.starts_cancelled, (unsigned long long)total.registrations_unfinished, loads);
    for (int i = 0; i < 9; ++i) reached[i] = seen[i]; for (int i = 1; i < 5; ++i) reached[8 + i] = dialogs[i];
    const unsigned long long rest[] = {redrawn, starts, total.sessions_started, total.masters_created, total.names_refused, checked, total.slots_removed, total.starts_cancelled, total.registrations_unfinished, loads};
    memcpy(reached + 13, rest, sizeof rest);
}
int main(int argc, char **argv) {
    if (test_card_pool(fgo_summon_catalog_set) != FGO_OK) return 2;
    if (argc != 2 && argc != 3) { fprintf(stderr, "usage: ui_compare <absolute scratch directory> [quarter of the menu's rounds, 0 to 3; 4: whether the four reached enough]\n"); return 2; }
    const int quarter = argc == 3 ? atoi(argv[2]) : -1;
    unsigned long long reached[REACHED] = {0};
    if (quarter == 4) { for (int q = 0; q < 4; ++q) { unsigned long long n[REACHED]; counts(argv[1], q, n, "rb"); for (int i = 0; i < REACHED; ++i) reached[i] += n[i]; } enough(reached); puts("ui: every screen and dialog was compared"); return 0; }
    for (int i = 0; i < 2; ++i) { snprintf(dir[i], sizeof dir[i], "%s/%d/the-menu-shows-the-start-of-its-settings-file-path-and-must-not-reach-the-letter/%c", argv[1], (int)getpid(), "cr"[i]); SAME(!fgo_host_directory(dir[i], 1)); }
    if (!getenv("UI_COMPARE_ROUND") && quarter <= 0) { text(); settings(); resolution(); names(); ingame(); session(); fflush(stdout); }
    if (quarter < 0) { menu(0, 56, reached); enough(reached); } else { menu(14 * quarter, 14, reached); counts(argv[1], quarter, reached, "wb"); }
    puts("ui: C and Rust agree"); return 0;
}
