/* The game's file calls: guest_files.inc against the Rust one (src/runtime-rs/src/guest/files.rs). No game data.
 *
 * Two copies of a small folder, one per version. Each call gets the same registers and the same memory; then the registers,
 * the memory, both error numbers, what was noted and how the call ended must be the same, and at the end the two folders.
 * Half of the scenarios use the owned C runtime's streams, the others the system's.
 *
 * guest_files_compare <directory of its own> <first scenario> <how many> */
#include <atomic>
#include <climits>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#include "guest_crt.h"
#include "guest_files.h"
#include "guest_stdio.h"
namespace fs = std::filesystem;
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
enum { MOVEFILE_REPLACE_EXISTING = 1, MOVEFILE_WRITE_THROUGH = 8, ERROR_INVALID_PARAMETER = 87 };

/* ---- what the two versions need of the executor ---- */
struct GT { u64 cur_ret; };
struct Boot { struct { fgo_boot_files *files; } desc; fgo_boot_file_bridge *file_bridge; std::mutex file_guard; };
static Boot boots[2], *portable_boot; static bool owned_runtime; static jmp_buf stop_place;
struct Outcome { int stopped, error, guest_error, notes, found; uint32_t last_error; u64 note; };
static Outcome *now;
static uint64_t hash(const void *p, size_t n, uint64_t h = 1469598103934665603ull) { const uint8_t *b = (const uint8_t *)p; while (n--) h = (h ^ *b++) * 1099511628211ull; return h; }
[[noreturn]] static void portable_unavailable(GT *, cpu_t *) { longjmp(stop_place, 1); }
static void blogf(const char *, ...) {}
static u64 rva_or(u64 v) { return v; }
enum { FS_DENIED, FS_RO, FS_RW };
static void fs_log(GT *, const char *operation, const char *path, int where, const char *result) {
    ++now->notes; now->found = !!strcmp(result, "failed"); now->note = hash(operation, strlen(operation), hash(path, strlen(path), now->note + where));
}
static void last_error(uint32_t error) { now->last_error = error; }
#define SetLastError last_error
static void guest_errno_from_host() { if (owned_runtime) *gcrt::guest_errno() = gcrt::ucrt_errno(errno); }
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
typedef void (*adapter)(GT *, cpu_t *);
namespace old {
#include "guest_file_text.inc"
#include "guest_files.inc"
}
namespace rust {
#include "guest_files_rust.inc"
}
struct Api { const char *name; adapter call[2]; };
#define BOTH(f) {#f, {old::portable_##f, rust::portable_##f}}
static const Api CALLS[] = {BOTH(stat), BOTH(mkdir), BOTH(remove), BOTH(rmdir), BOTH(rename), BOTH(move_file_ex_a), BOTH(fopen), BOTH(fopen_s), BOTH(fiopen),
    BOTH(sopen_dispatch), BOTH(fd_close), BOTH(fclose), BOTH(fread), BOTH(fwrite), BOTH(fseek), BOTH(fseeki64), BOTH(ftell), BOTH(current_dir), BOTH(find_first),
    BOTH(find_next), BOTH(find_close)};
enum { STAT, MKDIR, REMOVE, RMDIR, RENAME, MOVE, FOPEN, FOPEN_S, FIOPEN, SOPEN, CLOSE, FCLOSE, FREAD, FWRITE, FSEEK, FSEEKI64, FTELL, DIRECTORY, FIND_FIRST, FIND_NEXT, FIND_CLOSE, KINDS };

static uint64_t rng;
static uint64_t next() { uint64_t z = rng += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }

enum { PATHS = 0x0, SECOND = 0x1800, MODES = 0x3000, OUT = 0x3400, STACK = 0x3C00, DATA = 0x4000, SMALL = 0x5000, ROOM = 0x34000 };
alignas(16) static u8 memory[ROOM], before[ROOM], after[ROOM];
static size_t used; /* how much of the memory a call can reach */
static cpu_t *cpu, *start, *end_old;
static u64 at(unsigned offset) { return (u64)(memory + offset); }
/* A stream or a descriptor is another number in each version. */
struct Handles { u64 value[16][2]; unsigned count; };
static Handles streams, descriptors, searches;
alignas(16) static u8 nobody[256]; /* a stream that is not open: both versions look into it */
static int from[2]; static Handles *of[2]; /* the registers that hold one: RCX, R9 */
static uint64_t good[KINDS], bad[KINDS], calls, differences, long_moves;

