/* The game's buffers: guest_buffers.inc against the Rust version (src/runtime-rs/src/guest/buffers.rs). Each version has a made-up
 * device of its own, which answers alike and notes what is asked of it. Both live the same commands, right and wrong ones; the
 * outcome, the registers, the game's memory and the notes must be the same. */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#define GUEST_IMAGE_BASE 0x140000000ull
#define GUEST_IMAGE_SIZE 0x2039000u
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
#define fgo_buffers_create old_create
#define fgo_buffers_destroy old_destroy
#define fgo_buffers_counts_get old_counts_get
#define fgo_buffers_call old_call
#define fgo_buffers_make old_make
#define fgo_buffers_asked old_asked
#define fgo_buffers_end old_end
#include "guest_buffers.inc"
#undef fgo_buffers_create
#undef fgo_buffers_destroy
#undef fgo_buffers_counts_get
#undef fgo_buffers_call
#undef fgo_buffers_make
#undef fgo_buffers_asked
#undef fgo_buffers_end
extern "C" {
fgo_buffers *fgo_buffers_create(const fgo_buffers_host *);
void fgo_buffers_destroy(fgo_buffers *);
void fgo_buffers_counts_get(const fgo_buffers *, fgo_buffers_counts *);
uint32_t fgo_buffers_call(fgo_buffers *, void *, uint32_t, uint32_t, fgo_buffers_stop *);
uint32_t fgo_buffers_make(fgo_buffers *, void *, fgo_buffers_stop *);
uint32_t fgo_buffers_asked(const fgo_buffers *, char *, uint32_t);
uint32_t fgo_buffers_end(fgo_buffers *);
}
static uint64_t state, differences, steps, outcomes[5]; static std::set<std::string> stops;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }

/* the device: it refuses now and then, both of them the same call */
static std::vector<std::string> notes[2], *now; static u32 next_id[2], *ids; static u32 refuse_after, calls, refusal; static bool no_renderer, no_own_memory;
static void note(const char *format, ...) { char t[600]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); now->push_back(t); }
static u32 said() { return ++calls == refuse_after ? refusal : 0; }
static u64 sum(const void *p, u64 bytes) { u64 h = bytes; for (u64 i = 0; i < bytes; ++i) h = (h ^ ((const u8 *)p)[i]) * 1099511628211ull; return h; }
static const fgo_buffers_host HOST = {
    [](uint64_t bytes, uint32_t visible, uint32_t *id) -> uint32_t { note("create %llu %u", bytes, visible); if (!visible && no_own_memory) return FGO_UNAVAILABLE; if (u32 r = said()) return r; *id = ++*ids; return 0; },
    [](uint32_t id) -> uint32_t { note("release %u", id); return said(); },
    [](uint32_t id, uint64_t offset, uint64_t bytes, void **at) -> uint32_t { note("map %u %llu %llu", id, offset, bytes); if (u32 r = said()) return r; *at = (void *)(0x70000000ull + id * 0x100000ull + offset); return 0; },
    [](uint32_t id) -> uint32_t { note("unmap %u", id); return said(); },
    [](uint32_t id, uint64_t offset, const void *from, uint64_t bytes) -> uint32_t { note("write %u %llu %llu %llx", id, offset, bytes, sum(from, bytes)); return said(); },
    [](uint32_t id, uint64_t offset, uint64_t bytes) -> uint32_t { note("flush %u %llu %llu", id, offset, bytes); return said(); },
    [](uint32_t from, uint64_t read, uint32_t to, uint64_t write, uint64_t bytes) -> uint32_t { note("copy %u %llu %u %llu %llu", from, read, to, write, bytes); return said(); },
    [](uint32_t id, uint64_t *out) -> uint32_t { note("address %u", id); if (u32 r = said()) return r; out[0] = id * 0x10000000ull; out[1] = id + 5; out[2] = 3; return 0; },
    [](uint32_t id, uint32_t access) -> uint32_t { note("resident %u %u", id, access); return said(); },
    [](const char *name, const uint64_t *a) -> uint32_t { note("command %s %llu %llu %llu %llu %llu", name, a[0], a[1], a[2], a[3], a[4]); return no_renderer ? ~0u : said(); },
    [](const char *text) { note("%s", text); }, [] { return 77u; }, [] { note("refused"); }, 0, 0};

