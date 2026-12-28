/* In-game overlay: software canvas, settings store (INI editing that keeps the launcher's own keys, validation,
   failed-restart roll-back) and the overlay's input routing (the game's controller mapping passes unchanged; the menu
   takes every input while open; the virtual touch pointer). Owned code only; no game image, no device.
   Argument: a scratch directory for the settings files. */
#include "graphics.h"
#include "overlay.h"
#include "settings_store.h"
#include "ui_canvas.h"
#include "fgo_host.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr, "ingame overlay check %u line %d: %s\n", checks, __LINE__, #x); return 1; } } while (0)

static char dir[1024];
static void path(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", dir, name); }
static int write_text(const char *p, const char *text) { FILE *f = fopen(p, "wb"); if (!f) return 0; fputs(text, f); return !fclose(f); }
static char *read_text(const char *p) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    static char buf[16384]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0; return buf;
}

static int canvas(void) {
    uint32_t px[64 * 32];
    fgo_ui_canvas c = {px, 64, 32, 64};
    fgo_ui_clear(&c, 0);
    CHECK(fgo_ui_rgba(255, 0, 0, 128) == (128u | (128u << 24)));
    fgo_ui_fill_rect(&c, -10, -10, 20, 20, fgo_ui_rgba(255, 255, 255, 255));   /* clipped */
    CHECK(px[0] == 0xffffffffu && px[9 * 64 + 9] == 0xffffffffu && px[10 * 64 + 10] == 0);
    fgo_ui_fill_rect(&c, 0, 0, 1, 1, fgo_ui_rgba(0, 0, 0, 128));               /* half black over white */
    CHECK((px[0] & 255) >= 126 && (px[0] & 255) <= 128 && (px[0] >> 24) == 255);
    fgo_ui_font f = {0};
    CHECK(fgo_ui_font_scale(&f, 1.0f) && f.cell_w == 8 && f.cell_h == 16);
    fgo_ui_clear(&c, 0);
    CHECK(fgo_ui_text(&c, &f, 0, 0, "Hi", fgo_ui_rgba(255, 255, 255, 255)) == 16);
    unsigned lit = 0; for (int i = 0; i < 64 * 32; ++i) lit += px[i] != 0;
    CHECK(lit > 20 && lit < 200);
    CHECK(fgo_ui_text_width(&f, "abc") == 24);
    CHECK(fgo_ui_font_scale(&f, 1.5f) && f.cell_w == 12 && f.cell_h == 24);
    fgo_ui_clear(&c, 0);
    fgo_ui_text(&c, &f, 0, 0, "W", fgo_ui_rgba(255, 255, 255, 255));
    unsigned partial = 0; for (int i = 0; i < 64 * 32; ++i) partial += (px[i] >> 24) > 0 && (px[i] >> 24) < 255;
    CHECK(partial > 0); /* anti-aliased at a fractional scale */
    fgo_ui_text(NULL, &f, 0, 0, "x", 0); /* no canvas: no crash */
    fgo_ui_font_free(&f);
    fgo_ui_clear(&c, 0);
    fgo_ui_fill_round(&c, 0, 0, 32, 32, 10.0f, fgo_ui_rgba(255, 255, 255, 255));
    CHECK(px[0] == 0 && px[16 * 64 + 16] == 0xffffffffu);
    return 0;
}

