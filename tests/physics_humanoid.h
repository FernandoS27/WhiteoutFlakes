// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// The synthetic humanoid the Physics workspace's gates build ragdolls on
// (WEM_PHYSICS_DESIGN.md §9.1): G-R, G-R2's golden, the list and the Create tab.

#pragma once

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/builder.h>

#include <cmath>
#include <string>

namespace physics_fixture {

using namespace whiteout;
using namespace whiteout::models::wem;
namespace geom = whiteout::models::wem::geom;

enum : u32 {
    kPelvis,
    kSpine,
    kChest,
    kNeck,
    kHead,
    kClavicleL,
    kUpperArmL,
    kForearmL,
    kHandL,
    kClavicleR,
    kUpperArmR,
    kForearmR,
    kHandR,
    kThighL,
    kTwistL,
    kShinL,
    kFootL,
    kThighR,
    kTwistR,
    kShinR,
    kFootR,
    kMarker,
    kSword,
    kGibs,
};

/// A Warcraft III-sized figure facing +X (+Y its left), 90 units tall, in a
/// T-pose with its knees a little bent: a pelvis, a spine short of an eighth
/// of it, a chest, a short neck, a head; clavicles, arms and hands; thighs,
/// twist bones, shins and feet. A knee marker with a limb's role and no skin,
/// a sword on a root of its own in the right hand, and a gib pile on a root at
/// the origin. Every bone is a tube of skin.
inline Document Humanoid() {
    Document document;
    document.declare(ProfileId::Wc3Reforged);
    document.defaultProfile = ProfileId::Wc3Reforged;
    Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, Vector3f pivot, RigRole role, RigSide side, RigLimb limb) {
        Node made;
        made.name = name;
        made.parent = parent;
        made.kind = NodeKind::Bone;
        made.pivot = pivot;
        made.rig.role = role;
        made.rig.side = side;
        made.rig.limb = limb;
        return model.nodes.add(made);
    };
    const RigSide c = RigSide::Centre, l = RigSide::Left, r = RigSide::Right;
    const RigLimb arm = RigLimb::Arm, leg = RigLimb::Leg, other = RigLimb::Other;
    node("pelvis", kInvalidNode, {0, 0, 48}, RigRole::Body, c, other);
    node("spine", kPelvis, {0, 0, 55}, RigRole::Spine, c, other);
    node("chest", kSpine, {0, 0, 64}, RigRole::Spine, c, other);
    node("neck", kChest, {0, 0, 80}, RigRole::Neck, c, other);
    node("head", kNeck, {0, 0, 86}, RigRole::Head, c, other);
    for (const f32 side : {1.0f, -1.0f}) {
        const RigSide s = side > 0.0f ? l : r;
        const u32 chest = kChest;
        const std::string at = side > 0.0f ? "_L" : "_R";
        const u32 clavicle = node(("clavicle" + at).c_str(), chest, {0, 4 * side, 76}, RigRole::Clavicle, s, arm);
        const u32 upper = node(("upperarm" + at).c_str(), clavicle, {0, 12 * side, 76}, RigRole::Upper, s, arm);
        const u32 fore = node(("forearm" + at).c_str(), upper, {0, 28 * side, 76}, RigRole::Lower, s, arm);
        node(("hand" + at).c_str(), fore, {0, 42 * side, 76}, RigRole::End, s, arm);
    }
    for (const f32 side : {1.0f, -1.0f}) {
        const RigSide s = side > 0.0f ? l : r;
        const std::string at = side > 0.0f ? "_L" : "_R";
        const u32 thigh = node(("thigh" + at).c_str(), kPelvis, {0, 8 * side, 46}, RigRole::Upper, s, leg);
        const u32 twist = node(("thigh_twist" + at).c_str(), thigh, {1, 8 * side, 35}, RigRole::Twist, s, leg);
        const u32 shin = node(("shin" + at).c_str(), twist, {2, 8 * side, 25}, RigRole::Lower, s, leg);
        node(("foot" + at).c_str(), shin, {0, 8 * side, 6}, RigRole::End, s, leg);
    }
    node("Ref_Knee", kChest, {3, 8, 25}, RigRole::Lower, l, leg);
    node("sword", kInvalidNode, {0, -44, 76}, RigRole::None, c, other);
    node("gibs", kInvalidNode, {0, 0, 0}, RigRole::None, c, other);

    geom::MeshBuilder builder;
    builder.addSection(MeshSection{});
    const auto tube = [&](u32 bone, Vector3f from, Vector3f to, f32 radius) {
        const Vector3f axis = (to - from).normalized();
        const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
        const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
        for (u32 ring = 0; ring < 4; ++ring)
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
                const Vector3f at = from + (to - from) * (static_cast<f32>(ring) / 3.0f) +
                                    (u * std::cos(a) + v * std::sin(a)) * radius;
                builder.addInfluence(builder.addVertex(at), bone, 1.0f);
            }
    };
    tube(kPelvis, {0, 0, 42}, {0, 0, 55}, 11);
    tube(kSpine, {0, 0, 55}, {0, 0, 64}, 10);
    tube(kChest, {0, 0, 64}, {0, 0, 80}, 12);
    tube(kNeck, {0, 0, 80}, {0, 0, 86}, 4);
    tube(kHead, {0, 0, 86}, {0, 0, 98}, 7);
    for (const f32 side : {1.0f, -1.0f}) {
        const u32 base = side > 0.0f ? kClavicleL : kClavicleR;
        tube(base, {0, 4 * side, 76}, {0, 12 * side, 76}, 4);
        tube(base + 1, {0, 12 * side, 76}, {0, 28 * side, 76}, 4);
        tube(base + 2, {0, 28 * side, 76}, {0, 42 * side, 76}, 3.5f);
        tube(base + 3, {0, 42 * side, 76}, {0, 48 * side, 76}, 3);
    }
    for (const f32 side : {1.0f, -1.0f}) {
        const u32 base = side > 0.0f ? kThighL : kThighR;
        tube(base, {0, 8 * side, 46}, {1, 8 * side, 35}, 6);
        tube(base + 1, {1, 8 * side, 35}, {2, 8 * side, 25}, 5.5f);
        tube(base + 2, {2, 8 * side, 25}, {0, 8 * side, 6}, 4.5f);
        tube(base + 3, {-2, 8 * side, 3}, {10, 8 * side, 3}, 3);
    }
    tube(kSword, {0, -44, 76}, {40, -44, 76}, 1.5f);
    tube(kGibs, {-30, -20, 2}, {30, 20, 2}, 3);
    model.meshes.push_back(builder.build().mesh);
    return document;
}

} // namespace physics_fixture
