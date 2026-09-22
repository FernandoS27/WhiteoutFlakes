#pragma once

// ============================================================================
// The Skin workspace's pose strip (EDIT_MODE_SKIN_DESIGN.md §11.1), under the
// view where the Animations timeline sits: where the pose comes from (Rest, an
// animation at a time, or hand-posed bones), the Flex motions, and the saved
// test poses.
//
// SK0 builds the strip's frame and its Rest row; SK2 the Animation pose, SK3
// Flex, the joints, the stress test and the saved poses.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;
class SkinOverlay;

class PoseStrip {
public:
    /// The strip drives the workspace's pose, which the overlay owns: Reset,
    /// the joint menu, the stress test and the saved poses are all its calls.
    PoseStrip(UiContext& ctx, SkinOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

    void Build();

private:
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
};

} // namespace whiteout::flakes
