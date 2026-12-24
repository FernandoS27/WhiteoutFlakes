#pragma once

// ============================================================================
// Diablo IV cloth: a sub-object's cooked block (`ptClothData`) is the asset
// `DmCloth_Create` takes, field for field, and the Cloth SNO its look names is
// the parameter block (`ClothHost_ParamsFromDef`). The host that runs them is
// renderer/physics/cooked_cloth.h.
// Compiled only under WDX_ENABLE_PHYSICS.
// ============================================================================

#include "renderer/physics/cooked_cloth.h"

#include <span>
#include <utility>
#include <vector>

namespace whiteout::sno::d4 {
struct Appearance;
struct Cloth;
struct ClothData;
struct CollisionCapsule;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// @brief Cook @p data, tuned by @p def, on @p app's skeleton, whose bone b is
///        node @p nodes[b]. With the def's flag 4, @p globalCapsules (the base
///        appearance's `ptGlobalComponentClothCapsules`) are added as the
///        game's `ClothHost_BuildAsset` adds them.
physics::ClothPiece
D4BuildClothPiece(const sno::d4::Appearance& app, const sno::d4::ClothData& data, const sno::d4::Cloth& def,
                  std::span<const std::pair<sno::d4::CollisionCapsule, u32>> globalCapsules, std::vector<i32> nodes);

} // namespace whiteout::flakes::renderer::profiles::diablo4
