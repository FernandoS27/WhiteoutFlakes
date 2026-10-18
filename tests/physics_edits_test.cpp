// The Physics workspace's edits (edit/physics_edits.h; WEM_PHYSICS_DESIGN.md
// §9, gate G-E): each verb one journal entry whose undo puts the document back
// to the byte and whose redo gives the edit back, and what each verb makes.
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/physics_edits.h"
#include "edit/physics_ragdoll.h"
#include "edit/pose_feed.h"

#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
using Catch::Approx;

namespace {

constexpr u32 kRoot = 0, kSpine = 1, kHead = 2, kArmL = 3, kArmR = 5;

/// A figure: a root, a spine with a head and two arms with hands, its rig
/// roles detected, and a marker with a limb's role. Mesh 0 is a tube of radius 5 round the spine from 10 to 50,
/// and a triangle on the head and on each hand; mesh 1 a sheet behind it, 5 by
/// 5 vertices, driven by the root.
wem::Document Figure() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, Vector3f pivot, wem::RigRole role, wem::RigSide side) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = wem::NodeKind::Bone;
        made.pivot = pivot;
        made.rig.role = role;
        made.rig.side = side;
        return model.nodes.add(made);
    };
    const u32 root = node("Root", wem::kInvalidNode, {0, 0, 0}, wem::RigRole::Body, wem::RigSide::Centre);
    const u32 spine = node("Spine", root, {0, 0, 10}, wem::RigRole::Spine, wem::RigSide::Centre);
    const u32 head = node("Head", spine, {0, 0, 50}, wem::RigRole::Head, wem::RigSide::Centre);
    const u32 armL = node("Arm_L", spine, {0, 10, 40}, wem::RigRole::Upper, wem::RigSide::Left);
    const u32 handL = node("Hand_L", armL, {0, 30, 40}, wem::RigRole::End, wem::RigSide::Left);
    const u32 armR = node("Arm_R", spine, {0, -10, 40}, wem::RigRole::Upper, wem::RigSide::Right);
    const u32 handR = node("Hand_R", armR, {0, -30, 40}, wem::RigRole::End, wem::RigSide::Right);
    // A reference the detector took for a shin: it drives nothing and holds nothing up.
    node("Ref_Knee", spine, {0, 5, 20}, wem::RigRole::Lower, wem::RigSide::Centre);

    {
        geom::MeshBuilder builder;
        builder.addSection(wem::MeshSection{});
        constexpr u32 kAround = 8;
        for (u32 ring = 0; ring < 5; ++ring) {
            for (u32 k = 0; k < kAround; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / kAround;
                const geom::VertexId v = builder.addVertex(
                    Vector3f{5.0f * std::cos(a), 5.0f * std::sin(a), 10.0f + 10.0f * static_cast<f32>(ring)});
                builder.addInfluence(v, spine, 1.0f);
            }
        }
        for (u32 ring = 0; ring + 1 < 5; ++ring) {
            for (u32 k = 0; k < kAround; ++k) {
                const u32 a = ring * kAround + k, b = ring * kAround + (k + 1) % kAround;
                builder.addTriangle(geom::VertexId(a), geom::VertexId(b), geom::VertexId(a + kAround));
                builder.addTriangle(geom::VertexId(b), geom::VertexId(b + kAround), geom::VertexId(a + kAround));
            }
        }
        for (const auto& [bone, at] : {std::pair{head, Vector3f{0, 0, 55}}, std::pair{handL, Vector3f{0, 32, 40}},
                                       std::pair{handR, Vector3f{0, -32, 40}}}) {
            std::array<geom::VertexId, 3> corner;
            for (u32 k = 0; k < 3; ++k) {
                corner[k] = builder.addVertex(at + Vector3f{static_cast<f32>(k) - 1.0f, 0.0f, k == 1 ? 1.0f : 0.0f});
                builder.addInfluence(corner[k], bone, 1.0f);
            }
            builder.addTriangle(corner[0], corner[1], corner[2]);
        }
        model.meshes.push_back(builder.build().mesh);
    }
    {
        geom::MeshBuilder builder;
        builder.addSection(wem::MeshSection{});
        constexpr u32 kSide = 5;
        for (u32 row = 0; row < kSide; ++row) {
            for (u32 column = 0; column < kSide; ++column) {
                const geom::VertexId v = builder.addVertex(
                    Vector3f{-6.0f, -10.0f + 5.0f * static_cast<f32>(column), 40.0f - 7.5f * static_cast<f32>(row)});
                builder.addInfluence(v, root, 1.0f);
            }
        }
        for (u32 row = 0; row + 1 < kSide; ++row) {
            for (u32 column = 0; column + 1 < kSide; ++column) {
                const u32 a = row * kSide + column;
                builder.addTriangle(geom::VertexId(a), geom::VertexId(a + kSide), geom::VertexId(a + 1));
                builder.addTriangle(geom::VertexId(a + 1), geom::VertexId(a + kSide), geom::VertexId(a + kSide + 1));
            }
        }
        model.meshes.push_back(builder.build().mesh);
    }
    return document;
}

