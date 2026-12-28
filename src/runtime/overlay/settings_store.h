#ifndef FGO_SETTINGS_STORE_H
#define FGO_SETTINGS_STORE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Player settings of the running game (in-game settings menu), versioned, with safe defaults.

   Storage is the launcher's own settings file, so the launcher and the in-game menu edit one set of values and neither
   resets the other's:
     - launcher-qt.ini (INI, the Qt launcher's QSettings file): [graphics] and [audio] keys the launcher already owns
       (targetFps, taa, shadowResolution, bloom, depthOfField, motionBlur, volume, sound), one new [graphics] key
       renderScale, and an [ingame] section for the overlay, touch and display settings;
     - launcher.cfg (key=value, apps/launcher/launcher_core.h): render_mode and language.
   A save re-reads both files and replaces only the keys whose value the menu changed; comments, unknown keys and other
   sections are kept. Files are replaced atomically (temporary file, then rename).

   Values that cannot be parsed or are out of range fall back to their default, one by one; the load reports how many.
   Pure C on caller memory, no platform calls except stdio and rename. */
enum { FGO_SETTINGS_VERSION = 1, FGO_SETTINGS_TEXT = 16 };
enum { FGO_FPS_OVERLAY_OFF = 0, FGO_FPS_OVERLAY_COMPACT = 1, FGO_FPS_OVERLAY_ADVANCED = 2 };
enum { FGO_CORNER_TOP_LEFT = 0, FGO_CORNER_TOP_RIGHT = 1, FGO_CORNER_BOTTOM_LEFT = 2, FGO_CORNER_BOTTOM_RIGHT = 3 };
enum { FGO_DISPLAY_AUTO = 0, FGO_DISPLAY_WINDOWED = 1, FGO_DISPLAY_FULLSCREEN = 2 };
/* How a changed value takes effect. */
enum { FGO_UPSCALER_OFF = 0, FGO_UPSCALER_FSR1 = 1, FGO_UPSCALER_FSR2 = 2, FGO_UPSCALER_DLSS = 3, FGO_UPSCALER_FSR_SDK = 4 };
/* upscalerQuality of a temporal upscaler: the 3D scale at the SDKs' ratios, or the 3D render scale setting (follow) */
enum { FGO_UPSCALE_FOLLOW = 0, FGO_UPSCALE_NATIVE = 1, FGO_UPSCALE_QUALITY = 2, FGO_UPSCALE_BALANCED = 3, FGO_UPSCALE_PERFORMANCE = 4, FGO_UPSCALE_ULTRA = 5 };
enum { FGO_APPLY_NOW = 0, FGO_APPLY_DISPLAY = 1 /* window / swapchain recreated now */, FGO_APPLY_RESTART = 2 };

typedef struct {
    uint32_t version;
    /* [ingame] performance overlay and menu */
    uint32_t fps_overlay, overlay_corner, ui_scale_pct /* 75..200 */, safe_area_pct /* 0..10 */;
    uint32_t telemetry;         /* 0: no advanced telemetry is collected at all (the compact counter still works) */
    uint32_t menu_on_start;     /* gamepad START opens the menu (it has no game action in the default mapping) */
    uint32_t display_mode;      /* FGO_DISPLAY_* */
    /* [ingame] virtual touch pointer (controller) */
    uint32_t touch_enabled, touch_hold_lt, touch_toggle_back;
    uint32_t touch_speed;       /* 1..10 */
    uint32_t touch_deadzone_pct;/* 5..40 */
    /* [graphics] shared with the launcher */
    uint32_t render_scale_native;   /* renderScale = fgo_drs_mode (src/runtime/drs): dynamic (the original decides) | native
                                       (1.0) | quality | balanced | performance | custom (the portable controller decides) */
    uint32_t drs_target_fps;        /* drsTargetFps: custom mode's frame target, 0 = the frame-rate target */
    uint32_t drs_min_pct, drs_max_pct; /* drsMinScale / drsMaxScale: custom mode's bounds, 50..100 % */
    uint32_t target_fps;            /* 60 | 90 | 120 | 144 | 180 */
    uint32_t taa_native;            /* taa = off | native */
    uint32_t shadow_resolution;     /* 0 (game default) | 1024 | 2048 | 4096 */
    uint32_t bloom, depth_of_field, motion_blur;
    /* [graphics] PC Rebirth V0.3 (the runtime applies them at start: fgo_settings_environment) */
    uint32_t upscaler;              /* upscaler = off | fsr1 (AMD FSR 1 on the finished frame at present, FGO_VK_SCALER) | fsr2 | dlss | fsr
                                       (temporal, FGO_VK_UPSCALER; Vulkan) */
    uint32_t fsr_sharpness;         /* fsrSharpness: RCAS sharpening in tenths of a stop, 0..20 (FGO_VK_FSR_SHARPNESS) */
    /* [graphics] PC Rebirth V0.3.1: temporal upscalers in place of the game's frame stretch (src/render/vulkan/vk_upscale.h) */
    uint32_t upscaler_quality;      /* upscalerQuality = follow | native | quality | balanced | performance | ultra (FGO_UPSCALER_QUALITY) */
    uint32_t upscaler_sharpness;    /* upscalerSharpness: FSR 2's own RCAS, tenths 0..10 (FGO_VK_UPSCALER_SHARPNESS) */
    uint32_t vsync;                 /* vsync: 1 = present in step with the display (FIFO, FGO_VK_PRESENT=fifo); 0 = the runtime's
                                       own pacing with a non-blocking present (the default) */
    /* [audio] */
    uint32_t volume /* 0..100 */, sound;
    /* launcher.cfg */
    char render_mode[FGO_SETTINGS_TEXT]; /* auto | hdtv720 | wxga3 | hdtv1080 | wqhd | uhd | "" (the platform default) */
    char language[FGO_SETTINGS_TEXT];    /* ja | en | "" (ja) */
} fgo_settings;

void fgo_settings_default(fgo_settings *);
/* Reads both files (either may be NULL or missing). Returns the number of values that were present but invalid. */
uint32_t fgo_settings_load(fgo_settings *, const char *ini_path, const char *cfg_path);
/* Writes the values that differ between `before` and `after` (or every value when before is NULL); 0 on success. */
int fgo_settings_save(const fgo_settings *before, const fgo_settings *after, const char *ini_path, const char *cfg_path);
/* Validation of one whole record (every field in range). */
int fgo_settings_valid(const fgo_settings *);
/* Which apply class a field has (by offset into fgo_settings), for the menu's labels. */
uint32_t fgo_settings_apply_class(size_t field_offset);
/* 1 when any restart-class value differs between the two. */
int fgo_settings_restart_differs(const fgo_settings *, const fgo_settings *);
/* The process environment for the values the runtime itself applies at start (upscaler, sharpness, vsync); a variable that
   is already set (the launcher's, a script's) is kept when keep_set is 1. */
void fgo_settings_environment(const fgo_settings *, int keep_set);

/* The values a session really runs with: the two files, then the environment that the launcher (or a script) prepared for the
   values it owns, which is what the runtime reads. Returns what fgo_settings_load does. */
uint32_t fgo_settings_session(fgo_settings *, const char *ini_path, const char *cfg_path);

/* Failed-restart protection. A save that changes restart-class values records them as a trial together with the values
   they replaced ([ingame] trialPending / trialBoots, [ingame-fallback]). boot_guard runs first thing at start: a trial
   whose previous boot never confirmed (crash or kill before fgo_settings_confirm) is rolled back to the replaced values,
   and the process environment the launcher prepared from the failed values is corrected for this run.
   Returns 1 when it rolled back (the overlay shows a notice), 0 otherwise. */
int fgo_settings_boot_guard(const char *ini_path, const char *cfg_path, char *note, size_t note_bytes);
/* The running session reached a steady state with the current settings: the trial is accepted. */
void fgo_settings_confirm(const char *ini_path);
/* Clean exit before confirmation: not a failure (the trial stays pending, its boot count is cleared). */
void fgo_settings_clean_exit(const char *ini_path);

/* ---- INI editing (exposed for tests) */
typedef struct fgo_ini fgo_ini;
fgo_ini *fgo_ini_read(const char *path);           /* missing file: an empty document; NULL only on allocation failure */
fgo_ini *fgo_ini_parse(const char *text, size_t bytes);
void fgo_ini_free(fgo_ini *);
/* section "" = keys before the first section header (launcher.cfg has no sections) */
const char *fgo_ini_get(const fgo_ini *, const char *section, const char *key);
int fgo_ini_set(fgo_ini *, const char *section, const char *key, const char *value);
int fgo_ini_remove(fgo_ini *, const char *section, const char *key);
/* the document as text (caller frees), and an atomic write */
char *fgo_ini_text(const fgo_ini *, size_t *bytes);
int fgo_ini_write(const fgo_ini *, const char *path);
#ifdef __cplusplus
}
#endif
#endif
