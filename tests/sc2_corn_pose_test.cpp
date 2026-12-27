// Which way a StarCraft II particle faces (SC2_CORN_EXPORT_DESIGN.md §6): the
// quads and the models a type lays by the velocity, a fixed direction, the
// ground, its emitter or the camera, held to the viewer's own kernels.

#include "sc2_corn_made.h"

#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/particle/sc2/sc2_kernels_model.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::sc2corn_test;
using whiteout::flakes::corn_sim::Lanes;
namespace psc2 = whiteout::flakes::renderer::particle::sc2;
using PF = ::whiteout::m3::ParticleFlag;

namespace {

using Vec = std::array<f32, 3>;

/// Where a direction of StarCraft II's world is in the effect's: the exported
/// model lies a quarter turn from its own.
Vec Turned(const Vec& v) {
    return {-v[1], v[0], v[2]};
}

Vector3f Back(const Vec& v) {
    return {v[1], -v[0], v[2]};
}

Vec Unit(const Vec& v) {
    const f32 l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return {v[0] / l, v[1] / l, v[2] / l};
}

Vec Cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vec Rotated(const Lanes& q, const Vec& v) {
    const Vec u{q[0], q[1], q[2]};
    const Vec c = Cross(u, v);
    const Vec t{2.0f * c[0], 2.0f * c[1], 2.0f * c[2]};
    const Vec d = Cross(u, t);
    return {v[0] + q[3] * t[0] + d[0], v[1] + q[3] * t[1] + d[1], v[2] + q[3] * t[2] + d[2]};
}

f32 Apart(const Vec& a, const Vec& b) {
    return std::max({std::fabs(a[0] - b[0]), std::fabs(a[1] - b[1]), std::fabs(a[2] - b[2])});
}

/// How close the kernels' Newton roots and the effect's own keep a direction.
constexpr f32 kClose = 3e-3f;

/// StarCraft II's node: yawed, then tipped over. What its x, y and z become.
std::array<Vec, 3> Node() {
    const f32 cy = std::cos(0.7f), sy = std::sin(0.7f), cp = std::cos(0.5f), sp = std::sin(0.5f);
    return {Vec{cy, sy, 0.0f}, Vec{-sy * cp, cy * cp, sp}, Vec{sy * sp, -cy * sp, cp}};
}

constexpr Vec kEye{9.0f, -4.0f, 6.0f};
constexpr Vec kTarget{3.0f, 4.0f, 2.0f};
/// A turn an element keeps whole, in its 32nds of a radian.
constexpr f32 kTurn = 0.6875f;

/// One particle that lives ten seconds and turns by a fixed angle, launched
/// off the emitter's axis with nothing to bend its path.
Made Posed(u32 type, bool world) {
    Made made;
    made.config.additionalFlags = world ? static_cast<u32>(AF::WorldSpace) : 0u;
    made.config.gravity3 = {0.0f, 0.0f, 0.0f};
    made.config.instanceType = type;
    made.config.instanceAngle = {0.3f, 0.8f, 0.5f};
    made.Set(P::EmissionRate, {1.0f});
    made.Set(P::Lifetime, {10.0f});
    made.Set(P::InitialYaw, {0.4f});
    made.Set(P::InitialPitch, {0.6f});
    made.Set(P::RotationAnimation, {kTurn, kTurn, kTurn});
    return made;
}

struct Seen {
    std::unique_ptr<Effect> effect;
    /// The particle's velocity in the space it is simulated in, StarCraft II's.
    Vector3f velocity{0, 0, 0};
};

Seen Play(const Made& made, const Sc2CornEmitter& e, const std::string& name) {
    Seen out;
    out.effect = Build(e, name);
    const std::array<Vec, 3> node = Node();
    std::array<std::array<f32, 4>, 3> place{};
    for (std::size_t c = 0; c < 3; ++c) {
        const Vec axis = Turned(node[c]);
        for (std::size_t r = 0; r < 3; ++r)
            place[r][c] = axis[r];
    }
    place[0][3] = 3.0f;
    place[1][3] = 4.0f;
    place[2][3] = 2.0f;
    out.effect->SetEmitter(place);
    out.effect->SetGround(0.0f);
    out.effect->LookAt(kEye, kTarget);
    out.effect->Run(65, 1.0f / 60.0f);
    REQUIRE(out.effect->Alive(kPart) == 1);
    const Lanes from = out.effect->Field(kPart, "Position")[0];
    out.effect->Run(30, 1.0f / 60.0f);
    RequireClean(*out.effect);
    REQUIRE(out.effect->Alive(kPart) == 1);
    const Lanes to = out.effect->Field(kPart, "Position")[0];
    const Vec went{(to[0] - from[0]) * 2.0f, (to[1] - from[1]) * 2.0f, (to[2] - from[2]) * 2.0f};
    const Vector3f world = Back(went);
    out.velocity = world;
    if ((made.config.additionalFlags & static_cast<u32>(AF::WorldSpace)) == 0)
        out.velocity = {world.x * node[0][0] + world.y * node[0][1] + world.z * node[0][2],
                        world.x * node[1][0] + world.y * node[1][1] + world.z * node[1][2],
                        world.x * node[2][0] + world.y * node[2][1] + world.z * node[2][2]};
    return out;
}

struct Camera {
    Vec right, up, forward;
};

Camera Looking() {
    Camera c;
    c.forward = Unit({kTarget[0] - kEye[0], kTarget[1] - kEye[1], kTarget[2] - kEye[2]});
    c.right = Unit(Cross(c.forward, {0.0f, 0.0f, 1.0f}));
    c.up = Cross(c.right, c.forward);
    return c;
}

std::array<f32, 16> NodeRows() {
    const std::array<Vec, 3> n = Node();
    return {n[0][0], n[0][1], n[0][2], 0, n[1][0], n[1][1], n[1][2], 0, n[2][0], n[2][1], n[2][2], 0, 4, -3, 2, 1};
}

} // namespace

