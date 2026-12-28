#include "settings_store.h"
#include "fgo_host.h"
#include "../drs/drs_controller.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- INI document: lines kept verbatim */
struct fgo_ini { char **line; size_t count, capacity; };

static char *dup_range(const char *s, size_t n) { char *d = (char *)malloc(n + 1); if (d) { memcpy(d, s, n); d[n] = 0; } return d; }
static int push_line(fgo_ini *ini, size_t at, char *text) {
    if (!text) return 0;
    if (ini->count == ini->capacity) {
        size_t cap = ini->capacity ? ini->capacity * 2 : 32;
        char **grown = (char **)realloc(ini->line, cap * sizeof *grown);
        if (!grown) { free(text); return 0; }
        ini->line = grown; ini->capacity = cap;
    }
    memmove(ini->line + at + 1, ini->line + at, (ini->count - at) * sizeof *ini->line);
    ini->line[at] = text; ++ini->count; return 1;
}
fgo_ini *fgo_ini_parse(const char *text, size_t bytes) {
    fgo_ini *ini = (fgo_ini *)calloc(1, sizeof *ini);
    if (!ini) return NULL;
    size_t at = 0;
    if (bytes >= 3 && (unsigned char)text[0] == 0xef && (unsigned char)text[1] == 0xbb && (unsigned char)text[2] == 0xbf) at = 3;
    while (at < bytes) {
        size_t end = at; while (end < bytes && text[end] != '\n') ++end;
        size_t stop = end; if (stop > at && text[stop - 1] == '\r') --stop;
        if (!push_line(ini, ini->count, dup_range(text + at, stop - at))) { fgo_ini_free(ini); return NULL; }
        at = end < bytes ? end + 1 : end;
    }
    return ini;
}
fgo_ini *fgo_ini_read(const char *path) {
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) return fgo_ini_parse("", 0);
    size_t cap = 4096, n = 0; char *buf = (char *)malloc(cap);
    for (;;) {
        if (!buf) { fclose(f); return NULL; }
        n += fread(buf + n, 1, cap - n, f);
        if (n < cap || cap >= (1u << 22)) break;
        char *grown = (char *)realloc(buf, cap * 2); if (!grown) { free(buf); buf = NULL; continue; }
        buf = grown; cap *= 2;
    }
    fclose(f);
    fgo_ini *ini = fgo_ini_parse(buf, n); free(buf); return ini;
}
void fgo_ini_free(fgo_ini *ini) { if (!ini) return; for (size_t i = 0; i < ini->count; ++i) free(ini->line[i]); free(ini->line); free(ini); }

