/* The SDL3 window: C++ against Rust. Compiled twice: as it is (Rust, through vk_window_sdl3_rust.cpp), and with
 * -Dfgovk=fgovk_cxx -DREFERENCE beside vk_window_sdl3.cpp. The same events and calls to a window of each; what they answer
 * and their lines in the log must be the same text. Only events sent here reach the windows: the desktop's are left out. */
#include "vk_window.h"
#include <SDL3/SDL.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#ifdef _WIN32
#include <io.h>
#define dup _dup
#define dup2 _dup2
#define fileno _fileno
#else
#include <unistd.h>
#endif
namespace fgovk { VkWindow *vk_window_sdl3_make(); }
using namespace fgovk;
#ifdef REFERENCE
#define RUN sdl_run_cxx
#else
#define RUN sdl_run_rust
#endif
struct Seen { unsigned events, typed, placed, closed, fingers; };
static std::string text; static uint64_t rng; static bool mine; static Seen *seen;
static void put(const char *f, ...) { char b[600]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); text += b; }
static uint32_t rnd() { rng = rng * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(rng >> 33); }
static uint32_t below(uint32_t n) { return rnd() % n; }
static bool SDLCALL only_mine(void *, SDL_Event *) { return mine; }
struct User { VkWindow *w; unsigned turns; };
static void on_pointer(void *p, const fgo_pointer_event *e) { User *u = (User *)p; ++seen->events; put(" pointer %u %u %u", e->kind, e->x, e->y); if (u->turns && !--u->turns) { put(" (leaves)"); u->w->set_pointer_sink(nullptr, nullptr); } }
static void on_input(void *p, const fgo_host_input_event *e) { User *u = (User *)p; ++seen->events; seen->typed += e->kind == FGO_HOST_TEXT; put(" input %u %x", e->kind, e->code); if (u->turns && !--u->turns) { put(" (leaves)"); u->w->set_input_sink(nullptr, nullptr); } }
static void push(SDL_Event &e) { mine = true; if (!SDL_PushEvent(&e)) put(" not queued"); mine = false; }
static void state(VkWindow *w, SDL_Window *s, bool where) { uint32_t cw = 9, ch = 9; w->client_size(&cw, &ch); put(" | client %u %u minimized %d closed %d generation %u", cw, ch, w->minimized(), w->close_requested(), w->surface_generation());
    if (s) { const SDL_WindowFlags f = SDL_GetWindowFlags(s); int x = 0, y = 0; SDL_GetWindowPosition(s, &x, &y); put(" hidden %d full %d captured %d", (f & SDL_WINDOW_HIDDEN) != 0, (f & SDL_WINDOW_FULLSCREEN) != 0, (f & SDL_WINDOW_MOUSE_CAPTURE) != 0); if (where) put(" at %d %d", x, y); } put("\n"); }