TEST_CASE("SC2 pose: a model stands as StarCraft II stands it", "[corn][sc2corn][pose]") {
    struct Case {
        const char* name;
        u32 type;
        bool world;
        bool preset = false;
        i32 variant = 0;
        bool swap = false;
        bool random = false;
        bool own = true;
    };
    const std::array<Case, 15> cases{{
        {"billboard", 0, true},
        {"billboard_emitter_keys", 0, true, true, 0, false, false, false},
        {"billboard_local", 0, false},
        {"travel", 2, true},
        {"travel_local", 2, false},
        {"travel_preset", 2, true, true},
        {"fixed", 3, true},
        {"fixed_preset", 3, true, true, 0},
        {"fixed_variant", 3, false, true, 1},
        {"fixed_variant6", 3, true, true, 6, true},
        {"fixed_random", 3, true, false, 0, false, true},
        {"ground", 5, true},
        {"ground_preset", 5, true, true},
        {"emitter", 7, false},
        {"emitter_preset", 7, true, true, 0, true},
    }};
    for (const Case& c : cases) {
        INFO(c.name);
        Made made = Posed(c.type, c.world);
        made.config.flags |= static_cast<u32>(PF::ModelParticles);
        // Every shipped record's; any other skews the frame the pose is read
        // off, which nothing rigid can follow.
        if (c.type == 5)
            made.config.instanceAngle = {0.0f, 0.0f, 1.0f};
        if (c.swap)
            made.config.flags |= static_cast<u32>(PF::SwapYZOnModelParticles);
        if (c.random)
            made.config.rotationFlags |= static_cast<u32>(psc2::RotationBit::RandomDirection);
        if (c.own)
            made.config.rotationFlags |= static_cast<u32>(psc2::RotationBit::ElementKeys);
        made.config.modelOrientPreset = c.preset ? 1.0f : 0.0f;
        made.config.modelOrientVariant = c.variant;
        Sc2CornEmitter e = made.Emitter();
        CHECK_FALSE(Sc2CornRefusal(e).empty());
        e.models = {"model_rock.mdx"};
        REQUIRE(Sc2CornRefusal(e).empty());
        const Seen seen = Play(made, e, std::string("pose_") + c.name);

        psc2::ModelPoseInputs in;
        in.velocity = seen.velocity;
        in.world = NodeRows();
        in.deathTime = 10.0f;
        in.sizeKeys = {0.5f, 0.5f, 0.5f};
        in.rotationKeys = {kTurn, kTurn, kTurn};
        in.colorKeys = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        // An element's sizes are halved at its birth, and kept as 256ths.
        in.elementSize = {64, 64, 64};
        in.elementRotation = {static_cast<u16>(kTurn * 32.0f), static_cast<u16>(kTurn * 32.0f),
                              static_cast<u16>(kTurn * 32.0f)};
        in.elementColors = in.colorKeys;
        in.parFlags = made.config.flags;
        // Type 7's basis packs to a byte a lane in the world; the emitter,
        // which has not turned since, holds the same one whole.
        in.additionalFlags = c.type == 7 ? 0u : made.config.additionalFlags;
        in.rotationFlags = made.config.rotationFlags;
        in.instanceType = c.type;
        in.instanceAngle = made.config.instanceAngle;
        in.legacyOrient = c.preset;
        in.orientVariant = c.variant;
        const Camera cam = Looking();
        in.camera = {Back(cam.right), Back(cam.forward), Back(cam.up)};
        if (c.random) {
            const Lanes axis = seen.effect->Field(kPart, "w_qmax")[0];
            in.randomDirection = Back({axis[0], axis[1], axis[2]});
        }
        const psc2::ModelPose pose = psc2::ModelParticlePose(in);
        const std::array<Vector3f, 3> rows = psc2::QuatRows(pose.rotation);

        const Lanes q = seen.effect->Field(kPart, "w_morient")[0];
        for (std::size_t k = 0; k < 3; ++k) {
            Vec axis{};
            axis[k] = 1.0f;
            const Vec drawn = Rotated(q, Turned(axis));
            const Vec want = Turned({rows[k].x, rows[k].y, rows[k].z});
            INFO("axis " << k << ": " << drawn[0] << ' ' << drawn[1] << ' ' << drawn[2] << " for " << want[0] << ' '
                         << want[1] << ' ' << want[2]);
            CHECK(Apart(drawn, want) < kClose);
        }
        const Lanes size = seen.effect->Field(kPart, "w_msize0")[0];
        CHECK(std::fabs(size[0] - pose.scale.x) < 2e-3f);
    }
}

