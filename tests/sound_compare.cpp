/* The output device of the game's sound engine: guest_sound.inc against the Rust one (src/runtime-rs/src/guest/sound.rs). No
 * game data.
 *
 * Each call is made on both devices, with the same registers and the same memory; the answers, the memory (an interface by its
 * name, not its address), the log and the final report must be the same. A period is given when it was asked for, or while the
 * stream does not run, so that what the clock decides stays out of the comparison. With the system's output nothing is played.
 *
 * sound_compare <directory of its own> <first scenario> <how many> */
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#include "guest_sound.h"
namespace fs = std::filesystem;
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
#undef M16
#undef M32
#undef M64
#define M16(a) (*(uint16_t *)(a))
#define M32(a) (*(uint32_t *)(a))
#define M64(a) (*(u64 *)(a))

/* ---- what the two versions need of the executor ---- */
struct GT { u64 cur_ret; };
typedef void (*adapter)(GT *, cpu_t *);
typedef void *HANDLE; typedef uint8_t u8_; typedef uint16_t u16;
static std::string logs[2]; static int side; static char work_dir[1024]; static uint32_t hits_[1] = {77};
struct Hits { uint32_t operator[](unsigned) const { return hits_[0]; } }; static Hits hits;
static void blogf(const char *form, ...) { char text[4096]; va_list a; va_start(a, form); vsnprintf(text, sizeof text, form, a); va_end(a); logs[side] += text; logs[side] += '\n'; }
static u64 rva_or(u64 v) { return v; }
static std::atomic<unsigned> asked[2]; static bool guest_event_set(u64 event) { ++asked[event & 1]; return true; }
static std::map<std::string, u64> names; static std::vector<adapter> functions[2]; static std::map<u64, adapter> called[2];
static u64 portable_host_function(const char *name, adapter fn) { const u64 at = 0x1000 + 16 * names.emplace(name, names.size()).first->second; called[side][at] = fn; return at; }
static std::map<std::string, std::string> settings; static char *setting(const char *name) { const auto i = settings.find(name); return i == settings.end() ? nullptr : (char *)i->second.c_str(); }
#define getenv setting
namespace old {
#include "guest_sound.inc"
}
namespace rust {
#include "guest_sound_rust.inc"
}
#undef getenv
static uint64_t rng;
static uint64_t next() { uint64_t z = rng += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }

