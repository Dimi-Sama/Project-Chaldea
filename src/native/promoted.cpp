/* Native engine reconstruction: register-promoted translations of measured hot functions.
 *
 * scripts/recomp/promote_regs.py writes, into the private generated directory (<generated>/promoted/promoted.c, never in
 * Git), a variant fp_<rva> of selected translated functions: the same translated statements in the same order, with the
 * guest registers the function uses held in locals between the points where the CPU structure is handed on (calls,
 * returns, exception landings). The build links it when present (FGO_HAVE_PROMOTED). This subsystem binds the entries
 * of those closures in the registry:
 *
 *   translated (default)  the original translation runs (FGO_NATIVE=promoted:translated, the rollback)
 *   native                the promoted variant serves the call (FGO_NATIVE=promoted:native)
 *   compare               differential: the promoted variant runs on the live state, its results are captured and undone,
 *                         the original runs, and the call's output records plus the general and vector registers are
 *                         compared (FGO_NATIVE=promoted:compare)
 *
 * Bound entries (each with the evidence of what it is, from the decompilation and the measured cost):
 *
 *   b4aa40  particle group instance builder. Reached from the mesh draw loop b66ce0 -> b66b60 for materials with flags
 *           0x440 (the batched particle path; others go per item to b4bf50). Per particle (0x90-byte state records at
 *           group+0x290): texture-sheet cell animation (b56460 twice), colour from packed bytes x 1/255 (b55130),
 *           velocity / acceleration / drag integration over the particle's age, emitter rotation by quaternion, the
 *           emitter-to-world 3x4 transform, and one 0xd0-byte instance record per particle in the output buffer
 *           *(param_1 + 0x70). Up to min(R8d, *(int *)(group + 0x204)) particles per call. Measured on the Steam Deck
 *           (Fuyuki battle, FGO_NATIVE_PROBE): 0.86 M main-thread calls per session at 22.7 us, about 2.5 ms of the
 *           main thread's ~18 ms per rendered frame, and 2.6 M calls on the game's job worker threads.
 *
 * The variants are served on every thread (Binding::any_thread): the job workers run the same particle jobs, and a
 * promoted variant shares guest memory exactly as the original does.
 */
#include "core/native_registry.h"

#include <cstring>
#include <vector>

#ifdef FGO_GAME_MODULE
#include "game_module.h"
#elif defined(FGO_HAVE_PROMOTED)
extern "C" {
struct fgo_promoted_entry { unsigned rva; void (*fn)(cpu *); };
extern const fgo_promoted_entry fgo_promoted_table[];
extern const unsigned fgo_promoted_count;
}
#endif

namespace fgo::native {
namespace {
using Fn = void (*)(cpu *);

#ifdef FGO_HAVE_PROMOTED
Fn find_promoted(std::uint32_t rva) {
#ifdef FGO_GAME_MODULE
    const fgo_game_module *game = fgo_game_module_loaded();
    for (unsigned i = 0; game && i < game->promoted_count; ++i)
        if (game->promoted[i].rva == rva) return game->promoted[i].f;
#else
    for (unsigned i = 0; i < fgo_promoted_count; ++i)
        if (fgo_promoted_table[i].rva == rva) return fgo_promoted_table[i].fn;
#endif
    return nullptr;
}
Fn particle_builder = nullptr;
/* The variant performs the guest `ret` itself, as the translated body does: no finish(). */
void serve_particle_builder(GuestCall &call) { particle_builder(call.state()); }
#endif

/* The bound entries; filled at registration from the generated table (an entry whose variant was not generated is not
   bound). */
Binding bindings_[4];
std::size_t binding_count_ = 0;

constexpr std::uint32_t kParticleBuilder = 0xb4aa40;
constexpr std::size_t kGprBytes = 0x200, kVecOffset = 0x1200, kVecBytes = 0x200; /* RAX..R15 area, XMM0..15 (32-byte YMM slots) */
constexpr std::size_t kParticleRecord = 0xd0;

class PromotedSubsystem final : public Subsystem {
public:
    const char *id() const override { return "promoted"; }
    const Binding *bindings(std::size_t &count) const override { count = binding_count_; return bindings_; }

    /* compare: the output records of this call and the register file */
    void prepare(cpu *s, std::uint32_t rva) override {
        state_ = s;
        out_ = 0;
        out_bytes_ = 0;
        if (rva != kParticleBuilder) return;
        GuestCall call(s);
        const GuestAddress group_ref = call.arg(0);
        if (!group_ref) return;
        const GuestAddress group = *guest_ptr<GuestAddress>(group_ref);
        const GuestAddress out = *guest_ptr<GuestAddress>(group_ref + 0x70);
        if (!group || !out) return;
        std::int32_t n = call.arg_i32(2);
        const std::int32_t cap = *guest_ptr<std::int32_t>(group + 0x204);
        if (cap < n) n = cap;
        if (n <= 0) return;
        out_ = out;
        out_bytes_ = static_cast<std::size_t>(n) * kParticleRecord;
    }
    std::size_t state_size() const override { return kGprBytes + kVecBytes + out_bytes_; }
    void capture(unsigned char *o) const override {
        const unsigned char *r = reinterpret_cast<const unsigned char *>(state_);
        std::memcpy(o, r, kGprBytes);
        std::memcpy(o + kGprBytes, r + kVecOffset, kVecBytes);
        if (out_bytes_) std::memcpy(o + kGprBytes + kVecBytes, guest_ptr<unsigned char>(out_), out_bytes_);
    }
    void restore(const unsigned char *in) override {
        unsigned char *r = reinterpret_cast<unsigned char *>(state_);
        std::memcpy(r, in, kGprBytes);
        std::memcpy(r + kVecOffset, in + kGprBytes, kVecBytes);
        if (out_bytes_) std::memcpy(guest_ptr<unsigned char>(out_), in + kGprBytes + kVecBytes, out_bytes_);
    }
    void describe(std::size_t offset, char *text, std::size_t size) const override {
        if (offset < kGprBytes) std::snprintf(text, size, "register file +0x%zx", offset);
        else if (offset < kGprBytes + kVecBytes) std::snprintf(text, size, "vector register file +0x%zx", kVecOffset + offset - kGprBytes);
        else {
            const std::size_t at = offset - kGprBytes - kVecBytes;
            std::snprintf(text, size, "particle record %zu +0x%zx", at / kParticleRecord, at % kParticleRecord);
        }
    }
    /* The variant performs exactly the original's memory effects; the ones outside the captured state are the guest
       stack below RSP (scratch of this call), so a dry run needs nothing recorded. */
    void set_dry_run(bool) override {}
    bool take_inconclusive() override { return false; }

private:
    /* per thread: the job workers compare their own calls at the same time as the main thread */
    static thread_local cpu *state_;
    static thread_local GuestAddress out_;
    static thread_local std::size_t out_bytes_;
};
thread_local cpu *PromotedSubsystem::state_ = nullptr;
thread_local GuestAddress PromotedSubsystem::out_ = 0;
thread_local std::size_t PromotedSubsystem::out_bytes_ = 0;
} // namespace

Subsystem *promoted_subsystem() {
#ifdef FGO_HAVE_PROMOTED
    static PromotedSubsystem subsystem;
    static bool made = false;
    if (!made) {
        made = true;
        if ((particle_builder = find_promoted(kParticleBuilder)))
            bindings_[binding_count_++] = Binding{kParticleBuilder, "particle group instance builder (register-promoted translation)",
                                                  serve_particle_builder, Result::None, true};
    }
    return binding_count_ ? &subsystem : nullptr;
#else
    return nullptr;
#endif
}
} // namespace fgo::native
