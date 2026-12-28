/* The game's Win32 file handles, global blocks and sort: guest_handles.inc against the Rust ones
 * (src/runtime-rs/src/guest/handles.rs). No game data: a few files of random bytes.
 *
 * Each call gets the same registers and the same memory; then the answer, the error, the memory and how the call ended must be
 * the same. The blocks of memory have their own addresses, so only their size and content are compared.
 *
 * handles_compare <directory of its own> <first scenario> <how many> */
#include <climits>
#include <csetjmp>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
}
#include "guest_handles.h"
#include "../atomic_memory.h"
namespace fs = std::filesystem;
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88 };
#undef M32
#undef M64
#define M32(a) (*(uint32_t *)(a))
#define M64(a) (*(u64 *)(a))
enum { ERROR_FILE_NOT_FOUND = 2, ERROR_ACCESS_DENIED = 5, ERROR_INVALID_HANDLE = 6, ERROR_HANDLE_EOF = 38, ERROR_INVALID_PARAMETER = 87, ERROR_INVALID_NAME = 123, ERROR_NEGATIVE_SEEK = 131, ERROR_IO_INCOMPLETE = 996 };

/* ---- what the two versions need of the executor ---- */
struct GT { u64 cur_ret; int cur_imp; };
struct Import { const char *name; }; static const Import IMPORTS[] = {{"call"}};
struct Stop { char symbol[96]; u64 ret; }; static Stop stop;
struct fgo_whole_boot { struct { fgo_boot_files *files; } desc; struct { fgo_guest_handles *list; } handles; std::mutex file_guard; };
static fgo_whole_boot boots[2], *portable_boot; static jmp_buf stop_place;
static uint64_t hash(const void *p, size_t n, uint64_t h = 1469598103934665603ull) { const uint8_t *b = (const uint8_t *)p; while (n--) h = (h ^ *b++) * 1099511628211ull; return h; }
struct Outcome { uint32_t stopped, last_error; u64 rax, memory, log, events, asked; char reason[96]; };
static Outcome *now;
[[noreturn]] static void leave(const char *why, u64 detail) { snprintf(now->reason, sizeof now->reason, "%s %s %llx %llx", why, stop.symbol, (unsigned long long)stop.ret, (unsigned long long)detail); now->stopped = 1; longjmp(stop_place, 1); }
[[noreturn]] static void portable_unavailable(GT *, cpu_t *) { leave("unavailable", 0); }
[[noreturn]] static void guest_abort(cpu_t *, const char *why, unsigned long long detail) { leave(why, detail); }
[[noreturn]] static void portable_memory_failure(cpu_t *, const char *why, unsigned) { leave(why, 0); }
static void blogf(const char *form, ...) { char text[8192]; va_list a; va_start(a, form); vsnprintf(text, sizeof text, form, a); va_end(a); now->log = hash(text, strlen(text), now->log + 1); }
static u64 rva_or(u64 v) { return v; }
static void last_error(uint32_t error) { now->last_error = error; }
#define SetLastError last_error
static bool guest_event_set(u64 event) { now->events = now->events * 31 + event; return event != 0xbad; }
static int throws_at; /* the comparison that raises an exception; 0: none */
static int guest_compare(cpu_t *, u64, u64 function, u64 a, u64 b, u64, u64, u64 *result) {
    now->asked++; if (throws_at && (int)now->asked == throws_at) return 1;
    const uint8_t x = *(uint8_t *)a, y = *(uint8_t *)b; *result = 0x7700000000ull | (uint32_t)(function == 1 ? x - y : function == 2 ? y / 8 - x / 8 : (x > y) - (x < y)); return 0;
}
#define geh_callback guest_compare
extern "C" u64 fgo_lift_memory_read(cpu_t *, u64 at, unsigned bytes) { u64 v = 0; memcpy(&v, (void *)at, bytes); return v; }
extern "C" void fgo_lift_memory_write(cpu_t *, u64 at, unsigned bytes, u64 v) { memcpy((void *)at, &v, bytes); }
typedef void (*adapter)(GT *, cpu_t *);
[[noreturn]] static void portable_file_stop(GT *t, cpu_t *s, const char *what) { snprintf(stop.symbol, sizeof stop.symbol, "C18.%s", IMPORTS[t->cur_imp].name); stop.ret = t->cur_ret; guest_abort(s, what, 0); }
namespace old {
#include "guest_file_text.inc"
#include "guest_handles.inc"
}
namespace rust {
#include "guest_handles_rust.inc"
}
struct Api { const char *name; adapter call[2]; };
#define BOTH(f) {#f, {old::portable_##f, rust::portable_##f}}
static const Api CALLS[] = {BOTH(create_file_a), BOTH(read_file), BOTH(get_overlapped_result), BOTH(get_file_size_ex), BOTH(get_file_size), BOTH(set_file_pointer_ex), BOTH(global_alloc), BOTH(global_free), BOTH(global_size), BOTH(qsort)};
enum { OPEN, READ, RESULT, SIZE_EX, SIZE, SEEK, ALLOC, FREE, BLOCK_SIZE, SORT, KINDS };

