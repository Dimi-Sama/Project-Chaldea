/* What the log says of the game's sound cues while it closes: guest_closing.inc against the Rust version
 * (src/runtime-rs/src/guest/closing.rs), on made-up cues of which some pieces cannot be read.
 *
 * closing_compare <rounds> */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#define fgo_closing_create old_create
#define fgo_closing_destroy old_destroy
#define fgo_closing_of_lock old_of_lock
#define fgo_closing_of_thread old_of_thread
#define fgo_closing_tell old_tell
#include "guest_closing.inc"
#undef fgo_closing_create
#undef fgo_closing_destroy
#undef fgo_closing_of_lock
#undef fgo_closing_of_thread
#undef fgo_closing_tell
extern "C" {
fgo_closing *fgo_closing_create(const fgo_closing_host *);
void fgo_closing_destroy(fgo_closing *);
uint32_t fgo_closing_of_lock(const fgo_closing *, uint64_t, fgo_closing_cue *);
uint32_t fgo_closing_of_thread(const fgo_closing *, uint64_t, fgo_closing_cue *);
void fgo_closing_tell(fgo_closing *, const fgo_closing_cue *, uint32_t, int32_t, uint64_t);
}
typedef unsigned long long u64;
static uint64_t state = 1; static u64 calls, differences, locks, threads, lines, unreadable, known;
static uint32_t below(uint32_t n) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return (uint32_t)((state * 0x2545f4914f6cdd1dull >> 7) % n); }
static bool one_in(uint32_t n) { return !below(n); }
/* the game's memory: what is not there cannot be read */
static std::map<uint64_t, std::string> memory; static std::string notes;
template <class T> static void put(uint64_t at, T value) { memory[at] = std::string((const char *)&value, sizeof value); }
static const uint64_t IMAGE = 0x140000000ull;
static const fgo_closing_host HOST = {[](const char *t) { notes += t; notes += '\n'; ++lines; unreadable += strstr(t, "readable=0 result") != nullptr; known += strstr(t, "target_known=1") != nullptr; },
    [](uint64_t at, void *to, uint32_t bytes) -> uint32_t { char t[64]; snprintf(t, sizeof t, "read %llx %u\n", (u64)at, bytes); notes += t; auto p = memory.find(at); if (p == memory.end() || p->second.size() != bytes) return 0; memcpy(to, p->second.data(), bytes); return 1; },
    [](uint64_t handle, fgo_closing_thread *out) -> uint32_t { if (handle % 3 == 0) return 0; *out = {(int32_t)(handle % 90), (int32_t)(handle % 2), (uint32_t)handle * 77, (uint32_t)(handle / 2 % 2), (uint32_t)(handle / 4 % 2), (uint32_t)(handle / 8 % 2)}; return 1; }, IMAGE};
static bool round_of(u64 n) {
    state = n * 0x9e3779b97f4a7c15ull | 1; for (int i = 0; i < 4; ++i) below(2); memory.clear();
    const uint64_t engine = one_in(20) ? 0 : one_in(20) ? UINT64_MAX - 0x3412 + below(5) : one_in(40) ? UINT64_MAX - below(0x7000) : 0x20000000ull + below(1000) * 16; if (!one_in(25)) put<uint64_t>(IMAGE + 0x1f0ae70, engine);
    const auto fill = [&](uint32_t i) { const uint64_t cue = engine + 0x1310 + i * 0x108ull, thread = one_in(6) ? 0 : 0x5000 + 16ull * below(60); for (uint64_t at : {cue, cue + 4, cue + 0xf8}) if (one_in(40)) memory.erase(at); else put<uint32_t>(at, below(5)); if (one_in(40)) memory.erase(cue + 8); else put<uint64_t>(cue + 8, thread); struct { uint64_t handle, id; } t = {below(40), below(9)}; if (thread && !one_in(10)) put(thread, t); };
    if (engine < 1ull << 40) for (uint32_t i = 0; i < 32; ++i) fill(i);
    fgo_closing *c[2] = {old_create(&HOST), fgo_closing_create(&HOST)}; bool good = true;
    for (uint32_t k = 0; k < 60 && good; ++k) { if (engine < 1ull << 40 && one_in(4)) fill(below(32));
        const bool lock = one_in(2); const uint64_t object = one_in(6) ? engine + below(0x3800) : engine + 0x1320 + below(34) * 0x108ull, handle = below(45); const uint32_t phase = below(one_in(9) ? 7 : 5); const int32_t result = (int32_t)below(5) - 1; const uint64_t given = one_in(2) ? 0 : below(45); const bool forged = one_in(12); const uint32_t index = below(36); std::string out[2];
        for (int i = 0; i < 2; ++i) { notes.clear(); fgo_closing_cue cue; memset((void *)&cue, 0, sizeof cue); uint32_t is = lock ? (i ? fgo_closing_of_lock : old_of_lock)(c[i], object, &cue) : (i ? fgo_closing_of_thread : old_of_thread)(c[i], handle, &cue); (lock ? locks : threads) += is; char t[80]; snprintf(t, sizeof t, "%u %llx %u\n", is, (u64)cue.address, cue.index); notes += t; if (forged) { cue = {engine + 0x1310 + index * 0x108ull, index}; is = 1; } if (is) (i ? fgo_closing_tell : old_tell)(c[i], &cue, phase, result, given); out[i] = notes; }
        ++calls; if (out[0] != out[1]) { good = false; ++differences; printf("round %llu, call %u\n--- C++\n%s--- Rust\n%s", n, k, out[0].c_str(), out[1].c_str()); } }
    old_destroy(c[0]); fgo_closing_destroy(c[1]); return good;
}
int main(int argc, char **argv) {
    u64 rounds = argc > 1 ? strtoull(argv[1], nullptr, 0) : 0; if (!rounds) rounds = 6000; for (u64 n = 1; n <= rounds && differences < 3; ++n) round_of(n);
    fgo_closing_cue cue = {}; fgo_closing_destroy(nullptr); fgo_closing_tell(nullptr, &cue, 0, 0, 0); if (fgo_closing_create(nullptr) || fgo_closing_of_lock(nullptr, 1, &cue) || fgo_closing_of_thread(nullptr, 1, &cue)) { puts("a null"); ++differences; }
    printf("%llu calls, %llu locks, %llu threads, %llu lines: %llu cues not readable, %llu threads known\n", calls, locks, threads, lines, unreadable, known);
    if (rounds >= 1000 && !differences && (locks < 1000 || threads < 1000 || unreadable < 100 || known < 1000)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
