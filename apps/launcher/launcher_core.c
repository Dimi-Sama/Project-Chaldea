#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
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
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

/* ---- small helpers ---- */
static void say(char out[FGO_LAUNCHER_TEXT], const char *format, const char *a, const char *b) {
    if (out) snprintf(out, FGO_LAUNCHER_TEXT, format, a ? a : "", b ? b : "");
}
static int put(char *out, size_t capacity, const char *text) {
    return text && snprintf(out, capacity, "%s", text) < (int)capacity;
}
static int file_exists(const char *path, int directory) {
#ifdef _WIN32
    wchar_t wide[FGO_LAUNCHER_PATH]; DWORD a;
    if (!path || !*path || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, FGO_LAUNCHER_PATH)) return 0;
    a = GetFileAttributesW(wide);
    return a != INVALID_FILE_ATTRIBUTES && (!!(a & FILE_ATTRIBUTE_DIRECTORY)) == (!!directory);
#else
    struct stat info;
    return path && *path && !stat(path, &info) && (!!S_ISDIR(info.st_mode)) == (!!directory);
#endif
}
/* Whole text file, NUL terminated, read while another process may still be appending to it. */
static size_t read_text(const char *path, char *out, size_t capacity) {
    size_t n = 0;
#ifdef _WIN32
    wchar_t wide[FGO_LAUNCHER_PATH]; HANDLE h; DWORD got = 0;
    out[0] = 0;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, FGO_LAUNCHER_PATH)) return 0;
    h = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    { LARGE_INTEGER size; if (GetFileSizeEx(h, &size) && (uint64_t)size.QuadPart >= capacity) { LARGE_INTEGER at; at.QuadPart = size.QuadPart - (LONGLONG)(capacity - 1); SetFilePointerEx(h, at, NULL, FILE_BEGIN); } }
    if (ReadFile(h, out, (DWORD)(capacity - 1), &got, NULL)) n = got;
    CloseHandle(h);
#else
    FILE *f = fopen(path, "rb");
    out[0] = 0;
    if (!f) return 0;
    if (!fseek(f, 0, SEEK_END)) { long size = ftell(f); fseek(f, size >= (long)capacity ? size - (long)(capacity - 1) : 0, SEEK_SET); }
    n = fread(out, 1, capacity - 1, f); fclose(f);
#endif
    out[n] = 0;
    return n;
}
/* The first bytes of a text file. */
static size_t read_head(const char *path, char *out, size_t capacity) {
    uint64_t bytes = 0; FILE *f; size_t n;
    (void)bytes; out[0] = 0;
#ifdef _WIN32
    { wchar_t wide[FGO_LAUNCHER_PATH]; if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, FGO_LAUNCHER_PATH)) return 0; f = _wfopen(wide, L"rb"); }
#else
    f = fopen(path, "rb");
#endif
    if (!f) return 0;
    n = fread(out, 1, capacity - 1, f); fclose(f); out[n] = 0;
    return n;
}
/* The value of "key": in a flat JSON text: a number's digits or a string's content (no escapes are expected here). */
static int json_field(const char *text, const char *key, char *out, size_t capacity) {
    char needle[80]; const char *p; size_t n = 0;
    out[0] = 0;
    snprintf(needle, sizeof needle, "\"%s\":", key);
    if (!(p = strstr(text, needle))) return 0;
    p += strlen(needle);
    if (*p == '"') { for (++p; *p && *p != '"' && n + 1 < capacity; ++p) out[n++] = *p; }
    else for (; *p && *p != ',' && *p != '}' && *p != '\n' && n + 1 < capacity; ++p) out[n++] = *p;
    out[n] = 0;
    return 1;
}
static void last_lines(const char *text, unsigned lines, char *out, size_t capacity) {
    size_t n = strlen(text); const char *p = text + n; unsigned seen = 0; size_t o = 0;
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r')) --n;
    p = text + n;
    while (p > text) { if (p[-1] == '\n' && ++seen == lines) break; --p; }
    for (; p < text + n && o + 1 < capacity; ++p) out[o++] = *p == '\r' ? ' ' : *p == '\n' ? '|' : *p;
    out[o] = 0;
}

