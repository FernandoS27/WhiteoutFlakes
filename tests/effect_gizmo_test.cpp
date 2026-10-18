// G5 (EDIT_MODE_EFFECTS_PLAN.md §7): the Effects gizmos' math held against the
// particle runtime itself, with no device. The emitter is armed the way actor
// eval arms a Warcraft III one (Emitter2::ApplyParameters), in the frame the
// MDX adapter gives it (the quarter turn on the node's matrix), and what the
// sim does is what the gizmo says: the area's axes, the cone's latitude, a line
// emitter's fan, the flight path, and the squares' half-side.

#include "edit/effect_gizmo_math.h"
#include "edit/effect_inspect.h"
#include "edit/effect_life.h"
#include "edit/effect_look.h"
#include "edit/effect_spawn_preview.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/particle_service.h"
#include "renderer/particle/sc2/sc2_compose.h"
#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/particle/sc2/sc2_emitter_desc.h"
#include "renderer/particle/sc2/sc2_tick.h"
#include "renderer/particle/sc2/sc2_kernels_move.h"
#include "renderer/particle/sc2/sc2_kernels_spawn.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_forecast.h"
#include "renderer/sc2/sc2_rng.h"

#include <whiteout/flakes/model_types.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace whiteout::flakes::renderer::particle;
namespace edit = whiteout::flakes::edit;
using whiteout::flakes::f32;
using whiteout::flakes::Matrix44f;
using whiteout::flakes::ParticleEmitterConfig;
using whiteout::flakes::u32;
using whiteout::flakes::u8;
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

// ---- X0: S5's StarCraft II gizmos, pinned against the runtime's own formulas
// (EDIT_MODE_SC2_EFFECTS_PLAN.md X0 step 3), before later phases change them.

namespace {

namespace sc2k = whiteout::flakes::renderer::particle::sc2;

constexpr f32 kRad = kPi / 180.0f;

/// The spawn kernel's cone direction in the emitter frame, unit.
Vector3f KernelDirection(f32 yawDeg, f32 pitchDeg, f32 horizontal, f32 vertical,
                         whiteout::flakes::renderer::sc2::Rng& rng) {
    sc2k::SpawnVelInputs in;
    in.velocityType = 0;
    in.spawnYaw = yawDeg;
    in.spawnPitch = pitchDeg;
    in.spawnHorizontal = horizontal;
    in.spawnVertical = vertical;
    in.speed = 1.0f;
    return sc2k::SampleSpawnVelocity(rng, in, {0, 0, 0}, {0, 0, 1}).normalized();
}

/// The spread offsets (h, v) that give @p d in the frame @p s at this yaw and
/// pitch: the cone formula turned back (sin v = cos A y + sin A z).
std::pair<f32, f32> SpreadOf(const edit::Basis& s, f32 yaw, f32 pitch, const Vector3f& d) {
    const f32 x = Dot(d, s.x), y = Dot(d, s.y), z = Dot(d, s.z);
    const f32 v = std::asin(std::clamp(std::cos(yaw) * y + std::sin(yaw) * z, -1.0f, 1.0f));
    f32 h = std::atan2(x, std::sin(yaw) * y - std::cos(yaw) * z) + pitch - kPi;
    while (h > kPi)
        h -= 2.0f * kPi;
    while (h < -kPi)
        h += 2.0f * kPi;
    return {h, v};
}

Vector3f InFrame(const edit::Basis& s, const Vector3f& d) {
    return s.x * d.x + s.y * d.y + s.z * d.z;
}

} // namespace

TEST_CASE("X0: Sc2Direction is the spawn kernel's cone, at three aims", "[effects][x0]") {
    const edit::Basis s = edit::BasisOf(NodeFrame());
    for (const auto& [yawDeg, pitchDeg] : {std::pair{0.0f, 0.0f}, std::pair{30.0f, -20.0f}, std::pair{-75.0f, 140.0f}}) {
        INFO("yaw " << yawDeg << " pitch " << pitchDeg);
        whiteout::flakes::renderer::sc2::Rng rng(7u, 0u);
        const Vector3f kernel = InFrame(s, KernelDirection(yawDeg, pitchDeg, 0.0f, 0.0f, rng));
        const Vector3f gizmo = edit::Sc2Direction(s, yawDeg * kRad, pitchDeg * kRad, 0.0f, 0.0f);
        CHECK((kernel - gizmo).length() < 1e-5f);
    }
}

TEST_CASE("X0: every spawn direction lies inside the spread Sc2SpreadOutline draws", "[effects][x0]") {
    const edit::Basis s = edit::BasisOf(NodeFrame());
    struct Spread {
        f32 yawDeg, pitchDeg, horizontal, vertical;
    };
    for (const Spread& sp : {Spread{25.0f, 15.0f, 0.6f, 0.3f}, Spread{-60.0f, 80.0f, 1.2f, 0.05f},
                             Spread{0.0f, 0.0f, 0.1f, 1.1f}}) {
        INFO("yaw " << sp.yawDeg << " pitch " << sp.pitchDeg << " h " << sp.horizontal << " v " << sp.vertical);
        const f32 yaw = sp.yawDeg * kRad, pitch = sp.pitchDeg * kRad;
        f32 reachH = 0.0f, reachV = 0.0f;
        whiteout::flakes::renderer::sc2::Rng rng(12345u, 0u);
        for (u32 draw = 0; draw < 400; ++draw) {
            const Vector3f d = InFrame(s, KernelDirection(sp.yawDeg, sp.pitchDeg, sp.horizontal, sp.vertical, rng));
            const auto [h, v] = SpreadOf(s, yaw, pitch, d);
            CHECK(std::abs(h) <= sp.horizontal + 1e-4f);
            CHECK(std::abs(v) <= sp.vertical + 1e-4f);
            reachH = std::max(reachH, std::abs(h));
            reachV = std::max(reachV, std::abs(v));
        }
        // The draws fill it: the outline is drawn no wider than they reach.
        CHECK(reachH > 0.8f * sp.horizontal);
        CHECK(reachV > 0.8f * sp.vertical);
        // Every outline point sits on its edge.
        for (const Vector3f& p : edit::Sc2SpreadOutline(s, yaw, pitch, sp.horizontal, sp.vertical, 3.0f, 8)) {
            const auto [h, v] = SpreadOf(s, yaw, pitch, (p - s.origin).normalized());
            const bool onEdge =
                std::abs(std::abs(h) - sp.horizontal) < 1e-3f || std::abs(std::abs(v) - sp.vertical) < 1e-3f;
            CHECK(onEdge);
        }
    }
}

