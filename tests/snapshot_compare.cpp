/* The lists of a multi-draw: guest_snapshot.inc against the Rust version (src/runtime-rs/src/guest/snapshot.rs). Both get the
 * same calls, right and wrong ones, over the same memory, whose regions and answers change now and then; what is copied, what
 * the system is asked, the lines and the report must be the same. */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <vector>
#define fgo_snapshots_create old_create
#define fgo_snapshots_destroy old_destroy
#define fgo_snapshots_take old_take
#define fgo_snapshots_probes old_probes
#define fgo_snapshots_report old_report
#include "guest_snapshot.inc"
#undef fgo_snapshots_create
#undef fgo_snapshots_destroy
#undef fgo_snapshots_take
#undef fgo_snapshots_probes
#undef fgo_snapshots_report
extern "C" {
fgo_snapshots *fgo_snapshots_create(const fgo_snapshots_host *);
void fgo_snapshots_destroy(fgo_snapshots *);
const fgo_indexed_snapshot *fgo_snapshots_take(fgo_snapshots *, const fgo_snapshot_call *);
void fgo_snapshots_probes(const fgo_snapshots *, uint64_t out[2]);
void fgo_snapshots_report(const fgo_snapshots *);
}
typedef uint64_t U; typedef uint32_t u32;
static U state, differences, steps, taken, refused, asked, reports; static std::set<u32> reasons; static std::set<std::string> kinds;
static U any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }

/* an image of three sections (code, .rdata with the table of zeros, .data) and two stacks */
enum : U { IMAGE_BYTES = 0x1800000, STACK = 0x20000, CODE = 0x1000, RDATA = 0x14d4000, DATA = 0x1600000 };
static uint8_t *image, *stacks; static U sections[3][2];
struct Region { U base, bytes, allocation; u32 protect; bool there; };
static std::vector<Region> regions; static u32 page_size;
static const Region *region_of(U at) { for (auto &r : regions) if (at >= r.base && at - r.base < r.bytes) return &r; return nullptr; }

static std::vector<std::string> notes[2], *now; static U reads[2], *read_sum; static u32 trouble, calls, trouble_kind; static uint8_t touched;
static void note(const char *format, ...) { char t[600]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); now->push_back(t); }
static bool wrong() { return ++calls == trouble; }
static fgo_status probe(void *user, U at, u32 bytes, fgo_indexed_diagnostic_span *out) {
    note("probe %llx %u", (unsigned long long)at, bytes); *out = {}; out->address = at;
    if (user != &touched) return FGO_INVALID;
    const Region *r = region_of(at); const bool w = wrong();
    if (w && trouble_kind == 0) return FGO_IO_ERROR;
    if (!r || !r->there) return FGO_OK;
    out->contiguous_bytes = r->base + r->bytes - at; out->region_base = r->base; out->region_bytes = r->bytes; out->allocation_base = r->allocation;
    out->mapped = 1; out->readable = !(w && trouble_kind == 1); out->page_size = 4096; out->protect = r->protect;
    if (w && trouble_kind == 2) out->region_bytes = 0;
    if (w && trouble_kind == 3) out->region_bytes = ~0ull;
    return FGO_OK;
}
static fgo_status read(void *user, U at, uint8_t *out, u32 bytes) { *read_sum = (*read_sum ^ at ^ (U)bytes << 50) * 1099511628211ull; if (user != &touched || (wrong() && trouble_kind == 4)) return FGO_IO_ERROR; memcpy(out, (void *)at, bytes); return FGO_OK; }
static u32 region(U at, U *end, u32 *read_only) {
    note("region %llx", (unsigned long long)at); const Region *r = region_of(at);
    if (wrong() && trouble_kind == 5) return 0;
    if (!r) return 0;
    *end = wrong() && trouble_kind == 6 ? at : r->base + r->bytes; *read_only = r->there && (r->protect == 2 || r->protect == 0x20); return 1;
}
static std::string whole(const std::string &path) { std::string s; if (FILE *f = fopen(path.c_str(), "rb")) { char b[4096]; for (size_t n; (n = fread(b, 1, sizeof b, f)) != 0;) s.append(b, n); fclose(f); } return s; }
static void differ(const char *what, const std::string &a = "", const std::string &b = "") { if (++differences <= 10) printf("DIFFERENT at step %llu: %s\n  C++  %s\n  Rust %s\n", (unsigned long long)steps, what, a.c_str(), b.c_str()); }

