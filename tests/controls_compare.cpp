/* The player's controls on their way: guest_controls.inc against the Rust version (src/runtime-rs/src/guest/controls.rs). Two
 * copies of the menu, the settings and the game's controls get the same keys, pointer, gamepad and scripts; what reaches the
 * game's record, the log and the state of all of them must be the same. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
#define fgo_controls_create old_create
#define fgo_controls_destroy old_destroy
#define fgo_controls_pointer old_pointer
#define fgo_controls_key old_key
#define fgo_controls_release old_release
#define fgo_controls_steps old_steps
#define fgo_controls_script old_script
#define fgo_controls_touch old_touch
#define fgo_controls_play old_play
#define fgo_controls_get old_get
#include <stdarg.h>
#define vsnprintf say
#include "guest_controls.inc"
#undef vsnprintf
#undef fgo_controls_create
#undef fgo_controls_destroy
#undef fgo_controls_pointer
#undef fgo_controls_key
#undef fgo_controls_release
#undef fgo_controls_steps
#undef fgo_controls_script
#undef fgo_controls_touch
#undef fgo_controls_play
#undef fgo_controls_get
extern "C" {
fgo_controls *fgo_controls_create(const fgo_controls_host *);
void fgo_controls_destroy(fgo_controls *);
void fgo_controls_pointer(void *, const fgo_pointer_event *);
void fgo_controls_key(void *, const fgo_host_input_event *);
void fgo_controls_release(fgo_controls *);
uint32_t fgo_controls_steps(const fgo_controls *);
void fgo_controls_script(fgo_controls *);
uint32_t fgo_controls_touch(fgo_controls *, uint64_t);
uint32_t fgo_controls_play(fgo_controls *, uint64_t);
void fgo_controls_get(const fgo_controls *, fgo_controls_facts *);
}
static uint64_t state, differences, passes, calls, moved, opened, menus, typed;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static float real(float a, float b) { return a + (b - a) * (float)below(1000001) / 1e6f; }
static std::vector<std::string> notes[2]; static int who; static u32 pass_number, taken, broken; static uint64_t shown, now_ns; static fgo_gamepad_state device; static bool has_device;
static void note(const char *format, ...) { if (who > 1) return; /* nothing is compared */ char t[3000]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); notes[who].push_back(t); }
static u8 records[2][0x150]; static fgo_controls *both[2]; static fgo_overlay *overlay[2]; static fgo_frontend *front[2]; static fgo_game_input keys[2]; static fgo_portable_input pointer[2]; static fgo_input *input[2];
static void press(int i, const fgo_pointer_event *e) { i ? fgo_controls_pointer(both[1], e) : old_pointer(both[0], e); }
static void push(int i, const fgo_host_input_event *e) { i ? fgo_controls_key(both[1], e) : old_key(both[0], e); }
static fgo_controls_host HOST = {
    [](const char *t) { note("%s", t); }, []() -> uint32_t { return pass_number; }, []() -> uint64_t { return shown; }, []() -> uint64_t { return now_ns; },
    [](uint32_t code, uint32_t down) -> fgo_status { note("post %x %u", code, down); return code & 1 ? FGO_OK : FGO_UNAVAILABLE; }, [](uint64_t now, fgo_gamepad_state *p) -> uint32_t { note("poll %llu", (u64)now); if (has_device) *p = device; return has_device; },
    [](uint32_t settings, const fgo_pointer_event *e) -> uint32_t { note("drawn %u %u %u %u", settings, e->kind, e->x, e->y); return taken >> settings & 1; },
    [](uint64_t at, const void *from, uint32_t bytes) -> uint32_t { note("write %llx %u", (u64)(at - (uint64_t)records[who]), bytes); if (bytes > 16) note("too much"); if (broken && !--broken) return 0; memcpy((void *)at, from, bytes); return 1; }, nullptr, nullptr, nullptr, nullptr};
