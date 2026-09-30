// `.phys` -> Snowball, end to end.
//
// The chain this exercises is long and every link is somebody's guess until it
// runs: WhiteoutLib parses the PFDC payload, `wow_physics.cpp` maps it onto
// Domino's body/shape/joint model per `DOMINO_GLUE.md` §2-§3, and Snowball
// simulates it. A slip anywhere — an inverted body type, a transposed joint
// frame, a shape index read off the wrong array — produces a rig that either
// explodes or does nothing, and both look the same from the renderer.
//
// So the assertions are the ones that separate those two failures from a
// working rig: the dynamic bones must *move*, they must move *finitely*, and
// they must stay near the model rather than departing for the horizon.
//
// Corpus only. Lor'themar is the named fixture because he is dense — 38 bodies,
// 27 joints, ponytail and robes — and because a model with two dynamic bodies
// would pass this suite while being wrong.

#include "whiteout/flakes/pose_stage.h"
#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "renderer/profiles/wow/wow_physics.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/models/m2/parser.h"
#include "whiteout/utils/os_file_system.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace flakes = whiteout::flakes;

using whiteout::Matrix44f;
using whiteout::f32;
using whiteout::flakes::renderer::model::FrameState;
using Catch::Approx;

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WOW_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/WoW");
}

fs::path LorthemarPath() {
    return CorpusRoot() / "creature" / "lorthemar" / "lorthemar.m2";
}

std::vector<whiteout::u8> ReadAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return {};
    return std::vector<whiteout::u8>((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
}

bool Finite(const Matrix44f& m) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(m.data[r][c]))
                return false;
    return true;
}

whiteout::Vector3f Origin(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

f32 Dist(const whiteout::Vector3f& a, const whiteout::Vector3f& b) {
    const f32 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

/// @brief A `.phys` stage in a world of its own, driven as the frame ticker drives it: run with
///        the other stages, the world stepped once, the rig written back into the palette.
struct Driven {
    flakes::renderer::profiles::wow::WowPhysicsWorld world;
    std::unique_ptr<flakes::renderer::animation::IPoseStage> stage;
    flakes::renderer::profiles::wow::WowRagdollFrame frame;

    explicit Driven(std::unique_ptr<flakes::renderer::animation::IPoseStage> s)
        : stage(std::move(s)) {
        frame.world = &world;
    }
    Driven& operator=(std::unique_ptr<flakes::renderer::animation::IPoseStage> s) {
        stage.reset();
        stage = std::move(s);
        return *this;
    }
    bool operator==(std::nullptr_t) const {
        return stage == nullptr;
    }
    Driven* operator->() {
        return this;
    }
    flakes::renderer::profiles::wow::IWowRagdollStage& Rig() {
        return dynamic_cast<flakes::renderer::profiles::wow::IWowRagdollStage&>(*stage);
    }
    /// @return whether the rig wrote the palette.
    bool Run(FrameState& fs, const flakes::renderer::animation::PoseStageContext& ctx) {
        Rig().SetFrame(frame);
        stage->Run(fs, ctx);
        world.Step(static_cast<f32>(ctx.frameDtMs) * 0.001f);
        return Rig().WriteBack(fs.boneWorldMatrices);
    }
    std::vector<flakes::renderer::animation::BoneClaim> Claims() const {
        return stage->Claims();
    }
};

} // namespace

TEST_CASE("Lor'themar's .phys drives his ponytail and robes", "[m2][phys][corpus]") {
    const fs::path path = LorthemarPath();
    if (!fs::exists(path))
        SKIP("no corpus model at " + path.string());

    // The parser, not the renderer adapter: `M2ModelAdapter::Load` also wants
    // `.skin` profiles and a CASC to resolve them against, and physics needs
    // neither. Bones and `.physics` are all this exercises.
    whiteout::utils::OsFileSystem vfs(path.parent_path().string());
    whiteout::m2::Parser parser;
    const whiteout::m2::Model model = parser.parse(vfs, path.string());
    REQUIRE_FALSE(model.bones.empty());

    // The premise. If this model ever loses its inline physics the rest of the
    // test would pass vacuously by skipping, so it is a hard requirement.
    REQUIRE(model.physics.has_value());
    const whiteout::m2::PhysicsData& phys = *model.physics;
    CHECK(phys.version == 6);
    CHECK(phys.bodies.size() > 8);
    CHECK_FALSE(phys.joints.empty());

    std::size_t dynamicBodies = 0;
    std::size_t kinematicBodies = 0;
    for (const auto& b : phys.bodies) {
        if (b.type == whiteout::m2::PhysicsBodyType::Dynamic)
            ++dynamicBodies;
        else
            ++kinematicBodies;
    }
    // Both halves must exist: all-dynamic means nothing anchors the rig to the
    // skeleton, all-kinematic means nothing ever simulates.
    CHECK(dynamicBodies > 0);
    CHECK(kinematicBodies > 0);

    Driven stage(flakes::renderer::profiles::wow::CreateWowPhysicsStage(model));
    REQUIRE(stage != nullptr);

    // **The bind pose is an all-identity palette, and that is the whole point.**
    // `boneWorldMatrices` is a skinning palette, not a table of bone transforms:
    // `M2ModelAdapter::Evaluate` brackets each local SRT with `T(-pivot) ...
    // T(+pivot)`, so an unanimated bone gets identity and the bind frame lives
    // in the pivot alone.
    //
    // This test used to seed the translation row with each pivot, which is the
    // shape the *stage* wrongly assumed and no adapter ever produces. It made
    // the suite agree with the bug: physics settled into a plausible-looking
    // rig here while the viewer hung a tangle off the model origin, because
    // every body really was seeded at (0,0,0).
    flakes::renderer::model::FrameState fs;
    fs.boneWorldMatrices.assign(model.bones.size(), Matrix44f::identity());

    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;

    // First call seeds and returns; everything after it simulates.
    stage->Run(fs, ctx);

    // A bone's posed position is its pivot pushed through its palette entry —
    // `pivot * palette`, row-vector — not the palette's translation row, which
    // is the residual after the pivot has been bracketed back out.
    auto sample = [&]() {
        std::vector<whiteout::Vector3f> out;
        for (const auto& c : stage->Claims()) {
            const auto i = static_cast<std::size_t>(c.node);
            if (i >= fs.boneWorldMatrices.size()) {
                out.push_back({});
                continue;
            }
            const Matrix44f& m = fs.boneWorldMatrices[i];
            const auto& p = model.bones[i].pivot;
            out.push_back({p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] +
                               m.data[3][0],
                           p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] +
                               m.data[3][1],
                           p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] +
                               m.data[3][2]});
        }
        return out;
    };
    /// Largest distance between any two simulated bones — the rig's extent.
    auto spread = [](const std::vector<whiteout::Vector3f>& p) {
        f32 w = 0.0f;
        for (std::size_t i = 0; i < p.size(); ++i)
            for (std::size_t j = i + 1; j < p.size(); ++j)
                w = std::max(w, Dist(p[i], p[j]));
        return w;
    };

    for (int frame = 0; frame < 60; ++frame)
        stage->Run(fs, ctx);
    const std::vector<whiteout::Vector3f> early = sample();

    for (int frame = 0; frame < 240; ++frame)
        stage->Run(fs, ctx);
    const std::vector<whiteout::Vector3f> mid = sample();

    for (int frame = 0; frame < 300; ++frame)
        stage->Run(fs, ctx);
    const std::vector<whiteout::Vector3f> late = sample();

    REQUIRE(early.size() == dynamicBodies);

    for (std::size_t i = 0; i < late.size(); ++i) {
        INFO("bone " << stage->Claims()[i].node);
        CHECK(std::isfinite(late[i].x));
        CHECK(std::isfinite(late[i].y));
        CHECK(std::isfinite(late[i].z));
    }

    // **The collapse guard.** A frame joint lands frame B's origin on frame A's.
    // Hand both slots the same frame's origin — or swap them — and every link
    // pins its child onto its parent. The rig concertinas into a point while
    // each joint holds perfectly, so nothing is unstable, nothing is NaN, and
    // the only visible symptom is the skinned mesh stretching. This is the
    // assertion that catches it.
    const f32 spreadEarly = spread(early);
    const f32 spreadLate = spread(late);
    INFO("spread " << spreadEarly << " -> " << spreadLate);
    CHECK(spreadEarly > 0.1f);
    CHECK(spreadLate > 0.5f * spreadEarly);

    // **...and the rig has to be the size of the skeleton it came from.** The
    // collapse guard above only compares the rig against itself, so it passes
    // just as happily on a rig that seeded every body onto the model origin and
    // then let the joints push them apart — which is exactly what reading the
    // palette's translation row as a bone position produces, since that row is
    // zero for every bone at bind. Anchoring the extent to the pivots is what
    // separates "wrong place" from "wrong size".
    std::vector<whiteout::Vector3f> pivots;
    for (const auto& c : stage->Claims())
        pivots.push_back(model.bones[static_cast<std::size_t>(c.node)].pivot);
    const f32 spreadPivots = spread(pivots);
    CHECK(spreadPivots > 0.5f);

    // Every simulated bone stays near the bone it *is*. Cloth swings — the
    // ponytail tip is released sticking out and settles about 0.9 down, which
    // is real physics and not an error — but no bone should travel further than
    // the whole rig is wide. That bound is self-calibrating and still an order
    // of magnitude below the failure it guards: taking a bone's frame from the
    // palette's translation row instead of from `pivot * palette` seeds every
    // body on the model origin, and the rig then hangs off the character's
    // navel, metres from its own pivots.
    f32 wander = 0.0f;
    for (std::size_t i = 0; i < late.size(); ++i)
        wander = std::max(wander, Dist(late[i], pivots[i]));
    INFO("pivot spread " << spreadPivots << ", worst wander from bind " << wander);
    CHECK(wander < spreadPivots);

    // ...and the divergence guard: a rig that is merely wrong settles somewhere
    // wrong, while an unstable one grows without bound. Between 5s and 10s of
    // simulation a hanging chain with nothing driving it should have stopped
    // moving.
    f32 drift = 0.0f;
    for (std::size_t i = 0; i < late.size(); ++i)
        drift = std::max(drift, Dist(late[i], mid[i]));
    INFO("drift between 5s and 10s: " << drift);
    CHECK(drift < 0.05f);
}

