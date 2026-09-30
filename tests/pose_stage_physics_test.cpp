// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// The pose stages' host physics (tools/basic_viewer/export/pose_stage_physics):
// a Ragdoll stage that names a rig builds that rig's bodies and joints, and
// bakes for a game without physics (WEM_PHYSICS_DESIGN.md §7).

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "edit/physics_tune.h"
#include "export/pose_stage_physics.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>

#include <algorithm>
#include <cmath>
#include <optional>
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

// ---- Inherit (EDIT_MODE_PHYSICS_REDESIGN.md §11.2, plan R6) -------------------

namespace {

/// The arm as an Inherit body: kinematic, simulated, taking what its holder does.
void InheritArm(Document& document) {
    PhysicsBody& arm = document.models[0].physics.bodies[1];
    arm.motion = BodyMotion::Kinematic;
    arm.simulates = true;
    arm.inheritDynamic = true;
}

} // namespace

TEST_CASE("an Inherit body does what the body above it does", "[wem][stages][physics]") {
    Document document = Arm();
    InheritArm(document);
    PhysicsSet& physics = document.models[0].physics;
    physics.bodies[0].motion = BodyMotion::Dynamic;
    physics.bodies[0].simulates = true;
    CHECK(flakes::BodyMoves(physics, document.models[0].nodes) == std::vector<u8>{1, 1});
    physics.bodies[0].motion = BodyMotion::Kinematic;
    CHECK(flakes::BodyMoves(physics, document.models[0].nodes) == std::vector<u8>{0, 0});
    // Exempt from the ragdoll, it stays whatever it inherits.
    physics.bodies[0].motion = BodyMotion::Dynamic;
    physics.bodies[1].exemptFromRagdoll = true;
    CHECK(flakes::BodyMoves(physics, document.models[0].nodes) == std::vector<u8>{1, 0});
}

TEST_CASE("an Inherit body under a moving one falls with it", "[wem][stages][physics]") {
    Document document = Arm();
    InheritArm(document);
    PhysicsBody& holder = document.models[0].physics.bodies[0];
    holder.motion = BodyMotion::Dynamic;
    holder.simulates = true;
    flakes::StagePhysics physics;
    const StageHooks hooks = physics.Hooks();
    Diagnostics report;
    BakeStages(document, ProfileId::Wc3Classic, &hooks, report);
    f32 lowest = 0.0f;
    for (int k = 0; k <= 60; ++k)
        lowest = std::min(lowest, ArmAt(document, static_cast<f32>(k) / 60.0f).data[0][2]);
    CHECK(lowest < -0.95f);
}

TEST_CASE("an Inherit body with nothing above it follows the animation", "[wem][stages][physics]") {
    Document document = Arm();
    InheritArm(document);
    PhysicsSet& physics = document.models[0].physics;
    physics.joints.clear();
    physics.bodies.erase(physics.bodies.begin());
    CHECK(flakes::BodyMoves(physics, document.models[0].nodes) == std::vector<u8>{0});
    flakes::StagePhysics stage;
    const StageHooks hooks = stage.Hooks();
    Diagnostics report;
    BakeStages(document, ProfileId::Wc3Classic, &hooks, report);
    for (int k = 0; k <= 60; ++k)
        CHECK(ArmAt(document, static_cast<f32>(k) / 60.0f).data[0][2] > -0.05f);
}

// ---- G-X: the Test (EDIT_MODE_PHYSICS_REDESIGN.md §14, plan R8) --------------

