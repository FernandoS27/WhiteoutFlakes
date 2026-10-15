// ============================================================================
// Post-skeleton pose stages: terrain foot IK (IKJT) and the turret (PATU).
//
// Device-free by construction, and that is the design paying off rather than a
// convenience: a stage reads a `FrameState` and a context of plain values, so
// every one of these cases drives the real solver with no model, no adapter and
// no GPU. The one thing they cannot check is the chunk→stage translation, which
// `CreatePoseStages` does; that has its own case at the bottom using a
// synthetic model.
//
// The contract being pinned throughout: a solver composes a *delta* onto the
// animated pose. Disabling one has to give back exactly what the sampler
// produced, bit for bit — which is also why the render gates stay meaningful
// with solvers off.
// ============================================================================

#include "io/m3/m3_billboard.h"
#include "io/m3/m3_model_adapter.h"
#include "io/m3/m3_pose_solvers.h"
#include "m3_anim_builders.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <whiteout/models/m3/parser.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
using whiteout::flakes::renderer::animation::PoseStageContext;
using whiteout::flakes::renderer::model::FrameState;
using Catch::Approx;

namespace {

Matrix44f At(f32 x, f32 y, f32 z) {
    return Matrix44f::translation({x, y, z});
}

Vector3f PosOf(const FrameState& fs, std::size_t bone) {
    REQUIRE(bone < fs.boneWorldMatrices.size());
    const auto& m = fs.boneWorldMatrices[bone];
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// @brief A *bent* three-bone leg: hip (0,0,30), knee (10,0,15), ankle (0,0,10).
///
/// Bent on purpose, and with slack on purpose. Links of 18.0 and 11.2 give a
/// reach of 29.2 against a root-to-ankle distance of 20, so the goals below are
/// inside the chain's range — a straight, fully-extended chain cannot reach
/// anything further and converges to "as close as the links allow", which reads
/// exactly like a solver that failed to converge. That mistake cost a debugging
/// pass; the fixture now has the margin written down.
FrameState Leg() {
    FrameState fs;
    fs.boneWorldMatrices = {At(0, 0, 30), At(10, 0, 15), At(0, 0, 10)};
    return fs;
}

/// @brief A ground plane at @p z that always reports a hit.
///
/// Read @p z as the terrain's height *relative to the model's base*: the goal
/// keeps the effector's animated height above the model origin, so a plane at
/// 0 asks for nothing and a plane at z lifts every foot by z. That is the
/// shipped semantics — terrain IK applies the terrain's deviation from the
/// unit's own position, not an absolute height.
PoseStageContext FlatGround(f32 z, i32 dtMs = 16) {
    PoseStageContext ctx;
    ctx.frameDtMs = dtMs;
    ctx.queryGround = [z](const Vector3f&, f32, f32, f32& out) {
        out = z;
        return true;
    };
    return ctx;
}

/// A PATU free in both turns, its frame the bone's own: forward +X, side +Y,
/// up +Z.
m3::TurretBehavior FreeTurret() {
    m3::TurretBehavior tb;
    tb.transform = Matrix44f::identity();
    tb.yawLimited = 0;
    tb.pitchLimited = 0;
    tb.yawWeight = 1.0f;
    tb.pitchWeight = 1.0f;
    return tb;
}

/// Row @p r of bone @p bone's world matrix.
Vector3f RowOf(const FrameState& fs, std::size_t bone, i32 r) {
    const auto& m = fs.boneWorldMatrices[bone];
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

bool Same(const FrameState& a, const FrameState& b) {
    if (a.boneWorldMatrices.size() != b.boneWorldMatrices.size())
        return false;
    for (std::size_t i = 0; i < a.boneWorldMatrices.size(); ++i)
        for (i32 r = 0; r < 4; ++r)
            for (i32 c = 0; c < 4; ++c)
                if (a.boneWorldMatrices[i].data[r][c] != b.boneWorldMatrices[i].data[r][c])
                    return false;
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// IKJT
// ---------------------------------------------------------------------------

TEST_CASE("A goal inside tolerance leaves the pose bit-identical", "[m3solver]") {
    // `ComputeGroundGoal` returns false and the whole solve is skipped. Not an
    // optimisation — it is why an actor standing on flat ground at its authored
    // height costs nothing and, more importantly, does not drift.
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 1000.0f, 5.0f);
    FrameState fs = Leg();
    const FrameState before = fs;
    auto ctx = FlatGround(2.0f); // goal = 10 + 2, within the tolerance of 5
    ik.Run(fs, ctx);
    REQUIRE(Same(fs, before));
}

TEST_CASE("Flat ground at the model's base is a no-op", "[m3solver]") {
    // The shipped case: the goal keeps the foot's animated height above the
    // model node, so a plane through the model's origin gives back exactly the
    // effector position and the tolerance skip fires — even with a tolerance
    // far tighter than any shipped chunk.
    M3JtIkStage ik({0, 1, 2}, 1.5f, -4.0f, 0.2f, 0.001f);
    FrameState fs = Leg();
    const FrameState before = fs;
    auto ctx = FlatGround(0.0f);
    ik.Run(fs, ctx);
    REQUIRE(Same(fs, before));
}

TEST_CASE("The chain reaches a ground step below the foot", "[m3solver]") {
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 100000.0f, 0.5f);
    FrameState fs = Leg();
    auto ctx = FlatGround(-5.0f); // the terrain dips 5 under the base: foot 10 -> 5
    ik.Run(fs, ctx);

    // Within tolerance of the goal plane, and bounded iterations got there.
    REQUIRE(PosOf(fs, 2).z == Approx(5.0f).margin(0.5f));
    // The root is the anchor and does not move: a leg plants its foot, it does
    // not drag the hip down.
    REQUIRE(PosOf(fs, 0).z == Approx(30.0f));
}

TEST_CASE("The goal is rate-limited across frames", "[m3solver]") {
    // maxSpeed 10 * 0.03 = 0.3 units per ms; 16 ms => 4.8 units of goal travel.
    // The first frame has no previous goal and snaps, so the limit is measured
    // from the second onward — which is what the cached state is for.
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 10.0f, 0.01f);
    FrameState fs = Leg();

    auto near = FlatGround(-1.0f, 16);
    ik.Run(fs, near); // seeds the goal at 10 - 1 = 9
    const f32 afterFirst = PosOf(fs, 2).z;
    REQUIRE(afterFirst == Approx(9.0f).margin(0.2f));

    // Now the ground drops 100 units in one frame — a cliff edge. The foot may
    // only follow 4.8 of it.
    auto cliff = FlatGround(-101.0f, 16);
    ik.Run(fs, cliff);
    REQUIRE(PosOf(fs, 2).z == Approx(9.0f - 4.8f).margin(0.3f));
}

TEST_CASE("Two probes take the higher surface", "[m3solver]") {
    // The ledge case: one probe under the foot, one at the foot mirrored
    // through its parent — for the fixture, 2 * knee - ankle = (20, 0), at the
    // knee's height. `fmaxf` of the hits, so a foot straddling an edge rests on
    // the higher side instead of dropping into the gap.
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 100000.0f, 0.5f);
    FrameState fs = Leg();
    PoseStageContext ctx;
    ctx.frameDtMs = 16;
    bool sawMirror = false;
    ctx.queryGround = [&](const Vector3f& p, f32, f32, f32& out) {
        if (p.x > 15.0f) {
            sawMirror = true;
            REQUIRE(p.z == Approx(15.0f)); // referenced to the parent, not the foot
        }
        out = (p.x > 15.0f) ? 4.0f : -8.0f; // the mirrored probe is over the high side
        return true;
    };
    ik.Run(fs, ctx);
    REQUIRE(sawMirror);
    // max(-8, 4) + 10 = 14. The heel-side hit (4) is below the knee (15), so
    // the goal stays under the foot rather than sliding toward the midpoint.
    REQUIRE(PosOf(fs, 2).z == Approx(14.0f).margin(0.5f));
    REQUIRE(PosOf(fs, 2).x == Approx(0.0f).margin(0.5f));
}

