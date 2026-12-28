/* The reconstructed game systems and their default modes (FGO_NATIVE overrides, see core/native_registry.h). */
#include "core/native_registry.h"
#include "economy/standalone_session.h"

namespace fgo::native {
namespace economy { Subsystem &gp_subsystem(); Subsystem &session_subsystem(); }
Subsystem *probe_subsystem(); /* probe.cpp: FGO_NATIVE_PROBE, nullptr when unset */
Subsystem *promoted_subsystem(); /* promoted.cpp: register-promoted translations, nullptr when none was built */
Subsystem &particle_subsystem(); /* effects/particle_builder.cpp: the particle group instance builder in native C++ */
Subsystem &grid_sample_subsystem(); /* render/grid_sample.cpp: the bilinear grid sample of the object draw setup */
Subsystem &load_watch_subsystem(); /* diagnostics/load_watch.cpp: the start-up loading predicates, probe mode */

void register_subsystems(Registry &registry) {
    /* The GP manager's entry points are served either by the standalone play session (economy/standalone_session.h: no purchase,
       no clock, no session end by time; the default) or by the arcade GP economy reconstructed with the original
       behaviour (FGO_SESSION=arcade). Differential comparison and the translated reference only exist for the arcade
       economy, so gp:compare and gp:translated select it (as does session:translated). */
    const bool standalone = economy::configured_session_model() == economy::SessionModel::Standalone &&
                            Registry::configured("gp", Mode::Native) == Mode::Native &&
                            Registry::configured("session", Mode::Native) == Mode::Native;
    if (standalone) registry.add(economy::session_subsystem(), Mode::Native);
    else registry.add(economy::gp_subsystem(), Mode::Native);
    registry.log("native.session model=%s (FGO_SESSION=standalone|arcade)", standalone ? "standalone" : "arcade");
    /* The register-promoted variant of b4aa40 (measured slower, kept for reference) and the native particle builder bind the
       same entry; the promoted one is registered only when FGO_NATIVE selects it, so it never shadows the other. */
    if (Registry::configured("promoted", Mode::Translated) != Mode::Translated)
        if (Subsystem *promoted = promoted_subsystem()) registry.add(*promoted, Mode::Translated);
    registry.add(particle_subsystem(), Mode::Native); /* 0 mismatches in 3.08 M compared calls (Deck); see the file header */
    /* validated (0 mismatches) but no measured gain: memory-bound, see the file header; FGO_NATIVE=gridsample:native */
    registry.add(grid_sample_subsystem(), Mode::Translated);
    if (Subsystem *probe = probe_subsystem()) registry.add(*probe, Mode::Probe);
    /* Observation only (the translated bodies run); its results are read by the runner's load watch when loading stalls.
       FGO_NATIVE=loadwatch:translated (or all:translated) leaves it out; no setting (all:native included) makes its empty
       bodies serve. */
    if (Registry::configured("loadwatch", Mode::Probe) != Mode::Translated)
        registry.add_fixed(load_watch_subsystem(), Mode::Probe);
}
} // namespace fgo::native