TEST_CASE("X0: SolveSc2Aim and SolveSweep land on what they were aimed at", "[effects][x0]") {
    const edit::Basis s = edit::BasisOf(NodeFrame());
    const Vector3f eye = s.origin + Vector3f{40.0f, -55.0f, 30.0f};
    const f32 slant = 10.0f;
    for (const auto& [yawDeg, pitchDeg] : {std::pair{10.0f, 5.0f}, std::pair{-35.0f, 50.0f}, std::pair{60.0f, -25.0f}}) {
        INFO("yaw " << yawDeg << " pitch " << pitchDeg);
        const Vector3f dir = edit::Sc2Direction(s, yawDeg * kRad, pitchDeg * kRad, 0.0f, 0.0f);
        const Vector3f target = s.origin + dir * slant;
        const std::optional<std::pair<f32, f32>> aim =
            edit::SolveSc2Aim(s, slant, (s.origin - eye).normalized(), eye, (target - eye).normalized());
        REQUIRE(aim);
        const Vector3f back = edit::Sc2Direction(s, aim->second, aim->first, 0.0f, 0.0f);
        CHECK((back - dir).length() < 1e-3f);

        // A sweep in the plane of two axes reads its own angle back.
        const f32 angle = pitchDeg * kRad;
        const Vector3f at = s.origin + (s.z * std::cos(angle) + s.x * std::sin(angle)) * slant;
        const std::optional<f32> swept = edit::SolveSweep(s, s.z, s.x, eye, (at - eye).normalized());
        REQUIRE(swept);
        CHECK(*swept == Approx(angle).margin(1e-4));
    }
}

TEST_CASE("X0: Sc2FlightAt is the closed form the quad build steps, Sc2DropPerGravity its gravity term",
          "[effects][x0]") {
    // Gravity on the frame's own Z, where the kernel's world Z and the gizmo's agree.
    edit::Basis s;
    s.origin = {1.0f, 2.0f, 3.0f};
    struct Flight {
        f32 speed, gravity, mass, drag;
        Vector3f dir;
    };
    for (const Flight& f : {Flight{4.0f, 2.0f, 1.0f, 0.0f, {0.0f, 0.0f, 1.0f}},
                            Flight{6.0f, 9.8f, 2.0f, 0.5f, Vector3f{0.3f, -0.4f, 0.87f}.normalized()},
                            Flight{1.5f, -1.0f, 0.5f, 3.0f, Vector3f{1.0f, 0.2f, 0.1f}.normalized()}}) {
        INFO("speed " << f.speed << " gravity " << f.gravity << " drag " << f.drag);
        edit::Sc2Flight flight;
        flight.dir = f.dir;
        flight.zG = {0.0f, 0.0f, 1.0f};
        flight.speed = f.speed;
        flight.gravity = f.gravity;
        flight.mass = f.mass;
        flight.drag = f.drag;
        flight.lifetime = 2.0f;
        const sc2k::DragLanes lanes = sc2k::ComputeDragLanes(f.drag);
        for (const f32 t : {0.25f, 1.0f, 2.0f}) {
            sc2k::AnalyticInputs in;
            in.position = s.origin;
            in.velocity0 = f.dir * f.speed;
            in.invMass = 1.0f / f.mass;
            in.birthTime = 0.0f;
            in.deathTime = flight.lifetime;
            in.drag = lanes.drag;
            in.invDrag = lanes.invDrag;
            in.gravityZ = f.gravity;
            in.systemTime = t;
            const Vector3f kernel = sc2k::StepAnalytic(in).position;
            CHECK((edit::Sc2FlightAt(s, flight, t) - kernel).length() < 1e-4f * std::max(1.0f, kernel.length()));
        }
        // Linear in gravity: the drop per unit is the gravity term of the end,
        // within what the closed form keeps at the drag floor.
        edit::Sc2Flight none = flight;
        none.gravity = 0.0f;
        const f32 drop = Dot(edit::Sc2FlightAt(s, none, flight.lifetime) - edit::Sc2FlightAt(s, flight, flight.lifetime),
                             flight.zG);
        CHECK(drop == Approx(edit::Sc2DropPerGravity(s, flight) * f.gravity).epsilon(1e-3));
    }
}

TEST_CASE("X0: SolveRadius reads back the ring it is dragged on", "[effects][x0]") {
    const edit::Basis s = edit::BasisOf(NodeFrame());
    const Vector3f eye = s.origin + Vector3f{-20.0f, 35.0f, 50.0f};
    for (const f32 radius : {0.5f, 3.0f, 12.0f}) {
        const Vector3f at = s.origin + (s.x * 0.6f + s.y * 0.8f) * radius;
        const std::optional<f32> solved = edit::SolveRadius(s.origin, s.z, eye, (at - eye).normalized());
        REQUIRE(solved);
        CHECK(*solved == Approx(radius).epsilon(1e-4));
    }
}

