// G-C and G-E (EDIT_MODE_PHYSICS_REDESIGN.md §7, plan R4): the Create tab's
// verbs on the synthetic humanoid -- a body of each kind fitted by a click, a
// second click that adds a shape or a body, a drawn body's steps, joins, the
// six setups -- each one journal entry that undoes and redoes to the byte.
#include "edit/edit_session.h"
#include "edit/physics_create.h"
#include "edit/physics_fit.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_tune.h"
#include "physics_humanoid.h"

#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace physics_fixture;
using Catch::Approx;
using edit::PhysicsPick;
using PickKind = edit::PhysicsPick::Kind;

namespace {

/// Runs @p verb, commits it, and checks one undo gives the document back and
/// one redo the edit (physics_edits_test's pattern).
template <class Verb>
void UndoesToTheByte(flakes::edit::EditSession& session, Verb verb) {
    const Document before = session.Document();
    flakes::edit::PhysicsEdit edit = verb();
    REQUIRE_FALSE(edit.empty());
    REQUIRE(session.Commit(std::move(edit)));
    const Document after = session.Document();
    REQUIRE(session.Undo());
    CHECK(SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(SameReflected(session.Document(), after));
}

const PhysicsJoint* JointHolding(const PhysicsSet& physics, u32 body) {
    for (const PhysicsJoint& joint : physics.joints)
        if (joint.bodyB == body)
            return &joint;
    return nullptr;
}

/// Where a shape's middle stands, model space at rest.
Vector3f MiddleOf(const Model& model, const PhysicsBody& body, u32 shape) {
    const auto [frame, half] = flakes::edit::fit::ShapeFrame(body.shapes[shape]);
    return flakes::edit::fit::Origin(frame * flakes::edit::RestFrame(model.nodes, body.node));
}

} // namespace

TEST_CASE("a click fits a body of each kind to the bone's skin", "[physics_create]") {
    for (const PhysicsShapeKind kind : {PhysicsShapeKind::Sphere, PhysicsShapeKind::Capsule, PhysicsShapeKind::Box,
                                        PhysicsShapeKind::Cylinder, PhysicsShapeKind::ConvexHull,
                                        PhysicsShapeKind::TriangleMesh}) {
        CAPTURE(static_cast<int>(kind));
        flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
        std::vector<u32> made;
        UndoesToTheByte(session, [&] {
            return flakes::edit::AddBody(session.Document(), 0, kForearmL, kind, {}, false, &made);
        });
        const Model& model = session.Document().models[0];
        const PhysicsBody* body = model.physics.firstBodyOn(kForearmL);
        REQUIRE(body != nullptr);
        REQUIRE(body->shapes.size() == 1u);
        CHECK(body->shapes[0].kind == kind);
        // On the forearm's skin -- a tube from y 28 to 42 at z 76 -- and the
        // hand's below it, which no body takes.
        const Vector3f middle = MiddleOf(model, *body, 0);
        CHECK(middle.y > 30.0f);
        CHECK(middle.y < 46.0f);
        CHECK(middle.z == Approx(76.0f).margin(1.0f));
        // The form's material: Flesh, with its id.
        REQUIRE(body->sc2.has_value());
        CHECK(body->sc2->physicsMaterial == kSc2Flesh);
        CHECK(body->shapes[0].material.density == 800.0f);
    }
}

TEST_CASE("a second click on a bodied bone adds a shape, or with Shift a body", "[physics_create]") {
    flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    REQUIRE(session.Commit(
        flakes::edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Capsule, {}, false, nullptr)));
    UndoesToTheByte(session, [&] {
        return flakes::edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Box, {}, false, nullptr);
    });
    const PhysicsSet& physics = session.Document().models[0].physics;
    REQUIRE(physics.bodies.size() == 1u);
    CHECK(physics.bodies[0].shapes.size() == 2u);
    CHECK(physics.bodies[0].shapes[1].kind == PhysicsShapeKind::Box);
    UndoesToTheByte(session, [&] {
        return flakes::edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Sphere, {}, true, nullptr);
    });
    CHECK(physics.bodies.size() == 2u);
    CHECK(physics.bodies[1].node == kChest);
    // And a shape added to a body by name.
    UndoesToTheByte(session, [&] {
        return flakes::edit::AddShape(session.Document(), 0, physics.bodies[1].id, PhysicsShapeKind::Cylinder);
    });
    CHECK(physics.bodies[1].shapes.size() == 2u);
}

TEST_CASE("a drawn body is what its steps measured", "[physics_create]") {
    const Document document = Humanoid();
    const NodeTree& tree = document.models[0].nodes;
    const Vector3f at = flakes::edit::fit::PivotOf(tree, kChest);
    flakes::edit::PhysicsSteps steps;
    steps.normal = Vector3f{1, 0, 0};
    // A sphere: its centre, then 6 out.
    steps.points = {at, at + Vector3f{0, 6, 0}};
    const std::optional<PhysicsShape> sphere =
        flakes::edit::ShapeFromSteps(tree, kChest, PhysicsShapeKind::Sphere, steps);
    REQUIRE(sphere);
    CHECK(sphere->radius == Approx(6.0f));
    // A capsule: end to end along Z, then 3 off it.
    steps.points = {at, at + Vector3f{0, 0, 10}, at + Vector3f{0, 3, 5}};
    const std::optional<PhysicsShape> capsule =
        flakes::edit::ShapeFromSteps(tree, kChest, PhysicsShapeKind::Capsule, steps);
    REQUIRE(capsule);
    CHECK(capsule->radius == Approx(3.0f));
    const auto [a, b] = CapsuleEnds(*capsule);
    CHECK((b - a).length() == Approx(10.0f));
    // A box: its base 8 by 4 in the drag plane, then 5 up it.
    steps.points = {at, at + Vector3f{0, 8, 4}, at + Vector3f{5, 8, 4}};
    const std::optional<PhysicsShape> box = flakes::edit::ShapeFromSteps(tree, kChest, PhysicsShapeKind::Box, steps);
    REQUIRE(box);
    CHECK(box->halfExtents.x == Approx(4.0f));
    CHECK(box->halfExtents.y == Approx(2.0f));
    CHECK(box->halfExtents.z == Approx(2.5f));
    // A cylinder: its centre, 2 out, then 7 up.
    steps.points = {at, at + Vector3f{0, 2, 0}, at + Vector3f{7, 2, 0}};
    const std::optional<PhysicsShape> cylinder =
        flakes::edit::ShapeFromSteps(tree, kChest, PhysicsShapeKind::Cylinder, steps);
    REQUIRE(cylinder);
    CHECK(cylinder->radius == Approx(2.0f));
    CHECK(cylinder->length == Approx(7.0f));
    // A hull: drawn as the box is, the box's eight corners, which its handles
    // then shape (§24.1).
    steps.points = {at, at + Vector3f{0, 8, 4}, at + Vector3f{5, 8, 4}};
    const std::optional<PhysicsShape> hull =
        flakes::edit::ShapeFromSteps(tree, kChest, PhysicsShapeKind::ConvexHull, steps);
    REQUIRE(hull);
    CHECK(hull->points.size() == 8u);
    const Vector3f half = flakes::edit::fit::ShapeFrame(*hull).second;
    CHECK(half.x == Approx(4.0f));
    CHECK(half.y == Approx(2.0f));
    CHECK(half.z == Approx(2.5f));
    CHECK(SameReflected(hull->transform, box->transform));
    // Too few steps, and the one kind a click alone makes, draw nothing.
    steps.points = {at};
    CHECK_FALSE(flakes::edit::ShapeFromSteps(tree, kChest, PhysicsShapeKind::Sphere, steps));
    CHECK(flakes::edit::StepsOf(PhysicsShapeKind::TriangleMesh).empty());

    // Placed as a body, one entry.
    flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    steps.points = {at, at + Vector3f{0, 6, 0}};
    UndoesToTheByte(session, [&] {
        return flakes::edit::BodyFromSteps(session.Document(), 0, kChest, PhysicsShapeKind::Sphere, steps, {}, false,
                                           nullptr);
    });
}