/* ---- configuration ---- */
int fgo_launcher_gamepad_valid(const char *name) {
    return name && (!strcmp(name, "auto") || !strcmp(name, "sdl3") || !strcmp(name, "xinput") || !strcmp(name, "none"));
}
int fgo_launcher_language_valid(const char *name) { return name && (!strcmp(name, "ja") || !strcmp(name, "en")); }
int fgo_launcher_renderer_valid(const char *name) { return name && (!strcmp(name, "gl") || !strcmp(name, "vulkan")); }
int fgo_launcher_render_mode_valid(const char *name) { return name && (!strcmp(name, "auto") || !strcmp(name, "hdtv720") || !strcmp(name, "wxga3") || !strcmp(name, "hdtv1080") || !strcmp(name, "wqhd") || !strcmp(name, "uhd")); }
int fgo_launcher_scaler_valid(const char *name) { return name && (!strcmp(name, "bilinear") || !strcmp(name, "fsr1")); }
static void parent(char *path) {
    size_t n = strlen(path);
    while (n > 3 && path[n - 1] != '/' && path[n - 1] != '\\') --n;
    if (n > 3) path[n - 1] = 0;
}
static int path_part_equal(const char *a,const char *b,size_t length) {
#ifdef _WIN32
    return !_strnicmp(a,b,length);
#else
    return !strncmp(a,b,length);
#endif
}
fgo_status fgo_launcher_config_default(const char *exe_dir, fgo_launcher_config *out) {
    char here[FGO_HOST_PATH_CAPACITY], root[FGO_HOST_PATH_CAPACITY], games[FGO_HOST_PATH_CAPACITY];
    if (!out || !exe_dir || fgo_host_root(exe_dir, here) != FGO_OK) return FGO_INVALID;
    memset(out, 0, sizeof *out);
    strcpy(root, here);
    char *build = NULL;
    for (char *p = root; *p; ++p) if (path_part_equal(p,"/build/",7)) build = p;
    if (build) *build = 0;  /* both build/phase3b/cmake and build/s106-windows */
    else { parent(root); parent(root); parent(root); } /* legacy layout */
    strcpy(games, root); parent(games); parent(games);                     /* <root>/../.. holds games/ in the development layout */
#ifdef _WIN32
    snprintf(out->runner, sizeof out->runner, "%s/runtime-diagnostic-boot.exe", here);
#else
    snprintf(out->runner, sizeof out->runner, "%s/runtime-diagnostic-boot", here);
#endif
    snprintf(out->image, sizeof out->image, "%s/games/fgo-arcade/work/FGOA_Cloud23333/App/ago.exe", games);
    snprintf(out->data, sizeof out->data, "%s/experiments/runtime-boot/data", root);
    snprintf(out->sessions, sizeof out->sessions, "%s/build/boot-p2", root);
    snprintf(out->profiles, sizeof out->profiles, "%s/build/play/profiles", root);
    strcpy(out->gamepad, "auto");
    strcpy(out->language, "ja");
    strcpy(out->renderer, "gl");
    return FGO_OK;
}
fgo_status fgo_launcher_config_load(const char *path, fgo_launcher_config *cfg) {
    static const char *const keys[] = { "runner", "image", "data", "sessions", "profiles", "input_config" };
    char text[8 * FGO_LAUNCHER_PATH]; uint64_t bytes = 0; fgo_status st; char *line;
    if (!path || !cfg) return FGO_INVALID;
    if ((st = fgo_host_save_read(path, text, sizeof text - 1, &bytes)) != FGO_OK) return st;
    text[bytes] = 0;
    for (line = text; line && *line; ) {
        char *end = strchr(line, '\n'), *eq; char *fields[6];
        if (end) *end = 0;
        { size_t n = strlen(line); if (n && line[n - 1] == '\r') line[n - 1] = 0; }
        fields[0] = cfg->runner; fields[1] = cfg->image; fields[2] = cfg->data; fields[3] = cfg->sessions; fields[4] = cfg->profiles; fields[5] = cfg->input_config;
        if ((eq = strchr(line, '=')) && line[0] != '#') {
            *eq = 0;
            for (unsigned k = 0; k < 6; ++k) if (!strcmp(line, keys[k]) && strlen(eq + 1) < FGO_LAUNCHER_PATH) strcpy(fields[k], eq + 1);
            if (!strcmp(line, "gamepad") && fgo_launcher_gamepad_valid(eq + 1)) strcpy(cfg->gamepad, eq + 1);
            if (!strcmp(line, "selected") && (!eq[1] || fgo_profile_id_valid(eq + 1))) strcpy(cfg->selected, eq + 1);
            if (!strcmp(line, "developer")) cfg->developer = !strcmp(eq + 1, "1");
            if (!strcmp(line, "language") && fgo_launcher_language_valid(eq + 1)) strcpy(cfg->language, eq + 1);
            if (!strcmp(line, "renderer") && fgo_launcher_renderer_valid(eq + 1)) strcpy(cfg->renderer, eq + 1);
            if (!strcmp(line, "render_mode") && (!eq[1] || fgo_launcher_render_mode_valid(eq + 1))) strcpy(cfg->render_mode, eq + 1);
            if (!strcmp(line, "scaler") && (!eq[1] || fgo_launcher_scaler_valid(eq + 1))) strcpy(cfg->scaler, eq + 1);
        }
        line = end ? end + 1 : NULL;
    }
    return FGO_OK;
}
fgo_status fgo_launcher_config_save(const char *path, const fgo_launcher_config *cfg) {
    char text[8 * FGO_LAUNCHER_PATH]; int n;
    if (!path || !cfg || !fgo_launcher_gamepad_valid(cfg->gamepad) || (cfg->language[0] && !fgo_launcher_language_valid(cfg->language)) || (cfg->renderer[0] && !fgo_launcher_renderer_valid(cfg->renderer)) ||
        (cfg->render_mode[0] && !fgo_launcher_render_mode_valid(cfg->render_mode)) || (cfg->scaler[0] && !fgo_launcher_scaler_valid(cfg->scaler)) || (cfg->selected[0] && !fgo_profile_id_valid(cfg->selected))) return FGO_INVALID;
    n = snprintf(text, sizeof text, "# FGO Arcade Portable launcher settings (apps/launcher/launcher_core.h)\nrunner=%s\nimage=%s\ndata=%s\nsessions=%s\nprofiles=%s\ninput_config=%s\ngamepad=%s\nselected=%s\ndeveloper=%u\nlanguage=%s\nrenderer=%s\nrender_mode=%s\nscaler=%s\n",
                 cfg->runner, cfg->image, cfg->data, cfg->sessions, cfg->profiles, cfg->input_config, cfg->gamepad, cfg->selected, cfg->developer ? 1u : 0u, cfg->language[0] ? cfg->language : "ja", cfg->renderer[0] ? cfg->renderer : "gl",
                 cfg->render_mode, cfg->scaler);
    if (n <= 0 || (size_t)n >= sizeof text) return FGO_INVALID;
    { const char *const values[] = { cfg->runner, cfg->image, cfg->data, cfg->sessions, cfg->profiles, cfg->input_config };
      for (unsigned k = 0; k < 6; ++k) for (const char *p = values[k]; *p; ++p) if ((unsigned char)*p < 0x20) return FGO_INVALID; }   /* one value per line */
    return fgo_host_save_replace(path, text, (uint64_t)n);
}
fgo_status fgo_launcher_config_check(const fgo_launcher_config *cfg, char problem[FGO_LAUNCHER_TEXT]) {
    char normal[FGO_HOST_PATH_CAPACITY];
    if (problem) problem[0] = 0;
    if (!cfg) return FGO_INVALID;
    if (!file_exists(cfg->runner, 0)) { say(problem, "The game executable is missing: %s%s", cfg->runner, ""); return FGO_UNAVAILABLE; }
    if (!file_exists(cfg->image, 0)) { say(problem, "The original game image is missing: %s%s", cfg->image, ""); return FGO_UNAVAILABLE; }
    if (!file_exists(cfg->data, 1)) { say(problem, "The game's data directory is missing: %s%s", cfg->data, ""); return FGO_UNAVAILABLE; }
    if (fgo_host_root(cfg->sessions, normal) != FGO_OK) { say(problem, "The sessions directory is not an absolute path: %s%s", cfg->sessions, ""); return FGO_INVALID; }
    if (fgo_host_root(cfg->profiles, normal) != FGO_OK) { say(problem, "The profiles directory is not an absolute path: %s%s", cfg->profiles, ""); return FGO_INVALID; }
    if (!fgo_launcher_gamepad_valid(cfg->gamepad)) { say(problem, "Unknown gamepad backend \"%s\"%s", cfg->gamepad, ""); return FGO_INVALID; }
    if (cfg->input_config[0] && !file_exists(cfg->input_config, 0)) { say(problem, "The input bindings file is missing: %s%s", cfg->input_config, ""); return FGO_UNAVAILABLE; }
    return FGO_OK;
}

