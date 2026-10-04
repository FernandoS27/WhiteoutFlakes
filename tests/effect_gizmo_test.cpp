// G5 (EDIT_MODE_EFFECTS_PLAN.md §7): the Effects gizmos' math held against the
// particle runtime itself, with no device. The emitter is armed the way actor
// eval arms a Warcraft III one (Emitter2::ApplyParameters), in the frame the
// MDX adapter gives it (the quarter turn on the node's matrix), and what the
// sim does is what the gizmo says: the area's axes, the cone's latitude, a line
// emitter's fan, the flight path, and the squares' half-side.

#include "edit/effect_gizmo_math.h"
#include "edit/effect_inspect.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/particle_service.h"

#include <whiteout/flakes/model_types.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

using namespace whiteout::flakes::renderer::particle;
namespace edit = whiteout::flakes::edit;
using whiteout::flakes::f32;
using whiteout::flakes::Matrix44f;
using whiteout::flakes::ParticleEmitterConfig;
using whiteout::flakes::u32;
using whiteout::flakes::usize;
using whiteout::flakes::Vector3f;
using whiteout::flakes::renderer::Vertex;
using Catch::Approx;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;
constexpr f32 kPi = 3.14159265358979323846f;

/// A node turned off every axis and moved off the origin, so no swap of axes
/// can pass by symmetry.
Matrix44f NodeFrame() {
    return Matrix44f::rotation_x(0.3f) * Matrix44f::rotation_y(-0.5f) * Matrix44f::rotation_z(0.2f) *
           Matrix44f::translation({5.0f, -6.0f, 7.0f});
}

Vector3f Row(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

f32 AngleDeg(const Vector3f& a, const Vector3f& b) {
    const f32 c = Dot(a, b) / (a.length() * b.length());
    return std::acos(std::clamp(c, -1.0f, 1.0f)) * 180.0f / kPi;
}

struct Arm {
    f32 speed = 0.0f;
    f32 latitudeDeg = 0.0f;
    f32 gravity = 0.0f;
    f32 width = 0.0f;
    f32 length = 0.0f;
    f32 rate = 600.0f;
    f32 life = 10.0f;
    f32 scale = 8.0f;
    bool line = false;
    /// A tail of this length instead of a head, when set.
    f32 tail = 0.0f;
};

struct Sim {
    ParticleService service;
    Emitter2* emitter = nullptr;

    explicit Sim(const Arm& arm) {
        ParticleEmitterConfig cfg;
        cfg.lifeSpan = arm.life;
        cfg.startScale = cfg.midScale = cfg.endScale = arm.scale;
        cfg.lineEmitter = arm.line;
        cfg.particleType = arm.tail > 0.0f ? 2 : 1; // tail, or head
        cfg.tailLength = arm.tail;
        auto e = std::make_unique<Emitter2>();
        e->SetDesc(DescFromWc3Config(cfg));
        e->SetSeed(4242u);
        e->SetEmissionRate(arm.rate);
        // As ApplyParameters writes a Warcraft III emitter's animated half.
        e->Spawn().speed.base = arm.speed;
        e->Spawn().speed.variance = 0.0f;
        e->Spawn().latitude = arm.latitudeDeg * kPi / 180.0f;
        e->Spawn().width = arm.width;
        e->Spawn().height = arm.length;
        e->Motion().gravity = {0.0f, 0.0f, -arm.gravity};
        // As the MDX adapter frames it.
        e->SetModelToWorld(edit::Pre2Frame(NodeFrame()));
        emitter = e.get();
        service.AddEmitter(1, 0, std::move(e));
    }

    void Step() {
        emitter->SetVisible(true);
        service.Simulate(kDt);
    }

    template <class F>
    void Each(F&& f) const {
        service.ForEachEmitter([&](const EmitterKey&, const ParticleEmitter& em) {
            const ParticlePool& pool = em.Pool();
            for (usize i = 0; i < pool.AliveCount(); ++i)
                f(pool[pool.AliveAt(i)]);
        });
    }
};

edit::Basis S() {
    return edit::BasisOf(edit::Pre2Frame(NodeFrame()));
}

} // namespace

