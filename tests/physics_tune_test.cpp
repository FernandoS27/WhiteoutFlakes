// G-A (EDIT_MODE_PHYSICS_REDESIGN.md §13.6, plan R6): a joint's Pivot & axes.
// Every operation writes both stored frames from one F', so they still meet at
// rest; Flip is the same joint; a turn of F about its own z changes nothing,
// which is why there is no such command; the two axis turns move the axis and
// keep the numbers; and a cone-twist's axis is its bone.
#include "edit/physics_create.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_tune.h"
#include "export/pose_stage_physics.h"
#include "physics_humanoid.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <cmath>
#include <functional>
#include <random>
#include <vector>

using namespace whiteout;
using namespace physics_fixture;
namespace edit = whiteout::flakes::edit;
using edit::JointFrameOp;

namespace {

constexpr f32 kPi = 3.14159265f;

Vector3f RowOf(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

/// @p frame's rows turned @p angle about @p axis, its origin kept: the held
/// body turned about the pivot.
Matrix44f Turned(const Matrix44f& frame, const Vector3f& axis, f32 angle) {
    const Vector3f k = axis.normalized();
    const f32 c = std::cos(angle), s = std::sin(angle);
    Matrix44f out = frame;
    for (int r = 0; r < 3; ++r) {
        const Vector3f v = RowOf(frame, r);
        const Vector3f t = v * c + cross(k, v) * s + k * (k.dot(v) * (1.0f - c));
        out.data[r][0] = t.x;
        out.data[r][1] = t.y;
        out.data[r][2] = t.z;
    }
    return out;
}

struct Turn {
    Vector3f axis;
    f32 angle;
};

std::vector<Turn> Turns(u32 count) {
    std::mt19937 random(20260929u);
    std::uniform_real_distribution<f32> unit(-1.0f, 1.0f);
    std::vector<Turn> turns;
    while (turns.size() < count) {
        const Vector3f axis{unit(random), unit(random), unit(random)};
        if (axis.length() > 0.2f)
            turns.push_back({axis, unit(random) * kPi});
    }
    return turns;
}

/// Whether each of @p turns of the held body is within @p joint's limits;
/// 2 for one too near a limit to call.
std::vector<u8> Allowed(const Model& model, const PhysicsJoint& joint, const std::vector<Turn>& turns) {
    const Matrix44f a = edit::JointFrame(model, joint, true), b = edit::JointFrame(model, joint, false);
    std::vector<u8> out;
    for (const Turn& turn : turns) {
        const edit::JointPose pose = edit::JointPoseOf(a, Turned(b, turn.axis, turn.angle));
        const bool near = std::abs(pose.twist - joint.lower) < 2e-3f || std::abs(pose.twist - joint.upper) < 2e-3f ||
                          std::abs(pose.swing - joint.cone) < 2e-3f;
        out.push_back(near ? 2 : edit::PastLimits(joint, pose, 0.0f) ? 0 : 1);
    }
    return out;
}

/// The same answer wherever both could call it, and both answers met.
void SameAllowed(const std::vector<u8>& before, const std::vector<u8>& after) {
    REQUIRE(before.size() == after.size());
    u32 differ = 0, in = 0, out = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i] == 2 || after[i] == 2)
            continue;
        differ += before[i] != after[i] ? 1 : 0;
        in += before[i] == 1 ? 1 : 0;
        out += before[i] == 0 ? 1 : 0;
    }
    CHECK(differ == 0);
    CHECK(in > 0);
    CHECK(out > 0);
}

struct Ragdolled {
    Document document = Humanoid();
    Ragdolled() {
        REQUIRE_FALSE(edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
    }
    const Model& Get() const {
        return document.models[0];
    }
    /// The joint holding the body on @p node.
    PhysicsJoint Above(u32 node) const {
        const PhysicsBody* body = Get().physics.firstBodyOn(node);
        REQUIRE(body != nullptr);
        for (const PhysicsJoint& joint : Get().physics.joints)
            if (joint.bodyB == body->id)
                return joint;
        FAIL("no joint above");
        return {};
    }
};

} // namespace

TEST_CASE("every Pivot & axes operation leaves the frames meeting at rest", "[physics][tune]") {
    const Ragdolled rig;
    u32 ran = 0;
    for (const PhysicsJoint& joint : rig.Get().physics.joints)
        for (u32 op = 0; op < static_cast<u32>(JointFrameOp::Count); ++op) {
            PhysicsJoint changed = joint;
            if (!edit::Reframe(rig.Get(), changed, static_cast<JointFrameOp>(op)))
                continue;
            ++ran;
            INFO("joint " << joint.id << " op " << op);
            const auto [degrees, units] = edit::FramesDisagree(rig.Get(), changed);
            CHECK(degrees < 0.05f);
            CHECK(units < 1e-3f);
        }
    CHECK(ran > 0);
}

