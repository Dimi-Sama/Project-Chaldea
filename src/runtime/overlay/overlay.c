#include "overlay.h"
#include "../drs/drs_controller.h"
#include "ui_canvas.h"
#include "graphics.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================ menu model */
enum { IT_CHOICE, IT_TEXT_CHOICE, IT_RANGE, IT_PRESET, IT_INFO, IT_ACTION };
enum { TAB_GRAPHICS, TAB_DISPLAY, TAB_ADVANCED, TAB_CONTROLS, TAB_GENERAL, TAB_COUNT };
enum { MAX_ITEMS = 24, BTN_APPLY = 0, BTN_CANCEL, BTN_DEFAULTS, BTN_COUNT };
typedef struct {
    int kind; const char *label; size_t offset;
    const uint32_t *values; const char *const *names; const char *const *texts; uint32_t count; /* choices */
    uint32_t lo, hi, step; const char *unit;                                                  /* ranges */
    char info[96];                                                                             /* IT_INFO */
    int live;                                                                                  /* IT_INFO: a live value (LIVE_*) */
} item;
enum { LIVE_NONE = 0, LIVE_RENDERER, LIVE_OUTPUT, LIVE_FRAME, LIVE_3D, LIVE_SCALE, LIVE_UPSCALER, LIVE_UPSCALE_SIZE, LIVE_DISPLAY, LIVE_GPU };
#define F(m) offsetof(fgo_settings, m)
static const uint32_t v01[] = {0, 1}, v012[] = {0, 1, 2}, v0123[] = {0, 1, 2, 3}, v0_5[] = {0, 1, 2, 3, 4, 5};
static const uint32_t v_fps[] = {60, 90, 120, 144, 180}, v_shadow[] = {0, 1024, 2048, 4096};
static const char *const n_onoff[] = {"Off", "On"};
static const char *const n_scale[] = {"Original (game decides)", "Native (locked 1.0)", "Dynamic Quality", "Dynamic Balanced",
                                     "Dynamic Performance", "Custom"};