namespace {

/// A ball of radius 1 on a root @p height units up, alone in a rig.
Document Ball(f32 height) {
    Document document;
    document.profiles = {ProfileId::Sc2};
    document.defaultProfile = ProfileId::Sc2;
    Model& model = document.models.emplace_back();
    Node root;
    root.name = "ball";
    root.kind = NodeKind::Bone;
    root.pivot = Vector3f{0, 0, height};
    model.nodes.add(root);
    PhysicsShape sphere;
    sphere.kind = PhysicsShapeKind::Sphere;
    sphere.radius = 1.0f;
    sphere.material.density = 1.0f;
    PhysicsBody body;
    body.id = model.physics.allocateId();
    body.node = 0;
    body.motion = BodyMotion::Dynamic;
    body.shapes = {sphere};
    model.physics.bodies.push_back(body);
    PhysicsRig rig;
    rig.id = model.physics.allocateId();
    rig.bodies = {body.id};
    model.physics.rigs.push_back(rig);
    return document;
}

/// A preview of the ball: each tick the rest pose, stepped as the editor does.
struct Run {
    Document document;
    flakes::StagePhysics physics;
    f32 gravity;
    Pose pose;
    bool first = true;
    f32 drop = 0.0f;

    Run(f32 height, f32 g, std::optional<f32> floor) : document(Ball(height)), gravity(g) {
        physics.SetFloor(floor);
    }
    void Tick(f32 dt) {
        Animator(document, 0).evaluate(Mix{}, pose);
        if (first)
            flakes::DropAndTilt(pose.frame, drop, 0.0f, 0.0f);
        first = false;
        physics.StepPreview(document, 0, 1, document.models[0].physics.rigs[0], gravity, pose, dt);
    }
    Matrix44f Frame() const {
        return pose.frame[0];
    }
};

} // namespace

TEST_CASE("a kick moves the body along it, and turns it when struck off its centre", "[physics][test]") {
    Run straight(10.0f, 0.0f, std::nullopt);
    straight.Tick(1.0f / 60.0f);
    straight.physics.Kick(0, Vector3f{0, 0, 10}, Vector3f{0, 20, 0});
    for (int k = 0; k < 30; ++k)
        straight.Tick(1.0f / 60.0f);
    const Matrix44f moved = straight.Frame();
    CHECK(moved.data[3][1] > 5.0f);
    CHECK(std::abs(moved.data[3][0]) < 0.5f);
    CHECK(std::abs(moved.data[3][2] - 10.0f) < 0.5f);
    // Struck at its top, it turns as well; struck at its centre, it does not.
    Run off(10.0f, 0.0f, std::nullopt);
    off.Tick(1.0f / 60.0f);
    off.physics.Kick(0, Vector3f{0, 0, 11}, Vector3f{0, 20, 0});
    for (int k = 0; k < 30; ++k)
        off.Tick(1.0f / 60.0f);
    CHECK(std::abs(moved.data[2][2] - 1.0f) < 1e-3f);
    CHECK(std::abs(off.Frame().data[2][2] - 1.0f) > 0.01f);
}

TEST_CASE("a dropped run lands later than one that is not", "[physics][test]") {
    const auto landing = [](f32 drop) {
        Run run(10.0f, 9.8f, 0.0f);
        run.drop = drop;
        for (int k = 0; k < 2000; ++k) {
            run.Tick(1.0f / 60.0f);
            if (run.Frame().data[3][2] < 1.2f)
                return k;
        }
        return 2000;
    };
    const int plain = landing(0.0f), dropped = landing(50.0f);
    CHECK(plain < 2000);
    CHECK(dropped > plain);
}

TEST_CASE("a test from a clip plays it on", "[physics][test]") {
    Document document = Arm();
    Model& model = document.models[0];
    AnimChannel channel;
    channel.id = 1;
    channel.target.kind = TrackTarget::Kind::Node;
    channel.target.node = 0;
    channel.target.channel = Channel::Translation;
    channel.valueType = geom::AttrType::F32x3;
    model.animChannels.add(channel);
    SubTrack track;
    track.channel = 1;
    track.times = {0.0f, 1.0f};
    for (const Vector3f& v : {Vector3f{0, 0, 0}, Vector3f{4, 0, 0}}) {
        const u8* bytes = reinterpret_cast<const u8*>(&v);
        track.values.insert(track.values.end(), bytes, bytes + sizeof(v));
    }
    document.clips[0].containers.front().subTracks.push_back(track);
    const Animator animator(document, 0);
    const auto rootAt = [&](const flakes::edit::PhysicsTestOptions& test, f32 seconds) {
        Pose pose;
        animator.evaluate(flakes::edit::TestMix(document, 0, test, seconds), pose);
        return pose.frame[0].data[3][0];
    };
    flakes::edit::PhysicsTestOptions test;
    CHECK(rootAt(test, 0.5f) == Catch::Approx(0.0f).margin(1e-4));
    test.start = flakes::edit::PhysicsTestOptions::Start::DeathClip;
    CHECK(rootAt(test, 0.5f) == Catch::Approx(2.0f).margin(1e-3));
    test.start = flakes::edit::PhysicsTestOptions::Start::Clip;
    test.clip = 0;
    test.startTime = 0.25f;
    CHECK(rootAt(test, 0.5f) == Catch::Approx(3.0f).margin(1e-3));
}