TEST_CASE("Flip is the same joint", "[physics][tune]") {
    const Ragdolled rig;
    const std::vector<Turn> turns = Turns(600);
    for (const u32 node : {kShinL, kThighL}) {
        const PhysicsJoint before = rig.Above(node);
        INFO("kind " << static_cast<int>(before.kind));
        PhysicsJoint after = before;
        REQUIRE(edit::Reframe(rig.Get(), after, JointFrameOp::Flip));
        CHECK(after.lower == -before.upper);
        CHECK(after.upper == -before.lower);
        // The axis reversed, the pivot where it was.
        CHECK(RowOf(edit::JointFrame(rig.Get(), after), 2).dot(RowOf(edit::JointFrame(rig.Get(), before), 2)) < -0.99f);
        SameAllowed(Allowed(rig.Get(), before, turns), Allowed(rig.Get(), after, turns));
    }
}

TEST_CASE("a turn of F about its own z changes nothing, so there is no command for it", "[physics][tune]") {
    const Ragdolled rig;
    const std::vector<Turn> turns = Turns(600);
    for (const u32 node : {kShinL, kThighL}) {
        const PhysicsJoint before = rig.Above(node);
        const Matrix44f frame = edit::JointFrame(rig.Get(), before);
        PhysicsJoint turned = before;
        edit::fit::PlaceJoint(turned, rig.Get().nodes, Turned(frame, RowOf(frame, 2), 0.64f),
                              rig.Get().physics.body(before.bodyA)->node, rig.Get().physics.body(before.bodyB)->node);
        SameAllowed(Allowed(rig.Get(), before, turns), Allowed(rig.Get(), turned, turns));
    }
}

TEST_CASE("the two axis turns move the axis and keep the numbers", "[physics][tune]") {
    const Ragdolled rig;
    const PhysicsJoint knee = rig.Above(kShinL);
    REQUIRE(knee.kind == JointKind::Revolute);
    const Vector3f axis = RowOf(edit::JointFrame(rig.Get(), knee), 2).normalized();
    for (const JointFrameOp op : {JointFrameOp::TurnAboutBone, JointFrameOp::TurnAboutUp}) {
        PhysicsJoint turned = knee;
        REQUIRE(edit::Reframe(rig.Get(), turned, op));
        CHECK(std::abs(RowOf(edit::JointFrame(rig.Get(), turned), 2).normalized().dot(axis)) < 0.1f);
        CHECK(turned.lower == knee.lower);
        CHECK(turned.upper == knee.upper);
        CHECK(turned.cone == knee.cone);
    }
}

TEST_CASE("a cone-twist's axis is its bone, so turning it about the bone is refused", "[physics][tune]") {
    Ragdolled rig;
    const PhysicsJoint hip = rig.Above(kThighL);
    REQUIRE(hip.kind == JointKind::ConeTwist);
    CHECK(edit::CanReframe(rig.Get(), hip, JointFrameOp::TurnAboutBone) != nullptr);
    const u32 ids[] = {hip.id};
    CHECK(edit::ReframeJoints(rig.document, 0, ids, JointFrameOp::TurnAboutBone).empty());
}

TEST_CASE("a Pivot & axes command is a hand edit, Reset to rig hands it back", "[physics][tune]") {
    Ragdolled rig;
    const PhysicsJoint knee = rig.Above(kShinL);
    const u32 ids[] = {knee.id};
    const Document before = rig.document;
    const edit::PhysicsEdit flipped = edit::ReframeJoints(rig.document, 0, ids, JointFrameOp::Flip);
    REQUIRE_FALSE(flipped.empty());
    CHECK(rig.Get().physics.joint(knee.id)->locked);
    // One entry, to the byte both ways.
    const Document after = rig.document;
    edit::Undo(rig.document, flipped, 0);
    CHECK(SameReflected(rig.document, before));
    edit::Redo(rig.document, flipped, 0);
    CHECK(SameReflected(rig.document, after));
    REQUIRE_FALSE(edit::ReframeJoints(rig.document, 0, ids, JointFrameOp::ResetToRig).empty());
    CHECK_FALSE(rig.Get().physics.joint(knee.id)->locked);
    REQUIRE_FALSE(edit::ApplyRangeTo(rig.document, 0, ids, edit::RangePreset::Stiff).empty());
    CHECK(rig.Get().physics.joint(knee.id)->locked);
}

// ---- G-ST: a body's State and material (§11.2) ------------------------------

TEST_CASE("a body's State is the four fields the driver reads", "[physics][tune]") {
    using edit::BodyState;
    for (const BodyState state : {BodyState::Dynamic, BodyState::Follows, BodyState::Static, BodyState::Inherit}) {
        PhysicsBody body;
        body.exemptFromRagdoll = true; // its own checkbox: a State leaves it be
        edit::SetBodyState(body, state);
        CHECK(edit::BodyStateOf(body) == state);
        CHECK(body.exemptFromRagdoll);
    }
    PhysicsBody odd;
    odd.motion = BodyMotion::Static;
    odd.simulates = true;
    CHECK(edit::BodyStateOf(odd) == BodyState::Custom);
}

