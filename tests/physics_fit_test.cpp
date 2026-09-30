// G-F (EDIT_MODE_PHYSICS_REDESIGN.md §8.8, §13.2, §13.5; plan R1): each shape
// kind fitted to a synthetic cloud, a shape's kind changed where it stands,
// every kind weighed, and the range presets a joint takes.
#include "edit/physics_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_tune.h"

#include <whiteout/models/m3/physics_cook.h>
#include <whiteout/models/wem/geometry/builder.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
namespace fit = edit::fit;
using Catch::Approx;
using Kind = wem::PhysicsShapeKind;

namespace {

constexpr f32 kDegree = 0.017453293f;
constexpr f32 kPi = 3.14159265f;

/// One bone at the origin, a pivot rig: its frame at rest is where it stands.
wem::NodeTree OneBone() {
    wem::NodeTree tree;
    tree.rig = wem::RigConvention::PivotRelative;
    wem::Node node;
    node.name = "bone";
    node.kind = wem::NodeKind::Bone;
    tree.add(node);
    return tree;
}

/// Points over a tube of @p radius round +Z, from @p from to @p to.
std::vector<Vector3f> Tube(f32 radius, f32 from, f32 to) {
    std::vector<Vector3f> out;
    for (int ring = 0; ring <= 30; ++ring)
        for (int k = 0; k < 24; ++k) {
            const f32 a = 2.0f * kPi * static_cast<f32>(k) / 24.0f;
            out.push_back(Vector3f{radius * std::cos(a), radius * std::sin(a),
                                   from + (to - from) * static_cast<f32>(ring) / 30.0f});
        }
    return out;
}

/// Model-space frame of @p shape on the bone at the origin, and where its
/// middle stands.
Vector3f MiddleOf(const wem::PhysicsShape& shape) {
    const auto [frame, half] = fit::ShapeFrame(shape);
    return fit::Origin(frame);
}

wem::PhysicsBody Weighed(wem::PhysicsShape shape) {
    shape.material.density = 1.0f;
    wem::PhysicsBody body;
    body.node = 0;
    body.shapes = {shape};
    return body;
}

/// A leg of three bones and a pelvis, the knee bent 20° at rest, each with a
/// tube of skin; bodies on each and their joints, as Add body makes them.
wem::Document Leg() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    wem::Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, Vector3f pivot, wem::RigRole role) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = wem::NodeKind::Bone;
        made.pivot = pivot;
        made.rig.role = role;
        made.rig.limb = role == wem::RigRole::Body ? wem::RigLimb::Other : wem::RigLimb::Leg;
        return model.nodes.add(made);
    };
    const f32 s = std::sin(20.0f * kDegree), c = std::cos(20.0f * kDegree);
    const u32 pelvis = node("pelvis", wem::kInvalidNode, {0, 0, 45}, wem::RigRole::Body);
    const u32 thigh = node("thigh", pelvis, {0, 0, 40}, wem::RigRole::Upper);
    const u32 shin = node("shin", thigh, {0, 0, 20}, wem::RigRole::Lower);
    const u32 foot = node("foot", shin, {20 * s, 0, 20 - 20 * c}, wem::RigRole::End);
    geom::MeshBuilder builder;
    builder.addSection(wem::MeshSection{});
    const auto tube = [&](u32 bone, Vector3f from, Vector3f to, f32 radius) {
        const Vector3f axis = (to - from).normalized();
        const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
        const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
        for (u32 ring = 0; ring < 4; ++ring)
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = 2.0f * kPi * static_cast<f32>(k) / 8.0f;
                builder.addInfluence(builder.addVertex(from + (to - from) * (static_cast<f32>(ring) / 3.0f) +
                                                       (u * std::cos(a) + v * std::sin(a)) * radius),
                                     bone, 1.0f);
            }
    };
    tube(pelvis, {0, 0, 40}, {0, 0, 50}, 8);
    tube(thigh, {0, 0, 40}, {0, 0, 20}, 5);
    tube(shin, {0, 0, 20}, {20 * s, 0, 20 - 20 * c}, 4);
    tube(foot, {20 * s, 0, 20 - 20 * c}, {20 * s + 8, 0, 20 - 20 * c}, 3);
    model.meshes.push_back(builder.build().mesh);
    const std::vector<u32> nodes{pelvis, thigh, shin, foot};
    edit::AddBodies(document, 0, nodes, nullptr);
    return document;
}

/// The joint holding @p node's body, and the two bodies.
struct Held {
    wem::PhysicsJoint joint;
    wem::PhysicsBody holder, held;
};

Held JointAbove(const wem::Model& model, u32 node) {
    const wem::PhysicsBody* held = model.physics.firstBodyOn(node);
    REQUIRE(held != nullptr);
    for (const wem::PhysicsJoint& joint : model.physics.joints)
        if (joint.bodyB == held->id)
            return {joint, *model.physics.body(joint.bodyA), *held};
    FAIL("no joint above");
    return {};
}

} // namespace

