/* The PC's menus as windows of the game: guest_windows.inc against the Rust version (src/runtime-rs/src/guest/windows.rs).
 * Each has its own menu, settings and game; the game's 2D code is played by a small one here, which gives out nodes and parts,
 * counts who holds them and knows where they are. Every call to it with its arguments, what is written into its objects, the
 * log and the state of the menus must be the same; at the end nothing may be held any more. */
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
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef unsigned long long u64;
extern "C" {
#include "devices.h"
#include "settings_store.h"
}
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_windows_mode old_mode
#define fgo_windows_create old_create
#define fgo_windows_destroy old_destroy
#define fgo_windows_event old_event
#define fgo_windows_pointer old_pointer
#define fgo_windows_external old_external
#define fgo_windows_pass old_pass
#define fgo_windows_shutdown old_shutdown
#include <stdarg.h>
#define vsnprintf say
#include "../src/guest/boot/pcui/guest_windows.inc"
#undef vsnprintf
#undef fgo_windows_mode
#undef fgo_windows_create
#undef fgo_windows_destroy
#undef fgo_windows_event
#undef fgo_windows_pointer
#undef fgo_windows_external
#undef fgo_windows_pass
#undef fgo_windows_shutdown
extern "C" {
uint32_t fgo_windows_mode(void);
fgo_windows *fgo_windows_create(const fgo_windows_host *);
void fgo_windows_destroy(fgo_windows *);
void fgo_windows_event(fgo_windows *, uint32_t);
uint32_t fgo_windows_pointer(fgo_windows *, uint32_t, const fgo_pointer_event *);
uint32_t fgo_windows_external(const fgo_windows *);
void fgo_windows_pass(fgo_windows *, void *);
void fgo_windows_shutdown(fgo_windows *, void *);
}
static uint64_t state, differences, passes, calls, asked, shown_settings, naming, acted, held_at_end;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static u32 mix(u32 a, u32 b) { u32 h = (a * 0x9e3779b1u) ^ (b + 0x7f4a7c15u) * 0x85ebca6bu; h ^= h >> 15; h *= 0xc2b2ae35u; return h ^ h >> 13; }
static std::string notes[2]; static int who; static u32 pass_number, ready, has_layers, loads_at, ends, lost_places, seed; static uint64_t now_ns;
static void note(const char *format, ...) { char t[3000]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); notes[who] += t; notes[who] += '\n'; }
/* ---- the game's 2D code */
struct Thing { u8 bytes[0x60]; u32 parent, place, uses, mark; float x, y; u32 node, pad; };
static_assert(sizeof(Thing) == 0x80, "a thing's size");
static const u32 THINGS = 40000; static Thing *things[2]; static u32 used[2]; static int held[2]; static u32 numbers[2];
static u32 index_of(u64 at) { const u64 d = at - (u64)things[who]; return at && d < sizeof(Thing) * THINGS ? (u32)(d / sizeof(Thing)) : ~0u; }
static u64 make(u32 uses) { if (used[who] + 1 >= THINGS) { puts("too many things"); exit(3); } Thing &t = things[who][++used[who]]; memset((void *)&t, 0, sizeof t); t.uses = uses; ++held[who]; return (u64)&t; }
static Thing &thing(u64 at) { static Thing none; const u32 i = index_of(at); if (i == ~0u) { note("not a thing"); memset((void *)&none, 0, sizeof none); return none; } if (!things[who][i].uses) note("%u is gone", i); return things[who][i]; }
static void places(u32 node, float *x, float *y) { *x = *y = 0; for (int n = 0; node && n < 20; ++n) { const Thing &t = things[who][node]; if (t.mark) { *x += t.x; *y += t.y; return; } if (t.place) { float v[2]; memcpy(&v[0], things[who][t.place].bytes + 0x34, 4); memcpy(&v[1], things[who][t.place].bytes + 0x44, 4); *x += v[0]; *y += v[1]; } node = t.parent; } }
/* what the arguments are. h: a handle, o: one to fill, v: a text, r: a set's numbers, f: to be filled, t: what takes touches, a: an address in a thing, n: a number, c: a C string, s: 16 bytes */
struct Known { u64 at; const char *args; };
static const Known KNOWN[] = {{0x179720, "f"}, {0x17c060, "rv"}, {0x17b620, "r"}, {0x1797a0, "r"}, {0x17c170, "qfn"}, {0x179760, "r"}, {0x229a60, "o"}, {0x22f620, "hn"}, {0x228160, "ho"}, {0x22fa90, "hv"}, {0x22f6f0, "hn"}, {0x226cc0, "h"}, {0x230660, "ho"}, {0x22b320, "nn"}, {0x2288e0, "hn"}, {0x22f020, "h"},
    {0x3cdef0, "ho"}, {0x226e80, "h"}, {0x222670, "ho"}, {0x22c870, "hrvsnn"}, {0x230230, "hn"}, {0x22d930, "a"}, {0x226a40, "h"}, {0x2227e0, "ho"}, {0x22c9f0, "havn"}, {0x226a60, "h"}, {0x3cdd80, "ho"}, {0x22f7c0, "hnnnn"}, {0x22fb80, "hn"}, {0x22fb50, "hn"}, {0x22fd90, "hv"}, {0x226e40, "h"}, {0x225c20, "t"}, {0x22bff0, "trvnnn"}, {0x2269d0, "t"},
    {0x2282d0, "oarvvtn"}, {0x3cdc10, "ho"}, {0x2231e0, "ho"}, {0x225b70, "oa"}, {0x22c640, "hhhvnn"}, {0x226960, "h"}, {0x226dd0, "h"}, {0x226a20, "h"}, {0x22f780, "hn"}, {0xd327e0, "cnn"}, {0x2314b0, "a"}};