/// The model-space ends of @p body's first capsule.
std::pair<Vector3f, Vector3f> WorldEnds(const wem::Model& model, const wem::PhysicsBody& body) {
    const auto [a, b] = wem::CapsuleEnds(body.shapes.front());
    const Matrix44f frame = edit::RestFrame(model.nodes, body.node);
    const auto through = [&](const Vector3f& p) {
        return Vector3f{p.x * frame.data[0][0] + p.y * frame.data[1][0] + p.z * frame.data[2][0] + frame.data[3][0],
                        p.x * frame.data[0][1] + p.y * frame.data[1][1] + p.z * frame.data[2][1] + frame.data[3][1],
                        p.x * frame.data[0][2] + p.y * frame.data[1][2] + p.z * frame.data[2][2] + frame.data[3][2]};
    };
    return {through(a), through(b)};
}

bool NoPhysicsErrors(const wem::Model& model) {
    wem::Diagnostics out;
    wem::CheckPhysics(model, out);
    for (const wem::Diagnostic& d : out.all())
        if (d.severity == wem::Severity::Error)
            UNSCOPED_INFO(d.message);
    return !out.hasErrors();
}

/// Runs @p verb and commits its edit, then checks one undo gives the document
/// back as it was and one redo the edit.
template <class Verb>
void UndoesToTheByte(edit::EditSession& session, Verb verb) {
    const wem::Document before = session.Document();
    edit::PhysicsEdit edit = verb();
    REQUIRE_FALSE(edit.empty());
    REQUIRE(session.Commit(std::move(edit)));
    const wem::Document after = session.Document();
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), after));
}

} // namespace

TEST_CASE("a body is a capsule fitted to what its node moves", "[physics_edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::Document original = session.Document();
    std::vector<u32> made;
    const std::vector<u32> nodes{kSpine};
    edit::PhysicsEdit edit = edit::AddBodies(session.Document(), 0, nodes, &made);
    REQUIRE_FALSE(edit.empty());
    REQUIRE(session.Commit(std::move(edit)));
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.physics.bodies.size() == 1u);
    const wem::PhysicsBody body = model.physics.bodies[0];
    CHECK(body.node == kSpine);
    CHECK(body.motion == wem::BodyMotion::Dynamic);
    REQUIRE(body.shapes.size() == 1u);
    CHECK(body.shapes[0].kind == wem::PhysicsShapeKind::Capsule);
    // The tube: radius 5 round the spine from 10, its caps inside it, up to
    // the head's triangle at 56, which no body of its own takes; the hands
    // beside it are too few to thicken it.
    CHECK(body.shapes[0].radius == Approx(5.0f).margin(1e-3));
    const auto [a, b] = WorldEnds(model, body);
    CHECK(a.z == Approx(15.0f).margin(1e-3));
    CHECK(b.z == Approx(51.0f).margin(1e-3));
    CHECK(std::abs(a.x) < 1e-3f);
    CHECK(std::abs(a.y) < 1e-3f);
    CHECK(NoPhysicsErrors(model));

    // A second on the head hangs from the spine's.
    const std::vector<u32> head{kHead};
    REQUIRE(session.Commit(edit::AddBodies(session.Document(), 0, head, &made)));
    REQUIRE(session.Document().models[0].physics.joints.size() == 1u);
    const wem::PhysicsJoint& joint = session.Document().models[0].physics.joints[0];
    CHECK(joint.bodyA == body.id);
    CHECK(joint.kind == wem::JointKind::ConeTwist);
    // Its frames meet at the head's pivot.
    CHECK(joint.frameA.data[3][2] == Approx(40.0f).margin(1e-3));
    CHECK(joint.frameB.data[3][2] == Approx(0.0f).margin(1e-3));
    // A node that has a body is not given another.
    CHECK(edit::CanAddBodies(session.Document(), 0, nodes) != nullptr);

    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), original));
}