TEST_CASE("a preset writes its values, its id and the sc2 block", "[physics][tune]") {
    PhysicsBody body;
    body.shapes.resize(2);
    REQUIRE_FALSE(body.sc2);
    edit::ApplyPreset(body, 7);
    const PhysicsMaterialPreset& preset = Sc2PhysicsMaterials()[7];
    REQUIRE(body.sc2);
    CHECK(body.sc2->physicsMaterial == 7);
    for (const PhysicsShape& shape : body.shapes) {
        CHECK(shape.material.density == preset.material.density);
        CHECK(shape.material.friction == preset.material.friction);
        CHECK(shape.material.restitution == preset.material.restitution);
    }
    CHECK(body.linearDamping == preset.linearDamping);
    CHECK(body.angularDamping == preset.angularDamping);
}

// ---- G-L: limits from animation (§13.10) --------------------------------------

namespace {

/// A clip of @p seconds turning @p node about @p axis from 0 to @p degrees.
void Swing(Document& document, u32 node, Vector3f axis, f32 degrees, f32 seconds) {
    Model& model = document.models[0];
    AnimChannel channel;
    channel.id = static_cast<u32>(model.animChannels.channels.size()) + 1;
    channel.target.kind = TrackTarget::Kind::Node;
    channel.target.node = node;
    channel.target.channel = Channel::Rotation;
    channel.valueType = geom::AttrType::F32x4;
    model.animChannels.add(channel);
    Clip clip;
    clip.name = "Swing";
    clip.model = 0;
    clip.duration = seconds;
    SubTrack track;
    track.channel = channel.id;
    const Vector3f k = axis.normalized();
    for (int s = 0; s <= 4; ++s) {
        const f32 half = 0.5f * degrees * (kPi / 180.0f) * static_cast<f32>(s) / 4.0f;
        const Quaternion q{k.x * std::sin(half), k.y * std::sin(half), k.z * std::sin(half), std::cos(half)};
        track.times.push_back(seconds * static_cast<f32>(s) / 4.0f);
        const u8* bytes = reinterpret_cast<const u8*>(&q);
        track.values.insert(track.values.end(), bytes, bytes + sizeof(q));
    }
    clip.containers.emplace_back().subTracks.push_back(track);
    document.clips.push_back(clip);
}

/// Every pose of every clip at 30 Hz, and the rest, as @p joint reads it.
std::vector<edit::JointPose> Poses(const Document& document, const PhysicsJoint& joint) {
    const Model& model = document.models[0];
    const u32 a = model.physics.body(joint.bodyA)->node, b = model.physics.body(joint.bodyB)->node;
    const Animator animator(document, 0);
    std::vector<edit::JointPose> out;
    Pose pose;
    animator.evaluate(Mix{}, pose);
    out.push_back(edit::JointPoseOf(joint.frameA * pose.frame[a], joint.frameB * pose.frame[b]));
    for (u32 c = 0; c < document.clips.size(); ++c)
        for (int s = 0; s <= 30; ++s) {
            Mix mix;
            mix.plays.push_back(Play{c, document.clips[c].duration * static_cast<f32>(s) / 30.0f, 1.0f, false});
            animator.evaluate(mix, pose);
            out.push_back(edit::JointPoseOf(joint.frameA * pose.frame[a], joint.frameB * pose.frame[b]));
        }
    return out;
}

} // namespace

TEST_CASE("limits from animation hold every pose by the margin", "[physics][tune]") {
    Ragdolled rig;
    Swing(rig.document, kShinL, {0, 1, 0}, 70.0f, 1.0f);
    Swing(rig.document, kThighL, {1, 0, 0}, 40.0f, 1.0f);
    const PhysicsJoint knee = rig.Above(kShinL), hip = rig.Above(kThighL);
    const u32 ids[] = {knee.id, hip.id, rig.Above(kHead).id};
    constexpr f32 margin = 10.0f * kPi / 180.0f;
    edit::TuneReport report;
    REQUIRE_FALSE(edit::LimitsFromAnimation(rig.document, 0, ids, {}, margin, &report).empty());
    CHECK(report.changed >= 2);
    for (const u32 id : {knee.id, hip.id}) {
        const PhysicsJoint& joint = *rig.Get().physics.joint(id);
        INFO("joint " << id);
        CHECK(joint.locked);
        if (joint.kind == JointKind::ConeTwist) {
            CHECK(joint.cone >= edit::kMinCone);
            CHECK(joint.cone <= edit::kMaxCone);
        }
        f32 low = 1e9f, high = -1e9f;
        for (const edit::JointPose& pose : Poses(rig.document, joint)) {
            CHECK(pose.twist >= joint.lower + margin - 1e-3f);
            CHECK(pose.twist <= joint.upper - margin + 1e-3f);
            if (joint.kind == JointKind::ConeTwist && joint.cone < edit::kMaxCone)
                CHECK(pose.swing <= joint.cone - margin + 1e-3f);
            low = std::min(low, pose.twist);
            high = std::max(high, pose.twist);
        }
        // Tight: the range is the motion and the margin, no more.
        CHECK(std::abs(joint.lower - (low - margin)) < 0.02f);
        CHECK(std::abs(joint.upper - (high + margin)) < 0.02f);
    }
    // The knee moved: its range is the swing, not the rest alone.
    CHECK(rig.Get().physics.joint(knee.id)->upper - rig.Get().physics.joint(knee.id)->lower > 60.0f * kPi / 180.0f);
}

