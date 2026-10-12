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
// SK3 adds the bones moved by hand (§11.2) and the Flex motions (§11.3). Both
// are session state: moving a bone to look at a weight is not an edit of the
// document. It is undone all the same, as a selection is (`TestPoseState`):
// a bone turned by mistake goes back with Undo. Only SAVING a pose writes the
// document, and that is a `SkinSetupEdit` (§11.5).
//
// The motion itself is in `skin_motion.h`, which knows nothing of an actor: the
// host sampler has to reach it, and every test that samples a pose would
// otherwise compile the renderer to get at a quaternion.
// ============================================================================

#include "edit/skin_motion.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes::edit {

/**
 * @brief @p node's place in @p actor's hierarchy, or -1 when it has none.
 *
 * A renderer hierarchy index is a node's place in the bones-then-helpers
 * order, which is NOT its `objectId`; the adapter holds the way across
 * (`reference_renderer_node_is_not_objectid`). Every writer of
 * `Actor::hostOverrides` has to make the same crossing, so it is made once.
 *
 * @p nodeObjectId is the last build's map, `DocumentState::nodeObjectId`. A
 * caller whose numbering has moved since that build passes nothing and gets
 * -1, which is the truth until the rebuild lands.
 */
i32 RendererNodeOf(const renderer::model::Actor& actor, std::span<const u32> nodeObjectId,
                   u32 node);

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
/// document: moving to another pose never writes the document, as with the
/// selection.
struct PoseStripState {
    /// Test Pose: on, the model stands in the pose below; off, at rest, with
    /// nothing below shown or running. Off is where the workspace opens, and
    /// every field below is then at its rest (`SetTestPose`).
    bool testing = false;
    /// The pose Test Pose was turned off on, for the next time it is turned
    /// on: its base, and the bones moved by hand.
    bool parkedRest = true;
    std::vector<NodeDelta> parked;
    /// The base: the rest pose, or an animation at a time. At rest every skin
    /// matrix of a `PivotRelative` rig is the identity, so weights change
    /// nothing that can be seen on the surface — the weight view is what
    /// shows them.
    bool rest = true;
    /// The clip the Animation pose is at, and how far into it.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    u32 ms = 0;
    /// ▶: the animation runs looped, and nothing edits while it does.
    bool playing = false;
    /// The bones moved by hand, on top of the base above (§11.2). Any entry
    /// makes this a test pose.
    std::vector<NodeDelta> deltas;
    /// Flex's motion (§11.3), which writes its own bones' deltas each frame.
    FlexState flex;
    /// The bones Flex has written, each with the delta it carried before
    /// (identity for none): turning Flex off puts exactly those back, and a
    /// hand move on any other bone is left alone (§11.3).
    std::vector<NodeDelta> flexHeld;
    /// The stress test, which is Flex over one bone at a time (§11.3).
    StressState stress;

    /// Whether the base pose alone is the identity everywhere: Rest, with
    /// nothing moved by hand. What lets the workspace skip the sampler.
    bool AtRest() const {
        return rest && deltas.empty();
    }
};

/// What an undo step holds of the test pose, beside the selection
/// (`SelectionState`): whether Test Pose is on, its base, and the bones moved
/// by hand. Not the animation's time, which a scrub and a play move every
/// frame, nor what Flex and a stress run write, which is theirs to take back.
struct TestPoseState {
    bool on = false;
    bool rest = true;
    std::vector<NodeDelta> hand;
};
bool operator==(const TestPoseState& a, const TestPoseState& b);

/// The bones moved by hand: `deltas` without what Flex or a stress run has
/// written over them.
std::vector<NodeDelta> HandDeltas(const PoseStripState& strip);
/// @p strip's pose as a step holds it, and a step's put back.
TestPoseState TestPoseOf(const PoseStripState& strip);
void SetTestPose(PoseStripState& strip, const TestPoseState& state);
/// Test Pose on or off. Off puts the model at rest and keeps the pose for the
/// next time; on brings that pose back.
void SetTestPose(PoseStripState& strip, bool on);

} // namespace whiteout::flakes::edit