TEST_CASE("A heel-side surface above the parent slides the goal to the midpoint",
          "[m3solver]") {
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 100000.0f, 0.5f);
    FrameState fs = Leg();
    PoseStageContext ctx;
    ctx.frameDtMs = 16;
    // Under the foot the ground is 4 below the base; on the heel side it is at
    // 16 — above the knee at 15, which is what the hit is compared against —
    // so the goal slides to the knee/ankle midpoint (5, 0), at
    // max(-4, 16) + 10 = 26.
    ctx.queryGround = [](const Vector3f& p, f32, f32, f32& out) {
        out = (p.x > 15.0f) ? 16.0f : -4.0f;
        return true;
    };
    ik.Run(fs, ctx);
    REQUIRE(PosOf(fs, 2).x == Approx(5.0f).margin(0.75f));
    REQUIRE(PosOf(fs, 2).z == Approx(26.0f).margin(0.75f));
}

TEST_CASE("The search window is the chunk's signed offsets", "[m3solver]") {
    // Shipped chunks store raycastDown = -4: the surface may be up to 4 below
    // the probe and 1.5 above it. The query receives that as a positive reach,
    // which is what lets a plane 3 below the foot count as a hit at all.
    M3JtIkStage ik({0, 1, 2}, 1.5f, -4.0f, 100000.0f, 0.5f);
    FrameState fs = Leg();
    PoseStageContext ctx;
    ctx.frameDtMs = 16;
    f32 seenUp = 0.0f, seenDown = 0.0f;
    ctx.queryGround = [&](const Vector3f&, f32 up, f32 down, f32& out) {
        seenUp = up;
        seenDown = down;
        out = -3.0f;
        return true;
    };
    ik.Run(fs, ctx);
    REQUIRE(seenUp == Approx(1.5f));
    REQUIRE(seenDown == Approx(4.0f));
    REQUIRE(PosOf(fs, 2).z == Approx(7.0f).margin(0.5f));
}

