/* What is shown over the game: guest_layer.inc against the Rust version (src/runtime-rs/src/guest/layer.rs). Two copies, each
 * with its own overlay, front end, controls and settings files, get the same keys, choices, images and devices; what they ask of
 * the game and of the device, the log, what is on the screen and the files must be the same. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>
#ifndef _WIN32
#define _putenv_s(name, value) setenv(name, value, 1)
#endif
typedef uint8_t u8; typedef uint32_t u32; typedef unsigned long long u64;
extern "C" {
#include "devices.h"
#include "settings_store.h"
}
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_layer_create old_create
#define fgo_layer_destroy old_destroy
#define fgo_layer_started old_started
#define fgo_layer_present old_present
#define fgo_layer_shown old_shown
#define fgo_layer_end old_end
#define fgo_layer_over old_over
#include <stdarg.h>
#define vsnprintf say
#include "guest_layer.inc"
#undef vsnprintf
#undef fgo_layer_create
#undef fgo_layer_destroy
#undef fgo_layer_started
#undef fgo_layer_present
#undef fgo_layer_shown
#undef fgo_layer_end
#undef fgo_layer_over
extern "C" {
fgo_layer *fgo_layer_create(const fgo_layer_host *);
void fgo_layer_destroy(fgo_layer *);
void fgo_layer_started(const fgo_layer *);
uint32_t fgo_layer_present(fgo_layer *, uint64_t, uint64_t);
void fgo_layer_shown(fgo_layer *, uint64_t);
void fgo_layer_end(const fgo_layer *, uint32_t);
uint32_t fgo_layer_over(const fgo_layer *);
}
namespace fs = std::filesystem;
static uint64_t state, differences, images, calls, measured, opened, changed, lost, ended;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static std::vector<std::string> notes[2]; static int who; static std::string folder[2];
static void note(const char *format, ...) {
    char t[3600]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); std::string s = t;
    for (size_t at; (at = s.find(folder[who])) != s.npos;) s.replace(at, folder[who].size(), "<folder>"); /* each has its own */
    notes[who].push_back(s);
}
/* the world, the same for both */
static u32 pass_number, rate, mode_known, unreadable, live, show_status, memory[4]; static uint64_t shown, now_ns, simulated; static fgo_scale_state scale; static fgo_overlay_target device;
static fgo_overlay *overlay[2]; static fgo_frontend *front[2]; static fgo_controls *controls[2]; static fgo_layer *layer[2]; static fgo_game_input keys[2]; static fgo_portable_input pointer[2]; static fgo_input *input[2];
static fgo_status f_list(void *, fgo_profile_info *out, uint32_t capacity, uint32_t *count) { *count = capacity ? 1 : 0; if (capacity) { memset(out, 0, sizeof *out); snprintf(out->id, sizeof out->id, "m-000000000001"); out->state = FGO_PROFILE_REGISTERED; snprintf(out->master_name, sizeof out->master_name, "Rin"); } return FGO_OK; }
static fgo_layer_host HOST = {
    [](const char *t) { note("%s", t); }, [](const char *t) { note("report %s", t); }, []() -> uint32_t { return pass_number; }, []() -> uint64_t { return shown; }, []() -> uint64_t { return now_ns; }, []() -> uint64_t { return 1790000000 + shown; },
    [](uint64_t *out) -> uint32_t { *out = simulated; return rate; },
    [](uint64_t at, void *to, uint32_t bytes) -> uint32_t { note("read %llx %u", (u64)at, bytes); if (unreadable) return 0; const u32 i = at == 0x141cb0a48 ? 0 : at == 0x141cb0a4c ? 1 : at == 0x141c50ab8 ? 2 : 3; memcpy(to, &memory[i], 4); return 1; },
    [](uint32_t *out) -> uint32_t { out[0] = 2; out[1] = pass_number % 7; return mode_known; }, [](fgo_scale_state *out) { *out = scale; },
    [](const fgo_scale_choice *c, const char *why) { note("select %u %u %u %u %s", c->mode, c->fps, c->min_percent, c->max_percent, why); },
    [](uint32_t v) -> fgo_status { note("volume %u", v); return v & 5 ? FGO_OK : FGO_UNAVAILABLE; }, [](uint32_t v) -> fgo_status { note("window %u", v); return v & 1 ? FGO_OK : FGO_INVALID; }, [](uint32_t a, uint32_t b, uint32_t c) { ++changed; note("upscale %u %u %u", a, b, c); },
    [](const fgo_overlay_frame *f, fgo_overlay_target *t) -> fgo_status { if (!f) { note("show nothing %d", t != nullptr); return FGO_OK; } note("show %u", f->count); for (u32 i = 0; i < f->count; ++i) note("layer %d %d %u %u %llu", f->layer[i].x, f->layer[i].y, f->layer[i].w, f->layer[i].h, (u64)f->layer[i].version); if (!show_status) *t = device; return (fgo_status)show_status; },
    [](const fgo_pointer_event *e) { note("touch %u %u %u", e->kind, e->x, e->y); }, []() -> uint32_t { return live; }, [] { note("leave"); },
    [](const char *platform, const char *build) -> fgo_frontend * { note("menu %s %s", platform, build); fgo_frontend_desc d = {}; d.platform = platform; d.build = build; d.profiles_root = "C:/none"; d.host.list = f_list; d.host.play = [](void *, const char *id, char *, size_t) -> fgo_status { note("play %s", id); return FGO_OK; };
        d.host.create = [](void *, char *) -> fgo_status { return FGO_IO_ERROR; }; d.host.remove = [](void *, const char *, char *, size_t) -> fgo_status { return FGO_IO_ERROR; }; d.host.session_ended = [](void *) {}; d.host.open_settings = [](void *) { note("settings"); if (overlay[who]) fgo_overlay_open_menu(overlay[who]); }; d.host.quit = [](void *) { note("menu quit"); }; return fgo_frontend_create(&d); },
    [](uint64_t now, uint32_t layers, uint32_t w, uint32_t h, fgo_overlay_frame *f) { note("draw %llu %u %u %u over %u", (u64)now, layers, w, h, f->count); if (layers && f->count < FGO_OVERLAY_LAYERS) f->layer[f->count++] = {1, 2, 3, 4, nullptr, 5}; },
    [] { note("quit"); }, [](uint32_t e) { note("cue %u", e); }};
