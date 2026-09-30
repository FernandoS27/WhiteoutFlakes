#pragma once

// ============================================================================
// World of Warcraft 12.1's skin LOD selection (LDV1), as its entity path runs
// it every frame with no hysteresis. M2_FLAGS_RE.md §3.18a, §4.5.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout {
namespace m2 {
struct Model;
}
} // namespace whiteout

namespace whiteout::flakes::renderer::profiles::wow {

/// What the entity path measures, in yards.
struct M2LodInputs {
    u16 flags = 0;          ///< LDV1 flags; 4 = the size path, 1 = take the parent's
    f32 lodDistance = 0.0f; ///< LDV1 `D`
    f32 lambda = 1.0f;      ///< LDV1 `λ`
    f32 radius = 0.0f;      ///< the Stand sequence's bounds radius, `R`
    f32 distance = 0.0f;    ///< from the eye to the Stand bounds' centre in the world
    f32 scale = 1.0f;       ///< `σ`, the length of the world matrix's first row
    f32 cameraFactor = 1.0f; ///< `camF`: 1/clamp(2·tan(fovY/2), .01, 4) · clamp(H/1080, 1, 2)
};

/// @brief `camF` for a vertical field of view and a viewport height in pixels.
f32 M2LodCameraFactor(f32 fovY, f32 viewportHeight);

/// @brief The requested LOD: the formula's value, wrapped to a byte as the
///        client stores it, then capped at 7.
u32 M2RequestedLod(const M2LodInputs& in);

/// @brief The LOD a model draws: @p requested within `[floor, maxLod]`.
inline u32 M2CurrentLod(u32 requested, u32 floor, u32 maxLod) {
    const u32 lo = requested > floor ? requested : floor;
    return lo < maxLod ? lo : maxLod;
}

/// @brief The bone-LOD tier mask for @p lod (§4.5): `0x10000 << tier[lod]`
///        with LDV1, `0x10000 << (lod − 1)` without; 0 at LOD 0.
u32 M2BoneTierMask(const ::whiteout::m2::Model& model, u32 lod);

} // namespace whiteout::flakes::renderer::profiles::wow
