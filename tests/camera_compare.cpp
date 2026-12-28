/* The camera of each image: guest_camera.inc against the Rust version (src/runtime-rs/src/guest/camera.rs). Both get the same
 * calls over the same memory, right and wrong ones, with functions of the game that come back into the module as the real ones
 * do; what they put into the memory, the calls, the reports, the cadence and the log must be the same. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#define fgo_camera_create old_create
#define fgo_camera_destroy old_destroy
#define fgo_camera_render old_render
#define fgo_camera_display old_display
#define fgo_camera_frustum old_frustum
#define fgo_camera_install old_install
#define fgo_camera_callback old_callback
#define fgo_camera_finish old_finish
#define fgo_camera_report old_report
#include "guest_camera.inc"
#undef fgo_camera_create
#undef fgo_camera_destroy
#undef fgo_camera_render
#undef fgo_camera_display
#undef fgo_camera_frustum
#undef fgo_camera_install
#undef fgo_camera_callback
#undef fgo_camera_finish
#undef fgo_camera_report
extern "C" {
fgo_camera *fgo_camera_create(const fgo_camera_host *);
void fgo_camera_destroy(fgo_camera *);
void fgo_camera_render(fgo_camera *);
void fgo_camera_display(fgo_camera *, uint32_t);
void fgo_camera_frustum(fgo_camera *, const fgo_camera_place *, uint64_t, uint64_t, uint32_t, uint32_t);
void fgo_camera_install(fgo_camera *, void *, const fgo_camera_place *, uint64_t, uint32_t, const fgo_camera_moment *);
void fgo_camera_callback(fgo_camera *, uint64_t, uint64_t, uint64_t, uint64_t, uint32_t, const fgo_camera_moment *);
void fgo_camera_finish(fgo_camera *);
const char *fgo_camera_report(fgo_camera *, uint32_t);
}
typedef uint64_t U; typedef uint32_t u32; typedef unsigned long long L;
static U state, differences, steps;
static U any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 7; }
static u32 below(u32 n) { return (u32)(any() % n); }
static bool one_in(u32 n) { return !below(n); }
static void differ(const char *what, const std::string &a, const std::string &b) {
    if (++differences > 10) return;
    size_t k = 0; while (k < a.size() && k < b.size() && a[k] == b[k]) ++k; k = k > 60 ? k - 60 : 0;
    printf("DIFFERENT at step %llu: %s\n  C++  %s\n  Rust %s\n", (L)steps, what, a.substr(k, 200).c_str(), b.substr(k, 200).c_str());
}
enum : U { STACK = 0x30000, IMAGE_BYTES = 0x1d00000, TABLES = 0x1300000, WORKING = 0x198d6f0 };
static uint8_t *image, *stack; static U clock_now, hole, called[2]; static fgo_cadence pace[2]; static fgo_camera *it[2]; static int side; static u32 trouble, calls;
static bool in(U at, U n, const uint8_t *base, U size) { return at >= (U)base && at - (U)base <= size && n <= size - (at - (U)base); }
static u32 read(U at, void *to, u32 bytes) { if ((hole && at <= hole && hole < at + bytes) || !(in(at, bytes, image, IMAGE_BYTES) || in(at, bytes, stack, STACK))) return 0; memcpy(to, (void *)at, bytes); return 1; }
static u32 read_only(U at, U) { return at % 5 != 0 || at % 3 != 0; }
static U now() { return clock_now; }
/* the game's three functions: numbers that depend on what goes in */
static void make(U to, u32 count, std::initializer_list<std::pair<U, u32>> from, u32 seed) {
    U h = seed * 0x9e3779b97f4a7c15ull; for (auto &[at, n] : from) for (u32 k = 0; k < n; ++k) h = (h ^ ((uint8_t *)at)[k]) * 1099511628211ull;
    for (u32 k = 0; k < count; ++k) { h = (h ^ h >> 29) * 0xbf58476d1ce4e5b9ull; const float v = (float)(int)(h >> 40) / 4096.f; memcpy((void *)(to + 4 * k), &v, 4); }
}
static void look_at(U c) { make(c + 0x34, 12, {{c, 36}}, 1); }
static void compose(U c) { make(c + 0xa4, 16, {{c + 0x64, 64}, {c + 0x34, 48}}, 2); }
static void planes(U c, U to, u32 scalar) { make(to, 48, {{c, 0x34}, {c + 0xa4, 64}}, scalar | 1); }
static U call(void *user, U rva, U sp, const U a[4], u32 count, const u32 *scalar) {
    U h = called[side]; for (U v : {rva, sp, a[0], a[1], a[2], a[3], (U)count, (U)(scalar ? *scalar + 1ull : 0), (U)user}) h = (h ^ v) * 1099511628211ull; called[side] = h;
    const bool wrong = ++calls == trouble; const U high = (U)calls << 8;
    if (rva == 0x279af0) { look_at(a[1]); if (wrong && scalar) *(u32 *)a[0] = 0x7fc00000; return high | !(wrong && !scalar); }
    if (rva == 0x27d820) { compose(a[0] - 0xa4); if (wrong) *(uint8_t *)(sp + 0x100 + (scalar ? 0x3f8 : 0x138)) ^= 1; return high; }
    planes(a[0], a[1], scalar ? *scalar : 0);
    /* as the real one: it is watched, and called from elsewhere */
    const fgo_camera_place at = {sp - 8, (U)stack, 1, 0, sp, 0}; (side ? fgo_camera_frustum : old_frustum)(it[side], &at, a[0], a[1], *scalar, 0); return high;
}
template<class F> static void both(F f) { ++steps; for (side = 0; side < 2; ++side) { calls = 0; f(it[side], side); } if (called[0] != called[1]) { differ("calls", std::to_string(called[0]), std::to_string(called[1])); called[1] = called[0]; } }
static std::string whole(const std::string &path) { std::string s; if (FILE *f = fopen(path.c_str(), "rb")) { char b[65536]; for (size_t n; (n = fread(b, 1, sizeof b, f)) != 0;) s.append(b, n); fclose(f); } return s; }
static U number(const std::string &json, const char *key, size_t from = 0) { const size_t k = json.find(std::string("\"") + key + "\":", from); return k == std::string::npos ? 0 : strtoull(json.c_str() + k + strlen(key) + 3, nullptr, 10); }
static struct { U rows, rejected, invalid, overwritten, normal, configured, working, working_configured, refused, overflow, matched, unmatched, bad_working, tuples, over, tests[2], no_room, not_finite, all, untouched, moved, extra, failed; } reached;

