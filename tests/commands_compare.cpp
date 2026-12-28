/* The game's graphics commands: guest_commands.inc against the Rust version (src/runtime-rs/src/guest/commands.rs). Both get
 * the same calls, with a made-up renderer that answers alike; the outcome, the registers, what the renderer and the observers
 * are given, the lines, the first times and the files must be the same. */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>
#define fgo_commands_create old_create
#define fgo_commands_destroy old_destroy
#define fgo_commands_info old_info
#define fgo_commands_direct old_direct
#define fgo_commands_call old_call
#define fgo_commands_watching old_watching
#define fgo_commands_firsts_get old_firsts_get
#define fgo_commands_end old_end
#include "guest_commands.inc"
#undef fgo_commands_create
#undef fgo_commands_destroy
#undef fgo_commands_info
#undef fgo_commands_direct
#undef fgo_commands_call
#undef fgo_commands_watching
#undef fgo_commands_firsts_get
#undef fgo_commands_end
extern "C" {
fgo_commands *fgo_commands_create(const fgo_commands_host *);
void fgo_commands_destroy(fgo_commands *);
const fgo_command_info *fgo_commands_info(const fgo_commands *, uint32_t);
int fgo_commands_direct(fgo_commands *, void *, void *, uint32_t);
uint32_t fgo_commands_call(fgo_commands *, void *, uint32_t, uint32_t *);
int fgo_commands_watching(const fgo_commands *);
void fgo_commands_firsts_get(const fgo_commands *, fgo_commands_firsts *);
void fgo_commands_end(fgo_commands *);
}
typedef uint64_t U; typedef uint32_t u32;
static U state, differences, steps, outcomes[4], direct[2], files; static std::set<std::string> lines; static u32 longest;
static U any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static const char *NAMES[] = {"glBindBuffer", "glDeleteBuffers", "glUnmapNamedBuffer", "glMapNamedBufferRange", "glMapBufferRange", "glNamedBufferSubData", "glFlushMappedNamedBufferRange", "glCopyNamedBufferSubData",
    "glGetNamedBufferParameterui64vNV", "glMakeNamedBufferResidentNV", "glActiveTexture", "glUseProgram", "glBindVertexArray", "glBindFramebuffer", "glBindTextureUnit", "glBindSampler", "glBindTexture",
    "glBufferAddressRangeNV", "glBindBufferRange", "glBindBufferBase", "glShaderSource", "glCreateShader", "glDispatchCompute", "glMultiDrawElementsBaseVertex", "glDrawArraysInstanced", "glDrawElementsInstancedBaseVertex",
    "glMultiDrawArrays", "glClear", "glEnable", "glUniform4fv", "glDrawBuffers", "glDra", "glMultiDraw", "glViewportIndexedfWithANameThatIsLongerThanTheRoomForIt", "glDrawElementsWithANameThatIsLongerThanTheRoomForItToo"};
enum { COUNT = sizeof NAMES / sizeof *NAMES, IMAGE_BYTES = 0x40000, FIRST = 0x1480010 };

static std::vector<std::string> notes[2], *now; static uint8_t *image; static u32 pass, answer, want_sources; static U result_now; static bool refuse_direct; static fgo_indexed_snapshot lists_now; static bool no_lists;
static void note(const char *format, ...) { char t[900]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); now->push_back(t); }
static std::string words(const fgo_stream_args &a) { std::string s; char t[24]; for (U x : a.i) { snprintf(t, sizeof t, " %llx", (unsigned long long)x); s += t; } for (U x : a.x) { snprintf(t, sizeof t, " %llx", (unsigned long long)x); s += t; } return s; }
static void differ(const char *what, const std::string &a = "", const std::string &b = "") { if (++differences <= 10) printf("DIFFERENT at step %llu: %s\n  C++  %.600s\n  Rust %.600s\n", (unsigned long long)steps, what, a.c_str(), b.c_str()); }
static std::map<std::string, std::string> all_files(const std::string &folder) {
    std::map<std::string, std::string> m; for (auto &e : std::filesystem::recursive_directory_iterator(folder)) if (e.is_regular_file()) { std::string s; if (FILE *f = fopen(e.path().string().c_str(), "rb")) { char b[65536]; for (size_t n; (n = fread(b, 1, sizeof b, f)) != 0;) s.append(b, n); fclose(f); } m[std::filesystem::relative(e.path(), folder).generic_string()] = s; } return m; }
static u32 arguments_of(const char *name) { const size_t n = strlen(name); return n % 3 == 0 ? 0 : n % 3 == 1 ? 4 : 8; }
static int direct_call(void *queue, const char *name, u32 n, U a, U b, U c, U d, const U *others) { note("direct %d %s %u %llx %llx %llx %llx %llx %llx", queue == &state, name, n, (unsigned long long)a, (unsigned long long)b, (unsigned long long)c, (unsigned long long)d, (unsigned long long)others[0], (unsigned long long)others[3]); return !refuse_direct; }

