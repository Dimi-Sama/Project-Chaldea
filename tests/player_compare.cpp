/* The unattended player of the test battles: guest_player.inc against the Rust version (src/runtime-rs/src/guest/player.rs).
 * No game: a made-up field, on which a Servant follows the keys that the C++ version presses, under a camera that turns. Both
 * see the same passes; the lines of the log and everything they press must be the same. */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <stdarg.h>
#include <string>
#include <vector>
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_player_create old_create
#define fgo_player_destroy old_destroy
#define fgo_player_step old_step
#define vsnprintf say
#include "guest_player.inc"
#undef vsnprintf
#undef fgo_player_create
#undef fgo_player_destroy
#undef fgo_player_step
extern "C" {
fgo_player *fgo_player_create(const fgo_player_host *);
void fgo_player_destroy(fgo_player *);
void fgo_player_step(fgo_player *, void *, const fgo_player_pass *);
}
static uint64_t state, differences, passes, lines, presses, touches, sticks, lessons_done;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static uint32_t below(uint32_t n) { return (uint32_t)(any() % n); }
static float real(float a, float b) { return a + (b - a) * (float)below(1000001) / 1e6f; }
static std::vector<std::string> notes[2]; static int who; static bool down[256]; static float stick[2]; static uint32_t buttons;
static void note(const char *format, ...) { char t[1200]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); notes[who].push_back(t); }
static uint64_t now; static float far_away; static uint64_t actor;
static fgo_player_host HOST = {
    [](const char *text) { note("%s", text); lines += !who; },
    [](void *, uint32_t code, uint32_t on) { note("key %u %u", code, on); if (!who) { down[code & 255] = on != 0; ++presses; } },
    [](void *, float x, float y, uint32_t b) { note("pad %a %a %u", x, y, b); if (!who) { stick[0] = x; stick[1] = y; buttons = b; ++sticks; } },
    [](void *, uint32_t kind, uint32_t x, uint32_t y) { note("touch %u %u %u", kind, x, y); touches += !who; },
    [](uint32_t stride, uint32_t burst) { note("captures %u %u", stride, burst); }, []() -> uint64_t { return now; },
    [](void *, void *cpu, float *distance) -> uint64_t { note("actor %p", cpu); if (actor) *distance = far_away; return actor; }, nullptr, 0};

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0); const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0, count = argc > 2 ? (uint32_t)atoi(argv[2]) : 400;
    static const uint32_t order[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    for (uint32_t round = first; round < first + count; ++round) {
        state = 0x9e3779b97f4a7c15ull * (round + 1); for (int i = 0; i < 9; ++i) any();
        HOST.passive = round % 7 == 3; who = 0; fgo_player *a = old_create(&HOST); fgo_player *b = fgo_player_create(&HOST);
        for (bool &d : down) d = false; stick[0] = stick[1] = 0; buttons = 0; now = any() >> 20;
        float x = 0, y = 0, tx = real(-20, 20), ty = real(-20, 20), camera = real(-3, 3); uint32_t pass = below(5000), cleared = 0, timed = 0, dash = 0, left = 0; const bool noise = round % 11 == 5;
        fgo_player_pass at = {}; int differs = 0;
        auto play = [&](uint32_t step, uint32_t phase, uint32_t battle, uint32_t length) {
            for (uint32_t k = 0; k < length && !differs; ++k) {
                pass += below(200) ? 1 : 1 + below(3); now += 8000000 + below(9000000);
                float f = (float)down[FGO_KEY_W] - (float)down[FGO_KEY_S] + stick[1], r = (float)down[FGO_KEY_D] - (float)down[FGO_KEY_A] + stick[0]; const float n = sqrtf(f * f + r * r), v = below(40) ? 0.12f : 0;
                if (n > 0.1f) { x += v * (r * cosf(camera) + f * sinf(camera)) / n; y += v * (f * cosf(camera) - r * sinf(camera)) / n; camera += real(-0.03f, 0.03f); }
                if (!below(battle ? 900 : 4000)) { tx = x + real(-9, 9); ty = y + real(-9, 9); }
                far_away = noise ? real(-1, 30) : below(battle ? 500 : 100000) ? sqrtf((tx - x) * (tx - x) + (ty - y) * (ty - y)) : real(-5, 400); actor = below(battle ? 300 : 9) ? 0x140001000ull + below(4) : 0;
                dash = buttons & FGO_PAD_A && below(50) && (round % 5 || stick[0] > 0.5f) ? dash + 1 : 0; if (left && !below(150)) --left;
                at = {pass, phase, step, far_away, dash, left, cleared, timed, (int32_t)below(65536) - 32768, (int32_t)below(65536) - 32768, passes, battle};
                notes[0].clear(); notes[1].clear(); void *cpu = (void *)(uintptr_t)(0x1000 + below(9)); who = 0; old_step(a, cpu, &at); who = 1; fgo_player_step(b, cpu, &at); ++passes;
                if (notes[0] != notes[1]) { ++differences; differs = 1; printf("round %u pass %u step %u phase %u battle %u\n", round, pass, step, phase, battle);
                    for (int i = 0; i < 2; ++i) for (auto &t : notes[i]) printf("  %s %s\n", i ? "Rust" : "C++ ", t.c_str()); } } };
        for (uint32_t step : order) {                                  /* the tutorial, as the game goes through it: some lessons are cut short or left out */
            if (!below(12)) continue;
            play(step, below(3), 0, below(40)); left = 3; dash = 0; play(step, 3, 0, below(6) ? 100 + below(step == 12 ? 1000 : 700) : below(40)); if (below(4)) ++cleared; else ++timed; ++lessons_done;
            play(step, 4, 0, below(80)); if (!below(10)) play(~0u, ~0u, 0, below(50)); }
        play(~0u, ~0u, 0, 100);
        for (int k = 0; k < 2; ++k) { play(~0u, ~0u, 1, 200 + below(4500)); play(~0u, ~0u, 0, 1 + below(50)); }
        old_destroy(a); fgo_player_destroy(b);
    }
    fgo_player_destroy(nullptr);
    if (argc > 3) for (auto &f : said) puts(f.c_str());
    printf("%llu passes, %llu lines, %llu key messages, %llu stick positions, %llu touches, %llu lessons, %zu kinds of lines\n", (unsigned long long)passes, (unsigned long long)lines, (unsigned long long)presses, (unsigned long long)sticks, (unsigned long long)touches, (unsigned long long)lessons_done, said.size());
    if (count >= 200 && (said.size() < 40 || lines < 50000 || presses < 100000 || sticks < 1500 || touches < 5000)) { puts("FAIL: not enough was reached"); return 1; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", (unsigned long long)differences); return differences != 0;
}