static const char *const n_fps[] = {"60 (original)", "90 (experimental)", "120 (experimental)", "144 (experimental)", "180 (experimental)"};
static const char *const n_taa[] = {"Off", "On (the game's TAA)"};
static const char *const n_shadow[] = {"Game default", "1024", "2048", "4096"};
static const char *const n_overlay[] = {"Off", "Compact", "Advanced"};
static const char *const n_corner[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
static const char *const n_display[] = {"Original placement", "Window", "Full screen"};
static const char *const t_mode[] = {"", "hdtv720", "wxga3", "hdtv1080", "wqhd", "uhd", "auto"};
static const uint32_t mode_w[] = {0, 1280, 1600, 1920, 2560, 3840, 0}, mode_h[] = {0, 720, 900, 1080, 1440, 2160, 0};
static const char *const n_mode[] = {"Default (automatic)", "1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160", "Automatic"};
static const char *const t_lang[] = {"ja", "en"};
static const char *const n_lang[] = {"Japanese", "English (installed pack)"};
static const char *const tab_names[TAB_COUNT] = {"Graphics", "Display", "Advanced", "Controls", "General"};
static const char *const n_upscaler[] = {"Off", "AMD FSR 1 (whole frame)", "AMD FSR 2.2.1 (temporal)", "NVIDIA DLSS Super Resolution", "AMD FSR (SDK 2.4: FSR 4.1 / 3.1)"};
static const char *const n_upscaler_missing[] = {"Off", "AMD FSR 1 (whole frame)", "AMD FSR 2 (not in this build)", "NVIDIA DLSS (not available here: see Advanced)", "AMD FSR 4.1 / 3.1 (choose it in the launcher)"};
/* the temporal upscalers' quality presets: the SDKs' published per-axis ratios (FSR 2 and DLSS use the same ones) */
static const char *const n_upscale_quality[] = {"Follow the 3D render scale", "Native (anti-aliasing only)", "Quality (1/1.5)", "Balanced (1/1.7)",
                                                "Performance (1/2)", "Ultra Performance (1/3)"};
/* DLSS names its native-resolution mode DLAA: the same preset row, NVIDIA's own name (the SDK's DLAA quality value) */
static const char *const n_upscale_quality_dlss[] = {"Follow the 3D render scale", "DLAA (native 3D resolution)", "Quality (1/1.5)", "Balanced (SDK size)",
                                                     "Performance (1/2)", "Ultra Performance (1/3)"};
static const float upscale_ratio[] = {0.0f, 1.0f, 1.0f / 1.5f, 1.0f / 1.7f, 0.5f, 1.0f / 3.0f};
static const char *const n_vsync[] = {"Off", "On"};
static const char *const button_names[BTN_COUNT] = {"Apply", "Cancel", "Defaults"};

typedef struct { const char *name; uint32_t target_fps, taa, scale_native, shadow, bloom, dof, blur; } preset;
static const preset presets[] = {
    {"Balanced", 60, 0, 0, 0, 1, 1, 1}, {"Quality (TAA)", 60, 1, 0, 0, 1, 1, 1},
    {"Performance", 60, 0, 0, 1024, 1, 1, 1}, {"Native 3D", 60, 0, 1, 0, 1, 1, 1}};
enum { PRESET_COUNT = sizeof presets / sizeof *presets };

/* ================================================================ state */
enum { PERF_RING = 256 };
struct fgo_overlay {
    fgo_overlay_desc desc; char ini[1024], cfg[1024], platform[64], build[64], notice[200], quit_label[64], session_note[160];
    fgo_settings boot, saved, edit;
    fgo_game_bindings bindings;
    int menu_key, fps_key; /* 0 = off (bound by the game) */
    uint32_t start_bound, back_bound, lt_bound;
    /* menu */
    int open, tab, row, menu_scroll, button; item items[MAX_ITEMS]; int item_count; uint32_t last_overlay_mode;
    uint32_t up_values[5]; const char *up_names[5]; /* the Upscaling row's choices on this device (build_page) */
    char mode_text[7][64]; const char *mode_names[7]; /* the Output resolution row's names, against this display (build_page) */
    char status[200]; uint64_t status_until, now;
    int nav_dir; uint64_t nav_next; uint32_t prev_buttons; float prev_lx, prev_ly;
    int pending_close; /* the menu opened from the pad: ignore the START release */
    int quit_armed;    /* "Quit to launcher" was activated once: the next activation quits */
    int return_armed;  /* "Return to main menu" was activated once: the next activation asks the host */
    /* touch pointer */
    int toggle_mode, touch_down, real_down; float tx, ty; uint64_t pad_ns; uint32_t pad_prev;
    uint32_t suppress; /* buttons the overlay used: held back from the game until released (no stray press after closing) */
    /* statistics */
    uint64_t ring_t[PERF_RING]; float ring_work[PERF_RING]; uint32_t ring_head, ring_count;
    uint64_t rate_t, rate_sim, rate_render, rate_shown, text_t; double fps_shown, fps_render, fps_sim;
    float p50, p95, p99, avg, work_p50, gpu_ms;
    char lines[12][128]; int line_count; uint64_t first_present_ns, presents_seen;
    /* layers */
    uint32_t view_w, view_h; float k; fgo_ui_font font;
    uint32_t *menu_px, menu_w, menu_h, menu_cap; uint64_t menu_version; int menu_dirty;
    uint32_t *stat_px, stat_w, stat_h, stat_cap; uint64_t stat_version; char stat_key[1600];
    uint32_t *cursor_px, cursor_w; uint64_t cursor_version; int cursor_state;
    uint32_t *toast_px, toast_w, toast_h, toast_cap; uint64_t toast_version; int toast_dirty; char toast_text[200]; uint64_t toast_until;
    int32_t menu_x, menu_y;
    int external;   /* a renderer draws the menu (fgo_overlay_set_menu_external) */
    int no_layers;  /* the backend composites no layers (fgo_overlay_set_layers_available) */
    int pad_input;  /* the last menu input came from a gamepad */
    fgo_overlay_stats last_s; fgo_overlay_target last_t; int have_t; char renderer[64];   /* the Advanced page's live values */
    fgo_overlay_counters counters;
};
static void ui(const fgo_overlay *o, uint32_t event) { if (o->desc.host.ui_event) o->desc.host.ui_event(o->desc.host.user, event); }

/* ================================================================ helpers */
static uint32_t *u32f(fgo_settings *s, size_t off) { return (uint32_t *)((char *)s + off); }
static const uint32_t *cu32f(const fgo_settings *s, size_t off) { return (const uint32_t *)((const char *)s + off); }
static void set_status(fgo_overlay *o, const char *text) { snprintf(o->status, sizeof o->status, "%s", text); o->status_until = o->now + 6000000000ull; o->menu_dirty = 1; }
static int key_bound(const fgo_game_bindings *b, uint32_t code) {
    for (int i = 0; i < FGO_MOVE_COUNT; ++i) for (int k = 0; k < FGO_GAME_BINDING_KEYS; ++k) if (b->move_keys[i][k] == code) return 1;
    for (int i = 0; i < FGO_ACTION_COUNT; ++i) for (int k = 0; k < FGO_GAME_BINDING_KEYS; ++k) if (b->action_keys[i][k] == code) return 1;
    return 0;
}
static uint32_t pad_bound(const fgo_game_bindings *b, uint32_t button) {
    uint32_t any = 0; for (int i = 0; i < FGO_ACTION_COUNT; ++i) any |= b->action_pad[i];
    if (b->pad_dpad_moves) any |= FGO_PAD_DPAD_UP | FGO_PAD_DPAD_DOWN | FGO_PAD_DPAD_LEFT | FGO_PAD_DPAD_RIGHT;
    return any & button;
}
static const char *pad_label(uint32_t bit) {
    switch (bit) {
    case FGO_PAD_A: return "A"; case FGO_PAD_B: return "B"; case FGO_PAD_X: return "X"; case FGO_PAD_Y: return "Y";
    case FGO_PAD_BACK: return "Back"; case FGO_PAD_GUIDE: return "Guide"; case FGO_PAD_START: return "Start";
    case FGO_PAD_LEFT_STICK: return "L3"; case FGO_PAD_RIGHT_STICK: return "R3"; case FGO_PAD_LEFT_SHOULDER: return "LB";
    case FGO_PAD_RIGHT_SHOULDER: return "RB"; case FGO_PAD_DPAD_UP: return "Up"; case FGO_PAD_DPAD_DOWN: return "Down";
    case FGO_PAD_DPAD_LEFT: return "Left"; case FGO_PAD_DPAD_RIGHT: return "Right"; case FGO_PAD_LEFT_TRIGGER: return "LT";
    case FGO_PAD_RIGHT_TRIGGER: return "RT"; default: return "?";
    }
}
static void describe_binding(const fgo_game_bindings *b, int action, char *out, size_t n) {
    size_t at = 0; out[0] = 0;
    for (int k = 0; k < FGO_GAME_BINDING_KEYS; ++k) { const char *name = fgo_game_key_name(b->action_keys[action][k]);
        if (name) at += (size_t)snprintf(out + at, at < n ? n - at : 0, "%s%s", at ? " " : "", name); }
    if (at < n) at += (size_t)snprintf(out + at, n - at, "  /  ");
    int first = 1;
    for (uint32_t bit = 1; bit && bit <= FGO_PAD_RIGHT_TRIGGER; bit <<= 1) if (b->action_pad[action] & bit) {
        if (at < n) at += (size_t)snprintf(out + at, n - at, "%s%s", first ? "" : " ", pad_label(bit)); first = 0; }
    if (first && at < n) snprintf(out + at, n - at, "-");
}

/* ================================================================ pages */
static item *add(fgo_overlay *o, int kind, const char *label, size_t off) {
    if (o->item_count >= MAX_ITEMS) return NULL;
    item *it = &o->items[o->item_count++]; memset(it, 0, sizeof *it); it->kind = kind; it->label = label; it->offset = off; return it;
}
static void choice(fgo_overlay *o, const char *label, size_t off, const uint32_t *values, const char *const *names, uint32_t count) {
    item *it = add(o, IT_CHOICE, label, off); if (it) { it->values = values; it->names = names; it->count = count; }
}
static void range(fgo_overlay *o, const char *label, size_t off, uint32_t lo, uint32_t hi, uint32_t step, const char *unit) {
    item *it = add(o, IT_RANGE, label, off); if (it) { it->lo = lo; it->hi = hi; it->step = step; it->unit = unit; }
}
static void info(fgo_overlay *o, const char *label, const char *text) { item *it = add(o, IT_INFO, label, 0); if (it) snprintf(it->info, sizeof it->info, "%s", text); }
static void follow_row(fgo_overlay *o);
static void build_page(fgo_overlay *o) {
    o->item_count = 0;
    switch (o->tab) {
    case TAB_GRAPHICS:
        add(o, IT_PRESET, "Preset", 0);
        choice(o, "3D render scale", F(render_scale_native), v0_5, n_scale, 6);
        if (o->edit.render_scale_native == 5) {
            range(o, "  Custom: target FPS (0 = frame target)", F(drs_target_fps), 0, 180, 6, "");
            range(o, "  Custom: minimum 3D scale", F(drs_min_pct), 50, 100, 5, " %");
            range(o, "  Custom: maximum 3D scale", F(drs_max_pct), 50, 100, 5, " %");
        }
        if (o->desc.upscalers_available) {
            /* only what this renderer and device can run is offered; a saved choice that cannot run here stays visible as such */
            fgo_temporal_status ts; fgo_temporal_latest(&ts);
            uint32_t n = 0;
            for (uint32_t k = 0; k < 5; ++k) {
                const int have = k < 2 || (ts.available >> (k - 1) & 1);
                if (!have && o->edit.upscaler != k && o->boot.upscaler != k) continue;
                o->up_values[n] = k; o->up_names[n++] = have ? n_upscaler[k] : n_upscaler_missing[k];
            }
            choice(o, "Upscaling", F(upscaler), o->up_values, o->up_names, n);
            if (o->edit.upscaler == FGO_UPSCALER_FSR1) range(o, "  FSR 1 sharpening", F(fsr_sharpness), 0, 20, 1, "");
            if (o->edit.upscaler >= FGO_UPSCALER_FSR2) {
                choice(o, "  Upscaling quality", F(upscaler_quality), v0_5, o->edit.upscaler == FGO_UPSCALER_DLSS ? n_upscale_quality_dlss : n_upscale_quality, 6);
                { item *it = add(o, IT_INFO, "  3D resolution", 0); if (it) it->live = LIVE_UPSCALE_SIZE; }
                if (o->edit.upscaler == FGO_UPSCALER_FSR2 || o->edit.upscaler == FGO_UPSCALER_FSR_SDK) range(o, o->edit.upscaler == FGO_UPSCALER_FSR2 ? "  FSR 2 sharpening" : "  FSR sharpening", F(upscaler_sharpness), 0, 10, 1, "");
            }
        } else info(o, "Upscaling", "Needs the Vulkan renderer");
        choice(o, "TAA", F(taa_native), v01, n_taa, 2);
        choice(o, "Shadow resolution", F(shadow_resolution), v_shadow, n_shadow, 4);
        choice(o, "Bloom", F(bloom), v01, n_onoff, 2);
        choice(o, "Depth of field", F(depth_of_field), v01, n_onoff, 2);
        choice(o, "Motion blur", F(motion_blur), v01, n_onoff, 2);
        break;
    case TAB_DISPLAY: {
        choice(o, "Window", F(display_mode), v012, n_display, 3);
        /* V0.3.2: the output resolution is the game's own frame (3D targets, HUD and UI): the game's 16:9 modes and 3840x2160.
           Against the display the renderer reports: a size above it is rendered at full size and shown downsampled
           (supersampling), never called a display mode; a size equal to it is the display's own */
        const fgo_overlay_target *t = o->have_t ? &o->last_t : NULL;
        for (int k = 0; k < 7; ++k) {
            const char *tag = "";
            if (t && t->display_width && mode_w[k]) tag = mode_w[k] > t->display_width || mode_h[k] > t->display_height ? " (> display)" :
                                                         mode_w[k] == t->display_width && mode_h[k] == t->display_height ? " (display)" : "";
            snprintf(o->mode_text[k], sizeof o->mode_text[k], "%s%s", n_mode[k], tag); o->mode_names[k] = o->mode_text[k]; }
        { item *it = add(o, IT_TEXT_CHOICE, "Output resolution", F(render_mode)); if (it) { it->texts = t_mode; it->names = o->mode_names; it->count = 7; } }
        { item *it = add(o, IT_INFO, "This display", 0); if (it) it->live = LIVE_DISPLAY; }
        choice(o, "Frame-rate target", F(target_fps), v_fps, n_fps, 5);
        choice(o, "VSync", F(vsync), v01, n_vsync, 2);
        break; }
    case TAB_ADVANCED: {
        static const struct { const char *label; int live; } lv[] = {{"Renderer", LIVE_RENDERER}, {"Window", LIVE_OUTPUT}, {"Output (game frame)", LIVE_FRAME},
            {"3D resolution", LIVE_3D}, {"3D scale", LIVE_SCALE}, {"Upscaling now", LIVE_UPSCALER}, {"GPU frame time", LIVE_GPU}};
        for (unsigned i = 0; i < sizeof lv / sizeof *lv; ++i) { item *it = add(o, IT_INFO, lv[i].label, 0); if (it) it->live = lv[i].live; }
        choice(o, "FPS counter", F(fps_overlay), v012, n_overlay, 3);
        choice(o, "Counter position", F(overlay_corner), v0123, n_corner, 4);
        choice(o, "Advanced telemetry", F(telemetry), v01, n_onoff, 2);
        range(o, "Menu and overlay size", F(ui_scale_pct), 75, 200, 25, "%");
        range(o, "Safe area", F(safe_area_pct), 0, 10, 1, "%");
        break; }
    case TAB_CONTROLS: {
        static const char *const names[FGO_ACTION_COUNT] = {"Attack", "Dash", "Target", "Noble Phantasm", "Camera"};
        static char text[FGO_ACTION_COUNT][96];
        for (int a = 0; a < FGO_ACTION_COUNT; ++a) { describe_binding(&o->bindings, a, text[a], sizeof text[a]); info(o, names[a], text[a]); }
        info(o, "Move", o->bindings.pad_move_stick ? "WASD / arrows  /  right stick, d-pad" : "WASD / arrows  /  left stick, d-pad");
        choice(o, "Virtual touch pointer", F(touch_enabled), v01, n_onoff, 2);
        choice(o, o->lt_bound ? "Hold LT (bound by the game)" : "Hold LT: pointer", F(touch_hold_lt), v01, n_onoff, 2);
        choice(o, o->back_bound ? "Back (bound by the game)" : "Back: pointer mode", F(touch_toggle_back), v01, n_onoff, 2);
        range(o, "Pointer speed", F(touch_speed), 1, 10, 1, "");
        range(o, "Pointer dead zone", F(touch_deadzone_pct), 5, 40, 5, "%");
        choice(o, o->start_bound ? "Start (bound by the game)" : "Start opens this menu", F(menu_on_start), v01, n_onoff, 2);
        break; }
    case TAB_GENERAL: {
        item *it = add(o, IT_TEXT_CHOICE, "Language", F(language)); if (it) { it->texts = t_lang; it->names = n_lang; it->count = 2; }
        range(o, "Volume", F(volume), 0, 100, 5, "%");
        choice(o, "Sound", F(sound), v01, n_onoff, 2);
        info(o, "Platform", o->platform);
        info(o, "Build", o->build);
        info(o, "Settings file", o->ini[0] ? o->ini : "(not saved: no settings file)");
        info(o, "Menu keys", o->menu_key ? "F1 / Start: menu   F2: FPS counter" : "Start: menu");
        if (o->desc.host.return_to_menu) {
            if (o->desc.host.can_return_to_menu && o->desc.host.can_return_to_menu(o->desc.host.user)) {
                item *r = add(o, IT_ACTION, o->return_armed ? "Return to the main menu now?" : "Return to main menu", 1);
                if (r) snprintf(r->info, sizeof r->info, "%s", o->return_armed ? "activate again" : "activate twice"); }
            else info(o, "Main menu", "Return to it from a screen with the game's End Game button (Terminal, map); not during a battle or a transition");
        } else if (o->session_note[0]) info(o, "Main menu", o->session_note);
        if (o->desc.host.quit) { item *q = add(o, IT_ACTION, o->quit_armed ? "Quit the game now?" : o->quit_label, 0); if (q) snprintf(q->info, sizeof q->info, "%s", o->quit_armed ? "activate again" : "activate twice"); }
        break; }
    }
    if (o->row > o->item_count) o->row = o->item_count;
    follow_row(o);
}
static int selectable(const fgo_overlay *o, int row) { return row == o->item_count || (row >= 0 && row < o->item_count && o->items[row].kind != IT_INFO); }
static void move_row(fgo_overlay *o, int dir) {
    int r = o->row;
    for (int n = 0; n <= o->item_count; ++n) { r = (r + dir + o->item_count + 1) % (o->item_count + 1); if (selectable(o, r)) break; }
    if (r != o->row) ui(o, FGO_UI_EVENT_MOVE);
    o->row = r; follow_row(o); o->menu_dirty = 1;
}
static void first_row(fgo_overlay *o) { o->row = 0; while (o->row < o->item_count && !selectable(o, o->row)) ++o->row; follow_row(o); o->menu_dirty = 1; }
static int choice_index(const item *it, const fgo_settings *s) {
    if (it->kind == IT_TEXT_CHOICE) { const char *v = (const char *)s + it->offset;
        for (uint32_t i = 0; i < it->count; ++i) if (!strcmp(v, it->texts[i]) || (!*v && it->texts == t_lang && !strcmp(it->texts[i], "ja"))) return (int)i;
        return 0; }
    for (uint32_t i = 0; i < it->count; ++i) if (*cu32f(s, it->offset) == it->values[i]) return (int)i;
    return 0;
}
static int preset_index(const fgo_settings *s) {
    for (int i = 0; i < PRESET_COUNT; ++i) { const preset *p = &presets[i];
        if (s->target_fps == p->target_fps && s->taa_native == p->taa && s->render_scale_native == p->scale_native && s->shadow_resolution == p->shadow &&
            s->bloom == p->bloom && s->depth_of_field == p->dof && s->motion_blur == p->blur) return i; }
    return -1;
}
static void live_text(const fgo_overlay *o, int live, char *out, size_t n);
static void value_text(const fgo_overlay *o, const item *it, char *out, size_t n) {
    switch (it->kind) {
    case IT_CHOICE: case IT_TEXT_CHOICE: snprintf(out, n, "%s", it->names[choice_index(it, &o->edit)]); break;
    case IT_RANGE:
        if (it->offset == F(upscaler_sharpness)) { const uint32_t x = *cu32f(&o->edit, it->offset); snprintf(out, n, x ? "0.%u" : "off", x); if (x == 10) snprintf(out, n, "1.0"); break; }
        if (it->offset == F(fsr_sharpness)) { const uint32_t x = *cu32f(&o->edit, it->offset); snprintf(out, n, "%u.%u stops%s", x / 10, x % 10, x ? "" : " (sharpest)"); break; }
        snprintf(out, n, "%u%s", *cu32f(&o->edit, it->offset), it->unit); break;
    case IT_INFO: if (it->live) { live_text(o, it->live, out, n); break; } snprintf(out, n, "%s", it->info); break;
    case IT_PRESET: { int p = preset_index(&o->edit); snprintf(out, n, "%s", p < 0 ? "Custom" : presets[p].name); break; }
    default: snprintf(out, n, "%s", it->info); break;
    }
}
/* the Advanced page's live values: what the renderer reported for its last present (never a guess) */
static void live_text(const fgo_overlay *o, int live, char *out, size_t n) {
    const fgo_overlay_stats *s = &o->last_s; const fgo_overlay_target *t = o->have_t ? &o->last_t : NULL;
    const float scale = s->vp3d_w && s->internal_w ? (float)s->vp3d_w / (float)s->internal_w : s->drs_used;
    switch (live) {
    case LIVE_RENDERER: snprintf(out, n, "%s%s%s", t && t->api[0] ? t->api : o->renderer[0] ? o->renderer : "-", t && t->device[0] ? "  " : "", t && t->device[0] ? t->device : ""); break;
    case LIVE_OUTPUT: if (t && t->view_width) snprintf(out, n, "%ux%u", t->view_width, t->view_height); else snprintf(out, n, "-"); break;
    case LIVE_FRAME: if (s->render_w) snprintf(out, n, "%ux%u", s->render_w, s->render_h); else snprintf(out, n, "-"); break;
    case LIVE_GPU: /* the renderer's newest completed frame: first to last GPU timestamp (idle gaps included) */
        if (t && t->gpu_frame_ms > 0) snprintf(out, n, "%.2f ms", t->gpu_frame_ms); else snprintf(out, n, "-"); break;
    case LIVE_DISPLAY:
        if (t && t->display_width) { char hz[24] = ""; if (t->display_hz) snprintf(hz, sizeof hz, ", %u Hz", t->display_hz);
            snprintf(out, n, "%ux%u%s", t->display_width, t->display_height, hz); }
        else snprintf(out, n, "not reported by this window system"); break;
    case LIVE_3D:
        if (s->vp3d_w) snprintf(out, n, "%ux%u (measured)", s->vp3d_w, s->vp3d_h);
        else if (scale > 0 && s->internal_w) snprintf(out, n, "%ux%u (internal x scale)", (uint32_t)lroundf(s->internal_w * scale), (uint32_t)lroundf(s->internal_h * scale));
        else snprintf(out, n, "no 3D scene yet"); break;
    case LIVE_SCALE:
        if (scale > 0) snprintf(out, n, "%.3f  %s", scale, s->drs_mode >= 2 ? fgo_drs_mode_name(s->drs_mode) : s->drs_mode == 1 ? "native, locked" : "the game decides");
        else snprintf(out, n, "-"); break;
    case LIVE_UPSCALER: {
        fgo_temporal_status ts; fgo_temporal_latest(&ts);
        if (!o->desc.upscalers_available) snprintf(out, n, "none (OpenGL)");
        else if (o->boot.upscaler == FGO_UPSCALER_FSR1) snprintf(out, n, "AMD FSR 1 (presented frame)");
        else if (o->boot.upscaler == FGO_UPSCALER_DLSS && !(ts.available & 4u)) snprintf(out, n, "the game's TAA (DLSS: %s)", ts.dlss_reason[0] ? ts.dlss_reason : "needs an NVIDIA RTX GPU");
        else if (o->boot.upscaler >= FGO_UPSCALER_FSR2) {
            if (ts.state == 1 && ts.output_w) snprintf(out, n, "%s  %ux%u -> %ux%u  %.2f ms", ts.label, ts.render_w, ts.render_h, ts.output_w, ts.output_h, ts.gpu_ms);
            else if (ts.state == 1) snprintf(out, n, "%s (ready; no 3D scene yet)", ts.label);
            else if (ts.state == 2) snprintf(out, n, "the game's TAA (%s: %s)", ts.label, ts.reason[0] ? ts.reason : "unavailable");
            else snprintf(out, n, "the game's TAA (no 3D scene yet)");
        } else snprintf(out, n, "off");
        break; }
    case LIVE_UPSCALE_SIZE: {
        const uint32_t q = o->edit.upscaler_quality <= 5 ? o->edit.upscaler_quality : 0;
        const uint32_t fw = s->render_w ? s->render_w : 1920, fh = s->render_h ? s->render_h : 1080;
        /* the SDK's own size when the running backend is this choice (DLSS's optimal settings), else the published ratio */
        fgo_temporal_status ts; fgo_temporal_latest(&ts);
        const float r = ts.state == 1 && ts.kind == o->edit.upscaler && ts.quality == q && ts.optimal_scale > 0 ? ts.optimal_scale : upscale_ratio[q];
        if (!q) snprintf(out, n, "the 3D render scale setting decides (%ux%u frame)", fw, fh);
        else snprintf(out, n, "%ux%u -> %ux%u%s", (uint32_t)lroundf(fw * r), (uint32_t)lroundf(fh * r), fw, fh, q == 1 ? " (native)" : "");
        break; }
    default: out[0] = 0; break;
    }
}
/* V0.3.2: the temporal upscaler rows (upscaler, quality, sharpening) apply live on Vulkan (the renderer retires one backend and
   creates the next: fgo_temporal_request); FSR 1, the presentation scaler, is still chosen at start, so a change from or to it
   stays restart class */
static int upscaler_field(size_t off) { return off == F(upscaler) || off == F(upscaler_quality) || off == F(upscaler_sharpness); }
static uint32_t item_apply_class(const fgo_overlay *o, size_t off) {
    if (upscaler_field(off) && o->desc.upscalers_available && o->edit.upscaler != FGO_UPSCALER_FSR1 && o->boot.upscaler != FGO_UPSCALER_FSR1) return FGO_APPLY_NOW;
    return fgo_settings_apply_class(off);
}
static int item_changed_restart(const fgo_overlay *o, const item *it) {
    if (it->kind == IT_PRESET || it->kind == IT_INFO) return 0;
    if (item_apply_class(o, it->offset) != FGO_APPLY_RESTART) return 0;
    if (it->kind == IT_TEXT_CHOICE) return strcmp((const char *)&o->edit + it->offset, (const char *)&o->boot + it->offset) != 0;
    return *cu32f(&o->edit, it->offset) != *cu32f(&o->boot, it->offset);
}
/* live preview of the values that apply at once */
static void close_menu(fgo_overlay *o, int keep);
static void apply_live(fgo_overlay *o, uint32_t what) { if (o->desc.host.apply) o->desc.host.apply(o->desc.host.user, &o->edit, what); }
static void change(fgo_overlay *o, int dir) {
    if (o->row >= o->item_count) { o->button = (o->button + dir + BTN_COUNT) % BTN_COUNT; o->menu_dirty = 1; ui(o, FGO_UI_EVENT_MOVE); return; }
    item *it = &o->items[o->row];
    if (it->kind == IT_ACTION && it->offset == 1) { /* Return to main menu: two activations, then the menu closes */
        ui(o, FGO_UI_EVENT_CONFIRM);
        if (o->return_armed) { o->return_armed = 0; build_page(o); close_menu(o, 0);
            if (o->desc.host.return_to_menu) o->desc.host.return_to_menu(o->desc.host.user); return; }
        o->return_armed = 1; o->quit_armed = 0;
        set_status(o, "Activate again: the game's own End Game follows. It saves your progress and ends the session; the main menu comes back.");
        build_page(o); o->menu_dirty = 1; return; }
    if (it->kind == IT_ACTION) { /* two activations: the first only arms it */
        o->return_armed = 0; ui(o, FGO_UI_EVENT_CONFIRM);
        if (o->quit_armed) { o->quit_armed = 0; set_status(o, "Closing the game..."); if (o->desc.host.quit) o->desc.host.quit(o->desc.host.user); }
        else { o->quit_armed = 1; set_status(o, "Activate again to close the game. The game saves at its own save points (registration, summons, quest results)."); }
        build_page(o); o->menu_dirty = 1; return; }
    if (it->kind == IT_RANGE) { const uint32_t v = *cu32f(&o->edit, it->offset); /* at its bound: nothing changes, no cue */
        if ((dir < 0 && v <= it->lo) || (dir > 0 && v >= it->hi)) return; }
    if (it->kind != IT_INFO) ui(o, FGO_UI_EVENT_CHANGE);
    switch (it->kind) {
    case IT_CHOICE: { int i = (choice_index(it, &o->edit) + dir + (int)it->count) % (int)it->count; *u32f(&o->edit, it->offset) = it->values[i]; break; }
    case IT_TEXT_CHOICE: { int i = (choice_index(it, &o->edit) + dir + (int)it->count) % (int)it->count;
        snprintf((char *)&o->edit + it->offset, FGO_SETTINGS_TEXT, "%s", it->texts[i]); break; }
    case IT_RANGE: { uint32_t *v = u32f(&o->edit, it->offset); int64_t x = (int64_t)*v + dir * (int64_t)it->step;
        *v = (uint32_t)(x < (int64_t)it->lo ? it->lo : x > (int64_t)it->hi ? it->hi : x); break; }
    case IT_PRESET: { int p = preset_index(&o->edit); p = p < 0 ? (dir > 0 ? 0 : PRESET_COUNT - 1) : (p + dir + PRESET_COUNT) % PRESET_COUNT;
        const preset *q = &presets[p]; o->edit.target_fps = q->target_fps; o->edit.taa_native = q->taa; o->edit.render_scale_native = q->scale_native;
        o->edit.shadow_resolution = q->shadow; o->edit.bloom = q->bloom; o->edit.depth_of_field = q->dof; o->edit.motion_blur = q->blur;
        apply_live(o, FGO_APPLY_NOW); break; }
    default: return;
    }
    o->menu_dirty = 1;
    const size_t changed = it->offset; const int kind = it->kind;
    if (kind != IT_PRESET) { uint32_t c = item_apply_class(o, changed); if (c != FGO_APPLY_RESTART) apply_live(o, c); }
    if (kind == IT_CHOICE && (changed == F(render_scale_native) || changed == F(upscaler) || changed == F(upscaler_quality))) build_page(o); /* dependent rows follow the choice */
}
static void close_menu(fgo_overlay *o, int keep) {
    if (!keep) { /* unsaved values are discarded; previews are reverted */
        const int display = o->edit.display_mode != o->saved.display_mode;
        o->edit = o->saved; apply_live(o, display ? FGO_APPLY_DISPLAY : FGO_APPLY_NOW); }
    if (o->open) ui(o, FGO_UI_EVENT_CLOSE);
    o->open = 0; o->quit_armed = 0; o->return_armed = 0; o->menu_dirty = 1;
}
static void press_button(fgo_overlay *o, int b) {
    switch (b) {
    case BTN_APPLY: {
        /* the upscaler rows already applied live are not a restart */
        fgo_settings cmp = o->edit;
        if (item_apply_class(o, F(upscaler)) == FGO_APPLY_NOW) { cmp.upscaler = o->boot.upscaler; cmp.upscaler_quality = o->boot.upscaler_quality; cmp.upscaler_sharpness = o->boot.upscaler_sharpness; }
        const int restart = fgo_settings_restart_differs(&o->boot, &cmp);
        int r = o->ini[0] || o->cfg[0] ? fgo_settings_save(&o->saved, &o->edit, o->ini[0] ? o->ini : NULL, o->cfg[0] ? o->cfg : NULL) : 0;
        ui(o, r ? FGO_UI_EVENT_ERROR : FGO_UI_EVENT_CONFIRM);
        if (r) { ++o->counters.save_errors; set_status(o, "Could not save the settings file (the values stay for this session)."); }
        else { ++o->counters.saves; o->saved = o->edit;
            set_status(o, !o->ini[0] && !o->cfg[0] ? "Applied for this session (no settings file)." :
                          restart ? "Saved. Values marked RESTART take effect at the next start." : "Saved.");
            /* the game's option window closes once its choice is made: drawn by the renderer, Confirm saves and closes,
               unless a value waits for the next start (the window stays to say so) */
            if (o->external && !restart) close_menu(o, 1); }
        break; }
    case BTN_CANCEL: close_menu(o, 0); break;
    case BTN_DEFAULTS: {
        fgo_settings d; fgo_settings_default(&d);
        /* only this page's values */
        for (int i = 0; i < o->item_count; ++i) { const item *it = &o->items[i];
            if (it->kind == IT_CHOICE || it->kind == IT_RANGE) *u32f(&o->edit, it->offset) = *cu32f(&d, it->offset);
            else if (it->kind == IT_TEXT_CHOICE) memcpy((char *)&o->edit + it->offset, (char *)&d + it->offset, FGO_SETTINGS_TEXT);
            else if (it->kind == IT_PRESET) { o->edit.target_fps = d.target_fps; o->edit.taa_native = d.taa_native; o->edit.render_scale_native = d.render_scale_native;
                o->edit.shadow_resolution = d.shadow_resolution; o->edit.bloom = d.bloom; o->edit.depth_of_field = d.depth_of_field; o->edit.motion_blur = d.motion_blur; } }
        ui(o, FGO_UI_EVENT_CONFIRM);
        apply_live(o, FGO_APPLY_DISPLAY); set_status(o, o->external ? "Defaults of this page (not saved yet: Confirm)." : "Defaults of this page (not saved yet: Apply)."); break; }
    }
    o->menu_dirty = 1;
}
static void activate(fgo_overlay *o) {
    if (o->row >= o->item_count) { press_button(o, o->button); return; }
    change(o, 1);
}
static void set_tab(fgo_overlay *o, int tab) {
    const int t = (tab + TAB_COUNT) % TAB_COUNT; if (t != o->tab) ui(o, FGO_UI_EVENT_MOVE);
    o->tab = t; o->quit_armed = o->return_armed = 0; o->menu_scroll = 0; build_page(o); first_row(o); o->menu_dirty = 1; }
static void open_menu(fgo_overlay *o) {
    if (o->open) return;
    ui(o, FGO_UI_EVENT_OPEN);
    o->open = 1; o->quit_armed = 0; o->return_armed = 0; o->edit = o->saved; o->button = BTN_APPLY; o->menu_scroll = 0; build_page(o); first_row(o); o->menu_dirty = 1; ++o->counters.menu_opens;
    if (o->touch_down && o->desc.host.touch) { fgo_pointer_event e = {FGO_POINTER_UP, (uint16_t)(o->tx * 65535.0f), (uint16_t)(o->ty * 65535.0f)}; o->desc.host.touch(o->desc.host.user, &e); }
    o->touch_down = 0; o->toggle_mode = 0;
    if (o->desc.host.release_game_input) o->desc.host.release_game_input(o->desc.host.user);
    o->real_down = 0;
}

/* ================================================================ lifecycle */
fgo_overlay *fgo_overlay_create(const fgo_overlay_desc *d) {
    if (!d) return NULL;
    fgo_overlay *o = (fgo_overlay *)calloc(1, sizeof *o);
    if (!o) return NULL;
    o->desc = *d;
    snprintf(o->ini, sizeof o->ini, "%s", d->ini_path ? d->ini_path : "");
    snprintf(o->cfg, sizeof o->cfg, "%s", d->cfg_path ? d->cfg_path : "");
    snprintf(o->platform, sizeof o->platform, "%s", d->platform ? d->platform : "?");
    snprintf(o->build, sizeof o->build, "%s", d->build ? d->build : "?");
    if (d->notice && *d->notice) { snprintf(o->toast_text, sizeof o->toast_text, "%s", d->notice); o->toast_until = UINT64_MAX; }
    snprintf(o->quit_label, sizeof o->quit_label, "%s", d->quit_label && *d->quit_label ? d->quit_label : "Quit to launcher");
    snprintf(o->session_note, sizeof o->session_note, "%s", d->session_note ? d->session_note : "");
    o->desc.ini_path = o->desc.cfg_path = o->desc.platform = o->desc.build = o->desc.notice = o->desc.quit_label = o->desc.session_note = NULL;
    if (d->bindings) o->bindings = *d->bindings; else fgo_game_bindings_default(&o->bindings);
    if (fgo_settings_valid(&d->initial)) o->edit = d->initial; else fgo_settings_default(&o->edit);
    o->boot = o->saved = o->edit;
    o->menu_key = key_bound(&o->bindings, FGO_KEY_F1) ? 0 : FGO_KEY_F1;
    o->fps_key = key_bound(&o->bindings, FGO_KEY_F2) ? 0 : FGO_KEY_F2;
    o->start_bound = pad_bound(&o->bindings, FGO_PAD_START); o->back_bound = pad_bound(&o->bindings, FGO_PAD_BACK);
    o->lt_bound = pad_bound(&o->bindings, FGO_PAD_LEFT_TRIGGER);
    o->tx = o->ty = 0.5f; o->gpu_ms = -1.0f;
    return o;
}
void fgo_overlay_destroy(fgo_overlay *o) {
    if (!o) return;
    fgo_ui_font_free(&o->font); free(o->menu_px); free(o->stat_px); free(o->cursor_px); free(o->toast_px); free(o);
}
const fgo_settings *fgo_overlay_settings(const fgo_overlay *o) { return o ? &o->edit : NULL; }
int fgo_overlay_menu_open(const fgo_overlay *o) { return o && o->open; }
void fgo_overlay_open_menu(fgo_overlay *o) { if (o) open_menu(o); }
int fgo_overlay_advanced_telemetry(const fgo_overlay *o) { return o && o->edit.fps_overlay == FGO_FPS_OVERLAY_ADVANCED && o->edit.telemetry; }
void fgo_overlay_get_counters(const fgo_overlay *o, fgo_overlay_counters *c) { if (o && c) *c = o->counters; }

/* ================================================================ input */
int fgo_overlay_key(fgo_overlay *o, const fgo_host_input_event *e) {
    if (!o || !e) return 0;
    if (e->kind == FGO_HOST_FOCUS_LOST || e->kind == FGO_HOST_FOCUS_GAINED) return 0; /* the game's focus state stays its own */
    const uint32_t code = e->code;
    if (e->kind == FGO_HOST_KEY_DOWN) {
        if (o->menu_key && code == o->menu_key) { if (o->open) close_menu(o, 0); else open_menu(o); return 1; }
        if (!o->open && o->fps_key && code == o->fps_key) { /* cycles the counter and saves only that value */
            const fgo_settings before = o->saved;
            o->edit.fps_overlay = o->saved.fps_overlay = (o->saved.fps_overlay + 1) % 3;
            if (o->ini[0] && fgo_settings_save(&before, &o->saved, o->ini, NULL)) ++o->counters.save_errors;
            return 1; }
    }
    if (!o->open) return 0;
    if (e->kind == FGO_HOST_KEY_DOWN) o->pad_input = 0;
    /* a pending Quit / Return to main menu: Escape withdraws the question, the menu stays */
    if (e->kind == FGO_HOST_KEY_DOWN && code == FGO_KEY_ESCAPE && (o->quit_armed || o->return_armed)) {
        o->quit_armed = o->return_armed = 0; o->status_until = 0; build_page(o); o->menu_dirty = 1; ui(o, FGO_UI_EVENT_CANCEL); return 1; }
    if (e->kind == FGO_HOST_KEY_DOWN) switch (code) {
        case FGO_KEY_UP: move_row(o, -1); break;
        case FGO_KEY_DOWN: move_row(o, 1); break;
        case FGO_KEY_LEFT: change(o, -1); break;
        case FGO_KEY_RIGHT: change(o, 1); break;
        case FGO_KEY_ENTER: case FGO_KEY_KP_ENTER: case FGO_KEY_SPACE: activate(o); break;
        case FGO_KEY_ESCAPE: close_menu(o, 0); break;
        case FGO_KEY_TAB: case FGO_KEY_PAGE_DOWN: set_tab(o, o->tab + 1); break;
        case FGO_KEY_PAGE_UP: set_tab(o, o->tab - 1); break;
        default: break;
    }
    return 1; /* the game sees no key while the menu is open */
}
/* menu geometry, in content-rectangle pixels (shared by drawing and hit tests) */
typedef struct { int32_t x, y, w, h, pad, tab_h, row_h, rows_y, label_w, value_x, value_w, btn_y, btn_w, btn_h, foot_y; } layout;
static layout menu_layout(const fgo_overlay *o) {
    layout L; const float k = o->k;
    L.w = (int32_t)fminf((float)o->view_w * 0.94f, 860.0f * k); L.h = (int32_t)fminf((float)o->view_h * 0.94f, 600.0f * k);
    L.x = ((int32_t)o->view_w - L.w) / 2; L.y = ((int32_t)o->view_h - L.h) / 2;
    L.pad = (int32_t)(18 * k); L.tab_h = (int32_t)(40 * k); L.row_h = (int32_t)(28 * k);
    L.rows_y = L.pad + (int32_t)(30 * k) + L.tab_h + (int32_t)(10 * k);
    L.label_w = (L.w - 2 * L.pad) * 45 / 100; L.value_x = L.pad + L.label_w; L.value_w = L.w - 2 * L.pad - L.label_w;
    L.btn_h = (int32_t)(34 * k); L.foot_y = L.h - L.pad - (int32_t)(18 * k); L.btn_y = L.foot_y - (int32_t)(8 * k) - L.btn_h;
    L.btn_w = (int32_t)(150 * k);
    return L;
}
static int visible_rows(const fgo_overlay *o, const layout *L) {
    if (L->row_h <= 0) return 1;
    const int vis = (L->btn_y - (int32_t)(8 * o->k) - L->rows_y) / L->row_h;
    return vis > 1 ? vis : 1;
}
static void follow_row(fgo_overlay *o) {
    if (!o->view_w || !o->view_h || o->k <= 0.0f) { o->menu_scroll = 0; return; }
    const layout L = menu_layout(o);
    const int vis = visible_rows(o, &L);
    if (o->item_count <= vis) { o->menu_scroll = 0; return; }
    if (o->row < o->item_count) {
        if (o->row < o->menu_scroll) o->menu_scroll = o->row;
        else if (o->row >= o->menu_scroll + vis) o->menu_scroll = o->row + 1 - vis;
    }
    if (o->menu_scroll > o->item_count - vis) o->menu_scroll = o->item_count - vis;
}
int fgo_overlay_pointer(fgo_overlay *o, const fgo_pointer_event *e) {
    if (!o || !e) return 0;
    if (!o->open) {
        if (e->kind == FGO_POINTER_DOWN) o->real_down = 1; else if (e->kind == FGO_POINTER_UP || e->kind == FGO_POINTER_RESET) o->real_down = 0;
        return 0;
    }
    if (e->kind != FGO_POINTER_DOWN || !o->view_w || !o->view_h) return 1;
    const layout L = menu_layout(o);
    const int32_t px = (int32_t)((float)e->x / 65535.0f * (float)(o->view_w - 1)) - L.x, py = (int32_t)((float)e->y / 65535.0f * (float)(o->view_h - 1)) - L.y;
    if (px < 0 || py < 0 || px >= L.w || py >= L.h) { close_menu(o, 0); return 1; } /* a touch outside the panel closes it */
    const int32_t tab_y = L.pad + (int32_t)(30 * o->k), tab_w = (L.w - 2 * L.pad) / TAB_COUNT;
    if (py >= tab_y && py < tab_y + L.tab_h && px >= L.pad && px < L.w - L.pad) { set_tab(o, (px - L.pad) / tab_w); return 1; }
    if (py >= L.btn_y && py < L.btn_y + L.btn_h) {
        for (int b = 0; b < BTN_COUNT; ++b) { const int32_t bx = L.pad + b * (L.btn_w + (int32_t)(12 * o->k));
            if (px >= bx && px < bx + L.btn_w) { o->row = o->item_count; o->button = b; press_button(o, b); return 1; } }
        return 1;
    }
    if (py >= L.rows_y && L.row_h > 0) {
        const int slot = (py - L.rows_y) / L.row_h;
        const int vis = visible_rows(o, &L);
        const int row = o->menu_scroll + slot;
        if (slot < vis && row < o->item_count && selectable(o, row)) {
            o->row = row; o->menu_dirty = 1;
            /* value column: the left third steps back, the rest forward; the label steps forward */
            change(o, px >= L.value_x && px < L.value_x + L.value_w / 3 ? -1 : 1);
        }
    }
    return 1;
}
static void send_touch(fgo_overlay *o, uint32_t kind) {
    if (!o->desc.host.touch) return;
    fgo_pointer_event e = {kind, (uint16_t)(o->tx * 65535.0f + 0.5f), (uint16_t)(o->ty * 65535.0f + 0.5f)};
    o->desc.host.touch(o->desc.host.user, &e);
}
static float shape(float x, float y, float dz, float *ox, float *oy) {
    const float m = sqrtf(x * x + y * y);
    if (m <= dz) { *ox = *oy = 0.0f; return 0.0f; }
    float r = (fminf(m, 1.0f) - dz) / (1.0f - dz); r = powf(r, 1.8f);
    *ox = x / m * r; *oy = y / m * r; return r;
}
void fgo_overlay_pad(fgo_overlay *o, uint64_t now_ns, const fgo_gamepad_state *in, fgo_gamepad_state *to_game) {
    if (!to_game) return;
    fgo_gamepad_state pad = in && in->connected ? *in : (fgo_gamepad_state){0};
    *to_game = pad;
    if (!o) return;
    o->now = now_ns;
    const float dt = o->pad_ns && now_ns > o->pad_ns ? fminf((float)(now_ns - o->pad_ns) / 1e9f, 0.1f) : 0.0f;
    o->pad_ns = now_ns;
    uint32_t b = pad.buttons;
    if (pad.left_trigger >= 0.5f) b |= FGO_PAD_LEFT_TRIGGER;
    const uint32_t pressed = b & ~o->pad_prev;
    o->pad_prev = b;
    const fgo_gamepad_state neutral = {pad.connected, 0, 0, 0, 0, 0, 0, 0};
    o->suppress &= pad.buttons;
    to_game->buttons &= ~o->suppress;
    /* the menu */
    if (!o->open && pressed & FGO_PAD_START && o->edit.menu_on_start && !o->start_bound) {
        open_menu(o); o->nav_dir = 0; *to_game = neutral; ++o->counters.pad_frames_held_back; return; }
    if (o->open) {
        *to_game = neutral; ++o->counters.pad_frames_held_back;
        if (pressed) o->pad_input = 1;
        if (pressed & FGO_PAD_B && (o->quit_armed || o->return_armed)) {   /* withdraws a pending Quit / Return */
            o->quit_armed = o->return_armed = 0; o->status_until = 0; build_page(o); o->menu_dirty = 1; ui(o, FGO_UI_EVENT_CANCEL);
            o->suppress |= pad.buttons; return; }
        if (pressed & (FGO_PAD_B | FGO_PAD_START)) { close_menu(o, 0); o->suppress |= pad.buttons; return; }
        if (pressed & FGO_PAD_A) activate(o);
        if (pressed & FGO_PAD_Y) press_button(o, BTN_APPLY);
        if (pressed & FGO_PAD_X) press_button(o, BTN_DEFAULTS);
        if (pressed & FGO_PAD_LEFT_SHOULDER) set_tab(o, o->tab - 1);
        if (pressed & FGO_PAD_RIGHT_SHOULDER) set_tab(o, o->tab + 1);
        /* direction with auto-repeat: d-pad or left stick */
        int dir = 0; /* 1 up 2 down 3 left 4 right */
        if (b & FGO_PAD_DPAD_UP || pad.left_y > 0.6f) dir = 1; else if (b & FGO_PAD_DPAD_DOWN || pad.left_y < -0.6f) dir = 2;
        else if (b & FGO_PAD_DPAD_LEFT || pad.left_x < -0.6f) dir = 3; else if (b & FGO_PAD_DPAD_RIGHT || pad.left_x > 0.6f) dir = 4;
        if (dir != o->nav_dir) { o->nav_dir = dir; o->nav_next = now_ns + 380000000ull; }
        else if (dir && now_ns >= o->nav_next) o->nav_next = now_ns + 110000000ull; else dir = 0;
        if (dir == 1) move_row(o, -1); else if (dir == 2) move_row(o, 1); else if (dir == 3) change(o, -1); else if (dir == 4) change(o, 1);
        if (!o->open) o->suppress |= pad.buttons; /* closed by a button this frame (Cancel) */
        return;
    }
    /* the virtual touch pointer */
    if (!o->edit.touch_enabled || o->no_layers) { if (o->touch_down) { send_touch(o, FGO_POINTER_UP); o->touch_down = 0; o->suppress |= pad.buttons & FGO_PAD_A; to_game->buttons &= ~o->suppress; } o->toggle_mode = 0; return; }
    if (pressed & FGO_PAD_BACK && o->edit.touch_toggle_back && !o->back_bound) { o->toggle_mode = !o->toggle_mode; if (!o->toggle_mode) { o->suppress |= pad.buttons; to_game->buttons &= ~o->suppress; } }
    else if (o->toggle_mode && pressed & FGO_PAD_B) { o->toggle_mode = 0; o->suppress |= pad.buttons; to_game->buttons &= ~o->suppress; }
    const int hold = o->edit.touch_hold_lt && !o->lt_bound && pad.left_trigger >= 0.5f;
    const int active = o->toggle_mode || hold;
    if (!active) { if (o->touch_down) { send_touch(o, FGO_POINTER_UP); o->touch_down = 0; o->suppress |= pad.buttons & FGO_PAD_A; to_game->buttons &= ~o->suppress; } return; }
    const float dz = (float)o->edit.touch_deadzone_pct / 100.0f;
    float mx = 0, my = 0, ax, ay;
    if (o->toggle_mode) {
        float r1 = shape(pad.left_x, pad.left_y, dz, &ax, &ay); if (r1 > 0) { mx += ax; my += ay; }
        float r2 = shape(pad.right_x, pad.right_y, dz, &ax, &ay); if (r2 > 0) { mx += ax; my += ay; }
        if (b & FGO_PAD_DPAD_LEFT) mx -= 0.25f; if (b & FGO_PAD_DPAD_RIGHT) mx += 0.25f;
        if (b & FGO_PAD_DPAD_UP) my += 0.25f; if (b & FGO_PAD_DPAD_DOWN) my -= 0.25f;
        *to_game = neutral; ++o->counters.pad_frames_held_back;
    } else {
        /* the stick the game does not move with */
        const int right = !o->bindings.pad_move_stick;
        shape(right ? pad.right_x : pad.left_x, right ? pad.right_y : pad.left_y, dz, &mx, &my);
        to_game->buttons &= ~(uint32_t)FGO_PAD_A;          /* A touches while the trigger is held */
        if (right) to_game->right_x = to_game->right_y = 0; else to_game->left_x = to_game->left_y = 0;
    }
    const float heights_per_s = 0.3f + 0.17f * (float)(o->edit.touch_speed - 1);
    const float aspect = o->view_w && o->view_h ? (float)o->view_h / (float)o->view_w : 9.0f / 16.0f;
    const float ox = o->tx, oy = o->ty;
    o->tx = fminf(1.0f, fmaxf(0.0f, o->tx + mx * heights_per_s * dt * aspect));
    o->ty = fminf(1.0f, fmaxf(0.0f, o->ty - my * heights_per_s * dt));
    const int a = (pad.buttons & FGO_PAD_A) != 0;
    if (a && !o->touch_down && !o->real_down) { send_touch(o, FGO_POINTER_DOWN); o->touch_down = 1; ++o->counters.touch_taps; }
    else if (!a && o->touch_down) { send_touch(o, FGO_POINTER_UP); o->touch_down = 0; }
    else if (o->touch_down && (o->tx != ox || o->ty != oy)) { send_touch(o, FGO_POINTER_MOVE); ++o->counters.touch_moves; }
}

/* ================================================================ drawing */
static uint32_t col(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return fgo_ui_rgba(r, g, b, a); }
static int grow(uint32_t **px, uint32_t *cap, uint32_t n) {
    if (n <= *cap) return 1;
    uint32_t *p = (uint32_t *)realloc(*px, (size_t)n * 4); if (!p) return 0; *px = p; *cap = n; return 1;
}
static void draw_menu(fgo_overlay *o) {
    const layout L = menu_layout(o); const float k = o->k;
    if (L.w <= 0 || L.h <= 0 || !grow(&o->menu_px, &o->menu_cap, (uint32_t)(L.w * L.h))) return;
    follow_row(o);
    o->menu_w = (uint32_t)L.w; o->menu_h = (uint32_t)L.h; o->menu_x = L.x; o->menu_y = L.y;
    fgo_ui_canvas c = {o->menu_px, L.w, L.h, L.w};
    fgo_ui_clear(&c, 0);
    const uint32_t gold = col(232, 196, 120, 255), text = col(236, 236, 242, 255), dim = col(160, 164, 178, 255), accent = col(96, 150, 255, 255);
    fgo_ui_fill_round(&c, 0, 0, L.w, L.h, 14 * k, col(14, 16, 28, 236));
    fgo_ui_frame_round(&c, 0, 0, L.w, L.h, 14 * k, fmaxf(1.0f, 1.5f * k), col(232, 196, 120, 200));
    const int32_t lh = o->font.cell_h;
    fgo_ui_text_shadow(&c, &o->font, L.pad, L.pad, "Project Chaldea  -  Settings", gold);
    /* tabs */
    const int32_t tab_y = L.pad + (int32_t)(30 * k), tab_w = (L.w - 2 * L.pad) / TAB_COUNT;
    for (int t = 0; t < TAB_COUNT; ++t) {
        const int32_t tx = L.pad + t * tab_w; const int on = t == o->tab;
        fgo_ui_fill_round(&c, tx + 2, tab_y, tab_w - 4, L.tab_h, 8 * k, on ? col(60, 72, 120, 240) : col(34, 38, 58, 220));
        if (on) fgo_ui_fill_rect(&c, tx + (int32_t)(10 * k), tab_y + L.tab_h - (int32_t)(4 * k), tab_w - (int32_t)(20 * k), (int32_t)(3 * k) > 0 ? (int32_t)(3 * k) : 1, gold);
        const int32_t w = fgo_ui_text_width(&o->font, tab_names[t]);
        fgo_ui_text(&c, &o->font, tx + (tab_w - w) / 2, tab_y + (L.tab_h - lh) / 2, tab_names[t], on ? text : dim);
    }
    /* rows */
    char value[128];
    const int vis = visible_rows(o, &L);
    const int end = o->menu_scroll + vis < o->item_count ? o->menu_scroll + vis : o->item_count;
    for (int i = o->menu_scroll; i < end; ++i) {
        const item *it = &o->items[i]; const int32_t y = L.rows_y + (i - o->menu_scroll) * L.row_h;
        if (y + L.row_h > L.btn_y - (int32_t)(8 * k)) break;
        const int sel = i == o->row;
        if (sel) fgo_ui_fill_round(&c, L.pad - (int32_t)(6 * k), y, L.w - 2 * L.pad + (int32_t)(12 * k), L.row_h, 6 * k, col(70, 90, 160, 170));
        const int32_t ty = y + (L.row_h - lh) / 2;
        fgo_ui_text(&c, &o->font, L.pad, ty, it->label, it->kind == IT_INFO ? dim : text);
        value_text(o, it, value, sizeof value);
        if (it->kind == IT_INFO) { fgo_ui_text(&c, &o->font, L.value_x, ty, value, dim); continue; }
        char shown[160]; snprintf(shown, sizeof shown, "%c %s %c", FGO_UI_SYM_LEFT, value, FGO_UI_SYM_RIGHT);
        fgo_ui_text(&c, &o->font, L.value_x, ty, shown, sel ? text : col(200, 204, 216, 255));
        const uint32_t cls = it->kind == IT_PRESET ? FGO_APPLY_NOW : item_apply_class(o, it->offset);
        const char *tag = cls == FGO_APPLY_RESTART ? (item_changed_restart(o, it) ? "RESTART" : "restart") : cls == FGO_APPLY_DISPLAY ? "window" : "live";
        const int32_t tw = fgo_ui_text_width(&o->font, tag);
        fgo_ui_text(&c, &o->font, L.w - L.pad - tw, ty, tag, cls == FGO_APPLY_RESTART && item_changed_restart(o, it) ? col(255, 170, 80, 255) : col(120, 126, 146, 255));
    }
    /* buttons */
    for (int b = 0; b < BTN_COUNT; ++b) {
        const int32_t bx = L.pad + b * (L.btn_w + (int32_t)(12 * k)); const int sel = o->row == o->item_count && o->button == b;
        fgo_ui_fill_round(&c, bx, L.btn_y, L.btn_w, L.btn_h, 8 * k, sel ? accent : col(44, 50, 76, 230));
        const int32_t w = fgo_ui_text_width(&o->font, button_names[b]);
        fgo_ui_text(&c, &o->font, bx + (L.btn_w - w) / 2, L.btn_y + (L.btn_h - lh) / 2, button_names[b], text);
    }
    /* status / help */
    const int status = o->status[0] && o->now < o->status_until;
    char help[200];
    snprintf(help, sizeof help, "%s", status ? o->status : "Pad: A change  LB/RB page  Y apply  B close    Keys: arrows  Enter  Tab  Esc");
    fgo_ui_text(&c, &o->font, L.pad, L.foot_y, help, status ? gold : dim);
}
static void ring_add(fgo_overlay *o, uint64_t t, float work) {
    o->ring_t[o->ring_head] = t; o->ring_work[o->ring_head] = work; o->ring_head = (o->ring_head + 1) % PERF_RING;
    if (o->ring_count < PERF_RING) ++o->ring_count;
}
static int cmpf(const void *a, const void *b) { const float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static void percentiles(fgo_overlay *o) {
    float iv[PERF_RING], wk[PERF_RING]; int n = 0; double sum = 0;
    const uint32_t count = o->ring_count < 121 ? o->ring_count : 121; /* the last 120 intervals */
    for (uint32_t i = 1; i < count; ++i) {
        const uint32_t a = (o->ring_head + PERF_RING - i) % PERF_RING, b = (o->ring_head + PERF_RING - i - 1) % PERF_RING;
        iv[n] = (float)(o->ring_t[a] - o->ring_t[b]) / 1e6f; wk[n] = o->ring_work[a]; sum += iv[n]; ++n;
    }
    if (!n) return;
    qsort(iv, (size_t)n, sizeof *iv, cmpf); qsort(wk, (size_t)n, sizeof *wk, cmpf);
    o->avg = (float)(sum / n); o->p50 = iv[n / 2]; o->p95 = iv[(n * 95) / 100 < n ? (n * 95) / 100 : n - 1]; o->p99 = iv[(n * 99) / 100 < n ? (n * 99) / 100 : n - 1];
    o->work_p50 = wk[n / 2];
}
static void stat_lines(fgo_overlay *o, const fgo_overlay_stats *s, const fgo_overlay_target *t) {
    int n = 0; const int adv = fgo_overlay_advanced_telemetry(o);
    if (!adv) {
        snprintf(o->lines[n++], sizeof o->lines[0], "%.0f FPS  %.1f ms", o->fps_shown, o->fps_shown > 0.5 ? 1000.0 / o->fps_shown : 0.0);
        o->line_count = n; return;
    }
    snprintf(o->lines[n++], sizeof o->lines[0], "%s  %s", t && t->api[0] ? t->api : "?", t && t->device[0] ? t->device : "");
    snprintf(o->lines[n++], sizeof o->lines[0], "Presented %6.1f FPS   target %u (%s)", o->fps_shown, s->fps_cap, t && t->present_mode[0] ? t->present_mode : "?");
    snprintf(o->lines[n++], sizeof o->lines[0], "Render    %6.1f /s   Simulation %5.1f /s", o->fps_render, o->fps_sim);
    snprintf(o->lines[n++], sizeof o->lines[0], "Frame ms  avg %.1f  p50 %.1f  p95 %.1f  p99 %.1f", o->avg, o->p50, o->p95, o->p99);
    char gpu[48]; if (s->gpu_busy_ms > 0) snprintf(gpu, sizeof gpu, "busy %.1f ms (span %.1f)", s->gpu_busy_ms, s->gpu_span_ms);
    else if (o->gpu_ms >= 0) snprintf(gpu, sizeof gpu, "span %.1f ms", o->gpu_ms); else snprintf(gpu, sizeof gpu, "n/a");
    snprintf(o->lines[n++], sizeof o->lines[0], "CPU guest p50 %.1f ms   GPU %s", o->work_p50, gpu);
    snprintf(o->lines[n++], sizeof o->lines[0], "Output    %ux%u   window %ux%u", s->render_w, s->render_h, t ? t->view_width : 0, t ? t->view_height : 0);
    /* The scale actually used: the measured 3D viewport against the internal size; before a 3D pass was measured, the
       decision of the frame (drs_used) */
    const float scale = s->vp3d_w && s->internal_w ? (float)s->vp3d_w / (float)s->internal_w : s->drs_used;
    char d3[96];
    if (s->vp3d_w) snprintf(d3, sizeof d3, "3D        %ux%u (measured)", s->vp3d_w, s->vp3d_h);
    else if (scale > 0 && s->internal_w) snprintf(d3, sizeof d3, "3D        %ux%u (internal x scale)", (uint32_t)lroundf(s->internal_w * scale), (uint32_t)lroundf(s->internal_h * scale));
    else snprintf(d3, sizeof d3, "3D        (no 3D pass yet)");
    snprintf(o->lines[n++], sizeof o->lines[0], "%s", d3);
    static const char *const branch[] = {"scene: off", "scene: fixed", "scene: auto", "no 3D yet"};
    const char *b = branch[s->drs_branch < 4 ? s->drs_branch : 3];
    if (s->drs_mode >= 2) snprintf(o->lines[n++], sizeof o->lines[0], "3D scale  %.3f  %s @%.0f: %s (%s)", scale > 0 ? scale : 0.0f,
                                   fgo_drs_mode_name(s->drs_mode), s->drs_target_fps, fgo_drs_reason_name(s->drs_reason), b);
    else snprintf(o->lines[n++], sizeof o->lines[0], "3D scale  %.3f  %s (%s%s)", scale > 0 ? scale : 0.0f,
                  s->drs_mode == 1 ? "native, locked" : "original", b, s->drs_mode == 0 && s->drs_branch == 2 ? ", its controller" : "");
    if (scale > 0 && scale < 0.999f && s->internal_w)
        snprintf(o->lines[n++], sizeof o->lines[0], "Output %ux%u is upscaled from 3D %ux%u", s->render_w, s->render_h,
                 s->vp3d_w ? s->vp3d_w : (uint32_t)lroundf(s->internal_w * scale), s->vp3d_h ? s->vp3d_h : (uint32_t)lroundf(s->internal_h * scale));
    if (s->mode_valid) snprintf(o->lines[n++], sizeof o->lines[0], "TAA %s   mode %u/%u", s->taa ? "on" : "off", s->mode_main, s->mode_sub);
    else snprintf(o->lines[n++], sizeof o->lines[0], "TAA %s", s->taa ? "on" : "off");
    o->line_count = n;
}
static void draw_stats(fgo_overlay *o) {
    const float k = o->k; const int32_t lh = o->font.cell_h, pad = (int32_t)(8 * k), gap = (int32_t)(3 * k);
    int32_t w = 0; for (int i = 0; i < o->line_count; ++i) { int32_t x = fgo_ui_text_width(&o->font, o->lines[i]); if (x > w) w = x; }
    w += 2 * pad; const int32_t h = o->line_count * (lh + gap) - gap + 2 * pad;
    if (!grow(&o->stat_px, &o->stat_cap, (uint32_t)(w * h))) return;
    o->stat_w = (uint32_t)w; o->stat_h = (uint32_t)h;
    fgo_ui_canvas c = {o->stat_px, w, h, w}; fgo_ui_clear(&c, 0);
    fgo_ui_fill_round(&c, 0, 0, w, h, 6 * k, col(0, 0, 0, 196));
    for (int i = 0; i < o->line_count; ++i)
        fgo_ui_text_shadow(&c, &o->font, pad, pad + i * (lh + gap), o->lines[i], i == 0 ? col(140, 255, 160, 255) : col(236, 236, 236, 255));
    ++o->stat_version; ++o->counters.fps_redraws;
}
static void draw_cursor(fgo_overlay *o, int state) {
    const uint32_t w = (uint32_t)(40 * o->k) | 1u;
    if (!grow(&o->cursor_px, &o->cursor_w, w * w)) return;
    fgo_ui_canvas c = {o->cursor_px, (int32_t)w, (int32_t)w, (int32_t)w}; fgo_ui_clear(&c, 0);
    const float r = (float)w / 2.0f - 2.0f;
    fgo_ui_ring(&c, w / 2.0f, w / 2.0f, r, 4.0f * o->k, col(0, 0, 0, 160));
    fgo_ui_ring(&c, w / 2.0f, w / 2.0f, r - 1.0f * o->k, 2.0f * o->k, col(255, 255, 255, 240));
    if (state == 2) fgo_ui_disc(&c, w / 2.0f, w / 2.0f, r * 0.45f, col(255, 210, 120, 230));
    else fgo_ui_disc(&c, w / 2.0f, w / 2.0f, 2.0f * o->k, col(255, 255, 255, 240));
    o->cursor_state = state; ++o->cursor_version;
}
static void draw_toast(fgo_overlay *o) {
    const float k = o->k; const int32_t pad = (int32_t)(10 * k), w = fgo_ui_text_width(&o->font, o->toast_text) + 2 * pad, h = o->font.cell_h + 2 * pad;
    if (!grow(&o->toast_px, &o->toast_cap, (uint32_t)(w * h))) return;
    o->toast_w = (uint32_t)w; o->toast_h = (uint32_t)h;
    fgo_ui_canvas c = {o->toast_px, w, h, w}; fgo_ui_clear(&c, 0);
    fgo_ui_fill_round(&c, 0, 0, w, h, 8 * k, col(20, 22, 36, 220));
    fgo_ui_frame_round(&c, 0, 0, w, h, 8 * k, 1.5f * k, col(232, 196, 120, 200));
    fgo_ui_text(&c, &o->font, pad, pad, o->toast_text, col(240, 240, 240, 255));
    ++o->toast_version;
}

void fgo_overlay_present(fgo_overlay *o, const fgo_overlay_stats *s, const fgo_overlay_target *t, fgo_overlay_frame *out) {
    if (!out) return;
    out->count = 0;
    if (!o || !s) return;
    o->now = s->now_ns;
    if (!o->first_present_ns) o->first_present_ns = s->now_ns;
    ++o->presents_seen;
    ring_add(o, s->now_ns, s->work_ms);
    if (t && t->gpu_frame_ms >= 0) o->gpu_ms = t->gpu_frame_ms;
    o->last_s = *s; if (t) { o->last_t = *t; o->have_t = 1; }
    /* the content rectangle (and so the scale of everything drawn) */
    const uint32_t vw = t && t->view_width ? t->view_width : s->render_w, vh = t && t->view_height ? t->view_height : s->render_h;
    if (vw != o->view_w || vh != o->view_h || !o->font.masks) {
        o->view_w = vw; o->view_h = vh; o->menu_dirty = 1; o->stat_key[0] = 0; o->cursor_state = -1; o->toast_dirty = 1;
    }
    const float k = fmaxf(0.6f, (float)vh / 720.0f) * (float)o->edit.ui_scale_pct / 100.0f;
    if (k != o->k || !o->font.masks) { o->k = k; fgo_ui_font_scale(&o->font, k); follow_row(o); o->menu_dirty = 1; o->stat_key[0] = 0; o->cursor_state = -1; o->toast_dirty = 1; }
    /* rates every half second; counter text at most twice a second */
    if (!o->rate_t) { o->rate_t = s->now_ns; o->rate_sim = s->sim_passes; o->rate_render = s->render_passes; o->rate_shown = t ? t->presents : 0; }
    else if (s->now_ns - o->rate_t >= 500000000ull) {
        const double dt = (double)(s->now_ns - o->rate_t) / 1e9;
        o->fps_shown = (double)((t ? t->presents : 0) - o->rate_shown) / dt; o->fps_render = (double)(s->render_passes - o->rate_render) / dt;
        o->fps_sim = (double)(s->sim_passes - o->rate_sim) / dt;
        o->rate_t = s->now_ns; o->rate_sim = s->sim_passes; o->rate_render = s->render_passes; o->rate_shown = t ? t->presents : 0;
        if (o->edit.fps_overlay == FGO_FPS_OVERLAY_ADVANCED && o->edit.telemetry) percentiles(o);
        o->text_t = 0;
    }
    if (!vw || !vh) return;
    const int32_t margin = (int32_t)(12 * k + (float)o->edit.safe_area_pct / 100.0f * (float)(vh < vw ? vh : vw));
    uint32_t n = 0;
    /* FPS / performance overlay */
    const uint32_t overlay_mode = o->edit.fps_overlay * 2 + o->edit.telemetry;
    if (overlay_mode != o->last_overlay_mode) { o->last_overlay_mode = overlay_mode; o->text_t = 0; if (fgo_overlay_advanced_telemetry(o)) percentiles(o); }
    if (o->edit.fps_overlay != FGO_FPS_OVERLAY_OFF && !o->text_t) {
        o->text_t = 1; stat_lines(o, s, t);
        char key[1600]; size_t at = 0; for (int i = 0; i < o->line_count && at < sizeof key; ++i) at += (size_t)snprintf(key + at, sizeof key - at, "%s\n", o->lines[i]);
        if (strcmp(key, o->stat_key)) { memcpy(o->stat_key, key, sizeof key); draw_stats(o); }
    }
    if (o->edit.fps_overlay != FGO_FPS_OVERLAY_OFF && o->stat_px && o->stat_w) {
        const int right = o->edit.overlay_corner == FGO_CORNER_TOP_RIGHT || o->edit.overlay_corner == FGO_CORNER_BOTTOM_RIGHT;
        const int bottom = o->edit.overlay_corner >= FGO_CORNER_BOTTOM_LEFT;
        fgo_overlay_layer *l = &out->layer[n++];
        l->x = right ? (int32_t)vw - margin - (int32_t)o->stat_w : margin; l->y = bottom ? (int32_t)vh - margin - (int32_t)o->stat_h : margin;
        l->w = o->stat_w; l->h = o->stat_h; l->pixels = o->stat_px; l->version = o->stat_version;
    }
    /* toast: a start notice, or the menu hint shortly after start */
    if (!o->toast_text[0] && o->presents_seen == 180) {
        snprintf(o->toast_text, sizeof o->toast_text, "%s", o->menu_key ? (o->edit.menu_on_start && !o->start_bound ? "Settings: F1 or Start" : "Settings: F1")
                                                                        : "Settings: Start");
        o->toast_until = s->now_ns + 5000000000ull; o->toast_dirty = 1;
    }
    if (o->toast_text[0] && o->toast_until == UINT64_MAX) o->toast_until = s->now_ns + 12000000000ull;
    if (o->toast_text[0] && s->now_ns < o->toast_until && !o->open) {
        if (o->toast_dirty || !o->toast_version) { draw_toast(o); o->toast_dirty = 0; }
        if (o->toast_px && n < FGO_OVERLAY_LAYERS) { fgo_overlay_layer *l = &out->layer[n++];
            l->x = ((int32_t)vw - (int32_t)o->toast_w) / 2; l->y = (int32_t)vh - margin - (int32_t)o->toast_h - (int32_t)(40 * k);
            l->w = o->toast_w; l->h = o->toast_h; l->pixels = o->toast_px; l->version = o->toast_version; }
    } else if (o->toast_text[0] && s->now_ns >= o->toast_until) o->toast_text[0] = 0;
    /* the menu (unless a renderer draws it) */
    if (o->open && !o->external) {
        if (o->status[0] && o->now >= o->status_until && o->status_until) { o->status_until = 0; o->menu_dirty = 1; }
        if (o->menu_dirty) { draw_menu(o); o->menu_dirty = 0; ++o->menu_version; ++o->counters.menu_redraws; }
        if (o->menu_px && n < FGO_OVERLAY_LAYERS) { fgo_overlay_layer *l = &out->layer[n++];
            l->x = o->menu_x; l->y = o->menu_y; l->w = o->menu_w; l->h = o->menu_h; l->pixels = o->menu_px; l->version = o->menu_version; }
    }
    /* the virtual touch pointer */
    const int pointer = !o->open && o->edit.touch_enabled && (o->toggle_mode || (o->pad_prev & FGO_PAD_LEFT_TRIGGER && o->edit.touch_hold_lt && !o->lt_bound));
    if (pointer && n < FGO_OVERLAY_LAYERS) {
        const int state = o->touch_down ? 2 : 1;
        if (state != o->cursor_state) draw_cursor(o, state);
        if (o->cursor_px) { fgo_overlay_layer *l = &out->layer[n++]; const int32_t w = (int32_t)((uint32_t)(40 * o->k) | 1u);
            l->x = (int32_t)(o->tx * (float)(vw - 1)) - w / 2; l->y = (int32_t)(o->ty * (float)(vh - 1)) - w / 2;
            l->w = (uint32_t)w; l->h = (uint32_t)w; l->pixels = o->cursor_px; l->version = o->cursor_version; }
    }
    out->count = o->no_layers ? 0 : n;
}

/* ================================================================ the menu as data (overlay.h fgo_overlay_menu_view) */
void fgo_overlay_get_menu_view(const fgo_overlay *o, fgo_overlay_menu_view *v) {
    if (!v) return;
    memset(v, 0, sizeof *v);
    if (!o || !o->open) return;
    v->open = 1; v->tab = o->tab; v->tabs = TAB_COUNT; v->pad_input = o->pad_input;
    for (int t = 0; t < TAB_COUNT; ++t) snprintf(v->tab_name[t], sizeof v->tab_name[t], "%s", tab_names[t]);
    for (int i = 0; i < o->item_count && v->rows < FGO_MENU_VIEW_ROWS; ++i) {
        const item *it = &o->items[i]; fgo_overlay_menu_row *r = &v->row[v->rows++];
        snprintf(r->label, sizeof r->label, "%s", it->label);
        value_text(o, it, r->value, sizeof r->value);
        r->kind = it->kind == IT_INFO ? FGO_MENU_ROW_INFO : it->kind == IT_ACTION ? FGO_MENU_ROW_ACTION : it->kind == IT_RANGE ? FGO_MENU_ROW_RANGE : FGO_MENU_ROW_CHOICE;
        r->apply = (uint8_t)(it->kind == IT_PRESET || it->kind == IT_INFO || it->kind == IT_ACTION ? FGO_APPLY_NOW : item_apply_class(o, it->offset));
        r->restart_changed = (uint8_t)item_changed_restart(o, it);
        r->focused = (uint8_t)(i == o->row);
        if (it->kind == IT_RANGE) { const uint32_t x = *cu32f(&o->edit, it->offset); r->first = (uint8_t)(x <= it->lo); r->last = (uint8_t)(x >= it->hi); }
    }
    v->focus = o->row >= o->item_count ? v->rows : o->row;
    /* the game's option window confirms with Confirm (save and close) and offers its own Reset to Default */
    static const char *const external_buttons[BTN_COUNT] = {"Confirm", "Cancel", "Reset to Default"};
    for (int b = 0; b < BTN_COUNT; ++b) snprintf(v->button[b], sizeof v->button[b], "%s", o->external ? external_buttons[b] : button_names[b]);
    v->buttons = BTN_COUNT; v->button_focus = o->button;
    if (o->quit_armed || o->return_armed) {
        v->confirm = o->quit_armed ? 1 : 2;
        snprintf(v->confirm_title, sizeof v->confirm_title, "%s", o->quit_armed ? "Quit the game" : "Return to main menu");
        snprintf(v->confirm_body, sizeof v->confirm_body, "%s", o->quit_armed
                 ? "Close Project Chaldea? The game saves at its own save points (registration, summons, quest results)."
                 : "The game's own End Game follows: it saves your progress and ends the session, then the main menu comes back.");
    }
    if (o->status[0] && o->now < o->status_until) snprintf(v->status, sizeof v->status, "%s", o->status);
    if (o->row < o->item_count) {
        const item *it = &o->items[o->row];
        const uint32_t cls = it->kind == IT_PRESET || it->kind == IT_ACTION ? FGO_APPLY_NOW : item_apply_class(o, it->offset);
        if (it->kind == IT_ACTION) snprintf(v->help, sizeof v->help, "%s", it->offset == 1 ? "Ends the session with the game's own End Game and returns to the main menu." : "Closes the game.");
        else if (cls == FGO_APPLY_RESTART) snprintf(v->help, sizeof v->help, "%s", item_changed_restart(o, it) ? "Changed: takes effect at the next start of the game." : "Takes effect at the next start of the game.");
        else if (cls == FGO_APPLY_DISPLAY) snprintf(v->help, sizeof v->help, "Applies to the window at once.");
        else snprintf(v->help, sizeof v->help, "Applies at once.");
    }
    snprintf(v->hints, sizeof v->hints, "%s", o->pad_input
             ? "D-pad  Select / Change      LB / RB  Page      A  Confirm      Y  Save      X  Defaults      B  Close"
             : "Arrows  Select / Change      Tab  Page      Enter  Confirm      Esc  Close");
}
void fgo_overlay_menu_action(fgo_overlay *o, int action, int index, int dir) {
    if (!o || !o->open) return;
    o->pad_input = 0; o->menu_dirty = 1;
    switch (action) {
    case FGO_MENU_ACT_TAB: if (index >= 0 && index < TAB_COUNT) set_tab(o, index); break;
    case FGO_MENU_ACT_ROW:
        if (index < 0 || index >= o->item_count || !selectable(o, index)) break;
        if (index != o->row) { o->row = index; if (!dir) ui(o, FGO_UI_EVENT_MOVE); }
        if (dir) change(o, o->items[index].kind == IT_ACTION ? 1 : dir);
        break;
    case FGO_MENU_ACT_BUTTON: if (index >= 0 && index < BTN_COUNT) { o->row = o->item_count; o->button = index; press_button(o, index); } break;
    case FGO_MENU_ACT_CLOSE: close_menu(o, 0); break;
    case FGO_MENU_ACT_CONFIRM_YES:
        for (int i = 0; i < o->item_count; ++i) if (o->items[i].kind == IT_ACTION && (int)o->items[i].offset == (o->return_armed ? 1 : 0) && (o->quit_armed || o->return_armed)) {
            o->row = i; change(o, 1); break; }
        break;
    case FGO_MENU_ACT_CONFIRM_NO:
        if (o->quit_armed || o->return_armed) { o->quit_armed = o->return_armed = 0; o->status_until = 0; build_page(o); ui(o, FGO_UI_EVENT_CANCEL); }
        break;
    }
}
void fgo_overlay_set_menu_external(fgo_overlay *o, int on) { if (o) { o->external = on != 0; o->menu_dirty = 1; } }
int fgo_overlay_menu_external(const fgo_overlay *o) { return o && o->external; }
void fgo_overlay_set_layers_available(fgo_overlay *o, int available) { if (o) o->no_layers = !available; }
void fgo_overlay_set_renderer(fgo_overlay *o, const char *name) { if (o) snprintf(o->renderer, sizeof o->renderer, "%s", name ? name : ""); }
void fgo_overlay_close_menu(fgo_overlay *o) { if (o && o->open) close_menu(o, 0); }
void fgo_overlay_describe(const fgo_overlay *o, char *out, size_t bytes) {
    if (!out || !bytes) return;
    out[0] = 0; if (!o) return;
    size_t at = 0;
    if (o->open) {
        at += (size_t)snprintf(out + at, bytes - at, "menu page=%s row=%d", tab_names[o->tab], o->row);
        if (o->row < o->item_count && at < bytes) { char v[128]; value_text(o, &o->items[o->row], v, sizeof v);
            at += (size_t)snprintf(out + at, bytes - at, " item=\"%s\" value=\"%s\"", o->items[o->row].label, v); }
        else if (at < bytes) at += (size_t)snprintf(out + at, bytes - at, " button=%s", button_names[o->button]);
    } else at += (size_t)snprintf(out + at, bytes - at, "menu closed");
    if (at < bytes) at += (size_t)snprintf(out + at, bytes - at, " fps_overlay=%u pointer=%s", o->edit.fps_overlay,
                                            o->toggle_mode ? "mode" : (o->pad_prev & FGO_PAD_LEFT_TRIGGER) ? "hold" : "off");
    if (at < bytes) at += (size_t)snprintf(out + at, bytes - at, " at=(%u,%u) down=%d", (unsigned)(o->tx * 65535.0f), (unsigned)(o->ty * 65535.0f), o->touch_down);
    for (int i = 0; i < o->line_count && at < bytes; ++i) at += (size_t)snprintf(out + at, bytes - at, " | %s", o->lines[i]);
}
