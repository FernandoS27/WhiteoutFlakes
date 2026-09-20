#pragma once

// Rewriting one geoset's weights on a spawned actor, decided device-free
// (EDIT_MODE_SKIN_DESIGN.md §11.6).
//
// An actor's weights are baked at spawn: `SetGeosetWeights` fills its
// `SkinningData` and `PackBoneVertex` packs the bone stream. A weight edit
// would therefore show only after the rebuild, a quarter second after the
// commit — too late for a brush, where the heat and the posed shape have to
// follow the stroke.
//
// What a rewrite needs decided is which palette slot each node is in, and that
// is the whole of this header: the upload is `RenderService::SetGeosetSkin`'s.

#include "animation/animation.h"
#include "types.h"
#include "whiteout/flakes/model_types.h"

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::animation {

/// What a geoset's stream becomes: the influences with their nodes resolved
/// into palette slots, and the bytes those pack to.
struct LiveSkinPlan {
    std::vector<model::VertexInfluence> vertices;
    std::vector<BoneVertex> stream;
};

/// The plan for `geosetId`'s new @p influences, or nothing when the actor
/// cannot hold them:
///
///   * the geoset is not the actor's, or the vertex count disagrees;
///   * on palette Path B, a node is outside the geoset's subset — the palette
///     was decided at spawn and this call cannot add to it;
///   * on Path A, a node outside the actor's hierarchy.
///
/// A classic group of more than four bones is drawn through a pseudo slot that
/// exists only if the spawn made one, and no vertex can carry such a group in
/// four lanes; the host does not send a geoset that would gain one, and that
/// geoset's picture waits for the rebuild.
std::optional<LiveSkinPlan> PlanGeosetSkin(const SkinningData& data, i32 geosetId,
                                           std::span<const model::VertexInfluence> influences);

} // namespace whiteout::flakes::renderer::animation
