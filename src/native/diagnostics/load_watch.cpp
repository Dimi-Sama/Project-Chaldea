/* Native engine reconstruction, diagnostics: the loading predicates of the start-up data task (TaskDataInit, vtable
   0x19a6798, update 0x9cf000), entered through the registry in probe mode (core/native_registry.h, Mode::Probe): the
   translated body runs unchanged; the registry keeps each function's call count and its result (AL) of the last call, which
   the runner's load watch (src/guest/boot/executor/load_watch.inc) prints when a loading state stops advancing. Default
   on in PORTABLE; FGO_NATIVE=loadwatch:translated turns it off. The runner moves these entries back to the plain path once
   the data task has finished (they are start-up functions; see load_watch.inc), so a running game pays nothing for them.

   What each function answers (decompiled, reverse/fgoac/recomp/portable/decomp and recomp/stall/decomp):
     state 1   0xd3e850 font set loaded (FNT_24, FNT_CMN)            0x2699f0 still busy (non-zero: wait)
     state 3   0x27c130 done
     state 5   0x17b620 sprite / aet set loaded (CMN_ALL ... RANK_CMN)
     state 9   0x9d05e0 master data: all 32 parse jobs finished and the derived tables built (1 = done)
               0xb1d950 DBG set loaded; 0xd34130 sound archive still loading (1 = busy, called per archive);
               0xc0f800 renderer ready; 0xa0d8b0 / 0xa0ee50 ready check / its retry; 0x27c0c0 mode flag;
               0xb59ef0 EFF_COMMON loaded; 0xb5a040 effect manager ready; 0x6da130 final ready check
     inside 9d05e0: 32 "parse mst ..." jobs, each a busy predicate (1 = a job of that table still runs) */
#include "../core/native_registry.h"

namespace fgo::native {
namespace {
void unused_serve(GuestCall &) {}
#define LW(rva, name) Binding{rva, name, unused_serve, Result::Bool}
const Binding kBindings[] = {
    LW(0xd3e850, "font_set_loaded"), LW(0x2699f0, "state1_busy"), LW(0x27c130, "state3_done"), LW(0x17b620, "sprite_set_loaded"),
    LW(0x9d05e0, "master_data_done"), LW(0xb1d950, "dbg_set_loaded"), LW(0xd34130, "sound_archive_loading"),
    LW(0xc0f800, "renderer_ready"), LW(0xa0d8b0, "ready_a0d8b0"), LW(0xb59ef0, "eff_common_loaded"),
    LW(0xb5a040, "effect_manager_ready"), LW(0x6da130, "final_ready_6da130"),
    /* the 32 master-data parse jobs, in 9cffe0's bit order (bit 0 first) */
    LW(0xfa6030, "mst_busy_00"), LW(0x9bf670, "mst_busy_01"), LW(0xd6a970, "mst_busy_02"), LW(0xfa4670, "mst_busy_03"),
    LW(0x1020440, "mst_busy_04"), LW(0x100c0b0, "mst_busy_05"), LW(0x9bf530, "mst_busy_06"), LW(0xfef880, "mst_busy_07"),
    LW(0x9bf690, "mst_busy_08"), LW(0x9bf610, "mst_busy_09"), LW(0xfe2ab0, "mst_busy_10"), LW(0xfe0d20, "mst_busy_11"),
    LW(0xfe8060, "mst_busy_12"), LW(0xff2130, "mst_busy_13"), LW(0xfeacf0, "mst_busy_14"), LW(0xfad780, "mst_busy_15"),
    LW(0xfd7530, "mst_busy_16"), LW(0xfaf1f0, "mst_busy_17"), LW(0x9bf590, "mst_busy_18"), LW(0x9bf510, "mst_busy_19"),
    LW(0x9bf550, "mst_busy_20"), LW(0x9bf6d0, "mst_busy_21"), LW(0x9bf650, "mst_busy_22"), LW(0x9bf5f0, "mst_busy_23"),
    LW(0x9bf4b0, "mst_busy_24"), LW(0x9bf5b0, "mst_busy_25"), LW(0x9bf6b0, "mst_busy_26"), LW(0x9bf630, "mst_busy_27"),
    LW(0x9bf4f0, "mst_busy_28"), LW(0x9bf5d0, "mst_busy_29"), LW(0x9bf570, "mst_busy_30"), LW(0x9bf4d0, "mst_busy_31"),
};
#undef LW
constexpr std::size_t kCount = sizeof kBindings / sizeof *kBindings;

class LoadWatchSubsystem final : public Subsystem {
public:
    const char *id() const override { return "loadwatch"; }
    const Binding *bindings(std::size_t &count) const override { count = kCount; return kBindings; }
    std::size_t state_size() const override { return 0; }
    void capture(unsigned char *) const override {}
    void restore(const unsigned char *) override {}
    void describe(std::size_t, char *out, std::size_t size) const override { if (size) out[0] = 0; }
    void set_dry_run(bool) override {}
    bool take_inconclusive() override { return false; }
};
} // namespace

Subsystem &load_watch_subsystem() { static LoadWatchSubsystem subsystem; return subsystem; }
} // namespace fgo::native

extern "C" std::size_t fgo_load_watch_bindings(const std::uint32_t **rvas, const char *const **names) {
    static std::uint32_t list[fgo::native::kCount];
    static const char *name_list[fgo::native::kCount];
    for (std::size_t i = 0; i < fgo::native::kCount; ++i) { list[i] = fgo::native::kBindings[i].rva; name_list[i] = fgo::native::kBindings[i].name; }
    if (rvas) *rvas = list;
    if (names) *names = name_list;
    return fgo::native::kCount;
}
