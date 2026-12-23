#pragma once

// What physics_overlay.cpp and physics_overlay_cloth.cpp share.

#include "edit/physics_edits.h"
#include "whiteout/flakes/types.h"

#include <algorithm>

namespace whiteout::flakes::physics_view {

/// How near a bone's dot, and a limit handle, a pick lands.
inline constexpr f32 kDotPick = 7.0f;

inline bool Hidden(const edit::PhysicsViewOptions& view, u32 id) {
    return std::find(view.hidden.begin(), view.hidden.end(), id) != view.hidden.end();
}

} // namespace whiteout::flakes::physics_view
