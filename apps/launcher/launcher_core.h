#ifndef FGO_LAUNCHER_CORE_H
#define FGO_LAUNCHER_CORE_H
#include "profile_store.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Launcher core: everything the PC launcher does that is not drawing a window. A user interface (apps/launcher/
   launcher_win32.c today) only calls this and src/runtime/profile_store.h, so another front end needs no new logic.

   The launcher never runs game code and never reads or writes a Master's records itself: slots are managed through
   profile_store.h (whole verified copies only), and the game is a separate process (the PORTABLE runner) that is told
   which slot to use (FGO_PORTABLE_PROFILE_DIR) and holds that slot's writer lock while it lives.

   A launch is reported from evidence, not from the fact that a process exists:
     STARTING   the process exists and has not yet reported its renderer;
     RUNNING    the runner wrote its "guest stream" line: the original game is being executed and drawn;
     ENDED      the process is gone; the outcome is read from its exit code and the session's own report file. */

enum { FGO_LAUNCHER_TEXT = 512, FGO_LAUNCHER_PATH = FGO_PROFILE_PATH_BYTES };

typedef struct {
    char runner[FGO_LAUNCHER_PATH];     /* the game: the PORTABLE runner executable */
    char image[FGO_LAUNCHER_PATH];      /* the original game image the runner translates (read as data, never modified) */
    char data[FGO_LAUNCHER_PATH];       /* the runner's owned data directory */
    char sessions[FGO_LAUNCHER_PATH];   /* one directory per session: logs, traces, the session report */
    char profiles[FGO_LAUNCHER_PATH];   /* the Master slots (profile_store.h root) */
    char input_config[FGO_LAUNCHER_PATH]; /* optional key / gamepad bindings file (FGO_INPUT_CONFIG); "" = defaults */
    char gamepad[16];                   /* auto | sdl3 | xinput | none (FGO_GAMEPAD) */
    char selected[FGO_PROFILE_ID_BYTES]; /* the slot last chosen; "" = none */
    uint8_t developer;                  /* developer diagnostics: the runner's frame profiler (FGO_PERF=1); costs frame rate */
    char language[4];                   /* ja | en (FGO_LANGUAGE): the game's own Japanese, or the installed English pack; "" = ja */
    char renderer[8];                   /* gl | vulkan: the runner's backend argument; "" = gl. Vulkan falls back to OpenGL when no
                                           suitable Vulkan device exists (the session log says so) */
    char render_mode[12];               /* hdtv720 | wxga3 | hdtv1080 | wqhd | uhd (FGO_RENDER_MODE): the size the game itself renders at, through
                                           its own display mode; "" = hdtv1080, the cabinet's */
    char scaler[12];                    /* bilinear | fsr1 (FGO_VK_SCALER, Vulkan only): the frame scaled to the window, which then
                                           fits the monitor; fsr1 = AMD FidelityFX FSR 1 upscaling; "" = none (window = render size) */
} fgo_launcher_config;

/* Defaults for a launcher executable that lives in `exe_dir`: the runner beside it, and the development layout of this
   project for the rest (<root> = three directories up: <root>/build/phase3b/cmake). Every path can be changed in the
   configuration file. */
fgo_status fgo_launcher_config_default(const char *exe_dir, fgo_launcher_config *out);
/* key=value lines (UTF-8): runner, image, data, sessions, profiles, input_config, gamepad, selected, developer, language, renderer,
   render_mode, scaler.
   load: unknown keys are ignored, missing keys keep the value already in *cfg; a missing file is FGO_UNAVAILABLE and
   leaves *cfg alone. save: atomic replacement. */
fgo_status fgo_launcher_config_load(const char *path, fgo_launcher_config *cfg);
fgo_status fgo_launcher_config_save(const char *path, const fgo_launcher_config *cfg);
/* FGO_OK when a game could be started with this configuration; otherwise FGO_UNAVAILABLE and `problem` says which
   file or directory is missing. */
