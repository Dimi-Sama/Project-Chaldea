/* The timing log of the game's loop: guest_timing.inc against the Rust version (src/runtime-rs/src/guest/timing.rs). Both get
 * the same events, calls and stacks, right and wrong ones; the counts, the reports, the two files and what is asked of the
 * host must be the same. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#define fgo_timing_create old_create
#define fgo_timing_destroy old_destroy
#define fgo_timing_phase old_phase
#define fgo_timing_present old_present
#define fgo_timing_tutorial old_tutorial
#define fgo_timing_task_visit old_task_visit
#define fgo_timing_task_call old_task_call
#define fgo_timing_pose_frame old_pose_frame
#define fgo_timing_pose_upload old_pose_upload
#define fgo_timing_counts old_counts
#define fgo_timing_finish old_finish
#define fgo_timing_report old_report
#include "guest_timing.inc"
#undef fgo_timing_create
#undef fgo_timing_destroy
#undef fgo_timing_phase
#undef fgo_timing_present
#undef fgo_timing_tutorial
#undef fgo_timing_task_visit
#undef fgo_timing_task_call
#undef fgo_timing_pose_frame
#undef fgo_timing_pose_upload
#undef fgo_timing_counts
#undef fgo_timing_finish
#undef fgo_timing_report
extern "C" {
fgo_timing *fgo_timing_create(const fgo_timing_host *);
void fgo_timing_destroy(fgo_timing *);
void fgo_timing_phase(fgo_timing *, uint32_t, int32_t, const fgo_timing_moment *);
void fgo_timing_present(fgo_timing *, uint32_t, const fgo_timing_moment *);
void fgo_timing_tutorial(fgo_timing *, uint32_t, uint32_t, float, float, const fgo_timing_moment *);
void fgo_timing_task_visit(fgo_timing *, uint32_t, const fgo_timing_moment *);
void fgo_timing_task_call(fgo_timing *, const fgo_timing_call *, const fgo_timing_moment *);
void fgo_timing_pose_frame(fgo_timing *, const fgo_timing_moment *);
void fgo_timing_pose_upload(fgo_timing *, uint64_t, uint64_t, const fgo_timing_moment *);
void fgo_timing_counts(fgo_timing *, uint64_t[3]);
void fgo_timing_finish(fgo_timing *, uint32_t);
const char *fgo_timing_report(fgo_timing *, uint32_t, uint32_t);
}
typedef uint64_t U; typedef uint32_t u32;
static U state, differences, steps;
static U any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static void differ(const char *what, const std::string &a, const std::string &b) {
    if (++differences > 10) return;
    size_t k = 0; while (k < a.size() && k < b.size() && a[k] == b[k]) ++k; k = k > 60 ? k - 60 : 0;
    printf("DIFFERENT at step %llu: %s\n  C++  %s\n  Rust %s\n", (unsigned long long)steps, what, a.substr(k, 200).c_str(), b.substr(k, 200).c_str());
}
enum : U { STACK = 0x10000, IMAGE = 0x140000000, IMAGE_BYTES = 0x2000000, TABLES = 0x1300000 };
static uint8_t *stack; static U tables[400], clock_now, asked[2], *asking; static u32 calls, trouble;
static bool wrong() { return ++calls == trouble; }
static void ask(U what) { *asking = (*asking ^ what) * 1099511628211ull; }
static U now() { ask(1); return clock_now; }
static u32 read(U at, void *to, u32 bytes) {
    ask(at ^ (U)bytes << 56); if (wrong()) return 0;
    if (at >= (U)stack && at - (U)stack + bytes <= STACK) { memcpy(to, (void *)at, bytes); return 1; }
    if (at >= IMAGE + TABLES && at - IMAGE - TABLES + bytes <= sizeof tables) { memcpy(to, (uint8_t *)tables + (at - IMAGE - TABLES), bytes); return 1; }
    return 0;
}
static u32 read_only(U at, U bytes) { ask(at + bytes + 7); return !wrong(); }
static std::string whole(const std::string &path) { std::string s; if (FILE *f = fopen(path.c_str(), "rb")) { char b[65536]; for (size_t n; (n = fread(b, 1, sizeof b, f)) != 0;) s.append(b, n); fclose(f); } return s; }
static U number(const std::string &json, const char *key) { const size_t k = json.find(std::string("\"") + key + "\":"); return k == std::string::npos ? 0 : strtoull(json.c_str() + k + strlen(key) + 3, nullptr, 10); }
static float decimal() { switch (below(8)) { case 0: return 0.f; case 1: return -0.f; case 2: return 1.f / 60; case 3: return 1e-7f * below(100); case 4: return 1e12f; default: return (float)(int)(below(200000) - 100000) / 777.f; } }

static struct { U rows, dropped, filtered, negative, stale, fresh, foreign, tuples, overflow, calls_refused, sampled, refused, capped, overwritten, failed; } reached;
template<class F> static void both(fgo_timing *const it[2], F f) { for (int k = 0; k < 2; ++k) { asking = &asked[k]; calls = 0; f(it[k], k); } ++steps; if (asked[0] != asked[1]) { differ("what the host is asked", std::to_string(asked[0]), std::to_string(asked[1])); asked[1] = asked[0]; } }

static void pose(fgo_timing *const it[2], const fgo_timing_moment &m) {
    const U base = (U)stack; const u32 bones = one_in(12) ? 180 + below(16) : one_in(12) ? 0 : 1 + below(6);
    U sp = base + 16 * below(200); if (one_in(30)) sp = base + STACK - 0xc8 - 0x30 * bones + 16 * below(3) - 16;
    const u32 off = one_in(12) ? 1 + below(6) : 0;
    const auto put = [&](U at, const void *v, u32 n) { if (at >= base && at + n <= base + STACK) memcpy((void *)at, v, n); };
    const U caller = IMAGE + (off == 1 ? 0xbf9fac : 0xbf9fab), palette = sp + (off == 2 ? 0xd0 : 0xc8); put(sp, &caller, 8); put(sp + 0x38, &palette, 8); put(sp + 0x40, &bones, 4);
    for (u32 k = 0; k < 12 * bones; ++k) { float v = decimal(); if (off == 3 && one_in(6 * bones)) { const u32 b = one_in(2) ? 0x7f800000 : 0xffc00001; memcpy(&v, &b, 4); } put(sp + 0xc8 + 4 * k, &v, 4); }
    if (off == 4) sp = base - 8 * below(3); if (off == 5) sp = base + STACK + 8 * below(3); const U where = off == 6 ? ~0ull - below(9) : base;
    trouble = one_in(25) ? 1 + below(8) : 0; both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_pose_upload : old_pose_upload)(t, sp, where, &m); }); trouble = 0;
}
static void task(fgo_timing *const it[2], const fgo_timing_moment &m, u32 variety) {
    const u32 off = one_in(12) ? 1 + below(7) : 0; const U index = below(variety), base = (U)stack; const bool display = one_in(2);
    fgo_timing_call c = {base + 8 * below(4000), base, IMAGE + TABLES + 8 * index, 0, display ? 0x2846e9u : 0x284709u}; c.target = tables[index + (display ? 4 : 5)];
    U caller = IMAGE + (display != (off == 1) ? 0x28455c : 0x2849e8); memcpy((void *)c.sp, &caller, 8);
    switch (off) { case 2: c.target += 16; break; case 3: c.target = one_in(2) ? IMAGE - 1 : IMAGE + IMAGE_BYTES; break; case 4: c.table = one_in(2) ? IMAGE + IMAGE_BYTES - 0x20 - 8 * below(4) : IMAGE - 8; break;
        case 5: c.sp = one_in(2) ? base - 8 : base + STACK - 8 * below(2) + 1; break; case 6: c.stack = ~0ull - 77; break; case 7: c.sp = base + STACK - 8; memcpy((void *)c.sp, &caller, 8); break; }
    trouble = one_in(20) ? 1 + below(4) : 0; both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_task_call : old_task_call)(t, &c, &m); }); trouble = 0;
}
static void compare(fgo_timing *const it[2], u32 owner) {
    U a[3], b[3]; old_counts(it[0], a); fgo_timing_counts(it[1], b); if (memcmp(a, b, sizeof a)) differ("counts", std::to_string(a[0]), std::to_string(b[0]));
    for (u32 part = 0; part < 3; ++part) { const std::string x = old_report(it[0], part, owner), y = fgo_timing_report(it[1], part, owner); if (x != y) differ("report", x, y); }
}
static void one_run(const std::string &directory, u32 run) {
    const bool lost = run % 9 == 8, longest = !run; const u32 rounds = longest ? 150000 : 6000; const std::string folder[2] = {directory + (lost ? "/none/cxx" : "/cxx"), directory + (lost ? "/none/rust" : "/rust")};
    for (auto &f : folder) for (const char *n : {"/timing-phases.tsv", "/timing-pose.tsv"}) std::filesystem::remove(f + n);
    for (U &t : tables) t = IMAGE + 0x1000 + 16 * below(9000);
    clock_now = any(); fgo_timing_host host = {nullptr, IMAGE, IMAGE_BYTES, STACK, clock_now + below(50000), one_in(2) ? 10000000u : 3000000007u, now, read, read_only, longest ? 1u : run % 7 == 6 ? below(16) : 1u | below(8) << 1};
    fgo_timing *it[2]; for (int k = 0; k < 2; ++k) { host.directory = folder[k].c_str(); it[k] = k ? fgo_timing_create(&host) : old_create(&host); }
    const u32 lesson = rounds / 3, end = one_in(4) ? rounds - 200 : rounds, variety = one_in(3) ? 390 : 12, frame = one_in(2) ? 1 : 80;
    for (u32 round = 0; round < rounds; ++round) {
        clock_now += below(60000); const fgo_timing_moment m = {!one_in(40), !one_in(9), below(14), below(50)};
        if (round == end) { both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_finish : old_finish)(t, 0); }); }
        const u32 kind = longest ? below(5) : below(12);
        if (kind < 4) { static const u32 parts[] = {1, 16, 2, 2, 3, 4, 5, 1, 16, 2, 0, 9}; const u32 part = parts[below(one_in(50) ? 12 : 10)]; const int32_t value = part == 16 ? !one_in(8) : one_in(6) ? -(int32_t)below(9) : one_in(50) ? INT32_MAX : (int32_t)below(5);
            both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_phase : old_phase)(t, part, value, &m); }); }
        else if (kind == 4) { const u32 status = one_in(7) ? below(9) : 0; both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_present : old_present)(t, status, &m); }); }
        else if (kind == 5) { if (round > lesson) { const float dt = decimal(), left = decimal(); const u32 a = below(6), b = below(14); both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_tutorial : old_tutorial)(t, a, b, dt, left, &m); }); } }
        else if (kind == 6) { const u32 post = below(2); both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_task_visit : old_task_visit)(t, post, &m); }); }
        else if (kind < 9) task(it, m, variety);
        else if (kind == 9 && one_in(frame)) both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_pose_frame : old_pose_frame)(t, &m); });
        else pose(it, m);
        if (one_in(500)) compare(it, !one_in(5));
    }
    if (run % 11 == 5) for (u32 k = 0; k < 9000; ++k) { const fgo_timing_moment m = {1, 1, k, k ^ 3}; clock_now += 5; both(it, [&](fgo_timing *t, int i) { (i ? fgo_timing_pose_frame : old_pose_frame)(t, &m); }); }
    if (one_in(5)) both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_finish : old_finish)(t, 0); });
    for (int again = 0; again < 2; ++again) both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_finish : old_finish)(t, 1); });
    { const fgo_timing_moment m = {0, 1, 2, 3}; both(it, [&](fgo_timing *t, int k) { (k ? fgo_timing_phase : old_phase)(t, 1, 0, &m); (k ? fgo_timing_pose_upload : old_pose_upload)(t, 0, 0, &m); }); }
    compare(it, 1); const std::string a = old_report(it[0], 0, 1), b = old_report(it[0], 1, 1), c = old_report(it[0], 2, 1);
    reached.rows += number(a, "rowsWritten"); reached.dropped += number(a, "rowsDropped"); reached.filtered += number(a, "eventsFilteredBeforeTutorial"); reached.negative += number(a, "negativeEngineTickSamples"); reached.stale += number(a, "staleEngineTickSamplesExcluded"); reached.fresh += number(a, "freshEngineTickSamples");
    reached.foreign += number(a, "nonOwnerEventsIgnored") + number(c, "nonOwnerIgnored"); reached.overflow += number(b, "overflow"); reached.calls_refused += number(b, "rejected"); for (size_t k = 0; (k = b.find("siteRva", k)) != std::string::npos; ++k) ++reached.tuples;
    reached.sampled += number(c, "sampled"); reached.refused += number(c, "rejected"); reached.capped += number(c, "capped"); reached.overwritten += number(c, "overwrittenRows"); reached.failed += (a + c).find("\"ioFailed\":true") != std::string::npos;
    old_destroy(it[0]); fgo_timing_destroy(it[1]);
    for (const char *n : {"/timing-phases.tsv", "/timing-pose.tsv"}) { const std::string x = whole(folder[0] + n), y = whole(folder[1] + n); if (x != y) differ(n, x, y); }
}
int main(int argc, char **argv) {
    const std::string directory = argc > 1 ? argv[1] : "timing-compare-test"; for (const char *k : {"/cxx", "/rust"}) std::filesystem::create_directories(directory + k);
    stack = (uint8_t *)((U)calloc(1, STACK + 65536) + 65535 & ~65535ull);
    for (u32 run = 0; run < 100; ++run) { state = 0x9e3779b97f4a7c15ull * (run + 1); any(); memset(stack, 0, STACK); one_run(directory, run); }
    const auto &r = reached; typedef unsigned long long L;
    printf("%llu calls: %llu rows, %llu dropped, %llu filtered; ticks %llu fresh, %llu stale, %llu negative; %llu foreign; tasks %llu, %llu refused, %llu over; poses %llu, %llu refused, %llu capped, %llu overwritten; %llu runs without a file\n", (L)steps, (L)r.rows, (L)r.dropped, (L)r.filtered,
        (L)r.fresh, (L)r.stale, (L)r.negative, (L)r.foreign, (L)r.tuples, (L)r.calls_refused, (L)r.overflow, (L)r.sampled, (L)r.refused, (L)r.capped, (L)r.overwritten, (L)r.failed);
    const bool enough = r.rows > 200000 && r.dropped > 1000 && r.filtered > 1000 && r.fresh > 1000 && r.stale > 1000 && r.negative > 100 && r.foreign > 1000 && r.tuples > 1000 && r.calls_refused > 1000 && r.overflow > 100 && r.sampled > 10000 && r.refused > 1000 && r.capped > 100 && r.overwritten > 1000 && r.failed > 3;
    if (!enough) printf("not enough was reached\n");
    printf("%s: %llu differences\n", differences || !enough ? "FAIL" : "PASS", (L)differences); return differences || !enough;
}