TEST_CASE("join the selected hangs each from the nearest selected, else bodied, ancestor", "[physics_create]") {
    flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    REQUIRE(session.Commit(
        flakes::edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Capsule, {}, false, nullptr)));
    // Both arms, not the chest: each arm is a branch root and joins the chest.
    const PhysicsPick arms[2] = {{PickKind::Bone, kUpperArmR}, {PickKind::Bone, kUpperArmL}};
    UndoesToTheByte(session, [&] {
        return flakes::edit::JoinSelected(session.Document(), 0, arms, {}, nullptr);
    });
    const PhysicsSet& physics = session.Document().models[0].physics;
    const u32 chest = physics.firstBodyOn(kChest)->id;
    for (const u32 arm : {kUpperArmL, kUpperArmR}) {
        const PhysicsBody* body = physics.firstBodyOn(arm);
        REQUIRE(body != nullptr);
        const PhysicsJoint* joint = JointHolding(physics, body->id);
        REQUIRE(joint != nullptr);
        CHECK(joint->bodyA == chest);
    }
    // A pair already joined takes the kind asked for.
    const PhysicsPick pair[2] = {{PickKind::Body, chest}, {PickKind::Bone, kUpperArmL}};
    flakes::edit::PhysicsCreateForm ball;
    ball.jointKind = JointKind::Spherical;
    const usize joints = physics.joints.size();
    UndoesToTheByte(session, [&] {
        return flakes::edit::JoinSelected(session.Document(), 0, pair, ball, nullptr);
    });
    CHECK(physics.joints.size() == joints);
    CHECK(JointHolding(physics, physics.firstBodyOn(kUpperArmL)->id)->kind == JointKind::Spherical);
    // A chain: the forearm and the hand under the arm join down it.
    const PhysicsPick chain[2] = {{PickKind::Bone, kHandL}, {PickKind::Bone, kForearmL}};
    REQUIRE(session.Commit(flakes::edit::JoinSelected(session.Document(), 0, chain, {}, nullptr)));
    CHECK(JointHolding(physics, physics.firstBodyOn(kHandL)->id)->bodyA == physics.firstBodyOn(kForearmL)->id);
    CHECK(JointHolding(physics, physics.firstBodyOn(kForearmL)->id)->bodyA == physics.firstBodyOn(kUpperArmL)->id);
}

TEST_CASE("a join across branches is held by the first clicked", "[physics_create]") {
    flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    std::vector<u32> made;
    UndoesToTheByte(session, [&] {
        return flakes::edit::JoinBodies(session.Document(), 0, {PickKind::Bone, kHandR}, {PickKind::Bone, kHandL}, {},
                                        &made);
    });
    const PhysicsSet& physics = session.Document().models[0].physics;
    REQUIRE(physics.joints.size() == 1u);
    CHECK(physics.joints[0].bodyA == physics.firstBodyOn(kHandR)->id);
    CHECK(physics.joints[0].bodyB == physics.firstBodyOn(kHandL)->id);
    // Down one branch, whichever is clicked first, the higher holds.
    REQUIRE(session.Commit(flakes::edit::JoinBodies(session.Document(), 0, {PickKind::Bone, kForearmL},
                                                    {PickKind::Bone, kUpperArmL}, {}, &made)));
    CHECK(JointHolding(physics, physics.firstBodyOn(kForearmL)->id)->bodyA == physics.firstBodyOn(kUpperArmL)->id);
    CHECK(flakes::edit::CanJoin(session.Document(), 0, {PickKind::Bone, kHandR}, {PickKind::Bone, kHandR}) != nullptr);
}

TEST_CASE("each setup makes its records", "[physics_create]") {
    const auto made = [](Document& document, std::initializer_list<u32> bones, flakes::edit::SetupKind kind) {
        const std::vector<u32> list(bones);
        return flakes::edit::MakeSetup(document, 0, list, kind, {}, "Setup", nullptr);
    };
    SECTION("a hinged part swings 0 to 90 degrees from the body above, always") {
        flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
        REQUIRE(session.Commit(
            flakes::edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Capsule, {}, false, nullptr)));
        UndoesToTheByte(session, [&] { return made(session.Document(), {kHead}, flakes::edit::SetupKind::HingedPart); });
        const PhysicsSet& physics = session.Document().models[0].physics;
        const PhysicsJoint* hinge = JointHolding(physics, physics.firstBodyOn(kHead)->id);
        REQUIRE(hinge != nullptr);
        CHECK(hinge->kind == JointKind::Revolute);
        CHECK(hinge->lower == 0.0f);
        CHECK(hinge->upper == Approx(1.5707963f));
        REQUIRE(physics.rigs.size() == 1u);
        CHECK(physics.rigs[0].start == RigStart::Always);
    }
    SECTION("a hanging chain with nothing above hangs from an anchor") {
        flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
        UndoesToTheByte(session,
                        [&] { return made(session.Document(), {kClavicleL}, flakes::edit::SetupKind::HangingChain); });
        const PhysicsSet& physics = session.Document().models[0].physics;
        // The anchor on the chest follows the animation; the chain runs down
        // the limb, clavicle to hand, each a cone-twist at 40 +-20 degrees.
        const PhysicsBody* anchor = physics.firstBodyOn(kChest);
        REQUIRE(anchor != nullptr);
        CHECK(flakes::edit::BodyStateOf(*anchor) == flakes::edit::BodyState::Follows);
        for (const u32 link : {kClavicleL, kUpperArmL, kForearmL, kHandL}) {
            const PhysicsBody* body = physics.firstBodyOn(link);
            REQUIRE(body != nullptr);
            CHECK(body->sc2->physicsMaterial == 20u); // Hair
            const PhysicsJoint* joint = JointHolding(physics, body->id);
            REQUIRE(joint != nullptr);
            CHECK(joint->kind == JointKind::ConeTwist);
            CHECK(joint->cone == Approx(40.0f * 0.017453293f));
            CHECK(joint->upper == Approx(20.0f * 0.017453293f));
        }
        REQUIRE(physics.rigs.size() == 1u);
        CHECK(physics.rigs[0].bodies.size() == 4u);
    }
    SECTION("a welded prop is held by the nearest body and no heavier") {
        flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
        REQUIRE(session.Commit(
            flakes::edit::AddBody(session.Document(), 0, kHandR, PhysicsShapeKind::Capsule, {}, false, nullptr)));
        UndoesToTheByte(session, [&] { return made(session.Document(), {kSword}, flakes::edit::SetupKind::WeldedProp); });
        const Model& model = session.Document().models[0];
        const PhysicsJoint* weld = JointHolding(model.physics, model.physics.firstBodyOn(kSword)->id);
        REQUIRE(weld != nullptr);
        CHECK(weld->kind == JointKind::Weld);
        CHECK(weld->bodyA == model.physics.firstBodyOn(kHandR)->id);
        CHECK(flakes::edit::fit::MassOf(model.nodes, *model.physics.firstBodyOn(kSword)) <=
              flakes::edit::fit::MassOf(model.nodes, *model.physics.firstBodyOn(kHandR)) * 1.0001f);
    }
    SECTION("a swinging prop hangs by a ball") {
        flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
        REQUIRE(session.Commit(
            flakes::edit::AddBody(session.Document(), 0, kHandR, PhysicsShapeKind::Capsule, {}, false, nullptr)));
        UndoesToTheByte(session,
                        [&] { return made(session.Document(), {kSword}, flakes::edit::SetupKind::SwingingProp); });
        const PhysicsSet& physics = session.Document().models[0].physics;
        CHECK(JointHolding(physics, physics.firstBodyOn(kSword)->id)->kind == JointKind::Spherical);
    }
    SECTION("debris joins the On-death rig, stackable, with no joint") {
        Document document = Humanoid();
        REQUIRE_FALSE(flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
        flakes::edit::EditSession session{document, ProfileId::Wc3Reforged};
        const usize joints = session.Document().models[0].physics.joints.size();
        UndoesToTheByte(session, [&] { return made(session.Document(), {kGibs}, flakes::edit::SetupKind::Debris); });
        const PhysicsSet& physics = session.Document().models[0].physics;
        const PhysicsBody* piece = physics.firstBodyOn(kGibs);
        REQUIRE(piece != nullptr);
        CHECK(piece->sc2->stackable);
        CHECK(physics.joints.size() == joints);
        REQUIRE(physics.rigs.size() == 1u);
        CHECK(std::find(physics.rigs[0].bodies.begin(), physics.rigs[0].bodies.end(), piece->id) !=
              physics.rigs[0].bodies.end());
    }
    SECTION("a static collider is a static box in no rig") {
        flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
        UndoesToTheByte(session,
                        [&] { return made(session.Document(), {kPelvis}, flakes::edit::SetupKind::StaticCollider); });
        const PhysicsSet& physics = session.Document().models[0].physics;
        const PhysicsBody* body = physics.firstBodyOn(kPelvis);
        REQUIRE(body != nullptr);
        CHECK(body->shapes[0].kind == PhysicsShapeKind::Box);
        CHECK(flakes::edit::BodyStateOf(*body) == flakes::edit::BodyState::Static);
        CHECK(physics.rigs.empty());
    }
}

