/* What is told about a run: guest_witness.inc against the Rust version (src/runtime-rs/src/guest/witness.rs). A made-up piece
 * of the game (its players' tree, its input slot, its lessons, its record) and made-up numbers of the device; the log, the
 * counts and the receipts must be the same.
 *
 * witness_compare <directory of its own> <first round> <how many> */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>
typedef uint8_t u8; typedef uint32_t u32; typedef unsigned long long u64; typedef long long i64;
static std::set<std::string> said;
static int say(char *text, size_t room, const char *format, va_list list) { said.insert(format); return vsnprintf(text, room, format, list); }
#define fgo_witness_create old_create
#define fgo_witness_destroy old_destroy
#define fgo_witness_object old_object
#define fgo_witness_lesson old_lesson
#define fgo_witness_tutorial_get old_tutorial_get
#define fgo_witness_resources old_resources
#define fgo_witness_heartbeat old_heartbeat
#define fgo_witness_address old_address
#define fgo_witness_uniform old_uniform
#define fgo_witness_draw old_draw
#define fgo_witness_ranges_get old_ranges_get
#define fgo_witness_uniforms old_uniforms
#define fgo_witness_jump old_jump
#define fgo_witness_jumps_write old_jumps_write
#define fgo_witness_nonlocal_write old_nonlocal_write
#define fgo_witness_input_write old_input_write
#define vsnprintf say
#include "guest_witness.inc"
#undef vsnprintf
#undef fgo_witness_create
#undef fgo_witness_destroy
#undef fgo_witness_object
#undef fgo_witness_lesson
#undef fgo_witness_tutorial_get
#undef fgo_witness_resources
#undef fgo_witness_heartbeat
#undef fgo_witness_address
#undef fgo_witness_uniform
#undef fgo_witness_draw
#undef fgo_witness_ranges_get
#undef fgo_witness_uniforms
#undef fgo_witness_jump
#undef fgo_witness_jumps_write
#undef fgo_witness_nonlocal_write
#undef fgo_witness_input_write
extern "C" {
fgo_witness *fgo_witness_create(const fgo_witness_host *);
void fgo_witness_destroy(fgo_witness *);
uint64_t fgo_witness_object(fgo_witness *, uint64_t);
void fgo_witness_lesson(fgo_witness *, uint64_t, uint64_t, float, uint32_t);
void fgo_witness_tutorial_get(const fgo_witness *, fgo_witness_tutorial *);
void fgo_witness_resources(fgo_witness *, const char *, uint32_t);
void fgo_witness_heartbeat(fgo_witness *, uint64_t, uint32_t);
uint32_t fgo_witness_address(fgo_witness *, const fgo_stream_args *, uint64_t);
void fgo_witness_uniform(fgo_witness *, uint32_t, uint32_t, uint32_t, uint64_t, uint64_t);
void fgo_witness_draw(fgo_witness *, uint64_t);
void fgo_witness_ranges_get(const fgo_witness *, fgo_witness_ranges *);
uint32_t fgo_witness_uniforms(const fgo_witness *, char *, uint32_t);
void fgo_witness_jump(fgo_witness *, uint64_t, uint32_t);
uint32_t fgo_witness_jumps_write(const fgo_witness *, const char *);
uint32_t fgo_witness_nonlocal_write(const char *, const fgo_witness_nonlocal *);
uint32_t fgo_witness_input_write(const fgo_witness *, const char *, const fgo_witness_input *);
}
namespace fs = std::filesystem;
static uint64_t state, differences, calls, found, cleared, equal, unpaired;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static std::string notes; static u32 no_memory, no_device, bridge, seed; static fgo_witness_gpu gpu; static const u32 IMAGE = 0x2039000; static u8 *image; static std::vector<u64> blocks;
static void note(const char *format, ...) { char t[6000]; va_list l; va_start(l, format); vsnprintf(t, sizeof t, format, l); va_end(l); notes += t; notes += '\n'; }
static const fgo_witness_host HOST = {[](const char *t) { note("%s", t); }, [](fgo_witness_memory *m) -> uint32_t { if (no_memory) return 0; *m = {seed / 7.0, seed / 3.0, seed / 11.0 + 0.5, seed / 2.0}; return 1; },
    [](fgo_resource_stats *r) -> uint32_t { if (no_device == 1) return 0; u32 *w = (u32 *)r; for (u32 i = 0; i < 10; ++i) w[i] = seed * (i + 3) >> 4; if (no_device == 2) r->capacity = 0; else r->capacity |= 1; r->live_buffer_bytes = seed * 1234567ull; r->live_buffer_bytes_high_water = seed * 2234567ull; r->created = seed * 5; r->reclaimed = seed * 4; r->table_full_refusals = seed % 9; r->stream_presents = seed * 2; r->stream_completed = seed + 9; r->stream_present_seconds = seed / 1024.0; r->reclaim_seconds = seed / 4096.0; r->reclaim_passes = seed % 77; r->reclaim_deleted = seed % 99; return 1; },
    [](uint32_t *n, char *text, uint32_t room) -> uint32_t { if (!bridge) return 0; *n = seed % 1000; if (bridge == 1) return 1; snprintf(text, room, " 0x%x:%u", seed & 0xff, seed); return 1 + (u32)strlen(text); }, [](uint64_t out[2]) { out[0] = seed; out[1] = seed / 5; }, [](fgo_witness_gpu *g) { *g = gpu; }, []() -> double { note("sleeps"); return seed / 100.0; },
    [](uint64_t at, uint64_t bytes, fgo_buffer_view *v) -> fgo_status { note("resolve %llx %llu", (u64)at, (u64)bytes); if (at % 5 == 0) return at % 10 ? FGO_INVALID : FGO_UNAVAILABLE; v->resource = (fgo_id)(at % 3); v->offset = at / 3 % 4; v->length = bytes; return FGO_OK; }};