// ---- G-T: balance, overlaps, Symmetric, the lock audit (§13.7-§13.9, §8.7) ------

TEST_CASE("Balance masses keeps each held body between a tenth of its holder and its holder", "[physics][tune]") {
    Ragdolled rig;
    PhysicsSet& physics = rig.document.models[0].physics;
    for (PhysicsShape& shape : physics.body(physics.firstBodyOn(kHandL)->id)->shapes)
        shape.material.density *= 0.0001f;
    for (PhysicsShape& shape : physics.body(physics.firstBodyOn(kHead)->id)->shapes)
        shape.material.density *= 1000.0f;
    const std::vector<u32> bodies = physics.rigs.front().bodies;
    REQUIRE_FALSE(edit::BalanceMasses(rig.document, 0, bodies).empty());
    for (const PhysicsJoint& joint : physics.joints) {
        const f32 holding = edit::fit::MassOf(rig.Get().nodes, *physics.body(joint.bodyA));
        const f32 carried = edit::fit::MassOf(rig.Get().nodes, *physics.body(joint.bodyB));
        INFO("joint " << joint.id);
        CHECK(carried >= holding * 0.1f * 0.999f);
        CHECK(carried <= holding * 1.001f);
    }
    // Only density moved: every shape where it was.
    Ragdolled fresh;
    for (const PhysicsBody& body : physics.bodies)
        CHECK(body.shapes.front().radius == fresh.Get().physics.body(body.id)->shapes.front().radius);
}

TEST_CASE("Clear overlaps parts what it can and reports what it cannot", "[physics][tune]") {
    Ragdolled rig;
    PhysicsSet& physics = rig.document.models[0].physics;
    const u32 left = physics.firstBodyOn(kThighL)->id, right = physics.firstBodyOn(kThighR)->id;
    physics.body(left)->shapes.front().radius = 10.0f;
    const std::vector<u32> bodies = physics.rigs.front().bodies;
    edit::TuneReport report;
    REQUIRE_FALSE(edit::ClearOverlaps(rig.document, 0, bodies, &report).empty());
    CHECK(report.changed >= 1);
    const f32 gap = 0.01f * edit::fit::Figure(rig.Get()).height;
    const auto [la, lb] = edit::fit::AxisOf(rig.Get(), *physics.body(left));
    const auto [ra, rb] = edit::fit::AxisOf(rig.Get(), *physics.body(right));
    const auto [p, q] = edit::fit::Closest(la, lb, ra, rb);
    CHECK((p - q).length() - physics.body(left)->shapes.front().radius - physics.body(right)->shapes.front().radius >=
          gap - 1e-3f);
    // Two boxes no radius parts.
    Ragdolled boxes;
    PhysicsSet& boxed = boxes.document.models[0].physics;
    for (const u32 node : {kThighL, kThighR}) {
        PhysicsShape& shape = boxed.body(boxed.firstBodyOn(node)->id)->shapes.front();
        shape = edit::fit::ChangeShapeKind(shape, PhysicsShapeKind::Box);
        shape.halfExtents = shape.halfExtents * 4.0f;
    }
    edit::TuneReport left_;
    edit::ClearOverlaps(boxes.document, 0, boxed.rigs.front().bodies, &left_);
    CHECK_FALSE(left_.left.empty());
}