/* ---- launch ---- */
struct fgo_launch {
    fgo_launch_status status;
    char sessions[FGO_LAUNCHER_PATH];
    int running_seen, ended;
#ifdef _WIN32
    HANDLE process;
#else
    pid_t pid;
#endif
};
static fgo_launch *alive;   /* one game per launcher process */
static void conclude(fgo_launch *l, uint32_t code);

/* Session directories are named in local time, like the sessions scripts/play-portable.sh creates. */
static void stamp(uint64_t now_unix, char out[16]) {
    time_t t = (time_t)now_unix; struct tm tm;
#ifdef _WIN32
    if (localtime_s(&tm, &t)) memset(&tm, 0, sizeof tm);
#else
    if (!localtime_r(&t, &tm)) memset(&tm, 0, sizeof tm);
#endif
    snprintf(out, 16, "%04d%02d%02d-%02d%02d%02d", (tm.tm_year + 1900) % 10000, (tm.tm_mon + 1) % 100, tm.tm_mday % 100, tm.tm_hour % 100, tm.tm_min % 100, tm.tm_sec % 100);
}
/* Variables the launcher decides; anything else is inherited. Fixtures of the test suite are never passed on. */
static const char *const CLEARED[] = { "FGO_PORTABLE_OWNED_CLICK", "FGO_PORTABLE_OWNED_TERMS", "FGO_PORTABLE_OWNED_RETURNING", "FGO_PORTABLE_OWNED_BATTLE",
    "FGO_PORTABLE_OWNED_TAPS", "FGO_PORTABLE_OWNED_GP_OPTION",
    "FGO_PORTABLE_MASTER_SEED", "FGO_PORTABLE_PLAY", "FGO_PORTABLE_LOCAL_SUMMON", "FGO_BOOT_FRAMES", "FGO_BOOT_STARTUP_PASSES", "FGO_BOOT_UNWIND_SELFTEST",
    "FGO_PORTABLE_PROFILE_DIR", "FGO_PORTABLE_PROFILES_ROOT", "FGO_PC_FRONTEND", "FGO_GAMEPAD", "FGO_INPUT_CONFIG", "FGO_PERF", "FGO_LANGUAGE", "FGO_SHADER_CACHE", "FGO_RENDERER_FALLBACK", "FGO_RENDER_MODE", "FGO_VK_SCALER",
    "FGO_OUTPUT_ROOT", /* derive it from this launch's sessions, never from an unrelated inherited session */
    "FGO_FRAME_RATE" /* diagnostic only: any rate but the original 60 Hz changes the game's speed (whole_boot.cpp pacing) */ };
