#include "animation/live_skin.h"

#include "bls/bls_frame.h"

#include <algorithm>

namespace whiteout::flakes::renderer::animation {

namespace {

/// The slot a node sits in, or -1. Path A's slot IS the node; Path B's is the
/// geoset's own subset index.
i32 SlotOf(const SkinningData& data, const GeosetPaletteLayout* layout, i32 node) {
    if (node < 0)
        return -1;
    if (data.usesPerActorPalette)
        return node < data.nodeCount ? node : -1;
    if (layout == nullptr)
        return -1;
    const auto& subset = layout->subsetNodeIndices;
    const auto found = std::find(subset.begin(), subset.end(), node);
    return found != subset.end() ? static_cast<i32>(found - subset.begin()) : -1;
}

} // namespace

std::optional<LiveSkinPlan> PlanGeosetSkin(const SkinningData& data, i32 geosetId,
                                           std::span<const model::VertexInfluence> influences) {
    const auto weights = data.geosetWeights.find(geosetId);
    if (weights == data.geosetWeights.end())
        return std::nullopt;
    if (weights->second.vertices.size() != influences.size())
        return std::nullopt;

    const auto layoutIt = data.geosetLayouts.find(geosetId);
    const GeosetPaletteLayout* layout =
        layoutIt != data.geosetLayouts.end() ? &layoutIt->second : nullptr;

    LiveSkinPlan plan;
    plan.vertices.resize(influences.size());
    plan.stream.resize(influences.size());
    for (usize v = 0; v < influences.size(); ++v) {
        const model::VertexInfluence& in = influences[v];
        model::VertexInfluence& out = plan.vertices[v];
        i32 indices[4] = {0, 0, 0, 0};
        f32 lanes[4] = {0, 0, 0, 0};
        for (i32 k = 0; k < 4; ++k) {
            const f32 weight = in.weight[k];
            if (!(weight > 0.0f)) {
                // An empty lane keeps slot 0: it contributes nothing, and a
                // slot that does not exist would.
                out.boneIdx[k] = 0;
                out.weight[k] = 0.0f;
                continue;
            }
            const i32 slot = SlotOf(data, layout, in.boneIdx[k]);
            if (slot < 0)
                return std::nullopt;
            out.boneIdx[k] = slot;
            out.weight[k] = weight;
            indices[k] = slot;
            lanes[k] = weight;
        }
        bls::PackBoneVertex(plan.stream[v], indices, lanes);
    }
    return plan;
}

} // namespace whiteout::flakes::renderer::animation