TEST_CASE("Symmetric writes the mirror side in the same entry, locked or not", "[physics][tune]") {
    Ragdolled rig;
    PhysicsSet& physics = rig.document.models[0].physics;
    const u32 left = physics.firstBodyOn(kUpperArmL)->id, right = physics.firstBodyOn(kUpperArmR)->id;
    physics.body(right)->locked = true;
    const Document before = rig.document;
    edit::PhysicsState state = edit::CapturePhysics(rig.document, 0);
    physics.body(left)->shapes.front().radius *= 1.5f;
    edit::PhysicsEdit made = edit::FinishPhysics(rig.document, 0, std::move(state));
    edit::PhysicsViewOptions view;
    view.symmetric = true;
    edit::SymmetricCommit(rig.document, 0, view, made);
    CHECK(physics.body(right)->shapes.front().radius ==
          Catch::Approx(physics.body(left)->shapes.front().radius).epsilon(1e-4));
    // One entry: its undo takes both sides back, and its redo brings both.
    const Document after = rig.document;
    edit::Undo(rig.document, made, 0);
    CHECK(SameReflected(rig.document, before));
    edit::Redo(rig.document, made, 0);
    CHECK(SameReflected(rig.document, after));
    // Off, the partner is left.
    Ragdolled plain;
    PhysicsSet& alone = plain.document.models[0].physics;
    edit::PhysicsState again = edit::CapturePhysics(plain.document, 0);
    const f32 kept = alone.firstBodyOn(kUpperArmR)->shapes.front().radius;
    alone.body(alone.firstBodyOn(kUpperArmL)->id)->shapes.front().radius *= 1.5f;
    edit::PhysicsEdit single = edit::FinishPhysics(plain.document, 0, std::move(again));
    edit::SymmetricCommit(plain.document, 0, edit::PhysicsViewOptions{}, single);
    CHECK(alone.firstBodyOn(kUpperArmR)->shapes.front().radius == kept);
    // An entry that changed nothing holds no capture: read as one, every body
    // and joint would count as new and be mirrored, and its undo would write
    // the empty set it holds. A verb with nothing to do hands back such an entry.
    Ragdolled still;
    const Document untouched = still.document;
    edit::PhysicsEdit none;
    edit::SymmetricCommit(still.document, 0, view, none);
    CHECK(none.empty());
    CHECK(SameReflected(still.document, untouched));
}

TEST_CASE("every hand edit locks, and a Fit to the skin hands it back", "[physics][tune]") {
    // The lock audit (§8.7): each verb that states a record by hand.
    using Verb = std::function<edit::PhysicsEdit(Document&, u32 body, u32 joint)>;
    const std::vector<std::pair<const char*, Verb>> verbs = {
        {"change shape", [](Document& d, u32 b, u32) { return edit::ChangeShape(d, 0, b, 0, PhysicsShapeKind::Box); }},
        {"add shape", [](Document& d, u32 b, u32) { return edit::AddShape(d, 0, b, PhysicsShapeKind::Sphere); }},
        {"grow", [](Document& d, u32 b, u32) { const u32 ids[] = {b}; return edit::ScaleShapes(d, 0, ids, 1.1f); }},
        {"to bone length", [](Document& d, u32 b, u32) { const u32 ids[] = {b}; return edit::FitToBoneLength(d, 0, ids); }},
        {"kind", [](Document& d, u32, u32 j) { const u32 ids[] = {j}; return edit::RetypeJoints(d, 0, ids, JointKind::Spherical); }},
        {"range", [](Document& d, u32, u32 j) { const u32 ids[] = {j}; return edit::ApplyRangeTo(d, 0, ids, edit::RangePreset::Loose); }},
        {"pivot", [](Document& d, u32, u32 j) { const u32 ids[] = {j}; return edit::ReframeJoints(d, 0, ids, JointFrameOp::PivotOnParent); }},
        {"from animation", [](Document& d, u32, u32 j) { const u32 ids[] = {j}; return edit::LimitsFromAnimation(d, 0, ids, {}, 0.2f); }},
    };
    for (const auto& [name, verb] : verbs) {
        INFO(name);
        Ragdolled rig;
        const u32 body = rig.Get().physics.firstBodyOn(kForearmL)->id;
        const u32 joint = rig.Above(kForearmL).id;
        REQUIRE_FALSE(verb(rig.document, body, joint).empty());
        const bool locked = rig.Get().physics.body(body)->locked || rig.Get().physics.joint(joint)->locked;
        CHECK(locked);
    }
    Ragdolled rig;
    const u32 body = rig.Get().physics.firstBodyOn(kForearmL)->id;
    const u32 ids[] = {body};
    REQUIRE_FALSE(edit::ScaleShapes(rig.document, 0, ids, 1.3f).empty());
    REQUIRE_FALSE(edit::FitShapes(rig.document, 0, ids).empty());
    CHECK_FALSE(rig.Get().physics.body(body)->locked);
}

TEST_CASE("a joint's frame typed in places it, its two frames meeting", "[physics][tune]") {
    Ragdolled rig;
    const PhysicsJoint knee = rig.Above(kShinL);
    Matrix44f typed = Turned(knee.frameA, Vector3f{0, 0, 1}, 0.4f);
    typed.data[3][0] += 1.0f;
    typed.data[3][2] -= 2.0f;
    REQUIRE_FALSE(edit::SetJointFrame(rig.document, 0, knee.id, typed).empty());
    const PhysicsJoint& placed = *rig.Get().physics.joint(knee.id);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c)
            CHECK(placed.frameA.data[r][c] == Catch::Approx(typed.data[r][c]).margin(1e-4));
    const auto [degrees, units] = edit::FramesDisagree(rig.Get(), placed);
    CHECK(degrees < 0.05f);
    CHECK(units < 1e-3f);
    CHECK(placed.locked);
}

