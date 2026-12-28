/* The C window and the Rust one: the same messages and calls to a window of each, and everything they answer written down
   and compared. Only windows made here are used. The desktop is shared, so a scenario that differs is played again: a
   difference of the code comes back, the user's mouse passing over the window does not. */
#include "window_win32.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    int (*create)(fgo_window *, unsigned, unsigned, const char *); fgo_status (*pointer)(fgo_window *, fgo_pointer_sink, void *); fgo_status (*input)(fgo_window *, fgo_host_input_sink, void *);
    fgo_status (*activate)(fgo_window *); int (*interactive)(fgo_window *); int (*fill)(fgo_window *); int (*scaled)(fgo_window *, uint32_t, uint32_t, int); int (*framed)(fgo_window *, uint32_t, uint32_t);
    void (*content)(fgo_window *, uint32_t, uint32_t); int (*monitor)(fgo_window *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *); fgo_status (*post)(fgo_window *, uint32_t, int); uint32_t (*code)(LPARAM);
    void (*destroy)(fgo_window *); void (*pump)(void);
} side;
#define ALL(p) { p##create, p##set_pointer_sink, p##set_input_sink, p##activate, p##place_interactive, p##fill_monitor, p##place_scaled, p##place_framed, p##set_content, p##monitor, p##post_key, p##key_code, p##destroy, p##pump }
static const side rust = ALL(fgo_window_);
#define REFERENCE(p) extern int p##create(fgo_window *, unsigned, unsigned, const char *); extern fgo_status p##set_pointer_sink(fgo_window *, fgo_pointer_sink, void *), p##set_input_sink(fgo_window *, fgo_host_input_sink, void *), p##activate(fgo_window *), p##post_key(fgo_window *, uint32_t, int); \
    extern int p##place_interactive(fgo_window *), p##fill_monitor(fgo_window *), p##place_scaled(fgo_window *, uint32_t, uint32_t, int), p##place_framed(fgo_window *, uint32_t, uint32_t), p##monitor(fgo_window *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *); \
    extern void p##set_content(fgo_window *, uint32_t, uint32_t), p##destroy(fgo_window *), p##pump(void); extern uint32_t p##key_code(LPARAM);
REFERENCE(c_fgo_window_)
static const side reference = ALL(c_fgo_window_);

