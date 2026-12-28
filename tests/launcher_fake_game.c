/* Stand-in for the PORTABLE runner in the launcher tests: same command line, same slot contract (FGO_PORTABLE_PROFILE_DIR,
   the slot's writer lock, exit code 4 when it is held), same evidence files (stderr lines, state/whole-boot.json,
   game-input-runtime.json). It contains no game. FGO_FAKE_GAME selects what it does:
     ok         runs, writes its report, exits 0
     exitfault  runs, reports a failed shutdown status without callback evidence, exits 1
     ownexit    reports guest exit(0) and an explicitly failed original exit callback, exits 1
     validationfault reports guest exit(0), successful callbacks/shutdown and run status 3, exits 1
     reportedfault reports guest exit(0) and successful callbacks/shutdown, then exits 1
     stopped    runs, reports an unsupported operation, exits 1
     nostart    fails before the "guest stream" line, exits 2
     crash      runs, then dies without a report
     inuse      reports a held slot the way the runner does, exits 4
   FGO_FAKE_REGISTER=1 registers a Master in the slot (through the owned codecs) before the end; FGO_FAKE_HOLD_MS waits. */
#define _CRT_SECURE_NO_WARNINGS
#include "profile_store.h"
#include "local_summon.h"
#include "card_pool.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static void nap(unsigned ms) { Sleep(ms); }
static void die(void) { TerminateProcess(GetCurrentProcess(), 0xC0000005u); }
#else
#include <signal.h>
#include <unistd.h>
static void nap(unsigned ms) { usleep(ms * 1000u); }
static void die(void) { raise(SIGKILL); }
#endif