TEST_CASE("a click on the skin names the bone that moves it, taken up to its link", "[physics_create]") {
    // The humanoid's skin is points only: faces round the arm's two bones and
    // the thigh's twist bone, in a mesh of their own.
    Document document = Humanoid();
    geom::MeshBuilder builder;
    builder.addSection(MeshSection{});
    const auto tube = [&](u32 bone, Vector3f from, Vector3f to, f32 radius) {
        const Vector3f axis = (to - from).normalized();
        const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
        const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
        std::vector<geom::VertexId> ring[2];
        for (u32 end = 0; end < 2; ++end)
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
                const geom::VertexId vertex =
                    builder.addVertex((end ? to : from) + (u * std::cos(a) + v * std::sin(a)) * radius);
                builder.addInfluence(vertex, bone, 1.0f);
                ring[end].push_back(vertex);
            }
        for (u32 k = 0; k < 8; ++k) {
            builder.addTriangle(ring[0][k], ring[0][(k + 1) % 8], ring[1][k]);
            builder.addTriangle(ring[0][(k + 1) % 8], ring[1][(k + 1) % 8], ring[1][k]);
        }
    };
    tube(kUpperArmL, {0, 12, 76}, {0, 28, 76}, 4);
    tube(kForearmL, {0, 28, 76}, {0, 42, 76}, 3.5f);
    tube(kTwistL, {1, 8, 35}, {2, 8, 25}, 5.5f);
    document.models[0].meshes.push_back(builder.build().mesh);
    flakes::edit::RestSkin skin;
    skin.Build(document.models[0]);
    REQUIRE_FALSE(skin.Empty());
    // Straight down onto the left upper arm's tube, and the forearm's.
    Vector3f at;
    CHECK(skin.BoneAt({{0, 20, 120}, {0, 0, -1}}, &at) == kUpperArmL);
    CHECK(at.z == Approx(80.0f).margin(0.6f));
    CHECK(skin.BoneAt({{0, 35, 120}, {0, 0, -1}}) == kForearmL);
    // The thigh's twist bone is no link: its skin names the thigh.
    CHECK(skin.BoneAt({{1.5f, 60, 30}, {0, -1, 0}}) == kThighL);
    CHECK(skin.BoneAt({{500, 500, 500}, {0, 0, 1}}) == kInvalidNode);
}

TEST_CASE("add body on a selection is one entry, parents first, bodied bones left", "[physics_create]") {
    flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    REQUIRE(session.Commit(
        flakes::edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Capsule, {}, false, nullptr)));
    const std::vector<u32> bones{kForearmL, kUpperArmL, kChest};
    std::vector<u32> made;
    UndoesToTheByte(session, [&] {
        return flakes::edit::AddBodiesAs(session.Document(), 0, bones, PhysicsShapeKind::Box, {}, &made);
    });
    const PhysicsSet& physics = session.Document().models[0].physics;
    CHECK(physics.bodies.size() == 3u);
    CHECK(physics.firstBodyOn(kChest)->shapes.size() == 1u);
    CHECK(physics.firstBodyOn(kForearmL)->shapes[0].kind == PhysicsShapeKind::Box);
    // The forearm hangs from the arm made in the same entry.
    CHECK(JointHolding(physics, physics.firstBodyOn(kForearmL)->id)->bodyA == physics.firstBodyOn(kUpperArmL)->id);
    CHECK(JointHolding(physics, physics.firstBodyOn(kUpperArmL)->id)->bodyA == physics.firstBodyOn(kChest)->id);
}

TEST_CASE("a body's shapes: change, add, remove, fit one", "[physics][create]") {
    // Each a hand edit that locks the body, but Fit, which hands it back.
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const std::vector<u32> bones{kForearmL};
    std::vector<u32> made;
    REQUIRE(session.Commit(edit::AddBodiesAs(session.Document(), 0, bones, PhysicsShapeKind::Capsule,
                                             edit::PhysicsCreateForm{}, &made)));
    const u32 body = made.front();
    const auto locked = [&] { return session.Document().models[0].physics.body(body)->locked; };
    const auto shapes = [&]() -> const std::vector<PhysicsShape>& {
        return session.Document().models[0].physics.body(body)->shapes;
    };
    UndoesToTheByte(session, [&] {
        return edit::ChangeShape(session.Document(), 0, body, 0, PhysicsShapeKind::Box);
    });
    CHECK(shapes().front().kind == PhysicsShapeKind::Box);
    CHECK(locked());
    CHECK(edit::ChangeShape(session.Document(), 0, body, 0, PhysicsShapeKind::Box).empty());
    UndoesToTheByte(session, [&] { return edit::AddShape(session.Document(), 0, body, PhysicsShapeKind::Sphere); });
    REQUIRE(shapes().size() == 2);
    UndoesToTheByte(session, [&] { return edit::RefitShape(session.Document(), 0, body, 0); });
    CHECK_FALSE(locked());
    CHECK(shapes().front().kind == PhysicsShapeKind::Box);
    UndoesToTheByte(session, [&] { return edit::RemoveShape(session.Document(), 0, body, 1); });
    CHECK(shapes().size() == 1);
    CHECK(locked());
    // A body keeps its last shape.
    CHECK(edit::RemoveShape(session.Document(), 0, body, 0).empty());
}

TEST_CASE("a ragdoll built a bone at a time is one ragdoll", "[physics][create]") {
    // Clicked from the root out, each body joined to the one above: the
    // Ragdoll tab and every export see one On-death ragdoll of them all.
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    edit::PhysicsCreateForm form;
    for (const u32 bone : {kPelvis, kThighL, kShinL, kFootL}) {
        std::vector<u32> made;
        UndoesToTheByte(session, [&] {
            return edit::AddBody(session.Document(), 0, bone, PhysicsShapeKind::Capsule, form, false, &made);
        });
    }
    const PhysicsSet& physics = session.Document().models[0].physics;
    REQUIRE(physics.rigs.size() == 1);
    CHECK(physics.rigs[0].start == RigStart::OnDeath);
    CHECK(physics.rigs[0].bodies.size() == 4);
    CHECK(edit::DefaultRagdoll(physics) == physics.rigs[0].id);
    CHECK(edit::RagdollBones(session.Document().models[0], physics.rigs[0].id).size() == 4);
    // A body joined to it by the Join pick joins it too; a body on its own,
    // joined to nothing, does not.
    form.join = false;
    std::vector<u32> alone;
    REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Box, form, false, &alone)));
    CHECK(physics.rigs[0].bodies.size() == 4);
    std::vector<u32> made;
    UndoesToTheByte(session, [&] {
        return edit::JoinBodies(session.Document(), 0, PhysicsPick{PickKind::Body, physics.firstBodyOn(kPelvis)->id},
                                PhysicsPick{PickKind::Body, alone.front()}, form, &made);
    });
    CHECK(physics.rigs.size() == 1);
    CHECK(physics.rigs[0].bodies.size() == 5);
}

