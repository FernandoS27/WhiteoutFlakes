#pragma once

// ============================================================================
// The Skin workspace's pose strip (EDIT_MODE_SKIN_DESIGN.md §11.1), under the
// view where the Animations timeline sits: Test Pose's switch, and while it is
// on, where the pose comes from (Rest, an animation at a time, or hand-posed
// bones), the Flex motions, and the saved test poses. Off, the model is at
// rest and the strip is the switch alone; on, a plate over the view says so.
//
// SK0 builds the strip's frame and its Rest row; SK2 the Animation pose, SK3
// Flex, the joints, the stress test and the saved poses.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <utility>

namespace whiteout::flakes {

struct UiContext;
class SkinOverlay;

namespace edit {
class EditSession;
}

class PoseStrip {
public:
    /// The strip drives the workspace's pose, which the overlay owns: Reset,
    /// the joint menu, the stress test and the saved poses are all its calls.
    PoseStrip(UiContext& ctx, SkinOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

    void Build();

    /// Where the last control ended and how wide the strip is, in the strip's
    /// own pixels, as the last frame drew it: what `--ui-shot` logs, so "the
    /// strip fits at 1280" is an assertion (EDIT_MODE_SKIN_UX_PLAN.md G-U6).
    std::pair<f32, f32> Fit() const {
        return {lastRight_, stripWidth_};
    }

private:
    /// The width of everything after the scrub, measured before the scrub is
    /// drawn so the scrub takes only what is left (UX §8).
    f32 TailWidth() const;
    /// The plate over the view while Test Pose is on: that the model on screen
    /// is a test, and the way back to rest.
    void BuildPlate(edit::EditSession& session);
    /// Flex, the joint menu and the stress test (§9.3, §11.3).
    void BuildFlex();
    /// Reset, and the saved test poses (§11.1, §11.5).
    void BuildPoses();

    UiContext& ctx_;
    SkinOverlay& overlay_;
    /// The Save As field, which outlives the popup it is typed in.
    char name_[64] = {};
    /// The rename's own field: sharing Save's would have Save take a half-typed
    /// rename as a new pose's name.
    char renameName_[64] = {};
    u32 renaming_ = ~0u;
    f32 lastRight_ = 0.0f;
    f32 stripWidth_ = 0.0f;
};

} // namespace whiteout::flakes
