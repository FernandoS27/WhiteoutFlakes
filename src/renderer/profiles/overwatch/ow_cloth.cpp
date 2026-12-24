#include "renderer/profiles/overwatch/ow_cloth.h"

#include "io/ow/ow_space.h"

#include <whiteout/models/ow/cloth.h>

#include <algorithm>
#include <cstddef>

namespace whiteout::flakes::renderer::profiles::overwatch {

namespace {

namespace sb = ::snowball;
namespace ow = ::whiteout::models::ow;

/// The game's host settles a cloth for at most this many steps, thick in the air.
constexpr i32 kSettleSteps = 60;
constexpr f32 kSettleDrag = 3.0f;

sb::Vec4 Vec(const Vector4f& v) {
    return {v.x, v.y, v.z, v.w};
}

/// The files' space to the renderer's, in which the bones are handed over. What
/// the asset says is relative to its own bind poses and needs no turning.
sb::Vec4 Turned(const Vector3f& v) {
    const Vector3f to = io::OwToRenderer(v);
    return {to.x, to.y, to.z, 0.0f};
}

/// A collider on no bone stands in the model's space, which does need it.
void Place(u16 bone, sb::Vec4& position, sb::Vec4& rotation) {
    if (bone != ow::Cloth::kNone)
        return;
    const Vector3f p = io::OwToRenderer({position.x, position.y, position.z});
    const Quaternion q = Quaternion{0.5f, 0.5f, 0.5f, 0.5f} * // the basis
                         Quaternion{rotation.x, rotation.y, rotation.z, rotation.w};
    position = {p.x, p.y, p.z, position.w};
    rotation = {q.x, q.y, q.z, q.w};
}

/// 0xFFFF is the solver's -1.
i16 Index(u16 v) {
    return static_cast<i16>(v);
}

void Cook(const ow::Cloth& cloth, usize boneCount, sb::ClothAsset& to) {
    to.count = static_cast<i16>(cloth.particleCount);
    to.padded = static_cast<i16>(cloth.particles.size());
    to.firstSimulated = static_cast<i16>(cloth.heldCount);
    to.lutLevels = static_cast<i16>(cloth.levelCount);
    to.count268 = static_cast<i16>(cloth.links.size());
    to.density = cloth.density;
    for (const ow::Cloth::Particle& p : cloth.particles) {
        to.rest.push_back(Vec(p.rest));
        to.attachNormal.push_back(Vec(p.attachNormal));
        to.weight.push_back(p.inverseMass);
        to.pullWeight.push_back(p.pullWeight);
        to.skinBlend.push_back(0.0f); // its solver has no such blend
        to.windDensity.push_back(p.density);
        to.refFrame.push_back({Vec(p.frame[0]), Vec(p.frame[1]), Vec(p.frame[2]), Vec(p.frame[3])});
        to.level.push_back(Index(p.level));
        to.tetherLength.push_back(p.tetherLength);
        to.parent.push_back(Index(p.parent));
        to.tetherRoot.push_back(Index(p.tetherRoot));
        to.frameNeighbour.push_back(Index(p.neighbour));
        to.skinWeights.push_back({p.weights[0], p.weights[1], p.weights[2], p.weights[3]});
        to.skinBones.push_back(
            {Index(p.holders[0]), Index(p.holders[1]), Index(p.holders[2]), Index(p.holders[3])});
        to.outputMap.push_back(Index(p.drives));
    }
    for (const auto& t : cloth.triangles)
        to.triangles.push_back({Index(t[0]), Index(t[1]), Index(t[2])});
    for (const ow::Cloth::Link& link : cloth.links) {
        to.pairs.push_back({Index(link.a), Index(link.b)});
        to.restLength.push_back(link.length);
    }
    for (const ow::Cloth::Bend& bend : cloth.bends) {
        to.bendTriangles.push_back(
            {Index(bend.particles[0]), Index(bend.particles[1]), Index(bend.particles[2])});
        to.bendWeights.push_back(bend.weights);
    }
    // The solver takes shear, bend, weft and warp in that order, as Diablo IV's
    // tables go into it (d4_cloth.cpp).
    constexpr usize kSolveSlot[4] = {2, 3, 1, 0};
    for (usize phase = 0; phase < 4; ++phase)
        for (const ow::Cloth::Batch& batch : cloth.phases[kSolveSlot[phase]])
            to.phases[phase].push_back({batch.begin, batch.end});
    for (const ow::Cloth::Capsule& capsule : cloth.capsules) {
        sb::ClothCapsuleDef def;
        def.position = Vec(capsule.position);
        def.rotation = Vec(capsule.rotation);
        def.scale = Vec(capsule.scale);
        def.radius0 = capsule.radii[0];
        def.radius1 = capsule.radii[1];
        def.length = capsule.length;
        def.friction = capsule.friction;
        def.bone = Index(capsule.bone);
        Place(capsule.bone, def.position, def.rotation);
        def.mode = capsule.mode;
        to.capsules.push_back(def);
    }
    for (const ow::Cloth::Plane& plane : cloth.planes) {
        sb::ClothPlaneDef def;
        def.origin = Vec(plane.position);
        def.rotation = Vec(plane.rotation);
        def.push = plane.push;
        def.friction = plane.friction;
        def.bone = Index(plane.bone);
        Place(plane.bone, def.origin, def.rotation);
        to.planes.push_back(def);
    }
    to.boneMap.assign(boneCount, -1);
    for (usize i = 0; i < cloth.bones.size(); ++i) {
        const ow::BoneTransform& bind = cloth.binds[i];
        sb::ClothSqt sqt;
        sqt.position = {bind.translation.x, bind.translation.y, bind.translation.z, 0.0f};
        sqt.rotation = {bind.rotation.x, bind.rotation.y, bind.rotation.z, bind.rotation.w};
        sqt.scale = {bind.scale.x, bind.scale.y, bind.scale.z, 1.0f};
        to.bind.push_back(sqt);
        if (cloth.bones[i] < boneCount)
            to.boneMap[cloth.bones[i]] = static_cast<i16>(i);
    }
}

} // namespace

physics::ClothPiece OwBuildClothPiece(const ow::Cloth& cloth, const ow::ClothSettings& settings,
                                      std::span<const Matrix44f> binds, i32 firstNode) {
    physics::ClothPiece out;
    Cook(cloth, binds.size(), out.asset);
    for (usize b = 0; b < binds.size(); ++b) {
        out.bind.push_back(physics::ClothBone(binds[b]));
        out.nodes.push_back(firstNode + static_cast<i32>(b));
    }

    sb::ClothParams& p = out.params;
    p.gravity = Turned(settings.gravity);
    p.localWind = Turned(settings.wind);
    p.iterations = static_cast<i32>(settings.iterations);
    p.teleportFrame = settings.frameInertia;
    p.teleportParent =
        settings.parentInertia < 0.0f ? settings.frameInertia : settings.parentInertia;
    p.stiffness3 = settings.warpStiffness;
    p.stiffness2 = settings.weftStiffness;
    p.stiffness0 = settings.shearStiffness;
    p.stiffness1 = settings.bendStiffness;
    p.mode = settings.bendByCentroid ? 1 : 0;
    p.impulseScale = settings.impulseScale;
    p.impulseClamp = settings.impulseLimit;
    p.windGain = settings.windGain;
    p.aeroVelocity = settings.airResistance;
    p.lift = settings.lift;
    p.drag = settings.damping;
    p.lutScale = settings.attachScale;
    p.lutExponent = settings.attachExponent;
    p.attachStiffness = settings.attachStiffness;
    p.tetherStiffness = settings.tetherStiffness;
    p.pullFrequencyB = settings.pullFrequency;
    p.pullDamping = settings.pullDamping;
    p.collide = settings.collides;
    p.heightField = false; // there is no ground to feel
    p.capsuleMode = settings.capsuleMode;

    out.relaxSteps = kSettleSteps;
    out.relaxDrag = kSettleDrag;
    out.selfWind = p.localWind;
    out.amplitudeMin = out.amplitudeMax = 0.0f; // steady
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::overwatch