static uint64_t game(void *cpu, uint64_t function, const uint64_t *a, uint32_t count, const float *real, uint32_t vector) {
    const char *kinds = nullptr; for (auto &k : KNOWN) if (k.at == function) kinds = k.args; char t[256]; std::string &out = notes[who]; ++calls; if (cpu != (void *)0x1234) note("not the processor");
    snprintf(t, sizeof t, "%llx", (u64)function); out += t; if (!kinds || strlen(kinds) != count) { note(" is not known with %u arguments", count); return 0; }
    for (u32 i = 0; i < count; ++i) { const u64 v = a[i]; out += ' ';
        switch (kinds[i]) { case 'h': case 'o': { const u64 at = *(u64 *)v; snprintf(t, sizeof t, "%c%d", kinds[i], (int)index_of(at)); break; } case 'v': { const char *const *s = (const char *const *)v; if (s[1] - s[0] > 1500 || s[1] < s[0]) { snprintf(t, sizeof t, "a wrong text"); break; } out += '"'; out.append(s[0], s[1]); if (*s[1]) out += "...no end"; snprintf(t, sizeof t, "\""); break; }
        case 'r': snprintf(t, sizeof t, "%llx", *(u64 *)v); break; case 'q': snprintf(t, sizeof t, "%x", *(u32 *)v); break; case 'f': snprintf(t, sizeof t, "%d", (int)(v & 7)); break; case 't': snprintf(t, sizeof t, v ? "%llx %d" : "none", v ? *(u64 *)v : 0, (int)(v & 15)); break;
        case 'a': snprintf(t, sizeof t, "%d+%u", (int)index_of(v), index_of(v) == ~0u ? 0 : (u32)((v - (u64)things[who]) % sizeof(Thing))); break; case 'c': snprintf(t, sizeof t, "%s", (const char *)v); break; case 's': snprintf(t, sizeof t, "%llx %llx %d", ((u64 *)v)[0], ((u64 *)v)[1], (int)(v & 15)); break; default: snprintf(t, sizeof t, "%llx", v); } out += t; }
    if (real) { snprintf(t, sizeof t, " %g in %u", *real, vector); out += t; } out += '\n';
    auto give = [&](int i, u64 what) { *(u64 *)a[i] = what; }; auto of = [&](int i) -> Thing & { return thing(*(u64 *)a[i]); };
    switch (function) {
    case 0x179720: *(u64 *)a[0] = (u64)++numbers[who] << 32 | 77; return 0; case 0x17b620: return 0x500 | (pass_number >= loads_at + numbers[who] % 2); case 0x17c170: *(u64 *)a[1] = (u64)*(u32 *)a[0] << 8 | 1; return 0;
    case 0x229a60: give(0, make(1)); return 0; case 0x22f620: { Thing &n = of(0); *(u16 *)(n.bytes + 0x1a) = (u16)a[1]; *(u64 *)(n.bytes + 0x10) = a[1] != 0; return 0; }
    case 0x228160: { Thing &p = of(0); u16 &n = *(u16 *)(p.bytes + 0x18); if (n >= *(u16 *)(p.bytes + 0x1a)) note("no room for a child"); ++n; const u64 c = make(2); *(u64 *)(thing(c).bytes + 8) = 1; thing(c).parent = index_of(*(u64 *)a[0]); give(1, c); return 0; }
    case 0x230660: { Thing &n = of(0); *(u64 *)(n.bytes + 8) = 0; n.parent = 0; give(1, *(u64 *)a[0]); ++held[who]; return 0; }
    case 0x226cc0: case 0x226e80: case 0x226a40: case 0x226a60: case 0x226e40: case 0x226960: case 0x226dd0: case 0x226a20: { Thing &n = of(0); if (n.uses) --n.uses; --held[who]; return 0; }
    case 0x3cdef0: case 0x222670: case 0x2227e0: case 0x3cdd80: case 0x3cdc10: case 0x2231e0: { const u64 c = make(2); Thing &part = thing(c); Thing &n = of(0); part.node = index_of(*(u64 *)a[0]); *(u64 *)(part.bytes + 0x18) = *(u64 *)a[0]; if (function == 0x3cdef0) n.place = index_of(c); if (function == 0x222670) *(u64 *)(part.bytes + 0x58) = mix(seed, index_of(c)) % 5 != 0; give(1, c); return 0; }
    case 0x22c9f0: { Thing &part = of(0); Thing &n = things[who][part.node]; const char *const *m = (const char *const *)a[2]; const std::string mark(m[0], m[1]); n.mark = 1; n.x = 960; n.y = mark == "p_btn_center_c" ? 860.0f : mark == "p_win_title_c" ? 180.0f : 530.0f; return 0; }
    case 0x225c20: *(u64 *)a[0] = ++numbers[who]; ++held[who]; return 0; case 0x2269d0: --held[who]; return 0; case 0x225b70: give(0, make(1)); return 0;
    case 0x2282d0: { const u64 n = make(1); --held[who]; thing(n).mark = 1; thing(n).x = 1480; thing(n).y = 170; const u64 c = make(2); *(u64 *)(thing(c).bytes + 0x18) = n; give(0, c); return 0; }
    case 0x22d930: return 0xf0 | (mix(pass_number, seed) % ends == 0); case 0x22b320: return 0xab00000000ull | (a[0] * 100 + a[1]);
    case 0x2314b0: { static float m[2][12]; const u32 i = index_of(a[0]); if (i == ~0u || mix(pass_number, i) % lost_places == 0) return 0; places(i, &m[who][3], &m[who][7]); return (u64)m[who]; } }
    return 0;
}
/* ---- the menus */
static fgo_windows *windows[2]; static fgo_overlay *overlay[2]; static fgo_frontend *front[2];
static void tell(uint32_t e) { note("cue %u", e); who ? fgo_windows_event(windows[1], e) : old_event(windows[0], e); }
static fgo_status f_list(void *, fgo_profile_info *out, uint32_t capacity, uint32_t *count) { static const u32 HOW[] = {0, 1, 3, 9}; const u32 n = HOW[seed % 4]; *count = n; for (u32 i = 0; i < n && i < capacity; ++i) { memset(&out[i], 0, sizeof out[i]); snprintf(out[i].id, sizeof out[i].id, "m-%012u", i + 1); out[i].state = i % 3 == 2 ? FGO_PROFILE_EMPTY : FGO_PROFILE_REGISTERED; if (i % 3 != 2) snprintf(out[i].master_name, sizeof out[i].master_name, i % 2 ? "\xe8\x97\xa4\xe4\xb8\xb8" : "Rin"); } return FGO_OK; }
static const fgo_windows_host HOST = {[](const char *t) { note("%s", t); }, []() -> uint32_t { return pass_number; }, []() -> uint64_t { return now_ns; }, game, []() -> uint32_t { return has_layers; }, &ready, nullptr, nullptr};
template <class F> static bool same(const char *what, u64 round, F call) {
    for (who = 0; who < 2; ++who) { notes[who].clear(); call(who); char d[1800]; if (front[who]) { fgo_frontend_describe(front[who], d, sizeof d); note("%s", d); } if (overlay[who]) { fgo_overlay_describe(overlay[who], d, sizeof d); note("%s external %d", d, fgo_overlay_menu_external(overlay[who])); }
        note("%u external, %d held, %u made", who ? fgo_windows_external(windows[1]) : old_external(windows[0]), held[who], used[who]);
        u32 h = 0; for (u32 i = 1; i <= used[who]; ++i) { const Thing &t = things[who][i]; if (t.uses) for (u32 k = 0x28; k < 0x58; k += 4) h = (h ^ *(const u32 *)(t.bytes + k)) * 0x01000193u + (h >> 17); } note("written %08x", h); }
    if (notes[0] == notes[1]) return true;
    ++differences; size_t at = 0; while (at < notes[0].size() && at < notes[1].size() && notes[0][at] == notes[1][at]) ++at; const size_t from = notes[0].rfind('\n', at > 300 ? at - 300 : 0) + 1;
    printf("round %llu, pass %u, %s, at %zu\n--- C++\n%s\n--- Rust\n%s\n", round, pass_number, what, at, notes[0].substr(from, 900).c_str(), notes[1].substr(from, 900).c_str()); return false;
}
static void set(const char *name, std::initializer_list<const char *> values, u32 often) { _putenv_s(name, one_in(often) ? values.begin()[below((u32)values.size())] : ""); }
static void scenario(u64 round) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); seed = below(1u << 30); pass_number = 1000 + below(1000); now_ns = 1000000000 + below(1000000000); ready = one_in(2); has_layers = !one_in(3); loads_at = one_in(8) ? ~0u - 10 : pass_number + below(40); ends = one_in(6) ? 1000000 : 1 + below(12); lost_places = one_in(4) ? 5 : 1000000;
    _putenv_s("FGO_PC_UI_HOME", "0"); /* the main menu over the title picture has no C++ version */
    const u32 kind = round % 12; _putenv_s("FGO_PC_UI", kind == 1 ? "gallery" : kind == 2 ? "poc" : kind == 3 ? "overlay" : kind == 4 ? "am2d" : ""); set("FGO_PC_UI_GALLERY", {"KEY_WIN:btn_ok:4;KEY_WIN:btn_no;x;:a:1;A:b:2;B:c:3;C:d:4;D:e:5;A:f:6", "KEY_WIN:win:2;"}, 2); set("FGO_LANGUAGE", {"ja", "en"}, 3); set("FGO_PC_UI_COVER", {"overlay", "x"}, 3); set("FGO_PC_UI_SOUND", {"0", "1"}, 4); set("FGO_PC_UI_LAYER", {"0x31", "2", "40"}, 4);
    set("FGO_PC_UI_SET_PM", {"0.7"}, 5); set("FGO_PC_UI_SET_FRAME", {"2.5"}, 5); set("FGO_PC_UI_SET_FRAME_Y", {"1.25"}, 5); set("FGO_PC_UI_SET_LFLAGS", {"0x10024", "65"}, 5);