TEST_CASE("the gizmo's scale sizes a shape, never its frame", "[physics][tune]") {
    const Vector3f s{2.0f, 1.0f, 3.0f};
    PhysicsShape sphere;
    sphere.kind = PhysicsShapeKind::Sphere;
    sphere.radius = 1.0f;
    edit::ScaleShape(sphere, s);
    CHECK(sphere.radius == Catch::Approx(3.0f));
    PhysicsShape box;
    box.kind = PhysicsShapeKind::Box;
    box.halfExtents = {1, 1, 1};
    edit::ScaleShape(box, s);
    CHECK(box.halfExtents.x == Catch::Approx(2.0f));
    CHECK(box.halfExtents.y == Catch::Approx(1.0f));
    CHECK(box.halfExtents.z == Catch::Approx(3.0f));
    PhysicsShape cylinder;
    cylinder.kind = PhysicsShapeKind::Cylinder;
    cylinder.radius = 1.0f;
    cylinder.length = 2.0f;
    edit::ScaleShape(cylinder, s);
    CHECK(cylinder.radius == Catch::Approx(2.0f));
    CHECK(cylinder.length == Catch::Approx(6.0f));
    PhysicsShape hull;
    hull.kind = PhysicsShapeKind::ConvexHull;
    hull.points = {Vector3f{1, 1, 1}, Vector3f{-1, 0, 2}};
    edit::ScaleShape(hull, s);
    CHECK(hull.points[0].x == Catch::Approx(2.0f));
    CHECK(hull.points[1].z == Catch::Approx(6.0f));
    for (const PhysicsShape* shape : {&sphere, &box, &cylinder, &hull})
        CHECK(SameReflected(shape->transform, Matrix44f::identity()));
}

TEST_CASE("StarCraft II's scale goes into a shape's rows, read as the game reads them", "[physics][tune][sc2]") {
    const auto rows = [](const PhysicsShape& shape) {
        const auto length = [&](int r) {
            return Vector3f{shape.transform.data[r][0], shape.transform.data[r][1], shape.transform.data[r][2]}.length();
        };
        return Vector3f{length(0), length(1), length(2)};
    };
    const Vector3f s{2.0f, 1.0f, 3.0f};
    PhysicsShape box;
    box.kind = PhysicsShapeKind::Box;
    box.halfExtents = {1, 1, 1};
    edit::ScaleShapeRows(box, s);
    CHECK(rows(box).x == Catch::Approx(2.0f));
    CHECK(rows(box).y == Catch::Approx(1.0f));
    CHECK(rows(box).z == Catch::Approx(3.0f));
    CHECK(box.halfExtents.x == Catch::Approx(1.0f));
    // Round, so evenly by the axis that moved most.
    PhysicsShape sphere;
    sphere.kind = PhysicsShapeKind::Sphere;
    sphere.radius = 1.0f;
    edit::ScaleShapeRows(sphere, s);
    CHECK(rows(sphere).y == Catch::Approx(3.0f));
    // A capsule's radius is its first row alone, so the second goes with it.
    PhysicsShape capsule;
    capsule.kind = PhysicsShapeKind::Capsule;
    capsule.radius = 1.0f;
    capsule.length = 2.0f;
    edit::ScaleShapeRows(capsule, s);
    CHECK(rows(capsule).x == Catch::Approx(2.0f));
    CHECK(rows(capsule).y == Catch::Approx(2.0f));
    CHECK(rows(capsule).z == Catch::Approx(3.0f));
    // A hull's rows are read only for their longest: its points take the scale.
    PhysicsShape hull;
    hull.kind = PhysicsShapeKind::ConvexHull;
    hull.points = {Vector3f{1, 1, 1}};
    edit::ScaleShapeRows(hull, s);
    CHECK(hull.points[0].z == Catch::Approx(3.0f));
    CHECK(SameReflected(hull.transform, Matrix44f::identity()));

    // On a bone scaled 1 x 2 x 4, neither round shape can be squashed: the
    // bone gives its least, the capsule its first row, the sphere its longest.
    const Vector3f bone{1.0f, 2.0f, 4.0f};
    CHECK(flakes::RoundShapeScale(capsule, bone) == Catch::Approx(2.0f));
    CHECK(flakes::RoundShapeScale(sphere, bone) == Catch::Approx(3.0f));
}

// ---- StarCraft II (EDIT_MODE_SC2_PHYSICS_PLAN.md S8d) ------------------------