std::string RUN(uint64_t seed, Seen *into) {
    text.clear(); rng = seed; seen = into; SDL_SetEventFilter(only_mine, nullptr);
    FILE *log = tmpfile(); fflush(stderr); const int kept = dup(2); if (!log || kept < 0) return "no log"; dup2(fileno(log), 2);
    { std::unique_ptr<VkWindow> own(vk_window_sdl3_make()); VkWindow *w = own.get(); User u{w, 0}; put("%s: before %d %d %d %d %d", w->name(), w->close_requested(), w->set_pointer_sink(on_pointer, &u), w->set_pointer_sink(nullptr, nullptr), w->activate(), w->post_key(4, 1)); state(w, nullptr, false);
    const bool made = w->create(160 + below(below(5) ? 900 : 2600), 120 + below(below(5) ? 600 : 1800), "Owned window comparison"); put("create %d", made);
    if (!made) { put(" %s\n", w->error()); } else {
    int count = 0; SDL_Window **all = SDL_GetWindows(&count), *s = count ? all[0] : nullptr; SDL_free(all); put(" windows %d %s", count, s ? SDL_GetWindowTitle(s) : ""); state(w, s, true); const SDL_WindowID id = SDL_GetWindowID(s);
    std::vector<const char *> names; w->instance_extensions(names); for (auto n : names) put(" %s", n); put(" loader %d\n", w->loader() != nullptr);
    w->set_pointer_sink(on_pointer, &u); w->set_input_sink(on_input, &u);
    static const char *const words[] = {"a", "Fate/Zero", "\xc3\xa9t\xc3\xa9", "\xe8\x8b\xb1\xe9\x9c\x8a", "\xf0\x9f\x98\x80!", "~\x7f\x01\n@", "\xc3", "\x80z", "\xe8\x8b", "\xe8z\xf0\x9f", "\xc3\xc3\xa9", ""};
    for (int step = 0; step < 250; ++step) { const uint32_t what = below(100); bool where = false; put("%d:", step); SDL_Event e; SDL_zero(e); int lw = 1, lh = 1; SDL_GetWindowSize(s, &lw, &lh); const SDL_WindowID to = below(12) ? id : id + 1;
        const float x = (float)((int)below((uint32_t)lw * 8 + 400) - 200) / 8, y = (float)((int)below((uint32_t)lh * 8 + 400) - 200) / 8;
        if (what < 24) { e.type = below(2) ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP; e.button.windowID = to; e.button.button = (Uint8)(below(2) ? 1 : below(7)); e.button.x = x; e.button.y = y; push(e); }
        else if (what < 36) { e.type = SDL_EVENT_MOUSE_MOTION; e.motion.windowID = to; e.motion.x = x; e.motion.y = y; push(e); }
        else if (what < 48) { e.type = below(2) ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP; e.key.windowID = to; e.key.scancode = (SDL_Scancode)below(0x120); e.key.repeat = !below(4); push(e); }
        else if (what < 54) { e.type = SDL_EVENT_TEXT_INPUT; e.text.windowID = to; e.text.text = below(20) ? words[below(sizeof words / sizeof *words)] : nullptr; push(e); }
        else if (what < 68) { e.type = SDL_EVENT_FINGER_DOWN + below(4); e.tfinger.windowID = below(3) ? to : 0; e.tfinger.fingerID = 1 + below(2); e.tfinger.x = x / (float)lw; e.tfinger.y = y / (float)lh; ++seen->fingers; push(e); }
        else if (what < 74) { static const Uint32 kinds[] = {SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WILL_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_FOREGROUND, SDL_EVENT_WINDOW_MOVED}; e.type = kinds[below(6)]; e.window.windowID = to; push(e); }
        else if (what < 80) { const uint32_t c = below(8) ? below(0x112) : rnd(); const int down = (int)below(2); mine = true; put(" post %x %d = %d", c, down, w->post_key(c, down)); mine = false; }
        else if (what < 84) { u.turns = below(3) ? 0 : 1 + below(4); put(" pointer sink %d", w->set_pointer_sink(below(4) ? on_pointer : nullptr, &u)); }
        else if (what < 88) { u.turns = below(3) ? 0 : 1 + below(4); put(" keys %d", w->set_input_sink(below(4) ? on_input : nullptr, &u)); }
        else if (what < 91) { uint32_t v[5] = {7, 7, 7, 7, 7}; put(" monitor %d", w->monitor(v, v + 1, below(2) ? v + 2 : nullptr, v + 3, below(2) ? v + 4 : nullptr)); put(" %u %u %u %u %u", v[0], v[1], v[2], v[3], v[4]); }
        else if (what == 91) { e.type = below(2) ? SDL_EVENT_WINDOW_CLOSE_REQUESTED : SDL_EVENT_QUIT; e.window.windowID = to; if (!below(4)) { ++seen->closed; push(e); } }
        else if (what < 94 && !below(2)) { const uint32_t a = 200 + below(2600), b = 150 + below(1800), mode = below(5); where = true; ++seen->placed; if (mode == 4) { w->place_scaled(a, b, !below(3)); put(" placed"); } else put(" mode %u = %d", mode, w->set_mode(mode, a, b)); }
        if (below(3)) { const uint32_t most = below(5) ? 256 : below(3); put(" pump %u", w->pump(most)); } state(w, s, where); }
    if (!(seed % 6)) { put("activate %d", w->activate() != FGO_INVALID); state(w, s, true); }
    put("left: %u\n", w->pump(1000)); } }
    fflush(stderr); dup2(kept, 2); rewind(log); char line[700]; put("--- log\n"); while (fgets(line, sizeof line, log)) { char *id = strstr(line, " window="); if (id && strstr(line, "finger")) { char *s = strstr(id, " sink="); if (s) memmove(id, s, strlen(s) + 1); } /* SDL's number of the window grows */
        if (char *a = strstr(line, "stage=activated")) if (char *st = strstr(a, " status=")) strcpy(st, "\n"); /* whether the desktop gave the focus */ for (char *c = line; *c; ++c) if (*c == '\r') memmove(c, c + 1, strlen(c)); text += line; }
    fclose(log);
#ifdef _WIN32
    _close(kept);
#else
    close(kept);
#endif
    return text; }
