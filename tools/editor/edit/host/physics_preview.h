#pragma once

// The Physics workspace's preview, which the physics group owns (host/physics_host.h):
// the pose feed and the Physics host read it.

#include "edit/anim_sample.h"
#include "edit/physics_test.h"
#include "edit/session_key.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/node.h>

#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

/// A Test run of its own (the agent's `physics_sim test` is another), for the
/// session and edit generation it was started on. Simulate shows its recording
/// through the same pose and cloths.
struct PhysicsPreview : edit::PhysicsTestRun {
    bool playing = false;
    u64 session = 0;
    u32 generation = ~0u;
    /// The rest with its constraints on, as Nodes shows it; empty when
    /// nothing constrains it.
    edit::NodePose rest;
    /// The session and generation the cloths were built for, by Simulate.
    edit::KeyMark clothFor;
    /// Simulate's soft bodies at the step it shows: each lump's departure, body
    /// after body, as the soft pass over the recording left it. Empty when
    /// none moves there, and outside the recording.
    std::vector<wem::Transform> softDepartures;

    /// Held where it got to: all the workspace switch and Simulate ask of it.
    void Stop() {
        playing = false;
    }
};

} // namespace whiteout::flakes