TEST_CASE("SC2 pose: each of an emitter's models takes its share", "[corn][sc2corn][pose]") {
    Made made = Posed(3, true);
    made.config.flags |= static_cast<u32>(PF::ModelParticles);
    made.config.maxParticles = 1000;
    made.Set(P::EmissionRate, {300.0f});
    made.config.rotationFlags |= static_cast<u32>(psc2::RotationBit::ElementKeys);
    // Half faded: what is left of it covers half the ground.
    made.Set(P::ColorStart, {1.0f, 1.0f, 1.0f, 0.5f});
    made.Set(P::ColorMid, {1.0f, 1.0f, 1.0f, 0.5f});
    made.Set(P::ColorEnd, {1.0f, 1.0f, 1.0f, 0.5f});
    Sc2CornEmitter e = made.Emitter();
    e.models = {"model_a.mdx", "model_b.mdx", "model_c.mdx"};
    const Sc2CornBundleText text = WriteSc2CornBundle(e);
    std::string all;
    for (const auto& [name, body] : text.files)
        all += body;
    for (const char* file : {"model_a.mdx", "model_b.mdx", "model_c.mdx"})
        CHECK(all.find("path = \"" + std::string(file) + "\"") != std::string::npos);
    CHECK(all.find(": Billboard") == std::string::npos);
    auto effect = Build(e, "pose_models");
    effect->Run(60, 1.0f / 60.0f);
    RequireClean(*effect);
    const std::size_t alive = effect->Alive(kPart);
    REQUIRE(alive > 250);
    std::array<std::vector<Lanes>, 3> sizes;
    for (std::size_t k = 0; k < 3; ++k)
        sizes[k] = effect->Field(kPart, "w_msize" + std::to_string(k));
    std::array<std::size_t, 3> shown{};
    for (std::size_t p = 0; p < alive; ++p) {
        std::size_t drawn = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            if (sizes[k][p][0] == 0.0f)
                continue;
            ++drawn;
            ++shown[k];
            CHECK(std::fabs(sizes[k][p][0] - 0.25f * std::sqrt(128.0f / 255.0f)) < 3e-3f);
        }
        CHECK(drawn == 1);
    }
    for (const std::size_t n : shown)
        CHECK(n > alive / 5);
}

