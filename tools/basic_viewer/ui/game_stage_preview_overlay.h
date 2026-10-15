#pragma once

// ============================================================================
// The Pose Stages tool's preview in the viewport (EDIT_MODE_SC2_PROFILE_PLAN.md
// S7.4-S7.5): the test ground StarCraft II's leg IK stands on, as a grid, and
// the point its turrets aim at, as a marker. The marker is dragged in the
// view's plane while the tool is up; both are drawn wherever the preview is
// on, so a foot or a turret that moves says why.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

class StagePreviewOverlay {
public:
    explicit StagePreviewOverlay(UiContext& ctx);

    void Build();

    bool WantsMouse() const {
        return wantsMouse_;
    }

private:
    UiContext& ctx_;
    bool wantsMouse_ = false;
    bool dragging_ = false;
    /// Where the press grabbed the marker, model space, and the depth it is
    /// dragged at.
    Vector3f grabbed_{0, 0, 0};
};

} // namespace whiteout::flakes