static int ini(void) {
    const char text[] = "\xef\xbb\xbf[General]\r\nfoo=1\r\n\r\n[graphics]\r\ntaa=off\r\n; comment\r\nbloom=true\r\n\r\n[other]\r\nx=\"q\"\r\n";
    fgo_ini *d = fgo_ini_parse(text, sizeof text - 1);
    CHECK(d);
    CHECK(!strcmp(fgo_ini_get(d, "graphics", "taa"), "off"));
    CHECK(fgo_ini_get(d, "graphics", "foo") == NULL && !strcmp(fgo_ini_get(d, "General", "foo"), "1"));
    CHECK(fgo_ini_set(d, "graphics", "taa", "native") && fgo_ini_set(d, "graphics", "renderScale", "native"));
    CHECK(fgo_ini_set(d, "ingame", "fpsOverlay", "compact"));
    size_t n; char *t = fgo_ini_text(d, &n);
    CHECK(t && strstr(t, "taa=native\nrenderScale=native\n; comment\n") == NULL); /* inserted after the section's last line */
    CHECK(strstr(t, "bloom=true\nrenderScale=native\n") && strstr(t, "; comment\n") && strstr(t, "[other]\nx=\"q\"\n"));
    CHECK(strstr(t, "\n[ingame]\nfpsOverlay=compact\n"));
    free(t); fgo_ini_free(d);
    /* key=value without sections (launcher.cfg) */
    d = fgo_ini_parse("# c\nrunner=x\nrender_mode=\n", 26);
    CHECK(d && fgo_ini_get(d, "", "render_mode") && !*fgo_ini_get(d, "", "render_mode"));
    CHECK(fgo_ini_set(d, "", "render_mode", "hdtv720") && fgo_ini_set(d, "", "language", "en"));
    t = fgo_ini_text(d, &n);
    CHECK(t && strstr(t, "render_mode=hdtv720") && strstr(t, "language=en") && strstr(t, "# c\n"));
    free(t); fgo_ini_free(d);
    return 0;
}

static int settings(void) {
    char ini_path[1100], cfg_path[1100];
    path(ini_path, sizeof ini_path, "launcher-qt.ini"); path(cfg_path, sizeof cfg_path, "launcher.cfg");
    CHECK(write_text(ini_path, "[audio]\nvolume=80\nsound=true\n\n[graphics]\ntargetFps=90\ntaa=native\nshadowResolution=default\nbloom=false\n"
                               "gpuDevice=auto\nmotionBlur=banana\n\n[ingame]\nuiScale=999\n"));
    CHECK(write_text(cfg_path, "# FGO\nrunner=r\nrender_mode=hdtv720\nlanguage=en\nselected=slot1\n"));
    fgo_settings s, d; fgo_settings_default(&d);
    CHECK(fgo_settings_valid(&d));
    CHECK(fgo_settings_load(&s, ini_path, cfg_path) == 2); /* motionBlur and uiScale are invalid: defaults */
    CHECK(fgo_settings_valid(&s) && s.volume == 80 && s.target_fps == 90 && s.taa_native == 1 && s.bloom == 0 && s.motion_blur == 1 &&
          s.ui_scale_pct == 100 && !strcmp(s.render_mode, "hdtv720") && !strcmp(s.language, "en"));
    fgo_settings next = s;
    next.fps_overlay = FGO_FPS_OVERLAY_ADVANCED; next.render_scale_native = 1; next.volume = 55;
    CHECK(fgo_settings_save(&s, &next, ini_path, cfg_path) == 0);
    const char *t = read_text(ini_path);
    CHECK(t && strstr(t, "gpuDevice=auto") && strstr(t, "volume=55") && strstr(t, "renderScale=native") && strstr(t, "fpsOverlay=advanced"));
    CHECK(strstr(t, "motionBlur=banana")); /* an unchanged key is never rewritten, even when invalid */
    CHECK(!strstr(t, "trialPending=1"));    /* nothing that needs a restart changed */
    fgo_settings again; fgo_settings_load(&again, ini_path, cfg_path);
    CHECK(again.fps_overlay == 2 && again.render_scale_native == 1 && again.volume == 55);
    /* restart-class change: a trial with the replaced values */
    fgo_settings trial = again; trial.target_fps = 180; trial.shadow_resolution = 4096; snprintf(trial.render_mode, sizeof trial.render_mode, "wqhd");
    CHECK(fgo_settings_save(&again, &trial, ini_path, cfg_path) == 0);
    t = read_text(ini_path);
    CHECK(strstr(t, "trialPending=1") && strstr(t, "ini.targetFps=90") && strstr(t, "ini.shadowResolution=default"));
    CHECK(strstr(t, "cfg.render_mode=hdtv720"));
    CHECK(strstr(read_text(cfg_path), "render_mode=wqhd") && strstr(read_text(cfg_path), "selected=slot1"));
    char note[256];
    /* first start with the trial values: counted, not rolled back */
    CHECK(fgo_settings_boot_guard(ini_path, cfg_path, note, sizeof note) == 0 && !note[0]);
    CHECK(strstr(read_text(ini_path), "trialBoots=1"));
    /* that start never confirmed: the next start rolls back and corrects its environment */
    fgo_host_setenv("FGO_HIGH_FPS", "180");
    CHECK(fgo_settings_boot_guard(ini_path, cfg_path, note, sizeof note) == 1 && strstr(note, "3 previous values"));
    fgo_settings back; fgo_settings_load(&back, ini_path, cfg_path);
    CHECK(back.target_fps == 90 && back.shadow_resolution == 0 && !strcmp(back.render_mode, "hdtv720") && back.volume == 55);
    CHECK(getenv("FGO_HIGH_FPS") && !strcmp(getenv("FGO_HIGH_FPS"), "90"));
    CHECK(strstr(read_text(ini_path), "trialPending=0") && !strstr(read_text(ini_path), "ini.targetFps"));
    /* a confirmed trial stays */
    fgo_settings t2 = back; t2.taa_native = 0;
    CHECK(fgo_settings_save(&back, &t2, ini_path, cfg_path) == 0);
    CHECK(fgo_settings_boot_guard(ini_path, cfg_path, note, sizeof note) == 0);
    fgo_settings_confirm(ini_path);
    CHECK(fgo_settings_boot_guard(ini_path, cfg_path, note, sizeof note) == 0);
    fgo_settings_load(&back, ini_path, cfg_path); CHECK(back.taa_native == 0);
    /* a clean exit before confirmation is not a failure */
    fgo_settings t3 = back; t3.bloom = 1;
    CHECK(fgo_settings_save(&back, &t3, ini_path, cfg_path) == 0);
    CHECK(fgo_settings_boot_guard(ini_path, cfg_path, note, sizeof note) == 0);
    fgo_settings_clean_exit(ini_path);
    CHECK(fgo_settings_boot_guard(ini_path, cfg_path, note, sizeof note) == 0);
    fgo_settings_load(&back, ini_path, cfg_path); CHECK(back.bloom == 1);
    /* invalid records are refused */
    fgo_settings bad = back; bad.target_fps = 75;
    CHECK(fgo_settings_save(&back, &bad, ini_path, cfg_path) != 0 && !fgo_settings_valid(&bad));
    return 0;
}

