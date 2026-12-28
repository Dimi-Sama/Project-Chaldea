#define _CRT_SECURE_NO_WARNINGS
#include "launcher_core.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#define getpid _getpid
static void nap(unsigned ms) { Sleep(ms); }
static void set_env(const char *name, const char *value) { _putenv_s(name, value); }
#else
#include <unistd.h>
static void nap(unsigned ms) { usleep(ms * 1000u); }
static void set_env(const char *name, const char *value) { if (*value) setenv(name, value, 1); else unsetenv(name); }
#endif
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"launcher_core check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

static const uint64_t NOW = UINT64_C(1791849600);   /* 2026-10-13 00:00:00 UTC */
static int contains(const char *path, const char *text) {
    static char data[16384]; FILE *f = fopen(path, "rb"); size_t n; if (!f) return 0;
    n = fread(data, 1, sizeof data - 1, f); fclose(f); data[n] = 0; return strstr(data, text) != NULL;
}
static int flip(const char *path) { FILE *f = fopen(path, "r+b"); int c; long n; if (!f) return 0; fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, n - 3, SEEK_SET); c = fgetc(f); fseek(f, n - 3, SEEK_SET); fputc(c ^ 0x5a, f); fclose(f); return 1; }
/* Polls a launch to its end (at most ten seconds); notes whether RUNNING was seen. */
static int finish(fgo_launch *l, fgo_launch_status *s, int *ran) {
    *ran = 0;
    for (unsigned i = 0; i < 500; ++i) {
        if (fgo_launcher_poll(l, s) != FGO_OK) return 0;
        if (s->phase == FGO_LAUNCH_RUNNING) *ran = 1;
        if (s->phase == FGO_LAUNCH_ENDED) return 1;
        nap(20);
    }
    return 0;
}