TEST_CASE("G5: the area's width lies on the node's Y and its length on its X", "[effects][g5]") {
    const Matrix44f node = NodeFrame();
    const Vector3f origin = Row(node, 3);
    const Vector3f nodeX = Row(node, 0), nodeY = Row(node, 1);
    const edit::Basis s = S();

    for (const bool widthSide : {true, false}) {
        INFO((widthSide ? "width" : "length"));
        Arm arm;
        (widthSide ? arm.width : arm.length) = 40.0f;
        Sim sim(arm);
        for (int i = 0; i < 30; ++i)
            sim.Step();
        f32 alongX = 0.0f, alongY = 0.0f;
        u32 count = 0;
        sim.Each([&](const Particle2& p) {
            alongX = std::max(alongX, std::abs(Dot(p.position - origin, nodeX)));
            alongY = std::max(alongY, std::abs(Dot(p.position - origin, nodeY)));
            ++count;
        });
        REQUIRE(count > 100);
        const Vector3f wide = widthSide ? nodeY : nodeX;
        const Vector3f flat = widthSide ? nodeX : nodeY;
        // The sim spreads along the side's axis, to half the side.
        CHECK((widthSide ? alongY : alongX) <= 20.0f + 1e-3f);
        CHECK((widthSide ? alongY : alongX) > 18.0f);
        CHECK((widthSide ? alongX : alongY) < 1e-3f);
        // The gizmo's rectangle says the same.
        const std::array<Vector3f, 4> corners =
            edit::AreaCorners(s, widthSide ? 40.0f : 0.0f, widthSide ? 0.0f : 40.0f);
        for (const Vector3f& c : corners) {
            CHECK(std::abs(Dot(c - origin, wide)) == Approx(20.0f).margin(1e-3));
            CHECK(std::abs(Dot(c - origin, flat)) < 1e-3f);
        }
        // And the edge handle's solve reads it back: a ray down onto the
        // plane at the edge.
        const Vector3f edge = origin + wide * 20.0f;
        const Vector3f eye = edge + s.z * 50.0f;
        const std::optional<f32> solved = edit::SolveAreaSpan(s, eye, (edge - eye) * (1.0f / 50.0f), widthSide);
        REQUIRE(solved);
        CHECK(*solved == Approx(40.0f).margin(1e-3));
    }
}

TEST_CASE("G5: the cone's rim gives the latitude the sim launches at", "[effects][g5]") {
    const edit::Basis s = S();
    Arm arm;
    arm.speed = 10.0f;
    arm.latitudeDeg = 30.0f;
    Sim sim(arm);
    for (int i = 0; i < 20; ++i)
        sim.Step();
    f32 widest = 0.0f;
    u32 count = 0;
    sim.Each([&](const Particle2& p) {
        widest = std::max(widest, AngleDeg(p.velocity, s.z));
        ++count;
    });
    REQUIRE(count > 100);
    CHECK(widest <= 30.0f + 1e-2f);
    CHECK(widest > 27.0f);

    // The rim handle at 30° solves back to 30° from a camera off the axis.
    const Vector3f rim = edit::ConeRimPoint(s, 30.0f, 25.0f, s.x);
    CHECK(AngleDeg(rim - s.origin, s.z) == Approx(30.0f).margin(1e-3));
    const Vector3f eye = s.origin + s.x * 40.0f + s.y * 80.0f + s.z * 10.0f;
    const Vector3f forward = (s.origin - eye) * (1.0f / (s.origin - eye).length());
    const Vector3f ray = (rim - eye) * (1.0f / (rim - eye).length());
    const std::optional<f32> latitude = edit::SolveLatitude(s, s.x, forward, eye, ray);
    REQUIRE(latitude);
    CHECK(*latitude == Approx(30.0f).margin(0.05));
}

TEST_CASE("G5: a line emitter fans in S's X-Z plane", "[effects][g5]") {
    const edit::Basis s = S();
    Arm arm;
    arm.speed = 10.0f;
    arm.latitudeDeg = 40.0f;
    arm.line = true;
    Sim sim(arm);
    for (int i = 0; i < 20; ++i)
        sim.Step();
    u32 count = 0, wide = 0;
    sim.Each([&](const Particle2& p) {
        CHECK(std::abs(Dot(p.velocity, s.y)) < 1e-3f * p.velocity.length());
        wide += AngleDeg(p.velocity, s.z) > 20.0f ? 1u : 0u;
        ++count;
    });
    REQUIRE(count > 100);
    CHECK(wide > 0);
    // The gizmo's fan: both rim handles on S's X-Z plane.
    for (const f32 side : {1.0f, -1.0f}) {
        const Vector3f rim = edit::ConeRimPoint(s, 40.0f, 25.0f, s.x * side);
        CHECK(std::abs(Dot(rim - s.origin, s.y)) < 1e-3f);
        CHECK(AngleDeg(rim - s.origin, s.z) == Approx(40.0f).margin(1e-3));
    }
}

