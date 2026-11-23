#pragma once

// A quad standing on one end (a beam) as StarCraft II's Pinned quad (D§10.4).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// What reading a layer as a beam (`MotionReading::beam`) costs it: how far
/// its far end is off its law, and how far the end it stands on drifts.
void SayBeam(const corn_dag::MotionReading& motion,
             const std::function<void(std::string)>& ledger);

/// @p r's quad as a Pinned one, where the layer was read as a beam on its
/// axis: drawn from where its particle is born to where it is, as wide at
/// both ends, the texture the source's way up. False when it is no beam.
bool PinBeam(const corn_read::Renderer& r, const corn_dag::LayerReading& reading,
             cross::Sc2ParticleSpec& spec, const std::function<void(std::string)>& ledger);

} // namespace whiteout::flakes::corn_fit
