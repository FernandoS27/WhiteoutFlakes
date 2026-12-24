#pragma once

// ============================================================================
// Overwatch cloth: a model's `CLTH` record is the asset `DmCloth_Create` takes,
// and its settings are the parameter block. The host that runs them is
// renderer/physics/cooked_cloth.h.
// Compiled only under WDX_ENABLE_PHYSICS.
// ============================================================================

#include "renderer/physics/cooked_cloth.h"
#include "whiteout/flakes/types.h"

#include <span>

namespace whiteout::models::ow {
struct Cloth;
struct ClothSettings;
} // namespace whiteout::models::ow

namespace whiteout::flakes::renderer::profiles::overwatch {

/// @brief @p cloth on a skeleton whose bone b is node @p firstNode + b and is
///        at @p binds[b] at rest, in the renderer's space.
physics::ClothPiece OwBuildClothPiece(const models::ow::Cloth& cloth,
                                      const models::ow::ClothSettings& settings,
                                      std::span<const Matrix44f> binds, i32 firstNode);

} // namespace whiteout::flakes::renderer::profiles::overwatch