static void write_text(const char *dir, const char *name, const char *text) {
    char path[4096]; FILE *f; snprintf(path, sizeof path, "%s/%s", dir, name);
    if ((f = fopen(path, "wb"))) { fputs(text, f); fclose(f); }
}
int main(int argc, char **argv) {
    if (test_card_pool(fgo_summon_catalog_set) != FGO_OK) return 2;
    const char *mode = getenv("FGO_FAKE_GAME"), *slot = getenv("FGO_PORTABLE_PROFILE_DIR"), *hold = getenv("FGO_FAKE_HOLD_MS"), *reg = getenv("FGO_FAKE_REGISTER");
    fgo_profile_lock *lock = NULL; fgo_profile_storage *store = NULL; fgo_arcade_storage storage; char seen[8192], report[1024];
    if (argc != 6 || strcmp(argv[1], "portable") || (strcmp(argv[2], "gl") && strcmp(argv[2], "vulkan"))) { fprintf(stderr, "usage: portable gl|vulkan image data session\n"); return 2; }
    if (!mode) mode = "ok";
    fprintf(stderr, "[0] created explicit data/state/cache/log roots\n"); fflush(stderr);
    if (!strcmp(mode, "nostart")) { fprintf(stderr, "the work image cannot be read: %s\n", argv[3]); return 2; }
    if (!strcmp(mode, "inuse")) { fprintf(stderr, "profile slot in use: another process holds the lock of \"%s\". No save was touched.\n", slot ? slot : ""); return 4; }
    if (!slot || !*slot) { fprintf(stderr, "no slot given\n"); return 2; }
    { fgo_status st = fgo_profile_lock_acquire(slot, &lock);
      if (st == FGO_UNAVAILABLE) { fprintf(stderr, "profile slot in use: another process holds the lock of \"%s\". No save was touched.\n", slot); return 4; }
      if (st != FGO_OK || fgo_profile_storage_open(slot, &store, &storage) != FGO_OK) { fprintf(stderr, "bad slot \"%s\"\n", slot); return 2; } }
    snprintf(seen, sizeof seen, "slot=%s\ngamepad=%s\nplay=%s\nsummon=%s\nbattle_fixture=%s\nterms_fixture=%s\nseed=%s\nperf=%s\ninput_config=%s\nframe_rate=%s\nimage=%s\ndata=%s\nrenderer=%s\nshader_cache=%s\nrender_mode=%s\nscaler=%s\n",
             slot, getenv("FGO_GAMEPAD") ? getenv("FGO_GAMEPAD") : "", getenv("FGO_PORTABLE_PLAY") ? getenv("FGO_PORTABLE_PLAY") : "",
             getenv("FGO_PORTABLE_LOCAL_SUMMON") ? getenv("FGO_PORTABLE_LOCAL_SUMMON") : "", getenv("FGO_PORTABLE_OWNED_BATTLE") ? "set" : "unset",
             getenv("FGO_PORTABLE_OWNED_TERMS") ? "set" : "unset", getenv("FGO_PORTABLE_MASTER_SEED") ? "set" : "unset", getenv("FGO_PERF") ? getenv("FGO_PERF") : "",
             getenv("FGO_INPUT_CONFIG") ? getenv("FGO_INPUT_CONFIG") : "", getenv("FGO_FRAME_RATE") ? "set" : "unset", argv[3], argv[4], argv[2], getenv("FGO_SHADER_CACHE") ? "set" : "unset",
             getenv("FGO_RENDER_MODE") ? getenv("FGO_RENDER_MODE") : "unset", getenv("FGO_VK_SCALER") ? getenv("FGO_VK_SCALER") : "unset");
    write_text(argv[5], "seen-env.txt", seen);
    write_text(argv[5], "seen-output-root.txt", getenv("FGO_OUTPUT_ROOT") ? getenv("FGO_OUTPUT_ROOT") : "");
    fprintf(stderr, "[0] services ready; runtime running\n[0] guest stream: native executor on a stand-in\n"); fflush(stderr);
    if (reg && !strcmp(reg, "1")) {
        int kept = 0; fgo_master_card card;
        if (fgo_local_master_save_provisional(&storage, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) != FGO_OK || fgo_summon_starter(4242, 1, &card) != FGO_OK ||
            fgo_local_master_register(&storage, &card, 1, &kept) != FGO_OK) { fprintf(stderr, "stand-in registration failed\n"); return 3; }
    }
    if (hold) nap((unsigned)strtoul(hold, NULL, 10));
    if (!strcmp(mode, "crash")) die();
    { const int validation = !strcmp(mode, "validationfault"), reported = !strcmp(mode, "reportedfault"), own = !strcmp(mode, "ownexit");
      const char *callbacks = own ? ",\"exitRegistered\":1729,\"exitCompleted\":1728,\"exitFailed\":1,\"failedExitCallbackRva\":4660"
                                  : validation || reported ? ",\"exitRegistered\":1729,\"exitCompleted\":1729,\"exitFailed\":0,\"failedExitCallbackRva\":0" : "";
      snprintf(report, sizeof report, "{\"version\":3,\"profile\":\"PORTABLE\",\"failureCategory\":\"ORDINARY_RUNTIME_BLOCKER\",\"failureSymbol\":\"%s\",\"runStatus\":%u,\"destroyStatus\":%u,"
               "\"loopPasses\":1234,\"streamPresents\":1200,\"modeMain\":2,\"modeSub\":8,\"abiViolations\":0,\"streamErrors\":0,\"gameErrorsRaised\":0,\"arcadeRequestsUnserved\":0%s}\n",
               !strcmp(mode, "stopped") ? "WS2_32.dll!#23" : "", validation ? 3u : 2u, !strcmp(mode, "ok") || validation || reported ? 0u : 2u, callbacks);
      if (own || validation || reported) write_text(argv[5], "boot_run.json", "{\n \"profile\": \"PORTABLE\",\n \"stop\": {\"kind\": \"ABORT\", \"detail\": \"exit(0) called by guest code (0x0)\", \"symbol\": \"\"}\n}\n"); }
    { char dir[4096]; snprintf(dir, sizeof dir, "%s/state", argv[5]); write_text(dir, "whole-boot.json", report); }
    write_text(argv[5], "game-input-runtime.json", "{\"playSession\":true,\"gamepad\":{\"backend\":\"sdl3\",\"device\":\"Stand-in Controller\",\"type\":\"none\"}}\n");
    fgo_profile_storage_close(store); fgo_profile_lock_release(lock);
    return !strcmp(mode, "ok") ? 0 : 1;
}