TEST_CASE("a hull's points come out one at a time, never below four", "[physics][create]") {
    flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const Vector3f at = flakes::edit::fit::PivotOf(session.Document().models[0].nodes, kChest);
    flakes::edit::PhysicsSteps steps;
    steps.normal = Vector3f{1, 0, 0};
    steps.points = {at, at + Vector3f{0, 8, 4}, at + Vector3f{5, 8, 4}};
    std::vector<u32> made;
    REQUIRE(session.Commit(flakes::edit::BodyFromSteps(session.Document(), 0, kChest, PhysicsShapeKind::ConvexHull,
                                                       steps, {}, true, &made)));
    const u32 body = made.front();
    const auto points = [&] { return session.Document().models[0].physics.body(body)->shapes[0].points.size(); };
    UndoesToTheByte(session,
                    [&] { return flakes::edit::RemoveHullPoint(session.Document(), 0, body, 0, 7); });
    CHECK(points() == 7u);
    for (u32 left = 7; left > 4; --left)
        REQUIRE(session.Commit(flakes::edit::RemoveHullPoint(session.Document(), 0, body, 0, 0)));
    CHECK(points() == 4u);
    CHECK(flakes::edit::RemoveHullPoint(session.Document(), 0, body, 0, 0).empty());
}

TEST_CASE("drawing by hand, a join is between drawn bodies, never a fitted one", "[physics][create]") {
    Document document = Humanoid();
    flakes::edit::PhysicsCreateForm drawing;
    drawing.fitBare = false;
    const flakes::edit::PhysicsPick thigh{PickKind::Bone, kThighL}, shin{PickKind::Bone, kShinL};
    CHECK(std::string(flakes::edit::CanJoin(document, 0, thigh, shin, false)) == "physics.refused.draw_first");
    CHECK(flakes::edit::JoinBodies(document, 0, thigh, shin, drawing, nullptr).empty());
    CHECK(document.models[0].physics.bodies.empty());
    // Drawn on both, each on its own, they join.
    flakes::edit::PhysicsCreateForm alone = drawing;
    alone.join = false;
    const NodeTree& tree = document.models[0].nodes;
    for (const u32 bone : {kThighL, kShinL}) {
        const Vector3f at = flakes::edit::fit::PivotOf(tree, bone);
        flakes::edit::PhysicsSteps steps;
        steps.points = {at, at + Vector3f{0, 3, 0}};
        REQUIRE_FALSE(flakes::edit::BodyFromSteps(document, 0, bone, PhysicsShapeKind::Sphere, steps, alone, true,
                                                  nullptr)
                          .empty());
    }
    const std::size_t bodies = document.models[0].physics.bodies.size();
    CHECK(flakes::edit::CanJoin(document, 0, thigh, shin, false) == nullptr);
    CHECK_FALSE(flakes::edit::JoinBodies(document, 0, thigh, shin, drawing, nullptr).empty());
    CHECK(document.models[0].physics.bodies.size() == bodies);
    // Fitting to the skin, a bare bone gets its body.
    Document fitting = Humanoid();
    CHECK_FALSE(flakes::edit::JoinBodies(fitting, 0, thigh, shin, {}, nullptr).empty());
    CHECK(fitting.models[0].physics.bodies.size() == 2u);
}

TEST_CASE("a drawn cloth collider is what its steps measured", "[physics][create]") {
    const Document document = Humanoid();
    const NodeTree& tree = document.models[0].nodes;
    const Vector3f at = flakes::edit::fit::PivotOf(tree, kChest);
    const Matrix44f chest = flakes::edit::RestFrame(tree, kChest);
    flakes::edit::PhysicsSteps steps;
    steps.normal = Vector3f{1, 0, 0};
    using flakes::edit::ColliderShape;
    // A capsule end to end along Z, 3 thick: centred, as `PHCC` states one.
    steps.points = {at, at + Vector3f{0, 0, 10}, at + Vector3f{0, 3, 5}};
    const std::optional<ClothCollider> capsule = flakes::edit::ColliderFromSteps(tree, kChest, ColliderShape::Capsule, steps);
    REQUIRE(capsule);
    CHECK(capsule->node == kChest);
    CHECK(capsule->kind == ClothColliderKind::Capsule);
    CHECK(capsule->radius == Approx(3.0f));
    CHECK(capsule->length == Approx(10.0f));
    CHECK(capsule->body == 0u);
    const Vector3f middle = flakes::edit::fit::Origin(capsule->transform * chest);
    CHECK((middle - (at + Vector3f{0, 0, 5})).length() == Approx(0.0f).margin(1e-4));
    // A sphere: a capsule of length 0.
    steps.points = {at, at + Vector3f{0, 6, 0}};
    const std::optional<ClothCollider> sphere = flakes::edit::ColliderFromSteps(tree, kChest, ColliderShape::Sphere, steps);
    REQUIRE(sphere);
    CHECK(sphere->radius == Approx(6.0f));
    CHECK(sphere->length == 0.0f);
    // A plane: its middle, facing the second point along its +Z.
    steps.points = {at, at + Vector3f{0, 0, 4}};
    const std::optional<ClothCollider> plane = flakes::edit::ColliderFromSteps(tree, kChest, ColliderShape::Plane, steps);
    REQUIRE(plane);
    CHECK(plane->kind == ClothColliderKind::Plane);
    const Matrix44f placed = plane->transform * chest;
    CHECK((flakes::edit::fit::Origin(placed) - at).length() == Approx(0.0f).margin(1e-4));
    CHECK(placed.data[2][2] == Approx(1.0f));
    // Too few steps draw nothing; one on no bone is on the model.
    steps.points = {at};
    CHECK_FALSE(flakes::edit::ColliderFromSteps(tree, kChest, ColliderShape::Plane, steps));
    steps.points = {at, at + Vector3f{0, 6, 0}};
    const std::optional<ClothCollider> loose = flakes::edit::ColliderFromSteps(tree, kInvalidNode, ColliderShape::Sphere, steps);
    REQUIRE(loose);
    CHECK(loose->node == kInvalidNode);
    CHECK((flakes::edit::fit::Origin(loose->transform) - at).length() == Approx(0.0f).margin(1e-4));

    // Added, one entry, picked up by every cloth there is.
    flakes::edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    Cloth cape;
    cape.id = session.Document().models[0].physics.allocateId();
    session.Document().models[0].physics.cloths.push_back(cape);
    std::vector<u32> made;
    UndoesToTheByte(session, [&] { return flakes::edit::AddCollider(session.Document(), 0, *plane, &made); });
    const PhysicsSet& physics = session.Document().models[0].physics;
    REQUIRE(made.size() == 1u);
    REQUIRE(physics.collider(made[0]) != nullptr);
    CHECK(physics.cloths[0].colliders == std::vector<u32>{made[0]});
}