TEST_CASE("a shipped StarCraft II body reads Dynamic and keeps its creation type", "[physics][tune][sc2]") {
    using edit::BodyState;
    PhysicsSet physics;
    PhysicsBody& body = physics.bodies.emplace_back();
    body.id = physics.allocateId();
    // Created kinematic (`simulationType` 1), as nearly every shipped body is.
    body.motion = BodyMotion::Kinematic;
    body.simulates = true;
    CHECK(edit::BodyStateOf(physics, body, Game::StarCraft) == BodyState::Dynamic);
    CHECK(edit::BodyStateOf(physics, body, Game::Warcraft) == BodyState::Custom);
    for (const BodyState state : {BodyState::Follows, BodyState::Inherit, BodyState::Dynamic}) {
        edit::SetBodyState(physics, body, state, Game::StarCraft);
        CHECK(edit::BodyStateOf(physics, body, Game::StarCraft) == state);
        CHECK(body.motion == BodyMotion::Kinematic);
    }
    edit::SetBodyState(physics, body, BodyState::Static, Game::StarCraft);
    CHECK(body.motion == BodyMotion::Static);
    edit::SetBodyState(physics, body, BodyState::Dynamic, Game::StarCraft);
    CHECK(body.motion == BodyMotion::Kinematic);
    CHECK(body.simulates);
    // A ragdoll's member keeps the editor's table.
    physics.rigs.emplace_back().bodies.push_back(body.id);
    CHECK_FALSE(edit::SwitchesItself(physics, body, Game::StarCraft));
    edit::SetBodyState(physics, body, BodyState::Dynamic, Game::StarCraft);
    CHECK(body.motion == BodyMotion::Dynamic);
}

TEST_CASE("StarCraft II is offered what its format carries, and refuses the rest", "[physics][tune][sc2]") {
    const edit::PhysicsOffers sc2 = edit::OffersFor(ProfileId::Sc2);
    CHECK(sc2.Joint(JointKind::ConeTwist));
    CHECK(sc2.Joint(JointKind::Weld));
    CHECK_FALSE(sc2.Joint(JointKind::Prismatic));
    CHECK_FALSE(sc2.Joint(JointKind::Distance));
    CHECK_FALSE(sc2.motors);
    CHECK_FALSE(sc2.jointBreaking);
    CHECK_FALSE(sc2.planeColliders);
    CHECK(edit::OffersFor(ProfileId::Heroes).jointKinds == sc2.jointKinds);
    const edit::PhysicsOffers wc3 = edit::OffersFor(ProfileId::Wc3Reforged);
    CHECK(wc3.Joint(JointKind::Prismatic));
    CHECK(wc3.motors);
    CHECK(wc3.jointBreaking);
    CHECK(wc3.planeColliders);
    CHECK(edit::OffersFor(ProfileId::Wow).motors);
    CHECK_FALSE(edit::OffersFor(ProfileId::Wow).jointBreaking);

    Ragdolled rig;
    const std::vector<u32> joints{rig.Get().physics.joints.front().id};
    const edit::PhysicsEdit prismatic = edit::RetypeJoints(rig.document, 0, joints, JointKind::Prismatic);
    REQUIRE_FALSE(prismatic.empty());
    CHECK_FALSE(edit::OfferRefusal(ProfileId::Sc2, prismatic).empty());
    CHECK(edit::OfferRefusal(ProfileId::Wc3Reforged, prismatic).empty());
    // A joint that was Prismatic already is no edit's to refuse.
    const edit::PhysicsEdit again = edit::RetypeJoints(rig.document, 0, joints, JointKind::Prismatic);
    CHECK(edit::OfferRefusal(ProfileId::Sc2, again).empty());
}

// ---- G-M4b (EDIT_MODE_PHYSICS_MODES_PLAN.md §8): the Test's Loop ----------

TEST_CASE("G-M4b the Test's Loop plays a looping clip round, and holds one played once", "[physics][tune][modes]") {
    Document document = Humanoid();
    Swing(document, kShinL, {0, 1, 0}, 70.0f, 1.0f);
    const u32 clip = static_cast<u32>(document.clips.size() - 1);
    document.clips[clip].looping = true;
    edit::PhysicsTestOptions test;
    test.start = edit::PhysicsTestOptions::Start::Clip;
    test.clip = clip;
    const Animator animator(document, 0);
    const auto shin = [&](f32 seconds) {
        Pose pose;
        animator.evaluate(edit::TestMix(document, 0, test, seconds), pose);
        return pose.frame[kShinL];
    };
    const auto same = [](const Matrix44f& a, const Matrix44f& b) {
        f32 worst = 0.0f;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                worst = std::max(worst, std::abs(a.data[r][c] - b.data[r][c]));
        return worst < 1e-4f;
    };
    // Looping: a time and that time a length on are one pose.
    CHECK(same(shin(0.3f), shin(1.3f)));
    // Off, it holds its last frame.
    test.loop = false;
    CHECK(same(shin(1.3f), shin(1.0f)));
    CHECK_FALSE(same(shin(1.3f), shin(0.3f)));
    // A clip played once holds whatever Loop says.
    test.loop = true;
    document.clips[clip].looping = false;
    CHECK(same(shin(1.3f), shin(1.0f)));
}

