/* Native engine reconstruction: the registry of native replacements and its three modes.
 *
 * A Subsystem groups the replaced functions of one reconstructed game system (Binding: original RVA, recovered name,
 * native implementation, declared result width) with the system's observable guest state. Each subsystem runs in one
 * mode, chosen at start-up (FGO_NATIVE, see configure()):
 *
 *   translated  the original translated code runs; the bindings are not entered (the reference behaviour);
 *   native      the native implementation serves every bound function (the reconstruction in use);
 *   compare     differential execution in the running game: at each bound call the native implementation runs first
 *               on the live state with its side effects recorded instead of performed (dry run), its result and state
 *               are captured, the state and registers are put back, then the translated body runs for real and the two
 *               outcomes are compared (state bytes, declared result, stack pointer, return address). The game sees the
 *               translated behaviour; every difference is counted and the first ones are logged with their bytes.
 *
 * A bound function entered from a thread other than the game's main thread runs translated (counted): the subsystems
 * replaced so far are owned by the main thread, and the fallback keeps the original behaviour instead of racing.
 *
 * The runner provides RunnerServices (nested calls of translated functions, the translated body of the function being
 * entered, logging, main-thread test); src/guest/boot/executor/whole_boot.cpp is the only runner so far.
 */
#ifndef FGO_NATIVE_REGISTRY_H
#define FGO_NATIVE_REGISTRY_H

#include "guest_abi.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace fgo::native {

/* Probe (diagnostic, FGO_NATIVE_PROBE=<rva>[,<rva>...], probe.cpp): the translated body runs as in translated mode, entered
   through the registry so that its calls and inclusive time are counted in the report (native_calls / native_ns). */
enum class Mode : std::uint8_t { Translated, Native, Compare, Probe };
const char *mode_name(Mode mode);

struct Binding {
    std::uint32_t rva;            /* entry of the replaced translated function */
    const char *name;             /* recovered name (see the subsystem's header for the evidence and confidence) */
    void (*serve)(GuestCall &);   /* native implementation; reads the arguments, writes the result, calls finish() */
    Result result;
    /* Served on every guest thread, not only the main one: for implementations with exactly the original's sharing
       behaviour (register-promoted translations, promoted.cpp), whose callers run on the game's job workers too. */
    bool any_thread = false;
};

struct RunnerServices {
    /* Call guest code from native code (nested guest call on the current guest thread); target is an absolute guest
       address (image_address(rva) for a function of the image, or a pointer read from a vtable). */
    std::uint64_t (*call)(cpu *s, GuestAddress target, const std::uint64_t *args, unsigned count);
    /* Run the translated body of the function whose entry is being served (compare mode). */
    void (*run_translated)(cpu *s, std::uint32_t rva);
    void (*log)(const char *line);
    bool (*on_main_thread)(cpu *s);
};

class Subsystem {
public:
    virtual ~Subsystem() = default;
    virtual const char *id() const = 0;
    virtual const Binding *bindings(std::size_t &count) const = 0;
    /* Differential comparison: called first at every compared call (with the entry state), for subsystems whose state
       depends on the call's arguments; then the guest bytes this subsystem may change, as one flat capture. */
    virtual void prepare(cpu *, std::uint32_t /*rva*/) {}
    virtual std::size_t state_size() const = 0;
    virtual void capture(unsigned char *out) const = 0;
    virtual void restore(const unsigned char *in) = 0;
    /* Where a capture offset lives (for mismatch reports), e.g. "GpMgr+0x88". */
    virtual void describe(std::size_t offset, char *out, std::size_t out_size) const = 0;
    /* While set, side effects outside the captured state are recorded and not performed. */
    virtual void set_dry_run(bool on) = 0;
    /* After a dry run: true when a recorded side effect fed back into the result (for example a query of something the
       dry run did not do), so the native outcome cannot be compared; reading it clears it. */
    virtual bool take_inconclusive() = 0;
};

class Registry {
public:
    static Registry &instance();

    void attach(const RunnerServices &services);
    bool attached() const { return attached_; }
    const RunnerServices &services() const { return services_; }

    /* Registers a subsystem; FGO_NATIVE may override its default mode ("<id>:native|compare|translated", comma separated,
       or "all:<mode>"). Returns the mode in force. */
    Mode add(Subsystem &subsystem, Mode default_mode);
    /* Registers a subsystem in exactly this mode (FGO_NATIVE does not apply): observers whose bindings must never serve. */
    Mode add_fixed(Subsystem &subsystem, Mode mode);
    /* The mode FGO_NATIVE selects for a subsystem id (what add() would use), without registering anything. */
    static Mode configured(const char *id, Mode default_mode);

    /* Every RVA whose entry the runner must route to enter(); empty for subsystems in translated mode. */
    std::size_t bound_rvas(std::uint32_t *out, std::size_t capacity) const;

    /* Entry of a bound function. true: the call was served (native, or compared with the translated body already run);
       false: run the translated body (translated mode, foreign thread, or the compare mode's own translated run). */
    bool enter(cpu *s, std::uint32_t rva);
    /* From a native implementation being served: run the translated body of the bound function instead (it performs
       the guest `ret` itself), for calls the implementation hands back (for example a divisor the original faults on). */
    void run_translated_body(cpu *s, std::uint32_t rva);

    /* A probe-mode binding's calls and RAX after its last call (diagnostics read it from another thread: relaxed values). */
    bool probe_state(std::uint32_t rva, std::uint64_t &calls, std::uint64_t &last_result) const;

    /* Per-binding counters as TSV, plus one summary line per subsystem through the runner's log. */
    void report(std::FILE *out) const;
    void log(const char *format, ...) const;

private:
    struct Entry;
    Entry *find(std::uint32_t rva) const;
    bool compare(cpu *s, Entry &entry);

    RunnerServices services_{};
    bool attached_ = false;
    Entry *entries_ = nullptr;
    std::size_t entry_count_ = 0, entry_capacity_ = 0, generation_ = 1;
    struct SubsystemSlot { Subsystem *subsystem; Mode mode; };
    SubsystemSlot subsystems_[16] = {};
    std::size_t subsystem_count_ = 0;
};

} // namespace fgo::native

/* C interface for the runner (whole_boot.cpp). */
extern "C" {
struct fgo_native_runner_services {
    std::uint64_t (*call)(struct cpu *s, std::uint64_t target, const std::uint64_t *args, unsigned count);
    void (*run_translated)(struct cpu *s, std::uint32_t rva);
    void (*log)(const char *line);
    int (*on_main_thread)(struct cpu *s);
};
/* Registers the reconstructed subsystems with their configured modes; returns the number of bound RVAs. */
std::size_t fgo_native_configure(const fgo_native_runner_services *services);
std::size_t fgo_native_bound_rvas(std::uint32_t *out, std::size_t capacity);
int fgo_native_enter(struct cpu *s, std::uint32_t rva);
void fgo_native_report(const char *path);
/* 1 and the binding's calls / RAX after its last call when rva is bound in probe mode, else 0 */
int fgo_native_probe_state(std::uint32_t rva, std::uint64_t *calls, std::uint64_t *last_result);
}

#endif
