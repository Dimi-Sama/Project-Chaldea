/* The PC's menu inside the game: guest_menu.inc against the Rust version (src/runtime-rs/src/guest/menu.rs). No game data: a
 * made-up image, real saves in two directories that are filled by the test, and a player who presses anything. Both live the same
 * images; the lines of the log, what is asked of the host, the layers and the saves' states must be the same. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef R8
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
#include "local_master.h"
#include "local_profile.h"
#include "host.h"
}
#define GUEST_IMAGE_BASE 0x140000000ull
#define GUEST_IMAGE_SIZE 0x2039000u
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20 };
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_menu_create old_create
#define fgo_menu_destroy old_destroy
#define fgo_menu_open old_open
#define fgo_menu_present old_present
#define fgo_menu_master old_master
#define vsnprintf say
#include "guest_menu.inc"
#undef vsnprintf
#undef fgo_menu_create
#undef fgo_menu_destroy
#undef fgo_menu_open
#undef fgo_menu_present
#undef fgo_menu_master
extern "C" {
fgo_menu *fgo_menu_create(const fgo_menu_host *);
void fgo_menu_destroy(fgo_menu *);
fgo_frontend *fgo_menu_open(fgo_menu *, const char *, const char *);
void fgo_menu_present(fgo_menu *, fgo_frontend *, uint64_t, uint32_t, uint32_t, uint32_t, fgo_overlay_frame *);
void fgo_menu_master(fgo_menu *);
}
static const u64 B = GUEST_IMAGE_BASE;
static uint64_t state, differences, images, lines, sessions_begun, kinds_of_state;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static std::string root[2]; static std::vector<std::string> notes[2]; static int who; static u32 pass_number, game[2], windows_open, reader_held; static bool game_known; static uint64_t shown, now_ns, date, card, selector; static uint64_t drawn[2];
/* the two directories have other names, and nothing else */
static void note(const char *format, ...) { char t[9000]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); std::string s = t; for (size_t at; (at = s.find(root[who])) != std::string::npos;) s.replace(at, root[who].size(), "ROOT"); notes[who].push_back(s); }
static uint64_t entropy(void *u) { uint64_t &n = *(uint64_t *)u; n = n * 6364136223846793005ull + 1442695040888963407ull; return n; }
static fgo_menu_host HOST = {
    [](const char *t) { note("%s", t); lines += !who; }, [](const char *t) { note("stage %s", t); }, []() -> uint32_t { return pass_number; }, []() -> uint64_t { return shown; }, []() -> uint64_t { return now_ns; }, []() -> uint64_t { return date; },
    [](uint64_t at, void *to, uint32_t bytes) -> uint32_t { note("read %llx %u", at, bytes); const bool good = at - B < GUEST_IMAGE_SIZE; if (good) memcpy(to, (void *)at, bytes); return good; },
    [](uint32_t *out) -> uint32_t { memcpy(out, game, sizeof game); return game_known; },
    [](uint32_t taken) { if (taken == reader_held) note("the reader was %s twice", taken ? "taken" : "left"); reader_held = taken; note("reader %u", taken); },
    [](uint32_t profile) { note("begin %x%s", profile, reader_held ? " with the reader held" : ""); sessions_begun += !who; }, [] { note("end"); }, [](const char *name, uint32_t look) { note("registration %s %u", name, look); }, [](const char *name) { note("check %s", name); },
    [] { note("settings"); }, [] { note("quit"); }, [](uint32_t e) { note("event %u", e); }, []() -> uint64_t { return selector; }, []() -> uint32_t { return windows_open; }, nullptr, nullptr, &card, 1};
