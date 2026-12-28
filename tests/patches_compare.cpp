/* What is changed in the mapped image: guest_patches.inc against the Rust version (src/runtime-rs/src/guest/patches.rs). A
 * made-up image with a section table, labels and display modes, and made-up language packs; the log, the pieces that were
 * opened and the image afterwards must be the same.
 *
 * patches_compare <directory of its own> <first round> <how many> */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>
typedef uint32_t u32; typedef unsigned long long u64;
static std::map<std::string, u64> said;
static int say(char *text, size_t room, const char *format, va_list list) { ++said[format]; return vsnprintf(text, room, format, list); }
#define fgo_patches_language old_language
#define fgo_patches_wording old_wording
#define fgo_patches_display old_display
#define vsnprintf say
#include "guest_patches.inc"
#undef vsnprintf
#undef fgo_patches_language
#undef fgo_patches_wording
#undef fgo_patches_display
extern "C" {
void fgo_patches_language(const fgo_patches_host *, const char *, const char *);
void fgo_patches_wording(const fgo_patches_host *);
void fgo_patches_display(const fgo_patches_host *, uint32_t, uint32_t);
}
namespace fs = std::filesystem;
static uint64_t state, differences, calls, changed, limited;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static const u32 IMAGE = 0x2039000, LABEL = 0x1398090, MODE = 0x1315ee0 + 17 * 0x1c;
/* only these pieces are ever written: comparing the whole image each time would take most of the test */
static const struct { u32 at, bytes; } PIECES[] = {{0, 0x10000}, {MODE - 0x100, 0x200}, {LABEL - 0x100, 0x200}};
static uint8_t *image; static std::string notes; static bool refuse;
static void note(const char *format, ...) { char t[3000]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); notes += t; notes += '\n'; }
static std::string pieces() { std::string s; for (auto &p : PIECES) s.append((char *)image + p.at, p.bytes); return s; }
static void restore(const std::string &s) { size_t from = 0; for (auto &p : PIECES) { memcpy(image + p.at, s.data() + from, p.bytes); from += p.bytes; } }
static const fgo_patches_host HOST = {[](const char *t) { note("%s", t); }, [](uint64_t at, uint64_t bytes, uint32_t *before) -> uint32_t { note("open %llx %llu", (u64)at, (u64)bytes); if (refuse) return 0; *before = (u32)bytes ^ 5; return 1; },
    [](uint64_t at, uint64_t bytes, uint32_t before) { note("close %llx %llu %u", (u64)at, (u64)bytes, before); }};