TEST_CASE("Lor'themar's cloth survives a moving skeleton", "[m2][phys][corpus]") {
    // **Everything above runs on a pose that never changes**, and a whole class of bug is
    // invisible there. The kinematic drive turns the difference between the current and animated
    // pose into a velocity, so at rest that velocity is zero and any error in how it is derived
    // multiplies by nothing. The angular half was wrong for exactly this reason: the quaternion
    // difference was converted to an angular velocity with the cross-product term negated, which
    // is a perfect no-op standing still and spins every collider backwards once a clip plays.
    //
    // So this drives the skeleton. Not a real sequence -- the parser has the animation data but
    // evaluating it needs the adapter, its skins and a CASC -- but a swing about the model's X
    // axis at a plausible rate, which is what the drive actually has to cope with.
    const fs::path path = LorthemarPath();
    if (!fs::exists(path))
        SKIP("no corpus model at " + path.string());

    whiteout::utils::OsFileSystem vfs(path.parent_path().string());
    whiteout::m2::Parser parser;
    const whiteout::m2::Model model = parser.parse(vfs, path.string());
    REQUIRE(model.physics.has_value());

    Driven stage(flakes::renderer::profiles::wow::CreateWowPhysicsStage(model));
    REQUIRE(stage != nullptr);

    flakes::renderer::model::FrameState fs;
    fs.boneWorldMatrices.assign(model.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    stage->Run(fs, ctx);

    auto bonePos = [&](std::size_t i) {
        const Matrix44f& m = fs.boneWorldMatrices[i];
        const auto& p = model.bones[i].pivot;
        return whiteout::Vector3f{
            p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
    };

    f32 worst = 0.0f;
    for (int frame = 0; frame < 600; ++frame) {
        // A +-25 degree swing about X at roughly one cycle a second, applied about each bone's
        // own pivot so the palette stays a well-formed skinning matrix.
        const f32 angle = 0.44f * std::sin(static_cast<f32>(frame) * 0.1f);
        const f32 c = std::cos(angle), s = std::sin(angle);
        for (std::size_t i = 0; i < model.bones.size(); ++i) {
            Matrix44f m = Matrix44f::identity();
            m.data[1][1] = c;  m.data[1][2] = s;
            m.data[2][1] = -s; m.data[2][2] = c;
            const auto& p = model.bones[i].pivot;
            // T(-pivot) * R * T(+pivot), row-vector — the same bracketing the adapter uses.
            m.data[3][0] = p.x - (p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0]);
            m.data[3][1] = p.y - (p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1]);
            m.data[3][2] = p.z - (p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2]);
            fs.boneWorldMatrices[i] = m;
        }
        stage->Run(fs, ctx);

        // The cloth is driven, so it lags and overshoots — but it is attached, and a bone that
        // has left the neighbourhood of its own pivot has come off the skeleton.
        for (const auto& claim : stage->Claims()) {
            const auto i = static_cast<std::size_t>(claim.node);
            const whiteout::Vector3f now = bonePos(i);
            REQUIRE(std::isfinite(now.x));
            REQUIRE(std::isfinite(now.y));
            REQUIRE(std::isfinite(now.z));
            worst = std::max(worst, Dist(now, model.bones[i].pivot));
        }
    }
    INFO("worst excursion from bind while animating: " << worst);
    CHECK(worst < 4.0f);
}

TEST_CASE("The pose a bone is seeded with is the pose it comes back with", "[m2][phys][corpus]") {
    // **The orientation round-trip, which nothing else here can see.** The stage reads a bone's
    // frame out of the palette and writes the simulated one back, and those two conversions have
    // to be exact inverses. Get one of them transposed and every simulated bone renders as its
    // own conjugate rotation — silent in position, total in orientation, and *stable*, so the rig
    // still hangs correctly, still settles, still collides, and every assertion above passes.
    //
    // A rotation and its transpose are both orthonormal with determinant +1, so no property of a
    // single matrix catches this. Only comparing against the pose that went in does. The pose is
    // deliberately asymmetric: a rotation about a single axis is its own conjugate about the
    // negated axis, and a symmetric one would round-trip either way.
    const fs::path path = LorthemarPath();
    if (!fs::exists(path))
        SKIP("no corpus model at " + path.string());

    whiteout::utils::OsFileSystem vfs(path.parent_path().string());
    whiteout::m2::Parser parser;
    const whiteout::m2::Model model = parser.parse(vfs, path.string());
    REQUIRE(model.physics.has_value());

    Driven stage(flakes::renderer::profiles::wow::CreateWowPhysicsStage(model));
    REQUIRE(stage != nullptr);

    // Yaw 40 degrees, then pitch 25 — a composition with no zero off-diagonal terms.
    const f32 cy = std::cos(0.7f), sy = std::sin(0.7f);
    const f32 cp = std::cos(0.44f), sp = std::sin(0.44f);
    const Matrix44f yaw = [&] {
        Matrix44f m = Matrix44f::identity();
        m.data[0][0] = cy; m.data[0][1] = sy; m.data[1][0] = -sy; m.data[1][1] = cy;
        return m;
    }();
    Matrix44f rot = yaw;
    for (int r = 0; r < 3; ++r) {
        const f32 y = rot.data[r][1], z = rot.data[r][2];
        rot.data[r][1] = y * cp + z * sp;
        rot.data[r][2] = -y * sp + z * cp;
    }

    flakes::renderer::model::FrameState fs;
    fs.boneWorldMatrices.assign(model.bones.size(), rot);
    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        // T(-pivot) * R * T(+pivot), so the palette stays a well-formed skinning matrix.
        const auto& p = model.bones[i].pivot;
        fs.boneWorldMatrices[i].data[3][0] =
            p.x - (p.x * rot.data[0][0] + p.y * rot.data[1][0] + p.z * rot.data[2][0]);
        fs.boneWorldMatrices[i].data[3][1] =
            p.y - (p.x * rot.data[0][1] + p.y * rot.data[1][1] + p.z * rot.data[2][1]);
        fs.boneWorldMatrices[i].data[3][2] =
            p.z - (p.x * rot.data[0][2] + p.y * rot.data[1][2] + p.z * rot.data[2][2]);
    }

    f32 worst = 0.0f;
    for (const auto& claim : stage->Claims()) {
        const auto b = static_cast<std::size_t>(claim.node);
        const Matrix44f& in = fs.boneWorldMatrices[b];
        const Matrix44f out =
            flakes::renderer::profiles::wow::RoundTripBoneFrame(in, model.bones[b].pivot);
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 3; ++c)
                worst = std::max(worst, std::abs(out.data[r][c] - in.data[r][c]));
    }
    INFO("worst palette deviation across the round trip: " << worst);
    CHECK(worst < 1e-4f);
}