TEST_CASE("G-M3c Fit on click fits a collider to the vertices its bone moves", "[physics][create][modes]") {
    // W3 on Kael'thas: the torso's collider took the skin of every bone below
    // it with no body, hips and legs, and the next click picked it.
    Document document = Humanoid();
    std::vector<u32> made;
    const u32 chest[] = {kChest};
    REQUIRE_FALSE(flakes::edit::AddColliders(document, 0, chest, &made).empty());
    const Model& model = document.models[0];
    REQUIRE(made.size() == 1u);
    const ClothCollider& collider = *model.physics.collider(made[0]);
    const Matrix44f placed = collider.transform * flakes::edit::RestFrame(model.nodes, kChest);
    const Vector3f middle = flakes::edit::fit::Origin(placed);
    const Vector3f axis = Vector3f{placed.data[2][0], placed.data[2][1], placed.data[2][2]}.normalized();
    const Vector3f a = middle - axis * (collider.length * 0.5f), b = middle + axis * (collider.length * 0.5f);
    const auto inside = [&](const Vector3f& p) {
        const Vector3f ab = b - a;
        const f32 t = ab.length() > 1e-6f ? std::clamp((p - a).dot(ab) / ab.dot(ab), 0.0f, 1.0f) : 0.0f;
        return (p - (a + ab * t)).length() <= collider.radius;
    };
    // The chest's own tube, 12 round from 64 to 80: not its arms, nor its head.
    CHECK(collider.radius <= 12.5f);
    CHECK(inside({0, 0, 72}));
    CHECK_FALSE(inside({0, 45, 76}));
    CHECK_FALSE(inside({0, -45, 76}));
    CHECK_FALSE(inside({0, 0, 98}));
    // A bone that moves no vertex still gets one, from the skin handed up.
    std::vector<u32> marker;
    const u32 knee[] = {kMarker};
    REQUIRE_FALSE(flakes::edit::AddColliders(document, 0, knee, &marker).empty());
    CHECK(marker.size() == 1u);

    // A wide skirt of no role under the pelvis, most of the skin, is its own:
    // the old fit handed it to the pelvis, as Kael'thas's skin below his torso
    // was, and a fit that weighs three quarters of its points took its width.
    Document skirted = Humanoid();
    Model& hips = skirted.models[0];
    Node skirt;
    skirt.name = "skirt";
    skirt.kind = NodeKind::Bone;
    skirt.parent = kPelvis;
    skirt.pivot = Vector3f{0, 0, 44};
    const u32 cloth = hips.nodes.add(skirt);
    geom::MeshBuilder builder;
    builder.addSection(MeshSection{});
    for (u32 ring = 0; ring < 64; ++ring)
        for (u32 k = 0; k < 16; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / 16.0f;
            builder.addInfluence(
                builder.addVertex(Vector3f{std::cos(a) * 25.0f, std::sin(a) * 25.0f, 44.0f - 0.25f * static_cast<f32>(ring)}),
                cloth, 1.0f);
        }
    hips.meshes.push_back(builder.build().mesh);
    std::vector<u32> pelvis;
    const u32 hip[] = {kPelvis};
    REQUIRE_FALSE(flakes::edit::AddColliders(skirted, 0, hip, &pelvis).empty());
    REQUIRE(pelvis.size() == 1u);
    CHECK(hips.physics.collider(pelvis[0])->radius <= 11.5f);
}

// ---- G-M1b (EDIT_MODE_PHYSICS_MODES_PLAN.md §5): New bodies join, the anchor ----

namespace {

using JoinKind = edit::PhysicsJoinTarget::Kind;

const PhysicsRig* RigWith(const PhysicsSet& physics, u32 body) {
    for (const PhysicsRig& rig : physics.rigs)
        if (std::find(rig.bodies.begin(), rig.bodies.end(), body) != rig.bodies.end())
            return &rig;
    return nullptr;
}

/// The body that follows the animation on @p node: an anchor.
const PhysicsBody* AnchorOn(const Document& document, u32 node) {
    const PhysicsSet& physics = document.models[0].physics;
    for (const PhysicsBody& body : physics.bodies)
        if (body.node == node && edit::BodyStateOf(physics, body, GameOf(document.defaultProfile)) ==
                                     edit::BodyState::Follows)
            return &body;
    return nullptr;
}

} // namespace

TEST_CASE("G-M1b the row starts on a new ragdoll, else the On-death one", "[physics][create][modes]") {
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const edit::PhysicsJoinTarget fresh = edit::DefaultJoinTarget(session.Document(), 0);
    CHECK(fresh.kind == JoinKind::NewRagdoll);
    CHECK(fresh.start == RigStart::OnDeath);
    edit::PhysicsCreateForm form;
    for (const u32 bone : {kPelvis, kThighL})
        REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, bone, PhysicsShapeKind::Capsule, form, false, nullptr)));
    const PhysicsSet& physics = session.Document().models[0].physics;
    REQUIRE(physics.rigs.size() == 1);
    const edit::PhysicsJoinTarget death = edit::DefaultJoinTarget(session.Document(), 0);
    CHECK(death.kind == JoinKind::Rig);
    CHECK(death.rig == physics.rigs[0].id);
    // A ragdoll that starts otherwise is not the one: a new one is.
    PhysicsRig always = physics.rigs[0];
    always.start = RigStart::Always;
    REQUIRE(session.Commit(edit::SetRig(session.Document(), 0, always)));
    CHECK(edit::DefaultJoinTarget(session.Document(), 0).kind == JoinKind::NewRagdoll);
}

TEST_CASE("G-M1b new bodies go in the ragdoll the row names, joining only within it", "[physics][create][modes]") {
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const PhysicsSet& physics = session.Document().models[0].physics;
    edit::PhysicsCreateForm form;
    form.target = {JoinKind::NewRagdoll, 0, RigStart::Always};
    // The first body, joined to nothing, makes the ragdoll and is in it.
    std::vector<u32> made;
    UndoesToTheByte(session, [&] {
        return edit::AddBody(session.Document(), 0, kPelvis, PhysicsShapeKind::Capsule, form, false, &made);
    });
    REQUIRE(physics.rigs.size() == 1);
    CHECK(physics.rigs[0].start == RigStart::Always);
    const u32 pelvis = physics.firstBodyOn(kPelvis)->id;
    CHECK(physics.rigs[0].bodies == std::vector<u32>{pelvis});
    // The row then names it: the next joins the one above, in it.
    form.target = {JoinKind::Rig, physics.rigs[0].id, RigStart::Always};
    UndoesToTheByte(session, [&] {
        return edit::AddBody(session.Document(), 0, kThighL, PhysicsShapeKind::Capsule, form, false, nullptr);
    });
    const u32 thigh = physics.firstBodyOn(kThighL)->id;
    REQUIRE(JointHolding(physics, thigh) != nullptr);
    CHECK(JointHolding(physics, thigh)->bodyA == pelvis);
    CHECK(RigWith(physics, thigh) == &physics.rigs[0]);
    // A body above in another ragdoll holds nothing new: a new ragdoll's shin
    // hangs from nothing, and is in a ragdoll of its own (W7's tail).
    form.target = {JoinKind::NewRagdoll, 0, RigStart::Always};
    UndoesToTheByte(session, [&] {
        return edit::AddBody(session.Document(), 0, kShinL, PhysicsShapeKind::Capsule, form, false, nullptr);
    });
    const u32 shin = physics.firstBodyOn(kShinL)->id;
    CHECK(JointHolding(physics, shin) == nullptr);
    REQUIRE(physics.rigs.size() == 2);
    CHECK(physics.rigs[1].bodies == std::vector<u32>{shin});
    // None: joined to the one above, in no ragdoll.
    form.target = {JoinKind::None, 0, RigStart::OnDeath};
    UndoesToTheByte(session, [&] {
        return edit::AddBody(session.Document(), 0, kChest, PhysicsShapeKind::Capsule, form, false, nullptr);
    });
    const u32 chest = physics.firstBodyOn(kChest)->id;
    CHECK(JointHolding(physics, chest) != nullptr);
    CHECK(RigWith(physics, chest) == nullptr);
    CHECK(physics.rigs.size() == 2);
    // The Join pick under a named ragdoll puts a pair in none into it.
    form.target = {JoinKind::Rig, physics.rigs[1].id, RigStart::Always};
    UndoesToTheByte(session, [&] {
        return edit::JoinBodies(session.Document(), 0, PhysicsPick{PickKind::Bone, kHead},
                                PhysicsPick{PickKind::Bone, kNeck}, form, nullptr);
    });
    CHECK(RigWith(physics, physics.firstBodyOn(kHead)->id) == &physics.rigs[1]);
    CHECK(RigWith(physics, physics.firstBodyOn(kNeck)->id) == &physics.rigs[1]);
}

