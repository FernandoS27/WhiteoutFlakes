// What Diablo IV's ragdoll controller adds to Snowball's joints (D4_PHYSICS_PLAN.md §1):
// the mass conditioning over a jointed chain, a joint replaced in place, and the motor
// setters a rig going limp calls.

#include "snowball/joint.h"
#include "snowball/polytope.h"
#include "snowball/scene.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

namespace sb = ::snowball;
using sb::f32;

namespace {

sb::BodyId AddBox(sb::Scene& scene, sb::ShapeStore& shapes, f32 z, f32 density, sb::BodyType type) {
    sb::BodyDef def;
    def.type = type;
    def.position = sb::Vec4{0.0f, 0.0f, z, 0.0f};
    const sb::BodyId body = scene.AddBody(def);
    scene.AddFixture(body, shapes.Add(sb::MakeBox(sb::Vec4{0.25f, 0.25f, 0.25f, 0.0f})), density, 0.5f, 0.0f);
    return body;
}

sb::JointId Ball(sb::Scene& scene, sb::BodyId a, sb::BodyId b) {
    sb::JointDef def;
    def.kind = sb::JointKind::Spherical;
    def.bodyA = a;
    def.bodyB = b;
    def.localAnchorA = sb::Vec4{0.0f, 0.0f, -0.5f, 0.0f};
    def.localAnchorB = sb::Vec4{0.0f, 0.0f, 0.5f, 0.0f};
    return scene.AddJoint(def);
}

} // namespace

TEST_CASE("ConditionJointedMasses caps a child at 3/4 of its parent and keeps the total", "[snowball][d4]") {
    sb::ShapeStore shapes;
    sb::Scene scene(shapes, sb::Vec4{0.0f, 0.0f, -9.8f, 0.0f});
    const sb::BodyId root = AddBox(scene, shapes, 3.0f, 100.0f, sb::BodyType::Dynamic);
    const sb::BodyId mid = AddBox(scene, shapes, 2.0f, 400.0f, sb::BodyType::Dynamic);
    const sb::BodyId tip = AddBox(scene, shapes, 1.0f, 400.0f, sb::BodyType::Dynamic);
    Ball(scene, root, mid);
    Ball(scene, mid, tip);
    const f32 before = scene.Get(root).mass + scene.Get(mid).mass + scene.Get(tip).mass;
    const f32 inertiaBefore = scene.Get(root).inertia.c[0].x / scene.Get(root).mass;

    scene.ConditionJointedMasses(root);

    const sb::Body& r = scene.Get(root);
    const sb::Body& m = scene.Get(mid);
    const sb::Body& t = scene.Get(tip);
    CHECK(r.mass + m.mass + t.mass == Catch::Approx(before).epsilon(1e-5));
    CHECK(m.mass == Catch::Approx(0.75f * r.mass).epsilon(1e-5));
    CHECK(t.mass == Catch::Approx(0.75f * m.mass).epsilon(1e-5));
    CHECK(r.invMass == Catch::Approx(1.0f / r.mass).epsilon(1e-5));
    // The inertia grows past the mass's share: at least 1.5 times, per unit mass.
    CHECK(r.inertia.c[0].x / r.mass >= inertiaBefore * 1.5f * 0.999f);
}

TEST_CASE("ReplaceJoint swaps the def on the same bodies and refuses others", "[snowball][d4]") {
    sb::ShapeStore shapes;
    sb::Scene scene(shapes, sb::Vec4{0.0f, 0.0f, -9.8f, 0.0f});
    const sb::BodyId a = AddBox(scene, shapes, 2.0f, 100.0f, sb::BodyType::Static);
    const sb::BodyId b = AddBox(scene, shapes, 1.0f, 100.0f, sb::BodyType::Dynamic);
    const sb::BodyId c = AddBox(scene, shapes, 0.0f, 100.0f, sb::BodyType::Dynamic);

    sb::JointDef weld;
    weld.kind = sb::JointKind::Weld;
    weld.bodyA = a;
    weld.bodyB = b;
    const sb::JointId id = scene.AddJoint(weld);
    REQUIRE(id >= 0);

    sb::JointDef ball = scene.GetJoint(id).def;
    ball.kind = sb::JointKind::Spherical;
    ball.frictionTorque = 1000.0f;
    scene.ReplaceJoint(id, ball);
    CHECK(scene.GetJoint(id).def.kind == sb::JointKind::Spherical);
    CHECK(scene.GetJoint(id).def.frictionTorque == 1000.0f);
    CHECK(scene.JointCount() == 1);

    sb::JointDef other = ball;
    other.kind = sb::JointKind::Weld;
    other.bodyB = c;
    scene.ReplaceJoint(id, other);
    CHECK(scene.GetJoint(id).def.kind == sb::JointKind::Spherical);
    CHECK(scene.GetJoint(id).bodyB == b);

    // The stepped scene stays sane with the replacement in.
    for (int i = 0; i < 60; ++i)
        scene.Step(1.0f / 60.0f);
    CHECK(std::isfinite(scene.Get(b).transform.position.z));
}

TEST_CASE("A limp motor takes the velocity mode and a torque ceiling", "[snowball][d4]") {
    sb::ShapeStore shapes;
    sb::Scene scene(shapes, sb::Vec4{0.0f, 0.0f, -9.8f, 0.0f});
    const sb::BodyId a = AddBox(scene, shapes, 2.0f, 100.0f, sb::BodyType::Static);
    const sb::BodyId b = AddBox(scene, shapes, 1.0f, 100.0f, sb::BodyType::Dynamic);

    sb::JointDef hinge;
    hinge.kind = sb::JointKind::Revolute;
    hinge.bodyA = a;
    hinge.bodyB = b;
    hinge.motorMode = sb::MotorMode::Spring;
    hinge.motorHertz = 1.0f;
    const sb::JointId id = scene.AddJoint(hinge);
    REQUIRE(id >= 0);

    scene.SetJointMotorMode(id, sb::MotorMode::Velocity);
    scene.SetJointMaxMotorTorque(id, 12.5f);
    CHECK(scene.GetJoint(id).def.motorMode == sb::MotorMode::Velocity);
    CHECK(scene.GetJoint(id).def.maxMotorTorque == 12.5f);
    scene.SetJointMaxMotorTorque(id, -1.0f);
    CHECK(scene.GetJoint(id).def.maxMotorTorque == 12.5f);

    const sb::JointId ball = Ball(scene, a, b);
    scene.SetJointMaxMotorTorque(ball, 3.0f);
    CHECK(scene.GetJoint(ball).def.frictionTorque == 3.0f);
}