static const char *skip_space(const char *s) { while (*s == ' ' || *s == '\t') ++s; return s; }
/* "[name]" -> 1 and the name span */
static int section_of(const char *line, const char **name, size_t *n) {
    const char *s = skip_space(line);
    if (*s != '[') return 0;
    const char *e = strchr(s, ']'); if (!e) return 0;
    *name = s + 1; *n = (size_t)(e - s - 1); return 1;
}
/* key=value line whose key matches -> pointer to the value (after '=' and spaces) */
static const char *value_of(const char *line, const char *key) {
    const char *s = skip_space(line);
    if (*s == ';' || *s == '#' || *s == '[') return NULL;
    size_t k = strlen(key);
    if (strncmp(s, key, k)) return NULL;
    s = skip_space(s + k);
    return *s == '=' ? skip_space(s + 1) : NULL;
}
static int same_section(const char *name, size_t n, const char *section) { return strlen(section) == n && !strncmp(name, section, n); }
/* Finds the key line of a section; also reports where the section's last non-blank line is (for insertion). */
static long find(const fgo_ini *ini, const char *section, const char *key, long *section_end, int *section_seen) {
    int in = !*section; *section_seen = in; *section_end = -1; long found = -1;
    if (in) *section_end = -1;
    for (size_t i = 0; i < ini->count; ++i) {
        const char *name; size_t n;
        if (section_of(ini->line[i], &name, &n)) {
            if (in && *section) { /* leaving the section */ }
            in = same_section(name, n, section);
            if (in) { *section_seen = 1; *section_end = (long)i; }
            else if (!*section && *section_end < 0) *section_end = (long)i - 1; /* top-level keys end before the first header */
            continue;
        }
        if (!in) continue;
        if (*skip_space(ini->line[i])) *section_end = (long)i;
        if (found < 0 && value_of(ini->line[i], key)) found = (long)i;
    }
    return found;
}
const char *fgo_ini_get(const fgo_ini *ini, const char *section, const char *key) {
    if (!ini || !section || !key) return NULL;
    long end; int seen; long i = find(ini, section, key, &end, &seen);
    return i < 0 ? NULL : value_of(ini->line[i], key);
}
int fgo_ini_set(fgo_ini *ini, const char *section, const char *key, const char *value) {
    if (!ini || !section || !key || !value || !*key) return 0;
    size_t n = strlen(key) + strlen(value) + 2; char *text = (char *)malloc(n);
    if (!text) return 0;
    snprintf(text, n, "%s=%s", key, value);
    long end; int seen; long i = find(ini, section, key, &end, &seen);
    if (i >= 0) { free(ini->line[i]); ini->line[i] = text; return 1; }
    if (seen) return push_line(ini, (size_t)(end + 1), text);
    if (!*section) return push_line(ini, 0, text);
    /* new section at the end, separated by a blank line */
    if (ini->count && *skip_space(ini->line[ini->count - 1]) && !push_line(ini, ini->count, dup_range("", 0))) { free(text); return 0; }
    size_t hn = strlen(section) + 3; char *header = (char *)malloc(hn);
    if (!header) { free(text); return 0; }
    snprintf(header, hn, "[%s]", section);
    if (!push_line(ini, ini->count, header)) { free(text); return 0; }
    return push_line(ini, ini->count, text);
}
int fgo_ini_remove(fgo_ini *ini, const char *section, const char *key) {
    if (!ini || !section || !key) return 0;
    long end; int seen; long i = find(ini, section, key, &end, &seen);
    if (i < 0) return 0;
    free(ini->line[i]); memmove(ini->line + i, ini->line + i + 1, (ini->count - (size_t)i - 1) * sizeof *ini->line); --ini->count; return 1;
}
char *fgo_ini_text(const fgo_ini *ini, size_t *bytes) {
    size_t n = 0; for (size_t i = 0; i < ini->count; ++i) n += strlen(ini->line[i]) + 1;
    char *t = (char *)malloc(n + 1); if (!t) return NULL;
    size_t at = 0; for (size_t i = 0; i < ini->count; ++i) { size_t k = strlen(ini->line[i]); memcpy(t + at, ini->line[i], k); at += k; t[at++] = '\n'; }
    t[at] = 0; if (bytes) *bytes = at; return t;
}
int fgo_ini_write(const fgo_ini *ini, const char *path) {
    if (!ini || !path) return 0;
    size_t n; char *t = fgo_ini_text(ini, &n); if (!t) return 0;
    char tmp[4200]; if (snprintf(tmp, sizeof tmp, "%s.ingame-tmp", path) >= (int)sizeof tmp) { free(t); return 0; }
    FILE *f = fopen(tmp, "wb"); int ok = f != NULL;
    if (ok) { ok = fwrite(t, 1, n, f) == n; ok = !fflush(f) && ok; ok = !fclose(f) && ok; }
    free(t);
    if (ok) ok = fgo_host_replace_file(tmp, path);
    if (!ok) remove(tmp);
    return ok;
}