TEST_CASE("X0: a ribbon's section is its cross-section's shape at Size / 4, the half width Sc2Nodes draws",
          "[effects][x0]") {
    namespace rb = whiteout::flakes::renderer::ribbon;
    rb::RibbonDesc desc;
    desc.family = rb::RibbonDesc::Family::Sc2;
    desc.sc2.simTechnique = rb::SimTechnique::GpuOnly;
    desc.sc2.cullMethod = rb::CullMethod::Time;
    desc.sc2.ribbonType = whiteout::m3::RibbonType::Billboard;
    desc.sc2.divisions = 30.0f;
    rb::RibbonEmitter emitter(desc);
    const f32 size = 0.8f;
    for (int i = 0; i < 30; ++i) {
        rb::RibbonState state;
        state.transform = Matrix44f::translation({0.05f * static_cast<f32>(i), 0.0f, 0.0f});
        state.sc2.lifetime = 1.0f;
        state.sc2.size3 = {size, size, size};
        state.sc2.active = true;
        emitter.SetState(state);
        emitter.Update(kDt);
    }
    std::vector<rb::Sc2Node> nodes;
    emitter.Sc2Nodes(nodes);
    REQUIRE(nodes.size() >= 2);
    // The head, at age 0, draws its birth size.
    CHECK(nodes.back().size == Approx(edit::Sc2RibbonHalfWidth(size)).epsilon(1e-5));
    CHECK(edit::Sc2RibbonSizeOf(edit::Sc2RibbonHalfWidth(size)) == Approx(size));

    // The section is the cross-section word, whatever the cull method says.
    whiteout::models::wem::Sc2RibbonEmitterPayload ribbon;
    ribbon.crossSection = whiteout::models::wem::Sc2RibbonType::Star;
    ribbon.cullMethod = whiteout::models::wem::Sc2RibbonCull::Length;
    CHECK(edit::Sc2RibbonSection(ribbon) == whiteout::models::wem::Sc2RibbonType::Star);
}

TEST_CASE("X1: the Paths lens keeps where each particle was seen, and drops the dead", "[effects][x1]") {
    edit::SeenPaths seen;
    seen.Begin();
    seen.See(1, {0, 0, 0});
    seen.See(2, {5, 0, 0});
    seen.End();
    seen.Begin();
    seen.See(1, {1, 0, 0});
    // A still particle adds no point.
    seen.See(1, {1, 0, 0});
    seen.End();
    REQUIRE(seen.Of(1) != nullptr);
    CHECK(seen.Of(1)->size() == 2);
    CHECK((*seen.Of(1))[1].x == 1.0f);
    // Particle 2 was missed by the second read: it died.
    CHECK(seen.Of(2) == nullptr);
    // The oldest point goes first once a track is full.
    seen.Begin();
    for (usize i = 0; i < edit::SeenPaths::kMaxPoints + 5; ++i)
        seen.See(3, {static_cast<f32>(i), 0, 0});
    seen.End();
    REQUIRE(seen.Of(3) != nullptr);
    CHECK(seen.Of(3)->size() == edit::SeenPaths::kMaxPoints);
    CHECK(seen.Of(3)->front().x == 5.0f);
}

TEST_CASE("X8c: C1 and C2 dragged to a point land there once the curve refreshes", "[effects][x8c]") {
    namespace rb = whiteout::flakes::renderer::ribbon;
    using whiteout::flakes::Sc2RibbonEmitterConfig;
    // A turned, scaled emitter and a moved end bone, swapped yaw and pitch.
    Sc2RibbonEmitterConfig cfg;
    cfg.flags = 0x8000u;
    cfg.additionalFlags = 0x8;
    cfg.cullMethod = 1;
    cfg.splines.resize(1);
    cfg.splines[0].emissionOffset = {0.2f, 0.0f, 0.1f};
    cfg.splines[0].emissionVector = {0.3f, 0.1f, 1.0f};
    cfg.splines[0].endTangent = {0.0f, -0.5f, 1.0f};
    cfg.splines[0].endOffset = {0.0f, 0.0f, 3.0f};
    const auto curveOf = [&](const Sc2RibbonEmitterConfig& c) {
        rb::RibbonState st;
        st.visibility = 1.0f;
        st.unitScale = 1.0f;
        st.sc2.lifetime = 1.0f;
        st.sc2.yawDeg = 30.0f;
        st.sc2.pitchDeg = 20.0f;
        st.sc2.splineYawDeg = -15.0f;
        st.sc2.splinePitchDeg = 40.0f;
        st.sc2.velocityBaseFactor = 1.7f;
        st.sc2.velocityEndFactor = 0.8f;
        const f32 ca = std::cos(0.6f), sa = std::sin(0.6f);
        st.transform = Matrix44f::identity();
        st.transform.data[0][0] = 2.0f * ca;
        st.transform.data[0][1] = 2.0f * sa;
        st.transform.data[1][0] = -sa;
        st.transform.data[1][1] = ca;
        st.transform.data[2][2] = 1.5f;
        st.transform.data[3][0] = 4.0f;
        st.transform.data[3][2] = -1.0f;
        st.sc2.splineNodeTransform = Matrix44f::identity();
        st.sc2.splineNodeTransform.data[3][0] = -2.0f;
        st.sc2.splineNodeTransform.data[3][1] = 5.0f;
        rb::ForecastRequest request;
        request.splineAge = 0.5f;
        rb::RibbonForecast f;
        REQUIRE(rb::ForecastSc2(rb::DescFromSc2Config(c), [&](usize, whiteout::flakes::i32) { return st; }, request, {}, f));
        return f.splines.front();
    };
    const rb::Sc2SplineCurve before = curveOf(cfg);
    const Vector3f c1Target{3.0f, 1.0f, 2.0f}, c2Target{-1.0f, 4.0f, 2.5f};
    Sc2RibbonEmitterConfig moved = cfg;
    moved.splines[0].emissionVector = edit::SolveSplinePoint(before, 1, c1Target);
    moved.splines[0].endTangent = edit::SolveSplinePoint(before, 2, c2Target);
    const rb::Sc2SplineCurve after = curveOf(moved);
    CHECK((after.p[1] - c1Target).length() <= 1e-4f);
    CHECK((after.p[2] - c2Target).length() <= 1e-4f);
    // Shift keeps the direction: the factor lands the point on its line.
    const Vector3f along =
        before.p[1] + (before.p[1] - whiteout::transform_point(Vector3f{0, 0, 0}, before.from[1])) * 0.5f;
    const f32 factor = edit::SolveSplineFactor(before, 1, along, cfg.splines[0].emissionVector, 1.7f);
    CHECK(std::abs(factor - 1.7f * 1.5f) <= 1e-3f);
}