TEST_CASE("No ground hit falls back to refZ + searchDown per probe", "[m3solver]") {
    M3JtIkStage ik({0, 1, 2}, 50.0f, -6.0f, 100000.0f, 0.5f);
    FrameState fs = Leg();
    PoseStageContext ctx;
    ctx.frameDtMs = 16;
    ctx.queryGround = [](const Vector3f&, f32, f32, f32&) { return false; };
    ik.Run(fs, ctx);
    // Foot probe: 10 - 6 = 4; mirrored probe, referenced to the knee: 15 - 6 =
    // 9. max = 9, plus the foot's own height: 19. A real solve, not a no-op.
    REQUIRE(PosOf(fs, 2).z == Approx(19.0f).margin(0.5f));
}

TEST_CASE("Without a ground query the stage does nothing at all", "[m3solver]") {
    // The renderer has no terrain of its own; a stage with no host input must
    // leave the pose alone rather than solve against a guessed plane.
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 1000.0f, 0.5f);
    FrameState fs = Leg();
    const FrameState before = fs;
    PoseStageContext ctx;
    ctx.frameDtMs = 16;
    ik.Run(fs, ctx);
    REQUIRE(Same(fs, before));
}

TEST_CASE("A stage that moves a bone moves its descendants too", "[m3solver]") {
    // pose_stage.h's contract: there is no re-composition pass afterwards, so
    // a solver that rotated a parent and left the children behind would tear
    // the model apart and nothing would catch it. A toe hangs off the ankle,
    // outside the chain (EDIT_MODE_SC2_PROFILE_PLAN.md S7.6).
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 100000.0f, 0.5f);
    FrameState fs = Leg();
    fs.boneWorldMatrices.push_back(At(5, 0, 10));
    const std::vector<i32> parents{-1, 0, 1, 2};
    const FrameState before = fs;
    auto ctx = FlatGround(-6.0f); // foot 10 -> 4
    ctx.nodeParents = parents;
    ik.Run(fs, ctx);

    // The middle joint has to have moved: reaching 6 units down cannot happen
    // by rotating the last link alone.
    const Vector3f mid = PosOf(fs, 1), midBefore = PosOf(before, 1);
    const f32 moved = std::fabs(mid.x - midBefore.x) + std::fabs(mid.z - midBefore.z);
    REQUIRE(moved > 1.0f);
    // And the toe went with the ankle, at the same distance from it.
    const Vector3f toe = PosOf(fs, 3), ankle = PosOf(fs, 2);
    REQUIRE(toe.z < 9.0f);
    REQUIRE(std::hypot(toe.x - ankle.x, toe.z - ankle.z) == Approx(5.0f).margin(1e-3f));
}

// ---------------------------------------------------------------------------
// PATU
// ---------------------------------------------------------------------------

