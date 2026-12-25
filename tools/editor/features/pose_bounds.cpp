#include "features/pose_bounds.h"

#include "renderer/model/model_instance.h"

#include <algorithm>
#include <vector>

namespace whiteout::flakes {

void WorldBox::Add(const Vector3f& p) {
    lo = any ? Vector3f{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)} : p;
    hi = any ? Vector3f{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)} : p;
    any = true;
}

void WorldBox::Add(const ModelBounds& box, const Matrix44f& world) {
    if (!box.valid)
        return;
    for (u32 corner = 0; corner < 8; ++corner)
        Add(transform_point({corner & 1 ? box.max.x : box.min.x, corner & 2 ? box.max.y : box.min.y,
                             corner & 4 ? box.max.z : box.min.z},
                            world));
}

void AddPosed(WorldBox& box, const renderer::model::Actor& actor, renderer::model::IModelSource& model,
              const std::function<bool(i32 geoset)>& wanted) {
    // In the actor's own space, so its transform goes on once.
    std::vector<Matrix44f> bones = actor.animation.Evaluate(Matrix44f::identity(), {}, 0).boneWorldMatrices;
    const renderer::model::SkeletonData skeleton = model.GetSkeleton();
    const Matrix44f& world = actor.ScaledWorldTransform();
    for (usize b = 0; b < bones.size(); ++b)
        bones[b] = (b < skeleton.inverseBindMatrices.size() ? skeleton.inverseBindMatrices[b] : Matrix44f::identity()) *
                   bones[b] * world;
    const std::vector<renderer::model::SkinWeightData> skins = model.GetSkinWeights();
    for (const renderer::model::MeshData& mesh : model.GetMeshes()) {
        if (!wanted(mesh.geosetId))
            continue;
        const auto skin = std::find_if(skins.begin(), skins.end(),
                                       [&](const auto& s) { return s.geosetId == mesh.geosetId; });
        const bool skinned = skin != skins.end() && skin->influences.size() == mesh.positions.size();
        for (usize v = 0; v < mesh.positions.size(); ++v) {
            if (!skinned) {
                box.Add(transform_point(mesh.positions[v], world));
                continue;
            }
            Vector3f at{};
            for (int lane = 0; lane < 4; ++lane) {
                const auto bone = static_cast<usize>(skin->influences[v].boneIdx[lane]);
                if (const f32 weight = skin->influences[v].weight[lane]; weight > 0.0f && bone < bones.size())
                    at += transform_point(mesh.positions[v], bones[bone]) * weight;
            }
            box.Add(at);
        }
    }
}

} // namespace whiteout::flakes