enum { CLEARED_COUNT = sizeof CLEARED / sizeof *CLEARED, SET_MAX = 15 };
typedef struct { const char *name; char value[FGO_LAUNCHER_PATH]; } assignment;
static unsigned environment(const fgo_launcher_config *cfg, const char *slot_dir, assignment set[SET_MAX]) {
    unsigned n = 0;
    /* Packaged runners and POSIX share <output>/build/boot-p2/<session>.
       Legacy source-tree configurations retain the compiled checkout default. */
    char sessions[FGO_LAUNCHER_PATH];
    if (fgo_host_root(cfg->sessions, sessions) == FGO_OK) {
        const char *suffix = "/build/boot-p2";
        size_t length = strlen(sessions), tail = strlen(suffix);
        if (length > tail && path_part_equal(sessions + length - tail, suffix, tail)) {
            sessions[length - tail] = 0;
            set[n].name = "FGO_OUTPUT_ROOT"; strcpy(set[n++].value, sessions);
        }
    }
    set[n].name = "FGO_PORTABLE_PLAY"; strcpy(set[n++].value, "1");
    set[n].name = "FGO_PORTABLE_LOCAL_SUMMON"; strcpy(set[n++].value, "1");
    set[n].name = "FGO_BOOT_FRAMES"; strcpy(set[n++].value, "0");
    set[n].name = "FGO_BOOT_STARTUP_PASSES"; strcpy(set[n++].value, "0");
    set[n].name = "FGO_BOOT_UNWIND_SELFTEST"; strcpy(set[n++].value, "0");
    /* a slot: that Master for the whole process; none: the in-game main menu (PC front end) chooses among the slots of the root */
    if (slot_dir && *slot_dir) { set[n].name = "FGO_PORTABLE_PROFILE_DIR"; put(set[n++].value, FGO_LAUNCHER_PATH, slot_dir); }
    else { char root[FGO_HOST_PATH_CAPACITY]; if (fgo_host_root(cfg->profiles, root) == FGO_OK) { set[n].name = "FGO_PORTABLE_PROFILES_ROOT"; put(set[n++].value, FGO_LAUNCHER_PATH, root); } }
    set[n].name = "FGO_GAMEPAD"; put(set[n++].value, FGO_LAUNCHER_PATH, cfg->gamepad);
    if (cfg->input_config[0]) { set[n].name = "FGO_INPUT_CONFIG"; put(set[n++].value, FGO_LAUNCHER_PATH, cfg->input_config); }
    if (cfg->developer) { set[n].name = "FGO_PERF"; strcpy(set[n++].value, "1"); }
    set[n].name = "FGO_LANGUAGE"; strcpy(set[n++].value, fgo_launcher_language_valid(cfg->language) ? cfg->language : "ja");
    /* Vulkan: translated shaders and the driver's pipeline data are kept between sessions next to the sessions directory */
    if (!strcmp(cfg->renderer, "vulkan") && cfg->sessions[0]) { set[n].name = "FGO_SHADER_CACHE"; snprintf(set[n++].value, FGO_LAUNCHER_PATH, "%s/shader-cache", cfg->sessions); }
    if (fgo_launcher_render_mode_valid(cfg->render_mode)) { set[n].name = "FGO_RENDER_MODE"; strcpy(set[n++].value, cfg->render_mode); }
    /* presentation scaling exists in the Vulkan renderer only */
    if (!strcmp(cfg->renderer, "vulkan") && fgo_launcher_scaler_valid(cfg->scaler)) { set[n].name = "FGO_VK_SCALER"; strcpy(set[n++].value, cfg->scaler); }
    return n;
}