template <class F> static bool same(const char *what, u64 round, F call) {
    const u32 was = broken; ++calls;
    for (who = 0; who < 2; ++who) { broken = was; notes[who].clear(); call(who); char d[1500]; if (front[who]) { fgo_frontend_describe(front[who], d, sizeof d); note("%s", d); } if (overlay[who]) { fgo_overlay_describe(overlay[who], d, sizeof d); note("%s", d); } }
    if (notes[0] == notes[1] && !memcmp(records[0], records[1], sizeof records[0]) && !memcmp(&keys[0], &keys[1], sizeof keys[0]) && !memcmp(pointer[0].queue, pointer[1].queue, sizeof pointer[0].queue) && pointer[0].count == pointer[1].count && pointer[0].held == pointer[1].held && pointer[0].events == pointer[1].events) return true;
    ++differences; printf("round %llu, pass %u, %s (record %d, keys %d)\n", round, pass_number, what, memcmp(records[0], records[1], sizeof records[0]), memcmp(&keys[0], &keys[1], sizeof keys[0])); for (int i = 0; i < 2; ++i) for (auto &t : notes[i]) printf("  %s %s\n", i ? "Rust" : "C++ ", t.c_str());
    return false;
}
static std::string made_script() { /* what a test may write, and what it should not */
    static const char *const KEYS[] = {"w", "f1", "e", "left_shift", "space", "nothing", "f2", "escape"}, *const PADS[] = {"a", "b", "x", "y", "back", "start", "l3", "r3", "lb", "rb", "up", "down", "left", "right", "none", "what"};
    std::string s; for (u32 i = 0, n = below(14); i < n; ++i) { char t[200]; const u32 at = 1 + below(250);
        switch (below(11)) { case 0: case 1: snprintf(t, sizeof t, "%u:key:%s%s", at, KEYS[below(8)], one_in(3) ? ":down" : one_in(2) ? ":up" : one_in(2) ? ":tap" : ""); break;
        case 2: snprintf(t, sizeof t, "%u:pad:%s+%s", at, PADS[below(16)], PADS[below(16)]); break; case 3: snprintf(t, sizeof t, "%u:pad:%s:%.2f,%.3f,-0.5,%d", at, PADS[below(16)], real(-1, 1), real(-1, 1), (int)below(2)); break; case 4: snprintf(t, sizeof t, "%u:pad%s", at, one_in(2) ? "" : ":none"); break;
        case 5: snprintf(t, sizeof t, "%u:padoff", at); break; case 6: snprintf(t, sizeof t, "%u:tap:%u:%u", at, below(70000), below(65536)); break; case 7: snprintf(t, sizeof t, "%u:text:%s", at, one_in(2) ? "Rin" : "a b"); break; case 8: snprintf(t, sizeof t, "%u:textx:30b7,0x30ad,0,41", at); break; case 9: snprintf(t, sizeof t, "%u:note", at); break;
        default: snprintf(t, sizeof t, "%s", one_in(3) ? "x" : one_in(2) ? "12:key" : one_in(2) ? "::" : "7:tap:5"); } s += t; if (i + 1 < n || one_in(3)) s += ";"; }
    return s;
}
static fgo_status f_list(void *, fgo_profile_info *out, uint32_t capacity, uint32_t *count) { *count = capacity ? 2 : 0; if (capacity > 1) { memset(out, 0, 2 * sizeof *out); snprintf(out[0].id, sizeof out[0].id, "m-000000000001"); out[0].state = FGO_PROFILE_REGISTERED; snprintf(out[0].master_name, sizeof out[0].master_name, "Rin"); snprintf(out[1].id, sizeof out[1].id, "m-000000000002"); } return FGO_OK; }
static void scenario(u64 round) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); shown = 0; pass_number = 1; now_ns = 1000000000 + below(1000000000); device = {}; has_device = false; taken = 0; broken = 0; memset(records, 0x5a, sizeof records);
    const u32 kind = below(5); const bool with_overlay = kind != 0 && kind != 3, with_front = kind > 1; const std::string script = one_in(3) ? "" : made_script(); _putenv_s("FGO_OVERLAY_SCRIPT", script.c_str()); const bool drawn = one_in(3);
    for (int i = 0; i < 2; ++i) {
        fgo_input_snapshot first = {}; if (fgo_input_create(&input[i]) || fgo_input_feed(input[i], &first) || fgo_portable_input_init(&pointer[i], input[i], 1920, 1080) || fgo_game_input_init(&keys[i], nullptr)) { puts("no input"); ++differences; return; } keys[i].bindings.pad_background = round & 1;
        HOST.overlay = &overlay[i]; HOST.frontend = &front[i]; HOST.keys = &keys[i]; HOST.pointer = &pointer[i]; overlay[i] = nullptr; front[i] = nullptr; both[i] = i ? fgo_controls_create(&HOST) : old_create(&HOST);
        if (with_overlay) { fgo_overlay_desc d = {}; d.platform = "PC"; d.build = "test"; d.upscalers_available = 1; fgo_settings_default(&d.initial); d.host.apply = [](void *, const fgo_settings *v, uint32_t what) { note("apply %u %u", what, v->volume); }; d.host.touch = [](void *u, const fgo_pointer_event *e) { note("touch %u", e->kind); fgo_portable_input_pointer_sink(u, e); }; d.host.user = &pointer[i];
            d.host.release_game_input = [](void *) { note("release"); who ? fgo_controls_release(both[1]) : old_release(both[0]); }; d.host.quit = [](void *) { note("quit"); }; overlay[i] = fgo_overlay_create(&d); if (drawn) fgo_overlay_set_menu_external(overlay[i], 1); }
        if (with_front) { fgo_frontend_desc d = {}; d.platform = "PC"; d.build = "test"; d.profiles_root = "C:/none"; d.host.list = f_list; d.host.play = [](void *, const char *id, char *, size_t) -> fgo_status { note("play %s", id); return FGO_OK; }; d.host.create = [](void *, char *) -> fgo_status { return FGO_IO_ERROR; }; d.host.remove = [](void *, const char *, char *, size_t) -> fgo_status { note("remove"); return FGO_IO_ERROR; }; d.host.session_ended = [](void *) { note("ended"); };
            d.host.open_settings = [](void *) { note("settings"); if (overlay[who]) fgo_overlay_open_menu(overlay[who]); }; d.host.quit = [](void *) { note("quit"); }; front[i] = fgo_frontend_create(&d); }
    }
    bool good = same("the steps", round, [&](int i) { note("%u", i ? fgo_controls_steps(both[1]) : old_steps(both[0])); });
    for (u32 k = 0, end = round % 50 == 7 ? 2500 : 400; k < end && good; ++k) /* the longest go past what the log is told */ {
        ++passes; if (!one_in(40)) ++pass_number; if (!one_in(6)) ++shown; now_ns += 16666667;
        /* the game goes on: a session, the title */ if (with_front && one_in(40)) { const u32 m = one_in(2) ? 1 : 2; good = same("a mode", round, [&](int i) { fgo_frontend_game(front[i], now_ns, 1, m, 5); }); }
        if (one_in(30)) taken = below(4); if (one_in(90)) has_device = !has_device; if (one_in(3)) { device.connected = !one_in(30); device.buttons = one_in(2) ? 0 : 1u << below(17); if (one_in(4)) device.buttons |= 1u << below(17); device.left_x = one_in(3) ? 0 : real(-1.2f, 1.2f); device.left_y = one_in(3) ? 0 : real(-1.2f, 1.2f); device.right_x = one_in(2) ? 0 : real(-1, 1); device.right_y = 0; device.left_trigger = one_in(3) ? real(0, 1) : 0; device.right_trigger = one_in(3) ? real(0, 1) : 0; if (one_in(40)) device.buttons = FGO_PAD_START; }
        for (u32 n = below(3); n && good; --n) { static const u32 CODES[] = {FGO_KEY_W, FGO_KEY_A, FGO_KEY_S, FGO_KEY_D, FGO_KEY_E, FGO_KEY_F1, FGO_KEY_F2, FGO_KEY_ESCAPE, FGO_KEY_MOUSE_RIGHT, FGO_KEY_SPACE, FGO_KEY_ENTER, FGO_KEY_DOWN}; const u32 what = one_in(30) ? FGO_HOST_FOCUS_LOST : one_in(15) ? FGO_HOST_FOCUS_GAINED : one_in(9) ? FGO_HOST_TEXT : below(2) ? FGO_HOST_KEY_DOWN : FGO_HOST_KEY_UP;
            const fgo_host_input_event e = {what, what == FGO_HOST_TEXT ? (one_in(5) ? (u32)FGO_KEY_F1 : 0x61u) : CODES[one_in(3) ? below(12) : below(4)]}; typed += what == FGO_HOST_TEXT; good = same("a key", round, [&](int i) { push(i, &e); }); }
        if (good && one_in(3)) { const fgo_pointer_event e = {1 + below(3), (uint16_t)below(65536), (uint16_t)below(65536)}; good = same("the pointer", round, [&](int i) { press(i, &e); }); }
        if (good && with_overlay && one_in(120)) good = same("the settings", round, [&](int i) { fgo_overlay_open_menu(overlay[i]); });
        if (good && one_in(60)) good = same("a release", round, [&](int i) { i ? fgo_controls_release(both[1]) : old_release(both[0]); });
        if (good) good = same("the script", round, [&](int i) { i ? fgo_controls_script(both[1]) : old_script(both[0]); });
        if (one_in(70)) broken = 1 + below(8); if (good) good = same("the touch", round, [&](int i) { note("%u", i ? fgo_controls_touch(both[1], (uint64_t)records[1]) : old_touch(both[0], (uint64_t)records[0])); });
        if (good) good = same("the controls", round, [&](int i) { note("%u", i ? fgo_controls_play(both[1], (uint64_t)records[1]) : old_play(both[0], (uint64_t)records[0])); fgo_controls_facts f; i ? fgo_controls_get(both[1], &f) : old_get(both[0], &f); note("%llu %llu %llu %llu %llu %llu %llu %llu %llu", (u64)f.lever, (u64)f.buttons, (u64)f.keyboard, (u64)f.gamepad, (u64)f.pressed[0], (u64)f.pressed[1], (u64)f.pressed[2], (u64)f.pressed[3], (u64)f.pressed[4]); }); broken = 0;
        if (with_overlay) opened += fgo_overlay_menu_open(overlay[0]) != 0; if (with_front) menus += fgo_frontend_visible(front[0]) != 0;
        /* the settings go away for good */ if (with_overlay && one_in(1500)) for (int i = 0; i < 2; ++i) { fgo_overlay_destroy(overlay[i]); overlay[i] = nullptr; } if (!overlay[0] && with_overlay) break;
    }
    fgo_controls_facts f; old_get(both[0], &f); moved += f.lever;
    for (int i = 0; i < 2; ++i) { i ? fgo_controls_destroy(both[1]) : old_destroy(both[0]); fgo_overlay_destroy(overlay[i]); overlay[i] = nullptr; fgo_frontend_destroy(front[i]); front[i] = nullptr; fgo_input_destroy(input[i]); }
}
int main(int argc, char **argv) {
    const u64 first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 0) : 600;
    for (u64 n = first; n < first + count && differences < 5; ++n) scenario(n);
    fgo_controls_destroy(nullptr); if (argc > 3) for (auto &f : said) puts(f.c_str());
    printf("%llu passes, %llu calls, %zu kinds of lines, %llu moving, %llu with the settings open, %llu with the menu, %llu typed\n", passes, calls, said.size(), moved, opened, menus, typed);
    if (count >= 600 && !differences && (said.size() < 2 || moved < 20000 || opened < 5000 || menus < 20000)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