TEST_CASE("With no target the turret is exactly the animated pose", "[m3solver]") {
    M3TurretStage t(0, FreeTurret());
    FrameState fs;
    fs.boneWorldMatrices = {Matrix44f::identity()};
    const FrameState before = fs;
    PoseStageContext ctx;
    ctx.frameDtMs = 16;
    t.Run(fs, ctx);
    REQUIRE(Same(fs, before));
}

TEST_CASE("A turret with its pitch held turns about its up and no other", "[m3solver]") {
    // `CTurretSolver` reads the record's rows as forward, side and up
    // (SC2 4.8 0x102A310E0): a pitch held at [0, 0] with no weight — as every
    // shipped yaw-only turret has it — keeps the aim level whatever the
    // target's height, and the yaw takes it round.
    m3::TurretBehavior tb = FreeTurret();
    tb.pitchLimited = 2;
    tb.pitchWeight = 0.0f;
    M3TurretStage t(0, tb);
    FrameState fs;
    fs.boneWorldMatrices = {Matrix44f::identity()};
    PoseStageContext ctx;
    ctx.frameDtMs = 1000;
    ctx.aimTarget = Vector3f{0.0f, 10.0f, 50.0f}; // to the side, well above
    t.Run(fs, ctx);
    const Vector3f forward = RowOf(fs, 0, 0), up = RowOf(fs, 0, 2);
    REQUIRE(up.z == Approx(1.0f).margin(1e-3f));
    REQUIRE(forward.z == Approx(0.0f).margin(2e-3f));
    REQUIRE(forward.y > 0.99f);
}

TEST_CASE("The turret slews rather than snapping, then converges", "[m3solver]") {
    M3TurretStage t(0, FreeTurret(), 1.0f);
    PoseStageContext ctx;
    ctx.frameDtMs = 16;
    ctx.aimTarget = Vector3f{0.0f, 10.0f, 0.0f}; // 90 degrees off the +X forward

    FrameState fs;
    fs.boneWorldMatrices = {Matrix44f::identity()};
    t.Run(fs, ctx); // first frame snaps: nothing to slew from yet
    const f32 first = fs.boneWorldMatrices[0].data[0][1];

    // Re-running with the same demand must not keep rotating — the turret is
    // already there, and a stage that composed onto its own output instead of
    // onto the animation would wind up without bound.
    for (i32 i = 0; i < 20; ++i) {
        fs.boneWorldMatrices = {Matrix44f::identity()};
        t.Run(fs, ctx);
    }
    REQUIRE(fs.boneWorldMatrices[0].data[0][1] == Approx(first).margin(1e-3f));
}

TEST_CASE("Clearing the target releases the turret back to its animation",
          "[m3solver]") {
    M3TurretStage t(0, FreeTurret(), 1.0f);
    FrameState fs;
    fs.boneWorldMatrices = {Matrix44f::identity()};

    PoseStageContext aiming;
    aiming.frameDtMs = 16;
    aiming.aimTarget = Vector3f{0.0f, 10.0f, 0.0f};
    t.Run(fs, aiming);
    REQUIRE(fs.boneWorldMatrices[0].data[0][1] > 0.5f);

    // Target gone: the demand is zero, i.e. the animated rotation, and the
    // turret walks back to it over several frames rather than snapping.
    PoseStageContext idle;
    idle.frameDtMs = 100;
    for (i32 i = 0; i < 60; ++i) {
        fs.boneWorldMatrices = {Matrix44f::identity()};
        t.Run(fs, idle);
    }
    REQUIRE(fs.boneWorldMatrices[0].data[0][1] == Approx(0.0f).margin(1e-3f));
    REQUIRE(fs.boneWorldMatrices[0].data[0][0] == Approx(1.0f).margin(1e-3f));
}

TEST_CASE("Yaw limits clip the aim", "[m3solver]") {
    // ±0.2 rad, against a target 90 degrees away: the aim lands a thousandth
    // of a radian past the limit, where the binary's plane sits.
    m3::TurretBehavior tb = FreeTurret();
    tb.yawLimited = 2;
    tb.yawMin = -0.2f;
    tb.yawMax = 0.2f;
    M3TurretStage t(0, tb);
    FrameState fs;
    fs.boneWorldMatrices = {Matrix44f::identity()};
    PoseStageContext ctx;
    ctx.frameDtMs = 1000;
    ctx.aimTarget = Vector3f{0.0f, 10.0f, 0.0f};
    t.Run(fs, ctx);
    REQUIRE(fs.boneWorldMatrices[0].data[0][1] == Approx(std::sin(0.201f)).margin(1e-3f));
}