static const fgo_controls_host CONTROLS = {[](const char *) {}, []() -> uint32_t { return pass_number; }, []() -> uint64_t { return shown; }, []() -> uint64_t { return now_ns; }, [](uint32_t code, uint32_t down) -> fgo_status { note("post %u %u", code, down); return FGO_OK; }, [](uint64_t, fgo_gamepad_state *) -> uint32_t { return 0; },
    [](uint32_t, const fgo_pointer_event *) -> uint32_t { return 0; }, [](uint64_t, const void *, uint32_t) -> uint32_t { return 1; }, nullptr, nullptr, nullptr, nullptr};
template <class F> static bool same(const char *what, u64 round, F call) {
    ++calls;
    for (who = 0; who < 2; ++who) { notes[who].clear(); call(who); char d[1800]; if (front[who]) { fgo_frontend_describe(front[who], d, sizeof d); note("%s", d); } if (overlay[who]) { fgo_overlay_describe(overlay[who], d, sizeof d); note("%s", d); note("external %d", fgo_overlay_menu_external(overlay[who])); } note("held %u", pointer[who].held); }
    if (notes[0] == notes[1] && !memcmp(&keys[0], &keys[1], sizeof keys[0])) return true;
    ++differences; printf("round %llu, pass %u, %s\n", round, pass_number, what); for (int i = 0; i < 2; ++i) for (auto &t : notes[i]) printf("  %s %s\n", i ? "Rust" : "C++ ", t.c_str());
    return false;
}
static std::string content(const std::string &path) { std::ifstream f(path, std::ios::binary); return f ? std::string(std::istreambuf_iterator<char>(f), {}) : "(none)"; }
static void scenario(u64 round) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any();
    pass_number = 1; shown = one_in(3) ? 0 : 520 + below(70); now_ns = 1000000000 + below(1000000000); simulated = 0; rate = one_in(2) ? 60 : 120; mode_known = 1; unreadable = 0; live = 0; show_status = 0; memset(&device, 0, sizeof device); snprintf(device.device, sizeof device.device, "GPU"); snprintf(device.api, sizeof device.api, "Vulkan 1.3"); snprintf(device.present_mode, sizeof device.present_mode, "fifo"); device.gpu_frame_ms = 5;
    const u32 files = below(5); const bool old_device = one_in(3), master = !one_in(3); const u32 loses = old_device ? below(60) : ~0u;
    fgo_settings s; fgo_settings_default(&s); s.volume = 5 * below(21); s.display_mode = below(3); s.render_scale_native = below(6); s.fps_overlay = below(4); s.upscaler = below(5); s.upscaler_quality = below(5); s.drs_target_fps = below(3) * 30; if (!fgo_settings_valid(&s)) { s.drs_target_fps = 0; s.render_scale_native = 0; s.upscaler_quality = 2; s.fps_overlay = 1; }
    /* what the launcher prepares from the settings, and what this device can do */
    for (const char *name : {"FGO_VK_SCALER", "FGO_VK_UPSCALER", "FGO_UPSCALER_QUALITY", "FGO_VK_UPSCALER_SHARPNESS", "FGO_VK_FSR_SHARPNESS", "FGO_VK_PRESENT", "FGO_FPS_OVERLAY"}) _putenv_s(name, "");
    if (!one_in(4)) fgo_settings_environment(&s, 0); if (one_in(3)) { static const char *const COUNTER[] = {"0", "1", "2", "3"}; _putenv_s("FGO_FPS_OVERLAY", COUNTER[below(4)]); } fgo_temporal_status can = {}; can.available = below(16); fgo_temporal_publish(&can);
    static const char *const EVERY[] = {nullptr, "", "0.05", " 1e-1x", "none", "2"}, *const ENABLED[] = {nullptr, "", "1", "0"}; HOST.statistics = EVERY[below(6)]; HOST.enabled = ENABLED[one_in(8) ? 3 : below(3)]; HOST.notice = one_in(3) ? "The last settings did not work." : nullptr; HOST.quit_label = one_in(4) ? nullptr : "Quit the game"; HOST.vulkan = !one_in(4); HOST.master = master; HOST.screens = below(3);
    fgo_game_bindings bindings; fgo_game_bindings_default(&bindings);
    for (int i = 0; i < 2; ++i) {
        const std::string ini = folder[i] + "/ingame.ini", cfg = folder[i] + "/launcher.cfg"; std::error_code e; fs::remove_all(folder[i], e); fs::create_directories(folder[i]);
        if (files > 1) fgo_settings_save(nullptr, &s, ini.c_str(), files > 2 ? cfg.c_str() : nullptr); if (files == 4) std::ofstream(ini, std::ios::binary | std::ios::app) << "\n[audio]\nvolume=many\n";
        fgo_input_snapshot first = {}; if (fgo_input_create(&input[i]) || fgo_input_feed(input[i], &first) || fgo_portable_input_init(&pointer[i], input[i], 1920, 1080) || fgo_game_input_init(&keys[i], nullptr)) { puts("no input"); ++differences; return; }
        fgo_controls_host c = CONTROLS; c.overlay = &overlay[i]; c.frontend = &front[i]; c.keys = &keys[i]; c.pointer = &pointer[i]; controls[i] = fgo_controls_create(&c); overlay[i] = nullptr; front[i] = nullptr; layer[i] = nullptr;
    }
    bool good = same("the start", round, [&](int i) {
        const std::string ini = folder[i] + "/ingame.ini", cfg = folder[i] + "/launcher.cfg"; HOST.settings = files ? ini.c_str() : files & 1 ? "" : nullptr; HOST.config = files > 2 ? cfg.c_str() : files ? "" : nullptr; HOST.controls = controls[i]; HOST.overlay = &overlay[i]; HOST.frontend = &front[i]; HOST.bindings = &bindings;
        layer[i] = i ? fgo_layer_create(&HOST) : old_create(&HOST); i ? fgo_layer_started(layer[1]) : old_started(layer[0]); });
    uint64_t ticks = one_in(3) ? 0 : 1000000 + below(1000000);
    for (u32 k = 0; k < 160 && good; ++k) {
        ++images; ++pass_number; simulated += below(3); now_ns += 1000000 + below(20000000); if (one_in(20)) { live = below(2); mode_known = below(2); unreadable = one_in(5); }
        if (one_in(5)) { memory[0] = below(4000); memory[1] = below(3000); const float f = (float)below(500) / 100; memcpy(&memory[2], &f, 4); if (one_in(6)) memory[2] = one_in(2) ? 0x7fc00000 : 0; memory[3] = below(2) * 256; scale = {below(6), below(8), below(4), (float)below(100) / 100, (float)below(100) / 100, 60, (float)below(200) / 10, (float)below(200) / 10, below(2000), below(1200)}; }
        if (one_in(30)) { device.view_width = 320 + below(1000); device.view_height = 200 + below(700); device.frame_width = 1280 + below(2); device.frame_height = 720; device.swap_width = 1920; device.swap_height = 1080; } device.presents = shown; device.gpu_frame_ms = one_in(20) ? -1.0f : (float)below(200) / 10;
        show_status = k >= loses ? FGO_UNAVAILABLE : one_in(40) ? FGO_DRIVER_ERROR : FGO_OK;
        if (front[0] && one_in(30)) { const u32 m = 1 + below(2); good = same("a mode", round, [&](int i) { fgo_frontend_game(front[i], now_ns, 1, m, 5); }); }
        if (good && one_in(4)) { static const u32 CODES[] = {FGO_KEY_F1, FGO_KEY_F2, FGO_KEY_ESCAPE, FGO_KEY_ENTER, FGO_KEY_DOWN, FGO_KEY_UP, FGO_KEY_RIGHT, FGO_KEY_LEFT, FGO_KEY_TAB, FGO_KEY_W}; const u32 code = CODES[below(10)]; for (u32 kind : {FGO_HOST_KEY_DOWN, FGO_HOST_KEY_UP}) if (good) { const fgo_host_input_event e = {kind, code}; good = same("a key", round, [&](int i) { fgo_controls_key(controls[i], &e); }); } }
        if (good && overlay[0] && !fgo_overlay_menu_open(overlay[0]) && one_in(20)) good = same("the settings", round, [&](int i) { fgo_overlay_open_menu(overlay[i]); });
        for (u32 n = 3; n && good && overlay[0] && fgo_overlay_menu_open(overlay[0]); --n) { const int what = one_in(4) ? (one_in(2) ? FGO_MENU_ACT_BUTTON : FGO_MENU_ACT_TAB) : one_in(12) ? (int)below(6) : FGO_MENU_ACT_ROW, index = (int)below(what == FGO_MENU_ACT_ROW ? 13 : what == FGO_MENU_ACT_BUTTON ? 2 : 5), dir = one_in(2) ? 1 : -1; good = same("a choice", round, [&](int i) { fgo_overlay_menu_action(overlay[i], what, index, dir); }); }
        /* the game's windows were not ready for the settings */ if (good && overlay[0] && one_in(150)) good = same("its own menu", round, [&](int i) { fgo_overlay_set_menu_external(overlay[i], 0); });
        if (good && overlay[0] && one_in(8)) { fgo_gamepad_state p = {}; p.connected = 1; p.left_trigger = one_in(2) ? 1.0f : 0.0f; p.right_x = 0.8f; p.buttons = one_in(3) ? FGO_PAD_A : 0; good = same("the gamepad", round, [&](int i) { fgo_gamepad_state out; fgo_overlay_pad(overlay[i], now_ns, &p, &out); note("%u", out.buttons); }); }
        const uint64_t begin = ticks + below(90000), end = begin + below(9000); u32 measure = 0;
        if (good) good = same("an image", round, [&](int i) { measure = i ? fgo_layer_present(layer[1], begin, 10000000) : old_present(layer[0], begin, 10000000); note("measure %u, over %u", measure, i ? fgo_layer_over(layer[1]) : old_over(layer[0])); }); ++shown; ticks = one_in(50) ? end + 100000 : end;
        if (good && !one_in(50)) good = same("shown", round, [&](int i) { i ? fgo_layer_shown(layer[1], end) : old_shown(layer[0], end); });
        measured += measure; opened += overlay[0] && fgo_overlay_menu_open(overlay[0]); lost += k == loses && !overlay[0];
    }
    const u32 returned = below(2); if (good) good = same("the end", round, [&](int i) { i ? fgo_layer_end(layer[1], returned) : old_end(layer[0], returned); });
    if (good) same("the close", round, [&](int i) { i ? fgo_layer_destroy(layer[1]) : old_destroy(layer[0]); note("%d %d", overlay[i] != nullptr, front[i] != nullptr); note("%s", content(folder[i] + "/ingame.ini").c_str()); note("%s", content(folder[i] + "/launcher.cfg").c_str()); });
    ended += files > 1; for (int i = 0; i < 2; ++i) { fgo_controls_destroy(controls[i]); fgo_input_destroy(input[i]); }
}
int main(int argc, char **argv) {
    _putenv_s("FGO_MENU_PAD", "0"); /* a gamepad in the game's own menus has no C++ version */
    const u64 first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 0) : 250;
    const fs::path home = fs::absolute(argv[0]).parent_path() / ("layer-compare-test-" + std::to_string(first)); for (int i = 0; i < 2; ++i) folder[i] = (home / (i ? "b" : "a")).generic_string();
    for (u64 n = first; n < first + count && differences < 5; ++n) scenario(n);
    fgo_layer_destroy(nullptr); fgo_layer_started(nullptr); fgo_layer_shown(nullptr, 1); fgo_layer_end(nullptr, 1); if (!fgo_layer_over(nullptr) || fgo_layer_present(nullptr, 1, 1) || fgo_layer_create(nullptr)) { puts("a null"); ++differences; }
    std::error_code e; fs::remove_all(home, e); if (argc > 3) for (auto &f : said) puts(f.c_str());
    printf("%llu images, %llu calls, %zu kinds of lines, %llu measured, %llu with the settings open, %llu upscalers, %llu overlays lost, %llu with files\n", images, calls, said.size(), measured, opened, changed, lost, ended);
    if (count >= 250 && !differences && (said.size() < 12 || measured < 5000 || changed < 100 || lost < 20)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