TEST_CASE("a ragdoll from the rig is one rig that starts on death", "[physics_edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    REQUIRE(edit::CanRagdollFromRig(session.Document(), 0) == nullptr);
    std::vector<u32> made;
    UndoesToTheByte(session, [&] { return edit::RagdollFromRig(session.Document(), 0, "Ragdoll", &made); });
    const wem::PhysicsSet& physics = session.Document().models[0].physics;
    // Every node of the figure: root, spine, head, both arms and hands; not the marker.
    CHECK(physics.bodies.size() == 7u);
    CHECK(physics.joints.size() == 6u);
    REQUIRE(physics.rigs.size() == 1u);
    CHECK(physics.rigs[0].start == wem::RigStart::OnDeath);
    CHECK(physics.rigs[0].bodies.size() == 7u);
    CHECK(NoPhysicsErrors(session.Document().models[0]));
}

TEST_CASE("mirror states the left arm's body on the right arm", "[physics_edits]") {
    wem::Document document = Figure();
    const std::vector<u32> arms{kSpine, kArmL};
    edit::AddBodies(document, 0, arms, nullptr);
    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    const wem::PhysicsSet& physics = session.Document().models[0].physics;
    const u32 left = physics.firstBodyOn(kArmL)->id;
    const std::vector<u32> ids{left};
    std::vector<u32> made;
    UndoesToTheByte(session, [&] {
        return edit::MirrorRecords(session.Document(), 0, ids, wem::skinning::MirrorAxis::Y, &made);
    });
    const wem::Model& model = session.Document().models[0];
    const wem::PhysicsBody* right = model.physics.firstBodyOn(kArmR);
    REQUIRE(right != nullptr);
    const auto [la, lb] = WorldEnds(model, *model.physics.body(left));
    const auto [ra, rb] = WorldEnds(model, *right);
    CHECK(ra.y == Approx(-la.y).margin(1e-3));
    CHECK(rb.y == Approx(-lb.y).margin(1e-3));
    CHECK(ra.z == Approx(la.z).margin(1e-3));
    CHECK(right->shapes[0].radius == Approx(model.physics.body(left)->shapes[0].radius));
    // Its joint to the spine comes with it, meeting at the right arm's pivot.
    const auto joint = std::find_if(model.physics.joints.begin(), model.physics.joints.end(),
                                    [&](const wem::PhysicsJoint& j) { return j.bodyB == right->id; });
    REQUIRE(joint != model.physics.joints.end());
    CHECK(joint->bodyA == model.physics.firstBodyOn(kSpine)->id);
    CHECK(joint->frameB.data[3][0] == Approx(0.0f).margin(1e-3));
    CHECK(joint->frameB.data[3][1] == Approx(0.0f).margin(1e-3));
    CHECK(NoPhysicsErrors(model));
}

TEST_CASE("a rig made from a ragdoll stage is the chain the stage names", "[physics_edits]") {
    wem::Document document = Figure();
    wem::PoseStage stage;
    stage.id = 1;
    stage.name = "Tail";
    stage.kind = wem::StageKind::Ragdoll;
    stage.driven = {kSpine, kHead};
    document.models[0].poseStages.push_back(stage);
    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    REQUIRE(edit::CanRigFromStage(session.Document(), 0, 0) == nullptr);
    std::vector<u32> made;
    UndoesToTheByte(session, [&] { return edit::RigFromStage(session.Document(), 0, 0, &made); });
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.physics.rigs.size() == 1u);
    CHECK(model.poseStages[0].rig == model.physics.rigs[0].id);
    CHECK(model.physics.rigs[0].bodies.size() == 2u);
    // Hung from a body that follows the root.
    const wem::PhysicsBody* anchor = model.physics.firstBodyOn(kRoot);
    REQUIRE(anchor != nullptr);
    CHECK(anchor->motion == wem::BodyMotion::Kinematic);
    CHECK(model.physics.joints.size() == 2u);
    CHECK(edit::CanRigFromStage(session.Document(), 0, 0) != nullptr);
    CHECK(NoPhysicsErrors(model));
}