TEST_CASE("Pitch stays within its limits", "[m3solver]") {
    // S7's gate: a target far above and far below, against pitch [-0.2, 0.3].
    m3::TurretBehavior tb = FreeTurret();
    tb.pitchLimited = 2;
    tb.pitchMin = -0.2f;
    tb.pitchMax = 0.3f;
    for (const f32 height : {80.0f, -80.0f}) {
        M3TurretStage t(0, tb);
        FrameState fs;
        fs.boneWorldMatrices = {Matrix44f::identity()};
        PoseStageContext ctx;
        ctx.frameDtMs = 1000;
        ctx.aimTarget = Vector3f{10.0f, 0.0f, height};
        t.Run(fs, ctx);
        const f32 pitch = std::asin(std::clamp(RowOf(fs, 0, 0).z, -1.0f, 1.0f));
        INFO("target height " << height << ", pitch " << pitch);
        REQUIRE(pitch <= 0.3f + 0.002f);
        REQUIRE(pitch >= -0.2f - 0.002f);
        REQUIRE(std::fabs(pitch) > 0.19f); // it did pitch, to the limit
    }
}

TEST_CASE("A limited turn held at zero, with no weight, does not turn", "[m3solver]") {
    // One bone of a two-bone turret: yaw is its partner's. Shipped records say
    // so with yawLimited 2, yawMin == yawMax == 0 and a weight of 0 — and the
    // binary has no rule that reads that pair as unset.
    m3::TurretBehavior tb = FreeTurret();
    tb.yawLimited = 2;
    tb.yawWeight = 0.0f;
    M3TurretStage t(0, tb);
    FrameState fs;
    fs.boneWorldMatrices = {Matrix44f::identity()};
    PoseStageContext ctx;
    ctx.frameDtMs = 1000;
    ctx.aimTarget = Vector3f{10.0f, 10.0f, 10.0f};
    t.Run(fs, ctx);
    const Vector3f forward = RowOf(fs, 0, 0);
    REQUIRE(forward.y == Approx(0.0f).margin(1e-3f)); // no yaw
    REQUIRE(forward.z > 0.5f);                        // the pitch is taken
}

TEST_CASE("A turret's children follow it", "[m3solver]") {
    // S7's gate: a barrel five units down the turret's forward ends up five
    // units toward the target.
    M3TurretStage t(0, FreeTurret());
    FrameState fs;
    fs.boneWorldMatrices = {At(1, 2, 3), At(6, 2, 3)};
    const std::vector<i32> parents{-1, 0};
    PoseStageContext ctx;
    ctx.frameDtMs = 1000;
    ctx.nodeParents = parents;
    ctx.aimTarget = Vector3f{1.0f, 50.0f, 3.0f};
    t.Run(fs, ctx);
    const Vector3f barrel = PosOf(fs, 1);
    REQUIRE(barrel.x == Approx(1.0f).margin(1e-3f));
    REQUIRE(barrel.y == Approx(7.0f).margin(1e-3f));
    REQUIRE(barrel.z == Approx(3.0f).margin(1e-3f));
}

TEST_CASE("A billboard under a turret faces the camera after it turns", "[m3solver]") {
    // S7's gate: StarCraft II faces its billboards after the solvers. Carried
    // with the turret, the sprite turned away; faced again, it is what facing
    // it from the turret's new pose gives.
    M3TurretStage t(0, FreeTurret());
    m3::BillboardBehavior bb;
    bb.boneIndex = 1;
    bb.billboardType = 6;
    bb.cameraLookAt = 1;
    bb.up = Quaternion{0, 0, 0, 1};
    bb.forward = Quaternion{0, 0, 0, 1};
    M3BillboardStage faced({{1, 0, bb}});

    FrameState fs;
    fs.boneWorldMatrices = {Matrix44f::identity(), At(5, 0, 0)};
    const std::vector<i32> parents{-1, 0};
    PoseStageContext ctx;
    ctx.frameDtMs = 1000;
    ctx.nodeParents = parents;
    ctx.aimTarget = Vector3f{0.0f, 50.0f, 0.0f};
    ctx.cameraPos = Vector3f{0.0f, -40.0f, 10.0f};
    ctx.view = Matrix44f::look_at_lh_sgcompat(ctx.cameraPos, Vector3f{0, 0, 0}, Vector3f{0, 0, 1});
    t.Run(fs, ctx);
    const FrameState carried = fs;
    faced.Run(fs, ctx);

    FrameState expected = carried;
    const Matrix44f local = carried.boneWorldMatrices[1] * Matrix44f::inverse(carried.boneWorldMatrices[0]);
    const Vector3f scale{Vector3f{local.data[0][0], local.data[0][1], local.data[0][2]}.length(),
                         Vector3f{local.data[1][0], local.data[1][1], local.data[1][2]}.length(),
                         Vector3f{local.data[2][0], local.data[2][1], local.data[2][2]}.length()};
    REQUIRE(M3ApplyBillboard(bb, M3BuildCameraFrame(ctx.world, ctx.view, ctx.cameraPos), nullptr, scale,
                             &carried.boneWorldMatrices[0], expected.boneWorldMatrices[1]));
    REQUIRE(Same(fs, expected));
    REQUIRE_FALSE(Same(fs, carried));
}