#ifdef _WIN32
    _putenv_s("FGO_PC_UI_BG", one_in(4) ? one_in(2) ? "none" : "win_bg" : ""); /* there is no empty one on Windows */
#else
    if (one_in(4)) _putenv_s("FGO_PC_UI_BG", one_in(2) ? "none" : ""); else unsetenv("FGO_PC_UI_BG");
#endif
    const bool with_overlay = !one_in(8), with_front = !one_in(12), own_checks = one_in(2);
    for (int i = 0; i < 2; ++i) { who = i; used[i] = 0; held[i] = 0; numbers[i] = 100; overlay[i] = nullptr; front[i] = nullptr; fgo_windows_host h = HOST; h.overlay = &overlay[i]; h.frontend = &front[i]; windows[i] = i ? fgo_windows_create(&h) : old_create(&h);
        if (with_overlay) { fgo_overlay_desc d = {}; d.platform = "PC"; d.build = "test"; d.quit_label = "Quit the game"; d.upscalers_available = 1; fgo_settings_default(&d.initial); d.host.apply = [](void *, const fgo_settings *, uint32_t what) { note("apply %u", what); }; d.host.quit = [](void *) { note("quit"); }; d.host.can_return_to_menu = [](void *) { return (int)(seed & 1); }; d.host.return_to_menu = [](void *) { note("return"); }; d.host.ui_event = [](void *, uint32_t e) { tell(e); }; overlay[i] = fgo_overlay_create(&d); fgo_overlay_set_menu_external(overlay[i], 1); }
        if (with_front) { fgo_frontend_desc d = {}; d.platform = "PC"; d.build = "test"; d.profiles_root = "C:/none"; d.host.list = f_list; d.host.play = [](void *, const char *id, char *why, size_t room) -> fgo_status { note("play %s", id); snprintf(why, room, "It is in use."); return seed % 3 ? FGO_OK : FGO_UNAVAILABLE; }; d.host.create = [](void *, char *) -> fgo_status { return FGO_IO_ERROR; }; d.host.remove = [](void *, const char *id, char *where, size_t room) -> fgo_status { note("remove %s", id); snprintf(where, room, "C:/archive"); return FGO_OK; }; d.host.session_ended = [](void *) { note("ended"); };
            d.host.open_settings = [](void *) { note("settings"); if (overlay[who]) fgo_overlay_open_menu(overlay[who]); }; d.host.quit = [](void *) { note("quit"); }; if (own_checks) d.host.check_name = [](void *, const char *name) { note("check %s", name); }; d.host.create_master = [](void *, const char *id, const char *name, uint32_t look, char *out, char *, size_t) -> fgo_status { note("master %s %s %u", id, name, look); snprintf(out, FGO_PROFILE_ID_BYTES, "m-%012u", 77); return FGO_OK; }; d.host.ui_event = [](void *, uint32_t e) { tell(e); }; front[i] = fgo_frontend_create(&d); } }
    bool good = same("the mode", round, [&](int i) { note("%u", i ? fgo_windows_mode() : old_mode()); }); bool playing = false; const u32 length = 40 + below(500);
    static const u32 CODES[] = {FGO_KEY_UP, FGO_KEY_DOWN, FGO_KEY_LEFT, FGO_KEY_RIGHT, FGO_KEY_ENTER, FGO_KEY_ESCAPE, FGO_KEY_TAB}; const bool to_name = one_in(2);
    for (u32 k = 0; k < length && good; ++k) {
        ++passes; pass_number += one_in(30) ? 60 : loads_at > 1u << 30 && kind == 1 ? 20 : 1; now_ns += 16666667; if (one_in(50)) ready = 1; if (one_in(200)) has_layers = !has_layers;
        if (front[0] && good && one_in(20)) { if (one_in(6)) playing = !playing; const u32 m = playing ? 2 : 1, sub = one_in(3) ? 4 + below(5) : 5; good = same("a mode", round, [&](int i) { fgo_frontend_game(front[i], now_ns, 1, m, sub); }); }
        if (front[0] && good && one_in(40)) { const u32 r = below(4); good = same("a name", round, [&](int i) { fgo_frontend_name_checked(front[i], now_ns, (fgo_name_problem)r); }); }
        fgo_frontend_view view; view.screen = 0; if (front[0]) fgo_frontend_get_view(front[0], &view); const bool settings_open = overlay[0] && fgo_overlay_menu_open(overlay[0]);
        if (front[0] && good && !settings_open && view.screen && one_in(4)) { const fgo_host_input_event e = {(u32)(view.screen == FGO_VIEW_CREATE_NAME && one_in(3) ? FGO_HOST_TEXT : FGO_HOST_KEY_DOWN), 0}; fgo_host_input_event f = e; f.code = e.kind == FGO_HOST_TEXT ? 0x61 + below(26) : view.screen == FGO_VIEW_CREATE_NAME && to_name ? CODES[below(4)] : CODES[one_in(3) ? 4 : below(7)]; good = same("a key", round, [&](int i) { fgo_frontend_key(front[i], now_ns, &f); fgo_host_input_event up = {FGO_HOST_KEY_UP, f.code}; if (f.kind == FGO_HOST_KEY_DOWN) fgo_frontend_key(front[i], now_ns, &up); }); }
        /* into a new Master's screens */ if (front[0] && good && to_name && view.screen == FGO_VIEW_MAIN && !view.dialog && one_in(10)) good = same("a new one", round, [&](int i) { fgo_frontend_view_pointer(front[i], now_ns, 0, 1); });
        if (overlay[0] && good && !settings_open && one_in(60)) good = same("the settings", round, [&](int i) { fgo_overlay_open_menu(overlay[i]); });
        if (settings_open && good && one_in(4)) { const fgo_host_input_event e = {FGO_HOST_KEY_DOWN, CODES[one_in(20) ? 5 : below(5) + (one_in(2) ? 2 : 0)]}; good = same("a key of the settings", round, [&](int i) { fgo_overlay_key(overlay[i], &e); fgo_host_input_event up = {FGO_HOST_KEY_UP, e.code}; fgo_overlay_key(overlay[i], &up); }); }
        if (settings_open && good && one_in(40)) good = same("a question", round, [&](int i) { for (int r = 0; r < 24; ++r) { fgo_overlay_menu_view v; fgo_overlay_get_menu_view(overlay[i], &v); if (v.open && r < v.rows && v.row[r].kind == FGO_MENU_ROW_ACTION) { fgo_overlay_menu_action(overlay[i], FGO_MENU_ACT_ROW, r, 1); break; } if (!r) fgo_overlay_menu_action(overlay[i], FGO_MENU_ACT_TAB, 4, 0); } });
        if (settings_open && good && one_in(12)) { fgo_gamepad_state p = {}; p.connected = 1; p.buttons = one_in(2) ? FGO_PAD_DPAD_DOWN : 0; good = same("the gamepad", round, [&](int i) { fgo_gamepad_state out; fgo_overlay_pad(overlay[i], now_ns, &p, &out); }); }
        if (good && one_in(3)) { const u32 settings = settings_open && !one_in(10); static const u32 WHAT[] = {FGO_POINTER_DOWN, FGO_POINTER_DOWN, FGO_POINTER_DOWN, FGO_POINTER_MOVE, FGO_POINTER_UP}; float x = 960 + (float)below(1160) - 580, y = 160 + (float)below(800); if (one_in(4)) { x = 960 + ((float)below(5) - 2) * 165; y = one_in(2) ? 860.0f : 882.0f; } if (settings && one_in(12)) { x = 1480; y = 170; }
            const fgo_pointer_event e = {WHAT[below(5)], (uint16_t)(x / 1919 * 65535), (uint16_t)(y / 1079 * 65535)}; good = same("the pointer", round, [&](int i) { note("taken %u", i ? fgo_windows_pointer(windows[1], settings, &e) : old_pointer(windows[0], settings, &e)); }); }
        if (good && one_in(60)) { const u32 e = below(9); good = same("a cue", round, [&](int) { tell(e); }); }
        const size_t was = acted; if (good) good = same("a pass", round, [&](int i) { if (overlay[i] && one_in(1)) { fgo_overlay_stats s = {}; s.now_ns = now_ns; s.fps_cap = 60; s.sim_passes = s.render_passes = pass_number; fgo_overlay_frame f; fgo_overlay_present(overlay[i], &s, nullptr, &f); } i ? fgo_windows_pass(windows[1], (void *)0x1234) : old_pass(windows[0], (void *)0x1234); });
        acted += notes[0].find(" pointer ") != notes[0].npos; (void)was; asked += view.screen && view.dialog; shown_settings += settings_open; naming += view.screen == FGO_VIEW_CREATE_NAME;
        if (overlay[0] && one_in(3000)) for (int i = 0; i < 2; ++i) { fgo_overlay_destroy(overlay[i]); overlay[i] = nullptr; }
    }
    if (good) good = same("the end", round, [&](int i) { i ? fgo_windows_shutdown(windows[1], (void *)0x1234) : old_shutdown(windows[0], (void *)0x1234); }); if (good && held[0]) { ++held_at_end; if (held_at_end < 4) printf("round %llu: %d still held (kind %u)\n", round, held[0], kind); }
    for (int i = 0; i < 2; ++i) { i ? fgo_windows_destroy(windows[1]) : old_destroy(windows[0]); fgo_overlay_destroy(overlay[i]); fgo_frontend_destroy(front[i]); }
}
int main(int argc, char **argv) {
    const u64 first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 0) : 2400; for (auto &t : things) t = (Thing *)calloc(THINGS, sizeof(Thing));
    for (u64 n = first; n < first + count && differences < 3; ++n) scenario(n);
    fgo_windows_destroy(nullptr); fgo_windows_event(nullptr, 1); fgo_windows_pass(nullptr, nullptr); fgo_windows_shutdown(nullptr, nullptr); const fgo_pointer_event e = {}; if (fgo_windows_external(nullptr) || fgo_windows_pointer(nullptr, 0, &e) || fgo_windows_create(nullptr)) { puts("a null"); ++differences; }
    if (argc > 3) for (auto &f : said) puts(f.c_str());
    printf("%llu passes, %llu calls of the game, %zu kinds of lines, %llu presses found, %llu passes with a question, %llu with the settings, %llu with the keyboard, %llu rounds with something held\n", passes, calls, said.size(), acted, asked, shown_settings, naming, held_at_end);
    if (count >= 2400 && !differences && (said.size() < 22 || acted < 500 || asked < 500 || shown_settings < 5000 || naming < 3000)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