static const size_t DATA = 200000; static u8 data[DATA]; /* what the game uploads: only read */
struct Memory { u64 stack[16]; u8 objects[8][0x40]; u32 ids[4]; u64 out; }; static Memory game;
static cpu_t cpu; static cpu_t *const s = &cpu;
static void fault(u64 n, const char *what, const std::string &a = "", const std::string &b = "") { if (++differences <= 12) printf("scenario %llu: %s\n  C++  %s\n  Rust %s\n", n, what, a.c_str(), b.c_str()); }
/* act(version, stop) says the outcome; whether the scenario can go on */
template <class Act> static bool both(u64 n, const char *name, Act act, bool any_order = false) {
    const Memory before = game; const cpu_t regs = cpu; cpu_t end[2]; Memory after[2]; u32 result[2]; fgo_buffers_stop why[2] = {}; const u32 at = calls; ++steps;
    for (int i = 0; i < 2; ++i) { game = before; cpu = regs; calls = at; now = &notes[i]; now->clear(); ids = &next_id[i]; result[i] = act(i, &why[i]); end[i] = cpu; after[i] = game; if (any_order) std::sort(now->begin(), now->end()); }
    for (size_t i = 0; i < notes[0].size() || i < notes[1].size(); ++i) { const std::string a = i < notes[0].size() ? notes[0][i] : "", b = i < notes[1].size() ? notes[1][i] : ""; if (a != b) { fault(n, name, a, b); return false; } }
    if (result[0] != result[1]) { fault(n, name, std::to_string(result[0]), std::to_string(result[1])); return false; }
    if (memcmp(end[0].r, end[1].r, sizeof cpu.r) || memcmp(&after[0], &after[1], sizeof game)) { fault(n, name, "other registers or memory"); return false; }
    if (strcmp(why[0].symbol, why[1].symbol) || strcmp(why[0].reason, why[1].reason) || why[0].detail != why[1].detail) { fault(n, name, std::string(why[0].symbol) + why[0].reason + std::to_string(why[0].detail), std::string(why[1].symbol) + why[1].reason + std::to_string(why[1].detail)); return false; }
    if (why[0].reason[0]) stops.insert(why[0].reason); return true;
}
static void scenario(u64 n) {
    state = n * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); memset(&game, 0, sizeof game); memset(&cpu, 0, sizeof cpu); next_id[0] = next_id[1] = 0; calls = 0; no_renderer = one_in(6); no_own_memory = one_in(4);
    const bool faultless = one_in(3); refuse_after = faultless ? 0 : 1 + below(300); refusal = one_in(3) ? FGO_UNAVAILABLE : 1 + below(6); fgo_buffers_host host = HOST; host.in_order = below(2); host.device_memory = below(3);
    fgo_buffers *b[2] = {old_create(&host), fgo_buffers_create(&host)}; bool same = true; u64 sizes[600] = {}; const u32 wrong = faultless ? 3000 : 150; u32 target = 0; bool bound = false; std::set<u32> mapped;
    auto id = [&]() -> u32 { return one_in(wrong) ? 0x7777 : M32(game.objects[below(8)] + 0x1c); };
    for (int step = 0; step < 300 && same; ++step) {
        for (u32 i = 0; i < 0x90; i += 8) R64(i) = any(); R64(RSP) = (u64)game.stack; game.stack[0] = one_in(9) ? any() : GUEST_IMAGE_BASE + below(0x2039000); const u32 what = below(100), slot = below(1000);
        auto size = [&](u32 of) { return of && of < 600 ? sizes[of] : 0; }; u32 command = 0; const u32 x = id();
        auto part = [&](u64 whole, u64 &offset, u64 &bytes) { offset = one_in(3) ? 0 : whole ? any() % whole : 0; bytes = one_in(9) ? 0 : one_in(3) ? whole - offset : (whole - offset ? any() % (whole - offset + 1) : 0); if (one_in(wrong)) bytes += whole + 1; if (one_in(wrong * 4)) offset = ~0ull - 3; };
        if (what < 25 || step < 8) {
            const u32 k = step < 8 ? (u32)step : below(8); const bool with = below(2); u64 bytes = one_in(9) ? 0 : one_in(20) ? 60000 + below(140000) : one_in(20) ? 65536 << below(2) : below(3000); if (one_in(wrong)) bytes = 0x80000000ull; if (!with && one_in(30)) bytes = 0x7fffffff;
            R64(RCX) = one_in(wrong) ? 0 : (u64)game.objects[k]; R64(RDX) = with && bytes <= DATA ? (u64)data : 0; R64(R8_) = bytes; R64(R9_) = (any() << 32) | (one_in(3) ? below(16) : below(256)); if (one_in(wrong)) M32(game.objects[k] + 0x1c) = 0x5555;
            u32 made = 0; same = both(n, "make", [&](int i, fgo_buffers_stop *w) { const u32 r = i ? fgo_buffers_make(b[i], s, w) : old_make(b[i], s, w); made = r; return r; }); ++outcomes[made]; if (made == FGO_BUFFERS_STOP) break; const u32 now_id = M32(game.objects[k] + 0x1c); if (now_id < 600) sizes[now_id] = bytes; continue;
        }
        if (what < 40) { command = FGO_BUFFERS_BIND; static const u32 T[] = {0x8892, 0x8893, 0x8a11, 0x90d2}; const bool empty = one_in(3) || !x; const u32 at = one_in(wrong) ? 0x1234 : bound && !one_in(wrong) ? target : empty && one_in(9) ? T[below(4)] : T[below(4)]; R64(RCX) = at; R64(RDX) = empty ? 0 : x; if (empty) { if (at == target) bound = false; } else { target = at; bound = true; } }
        else if (what < 45) { command = FGO_BUFFERS_DELETE; game.ids[0] = one_in(9) ? 0 : x; R64(RCX) = one_in(wrong) ? 2 : 1; R64(RDX) = one_in(wrong) ? 0 : (u64)game.ids; if (game.ids[0] == x) for (auto &o : game.objects) if (M32(o + 0x1c) == x) M32(o + 0x1c) = 0; }
        else if (what < 50) { command = FGO_BUFFERS_UNMAP; R64(RCX) = x; mapped.erase(x); }
        else if (what < 60) { command = one_in(4) ? FGO_BUFFERS_MAP : FGO_BUFFERS_MAP_NAMED; u64 o, c; part(size(x), o, c); if (mapped.count(x) && !one_in(wrong)) command = FGO_BUFFERS_UNMAP; if (command == FGO_BUFFERS_MAP) { R64(RCX) = one_in(wrong) ? target + 1 : target; o = 0; c = 0; } else R64(RCX) = x; if (command != FGO_BUFFERS_MAP) { if (command == FGO_BUFFERS_UNMAP) mapped.erase(x); else mapped.insert(x); } R64(RDX) = o; R64(R8_) = c; R64(R9_) = one_in(wrong) ? 0x51 : 0x52; }
        else if (what < 72) { command = FGO_BUFFERS_SUBDATA; u64 o, c; part(size(x), o, c); if (c > DATA) c = DATA; R64(RCX) = x; R64(RDX) = o; R64(R8_) = c; R64(R9_) = one_in(wrong) ? 0 : (u64)data; }
        else if (what < 80) { command = FGO_BUFFERS_FLUSH; u64 o, c; part(size(x) / 2, o, c); R64(RCX) = x; R64(RDX) = o; R64(R8_) = c; }
        else if (what < 90) { command = FGO_BUFFERS_COPY; const u32 y = one_in(9) ? x : id(); u64 o, c, w, d; part(std::min(size(x), size(y)), o, c); part(std::min(size(x), size(y)), w, d); R64(RCX) = x; R64(RDX) = y; R64(R8_) = o; R64(R9_) = one_in(3) ? w : o; game.stack[5] = one_in(3) ? c : c / 2; }
        else if (what < 94) { command = FGO_BUFFERS_PARAMETER; R64(RCX) = x; R64(RDX) = one_in(wrong) ? 0x8f1c : 0x8f1d; R64(R8_) = one_in(wrong) ? 0 : (u64)&game.out; }
        else if (what < 99) { command = FGO_BUFFERS_RESIDENT; R64(RCX) = x; R64(RDX) = one_in(wrong) ? 0x88b7 + 4 * below(2) : 0x88b8 + below(3); }
        else command = 11;
        if (one_in(2) && command != FGO_BUFFERS_DELETE) { R64(RCX) |= any() << 32; if (command == FGO_BUFFERS_BIND || command == FGO_BUFFERS_PARAMETER || command == FGO_BUFFERS_RESIDENT || command == FGO_BUFFERS_COPY) R64(RDX) |= any() << 32; }
        u32 outcome = 0; same = both(n, "command", [&](int i, fgo_buffers_stop *w) { outcome = i ? fgo_buffers_call(b[i], s, command, slot, w) : old_call(b[i], s, command, slot, w); return outcome; }); ++outcomes[outcome]; if (outcome == FGO_BUFFERS_STOP) break;
    }
    fgo_buffers_counts c[2]; old_counts_get(b[0], &c[0]); fgo_buffers_counts_get(b[1], &c[1]); if (memcmp(&c[0], &c[1], sizeof c[0])) fault(n, "counts");
    char t[2][4096]; const u32 l[2] = {old_asked(b[0], t[0], 4096), fgo_buffers_asked(b[1], t[1], 4096)}; if (l[0] != l[1] || strcmp(t[0], t[1])) fault(n, "what was asked for", t[0], t[1]);
    /* the end: the order is each version's own, so a refusal stops them at different buffers; asked again both are done */
    refuse_after = 0; if (same) both(n, "end", [&](int i, fgo_buffers_stop *) { return i ? fgo_buffers_end(b[i]) : old_end(b[i]); }, true);
    old_destroy(b[0]); fgo_buffers_destroy(b[1]);
}
/* a device that refuses in the end, once at each of its functions: the rest is done when it is asked again, nothing twice */
static void refused_end() {
    for (u32 at = 1; at <= 6; ++at) for (int i = 0; i < 2; ++i) {
        memset(&game, 0, sizeof game); memset(&cpu, 0, sizeof cpu); calls = 0; refuse_after = 0; refusal = 4; no_renderer = no_own_memory = false; next_id[i] = 0; ids = &next_id[i]; now = &notes[i]; fgo_buffers *b = i ? fgo_buffers_create(&HOST) : old_create(&HOST); fgo_buffers_stop why;
        for (int k = 0; k < 2; ++k) { R64(RSP) = (u64)game.stack; R64(RCX) = (u64)game.objects[k]; R64(RDX) = 0; R64(R8_) = 64; R64(R9_) = 0; i ? fgo_buffers_make(b, s, &why) : old_make(b, s, &why); const u32 id = M32(game.objects[k] + 0x1c);
            auto command = [&](u32 c) { R64(RSP) = (u64)game.stack; i ? fgo_buffers_call(b, s, c, 0, &why) : old_call(b, s, c, 0, &why); }; R64(RCX) = id; R64(RDX) = 0; R64(R8_) = 64; R64(R9_) = 0x52; command(FGO_BUFFERS_MAP_NAMED); R64(RDX) = 0x88b8; command(FGO_BUFFERS_RESIDENT); }
        calls = 0; refuse_after = at; now->clear(); const u32 first = i ? fgo_buffers_end(b) : old_end(b), again = i ? fgo_buffers_end(b) : old_end(b); if (first != 4 || again || now->size() != 7) fault(at, i ? "the end of Rust's" : "the end of C++'s"); i ? fgo_buffers_destroy(b) : old_destroy(b);
    }
}
int main() {
    state = 99; for (auto &x : data) x = (u8)any();
    for (u64 n = 1; n <= 8000 && differences < 12; ++n) scenario(n); refused_end();
    printf("%llu steps: %llu not known here, %llu also the renderer's, %llu done, %llu for the device, %llu ends of %zu kinds\n", steps, outcomes[0], outcomes[1], outcomes[2], outcomes[3], outcomes[4], stops.size());
    if (getenv("FGO_STOPS")) for (auto &x : stops) puts(x.c_str());
    if (stops.size() < 23 || outcomes[0] < 1000 || outcomes[1] < 10000 || outcomes[2] < 10000 || outcomes[3] < 50000) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