/* ---------------------------------------------------------------- the settings record */
void fgo_settings_default(fgo_settings *s) {
    memset(s, 0, sizeof *s);
    s->version = FGO_SETTINGS_VERSION;
    s->fps_overlay = FGO_FPS_OVERLAY_OFF; s->overlay_corner = FGO_CORNER_TOP_LEFT; s->ui_scale_pct = 100; s->safe_area_pct = 0;
    s->telemetry = 1; s->menu_on_start = 1; s->display_mode = FGO_DISPLAY_AUTO;
    s->touch_enabled = 1; s->touch_hold_lt = 1; s->touch_toggle_back = 1; s->touch_speed = 5; s->touch_deadzone_pct = 20;
    s->render_scale_native = 0; s->drs_target_fps = 0; s->drs_min_pct = 60; s->drs_max_pct = 100; s->target_fps = 60; s->taa_native = 0; s->shadow_resolution = 0;
    s->bloom = s->depth_of_field = s->motion_blur = 1;
    s->upscaler = FGO_UPSCALER_OFF; s->fsr_sharpness = 2; s->vsync = 0;
    s->upscaler_quality = FGO_UPSCALE_QUALITY; s->upscaler_sharpness = 0;
    s->volume = 100; s->sound = 1;
}
static int fps_valid(uint32_t v) { return v == 60 || v == 90 || v == 120 || v == 144 || v == 180; }
static int shadow_valid(uint32_t v) { return v == 0 || v == 1024 || v == 2048 || v == 4096; }
static int mode_valid(const char *m) { return !*m || !strcmp(m, "auto") || !strcmp(m, "hdtv720") || !strcmp(m, "wxga3") || !strcmp(m, "hdtv1080") || !strcmp(m, "wqhd") || !strcmp(m, "uhd"); }
static int language_valid(const char *l) { return !*l || !strcmp(l, "ja") || !strcmp(l, "en"); }
int fgo_settings_valid(const fgo_settings *s) {
    return s && s->version == FGO_SETTINGS_VERSION && s->fps_overlay <= 2 && s->overlay_corner <= 3 &&
           s->ui_scale_pct >= 75 && s->ui_scale_pct <= 200 && s->safe_area_pct <= 10 && s->telemetry <= 1 &&
           s->menu_on_start <= 1 && s->display_mode <= 2 && s->touch_enabled <= 1 && s->touch_hold_lt <= 1 &&
           s->touch_toggle_back <= 1 && s->touch_speed >= 1 && s->touch_speed <= 10 && s->touch_deadzone_pct >= 5 &&
           s->touch_deadzone_pct <= 40 && s->render_scale_native <= 5 &&
           (s->drs_target_fps == 0 || (s->drs_target_fps >= 30 && s->drs_target_fps <= 180)) && s->drs_min_pct >= 50 &&
           s->drs_min_pct <= s->drs_max_pct && s->drs_max_pct <= 100 && fps_valid(s->target_fps) && s->taa_native <= 1 &&
           shadow_valid(s->shadow_resolution) && s->bloom <= 1 && s->depth_of_field <= 1 && s->motion_blur <= 1 &&
           s->upscaler <= 4 && s->fsr_sharpness <= 20 && s->vsync <= 1 && s->upscaler_quality <= 5 && s->upscaler_sharpness <= 10 &&
           s->volume <= 100 && s->sound <= 1 && memchr(s->render_mode, 0, FGO_SETTINGS_TEXT) && mode_valid(s->render_mode) &&
           memchr(s->language, 0, FGO_SETTINGS_TEXT) && language_valid(s->language);
}

/* One table drives load, save, validation and apply classes. */
enum { T_UINT, T_BOOL, T_CHOICE, T_TEXT };
typedef struct { const char *file; /* "ini" | "cfg" */ const char *section, *key; size_t offset; int type; uint32_t lo, hi;
                 const char *const *names; /* T_CHOICE: value i <-> names[i] */ uint32_t apply; } field;