// ---- X2: a StarCraft II particle's shape (EDIT_MODE_SC2_EFFECTS_PLAN.md G-X1) ----

namespace {

namespace wem = ::whiteout::models::wem;

/// A shape of each kind, solid or shelled: unequal extents, so an axis read
/// for another shows, and a gentle spline whose bends stay wider than its tube.
wem::Sc2ParticleEmitterPayload ShapeCase(wem::Sc2EmitterShape kind, bool shelled) {
    wem::Sc2ParticleEmitterPayload p;
    p.emitterShape = kind;
    p.shapeOuter.initValue = {1.2f, 0.7f, 0.5f};
    p.shapeInner.initValue = {0.6f, 0.3f, 0.2f};
    p.outerRadius.initValue = 0.8f;
    p.innerRadius.initValue = 0.5f;
    p.flags = shelled ? edit::kSc2ShapeCutout : 0u;
    if (kind == wem::Sc2EmitterShape::Spline) {
        p.outerRadius.initValue = 0.3f;
        p.innerRadius.initValue = 0.15f;
        for (const Vector3f& at : {Vector3f{0, 0, 0}, Vector3f{1, 0.2f, 0}, Vector3f{2, 0.2f, 0.1f}, Vector3f{3, 0, 0.2f},
                                   Vector3f{3, 0, 0.2f}, Vector3f{4, -0.2f, 0.3f}, Vector3f{5, -0.2f, 0.3f},
                                   Vector3f{6, 0, 0.2f}}) {
            p.splinePoints.emplace_back();
            p.splinePoints.back().initValue = at;
        }
        p.lowerBound.initValue = 0.1f;
        p.upperBound.initValue = 0.9f;
    }
    return p;
}

/// The runtime's inputs from the record itself, not from the gizmo's shape.
sc2::SpawnPosInputs RuntimeInputs(const wem::Sc2ParticleEmitterPayload& p, std::vector<Vector3f>& spline) {
    sc2::SpawnPosInputs in;
    in.shape = static_cast<sc2::SpawnShape>(p.emitterShape);
    in.cutout = (p.flags & 0x10u) != 0;
    in.shapeOuter = p.shapeOuter.initValue;
    in.shapeInner = p.shapeInner.initValue;
    in.outerRadius = p.outerRadius.initValue;
    in.innerRadius = p.innerRadius.initValue;
    for (const auto& point : p.splinePoints)
        spline.push_back(point.initValue);
    in.spline = spline;
    in.splineLowerBound = p.lowerBound.initValue;
    in.splineUpperBound = p.upperBound.initValue;
    return in;
}

constexpr wem::Sc2EmitterShape kDrawnShapes[] = {wem::Sc2EmitterShape::Plane,    wem::Sc2EmitterShape::Sphere,
                                                 wem::Sc2EmitterShape::Box,      wem::Sc2EmitterShape::Cylinder,
                                                 wem::Sc2EmitterShape::Disc,     wem::Sc2EmitterShape::Spline};

} // namespace

TEST_CASE("X2: every shape's samples lie in its drawn outer and out of its inner", "[effects][x2]") {
    for (const wem::Sc2EmitterShape kind : kDrawnShapes)
        for (const bool shelled : {false, true}) {
            INFO("shape " << static_cast<u32>(kind) << (shelled ? ", shelled" : ", solid"));
            const wem::Sc2ParticleEmitterPayload p = ShapeCase(kind, shelled);
            const edit::Sc2Shape shape = edit::Sc2ShapeOf(p);
            std::vector<Vector3f> spline;
            const sc2::SpawnPosInputs in = RuntimeInputs(p, spline);
            whiteout::flakes::renderer::sc2::Rng rng(0x1234567u + static_cast<u32>(kind), 0);
            u32 outside = 0, inside = 0;
            for (int i = 0; i < 10000; ++i) {
                const Vector3f at = sc2::SampleSpawnPosition(rng, in);
                outside += edit::Sc2InsideOuter(shape, at, 1e-4f) ? 0u : 1u;
                inside += edit::Sc2OutsideInner(shape, at, 1e-4f) ? 0u : 1u;
            }
            CHECK(outside == 0);
            CHECK(inside == 0);
            // The drawn outer is that region's edge: every point of it lies on
            // or in the shape, seen from far off.
            const edit::Sc2ShapeLines lines = edit::Sc2ShapeDrawing(shape, edit::Basis{}, 1.0f, Vector3f{30, -40, 20});
            CHECK_FALSE(lines.outer.empty());
            u32 strays = 0;
            for (const std::vector<Vector3f>& line : lines.outer)
                for (const Vector3f& at : line)
                    strays += edit::Sc2InsideOuter(shape, at, 1e-3f) ? 0u : 1u;
            CHECK(strays == 0);
            CHECK(lines.inner.empty() != edit::Sc2Shelled(shape));
        }
}