enum { ENUMERATOR, DEVICE, CLIENT, RENDER, OBJECTS };
static const unsigned SLOTS[OBJECTS] = {8, 8, 16, 6};
static u64 object[2][OBJECTS], buffer_of[2], format_of[2];
static u8 memory[2][1024]; static fs::path folder[2]; static u32 answers_ok[16], answers_bad[16], asks; static uint64_t captured, given, refused_total, ran;
/* what a pointer in the game's memory is */
static u64 named(int s, u64 v) { for (int i = 0; i < OBJECTS; ++i) if (object[s][i] && v == object[s][i]) return 0xf0 + i; return v && v == buffer_of[s] ? 0xe0 : v && v == format_of[s] ? 0xe1 : v; }
struct Failure {};
static void fail(const char *what) { printf("FAIL %s\n%s---\n%s", what, logs[0].c_str(), logs[1].c_str()); throw Failure{}; }
/* Slot `slot` of an interface; `out` is where a pointer is written, or null. */
static u32 call(int on, unsigned slot, u64 rdx, u64 r8, u64 r9, u64 fifth, u64 sixth, int out = -1, bool odd_object = false) {
    static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); u64 rax[2]; u8 seen[2][sizeof memory[0]];
    const auto place = [&](int s, u64 v) { return v >= 0x10 && v < 0x10 + sizeof memory[0] ? (u64)memory[s] + v - 0x10 : v; }; /* a small number stands for a place in the memory */
    for (side = 0; side < 2; ++side) {
        const u64 table = M64(object[side][on]), function = M64(table + 8 * slot); GT t = {0xd39ad0}; cpu_t *s = cpu; alignas(16) u64 stack[16] = {}; stack[4] = place(side, fifth); stack[5] = place(side, sixth);
        const bool plain = function == names["unsupported"] * 16 + 0x1000 || odd_object; R64(RAX) = ~0ull; R64(RCX) = plain ? 0x77 : object[side][on]; R64(RDX) = place(side, rdx); R64(R8_) = place(side, r8); R64(R9_) = place(side, r9); R64(RSP) = (u64)stack;
        snprintf(work_dir, sizeof work_dir, "%s", folder[side].string().c_str()); called[side].at(function)(&t, cpu); rax[side] = R64(RAX);
    }
    for (side = 0; side < 2; ++side) { if (out >= 0) M64(memory[side] + out) = named(side, M64(memory[side] + out)); memcpy(seen[side], memory[side], sizeof seen[side]); } side = 0;
    ++asks; ++(rax[0] ? answers_bad : answers_ok)[slot]; if (rax[0] != rax[1]) { printf("object %d slot %u: %llx %llx\n", on, slot, (unsigned long long)rax[0], (unsigned long long)rax[1]); fail("another answer"); }
    if (memcmp(seen[0], seen[1], sizeof seen[0])) { printf("object %d slot %u\n", on, slot); fail("other memory"); } if (logs[0] != logs[1]) fail("another log"); return (u32)rax[0];
}
static const u8 IID_CLIENT[16] = {0x4c, 0xad, 0xb9, 0x1c, 0xfa, 0xdb, 0x32, 0x4c, 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}, IID_RENDER[16] = {0xfc, 0xac, 0x94, 0xf2, 0x46, 0x31, 0x83, 0x44, 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2};
static std::string read(const fs::path &p) { std::ifstream in(p, std::ios::binary); std::stringstream s; s << in.rdbuf(); return s.str(); }
/* The first time, the pointer that both write is learnt before it is compared. */
static void learn(int on, unsigned slot, u64 rdx, u64 r8, u64 r9, u64 fifth, int out, u64 (*into)[2], int index) {
    static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t));
    for (side = 0; side < 2; ++side) { const auto place = [&](u64 v) { return v >= 0x10 && v < 0x10 + sizeof memory[0] ? (u64)memory[side] + v - 0x10 : v; }; GT t = {0xd39ad0}; cpu_t *s = cpu; alignas(16) u64 stack[16] = {}; stack[4] = place(fifth);
        R64(RCX) = object[side][on]; R64(RDX) = place(rdx); R64(R8_) = place(r8); R64(R9_) = place(r9); R64(RSP) = (u64)stack; called[side].at(M64(M64(object[side][on]) + 8 * slot))(&t, cpu); if (R64(RAX)) fail("no interface");
        if (into) (*into)[side] = M64(memory[side] + out); else object[side][index] = M64(memory[side] + out); M64(memory[side] + out) = 0; } side = 0;
}
static bool scenario(const fs::path &base, uint64_t seed) try {
    rng = seed * 7919; names.clear(); settings.clear(); memset(object, 0, sizeof object); memset(buffer_of, 0, sizeof buffer_of); memset(format_of, 0, sizeof format_of);
    const bool device = seed % 12 == 0; const bool said = device || chance(70);
    if (chance(60)) settings["FGO_AUDIO_PAIR"] = chance(50) ? "rear" : chance(50) ? "front" : "other"; static const char *VOLUMES[] = {"0", "35", "100", "250", "-4", " +60%", "loud", "99999999999999999999"}; if (chance(80)) settings["FGO_AUDIO_VOLUME"] = VOLUMES[below(8)];
    const bool capture = chance(25); if (capture) settings["FGO_AUDIO_CAPTURE_SECONDS"] = chance(80) ? "2" : "0";
    for (side = 0; side < 2; ++side) { logs[side].clear(); called[side].clear(); asked[side] = 0; folder[side] = base / std::to_string(side); fs::remove_all(folder[side]); fs::create_directories(folder[side]); snprintf(work_dir, sizeof work_dir, "%s", folder[side].string().c_str());
        const char *mode = !said ? nullptr : device ? "device" : "null"; side ? rust::portable_audio_create(mode, device) : old::portable_audio_create(mode, device); object[side][ENUMERATOR] = side ? rust::portable_audio_enumerator() : old::portable_audio_enumerator(); }
    side = 0; if (old::portable_audio_backend() != rust::portable_audio_backend()) fail("backend"); memset(memory, 0, sizeof memory);
    const auto at = [](unsigned offset) { return (u64)0x10 + offset; }; enum { OUT = 0, OUT2 = 16, IID = 64, FORMAT = 128 };
    const auto both = [&](unsigned offset, const void *data, size_t n) { for (auto &m : memory) memcpy(m + offset, data, n); };
    learn(ENUMERATOR, 4, 0, 0, at(OUT), 0, OUT, nullptr, DEVICE); both(IID, IID_CLIENT, 16); learn(DEVICE, 3, at(IID), 0, 0, at(OUT), OUT, nullptr, CLIENT); learn(CLIENT, 8, at(OUT), 0, 0, 0, OUT, &format_of, 0);
    if (memcmp((void *)format_of[0], (void *)format_of[1], 0x28)) fail("mix format"); bool open = false, event = false, runs = false; unsigned frames = 0, submits = 0;
    const auto tables = [&] { for (int o = 0; o < OBJECTS; ++o) if (object[0][o]) for (unsigned i = 0; i < SLOTS[o]; ++i) if (M64(M64(object[0][o]) + 8 * i) != M64(M64(object[1][o]) + 8 * i)) fail("a table"); };
    for (int step = 0; step < 260; ++step) {
        for (unsigned i = 0; i < 64; i += 8) { const u64 v = next(); both(i, &v, 8); }
        const int on = chance(8) ? below(OBJECTS) : open && object[0][RENDER] && chance(70) ? RENDER : CLIENT; if (!object[0][on]) continue;
        const u64 junk = next(), out = chance(5) ? 0 : at(OUT); unsigned slot = below(SLOTS[on]); if (on == CLIENT && !open && step > 30 && chance(30)) slot = 3; if (on == CLIENT && open && chance(20)) slot = below(2) ? 13 : 14; if (on == CLIENT && event && !runs && chance(20)) slot = 10;
        if (slot == 0) { call(on, 0, junk, out, junk, junk, junk, out ? OUT : -1); continue; }
        if (slot == 1) { call(on, 1, junk, junk, junk, junk, junk); continue; }
        if (slot == 2) { const bool odd = chance(80); if (on == CLIENT && !odd && runs && chance(60)) continue; call(on, 2, junk, junk, junk, junk, junk, -1, odd); if (on == CLIENT && !odd) runs = false; continue; }
        if (on == ENUMERATOR && slot == 4) { call(on, slot, chance(60) ? junk & ~0xffffffffull : junk, junk, out, junk, junk, out ? OUT : -1); continue; }
        if ((on == DEVICE && slot == 3) || (on == CLIENT && slot == 14)) {
            u8 id[16]; memcpy(id, on == DEVICE ? IID_CLIENT : IID_RENDER, 16); if (chance(20)) id[below(16)] ^= 1u << below(8); both(IID, id, 16); const u64 name = chance(5) ? 0 : at(IID);
            if (on == CLIENT && open && !object[0][RENDER]) { both(IID, IID_RENDER, 16); learn(CLIENT, 14, at(IID), at(OUT), 0, 0, OUT, nullptr, RENDER); tables(); continue; }
            on == DEVICE ? call(on, slot, name, junk, junk, out, junk, out ? OUT : -1) : call(on, slot, name, out, junk, junk, junk, out ? OUT : -1); continue; }
        if (on == CLIENT && (slot == 3 || slot == 7)) {
            u8 f[0x28]; memcpy(f, (void *)format_of[0], sizeof f); if (chance(40)) { static const u8 KEY[] = {0, 1, 2, 3, 4, 6, 7, 0xc, 0xe, 0x10, 0x11, 0x18, 0x1a, 0x1c, 0x1e, 8, 0x14, 0x26}; f[KEY[below(sizeof KEY)]] ^= 1u << below(8); } both(FORMAT, f, sizeof f); const u64 format = chance(4) ? 0 : at(FORMAT);
            if (slot == 7) { call(on, 7, junk, format, junk, junk, junk); continue; }
            static const u64 EDGE[] = {0, 9999, 10000, 14512, 2000000, 2000001, ~0ull, 1857500}; const u64 duration = chance(25) ? EDGE[below(8)] : 15000 + below(30000);
            if (!call(on, 3, junk, chance(90) ? junk | 0x40000 : junk & ~0x40000ull, duration, junk, format) && !open) { open = true; frames = (unsigned)((double)duration * 44100.0 / 10000000.0 + 0.5); } continue; }
        if (on == CLIENT && slot == 13) { const u64 given_event = chance(10) ? 0 : 0x5000; if (!open || !given_event) { call(on, 13, given_event, junk, junk, junk, junk); continue; }
            /* one event for each */ static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); for (side = 0; side < 2; ++side) { GT t = {}; cpu_t *s = cpu; R64(RCX) = object[side][CLIENT]; R64(RDX) = 0x5000 + side; called[side].at(M64(M64(object[side][CLIENT]) + 8 * 13))(&t, cpu); if (R64(RAX)) fail("set event"); } side = 0; event = true; continue; }
        if (on == CLIENT && slot == 10) { if (device || runs) continue; asked[0] = asked[1] = 0; if (!call(on, 10, junk, junk, junk, junk, junk)) { runs = true; submits = 0; ++ran; } continue; }
        if (on == CLIENT && slot == 11) { if (runs && chance(70)) continue; call(on, 11, junk, junk, junk, junk, junk); runs = false; continue; }
        if (on == CLIENT && slot == 9) { call(on, 9, chance(20) ? 0 : at(OUT), chance(20) ? 0 : at(OUT2), junk, junk, junk); continue; }
        if (on == CLIENT && (slot == 4 || slot == 6 || slot == 8)) { call(on, slot, out, junk, junk, junk, junk, slot == 8 && out ? OUT : -1); continue; }
        if (on == RENDER && slot == 3) { if (!buffer_of[0]) { learn(RENDER, 3, (7ull << 32) | frames, at(OUT), 0, 0, OUT, &buffer_of, 0); if ((buffer_of[0] | buffer_of[1]) & 15) fail("buffer address"); continue; }
            call(on, 3, (junk & ~0xffffffffull) | (chance(90) ? frames : below(9000)), out, junk, junk, junk, out ? OUT : -1); continue; }
        if (on == RENDER && slot == 4) { if (device || !buffer_of[0]) continue; const unsigned n = chance(90) ? frames : chance(50) ? 0 : frames + 1;
            if (runs && n == frames) { const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3); while (asked[0] <= submits || asked[1] <= submits) { if (std::chrono::steady_clock::now() > until) fail("no period is asked for"); std::this_thread::sleep_for(std::chrono::microseconds(200)); } ++submits; }
            for (unsigned i = 0; i < 4 * frames; ++i) { const int16_t v = chance(1) ? (int16_t)next() : (int16_t)(i * 37); ((int16_t *)buffer_of[0])[i] = ((int16_t *)buffer_of[1])[i] = v; }
            call(on, 4, (junk & ~0xffffffffull) | n, chance(20) ? junk | 2 : junk & ~2ull, junk, junk, junk); given += n == frames; continue; }
        if (chance(10)) { const u32 volume = below(120); const fgo_status a = old::portable_audio_volume(volume), b = rust::portable_audio_volume(volume); if (a != b) fail("volume"); }
        const u64 function = M64(M64(object[0][on]) + 8 * slot); if (function != names["unsupported"] * 16 + 0x1000) continue; call(on, slot, junk, junk, junk, junk, junk);
    }
    tables(); fgo_guest_sound_summary sums[2] = {}; std::string reports[2]; const bool nowhere = chance(5);
    for (side = 0; side < 2; ++side) { const std::string path = nowhere ? (folder[side] / "none/x.json").string() : (folder[side] / "x.json").string(); const bool ok = side ? rust::portable_audio_end(path.c_str(), sums[1]) : old::portable_audio_end(path.c_str(), sums[0]); if (ok == nowhere) fail("the report's result"); reports[side] = read(path); if (!nowhere && reports[side].size() < 400) fail("no report"); }
    side = 0; static const std::regex TIMED("\"(framesPlayed|underrunFrames|periodRequests)\":[0-9]+"), PLAYED("[0-9]+ frames played, [0-9]+ underrun frames");
    for (auto &r : reports) { r = std::regex_replace(r, TIMED, "$1"); while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back(); } /* the old one ends the line as Windows does */ for (auto &l : logs) l = std::regex_replace(l, PLAYED, "played");
    for (auto &s : sums) { refused_total += s.refused; s.output.frames_played = s.output.underrun_frames = s.output.requests = 0; s.output.queued_frames = 0; }
    if (reports[0] != reports[1]) { printf("%s%s", reports[0].c_str(), reports[1].c_str()); fail("another report"); } if (logs[0] != logs[1]) fail("another log at the end"); if (memcmp(&sums[0], &sums[1], sizeof sums[0])) fail("another summary");
    if (fs::exists(folder[0] / "audio-capture.wav") != fs::exists(folder[1] / "audio-capture.wav") || read(folder[0] / "audio-capture.wav") != read(folder[1] / "audio-capture.wav")) fail("the capture"); captured += read(folder[1] / "audio-capture.wav").size() > 1000;
    /* the game may still release its interfaces */ call(CLIENT, 2, 0, 0, 0, 0, 0); return true;
} catch (const Failure &) { printf("scenario %llu\n", (unsigned long long)seed); return false; }
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    const fs::path base = fs::absolute(argv[1]); fs::remove_all(base); const uint64_t first = strtoull(argv[2], nullptr, 10), count = strtoull(argv[3], nullptr, 10); int bad = 0;
    for (uint64_t seed = first; seed < first + count && bad < 3; ++seed) bad += !scenario(base, seed);
    for (int i = 0; i < 16; ++i) printf("slot %2d: %6u served %6u refused\n", i, answers_ok[i], answers_bad[i]);
    printf("%u calls, %llu periods given, %llu not taken, %llu streams, %llu captures, %d scenarios differ\n", asks, (unsigned long long)given, (unsigned long long)refused_total, (unsigned long long)ran, (unsigned long long)captured, bad);
    const bool enough = given > count * 10 && refused_total > count / 4 && ran > count / 2 && captured > count / 12 && answers_ok[3] > count / 2 && answers_bad[3] > count; if (!enough) puts("FAIL: a case is hardly tried");
    std::error_code ignored; fs::remove_all(base, ignored); return bad || !enough;
}
