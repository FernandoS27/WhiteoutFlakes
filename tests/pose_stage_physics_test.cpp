// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// The pose stages' host physics (tools/basic_viewer/export/pose_stage_physics):
// a Ragdoll stage that names a rig builds that rig's bodies and joints, and
// bakes for a game without physics (WEM_PHYSICS_DESIGN.md §7).

#include <catch2/catch_test_macros.hpp>

#include "export/pose_stage_physics.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::models::wem;

namespace {

/// A root two units over the grid and an arm one unit along +X, the arm's box
/// hanging past its pivot from a spherical joint on the root's body, and a rig
/// of the arm alone.
Document Arm() {
    Document document;
    document.profiles = {ProfileId::Sc2};
    document.defaultProfile = ProfileId::Sc2;
    Model& model = document.models.emplace_back();
    Node root;
    root.name = "root";
    root.kind = NodeKind::Bone;
    root.pivot = Vector3f{0, 0, 2};
    model.nodes.add(root);
    Node arm;
    arm.name = "arm";
    arm.kind = NodeKind::Bone;
    arm.parent = 0;
    arm.pivot = Vector3f{1, 0, 2};
    model.nodes.add(arm);

    PhysicsSet& physics = model.physics;
    PhysicsShape box;
    box.kind = PhysicsShapeKind::Box;
    box.halfExtents = {0.5f, 0.1f, 0.1f};
    box.transform.data[3][0] = 0.5f; // past the pivot, so gravity turns it
    PhysicsBody holder;
    holder.id = physics.allocateId();
    holder.node = 0;
    holder.shapes = {box};
    physics.bodies.push_back(holder);
    PhysicsBody limb = holder;
    limb.id = physics.allocateId();
    limb.node = 1;
    limb.motion = BodyMotion::Dynamic;
    physics.bodies.push_back(limb);
    PhysicsJoint joint;
    joint.id = physics.allocateId();
    joint.bodyA = holder.id;
    joint.bodyB = limb.id;
    joint.kind = JointKind::Spherical;
    joint.frameA.data[3][0] = 1.0f;
    physics.joints.push_back(joint);
    PhysicsRig rig;
    rig.id = physics.allocateId();
    rig.name = "arm";
    rig.bodies = {limb.id};
    physics.rigs.push_back(rig);

    PoseStage stage;
    stage.id = 1;
    stage.name = "fall";
    stage.kind = StageKind::Ragdoll;
    stage.driven = {1};
    stage.gravity = 9.8f;
    stage.rig = rig.id;
    model.poseStages.push_back(stage);

    Clip clip;
    clip.name = "Death";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.containers.emplace_back();
    document.clips.push_back(clip);
    return document;
}

/// The arm's frame at @p at seconds into the clip.
Matrix44f ArmAt(const Document& document, f32 at) {
    const Animator animator(document, 0);
    Mix mix;
    mix.plays.push_back(Play{0, at, 1.0f, false});
    Pose pose;
    animator.evaluate(mix, pose);
    return pose.frame[1];
}

} // namespace

TEST_CASE("a rig stage bakes its own bodies for a game without physics", "[wem][stages][physics]") {
    Document document = Arm();
    flakes::StagePhysics physics;
    const StageHooks hooks = physics.Hooks();
    Diagnostics report;
    BakeStages(document, ProfileId::Wc3Classic, &hooks, report);
    CHECK(report.countOf(DiagCode::AnimStageNotBaked) == 0u);
    CHECK(report.countOf(DiagCode::AnimStageBaked) == 1u);
    CHECK(document.models[0].poseStages.empty());

    // Level at the start, then a pendulum from its pivot: its +X passes
    // straight down within the clip, while the pivot stays where the root
    // holds it.
    CHECK(ArmAt(document, 0.0f).data[0][2] > -0.05f);
    f32 lowest = 0.0f;
    for (int k = 0; k <= 60; ++k) {
        const Matrix44f arm = ArmAt(document, static_cast<f32>(k) / 60.0f);
        lowest = std::min(lowest, arm.data[0][2]);
        CHECK(std::abs(arm.data[3][0] - 1.0f) < 0.05f);
        CHECK(std::abs(arm.data[3][2] - 2.0f) < 0.05f);
    }
    CHECK(lowest < -0.95f);
}

TEST_CASE("a rig stage is left to a game that runs it", "[wem][stages][physics]") {
    Document document = Arm();
    flakes::StagePhysics physics;
    const StageHooks hooks = physics.Hooks();
    Diagnostics report;
    BakeStages(document, ProfileId::Sc2, &hooks, report);
    // No keys on the arm: its body goes out as a record and simulates.
    for (const AnimChannel& channel : document.models[0].animChannels.channels)
        CHECK_FALSE((channel.target.kind == TrackTarget::Kind::Node && channel.target.node == 1));
    CHECK(document.models[0].physics.bodies[1].simulates);
}