TEST_CASE("make cloth copies a section into a cage that drives it", "[physics_edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    REQUIRE(edit::CanMakeCloth(session.Document(), 0, 1, 0) == nullptr);
    std::vector<u32> made;
    UndoesToTheByte(session, [&] { return edit::MakeCloth(session.Document(), 0, 1, 0, &made); });
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.physics.cloths.size() == 1u);
    const wem::Cloth& cloth = model.physics.cloths[0];
    const wem::Mesh& mesh = model.meshes[1];
    REQUIRE(mesh.sections.size() == 2u);
    CHECK(cloth.cage == (wem::SectionRef{1, 1}));
    CHECK(wem::hasFlag(mesh.sections[1].flags, wem::SectionFlags::ClothSimulated));
    CHECK(wem::hasFlag(mesh.sections[1].flags, wem::SectionFlags::Hidden));
    CHECK(wem::hasFlag(mesh.sections[0].flags, wem::SectionFlags::ClothInfluenced));
    // 25 particles, the top row of five pinned.
    const std::vector<u8> cage = edit::CageVertices(model, cloth);
    CHECK(std::count(cage.begin(), cage.end(), u8{1}) == 25);
    const auto movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    u32 pinned = 0;
    for (u32 v = 0; v < cage.size(); ++v) {
        if (cage[v] == 0)
            continue;
        pinned += movable[v] == 0 ? 1 : 0;
        CHECK((movable[v] == 0) == (positions[v].z == 40.0f));
    }
    CHECK(pinned == 5u);
    // Each drawn vertex follows the particle standing where it stands.
    const auto lanes = mesh.attributes.get<std::array<u32, 4>>(geom::names::kClothBindVertex, geom::Domain::Vertex);
    const auto weights = mesh.attributes.get<std::array<f32, 4>>(geom::names::kClothBindWeight, geom::Domain::Vertex);
    u32 bound = 0;
    for (u32 v = 0; v < cage.size(); ++v) {
        if (cage[v] != 0 || lanes[v][0] == geom::kInvalidId)
            continue;
        ++bound;
        CHECK(cage[lanes[v][0]] == 1);
        CHECK(positions[lanes[v][0]] == positions[v]);
        CHECK(weights[v][0] == 1.0f);
    }
    CHECK(bound == 25u);
    CHECK(NoPhysicsErrors(model));
    CHECK(edit::CanMakeCloth(session.Document(), 0, 1, 0) != nullptr);
}

TEST_CASE("a pin stroke is one entry over the cage's pins", "[physics_edits]") {
    wem::Document document = Figure();
    edit::MakeCloth(document, 0, 1, 0, nullptr);
    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    const wem::Cloth& cloth = session.Document().models[0].physics.cloths[0];
    edit::PhysicsState before = edit::CapturePhysics(session.Document(), 0, true);
    std::vector<u32> particles;
    const std::vector<u8> cage = edit::CageVertices(session.Document().models[0], cloth);
    for (u32 v = 0; v < cage.size(); ++v)
        if (cage[v] != 0)
            particles.push_back(v);
    CHECK(edit::WritePins(session.Document().models[0], cloth.cage.mesh, particles, false) == 20u);
    edit::PhysicsEdit edit = edit::FinishPhysics(session.Document(), 0, std::move(before));
    CHECK_FALSE(edit.empty());
    const wem::Document painted = session.Document();
    REQUIRE(session.Commit(std::move(edit)));
    REQUIRE(session.Undo());
    const auto movable = session.Document().models[0].meshes[1].attributes.get<u8>(geom::names::kClothMovable,
                                                                                   geom::Domain::Vertex);
    CHECK(std::count(movable.begin(), movable.end(), u8{1}) == 20);
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), painted));
}

TEST_CASE("removing a body takes its joints, its rig place and its switch", "[physics_edits]") {
    wem::Document document = Figure();
    edit::RagdollFromRig(document, 0, "Ragdoll", nullptr);
    wem::Model& model = document.models[0];
    const u32 spine = model.physics.firstBodyOn(kSpine)->id;
    const u32 channel = wem::PhysicsSwitchChannel(model, spine, wem::Channel::PhysicsDynamic);
    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    const std::vector<u32> ids{spine};
    UndoesToTheByte(session, [&] { return edit::RemoveRecords(session.Document(), 0, ids); });
    const wem::Model& after = session.Document().models[0];
    CHECK(after.physics.body(spine) == nullptr);
    // The spine's four go: to the root, the head and each arm.
    CHECK(after.physics.joints.size() == 2u);
    CHECK(after.physics.rigs[0].bodies.size() == 6u);
    CHECK(after.animChannels.find(channel)->target.sub == 0u);
    CHECK(NoPhysicsErrors(after));
}