TEST_CASE("G-M1b a setup goes in the ragdoll the row names, hanging only from it", "[physics][create][modes]") {
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const PhysicsSet& physics = session.Document().models[0].physics;
    // A ragdoll on death from the pelvis to the chest, as the rule before the
    // row makes it.
    edit::PhysicsCreateForm form;
    for (const u32 bone : {kPelvis, kSpine, kChest, kNeck})
        REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, bone, PhysicsShapeKind::Capsule, form, false, nullptr)));
    REQUIRE(physics.rigs.size() == 1);
    // A chain from the head in a new ragdoll that starts always: it hangs from
    // an anchor on the neck, not from the neck's body in the other ragdoll.
    form.target = {JoinKind::NewRagdoll, 0, RigStart::Always};
    const u32 bones[] = {kHead};
    UndoesToTheByte(session, [&] {
        return edit::MakeSetup(session.Document(), 0, bones, edit::SetupKind::HangingChain, form, "Chain", nullptr);
    });
    REQUIRE(physics.rigs.size() == 2);
    CHECK(physics.rigs[1].start == RigStart::Always);
    const u32 head = physics.firstBodyOn(kHead)->id;
    CHECK(RigWith(physics, head) == &physics.rigs[1]);
    const PhysicsJoint* hung = JointHolding(physics, head);
    REQUIRE(hung != nullptr);
    CHECK(hung->bodyA != physics.firstBodyOn(kNeck)->id);
    CHECK(physics.body(hung->bodyA)->node == kNeck);
    // A static collider is in no ragdoll, whatever the row says.
    const u32 sword[] = {kSword};
    REQUIRE(session.Commit(edit::MakeSetup(session.Document(), 0, sword, edit::SetupKind::StaticCollider, form,
                                           "Collider", nullptr)));
    CHECK(RigWith(physics, physics.firstBodyOn(kSword)->id) == nullptr);
}

TEST_CASE("G-M1b an anchor is what the hanging chain hangs from, and only where one is needed",
          "[physics][create][modes]") {
    // The hanging chain's own anchor, from the head, with nothing above it.
    edit::EditSession chain{Humanoid(), ProfileId::Wc3Reforged};
    const u32 head[] = {kHead};
    REQUIRE(chain.Commit(edit::MakeSetup(chain.Document(), 0, head, edit::SetupKind::HangingChain,
                                         edit::PhysicsCreateForm{}, "Chain", nullptr)));
    const PhysicsBody* chainAnchor = AnchorOn(chain.Document(), kNeck);
    REQUIRE(chainAnchor != nullptr);
    const PhysicsJoint* chainJoint = JointHolding(chain.Document().models[0].physics,
                                                  chain.Document().models[0].physics.firstBodyOn(kHead)->id);
    REQUIRE(chainJoint != nullptr);

    // A head body alone in a ragdoll that starts always, anchored by A.
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const PhysicsSet& physics = session.Document().models[0].physics;
    edit::PhysicsCreateForm form;
    form.target = {JoinKind::NewRagdoll, 0, RigStart::Always};
    REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, kHead, PhysicsShapeKind::Capsule, form, false, nullptr)));
    const u32 body = physics.firstBodyOn(kHead)->id;
    CHECK(edit::NeedsAnchor(session.Document(), 0, body) == kNeck);
    UndoesToTheByte(session, [&] { return edit::AnchorBody(session.Document(), 0, body, form, nullptr); });
    const PhysicsBody* anchor = AnchorOn(session.Document(), kNeck);
    REQUIRE(anchor != nullptr);
    REQUIRE(anchor->shapes.size() == 1);
    REQUIRE(chainAnchor->shapes.size() == 1);
    CHECK(ReflectBytes(anchor->shapes[0]) == ReflectBytes(chainAnchor->shapes[0]));
    const PhysicsJoint* joint = JointHolding(physics, body);
    REQUIRE(joint != nullptr);
    CHECK(joint->bodyA == anchor->id);
    CHECK(joint->kind == chainJoint->kind);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            CHECK(joint->frameA.data[r][c] == Approx(chainJoint->frameA.data[r][c]).margin(1e-5));
            CHECK(joint->frameB.data[r][c] == Approx(chainJoint->frameB.data[r][c]).margin(1e-5));
        }
    CHECK(joint->lower == Approx(chainJoint->lower));
    CHECK(joint->upper == Approx(chainJoint->upper));
    // Held now: it needs none, and A again does nothing.
    CHECK(edit::NeedsAnchor(session.Document(), 0, body) == kInvalidNode);
    CHECK(edit::AnchorBody(session.Document(), 0, body, form, nullptr).empty());

    // Only a ragdoll that starts always hangs.
    for (const RigStart start : {RigStart::OnDeath, RigStart::Animated, RigStart::Never, RigStart::Always}) {
        INFO("start " << static_cast<int>(start));
        edit::EditSession one{Humanoid(), ProfileId::Wc3Reforged};
        edit::PhysicsCreateForm each;
        each.target = {JoinKind::NewRagdoll, 0, start};
        REQUIRE(one.Commit(edit::AddBody(one.Document(), 0, kHead, PhysicsShapeKind::Capsule, each, false, nullptr)));
        const u32 id = one.Document().models[0].physics.firstBodyOn(kHead)->id;
        CHECK((edit::NeedsAnchor(one.Document(), 0, id) != kInvalidNode) == (start == RigStart::Always));
    }
    // Not a root, which has no parent to hang from.
    edit::EditSession root{Humanoid(), ProfileId::Wc3Reforged};
    REQUIRE(root.Commit(edit::AddBody(root.Document(), 0, kPelvis, PhysicsShapeKind::Capsule, form, false, nullptr)));
    CHECK(edit::NeedsAnchor(root.Document(), 0, root.Document().models[0].physics.firstBodyOn(kPelvis)->id) ==
          kInvalidNode);
}

TEST_CASE("G-M1b two sides that hang from one bone share one anchor", "[physics][create][modes]") {
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const PhysicsSet& physics = session.Document().models[0].physics;
    edit::PhysicsCreateForm form;
    form.target = {JoinKind::NewRagdoll, 0, RigStart::Always};
    REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, kThighL, PhysicsShapeKind::Capsule, form, false, nullptr)));
    form.target = {JoinKind::Rig, physics.rigs[0].id, RigStart::Always};
    REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, kThighR, PhysicsShapeKind::Capsule, form, false, nullptr)));
    const u32 left = physics.firstBodyOn(kThighL)->id, right = physics.firstBodyOn(kThighR)->id;
    REQUIRE(session.Commit(edit::AnchorBody(session.Document(), 0, left, form, nullptr)));
    REQUIRE(session.Commit(edit::AnchorBody(session.Document(), 0, right, form, nullptr)));
    u32 anchors = 0;
    for (const PhysicsBody& body : physics.bodies)
        anchors += body.node == kPelvis ? 1u : 0u;
    CHECK(anchors == 1);
    CHECK(JointHolding(physics, left)->bodyA == JointHolding(physics, right)->bodyA);
}

// ---- G-M2a (EDIT_MODE_PHYSICS_MODES_PLAN.md §6): the bone's own cloud ----

namespace {

/// The x of each point of @p bone's own cloud at @p influence, sorted: the
/// fixture below puts each vertex at its own x.
std::vector<f32> CloudXs(const Model& model, u32 bone, f32 influence) {
    std::vector<f32> xs;
    for (const Vector3f& point : flakes::edit::fit::BoneCloud(model, bone, influence))
        xs.push_back(point.x);
    std::sort(xs.begin(), xs.end());
    return xs;
}

} // namespace

