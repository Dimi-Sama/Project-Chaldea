/* Native engine reconstruction: registry of native replacements (native_registry.h). */
#include "native_registry.h"

#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <vector>
#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

namespace fgo::native {

namespace {
constexpr std::size_t kRegisterBytes = 0x2000; /* LIFT_REG_BYTES: the register file at the start of cpu_t */
constexpr unsigned kLoggedMismatches = 12;     /* per binding */
thread_local std::uint32_t bypass_rva = 0;     /* compare mode: the next entry of this RVA runs translated */
thread_local unsigned compare_depth = 0;
thread_local unsigned serve_depth = 0;         /* time only the outermost served call (inclusive of nested ones) */

/* A cheap monotonic tick (TSC / virtual counter); converted with a rate measured between attach and report. */
inline std::uint64_t ticks() {
#if defined(__x86_64__) || defined(_M_X64)
    return __rdtsc();
#elif defined(__aarch64__)
    std::uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
#else
    return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}
std::uint64_t now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
std::uint64_t attach_ticks = 0, attach_ns = 0;
} // namespace

struct Registry::Entry {
    const Binding *binding;
    Subsystem *subsystem;
    Mode mode;
    std::uint64_t native_calls, compared_calls, mismatches, inconclusive, foreign_thread_calls;
    std::uint64_t native_ticks, outer_native_calls, compare_native_ticks, compare_translated_ticks, outer_compared_calls;
    std::uint64_t probe_result; /* probe mode: RAX after the last translated run */
};

const char *mode_name(Mode mode) {
    switch (mode) {
    case Mode::Translated: return "translated";
    case Mode::Native: return "native";
    case Mode::Compare: return "compare";
    case Mode::Probe: return "probe";
    }
    return "?";
}

void Registry::attach(const RunnerServices &services) {
    services_ = services;
    attached_ = true;
    attach_ticks = ticks();
    attach_ns = now_ns();
}

Registry &Registry::instance() {
    static Registry registry;
    return registry;
}

void Registry::log(const char *format, ...) const {
    if (!attached_ || !services_.log) return;
    char line[600];
    va_list ap;
    va_start(ap, format);
    std::vsnprintf(line, sizeof line, format, ap);
    va_end(ap);
    services_.log(line);
}

static bool parse_mode(const char *text, std::size_t length, Mode &mode) {
    auto is = [&](const char *word) { return std::strlen(word) == length && !std::strncmp(text, word, length); };
    if (is("native") || is("on")) mode = Mode::Native;
    else if (is("compare")) mode = Mode::Compare;
    else if (is("translated") || is("off")) mode = Mode::Translated;
    else return false;
    return true;
}

/* FGO_NATIVE="<id>:<mode>[,<id>:<mode>...]" or "all:<mode>"; a later item wins. */
static Mode configured_mode(const char *id, Mode fallback) {
    const char *spec = std::getenv("FGO_NATIVE");
    if (!spec) return fallback;
    Mode mode = fallback;
    for (const char *item = spec; *item;) {
        const char *end = std::strchr(item, ',');
        if (!end) end = item + std::strlen(item);
        const char *colon = static_cast<const char *>(std::memchr(item, ':', static_cast<std::size_t>(end - item)));
        if (colon) {
            const std::size_t name_length = static_cast<std::size_t>(colon - item);
            const bool match = (name_length == 3 && !std::strncmp(item, "all", 3)) ||
                               (name_length == std::strlen(id) && !std::strncmp(item, id, name_length));
            Mode parsed;
            if (match && parse_mode(colon + 1, static_cast<std::size_t>(end - colon - 1), parsed)) mode = parsed;
        }
        item = *end ? end + 1 : end;
    }
    return mode;
}

Mode Registry::configured(const char *id, Mode default_mode) { return configured_mode(id, default_mode); }

Mode Registry::add(Subsystem &subsystem, Mode default_mode) { return add_fixed(subsystem, configured_mode(subsystem.id(), default_mode)); }

Mode Registry::add_fixed(Subsystem &subsystem, Mode mode) {
    if (subsystem_count_ < sizeof subsystems_ / sizeof *subsystems_) subsystems_[subsystem_count_++] = {&subsystem, mode};
    std::size_t count = 0;
    const Binding *bindings = subsystem.bindings(count);
    if (entry_count_ + count > entry_capacity_) {
        const std::size_t capacity = (entry_count_ + count) * 2;
        auto *grown = static_cast<Entry *>(std::realloc(entries_, capacity * sizeof(Entry)));
        if (!grown) return Mode::Translated;
        entries_ = grown;
        entry_capacity_ = capacity;
    }
    ++generation_; /* entries may have moved: find()'s cache is stale */
    for (std::size_t i = 0; i < count; ++i) entries_[entry_count_++] = Entry{&bindings[i], &subsystem, mode, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    log("native.subsystem %s mode=%s functions=%zu state_bytes=%zu", subsystem.id(), mode_name(mode), count, subsystem.state_size());
    return mode;
}

std::size_t Registry::bound_rvas(std::uint32_t *out, std::size_t capacity) const {
    std::size_t n = 0;
    for (std::size_t i = 0; i < entry_count_; ++i)
        if (entries_[i].mode != Mode::Translated) {
            if (n < capacity) out[n] = entries_[i].binding->rva;
            ++n;
        }
    return n;
}

Registry::Entry *Registry::find(std::uint32_t rva) const {
    /* the same function is often entered many times in a row (the particle builder thousands of times a frame) */
    thread_local Entry *last = nullptr;
    thread_local const Registry *last_owner = nullptr;
    thread_local std::size_t last_generation = 0;
    if (last && last_owner == this && last_generation == generation_ && last->binding->rva == rva) return last;
    for (std::size_t i = 0; i < entry_count_; ++i)
        if (entries_[i].binding->rva == rva) { last = &entries_[i]; last_owner = this; last_generation = generation_; return last; }
    return nullptr;
}

bool Registry::probe_state(std::uint32_t rva, std::uint64_t &calls, std::uint64_t &last_result) const {
    for (std::size_t i = 0; i < entry_count_; ++i)
        if (entries_[i].binding->rva == rva && entries_[i].mode == Mode::Probe) {
            calls = __atomic_load_n(&entries_[i].native_calls, __ATOMIC_RELAXED);
            last_result = __atomic_load_n(&entries_[i].probe_result, __ATOMIC_RELAXED);
            return true;
        }
    return false;
}

bool Registry::enter(cpu *s, std::uint32_t rva) {
    if (bypass_rva == rva) { bypass_rva = 0; return false; }
    Entry *entry = find(rva);
    if (!entry || entry->mode == Mode::Translated) return false;
    if (!entry->binding->any_thread && services_.on_main_thread && !services_.on_main_thread(s)) {
        if (entry->foreign_thread_calls++ < 4) log("native.thread %s (rva %x) entered off the main thread: translated body runs", entry->binding->name, rva);
        return false;
    }
    if (entry->mode == Mode::Compare) return compare(s, *entry);
    if (entry->mode == Mode::Probe) { /* the translated body, timed inclusively; nested probes of other functions count on their own */
        const std::uint32_t saved = bypass_rva;
        bypass_rva = rva;
        const std::uint64_t t0 = ticks();
        services_.run_translated(s, rva);
        entry->native_ticks += ticks() - t0;
        bypass_rva = saved;
        __atomic_store_n(&entry->probe_result, GuestCall(s).reg64(reg::RAX), __ATOMIC_RELAXED);
        ++entry->native_calls;
        ++entry->outer_native_calls;
        return true;
    }
    GuestCall call(s);
    if (serve_depth++ == 0) {
        /* one outermost call in 16 is timed and counted 16 times: two counter reads cost as much as a small function
           (render/grid_sample.cpp, ~20 ns); native_ns is an estimate, the call counts stay exact */
        if ((entry->outer_native_calls++ & 15) == 0) {
            const std::uint64_t t0 = ticks();
            entry->binding->serve(call);
            entry->native_ticks += (ticks() - t0) * 16;
        } else {
            entry->binding->serve(call);
        }
    } else {
        entry->binding->serve(call);
    }
    --serve_depth;
    ++entry->native_calls;
    return true;
}

void Registry::run_translated_body(cpu *s, std::uint32_t rva) {
    const std::uint32_t saved = bypass_rva;
    bypass_rva = rva;
    services_.run_translated(s, rva);
    bypass_rva = saved;
}

bool Registry::compare(cpu *s, Entry &entry) {
    Subsystem &subsystem = *entry.subsystem;
    subsystem.prepare(s, entry.binding->rva);
    const std::size_t size = subsystem.state_size();
    std::vector<unsigned char> before(size), native_state(size), translated_state(size), registers(kRegisterBytes);
    unsigned char *regs = reinterpret_cast<unsigned char *>(s);
    GuestCall call(s);

    subsystem.capture(before.data());
    std::memcpy(registers.data(), regs, kRegisterBytes);

    /* 1. native, dry run: side effects outside the captured state are recorded, not performed */
    const bool outer = serve_depth++ == 0;
    const std::uint64_t t0 = ticks();
    ++compare_depth;
    subsystem.set_dry_run(true);
    entry.binding->serve(call);
    --compare_depth;
    const std::uint64_t t1 = ticks();
    subsystem.set_dry_run(compare_depth > 0); /* a compare nested in another one's native pass stays dry */
    const bool inconclusive = subsystem.take_inconclusive();
    subsystem.capture(native_state.data());
    const std::uint64_t native_rax = call.reg64(reg::RAX), native_rsp = call.reg64(reg::RSP), native_rip = call.reg64(reg::RIP);

    /* 2. back to the entry state, then the translated body for real */
    subsystem.restore(before.data());
    std::memcpy(regs, registers.data(), kRegisterBytes);
    bypass_rva = entry.binding->rva;
    const std::uint64_t t2 = ticks();
    services_.run_translated(s, entry.binding->rva);
    const std::uint64_t t3 = ticks();
    bypass_rva = 0;
    --serve_depth;
    if (outer) {
        entry.compare_native_ticks += t1 - t0;
        entry.compare_translated_ticks += t3 - t2;
        ++entry.outer_compared_calls;
    }
    if (inconclusive) {
        ++entry.inconclusive;
        return true;
    }
    ++entry.compared_calls;
    subsystem.capture(translated_state.data());
    const std::uint64_t rax = call.reg64(reg::RAX), rsp = call.reg64(reg::RSP), rip = call.reg64(reg::RIP);

    /* 3. compare */
    std::uint64_t mask = 0;
    switch (entry.binding->result) {
    case Result::None: mask = 0; break;
    case Result::Bool: mask = 0xff; break;
    case Result::Int32: mask = 0xffffffffULL; break;
    case Result::Int64: mask = ~0ULL; break;
    }
    const bool result_differs = (native_rax & mask) != (rax & mask);
    const bool frame_differs = native_rsp != rsp || native_rip != rip;
    std::size_t first = size, differing = 0;
    for (std::size_t i = 0; i < size; ++i)
        if (native_state[i] != translated_state[i]) {
            if (first == size) first = i;
            ++differing;
        }
    if (result_differs || frame_differs || differing) {
        if (entry.mismatches++ < kLoggedMismatches) {
            char where[96] = "";
            if (differing) subsystem.describe(first, where, sizeof where);
            log("native.compare MISMATCH %s (rva %x): result native=%llx translated=%llx (mask %llx) rsp %s rip %s; %zu state bytes differ, first at %s native=%02x translated=%02x entry=%02x",
                entry.binding->name, entry.binding->rva, (unsigned long long)(native_rax & mask), (unsigned long long)(rax & mask),
                (unsigned long long)mask, native_rsp == rsp ? "same" : "DIFFERS", native_rip == rip ? "same" : "DIFFERS", differing,
                differing ? where : "-", differing ? native_state[first] : 0, differing ? translated_state[first] : 0, differing ? before[first] : 0);
        }
    }
    return true;
}

void Registry::report(std::FILE *out) const {
    if (out) std::fprintf(out, "subsystem\trva\tname\tmode\tnative_calls\tcompared_calls\tmismatches\tinconclusive\tforeign_thread_calls\touter_native_calls\tnative_ns\touter_compared_calls\tcompare_native_ns\tcompare_translated_ns\n");
    const std::uint64_t tick_span = ticks() - attach_ticks, ns_span = now_ns() - attach_ns;
    const double ns_per_tick = tick_span ? static_cast<double>(ns_span) / static_cast<double>(tick_span) : 0.0;
    for (std::size_t k = 0; k < subsystem_count_; ++k) {
        const SubsystemSlot &slot = subsystems_[k];
        double native_ns = 0, compare_native_ns = 0, compare_translated_ns = 0;
        std::uint64_t native = 0, compared = 0, mismatches = 0, inconclusive = 0, foreign = 0, used = 0;
        for (std::size_t i = 0; i < entry_count_; ++i) {
            const Entry &e = entries_[i];
            if (e.subsystem != slot.subsystem) continue;
            native += e.native_calls;
            compared += e.compared_calls;
            mismatches += e.mismatches;
            inconclusive += e.inconclusive;
            native_ns += e.native_ticks * ns_per_tick;
            compare_native_ns += e.compare_native_ticks * ns_per_tick;
            compare_translated_ns += e.compare_translated_ticks * ns_per_tick;
            foreign += e.foreign_thread_calls;
            used += (e.native_calls || e.compared_calls || e.inconclusive) ? 1 : 0;
            if (out)
                std::fprintf(out, "%s\t%x\t%s\t%s\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%.0f\t%llu\t%.0f\t%.0f\n", slot.subsystem->id(), e.binding->rva,
                             e.binding->name, mode_name(e.mode), (unsigned long long)e.native_calls, (unsigned long long)e.compared_calls,
                             (unsigned long long)e.mismatches, (unsigned long long)e.inconclusive, (unsigned long long)e.foreign_thread_calls,
                             (unsigned long long)e.outer_native_calls, e.native_ticks * ns_per_tick, (unsigned long long)e.outer_compared_calls,
                             e.compare_native_ticks * ns_per_tick, e.compare_translated_ticks * ns_per_tick);
        }
        log("native.summary %s mode=%s functions_used=%llu native_calls=%llu compared_calls=%llu mismatches=%llu inconclusive=%llu foreign_thread_calls=%llu "
            "native_ms=%.3f compare_native_ms=%.3f compare_translated_ms=%.3f",
            slot.subsystem->id(), mode_name(slot.mode), (unsigned long long)used, (unsigned long long)native, (unsigned long long)compared,
            (unsigned long long)mismatches, (unsigned long long)inconclusive, (unsigned long long)foreign, native_ns / 1e6, compare_native_ns / 1e6,
            compare_translated_ns / 1e6);
    }
}

} // namespace fgo::native

/* ---- C interface ---- */
namespace {
fgo_native_runner_services c_services;
bool c_on_main_thread(cpu *s) { return c_services.on_main_thread ? c_services.on_main_thread(s) != 0 : true; }
} // namespace

namespace fgo::native {
void register_subsystems(Registry &registry); /* subsystems.cpp: the list of reconstructed systems */
}

extern "C" std::size_t fgo_native_configure(const fgo_native_runner_services *services) {
    using namespace fgo::native;
    Registry &registry = Registry::instance();
    if (!services || registry.attached()) return registry.bound_rvas(nullptr, 0);
    c_services = *services;
    registry.attach(RunnerServices{c_services.call, c_services.run_translated, c_services.log, c_on_main_thread});
    register_subsystems(registry);
    return registry.bound_rvas(nullptr, 0);
}

extern "C" std::size_t fgo_native_bound_rvas(std::uint32_t *out, std::size_t capacity) {
    return fgo::native::Registry::instance().bound_rvas(out, capacity);
}

extern "C" int fgo_native_enter(cpu *s, std::uint32_t rva) { return fgo::native::Registry::instance().enter(s, rva) ? 1 : 0; }

extern "C" int fgo_native_probe_state(std::uint32_t rva, std::uint64_t *calls, std::uint64_t *last_result) {
    std::uint64_t c = 0, r = 0;
    if (!fgo::native::Registry::instance().probe_state(rva, c, r)) return 0;
    if (calls) *calls = c;
    if (last_result) *last_result = r;
    return 1;
}

extern "C" void fgo_native_report(const char *path) {
    std::FILE *out = path ? std::fopen(path, "w") : nullptr;
    fgo::native::Registry::instance().report(out);
    if (out) std::fclose(out);
}
