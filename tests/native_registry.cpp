/* The native registry's modes (src/native/core/native_registry.h) with a toy subsystem and a fake runner: native mode
   serves the call and performs the guest `ret`; compare mode runs native dry, restores, runs the "translated" body and
   counts a difference; translated mode leaves the call alone; a foreign thread falls back to translated. */
#include "../src/native/core/native_registry.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace fgo::native;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); } } while (0)

namespace fgo::native { void register_subsystems(Registry &) {} } /* the game's list is not part of this test */

static std::int32_t toy_state = 0;
static bool translated_adds_two = false, main_thread = true;
static int translated_runs = 0;
static std::vector<std::string> log_lines;

alignas(16) static unsigned char cpu_bytes[0x2000 + 64];
alignas(16) static std::uint64_t guest_stack[16];
static cpu *toy_cpu() { return reinterpret_cast<cpu *>(cpu_bytes); }

static void toy_serve(GuestCall &c) { toy_state += 1; c.return_i32(toy_state); c.finish(); }
static const Binding kToyBindings[] = {{0x1234, "toy::increment", toy_serve, Result::Int32}};

struct ToySubsystem final : Subsystem {
    const char *name;
    explicit ToySubsystem(const char *n) : name(n) {}
    const char *id() const override { return name; }
    const Binding *bindings(std::size_t &count) const override { count = 1; return kToyBindings; }
    std::size_t state_size() const override { return sizeof toy_state; }
    void capture(unsigned char *out) const override { std::memcpy(out, &toy_state, sizeof toy_state); }
    void restore(const unsigned char *in) override { std::memcpy(&toy_state, in, sizeof toy_state); }
    void describe(std::size_t offset, char *out, std::size_t n) const override { std::snprintf(out, n, "toy+%zu", offset); }
    void set_dry_run(bool) override {}
    bool take_inconclusive() override { return false; }
};

/* The "translated body": what the original would do, run by the registry in compare mode. */
static void run_translated(cpu *s, std::uint32_t rva) {
    CHECK(rva == 0x1234);
    ++translated_runs;
    CHECK(!Registry::instance().enter(s, rva)); /* the registry lets the body run once */
    GuestCall c(s);
    toy_state += translated_adds_two ? 2 : 1;
    c.return_i32(toy_state);
    c.finish();
}

static void reset_frame() {
    std::memset(cpu_bytes, 0, sizeof cpu_bytes);
    guest_stack[8] = 0x140001234ULL; /* return address */
    GuestCall c(toy_cpu());
    c.reg64(reg::RSP) = reinterpret_cast<std::uint64_t>(&guest_stack[8]);
}

int main() {
    Registry &r = Registry::instance();
    r.attach(RunnerServices{nullptr, run_translated, [](const char *line) { log_lines.emplace_back(line); },
                            [](cpu *) { return main_thread; }});

    /* compare mode first (the toy binding is found by its RVA; the first added subsystem wins) */
    _putenv("FGO_NATIVE=toy:compare");
    ToySubsystem toy("toy");
    CHECK(r.add(toy, Mode::Native) == Mode::Compare);
    std::uint32_t rvas[4];
    CHECK(r.bound_rvas(rvas, 4) == 1 && rvas[0] == 0x1234);

    reset_frame();
    toy_state = 10;
    CHECK(r.enter(toy_cpu(), 0x1234));
    GuestCall c(toy_cpu());
    CHECK(toy_state == 11 && translated_runs == 1);               /* translated ran once on the real state, native was undone */
    CHECK(static_cast<std::uint32_t>(c.reg64(reg::RAX)) == 11);
    CHECK(c.reg64(reg::RSP) == reinterpret_cast<std::uint64_t>(&guest_stack[9]) && c.reg64(reg::RIP) == 0x140001234ULL);
    std::size_t mismatch_lines = 0;
    for (auto &l : log_lines) mismatch_lines += l.find("MISMATCH") != std::string::npos;
    CHECK(mismatch_lines == 0);

    translated_adds_two = true;                                   /* a reconstruction that disagrees is reported */
    reset_frame();
    CHECK(r.enter(toy_cpu(), 0x1234));
    CHECK(toy_state == 13);
    mismatch_lines = 0;
    for (auto &l : log_lines) mismatch_lines += l.find("MISMATCH") != std::string::npos;
    CHECK(mismatch_lines == 1);

    main_thread = false;                                          /* off the main thread: translated body, untouched */
    reset_frame();
    CHECK(!r.enter(toy_cpu(), 0x1234));
    main_thread = true;

    std::FILE *report = std::tmpfile();
    r.report(report);
    std::rewind(report);
    char text[512] = {};
    std::fread(text, 1, sizeof text - 1, report);
    std::fclose(report);
    if (!std::strstr(text, "toy\t1234\ttoy::increment\tcompare\t0\t2\t1\t0\t1\t")) std::printf("report:\n%s\n", text);
    CHECK(std::strstr(text, "toy\t1234\ttoy::increment\tcompare\t0\t2\t1\t0\t1\t") != nullptr);

    /* mode parsing: native and translated, "all:" and later items winning */
    _putenv("FGO_NATIVE=all:translated,toy2:native");
    ToySubsystem toy2("toy2"), toy3("toy3");
    CHECK(r.add(toy2, Mode::Compare) == Mode::Native);
    CHECK(r.add(toy3, Mode::Native) == Mode::Translated);
    _putenv("FGO_NATIVE=");

    std::printf("native_registry: %s (%d failure(s))\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