TEST_CASE("G-M2a a bone's own cloud: its share, its twist bones', and no other body's", "[physics][create][modes]") {
    Document document = Humanoid();
    Model& model = document.models[0];
    model.meshes.clear();
    geom::MeshBuilder builder;
    builder.addSection(MeshSection{});
    const auto vertex = [&](f32 x, std::initializer_list<std::pair<u32, f32>> weights) {
        const geom::VertexId v = builder.addVertex(Vector3f{x, 0, 0});
        for (const auto& [bone, weight] : weights)
            builder.addInfluence(v, bone, weight);
    };
    vertex(1, {{kThighL, 1.0f}});                                           // the thigh's own
    vertex(2, {{kTwistL, 1.0f}});                                           // its twist bone's
    vertex(3, {{kThighL, 0.5f}, {kShinL, 0.5f}});                           // halves
    vertex(4, {{kThighL, 1.0f / 3}, {kShinL, 1.0f / 3}, {kPelvis, 1.0f / 3}}); // thirds
    vertex(5, {{kThighL, 0.25f}, {kShinL, 0.25f}, {kPelvis, 0.25f}, {kFootL, 0.25f}}); // quarters
    vertex(6, {{kShinL, 1.0f}});
    model.meshes.push_back(builder.build().mesh);
    // A classic model's equal shares all count at a quarter; at a half the
    // thirds and the quarters are out.
    CHECK(CloudXs(model, kThighL, 0.25f) == std::vector<f32>{1, 2, 3, 4, 5});
    CHECK(CloudXs(model, kThighL, 0.5f) == std::vector<f32>{1, 2, 3});
    CHECK(CloudXs(model, kShinL, 0.25f) == std::vector<f32>{3, 4, 5, 6});
    // A twist bone's skin is its limb's: it has none of its own.
    CHECK(CloudXs(model, kTwistL, 0.25f).empty());
    CHECK(flakes::edit::fit::LimbBoneOf(model.nodes, kTwistL) == kThighL);
    CHECK(flakes::edit::fit::LimbBoneOf(model.nodes, kShinL) == kShinL);
    // Counted in one pass, as the dots read them.
    CHECK(flakes::edit::fit::CloudSizes(model, 0.25f)[kThighL] == 5u);
    CHECK(flakes::edit::fit::CloudSizes(model, 0.5f)[kThighL] == 3u);
    CHECK(flakes::edit::fit::CloudSizes(model, 0.25f)[kShinL] == 4u);
    CHECK(flakes::edit::fit::CloudSizes(model, 0.25f)[kTwistL] == 0u);
    // The same whatever else has a body: no other body takes from it.
    const std::vector<f32> before = CloudXs(model, kThighL, 0.25f);
    edit::EditSession session{document, ProfileId::Wc3Reforged};
    edit::PhysicsCreateForm form;
    for (const u32 bone : {kPelvis, kShinL, kFootL})
        REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, bone, PhysicsShapeKind::Capsule, form, false, nullptr)));
    CHECK(CloudXs(session.Document().models[0], kThighL, 0.25f) == before);
    // A bone with no cloud fits nothing.
    CHECK_FALSE(edit::BoneShape(model, kHead, PhysicsShapeKind::Capsule, 0.25f).has_value());
    CHECK(edit::BoneShape(model, kThighL, PhysicsShapeKind::Capsule, 0.25f).has_value());
}

TEST_CASE("G-M2a the skin names the bone that moves it, a twist bone its limb", "[physics][create][modes]") {
    // A tail under the pelvis that is no figure link: before P7 its skin
    // named the pelvis.
    Document document = Humanoid();
    Model& model = document.models[0];
    Node tail;
    tail.name = "tail";
    tail.kind = NodeKind::Bone;
    tail.parent = kPelvis;
    const u32 tailBone = model.nodes.add(tail);
    geom::MeshBuilder builder;
    builder.addSection(MeshSection{});
    const auto tube = [&](u32 bone, Vector3f from, Vector3f to, f32 radius) {
        const Vector3f axis = (to - from).normalized();
        const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
        const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
        std::vector<geom::VertexId> ring[2];
        for (u32 end = 0; end < 2; ++end)
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
                const geom::VertexId vertex =
                    builder.addVertex((end ? to : from) + (u * std::cos(a) + v * std::sin(a)) * radius);
                builder.addInfluence(vertex, bone, 1.0f);
                ring[end].push_back(vertex);
            }
        for (u32 k = 0; k < 8; ++k) {
            builder.addTriangle(ring[0][k], ring[0][(k + 1) % 8], ring[1][k]);
            builder.addTriangle(ring[0][(k + 1) % 8], ring[1][(k + 1) % 8], ring[1][k]);
        }
    };
    tube(tailBone, {-6, 0, 46}, {-30, 0, 40}, 3.0f);
    tube(kTwistL, {1, 8, 35}, {2, 8, 25}, 5.5f);
    model.meshes.push_back(builder.build().mesh);
    flakes::edit::RestSkin skin;
    skin.Build(model);
    CHECK(skin.BoneAt({{-18, 0, 120}, {0, 0, -1}}) == tailBone);
    CHECK(skin.BoneAt({{1.5f, 60, 30}, {0, -1, 0}}) == kThighL);
}

TEST_CASE("G-M2a a classic model's mesh pieces are its helpers' skin", "[physics][create][modes]") {
    // The classic Footman's way: a skeleton of helpers, each piece of the mesh
    // a bone of no role under one. A tail of two bones under the pelvis stays
    // its own.
    Document document = Humanoid();
    Model& model = document.models[0];
    for (Node& node : model.nodes.nodes)
        node.kind = NodeKind::Helper;
    const auto piece = [&](const char* name, u32 parent) {
        Node made;
        made.name = name;
        made.kind = NodeKind::Bone;
        made.parent = parent;
        made.pivot = model.nodes.nodes[parent].pivot;
        return model.nodes.add(made);
    };
    const u32 thighPiece = piece("Mesh11", kThighL);
    const u32 shinPiece = piece("Mesh09", kShinL);
    const u32 tail = piece("tail1", kPelvis);
    piece("tail2", tail);
    model.meshes.clear();
    geom::MeshBuilder builder;
    builder.addSection(MeshSection{});
    const auto tube = [&](u32 bone, Vector3f from, Vector3f to, f32 radius) {
        const Vector3f axis = (to - from).normalized();
        const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
        const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
        std::vector<geom::VertexId> ring[2];
        for (u32 end = 0; end < 2; ++end)
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
                const geom::VertexId vertex =
                    builder.addVertex((end ? to : from) + (u * std::cos(a) + v * std::sin(a)) * radius);
                builder.addInfluence(vertex, bone, 1.0f);
                ring[end].push_back(vertex);
            }
        for (u32 k = 0; k < 8; ++k) {
            builder.addTriangle(ring[0][k], ring[0][(k + 1) % 8], ring[1][k]);
            builder.addTriangle(ring[0][(k + 1) % 8], ring[1][(k + 1) % 8], ring[1][k]);
        }
    };
    tube(thighPiece, {0, 8, 46}, {1, 8, 35}, 6.0f);
    tube(shinPiece, {2, 8, 25}, {0, 8, 6}, 4.5f);
    tube(tail, {-6, 0, 46}, {-30, 0, 40}, 3.0f);
    model.meshes.push_back(builder.build().mesh);
    using flakes::edit::fit::BoneCloud;
    using flakes::edit::fit::LimbBoneOf;
    CHECK(LimbBoneOf(model.nodes, thighPiece) == kThighL);
    CHECK(LimbBoneOf(model.nodes, shinPiece) == kShinL);
    CHECK(BoneCloud(model, kThighL, 0.25f).size() == 16u);
    CHECK(BoneCloud(model, kShinL, 0.25f).size() == 16u);
    CHECK(BoneCloud(model, thighPiece, 0.25f).empty());
    // A bone with a bone under it is no piece.
    CHECK(LimbBoneOf(model.nodes, tail) == tail);
    CHECK(BoneCloud(model, kPelvis, 0.25f).empty());
    // A click on a piece's skin names its helper.
    flakes::edit::RestSkin skin;
    skin.Build(model);
    CHECK(skin.BoneAt({{0.5f, 60, 40}, {0, -1, 0}}) == kThighL);
    CHECK(skin.BoneAt({{-18, 0, 120}, {0, 0, -1}}) == tail);
    // And the Body tool fits the helper from it.
    CHECK(edit::BoneShape(model, kThighL, PhysicsShapeKind::Capsule, 0.25f).has_value());
}

