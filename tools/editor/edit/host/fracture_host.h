#pragma once

// The Fracture's side of EditService (fracture_host.cpp): its draft's recording
// and Create's bake.

#include "edit/physics_simulate.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct FractureHost {
    /// The Fracture's: a recording of its draft, never of the document; and
    /// the session it was last asked for.
    edit::SimulateRecorder fractureRecorder;
    u64 fractureRecordedSession = 0;
    /// Create's bake, run on the draft before it is committed (§11.4).
    edit::BakeWorker fractureBaker;
};

} // namespace whiteout::flakes