#ifdef _WIN32
static int widen(const char *in, wchar_t *out, int capacity) { return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in, -1, out, capacity) != 0; }
static void backslashes(char *p) { for (; *p; ++p) if (*p == '/') *p = '\\'; }
static HANDLE inheritable(const char *path) {
    wchar_t wide[FGO_LAUNCHER_PATH]; SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    if (!widen(path, wide, FGO_LAUNCHER_PATH)) return INVALID_HANDLE_VALUE;
    return CreateFileW(wide, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}
static wchar_t *environment_block(const assignment *set, unsigned count) {
    wchar_t *all = GetEnvironmentStringsW(), *block, *o; const wchar_t *p; size_t chars = 0;
    if (!all) return NULL;
    for (p = all; *p; p += wcslen(p) + 1) chars += wcslen(p) + 1;
    block = malloc((chars + (size_t)count * (FGO_LAUNCHER_PATH + 64) + 2) * sizeof *block);
    if (!block) { FreeEnvironmentStringsW(all); return NULL; }
    o = block;
    for (p = all; *p; p += wcslen(p) + 1) {
        int skip = 0;
        for (unsigned k = 0; k < CLEARED_COUNT && !skip; ++k) {
            wchar_t name[64]; size_t n;
            widen(CLEARED[k], name, 64); n = wcslen(name);
            skip = !_wcsnicmp(p, name, n) && p[n] == L'=';
        }
        if (!skip) { wcscpy(o, p); o += wcslen(p) + 1; }
    }
    for (unsigned k = 0; k < count; ++k) {
        wchar_t name[64], value[FGO_LAUNCHER_PATH];
        if (!widen(set[k].name, name, 64) || !widen(set[k].value, value, FGO_LAUNCHER_PATH)) continue;
        o += swprintf(o, FGO_LAUNCHER_PATH + 64, L"%ls=%ls", name, value) + 1;
    }
    *o = 0;
    FreeEnvironmentStringsW(all);
    return block;
}
static fgo_status spawn(fgo_launch *l, const fgo_launcher_config *cfg, const char *session, const assignment *set, unsigned count) {
    char runner[FGO_LAUNCHER_PATH], image[FGO_LAUNCHER_PATH], data[FGO_LAUNCHER_PATH], dir[FGO_LAUNCHER_PATH], out_path[FGO_LAUNCHER_PATH], err_path[FGO_LAUNCHER_PATH];
    char command[5 * FGO_LAUNCHER_PATH]; static wchar_t wide_command[5 * FGO_LAUNCHER_PATH]; wchar_t wide_runner[FGO_LAUNCHER_PATH], *block;
    STARTUPINFOW si; PROCESS_INFORMATION pi; HANDLE out, err; BOOL ok;
    put(runner, sizeof runner, cfg->runner); put(image, sizeof image, cfg->image); put(data, sizeof data, cfg->data); put(dir, sizeof dir, session);
    backslashes(runner); backslashes(image); backslashes(data); backslashes(dir);
    snprintf(out_path, sizeof out_path, "%s/stdout.txt", session); snprintf(err_path, sizeof err_path, "%s/stderr.txt", session);
    snprintf(command, sizeof command, "\"%s\" portable %s \"%s\" \"%s\" \"%s\"", runner, fgo_launcher_renderer_valid(cfg->renderer) ? cfg->renderer : "gl", image, data, dir);
    if (!widen(command, wide_command, 5 * FGO_LAUNCHER_PATH) || !widen(runner, wide_runner, FGO_LAUNCHER_PATH)) return FGO_INVALID;
    out = inheritable(out_path); err = inheritable(err_path);
    block = environment_block(set, count);
    if (out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE || !block) {
        if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
        if (err != INVALID_HANDLE_VALUE) CloseHandle(err);
        free(block); return FGO_IO_ERROR;
    }
    memset(&si, 0, sizeof si); si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = out; si.hStdError = err; si.hStdInput = NULL;
    ok = CreateProcessW(wide_runner, wide_command, NULL, NULL, TRUE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, block, NULL, &si, &pi);
    CloseHandle(out); CloseHandle(err); free(block);
    if (!ok) return FGO_IO_ERROR;
    CloseHandle(pi.hThread);
    l->process = pi.hProcess;
    return FGO_OK;
}
static int exited(fgo_launch *l, uint32_t *code) {
    DWORD value = 0;
    if (WaitForSingleObject(l->process, 0) != WAIT_OBJECT_0) return 0;
    GetExitCodeProcess(l->process, &value); *code = value;
    return 1;
}
static void release(fgo_launch *l) { if (l->process) CloseHandle(l->process); l->process = NULL; }
#else
/* Not built or run on Linux yet: the same contract with fork / exec, kept so that the front end has nothing to change. */
static fgo_status spawn(fgo_launch *l, const fgo_launcher_config *cfg, const char *session, const assignment *set, unsigned count) {
    char out_path[FGO_LAUNCHER_PATH], err_path[FGO_LAUNCHER_PATH]; pid_t pid;
    snprintf(out_path, sizeof out_path, "%s/stdout.txt", session); snprintf(err_path, sizeof err_path, "%s/stderr.txt", session);
    pid = fork();
    if (pid < 0) return FGO_IO_ERROR;
    if (!pid) {
        int out = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600), err = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (out < 0 || err < 0) _exit(126);
        dup2(out, 1); dup2(err, 2);
        for (unsigned k = 0; k < CLEARED_COUNT; ++k) unsetenv(CLEARED[k]);
        for (unsigned k = 0; k < count; ++k) setenv(set[k].name, set[k].value, 1);
        execl(cfg->runner, cfg->runner, "portable", fgo_launcher_renderer_valid(cfg->renderer) ? cfg->renderer : "gl", cfg->image, cfg->data, session, (char *)NULL);
        _exit(127);
    }
    l->pid = pid;
    return FGO_OK;
}
static int exited(fgo_launch *l, uint32_t *code) {
    int status = 0;
    if (!l->pid || waitpid(l->pid, &status, WNOHANG) != l->pid) return 0;
    *code = WIFEXITED(status) ? (uint32_t)WEXITSTATUS(status) : 128u + (uint32_t)WTERMSIG(status);
    l->pid = 0;
    return 1;
}
static void release(fgo_launch *l) { (void)l; }
#endif

/* The game without a Master: the in-game main menu (src/runtime/frontend) lists the slots of cfg->profiles, binds the one the
   player chooses (with the same backup-before-session rule) and releases it when the game's session ends. Vulkan only (the menu
   is drawn by the in-game overlay's compositor). */
