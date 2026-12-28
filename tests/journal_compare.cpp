/* What a session did: guest_journal.inc against the Rust version (src/runtime-rs/src/guest/journal.rs). Both get the same
 * milestones, functions, files and ends; the lines of the log, the answers and the two files must be the same. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>
#define fgo_journal_create old_create
#define fgo_journal_destroy old_destroy
#define fgo_journal_milestone old_milestone
#define fgo_journal_first old_first
#define fgo_journal_functions old_functions
#define fgo_journal_at_main old_at_main
#define fgo_journal_file old_file
#define fgo_journal_process old_process
#define fgo_journal_finish old_finish
#include "guest_journal.inc"
#undef fgo_journal_create
#undef fgo_journal_destroy
#undef fgo_journal_milestone
#undef fgo_journal_first
#undef fgo_journal_functions
#undef fgo_journal_at_main
#undef fgo_journal_file
#undef fgo_journal_process
#undef fgo_journal_finish
extern "C" {
fgo_journal *fgo_journal_create(const fgo_journal_host *);
void fgo_journal_destroy(fgo_journal *);
uint32_t fgo_journal_milestone(const fgo_journal *, uint32_t, uint32_t *);
void fgo_journal_first(fgo_journal *, uint32_t, int32_t);
uint64_t fgo_journal_functions(const fgo_journal *);
void fgo_journal_at_main(fgo_journal *);
void fgo_journal_file(fgo_journal *, const char *, const char *, uint32_t, const char *, uint64_t);
void fgo_journal_process(fgo_journal *, const char *);
uint32_t fgo_journal_finish(fgo_journal *, const fgo_journal_end *);
}
typedef uint64_t U; typedef uint32_t u32; typedef unsigned long long L;
static U state, differences, steps;
static U any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static void differ(const char *what, const std::string &a, const std::string &b) {
    if (++differences > 10) return;
    size_t k = 0; while (k < a.size() && k < b.size() && a[k] == b[k]) ++k; k = k > 80 ? k - 80 : 0;
    printf("DIFFERENT at step %llu: %s\n  C++  %s\n  Rust %s\n", (L)steps, what, a.substr(k, 220).c_str(), b.substr(k, 220).c_str());
}
enum : U { IMAGE = 0x140000000, IMAGE_BYTES = 0x2039000, CODE = 40000 };
static u32 entries[CODE]; static double clock_now; static std::vector<std::string> lines[2]; static int side;
static U address() { switch (below(6)) { case 0: return 0; case 1: return any(); case 2: return IMAGE - 1 + below(2); case 3: return IMAGE + IMAGE_BYTES - below(2); default: return IMAGE + below(IMAGE_BYTES); } }
static U count() { return one_in(5) ? 0 : one_in(9) ? ~0ull - below(9) : any() >> below(57); }
static std::string text(u32 most) { std::string s; for (u32 n = below(most); n--;) s += one_in(9) ? (char)(1 + below(255)) : one_in(12) ? '"' : one_in(12) ? '\\' : (char)(' ' + below(95)); return s; }
static std::string word() { static const char *const w[] = {"KERNEL32.dll", "ucrtbase", "MSVCP140.dll", "stat", "fstream open", "adapter", "pass-through"}; return w[below(7)]; }
static u32 module(U at, char *name, u32 room, U *rva) { if (at % 3 == 0) return 0; const std::string s = at % 7 == 0 ? std::string(room, 'm') : "mod\xc3\xa9 " + std::to_string(at % 1000); memcpy(name, s.data(), s.size()); *rva = at % 0xfffff; return (u32)s.size(); }
static std::string whole(const std::string &path) { std::string s; if (FILE *f = fopen(path.c_str(), "rb")) { char b[65536]; for (size_t n; (n = fread(b, 1, sizeof b, f)) != 0;) s.append(b, n); fclose(f); } return s; }
static void spill(const std::string &path, const std::string &s) { if (FILE *f = fopen(path.c_str(), "wb")) { fwrite(s.data(), 1, s.size(), f); fclose(f); } }
static struct { U milestones, reached, functions, files, processes, threads, imports, trace, no_trace, no_main, failed; } reached;
static fgo_journal_stack stack() { fgo_journal_stack s = {}; s.count = one_in(4) ? 0 : one_in(9) ? 48 : below(48); for (u32 k = 0; k < s.count; ++k) s.frames[k] = below(IMAGE_BYTES); return s; }
static std::vector<fgo_journal_import> list(std::vector<std::string> &kept, u32 n) {
    std::vector<fgo_journal_import> v; kept.reserve(3 * n); while (n--) { kept.push_back(word()); kept.push_back(text(30)); kept.push_back(word()); const size_t k = kept.size(); v.push_back({kept[k - 3].c_str(), kept[k - 2].c_str(), kept[k - 1].c_str(), count(), count(), address(), {any(), 0, count(), count()}, below(IMAGE_BYTES), (int32_t)below(40) - 1}); } return v;
}
static void one_run(const std::string &directory, u32 run) {
    const bool lost = run % 9 == 8; const std::string folder[2] = {directory + (lost ? "/none/cxx" : "/cxx"), directory + (lost ? "/none/rust" : "/rust")}; memset(entries, 0, sizeof entries); clock_now = 0; lines[0].clear(); lines[1].clear();
    std::string named; for (u32 k = below(40); k--;) { char b[40]; snprintf(b, sizeof b, one_in(5) ? "0x%x" : one_in(5) ? "  %X" : "%x", below(CODE)); std::string l = text(one_in(20) ? 900 : 60); for (char &c : l) if (c == '\n') c = ' ';
        named += (one_in(8) ? "# " : one_in(8) ? "zz" : "") + std::string(b) + (one_in(6) ? "\t " : " ") + l + (one_in(3) ? "\r\n" : "\n"); if (one_in(15)) named += "\n"; if (one_in(15)) named += "12\n"; }
    if (one_in(4) && !named.empty()) named.pop_back(); for (auto &f : folder) { for (const char *n : {"/boot_run.json", "/boot_executed.tsv", "/milestones.txt"}) std::filesystem::remove(f + n); if (!one_in(6) && !lost) { spill(f + "/milestones.txt", named); } } if (whole(folder[0] + "/milestones.txt") != whole(folder[1] + "/milestones.txt")) for (auto &f : folder) spill(f + "/milestones.txt", named);
    fgo_journal_host host = {nullptr, IMAGE, IMAGE_BYTES, [] { return clock_now; }, [](const char *t) { lines[side].push_back(t); }, [](U at) { return (u32)(at * 2654435761u >> 9); }, entries}; fgo_journal *it[2];
    for (side = 0; side < 2; ++side) { host.directory = folder[side].c_str(); it[side] = side ? fgo_journal_create(&host) : old_create(&host); }
    std::vector<u32> marks; for (u32 k = 0;; ++k) { u32 a = 1, b = 1; const u32 x = old_milestone(it[0], k, &a), y = fgo_journal_milestone(it[1], k, &b); if (x != y || a != b) { differ("milestone", std::to_string(a), std::to_string(b)); break; } if (!x) break; marks.push_back(a); } reached.milestones += marks.size();
    const u32 rounds = below(900), main = one_in(5) ? ~0u : below(rounds + 1);
    for (u32 round = 0; round < rounds; ++round) { ++steps; clock_now += below(100000) / 777.0;
        if (round == main) { old_at_main(it[0]); fgo_journal_at_main(it[1]); if (one_in(2)) { for (u32 k = 0; k < 50; ++k) ++entries[below(CODE)]; old_at_main(it[0]); fgo_journal_at_main(it[1]); } }
        const u32 rva = !marks.empty() && one_in(9) && marks[0] < CODE ? marks[below((u32)marks.size())] % CODE : below(CODE); const int32_t thread = (int32_t)below(30); entries[rva] += 1 + below(5);
        for (side = 0; side < 2; ++side) (side ? fgo_journal_first : old_first)(it[side], rva, thread);
        if (one_in(6)) { const std::string op = word(), path = text(80), result = text(20); const U from = address(); const u32 where = below(3); const bool none = one_in(9); for (side = 0; side < 2; ++side) (side ? fgo_journal_file : old_file)(it[side], op.c_str(), none ? nullptr : path.c_str(), where, result.c_str(), from); ++reached.files; }
        if (one_in(60)) { const std::string c = text(90); old_process(it[0], c.c_str()); fgo_journal_process(it[1], c.c_str()); ++reached.processes; }
        if (old_functions(it[0]) != fgo_journal_functions(it[1])) differ("functions", "", "");
    }
    if (lines[0] != lines[1]) { size_t k = 0; while (k < lines[0].size() && k < lines[1].size() && lines[0][k] == lines[1][k]) ++k; differ("the log", k < lines[0].size() ? lines[0][k] : "none", k < lines[1].size() ? lines[1][k] : "none"); }
    for (auto &l : lines[0]) reached.reached += l[0] == 'M'; reached.functions += rounds; reached.no_main += main == ~0u;
    fgo_journal_end e = {}; fgo_cadence pace = {}; pace.enabled = one_in(2); pace.target_hz = below(200); pace.passes_planned = count(); pace.controls_run = count(); pace.extra_renders_executed = count(); pace.control_only_passes = count(); pace.forced_first_controls = count(); pace.camera_interpolations = count();
    std::vector<std::string> args, words[2], parts; for (u32 k = below(5); k--;) args.push_back(text(20)); for (int k = 0; k < 5; ++k) parts.push_back("{\"part\":" + std::to_string(any()) + "}"); std::vector<const char *> arg; for (auto &a : args) arg.push_back(a.c_str());
    const std::string profile = word(), kind = text(30), detail = text(300), symbol = text(100);
    e.profile = profile.c_str(); e.arguments = arg.data(); e.argument_count = (u32)arg.size(); e.skipped = below(9); e.skipped_calls = count(); for (int k = 0; k < 5; ++k) e.parts[k] = parts[k].c_str(); e.cadence = &pace; e.kind = kind.c_str(); e.detail = detail.c_str(); e.symbol = symbol.c_str();
    e.thread = (int32_t)below(9) - 1; e.innermost = below(99); e.site = below(9999); e.self_test = one_in(2); e.returns_to = address(); e.target = address(); e.sp = any(); for (U &v : e.stop_arguments) v = count(); for (U &v : e.registers) v = count(); e.stack = stack();
    e.c = {(int32_t)below(9), (int32_t)below(9), (int32_t)below(9) - 1, one_in(2), address()}; e.cpp = {(int32_t)below(3000), (int32_t)below(3000), -1, one_in(2), address()}; e.functions_in_table = below(99999); e.sync_objects = (int32_t)below(99) - 1;
    for (U *v : {&e.entries, &e.direct, &e.indirect, &e.virtual_calls, &e.host_functions, &e.landings, &e.allocations, &e.frees, &e.locks, &e.exits, &e.sections, &e.cpuid, &e.import_table, &e.to_native, &e.from_native, &e.uncaught}) *v = count(); e.exceptions = (int64_t)below(99) - 5; e.exceptions_in_guest = -(int64_t)below(3);
    std::vector<fgo_journal_exception> trace; e.trace_available = !one_in(4); e.trace_enabled = one_in(2); e.trace_capacity = below(99); e.trace_observed = below(99); for (u32 k = below(9); k--;) trace.push_back({below(64), below(9999), (int32_t)below(9) - 1, one_in(2), below(9), below(5), one_in(6) ? 0 : any(), {any(), any(), one_in(5) ? 0 : any(), any()}}); e.trace = trace.data(); e.trace_count = (u32)trace.size(); e.module = module;
    std::vector<fgo_journal_thread> threads; for (u32 k = below(20); k--;) threads.push_back({(int32_t)below(99), 0, count(), count(), count(), count(), count(), count(), count(), count(), count(), count(), count(), count(), count(), stack()});
    const auto imports = list(words[0], below(60)), bindings = list(words[1], below(20)); e.threads = threads.data(); e.thread_count = (u32)threads.size(); e.imports = imports.data(); e.import_count = (u32)imports.size(); e.bindings = bindings.data(); e.binding_count = (u32)bindings.size();
    reached.threads += threads.size(); reached.imports += imports.size(); reached.trace += e.trace_available ? trace.size() : 0; reached.no_trace += !e.trace_available;
    const u32 a = old_finish(it[0], &e), b = fgo_journal_finish(it[1], &e); if (a != b) differ("the end", std::to_string(a), std::to_string(b)); reached.failed += !a; old_destroy(it[0]); fgo_journal_destroy(it[1]);
    for (const char *n : {"/boot_run.json", "/boot_executed.tsv"}) { const std::string x = whole(folder[0] + n), y = whole(folder[1] + n); if (x != y || x.empty() != lost) differ(n, x, y); }
}
/* many threads at once: nothing is lost */
static void together(const std::string &directory) {
    const std::string folder = directory + "/rust"; spill(folder + "/milestones.txt", ""); const fgo_journal_host host = {folder.c_str(), IMAGE, IMAGE_BYTES, [] { return 1.0; }, [](const char *) {}, [](U) { return 1u; }, entries}; auto p = fgo_journal_create(&host);
    std::vector<std::thread> t; for (int k = 0; k < 8; ++k) t.emplace_back([=] { for (u32 n = 0; n < 5000; ++n) { fgo_journal_first(p, n, k); if (n % 50 == 0) fgo_journal_file(p, "stat", "x", 1, "found", 0); } }); for (auto &x : t) x.join();
    if (fgo_journal_functions(p) != 40000) differ("threads", "40000", std::to_string(fgo_journal_functions(p))); fgo_journal_destroy(p);
}
int main(int argc, char **argv) {
    const std::string directory = argc > 1 ? argv[1] : "journal-compare-test"; for (const char *k : {"/cxx", "/rust"}) std::filesystem::create_directories(directory + k);
    for (u32 run = 0; run < 300; ++run) { state = 0x9e3779b97f4a7c15ull * (run + 1); any(); one_run(directory, run); } together(directory);
    const auto &r = reached;
    printf("%llu functions, %llu milestones, %llu reached, %llu files, %llu programs; ends with %llu threads, %llu imports, %llu exceptions, %llu without that list, %llu without main, %llu not written\n", (L)r.functions, (L)r.milestones, (L)r.reached, (L)r.files, (L)r.processes, (L)r.threads, (L)r.imports, (L)r.trace, (L)r.no_trace, (L)r.no_main, (L)r.failed);
    const bool enough = r.functions > 90000 && r.milestones > 3000 && r.reached > 1500 && r.files > 10000 && r.processes > 1000 && r.threads > 1500 && r.imports > 5000 && r.trace > 500 && r.no_trace > 30 && r.no_main > 30 && r.failed > 20; if (!enough) printf("not enough was reached\n");
    printf("%s: %llu differences\n", differences || !enough ? "FAIL" : "PASS", (L)differences); return differences || !enough;
}
