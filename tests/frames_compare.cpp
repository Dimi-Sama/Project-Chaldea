/* The pace of the images and the log of their times: guest_frames.inc against the Rust ones (src/runtime-rs/src/guest/frames.rs).
 * Both live the same images; after each the pace must say the same, and in the end the two files must have the same bytes.
 * frames_compare <directory of its own> */
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstring>
#define fgo_pace_ask old_ask
#define fgo_pace_waited old_waited
#define fgo_frames_create old_create
#define fgo_frames_add old_add
#define fgo_frames_flush old_flush
#define fgo_frames_destroy old_destroy
#include "guest_frames.inc"
#undef fgo_pace_ask
#undef fgo_pace_waited
#undef fgo_frames_create
#undef fgo_frames_add
#undef fgo_frames_flush
#undef fgo_frames_destroy
extern "C" {
int64_t fgo_pace_ask(fgo_pace *, int64_t);
void fgo_pace_waited(fgo_pace *, int64_t, int64_t);
fgo_frames *fgo_frames_create(const char *, uint64_t);
void fgo_frames_add(fgo_frames *, const fgo_frame *);
uint32_t fgo_frames_flush(fgo_frames *, uint32_t);
void fgo_frames_destroy(fgo_frames *);
}
namespace fs = std::filesystem;
static uint64_t state, differences, waits, lates, restarts, lines, refused;
static uint64_t any() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state * 0x2545f4914f6cdd1dull >> 5; }
static bool one_in(unsigned n) { return any() % n == 0; }
static std::string bytes(const fs::path &p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static void scenario(uint64_t seed, const fs::path &base) {
    state = seed * 0x9e3779b97f4a7c15ull | 1; for (int n = 0; n < 4; ++n) any();
    auto fault = [&](const char *what) { if (++differences <= 20) printf("scenario %llu: %s\n", (unsigned long long)seed, what); };
    static const double RATES[] = {60, 60, 60, 0, 30, 59.94, 144, 1000, 20}; static const int64_t CLOCKS[] = {10000000, 10000019, 3579545, 1000000000, 1000000};
    fgo_pace a{}; a.hz = RATES[any() % 9]; a.frequency = CLOCKS[any() % 5]; fgo_pace b = a; const int64_t image = (int64_t)((double)a.frequency / (a.hz > 0 ? a.hz : 60));
    const bool no_directory = one_in(12); fs::path at[2]; fgo_frames *log[2];
    for (int i = 0; i < 2; ++i) { at[i] = base / (i ? "rust" : "cxx"); fs::remove_all(at[i]); if (!no_directory) fs::create_directories(at[i]); const std::string s = at[i].generic_string(); log[i] = i ? fgo_frames_create(s.c_str(), (uint64_t)a.frequency) : old_create(s.c_str(), (uint64_t)a.frequency); }
    int64_t now = one_in(4) ? (int64_t)(any() >> 8) : 1 + (int64_t)(any() % 100000); uint32_t pass = (uint32_t)any() % 9000; const int images = one_in(9) ? (int)(any() % 3) : 700;
    for (int n = 0; n < images; ++n) {
        fgo_frame f{}; f.begin = (uint64_t)now; now += (int64_t)(any() % (uint64_t)(image / 4)); f.presented = (uint64_t)now;
        const int64_t x = old_ask(&a, now), y = fgo_pace_ask(&b, now); if (x != y || memcmp(&a, &b, sizeof a)) return fault("pace");
        if (x) { const int64_t before = now; now = x + (int64_t)(any() % 90); old_waited(&a, before, now); fgo_pace_waited(&b, before, now); if (memcmp(&a, &b, sizeof a)) return fault("wait"); }
        f.end = (uint64_t)now; f.pass = pass; pass += one_in(5) ? (uint32_t)any() % 4 : 1; f.scale = one_in(4) ? 1.0f : 0.5f + (float)(any() % 100000) / 200000.0f; f.gpu_busy = one_in(30) ? 655.0f + (float)(any() % 9) - 4 : one_in(9) ? -(float)(any() % 2) : (float)(any() % 30000) / 1000.0f;
        f.gpu_span = one_in(30) ? 9000.0f : (float)(any() % 30000) / 1000.0f; f.drs_reason = (uint32_t)any() % (one_in(9) ? 300 : 14); f.drs_branch = (uint32_t)any() % 5;
        old_add(log[0], &f); fgo_frames_add(log[1], &f);
        now += one_in(20) ? (int64_t)(any() % (uint64_t)(image * 4)) : (int64_t)(any() % (uint64_t)image); if (one_in(300)) now = a.due; /* exactly then */ if (one_in(300)) now = a.due + image;
        if (one_in(150)) { const uint32_t u = old_flush(log[0], 0), v = fgo_frames_flush(log[1], 0); refused += u; if (u != v || bytes(at[0] / "frame-times.tsv") != bytes(at[1] / "frame-times.tsv")) return fault("the file on the way"); }
    }
    if (!one_in(5)) for (int n = 0; n < 2; ++n) if (old_flush(log[0], 1) != fgo_frames_flush(log[1], 1)) fault("the last flush");
    old_destroy(log[0]); fgo_frames_destroy(log[1]); const std::string x = bytes(at[0] / "frame-times.tsv"); if (x != bytes(at[1] / "frame-times.tsv")) fault("the file");
    if (fs::exists(at[0] / "frame-times.tsv") != fs::exists(at[1] / "frame-times.tsv")) fault("only one has a file");
    for (char c : x) lines += c == '\n'; waits += a.waited; lates += a.late; restarts += a.resync;
}
int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 2) return 2;
    const fs::path base = fs::absolute(argv[1]); fs::remove_all(base); fs::create_directories(base);
    for (uint64_t n = 1; n <= 300; ++n) scenario(n, base);
    fs::remove_all(base); printf("%llu waits, %llu late, %llu begun again, %llu lines, %llu not writable\n", (unsigned long long)waits, (unsigned long long)lates, (unsigned long long)restarts, (unsigned long long)lines, (unsigned long long)refused);
    if (waits < 10000 || lates < 1000 || restarts < 100 || lines < 50000 || refused < 5) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", (unsigned long long)differences); return differences != 0;
}