int main(int argc, char **argv) {
    unsigned checks = 0; static fgo_launcher_config cfg, back; static fgo_launch_status s, last; fgo_launch *l = NULL, *second = NULL;
    char base[FGO_LAUNCHER_PATH], path[FGO_LAUNCHER_PATH], problem[FGO_LAUNCHER_TEXT], a[FGO_PROFILE_ID_BYTES], b[FGO_PROFILE_ID_BYTES], dir_a[FGO_LAUNCHER_PATH];
    fgo_profile_info info; int ran = 0;
    if (argc != 3) { fprintf(stderr, "usage: launcher_core_tests <absolute scratch directory> <stand-in game executable>\n"); return 2; }
    snprintf(base, sizeof base, "%s/run-%lld-%d", argv[1], (long long)time(NULL), (int)getpid());

    /* defaults follow the executable's directory; every path is absolute */
    CHECK(fgo_launcher_config_default("C:/x/root/build/phase3b/cmake", &cfg) == FGO_OK);
    CHECK(!strcmp(cfg.runner, "C:/x/root/build/phase3b/cmake/runtime-diagnostic-boot.exe") && !strcmp(cfg.data, "C:/x/root/experiments/runtime-boot/data"));
    CHECK(!strcmp(cfg.profiles, "C:/x/root/build/play/profiles") && !strcmp(cfg.sessions, "C:/x/root/build/boot-p2") && !strcmp(cfg.gamepad, "auto") && !cfg.selected[0] && !cfg.developer && !strcmp(cfg.language, "ja") && !strcmp(cfg.renderer, "gl"));
    CHECK(fgo_launcher_config_default("relative/dir", &cfg) == FGO_INVALID);
    CHECK(fgo_launcher_config_default("C:/x/root/build/s106-windows", &cfg) == FGO_OK);
    CHECK(!strcmp(cfg.data,"C:/x/root/experiments/runtime-boot/data") && !strcmp(cfg.sessions,"C:/x/root/build/boot-p2"));
#ifdef _WIN32
    CHECK(fgo_launcher_config_default("C:/x/root/Build/s106-windows", &cfg) == FGO_OK);
    CHECK(!strcmp(cfg.data,"C:/x/root/experiments/runtime-boot/data"));
#endif
    CHECK(fgo_launcher_gamepad_valid("sdl3") && fgo_launcher_gamepad_valid("none") && !fgo_launcher_gamepad_valid("dinput") && !fgo_launcher_gamepad_valid(NULL));
    CHECK(fgo_launcher_language_valid("ja") && fgo_launcher_language_valid("en") && !fgo_launcher_language_valid("fr") && !fgo_launcher_language_valid(""));
    CHECK(fgo_launcher_renderer_valid("gl") && fgo_launcher_renderer_valid("vulkan") && !fgo_launcher_renderer_valid("vk") && !fgo_launcher_renderer_valid(""));
    CHECK(fgo_launcher_render_mode_valid("auto") && fgo_launcher_render_mode_valid("hdtv720") && fgo_launcher_render_mode_valid("wqhd") && !fgo_launcher_render_mode_valid("4k") && !fgo_launcher_render_mode_valid(""));
    CHECK(fgo_launcher_scaler_valid("fsr1") && fgo_launcher_scaler_valid("bilinear") && !fgo_launcher_scaler_valid("dlss") && !fgo_launcher_scaler_valid(""));
    CHECK(!cfg.render_mode[0] && !cfg.scaler[0]);   /* defaults: the cabinet's 1920x1080, no scaling */

    /* a configuration for the stand-in game */
    memset(&cfg, 0, sizeof cfg);
    snprintf(cfg.runner, sizeof cfg.runner, "%s", argv[2]);
    snprintf(cfg.image, sizeof cfg.image, "%s", argv[2]);                      /* any existing file stands for the image */
    snprintf(cfg.data, sizeof cfg.data, "%s/data", base); CHECK(fgo_host_directory(cfg.data, 1) == FGO_OK);
#ifdef _WIN32
    snprintf(cfg.sessions, sizeof cfg.sessions, "%s/Build/BOOT-P2", base);
#else
    snprintf(cfg.sessions, sizeof cfg.sessions, "%s/build/boot-p2", base);
#endif
    snprintf(cfg.profiles, sizeof cfg.profiles, "%s/profiles", base);
    strcpy(cfg.gamepad, "xinput");
    strcpy(cfg.language, "en");
    strcpy(cfg.renderer, "vulkan");
    strcpy(cfg.render_mode, "wqhd"); strcpy(cfg.scaler, "fsr1");
    CHECK(fgo_launcher_config_check(&cfg, problem) == FGO_OK && !problem[0]);

    /* settings file: round trip, a missing file, bad values kept out */
    snprintf(path, sizeof path, "%s/launcher.cfg", base);
    CHECK(fgo_launcher_config_load(path, &back) == FGO_UNAVAILABLE);
    strcpy(cfg.selected, "m-0000000000aa"); cfg.developer = 1;
    CHECK(fgo_launcher_config_save(path, &cfg) == FGO_OK);
    memset(&back, 0, sizeof back); strcpy(back.gamepad, "auto");
    CHECK(fgo_launcher_config_load(path, &back) == FGO_OK && !memcmp(&cfg, &back, sizeof cfg));
    { fgo_launcher_config automatic=cfg, loaded={0};char automatic_path[FGO_LAUNCHER_PATH];
      strcpy(automatic.render_mode,"auto");snprintf(automatic_path,sizeof automatic_path,"%s/automatic.cfg",base);
      CHECK(fgo_launcher_config_save(automatic_path,&automatic)==FGO_OK);
      CHECK(fgo_launcher_config_load(automatic_path,&loaded)==FGO_OK && !strcmp(loaded.render_mode,"auto") && !strcmp(cfg.render_mode,"wqhd")); }
    { fgo_launcher_config bad = cfg; strcpy(bad.gamepad, "dinput"); CHECK(fgo_launcher_config_save(path, &bad) == FGO_INVALID);
      bad = cfg; strcpy(bad.language, "xx"); CHECK(fgo_launcher_config_save(path, &bad) == FGO_INVALID);
      bad = cfg; strcpy(bad.renderer, "dx12"); CHECK(fgo_launcher_config_save(path, &bad) == FGO_INVALID);
      bad = cfg; strcpy(bad.render_mode, "8k"); CHECK(fgo_launcher_config_save(path, &bad) == FGO_INVALID);
      bad = cfg; strcpy(bad.scaler, "dlss"); CHECK(fgo_launcher_config_save(path, &bad) == FGO_INVALID);
      bad = cfg; strcpy(bad.selected, "../x"); CHECK(fgo_launcher_config_save(path, &bad) == FGO_INVALID);
      bad = cfg; strcpy(bad.profiles, "a\nb"); CHECK(fgo_launcher_config_save(path, &bad) == FGO_INVALID); }
    CHECK(fgo_launcher_config_load(path, &back) == FGO_OK && !memcmp(&cfg, &back, sizeof cfg));   /* the refused saves wrote nothing */
    cfg.selected[0] = 0; cfg.developer = 0;

    /* two slots */
    CHECK(fgo_profile_create(cfg.profiles, "First", UINT64_C(0xaaaa00000001), NOW, a) == FGO_OK && fgo_profile_create(cfg.profiles, "Second", UINT64_C(0xaaaa00000002), NOW, b) == FGO_OK);
    CHECK(fgo_profile_dir(cfg.profiles, a, dir_a) == FGO_OK);

    /* a missing or invalid executable: an explicit error, and nothing is started or created */
    { fgo_launcher_config bad = cfg; snprintf(bad.runner, sizeof bad.runner, "%s/no-such-game.exe", base);
      CHECK(fgo_launcher_config_check(&bad, problem) == FGO_UNAVAILABLE && strstr(problem, "game executable"));
      CHECK(fgo_launcher_start(&bad, a, "missing", NOW, &l, problem) == FGO_UNAVAILABLE && l == NULL && strstr(problem, "no-such-game.exe"));
      snprintf(path, sizeof path, "%s/portable-play-missing", cfg.sessions); CHECK(fgo_host_directory(path, 0) != FGO_OK);
      bad = cfg; snprintf(bad.image, sizeof bad.image, "%s/no-image", base); CHECK(fgo_launcher_start(&bad, a, "missing", NOW, &l, problem) == FGO_UNAVAILABLE && strstr(problem, "image"));
      bad = cfg; snprintf(bad.data, sizeof bad.data, "%s/no-data", base); CHECK(fgo_launcher_start(&bad, a, "missing", NOW, &l, problem) == FGO_UNAVAILABLE && strstr(problem, "data directory"));
      bad = cfg; strcpy(bad.sessions, "sessions"); CHECK(fgo_launcher_start(&bad, a, "missing", NOW, &l, problem) == FGO_INVALID);
      /* a file that is not a program: the process cannot be created */
      bad = cfg; snprintf(bad.runner, sizeof bad.runner, "%s/launcher.cfg", base);
      CHECK(fgo_launcher_start(&bad, a, "notaprogram", NOW, &l, problem) == FGO_IO_ERROR && l == NULL && strstr(problem, "could not be created")); }
    CHECK(fgo_launcher_last(&cfg, &last) == FGO_UNAVAILABLE);

    /* slot refusals */
    CHECK(fgo_launcher_start(&cfg, "../a", "x1", NOW, &l, problem) == FGO_INVALID && l == NULL);
    CHECK(fgo_launcher_start(&cfg, "m-ffffffffffff", "x1", NOW, &l, problem) == FGO_UNAVAILABLE && strstr(problem, "no slot"));
    CHECK(fgo_launcher_start(&cfg, a, "bad name", NOW, &l, problem) == FGO_INVALID);
    { fgo_profile_lock *held = NULL; CHECK(fgo_profile_lock_acquire(dir_a, &held) == FGO_OK);
      CHECK(fgo_launcher_start(&cfg, a, "x1", NOW, &l, problem) == FGO_UNAVAILABLE && l == NULL && strstr(problem, "in use"));
      fgo_profile_lock_release(held); }

    /* the game is started on the selected slot, with the launcher's settings and without any test fixture */
    set_env("FGO_FAKE_GAME", "ok"); set_env("FGO_FAKE_REGISTER", "1"); set_env("FGO_FAKE_HOLD_MS", "300");
    set_env("FGO_PORTABLE_OWNED_BATTLE", "1"); set_env("FGO_PORTABLE_OWNED_TERMS", "1"); set_env("FGO_PORTABLE_MASTER_SEED", "C:/elsewhere"); set_env("FGO_GAMEPAD", "none");
    set_env("FGO_FRAME_RATE", "0");   /* a diagnostic pass rate must never reach a play session */
    set_env("FGO_OUTPUT_ROOT", "C:/unrelated-inherited-session");
    CHECK(fgo_launcher_start(&cfg, a, "first", NOW, &l, problem) == FGO_OK && l != NULL && !problem[0]);
    CHECK(fgo_launcher_poll(l, &s) == FGO_OK && s.phase != FGO_LAUNCH_ENDED && !strcmp(s.slot, a) && !s.backup[0]);
    /* no second game while one is alive: neither from this launcher nor on the same slot */
    CHECK(fgo_launcher_start(&cfg, b, "second", NOW, &second, problem) == FGO_UNAVAILABLE && second == NULL && strstr(problem, "still running"));
    CHECK(finish(l, &s, &ran) && ran == 1);
    CHECK(s.outcome == FGO_OUTCOME_CLEAN && s.exit_code == 0 && strstr(s.summary, "closed normally") && strstr(s.detail, "passes 1234") && strstr(s.gamepad, "Stand-in Controller"));
    snprintf(path, sizeof path, "%s/seen-env.txt", s.session_dir);
    { char output_path[FGO_LAUNCHER_PATH];
      snprintf(output_path,sizeof output_path,"%s/seen-output-root.txt",s.session_dir);
      CHECK(contains(output_path,base)); }
    { char want[FGO_LAUNCHER_PATH + 8]; snprintf(want, sizeof want, "slot=%s\n", dir_a); CHECK(contains(path, want)); }
    CHECK(contains(path, "gamepad=xinput\n") && contains(path, "play=1\n") && contains(path, "summon=1\n") && contains(path, "battle_fixture=unset\n"));
    CHECK(contains(path, "terms_fixture=unset\n") && contains(path, "seed=unset\n") && contains(path, "perf=\n") && contains(path, "input_config=\n"));
    CHECK(contains(path, "frame_rate=unset\n"));
    CHECK(contains(path, "renderer=vulkan\n") && contains(path, "shader_cache=set\n"));   /* the chosen renderer, with its shader cache */
    CHECK(contains(path, "render_mode=wqhd\n") && contains(path, "scaler=fsr1\n"));        /* the render mode and the presentation scaler */
    CHECK(fgo_launcher_poll(l, &s) == FGO_OK && s.outcome == FGO_OUTCOME_CLEAN);                       /* the same answer again */
    fgo_launcher_close(l); l = NULL;
    /* the game saved into the selected slot and only there */
    CHECK(fgo_profile_inspect(cfg.profiles, a, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && info.card_count == 1 && !info.in_use);
    CHECK(fgo_profile_inspect(cfg.profiles, b, &info) == FGO_OK && info.state == FGO_PROFILE_EMPTY);
    CHECK(fgo_launcher_last(&cfg, &last) == FGO_OK && last.outcome == FGO_OUTCOME_CLEAN && !strcmp(last.slot, a) && !strcmp(last.session_dir, s.session_dir));

    /* a relaunch of the registered slot: backed up first (it changed), developer diagnostics and bindings passed on */
    set_env("FGO_FAKE_REGISTER", ""); set_env("FGO_FAKE_HOLD_MS", "50");
    cfg.developer = 1; snprintf(cfg.input_config, sizeof cfg.input_config, "%s/launcher.cfg", base);
    CHECK(fgo_launcher_start(&cfg, a, "first", NOW + 10, &l, problem) == FGO_UNAVAILABLE && strstr(problem, "exists already"));   /* a session is never overwritten */
    CHECK(fgo_launcher_start(&cfg, a, "", NOW + 10, &l, problem) == FGO_OK);
    CHECK(finish(l, &s, &ran) && ran && s.outcome == FGO_OUTCOME_CLEAN && !strcmp(s.backup, "20261013-000010-auto") && strstr(s.session_dir, "/portable-play-20"));
    snprintf(path, sizeof path, "%s/seen-env.txt", s.session_dir); CHECK(contains(path, "perf=1\n") && contains(path, "launcher.cfg\n"));
    fgo_launcher_close(l); l = NULL; cfg.developer = 0; cfg.input_config[0] = 0;
    CHECK(fgo_launcher_start(&cfg, a, "", NOW + 20, &l, problem) == FGO_OK && finish(l, &s, &ran) && !s.backup[0]);   /* unchanged: no new backup */
    fgo_launcher_close(l); l = NULL;
    /* two starts in the same second: the second session gets a numbered directory, nothing is overwritten */
    { char first[FGO_LAUNCHER_PATH]; strcpy(first, s.session_dir);
      CHECK(fgo_launcher_start(&cfg, a, "", NOW + 20, &l, problem) == FGO_OK && finish(l, &s, &ran) && s.outcome == FGO_OUTCOME_CLEAN);
      CHECK(strcmp(first, s.session_dir) && !strncmp(first, s.session_dir, strlen(first)) && !strcmp(s.session_dir + strlen(first), "-2"));
      fgo_launcher_close(l); l = NULL; }

    /* outcomes are read from evidence */
    set_env("FGO_FAKE_GAME", "exitfault");
    CHECK(fgo_launcher_start(&cfg, a, "exitfault", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && ran);
    CHECK(s.outcome == FGO_OUTCOME_PLAYED_EXIT_FAULT && s.exit_code == 1 && strstr(s.summary, "runtime shutdown reported an error") && strstr(s.detail, "shutdown status 2"));
    CHECK(!strstr(s.summary, "static destructors") && !strstr(s.summary, "failed original exit callback") && strstr(s.detail, "exit callbacks unknown/unknown"));
    fgo_launcher_close(l); l = NULL;
    set_env("FGO_FAKE_GAME", "ownexit");
    CHECK(fgo_launcher_start(&cfg, a, "ownexit", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && ran);
    CHECK(s.outcome == FGO_OUTCOME_PLAYED_EXIT_FAULT && s.exit_code == 1 && strstr(s.summary, "ended through its own exit") && strstr(s.summary, "failed original exit callback"));
    CHECK(strstr(s.detail, "exit callbacks 1728/1729 (failed 1)") && strstr(s.detail, "failed callback RVA 4660"));
    fgo_launcher_close(l); l = NULL;
    /* A strict runtime validation failure with completed callbacks is not an original destructor fault. */
    set_env("FGO_FAKE_GAME", "validationfault");
    CHECK(fgo_launcher_start(&cfg, a, "validationfault", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && ran);
    CHECK(s.outcome == FGO_OUTCOME_PLAYED_EXIT_FAULT && s.exit_code == 1 && strstr(s.summary, "all original exit callbacks completed") && strstr(s.summary, "runtime reported a failure"));
    CHECK(!strstr(s.summary, "static destructors") && !strstr(s.summary, "failed original exit callback") && !strstr(s.summary, "closed normally"));
    CHECK(strstr(s.detail, "run status 3, shutdown status 0") && strstr(s.detail, "exit callbacks 1729/1729 (failed 0)"));
    fgo_launcher_close(l); l = NULL;
    /* A report predates final runtime destruction; a later error code alone identifies no failed subsystem. */
    set_env("FGO_FAKE_GAME", "reportedfault");
    CHECK(fgo_launcher_start(&cfg, a, "reportedfault", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && ran);
    CHECK(s.outcome == FGO_OUTCOME_PLAYED_EXIT_FAULT && s.exit_code == 1 && strstr(s.summary, "process returned error code 1"));
    CHECK(!strstr(s.summary, "static destructors") && !strstr(s.summary, "failed original exit callback") && !strstr(s.summary, "runtime reported a failure"));
    CHECK(strstr(s.detail, "run status 2, shutdown status 0") && strstr(s.detail, "exit callbacks 1729/1729 (failed 0)"));
    fgo_launcher_close(l); l = NULL;
    set_env("FGO_FAKE_GAME", "stopped");
    CHECK(fgo_launcher_start(&cfg, a, "stopped", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && ran);
    CHECK(s.outcome == FGO_OUTCOME_STOPPED && strstr(s.summary, "WS2_32.dll!#23"));
    fgo_launcher_close(l); l = NULL;
    set_env("FGO_FAKE_GAME", "nostart");
    CHECK(fgo_launcher_start(&cfg, a, "nostart", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && !ran);   /* a process existed: that alone is not a start */
    CHECK(s.outcome == FGO_OUTCOME_START_FAILED && s.exit_code == 2 && strstr(s.summary, "did not start") && strstr(s.detail, "work image cannot be read"));
    fgo_launcher_close(l); l = NULL;
    set_env("FGO_FAKE_GAME", "inuse");
    CHECK(fgo_launcher_start(&cfg, a, "inuse", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && !ran && s.outcome == FGO_OUTCOME_SLOT_IN_USE && s.exit_code == 4);
    fgo_launcher_close(l); l = NULL;

    /* a crash while running: reported as a crash, and what the game had saved in slot b is kept */
    set_env("FGO_FAKE_GAME", "crash"); set_env("FGO_FAKE_REGISTER", "1");
    CHECK(fgo_launcher_start(&cfg, b, "crash", NOW, &l, problem) == FGO_OK && finish(l, &s, &ran) && ran);
    CHECK(s.outcome == FGO_OUTCOME_CRASHED && s.exit_code != 0 && strstr(s.summary, "unexpectedly"));
    fgo_launcher_close(l); l = NULL;
    CHECK(fgo_profile_inspect(cfg.profiles, b, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && info.card_count == 1 && !info.in_use);
    CHECK(fgo_launcher_last(&cfg, &last) == FGO_OK && last.outcome == FGO_OUTCOME_CRASHED && !strcmp(last.slot, b));
    /* the lock died with the process: the slot can be played again at once */
    set_env("FGO_FAKE_GAME", "ok"); set_env("FGO_FAKE_REGISTER", "");
    CHECK(fgo_launcher_start(&cfg, b, "after-crash", NOW + 30, &l, problem) == FGO_OK && finish(l, &s, &ran) && ran && s.outcome == FGO_OUTCOME_CLEAN);
    CHECK(!strcmp(s.backup, "20261013-000030-auto"));
    fgo_launcher_close(l); l = NULL;

    /* a damaged slot is not started and not touched */
    { char g0[FGO_LAUNCHER_PATH], g1[FGO_LAUNCHER_PATH];
      snprintf(g0, sizeof g0, "%s/%s/save/arcade/master/blob.master.local.0.fgs", cfg.profiles, b); snprintf(g1, sizeof g1, "%s/%s/save/arcade/master/blob.master.local.1.fgs", cfg.profiles, b);
      CHECK(flip(g0) && flip(g1));
      CHECK(fgo_launcher_start(&cfg, b, "damaged", NOW + 40, &l, problem) == FGO_INVALID && l == NULL && strstr(problem, "damaged"));
      snprintf(path, sizeof path, "%s/portable-play-damaged", cfg.sessions); CHECK(fgo_host_directory(path, 0) != FGO_OK);
      CHECK(flip(g0) && flip(g1) && fgo_profile_inspect(cfg.profiles, b, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED); }

    /* a game that outlives the launcher's interest keeps its slot; closing the handle does not end it */
    set_env("FGO_FAKE_HOLD_MS", "1500");
    CHECK(fgo_launcher_start(&cfg, a, "long", NOW + 50, &l, problem) == FGO_OK);
    for (unsigned i = 0; i < 100; ++i) { CHECK(fgo_launcher_poll(l, &s) == FGO_OK); if (s.phase == FGO_LAUNCH_RUNNING) break; nap(20); }
    CHECK(s.phase == FGO_LAUNCH_RUNNING && strstr(s.summary, "is running"));
    CHECK(fgo_profile_inspect(cfg.profiles, a, &info) == FGO_OK && info.in_use == 1);
    fgo_launcher_close(l);
    CHECK(fgo_launcher_start(&cfg, b, "blocked", NOW + 51, &second, problem) == FGO_UNAVAILABLE && second == NULL);
    nap(2200);
    CHECK(fgo_profile_inspect(cfg.profiles, a, &info) == FGO_OK && info.in_use == 0);
    CHECK(fgo_launcher_start(&cfg, b, "unblocked", NOW + 52, &second, problem) == FGO_OK && finish(second, &s, &ran) && s.outcome == FGO_OUTCOME_CLEAN);
    fgo_launcher_close(second);
    CHECK(fgo_launcher_last(&cfg, &last) == FGO_OK && !strcmp(last.slot, b));
    printf("launcher_core checks passed: %u (scratch %s)\n", checks, base);
    return 0;
}
