#pragma once

// ============================================================================
// What the Pose Stages tool feeds the game's own stages while they preview
// (EDIT_MODE_SC2_PROFILE_PLAN.md S7.4-S7.5): a test ground the leg IK stands
// on, and a point the turrets aim at. Both are in the drawn actor's model
// space, the space its solvers read them in. A session slot; nothing the
// document holds or an export writes.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <cmath>

namespace whiteout::flakes::edit {

struct StagePreview {
    /// A plane through the model's base raised by @ref groundHeight and
    /// tilted by @ref groundTilt degrees about the model's X axis: on flat
    /// ground at the base a leg's IK does nothing.
    bool ground = false;
    f32 groundHeight = 0.0f;
    f32 groundTilt = 0.0f;
    /// Where the turrets aim, placed in front of the model when first shown.
    bool aim = false;
    bool aimPlaced = false;
    Vector3f aimPoint{0, 0, 0};
    /// The Pose Stages tool drew this frame, so the marker takes a press.
    /// Its overlay reads it and clears it.
    bool toolShown = false;
};

/// The ground's height under @p x, @p y.
inline f32 PreviewGroundZ(const StagePreview& preview, f32 x, f32 y) {
    (void)x;
    return preview.groundHeight + y * std::tan(preview.groundTilt * 0.0174532925f);
}

/// The renderer's ground query on the test ground: a surface at most @p up
/// above @p pos and @p down below it, as the grid's is answered.
inline bool QueryPreviewGround(const StagePreview& preview, const Vector3f& pos, f32 up, f32 down, f32& outZ) {
    const f32 z = PreviewGroundZ(preview, pos.x, pos.y);
    if (z > pos.z + up || z < pos.z - down)
        return false;
    outZ = z;
    return true;
}

} // namespace whiteout::flakes::edit
