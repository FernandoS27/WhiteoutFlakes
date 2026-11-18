#pragma once

// A quad off the camera's axes as a StarCraft II instance type (D§10.4).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// A quad off the camera's axes (D§10.4) as StarCraft II's instance type.
/// - An axial quad (axis, spheroid, capsule) whose Axis0 is along the
///   velocity is a Tail: centred, stretched on the velocity,
///   `key·T·max(1, |v|)` long, or `key·T` with a fixed tail. The source's is
///   `|Axis0|`, plus a size at each end for the spheroid's and the capsule's
///   caps.
/// - A plane on constant axes is fixed in the world: FaceWorldDir on its
///   normal (Axis1), turned about it onto the source's width axis.
/// What has no type yet faces the camera, with a ledger line naming how its
/// axes read.
/// @p frame: the effect's in the model (`FitOptions::frame`), which an axis
/// read at rest turns by into the world; @p framed is set when one does.
void Orient(const corn_read::Renderer& r, const corn_dag::LayerReading& reading,
            cross::Sc2ParticleSpec& spec, const std::function<void(std::string)>& ledger,
            const std::array<std::array<f64, 3>, 3>& frame, bool& framed);

} // namespace whiteout::flakes::corn_fit