static fgo_status start_menu(const fgo_launcher_config *cfg, const char *session_name, uint64_t now_unix, fgo_launch **out, char problem[FGO_LAUNCHER_TEXT]) {
    fgo_launch *l; char sessions[FGO_HOST_PATH_CAPACITY], session[FGO_LAUNCHER_PATH], sub[FGO_LAUNCHER_PATH], name[64]; assignment set[SET_MAX]; unsigned count;
    if (strcmp(cfg->renderer, "vulkan")) { say(problem, "The in-game main menu needs the Vulkan renderer (Settings, Graphics).%s%s", "", ""); return FGO_INVALID; }
    if (fgo_host_directory(cfg->profiles, 1) != FGO_OK) { say(problem, "The profiles folder cannot be created: %s%s", cfg->profiles, ""); return FGO_IO_ERROR; }
    if (session_name && *session_name) {
        if (strlen(session_name) >= sizeof name - 16) { say(problem, "The session name is too long.%s%s", "", ""); return FGO_INVALID; }
        for (const char *p = session_name; *p; ++p)
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) { say(problem, "A session name uses letters, digits, '-' and '_'.%s%s", "", ""); return FGO_INVALID; }
        snprintf(name, sizeof name, "%s", session_name);
    } else stamp(now_unix, name);
    if (fgo_host_root(cfg->sessions, sessions) != FGO_OK) return FGO_INVALID;
    if (snprintf(session, sizeof session, "%s/portable-play-%s", sessions, name) >= (int)sizeof session) return FGO_INVALID;
    if (!(session_name && *session_name)) {
        char base_name[32]; snprintf(base_name, sizeof base_name, "%s", name);
        for (unsigned n = 2; n < 100 && (file_exists(session, 1) || file_exists(session, 0)); ++n) {
            snprintf(name, sizeof name, "%s-%u", base_name, n);
            snprintf(session, sizeof session, "%s/portable-play-%s", sessions, name);
        }
    }
    if (file_exists(session, 1) || file_exists(session, 0)) { say(problem, "A session named %s exists already.%s", name, ""); return FGO_UNAVAILABLE; }
    if (!(l = calloc(1, sizeof *l))) return FGO_UNAVAILABLE;
    for (unsigned k = 0; k < 3; ++k) {
        static const char *const parts[] = { "state", "cache", "log" };
        snprintf(sub, sizeof sub, "%s/%s", session, parts[k]);
        if (fgo_host_directory(sub, 1) != FGO_OK) { free(l); say(problem, "The session directory cannot be created: %s%s", session, ""); return FGO_IO_ERROR; }
    }
    count = environment(cfg, "", set);
    if (spawn(l, cfg, session, set, count) != FGO_OK) { free(l); say(problem, "The game process could not be created: %s%s", cfg->runner, ""); return FGO_IO_ERROR; }
    l->status.phase = FGO_LAUNCH_STARTING;
    put(l->status.session_dir, sizeof l->status.session_dir, session);
    put(l->sessions, sizeof l->sessions, sessions);
    snprintf(l->status.summary, sizeof l->status.summary, "Starting the game (main menu)...");
    alive = l; *out = l;
    return FGO_OK;
}
fgo_status fgo_launcher_start(const fgo_launcher_config *cfg, const char *slot, const char *session_name, uint64_t now_unix,
                              fgo_launch **out, char problem[FGO_LAUNCHER_TEXT]) {
    fgo_profile_info info; fgo_launch *l; fgo_status st; char slot_dir[FGO_LAUNCHER_PATH], sessions[FGO_HOST_PATH_CAPACITY], session[FGO_LAUNCHER_PATH], sub[FGO_LAUNCHER_PATH], name[64];
    assignment set[SET_MAX]; unsigned count;
    if (problem) problem[0] = 0;
    if (!out) return FGO_INVALID;
    *out = NULL;
    if (alive && !alive->ended) {
        uint32_t code;
        if (!exited(alive, &code)) { say(problem, "A game started by this launcher is still running.%s%s", "", ""); return FGO_UNAVAILABLE; }
        conclude(alive, code);
    }
    if ((st = fgo_launcher_config_check(cfg, problem)) != FGO_OK) return st;
    if (!slot || !*slot) return start_menu(cfg, session_name, now_unix, out, problem);
    if (!fgo_profile_id_valid(slot)) { say(problem, "\"%s\" is not a slot id.%s", slot, ""); return FGO_INVALID; }
    st = fgo_profile_inspect(cfg->profiles, slot, &info);
    if (st == FGO_UNAVAILABLE) { say(problem, "There is no slot %s in %s.", slot, cfg->profiles); return FGO_UNAVAILABLE; }
    if (st != FGO_OK) { say(problem, "The slot %s cannot be read.%s", slot, ""); return st; }
    if (info.state == FGO_PROFILE_DAMAGED) { say(problem, "The save of slot %s is damaged and was not started: %s. Its files were left as they are; restore a backup into a new slot.", slot, info.problem); return FGO_INVALID; }
    if (info.in_use) { say(problem, "Slot %s is in use by a running game. Close that game first.%s", slot, ""); return FGO_UNAVAILABLE; }
    if (session_name && *session_name) {
        if (strlen(session_name) >= sizeof name - 16) { say(problem, "The session name is too long.%s%s", "", ""); return FGO_INVALID; }
        for (const char *p = session_name; *p; ++p)
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) { say(problem, "A session name uses letters, digits, '-' and '_'.%s%s", "", ""); return FGO_INVALID; }
        snprintf(name, sizeof name, "%s", session_name);
    } else stamp(now_unix, name);
    if (fgo_host_root(cfg->sessions, sessions) != FGO_OK || fgo_profile_dir(cfg->profiles, slot, slot_dir) != FGO_OK) return FGO_INVALID;
    if (snprintf(session, sizeof session, "%s/portable-play-%s", sessions, name) >= (int)sizeof session) return FGO_INVALID;
    if (!(session_name && *session_name)) {      /* a time-stamp name that is taken (two starts in one second) gets a number */
        char base_name[32]; snprintf(base_name, sizeof base_name, "%s", name);
        for (unsigned n = 2; n < 100 && (file_exists(session, 1) || file_exists(session, 0)); ++n) {
            snprintf(name, sizeof name, "%s-%u", base_name, n);
            snprintf(session, sizeof session, "%s/portable-play-%s", sessions, name);
        }
    }
    if (file_exists(session, 1) || file_exists(session, 0)) { say(problem, "A session named %s exists already.%s", name, ""); return FGO_UNAVAILABLE; }
    if (!(l = calloc(1, sizeof *l))) return FGO_UNAVAILABLE;
    /* The save as it is before the game touches it, when it changed since the newest backup. */
    if (info.state == FGO_PROFILE_REGISTERED || info.state == FGO_PROFILE_PROVISIONAL) {
        st = fgo_profile_backup_changed(cfg->profiles, slot, "auto", now_unix, l->status.backup);
        if (st != FGO_OK) { free(l); say(problem, "The backup of slot %s before the session failed; nothing was started.%s", slot, ""); return st == FGO_UNAVAILABLE ? FGO_UNAVAILABLE : FGO_IO_ERROR; }
    }
    for (unsigned k = 0; k < 3; ++k) {
        static const char *const parts[] = { "state", "cache", "log" };
        snprintf(sub, sizeof sub, "%s/%s", session, parts[k]);
        if (fgo_host_directory(sub, 1) != FGO_OK) { free(l); say(problem, "The session directory cannot be created: %s%s", session, ""); return FGO_IO_ERROR; }
    }
    count = environment(cfg, slot_dir, set);
    if ((st = spawn(l, cfg, session, set, count)) != FGO_OK) { free(l); say(problem, "The game process could not be created: %s%s", cfg->runner, ""); return FGO_IO_ERROR; }
    l->status.phase = FGO_LAUNCH_STARTING;
    put(l->status.session_dir, sizeof l->status.session_dir, session); put(l->status.slot, sizeof l->status.slot, slot);
    put(l->sessions, sizeof l->sessions, sessions);
    snprintf(l->status.summary, sizeof l->status.summary, "Starting the game on slot %s...", slot);
    alive = l; *out = l;
    return FGO_OK;
}