TEST_CASE("G5: the spread's sphere carries the cap, the fan and its outline", "[effects][g5]") {
    const edit::Basis s = S();
    constexpr f32 kSlant = 25.0f;
    // The cap: meridians on the sphere from the axis down to the rim, inside
    // the cone the sim launches in.
    const std::vector<std::vector<Vector3f>> cap = edit::ConeCap(s, 30.0f, kSlant, 8, 16);
    REQUIRE(cap.size() == 8);
    for (const std::vector<Vector3f>& meridian : cap) {
        for (const Vector3f& p : meridian) {
            CHECK((p - s.origin).length() == Approx(kSlant).margin(1e-3));
            CHECK(AngleDeg(p - s.origin, s.z) <= 30.0f + 1e-2f);
        }
        CHECK((meridian.front() - (s.origin + s.z * kSlant)).length() < 1e-3f);
        CHECK(AngleDeg(meridian.back() - s.origin, s.z) == Approx(30.0f).margin(1e-2));
    }
    CHECK((cap[0].back() - edit::ConeRim(s, 30.0f, kSlant, 32)[0]).length() < 1e-3f);

    // The fan: on S's X-Z plane, from one rim handle to the other.
    const std::vector<Vector3f> fan = edit::FanArc(s, 40.0f, kSlant, 32);
    for (const Vector3f& p : fan) {
        CHECK(std::abs(Dot(p - s.origin, s.y)) < 1e-3f);
        CHECK((p - s.origin).length() == Approx(kSlant).margin(1e-3));
    }
    CHECK((fan.front() - edit::ConeRimPoint(s, 40.0f, kSlant, s.x * -1.0f)).length() < 1e-3f);
    CHECK((fan.back() - edit::ConeRimPoint(s, 40.0f, kSlant, s.x)).length() < 1e-3f);

    // The outline: where the lines of sight from the eye graze the sphere.
    const Vector3f eye = s.origin + Vector3f{60.0f, -80.0f, 30.0f};
    const std::vector<Vector3f> outline = edit::SphereOutline(s.origin, kSlant, eye, 64);
    REQUIRE(outline.size() == 65);
    for (const Vector3f& p : outline) {
        CHECK((p - s.origin).length() == Approx(kSlant).margin(1e-3));
        CHECK(std::abs(Dot(p - s.origin, p - eye)) / ((p - s.origin).length() * (p - eye).length()) < 1e-3f);
    }
    CHECK(edit::SphereOutline(s.origin, kSlant, s.origin + s.z * 10.0f, 64).empty());
}

TEST_CASE("G5: the tail the gizmo draws is the built tail", "[effects][g5]") {
    const edit::Basis s = S();
    Arm arm;
    arm.speed = 40.0f;
    arm.gravity = 30.0f;
    arm.rate = 60.0f;
    arm.tail = 0.5f;
    Sim sim(arm);
    sim.Step();
    sim.emitter->SetEmissionRate(0.0f);
    for (int i = 0; i < 30; ++i)
        sim.Step();
    std::vector<Particle2> alive;
    sim.Each([&](const Particle2& p) { alive.push_back(p); });
    REQUIRE(alive.size() == 1);
    const Particle2& p = alive[0];

    std::vector<Vertex> verts;
    std::vector<EmitterDrawList> draws;
    sim.service.BuildGeometry(Matrix44f::rotation_x(0.4f) * Matrix44f::rotation_y(0.7f), {verts, draws});
    REQUIRE(verts.size() == 6);
    // The strip's far corners straddle the tail's end.
    const Vector3f built = (verts[2].position + verts[3].position) * 0.5f;
    // The gizmo's: back from the particle along its closed-form velocity, the
    // sim's clock up to a step ahead of its age.
    const Vector3f zG = edit::GravityAxis(s, false);
    f32 nearest = 1e30f;
    for (int k = 0; k <= 200; ++k) {
        const f32 t = std::max(p.age - kDt * static_cast<f32>(k) / 200.0f, 0.0f);
        const Vector3f v = s.z * arm.speed - zG * (arm.gravity * t);
        nearest = std::min(nearest, (built - (p.position - v * arm.tail)).length());
    }
    CHECK(nearest < 1e-3f * (1.0f + p.position.length()));
}