TEST_CASE("SC2 pose: a quad lies as StarCraft II lays it", "[corn][sc2corn][pose]") {
    struct Case {
        const char* name;
        u32 type;
        bool world;
        Vector3f angle{0.3f, 0.8f, 0.5f};
    };
    // Straight down and straight up lean on the shader's guard alone.
    const std::array<Case, 9> cases{{
        {"travel", 2, true},
        {"travel_local", 2, false},
        {"fixed", 3, true},
        {"fixed_local", 3, false},
        {"fixed_up", 3, true, {0.0f, 0.0f, 1.0f}},
        {"fixed_down", 3, true, {0.0f, 0.0f, -1.0f}},
        {"ground", 5, true},
        {"ground_up", 5, false, {0.0f, 0.0f, 1.0f}},
        {"emitter", 7, false},
    }};
    for (const Case& c : cases) {
        INFO(c.name);
        Made made = Posed(c.type, c.world);
        made.config.instanceAngle = c.angle;
        const Seen seen = Play(made, made.Emitter(), std::string("quad_") + c.name);

        psc2::QuadInput v;
        v.deathTime = 10.0f;
        v.rotation = {kTurn * 32.0f, kTurn * 32.0f, kTurn * 32.0f, 0.0f};
        v.velocity = c.type == 5 ? c.angle : seen.velocity;
        v.instanceVec = c.type == 5 ? Vector3f{0.0f, 0.0f, 1.0f} : c.type == 3 ? c.angle : seen.velocity;
        psc2::QuadBatch batch;
        batch.prWorld = NodeRows();
        psc2::QuadFlags flags;
        flags.instanceType = c.type;
        flags.localSpace = !c.world;
        psc2::QuadCamera cam;
        const psc2::QuadResult quad = psc2::ExpandQuad(v, batch, cam, flags);
        // The corners are (-1, 1), (1, 1), (-1, -1), (1, -1).
        const auto side = [&](std::size_t a, std::size_t b) {
            const Vector3f& p = quad.corner[a].position;
            const Vector3f& q = quad.corner[b].position;
            return Unit(Turned({p.x - q.x, p.y - q.y, p.z - q.z}));
        };
        const Vec up = side(0, 2);
        const Vec normal = Unit(Cross(side(1, 0), up));

        const Lanes ax0 = seen.effect->Field(kPart, "w_ax0")[0];
        const Lanes ax1 = seen.effect->Field(kPart, c.type == 5 ? "w_qgn" : "w_ax1")[0];
        const Vec drawnUp = Unit({ax0[0], ax0[1], ax0[2]});
        const Vec drawnNormal = Unit({ax1[0], ax1[1], ax1[2]});
        INFO("up " << drawnUp[0] << ' ' << drawnUp[1] << ' ' << drawnUp[2] << " for " << up[0] << ' ' << up[1] << ' '
                   << up[2]);
        CHECK(Apart(drawnUp, up) < kClose);
        // Two-sided: which of its faces is the front is the renderer's to say.
        const Vec other{-normal[0], -normal[1], -normal[2]};
        CHECK(std::min(Apart(drawnNormal, normal), Apart(drawnNormal, other)) < kClose);
    }
}