#define OFF(m) offsetof(fgo_settings, m)
static const char *const fps_overlay_names[] = {"off", "compact", "advanced", NULL};
static const char *const corner_names[] = {"top-left", "top-right", "bottom-left", "bottom-right", NULL};
static const char *const display_names[] = {"auto", "windowed", "fullscreen", NULL};
static const char *const scale_names[] = {"dynamic", "native", "quality", "balanced", "performance", "custom", NULL};
static const char *const taa_names[] = {"off", "native", NULL};
static const char *const upscaler_names[] = {"off", "fsr1", "fsr2", "dlss", "fsr", NULL};
static const char *const upscale_quality_names[] = {"follow", "native", "quality", "balanced", "performance", "ultra", NULL};
static const field fields[] = {
    {"ini", "ingame", "settingsVersion", OFF(version), T_UINT, 1, 1, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "fpsOverlay", OFF(fps_overlay), T_CHOICE, 0, 2, fps_overlay_names, FGO_APPLY_NOW},
    {"ini", "ingame", "overlayCorner", OFF(overlay_corner), T_CHOICE, 0, 3, corner_names, FGO_APPLY_NOW},
    {"ini", "ingame", "uiScale", OFF(ui_scale_pct), T_UINT, 75, 200, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "safeArea", OFF(safe_area_pct), T_UINT, 0, 10, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "telemetry", OFF(telemetry), T_BOOL, 0, 1, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "menuOnStart", OFF(menu_on_start), T_BOOL, 0, 1, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "displayMode", OFF(display_mode), T_CHOICE, 0, 2, display_names, FGO_APPLY_DISPLAY},
    {"ini", "ingame", "touchPointer", OFF(touch_enabled), T_BOOL, 0, 1, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "touchHoldLeftTrigger", OFF(touch_hold_lt), T_BOOL, 0, 1, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "touchToggleBack", OFF(touch_toggle_back), T_BOOL, 0, 1, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "touchSpeed", OFF(touch_speed), T_UINT, 1, 10, NULL, FGO_APPLY_NOW},
    {"ini", "ingame", "touchDeadzone", OFF(touch_deadzone_pct), T_UINT, 5, 40, NULL, FGO_APPLY_NOW},
    {"ini", "graphics", "renderScale", OFF(render_scale_native), T_CHOICE, 0, 5, scale_names, FGO_APPLY_NOW},
    {"ini", "graphics", "drsTargetFps", OFF(drs_target_fps), T_UINT, 0, 180, NULL, FGO_APPLY_NOW},
    {"ini", "graphics", "drsMinScale", OFF(drs_min_pct), T_UINT, 50, 100, NULL, FGO_APPLY_NOW},
    {"ini", "graphics", "drsMaxScale", OFF(drs_max_pct), T_UINT, 50, 100, NULL, FGO_APPLY_NOW},
    {"ini", "graphics", "targetFps", OFF(target_fps), T_UINT, 60, 180, NULL, FGO_APPLY_RESTART},
    {"ini", "graphics", "taa", OFF(taa_native), T_CHOICE, 0, 1, taa_names, FGO_APPLY_RESTART},
    {"ini", "graphics", "shadowResolution", OFF(shadow_resolution), T_UINT, 0, 4096, NULL, FGO_APPLY_RESTART},
    {"ini", "graphics", "bloom", OFF(bloom), T_BOOL, 0, 1, NULL, FGO_APPLY_RESTART},
    {"ini", "graphics", "depthOfField", OFF(depth_of_field), T_BOOL, 0, 1, NULL, FGO_APPLY_RESTART},
    {"ini", "graphics", "motionBlur", OFF(motion_blur), T_BOOL, 0, 1, NULL, FGO_APPLY_RESTART},
    {"ini", "graphics", "upscaler", OFF(upscaler), T_CHOICE, 0, 4, upscaler_names, FGO_APPLY_RESTART},
    {"ini", "graphics", "upscalerQuality", OFF(upscaler_quality), T_CHOICE, 0, 5, upscale_quality_names, FGO_APPLY_RESTART},
    {"ini", "graphics", "upscalerSharpness", OFF(upscaler_sharpness), T_UINT, 0, 10, NULL, FGO_APPLY_RESTART},
    {"ini", "graphics", "fsrSharpness", OFF(fsr_sharpness), T_UINT, 0, 20, NULL, FGO_APPLY_RESTART},
    {"ini", "graphics", "vsync", OFF(vsync), T_BOOL, 0, 1, NULL, FGO_APPLY_RESTART},
    {"ini", "audio", "volume", OFF(volume), T_UINT, 0, 100, NULL, FGO_APPLY_NOW},
    {"ini", "audio", "sound", OFF(sound), T_BOOL, 0, 1, NULL, FGO_APPLY_RESTART},
    {"cfg", "", "render_mode", OFF(render_mode), T_TEXT, 0, 0, NULL, FGO_APPLY_RESTART},
    {"cfg", "", "language", OFF(language), T_TEXT, 0, 0, NULL, FGO_APPLY_RESTART},
};
enum { FIELD_COUNT = sizeof fields / sizeof *fields };
static uint32_t *u32_at(fgo_settings *s, const field *f) { return (uint32_t *)((char *)s + f->offset); }
static const uint32_t *cu32_at(const fgo_settings *s, const field *f) { return (const uint32_t *)((const char *)s + f->offset); }

