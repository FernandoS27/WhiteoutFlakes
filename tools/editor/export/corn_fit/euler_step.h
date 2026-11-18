#pragma once

// Records StarCraft II steps by Euler, set for its step (D§9.1, H6).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// The factor a launch under StarCraft II's drag floor (`kDragFloor`, on the
/// GPU's closed form) is sped up by to pay back the travel the floor takes
/// from @p drag over @p life: matched at the middle of that life's error.
f64 FloorLaunch(f64 drag, f64 life);

/// Why StarCraft II steps @p p by Euler on the CPU, as `CanUseGpuMotion`
/// decides at load (sc2_emitter_desc.h); empty when it takes the closed form.
std::string EulerCause(const m3::ParticleEmitter& p);

/// @p spec set for StarCraft II's Euler step where it takes it (D§9.1, H6):
/// a launch the drag floor sped up slowed back (the step has no floor), and
/// the drag and gravity set for the step, between 1/60 and 1/10 s, that
/// makes the errors at 60 and 30 Hz equal (its velocity exact at that
/// step's ends), the step a game at 60 frames a second alternates between.
LayerFit::Euler MeetEuler(cross::Sc2ParticleSpec& spec);

} // namespace whiteout::flakes::corn_fit