TEST_CASE("G-M4 the strike shoves a figure by the same share of its height in either game", "[physics][tune][modes]") {
    const Document wc3 = Humanoid();
    // The same figure as a StarCraft II file has it: a hundredth of the size,
    // in its own numbers.
    Document sc2 = Humanoid();
    sc2.declare(ProfileId::Sc2);
    sc2.defaultProfile = ProfileId::Sc2;
    for (Node& node : sc2.models[0].nodes.nodes)
        node.pivot = node.pivot * 0.01f;
    for (Vector3f& v : sc2.models[0].meshes[0].attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        v = v * 0.01f;
    const auto height = [](const Document& document) {
        f32 low = 1e30f, high = -1e30f;
        for (const Vector3f& v :
             document.models[0].meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
            low = std::min(low, v.z);
            high = std::max(high, v.z);
        }
        return high - low;
    };
    const edit::PhysicsTestOptions test;
    const Vector3f along{0.6f, 0.0f, 0.8f};
    const f32 inWc3 = edit::StrikeVelocity(wc3, test, along).length() / height(wc3);
    const f32 inSc2 = edit::StrikeVelocity(sc2, test, along).length() / height(sc2);
    CHECK(inSc2 == Catch::Approx(inWc3).epsilon(1e-4));
    // Along the ray it was struck by.
    CHECK((edit::StrikeVelocity(sc2, test, along).normalized() - along).length() < 1e-5f);
}

// ---- G-M5b (EDIT_MODE_PHYSICS_MODES_PLAN.md §9): a body moved into a ragdoll and back --

TEST_CASE("G-M5b a StarCraft II body moved into a ragdoll and back starts and switches as it did",
          "[physics][tune][sc2][modes]") {
    Ragdolled rig;
    Document& document = rig.document;
    document.declare(ProfileId::Sc2);
    document.defaultProfile = ProfileId::Sc2;
    Model& model = document.models[0];
    // As an .m3 import has them: no ragdoll, each body by its own switch; one
    // that follows its animation, one on from the start, both kinematic.
    model.physics.rigs.clear();
    PhysicsBody& follows = *model.physics.body(model.physics.firstBodyOn(kShinL)->id);
    PhysicsBody& onAlways = *model.physics.body(model.physics.firstBodyOn(kThighL)->id);
    follows.motion = onAlways.motion = BodyMotion::Kinematic;
    follows.simulates = false;
    onAlways.simulates = true;
    const u32 a = follows.id, b = onAlways.id;
    Clip stand;
    stand.name = "Stand";
    stand.model = 0;
    stand.duration = 1.0f;
    document.clips.push_back(stand);
    const u32 clip = static_cast<u32>(document.clips.size() - 1);
    const auto reads = [&] {
        const PhysicsSet& physics = document.models[0].physics;
        return std::pair{edit::BodyStateOf(physics, *physics.body(a), Game::StarCraft),
                         edit::BodyStateOf(physics, *physics.body(b), Game::StarCraft)};
    };
    const auto switches = [&] {
        std::vector<BodySwitch> out;
        SwitchReader(document, 0, clip, SwitchScope::Clip).read(0.5f, {}, out);
        const PhysicsSet& physics = document.models[0].physics;
        u32 ia = 0, ib = 0;
        for (u32 i = 0; i < physics.bodies.size(); ++i) {
            ia = physics.bodies[i].id == a ? i : ia;
            ib = physics.bodies[i].id == b ? i : ib;
        }
        return std::pair{out[ia].active, out[ib].active};
    };
    const auto read = reads();
    const auto switched = switches();
    REQUIRE(read == std::pair{edit::BodyState::Follows, edit::BodyState::Dynamic});
    REQUIRE(switched == std::pair{false, true});
    // Into an Always ragdoll: every edit ends in FinishPhysics, which restates
    // what it moved.
    edit::PhysicsState before = edit::CapturePhysics(document, 0);
    PhysicsRig always;
    always.id = document.models[0].physics.allocateId();
    always.name = "Tail";
    always.start = RigStart::Always;
    always.bodies = {a, b};
    document.models[0].physics.rigs.push_back(always);
    REQUIRE_FALSE(edit::FinishPhysics(document, 0, std::move(before)).empty());
    CHECK(reads() == read);
    CHECK(switches() == switched);
    // And out again.
    before = edit::CapturePhysics(document, 0);
    document.models[0].physics.rigs.clear();
    REQUIRE_FALSE(edit::FinishPhysics(document, 0, std::move(before)).empty());
    CHECK(reads() == read);
    CHECK(switches() == switched);
}