TEST_CASE("each kind fits a cloud of its own shape", "[physics_fit]") {
    const wem::NodeTree tree = OneBone();
    const fit::FitParams params;
    SECTION("a tube gives a capsule and a cylinder") {
        const std::vector<Vector3f> cloud = Tube(3.0f, 0.0f, 30.0f);
        const wem::PhysicsShape capsule =
            fit::FitShape(Kind::Capsule, tree, 0, cloud, Vector3f{0, 0, 30}, params);
        REQUIRE(capsule.kind == Kind::Capsule);
        CHECK(capsule.radius == Approx(3.0f).epsilon(0.02));
        const auto [a, b] = wem::CapsuleEnds(capsule);
        CHECK(std::min(a.z, b.z) - capsule.radius == Approx(0.0f).margin(0.6f));
        CHECK(std::max(a.z, b.z) + capsule.radius == Approx(30.0f).epsilon(0.02));
        const wem::PhysicsShape cylinder =
            fit::FitShape(Kind::Cylinder, tree, 0, cloud, Vector3f{0, 0, 30}, params);
        REQUIRE(cylinder.kind == Kind::Cylinder);
        CHECK(cylinder.radius == Approx(3.0f).epsilon(0.02));
        CHECK(cylinder.length == Approx(30.0f).epsilon(0.02));
        CHECK(MiddleOf(cylinder).z == Approx(15.0f).epsilon(0.02));
    }
    SECTION("a slab gives a box, its thin side across it") {
        // 20 wide in x, 4 thick in y, 30 long up the bone.
        std::vector<Vector3f> cloud;
        for (int i = 0; i <= 20; ++i)
            for (int k = 0; k <= 30; ++k) {
                const f32 x = -10.0f + static_cast<f32>(i), z = static_cast<f32>(k);
                cloud.push_back({x, 2.0f, z});
                cloud.push_back({x, -2.0f, z});
            }
        for (int j = 0; j <= 4; ++j)
            for (int k = 0; k <= 30; ++k) {
                cloud.push_back({10.0f, -2.0f + static_cast<f32>(j), static_cast<f32>(k)});
                cloud.push_back({-10.0f, -2.0f + static_cast<f32>(j), static_cast<f32>(k)});
            }
        const wem::PhysicsShape box = fit::FitShape(Kind::Box, tree, 0, cloud, Vector3f{0, 0, 30}, params);
        REQUIRE(box.kind == Kind::Box);
        CHECK(box.halfExtents.x == Approx(10.0f).epsilon(0.02));
        CHECK(box.halfExtents.y == Approx(2.0f).epsilon(0.02));
        CHECK(box.halfExtents.z == Approx(15.0f).epsilon(0.02));
        // Its thin axis is the world's Y, its long one the bone.
        CHECK(std::abs(fit::Through(box.transform, Vector3f{0, 1, 0}).y - fit::Origin(box.transform).y) > 0.99f);
        CHECK(std::abs(fit::Through(box.transform, Vector3f{0, 0, 1}).z - fit::Origin(box.transform).z) > 0.99f);
    }
    SECTION("a ball gives a sphere") {
        std::vector<Vector3f> cloud;
        for (int i = 1; i < 12; ++i)
            for (int k = 0; k < 24; ++k) {
                const f32 polar = kPi * static_cast<f32>(i) / 12.0f, a = 2.0f * kPi * static_cast<f32>(k) / 24.0f;
                cloud.push_back(Vector3f{5.0f * std::sin(polar) * std::cos(a), 5.0f * std::sin(polar) * std::sin(a),
                                         10.0f + 5.0f * std::cos(polar)});
            }
        const wem::PhysicsShape sphere =
            fit::FitShape(Kind::Sphere, tree, 0, cloud, Vector3f{0, 0, 20}, params);
        REQUIRE(sphere.kind == Kind::Sphere);
        CHECK(sphere.radius == Approx(5.0f).epsilon(0.02));
        CHECK((MiddleOf(sphere) - Vector3f{0, 0, 10}).length() < 0.1f);
    }
    SECTION("a hull keeps its budget and holds every point") {
        std::vector<Vector3f> cloud;
        for (int i = 0; i < 30; ++i) {
            const f32 t = static_cast<f32>(i) / 30.0f;
            cloud.push_back(Vector3f{std::sin(t * 9.0f) * 0.9f, std::cos(t * 7.0f) * 0.9f, 10.0f + t * 1.8f - 0.9f});
        }
        for (int k = 0; k < 8; ++k)
            cloud.push_back(Vector3f{(k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : -1.0f, 10.0f + ((k & 4) ? 1.0f : -1.0f)});
        const wem::PhysicsShape hull =
            fit::FitShape(Kind::ConvexHull, tree, 0, cloud, Vector3f{0, 0, 20}, params);
        REQUIRE(hull.kind == Kind::ConvexHull);
        CHECK(hull.points.size() == 8u);
        std::vector<Vector3f> model;
        for (const Vector3f& p : hull.points)
            model.push_back(fit::Through(hull.transform, p));
        std::vector<std::array<u32, 3>> triangles;
        REQUIRE(m3::HullTriangles(model, triangles));
        for (const Vector3f& p : cloud) {
            f32 out = -1e30f;
            for (const std::array<u32, 3>& t : triangles) {
                const Vector3f n = cross(model[t[1]] - model[t[0]], model[t[2]] - model[t[0]]).normalized();
                out = std::max(out, n.dot(p - model[t[0]]));
            }
            CHECK(out <= 1e-4f);
        }
    }
    SECTION("thickness scales the cross-section, and a far cluster does not blow it up") {
        std::vector<Vector3f> cloud = Tube(4.0f, 0.0f, 30.0f);
        // A pauldron: a few points far out to one side.
        for (int k = 0; k < 10; ++k)
            cloud.push_back(Vector3f{14.0f, 0.0f, static_cast<f32>(k)});
        fit::FitParams thick;
        thick.thickness = 1.5f;
        const f32 normal = fit::FitShape(Kind::Capsule, tree, 0, cloud, Vector3f{0, 0, 30}, params).radius;
        CHECK(normal == Approx(4.0f).epsilon(0.1));
        CHECK(fit::FitShape(Kind::Capsule, tree, 0, cloud, Vector3f{0, 0, 30}, thick).radius ==
              Approx(normal * 1.5f));
    }
}

TEST_CASE("a shape changed to another kind keeps its place and roughly its size", "[physics_fit]") {
    wem::PhysicsShape capsule;
    capsule.kind = Kind::Capsule;
    capsule.points = {Vector3f{1, 2, 3}, Vector3f{1, 2, 13}};
    capsule.radius = 2.0f;
    capsule.material.density = 321.0f;
    const Vector3f centre{1, 2, 8};
    std::vector<wem::PhysicsShape> shapes{capsule};
    for (const Kind kind : {Kind::Box, Kind::Sphere, Kind::Cylinder, Kind::ConvexHull, Kind::TriangleMesh})
        shapes.push_back(fit::ChangeShapeKind(capsule, kind, 16));
    // Every kind from every kind stands where the capsule stood.
    for (const wem::PhysicsShape& from : shapes)
        for (const Kind to : {Kind::Box, Kind::Sphere, Kind::Capsule, Kind::Cylinder, Kind::ConvexHull,
                              Kind::TriangleMesh}) {
            CAPTURE(static_cast<int>(from.kind), static_cast<int>(to));
            const wem::PhysicsShape made = fit::ChangeShapeKind(from, to, 16);
            CHECK(made.kind == to);
            CHECK((MiddleOf(made) - centre).length() < 0.05f);
            CHECK(made.material.density == 321.0f);
        }
    // §13.2's sizes: a capsule's radius as a cylinder's, as long as it and
    // its caps; a sphere as wide as the largest half-size; a box over it.
    const wem::PhysicsShape cylinder = fit::ChangeShapeKind(capsule, Kind::Cylinder);
    CHECK(cylinder.radius == 2.0f);
    CHECK(cylinder.length == Approx(14.0f));
    const wem::PhysicsShape back = fit::ChangeShapeKind(cylinder, Kind::Capsule);
    CHECK(back.radius == 2.0f);
    const auto [a, b] = wem::CapsuleEnds(back);
    CHECK((b - a).length() == Approx(10.0f));
    CHECK(fit::ChangeShapeKind(capsule, Kind::Sphere).radius == Approx(7.0f));
    const wem::PhysicsShape box = fit::ChangeShapeKind(capsule, Kind::Box);
    CHECK(box.halfExtents.x == Approx(2.0f));
    CHECK(box.halfExtents.y == Approx(2.0f));
    CHECK(box.halfExtents.z == Approx(7.0f));
    // A hull over its surface keeps its budget.
    CHECK(fit::ChangeShapeKind(capsule, Kind::ConvexHull, 8).points.size() <= 8u);
}

TEST_CASE("every kind weighs its volume", "[physics_fit]") {
    const wem::NodeTree tree = OneBone();
    wem::PhysicsShape sphere;
    sphere.kind = Kind::Sphere;
    sphere.radius = 2.0f;
    CHECK(fit::MassOf(tree, Weighed(sphere)) == Approx(4.0f / 3.0f * kPi * 8.0f));
    wem::PhysicsShape box;
    box.kind = Kind::Box;
    box.halfExtents = {1, 2, 3};
    CHECK(fit::MassOf(tree, Weighed(box)) == Approx(48.0f));
    wem::PhysicsShape cylinder;
    cylinder.kind = Kind::Cylinder;
    cylinder.radius = 1.0f;
    cylinder.length = 4.0f;
    CHECK(fit::MassOf(tree, Weighed(cylinder)) == Approx(4.0f * kPi));
    wem::PhysicsShape capsule;
    capsule.kind = Kind::Capsule;
    capsule.points = {Vector3f{0, 0, 0}, Vector3f{0, 0, 4}};
    capsule.radius = 1.0f;
    CHECK(fit::MassOf(tree, Weighed(capsule)) == Approx(kPi * (4.0f + 4.0f / 3.0f)));
    wem::PhysicsShape hull;
    hull.kind = Kind::ConvexHull;
    for (int k = 0; k < 8; ++k)
        hull.points.push_back(Vector3f{(k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : -1.0f, (k & 4) ? 1.0f : -1.0f});
    CHECK(fit::MassOf(tree, Weighed(hull)) == Approx(8.0f));
    wem::PhysicsShape mesh = fit::ChangeShapeKind(hull, Kind::TriangleMesh);
    CHECK(fit::MassOf(tree, Weighed(mesh)) == 0.0f);
}

TEST_CASE("the range presets scale the rig's table", "[physics_fit]") {
    const wem::Document document = Leg();
    const wem::Model& model = document.models[0];
    const fit::Figure figure(model);
    // The knee, bent 20° at rest: a hinge from straight to 150°, stored from rest.
    Held knee = JointAbove(model, 2);
    REQUIRE(knee.joint.kind == wem::JointKind::Revolute);
    edit::ApplyRange(knee.joint, figure, knee.holder, knee.held, edit::RangePreset::Normal);
    CHECK(knee.joint.lower == Approx(-20.0f * kDegree).margin(1e-3));
    CHECK(knee.joint.upper == Approx(130.0f * kDegree).margin(1e-3));
    edit::ApplyRange(knee.joint, figure, knee.holder, knee.held, edit::RangePreset::Stiff);
    CHECK(knee.joint.upper == Approx(70.0f * kDegree).margin(1e-3));
    edit::ApplyRange(knee.joint, figure, knee.holder, knee.held, edit::RangePreset::Loose);
    CHECK(knee.joint.upper == Approx(145.0f * kDegree).margin(1e-3));
    CHECK(knee.joint.lower == Approx(-20.0f * kDegree).margin(1e-3));
    edit::ApplyRange(knee.joint, figure, knee.holder, knee.held, edit::RangePreset::Free);
    CHECK_FALSE(knee.joint.limitEnabled);

    // The hip: a leg's upper bone swings 55° and twists 20°.
    Held hip = JointAbove(model, 1);
    REQUIRE(hip.joint.kind == wem::JointKind::ConeTwist);
    edit::ApplyRange(hip.joint, figure, hip.holder, hip.held, edit::RangePreset::Normal);
    CHECK(hip.joint.cone == Approx(55.0f * kDegree));
    CHECK(hip.joint.upper == Approx(20.0f * kDegree));
    edit::ApplyRange(hip.joint, figure, hip.holder, hip.held, edit::RangePreset::Stiff);
    CHECK(hip.joint.cone == Approx(55.0f * 0.6f * kDegree));
    CHECK(hip.joint.lower == Approx(-20.0f * 0.6f * kDegree));
    edit::ApplyRange(hip.joint, figure, hip.holder, hip.held, edit::RangePreset::Loose);
    CHECK(hip.joint.cone == Approx(82.5f * kDegree));
    edit::ApplyRange(hip.joint, figure, hip.holder, hip.held, edit::RangePreset::Free);
    CHECK(hip.joint.cone == Approx(170.0f * kDegree));
    CHECK_FALSE(hip.joint.limitEnabled);
    // A hanging chain's own row.
    edit::ApplyRange(hip.joint, figure, hip.holder, hip.held, edit::RangePreset::Normal, true);
    CHECK(hip.joint.cone == Approx(40.0f * kDegree));
    CHECK(hip.joint.lower == Approx(-20.0f * kDegree));
    CHECK(hip.joint.upper == Approx(20.0f * kDegree));
    // By role turns a knee made a cone-twist back into the hinge it is.
    Held turned = JointAbove(model, 2);
    fit::ShapeJoint(turned.joint, figure, turned.holder, turned.held, wem::JointKind::ConeTwist,
                    fit::JointOrigin(model, turned.joint));
    edit::ApplyRange(turned.joint, figure, turned.holder, turned.held, edit::RangePreset::ByRole);
    CHECK(turned.joint.kind == wem::JointKind::Revolute);
    CHECK(turned.joint.upper == Approx(130.0f * kDegree).margin(1e-3));
}