TEST_CASE("X2: each face handle moves its own component", "[effects][x2]") {
    using V = edit::Sc2ShapeValue;
    // A turned frame at two render units the record's, seen at a slant.
    edit::Basis b;
    b.origin = {1, 2, 3};
    const f32 c = std::cos(0.6f), s = std::sin(0.6f);
    b.x = {c, s, 0};
    b.y = {-s, c, 0};
    b.z = {0, 0, 1};
    constexpr f32 kUnit = 2.0f;
    const Vector3f view = Vector3f{0.45f, 0.62f, -0.64f} * (1.0f / Vector3f{0.45f, 0.62f, -0.64f}.length());
    const Vector3f right = Vector3f{0.8f, -0.58f, 0.0f} * (1.0f / Vector3f{0.8f, -0.58f, 0.0f}.length());
    const Vector3f up = whiteout::cross(right, view);
    const auto valueOf = [](const edit::Sc2Shape& shape, V v) {
        switch (v) {
        case V::OuterX: return shape.outer.x;
        case V::OuterY: return shape.outer.y;
        case V::OuterZ: return shape.outer.z;
        case V::InnerX: return shape.inner.x;
        case V::InnerY: return shape.inner.y;
        case V::InnerZ: return shape.inner.z;
        case V::OuterRadius: return shape.outerRadius;
        case V::InnerRadius: return shape.innerRadius;
        default: return 0.0f;
        }
    };
    const auto set = [](edit::Sc2Shape& shape, V v, f32 value) {
        switch (v) {
        case V::OuterX: shape.outer.x = value; break;
        case V::OuterY: shape.outer.y = value; break;
        case V::OuterZ: shape.outer.z = value; break;
        case V::InnerX: shape.inner.x = value; break;
        case V::InnerY: shape.inner.y = value; break;
        case V::InnerZ: shape.inner.z = value; break;
        case V::OuterRadius: shape.outerRadius = value; break;
        case V::InnerRadius: shape.innerRadius = value; break;
        default: break;
        }
    };
    u32 moved = 0;
    for (const wem::Sc2EmitterShape kind : kDrawnShapes) {
        const edit::Sc2Shape shape = edit::Sc2ShapeOf(ShapeCase(kind, true));
        const std::vector<edit::Sc2ShapeHandle> handles = edit::Sc2ShapeHandles(shape, b, kUnit, view, right, up, true);
        for (usize i = 0; i < handles.size(); ++i) {
            const edit::Sc2ShapeHandle& h = handles[i];
            INFO("shape " << static_cast<u32>(kind) << ", handle " << i << ", value " << static_cast<u32>(h.value));
            // The pointer a quarter unit further out along the handle's own way.
            const bool radius = h.value == V::OuterRadius || h.value == V::InnerRadius;
            const bool extent = h.value <= V::InnerZ;
            if (!radius && !extent)
                continue;
            const Vector3f out = radius ? (h.at - h.from) * (1.0f / (h.at - h.from).length()) : h.axis;
            const Vector3f target = h.at + out * (0.25f * kUnit);
            const std::optional<f32> solved =
                edit::SolveSc2ShapeHandle(h, shape, b, kUnit, target - view * 10.0f, view);
            REQUIRE(solved);
            CHECK(*solved == Approx(valueOf(shape, h.value) + (extent ? 0.5f : 0.25f)).margin(1e-4));
            // Written to the component it names, it lands under the pointer.
            edit::Sc2Shape after = shape;
            set(after, h.value, *solved);
            const std::vector<edit::Sc2ShapeHandle> now = edit::Sc2ShapeHandles(after, b, kUnit, view, right, up, true);
            REQUIRE(now.size() == handles.size());
            CHECK((now[i].at - target).length() < 1e-4f);
            ++moved;
        }
    }
    CHECK(moved >= 16);
    // A box's corner scales all three by the factor its reach is.
    const edit::Sc2Shape box = edit::Sc2ShapeOf(ShapeCase(wem::Sc2EmitterShape::Box, false));
    for (const edit::Sc2ShapeHandle& h : edit::Sc2ShapeHandles(box, b, kUnit, view, right, up, true))
        if (h.value == V::Corner) {
            const Vector3f target = h.from + (h.at - h.from) * 1.5f;
            const std::optional<f32> k = edit::SolveSc2ShapeHandle(h, box, b, kUnit, target - view * 10.0f, view);
            REQUIRE(k);
            CHECK(*k == Approx(1.5f).margin(1e-4));
        }
    // A spline's bound slides to the curve's point under the pointer.
    const edit::Sc2Shape spline = edit::Sc2ShapeOf(ShapeCase(wem::Sc2EmitterShape::Spline, false));
    for (const edit::Sc2ShapeHandle& h : edit::Sc2ShapeHandles(spline, b, kUnit, view, right, up, true))
        if (h.value == V::Lower) {
            const Vector3f target = edit::Sc2SplineShapePoint(spline, b, kUnit, 0.3f);
            const std::optional<f32> t = edit::SolveSc2ShapeHandle(h, spline, b, kUnit, target - view * 10.0f, view);
            REQUIRE(t);
            CHECK(*t == Approx(0.3f).margin(1e-3));
        }
}

// ---- X3: a mesh emitter's density (EDIT_MODE_SC2_EFFECTS_PLAN.md G-X9) ----

