#pragma once

// ============================================================================
// World of Warcraft 12.1's transparent sort keys (CM2Scene_BeginDraw,
// M2_FLAGS_RE.md §3.3), as pure functions. The comparators that read them are
// render_detail::M2Before and M2RegroupAdditive.
// ============================================================================

#include "core/render_detail.h"
#include "m2_surface_table.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief One batch's keys and ties, into @p key (model and twin excepted).
///
/// @param bone          the section's centre bone, model space
/// @param world         the actor's scaled world transform
/// @param unitScale     renderer units per model unit. The sortRadius push is
///                      scaled by the bone alone, so it needs the factor apart.
/// @param sortAsOneUnit global flag 0x10
void M2BatchSortKeys(const M2Surface& surface, u32 batchIndex, const Matrix44f& bone,
                     const Matrix44f& world, f32 unitScale, bool sortAsOneUnit,
                     const render_detail::M2SortInputs& in, render_detail::M2SortKey& key);

/// @brief A particle emitter's key2: the squared distance of its position plus
///        its bone's translation — 12.1 skips the bone's rotation.
f32 M2PointSortKey(const Vector3f& worldPoint, const render_detail::M2SortCamera& camera);

/// @brief 12.1's additive test (`dword_1439E3FC0[blend] - 3 <= 1`): Add and
///        NoAlphaAdd, the two blends the regroup lets commute.
constexpr bool M2BlendIsAdditive(M2Blend blend) {
    return blend == M2Blend::NoAlphaAdd || blend == M2Blend::Add;
}

} // namespace whiteout::flakes::renderer::profiles::wow
