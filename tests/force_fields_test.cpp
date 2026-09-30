// ============================================================================
// StarCraft II's force fields on bodies (EDIT_MODE_PHYSICS_REDESIGN.md §25.1):
// the kernel's volumes, kinds, falloff and gradient, and a body pushed only on
// a channel it shares, at most eight fields, the world's only through a World
// channel.
// ============================================================================

#include "renderer/physics/force_fields.h"

#include "snowball/polytope.h"
#include "snowball/scene.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

namespace sb = ::snowball;
namespace rp = ::whiteout::flakes::renderer::physics;
using whiteout::f32;
using whiteout::u32;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using Catch::Approx;

namespace {

rp::ForceField Field(rp::FieldKind kind, rp::FieldVolume volume) {
    rp::ForceField field;
    field.kind = kind;
    field.volume = volume;
    field.channels = 1;
    field.strength = 10.0f;
    field.width = 2.0f;
    field.height = 1.0f;
    field.length = 1.0f;
    return field;
}

/// The field turned so its +Z runs along +X, at @p origin.
Matrix44f AlongX(const Vector3f& origin) {
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = 0.0f;
    m.data[0][2] = -1.0f;
    m.data[2][0] = 1.0f;
    m.data[2][2] = 0.0f;
    m.data[3][0] = origin.x;
    m.data[3][1] = origin.y;
    m.data[3][2] = origin.z;
    return m;
}

bool Zero(const Vector3f& v) {
    return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f;
}

sb::BodyId AddBox(sb::Scene& scene, sb::ShapeStore& shapes, const sb::Vec4& at, bool asleep = false) {
    sb::BodyDef def;
    def.type = sb::BodyType::Dynamic;
    def.position = at;
    def.allowSleep = true;
    def.sleeping = asleep;
    const sb::BodyId body = scene.AddBody(def);
    scene.AddFixture(body, shapes.Add(sb::MakeBox(sb::Vec4{0.5f, 0.5f, 0.5f, 0.0f})), 1.0f, 0.5f, 0.0f);
    return body;
}

Vector3f Velocity(const sb::Scene& scene, sb::BodyId body) {
    const sb::Vec4 v = scene.Get(body).linearVelocity;
    return Vector3f{v.x, v.y, v.z};
}

} // namespace

TEST_CASE("each volume pushes what is inside it and nothing past it", "[physics][forces]") {
    using V = rp::FieldVolume;
    struct Probe {
        V volume;
        Vector3f inside, outside;
    };
    // Width 2, height 1, length 1: a box is ±1 across X, ±1 along Y, ±1 up Z.
    const Probe probes[] = {
        {V::Sphere, {0, 1.9f, 0}, {0, 2.1f, 0}},
        {V::Hemisphere, {0, 0, 1.9f}, {0, 0, -0.1f}},
        {V::Cylinder, {1.9f, 0, 0.9f}, {0, 0, 1.1f}},
        {V::Box, {0.9f, 0.9f, 0.9f}, {1.1f, 0, 0}},
        {V::Cone, {0, 0.5f, 1.8f}, {0, 1.5f, 1.0f}},
    };
    for (const Probe& probe : probes) {
        rp::ForceField field = Field(rp::FieldKind::Directional, probe.volume);
        // A cone opens 30 degrees.
        if (probe.volume == V::Cone)
            field.height = std::cos(0.5236f);
        const Vector3f in = rp::FieldAcceleration(field, probe.inside);
        CHECK(in.z == Approx(10.0f));
        CHECK(Zero(rp::FieldAcceleration(field, probe.outside)));
        field.unbounded = true;
        CHECK(rp::FieldAcceleration(field, probe.outside).z == Approx(10.0f));
    }
    // It pushes along its own +Z, wherever that is turned.
    rp::ForceField turned = Field(rp::FieldKind::Directional, V::Sphere);
    turned.frame = AlongX({5, 0, 0});
    CHECK(rp::FieldAcceleration(turned, {5, 1, 0}).x == Approx(10.0f));
    CHECK(Zero(rp::FieldAcceleration(turned, {0, 0, 0})));
}

TEST_CASE("a radial field pushes away, falling off to nothing at its edge", "[physics][forces]") {
    rp::ForceField field = Field(rp::FieldKind::Radial, rp::FieldVolume::Sphere);
    const Vector3f full = rp::FieldAcceleration(field, {1, 0, 0});
    CHECK(full.x == Approx(10.0f));
    CHECK(full.y == 0.0f);
    field.falloff = true;
    CHECK(rp::FieldAcceleration(field, {1, 0, 0}).x == Approx(5.0f));
    CHECK(rp::FieldAcceleration(field, {0, -1.5f, 0}).y == Approx(-2.5f));
    // Negative pulls.
    field.strength = -10.0f;
    CHECK(rp::FieldAcceleration(field, {1, 0, 0}).x == Approx(-5.0f));
    // The centre itself takes nothing: the client's divide makes a NaN it drops.
    CHECK(Zero(rp::FieldAcceleration(field, {0, 0, 0})));
    // A cylinder measures from its base, a height below its middle.
    rp::ForceField cylinder = Field(rp::FieldKind::Radial, rp::FieldVolume::Cylinder);
    const Vector3f up = rp::FieldAcceleration(cylinder, {0, 0, 0});
    CHECK(up.z == Approx(10.0f));
}