TEST_CASE("X3: each mesh triangle's share is a 100,000-sample histogram of the runtime's", "[effects][x3]") {
    // Four apart in the ground plane: a large and a small white (the runtime
    // picks by index, not by area), a red running across one, and a grey.
    std::vector<edit::SpawnTriangle> triangles(4);
    const auto set = [&](usize i, Vector3f a, Vector3f b, Vector3f c, u8 r0, u8 r1, u8 r2) {
        triangles[i].p[0] = a;
        triangles[i].p[1] = b;
        triangles[i].p[2] = c;
        triangles[i].red[0] = r0;
        triangles[i].red[1] = r1;
        triangles[i].red[2] = r2;
    };
    set(0, {0, 0, 0}, {4, 0, 0}, {0, 4, 0}, 255, 255, 255);
    set(1, {10, 0, 0}, {11, 0, 0}, {10, 1, 0}, 255, 255, 255);
    set(2, {20, 0, 0}, {22, 0, 0}, {20, 2, 0}, 0, 255, 128);
    set(3, {30, 0, 0}, {33, 0, 0}, {30, 3, 0}, 140, 140, 140);
    const edit::SpawnDensity predicted = edit::SpawnDensityOf(triangles);

    // The runtime's table over the same corners: one region, three vertices a triangle.
    std::vector<Vector3f> positions;
    std::vector<u32> faces;
    std::vector<u8> red;
    std::vector<sc2::MeshTriangle> table;
    for (u32 i = 0; i < triangles.size(); ++i) {
        for (u32 k = 0; k < 3; ++k) {
            positions.push_back(triangles[i].p[k]);
            faces.push_back(3 * i + k);
            red.push_back(triangles[i].red[k]);
        }
        table.push_back({3 * i, 0});
    }
    const sc2::MeshRegionBase base{};
    sc2::MeshSurfaceInputs in;
    in.triangles = table;
    in.faces = faces;
    in.regions = std::span<const sc2::MeshRegionBase>(&base, 1);
    in.colorR = red;
    in.ctx = &positions;
    in.position = [](void* ctx, u32 v) { return (*static_cast<std::vector<Vector3f>*>(ctx))[v]; };

    constexpr u32 kSamples = 100000;
    std::vector<u32> hits(triangles.size(), 0);
    u32 missed = 0;
    whiteout::flakes::renderer::sc2::Rng rng(0xC0FFEEu, 0);
    for (u32 s = 0; s < kSamples; ++s) {
        const sc2::MeshSample sample = sc2::SampleMeshSurface(rng, in);
        missed += sample.hit ? 0u : 1u;
        // The triangles are apart along X: which one it fell on.
        hits[static_cast<usize>(std::clamp(sample.position.x / 10.0f, 0.0f, 3.0f))]++;
    }
    CHECK(missed == 0);
    for (usize i = 0; i < triangles.size(); ++i) {
        INFO("triangle " << i << ": predicted " << predicted.share[i] << ", sampled "
                         << static_cast<f32>(hits[i]) / kSamples);
        CHECK(std::abs(static_cast<f32>(hits[i]) / kSamples - predicted.share[i]) <= 0.02f * predicted.share[i]);
    }
    // The small white is sixteen times as dense as the large one, its equal by index.
    CHECK(predicted.density[1] / predicted.density[0] == Approx(16.0f).epsilon(1e-4));
    CHECK(predicted.densestTriangle == 1);
    CHECK(predicted.densest > edit::kDenseWarning);
}

// ---- X4: Direction's launches, from the runtime's InitSpawned (EDIT_MODE_SC2_EFFECTS_PLAN.md X4) ----

TEST_CASE("X4: G-X2 every launch rule's spawn samples lie in what Direction draws", "[effects][x4]") {
    namespace wem = whiteout::models::wem;
    using R = wem::Sc2VelocityType;
    const edit::Basis s = edit::BasisOf(NodeFrame());
    constexpr f32 kUnit = 2.0f;
    constexpr f32 kRad = 3.14159265358979323846f / 180.0f;
    wem::Sc2ParticleEmitterPayload p;
    p.emitterShape = wem::Sc2EmitterShape::Box;
    p.shapeOuter.initValue = {1.2f, 0.8f, 0.6f};
    p.initialSpeed.initValue = 3.0f;
    p.lifetime.initValue = 1.0f;
    p.initialYaw.initValue = 20.0f;
    p.initialPitch.initValue = -35.0f;
    p.initialHorizontal.initValue = 0.7f;
    p.initialVertical.initValue = 0.4f;
    const auto inFrame = [&](const Vector3f& v) { return s.x * v.x + s.y * v.y + s.z * v.z; };
    for (const R rule : {R::Cone, R::Radial, R::Axis, R::Random}) {
        INFO("rule " << static_cast<u32>(rule));
        p.velocityType = rule;
        const std::vector<edit::SpawnSample> samples = edit::SpawnSamplesOf(p);
        REQUIRE(samples.size() == edit::kSpawnSamples);
        if (rule == R::Cone) {
            // Inside the patch the spreads draw.
            for (const edit::SpawnSample& sample : samples) {
                const auto [h, v] = edit::Sc2SpreadOf(20.0f * kRad, -35.0f * kRad, sample.velocity);
                CHECK(std::abs(h) <= 0.7f + 1e-4f);
                CHECK(std::abs(v) <= 0.4f + 1e-4f);
            }
            continue;
        }
        const std::vector<edit::Sc2LaunchArrow> arrows = edit::Sc2LaunchArrows(samples, s, kUnit, 1.0f);
        REQUIRE(arrows.size() == samples.size());
        for (usize i = 0; i < arrows.size(); ++i) {
            const Vector3f along = arrows[i].to - arrows[i].from;
            CHECK(along.length() == Approx(1.0f).margin(1e-5));
            // From where the sample was born.
            CHECK((arrows[i].from - (s.origin + inFrame(samples[i].position) * kUnit)).length() < 1e-4f);
            if (rule == R::Radial) {
                // Away from the emitter's origin, through the spawn point.
                const Vector3f out = arrows[i].from - s.origin;
                CHECK(Dot(along, out * (1.0f / out.length())) > 1.0f - 1e-5f);
            } else if (rule == R::Axis) {
                const f32 sign = samples[i].position.z >= 0.0f ? 1.0f : -1.0f;
                CHECK((along - s.z * sign).length() < 1e-5f);
                CHECK(arrows[i].down == (sign < 0.0f));
            } else {
                CHECK(samples[i].velocity.length() == Approx(3.0f).margin(1e-4));
            }
        }
    }

    // Along the normal, on a mesh: each launch leaves its triangle square to it,
    // by the winding.
    {
        p.emitterShape = wem::Sc2EmitterShape::Mesh;
        p.velocityType = R::MeshNormal;
        std::vector<edit::SpawnTriangle> mesh(2);
        mesh[0].p[0] = {0, 0, 0};
        mesh[0].p[1] = {1, 0, 0};
        mesh[0].p[2] = {0, 1, 0};
        mesh[1].p[0] = {3, 0, 0};
        mesh[1].p[1] = {3, 0, 1};
        mesh[1].p[2] = {3, 1, 0};
        const std::vector<edit::SpawnSample> samples = edit::SpawnSamplesOf(p, mesh);
        REQUIRE(samples.size() == edit::kMeshSpawnSamples);
        u32 on[2] = {0, 0};
        for (const edit::SpawnSample& sample : samples) {
            const edit::SpawnTriangle& t = mesh[sample.position.x > 2.0f ? 1 : 0];
            const Vector3f normal = whiteout::cross(t.p[1] - t.p[0], t.p[2] - t.p[0]).normalized();
            CHECK((sample.velocity * (1.0f / 3.0f) - normal).length() < 1e-5f);
            ++on[sample.position.x > 2.0f ? 1 : 0];
        }
        CHECK(on[0] > 0);
        CHECK(on[1] > 0);
    }

    // XY only flattens the cone's launches into the fan Direction draws.
    {
        p.emitterShape = wem::Sc2EmitterShape::Box;
        p.velocityType = R::Cone;
        p.rotationFlags |= edit::kSc2FlattenXY;
        p.initialPitch.initValue = 35.0f;
        p.initialVertical.initValue = 0.5f;
        p.initialHorizontal.initValue = 0.6f;
        const edit::Sc2Fan fan = edit::Sc2FanOf(20.0f * kRad, 35.0f * kRad, 0.6f, 0.5f);
        REQUIRE_FALSE(fan.whole);
        const std::vector<edit::SpawnSample> samples = edit::SpawnSamplesOf(p);
        for (const edit::SpawnSample& sample : samples) {
            CHECK(sample.velocity.z == 0.0f);
            CHECK(sample.velocity.length() == Approx(3.0f).margin(1e-4));
            CHECK(edit::Sc2InFan(fan, std::atan2(sample.velocity.y, sample.velocity.x), 1e-3f));
        }
        // The fan lies in the emitter's XY plane.
        for (const Vector3f& at : edit::Sc2FanOutline(s, fan, 2.0f, 24))
            CHECK(std::abs(Dot(at - s.origin, s.z)) < 1e-5f);
        // A patch round a vertical launch keeps every azimuth.
        CHECK(edit::Sc2FanOf(0.0f, 0.0f, 0.3f, 0.3f).whole);
    }
}