TEST_CASE("G-M2a an offset joint carries a named bone's skin, as a Reforged head's does", "[physics][create][modes]") {
    // The HD Footman's way: bone_head moves no vertex; hd_anim_bind_jnt, of no
    // role and alone under it, carries the skull, and the brows hang from it.
    Document document = Humanoid();
    Model& model = document.models[0];
    const auto add = [&](const char* name, u32 parent, NodeKind kind) {
        Node made;
        made.name = name;
        made.kind = kind;
        made.parent = parent;
        made.pivot = model.nodes.nodes[parent].pivot;
        return model.nodes.add(made);
    };
    const u32 face = add("hd_anim_bind_jnt", kHead, NodeKind::Bone);
    const u32 brow = add("L_eyebrow_bind_jnt", face, NodeKind::Bone);
    add("head_ref", kHead, NodeKind::Attachment); // an attachment is no limb
    const auto tube = [](geom::MeshBuilder& builder, u32 bone, Vector3f from, Vector3f to, f32 radius) {
        const Vector3f axis = (to - from).normalized();
        const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
        const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
        std::vector<geom::VertexId> ring[2];
        for (u32 end = 0; end < 2; ++end)
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
                const geom::VertexId vertex =
                    builder.addVertex((end ? to : from) + (u * std::cos(a) + v * std::sin(a)) * radius);
                builder.addInfluence(vertex, bone, 1.0f);
                ring[end].push_back(vertex);
            }
        for (u32 k = 0; k < 8; ++k) {
            builder.addTriangle(ring[0][k], ring[0][(k + 1) % 8], ring[1][k]);
            builder.addTriangle(ring[0][(k + 1) % 8], ring[1][(k + 1) % 8], ring[1][k]);
        }
    };
    model.meshes.clear();
    {
        geom::MeshBuilder builder;
        builder.addSection(MeshSection{});
        tube(builder, face, {0, 0, 86}, {0, 0, 98}, 7);
        tube(builder, brow, {6, -3, 93}, {6, 3, 93}, 1);
        tube(builder, kNeck, {0, 0, 80}, {0, 0, 86}, 4);
        model.meshes.push_back(builder.build().mesh);
    }

    using flakes::edit::fit::BoneCloud;
    using flakes::edit::fit::CloudSizes;
    using flakes::edit::fit::LimbBones;
    const auto sizesMatch = [](const Model& figure) {
        for (const f32 influence : {0.25f, 0.5f}) {
            const std::vector<u32> sizes = CloudSizes(figure, influence);
            REQUIRE(sizes.size() == figure.nodes.size());
            for (u32 n = 0; n < figure.nodes.size(); ++n) {
                INFO(figure.nodes.nodes[n].name << " at " << influence);
                CHECK(sizes[n] == BoneCloud(figure, n, influence).size());
            }
        }
    };
    CHECK(LimbBones(model)[face] == kHead);
    CHECK(LimbBones(model)[brow] == brow);
    CHECK(BoneCloud(model, kHead, 0.25f).size() == 16u);
    CHECK(BoneCloud(model, face, 0.25f).empty());
    CHECK(BoneCloud(model, brow, 0.25f).size() == 16u);
    sizesMatch(model);
    flakes::edit::RestSkin skin;
    skin.Build(model);
    CHECK(skin.BoneAt({{0, 60, 92}, {0, -1, 0}}) == kHead);
    CHECK(edit::BoneShape(model, kHead, PhysicsShapeKind::Capsule, 0.25f).has_value());

    // A head with skin of its own keeps its only child apart: the warrior's
    // ponytail stays the ponytail.
    {
        Model own = model;
        own.meshes.clear();
        geom::MeshBuilder builder;
        builder.addSection(MeshSection{});
        tube(builder, kHead, {0, 0, 86}, {0, 0, 98}, 7);
        tube(builder, face, {-4, 0, 92}, {-16, 0, 76}, 1.2f);
        own.meshes.push_back(builder.build().mesh);
        CHECK(LimbBones(own)[face] == face);
        CHECK(BoneCloud(own, kHead, 0.25f).size() == 16u);
        sizesMatch(own);
    }
    // Nor does one beside another bone under the head.
    {
        Model two = model;
        Node jaw;
        jaw.name = "jaw";
        jaw.kind = NodeKind::Bone;
        jaw.parent = kHead;
        two.nodes.add(jaw);
        CHECK(LimbBones(two)[face] == face);
    }
    // The Humanoid's, its twist bones' counted with their limbs.
    sizesMatch(Humanoid().models[0]);
}

// ---- G-M5a (EDIT_MODE_PHYSICS_MODES_PLAN.md §9): StarCraft II's None ----

TEST_CASE("G-M5a under StarCraft II None makes no ragdoll, and a Setup under it hangs from its anchor",
          "[physics][create][modes][sc2]") {
    Document document = Humanoid();
    document.declare(ProfileId::Sc2);
    document.defaultProfile = ProfileId::Sc2;
    using K = edit::PhysicsJoinTarget::Kind;
    // An empty model starts on a new ragdoll that starts on death.
    CHECK(edit::DefaultJoinTarget(document, 0).kind == K::NewRagdoll);
    CHECK(edit::DefaultJoinTarget(document, 0).start == RigStart::OnDeath);
    edit::EditSession session{document, ProfileId::Sc2};
    edit::PhysicsCreateForm form;
    form.target.kind = K::None;
    for (const u32 bone : {kPelvis, kSpine})
        REQUIRE(session.Commit(edit::AddBody(session.Document(), 0, bone, PhysicsShapeKind::Capsule, form, false, nullptr)));
    CHECK(session.Document().models[0].physics.rigs.empty());
    // Bodies no ragdoll holds: the row starts on None.
    CHECK(edit::DefaultJoinTarget(session.Document(), 0).kind == K::None);

    // A Setup under None: its bodies on from the start, hung from an anchor that
    // follows the animation, and no ragdoll.
    edit::EditSession setup{Humanoid(), ProfileId::Sc2};
    setup.Document().declare(ProfileId::Sc2);
    setup.Document().defaultProfile = ProfileId::Sc2;
    const u32 bones[] = {kThighL};
    REQUIRE(setup.Commit(edit::MakeSetup(setup.Document(), 0, bones, edit::SetupKind::HangingChain, form, "Chain", nullptr)));
    const PhysicsSet& physics = setup.Document().models[0].physics;
    CHECK(physics.rigs.empty());
    const PhysicsBody* anchor = physics.firstBodyOn(kPelvis);
    REQUIRE(anchor != nullptr);
    CHECK(edit::BodyStateOf(physics, *anchor, Game::StarCraft) == edit::BodyState::Follows);
    u32 links = 0;
    for (const PhysicsBody& body : physics.bodies)
        if (body.id != anchor->id) {
            ++links;
            CHECK(edit::BodyStateOf(physics, body, Game::StarCraft) == edit::BodyState::Dynamic);
        }
    CHECK(links >= 1);
    CHECK(std::any_of(physics.joints.begin(), physics.joints.end(),
                      [&](const PhysicsJoint& joint) { return joint.bodyA == anchor->id; }));
}