TEST_CASE("The easing curve is a smoothstep on [0,1]", "[m3solver]") {
    REQUIRE(M3TurretEase(0.0f) == Approx(0.0f));
    REQUIRE(M3TurretEase(1.0f) == Approx(1.0f));
    REQUIRE(M3TurretEase(0.5f) == Approx(0.5f));
    REQUIRE(M3TurretEase(-1.0f) == Approx(0.0f)); // clamped, not extrapolated
    REQUIRE(M3TurretEase(2.0f) == Approx(1.0f));
}

// ---------------------------------------------------------------------------
// chunk -> stage
// ---------------------------------------------------------------------------

TEST_CASE("A model with no solver chunks appends no stages", "[m3solver]") {
    // The common case by a wide margin, and the reason `CreatePoseStages`
    // defaults to a no-op rather than being pure.
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    M3ModelAdapter a(mb.Build());
    renderer::animation::PoseStageList stages;
    a.CreatePoseStages(stages);
    REQUIRE(stages.empty());
}

TEST_CASE("An IKJT chunk becomes one stage over the parent walk", "[m3solver]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("hip", -1);
    mb.StaticBone("knee", 0);
    mb.StaticBone("ankle", 1);
    mb.StaticBone("unrelated", -1);
    m3::Model model = mb.Build();

    m3::IKJoint jt;
    jt.boneIndex1 = 0; // root
    jt.boneIndex2 = 2; // effector
    jt.raycastUp = 10.0f;
    jt.raycastDown = -10.0f;
    jt.maxSpeed = 100.0f;
    jt.goalThreshold = 0.5f;
    model.ikJoints.push_back(jt);

    M3ModelAdapter a(std::move(model));
    renderer::animation::PoseStageList stages;
    a.CreatePoseStages(stages);
    REQUIRE(stages.size() == 1);

    // And it actually solves the chain the walk found: driving it moves the
    // ankle, which only happens if the chain is {hip, knee, ankle}.
    FrameState fs;
    fs.boneWorldMatrices = {At(0, 0, 30), At(10, 0, 15), At(0, 0, 10), At(0, 0, 0)};
    auto ctx = FlatGround(-5.0f); // foot 10 -> 5
    stages[0]->Run(fs, ctx);
    REQUIRE(PosOf(fs, 2).z == Approx(5.0f).margin(0.6f));
    // The bone outside the chain is untouched.
    REQUIRE(PosOf(fs, 3).z == Approx(0.0f));
}

TEST_CASE("An IKJT whose ends are not related is skipped", "[m3solver]") {
    // A damaged or unexpected chunk costs a missing solver, not a hang: the
    // parent walk is bounded by the bone count and the result is only accepted
    // if it actually reached the named root.
    m3fix::ModelBuilder mb;
    mb.StaticBone("a", -1);
    mb.StaticBone("b", -1);
    m3::Model model = mb.Build();
    m3::IKJoint jt;
    jt.boneIndex1 = 0;
    jt.boneIndex2 = 1; // b is a root, not a descendant of a
    model.ikJoints.push_back(jt);

    M3ModelAdapter a(std::move(model));
    renderer::animation::PoseStageList stages;
    a.CreatePoseStages(stages);
    REQUIRE(stages.empty());
}