TEST_CASE("a changed record undoes to the byte, and an unchanged one is no entry", "[physics_edits]") {
    wem::Document document = Figure();
    const std::vector<u32> nodes{kSpine, kHead};
    edit::AddBodies(document, 0, nodes, nullptr);
    std::vector<u32> made;
    const std::vector<u32> hand{kSpine};
    edit::AddColliders(document, 0, hand, &made);
    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    const wem::PhysicsSet& physics = session.Document().models[0].physics;

    wem::PhysicsBody body = physics.bodies[0];
    CHECK(edit::SetBody(session.Document(), 0, body).empty());
    body.motion = wem::BodyMotion::Kinematic;
    body.linearDamping = 0.5f;
    UndoesToTheByte(session, [&] { return edit::SetBody(session.Document(), 0, body); });

    wem::PhysicsJoint joint = physics.joints[0];
    joint.cone = 0.25f;
    UndoesToTheByte(session, [&] { return edit::SetJoint(session.Document(), 0, joint); });

    REQUIRE(physics.colliders.size() == 1u);
    wem::ClothCollider collider = physics.colliders[0];
    CHECK(collider.radius == Approx(5.0f).margin(1e-3));
    CHECK(collider.length == Approx(30.0f).margin(1e-3));
    collider.radius = 2.0f;
    UndoesToTheByte(session, [&] { return edit::SetCollider(session.Document(), 0, collider); });

    const std::vector<u32> refit{physics.bodies[0].id};
    wem::PhysicsBody moved = physics.bodies[0];
    moved.shapes[0].radius = 1.0f;
    session.Commit(edit::SetBody(session.Document(), 0, moved));
    UndoesToTheByte(session, [&] { return edit::FitShapes(session.Document(), 0, refit); });
    CHECK(session.Document().models[0].physics.bodies[0].shapes[0].radius == Approx(5.0f).margin(1e-3));
}

TEST_CASE("connect joins two bodies, and a kind turns the frame to what it moves about", "[physics_edits]") {
    wem::Document document = Figure();
    // Two bodies with none above them, so neither is joined yet.
    const std::vector<u32> head{kHead};
    edit::AddBodies(document, 0, head, nullptr);
    const std::vector<u32> spine{kSpine};
    edit::AddBodies(document, 0, spine, nullptr);
    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    const wem::PhysicsSet& physics = session.Document().models[0].physics;
    REQUIRE(physics.joints.empty());
    const u32 headBody = physics.firstBodyOn(kHead)->id, spineBody = physics.firstBodyOn(kSpine)->id;
    const std::vector<u32> one{headBody};
    CHECK(edit::CanConnect(session.Document(), 0, one) != nullptr);
    // Picked head first: Join reads them parents first, and the spine, higher
    // in the tree, holds the head.
    edit::PhysicsSelection picks;
    picks.Add({edit::PhysicsPick::Kind::Body, headBody});
    picks.Add({edit::PhysicsPick::Kind::Body, spineBody});
    const std::vector<u32> both =
        edit::Resolve(session.Document().models[0], picks, edit::PhysicsNeed::BodiesInTreeOrder).ids;
    CHECK(both == std::vector<u32>{spineBody, headBody});
    REQUIRE(edit::CanConnect(session.Document(), 0, both) == nullptr);
    std::vector<u32> made;
    UndoesToTheByte(session, [&] { return edit::ConnectBodies(session.Document(), 0, both, &made); });
    REQUIRE(physics.joints.size() == 1u);
    const wem::PhysicsJoint joint = physics.joints[0];
    CHECK(joint.bodyA == spineBody);
    CHECK(joint.bodyB == headBody);
    CHECK(joint.kind == wem::JointKind::ConeTwist);
    CHECK(joint.frameA.data[3][2] == Approx(40.0f).margin(1e-3));
    CHECK(joint.frameB.data[3][2] == Approx(0.0f).margin(1e-3));
    CHECK(edit::CanConnect(session.Document(), 0, both) != nullptr);

    // A hinge's axis goes across the bone, a cone-twist's along it.
    UndoesToTheByte(session, [&] { return edit::RetypeJoint(session.Document(), 0, joint.id, wem::JointKind::Revolute); });
    const wem::PhysicsJoint hinge = physics.joints[0];
    CHECK(hinge.kind == wem::JointKind::Revolute);
    CHECK(hinge.limitEnabled);
    CHECK(hinge.lower < hinge.upper);
    CHECK(std::abs(hinge.frameA.data[2][2]) < 1e-3f);
    CHECK(hinge.frameA.data[3][2] == Approx(40.0f).margin(1e-3));
    CHECK(edit::RetypeJoint(session.Document(), 0, joint.id, wem::JointKind::Revolute).empty());
    // And back: the cone-twist it was, along the head's own capsule.
    UndoesToTheByte(session, [&] { return edit::RetypeJoint(session.Document(), 0, joint.id, wem::JointKind::ConeTwist); });
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c) {
            CHECK(physics.joints[0].frameA.data[r][c] == Approx(joint.frameA.data[r][c]).margin(1e-4));
            CHECK(physics.joints[0].frameB.data[r][c] == Approx(joint.frameB.data[r][c]).margin(1e-4));
        }

    // Moved off and fitted back to where the head's bone starts.
    wem::PhysicsJoint moved = physics.joints[0];
    moved.frameA.data[3][2] = 20.0f;
    moved.frameB.data[3][2] = -20.0f;
    moved.cone = 0.1f;
    REQUIRE(session.Commit(edit::SetJoint(session.Document(), 0, moved)));
    const std::vector<u32> fit{joint.id};
    UndoesToTheByte(session, [&] { return edit::FitShapes(session.Document(), 0, fit); });
    CHECK(physics.joints[0].frameA.data[3][2] == Approx(40.0f).margin(1e-3));
    CHECK(physics.joints[0].cone > 0.5f);
    CHECK(NoPhysicsErrors(session.Document().models[0]));
}

