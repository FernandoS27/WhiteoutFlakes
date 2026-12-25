#pragma once

// The Physics workspace's side of EditService (physics_host.cpp): the preview, which
// it owns -- the pose feed reads it, and the workspace switch stops it
// (host/physics_preview.h) -- and Simulate's recorder and the bake. The Test's
// report and the line about the game are each session's own.

#include "edit/anim_sample.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/host/physics_preview.h"
#include "edit/physics_simulate.h"
#include "edit/session_key.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/switches.h>

#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

struct PhysicsHost {
    PhysicsPreview preview;
    /// Simulate's recording, and what it was last asked for at.
    edit::SimulateRecorder recorder;
    u64 simulateSession = 0;
    u32 simulateRevision = ~0u;
    u32 simulateClip = ~0u;
    std::vector<wem::BodySwitch> simulateSwitches;
    edit::BakeWorker baker;
    EditService::BakeStatus lastBake;
};

} // namespace whiteout::flakes