TEST_CASE("Joint angles in .phys are degrees and must be converted", "[m2][phys][corpus]") {
    // **A units bug that a clamp swallows.** `dmShoulderJoint::Create` clamps the cone to
    // [10, 170] degrees *expressed in radians*, and Snowball reproduces that clamp — so a cone
    // handed over in degrees does not assert, produce a NaN, or go out of range. It saturates
    // at 170 degrees. Every joint silently becomes a free ball joint while a debug dump of the
    // def still reads like a configured cone, and the cloth folds through itself and the body.
    //
    // WhiteoutLib's `ShoulderJoint::coneAngle` doc says the loader converts on the way in; it
    // does not, `binary_parse_visitor/phys.cpp` reads the float straight through. So this pins
    // the units at the source rather than trusting that comment.
    const fs::path path = LorthemarPath();
    if (!fs::exists(path))
        SKIP("no corpus model at " + path.string());

    whiteout::utils::OsFileSystem vfs(path.parent_path().string());
    whiteout::m2::Parser parser;
    const whiteout::m2::Model model = parser.parse(vfs, path.string());
    REQUIRE(model.physics.has_value());
    const auto& shoulders = model.physics->shoulderJoints;
    REQUIRE_FALSE(shoulders.empty());

    constexpr f32 kPi = 3.14159265f;
    constexpr f32 kMaxCone = 170.0f * kPi / 180.0f;  // dmShoulderJoint's own upper clamp
    bool anyBeyondPi = false;
    for (const auto& sj : shoulders) {
        // Degrees, positively: a cone wider than a half turn is not a cone. Lor'themar's are
        // 20/35/45/60, and the corpus holds nothing else.
        INFO("cone " << sj.coneAngle);
        CHECK(sj.coneAngle > 1.0f);
        CHECK(sj.coneAngle <= 180.0f);
        anyBeyondPi = anyBeyondPi || sj.coneAngle > kPi;

        // ...and once converted it has to land strictly inside the clamp. Landing *on* the
        // clamp is the failure: that is what an unconverted value does.
        const f32 radians = sj.coneAngle * kPi / 180.0f;
        CHECK(radians < kMaxCone * 0.99f);
    }
    // If every cone were under pi the file would be ambiguous and this test would prove nothing.
    CHECK(anyBeyondPi);
}

TEST_CASE("A model with no .phys produces no physics stage", "[m2][phys]") {
    // Any corpus model without inline physics would do; a WC3-era `.m2` has
    // none, and neither does a freshly default-constructed one.
    whiteout::m2::Model bare;
    bare.bones.resize(4);
    // Not an inert stage: an empty one still costs a virtual call and a claim
    // copy per actor per frame, and every WC3 model in the scene would pay it.
    CHECK(flakes::renderer::profiles::wow::CreateWowPhysicsStage(bare) == nullptr);
}

TEST_CASE("every .phys shape draws as its own kind", "[m2][phys][corpus]") {
    // The overlay's job is to show what the solver holds, and three of the four
    // `.phys` kinds were showing something else: a capsule drew flat-capped,
    // losing the hemisphere the fixture reaches past each cap centre; a
    // polytope drew as the box it spans, which makes a shoulder plate and a
    // torso plate the same picture and both of them far larger than the
    // collider; and a box drew axis-aligned, throwing away the rotation that
    // turns it onto the limb it wraps.
    //
    // Aqir is the fixture because he is the one corpus model carrying both a
    // `.phys` and the `.skin` profiles the adapter needs to load at all.
    const fs::path path = CorpusRoot() / "creature" / "aqir" / "aqir.m2";
    if (!fs::exists(path)) {
        WARN("no " << path.string() << " — skipping");
        return;
    }
    whiteout::flakes::io::FileContentProvider provider;
    provider.SetBasePath(path.parent_path());
    const auto bytes = provider.ReadFile(path.string());
    REQUIRE(bytes.has_value());
    auto adapter = whiteout::flakes::io::M2ModelAdapter::Load(
        whiteout::flakes::ContentRef::FromPath(path.string()),
        std::span<const whiteout::u8>(bytes->data(), bytes->size()), &provider);
    REQUIRE(adapter);

    using Kind = whiteout::flakes::renderer::model::CollisionShapeType;
    const auto shapes = adapter->GetCollisionShapes();
    REQUIRE_FALSE(shapes.empty());

    std::size_t capsules = 0, spheres = 0, boxes = 0, hulls = 0, other = 0;
    for (const auto& cs : shapes) {
        switch (static_cast<Kind>(cs.type)) {
        case Kind::Capsule:
            ++capsules;
            // Two distinct cap centres and a radius, or there is nothing to cap.
            CHECK(cs.radius > 0.0f);
            CHECK(Dist(cs.vertices[0], cs.vertices[1]) > 0.0f);
            break;
        case Kind::Sphere:
            ++spheres;
            CHECK(cs.radius > 0.0f);
            break;
        case Kind::Box:
            ++boxes;
            // Half extents about the frame's own origin, so the pair straddles it.
            CHECK(cs.vertices[0].x == Approx(-cs.vertices[1].x));
            CHECK(cs.vertices[1].x > 0.0f);
            break;
        case Kind::Hull:
            ++hulls;
            CHECK_FALSE(cs.hullPoints.empty());
            // Every edge has to land in the point cloud it indexes, and a hull
            // needs at least as many edges as corners to be closed at all.
            for (const whiteout::u16 idx : cs.hullEdges)
                REQUIRE(idx < cs.hullPoints.size());
            CHECK(cs.hullEdges.size() / 2 >= cs.hullPoints.size());
            break;
        default:
            ++other;
            break;
        }
    }
    INFO("aqir: " << capsules << " capsules, " << spheres << " spheres, " << boxes << " boxes, "
                  << hulls << " hulls, " << other << " other");
    // Nothing may come back as a flat-capped tube: `.phys` has no cylinder, so a
    // `Cylinder` here is a capsule that lost its caps on the way out.
    CHECK(other == 0);
    CHECK(capsules + spheres + boxes + hulls == shapes.size());

    // A box's frame reaches the overlay through its placement, so that placement
    // has to still be a rotation — axes read down the columns instead would
    // transpose it, which is also orthonormal but points the box the other way.
    const FrameState fs = adapter->Evaluate(whiteout::flakes::PoseRequest());
    REQUIRE(fs.collisionTransforms.size() == shapes.size());
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const Matrix44f& m = fs.collisionTransforms[i];
        REQUIRE(Finite(m));
        for (int r = 0; r < 3; ++r) {
            const f32 len = std::sqrt(m.data[r][0] * m.data[r][0] + m.data[r][1] * m.data[r][1] +
                                      m.data[r][2] * m.data[r][2]);
            INFO("shape " << i << " row " << r);
            CHECK(len > 0.0f);
        }
    }
}

