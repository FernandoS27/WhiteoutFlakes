#include "renderer/profiles/diablo4/d4_cloth.h"

#include "whiteout/sno/d4/appearance.h"
#include "whiteout/sno/d4/physics.h"

#include "snowball/transform.h"

#include <algorithm>
#include <cstddef>

namespace whiteout::flakes::renderer::profiles::diablo4 {
namespace {

namespace sb = ::snowball;
namespace d4 = ::whiteout::sno::d4;
/// The shortest arc from +X to +Z: a hardpoint capsule lies along its Z, the
/// cloth's along X.
constexpr sb::Vec4 kXToZ{0.0f, -0.70710677f, 0.0f, 0.70710677f};

sb::Vec4 Vec(const Vector4f& v) {
    return sb::Vec4{v.x, v.y, v.z, v.w};
}
sb::Vec4 Point(const Vector3f& v) {
    return sb::Vec4{v.x, v.y, v.z, 0.0f};
}
sb::Vec4 Quat(const Quaternion& q) {
    return sb::Vec4{q.x, q.y, q.z, q.w};
}
i16 Index(u16 v) {
    return static_cast<i16>(v);
}

sb::ClothSqt SqtOf(const d4::Prs& p) {
    sb::ClothSqt s;
    s.position = Point(p.translation);
    s.rotation = Quat(p.q);
    s.scale = sb::Vec4::Splat((std::max)({p.scale.x, p.scale.y, p.scale.z}));
    return s;
}

} // namespace

physics::ClothPiece D4BuildClothPiece(const d4::Appearance& app, const d4::ClothData& data, const d4::Cloth& def,
                               std::span<const std::pair<d4::CollisionCapsule, u32>> globalCapsules,
                               std::vector<i32> nodes) {
    physics::ClothPiece out;
    const std::vector<d4::Bone>& bones = app.skeleton.bones;
    out.nodes = std::move(nodes);
    out.bind.reserve(bones.size());
    for (const d4::Bone& b : bones)
        out.bind.push_back(SqtOf(b.transform));

    // The cooked block is DmCloth_Create's asset as it stands
    // (CLOTH_D4_NOTES.md §2): every per-particle array holds the capacity.
    sb::ClothAsset& a = out.asset;
    a.count = static_cast<i16>(data.vertexCount);
    a.padded = static_cast<i16>(data.vertexCapacity);
    a.firstSimulated = static_cast<i16>(data.kinematicCount);
    a.lutLevels = static_cast<i16>(data.maxLevel);
    a.count268 = static_cast<i16>(data.constraintCount);
    a.density = data.density;
    const std::size_t np = data.vertexCapacity;
    a.rest.assign(np, sb::Vec4{});
    a.attachNormal.assign(np, sb::Vec4{});
    a.weight.assign(np, 0.0f);
    a.pullWeight.assign(np, 0.0f);
    a.skinBlend.assign(np, 0.0f);
    a.refFrame.assign(np, {});
    a.level.assign(np, 0);
    a.tetherLength.assign(np, 0.0f);
    a.parent.assign(np, -1);
    a.tetherRoot.assign(np, -1);
    a.frameNeighbour.assign(np, 0);
    a.skinWeights.assign(np, sb::Vec4{});
    a.skinBones.assign(np, {});
    a.outputMap.assign(np, -1);
    for (std::size_t i = 0; i < np; ++i) {
        if (i < data.bindVertices.size())
            a.rest[i] = Vec(data.bindVertices[i]);
        if (i < data.bindNormals.size())
            a.attachNormal[i] = Vec(data.bindNormals[i]);
        if (i < data.invMasses.size())
            a.weight[i] = data.invMasses[i];
        if (i < data.blendWeights.size())
            a.pullWeight[i] = data.blendWeights[i];
        if (i < data.animBlendFractions.size())
            a.skinBlend[i] = data.animBlendFractions[i];
        if (i < data.deltaFrames.size())
            for (int r = 0; r < 4; ++r)
                a.refFrame[i][static_cast<std::size_t>(r)] = Vec(data.deltaFrames[i][static_cast<std::size_t>(r)]);
        if (i < data.levels.size())
            a.level[i] = Index(data.levels[i]);
        if (i < data.attachmentLengths.size())
            a.tetherLength[i] = data.attachmentLengths[i];
        if (i < data.parentIndices.size())
            a.parent[i] = Index(data.parentIndices[i]);
        if (i < data.kinematicRoots.size())
            a.tetherRoot[i] = Index(data.kinematicRoots[i]);
        if (i < data.tangentIndices.size())
            a.frameNeighbour[i] = Index(data.tangentIndices[i]);
        if (i < data.weights.size())
            a.skinWeights[i] = Vec(data.weights[i]);
        for (std::size_t k = 0; k < 4 && 4 * i + k < data.driverInfluences.size(); ++k)
            a.skinBones[i][k] = Index(data.driverInfluences[4 * i + k]);
        if (i < data.followerIndices.size())
            a.outputMap[i] = Index(data.followerIndices[i]);
    }
    for (std::size_t t = 0; t + 2 < data.triangles.size(); t += 3)
        a.triangles.push_back({Index(data.triangles[t]), Index(data.triangles[t + 1]), Index(data.triangles[t + 2])});

    // Cluster slot k is the asset's phase table k; the solver runs them in the
    // order 2, 3, 1, 0, and whole quads past a batch's end, so those pairs
    // must exist too.
    constexpr std::size_t kSolveSlot[4] = {2, 3, 1, 0};
    std::size_t pairCount = data.constraintIndices.size() / 2;
    for (std::size_t phase = 0; phase < 4; ++phase) {
        for (const d4::ClothData::Cluster& c : data.clusters[kSolveSlot[phase]]) {
            a.phases[phase].push_back(sb::ClothBatch{c.start, c.end});
            const std::size_t quads = c.end > c.start ? (c.end - c.start + 3u) / 4u : 0u;
            pairCount = (std::max)(pairCount, static_cast<std::size_t>(c.start) + 4 * quads);
        }
    }
    a.pairs.assign(pairCount, {});
    a.restLength.assign(pairCount, 0.0f);
    for (std::size_t k = 0; k < pairCount && 2 * k + 1 < data.constraintIndices.size(); ++k)
        a.pairs[k] = {Index(data.constraintIndices[2 * k]), Index(data.constraintIndices[2 * k + 1])};
    for (std::size_t k = 0; k < pairCount && k < data.constraintLengths.size(); ++k)
        a.restLength[k] = data.constraintLengths[k];
    for (std::size_t t = 0; t + 2 < data.bendTriangles.size(); t += 3) {
        a.bendTriangles.push_back(
            {Index(data.bendTriangles[t]), Index(data.bendTriangles[t + 1]), Index(data.bendTriangles[t + 2])});
        a.bendWeights.push_back({data.bendWeights[t], data.bendWeights[t + 1], data.bendWeights[t + 2]});
    }
    for (const d4::ClothData::Capsule& c : data.capsules) {
        sb::ClothCapsuleDef d;
        d.position = Vec(c.position);
        d.rotation = Vec(c.rotation);
        d.scale = Vec(c.scale);
        d.radius0 = c.radius1;
        d.radius1 = c.radius2;
        d.length = c.height;
        d.friction = c.friction;
        d.bone = Index(c.bone);
        d.mode = c.solver;
        d.flag = c.hide;
        a.capsules.push_back(d);
    }
    for (const d4::ClothData::Plane& pl : data.planes) {
        sb::ClothPlaneDef d;
        d.origin = Vec(pl.position);
        d.rotation = Vec(pl.rotation);
        d.push = pl.stiffness;
        d.friction = pl.friction;
        d.bone = Index(pl.bone);
        a.planes.push_back(d);
    }
    for (const d4::ClothData::Frame& f : data.driverBindPose) {
        sb::ClothSqt s;
        s.position = Vec(f.position);
        s.rotation = Vec(f.rotation);
        s.scale = Vec(f.scale);
        a.bind.push_back(s);
    }
    for (u16 m : data.driverMap)
        a.boneMap.push_back(Index(m));

    // Flag 4: the actor's global cloth capsules, in the cloth bone's frame
    // through its `transformInv`, each on a local bone of its own if the map
    // has none (ClothHost_BuildAsset, 3.3.0 0x140DBE7C0).
    if ((def.flags & 4u) != 0) {
        for (const auto& [cc, slot] : globalCapsules) {
            (void)slot;
            if (a.capsules.size() >= 64)
                break;
            const d4::Hardpoint& hp = cc.hardpoint;
            const bool hasBone = hp.bone >= 0 && static_cast<std::size_t>(hp.bone) < bones.size();
            sb::Vec4 pq{0.0f, 0.0f, 0.0f, 1.0f};
            sb::Vec4 pp{};
            if (hasBone) {
                const d4::Prs& inv = bones[static_cast<std::size_t>(hp.bone)].transformInv;
                pq = Quat(inv.q);
                pp = Point(inv.translation);
            }
            if (hp.ignoreParentOrientation)
                pq = sb::Vec4{0.0f, 0.0f, 0.0f, 1.0f};
            sb::ClothCapsuleDef d;
            d.position = pp + sb::QuatRotate(pq, Point(hp.transform.translation));
            d.rotation = sb::QuatMultiply(sb::QuatMultiply(pq, Quat(hp.transform.q)), kXToZ);
            d.radius0 = cc.radiusA;
            d.radius1 = cc.radiusB;
            d.length = cc.length;
            d.friction = 0.1f;
            d.bone = static_cast<i16>(hp.bone);
            d.mode = 2;
            a.capsules.push_back(d);
            if (!hasBone)
                continue;
            const auto b = static_cast<std::size_t>(hp.bone);
            if (a.boneMap.size() <= b)
                a.boneMap.resize(b + 1, -1);
            if (a.boneMap[b] < 0) {
                a.boneMap[b] = static_cast<i16>(a.bind.size());
                a.bind.push_back(out.bind[b]);
            }
        }
    }

    // ClothHost_ParamsFromDef (CLOTH_D4_NOTES.md §1.3); the wind bone stays
    // -1 and the reference dt 1/60, the two fields no def sets.
    sb::ClothParams& p = out.params;
    p.gravity = Point(def.gravity);
    p.localWind = Point(def.selfWind);
    p.windRotation = Vec(def.windRotation);
    p.windBone = -1;
    p.iterations = def.iterations;
    p.teleportFrame = def.actorTrackingFactor;
    p.teleportParent = def.boneTrackingFactor;
    p.stiffness3 = def.stretchingStiffness;
    p.stiffness2 = def.horizontalStiffness;
    p.stiffness0 = def.shearStiffness;
    p.mode = def.bendModel;
    p.stiffness1 = def.bendingStiffness;
    p.impulseScale = def.explosionFactor;
    p.unused88 = def.impulseFactor;
    p.impulseClamp = def.impulseCap;
    p.windGain = def.windFactor;
    p.aeroVelocity = def.dragFactor;
    p.lift = def.liftFactor;
    p.drag = def.dampingFactor;
    p.lutScale = def.skinOffset;
    p.lutExponent = def.skinExponent;
    p.attachStiffness = def.skinStiffness;
    p.tetherStiffness = def.attachmentStiffness;
    p.pullFrequencyA = def.blendHertzAdd;
    p.pullFrequencyB = def.blendHertz;
    p.pullDamping = def.blendDampingRatio;
    p.skinBlend = def.animBlendFraction;
    p.frictionScale = def.frictionScale;
    p.referenceDt = 1.0f / 60.0f;
    p.collide = def.useShapeCollision != 0;
    p.heightField = def.heightField != 0;
    p.unused156 = def.heightFieldCellsPerUnit;
    p.frozenFrame = def.isStatic != 0;
    p.capsuleMode = def.solverOverride;

    out.contact = {def.capsuleFriction, def.planeFriction, def.planePush};
    out.relaxSteps = def.relaxSteps;
    out.perParticleBlend = (def.flags & 8u) != 0;
    out.selfWind = Point(def.selfWind);
    out.amplitudeMin = def.selfWindAmplitude.a;
    out.amplitudeMax = def.selfWindAmplitude.a + def.selfWindAmplitude.b;
    out.frequencyMin = def.selfWindFrequency.a;
    out.frequencyMax = def.selfWindFrequency.a + def.selfWindFrequency.b;
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