/* ---- overlay routing */
static fgo_pointer_event touches[64]; static unsigned touch_count, applies, releases;
static fgo_settings applied;
static void on_touch(void *u, const fgo_pointer_event *e) { (void)u; if (touch_count < 64) touches[touch_count++] = *e; }
static void on_apply(void *u, const fgo_settings *s, uint32_t w) { (void)u; (void)w; applied = *s; ++applies; }
static void on_release(void *u) { (void)u; ++releases; }
static fgo_overlay *make(const fgo_game_bindings *b, const char *ini_path) {
    fgo_overlay_desc d = {0};
    d.ini_path = ini_path; d.platform = "test"; d.build = "test"; d.bindings = b; fgo_settings_default(&d.initial);
    d.host.touch = on_touch; d.host.apply = on_apply; d.host.release_game_input = on_release;
    return fgo_overlay_create(&d);
}
static int same_pad(const fgo_gamepad_state *a, const fgo_gamepad_state *b) { return !memcmp(a, b, sizeof *a); }
static void frame(fgo_overlay *o, uint64_t t, uint32_t w, uint32_t h, fgo_overlay_frame *out) {
    fgo_overlay_stats s = {0}; s.now_ns = t; s.render_w = w; s.render_h = h; s.fps_cap = 60;
    fgo_overlay_target tg = {0}; tg.view_width = w; tg.view_height = h; tg.presents = t / 16666667u;
    fgo_overlay_present(o, &s, &tg, out);
}
static int routing(void) {
    fgo_game_bindings b; fgo_game_bindings_default(&b);
    char ini_path[1100]; path(ini_path, sizeof ini_path, "routing.ini"); remove(ini_path);
    fgo_overlay *o = make(&b, ini_path);
    CHECK(o);
    fgo_gamepad_state in = {0}, out;
    uint64_t t = 1000000000ull;
    /* every button and stick of the default mapping passes unchanged */
    const uint32_t buttons[] = {FGO_PAD_A, FGO_PAD_B, FGO_PAD_X, FGO_PAD_Y, FGO_PAD_LEFT_SHOULDER, FGO_PAD_RIGHT_SHOULDER, FGO_PAD_RIGHT_STICK,
                                FGO_PAD_DPAD_UP, FGO_PAD_DPAD_LEFT, FGO_PAD_LEFT_STICK};
    for (unsigned i = 0; i < sizeof buttons / sizeof *buttons; ++i) {
        in = (fgo_gamepad_state){1, buttons[i], 0.3f, -0.9f, 0.7f, 0.2f, 0.1f, 0.9f};
        fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(same_pad(&in, &out));
        in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(same_pad(&in, &out));
    }
    CHECK(touch_count == 0);
    /* START opens the menu: the game sees a neutral pad, held keys / touches are released */
    in = (fgo_gamepad_state){1, FGO_PAD_START, 0.8f, 0, 0, 0, 0, 0};
    fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(fgo_overlay_menu_open(o) && out.connected == 1 && out.buttons == 0 && out.left_x == 0 && releases == 1);
    in.buttons = 0; in.left_x = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(fgo_overlay_menu_open(o));
    fgo_overlay_frame lf; frame(o, t, 1280, 720, &lf);
    CHECK(lf.count >= 1);
    char text[512]; fgo_overlay_describe(o, text, sizeof text);
    CHECK(strstr(text, "page=Graphics") && strstr(text, "item=\"Preset\""));
    /* RB: next page; d-pad down twice; right changes the value live */
    in.buttons = FGO_PAD_RIGHT_SHOULDER; fgo_overlay_pad(o, t += 16666667u, &in, &out); in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    fgo_overlay_describe(o, text, sizeof text); CHECK(strstr(text, "page=Display") && strstr(text, "item=\"Window\""));
    /* V0.3: the counter is on the Advanced page (its live rows are information: the focus starts on the counter) */
    in.buttons = FGO_PAD_RIGHT_SHOULDER; fgo_overlay_pad(o, t += 16666667u, &in, &out); in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    fgo_overlay_describe(o, text, sizeof text); CHECK(strstr(text, "page=Advanced") && strstr(text, "item=\"FPS counter\""));
    in.buttons = FGO_PAD_DPAD_RIGHT; fgo_overlay_pad(o, t += 16666667u, &in, &out); in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(fgo_overlay_settings(o)->fps_overlay == FGO_FPS_OVERLAY_COMPACT && applies >= 1 && applied.fps_overlay == FGO_FPS_OVERLAY_COMPACT);
    /* Y applies (saved); B closes; the B still held afterwards never reaches the game as a press */
    in.buttons = FGO_PAD_Y; fgo_overlay_pad(o, t += 16666667u, &in, &out); in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(strstr(read_text(ini_path), "fpsOverlay=compact"));
    in.buttons = FGO_PAD_B; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(!fgo_overlay_menu_open(o) && out.buttons == 0);
    fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.buttons == 0);           /* still held: held back */
    in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.buttons == 0);
    in.buttons = FGO_PAD_B; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.buttons == FGO_PAD_B); /* a new press is the game's */
    in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(fgo_overlay_settings(o)->fps_overlay == FGO_FPS_OVERLAY_COMPACT);
    /* keyboard: F1 opens, every key is consumed, Escape closes; F2 cycles the counter */
    fgo_host_input_event k = {FGO_HOST_KEY_DOWN, FGO_KEY_F1};
    CHECK(fgo_overlay_key(o, &k) == 1 && fgo_overlay_menu_open(o));
    k.code = FGO_KEY_W; CHECK(fgo_overlay_key(o, &k) == 1);
    k.code = FGO_KEY_ESCAPE; CHECK(fgo_overlay_key(o, &k) == 1 && !fgo_overlay_menu_open(o));
    k.code = FGO_KEY_W; CHECK(fgo_overlay_key(o, &k) == 0);
    k.code = FGO_KEY_F2; CHECK(fgo_overlay_key(o, &k) == 1 && fgo_overlay_settings(o)->fps_overlay == FGO_FPS_OVERLAY_ADVANCED);
    k.kind = FGO_HOST_FOCUS_LOST; k.code = 0; CHECK(fgo_overlay_key(o, &k) == 0);
    /* mouse / touch screen go to the game unless the menu is open */
    fgo_pointer_event p = {FGO_POINTER_DOWN, 100, 100};
    CHECK(fgo_overlay_pointer(o, &p) == 0);
    p.kind = FGO_POINTER_UP; CHECK(fgo_overlay_pointer(o, &p) == 0);
    /* virtual touch: hold LT, right stick moves, A touches; A's own action (dash) is held back meanwhile */
    touch_count = 0;
    in = (fgo_gamepad_state){1, 0, 0.5f, 0.5f, 1.0f, 0, 1.0f, 0};
    for (int i = 0; i < 30; ++i) { fgo_overlay_pad(o, t += 16666667u, &in, &out); }
    CHECK(out.left_x == 0.5f && out.left_y == 0.5f && out.right_x == 0 && out.left_trigger == 1.0f); /* movement stays the game's */
    in.buttons = FGO_PAD_A; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(!(out.buttons & FGO_PAD_A) && touch_count >= 1 && touches[touch_count - 1].kind == FGO_POINTER_DOWN && touches[touch_count - 1].x > 32768);
    in.right_x = 0; in.right_y = 1.0f; for (int i = 0; i < 5; ++i) fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(touches[touch_count - 1].kind == FGO_POINTER_MOVE && touches[touch_count - 1].y < 32768); /* up the screen: a drag */
    in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(touches[touch_count - 1].kind == FGO_POINTER_UP);
    /* releasing the trigger while A is held: the touch ends and A is not handed to the game as a press */
    in.buttons = FGO_PAD_A; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    in.left_trigger = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    CHECK(touches[touch_count - 1].kind == FGO_POINTER_UP && !(out.buttons & FGO_PAD_A));
    in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    in.buttons = FGO_PAD_A; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.buttons & FGO_PAD_A);
    in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    /* BACK: pointer mode; the game gets a neutral pad; B leaves without reaching the game */
    in = (fgo_gamepad_state){1, FGO_PAD_BACK, 0, 0, 0, 0, 0, 0};
    fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.buttons == 0);
    in.buttons = 0; in.left_x = 1.0f; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.left_x == 0 && out.buttons == 0);
    in.left_x = 0; in.buttons = FGO_PAD_B; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.buttons == 0);
    in.buttons = 0; fgo_overlay_pad(o, t += 16666667u, &in, &out);
    in.left_x = 0.7f; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(out.left_x == 0.7f);
    fgo_overlay_destroy(o);
    /* a binding that uses START / LT switches the overlay's shortcut off */
    b.action_pad[FGO_ACTION_CAMERA] |= FGO_PAD_START | FGO_PAD_LEFT_TRIGGER;
    o = make(&b, NULL);
    in = (fgo_gamepad_state){1, FGO_PAD_START, 0, 0, 1.0f, 0, 1.0f, 0};
    unsigned before = touch_count;
    fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(!fgo_overlay_menu_open(o) && same_pad(&in, &out));
    in.buttons = FGO_PAD_A; fgo_overlay_pad(o, t += 16666667u, &in, &out); CHECK(same_pad(&in, &out) && touch_count == before);
    fgo_overlay_destroy(o);
    return 0;
}