TEST_CASE("a PLYT hull's overlay edges are the hull's own", "[m2][phys]") {
    // A `.phys` polytope used to draw as the box it spans, which makes a
    // shoulder plate and a torso plate the same picture and both of them far
    // larger than the collider. 182 of the corpus's polytopes across 19 of 40
    // physicalised models were drawn that way, so this is not a corner.
    //
    // Synthetic rather than corpus, because the mapping cannot be reached
    // through `M2ModelAdapter` here: every polytope-bearing model in the corpus
    // is one whose `.skin` profiles are not beside it, so the adapter declines
    // to load it. The edge walk is the whole of what changed.
    namespace m2 = whiteout::m2;
    m2::PolytopeShape hull;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2)
            for (int sz = -1; sz <= 1; sz += 2)
                hull.vertices.push_back({(f32)sx, (f32)sy, (f32)sz});

    // Four twin pairs over four distinct corner pairs, laid out the way `PLYT`
    // lays them out: twins adjacent, `twinOffset` alternating +1 and -1.
    const std::pair<int, int> wanted[4] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}};
    for (const auto& [a, b] : wanted) {
        m2::PolytopeHalfEdge e{}, t{};
        e.twinOffset = 1;
        e.originVertex = static_cast<whiteout::u8>(a);
        t.twinOffset = -1;
        t.originVertex = static_cast<whiteout::u8>(b);
        hull.edges.push_back(e);
        hull.edges.push_back(t);
    }
    // And two the tables disagree about: a vertex index past the cloud, and a
    // twin that steps off the end. Both have to vanish rather than clamp.
    {
        m2::PolytopeHalfEdge e{}, t{};
        e.twinOffset = 1;
        e.originVertex = 0;
        t.twinOffset = -1;
        t.originVertex = 200;
        hull.edges.push_back(e);
        hull.edges.push_back(t);
        m2::PolytopeHalfEdge dangling{};
        dangling.twinOffset = 1;
        dangling.originVertex = 4;
        hull.edges.push_back(dangling);
    }

    const auto edges = flakes::renderer::profiles::wow::WowPolytopeEdges(hull);
    REQUIRE(edges.size() == 8); // four pairs, each walked once
    for (std::size_t i = 0; i < edges.size(); i += 2) {
        const int a = edges[i], b = edges[i + 1];
        INFO("edge " << a << "-" << b);
        CHECK(a < (int)hull.vertices.size());
        CHECK(b < (int)hull.vertices.size());
        CHECK(a != b);
        CHECK(std::find(std::begin(wanted), std::end(wanted), std::pair<int, int>{a, b}) !=
              std::end(wanted));
    }
}

// ---------------------------------------------------------------------------
// The 12.1 drive, on rigs small enough to work out by hand. Every expected number below comes
// from `Physics_Update` and `PhysicsRagdoll_SyncKinematicBones` (`PHYS_FORMAT.md` §4.6), so these
// pin the client's constants, which no corpus model can: a wrong ramp or step clamp still hangs
// Lor'themar's cloth plausibly.
// ---------------------------------------------------------------------------

