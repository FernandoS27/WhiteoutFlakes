// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// The warrior the physics bake's gates run (EDIT_MODE_PHYSICS_BAKE_DESIGN.md
// §14, G-B10): the synthetic humanoid's ragdoll with a ponytail and a cape as
// bone chains, the chains swinging in every clip against the body, which
// follows its animation until Death drops it.

#pragma once

#include "edit/physics_ragdoll.h"
#include "physics_humanoid.h"

#include <whiteout/models/wem/physics/crossing.h>

#include <cstring>
#include <string>
#include <vector>

namespace physics_fixture {

enum WarriorClip : u32 { kStand, kWalk, kAttack, kDeath, kDecayFlesh, kDecayBone, kWarriorClips };

struct Warrior {
    Document document;
    std::vector<u32> ponytail; ///< Nodes, head to tip.
    std::vector<u32> cape;     ///< Nodes, shoulders to hem.
    u32 rig = 0;

    Model& model() {
        return document.models[0];
    }
};

namespace warrior_detail {

inline u32 Chain(Model& model, const char* name, u32 parent, const std::vector<Vector3f>& pivots, f32 radius,
                 std::vector<u32>& nodes, std::vector<u32>& bodies) {
    u32 above = parent;
    Vector3f from = model.nodes.nodes[parent].pivot;
    for (std::size_t k = 0; k < pivots.size(); ++k) {
        Node node;
        node.name = std::string(name) + std::to_string(k + 1);
        node.kind = NodeKind::Bone;
        node.parent = above;
        node.pivot = pivots[k];
        const u32 index = model.nodes.add(node);
        // A capsule to the next link, or on along the last one.
        const Vector3f to = k + 1 < pivots.size() ? pivots[k + 1] : pivots[k] + (pivots[k] - from);
        PhysicsShape shape;
        shape.kind = PhysicsShapeKind::Capsule;
        shape.radius = radius;
        shape.points = {Vector3f{0, 0, 0}, to - pivots[k]};
        shape.material.density = 400.0f;
        PhysicsBody body;
        body.id = model.physics.allocateId();
        body.node = index;
        body.motion = BodyMotion::Dynamic;
        body.shapes = {shape};
        body.angularDamping = 0.3f;
        body.linearDamping = 0.05f;
        body.forceChannels = 0x1u | (0x3u << 16);
        model.physics.bodies.push_back(body);
        // Hung at its pivot from the link above, or the body it grows from.
        PhysicsJoint joint;
        joint.id = model.physics.allocateId();
        u32 at = above;
        while (at < model.nodes.size() && model.physics.firstBodyOn(at) == nullptr)
            at = model.nodes.nodes[at].parent;
        const PhysicsBody* holder = at < model.nodes.size() ? model.physics.firstBodyOn(at) : nullptr;
        joint.bodyA = holder != nullptr ? holder->id : 0;
        joint.bodyB = body.id;
        joint.kind = JointKind::ConeTwist;
        joint.cone = 1.2f;
        if (holder != nullptr) {
            joint.frameA.data[3][0] = pivots[k].x - model.nodes.nodes[at].pivot.x;
            joint.frameA.data[3][1] = pivots[k].y - model.nodes.nodes[at].pivot.y;
            joint.frameA.data[3][2] = pivots[k].z - model.nodes.nodes[at].pivot.z;
        }
        if (joint.bodyA != 0)
            model.physics.joints.push_back(joint);
        nodes.push_back(index);
        bodies.push_back(body.id);
        above = index;
        from = pivots[k];
    }
    return above;
}

inline u32 NodeChannel(Model& model, u32 node, Channel channel) {
    for (const AnimChannel& entry : model.animChannels.channels)
        if (entry.target.kind == TrackTarget::Kind::Node && entry.target.node == node && entry.target.channel == channel)
            return entry.id;
    AnimChannel made;
    made.id = model.animChannels.nextFreeId();
    made.target.kind = TrackTarget::Kind::Node;
    made.target.node = node;
    made.target.channel = channel;
    made.valueType = channel == Channel::Rotation ? geom::AttrType::Quat : geom::AttrType::F32x3;
    return model.animChannels.add(made);
}

template <class T>
void Key(Clip& clip, u32 channel, Interpolation interp, std::vector<f32> times, std::vector<T> values) {
    SubTrack track;
    track.channel = channel;
    track.interp = interp;
    track.times = std::move(times);
    for (const T& v : values) {
        const u8* at = reinterpret_cast<const u8*>(&v);
        track.values.insert(track.values.end(), at, at + sizeof(T));
    }
    clip.containers.front().subTracks.push_back(std::move(track));
}

inline Quaternion About(const Vector3f& axis, f32 radians) {
    return Quaternion::from_axis_angle(axis, radians);
}

} // namespace warrior_detail

/// The warrior: an *Always* ragdoll whose figure Follows and whose chains are
/// Dynamic, and its six clips, each set up for the bake.
inline Warrior MakeWarrior() {
    using namespace warrior_detail;
    Warrior out;
    out.document = Humanoid();
    Model& model = out.model();
    whiteout::flakes::edit::RagdollFromRig(out.document, 0, "Ragdoll", nullptr);
    PhysicsRig& ragdoll = model.physics.rigs.front();
    out.rig = ragdoll.id;
    ragdoll.start = RigStart::Always;
    for (const u32 id : ragdoll.bodies)
        if (PhysicsBody* body = model.physics.body(id))
            body->motion = BodyMotion::Kinematic;
    std::vector<u32> chains;
    Chain(model, "ponytail", kHead, {{-4, 0, 92}, {-7, 0, 88}, {-10, 0, 84}, {-13, 0, 80}, {-16, 0, 76}}, 1.2f,
          out.ponytail, chains);
    // Its first link a little inside the back: the preheat pushes it out.
    Chain(model, "cape", kChest, {{-11, 0, 77}, {-12, 0, 69}, {-12, 0, 61}, {-12, 0, 53}, {-12, 0, 45}, {-12, 0, 37}},
          1.8f, out.cape, chains);
    PhysicsRig& rig = model.physics.rigs.front();
    rig.bodies.insert(rig.bodies.end(), chains.begin(), chains.end());

    const auto clip = [&](const char* name, f32 duration, bool looping) -> Clip& {
        Clip made;
        made.name = name;
        made.model = 0;
        made.duration = duration;
        made.looping = looping;
        made.readRule = ReadRule::Wc3;
        made.containers.emplace_back();
        made.physics.emplace();
        out.document.clips.push_back(std::move(made));
        return out.document.clips.back();
    };
    const u32 chestTurn = NodeChannel(model, kChest, Channel::Rotation);
    const u32 pelvisTurn = NodeChannel(model, kPelvis, Channel::Rotation);
    const u32 pelvisMove = NodeChannel(model, kPelvis, Channel::Translation);
    const u32 armTurn = NodeChannel(model, kUpperArmR, Channel::Rotation);
    const Vector3f x{1, 0, 0}, y{0, 1, 0};
    Clip& stand = clip("Stand", 1.0f, true);
    Key<Quaternion>(stand, chestTurn, Interpolation::Slerp, {0.0f, 0.5f, 1.0f},
                    {About(x, 0.0f), About(x, 0.12f), About(x, 0.0f)});
    Clip& walk = clip("Walk", 1.0f, true);
    SetClipMoveSpeed(walk, 270.0f);
    walk.physics->travel = true;
    Key<Vector3f>(walk, pelvisMove, Interpolation::Linear, {0.0f, 0.25f, 0.5f, 0.75f, 1.0f},
                  {{0, 0, 0}, {0, 0, 2}, {0, 0, 0}, {0, 0, 2}, {0, 0, 0}});
    Key<Quaternion>(walk, chestTurn, Interpolation::Slerp, {0.0f, 0.5f, 1.0f},
                    {About(x, -0.08f), About(x, 0.08f), About(x, -0.08f)});
    Clip& attack = clip("Attack", 0.8f, true);
    Key<Quaternion>(attack, armTurn, Interpolation::Slerp, {0.0f, 0.4f, 0.8f},
                    {About(x, 0.0f), About(x, 1.2f), About(x, 0.0f)});
    Clip& death = clip("Death", 1.5f, false);
    Key<Quaternion>(death, pelvisTurn, Interpolation::Slerp, {0.0f, 0.6f, 1.5f},
                    {About(y, 0.0f), About(y, -0.4f), About(y, -0.4f)});
    // Dropped at frame 18 of 30, and thrown by a blast there.
    SubTrack drop;
    drop.channel = PhysicsSwitchChannel(model, out.rig, Channel::PhysicsRagdoll);
    drop.interp = Interpolation::Step;
    drop.times = {0.0f, 0.6f};
    const f32 off = 0.0f, on = 1.0f;
    drop.values.resize(2 * sizeof(f32));
    std::memcpy(drop.values.data(), &off, sizeof(f32));
    std::memcpy(drop.values.data() + sizeof(f32), &on, sizeof(f32));
    death.containers.front().subTracks.push_back(drop);
    BakeWorldForce blast;
    blast.kind = BakeWorldForce::Kind::Blast;
    blast.start = 0.6f;
    blast.strength = 6.0f;
    blast.radius = 1.5f;
    blast.height = 0.6f;
    blast.channels = 1u << 17;
    death.physics->world = {blast};
    Clip& flesh = clip("Decay Flesh", 2.0f, false);
    flesh.physics->floor = BakeFloor::FollowsRoot;
    Key<Vector3f>(flesh, pelvisMove, Interpolation::Linear, {0.0f, 2.0f}, {{0, 0, 0}, {0, 0, -30}});
    Clip& bone = clip("Decay Bone", 2.0f, false);
    bone.physics->floor = BakeFloor::FollowsRoot;
    Key<Vector3f>(bone, pelvisMove, Interpolation::Linear, {0.0f, 2.0f}, {{0, 0, -30}, {0, 0, -45}});
    return out;
}

} // namespace physics_fixture