static void place_long(U at, U v) { if (in(at, 8, stack, STACK)) memcpy((void *)at, &v, 8); }
static void put(U at, float v) { memcpy((void *)at, &v, 4); }
static void one_render(bool heavy) {
    const U base = (U)stack, i = (U)image; clock_now += below(200000); const U user = any();
    const uint32_t next = fgo_cadence_poll(&pace[0], clock_now); fgo_cadence_poll(&pace[1], clock_now); (void)next;
    both([&](fgo_camera *c, int k) { (k ? fgo_camera_render : old_render)(c); });
    const u32 views = one_in(6) ? 1 + below(4) : 1, off = one_in(heavy ? 60 : 8) ? 1 + below(16) : 0; const bool configured = one_in(3);
    U sp = base + (one_in(40) ? 0x9000 : 0x14000) + 16 * below(256); const U records = sp + 0x68; static float eye[9]; for (float &v : eye) v += (float)((int)below(2001) - 1000) / (one_in(60) ? 1.f : 900.f);
    for (u32 v = 0; v < views; ++v) {
        const U r = records + v * 0x1f8, c = r + 4; for (u32 k = 0; k < 126; ++k) put(r + 4 * k, (float)(int)(below(20000) - 10000) / 512.f); for (u32 k = 0; k < 9; ++k) put(c + 4 * k, eye[k] + v); if (one_in(9)) put(c, one_in(2) ? -0.f : 0.f);
        const u32 scalar = 0x3f800000 + below(1000); look_at(c); compose(c); planes(c, c + 0xf4, scalar);
        if (!v) { memcpy(image + WORKING, (void *)c, 0xf4); put(i + WORKING + 0x70, 3.f); compose(i + WORKING); if (off == 1) put(i + WORKING + 4 * below(9), 7.f); if (off == 2) put(i + WORKING + 0x34, 9.f); }
        if (off == 3) { const u32 bad = one_in(2) ? 0x7f800000 : 0xffc00001; static const u32 where[] = {4, 0x30, 0x38, 0x60, 0xf0, 0xf4, 0x1d0, 0x1d4, 0x64, 0x74}; memcpy((void *)(r + where[below(10)]), &bad, 4); }
        if (off == 4) { const u32 bad = 0x7fc00000; static const u32 where[] = {0, 0x30, 0x60, 0xec, 0xf0}; memcpy(image + WORKING + where[below(5)], &bad, 4); }
        if (off == 5) put(c + (one_in(2) ? 0x34 : one_in(2) ? 0xa4 : 0xf4) + 4 * below(12), 1.f);
        /* the planes of this record are asked for, sometimes from a wrong place, or of the camera without jitter */
        for (u32 again = one_in(12) ? 6 : 1; again--;) {
            const u32 wrong = one_in(7) ? 1 + below(12) : 0; const U low = sp - 0x800; fgo_camera_place at = {low, base, wrong != 1, 0, low + 0x200, low + 0x300}; U camera = c, to = c + 0xf4; u32 s = scalar, flag = 0;
            place_long(low, i + (wrong == 2 ? 0x68f85e : 0x68f85d)); place_long(low + 0x200, i + (configured ? 0x68f5b4 : 0x691a76)); place_long(low + 0x300, i + (wrong == 3 ? 0x691afd : 0x691afc));
            switch (wrong) { case 4: camera = i + WORKING; place_long(low + 0x200, i + 0x691ac0); break; case 5: camera = i + WORKING; place_long(low + 0x200, i + 0x691b61); break; case 6: s = 0x7f800000; break; case 7: flag = 1; break; case 8: to += 4; break;
                case 9: at.make = one_in(2) ? 0 : base + STACK - 4; break; case 10: at.configure = one_in(2) ? 0 : base + STACK; break; case 11: at.sp = one_in(2) ? base - 8 : base + STACK - 7; break; case 12: at.stack = one_in(2) ? ~0ull - 99 : base + STACK; break; }
            if (wrong == 8 && one_in(2)) { camera = base + STACK - 0x1b0; to = camera + 0xf4; }
            both([&](fgo_camera *x, int k) { (k ? fgo_camera_frustum : old_frustum)(x, &at, camera, to, s, flag); });
        }
    }
    image[0x1cb27f4] = (uint8_t)any(); place_long(sp, i + (off == 6 ? 0x27a675 : 0x27a674)); fgo_camera_place at = {sp, base, off != 7, 0, 0, 0}; U array = records; u32 count = views;
    if (off == 8) array += 8; if (off == 9) count = one_in(2) ? 0 : 5; if (off == 10) { at.sp = base + STACK - 0x68 - 8 * below(20); array = at.sp + 0x68; place_long(at.sp, i + 0x27a674); } if (off == 11) at.stack = one_in(2) ? ~0ull - 5 : base + STACK;
    if (off == 12) hole = records + below(views * 0x1f8); if (off == 13) hole = i + WORKING + below(0xf4); if (off == 14) hole = i + 0x1cb27f4;
    if (off == 15) { at.sp = base + STACK - 8 * below(14); array = at.sp + 0x68; }
    trouble = one_in(5) ? 1 + below(10) : 0; const fgo_camera_moment m = {any() % 9000, any() % 9000, any() % 9000, one_in(2), one_in(2), below(20), below(60)};
    fgo_camera_moment real = m; static U control; control += 1 + below(20); real.controls = control;
    const U low = (at.sp - 0x2100) & ~15ull; const bool safe = low >= base && at.sp + 0x900 <= base + STACK; std::vector<uint8_t> before(0x3000), after(0x3000), plain(image + WORKING, image + WORKING + 0xf4), plain_after(0xf4);
    const U moved = pace[0].camera_interpolations; if (safe) memcpy(before.data(), (void *)low, 0x3000 < base + STACK - low ? 0x3000 : base + STACK - low);
    const U span = safe ? (0x3000 < base + STACK - low ? 0x3000 : base + STACK - low) : 0;
    ++steps; for (side = 0; side < 2; ++side) {
        if (side) { memcpy(after.data(), (void *)low, span); memcpy((void *)low, before.data(), span); memcpy(plain_after.data(), image + WORKING, 0xf4); memcpy(image + WORKING, plain.data(), 0xf4); }
        calls = 0; (side ? fgo_camera_install : old_install)(it[side], (void *)user, &at, array, count, &real); }
    if (called[0] != called[1]) { differ("calls of the game", std::to_string(called[0]), std::to_string(called[1])); called[1] = called[0]; }
    if (span && memcmp(after.data(), (void *)low, span)) differ("the stack", "", ""); if (memcmp(plain_after.data(), image + WORKING, 0xf4)) differ("the camera without jitter", "", "");
    if (memcmp(&pace[0], &pace[1], sizeof pace[0])) { differ("cadence", std::to_string(pace[0].camera_interpolations), std::to_string(pace[1].camera_interpolations)); pace[1] = pace[0]; }
    reached.moved += pace[0].camera_interpolations != moved; reached.extra += pace[0].is_extra_render; hole = 0; trouble = 0;
}
static void callback(u32 variety) {
    const U base = (U)stack, i = (U)image; const bool display = one_in(2); const u32 off = one_in(10) ? 1 + below(6) : 0; U sp = base + 8 * below(4000), table = i + TABLES + 8 * below(variety), target; const u32 slot = display ? 0x40 : 0x38;
    memcpy(&target, (void *)(table + slot), 8); place_long(sp, i + (display != (off == 1) ? 0x3c6360 : 0x3c6550));
    switch (off) { case 2: target += 8; break; case 3: target = one_in(2) ? i - 1 : i + IMAGE_BYTES; break; case 4: table = one_in(2) ? i - 8 : i + IMAGE_BYTES - slot - 8 * below(3); break; case 5: sp = one_in(2) ? base - 8 : base + STACK - 7; break; case 6: sp = base + STACK - 8; place_long(sp, i + (display ? 0x3c6360 : 0x3c6550)); break; }
    const fgo_camera_moment m = {any() % 9999, any() % 9999, 3, 1, 1, 2, 3}; both([&](fgo_camera *c, int k) { (k ? fgo_camera_callback : old_callback)(c, sp, base, table, target, display ? 0x3c635d : 0x3c654d, &m); });
}
static void compare() { for (u32 part = 0; part < 2; ++part) { const std::string x = old_report(it[0], part), y = fgo_camera_report(it[1], part); if (x != y) differ("report", x, y); } }
static void one_run(const std::string &directory, u32 run) {
    const bool lost = run % 9 == 8; const std::string folder[2] = {directory + (lost ? "/none/cxx" : "/cxx"), directory + (lost ? "/none/rust" : "/rust")}; for (auto &f : folder) std::filesystem::remove(f + "/timing-cameras.tsv");
    for (u32 k = 0; k < 600; ++k) { const U v = (U)image + 0x1000 + 16 * below(9000); memcpy(image + TABLES + 8 * k, &v, 8); }
    clock_now = any() >> 8; pace[0] = {}; if (run % 4) fgo_cadence_start(&pace[0], run % 4 == 1 ? 120 : run % 4 == 2 ? 90 : 180, 10000000, clock_now); pace[1] = pace[0];
    fgo_camera_host host = {nullptr, (U)image, IMAGE_BYTES, STACK, clock_now - below(90000), one_in(2) ? 10000000u : 3000000007u, now, read, read_only, call, nullptr, run % 7 == 6 ? below(4) : run % 2 ? 3u : 1u};
    for (int k = 0; k < 2; ++k) { host.directory = folder[k].c_str(); host.cadence = &pace[k]; it[k] = k ? fgo_camera_create(&host) : old_create(&host); }
    const u32 rounds = run ? 500 : 9000, variety = one_in(3) ? 560 : 10;
    for (u32 round = 0; round < rounds; ++round) {
        one_render(!run); if (one_in(4)) callback(variety); if (one_in(4)) { const u32 post = below(2); both([&](fgo_camera *c, int k) { (k ? fgo_camera_display : old_display)(c, post); }); }
        if (one_in(50)) compare();
    }
    compare(); const std::string a = old_report(it[0], 0), b = old_report(it[0], 1); const size_t f = a.find("frustumArguments");
    for (u32 again = 0; again <= run % 2; ++again) both([&](fgo_camera *c, int k) { (k ? fgo_camera_finish : old_finish)(c); }); one_render(true); callback(5); both([&](fgo_camera *c, int k) { (k ? fgo_camera_display : old_display)(c, 0); }); compare();
    auto &r = reached; r.rows += number(a, "samples"); r.rejected += number(a, "callsRejected"); r.invalid += number(a, "invalidSamples"); r.overwritten += number(a, "overwrittenRows"); r.over += number(a, "overflow"); for (size_t k = 0; (k = a.find("siteRva", k)) != std::string::npos; ++k) ++r.tuples;
    r.refused += number(a, "rejected", f); r.normal += number(a, "normalMainRecords"); r.configured += number(a, "configuredMainRecords"); r.working += number(a, "zeroJitterWorkingRecords"); r.working_configured += number(a, "configuredZeroJitterWorkingRecords"); r.overflow += number(a, "overflow", f); r.matched += number(a, "matchedAtInstall"); r.unmatched += number(a, "unmatchedAtInstall"); r.bad_working += number(a, "invalidWorkingCameras");
    r.tests[0] += number(b, "normalTests"); r.tests[1] += number(b, "configuredTests"); r.no_room += number(b, "stackRejected"); r.not_finite += number(b, "invalidMath"); r.all += number(b, "allBytesEqual"); r.untouched += number(b, "canariesEqual"); r.failed += std::string(old_report(it[0], 0)).find("\"ioFailed\":true") != std::string::npos;
    old_destroy(it[0]); fgo_camera_destroy(it[1]); const std::string x = whole(folder[0] + "/timing-cameras.tsv"), y = whole(folder[1] + "/timing-cameras.tsv"); if (x != y) differ("the log", x, y);
}
int main(int argc, char **argv) {
    const std::string directory = argc > 1 ? argv[1] : "camera-compare-test"; for (const char *k : {"/cxx", "/rust"}) std::filesystem::create_directories(directory + k);
    image = (uint8_t *)((U)calloc(1, IMAGE_BYTES + 65536) + 65535 & ~65535ull); stack = (uint8_t *)((U)calloc(1, STACK + 65536) + 65535 & ~65535ull);
    for (u32 run = 0; run < 100; ++run) { state = 0x9e3779b97f4a7c15ull * (run + 1); any(); one_run(directory, run); }
    const auto &r = reached;
    printf("%llu calls: %llu rows, %llu rejected, %llu invalid, %llu overwritten; planes %llu normal, %llu configured, %llu and %llu without jitter, %llu refused, %llu over, %llu matched, %llu not, %llu bad cameras\n", (L)steps, (L)r.rows, (L)r.rejected, (L)r.invalid, (L)r.overwritten, (L)r.normal, (L)r.configured, (L)r.working, (L)r.working_configured, (L)r.refused, (L)r.overflow, (L)r.matched, (L)r.unmatched, (L)r.bad_working);
    printf("callbacks %llu, %llu over; tests %llu and %llu, %llu without room, %llu not finite, %llu untouched, %llu the same; %llu images between steps, %llu cameras moved; %llu runs without a file\n", (L)r.tuples, (L)r.over, (L)r.tests[0], (L)r.tests[1], (L)r.no_room, (L)r.not_finite, (L)r.untouched, (L)r.all, (L)r.extra, (L)r.moved, (L)r.failed);
    const bool enough = r.rows > 20000 && r.rejected > 500 && r.invalid > 300 && r.overwritten > 100 && r.normal > 9000 && r.configured > 5000 && r.working > 300 && r.working_configured > 300 && r.refused > 3000 && r.overflow > 1000 && r.matched > 9000 && r.unmatched > 500 && r.bad_working > 200 && r.tuples > 500 && r.over > 100
        && r.tests[0] > 200 && r.tests[1] > 200 && r.no_room > 20 && r.not_finite > 20 && r.all > 200 && r.untouched > 200 && r.untouched < r.tests[0] + r.tests[1] && r.extra > 5000 && r.moved > 2000 && r.failed > 3;
    if (!enough) printf("not enough was reached\n");
    printf("%s: %llu differences\n", differences || !enough ? "FAIL" : "PASS", (L)differences); return differences || !enough;
}