static fgo_menu *both[2]; static fgo_frontend *front[2]; static fgo_master_session *session[2]; static fgo_arcade_storage store[2]; static fgo_local_reader *reader[2]; static fgo_arcade_storage given[2]; static fgo_overlay_frame frame[2];
template <class F> static bool same(const char *what, u64 round, F call) {
    for (who = 0; who < 2; ++who) { notes[who].clear(); call(who); if (front[who]) { char d[1200]; fgo_frontend_describe(front[who], d, sizeof d); note("%s", d); } note("bound %s", fgo_master_session_bound(session[who])); }
    if (notes[0] == notes[1]) return true;
    ++differences; printf("round %llu, image %llu, %s\n", round, shown, what); for (int i = 0; i < 2; ++i) for (auto &t : notes[i]) printf("  %s %s\n", i ? "Rust" : "C++ ", t.c_str());
    return false;
}
static const char *const NAMES[] = {"\xe3\x82\xb7\xe3\x82\xad", "Ritsuka", "A", "\xe3\x81\x82 \xe3\x81\x84"};
static void slots(u64 round) { /* some saves: empty, begun, registered, broken */
    const u32 n = below(4); for (u32 k = 0; k < n; ++k) { const u32 kind = below(4); const uint64_t e = any();
        for (int i = 0; i < 2; ++i) { char id[FGO_PROFILE_ID_BYTES] = "", dir[FGO_PROFILE_PATH_BYTES]; if (fgo_profile_create(root[i].c_str(), "", e, 1700000000 + k, id) || !kind) continue; fgo_profile_dir(root[i].c_str(), id, dir); fgo_profile_storage *owner = nullptr; fgo_arcade_storage s = {}; if (fgo_profile_storage_open(dir, &owner, &s)) { puts("no store"); ++differences; return; }
            fgo_local_master m = {}; strcpy(m.name, NAMES[k % 4]); m.gender = k & 1; if (kind == 1) { int kept; fgo_local_master_save_provisional(&s, m.name, m.gender, &kept); } else { m.registration = FGO_MASTER_REGISTERED; m.card_count = 1; m.cards[0].word0 = 1; m.cards[0].word1 = 1; if (fgo_local_master_save(&s, &m)) { m.card_count = 0; fgo_local_master_save(&s, &m); } }
            fgo_profile_storage_close(owner); if (kind == 3) for (auto &f : std::filesystem::recursive_directory_iterator(dir)) if (f.is_regular_file() && f.path().filename().string().find("master") != std::string::npos) std::filesystem::resize_file(f.path(), 5); } }
}
static void scenario(u64 round, const std::string &base) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); shown = below(40); pass_number = below(500); now_ns = one_in(9) ? 0 : 1 + any() % 1000000000; date = 1700001000 + round; game[0] = 0; game[1] = 0; game_known = true; windows_open = 0; card = 0; selector = 0; reader_held = 0;
    memset((void *)(B + 0x1c7bd08), 0, 8); memset((void *)(B + 0x1c92b10), 0, 0x90); HOST.screens = below(6) ? 1 : below(3); _putenv_s("FGO_PC_FRONTEND_COVER", one_in(4) ? "0" : one_in(3) ? "1" : "");
    for (int i = 0; i < 2; ++i) { root[i] = base + (i ? "/new" : "/old") + std::to_string(round); std::filesystem::create_directories(root[i]); drawn[i] = round * 977; }
    slots(round); fgo_local_reader_policy policy = {1, 1000};
    bool good = true; for (int i = 0; i < 2; ++i) { if (fgo_local_reader_create_unbound(&policy, &reader[i])) { puts("no reader"); ++differences; return; } fgo_master_session_desc d = {1, root[i].c_str(), reader[i], entropy, &drawn[i]}; if (fgo_master_session_create(&d, &session[i], &store[i])) { puts("no session"); ++differences; return; } }
    const bool stored = !one_in(6); for (int i = 0; i < 2; ++i) { given[i] = store[i]; if (!stored) (below(2) ? given[i].read = nullptr : nullptr), given[i].write = nullptr; } if (!stored) given[1].read = given[0].read = store[0].read; if (!stored) given[1].write = given[0].write = nullptr;
    for (int i = 0; i < 2; ++i) { HOST.session = session[i]; HOST.master = &given[i]; both[i] = i ? fgo_menu_create(&HOST) : old_create(&HOST); }
    good = same("open", round, [&](int i) { front[i] = i ? fgo_menu_open(both[1], "PC", "test") : old_open(both[0], "PC", "test"); });
    const u32 layers = !one_in(9), count = 500; const bool slow_menu = one_in(5); u32 leave = 0;
    for (u32 k = 0; k < count && good; ++k) {
        ++images; ++shown; pass_number += below(2); now_ns += one_in(60) ? 1000000000ull * below(slow_menu ? 20 : 3) : 16666667; if (one_in(50)) date += below(5000);
        /* the game: its start, the title, a session, the title again */
        const u32 phase = fgo_frontend_get_phase(front[0]); if (k == 40) { game[0] = 1; game[1] = 5; } if (k > 60 && !windows_open && !slow_menu && one_in(20)) windows_open = 1; game_known = !one_in(25);
        if (k > 40) { if (phase == FGO_FRONTEND_STARTING && one_in(20)) { game[0] = 2; game[1] = 7; } if (phase == FGO_FRONTEND_IN_GAME && ++leave > 30 && one_in(12)) { game[0] = 1; game[1] = 5 + below(2); leave = 0; } if (game[0] == 1 && one_in(30)) game[1] = 5 + below(2); }
        if (k < 40 && one_in(6)) { M64(B + 0x1c7bd08) = one_in(5) ? 0 : one_in(6) ? 0x55 : B + 0x100; M32(B + 0x210) = below(14); } if (one_in(12)) { selector = one_in(4) ? 0 : one_in(9) ? 0x44 : B + 0x400; M32(B + 0x420) = one_in(3) ? 18 : below(20); }
        /* the player */
        if (one_in(3)) { const int target = below(6), index = below(target == 0 ? 7 : target < 3 ? 3 : target == 3 ? 40 : 4); good = same("a press", round, [&](int i) { fgo_frontend_view_pointer(front[i], now_ns, target, index); }); }
        if (good && one_in(12)) { const u32 cp = "Rin7 "[below(5)]; good = same("a character", round, [&](int i) { fgo_host_input_event e = {FGO_HOST_TEXT, cp}; fgo_frontend_key(front[i], now_ns, &e); }); }
        if (good && one_in(9)) { const u32 b = one_in(4) ? FGO_PAD_B : one_in(3) ? FGO_PAD_DPAD_DOWN : FGO_PAD_A; good = same("a button", round, [&](int i) { fgo_gamepad_state p = {}; p.connected = 1; p.buttons = b; fgo_frontend_pad(front[i], now_ns, &p); p.buttons = 0; fgo_frontend_pad(front[i], now_ns + 1, &p); }); }
        if (good && one_in(6)) { const u32 r = one_in(8) ? 4 + below(3) : 0; good = same("the name's answer", round, [&](int i) { fgo_frontend_name_checked(front[i], now_ns, (fgo_name_problem)r); }); }
        if (good && one_in(150)) { /* somebody else has the save */ char id[2][FGO_PROFILE_ID_BYTES] = {}; for (int i = 0; i < 2; ++i) { fgo_profile_info list[8]; u32 n = 0; if (!fgo_profile_list(root[i].c_str(), list, 8, &n) && n) snprintf(id[i], sizeof id[i], "%s", list[0].id); }
            if (id[0][0] && !strcmp(id[0], id[1])) { fgo_profile_lock *lock[2] = {}; for (int i = 0; i < 2; ++i) { char dir[FGO_PROFILE_PATH_BYTES]; fgo_profile_dir(root[i].c_str(), id[i], dir); if (fgo_profile_lock_acquire(dir, &lock[i])) lock[i] = nullptr; }
                for (int turn = 0; turn < 6 && good; ++turn) { const int target = turn == 0 ? 1 : below(2), index = below(3); good = same("a press on a save in use", round, [&](int i) { fgo_frontend_view_pointer(front[i], now_ns, target, index); }); } for (int i = 0; i < 2; ++i) if (lock[i]) fgo_profile_lock_release(lock[i]); } }
        /* the image */
        const u32 n = below(5); for (int i = 0; i < 2; ++i) { memset(&frame[i], 0, sizeof frame[i]); frame[i].count = n; for (u32 j = 0; j < n; ++j) frame[i].layer[j] = {(int)j, 7, j + 1, 3, nullptr, 100 + j}; } const u32 w = k < 3 ? 0 : 320, h = k < 3 ? 0 : 180;
        if (good) good = same("an image", round, [&](int i) { i ? fgo_menu_present(both[1], front[1], now_ns, layers, w, h, &frame[1]) : old_present(both[0], front[0], now_ns, layers, w, h, &frame[0]); note("%u layers", frame[i].count); char d[1200]; fgo_frontend_describe(front[i], d, sizeof d); const bool path = strstr(d, "screen=about") || strstr(d, root[i].c_str()); /* drawn, and not the same */ for (u32 j = 0; j < frame[i].count && j < 4; ++j) { auto &l = frame[i].layer[j]; uint64_t sum = 14695981039346656037ull; if (l.pixels && !path && !(k % 16)) for (u32 q = 0; q < l.w * l.h; q += 7) sum = (sum ^ l.pixels[q]) * 1099511628211ull; note("layer %d %d %u %u %llu %llx", l.x, l.y, l.w, l.h, (unsigned long long)l.version, (unsigned long long)sum); } });
        /* the registration */
        if (one_in(20)) { const u64 r = B + 0x1c92b10; card = one_in(5) ? 0 : B + 0x600; M32(B + 0x680) = one_in(3) ? 8 : 9; const bool far_name = one_in(3); const char *name = NAMES[below(4)]; const u64 at = far_name ? B + 0x800 : r + 0x60; memset((void *)at, 0, 16); memcpy((void *)at, name, strlen(name)); if (far_name) M64(r + 0x60) = at;
            M64(r + 0x70) = one_in(8) ? below(80) : strlen(name); M64(r + 0x78) = one_in(12) ? (far_name ? 16 + below(5000) : below(16)) : far_name ? 31 : 15; M8(r) = (u8)below(2); M32(r + 0x88) = one_in(9) ? 2 : below(2); }
        if (good && one_in(5)) good = same("the registration", round, [&](int i) { i ? fgo_menu_master(both[1]) : old_master(both[0]); });
    }
    /* what is left of the saves */
    if (good) same("the saves", round, [&](int i) { fgo_profile_info list[64]; u32 n = 0; const int st = fgo_profile_list(root[i].c_str(), list, 64, &n); note("%d %u", st, n); for (u32 k = 0; k < n && k < 64; ++k) note("%s %d %s %u %llu %llu", list[k].id, (int)list[k].state, list[k].master_name, list[k].card_count, (unsigned long long)list[k].last_played_unix, (unsigned long long)list[k].play_seconds); });
    fgo_frontend_counters c; fgo_frontend_get_counters(front[0], &c); kinds_of_state |= (c.sessions_started ? 1 : 0) | (c.sessions_ended ? 2 : 0) | (c.starts_cancelled ? 4 : 0) | (c.slots_removed ? 8 : 0) | (c.play_refusals ? 16 : 0) | (c.masters_created ? 32 : 0);
    for (int i = 0; i < 2; ++i) { fgo_frontend_destroy(front[i]); front[i] = nullptr; i ? fgo_menu_destroy(both[1]) : old_destroy(both[0]); fgo_master_session_destroy(session[i]); fgo_local_reader_destroy(reader[i]); }
}
int main(int argc, char **argv) {
    const u64 first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 1, count = argc > 2 ? strtoull(argv[2], nullptr, 0) : 150;
    if (VirtualAlloc((void *)B, GUEST_IMAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)B) { puts("FAIL no room for the image"); return 1; }
    /* a directory of this run alone */
    const auto made = std::filesystem::temp_directory_path() / ("fgo-menu-compare-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    if (!std::filesystem::create_directory(made)) { puts("FAIL no directory"); return 1; } const std::string base = made.generic_string();
    for (u64 n = first; n < first + count && differences < 4; ++n) scenario(n, base);
    fgo_menu_destroy(nullptr); std::error_code ignored; std::filesystem::remove_all(made, ignored); if (argc > 3) for (auto &f : said) puts(f.c_str());
    printf("%llu images, %llu lines, %zu kinds of lines, %llu sessions, seen %llx\n", images, lines, said.size(), sessions_begun, kinds_of_state);
    if (count >= 100 && !differences && (said.size() < 14 || lines < 900 || sessions_begun < 100 || kinds_of_state != 63)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