static void one_run(const std::string &directory, u32 run, u32 rounds) {
    const std::string folder[2] = {directory + "/cxx", directory + "/rust"}; for (auto &f : folder) { std::filesystem::remove_all(f); std::filesystem::create_directories(f); }
    std::vector<fgo_command_slot> slots; for (u32 k = 0; k < COUNT; ++k) if (!one_in(12)) slots.push_back({FIRST + 8 * k, NAMES[k]});
    slots.push_back({FIRST + 8 * 600, "glTooFar"}); slots.push_back({FIRST + 8 * 40 + 4, "glBetween"}); slots.push_back({FIRST, "glSecondOfItsPlace"}); if (one_in(2)) std::swap(slots.front(), slots.back());
    fgo_commands_host host = {}; host.image = (U)image; host.image_bytes = IMAGE_BYTES; host.slots = slots.data(); host.slot_count = run % 20 == 19 ? 0 : (u32)slots.size(); host.trace = run % 3 != 0; host.trace_from = one_in(2) ? below(30) : 0;
    host.arguments = arguments_of; host.direct = direct_call;
    host.call = [](const char *name, const fgo_stream_args *a, U *result) -> u32 { note("call %s%s", name, words(*a).c_str()); *result = result_now; return answer; };
    host.lists = [](void *, const fgo_stream_args *a, U sp, U ret, u32 known, U bytes) -> const fgo_indexed_snapshot * { note("lists%s sp %llx ret %llx range %u %llu", words(*a).c_str(), (unsigned long long)sp, (unsigned long long)ret, known, (unsigned long long)bytes); return no_lists ? nullptr : &lists_now; };
    host.observe = [](void *, const fgo_command_info *i, const fgo_stream_args *a, U ret, u32 after) { note("observe %s %u%s ret %llx", i->name, after, words(*a).c_str(), (unsigned long long)ret); };
    host.function = [](U at) -> u32 { return (u32)(at >> 5 & 0xffffff); }; host.pass = [] { return pass; }; host.sources = [] { return want_sources; }; host.log = [](const char *t) { now->push_back(t); lines.insert(std::string(t).substr(0, 16)); };
    fgo_commands *it[2]; for (int k = 0; k < 2; ++k) { host.directory = folder[k].c_str(); it[k] = k ? fgo_commands_create(&host) : old_create(&host); }
    for (u32 s = FIRST - 24; s < FIRST + 8 * 700; s += 4) { const auto a = *old_info(it[0], s), b = *fgo_commands_info(it[1], s); if (strcmp(a.name, b.name) || a.buffers != b.buffers || a.key != b.key || a.flags != b.flags || a.arguments != b.arguments) differ("what a cell is", a.name, b.name); }
    /* the texts of shaders: in the image, or not */
    static char heap[4][3000]; for (auto &h : heap) { for (char &c : h) c = (char)(' ' + below(90)); h[1 + below(2998)] = 0; h[2999] = 0; }
    alignas(16) static uint8_t cpu[2][0x3000]; static U stack[64];
    for (u32 round = 0; round < rounds; ++round) {
        ++steps; pass = round / 40; answer = one_in(40) ? 1 + below(4) : 0; want_sources = !one_in(5); result_now = one_in(3) ? any() : below(9); refuse_direct = one_in(9); no_lists = one_in(30);
        for (u32 at = 0; at < 0x2000; at += 8) { const U v = one_in(4) ? any() * any() : below(5); memcpy(cpu[0] + at, &v, 8); }
        stack[0] = one_in(9) ? (one_in(2) ? any() : (U)image + IMAGE_BYTES) : (U)image + below(IMAGE_BYTES); for (u32 k = 1; k < 64; ++k) stack[k] = one_in(3) ? any() * any() : below(7);
        const U sp = (U)stack; memcpy(cpu[0] + 0x20, &sp, 8);
        const u32 pick = below(COUNT + 2), slot = pick >= COUNT ? FIRST - 8 + below(9000) : FIRST + 8 * pick; const char *name = old_info(it[0], slot)->name;
        const auto put = [&](u32 at, U v) { memcpy(cpu[0] + at, &v, 8); };
        if (!strcmp(name, "glShaderSource")) { static U text; static int32_t length; text = one_in(9) ? 0 : one_in(3) ? (U)image + 64 : (U)heap[below(4)]; length = one_in(2) ? -1 : (int32_t)below(800); put(0x10, one_in(12) ? below(4) : 1 | (one_in(3) ? any() << 32 : 0)); put(0x80, one_in(12) ? 0 : (U)&text); put(0x88, one_in(2) ? 0 : (U)&length); }
        if (!strcmp(name, "glBufferAddressRangeNV") && !one_in(3)) { put(8, 0x8f29 | (one_in(4) ? any() << 32 : 0)); put(0x10, one_in(4) ? below(3) : any() << 32); }
        lists_now.status = one_in(12) ? FGO_INVALID : FGO_OK; lists_now.drawcount = (int32_t)below(one_in(5) ? 513 : 4); lists_now.total_indices = 0; for (int32_t k = 0; k < lists_now.drawcount; ++k) { lists_now.count[k] = 6 * (int32_t)below(50); lists_now.total_indices += lists_now.count[k]; lists_now.indices[k] = any(); lists_now.basevertex[k] = (int32_t)any(); }
        if (lists_now.drawcount > (int32_t)longest) longest = lists_now.drawcount;
        memcpy(cpu[1], cpu[0], sizeof cpu[0]); u32 outcome[2], status[2] = {77, 77}; const bool short_way = one_in(3);
        for (int k = 0; k < 2; ++k) { now = &notes[k]; now->clear();
            if (short_way) outcome[k] = k ? fgo_commands_direct(it[k], &state, cpu[k], slot) : old_direct(it[k], &state, cpu[k], slot); else outcome[k] = k ? fgo_commands_call(it[k], cpu[k], slot, &status[k]) : old_call(it[k], cpu[k], slot, &status[k]); }
        if (short_way) ++direct[outcome[0] != 0]; else ++outcomes[outcome[0] & 3];
        if (outcome[0] != outcome[1] || status[0] != status[1]) differ("outcome", std::to_string(outcome[0]) + " " + std::to_string(status[0]), std::to_string(outcome[1]) + " " + std::to_string(status[1]));
        if (memcmp(cpu[0], cpu[1], sizeof cpu[0])) differ("registers", name);
        if (notes[0] != notes[1]) { size_t k = 0; while (k < notes[0].size() && k < notes[1].size() && notes[0][k] == notes[1][k]) ++k; differ("notes", k < notes[0].size() ? notes[0][k] : "none", k < notes[1].size() ? notes[1][k] : "none"); }
        fgo_commands_firsts f[2]; memset(f, 0, sizeof f); old_firsts_get(it[0], &f[0]); fgo_commands_firsts_get(it[1], &f[1]); if (memcmp(&f[0], &f[1], offsetof(fgo_commands_firsts, draw_name)) || strcmp(f[0].draw_name, f[1].draw_name)) differ("first times", f[0].draw_name, f[1].draw_name);
        if (!old_watching(it[0]) != !fgo_commands_watching(it[1])) differ("watching");
    }
    old_end(it[0]); fgo_commands_end(it[1]); if (!old_watching(it[0]) != !fgo_commands_watching(it[1])) differ("watching at the end");
    const auto a = all_files(folder[0]), b = all_files(folder[1]); files += a.size(); if (a != b) { std::string x, y; for (auto &[n, t] : a) if (!b.count(n) || b.at(n) != t) { x = n + ": " + t; y = b.count(n) ? b.at(n) : "no such file"; size_t k = 0; const std::string &w = a.at(n); while (k < w.size() && k < y.size() && w[k] == y[k]) ++k; x = n + " at " + std::to_string(k) + ": " + w.substr(k > 200 ? k - 200 : 0, 400); y = y.substr(k > 200 && k <= y.size() ? k - 200 : 0, 400); break; } differ("files", x, y); }
    old_destroy(it[0]); fgo_commands_destroy(it[1]);
}
int main(int argc, char **argv) {
    const std::string directory = argc > 1 ? argv[1] : "commands-compare-test"; image = (uint8_t *)calloc(1, IMAGE_BYTES + 16); memcpy(image + 64, "void main(){}", 13);
    for (u32 run = 0; run < 60; ++run) { state = 0x9e3779b97f4a7c15ull * (run + 1); any(); one_run(directory, run, run == 1 ? 40000 : 1200); }
    printf("%llu calls: %llu done, %llu unknown, %llu lists refused, %llu refused; the short way %llu taken, %llu not; %zu kinds of lines, %llu files, up to %u draws\n", (unsigned long long)steps, (unsigned long long)outcomes[0], (unsigned long long)outcomes[1], (unsigned long long)outcomes[2], (unsigned long long)outcomes[3], (unsigned long long)direct[1], (unsigned long long)direct[0], lines.size(), (unsigned long long)files, longest);
    const bool enough = outcomes[0] > 40000 && outcomes[1] > 200 && outcomes[2] > 100 && outcomes[3] > 600 && direct[1] > 8000 && direct[0] > 8000 && lines.size() == 3 && files > 300 && longest > 500; if (!enough) printf("not enough was reached\n");
    printf("%s: %llu differences\n", differences || !enough ? "FAIL" : "PASS", (unsigned long long)differences); return differences || !enough;
}