static std::string some_path() {
    static const char *const NAMES[] = {"rom/a.bin", "rom/big.bin", "rom", "rom/sub/deep.txt", "new.txt", "rom/a.bin.tmp", "Y:/", "Y:/d", "Y:/d/x.bin", "Y:/d/y.bin", "Y:/d/sub", "missing/file", "rom\\a.bin", "Y:\\d\\z", "log/w.txt",
        "../out", "", "C:/Windows/win.ini", "rom/sub", "settings.ini", "settings.ini.tmp"};
    static const char *const USUAL[] = {"rom/a.bin", "rom/big.bin", "new.txt", "Y:/d/x.bin", "Y:/d/y.bin", "settings.ini", "settings.ini.tmp", "Y:/d/sub", "Y:/d/n0", "Y:/d/n1", "Y:/d/n2"};
    std::string p = chance(65) ? USUAL[below(11)] : NAMES[below(sizeof NAMES / sizeof *NAMES)];
    if (chance(2)) p = std::string(chance(50) ? 4095 : chance(50) ? 4096 : 4400, 'a');
    return p;
}
static void text(unsigned offset, const std::string &s) { memcpy(memory + offset, s.c_str(), s.size() + 1); }
static void arguments(int kind) {
    used = SMALL;
    const bool large = (kind == FREAD || kind == FWRITE) && chance(12); if (large) used = ROOM;
    for (size_t i = 0; i < used; i += 8) { u64 v = next(); memcpy(memory + i, &v, 8); }
    cpu_t *s = start; for (unsigned r = 0; r < 0x100; r += 8) R64(r) = next();
    const u64 sp = at(STACK); R64(RSP) = sp; from[0] = from[1] = -1;
    const auto high = [&](u32 v) { return (u64)v | (chance(20) ? next() << 32 : 0); };
    const auto name = [&](unsigned offset) { text(offset, some_path()); return chance(98) ? at(offset) : 0; };
    const auto handle = [&](int slot, unsigned r, Handles &h) { if (h.count && chance(96)) { from[slot] = (int)below(h.count); of[slot] = &h; } else R64(r) = chance(50) ? 0 : (u64)nobody; };
    static const char *const HOW[] = {"rb", "r", "wb", "w", "ab", "a", "r+b", "w+b", "a+", "rb+", "x", "rw", "", "rt"};
    const auto how = [&] { text(MODES, chance(97) ? HOW[chance(80) ? below(10) : below(14)] : std::string(63 + below(3), 'r')); return chance(98) ? at(MODES) : 0; };
    switch (kind) {
    case STAT: R64(RCX) = name(PATHS); R64(RDX) = chance(97) ? at(OUT) : 0; break;
    case MKDIR: case REMOVE: case RMDIR: R64(RCX) = name(PATHS); if (kind != REMOVE && chance(50)) text(PATHS, "Y:/d/f" + std::to_string(below(3))); break;
    case RENAME: R64(RCX) = name(PATHS); R64(RDX) = name(SECOND); if (chance(70)) text(SECOND, "Y:/d/n" + std::to_string(below(9))); if (chance(30)) text(PATHS, "Y:/d/n" + std::to_string(below(9))); break;
    case MOVE: R64(RCX) = name(PATHS); R64(RDX) = name(SECOND); if (chance(70)) { text(PATHS, "Y:/d/n" + std::to_string(below(9))); text(SECOND, "Y:/d/n" + std::to_string(below(9))); } R64(R8_) = high(chance(95) ? below(2) + 8 * below(2) : below(32)); break;
    case FOPEN: R64(RCX) = name(PATHS); R64(RDX) = how(); break;
    case FOPEN_S: R64(RCX) = chance(97) ? at(OUT) : 0; R64(RDX) = name(PATHS); R64(R8_) = how(); break;
    case FIOPEN: { static const u8 KNOWN[] = {1, 2, 18, 10, 8, 3, 19, 11, 9}; R64(RCX) = name(PATHS); R64(RDX) = high(chance(95) ? KNOWN[below(9)] | (below(16) & 0xb) << 5 | below(2) << 2 : below(256)); break; }
    case SOPEN: { const bool usual = chance(85); R64(RCX) = name(PATHS); R64(RDX) = high(usual ? 0x301 : 0x8000); R64(R8_) = high(0x40); R64(R9_) = high(usual ? 0x180 : below(512));
        M64(sp + 0x20) = chance(96) ? at(OUT) : 0; M64(sp + 0x28) = high(chance(95) ? 0 : 1); break; }
    case CLOSE: handle(0, RCX, descriptors); if (from[0] < 0) R64(RCX) = high(chance(50) ? 0xffffffffu : 77777); break;
    case FCLOSE: case FTELL: handle(0, RCX, streams); break;
    case FSEEK: handle(0, RCX, streams); R64(RDX) = high(chance(80) ? below(2000) : 0u - below(500)); R64(R8_) = high(below(chance(95) ? 3 : 5)); break;
    case FSEEKI64: handle(0, RCX, streams); R64(RDX) = chance(80) ? below(200000) : 0ull - below(500); R64(R8_) = high(below(chance(95) ? 3 : 5)); break;
    case FREAD: case FWRITE: {
        static const u64 ODD[] = {~0ull, 1ull << 40, 1ull << 63}; const u64 size = large ? 1 + below(3) : chance(4) ? 0 : 1 + below(16);
        handle(1, R9_, streams); R64(RCX) = chance(97) || (owned_runtime && kind == FWRITE) ? at(DATA) : 0; /* the UCRT writes from null too, and stops there */ R64(RDX) = size; R64(R8_) = large ? (ROOM - DATA) / size - below(40000) : chance(4) ? 0 : below((unsigned)(0x1000 / (size + !size)));
        if (large) ++long_moves;
        if (chance(2) && !(owned_runtime && kind == FWRITE)) { R64(RDX) = ODD[below(3)]; R64(R8_) = ODD[below(3)]; if (R64(RDX) * R64(R8_) < 1ull << 62 && ~0ull / R64(RDX) >= R64(R8_)) R64(R8_) = ~0ull; }
        break; }
    case DIRECTORY: R64(RCX) = high(chance(60) ? 20 + below(300) : chance(50) ? below(20) : next() & 0xffffffff); R64(RDX) = chance(90) ? at(OUT) : 0; break;
    case FIND_FIRST: { static const char *const SOME[] = {"rom/*", "rom/*.bin", "Y:/d/*", "Y:/d/x*", "*", "none/*", "rom/sub/*.txt"}; text(PATHS, SOME[below(7)]); R64(RCX) = chance(97) ? at(PATHS) : 0; R64(RDX) = chance(96) ? at(OUT) : 0; break; }
    case FIND_NEXT: handle(0, RCX, searches); R64(RDX) = chance(96) ? at(OUT) : 0; break;
    case FIND_CLOSE: handle(0, RCX, searches); break;
    }
}
/* A handle that a call gave: kept, and replaced by whether there is one. */
static void keep(Handles &h, int side, u64 &value, u64 none) { h.value[15][side] = value; value = value != none; }
static void times(unsigned offset) { for (unsigned i = 0; i < 3; ++i) { i64 v; memcpy(&v, memory + offset + 8 * i, 8); if (v > 1600000000 && v < 4000000000) memset(memory + offset + 8 * i, 0, 8); } }
static bool result_of(int kind, u64 v) { return kind == FIND_FIRST ? v == 0 : v != 0; } /* a search that gave nothing */
static void play(int kind, int side, Outcome *o) {
    memset(o, 0, sizeof *o); now = o; portable_boot = &boots[side]; memcpy(memory, before, used); memcpy(cpu, start, sizeof *cpu); cpu_t *s = cpu; GT thread = {5};
    if (from[0] >= 0) R64(RCX) = of[0]->value[from[0]][side]; if (from[1] >= 0) R64(R9_) = of[1]->value[from[1]][side];
    *gcrt::guest_errno() = 555; errno = 0;
    if (!setjmp(stop_place)) CALLS[kind].call[side](&thread, cpu); else o->stopped = 1;
    o->error = errno; o->guest_error = *gcrt::guest_errno();
    if (from[0] >= 0) R64(RCX) = 0; if (from[1] >= 0) R64(R9_) = 0;
    if (!portable_boot->file_guard.try_lock()) { puts("FAIL the lock was kept"); exit(1); } portable_boot->file_guard.unlock();
    u64 v = R64(RAX);
    if (kind == FOPEN || kind == FIOPEN) { keep(streams, side, v, 0); R64(RAX) = v; }
    if (kind == FOPEN_S && R64(RCX)) { v = M64(at(OUT)); keep(streams, side, v, 0); M64(at(OUT)) = v; }
    if (kind == SOPEN && M64(at(STACK) + 0x20)) { v = M32(at(OUT)); keep(descriptors, side, v, 0xffffffffu); M32(at(OUT)) = (u32)v; }
    if (kind == FIND_FIRST) { keep(searches, side, v, ~0ull); R64(RAX) = v; }
    if (kind == STAT) times(OUT + 32); if (kind == FIND_FIRST || kind == FIND_NEXT) { times(OUT + 8); if (!result_of(kind, R64(RAX))) M64(at(OUT + 32)) = 0; } /* the size: Windows writes it in the folder later */
}
static void drop(Handles *h, int i) { --h->count; memcpy(h->value[i], h->value[h->count], sizeof h->value[i]); }
static bool one(int kind, uint64_t seed, int step) {
    Outcome a, b; arguments(kind); if (getenv("FGO_STEPS")) { fprintf(stderr, "%s %d\n", CALLS[kind].name, step); } memcpy(before, memory, used);
    play(kind, 0, &a); memcpy(after, memory, used); memcpy(end_old, cpu, sizeof *cpu); play(kind, 1, &b); ++calls;
    cpu_t *s = cpu; const u64 result = R64(RAX);
    const bool same_memory = !memcmp(after, memory, used), same_registers = !memcmp(end_old, cpu, sizeof *cpu);
    if (memcmp(&a, &b, sizeof a) || !same_memory || !same_registers) {
        printf("FAIL %s, scenario %llu, call %d (%s): stopped %d %d, errno %d %d, guest errno %d %d, last error %u %u, notes %d %d found %d %d, result %llx %llx, memory %s, path '%.60s'\n", CALLS[kind].name, (unsigned long long)seed, step,
            owned_runtime ? "owned" : "system", a.stopped, b.stopped, a.error, b.error, a.guest_error, b.guest_error, a.last_error, b.last_error, a.notes, b.notes, a.found, b.found,
            (unsigned long long)*(u64_a *)(end_old->r + RAX), (unsigned long long)result, same_memory ? "same" : "differs", (const char *)before);
        for (size_t i = 0, n = 0; i < used && n < 6; i += 8) if (memcmp(after + i, memory + i, 8)) { printf("  at %zx: %llx %llx\n", i, (unsigned long long)*(u64_a *)(after + i), (unsigned long long)*(u64_a *)(memory + i)); ++n; }
        return false; }
    bool failed = a.stopped || (u32)result == ~0u;
    Handles *made = kind == FOPEN || kind == FIOPEN || kind == FOPEN_S ? &streams : kind == SOPEN ? &descriptors : kind == FIND_FIRST ? &searches : nullptr;
    if (made) { const u64 there = kind == FOPEN_S ? R64(RCX) ? M64(at(OUT)) : 0 : kind == SOPEN ? M64(at(STACK) + 0x20) ? M32(at(OUT)) : 0 : result; failed = !there;
        if (there) { memcpy(made->value[made->count++], made->value[15], sizeof made->value[15]); } }
    if ((kind == FREAD || kind == FWRITE || kind == DIRECTORY || kind == MOVE) && !result) failed = true;
    if (kind == FCLOSE || kind == CLOSE || kind == FIND_CLOSE) if (from[0] >= 0 && !failed) drop(of[0], from[0]);
    ++(failed ? bad : good)[kind]; return true;
}
static bool same_folders(const fs::path &a, const fs::path &b) {
    unsigned n[2] = {0, 0}; for (auto &e : fs::recursive_directory_iterator(b)) { (void)e; ++n[1]; }
    for (auto &e : fs::recursive_directory_iterator(a)) {
        ++n[0]; const fs::path other = b / fs::relative(e.path(), a); if (!fs::exists(other) || fs::is_directory(other) != e.is_directory()) { printf("FAIL only one has %s\n", e.path().string().c_str()); return false; }
        if (!e.is_directory()) { std::ifstream x(e.path(), std::ios::binary), y(other, std::ios::binary); if (!std::equal(std::istreambuf_iterator<char>(x), {}, std::istreambuf_iterator<char>(y), {})) { printf("FAIL %s has other bytes\n", e.path().string().c_str()); return false; } }
    }
    if (n[0] != n[1]) puts("FAIL not as many files"); return n[0] == n[1];
}
static bool scenario(uint64_t seed, const fs::path &base) {
    rng = seed * 7919; owned_runtime = seed & 1; streams.count = descriptors.count = searches.count = 0;
    const fs::path data = base / "data"; fs::path roots[2];
    for (int side = 0; side < 2; ++side) {
        roots[side] = base / ("side" + std::to_string(side)); fs::remove_all(roots[side]); for (auto *n : {"state", "cache", "log"}) fs::create_directories(roots[side] / n);
        const std::string d = data.generic_string(), st = (roots[side] / "state").generic_string(), c = (roots[side] / "cache").generic_string(), l = (roots[side] / "log").generic_string();
        fgo_boot_files_desc desc = {}; desc.data_root_utf8 = d.c_str(); desc.state_root_utf8 = st.c_str(); desc.cache_root_utf8 = c.c_str(); desc.log_root_utf8 = l.c_str(); desc.guest_app_root_utf8 = "C:\\Game\\App";
        if (fgo_boot_files_create(&desc, &boots[side].desc.files) || fgo_boot_file_bridge_create(boots[side].desc.files, &boots[side].file_bridge)) { puts("FAIL set-up"); return false; }
        for (auto *n : {"Y:/", "Y:/d"}) fgo_boot_files_mkdir(boots[side].desc.files, n);
    }
    static const u8 OFTEN[] = {FOPEN, FOPEN, FOPEN_S, FIOPEN, FREAD, FREAD, FREAD, FREAD, FWRITE, FWRITE, FWRITE, FWRITE, FSEEK, FSEEKI64, FTELL, FTELL, STAT, FCLOSE, FIND_NEXT, FIND_NEXT, MOVE, REMOVE, SOPEN, FIND_FIRST, RENAME, MKDIR, RMDIR};
    bool fine = true;
    for (int i = 0; i < 400 && fine; ++i) {
        int kind = chance(75) ? OFTEN[below(sizeof OFTEN)] : below(KINDS);
        if (streams.count > 9) kind = FCLOSE; else if (descriptors.count > 5) kind = CLOSE; else if (searches.count > 5) kind = FIND_CLOSE;
        fine = one(kind, seed, i);
    }
    /* with the lists empty again, a close can fail only by a mistake */
    for (int side = 0; side < 2; ++side) {
        for (unsigned i = 0; i < streams.count; ++i) { void *f = (void *)streams.value[i][side]; if (owned_runtime) gstdio::fclose(f); else { auto h = fgo_boot_files_lookup_native_file(boots[side].desc.files, f); if (fgo_boot_files_close(h)) { fclose((FILE *)f); fgo_boot_files_native_closed(h); } } }
        for (unsigned i = 0; i < descriptors.count; ++i) fgo_boot_files_fd_close(boots[side].desc.files, (int)descriptors.value[i][side]);
        if (fgo_boot_file_bridge_destroy(boots[side].file_bridge) || fgo_boot_files_destroy(boots[side].desc.files)) { if (fine) printf("FAIL scenario %llu: something stays open, version %d\n", (unsigned long long)seed, side); fine = false; }
    }
    return fine && same_folders(roots[0], roots[1]);
}
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    const uint64_t first = strtoull(argv[2], nullptr, 10), count = strtoull(argv[3], nullptr, 10);
    cpu = (cpu_t *)calloc(1, sizeof *cpu); start = (cpu_t *)calloc(1, sizeof *start); end_old = (cpu_t *)calloc(1, sizeof *end_old);
    const fs::path base = fs::absolute(argv[1]); fs::create_directories(base / "data/rom/sub");
    rng = 1; for (auto &f : {std::pair<const char *, unsigned>{"rom/a.bin", 900}, {"rom/big.bin", 190000}, {"rom/sub/deep.txt", 60}, {"settings.ini", 300}}) { std::ofstream o(base / "data" / f.first, std::ios::binary); for (unsigned i = 0; i < f.second; ++i) o.put(i % 40 == 38 ? '\r' : i % 40 == 39 ? '\n' : (char)(1 + below(200))); }
    for (uint64_t seed = first; seed < first + count && differences < 3; ++seed) if (!scenario(seed, base)) { printf("scenario %llu differs\n", (unsigned long long)seed); ++differences; }
    bool enough = long_moves > 2 * count;
    for (int k = 0; k < KINDS; ++k) { printf("%-15s served %6llu  failed %6llu\n", CALLS[k].name, (unsigned long long)good[k], (unsigned long long)bad[k]); enough &= good[k] >= count / 4 && bad[k] >= count / 4; }
    printf("%llu calls, %llu long moves, %llu differences\n", (unsigned long long)calls, (unsigned long long)long_moves, (unsigned long long)differences);
    if (!enough) puts("FAIL: a case is hardly tried");
    std::error_code ignored; fs::remove_all(base, ignored);
    return differences || !enough;
}
