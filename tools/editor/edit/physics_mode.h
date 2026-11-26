#pragma once

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// The Physics workspace's four modes (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4):
/// what the ribbon, the panel, a click and the keys are for. The tab's own and
/// not saved; a tab opens in Rig.
enum class PhysicsMode : u8 { Rig, Cloth, Test, Simulate, Count };

/// Cloth's four steps (§6.3): the open one is the tool.
enum class ClothStep : u8 { Faces, Hang, Collide, Feel, Count };

} // namespace whiteout::flakes::edit
