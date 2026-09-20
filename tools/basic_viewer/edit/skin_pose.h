#pragma once

// ============================================================================
// Where the pose on screen comes from (EDIT_MODE_SKIN_DESIGN.md §11).
//
// SK2 builds the one piece both workspaces need: posing an actor at a clip and
// a time. Animations had it as two private halves of `EditService` — the steps
// (`PoseAtPlayhead`) and the `globalClockMs` pin — and the Skin workspace's
// pose strip needs exactly the same thing, so it is one function here rather
// than a second copy that drifts (§11.1).
//
// The hand-moved bones, Flex and the saved test poses join it in SK3.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes::edit {

/// What a pose asks for. The clip is already resolved to the actor's sequence,
/// because that mapping is the export map's and neither caller has to redo it.
struct PoseRequest {
    /// The renderer sequence the clip is, or -1 for "leave the actor alone" —
    /// a clip added since the last build has no sequence yet, and the rebuild
    /// that brings it re-poses.
    i32 sequence = -1;
    /// Milliseconds into the clip.
    u32 ms = 0;
    /// The clip is a global loop, whose time IS the global clock: the pin is
    /// the whole pose, and the actor's own sequence stays where it was.
    bool globalLoop = false;
    /// What to do with the actor's global clock. Three answers, not two: a
    /// scrub pins it at the playhead so a moment is one picture however long
    /// the scene has run, a play frees it so the scene's clock drives it, and
    /// a caller that pins it itself every frame leaves it alone here.
    enum class Clock : u8 { Leave, Pin, Free };
    Clock clock = Clock::Leave;
};

/**
 * @brief Pose @p actor as @p request says, at once.
 *
 * The Frames export's recipe (`capture/export_runner.cpp`): a pose, not a
 * simulation. Reset the cursor, set the sequence, restart, jump to the time,
 * and latch it now rather than on the next clock step, so the frame being built
 * is already at the playhead. A scrub to a looping animation's end holds the
 * end while the clock stands still, where the wrap alone would show its first
 * frame.
 */
void PoseActorAt(renderer::model::Actor& actor, const PoseRequest& request);

/// Where the Skin workspace's pose comes from (§11.1). Session state, kept per
/// document: moving to another pose is never journalled and never writes the
/// document, as with the selection.
struct PoseStripState {
    /// Rest is where the workspace opens. At rest every skin matrix of a
    /// `PivotRelative` rig is the identity, so weights change nothing that can
    /// be seen on the surface — the weight view is what shows them.
    bool rest = true;
    /// The clip the Animation pose is at, and how far into it.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    u32 ms = 0;
    /// ▶: the animation runs looped, and nothing edits while it does.
    bool playing = false;
};

} // namespace whiteout::flakes::edit
