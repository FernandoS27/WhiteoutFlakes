#pragma once

// ============================================================================
// The Skin workspace's pose strip (EDIT_MODE_SKIN_DESIGN.md §11.1), under the
// view where the Animations timeline sits: where the pose comes from (Rest, an
// animation at a time, or hand-posed bones), the Flex motions, and the saved
// test poses.
//
// SK0 builds the strip's frame and its Rest row; SK2 the Animation pose, SK3
// Flex, the joints and the saved poses.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

class PoseStrip {
public:
    explicit PoseStrip(UiContext& ctx) : ctx_(ctx) {}

    void Build();

private:
    UiContext& ctx_;
};

} // namespace whiteout::flakes