TEST_CASE("half speed covers half the ground in the same ticks", "[physics][test]") {
    const auto travel = [](f32 speed) {
        flakes::edit::PhysicsTestOptions test;
        test.speed = speed;
        Run run(10.0f, 0.0f, std::nullopt);
        run.Tick(flakes::edit::TestStep(1.0f / 60.0f, test));
        run.physics.Kick(0, Vector3f{0, 0, 10}, Vector3f{20, 0, 0});
        for (int k = 0; k < 60; ++k)
            run.Tick(flakes::edit::TestStep(1.0f / 60.0f, test));
        return run.Frame().data[3][0];
    };
    const f32 full = travel(1.0f), half = travel(0.5f);
    REQUIRE(full > 1.0f);
    CHECK(half / full == Catch::Approx(0.5f).margin(0.05f));
}

// ---- Every kind collides (EDIT_MODE_PHYSICS_REDESIGN.md §24.4) -----------------

namespace {

/// One body of @p shape on a root 20 units up, in Warcraft III's units, where
/// a metre is 55 of them, alone in a rig.
Document Dropped(const PhysicsShape& shape) {
    Document document;
    document.profiles = {ProfileId::Wc3Reforged};
    document.defaultProfile = ProfileId::Wc3Reforged;
    Model& model = document.models.emplace_back();
    Node root;
    root.name = "piece";
    root.kind = NodeKind::Bone;
    root.pivot = Vector3f{0, 0, 20};
    model.nodes.add(root);
    PhysicsBody body;
    body.id = model.physics.allocateId();
    body.node = 0;
    body.motion = BodyMotion::Dynamic;
    body.shapes = {shape};
    model.physics.bodies.push_back(body);
    PhysicsRig rig;
    rig.id = model.physics.allocateId();
    rig.bodies = {body.id};
    model.physics.rigs.push_back(rig);
    return document;
}

/// Where the body's node stands after @p seconds falling onto a floor at 0.
f32 HeightAfter(const PhysicsShape& shape, f32 seconds) {
    Document document = Dropped(shape);
    flakes::StagePhysics physics;
    physics.SetFloor(0.0f);
    const f32 gravity = DefaultGravity(GameOf(ProfileId::Wc3Reforged));
    Pose pose;
    for (f32 at = 0.0f; at < seconds; at += 1.0f / 60.0f) {
        Animator(document, 0).evaluate(Mix{}, pose);
        physics.StepPreview(document, 0, 1, document.models[0].physics.rigs[0], gravity, pose, 1.0f / 60.0f);
    }
    return pose.frame[0].data[3][2];
}

PhysicsShape Solid(PhysicsShapeKind kind) {
    PhysicsShape shape;
    shape.kind = kind;
    shape.material.density = 1000.0f;
    return shape;
}

} // namespace