#ifndef REFERENCE
std::string sdl_run_cxx(uint64_t, Seen *);
/* what src/runtime-rs/src/sdl3.rs writes down of SDL's headers */
#define SAME(a, b) static_assert((a) == (b), "sdl3.rs");
SAME(SDL_EVENT_WILL_ENTER_BACKGROUND, 0x103) SAME(SDL_EVENT_DID_ENTER_BACKGROUND, 0x104) SAME(SDL_EVENT_DID_ENTER_FOREGROUND, 0x106) SAME(SDL_EVENT_WINDOW_FOCUS_GAINED, 0x20e) SAME(SDL_EVENT_WINDOW_FOCUS_LOST, 0x20f) SAME(SDL_EVENT_WINDOW_CLOSE_REQUESTED, 0x210)
SAME(SDL_EVENT_KEY_UP, 0x301) SAME(SDL_EVENT_TEXT_INPUT, 0x303) SAME(SDL_EVENT_MOUSE_BUTTON_UP, 0x402) SAME(SDL_EVENT_JOYSTICK_AXIS_MOTION, 0x600) SAME(SDL_EVENT_FINGER_UP, 0x701) SAME(SDL_EVENT_FINGER_MOTION, 0x702) SAME(SDL_EVENT_FINGER_CANCELED, 0x703)
SAME(SDL_WINDOW_FULLSCREEN, 1) SAME(SDL_WINDOW_HIDDEN, 8) SAME(SDL_WINDOW_MINIMIZED, 0x40) SAME(SDL_WINDOW_INPUT_FOCUS, 0x200) SAME(SDL_WINDOW_HIGH_PIXEL_DENSITY, 0x2000) SAME(SDL_WINDOW_VULKAN, 0x10000000) SAME(SDL_GETEVENT, 2) SAME(sizeof(SDL_Event), 128)
SAME(offsetof(SDL_KeyboardEvent, scancode), 24) SAME(offsetof(SDL_KeyboardEvent, down), 36) SAME(offsetof(SDL_KeyboardEvent, repeat), 37) SAME(offsetof(SDL_TextInputEvent, text), 24) SAME(offsetof(SDL_MouseMotionEvent, x), 28) SAME(offsetof(SDL_MouseButtonEvent, button), 24) SAME(offsetof(SDL_MouseButtonEvent, x), 28)
SAME(offsetof(SDL_TouchFingerEvent, fingerID), 24) SAME(offsetof(SDL_TouchFingerEvent, x), 32) SAME(offsetof(SDL_TouchFingerEvent, windowID), 52) SAME(SDL_BUTTON_RIGHT, 3) SAME(SDL_BUTTON_X2, 5)
int main() {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) { printf("SKIP: no display (%s)\n", SDL_GetError()); return 0; }
    unsigned different = 0, again = 0; Seen total{};
    for (uint64_t seed = 1; seed <= 30; ++seed) for (int turn = 1;; ++turn) { Seen s{}; std::string a, b; if (turn & 1) { a = sdl_run_cxx(seed, &s); b = sdl_run_rust(seed, &s); } else { b = sdl_run_rust(seed, &s); a = sdl_run_cxx(seed, &s); }
        total.events += s.events; total.typed += s.typed; total.placed += s.placed; total.closed += s.closed; total.fingers += s.fingers; if (a == b) break; if (turn < 3) { ++again; continue; }
        size_t at = 0, line = 0; while (a[at] == b[at]) { if (a[at] == '\n') line = at + 1; ++at; } printf("DIFFERENT window %llu\n--- C++\n%.350s\n--- Rust\n%.350s\n", (unsigned long long)seed, a.c_str() + line, b.c_str() + line); ++different; break; }
    printf("%u events, %u characters, %u fingers, %u placements, %u closed, %u scenarios played again (driver %s)\n", total.events, total.typed, total.fingers, total.placed, total.closed, again, SDL_GetCurrentVideoDriver());
    if (total.events < 3000 || total.typed < 300 || total.placed < 60 || total.closed < 8) { puts("not tried enough"); ++different; }
    printf("%s: %u differences\n", different ? "FAIL" : "PASS", different); return different != 0; }
#endif