TEST_CASE("G5: the flight path is the one the sim's straight-up particles fly, every step", "[effects][g5]") {
    const edit::Basis s = S();
    Arm arm;
    arm.speed = 50.0f;
    arm.gravity = 30.0f;
    arm.rate = 30.0f;
    arm.life = 2.0f;
    Sim sim(arm);
    const Vector3f zG = edit::GravityAxis(s, false);
    CHECK(zG.z == 1.0f);
    u32 checked = 0;
    for (int i = 0; i < 150; ++i) {
        sim.Step();
        // A Warcraft III birth takes a sub-step age and starts at the emitter
        // (`elapsed * r`), so a particle of age a stands on the path at a time
        // in [a - dt, a]: the path is the sim's, its clock up to a step ahead.
        sim.Each([&](const Particle2& p) {
            f32 nearest = 1e30f;
            for (int k = 0; k <= 2000; ++k) {
                const f32 t = std::max(p.age - kDt * static_cast<f32>(k) / 2000.0f, 0.0f);
                nearest = std::min(nearest, (p.position - edit::FlightAt(s, zG, arm.speed, arm.gravity, t)).length());
            }
            INFO("step " << i << " age " << p.age);
            CHECK(nearest < 1e-3f * (1.0f + p.position.length()));
            ++checked;
        });
    }
    CHECK(checked > 1000);
}

TEST_CASE("G5: a square's half-side is the built quad's corner offset", "[effects][g5]") {
    Arm arm;
    arm.rate = 60.0f;
    arm.scale = 8.0f;
    Sim sim(arm);
    sim.Step();
    std::vector<Vector3f> centres;
    sim.Each([&](const Particle2& p) { centres.push_back(p.position); });
    REQUIRE(centres.size() == 1);

    std::vector<Vertex> verts;
    std::vector<EmitterDrawList> draws;
    sim.service.BuildGeometry(Matrix44f::rotation_x(0.4f) * Matrix44f::rotation_y(0.7f), {verts, draws});
    REQUIRE(verts.size() == 6);
    f32 widest = 0.0f;
    for (const Vertex& v : verts) {
        CHECK((v.position - centres[0]).length() == Approx(8.0f * std::sqrt(2.0f)).margin(1e-3));
        for (const Vertex& w : verts)
            widest = std::max(widest, (v.position - w.position).length());
    }
    CHECK(widest == Approx(16.0f * std::sqrt(2.0f)).margin(1e-3));
    // The gizmo's square, at the segment's scaling, is that quad.
    const std::array<Vector3f, 4> square =
        edit::SquareCorners(centres[0], {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, arm.scale);
    for (const Vector3f& c : square)
        CHECK((c - centres[0]).length() == Approx(8.0f * std::sqrt(2.0f)).margin(1e-3));
    CHECK((square[0] - square[2]).length() == Approx(widest).margin(1e-3));
}

TEST_CASE("G9: the Paths lens back-projects a birth within one step of the emitter", "[effects][g9]") {
    const edit::Basis s = S();
    Arm arm;
    arm.speed = 40.0f;
    arm.latitudeDeg = 25.0f;
    arm.gravity = 30.0f;
    arm.rate = 60.0f;
    arm.life = 1.5f;
    Sim sim(arm);
    const Vector3f zG = edit::GravityAxis(s, false);
    u32 checked = 0;
    f32 farthest = 0.0f;
    for (int i = 0; i < 90; ++i) {
        sim.Step();
        sim.Each([&](const Particle2& p) {
            const edit::Flightline line = edit::BackProject(p.position, p.velocity, p.age, arm.gravity, zG);
            // A birth takes a sub-step age at the spawn point, so the projection
            // lands up to one step's travel beyond it (the area is zero: the
            // spawn point is the emitter's origin).
            const f32 step = (line.launch.length() + 2.0f * arm.gravity * kDt) * kDt;
            const f32 off = (line.birth - s.origin).length();
            farthest = std::max(farthest, off);
            CHECK(off <= step + 1e-3f);
            // And the line passes through the particle now.
            CHECK((edit::FlightlineAt(line, arm.gravity, zG, p.age) - p.position).length() < 1e-3f);
            ++checked;
        });
    }
    CHECK(checked > 100);
    CHECK(farthest > 0.0f);
}