namespace {

namespace wm2 = whiteout::m2;
namespace wow = whiteout::flakes::renderer::profiles::wow;

/// A kinematic anchor with no shape on bone 0 at the origin, and one dynamic sphere on bone 1
/// two yards up and a yard across, grouped behind the anchor with no joint between them.
wm2::Model AnchorAndSphere(f32 follow, f32 gravityScale) {
    wm2::Model model;
    model.globalFlags.value = wm2::GlobalFlag::CreatePhysics;
    model.bones.resize(2);
    model.bones[1].parentBoneId = 0;
    model.bones[1].pivot = {1.0f, 0.0f, 2.0f};
    model.bones[1].flags = static_cast<whiteout::u32>(wm2::BoneFlag::Kinematic);

    wm2::PhysicsData phys;
    phys.phyt = static_cast<whiteout::u32>(wm2::PhysicsObjectKind::Ragdoll);
    wm2::PhysicsBody anchor;
    anchor.type = wm2::PhysicsBodyType::Kinematic;
    anchor.boneIndex = 0;
    anchor.shapeCount = 0;
    anchor.followFactor = follow;
    anchor.attachment = wm2::kPhysicsAttachmentHasChildren;
    wm2::PhysicsBody sphere;
    sphere.type = wm2::PhysicsBodyType::Dynamic;
    sphere.boneIndex = 1;
    sphere.position = model.bones[1].pivot;
    sphere.shapeIndex = 0;
    sphere.shapeCount = 1;
    sphere.gravityScale = gravityScale;
    sphere.attachment = 0;
    phys.bodies = {anchor, sphere};

    wm2::PhysicsShape shape;
    shape.shapeType = wm2::PhysicsShapeType::Sphere;
    shape.density = 1.0f;
    shape.friction = 0.5f;
    phys.shapes = {shape};
    phys.sphereShapes = {wm2::SphereShape{{0.0f, 0.0f, 0.0f}, 0.1f}};
    model.physics = phys;
    return model;
}

whiteout::Vector3f BonePos(const wm2::Model& model, const FrameState& fs, std::size_t i) {
    const Matrix44f& m = fs.boneWorldMatrices[i];
    const auto& p = model.bones[i].pivot;
    return {p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

/// Seed @p model at bind, then run one 16 ms frame with bone 0 carried @p dx along X. Returns how
/// far the sphere on bone 1 went with it.
f32 CarriedBy(const wm2::Model& model, f32 dx) {
    Driven stage(wow::CreateWowPhysicsStage(model));
    REQUIRE(stage != nullptr);
    FrameState fs;
    fs.boneWorldMatrices.assign(model.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    stage->Run(fs, ctx);
    fs.boneWorldMatrices[0].data[3][0] = dx;
    stage->Run(fs, ctx);
    return BonePos(model, fs, 1).x - model.bones[1].pivot.x;
}

} // namespace

TEST_CASE("A .phys anchor carries its bodies by its follow factor, ramping to a teleport",
          "[m2][phys]") {
    // At 16 ms the rate caps at 45, so the linear ramp runs from 11.25 to 22.5 yd/s. Below it
    // the anchor snaps its follow factor of the way and carries the sphere with it; inside it the
    // share climbs toward all of the move; past it the anchor teleports. The sphere has no
    // gravity and no joint, so what it moves by is the carry and nothing else.
    const wm2::Model rig = AnchorAndSphere(0.5f, 0.0f);
    CHECK(CarriedBy(rig, 0.05f) == Approx(0.025f).margin(1e-4f)); // 3.1 yd/s: 0.5
    CHECK(CarriedBy(rig, 0.3f) == Approx(0.25f).margin(1e-4f));   // 18.75: two thirds up, 0.833
    CHECK(CarriedBy(rig, 0.5f) == Approx(0.5f).margin(1e-4f));    // 31.25: all of it
}

TEST_CASE("A parent's group turns by the root's snap about the parent's old origin",
          "[m2][phys]") {
    // Bone 0 is the root, bone 1 a 0x8000 parent two yards out, and bone 2 a sphere a yard over
    // the parent, grouped behind it. 12.1 carries the group by the root's snap but turns it about
    // the PARENT's old origin (`PHYS_FORMAT.md` §4.6): a root turning a quarter round leaves the
    // sphere over the parent. Turned about the root's origin it would swing to (0, 2, 1).
    wm2::Model rig;
    rig.globalFlags.value = wm2::GlobalFlag::CreatePhysics;
    rig.bones.resize(3);
    rig.bones[1].pivot = {2.0f, 0.0f, 0.0f};
    rig.bones[2].pivot = {2.0f, 0.0f, 1.0f};
    rig.bones[2].flags = static_cast<whiteout::u32>(wm2::BoneFlag::Kinematic);
    wm2::PhysicsData phys;
    phys.phyt = static_cast<whiteout::u32>(wm2::PhysicsObjectKind::Ragdoll);
    wm2::PhysicsBody root;
    root.type = wm2::PhysicsBodyType::Kinematic;
    root.boneIndex = 0;
    root.followFactor = 1.0f;
    root.attachment = wm2::kPhysicsAttachmentRagdollRoot;
    wm2::PhysicsBody parent;
    parent.type = wm2::PhysicsBodyType::Kinematic;
    parent.boneIndex = 1;
    parent.position = rig.bones[1].pivot;
    parent.followFactor = 0.5f;
    parent.attachment = wm2::kPhysicsAttachmentHasChildren;
    wm2::PhysicsBody sphere;
    sphere.type = wm2::PhysicsBodyType::Dynamic;
    sphere.boneIndex = 2;
    sphere.position = rig.bones[2].pivot;
    sphere.shapeIndex = 0;
    sphere.shapeCount = 1;
    sphere.gravityScale = 0.0f;
    sphere.attachment = 1;
    phys.bodies = {root, parent, sphere};
    wm2::PhysicsShape shape;
    shape.shapeType = wm2::PhysicsShapeType::Sphere;
    shape.density = 1.0f;
    phys.shapes = {shape};
    phys.sphereShapes = {wm2::SphereShape{{0.0f, 0.0f, 0.0f}, 0.1f}};
    rig.physics = phys;

    Driven stage(wow::CreateWowPhysicsStage(rig));
    REQUIRE(stage != nullptr);
    FrameState fs;
    fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    stage->Run(fs, ctx);
    // A quarter turn about +Z, row-vector: row i is the image of axis i.
    Matrix44f turn = Matrix44f::identity();
    turn.data[0][0] = 0.0f;
    turn.data[0][1] = 1.0f;
    turn.data[1][0] = -1.0f;
    turn.data[1][1] = 0.0f;
    fs.boneWorldMatrices[0] = turn;
    stage->Run(fs, ctx);
    const whiteout::Vector3f at = BonePos(rig, fs, 2);
    CHECK(at.x == Approx(2.0f).margin(1e-3f));
    CHECK(at.y == Approx(0.0f).margin(1e-3f));
    CHECK(at.z == Approx(1.0f).margin(1e-3f));
}

TEST_CASE("A body slower than any sleep tolerance keeps moving", "[m2][phys]") {
    // A thousandth of gravity: a hundredth of a yard per second after one, far under the speed a
    // sleeping solver would freeze. 12.1 forces sleeping off, so it is still falling ten seconds
    // on, half a yard down.
    const wm2::Model rig = AnchorAndSphere(0.5f, 0.001f);
    Driven stage(wow::CreateWowPhysicsStage(rig));
    REQUIRE(stage != nullptr);
    FrameState fs;
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    for (int frame = 0; frame <= 625; ++frame) {
        fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
        stage->Run(fs, ctx);
    }
    CHECK(rig.bones[1].pivot.z - BonePos(rig, fs, 1).z == Approx(0.5f).margin(0.02f));
}

TEST_CASE("A PHAO list replaces every follow factor with 0.7", "[m2][phys]") {
    // The list names the host skeletons the authored factors were tuned on; on any other the
    // client drives with a flat 0.7. The viewer shows a model on no host, so it is always "other".
    wm2::Model rig = AnchorAndSphere(0.5f, 0.0f);
    rig.physics->allowList = wm2::PhysicsAllowList{0u, {0x1234u}};
    CHECK(CarriedBy(rig, 0.05f) == Approx(0.035f).margin(1e-4f));
}

TEST_CASE("An attached .phys rig anchors to the model, not its bones", "[m2][phys]") {
    // PHYT 0 and 1 are worn items: their kinematic bodies track the model's own transform, so a
    // bone the animation moves drags nothing. A file with no PHYT is kind 0.
    for (const whiteout::u32 kind : {0u, 1u}) {
        INFO("PHYT " << kind);
        wm2::Model rig = AnchorAndSphere(0.5f, 0.0f);
        rig.physics->phyt = kind;
        CHECK(CarriedBy(rig, 0.05f) == Approx(0.0f).margin(1e-6f));
    }
    wm2::Model unset = AnchorAndSphere(0.5f, 0.0f);
    unset.physics->phyt.reset();
    CHECK(CarriedBy(unset, 0.05f) == Approx(0.0f).margin(1e-6f));
}

TEST_CASE("Physics claims only the bones flagged Kinematic", "[m2][phys]") {
    // `Physics_PostStepAll` writes every dynamic body into the palette, but the next animation
    // pass keeps that pose only on a bone whose file flags carry 0x400; any other animates, and
    // its children with it. A claim is how the sampler hears which is which.
    wm2::Model rig = AnchorAndSphere(0.9f, 1.0f);
    rig.bones[1].flags = 0;
    Driven stage(wow::CreateWowPhysicsStage(rig));
    REQUIRE(stage != nullptr);
    CHECK(stage->Claims().empty());

    FrameState fs;
    fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    for (int frame = 0; frame < 30; ++frame)
        stage->Run(fs, ctx);
    // ...and the body still simulates, and this frame's palette still shows it.
    CHECK(BonePos(rig, fs, 1).z < rig.bones[1].pivot.z - 0.1f);

    rig.bones[1].flags = static_cast<whiteout::u32>(wm2::BoneFlag::Kinematic);
    stage = wow::CreateWowPhysicsStage(rig);
    REQUIRE(stage != nullptr);
    REQUIRE(stage->Claims().size() == 1);
    CHECK(stage->Claims()[0].node == 1);
}

TEST_CASE("12.1 builds no stage for a phantom, a future version or a disowned PFID",
          "[m2][phys]") {
    const wm2::Model rig = AnchorAndSphere(0.9f, 1.0f);
    REQUIRE(wow::CreateWowPhysicsStage(rig) != nullptr);

    wm2::Model phantom = rig;
    phantom.physics->phyt = static_cast<whiteout::u32>(wm2::PhysicsObjectKind::VegetationPhantom);
    CHECK(wow::CreateWowPhysicsStage(phantom) == nullptr);

    wm2::Model future = rig;
    future.physics->version = 7;
    CHECK(wow::CreateWowPhysicsStage(future) == nullptr);

    // The flag disowns the PFID file, not physics as such: an inline PFDC still builds.
    wm2::Model suppressed = rig;
    suppressed.globalFlags.value |= wm2::GlobalFlag::SuppressPhysicsFile;
    CHECK(wow::CreateWowPhysicsStage(suppressed) != nullptr);
    suppressed.physicsFileId = 1234u;
    CHECK(wow::CreateWowPhysicsStage(suppressed) == nullptr);
    wm2::Model owned = rig;
    owned.physicsFileId = 1234u;
    CHECK(wow::CreateWowPhysicsStage(owned) != nullptr);
}

TEST_CASE("12.1 builds no stage without CreatePhysics", "[m2][phys]") {
    // Global 0x20 is the only gate on the ragdoll: a loaded definition without it is ignored,
    // however the model came by it. Every shipped physics model sets it.
    wm2::Model rig = AnchorAndSphere(0.9f, 1.0f);
    REQUIRE(wow::CreateWowPhysicsStage(rig) != nullptr);
    rig.globalFlags.value = wm2::GlobalFlag::None;
    CHECK(wow::CreateWowPhysicsStage(rig) == nullptr);
    rig.physicsFileId = 1234u;
    CHECK(wow::CreateWowPhysicsStage(rig) == nullptr);
}

TEST_CASE("A long frame steps a thirtieth of a second under g = 10", "[m2][phys]") {
    // One variable step, clamped to 1/30 (6.0.1 clamped to 1/60), with no accumulator: a 100 ms
    // frame falls a free body `10 / 30^2` and the simulation runs slow rather than catching up.
    // -10 is the client's gravity, not a rounding of 9.81; the two differ here by 2%. The frame
    // that seeds the rig steps the world too, as `Physics_Update` steps it after every pre-step.
    const wm2::Model rig = AnchorAndSphere(0.9f, 1.0f);
    Driven stage(wow::CreateWowPhysicsStage(rig));
    REQUIRE(stage != nullptr);
    FrameState fs;
    fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 100;
    stage->Run(fs, ctx);
    const f32 drop = rig.bones[1].pivot.z - BonePos(rig, fs, 1).z;
    CHECK(drop == Approx(10.0f / 900.0f).epsilon(0.005f));
}

TEST_CASE("No .phys rig meets the ground", "[m2][phys]") {
    // 12.1 builds no terrain, WMO or doodad collider for physics, and a PHYT 4 world holds its
    // own bodies alone: every kind of rig falls through the ground, as cloth does in the game.
    for (const whiteout::u32 kind : {0u, 1u, 3u, 4u}) {
        INFO("PHYT " << kind);
        wm2::Model rig = AnchorAndSphere(0.9f, 1.0f);
        rig.physics->phyt = kind;
        Driven stage(wow::CreateWowPhysicsStage(rig));
        REQUIRE(stage != nullptr);
        FrameState fs;
        fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
        flakes::renderer::animation::PoseStageContext ctx;
        ctx.frameDtMs = 16;
        for (int frame = 0; frame < 60; ++frame)
            stage->Run(fs, ctx);
        CHECK(BonePos(rig, fs, 1).z < -1.0f);
    }
}

namespace {

/// An anchor and @p links spheres in a line along +X, ball-jointed halfway between each, released
/// level so the chain swings down under its own weight.
wm2::Model LevelChain(whiteout::u32 kind, int links) {
    wm2::Model model;
    model.globalFlags.value = wm2::GlobalFlag::CreatePhysics;
    model.bones.resize(static_cast<std::size_t>(links) + 1);
    wm2::PhysicsData phys;
    phys.phyt = kind;
    for (int k = 0; k <= links; ++k) {
        wm2::Bone& bone = model.bones[static_cast<std::size_t>(k)];
        bone.parentBoneId = static_cast<whiteout::i16>(k - 1);
        bone.pivot = {0.5f * static_cast<f32>(k), 0.0f, 5.0f};
        wm2::PhysicsBody body;
        body.boneIndex = static_cast<whiteout::u16>(k);
        body.position = bone.pivot;
        if (k == 0) {
            body.type = wm2::PhysicsBodyType::Kinematic;
            body.shapeCount = 0;
            body.attachment = wm2::kPhysicsAttachmentHasChildren;
        } else {
            bone.flags = static_cast<whiteout::u32>(wm2::BoneFlag::Kinematic);
            body.type = wm2::PhysicsBodyType::Dynamic;
            body.shapeIndex = k - 1;
            body.shapeCount = 1;
            body.attachment = 0;
            wm2::PhysicsShape shape;
            shape.shapeType = wm2::PhysicsShapeType::Sphere;
            shape.shapeIndex = static_cast<whiteout::i16>(k - 1);
            shape.density = 1.0f;
            phys.shapes.push_back(shape);
            phys.sphereShapes.push_back(wm2::SphereShape{{0.0f, 0.0f, 0.0f}, 0.1f});

            wm2::PhysicsJoint joint;
            joint.bodyAIndex = static_cast<whiteout::u32>(k - 1);
            joint.bodyBIndex = static_cast<whiteout::u32>(k);
            joint.jointType = wm2::PhysicsJointType::Spherical;
            joint.jointId = static_cast<whiteout::i16>(k - 1);
            phys.joints.push_back(joint);
            phys.sphericalJoints.push_back(
                wm2::SphericalJoint{{0.25f, 0.0f, 0.0f}, {-0.25f, 0.0f, 0.0f}, 0.0f});
        }
        phys.bodies.push_back(body);
    }
    model.physics = phys;
    return model;
}

/// The widest gap any ball joint in a LevelChain opens over two seconds of swinging.
f32 WorstJointGap(const wm2::Model& model) {
    Driven stage(wow::CreateWowPhysicsStage(model));
    REQUIRE(stage != nullptr);
    FrameState fs;
    fs.boneWorldMatrices.assign(model.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    stage->Run(fs, ctx);
    // A joint's anchor on a body is its pivot plus the local offset pushed through the palette's
    // rows, which are the images of the body's axes.
    const auto anchor = [&](std::size_t i, f32 local) {
        const whiteout::Vector3f p = BonePos(model, fs, i);
        const Matrix44f& m = fs.boneWorldMatrices[i];
        return whiteout::Vector3f{p.x + local * m.data[0][0], p.y + local * m.data[0][1],
                                  p.z + local * m.data[0][2]};
    };
    f32 worst = 0.0f;
    for (int frame = 0; frame < 120; ++frame) {
        stage->Run(fs, ctx);
        for (std::size_t k = 1; k < model.bones.size(); ++k)
            worst = std::max(worst, Dist(anchor(k - 1, 0.25f), anchor(k, -0.25f)));
    }
    return worst;
}

} // namespace

TEST_CASE("A private-world rig holds its joints tighter than a shared-world one", "[m2][phys]") {
    // PHYT 4 is stepped in a world of its own with twelve position iterations; everything else
    // shares a world solved with two. The chain is identical, so the joints' worst gap is what
    // the iteration count alone buys.
    const f32 shared = WorstJointGap(LevelChain(3u, 8));
    const f32 own = WorstJointGap(LevelChain(4u, 8));
    INFO("worst gap: shared world " << shared << ", private world " << own);
    CHECK(own < 0.5f * shared);
}

TEST_CASE("A pre-v5 capsule's density is rescaled to the mass it was authored with",
          "[m2][phys]") {
    // Radius 1 and a two-yard shaft: the exporter measured the caps as 4/3 where the solver
    // sees 4pi/3, so the density shrinks by (4/3 + 2pi) / (4pi/3 + 2pi).
    wm2::CapsuleShape c;
    c.localPosition1 = {0.0f, 0.0f, 0.0f};
    c.localPosition2 = {0.0f, 0.0f, 2.0f};
    c.radius = 1.0f;
    constexpr f32 kPi = 3.14159265f;
    const f32 ratio = (4.0f / 3.0f + 2.0f * kPi) / (4.0f * kPi / 3.0f + 2.0f * kPi);
    for (const whiteout::u16 v : {0, 1, 2, 3, 4}) {
        INFO("version " << v);
        CHECK(wow::WowCapsuleDensity(2.0f, c, v) == Approx(2.0f * ratio));
    }
    CHECK(wow::WowCapsuleDensity(2.0f, c, 5) == 2.0f);
    CHECK(wow::WowCapsuleDensity(2.0f, c, 6) == 2.0f);
}

// ---------------------------------------------------------------------------
// 12.1's world: one per scene, in yards and world space, stepped once after every model
// (`PHYS_FORMAT.md` §4.6, §4.7).
// ---------------------------------------------------------------------------

namespace {

/// Several `.phys` stages in one world, each model at the world origin, stepped as the frame
/// ticker steps a scene.
struct SharedWorld {
    wow::WowPhysicsWorld world;
    std::vector<std::unique_ptr<flakes::renderer::animation::IPoseStage>> stages;
    std::vector<wow::WowRagdollFrame> frames;
    std::vector<FrameState> states;

    std::size_t Add(const wm2::Model& model) {
        stages.push_back(wow::CreateWowPhysicsStage(model));
        REQUIRE(stages.back() != nullptr);
        wow::WowRagdollFrame frame;
        frame.world = &world;
        frames.push_back(frame);
        FrameState fs;
        fs.boneWorldMatrices.assign(model.bones.size(), Matrix44f::identity());
        states.push_back(fs);
        return stages.size() - 1;
    }
    void Run(const flakes::renderer::animation::PoseStageContext& ctx) {
        for (std::size_t i = 0; i < stages.size(); ++i) {
            auto& rig = dynamic_cast<wow::IWowRagdollStage&>(*stages[i]);
            rig.SetFrame(frames[i]);
            stages[i]->Run(states[i], ctx);
        }
        world.Step(static_cast<f32>(ctx.frameDtMs) * 0.001f);
        for (std::size_t i = 0; i < stages.size(); ++i)
            dynamic_cast<wow::IWowRagdollStage&>(*stages[i]).WriteBack(states[i].boneWorldMatrices);
    }
};

/// A kinematic slab on bone 0 whose top is a yard up, and a weightless dynamic body far off on
/// bone 1 (a rig must write something back to be built at all).
wm2::Model Floor(whiteout::u32 kind) {
    wm2::Model model;
    model.globalFlags.value = wm2::GlobalFlag::CreatePhysics;
    model.bones.resize(2);
    model.bones[1].pivot = {50.0f, 0.0f, 0.0f};
    model.bones[1].flags = static_cast<whiteout::u32>(wm2::BoneFlag::Kinematic);
    wm2::PhysicsData phys;
    phys.phyt = kind;
    wm2::PhysicsBody floor;
    floor.type = wm2::PhysicsBodyType::Kinematic;
    floor.boneIndex = 0;
    floor.shapeIndex = 0;
    floor.shapeCount = 1;
    floor.followFactor = 1.0f;
    floor.attachment = wm2::kPhysicsAttachmentHasChildren;
    wm2::PhysicsBody idle;
    idle.type = wm2::PhysicsBodyType::Dynamic;
    idle.boneIndex = 1;
    idle.position = model.bones[1].pivot;
    idle.shapeIndex = 1;
    idle.shapeCount = 1;
    idle.gravityScale = 0.0f;
    idle.attachment = 0;
    phys.bodies = {floor, idle};
    wm2::PhysicsShape slab;
    slab.shapeType = wm2::PhysicsShapeType::Box;
    slab.shapeIndex = 0;
    slab.density = 1.0f;
    wm2::PhysicsShape small;
    small.shapeType = wm2::PhysicsShapeType::Sphere;
    small.shapeIndex = 0;
    small.density = 1.0f;
    phys.shapes = {slab, small};
    wm2::BoxShape box;
    box.frame = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.5f}};
    box.halfExtents = {5.0f, 5.0f, 0.5f};
    phys.boxShapes = {box};
    phys.sphereShapes = {wm2::SphereShape{{0.0f, 0.0f, 0.0f}, 0.1f}};
    model.physics = phys;
    return model;
}

/// AnchorAndSphere with the sphere three yards over the origin, falling.
wm2::Model Ball(whiteout::u32 kind) {
    wm2::Model model = AnchorAndSphere(0.9f, 1.0f);
    model.bones[1].pivot = {0.0f, 0.0f, 3.0f};
    model.physics->bodies[1].position = model.bones[1].pivot;
    model.physics->phyt = kind;
    return model;
}

/// Where the Ball's sphere is after two seconds in @p w.
f32 BallHeight(SharedWorld& w, std::size_t ball) {
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    for (int frame = 0; frame < 120; ++frame)
        w.Run(ctx);
    const Matrix44f& m = w.states[ball].boneWorldMatrices[1];
    const whiteout::Vector3f p{0.0f, 0.0f, 3.0f};
    return p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2];
}

} // namespace

TEST_CASE("The category mask table is the client's", "[m2][phys]") {
    // `Physics_InitializeConsole` writes it as u16 pairs (0x141978465): 0x10 takes 0x17, not
    // the 0x97 read before. A contact needs both masks, so the difference cannot be seen in a
    // simulation: 0x80's own mask refuses 0x10 either way.
    const std::pair<whiteout::u16, whiteout::u16> table[] = {
        {0x001, 0x001A}, {0x002, 0x000F}, {0x004, 0x001A}, {0x008, 0x0027}, {0x010, 0x0017},
        {0x020, 0x00A2}, {0x040, 0x0007}, {0x080, 0x0020}, {0x100, 0x0200}, {0x200, 0x0100}};
    for (const auto& [category, mask] : table) {
        INFO("category " << category);
        CHECK(wow::WowCollisionMask(category) == mask);
    }
    CHECK(wow::WowCollisionMask(0x400) == 0);
}

TEST_CASE("Rigs in one world meet through their categories", "[m2][phys]") {
    // Two PHYT 3 ragdolls (0x10, mask 0x17) collide: the ball rests on the floor's slab. A worn
    // item's 0x20 (mask 0xA2) and 0x10 refuse each other, and the ball falls past.
    {
        SharedWorld w;
        w.Add(Floor(3u));
        const std::size_t ball = w.Add(Ball(3u));
        CHECK(BallHeight(w, ball) == Approx(1.1f).margin(0.02f));
    }
    {
        SharedWorld w;
        w.Add(Floor(3u));
        const std::size_t ball = w.Add(Ball(0u));
        CHECK(BallHeight(w, ball) < 0.0f);
    }
    // Worn items meet each other unattached (0x20 with 0x20); attached, one takes 0x40, whose
    // mask 0x07 refuses them.
    {
        SharedWorld w;
        w.Add(Floor(0u));
        const std::size_t ball = w.Add(Ball(0u));
        CHECK(BallHeight(w, ball) == Approx(1.1f).margin(0.02f));
    }
    {
        SharedWorld w;
        w.Add(Floor(0u));
        const std::size_t ball = w.Add(Ball(0u));
        w.frames[ball].attached = true;
        CHECK(BallHeight(w, ball) < 0.0f);
    }
}

TEST_CASE("A rig attached after it was built becomes 0x40, whatever its kind", "[m2][phys]") {
    // `CM2Model_AttachToParent` re-stamps a rig that already has its bodies: a PHYT 3 ball
    // resting on a PHYT 3 floor drops through it the moment it is attached.
    SharedWorld w;
    w.Add(Floor(3u));
    const std::size_t ball = w.Add(Ball(3u));
    REQUIRE(BallHeight(w, ball) == Approx(1.1f).margin(0.02f));
    w.frames[ball].attached = true;
    CHECK(BallHeight(w, ball) < 0.0f);
    // A PHYT 3 rig built attached keeps 0x10: only a worn item takes 0x40 at build.
    SharedWorld built;
    built.Add(Floor(3u));
    const std::size_t worn = built.Add(Ball(3u));
    built.frames[worn].attached = true;
    CHECK(BallHeight(built, worn) == Approx(1.1f).margin(0.02f));
}

TEST_CASE("Units have character capsules at physicsLevel 2, and only worn items meet them",
          "[m2][phys]") {
    // `PhysicsCharacter_CreateVolumes`: a kinematic capsule of radius 1/3 and height 2.03 at the
    // unit's feet, category 0x80 with mask 0x20. An unattached worn item lands on its top; a
    // ragdoll's 0x10 passes through.
    for (const whiteout::u32 kind : {0u, 3u}) {
        INFO("PHYT " << kind);
        SharedWorld w;
        const std::size_t ball = w.Add(Ball(kind));
        const whiteout::u32 id = 7;
        const whiteout::Vector3f feet{0.0f, 0.0f, 0.0f};
        flakes::renderer::animation::PoseStageContext ctx;
        ctx.frameDtMs = 16;
        for (int frame = 0; frame < 120; ++frame) {
            w.world.SetUnits({&id, 1}, {&feet, 1}, 0.016f);
            w.Run(ctx);
        }
        const Matrix44f& m = w.states[ball].boneWorldMatrices[1];
        const f32 z = 3.0f * m.data[2][2] + m.data[3][2];
        if (kind == 0u)
            CHECK(z == Approx(2.0277777f + 0.1f).margin(0.03f));
        else
            CHECK(z < 0.0f);
    }
}

TEST_CASE("A rig simulates in the world: moving the model drags it", "[m2][phys]") {
    // The anchor follows the model's world frame by its follow factor, and the sphere behind it
    // is carried by the anchor's snap. Moved five centimetres in one frame, the model carries the
    // sphere half the way, so in model space it trails by half. A rig simulated in model space
    // would not trail at all.
    const wm2::Model rig = AnchorAndSphere(0.5f, 0.0f);
    Driven stage(wow::CreateWowPhysicsStage(rig));
    REQUIRE(stage != nullptr);
    FrameState fs;
    fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    stage->Run(fs, ctx);
    ctx.world = Matrix44f::translation({0.05f, 0.0f, 0.0f});
    fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
    stage->Run(fs, ctx);
    CHECK(BonePos(rig, fs, 1).x - rig.bones[1].pivot.x == Approx(-0.025f).margin(1e-4f));
}

TEST_CASE("A rig is built at the model's scale and falls in yards", "[m2][phys]") {
    // Bodies, shapes and anchors take the X row's length; the write-back divides it out. At
    // twice the size a 100 ms frame's fall of 10/900 yd is half that in the model's own units.
    const wm2::Model rig = AnchorAndSphere(0.9f, 1.0f);
    Driven stage(wow::CreateWowPhysicsStage(rig));
    REQUIRE(stage != nullptr);
    FrameState fs;
    fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 100;
    ctx.world = Matrix44f::scaling({2.0f, 2.0f, 2.0f});
    stage->Run(fs, ctx);
    CHECK(rig.bones[1].pivot.z - BonePos(rig, fs, 1).z == Approx(10.0f / 1800.0f).epsilon(0.005f));
}

TEST_CASE("A scale change rescales the bodies, and the joints keep their spacing", "[m2][phys]") {
    // `dmBody_SetScale` scales each body's own joint anchors. Grown to twice the size, a chain's
    // links still sit their authored half yard apart in model space; with the anchors left as
    // built, the joints would pull them to a quarter.
    const wm2::Model chain = LevelChain(3u, 4);
    Driven stage(wow::CreateWowPhysicsStage(chain));
    REQUIRE(stage != nullptr);
    FrameState fs;
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    for (int frame = 0; frame < 60; ++frame) {
        fs.boneWorldMatrices.assign(chain.bones.size(), Matrix44f::identity());
        stage->Run(fs, ctx);
    }
    ctx.world = Matrix44f::scaling({2.0f, 2.0f, 2.0f});
    for (int frame = 0; frame < 120; ++frame) {
        fs.boneWorldMatrices.assign(chain.bones.size(), Matrix44f::identity());
        stage->Run(fs, ctx);
    }
    for (std::size_t k = 2; k < chain.bones.size(); ++k) {
        INFO("link " << k);
        CHECK(Dist(BonePos(chain, fs, k), BonePos(chain, fs, k - 1)) == Approx(0.5f).margin(0.05f));
    }
}

TEST_CASE("A rig beyond 133 yards is switched off and resumes where it stopped", "[m2][phys]") {
    // `PhysicsRagdoll_PreStep` disables every body of a model further than 133 yd from the
    // camera and writes nothing back; brought close again, it carries on from where it was,
    // neither re-seeded nor having fallen meanwhile.
    const wm2::Model rig = AnchorAndSphere(0.9f, 1.0f);
    Driven stage(wow::CreateWowPhysicsStage(rig));
    REQUIRE(stage != nullptr);
    FrameState fs;
    fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
    flakes::renderer::animation::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    for (int frame = 0; frame < 10; ++frame)
        CHECK(stage->Run(fs, ctx));
    const f32 before = BonePos(rig, fs, 1).z;
    ctx.cameraPos = {140.0f, 0.0f, 0.0f};
    for (int frame = 0; frame < 30; ++frame)
        CHECK_FALSE(stage->Run(fs, ctx));
    CHECK(BonePos(rig, fs, 1).z == before);
    ctx.cameraPos = {130.0f, 0.0f, 0.0f};
    REQUIRE(stage->Run(fs, ctx));
    const f32 after = BonePos(rig, fs, 1).z;
    CHECK(after < before);
    CHECK(before - after < 0.05f);
}

TEST_CASE("A PHAO list keeps the file's follow factors while the owner plays a listed animation",
          "[m2][phys]") {
    // The keys are animation ids, matched against what the owner's key bone 4 plays: listed, the
    // file's 0.5 holds; anything else, or no owner, gets the flat 0.7.
    wm2::Model rig = AnchorAndSphere(0.5f, 0.0f);
    rig.physics->allowList = wm2::PhysicsAllowList{0u, {77u}};
    const auto carried = [&](std::optional<whiteout::u32> owner) {
        Driven stage(wow::CreateWowPhysicsStage(rig));
        stage.frame.ownerAnimation = owner;
        FrameState fs;
        fs.boneWorldMatrices.assign(rig.bones.size(), Matrix44f::identity());
        flakes::renderer::animation::PoseStageContext ctx;
        ctx.frameDtMs = 16;
        stage->Run(fs, ctx);
        fs.boneWorldMatrices[0].data[3][0] = 0.05f;
        stage->Run(fs, ctx);
        return BonePos(rig, fs, 1).x - rig.bones[1].pivot.x;
    };
    CHECK(carried(77u) == Approx(0.025f).margin(1e-4f));
    CHECK(carried(12u) == Approx(0.035f).margin(1e-4f));
    CHECK(carried(std::nullopt) == Approx(0.035f).margin(1e-4f));
}

TEST_CASE("A private world zeroes the spherical joint's friction", "[m2][phys]") {
    // `PhysicsWorld2__CreateJoint` overwrites the motor strengths and the spherical friction
    // with `massB·|g|·0`. A pendulum whose ball joint holds it level by friction in the shared
    // world (PHYT 3) swings down in a PHYT 4 world of its own.
    const auto drop = [](whiteout::u32 kind) {
        wm2::Model chain = LevelChain(kind, 1);
        chain.physics->sphericalJoints[0].frictionTorque = 1.0e6f;
        Driven stage(wow::CreateWowPhysicsStage(chain));
        REQUIRE(stage != nullptr);
        FrameState fs;
        flakes::renderer::animation::PoseStageContext ctx;
        ctx.frameDtMs = 16;
        for (int frame = 0; frame < 60; ++frame) {
            fs.boneWorldMatrices.assign(chain.bones.size(), Matrix44f::identity());
            stage->Run(fs, ctx);
        }
        return chain.bones[1].pivot.z - BonePos(chain, fs, 1).z;
    };
    const f32 shared = drop(3u);
    const f32 own = drop(4u);
    INFO("drop: shared " << shared << ", private " << own);
    CHECK(shared < 0.05f);
    CHECK(own > 0.2f);
}
