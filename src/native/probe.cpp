/* Native engine reconstruction, diagnostics: FGO_NATIVE_PROBE=<rva>[,<rva>...] (hex image RVAs, at most 64) enters those
   translated functions through the registry in probe mode (core/native_registry.h, Mode::Probe): the translated body runs
   unchanged and native-report.tsv gets each function's call count (native_calls) and inclusive time (native_ns). For
   choosing reconstruction targets by measured cost; nothing of the guest's behaviour changes. */
#include "core/native_registry.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fgo::native {
namespace {
constexpr std::size_t kMaxProbes = 64;
Binding probes[kMaxProbes];
char names[kMaxProbes][24];
std::size_t probe_count = 0;
void unused_serve(GuestCall &) {}

class ProbeSubsystem final : public Subsystem {
public:
    const char *id() const override { return "probe"; }
    const Binding *bindings(std::size_t &count) const override { count = probe_count; return probes; }
    std::size_t state_size() const override { return 0; }
    void capture(unsigned char *) const override {}
    void restore(const unsigned char *) override {}
    void describe(std::size_t, char *out, std::size_t size) const override { if (size) out[0] = 0; }
    void set_dry_run(bool) override {}
    bool take_inconclusive() override { return false; }
};
} // namespace

Subsystem *probe_subsystem() {
    static ProbeSubsystem subsystem;
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char *spec = std::getenv("FGO_NATIVE_PROBE"))
            for (const char *p = spec; *p && probe_count < kMaxProbes;) {
                char *end = nullptr;
                const unsigned long rva = std::strtoul(p, &end, 16);
                if (end == p) break;
                if (rva) {
                    std::snprintf(names[probe_count], sizeof names[probe_count], "probe_%lx", rva);
                    probes[probe_count] = Binding{static_cast<std::uint32_t>(rva), names[probe_count], unused_serve, Result::None};
                    ++probe_count;
                }
                p = *end == ',' ? end + 1 : end;
            }
    }
    return probe_count ? &subsystem : nullptr;
}
} // namespace fgo::native
