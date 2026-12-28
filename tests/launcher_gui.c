/* The launcher's window, driven for real: the test builds an installation with a stand-in game and three slots, starts
   fgo-launcher.exe in its self-test mode (the real window, the real list, PLAY pressed through the button's own message)
   and reads what the window showed. Needs an interactive desktop session (it creates a window). */
#define _CRT_SECURE_NO_WARNINGS
#include "launcher_core.h"
#include "local_summon.h"
#include "card_pool.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <process.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"launcher_gui check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

static char report[16384];
/* select: a slot id, or NULL to let the launcher use the slot it remembers. _spawnl joins its arguments with spaces,
   so paths are passed quoted. */
static int run_launcher(const char *exe, const char *cfg, const char *out, const char *select, int click) {
    FILE *f; size_t n; intptr_t rc; static char qout[FGO_LAUNCHER_PATH + 2], qcfg[FGO_LAUNCHER_PATH + 2];
    snprintf(qout, sizeof qout, "\"%s\"", out); snprintf(qcfg, sizeof qcfg, "\"%s\"", cfg);
    remove(out);
    rc = !select ? _spawnl(_P_WAIT, exe, "fgo-launcher", "--selftest", qout, "--config", qcfg, click ? "--click-play" : NULL, NULL)
                 : _spawnl(_P_WAIT, exe, "fgo-launcher", "--selftest", qout, "--config", qcfg, "--select", select, click ? "--click-play" : NULL, NULL);
    if (rc != 0 || !(f = fopen(out, "rb"))) return 0;
    n = fread(report, 1, sizeof report - 1, f); fclose(f); report[n] = 0;
    return 1;
}
static int flip(const char *path) { FILE *f = fopen(path, "r+b"); int c; long n; if (!f) return 0; fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, n - 3, SEEK_SET); c = fgetc(f); fseek(f, n - 3, SEEK_SET); fputc(c ^ 0x5a, f); fclose(f); return 1; }