template <class T> static void put(u64 at, T value) { memcpy((void *)at, &value, sizeof value); }
/* the players' tree: an ordinary search tree whose head is its own end */
static u64 block() { const u64 at = (u64)calloc(1, 0x40); blocks.push_back(at); return at; }
static std::vector<i64> uids;
static u64 branch(size_t from, size_t to, u64 head) { if (from >= to) return one_in(2) ? head : 0; const size_t mid = from + below((u32)(to - from)); const u64 n = block(); put<i64>(n + 0x20, uids[mid]); const u64 object = (u64)calloc(1, 0x2d00); blocks.push_back(object); put<float>(object + 0x2cf8, (float)below(100000) / 777); put<u64>(n + 0x28, one_in(20) ? 0 : object); put<u64>(n, branch(from, mid, head)); put<u64>(n + 0x10, branch(mid + 1, to, head)); return n; }
static std::string text_of(const fs::path &p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static bool scenario(u64 round, const fs::path &base) {
    state = round * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) any(); for (u64 b : blocks) free((void *)b); blocks.clear(); uids.clear(); gpu = {}; bridge = 0; no_memory = no_device = 0; seed = below(1u << 20);
    std::set<i64> set; for (u32 n = below(30); n; --n) set.insert((i64)below(1000) - 100); uids.assign(set.begin(), set.end());
    const u64 real = (u64)calloc(1, 0x100), head = block(), slot = (u64)calloc(1, 0x200), control = (u64)calloc(1, 0x40); blocks.push_back(real); blocks.push_back(slot); blocks.push_back(control); put<u8>(head + 0x19, 1); put<u64>(head + 8, branch(0, uids.size(), head));
    put<u64>(real + 0x90, one_in(12) ? 0 : head); put<u64>((u64)image + 0x1f0a998, one_in(12) ? 0 : real); const bool has_slot = !one_in(8); put<u64>((u64)image + 0x1c11b30, has_slot ? slot : 0); for (u32 i = 0; i < 14; ++i) put<u32>((u64)image + 0x14ef7a0 + i * 0x18, below(9));
    fgo_witness_host h = HOST; h.image = (u64)image; h.image_bytes = IMAGE; fgo_witness *w[2] = {old_create(&h), fgo_witness_create(&h)}; bool good = true; u32 pass = below(1000), k = 0; const char *what = ""; std::string out[2];
    static const u32 RECORD[] = {0x80, 0x84, 0x3cc, 0x3bc, 0x3ac, 0x1b5f8}; for (u32 f : RECORD) put<u32>((u64)image + 0x1c92b10 + f, one_in(9) ? ~0u : below(5000)); if (one_in(6)) for (u32 f : RECORD) put<u32>((u64)image + 0x1c92b10 + f, ~0u);
    auto same = [&](const char *name, auto act) { what = name; for (int i = 0; i < 2; ++i) { notes.clear(); act(i); fgo_witness_tutorial t; memset((void *)&t, 0, sizeof t); i ? fgo_witness_tutorial_get(w[1], &t) : old_tutorial_get(w[0], &t); fgo_witness_ranges r = {}; i ? fgo_witness_ranges_get(w[1], &r) : old_ranges_get(w[0], &r);
        note("%llx %llx %u %u %u %u %x %x %x %d %d %u %u %u", (u64)t.control, (u64)t.player, t.seen_pass, t.phase, t.step, t.observed, *(u32 *)&t.distance, *(u32 *)&t.frame_time, *(u32 *)&t.seconds_left, t.lever_x, t.lever_y, t.highest_step, t.cleared, t.timed_out); for (u32 x = 0; x < sizeof r / 8; ++x) note("%llu", (u64)((uint64_t *)&r)[x]); cleared += t.cleared; equal += r.pairs_equal; unpaired += r.pairs_unpaired; out[i] = notes; } ++calls; good = out[0] == out[1]; };
    const u32 length = 300 + below(1200);
    for (; k < length && good; ++k) { pass += below(3); if (one_in(4)) seed = below(1u << 20); if (one_in(50)) no_memory = one_in(3); if (one_in(50)) no_device = one_in(3) ? 1 + below(2) : 0; if (one_in(20)) bridge = below(3); if (one_in(4)) { gpu.frames += below(3) * 40; gpu.skipped += below(5); gpu.over += below(9); gpu.latency += below(1000) / 7.0; gpu.latency_max += below(3); gpu.interval += below(1000) / 9.0; }
        if (one_in(60)) put<u32>((u64)image + 0x1c92b10 + RECORD[below(6)], below(5000)); const u64 ret = one_in(3) ? any() : (u64)image + below(IMAGE);
        switch (below(12)) {
        case 0: case 1: case 2: case 3: { if (one_in(5)) put<u8>(control, (u8)(one_in(2) ? 3 + below(2) : below(6))); if (one_in(8)) put<u8>(control + 1, (u8)below(17)); if (one_in(4)) put<u8>(control + 5, (u8)below(2)); put<float>(control + 8, (float)below(9000) / 64); put<u8>(control + 0x18, (u8)below(9)); if (one_in(3)) { put<int32_t>(slot + 0xf8, (int)below(5) - 2); put<int32_t>(slot + 0xfc, (int)below(5) - 2); put<u64>(slot + 0x30, any()); }
            const u64 uid = uids.empty() || one_in(5) ? (u64)((i64)below(1000) - 100) : (u64)uids[below((u32)uids.size())]; const float dt = below(5000) / 100000.0f; same("a lesson", [&](int i) { i ? fgo_witness_lesson(w[1], control, uid, dt, pass) : old_lesson(w[0], control, uid, dt, pass); }); if (!good) break; same("an object", [&](int i) { const u64 at = i ? fgo_witness_object(w[1], uid) : old_object(w[0], uid); note("%llx", at); found += at != 0; }); break; }
        case 4: { const char *why = one_in(2) ? "mode transition" : "every 3600 presents"; same("resources", [&](int i) { i ? fgo_witness_resources(w[1], why, pass) : old_resources(w[0], why, pass); }); break; }
        case 5: { const u64 presents = any() >> 20; same("a heartbeat", [&](int i) { i ? fgo_witness_heartbeat(w[1], presents, pass) : old_heartbeat(w[0], presents, pass); }); break; }
        case 6: case 7: { static const u32 KINDS[] = {0x936f, 0x936f, 0x936f, 0x8f20, 0x8f29, 0x8f21}; fgo_stream_args a = {}; a.i[0] = KINDS[below(6)] | (one_in(4) ? 1ull << 40 : 0); a.i[1] = one_in(9) ? 16 + below(3) : below(4); a.i[2] = one_in(5) ? 0 : below(60); a.i[3] = 1 + below(3); same("an address", [&](int i) { note("known %u", i ? fgo_witness_address(w[1], &a, ret) : old_address(w[0], &a, ret)); }); break; }
        case 8: case 9: { const u32 index = one_in(9) ? 16 + below(3) : below(4), set_ = !one_in(6), buffer = below(3); const u64 offset = below(4), bytes = 1 + below(3); same("a uniform", [&](int i) { i ? fgo_witness_uniform(w[1], index, set_, buffer, offset, bytes) : old_uniform(w[0], index, set_, buffer, offset, bytes); }); if (!good) break;
            const u32 room = one_in(4) ? 1 + below(300) : 8192; same("the uniforms", [&](int i) { std::vector<char> t(room, 'x'); const u32 n = i ? fgo_witness_uniforms(w[1], t.data(), room) : old_uniforms(w[0], t.data(), room); note("%u %.*s", n, (int)strnlen(t.data(), room), t.data()); }); break; }
        case 10: same("a draw", [&](int i) { i ? fgo_witness_draw(w[1], ret) : old_draw(w[0], ret); }); break;
        case 11: { static const u32 JUMPS[] = {0xc0663c, 0xc06688, 0xc06720, 0xc066c6, 0xc066da, 0xc066ec, 0xc066d2, 0xc06706, 0xc066e6, 0xc066e7}; const u64 to = (u64)image + JUMPS[below(10)]; same("a jump", [&](int i) { i ? fgo_witness_jump(w[1], to, pass) : old_jump(w[0], to, pass); }); break; } } }
    if (good) { uint64_t rejected[12]; for (auto &r : rejected) r = below(50); const fgo_witness_nonlocal n = {below(99), below(99), below(99), 1 + below(12), any(), any(), any(), any(), any(), any(), any(), any(), any(), rejected}; fgo_witness_input in = {}; uint32_t *f = &in.battle_fixture; for (int i = 0; i < 4; ++i) f[i] = below(3); uint64_t *c = &in.frames; for (int i = 0; i < 12; ++i) c[i] = any();
        in.pad.polls = any(); in.pad.connects = below(9); in.pad.disconnects = below(9); in.pad.connected = below(2); snprintf(in.pad.backend, sizeof in.pad.backend, "%s", one_in(2) ? "sdl3" : "xinput"); static const char *const NAMES[] = {"XInput controller 0", "a \"name\" \\ \x01\t", "Man\xc3\xa8tte \xe2\x84\xa2", ""}; snprintf(in.pad.device, sizeof in.pad.device, "%s", NAMES[below(4)]); snprintf(in.pad.type, sizeof in.pad.type, "ps5"); in.pad.vendor = below(65536); in.pad.product = below(65536); in.pad.devices = below(4); in.pad.switches = below(9);
        same("the receipts", [&](int i) { const fs::path dir = base / std::to_string(i); fs::create_directories(dir); const std::string a = (dir / "a.json").string(), b = (dir / "b.json").string(), c_ = (dir / "c.json").string(), none = (dir / "none" / "x.json").string(); note("%u %u %u %u %u", i ? fgo_witness_jumps_write(w[1], a.c_str()) : old_jumps_write(w[0], a.c_str()), i ? fgo_witness_nonlocal_write(b.c_str(), &n) : old_nonlocal_write(b.c_str(), &n), i ? fgo_witness_input_write(w[1], c_.c_str(), &in) : old_input_write(w[0], c_.c_str(), &in), i ? fgo_witness_input_write(w[1], none.c_str(), &in) : old_input_write(w[0], none.c_str(), &in), i ? fgo_witness_nonlocal_write(none.c_str(), &n) : old_nonlocal_write(none.c_str(), &n)); for (auto &p : {a, b, c_}) { notes += text_of(p); fs::remove(p); } }); }
    if (!good) { ++differences; size_t at = 0; while (at < out[0].size() && at < out[1].size() && out[0][at] == out[1][at]) ++at; const size_t from = at > 200 ? at - 200 : 0; printf("round %llu, step %u, %s, at %zu\n--- C++\n%s\n--- Rust\n%s\n", round, k, what, at, out[0].substr(from, 700).c_str(), out[1].substr(from, 700).c_str()); }
    old_destroy(w[0]); fgo_witness_destroy(w[1]); return good;
}
int main(int argc, char **argv) {
    if (argc < 2) return 2; const fs::path base = fs::absolute(argv[1]); const u64 first = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1, count = argc > 3 ? strtoull(argv[3], nullptr, 0) : 1000; image = (u8 *)calloc(1, IMAGE);
    for (u64 n = first; n < first + count && differences < 3; ++n) scenario(n, base);
    fgo_witness_destroy(nullptr); fgo_witness_lesson(nullptr, 0, 0, 0, 0); fgo_witness_heartbeat(nullptr, 0, 0); fgo_stream_args a = {}; if (fgo_witness_create(nullptr) || fgo_witness_object(nullptr, 1) || !fgo_witness_address(nullptr, &a, 0)) { puts("a null"); ++differences; }
    if (argc > 4) for (auto &f : said) puts(f.c_str());
    printf("%llu calls, %zu kinds of lines, %llu objects found, %llu lessons cleared, %llu equal and %llu lonely uniforms\n", (u64)calls, said.size(), (u64)found, (u64)cleared, (u64)equal, (u64)unpaired);
    if (count >= 1000 && !differences && (said.size() < 14 || found < 1000 || cleared < 1000 || equal < 1000 || unpaired < 1000)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", (u64)differences); return differences != 0;
}