static void remember(const fgo_launch *l) {
    char path[FGO_LAUNCHER_PATH], text[4 * FGO_LAUNCHER_TEXT + FGO_LAUNCHER_PATH]; const fgo_launch_status *s = &l->status; int n;
    snprintf(path, sizeof path, "%s/last-launch.txt", l->sessions);
    n = snprintf(text, sizeof text, "outcome=%u\nexit_code=%u\nslot=%s\nsession=%s\nsummary=%s\ndetail=%s\ngamepad=%s\nbackup=%s\n",
                 (unsigned)s->outcome, s->exit_code, s->slot, s->session_dir, s->summary, s->detail, s->gamepad, s->backup);
    if (n > 0 && (size_t)n < sizeof text) fgo_host_save_replace(path, text, (uint64_t)n);
}
static void conclude(fgo_launch *l, uint32_t code) {
    static char report[65536], errors[16384], input[8192]; char path[FGO_LAUNCHER_PATH], value[160], symbol[160], passes[32], presents[32], main_mode[16], sub_mode[16];
    char abi[16], stream[16], game[16], unserved[16], destroy[16], run_status[16];
    char registered[32], completed[32], failed[32], failed_callback[32];
    int callback_failed, callbacks_completed; fgo_launch_status *s = &l->status; size_t have;
    s->phase = FGO_LAUNCH_ENDED; s->exit_code = code; l->ended = 1;
    snprintf(path, sizeof path, "%s/stderr.txt", s->session_dir); read_text(path, errors, sizeof errors);
    snprintf(path, sizeof path, "%s/state/whole-boot.json", s->session_dir); have = read_text(path, report, sizeof report);
    snprintf(path, sizeof path, "%s/game-input-runtime.json", s->session_dir);
    if (read_text(path, input, sizeof input)) { char backend[32], device[96];
        json_field(input, "backend", backend, sizeof backend); json_field(input, "device", device, sizeof device);
        snprintf(s->gamepad, sizeof s->gamepad, "backend %s, device %s", backend[0] ? backend : "?", device[0] ? device : "none"); }
    if (code == 4 && strstr(errors, "profile slot in use")) {
        s->outcome = FGO_OUTCOME_SLOT_IN_USE;
        snprintf(s->summary, sizeof s->summary, "Not started: slot %s is in use by another game. No save was touched.", s->slot);
        last_lines(errors, 2, s->detail, sizeof s->detail);
    } else if (!have) {
        s->outcome = l->running_seen ? FGO_OUTCOME_CRASHED : FGO_OUTCOME_START_FAILED;
        snprintf(s->summary, sizeof s->summary, l->running_seen ? "The game stopped unexpectedly (exit code %u) and wrote no session report." : "The game did not start (exit code %u).", code);
        last_lines(errors, 4, s->detail, sizeof s->detail);
        if (!s->detail[0]) snprintf(s->detail, sizeof s->detail, "The process wrote no diagnostics.");
    } else {
        json_field(report, "failureSymbol", symbol, sizeof symbol); json_field(report, "loopPasses", passes, sizeof passes);
        json_field(report, "streamPresents", presents, sizeof presents); json_field(report, "modeMain", main_mode, sizeof main_mode);
        json_field(report, "modeSub", sub_mode, sizeof sub_mode); json_field(report, "abiViolations", abi, sizeof abi);
        json_field(report, "streamErrors", stream, sizeof stream); json_field(report, "gameErrorsRaised", game, sizeof game);
        json_field(report, "arcadeRequestsUnserved", unserved, sizeof unserved); json_field(report, "destroyStatus", destroy, sizeof destroy);
        json_field(report, "runStatus", run_status, sizeof run_status);
        json_field(report, "exitRegistered", registered, sizeof registered); json_field(report, "exitCompleted", completed, sizeof completed);
        json_field(report, "exitFailed", failed, sizeof failed); json_field(report, "failedExitCallbackRva", failed_callback, sizeof failed_callback);
        callback_failed = failed[0] && strtoull(failed, NULL, 10) > 0;
        callbacks_completed = registered[0] && completed[0] && !strcmp(failed, "0") && !strcmp(registered, completed);
        (void)value;
        if (symbol[0]) {
            s->outcome = FGO_OUTCOME_STOPPED;
            snprintf(s->summary, sizeof s->summary, "The game ran and stopped at an operation the runtime does not support yet: %s.", symbol);
        } else if (code == 0) {
            s->outcome = FGO_OUTCOME_CLEAN;
            snprintf(s->summary, sizeof s->summary, "The game ran and closed normally.");
        } else {
            /* A pre-runtime-destroy report and guest exit(0) do not identify the cause of a nonzero process result.
               Original callback failures require explicit teardown evidence. */
            static char run[8192]; int own_exit;
            snprintf(path, sizeof path, "%s/boot_run.json", s->session_dir);
            own_exit = read_head(path, run, sizeof run) && strstr(run, "exit(0) called by guest code") != NULL;
            s->outcome = FGO_OUTCOME_PLAYED_EXIT_FAULT;
            if (callback_failed) snprintf(s->summary, sizeof s->summary, "The game ran%s. Its session report identifies a failed original exit callback (process exit code %u).",
                own_exit ? " and ended through its own exit" : "", code);
            else if (own_exit && callbacks_completed && !strcmp(run_status, "3"))
                snprintf(s->summary, sizeof s->summary, "The game ended through its own exit and all original exit callbacks completed, but the runtime reported a failure (process exit code %u).", code);
            else if (own_exit && callbacks_completed)
                snprintf(s->summary, sizeof s->summary, "The game ended through its own exit and its report records all original exit callbacks completed. The process returned error code %u; see the session diagnostics.", code);
            else if (destroy[0] && strcmp(destroy, "0"))
                snprintf(s->summary, sizeof s->summary, "The game ran, but runtime shutdown reported an error (process exit code %u). See the session diagnostics.", code);
            else snprintf(s->summary, sizeof s->summary, "The game ran and wrote a session report, but the process returned error code %u. See the session diagnostics.", code);
        }
        snprintf(s->detail, sizeof s->detail, "passes %s, frames %s, mode %s/%s, ABI violations %s, stream errors %s, game errors %s, unserved requests %s, run status %s, shutdown status %s, exit callbacks %s/%s (failed %s), failed callback RVA %s",
                 passes, presents, main_mode, sub_mode, abi, stream, game, unserved, run_status[0] ? run_status : "unknown", destroy[0] ? destroy : "unknown",
                 completed[0] ? completed : "unknown", registered[0] ? registered : "unknown", failed[0] ? failed : "unknown", failed_callback[0] ? failed_callback : "unknown");
    }
    remember(l);
}
fgo_status fgo_launcher_poll(fgo_launch *l, fgo_launch_status *out) {
    uint32_t code = 0;
    if (!l || !out) return FGO_INVALID;
    if (!l->ended) {
        if (!l->running_seen) {
            static char errors[16384]; char path[FGO_LAUNCHER_PATH];
            snprintf(path, sizeof path, "%s/stderr.txt", l->status.session_dir);
            if (read_text(path, errors, sizeof errors) && strstr(errors, "guest stream:")) {
                l->running_seen = 1; l->status.phase = FGO_LAUNCH_RUNNING;
                snprintf(l->status.summary, sizeof l->status.summary, "The game is running on slot %s.", l->status.slot);
            }
        }
        if (exited(l, &code)) conclude(l, code);
    }
    *out = l->status;
    return FGO_OK;
}
void fgo_launcher_close(fgo_launch *l) {
    if (!l) return;
    if (alive == l) { uint32_t code; if (l->ended || exited(l, &code)) alive = NULL; }
    if (alive != l) { release(l); free(l); }   /* a launch that is still alive stays owned by the launcher process */
}
fgo_status fgo_launcher_last(const fgo_launcher_config *cfg, fgo_launch_status *out) {
    char sessions[FGO_HOST_PATH_CAPACITY], path[FGO_LAUNCHER_PATH], text[4 * FGO_LAUNCHER_TEXT + FGO_LAUNCHER_PATH]; uint64_t bytes = 0; char *line;
    if (!cfg || !out || fgo_host_root(cfg->sessions, sessions) != FGO_OK) return FGO_INVALID;
    snprintf(path, sizeof path, "%s/last-launch.txt", sessions);
    if (fgo_host_save_read(path, text, sizeof text - 1, &bytes) != FGO_OK) return FGO_UNAVAILABLE;
    text[bytes] = 0; memset(out, 0, sizeof *out); out->phase = FGO_LAUNCH_ENDED;
    for (line = text; line && *line; ) {
        char *end = strchr(line, '\n'), *eq; if (end) *end = 0;
        if ((eq = strchr(line, '='))) { *eq++ = 0;
            if (!strcmp(line, "outcome")) out->outcome = (fgo_launch_outcome)strtoul(eq, NULL, 10);
            else if (!strcmp(line, "exit_code")) out->exit_code = (uint32_t)strtoul(eq, NULL, 10);
            else if (!strcmp(line, "slot")) put(out->slot, sizeof out->slot, eq);
            else if (!strcmp(line, "session")) put(out->session_dir, sizeof out->session_dir, eq);
            else if (!strcmp(line, "summary")) put(out->summary, sizeof out->summary, eq);
            else if (!strcmp(line, "detail")) put(out->detail, sizeof out->detail, eq);
            else if (!strcmp(line, "gamepad")) put(out->gamepad, sizeof out->gamepad, eq);
            else if (!strcmp(line, "backup")) put(out->backup, sizeof out->backup, eq); }
        line = end ? end + 1 : NULL;
    }
    return FGO_OK;
}
