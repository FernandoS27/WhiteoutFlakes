// The settle helper the SC2 and D3 stages share (`renderer/physics/rig_settle.h`), against a
// bare Snowball scene: which pairs it keeps apart, and which groups it damps.

#include "renderer/physics/rig_settle.h"

#include "snowball/joint.h"
#include "snowball/polytope.h"
#include "snowball/scene.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <utility>
#include <vector>

namespace sb = ::snowball;
namespace rp = ::whiteout::flakes::renderer::physics;
using whiteout::f32;
using whiteout::u8;

namespace {

sb::BodyId AddBox(sb::Scene& scene, sb::ShapeStore& shapes, const sb::Vec4& at, sb::BodyType type) {
    sb::BodyDef def;
    def.type = type;
    def.position = at;
    def.allowSleep = true;
    const sb::BodyId body = scene.AddBody(def);
    scene.AddFixture(body, shapes.Add(sb::MakeBox(sb::Vec4{0.5f, 0.5f, 0.5f, 0.0f})), 1.0f, 0.5f,
                     0.0f);
    return body;
}

bool Touching(const sb::Scene& scene, sb::BodyId a, sb::BodyId b) {
    for (sb::ContactId c = scene.FirstContact(); c >= 0; c = scene.NextContact(c)) {
        const sb::Contact* ct = scene.GetContact(c);
        if (ct != nullptr && ct->touching &&
            ((ct->bodyA == a && ct->bodyB == b) || (ct->bodyA == b && ct->bodyB == a)))
            return true;
    }
    return false;
}

} // namespace

TEST_CASE("pairs the seed pose overlaps stop colliding, and only those", "[phys][settle]") {
    sb::ShapeStore shapes;
    sb::Scene scene(shapes, sb::Vec4{});
    // a and b overlap; c is clear of both; d overlaps a but is jointed to it already; e and f
    // overlap but neither can move.
    const sb::BodyId a = AddBox(scene, shapes, {0.0f, 0.0f, 0.0f, 0.0f}, sb::BodyType::Dynamic);
    const sb::BodyId b = AddBox(scene, shapes, {0.6f, 0.0f, 0.0f, 0.0f}, sb::BodyType::Dynamic);
    const sb::BodyId c = AddBox(scene, shapes, {5.0f, 0.0f, 0.0f, 0.0f}, sb::BodyType::Dynamic);
    const sb::BodyId d = AddBox(scene, shapes, {0.0f, 0.6f, 0.0f, 0.0f}, sb::BodyType::Dynamic);
    const sb::BodyId e = AddBox(scene, shapes, {0.0f, 0.0f, 9.0f, 0.0f}, sb::BodyType::Kinematic);
    const sb::BodyId f = AddBox(scene, shapes, {0.6f, 0.0f, 9.0f, 0.0f}, sb::BodyType::Kinematic);
    sb::JointDef joint;
    joint.kind = sb::JointKind::Spherical;
    joint.bodyA = a;
    joint.bodyB = d;
    REQUIRE(scene.AddJoint(joint) >= 0);

    const std::array<sb::BodyId, 6> bodies{a, b, c, d, e, f};
    const std::array<u8, 6> movable{1, 1, 1, 1, 0, 0};
    CHECK(rp::ExcludeSeedOverlaps(scene, shapes, bodies, movable) == 2);   // a-b and b-d

    scene.Step(1.0f / 60.0f);
    CHECK_FALSE(Touching(scene, a, b));
    CHECK_FALSE(Touching(scene, b, d));
    // The pushing apart that overlap would otherwise cause.
    CHECK(scene.Get(a).linearVelocity.x == 0.0f);
    CHECK(scene.Get(b).linearVelocity.x == 0.0f);
}

TEST_CASE("the settle ramp damps a wholly dynamic group, and nothing anchored", "[phys][settle]") {
    sb::ShapeStore shapes;
    sb::Scene scene(shapes, sb::Vec4{});
    const sb::BodyId free0 = AddBox(scene, shapes, {0.0f, 0.0f, 0.0f, 0.0f}, sb::BodyType::Dynamic);
    const sb::BodyId free1 = AddBox(scene, shapes, {3.0f, 0.0f, 0.0f, 0.0f}, sb::BodyType::Dynamic);
    const sb::BodyId anchor = AddBox(scene, shapes, {0.0f, 9.0f, 0.0f, 0.0f}, sb::BodyType::Kinematic);
    const sb::BodyId chain = AddBox(scene, shapes, {3.0f, 9.0f, 0.0f, 0.0f}, sb::BodyType::Dynamic);

    const std::array<sb::BodyId, 4> bodies{free0, free1, anchor, chain};
    const std::array<u8, 4> dynamic{1, 1, 0, 1};
    const std::array<std::pair<std::size_t, std::size_t>, 2> joints{std::pair<std::size_t, std::size_t>{0, 1},
                                                                    std::pair<std::size_t, std::size_t>{2, 3}};
    rp::SettleRamp ramp;
    ramp.Build(bodies.size(), joints);

    const sb::Vec4 v{1.0f, 0.0f, 0.0f, 0.0f};
    for (const sb::BodyId body : {free0, chain})
        scene.SetLinearVelocity(body, v);

    // The fall keeps its authored damping: nothing is touched for the first seconds.
    const f32 h = 1.0f / 60.0f;
    for (int k = 0; k < 120; ++k)
        ramp.Apply(scene, bodies, dynamic, h);
    CHECK(scene.Get(free0).linearVelocity.x == 1.0f);

    for (int k = 0; k < 360; ++k)
        ramp.Apply(scene, bodies, dynamic, h);
    CHECK(scene.Get(free0).linearVelocity.x < 0.1f);
    // A cape on an animated body keeps its swing however long it hangs there.
    CHECK(scene.Get(chain).linearVelocity.x == 1.0f);
}