static uint64_t rng;
static uint64_t next() { uint64_t z = rng += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }

static const size_t ROOM = 300000, ARGS = 8192; /* what the game reads into; the records, paths and stack before it */
static uint8_t *memory; static std::vector<uint8_t> before;
static uint64_t served[KINDS], failed[KINDS], stopped[KINDS], long_reads, thrown;
/* The same call to both, with the same memory at the same place: the first one's is put aside. */
static Outcome results[2];
static bool both(int kind, const u64 (&a)[4], bool addresses, uint64_t seed) {
    static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); GT thread = {0x1234, 0}; memcpy(before.data(), memory, ARGS + ROOM); memset(results, 0, sizeof results);
    for (int side = 0; side < 2; ++side) {
        if (side) memcpy(memory, before.data(), ARGS + ROOM); now = &results[side]; portable_boot = &boots[side]; memset(&stop, 0, sizeof stop); now->last_error = 0x5555;
        cpu_t *s = cpu; R64(RAX) = 0x5555555555555555ull; R64(RCX) = a[0]; R64(RDX) = a[1]; R64(R8_) = a[2]; R64(R9_) = a[3]; R64(RSP) = (u64)memory;
        if (!setjmp(stop_place)) CALLS[kind].call[side](&thread, cpu);
        s = cpu; results[side].rax = R64(RAX); if (addresses) results[side].rax = !!results[side].rax; results[side].memory = hash(memory, ARGS + ROOM);
        if (results[side].stopped) for (auto &b : boots) { (void)b.file_guard.try_lock(); b.file_guard.unlock(); } /* the old one keeps it when the run ends */
    }
    const Outcome &o = results[0]; ++(o.stopped ? stopped : o.last_error && o.last_error != 0x5555 ? failed : served)[kind];
    if (!memcmp(&results[0], &results[1], sizeof o)) return true;
    const Outcome &r = results[1]; printf("FAIL %s scenario %llu (%llx %llx %llx %llx): rax %llx %llx, error %u %u, memory %d, log %d, events %d, asked %llu %llu, '%s' '%s'\n", CALLS[kind].name, (unsigned long long)seed, (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2], (unsigned long long)a[3],
        (unsigned long long)o.rax, (unsigned long long)r.rax, o.last_error, r.last_error, o.memory == r.memory, o.log == r.log, o.events == r.events, (unsigned long long)o.asked, (unsigned long long)r.asked, o.reason, r.reason);
    return false;
}
static const unsigned SIZES[] = {0, 1, 15, 4096, 65536, 65537, 250000}; enum { FILES = 7 };
static bool scenario(const fs::path &base, uint64_t seed) {
    rng = seed * 7919; bool fine = true; const std::string data = (base / "data").string(), state = (base / "state").string(), cache = (base / "cache").string(), log = (base / "log").string();
    for (auto &b : boots) {
        fgo_boot_files_desc desc = {}; desc.data_root_utf8 = data.c_str(); desc.state_root_utf8 = state.c_str(); desc.cache_root_utf8 = cache.c_str(); desc.log_root_utf8 = log.c_str(); desc.guest_app_root_utf8 = "C:\\Game\\App";
        if (fgo_boot_files_create(&desc, &b.desc.files)) { puts("FAIL set-up"); return false; } b.handles.list = fgo_guest_handles_create(); }
    std::vector<u64> handles; std::unordered_map<u64, unsigned> bytes_of; std::vector<std::pair<u64, u64>> blocks; const u64 args = (u64)memory, room = args + ARGS;
    for (int step = 0; step < 400 && fine; ++step) {
        for (int i = 0; i < 64; ++i) M64(args + 8 * i) = next();
        const u64 record = args + 0x100, text = args + 0x400; const u64 handle = handles.empty() || chance(4) ? (chance(50) ? next() : 0x7e5a00000000ull + below(400)) : handles[below((unsigned)handles.size())];
        const unsigned kind = chance(8) || handles.empty() ? (unsigned)OPEN : chance(45) ? (unsigned)READ : below(KINDS);
        if (kind == OPEN) {
            const unsigned which = below(FILES + 2); std::string name = chance(3) ? std::string(4095 + below(3), 'a') : which < FILES ? "rom/f" + std::to_string(which) : which == FILES ? "rom/none" : "rom"; memcpy((void *)text, name.c_str(), name.size() + 1);
            const bool odd = chance(6); const unsigned what = below(3); M64(args + 0x20) = (next() << 32) | (odd && what == 0 ? 1 + below(2) : 3); M64(args + 0x28) = (next() << 32) | (odd && what == 1 ? 1u << below(27) << 1 : (u32)((next() & 1) << 30 | (next() & 1) << 27 | (next() & 1) << 7));
            const u64 a[4] = {chance(3) ? 0 : text, (next() << 32) | (odd && what == 2 ? 0xc0000000u : 0x80000000u), next(), next()}; fine = both(OPEN, a, false, seed); if (!results[0].stopped && results[0].rax != ~0ull) { handles.push_back(results[0].rax); bytes_of[results[0].rax] = SIZES[which]; }
        } else if (kind == READ) {
            const bool nowhere = chance(3) && bytes_of[handle] >= 4096, positioned = nowhere || chance(60); /* nowhere: there is no memory at the end of all addresses */ M64(args + 0x20) = positioned ? record : 0; const u64 at = nowhere ? below(4000) : chance(4) ? next() : chance(10) ? 65536 * below(4) : below(chance(50) ? 100 : 260000); M32(record + 0x10) = (u32)at; M32(record + 0x14) = (u32)(at >> 32);
            M64(record + 0x18) = chance(20) ? 0 : chance(2) ? 0xbad : 1 + below(1000); const unsigned size = nowhere ? 16 + below(100) : chance(5) ? 0 : chance(20) ? 65536 + below(200000) : below(chance(50) ? 64 : 5000);
            const u64 a[4] = {handle, chance(3) ? 0 : nowhere ? ~0ull - 7 : room + below(64), (next() << 32) | size, chance(20) ? 0 : args + 0x200}; fine = both(READ, a, false, seed); long_reads += results[0].rax == 1 && size > 65536;
        } else if (kind == RESULT) {
            const unsigned what = below(4); M64(record) = what < 2 ? 0 : what == 2 ? 0xc0000011u : 0x103; const u64 a[4] = {handle, chance(5) ? 0 : record, chance(5) ? 0 : args + 0x200, next()}; fine = both(RESULT, a, false, seed);
        } else if (kind == SIZE || kind == SIZE_EX) { const u64 a[4] = {handle, chance(15) ? 0 : args + 0x200, next(), next()}; fine = both(kind, a, false, seed);
        } else if (kind == SEEK) { const u64 a[4] = {handle, chance(10) ? next() : (u64)((int64_t)below(200000) - (chance(50) ? 100000 : 0)), chance(20) ? 0 : args + 0x200, (next() << 32) | below(chance(5) ? 6 : 3)}; fine = both(SEEK, a, false, seed);
        } else if (kind == ALLOC) {
            const u64 bytes = chance(2) ? ~0ull - below(100) : chance(10) ? 0 : below(5000); const bool zero = chance(50); const u64 a[4] = {(next() << 32) | (chance(5) ? 1u << below(16) : zero ? 0x40u : 0u), bytes, next(), next()}; fine = both(ALLOC, a, true, seed);
            /* the addresses: ask each once more */
            if (fine && !results[0].stopped && results[0].rax) { u64 got[2]; for (int side = 0; side < 2; ++side) { static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); GT t = {}; cpu_t *s = cpu; portable_boot = &boots[side]; now = &results[side]; R64(RCX) = 0x40; R64(RDX) = bytes; CALLS[ALLOC].call[side](&t, cpu); got[side] = R64(RAX);
                    if (got[side] & 15) { puts("FAIL not at a multiple of 16"); fine = false; } for (u64 i = 0; i < bytes; ++i) if (((uint8_t *)got[side])[i]) { puts("FAIL not zeroed"); fine = false; break; } memset((void *)got[side], 0x5a, bytes); } blocks.push_back({got[0], got[1]}); }
        } else if (kind == FREE || kind == BLOCK_SIZE) {
            if (blocks.empty() || chance(10)) { const u64 a[4] = {chance(30) ? 0 : args + 64, 0, 0, 0}; fine = both(kind, a, false, seed); continue; }
            const size_t i = below((unsigned)blocks.size()); u64 answers[2][2]; for (int side = 0; side < 2; ++side) for (int again = 0; again < 2; ++again) { static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); GT t = {}; cpu_t *s = cpu; portable_boot = &boots[side]; now = &results[side]; const u64 block = side ? blocks[i].second : blocks[i].first;
                R64(RCX) = block; CALLS[again ? (int)BLOCK_SIZE : (int)kind].call[side](&t, cpu); answers[side][again] = R64(RAX); }
            ++served[kind]; if (memcmp(answers[0], answers[1], 16)) { printf("FAIL %s of a block: %llu %llu, %llu %llu\n", CALLS[kind].name, (unsigned long long)answers[0][0], (unsigned long long)answers[1][0], (unsigned long long)answers[0][1], (unsigned long long)answers[1][1]); fine = false; }
            if (kind == FREE) blocks.erase(blocks.begin() + (long)i);
        } else {
            const unsigned size = chance(3) ? 0 : 1 + below(40), count = chance(5) ? below(3) : below(chance(80) ? 40 : 600); for (unsigned i = 0; i < size * count; ++i) ((uint8_t *)room)[i] = (uint8_t)(next() >> 13); throws_at = chance(5) ? 1 + below(100) : 0;
            const unsigned odd = chance(5) ? 1 + below(3) : 0; const u64 a[4] = {odd == 1 ? 0 : room, odd == 2 ? ~0ull / 7 : count, odd == 2 && size < 8 ? 8u : size, odd == 3 ? 0u : 1 + below(3)}; fine = both(SORT, a, false, seed); thrown += results[0].stopped && results[0].asked; throws_at = 0;
        }
        if (fine && chance(2) && !handles.empty()) { const u64 h = handles[below((unsigned)handles.size())]; bool closed[2]; for (int side = 0; side < 2; ++side) { portable_boot = &boots[side]; closed[side] = side ? rust::portable_file_close(h) : old::portable_file_close(h); } if (closed[0] != closed[1]) { puts("FAIL close"); fine = false; } }
        const u64 number = chance(50) ? next() : 0x7e5a00000000ull + (u64)((int64_t)below(3) - 1) * (chance(50) ? 1 : 0x100000000ll); if (old::portable_file_token(number) != rust::portable_file_token(number)) { puts("FAIL token"); fine = false; }
    }
    for (auto &b : blocks) for (int side = 0; side < 2; ++side) { static cpu_t *cpu = (cpu_t *)calloc(1, sizeof(cpu_t)); GT t = {}; cpu_t *s = cpu; R64(RCX) = side ? b.second : b.first; CALLS[FREE].call[side](&t, cpu); }
    old::portable_files_end(&boots[0]); rust::portable_files_end(&boots[1]); fgo_guest_handles_destroy(boots[0].handles.list);
    for (auto &b : boots) if (fgo_boot_files_destroy(b.desc.files)) { printf("FAIL scenario %llu: a file stays open, version %d\n", (unsigned long long)seed, (int)(&b - boots)); fine = false; }
    return fine;
}
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    const fs::path base = fs::absolute(argv[1]); fs::remove_all(base); for (auto *n : {"data/rom", "state", "cache", "log"}) fs::create_directories(base / n);
    rng = 1; for (int i = 0; i < FILES; ++i) { std::ofstream out(base / "data/rom" / ("f" + std::to_string(i)), std::ios::binary); for (unsigned n = 0; n < SIZES[i]; ++n) out.put((char)(next() >> 9)); }
    memory = (uint8_t *)malloc(ARGS + ROOM); before.resize(ARGS + ROOM); memset(memory, 0, ARGS + ROOM);
    const uint64_t first = strtoull(argv[2], nullptr, 10), count = strtoull(argv[3], nullptr, 10); int bad = 0;
    for (uint64_t seed = first; seed < first + count && bad < 3; ++seed) bad += !scenario(base, seed);
    bool enough = long_reads > count && thrown > count / 8;
    static const int WAYS[KINDS] = {7, 7, 3, 3, 3, 3, 5, 1, 1, 5}; /* 1: served, 2: with an error, 4: the run ends */
    for (int k = 0; k < KINDS; ++k) { printf("%-22s served %6llu  error %6llu  stopped %6llu\n", CALLS[k].name, (unsigned long long)served[k], (unsigned long long)failed[k], (unsigned long long)stopped[k]);
        enough &= (!(WAYS[k] & 1) || served[k] > count) && (!(WAYS[k] & 2) || failed[k] > count / 8) && (!(WAYS[k] & 4) || stopped[k] > count / 8); }
    printf("long reads %llu, exceptions in a sort %llu, scenarios that differ %d\n", (unsigned long long)long_reads, (unsigned long long)thrown, bad); if (!enough) puts("FAIL: a case is hardly tried");
    fs::remove_all(base); return bad || !enough;
}