TEST_CASE("the height gradient scales by the place along the axis", "[physics][forces]") {
    rp::ForceField sphere = Field(rp::FieldKind::Directional, rp::FieldVolume::Sphere);
    sphere.heightGradient = true;
    // (1 - z / width) / 2.
    CHECK(rp::FieldAcceleration(sphere, {0, 0, 0}).z == Approx(5.0f));
    CHECK(rp::FieldAcceleration(sphere, {0, 0, 1}).z == Approx(2.5f));
    rp::ForceField cylinder = Field(rp::FieldKind::Directional, rp::FieldVolume::Cylinder);
    cylinder.heightGradient = true;
    // 1 - along / height, from the base at z = -1.
    CHECK(rp::FieldAcceleration(cylinder, {0, 0, -1}).z == Approx(10.0f));
    CHECK(rp::FieldAcceleration(cylinder, {0, 0, -0.5f}).z == Approx(5.0f));
}

TEST_CASE("drag and vortex move no body, but a vortex in a box pushes as a radial field", "[physics][forces]") {
    for (const rp::FieldVolume volume : {rp::FieldVolume::Sphere, rp::FieldVolume::Cylinder, rp::FieldVolume::Box,
                                         rp::FieldVolume::Hemisphere, rp::FieldVolume::Cone}) {
        rp::ForceField drag = Field(rp::FieldKind::Drag, volume);
        drag.unbounded = true;
        CHECK(Zero(rp::FieldAcceleration(drag, {0.3f, 0.2f, 0.5f})));
        rp::ForceField vortex = Field(rp::FieldKind::Vortex, volume);
        vortex.unbounded = true;
        const Vector3f a = rp::FieldAcceleration(vortex, {0.3f, 0.0f, 0.4f});
        if (volume == rp::FieldVolume::Box) {
            CHECK(a.x == Approx(6.0f));
            CHECK(a.z == Approx(8.0f));
        } else {
            CHECK(Zero(a));
        }
    }
}

TEST_CASE("a body feels a field on a channel it shares, woken, at the point nearest it", "[physics][forces]") {
    sb::ShapeStore shapes;
    sb::Scene scene{shapes, sb::Vec4{0, 0, 0, 0}};
    // Asleep: the field wakes it.
    const sb::BodyId shared = AddBox(scene, shapes, sb::Vec4{0, 0, 0, 0}, true);
    const sb::BodyId other = AddBox(scene, shapes, sb::Vec4{0, 10, 0, 0});
    rp::ForceField field = Field(rp::FieldKind::Directional, rp::FieldVolume::Sphere);
    field.unbounded = true;
    field.frame = AlongX({0, 0, 0});
    const std::vector<sb::BodyId> bodies{shared, other};
    const std::vector<u32> channels{0x1u, 0x2u};
    const std::vector<rp::ForceField> fields{field};
    rp::ApplyFields(scene, shapes, bodies, channels, fields);
    scene.Step(1.0f / 60.0f, 8, 2);
    CHECK(Velocity(scene, shared).x == Approx(10.0f / 60.0f).margin(1e-4));
    CHECK(Velocity(scene, other).x == 0.0f);

    // Beside the box's middle, its push turns it.
    sb::ShapeStore more;
    sb::Scene side{more, sb::Vec4{0, 0, 0, 0}};
    const sb::BodyId box = AddBox(side, more, sb::Vec4{0, 0, 0, 0});
    rp::ForceField offset = field;
    offset.frame = AlongX({-3, 0.4f, 0});
    const std::vector<sb::BodyId> one{box};
    const std::vector<u32> on{0x1u};
    const std::vector<rp::ForceField> offsets{offset};
    rp::ApplyFields(side, more, one, on, offsets);
    side.Step(1.0f / 60.0f, 8, 2);
    CHECK(std::abs(side.Get(box).angularVelocity.z) > 1e-3f);
}

TEST_CASE("a body takes eight fields at most, and the world's only through a World channel", "[physics][forces]") {
    sb::ShapeStore shapes;
    sb::Scene scene{shapes, sb::Vec4{0, 0, 0, 0}};
    const sb::BodyId body = AddBox(scene, shapes, sb::Vec4{0, 0, 0, 0});
    rp::ForceField push = Field(rp::FieldKind::Directional, rp::FieldVolume::Sphere);
    push.unbounded = true;
    push.frame = AlongX({0, 0, 0});
    push.strength = 1.0f;
    const std::vector<rp::ForceField> ten(10, push);
    const std::vector<sb::BodyId> bodies{body};
    rp::ApplyFields(scene, shapes, bodies, std::vector<u32>{0x1u}, ten);
    scene.Step(1.0f / 60.0f, 8, 2);
    CHECK(Velocity(scene, body).x == Approx(8.0f / 60.0f).margin(1e-4));

    // A world field on World Wind and Local 1, as shipped ones carry local
    // bits too: a body on Local 1 alone does not feel it, for the world is
    // asked only through a World channel; one on World Wind does, and not past
    // its width and ten units.
    rp::ForceField wind = push;
    wind.world = true;
    wind.channels = 0x10001u;
    wind.width = 1.0f;
    const auto felt = [&](u32 channels, const Vector3f& at) {
        sb::ShapeStore store;
        sb::Scene world{store, sb::Vec4{0, 0, 0, 0}};
        const sb::BodyId b = AddBox(world, store, sb::Vec4{at.x, at.y, at.z, 0});
        const std::vector<sb::BodyId> list{b};
        rp::ApplyFields(world, store, list, std::vector<u32>{channels}, std::vector<rp::ForceField>{wind});
        world.Step(1.0f / 60.0f, 8, 2);
        return Velocity(world, b).x;
    };
    CHECK(felt(0x1u, {0, 0, 0}) == 0.0f);
    CHECK(felt(0x10001u, {0, 0, 0}) > 0.0f);
    CHECK(felt(0x10001u, {0, 12, 0}) == 0.0f);
}