int main(int argc, char **argv) {
    if (test_card_pool(fgo_summon_catalog_set) != FGO_OK) return 2;
    unsigned checks = 0; static fgo_launcher_config cfg; char base[FGO_LAUNCHER_PATH], cfg_path[FGO_LAUNCHER_PATH], out[FGO_LAUNCHER_PATH], path[FGO_LAUNCHER_PATH];
    char a[FGO_PROFILE_ID_BYTES], b[FGO_PROFILE_ID_BYTES], c[FGO_PROFILE_ID_BYTES], line[160]; fgo_profile_info info; const uint64_t now = UINT64_C(1791849600);
    fgo_profile_storage *store = NULL; fgo_arcade_storage storage; fgo_master_card card; int kept = 0;
    if (argc != 4) { fprintf(stderr, "usage: launcher_gui_tests <absolute scratch directory> <stand-in game> <fgo-launcher.exe>\n"); return 2; }
    snprintf(base, sizeof base, "%s/run-%lld-%d", argv[1], (long long)time(NULL), (int)_getpid());
    memset(&cfg, 0, sizeof cfg);
    snprintf(cfg.runner, sizeof cfg.runner, "%s", argv[2]); snprintf(cfg.image, sizeof cfg.image, "%s", argv[2]);
    snprintf(cfg.data, sizeof cfg.data, "%s/data", base); CHECK(fgo_host_directory(cfg.data, 1) == FGO_OK);
    snprintf(cfg.sessions, sizeof cfg.sessions, "%s/sessions", base); snprintf(cfg.profiles, sizeof cfg.profiles, "%s/profiles", base); strcpy(cfg.gamepad, "auto");
    snprintf(cfg_path, sizeof cfg_path, "%s/launcher.cfg", base); snprintf(out, sizeof out, "%s/window.txt", base);
    CHECK(fgo_launcher_config_save(cfg_path, &cfg) == FGO_OK);

    /* an installation without slots: the window says so and PLAY is disabled */
    CHECK(run_launcher(argv[3], cfg_path, out, NULL, 0));
    CHECK(strstr(report, "window=FGO Arcade Portable Launcher\n") && strstr(report, "rows=0\n") && strstr(report, "play_enabled=0\n") && strstr(report, "No Master slots yet"));

    /* three slots: a registered Master, an empty slot with the same label, a damaged save */
    CHECK(fgo_profile_create(cfg.profiles, "Shiki", UINT64_C(0xbbbb00000001), now, a) == FGO_OK && fgo_profile_create(cfg.profiles, "Shiki", UINT64_C(0xbbbb00000002), now + 1, b) == FGO_OK);
    CHECK(fgo_profile_create(cfg.profiles, "Broken", UINT64_C(0xbbbb00000003), now + 2, c) == FGO_OK);
    CHECK(fgo_profile_dir(cfg.profiles, a, path) == FGO_OK && fgo_profile_storage_open(path, &store, &storage) == FGO_OK);
    CHECK(fgo_local_master_save_provisional(&storage, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) == FGO_OK && fgo_summon_starter(7, 1, &card) == FGO_OK && fgo_local_master_register(&storage, &card, 1, &kept) == FGO_OK);
    fgo_profile_storage_close(store); store = NULL;
    CHECK(fgo_profile_dir(cfg.profiles, c, path) == FGO_OK && fgo_profile_storage_open(path, &store, &storage) == FGO_OK);
    CHECK(fgo_local_master_save_provisional(&storage, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) == FGO_OK);
    fgo_profile_storage_close(store); store = NULL;
    snprintf(path, sizeof path, "%s/%s/save/arcade/master/blob.master.local.0.fgs", cfg.profiles, c); CHECK(flip(path));

    /* the window lists them; the selected Master is the one asked for; PLAY follows the selection's state */
    CHECK(run_launcher(argv[3], cfg_path, out, a, 0));
    CHECK(strstr(report, "rows=3\n") && strstr(report, "selected=0\n") && strstr(report, "play_enabled=1\n") && strstr(report, "backup_enabled=1\n"));
    snprintf(line, sizeof line, "row0=\xe3\x82\xb7\xe3\x82\xad|Shiki|Registered|1|%s\n", a); CHECK(strstr(report, line));
    snprintf(line, sizeof line, "|Shiki|Empty slot||%s\n", b); CHECK(strstr(report, line));
    snprintf(line, sizeof line, "|Broken|DAMAGED||%s\n", c); CHECK(strstr(report, line));
    CHECK(strstr(report, "1 owned, 0 issued digitally") && strstr(report, "status=Ready."));
    CHECK(run_launcher(argv[3], cfg_path, out, c, 0));
    CHECK(strstr(report, "selected=2\n") && strstr(report, "play_enabled=0\n") && strstr(report, "backup_enabled=0\n") && strstr(report, "DAMAGED: the Master record does not verify"));

    /* PLAY on the empty slot: the game is really started on that slot, and the window reports how it ended */
    _putenv_s("FGO_FAKE_GAME", "ok"); _putenv_s("FGO_FAKE_REGISTER", "1"); _putenv_s("FGO_FAKE_HOLD_MS", "200");
    CHECK(run_launcher(argv[3], cfg_path, out, b, 1));
    snprintf(line, sizeof line, "slot=%s\n", b);
    CHECK(strstr(report, "outcome=1\n") && strstr(report, "exit_code=0\n") && strstr(report, line) && strstr(report, "The game ran and closed normally.") && strstr(report, "Crash: no."));
    CHECK(strstr(report, "Controller: backend sdl3, device Stand-in Controller") && strstr(report, "play_enabled=1\n"));
    snprintf(line, sizeof line, "|Shiki|Registered|1|%s\n", b); CHECK(strstr(report, line));   /* the list was refreshed after the game */
    CHECK(fgo_profile_inspect(cfg.profiles, b, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && !info.in_use);
    CHECK(fgo_profile_inspect(cfg.profiles, a, &info) == FGO_OK && info.card_count == 1);       /* the other Master was not touched */
    { char *session = strstr(report, "session="); char seen[FGO_LAUNCHER_PATH + 32], want[FGO_LAUNCHER_PATH + 16]; FILE *f; size_t n; static char text[8192];
      CHECK(session != NULL); session += 8; *strchr(session, '\n') = 0;
      snprintf(seen, sizeof seen, "%s/seen-env.txt", session); CHECK((f = fopen(seen, "rb")) != NULL); n = fread(text, 1, sizeof text - 1, f); fclose(f); text[n] = 0;
      CHECK(fgo_profile_dir(cfg.profiles, b, path) == FGO_OK); snprintf(want, sizeof want, "slot=%s\n", path); CHECK(strstr(text, want) != NULL); }

    /* a crash is shown as a crash, a failed start as a failed start; the selection survives a restart of the launcher */
    _putenv_s("FGO_FAKE_GAME", "crash"); _putenv_s("FGO_FAKE_REGISTER", "");
    CHECK(run_launcher(argv[3], cfg_path, out, a, 1));
    CHECK(strstr(report, "outcome=5\n") && strstr(report, "Crash: yes.") && strstr(report, "stopped unexpectedly"));
    _putenv_s("FGO_FAKE_GAME", "nostart");
    CHECK(run_launcher(argv[3], cfg_path, out, a, 1));
    CHECK(strstr(report, "outcome=4\n") && strstr(report, "The game did not start") && strstr(report, "Start failed."));
    CHECK(fgo_profile_inspect(cfg.profiles, a, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && info.card_count == 1 && !info.in_use);   /* the save survived both */
    CHECK(fgo_launcher_config_load(cfg_path, &cfg) == FGO_OK && !strcmp(cfg.selected, a));
    /* reopened without a selection argument: the remembered slot and the last result are shown */
    CHECK(run_launcher(argv[3], cfg_path, out, NULL, 0));
    CHECK(strstr(report, "selected=0\n") && strstr(report, "The game did not start"));
    /* PLAY is disabled on the damaged slot: pressing it starts nothing */
    _putenv_s("FGO_FAKE_GAME", "ok");
    CHECK(run_launcher(argv[3], cfg_path, out, c, 1));
    CHECK(strstr(report, "play_enabled=0\n") && strstr(report, "The game did not start") && strstr(report, "messages=\n"));   /* still the previous result: no new launch */
    /* a missing game executable: the window says what is missing */
    snprintf(cfg.runner, sizeof cfg.runner, "%s/no-such-game.exe", base); cfg.selected[0] = 0; CHECK(fgo_launcher_config_save(cfg_path, &cfg) == FGO_OK);
    snprintf(path, sizeof path, "%s/sessions/last-launch.txt", base); remove(path);
    CHECK(run_launcher(argv[3], cfg_path, out, a, 0));
    CHECK(strstr(report, "cannot be started with the current settings") && strstr(report, "no-such-game.exe"));
    printf("launcher_gui checks passed: %u (scratch %s)\n", checks, base);
    return 0;
}