TEST_CASE("Stage order is IK first, then turrets", "[m3solver]") {
    // The runner never sorts, so the creator's order IS the contract. IK moves
    // the mount a turret is bolted to, so it has to run first.
    m3fix::ModelBuilder mb;
    mb.StaticBone("hip", -1);
    mb.StaticBone("knee", 0);
    mb.StaticBone("turret", 0);
    m3::Model model = mb.Build();

    m3::IKJoint jt;
    jt.boneIndex1 = 0;
    jt.boneIndex2 = 1;
    jt.raycastUp = 50.0f;
    jt.raycastDown = -50.0f;
    jt.goalThreshold = 0.5f;
    jt.maxSpeed = 100.0f;
    model.ikJoints.push_back(jt);

    m3::TurretBehavior tb = FreeTurret();
    tb.boneIndex = 2;
    model.turretBehaviors.push_back(tb);

    M3ModelAdapter a(std::move(model));
    renderer::animation::PoseStageList stages;
    a.CreatePoseStages(stages);
    REQUIRE(stages.size() == 2);

    // Identify them by behaviour rather than by type: the first responds to a
    // ground query, the second to an aim target.
    // A two-bone chain that is neither collinear with its goal nor fully
    // extended, so the solver has something to do.
    FrameState fs;
    fs.boneWorldMatrices = {At(0, 0, 30), At(10, 0, 20), Matrix44f::identity()};
    auto ground = FlatGround(-3.0f); // knee 20 -> 17
    const FrameState before = fs;
    stages[0]->Run(fs, ground);
    REQUIRE_FALSE(Same(fs, before));

    FrameState fs2;
    fs2.boneWorldMatrices = {At(0, 0, 30), At(10, 0, 20), Matrix44f::identity()};
    PoseStageContext aim;
    aim.frameDtMs = 1000;
    aim.aimTarget = Vector3f{0.0f, 10.0f, 0.0f};
    const FrameState before2 = fs2;
    stages[1]->Run(fs2, aim);
    REQUIRE_FALSE(Same(fs2, before2));
}

// ---------------------------------------------------------------------------
// corpus
// ---------------------------------------------------------------------------

TEST_CASE("Solver chunks across the corpus build stages without incident",
          "[m3solver][corpus]") {
    // Two jobs. The obvious one is that `CreatePoseStages` survives real chunk
    // data — a malformed parent link or an out-of-range bone index has to cost
    // a skipped solver, never a hang or a crash.
    //
    // The other is to keep the *scale* of solver content honest. It is far
    // smaller than the plan assumed: almost nothing in the corpus carries IKJT
    // or PATU at all, so a green G5 solver arm says very little on its own, and
    // the unit cases above are what actually covers these two stages. Anyone
    // reading a passing gate should know that.
    namespace fs = std::filesystem;
    const fs::path root = [] {
        if (const char* v = std::getenv("WDX_TEST_SC2_CORPUS"); v && *v)
            return fs::path(v);
        return fs::path("C:/Projects/WhiteoutLib/Corpus");
    }();

    std::size_t scanned = 0, withIk = 0, withTurret = 0, stagesBuilt = 0;
    std::vector<std::string> ikExamples, turretExamples;

    for (const char* c : {"Sc2M3", "Sc2BetaM3", "StarM3", "HotSM3"}) {
        const fs::path dir = root / c;
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
            continue;
        std::size_t taken = 0;
        for (fs::recursive_directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
            if (ec || taken >= 600)
                break;
            if (!it->is_regular_file(ec) || it->path().extension() != ".m3")
                continue;
            std::ifstream f(it->path(), std::ios::binary);
            if (!f)
                continue;
            std::vector<u8> bytes((std::istreambuf_iterator<char>(f)),
                                  std::istreambuf_iterator<char>());
            m3::Model model;
            try {
                m3::Parser p;
                model = p.parse(bytes);
            } catch (...) {
                continue;
            }
            ++taken;
            ++scanned;
            const bool ik = !model.ikJoints.empty();
            const bool tu = !model.turretBehaviors.empty();
            if (!ik && !tu)
                continue;
            if (ik && ikExamples.size() < 5)
                ikExamples.push_back(it->path().filename().string());
            if (tu && turretExamples.size() < 5)
                turretExamples.push_back(it->path().filename().string());
            withIk += ik ? 1 : 0;
            withTurret += tu ? 1 : 0;

            M3ModelAdapter a(std::move(model));
            renderer::animation::PoseStageList stages;
            a.CreatePoseStages(stages); // must not hang, throw or crash
            stagesBuilt += stages.size();
        }
    }

    if (scanned == 0) {
        WARN("no `.m3` corpus under " << root.string() << " — skipping");
        return;
    }
    for (const auto& n : ikExamples)
        WARN("IKJT model: " << n);
    for (const auto& n : turretExamples)
        WARN("PATU model: " << n);
    INFO("scanned " << scanned << ", IKJT " << withIk << ", PATU " << withTurret << ", stages "
                    << stagesBuilt);
    REQUIRE(scanned > 0);
}