/* Parses one stored text; 1 = accepted. QSettings may quote values. */
static int parse_field(fgo_settings *s, const field *f, const char *raw) {
    char v[64]; size_t n = strlen(raw);
    if (n >= sizeof v) return 0;
    memcpy(v, raw, n + 1);
    while (n && (v[n - 1] == ' ' || v[n - 1] == '\t')) v[--n] = 0;
    char *t = v; if (n >= 2 && v[0] == '"' && v[n - 1] == '"') { v[n - 1] = 0; t = v + 1; }
    switch (f->type) {
    case T_BOOL:
        if (!strcmp(t, "true") || !strcmp(t, "1")) { *u32_at(s, f) = 1; return 1; }
        if (!strcmp(t, "false") || !strcmp(t, "0")) { *u32_at(s, f) = 0; return 1; }
        return 0;
    case T_CHOICE:
        for (uint32_t i = 0; f->names[i]; ++i) if (!strcmp(t, f->names[i])) { *u32_at(s, f) = i; return 1; }
        return 0;
    case T_UINT: {
        if (f->offset == OFF(shadow_resolution) && !strcmp(t, "default")) { *u32_at(s, f) = 0; return 1; }
        char *end = NULL; unsigned long x = strtoul(t, &end, 10);
        if (!*t || !end || *end || x < f->lo || x > f->hi) return 0;
        if (f->offset == OFF(target_fps) && !fps_valid((uint32_t)x)) return 0;
        if (f->offset == OFF(shadow_resolution) && !shadow_valid((uint32_t)x)) return 0;
        *u32_at(s, f) = (uint32_t)x; return 1; }
    case T_TEXT: {
        if (strlen(t) >= FGO_SETTINGS_TEXT) return 0;
        if (f->offset == OFF(render_mode) ? !mode_valid(t) : !language_valid(t)) return 0;
        memcpy((char *)s + f->offset, t, strlen(t) + 1); return 1; }
    }
    return 0;
}
static void format_field(const fgo_settings *s, const field *f, char *out, size_t bytes) {
    const uint32_t v = f->type == T_TEXT ? 0 : *cu32_at(s, f);
    switch (f->type) {
    case T_BOOL: snprintf(out, bytes, "%s", v ? "true" : "false"); break;
    case T_CHOICE: snprintf(out, bytes, "%s", f->names[v]); break;
    case T_UINT:
        if (f->offset == OFF(shadow_resolution) && !v) snprintf(out, bytes, "default");
        else snprintf(out, bytes, "%u", v);
        break;
    default: snprintf(out, bytes, "%s", (const char *)s + f->offset); break;
    }
}
static int field_equal(const fgo_settings *a, const fgo_settings *b, const field *f) {
    if (f->type == T_TEXT) return !strcmp((const char *)a + f->offset, (const char *)b + f->offset);
    return *cu32_at(a, f) == *cu32_at(b, f);
}
uint32_t fgo_settings_load(fgo_settings *s, const char *ini_path, const char *cfg_path) {
    fgo_settings_default(s);
    fgo_ini *ini = ini_path ? fgo_ini_read(ini_path) : NULL, *cfg = cfg_path ? fgo_ini_read(cfg_path) : NULL;
    uint32_t invalid = 0;
    for (unsigned i = 0; i < FIELD_COUNT; ++i) {
        const field *f = &fields[i]; const fgo_ini *doc = f->file[0] == 'i' ? ini : cfg;
        const char *raw = doc ? fgo_ini_get(doc, f->section, f->key) : NULL;
        if (!raw) continue;
        fgo_settings before = *s;
        if (!parse_field(s, f, raw)) { *s = before; ++invalid; }
    }
    /* a newer settingsVersion than this build knows is read as far as the keys are known, and stays this version */
    s->version = FGO_SETTINGS_VERSION;
    fgo_ini_free(ini); fgo_ini_free(cfg);
    return invalid;
}
uint32_t fgo_settings_apply_class(size_t offset) {
    for (unsigned i = 0; i < FIELD_COUNT; ++i) if (fields[i].offset == offset) return fields[i].apply;
    return FGO_APPLY_NOW;
}
int fgo_settings_restart_differs(const fgo_settings *a, const fgo_settings *b) {
    for (unsigned i = 0; i < FIELD_COUNT; ++i) if (fields[i].apply == FGO_APPLY_RESTART && !field_equal(a, b, &fields[i])) return 1;
    return 0;
}
static int save_docs(fgo_ini *ini, fgo_ini *cfg, int ini_dirty, int cfg_dirty, const char *ini_path, const char *cfg_path) {
    int ok = 1;
    if (ini_dirty && ini_path) ok = fgo_ini_write(ini, ini_path) && ok;
    if (cfg_dirty && cfg_path) ok = fgo_ini_write(cfg, cfg_path) && ok;
    return ok;
}
int fgo_settings_save(const fgo_settings *before, const fgo_settings *after, const char *ini_path, const char *cfg_path) {
    if (!fgo_settings_valid(after)) return -1;
    fgo_ini *ini = ini_path ? fgo_ini_read(ini_path) : NULL, *cfg = cfg_path ? fgo_ini_read(cfg_path) : NULL;
    if ((ini_path && !ini) || (cfg_path && !cfg)) { fgo_ini_free(ini); fgo_ini_free(cfg); return -1; }
    int ini_dirty = 0, cfg_dirty = 0, ok = 1;
    const int trial = before && fgo_settings_restart_differs(before, after);
    for (unsigned i = 0; i < FIELD_COUNT; ++i) {
        const field *f = &fields[i];
        if (before && f->offset != OFF(version) && field_equal(before, after, f)) continue;
        fgo_ini *doc = f->file[0] == 'i' ? ini : cfg; if (!doc) continue;
        char value[64]; format_field(after, f, value, sizeof value);
        /* the launcher treats an absent render_mode / language as its default: an empty value removes the key */
        if (f->type == T_TEXT && !value[0]) { if (fgo_ini_remove(doc, f->section, f->key)) { if (doc == ini) ini_dirty = 1; else cfg_dirty = 1; } continue; }
        if (!fgo_ini_set(doc, f->section, f->key, value)) ok = 0;
        if (doc == ini) ini_dirty = 1; else cfg_dirty = 1;
        if (trial && f->apply == FGO_APPLY_RESTART && ini) {
            /* the replaced value, once per trial: a chain of saves keeps the last value that is known to have started */
            char key[96]; snprintf(key, sizeof key, "%s.%s", f->file, f->key);
            if (!fgo_ini_get(ini, "ingame-fallback", key)) {
                char old[64]; format_field(before, f, old, sizeof old);
                if (!fgo_ini_set(ini, "ingame-fallback", key, old[0] ? old : "-")) ok = 0;
            }
        }
    }
    if (trial && ini) { ok = fgo_ini_set(ini, "ingame", "trialPending", "1") && fgo_ini_set(ini, "ingame", "trialBoots", "0") && ok; ini_dirty = 1; }
    ok = save_docs(ini, cfg, ini_dirty, cfg_dirty, ini_path, cfg_path) && ok;
    fgo_ini_free(ini); fgo_ini_free(cfg);
    return ok ? 0 : -1;
}