static uint64_t rng; static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static uint32_t below(uint32_t n) { return rnd() % n; }
static int progress; /* WINDOW_COMPARE_PROGRESS=1: everything as it happens */
static char *text; static size_t used; enum { ROOM = 4 << 20 };
static void put(const char *f, ...) { va_list a; va_start(a, f); int n = vsnprintf(text + used, ROOM - used, f, a); va_end(a); if (progress) { fputs(text + used, stderr); fflush(stderr); } if (n > 0 && used + (size_t)n < ROOM) used += (size_t)n; else { puts("too much text"); exit(1); } }
typedef struct { const side *s; fgo_window *w; int turns; } user;
static unsigned moves, events, placed, typed, closed;
static void on_pointer(void *p, const fgo_pointer_event *e) { user *u = p; ++events; put(" pointer %u %u %u", e->kind, e->x, e->y); if (u->turns && !--u->turns) { put(" (leaves)"); u->s->pointer(u->w, NULL, NULL); } }
static void on_input(void *p, const fgo_host_input_event *e) { user *u = p; ++events; typed += e->kind == FGO_HOST_TEXT; put(" input %u %x", e->kind, e->code); if (u->turns && !--u->turns) { put(" (leaves)"); u->s->input(u->w, NULL, NULL); } }
/* The user's mouse over the window: nothing here posts a move (this thread's queue only). */
static LRESULT CALLBACK no_moves(int n, WPARAM a, LPARAM b) { MSG *m = (MSG *)b; if (n == HC_ACTION && m->message == WM_MOUSEMOVE) { ++moves; m->message = WM_NULL; } return CallNextHookEx(NULL, n, a, b); }
static void state(fgo_window *w, int where) {
    RECT r = {0}, c = {0}; GetWindowRect(w->window, &r); GetClientRect(w->window, &c);
    put(" | %d%d%d%d down %u at %u %u aux %u %u lead %u close %u content %u %u capture %d alive %d visible %d", w->window != NULL, w->dc != NULL, w->pointer_sink != NULL, w->input_sink != NULL, w->pointer_down, w->pointer_x, w->pointer_y, w->aux_buttons, w->aux_capture, w->text_lead,
        w->close_requested, w->content_w, w->content_h, w->window && GetCapture() == w->window, IsWindow(w->window) != 0, IsWindowVisible(w->window) != 0);
    put(" size %ld %ld client %ld %ld", r.right - r.left, r.bottom - r.top, c.right, c.bottom); if (where) put(" at %ld %ld style %lx", r.left, r.top, (unsigned long)GetWindowLongPtrA(w->window, GWL_STYLE)); put("\n");
}
static void play(const side *s, uint64_t seed) {
    static const UINT messages[] = {WM_KEYDOWN, WM_KEYUP, WM_SYSKEYUP, WM_RBUTTONDOWN, WM_RBUTTONUP, WM_MBUTTONDOWN, WM_MBUTTONUP, WM_XBUTTONDOWN, WM_XBUTTONUP, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDOWN, WM_MOUSEMOVE, WM_MOUSEMOVE, WM_CAPTURECHANGED, WM_CANCELMODE, WM_SETFOCUS, WM_KILLFOCUS};
    rng = seed * 0x9e3779b97f4a7c15ull + 1; for (int k = 0; k < 8; ++k) rnd();
    used = 0; fgo_window w; memset(&w, 0xa5, sizeof w); user u = {s, &w, 0};
    const int made = s->create(&w, 100 + below(below(6) ? 700 : 2600), 80 + below(below(6) ? 500 : 2000), "Owned window comparison"); put("create %d", made); state(&w, 0); if (!made) return;
    char title[64] = ""; GetWindowTextA(w.window, title, sizeof title); put("title %s\n", title);
    s->pointer(&w, on_pointer, &u); s->input(&w, on_input, &u);
    for (int step = 0; step < 300; ++step) {
        const uint32_t what = below(100); int where = 0; put("%d:", step);
        if (what < 62) { UINT m = messages[below(sizeof messages / sizeof *messages)]; if (m == WM_RBUTTONUP && !w.input_sink) m = WM_MBUTTONUP; /* the window's menu too */ RECT c; GetClientRect(w.window, &c); WPARAM a = 0; LPARAM b;
            if (m == WM_XBUTTONDOWN || m == WM_XBUTTONUP) a = MAKEWPARAM(below(200), 1 + below(2));
            if (m == WM_KEYDOWN || m == WM_KEYUP || m == WM_SYSKEYUP) b = (LPARAM)(1u | below(0x100) << 16 | below(2) << 24 | (uint32_t)!below(3) << 30); else if (m == WM_CAPTURECHANGED) b = below(2) ? (LPARAM)w.window : 0;
            else b = m >= WM_MOUSEMOVE ? MAKELPARAM((int)below((uint32_t)c.right + 80) - 40, (int)below((uint32_t)c.bottom + 80) - 40) : 0;
            put(" message %x %llx", m, m == WM_CAPTURECHANGED ? (unsigned long long)(b != 0) : (unsigned long long)b); put(" = %lld", (long long)SendMessageA(w.window, m, a, b)); }
        else if (what < 72) { const uint32_t c = below(256); put(" char %x = %lld", c, (long long)SendMessageA(w.window, WM_CHAR, c, 1)); }
        else if (what < 80) { uint32_t c = below(8) ? below(0x112) : rnd(); const int down = (int)below(2); if (c == FGO_KEY_F10 || c == FGO_KEY_LEFT_ALT || c == FGO_KEY_RIGHT_ALT || c == FGO_KEY_MOUSE_RIGHT && !w.input_sink) c = FGO_KEY_F9; /* without a sink Windows opens the menu and waits */ put(" post %x %d = %d", c, down, s->post(&w, c, down)); s->pump(); }
        else if (what < 84) { u.turns = below(3) ? 0 : 1 + (int)below(4); put(" sink = %d", s->pointer(&w, below(4) ? on_pointer : NULL, &u)); }
        else if (what < 88) { u.turns = below(3) ? 0 : 1 + (int)below(4); put(" keys = %d", s->input(&w, below(4) ? on_input : NULL, &u)); }
        else if (what < 93) { const uint32_t a = below(5) ? 1 + below(3000) : 0, b = below(5) ? 1 + below(3000) : 0; put(" content"); s->content(&w, a, b); }
        else if (what < 95) { uint32_t v[5] = {7, 7, 7, 7, 7}; put(" monitor = %d", s->monitor(&w, v, v + 1, below(2) ? v + 2 : NULL, v + 3, below(2) ? v + 4 : NULL)); put(" %u %u %u %u %u", v[0], v[1], v[2], v[3], v[4]); }
        else if (what < 98 && !below(3)) { const uint32_t a = below(8) ? 200 + below(3000) : 0, b = below(8) ? 200 + below(2000) : 0; const uint32_t how = below(4); ++placed;
            where = how == 0 ? s->interactive(&w) : how == 1 ? s->fill(&w) : how == 2 ? s->scaled(&w, a, b, !below(4)) : s->framed(&w, a, b); put(" place %u = %d", how, where); /* one that was refused stays where Windows opened it */ }
        else if (what == 99 && !below(8)) { ++closed; put(" close = %lld", (long long)SendMessageA(w.window, WM_CLOSE, 0, 0)); }
        state(&w, where);
    }
    if (!(seed % 10)) { put("activate %d", s->activate(&w) != FGO_INVALID); state(&w, 1); }
    if (!(seed % 3)) { DestroyWindow(w.window); put("gone:"); state(&w, 0); put("%d %d %d %d", s->pointer(&w, on_pointer, &u), s->pointer(&w, NULL, NULL), s->input(&w, on_input, &u), s->input(&w, NULL, NULL)); put(" %d %d %d %d %d %d", s->activate(&w), s->post(&w, 4, 1), s->interactive(&w), s->fill(&w), s->scaled(&w, 9, 9, 0), s->framed(&w, 9, 9)); }
    s->destroy(&w); put("end"); state(&w, 0); s->pump();
}
int main(void) {
    static const side *const sides[2] = {&reference, &rust}; unsigned different = 0, again = 0, keys = 0; char *said[2] = {malloc(ROOM), malloc(ROOM)}; if (!said[0] || !said[1]) return 1;
    if (!SetWindowsHookExA(WH_GETMESSAGE, no_moves, NULL, GetCurrentThreadId())) return 1;
    for (uint32_t n = 0; n < 1u << 9; ++n) { const LPARAM b = (LPARAM)(n << 16 | 0xc0000001u); keys += rust.code(b) != 0; if (rust.code(b) != reference.code(b)) { printf("DIFFERENT key %x\n", n); ++different; } }
    for (int k = 0; k < 2; ++k) { const side *s = sides[k]; text = said[k]; used = 0; s->content(NULL, 1, 1); s->destroy(NULL); put("%d %d %d %d %d %d %d %d", s->create(NULL, 9, 9, "x"), s->pointer(NULL, on_pointer, NULL), s->pointer(NULL, NULL, NULL), s->input(NULL, NULL, NULL), s->activate(NULL), s->post(NULL, 4, 1), s->fill(NULL), s->monitor(NULL, NULL, NULL, NULL, NULL, NULL)); }
    if (strcmp(said[0], said[1])) { printf("DIFFERENT without a window\n%s\n%s\n", said[0], said[1]); ++different; }
    { char v[4] = ""; progress = GetEnvironmentVariableA("WINDOW_COMPARE_PROGRESS", v, sizeof v) != 0; }
    for (uint64_t seed = 1; seed <= 60; ++seed) for (int turn = 1;; ++turn) {
        for (int n = 0; n < 2; ++n) { const int k = (n + turn) & 1; if (progress) fprintf(stderr, "window %llu side %d\n", (unsigned long long)seed, k); text = said[k]; play(sides[k], seed); }
        if (!strcmp(said[0], said[1])) break;
        if (turn < 4) { ++again; continue; }
        size_t at = 0, line = 0; while (said[0][at] == said[1][at]) { if (said[0][at] == '\n') line = at + 1; ++at; }
        printf("DIFFERENT window %llu\n--- C\n%.400s\n--- Rust\n%.400s\n", (unsigned long long)seed, said[0] + line, said[1] + line); ++different; break;
    }
    printf("%u keys, %u events, %u characters, %u placements, %u closed, %u scenarios played again, %u moves of the real mouse left out\n", keys, events, typed, placed, closed, again, moves);
    if (keys < 90 || events < 5000 || typed < 500 || placed < 100 || closed < 10) { puts("not tried enough"); ++different; }
    printf("%s: %u differences\n", different ? "FAIL" : "PASS", different); return different != 0;
}