TEST_CASE("The Colossus's feet plant on a raised test ground", "[m3solver][corpus]") {
    // S7's gate, on the model that ships IKJT: a ground 1.5 units above its
    // base lifts every foot by that much, and what hangs off a foot comes
    // with it. The first frame snaps; the rate limit starts from there.
    namespace fs = std::filesystem;
    const fs::path root = [] {
        if (const char* v = std::getenv("WDX_TEST_SC2_CORPUS"); v && *v)
            return fs::path(v);
        return fs::path("C:/Projects/WhiteoutLib/Corpus");
    }();
    const fs::path path = root / "Sc2BetaM3" / "Colossus.m3";
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        WARN("no " << path.string() << " — skipping");
        return;
    }
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto adapter =
        M3ModelAdapter::Load(ContentRef::FromPath(path.string()), std::span<const u8>(bytes.data(), bytes.size()));
    REQUIRE(adapter);
    const m3::Model& model = adapter->SourceModel();
    REQUIRE_FALSE(model.ikJoints.empty());
    std::vector<i32> parents;
    for (const m3::Bone& bone : model.bones)
        parents.push_back(bone.parentIndex == 0xFFFFu ? -1 : static_cast<i32>(bone.parentIndex));

    renderer::animation::PoseStageList stages;
    adapter->CreatePoseStages(stages);
    FrameState pose = adapter->Evaluate(PoseRequest{});
    const FrameState before = pose;
    constexpr f32 kRaise = 1.5f;
    auto ground = FlatGround(kRaise);
    ground.nodeParents = parents;
    for (std::size_t k = 0; k < model.ikJoints.size(); ++k)
        stages[k]->Run(pose, ground);

    for (const m3::IKJoint& jt : model.ikJoints) {
        const std::size_t foot = jt.boneIndex2;
        INFO("foot " << model.bones[foot].name);
        REQUIRE(PosOf(pose, foot).z == Approx(PosOf(before, foot).z + kRaise).margin(jt.goalThreshold + 0.05f));
        // A bone under the foot keeps its place relative to it.
        for (std::size_t b = 0; b < model.bones.size(); ++b)
            if (parents[b] == static_cast<i32>(foot)) {
                const Vector3f was = PosOf(before, b) - PosOf(before, foot);
                const Vector3f now = PosOf(pose, b) - PosOf(pose, foot);
                REQUIRE(now.length() == Approx(was.length()).margin(1e-3f));
            }
    }
}

TEST_CASE("Neither current stage claims a bone", "[m3solver]") {
    // The physics seam, asserted from the other direction. `BoneClaim` /
    // `IPoseStage::Claims` exist so a future ragdoll has a writer for
    // `PoseRequest::overrides` that is not the host — but IK and the turret
    // compose a delta onto the animation rather than replacing it, and
    // StarCraft II marks IK chains with a bit that explicitly does NOT suppress
    // sampling (SC2_ANIM_RE §4c). A stage that started claiming bones here
    // would make the sampler skip them, and the model would freeze in the parts
    // the solver touches.
    M3JtIkStage ik({0, 1, 2}, 50.0f, -50.0f, 1000.0f, 0.5f);
    FrameState fs = Leg();
    auto ctx = FlatGround(-5.0f);
    ik.Run(fs, ctx);
    REQUIRE(ik.Claims().empty());

    M3TurretStage t(0, FreeTurret(), 1.0f);
    PoseStageContext aim;
    aim.frameDtMs = 16;
    aim.aimTarget = Vector3f{0.0f, 10.0f, 0.0f};
    t.Run(fs, aim);
    REQUIRE(t.Claims().empty());
}