static void word(u32 at, u32 v) { memcpy(image + at, &v, 4); }
static std::string in_quotes(const std::string &s) { std::string o = "\""; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o + "\""; }
static bool scenario(u64 round, const fs::path &base) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any();
    for (auto &p : PIECES) memset(image + p.at, 0, p.bytes);
    /* headers: a table of three sections, whose places in the file are not those in memory */
    const u32 head = 0x80; word(0x3c, head); memcpy(image + head, one_in(40) ? "PX\0\0" : "PE\0\0", 4); image[head + 6] = 3; image[head + 20] = 0xf0; const u32 table = head + 24 + 0xf0;
    const u32 sections[3][4] = {{0x6000, 0x1000, 0x5000, 0x400}, {0x200, LABEL - 0x100, 0x200, 0x5400}, {0x3000, 0x8000, 0x4000, 0x5600}};
    for (u32 i = 0; i < 3; ++i) for (u32 k = 0; k < 4; ++k) word(table + i * 40 + 8 + 4 * k, sections[i][k]);
    if (!one_in(5)) memcpy(image + LABEL, "FREE PLAY", 10); if (one_in(6)) image[LABEL + below(10)] ^= 1 + below(9);
    static const int32_t mode[7] = {2560, 1440, 3, 0, 0, 2560, 1440}; if (!one_in(6)) memcpy(image + MODE, mode, sizeof mode); if (one_in(6)) image[MODE + below(28)] ^= 1;
    std::string json = "[", sep; u32 at = 0x10;
    for (u32 n = one_in(9) ? 0 : 1 + below(40), i = 0; i < n; ++i) {
        const u32 s = below(3), length = below(20); at += 1 + below(200); std::string original, translated;
        for (u32 k = 0; k < length; ++k) original += (char)(32 + below(95)); for (u32 k = below(length + (one_in(4) ? 6 : 1)); k; --k) translated += (char)(32 + below(95)); if (one_in(8)) translated = original;
        const u32 offset = one_in(12) ? below(0x20000) : sections[s][3] + at % (sections[s][2] - 32); const u32 place = offset - sections[s][3];
        if (place < sections[s][2] - 32 && sections[s][1] + place + 32 < IMAGE && !one_in(7)) { u32 to = sections[s][1] + place; if (s != 1 || to + length + 1 < LABEL || to > LABEL + 10) memcpy(image + to, original.c_str(), length + 1); }
        json += sep + "{\"id\":" + in_quotes((one_in(10) ? "other.exe||" : "ago.exe||") + std::to_string(offset)) + ",\"\xe5\x8e\x9f\xe6\x96\x87\":" + in_quotes(original) + ",\"\xe8\xaf\x91\xe6\x96\x87\":" + in_quotes(translated) + "}"; sep = ",";
    }
    json += "]"; if (one_in(12)) json.resize(below((u32)json.size())); const fs::path pack = base / "pack"; fs::create_directories(pack); const fs::path file = pack / "executable-text.json"; fs::remove(file);
    if (!one_in(12)) { std::ofstream(file, std::ios::binary) << json; } fgo_patches_host h = HOST; h.image = (u64)image; h.image_bytes = IMAGE;
    std::string range = std::to_string(below(20)) + "-" + std::to_string(below(40)); if (one_in(5)) range += "x"; if (one_in(9)) range = one_in(2) ? "all" : "5"; const bool ranged = one_in(3); limited += ranged; const std::string name = pack.string();
    for (u32 step = 0; step < 6; ++step) {
        const u32 what = step < 3 ? step : below(3); refuse = one_in(6); const char *p = one_in(15) ? nullptr : one_in(15) ? "" : name.c_str(), *r = ranged ? range.c_str() : nullptr; const u32 w = one_in(5) ? 2560 : 3840, height = one_in(5) ? 1440 : 2160;
        const std::string before = pieces(); std::string out[2], after[2];
        for (int i = 0; i < 2; ++i) { restore(before); notes.clear(); if (what == 0) (i ? fgo_patches_language : old_language)(&h, p, r); else if (what == 1) (i ? fgo_patches_wording : old_wording)(&h); else (i ? fgo_patches_display : old_display)(&h, w, height); out[i] = notes; after[i] = pieces(); }
        ++calls; changed += after[0] != before;
        if (out[0] != out[1] || after[0] != after[1]) { ++differences; printf("round %llu, step %u, change %u, image %s\n--- C++\n%s--- Rust\n%s", round, step, what, after[0] == after[1] ? "same" : "differs", out[0].c_str(), out[1].c_str()); return false; }
    }
    return true;
}
int main(int argc, char **argv) {
    if (argc < 2) return 2; const fs::path base = fs::absolute(argv[1]); const u64 first = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1, count = argc > 3 ? strtoull(argv[3], nullptr, 0) : 6000; image = (uint8_t *)calloc(1, IMAGE);
    for (u64 n = first; n < first + count && differences < 3; ++n) scenario(n, base);
    fgo_patches_language(nullptr, "x", nullptr); fgo_patches_wording(nullptr); fgo_patches_display(nullptr, 3840, 2160);
    if (argc > 4) for (auto &f : said) printf("%llu %s\n", f.second, f.first.c_str());
    printf("%llu calls, %zu kinds of lines, %llu images changed, %llu rounds with a range\n", (u64)calls, said.size(), (u64)changed, (u64)limited);
    if (count >= 1000 && !differences && (said.size() < 8 || changed < count || limited < 100)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", (u64)differences); return differences != 0;
}