static void lay_out() {
    const U i = (U)image; const u32 data = one_in(6) ? 2 : 4;
    sections[0][0] = i + CODE; sections[0][1] = 0x500000; sections[1][0] = i + RDATA; sections[1][1] = 0x4a200 - below(3) * 0x1000; sections[2][0] = i + DATA; sections[2][1] = 0x30000;
    regions = {{i, CODE, i, 2, true}, {i + CODE, 0x500000, i, 0x20, !one_in(20)}, {i + CODE + 0x500000, RDATA - CODE - 0x500000, i, 4, one_in(2)},
        {i + RDATA, (sections[1][1] + 4095) & ~4095ull, i, one_in(12) ? 4u : one_in(5) ? 0x20u : 2u, !one_in(30)}, {i + DATA, 0x30000, i, data, true}};
    if (one_in(3)) { /* the section in two regions */ Region r = regions[3]; regions[3].bytes = 0x2000; r.base += 0x2000; r.bytes -= 0x2000; r.protect = one_in(3) ? 4 : 2; regions.push_back(r); }
    for (U k = 0; k < 2; ++k) { const U s = (U)stacks + k * STACK; if (one_in(4)) { regions.push_back({s, STACK / 2, s, 4, true}); regions.push_back({s + STACK / 2, STACK / 2, s, 4, !one_in(10)}); } else regions.push_back({s, STACK, s, 4, true}); }
}
static void one_run(const std::string &directory, u32 rounds) {
    /* the long run is one of good calls: a refusal writes a file */
    const bool good = rounds > 5000; do lay_out(); while (good && (regions.size() != 7 || regions[3].protect != 2 || !regions[3].there || !regions[1].there)); page_size = one_in(4) ? 16384 : 4096;
    const std::string folder[2] = {directory + "/cxx", directory + "/rust"}; for (auto &f : folder) std::filesystem::remove(f + "/indexed-snapshot.json");
    fgo_snapshots_host host = {}; host.image = (U)image; host.stack_bytes = STACK; host.sections = sections; host.section_count = !good && one_in(15) ? below(3) : 3; host.page = page_size;
    host.log = [](const char *t) { now->push_back(t); }; host.region = region; host.memory = {&touched, probe, read}; host.own_stack = one_in(3);
    fgo_snapshots *it[2]; for (int k = 0; k < 2; ++k) { host.directory = folder[k].c_str(); it[k] = k ? fgo_snapshots_create(&host) : old_create(&host); }
    trouble = 0;
    for (u32 round = 0; round < rounds; ++round) {
        ++steps; if (!good && one_in(400)) { /* another layout: only what is asked again may notice */ const auto kept = sections[1][1]; lay_out(); sections[1][1] = kept; }
        const U stack = (U)stacks + (one_in(200) ? STACK : 0); const u32 n = one_in(3) ? below(4) : one_in(20) ? 512 - below(3) : 1 + below(90);
        /* two lists in the caller's stack, the places in the image */
        const U sp = stack + 0x1000 + 16 * below(64), count = sp + 0x100 + 8 * below(16), added = count + 4 * 512 + 8 * below(16), table = (U)image + 0x14d86e0;
        U places = table; const u32 off = one_in(good ? 2000 : 12) ? 1 + below(9) : 0;
        if (off == 1) places = table + 8 * 512; if (off == 2) places = (U)image + DATA + 64;
        for (u32 k = 0; k < n; ++k) { const int32_t c = one_in(200) ? (int32_t)below(40) - 6 : 6 * (int32_t)below(30), b = 4 * (int32_t)below(5000); memcpy((void *)(count + 4 * k), &c, 4); memcpy((void *)(added + 4 * k), &b, 4); }
        if (off == 1) for (u32 k = 0; k < 512; ++k) { const U v = one_in(30) ? 3 : 2 * below(200); memcpy((void *)(places + 8 * k), &v, 8); }
        fgo_snapshot_call c = {{4, count, 0x1403, places, n | (one_in(4) ? any() << 32 : 0), added}, sp, 0xbff82c, stack, 1u << 20, 1};
        switch (off) { case 3: c.arguments[0] = below(8); break; case 4: c.arguments[1] = one_in(2) ? 0 : count + 2; break; case 5: c.arguments[5] = one_in(2) ? sp - 0x100 : stack + STACK - 8; break;
            case 6: c.arguments[4] = 0xffffffffu - below(3) * 0x7ffffd00u; break; case 7: c.return_rva = 0xbf0000 + below(9); break; case 8: c.range_known = 0; break; case 9: c.range_bytes = below(3000); break; }
        trouble = one_in(good ? 2000 : 25) ? 1 + below(12) : 0; trouble_kind = below(7);
        const fgo_indexed_snapshot *got[2]; U probes[2][2];
        for (int k = 0; k < 2; ++k) { now = &notes[k]; now->clear(); read_sum = &reads[k]; calls = 0; got[k] = k ? fgo_snapshots_take(it[k], &c) : old_take(it[k], &c); k ? fgo_snapshots_probes(it[k], probes[k]) : old_probes(it[k], probes[k]); }
        const auto &a = *got[0], &b = *got[1];
        if (a.status != b.status || a.reason != b.reason || a.array != b.array || a.entry != b.entry || a.drawcount != b.drawcount || a.probe_calls != b.probe_calls || a.read_calls != b.read_calls || a.bytes_read != b.bytes_read || a.total_indices != b.total_indices) differ("outcome", std::to_string(a.reason), std::to_string(b.reason));
        else if (!a.status && a.drawcount && (memcmp(a.count, b.count, 4 * a.drawcount) || memcmp(a.indices, b.indices, 8 * a.drawcount) || memcmp(a.basevertex, b.basevertex, 4 * a.drawcount))) differ("copies");
        if (reads[0] != reads[1]) differ("reads");
        if (memcmp(probes[0], probes[1], sizeof probes[0])) differ("probe counts");
        if (notes[0] != notes[1]) { size_t k = 0; while (k < notes[0].size() && k < notes[1].size() && notes[0][k] == notes[1][k]) ++k; differ("notes", k < notes[0].size() ? notes[0][k] : "none", k < notes[1].size() ? notes[1][k] : "none"); }
        asked += notes[0].size(); taken += !a.status; refused += a.status != 0; reasons.insert(a.reason);
        bool said = false; for (auto &t : notes[0]) { kinds.insert(t.substr(0, t.find(' ', t[0] == 'D' ? 26 : 0))); said |= t[0] == 'D'; }
        if (said && (one_in(8) || round + 50 > rounds)) { ++reports; const std::string x = whole(folder[0] + "/indexed-snapshot.json"), y = whole(folder[1] + "/indexed-snapshot.json"); if (x != y || x.empty()) differ("report", x, y); }
    }
    old_report(it[0]); fgo_snapshots_report(it[1]); if (whole(folder[0] + "/indexed-snapshot.json") != whole(folder[1] + "/indexed-snapshot.json")) differ("last report");
    old_destroy(it[0]); fgo_snapshots_destroy(it[1]);
}
int main(int argc, char **argv) {
    const std::string directory = argc > 1 ? argv[1] : "snapshot-compare-test"; for (const char *k : {"/cxx", "/rust"}) std::filesystem::create_directories(directory + k);
    image = (uint8_t *)((U)calloc(1, IMAGE_BYTES + 65536) + 65535 & ~65535ull); stacks = (uint8_t *)((U)calloc(1, 2 * STACK + 65536) + 65535 & ~65535ull);
    for (u32 run = 0; run < 60; ++run) { state = 0x9e3779b97f4a7c15ull * (run + 1); any(); memset(image + 0x14d86e0, 0, 0x2000); one_run(directory, run ? 200 : 140000); if (getenv("SHOW")) fprintf(stderr, "run %u: %llu steps, %llu lines, %llu different\n", run, (unsigned long long)steps, (unsigned long long)asked, (unsigned long long)differences); }
    std::string list; for (u32 r : reasons) list += " " + std::to_string(r);
    printf("%llu calls: %llu taken, %llu refused (reasons%s), %llu questions and lines, %llu reports\n", (unsigned long long)steps, (unsigned long long)taken, (unsigned long long)refused, list.c_str(), (unsigned long long)asked, (unsigned long long)reports);
    const bool enough = taken > 100000 && reasons.size() >= 15 && reports > 200; if (!enough) printf("not enough was reached\n");
    printf("%s: %llu differences\n", differences || !enough ? "FAIL" : "PASS", (unsigned long long)differences); return differences || !enough;
}