/* ---------------------------------------------------------------- failed-restart protection */
/* the environment the launcher derives from a value (apps/launcher-qt/native_process.cpp), for this run only */
static void env_put(const char *name, const char *value) { if (value) fgo_host_setenv(name, value); else fgo_host_unsetenv(name); }
static void environment_for(const fgo_settings *s) {
    char v[32];
    if (s->target_fps > 60) { snprintf(v, sizeof v, "%u", s->target_fps); env_put("FGO_HIGH_FPS", v); env_put("FGO_VK_PRESENT", "mailbox"); }
    else { env_put("FGO_HIGH_FPS", NULL); env_put("FGO_VK_PRESENT", NULL); }
    fgo_settings_environment(s, 0);
    env_put("FGO_TAA", s->taa_native ? "native" : NULL);
    if (s->shadow_resolution) snprintf(v, sizeof v, "%u", s->shadow_resolution);
    env_put("FGO_SHADOW_RESOLUTION", s->shadow_resolution ? v : NULL);
    env_put("FGO_BLOOM", s->bloom ? NULL : "0");
    env_put("FGO_DEPTH_OF_FIELD", s->depth_of_field ? NULL : "0");
    env_put("FGO_MOTION_BLUR", s->motion_blur ? NULL : "0");
    env_put("FGO_AUDIO", s->sound ? NULL : "off");
    env_put("FGO_RENDER_MODE", s->render_mode[0] ? s->render_mode : NULL); /* unset: the runtime's platform default */
    env_put("FGO_LANGUAGE", s->language[0] ? s->language : NULL);
}
void fgo_settings_environment(const fgo_settings *s, int keep_set) {
    if (!s) return;
    char v[16], sh[16];
    const struct { const char *name, *value; } vars[] = {
        {"FGO_VK_SCALER", s->upscaler == FGO_UPSCALER_FSR1 ? "fsr1" : NULL},
        {"FGO_VK_FSR_SHARPNESS", s->upscaler == FGO_UPSCALER_FSR1 ? (snprintf(v, sizeof v, "%u.%u", s->fsr_sharpness / 10, s->fsr_sharpness % 10), v) : NULL},
        /* VSync: FIFO; with a high frame-rate target the runtime's own pacing needs the non-blocking present */
        {"FGO_VK_PRESENT", s->vsync && s->target_fps <= 60 ? "fifo" : NULL},
        /* temporal upscalers: the renderer's backend, its quality preset (the 3D scale seam) and FSR 2's sharpening */
        {"FGO_VK_UPSCALER", s->upscaler == FGO_UPSCALER_FSR2 ? "fsr2" : s->upscaler == FGO_UPSCALER_DLSS ? "dlss" : s->upscaler == FGO_UPSCALER_FSR_SDK ? "fsr" : NULL},
        {"FGO_UPSCALER_QUALITY", (s->upscaler >= FGO_UPSCALER_FSR2) && s->upscaler_quality ? upscale_quality_names[s->upscaler_quality] : NULL},
        {"FGO_VK_UPSCALER_SHARPNESS", (s->upscaler == FGO_UPSCALER_FSR2 || s->upscaler == FGO_UPSCALER_FSR_SDK) && s->upscaler_sharpness ? (snprintf(sh, sizeof sh, "%u.%u", s->upscaler_sharpness / 10, s->upscaler_sharpness % 10), sh) : NULL}};
    for (unsigned i = 0; i < sizeof vars / sizeof *vars; ++i) {
        const char *now = getenv(vars[i].name);
        if (keep_set && now && *now) continue;
        if (!vars[i].value && keep_set) continue;   /* nothing to add: an unset variable stays unset */
        if (!vars[i].value && !strcmp(vars[i].name, "FGO_VK_PRESENT")) continue;   /* the frame-rate target owns it above */
        env_put(vars[i].name, vars[i].value);
    }
}
static const char *env(const char *name) { const char *v = getenv(name); return v && *v ? v : NULL; }
uint32_t fgo_settings_session(fgo_settings *s, const char *ini_path, const char *cfg_path) {
    const uint32_t invalid = fgo_settings_load(s, ini_path, cfg_path);
    const char *v;
    if((v=env("FGO_RENDER_SCALE"))){uint32_t m;s->render_scale_native=fgo_drs_mode_parse(v,&m)?m:FGO_DRS_ORIGINAL;}
    {const unsigned f=(v=env("FGO_DRS_TARGET_FPS"))?(unsigned)strtoul(v,NULL,10):0;if(f>=30&&f<=180)s->drs_target_fps=f;}
    {const unsigned a=(v=env("FGO_DRS_MIN_SCALE"))?(unsigned)strtoul(v,NULL,10):0,b=(v=env("FGO_DRS_MAX_SCALE"))?(unsigned)strtoul(v,NULL,10):0;
     if(b>=50&&b<=100)s->drs_max_pct=b;if(a>=50&&a<=s->drs_max_pct)s->drs_min_pct=a;}
    {v=env("FGO_HIGH_FPS");const unsigned hz=v?(unsigned)strtoul(v,NULL,10):60;s->target_fps=hz==90||hz==120||hz==144||hz==180?hz:60;}
    {v=env("FGO_TAA");if(!v)v=env("FGO_AA");s->taa_native=v&&(!strcmp(v,"1")||!strcmp(v,"native")||!strcmp(v,"on")||!strcmp(v,"true"));}
    {v=env("FGO_SHADOW_RESOLUTION");const unsigned r=v?(unsigned)strtoul(v,NULL,10):0;s->shadow_resolution=r==1024||r==2048||r==4096?r:0;}
    s->bloom=!((v=env("FGO_BLOOM"))&&!strcmp(v,"0"));s->depth_of_field=!((v=env("FGO_DEPTH_OF_FIELD"))&&!strcmp(v,"0"));
    s->motion_blur=!((v=env("FGO_MOTION_BLUR"))&&!strcmp(v,"0"));
    s->sound=!((v=env("FGO_AUDIO"))&&!strcmp(v,"off"));
    {v=env("FGO_AUDIO_VOLUME");const long x=v?strtol(v,NULL,10):100;s->volume=x<0?0u:x>100?100u:(uint32_t)x;}
    if((v=env("FGO_RENDER_MODE"))&&strlen(v)<sizeof s->render_mode&&(!strcmp(v,"auto")||!strcmp(v,"hdtv720")||!strcmp(v,"wxga3")||!strcmp(v,"hdtv1080")||!strcmp(v,"wqhd")||!strcmp(v,"uhd")))snprintf(s->render_mode,sizeof s->render_mode,"%s",v);
    if((v=env("FGO_LANGUAGE"))&&(!strcmp(v,"ja")||!strcmp(v,"en")))snprintf(s->language,sizeof s->language,"%s",v);
    /* V0.3: what the renderer was started with (fgo_settings_environment, or the launcher / a script) */
    s->upscaler=(v=env("FGO_VK_SCALER"))&&!strcmp(v,"fsr1")?FGO_UPSCALER_FSR1:FGO_UPSCALER_OFF;
    if((v=env("FGO_VK_FSR_SHARPNESS"))){const double x=atof(v);s->fsr_sharpness=x<0?0u:x>2?20u:(uint32_t)lround(x*10.0);}
    s->vsync=(v=env("FGO_VK_PRESENT"))&&!strcmp(v,"fifo");
    /* V0.3.1: a temporal upscaler, its quality preset and FSR 2's sharpening */
    if((v=env("FGO_VK_UPSCALER"))){if(!strcmp(v,"fsr2"))s->upscaler=FGO_UPSCALER_FSR2;else if(!strcmp(v,"dlss"))s->upscaler=FGO_UPSCALER_DLSS;else if(!strcmp(v,"fsr"))s->upscaler=FGO_UPSCALER_FSR_SDK;}
    {static const char *const q[]={"follow","native","quality","balanced","performance","ultra"};s->upscaler_quality=FGO_UPSCALE_FOLLOW;
     if((v=env("FGO_UPSCALER_QUALITY")))for(uint32_t i=0;i<6;++i)if(!strcmp(v,q[i]))s->upscaler_quality=i;}
    if((v=env("FGO_VK_UPSCALER_SHARPNESS"))){const double x=atof(v);s->upscaler_sharpness=x<0?0u:x>1?10u:(uint32_t)lround(x*10.0);}
    /* validation runs: the counter without touching a settings file */
    if((v=env("FGO_FPS_OVERLAY")))s->fps_overlay=!strcmp(v,"advanced")?FGO_FPS_OVERLAY_ADVANCED:!strcmp(v,"compact")?FGO_FPS_OVERLAY_COMPACT:FGO_FPS_OVERLAY_OFF;
    return invalid;
}
int fgo_settings_boot_guard(const char *ini_path, const char *cfg_path, char *note, size_t note_bytes) {
    if (note && note_bytes) note[0] = 0;
    if (!ini_path) return 0;
    fgo_ini *ini = fgo_ini_read(ini_path);
    if (!ini) return 0;
    const char *pending = fgo_ini_get(ini, "ingame", "trialPending");
    if (!pending || strcmp(pending, "1")) { fgo_ini_free(ini); return 0; }
    const char *boots = fgo_ini_get(ini, "ingame", "trialBoots");
    if (!boots || strcmp(boots, "0")) {
        /* the previous start with the trial values never confirmed: restore what they replaced */
        fgo_ini *cfg = cfg_path ? fgo_ini_read(cfg_path) : NULL;
        int cfg_dirty = 0, restored = 0;
        for (unsigned i = 0; i < FIELD_COUNT; ++i) {
            const field *f = &fields[i]; if (f->apply != FGO_APPLY_RESTART) continue;
            char key[96]; snprintf(key, sizeof key, "%s.%s", f->file, f->key);
            const char *old = fgo_ini_get(ini, "ingame-fallback", key); if (!old) continue;
            fgo_ini *doc = f->file[0] == 'i' ? ini : cfg; if (!doc) continue;
            if (!strcmp(old, "-")) fgo_ini_remove(doc, f->section, f->key); else fgo_ini_set(doc, f->section, f->key, old);
            if (doc == cfg) cfg_dirty = 1;
            ++restored;
        }
        for (unsigned i = 0; i < FIELD_COUNT; ++i) { char key[96]; snprintf(key, sizeof key, "%s.%s", fields[i].file, fields[i].key); fgo_ini_remove(ini, "ingame-fallback", key); }
        fgo_ini_set(ini, "ingame", "trialPending", "0"); fgo_ini_set(ini, "ingame", "trialBoots", "0");
        save_docs(ini, cfg, 1, cfg_dirty, ini_path, cfg_path);
        fgo_ini_free(ini); fgo_ini_free(cfg);
        fgo_settings safe; fgo_settings_load(&safe, ini_path, cfg_path); environment_for(&safe);
        if (note && note_bytes)
            snprintf(note, note_bytes, "The last start with new graphics settings did not finish: %d previous value%s restored", restored, restored == 1 ? "" : "s");
        return 1;
    }
    fgo_ini_set(ini, "ingame", "trialBoots", "1");
    fgo_ini_write(ini, ini_path);
    fgo_ini_free(ini);
    return 0;
}
static void trial_end(const char *ini_path, int accepted) {
    if (!ini_path) return;
    fgo_ini *ini = fgo_ini_read(ini_path); if (!ini) return;
    const char *pending = fgo_ini_get(ini, "ingame", "trialPending");
    if (pending && !strcmp(pending, "1")) {
        if (accepted) {
            fgo_ini_set(ini, "ingame", "trialPending", "0");
            for (unsigned i = 0; i < FIELD_COUNT; ++i) { char key[96]; snprintf(key, sizeof key, "%s.%s", fields[i].file, fields[i].key); fgo_ini_remove(ini, "ingame-fallback", key); }
        }
        fgo_ini_set(ini, "ingame", "trialBoots", "0");
        fgo_ini_write(ini, ini_path);
    }
    fgo_ini_free(ini);
}
void fgo_settings_confirm(const char *ini_path) { trial_end(ini_path, 1); }
void fgo_settings_clean_exit(const char *ini_path) { trial_end(ini_path, 0); }