// ---- StarCraft II (EDIT_MODE_SC2_PHYSICS_PLAN.md S8c, S8d) ------------------

TEST_CASE("an .m3 pose feed sends a body's bone only while the actor's own physics waits", "[physics_edits][sc2]") {
    wem::Document document = Figure();
    REQUIRE_FALSE(edit::AddBodies(document, 0, std::vector<u32>{kSpine}, nullptr).empty());
    const wem::NodeTree& tree = document.models[0].nodes;
    edit::NodePose pose;
    pose.frame.assign(tree.size(), Matrix44f::identity());
    std::vector<i32> targets(tree.size());
    for (u32 n = 0; n < tree.size(); ++n)
        targets[n] = static_cast<i32>(n);
    const auto feeds = [&](bool bodies, u32 node) {
        const std::vector<NodeOverride> fed = edit::M3PoseOverrides(document, 0, pose, targets, bodies);
        return std::any_of(fed.begin(), fed.end(), [&](const NodeOverride& o) { return o.node == static_cast<i32>(node); });
    };
    CHECK_FALSE(feeds(false, kSpine));
    CHECK(feeds(true, kSpine));
    CHECK(feeds(false, kHead));
    CHECK(feeds(true, kHead));
}

TEST_CASE("a body's own edit draws nothing an .m3 actor shows but through its physics", "[physics_edits][sc2]") {
    wem::Document document = Figure();
    REQUIRE_FALSE(edit::AddBodies(document, 0, std::vector<u32>{kSpine, kHead}, nullptr).empty());
    wem::PhysicsBody body = document.models[0].physics.bodies.front();
    body.linearDamping += 0.5f;
    const edit::EditStep damped(edit::SetBody(document, 0, body));
    CHECK(edit::PhysicsDrawsNothing(damped));
    // A cloth collider is drawn by the actor's own cloth.
    const edit::EditStep collider(edit::AddColliders(document, 0, std::vector<u32>{kSpine}, nullptr));
    CHECK_FALSE(edit::PhysicsDrawsNothing(collider));
}

TEST_CASE("a body made on a StarCraft document carries its material", "[physics_edits][sc2]") {
    wem::Document document = Figure();
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    std::vector<u32> made;
    REQUIRE_FALSE(edit::AddBodies(document, 0, std::vector<u32>{kSpine}, &made).empty());
    const wem::PhysicsBody* body = document.models[0].physics.body(made.front());
    REQUIRE(body != nullptr);
    REQUIRE(body->sc2.has_value());
    CHECK(body->sc2->physicsMaterial == 4);
    // Warcraft III's are made as they always were.
    wem::Document wc3 = Figure();
    REQUIRE_FALSE(edit::AddBodies(wc3, 0, std::vector<u32>{kSpine}, &made).empty());
    CHECK_FALSE(wc3.models[0].physics.bodies.front().sc2.has_value());
}