TEST_CASE("every kind but the mesh lands on the floor, however thin or many-pointed", "[physics][test][kinds]") {
    std::vector<std::pair<const char*, PhysicsShape>> shapes;
    PhysicsShape sphere = Solid(PhysicsShapeKind::Sphere);
    sphere.radius = 3.0f;
    shapes.emplace_back("sphere", sphere);
    PhysicsShape capsule = Solid(PhysicsShapeKind::Capsule);
    capsule.radius = 2.0f;
    capsule.points = {Vector3f{-4, 0, 0}, Vector3f{4, 0, 0}};
    shapes.emplace_back("capsule", capsule);
    PhysicsShape box = Solid(PhysicsShapeKind::Box);
    box.halfExtents = {3, 3, 3};
    shapes.emplace_back("box", box);
    // A shield: a tenth of a unit thick, two thousandths of a metre.
    PhysicsShape plate = Solid(PhysicsShapeKind::Box);
    plate.halfExtents = {3, 3, 0.05f};
    shapes.emplace_back("thin box", plate);
    PhysicsShape cylinder = Solid(PhysicsShapeKind::Cylinder);
    cylinder.radius = 3.0f;
    cylinder.length = 6.0f;
    shapes.emplace_back("cylinder", cylinder);
    PhysicsShape disc = cylinder;
    disc.length = 0.1f;
    shapes.emplace_back("thin cylinder", disc);
    PhysicsShape hull = Solid(PhysicsShapeKind::ConvexHull);
    for (const f32 x : {-3.0f, 3.0f})
        for (const f32 y : {-3.0f, 3.0f})
            for (const f32 z : {-2.0f, 2.0f})
                hull.points.push_back(Vector3f{x, y, z});
    shapes.emplace_back("hull", hull);
    PhysicsShape flat = Solid(PhysicsShapeKind::ConvexHull);
    flat.points = {Vector3f{-3, -3, 0}, Vector3f{3, -3, 0}, Vector3f{3, 3, 0}, Vector3f{-3, 3, 0}};
    shapes.emplace_back("flat hull", flat);
    // Sixty-four points on a ball: past the builder's edge budget whole.
    PhysicsShape many = Solid(PhysicsShapeKind::ConvexHull);
    for (int k = 0; k < 64; ++k) {
        const f32 z = 1.0f - 2.0f * (static_cast<f32>(k) + 0.5f) / 64.0f;
        const f32 r = std::sqrt(1.0f - z * z), a = 2.39996323f * static_cast<f32>(k);
        many.points.push_back(Vector3f{r * std::cos(a), r * std::sin(a), z} * 3.0f);
    }
    shapes.emplace_back("64-point hull", many);
    for (const auto& [name, shape] : shapes) {
        INFO(name);
        const f32 height = HeightAfter(shape, 3.0f);
        // Down from 20, and resting on the floor rather than through it.
        CHECK(height < 10.0f);
        CHECK(height > -1.0f);
    }
}

TEST_CASE("a body with nothing to collide follows its bone", "[physics][test][kinds]") {
    PhysicsShape mesh = Solid(PhysicsShapeKind::TriangleMesh);
    mesh.vertices = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}};
    mesh.triangles = {0, 1, 2};
    CHECK(HeightAfter(mesh, 1.0f) == Catch::Approx(20.0f).margin(1e-3));
}

// ---- Forces (EDIT_MODE_PHYSICS_REDESIGN.md §25) ---------------------------------

namespace {

/// A directional field that pushes along +X, everywhere, @p strength a second
/// squared, on @p channels.
ForceFieldPayload PushAlongX(f32 strength, u32 channels) {
    ForceFieldPayload field;
    field.kind = ForceKind::Directional;
    field.volume = ForceVolume::Sphere;
    field.unbounded = true;
    field.strength = strength;
    field.width = 1.0f;
    field.channels = channels;
    // Its +Z along +X.
    field.transform.data[0][0] = 0.0f;
    field.transform.data[0][2] = -1.0f;
    field.transform.data[2][0] = 1.0f;
    field.transform.data[2][2] = 0.0f;
    return field;
}

/// How far along +X the weightless ball goes in half a second, its body on
/// @p channels, with @p field a node of the model and @p world the world's.
f32 Pushed(u32 channels, std::optional<ForceFieldPayload> field, std::vector<flakes::WorldForce> world) {
    Run run(10.0f, 0.0f, std::nullopt);
    Model& model = run.document.models[0];
    model.physics.bodies[0].forceChannels = channels;
    if (field) {
        Node node;
        node.name = "field";
        node.kind = NodeKind::ForceField;
        node.parent = 0;
        node.payload = *field;
        model.nodes.add(std::move(node));
    }
    run.physics.SetWorldForces(std::move(world));
    for (int k = 0; k < 30; ++k)
        run.Tick(1.0f / 60.0f);
    return run.Frame().data[3][0];
}

} // namespace