fgo_status fgo_launcher_config_check(const fgo_launcher_config *cfg, char problem[FGO_LAUNCHER_TEXT]);
int fgo_launcher_gamepad_valid(const char *name);
/* "ja" or "en". */
int fgo_launcher_language_valid(const char *name);
/* "gl" or "vulkan". */
int fgo_launcher_renderer_valid(const char *name);
/* "auto", "hdtv720", "wxga3", "hdtv1080", "wqhd" or "uhd" (3840x2160). Automatic selection belongs to the runner. */
int fgo_launcher_render_mode_valid(const char *name);
/* "bilinear" or "fsr1". */
int fgo_launcher_scaler_valid(const char *name);

typedef enum { FGO_LAUNCH_STARTING = 0, FGO_LAUNCH_RUNNING = 1, FGO_LAUNCH_ENDED = 2 } fgo_launch_phase;
typedef enum {
    FGO_OUTCOME_NONE = 0,            /* not ended yet */
    FGO_OUTCOME_CLEAN = 1,           /* the game ran and its process ended with exit code 0 */
    FGO_OUTCOME_PLAYED_EXIT_FAULT = 2, /* the game ran to its own stop; the fault is in the game's exit sequence, after the session */
    FGO_OUTCOME_STOPPED = 3,         /* the game ran and stopped at an operation the runtime does not support (named in detail) */
    FGO_OUTCOME_START_FAILED = 4,    /* the process ended before the game was running */
    FGO_OUTCOME_CRASHED = 5,         /* the game was running and the process died without writing its report */
    FGO_OUTCOME_SLOT_IN_USE = 6      /* the runner found the slot locked by another process */
} fgo_launch_outcome;

typedef struct {
    fgo_launch_phase phase;
    fgo_launch_outcome outcome;
    uint32_t exit_code;                       /* valid when ENDED */
    char session_dir[FGO_LAUNCHER_PATH];      /* where this session's logs are */
    char slot[FGO_PROFILE_ID_BYTES];
    char summary[FGO_LAUNCHER_TEXT];          /* one human sentence about the current state / the outcome */
    char detail[FGO_LAUNCHER_TEXT];           /* counters of the session report, or the last diagnostic lines */
    char gamepad[160];                        /* backend and device of the session, when the session reported them */
    char backup[FGO_PROFILE_BACKUP_BYTES];    /* the backup made before the start; "" = unchanged / empty slot */
} fgo_launch_status;

typedef struct fgo_launch fgo_launch;
/* Starts the game on one slot; slot NULL or "" starts it with the in-game main menu instead (no Master bound: the game lists
   the slots of cfg->profiles and binds the one the player chooses; Vulkan renderer only). Before any process is created: the configuration is checked, the slot must exist, must
   not be DAMAGED and must not be in use, and a slot whose save changed since its newest backup is backed up. On any
   refusal nothing was started, *out is NULL and `problem` says why:
     FGO_UNAVAILABLE  missing file / directory / slot, slot in use, or a launch of this launcher is still alive;
     FGO_INVALID      damaged slot, bad slot id or bad configuration value;
     FGO_IO_ERROR     the session directory or the process could not be created.
   `session_name` is letters, digits, '-' and '_' ("" = the local time, YYYYMMDD-HHMMSS). */
fgo_status fgo_launcher_start(const fgo_launcher_config *cfg, const char *slot, const char *session_name, uint64_t now_unix,
                              fgo_launch **out, char problem[FGO_LAUNCHER_TEXT]);
/* Never blocks. Safe to call after the end (the same result again). */
fgo_status fgo_launcher_poll(fgo_launch *, fgo_launch_status *out);
/* Releases the launcher's handle. A game that is still running keeps running. */
void fgo_launcher_close(fgo_launch *);
/* The newest ended session's outcome as fgo_launcher_poll last saw it (kept in <sessions>/last-launch.txt), for a
   launcher that was closed and reopened. FGO_UNAVAILABLE when there is none. */
fgo_status fgo_launcher_last(const fgo_launcher_config *cfg, fgo_launch_status *out);

#ifdef __cplusplus
}
#endif
#endif