// ---- X5: Look's samples, through the runtime's own build (EDIT_MODE_SC2_EFFECTS_PLAN.md X5) ----

namespace {

/// A system's base flight up a frame standing at (0, 0, 50), host scale 100,
/// seen from off to the side.
edit::Sc2LookView LookView(const whiteout::models::wem::Sc2ParticleEmitterPayload& p) {
    constexpr f32 kHost = 100.0f;
    edit::Sc2LookView view;
    view.frame = Matrix44f::scaling({kHost, kHost, kHost}) * Matrix44f::translation({0, 0, 50});
    view.hostUnit = kHost;
    view.worldToView = Matrix44f::look_at_rh({300, -800, 400}, {0, 0, 50}, {0, 0, 1});
    view.basis = edit::BasisOf(view.frame);
    view.flight.dir = view.basis.z;
    view.flight.zG = {0, 0, 1};
    view.flight.speed = p.initialSpeed.initValue * kHost;
    view.flight.gravity = p.gravity * kHost;
    view.flight.mass = p.mass;
    view.flight.drag = p.drag;
    view.flight.lifetime = p.lifetime.initValue;
    return view;
}

} // namespace

TEST_CASE("X5: Look's billboard faces the eye on its flight, at the record's size, and turns as its handle reads",
          "[effects][x5]") {
    namespace wem = whiteout::models::wem;
    wem::Sc2ParticleEmitterPayload p;
    p.sizeAnimation.initValue = {0.4f, 0.8f, 0.2f};
    p.rotationAnimation.initValue = {0.3f, 1.0f, -0.5f};
    p.lifetime.initValue = 2.0f;
    p.initialSpeed.initValue = 3.0f;
    p.gravity = -1.0f;
    p.mass = 1.0f;
    p.drag = 0.1f;
    p.sizeMidTime = 0.4f;
    const edit::Sc2LookView view = LookView(p);
    const std::array<edit::Sc2LookSample, 3> samples = edit::Sc2LookSamples(p, view);
    const sc2k::QuadCamera camera = sc2k::CameraFromView(view.worldToView);
    for (usize i = 0; i < samples.size(); ++i) {
        INFO("sample " << i);
        const edit::Sc2LookSample& s = samples[i];
        const auto& c = s.corners;
        const Vector3f normal = whiteout::cross(c[1] - c[0], c[2] - c[0]).normalized();
        CHECK(std::abs(Dot(normal, camera.direction)) > 0.9999f);
        CHECK(((c[0] + c[1] + c[2] + c[3]) * 0.25f - s.centre).length() < 1e-3f);
        // On the base flight, at its moment.
        CHECK((s.centre - edit::Sc2FlightAt(view.basis, view.flight, s.time)).length() < 1e-2f);
        // A half extent of half the key, kept in 256ths as the element stores
        // it (truncated), a corner at its diagonal.
        const f32 half = std::floor(0.5f * (&p.sizeAnimation.initValue.x)[i] * 256.0f) / 256.0f;
        CHECK(s.size == Approx(half * 100.0f).epsilon(1e-5));
        CHECK((c[1] - s.centre).length() == Approx(s.size * std::sqrt(2.0f)).epsilon(1e-3));
    }
    CHECK(samples[1].age == Approx(0.4f));
    // A quarter radian more on the start key turns its tick a quarter radian
    // the way the turn handle reads it: from up toward -right.
    wem::Sc2ParticleEmitterPayload turned = p;
    turned.rotationAnimation.initValue.x += 0.25f;
    const edit::Sc2LookSample& before = samples[0];
    const edit::Sc2LookSample after = edit::Sc2LookSamples(turned, view)[0];
    const Vector3f up = ((before.corners[0] + before.corners[1]) * 0.5f - before.centre).normalized();
    const Vector3f right = (before.corners[1] - before.corners[0]).normalized();
    const Vector3f tick = (after.corners[0] + after.corners[1]) * 0.5f - after.centre;
    CHECK(std::atan2(-Dot(tick, right), Dot(tick, up)) == Approx(0.25f).margin(1e-3));
}