/* "Return to main menu" (PC Rebirth): offered only when the host says the game can end its session, two activations, the
   menu closes and the host is asked once; otherwise an information row */
static int can_return_answer, return_calls;
static int on_can_return(void *u) { (void)u; return can_return_answer; }
static void on_return(void *u) { (void)u; ++return_calls; }
static void okey(fgo_overlay *o, uint32_t code) { fgo_host_input_event e = {FGO_HOST_KEY_DOWN, code}, u = {FGO_HOST_KEY_UP, code}; fgo_overlay_key(o, &e); fgo_overlay_key(o, &u); }
static int find_item(fgo_overlay *o, const char *label) {
    char text[512];
    for (int i = 0; i < 24; ++i) { fgo_overlay_describe(o, text, sizeof text); if (strstr(text, label)) return 1; okey(o, FGO_KEY_DOWN); }
    return 0;
}
static void general(fgo_overlay *o) {   /* the menu keeps its last page: page until General */
    char text[512];
    for (int i = 0; i < 4; ++i) { fgo_overlay_describe(o, text, sizeof text); if (strstr(text, "page=General")) return; okey(o, FGO_KEY_PAGE_DOWN); }
}
static int returning(void) {
    fgo_game_bindings b; fgo_game_bindings_default(&b);
    fgo_overlay_desc d = {0};
    d.platform = "test"; d.build = "test"; d.bindings = &b; fgo_settings_default(&d.initial);
    d.host.touch = on_touch; d.host.apply = on_apply; d.host.release_game_input = on_release;
    d.host.can_return_to_menu = on_can_return; d.host.return_to_menu = on_return;
    fgo_overlay *o = fgo_overlay_create(&d); CHECK(o);
    char text[512];
    can_return_answer = 0;
    fgo_overlay_open_menu(o); general(o);
    fgo_overlay_describe(o, text, sizeof text); CHECK(strstr(text, "page=General"));
    CHECK(!find_item(o, "item=\"Return to main menu\""));          /* not offered: an information row instead */
    okey(o, FGO_KEY_ESCAPE); CHECK(!fgo_overlay_menu_open(o));
    can_return_answer = 1;
    fgo_overlay_open_menu(o); general(o);
    CHECK(find_item(o, "item=\"Return to main menu\""));
    okey(o, FGO_KEY_ENTER); CHECK(return_calls == 0 && fgo_overlay_menu_open(o));   /* the first activation only arms it */
    fgo_overlay_describe(o, text, sizeof text); CHECK(strstr(text, "Return to the main menu now?"));
    okey(o, FGO_KEY_ENTER); CHECK(return_calls == 1 && !fgo_overlay_menu_open(o));
    fgo_overlay_open_menu(o); general(o);
    CHECK(find_item(o, "item=\"Return to main menu\""));             /* opening the menu again starts unarmed */
    okey(o, FGO_KEY_ENTER); okey(o, FGO_KEY_ESCAPE); CHECK(return_calls == 1);
    fgo_overlay_destroy(o);
    return 0;
}
/* PC Rebirth V0.2.6: the menu as data for the game's own option window (overlay.h fgo_overlay_menu_view) */
static unsigned ui_events[16];
static void on_ui(void *u, uint32_t e) { (void)u; if (e < 16) ++ui_events[e]; }
static int menu_view(void) {
    fgo_game_bindings b; fgo_game_bindings_default(&b);
    fgo_overlay_desc d = {0};
    d.platform = "test"; d.build = "test"; d.bindings = &b; fgo_settings_default(&d.initial);
    d.host.touch = on_touch; d.host.apply = on_apply; d.host.release_game_input = on_release; d.host.ui_event = on_ui;
    d.host.can_return_to_menu = on_can_return; d.host.return_to_menu = on_return; d.host.quit = NULL; d.upscalers_available = 1;
    fgo_overlay *o = fgo_overlay_create(&d); CHECK(o);
    fgo_overlay_menu_view v;
    fgo_overlay_get_menu_view(o, &v); CHECK(!v.open);                                   /* closed: an empty view */
    fgo_overlay_set_menu_external(o, 1); CHECK(fgo_overlay_menu_external(o));
    fgo_overlay_open_menu(o); CHECK(ui_events[FGO_UI_EVENT_OPEN] == 1);
    fgo_overlay_get_menu_view(o, &v);
    CHECK(v.open && v.tabs == 5 && v.tab == 0 && !strcmp(v.tab_name[0], "Graphics") && v.rows == 8 && v.focus == 0);
    CHECK(!strcmp(v.row[0].label, "Preset") && v.row[0].kind == FGO_MENU_ROW_CHOICE && v.row[0].focused);
    CHECK(v.buttons == 3 && !strcmp(v.button[0], "Confirm") && !strcmp(v.button[2], "Reset to Default"));   /* the original art's words */
    CHECK(v.help[0] && v.hints[0] && !v.confirm);
    /* V0.3 Graphics page: Upscaling (Off / AMD FSR 1); choosing FSR 1 adds its sharpening row. V0.3.2: the temporal choices
       apply live on Vulkan; FSR 1 (the presentation scaler) is restart class */
    {int up = -1; for (int i = 0; i < v.rows; ++i) if (!strcmp(v.row[i].label, "Upscaling")) up = i;
     CHECK(up >= 0 && v.row[up].kind == FGO_MENU_ROW_CHOICE && v.row[up].apply == FGO_APPLY_NOW && strstr(v.row[up].value, "Off"));
     const int rows = v.rows; fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up, 1); fgo_overlay_get_menu_view(o, &v);
     CHECK(!strcmp(v.row[up].value, "AMD FSR 1 (whole frame)") && v.rows == rows + 1 && strstr(v.row[up + 1].label, "sharpening") && strstr(v.row[up + 1].value, "0.2 stops"));
     CHECK(v.row[up].apply == FGO_APPLY_RESTART);
     /* V0.3.1: no renderer published a temporal upscaler: FSR 1 is the last choice */
     fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up, 1); fgo_overlay_get_menu_view(o, &v); CHECK(strstr(v.row[up].value, "Off") && v.rows == rows); /* wraps: two choices */
     /* a renderer that offers FSR 2 and DLSS: both are choices; a temporal one adds quality, 3D resolution (and FSR 2 sharpening) */
     {fgo_temporal_status ts = {0}; ts.available = 2 | 4; fgo_temporal_publish(&ts);}
     fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 1, 0); fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 0, 0); fgo_overlay_get_menu_view(o, &v);
     fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up, 1); fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up, 1); fgo_overlay_get_menu_view(o, &v);
     CHECK(!strcmp(v.row[up].value, "AMD FSR 2.2.1 (temporal)") && v.rows == rows + 3 && strstr(v.row[up + 1].label, "quality") &&
           strstr(v.row[up + 1].value, "Quality (1/1.5)") && strstr(v.row[up + 2].label, "3D resolution") && strstr(v.row[up + 2].value, "1280x720 -> 1920x1080") &&
           strstr(v.row[up + 3].label, "FSR 2 sharpening"));
     fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up + 1, 2); fgo_overlay_get_menu_view(o, &v);   /* Quality -> Performance */
     CHECK(strstr(v.row[up + 1].value, "Performance (1/2)") && strstr(v.row[up + 2].value, "960x540 -> 1920x1080"));
     fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up, 1); fgo_overlay_get_menu_view(o, &v);
     CHECK(!strcmp(v.row[up].value, "NVIDIA DLSS Super Resolution") && v.rows == rows + 2);           /* no FSR 2 sharpening row */
     CHECK(v.row[up].apply == FGO_APPLY_NOW && v.row[up + 1].apply == FGO_APPLY_NOW);
     fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up + 1, -3); fgo_overlay_get_menu_view(o, &v);   /* Performance -> native: DLSS calls it DLAA */
     CHECK(strstr(v.row[up + 1].value, "DLAA (native 3D resolution)") && strstr(v.row[up + 2].value, "1920x1080 -> 1920x1080 (native)"));
     fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up + 1, 2); fgo_overlay_get_menu_view(o, &v);
     for (int k = 0; k < 3; ++k) fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, up, -1);
     fgo_overlay_get_menu_view(o, &v); CHECK(strstr(v.row[up].value, "Off") && v.rows == rows);
     {fgo_temporal_status ts = {0}; fgo_temporal_publish(&ts);}
     fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, 0, 0); fgo_overlay_get_menu_view(o, &v);}
    /* the Advanced page: live rows are information */
    fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 2, 0); fgo_overlay_get_menu_view(o, &v);
    CHECK(!strcmp(v.tab_name[2], "Advanced") && v.row[0].kind == FGO_MENU_ROW_INFO && !strcmp(v.row[0].label, "Renderer") && v.focus > 0);
    fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 0, 0); fgo_overlay_get_menu_view(o, &v);
    /* a move reports one cue; a move at a held direction that changes nothing reports none */
    const unsigned moves = ui_events[FGO_UI_EVENT_MOVE]; okey(o, FGO_KEY_DOWN); CHECK(ui_events[FGO_UI_EVENT_MOVE] == moves + 1);
    fgo_overlay_get_menu_view(o, &v); CHECK(v.focus == 1 && v.row[1].focused && !v.row[0].focused);
    /* pointer actions: a row's + changes it live (one change cue), a tab, the close button reverts unsaved values */
    const unsigned changes = ui_events[FGO_UI_EVENT_CHANGE]; char before[160]; snprintf(before, sizeof before, "%s", v.row[1].value);
    fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, 1, 1); fgo_overlay_get_menu_view(o, &v);
    CHECK(strcmp(before, v.row[1].value) && ui_events[FGO_UI_EVENT_CHANGE] == changes + 1);
    fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 4, 0); fgo_overlay_get_menu_view(o, &v); CHECK(v.tab == 4 && !strcmp(v.tab_name[4], "General"));
    int volume = -1; for (int i = 0; i < v.rows; ++i) if (!strcmp(v.row[i].label, "Volume")) volume = i;
    CHECK(volume >= 0 && v.row[volume].kind == FGO_MENU_ROW_RANGE && v.row[volume].last && !v.row[volume].first);   /* 100 %: + is at its end */
    const unsigned at_end = ui_events[FGO_UI_EVENT_CHANGE]; fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, volume, 1); CHECK(ui_events[FGO_UI_EVENT_CHANGE] == at_end);
    /* Return to main menu as a confirmation: asked once, No withdraws it, Yes asks the host and closes */
    can_return_answer = 1; return_calls = 0; fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 2, 0); fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 4, 0);
    fgo_overlay_get_menu_view(o, &v); int ret = -1; for (int i = 0; i < v.rows; ++i) if (v.row[i].kind == FGO_MENU_ROW_ACTION) ret = i;
    CHECK(ret >= 0); fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, ret, 1); fgo_overlay_get_menu_view(o, &v);
    CHECK(v.confirm == 2 && v.confirm_title[0] && return_calls == 0);
    fgo_overlay_menu_action(o, FGO_MENU_ACT_CONFIRM_NO, 0, 0); fgo_overlay_get_menu_view(o, &v); CHECK(!v.confirm && fgo_overlay_menu_open(o));
    fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, ret, 1); fgo_overlay_menu_action(o, FGO_MENU_ACT_CONFIRM_YES, 0, 0);
    CHECK(return_calls == 1 && !fgo_overlay_menu_open(o) && ui_events[FGO_UI_EVENT_CLOSE] >= 1);
    /* Escape withdraws a pending question without closing; a second Escape closes */
    fgo_overlay_open_menu(o); fgo_overlay_menu_action(o, FGO_MENU_ACT_TAB, 4, 0); fgo_overlay_get_menu_view(o, &v);
    for (int i = 0; i < v.rows; ++i) if (v.row[i].kind == FGO_MENU_ROW_ACTION) ret = i;
    fgo_overlay_menu_action(o, FGO_MENU_ACT_ROW, ret, 1); okey(o, FGO_KEY_ESCAPE); fgo_overlay_get_menu_view(o, &v);
    CHECK(fgo_overlay_menu_open(o) && !v.confirm && return_calls == 1); okey(o, FGO_KEY_ESCAPE); CHECK(!fgo_overlay_menu_open(o));
    /* drawn by the renderer, Confirm saves (no settings file: this session) and closes */
    fgo_overlay_open_menu(o); fgo_overlay_menu_action(o, FGO_MENU_ACT_BUTTON, FGO_MENU_BUTTON_APPLY, 0); CHECK(!fgo_overlay_menu_open(o));
    /* without layers (OpenGL) nothing is composited, the menu still opens */
    fgo_overlay_set_layers_available(o, 0); fgo_overlay_open_menu(o); CHECK(fgo_overlay_menu_open(o));
    fgo_overlay_stats st = {0}; st.now_ns = 1; st.render_w = 1920; st.render_h = 1080; fgo_overlay_frame fr; fgo_overlay_present(o, &st, NULL, &fr); CHECK(fr.count == 0);
    fgo_overlay_close_menu(o); CHECK(!fgo_overlay_menu_open(o));
    fgo_overlay_destroy(o);
    return 0;
}
int main(int argc, char **argv) {
    snprintf(dir, sizeof dir, "%s", argc > 1 ? argv[1] : ".");
    fgo_host_mkdir(dir);
    if (canvas() || ini() || settings() || routing() || returning() || menu_view()) return 1;
    printf("ingame overlay contract: %u checks passed\n", checks);
    return 0;
}