TEST_CASE("a model's own field pushes its bodies on the channels they share", "[physics][test][forces]") {
    // Half of 10 a second squared times a quarter second squared: 1.25.
    CHECK(Pushed(0x1u, PushAlongX(10.0f, 0x1u), {}) == Catch::Approx(1.25f).margin(0.05f));
    CHECK(Pushed(0x2u, PushAlongX(10.0f, 0x1u), {}) == Catch::Approx(0.0f).margin(1e-4));
    // A field that pushes particles alone leaves the body be.
    ForceFieldPayload particles = PushAlongX(10.0f, 0x1u);
    particles.affectsBodies = false;
    CHECK(Pushed(0x1u, particles, {}) == Catch::Approx(0.0f).margin(1e-4));
    // Another scope is the world's, which the model does not push with.
    ForceFieldPayload scoped = PushAlongX(10.0f, 0x1u);
    scoped.scope = 1;
    CHECK(Pushed(0x1u, scoped, {}) == Catch::Approx(0.0f).margin(1e-4));
}

TEST_CASE("the world's wind pushes the bodies on World Wind alone", "[physics][test][forces]") {
    flakes::WorldForce wind;
    wind.field = PushAlongX(10.0f, 0x10000u);
    wind.field.width = 1.0e4f;
    wind.frame = wind.field.transform;
    CHECK(Pushed(0x10000u, std::nullopt, {wind}) == Catch::Approx(1.25f).margin(0.05f));
    CHECK(Pushed(0x1u, std::nullopt, {wind}) == Catch::Approx(0.0f).margin(1e-4));
}

TEST_CASE("a partial ragdoll swings from a body that plays its clip", "[physics][test][forces]") {
    // The arm alone is the ragdoll; the root's body, outside it, follows a
    // clip that carries it four units along +X.
    Document document = Arm();
    Model& model = document.models[0];
    AnimChannel channel;
    channel.id = 1;
    channel.target.kind = TrackTarget::Kind::Node;
    channel.target.node = 0;
    channel.target.channel = Channel::Translation;
    channel.valueType = geom::AttrType::F32x3;
    model.animChannels.add(channel);
    SubTrack track;
    track.channel = 1;
    track.times = {0.0f, 1.0f};
    for (const Vector3f& v : {Vector3f{0, 0, 0}, Vector3f{4, 0, 0}}) {
        const u8* bytes = reinterpret_cast<const u8*>(&v);
        track.values.insert(track.values.end(), bytes, bytes + sizeof(v));
    }
    document.clips[0].containers.front().subTracks.push_back(track);
    const Animator animator(document, 0);
    flakes::StagePhysics physics;
    physics.SetFloor(std::nullopt);
    f32 lowest = 0.0f;
    for (int k = 0; k <= 60; ++k) {
        const f32 at = static_cast<f32>(k) / 60.0f;
        Mix mix;
        mix.plays.push_back(Play{0, at, 1.0f, false});
        Pose pose;
        animator.evaluate(mix, pose);
        const Matrix44f root = pose.frame[0];
        physics.StepPreview(document, 0, 1, model.physics.rigs[0], 9.8f, pose, k == 0 ? 0.0f : 1.0f / 60.0f);
        // The root plays its clip; the arm hangs from where it has gone.
        CHECK(pose.frame[0].data[3][0] == Catch::Approx(root.data[3][0]).margin(1e-4));
        CHECK(std::abs(pose.frame[1].data[3][0] - (root.data[3][0] + 1.0f)) < 0.1f);
        lowest = std::min(lowest, pose.frame[1].data[0][2]);
    }
    CHECK(lowest < -0.9f);
}