// ---- X6: Life's lanes, against the runtime's own resolve (EDIT_MODE_SC2_EFFECTS_PLAN.md X6) ----

TEST_CASE("X6: G-X4 each Life lane is the runtime's interpolation at 101 points, in all five modes", "[effects][x6]") {
    namespace wem = whiteout::models::wem;
    namespace element = whiteout::flakes::renderer::sc2;
    using whiteout::flakes::Vector4f;
    for (u32 mode = 0; mode < 5; ++mode) {
        INFO("mode " << mode);
        wem::Sc2ParticleEmitterPayload p;
        p.sizeAnimation.initValue = {0.4f, 1.0f, 0.2f};
        p.rotationAnimation.initValue = {0.2f, 1.5f, -0.3f};
        p.colorStart.initValue = Vector4f{1.0f, 0.2f, 0.1f, 0.0f};
        p.colorMid.initValue = Vector4f{0.3f, 0.9f, 0.4f, 1.0f};
        p.colorEnd.initValue = Vector4f{0.1f, 0.3f, 1.0f, 0.25f};
        p.sizeMidTime = 0.35f;
        p.colorMidTime = 0.6f;
        p.alphaMidTime = 0.25f;
        p.rotationMidTime = 0.5f;
        p.sizeMidHoldTime = p.colorMidHoldTime = p.alphaMidHoldTime = p.rotationMidHoldTime = 0.1f;
        p.sizeSmoothing = p.colorSmoothing = p.rotationSmoothing = static_cast<wem::Sc2Smoothing>(mode);
        p.lifetime.initValue = 2.0f;
        const std::vector<edit::Sc2LifePoint> lanes = edit::Sc2LifeLanes(p, edit::Sc2ElementKeysOf(p), 100, false);
        REQUIRE(lanes.size() == 101);

        // The runtime's way: the frame's keys converted by the tick's own pass,
        // an element spawned from them, resolved by the build at each moment.
        whiteout::flakes::renderer::model::FrameState::ParticleFrameState::Sc2ParticleFrame frame;
        frame.size3 = p.sizeAnimation.initValue;
        frame.rotation3 = p.rotationAnimation.initValue;
        const auto byte = [](f32 v) { return static_cast<u32>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
        const auto packed = [&](const Vector4f& c) { return (byte(c.w) << 24) | (byte(c.x) << 16) | (byte(c.y) << 8) | byte(c.z); };
        frame.colorBGRA[0] = packed(p.colorStart.initValue);
        frame.colorBGRA[1] = packed(p.colorMid.initValue);
        frame.colorBGRA[2] = packed(p.colorEnd.initValue);
        sc2k::EmitterDesc desc;
        desc.look.sizeSmoothing = desc.look.colorSmoothing = desc.look.rotationSmoothing = static_cast<whiteout::flakes::u8>(mode);
        desc.look.midTime[element::MidChannel::Size] = p.sizeMidTime;
        desc.look.midTime[element::MidChannel::Color] = p.colorMidTime;
        desc.look.midTime[element::MidChannel::Alpha] = p.alphaMidTime;
        desc.look.midTime[element::MidChannel::Rotation] = p.rotationMidTime;
        sc2k::ConvertBezierKeys(frame, desc);
        sc2k::InitInputs in;
        in.size.keys = {frame.size3.x, frame.size3.y, frame.size3.z};
        in.rotation.keys = {frame.rotation3.x, frame.rotation3.y, frame.rotation3.z};
        in.rotation.rotationMidTime = p.rotationMidTime;
        in.color.keys = {frame.colorBGRA[0], frame.colorBGRA[1], frame.colorBGRA[2]};
        in.color.colorMidTime = p.colorMidTime;
        in.color.alphaMidTime = p.alphaMidTime;
        in.lifetime = 2.0f;
        in.mass = 1.0f;
        std::array<sc2k::SpawnedElement, 1> spawned{};
        sc2k::InitState state;
        whiteout::flakes::renderer::sc2::Rng rng(11u, 0u);
        sc2k::InitSpawned(rng, in, {}, state, spawned);
        const sc2k::QuadInput input = sc2k::QuadInputFrom(sc2k::VertexBody({}, spawned[0]));
        sc2k::BatchDesc bd;
        bd.sizeMidTime = p.sizeMidTime;
        bd.colorMidTime = p.colorMidTime;
        bd.alphaMidTime = p.alphaMidTime;
        bd.rotationMidTime = p.rotationMidTime;
        bd.sizeMidHoldTime = bd.colorMidHoldTime = bd.alphaMidHoldTime = bd.rotationMidHoldTime = 0.1f;
        sc2k::QuadFlags flags;
        flags.sizeInterp = flags.colorInterp = flags.rotationInterp = static_cast<whiteout::flakes::i32>(mode);
        f32 worst = 0.0f;
        for (const edit::Sc2LifePoint& point : lanes) {
            sc2k::QuadBatch row;
            sc2k::BatchFrame bf;
            bf.emitterTime = point.age * 2.0f;
            sc2k::WriteQuadBatch(row, bd, bf);
            const sc2k::ResolvedElement r = sc2k::Sc2ResolveElement(input, row, flags);
            worst = std::max({worst, std::abs(point.size - 2.0f * r.size), std::abs(point.turn - r.angle),
                              std::abs(point.colour.x - r.color[0]), std::abs(point.colour.y - r.color[1]),
                              std::abs(point.colour.z - r.color[2]), std::abs(point.alpha - r.color[3])});
        }
        CHECK(worst < 1e-5f);
    }
}
