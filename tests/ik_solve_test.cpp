// ============================================================================
// The IK solves (EDIT_MODE_AUTO_IK_DESIGN.md §5; EDIT_MODE_AUTO_IK_PLAN.md A1).
//
// What Auto IK owes the user, in the order a drag meets it: the knee turns
// about its own hinge; it never flips as the target crosses the thigh's line;
// it eases into full reach instead of snapping; the End keeps its rotation; a
// Bend joint's limits hold; a drag taken back gives the press back; a
// three-joint leg keeps its Hock; a chain of any length reaches without
// twisting a bone; and a swivel keeps the End where it is. No length changes,
// anywhere. The round trip through real keys and `PoseNodes` is anim_key_test's.
//
// Device-free, WEM-free: nothing here but vectors.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/rigging/ik.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

// The solves moved to WhiteoutLib (EDIT_MODE_TPOSE_PLAN.md T0); every case
// below is untouched.
namespace edit = whiteout::models::wem;

namespace {

f32 Gap(const Vector3f& a, const Vector3f& b) {
    return (a - b).length();
}

} // namespace

// ---------------------------------------------------------------------------
// Auto IK (EDIT_MODE_AUTO_IK_PLAN.md A1)
// ---------------------------------------------------------------------------

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDeg = 180.0f / kPi;

Quaternion Conj(const Quaternion& q) {
    return Quaternion{-q.x, -q.y, -q.z, q.w};
}

/// How far apart two rotations are, in degrees, either sign. Read off the turn
/// between them with an arctangent: an arccosine of their dot is blind to the
/// last few hundredths of a degree in floats.
f32 AngleDeg(const Quaternion& a, const Quaternion& b) {
    const Quaternion d = Conj(a) * b;
    const f32 sine = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return 2.0f * std::atan2(sine, std::abs(d.w)) * kDeg;
}

/// The same rotation within @p eps per component, either sign.
bool Close(const Quaternion& a, const Quaternion& b, f32 eps) {
    const f32 sign = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f ? -1.0f : 1.0f;
    return std::abs(a.x - sign * b.x) <= eps && std::abs(a.y - sign * b.y) <= eps &&
           std::abs(a.z - sign * b.z) <= eps && std::abs(a.w - sign * b.w) <= eps;
}

/// @p q's turn about @p axis, in degrees: its twist.
f32 TwistDeg(const Quaternion& q, const Vector3f& axis) {
    const Vector3f unit = axis.normalized();
    f32 along = q.x * unit.x + q.y * unit.y + q.z * unit.z;
    f32 w = q.w;
    if (w < 0.0f) {
        along = -along;
        w = -w;
    }
    return 2.0f * std::atan2(along, w) * kDeg;
}

/// The angle between two segments, in degrees: 0 when they run on straight.
f32 BendBetween(const Vector3f& a, const Vector3f& b) {
    return std::acos(std::clamp(a.normalized().dot(b.normalized()), -1.0f, 1.0f)) * kDeg;
}

/// A limb's solve applied the way the keys apply it: the Upper about its pivot,
/// then the Lower about where that left it, then the End.
struct Landed {
    Vector3f lower{0, 0, 0};
    Vector3f hock{0, 0, 0};
    Vector3f end{0, 0, 0};
    Quaternion endWorld{0, 0, 0, 1};
};

Landed Apply(const edit::LimbPress& press, const edit::LimbSolve& solve) {
    Landed out;
    out.lower = press.upper + edit::Rotate(solve.upperDelta, press.lower - press.upper);
    const Quaternion limb = solve.lowerDelta * solve.upperDelta;
    if (press.hock.has_value())
        out.hock = out.lower + edit::Rotate(limb, *press.hock - press.lower);
    out.end = out.lower + edit::Rotate(limb, press.end - press.lower);
    out.endWorld = solve.endDelta * limb * press.endWorld;
    return out;
}

/// A 20 + 20 leg standing up +Z, its knee bent forward (+X) by about 23°: the
/// replica D§1.3 measured the old solve's flip and snap on.
edit::LimbPress Leg() {
    edit::LimbPress press;
    const f32 drop = std::sqrt(400.0f - 16.0f);
    press.upper = Vector3f{0, 0, 40};
    press.lower = Vector3f{4, 0, 40 - drop};
    press.end = Vector3f{0, 0, 40 - 2 * drop};
    press.endWorld = Quaternion::from_axis_angle(Vector3f{0.2f, 1, 0.3f}.normalized(), 0.7f);
    return press;
}

edit::LimbSetup SetupOf(const edit::LimbPress& press) {
    edit::LimbSetup setup;
    setup.hinge = edit::FallbackHinge(press, press, Vector3f{1, 0, 0}, true);
    return setup;
}

/// Targets on a grid through a box around the limb: near, far, past reach, on
/// every side.
std::vector<Vector3f> Targets(const Vector3f& centre, f32 half, i32 steps) {
    std::vector<Vector3f> out;
    const f32 s = 2.0f * half / static_cast<f32>(steps - 1);
    for (i32 i = 0; i < steps; ++i)
        for (i32 j = 0; j < steps; ++j)
            for (i32 k = 0; k < steps; ++k)
                out.push_back(centre + Vector3f{-half + s * i, -half + s * j, -half + s * k});
    return out;
}

} // namespace

TEST_CASE("Auto IK's knee turns about its hinge, and only that", "[ik][auto-ik]") {
    const edit::LimbPress press = Leg();
    // The press's own plane, and a hinge a Bend joint could name that is not
    // square to it: the Lower turns about whichever it is given.
    const Vector3f plane = SetupOf(press).hinge;
    const Vector3f tilted =
        edit::Rotate(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.35f), plane).normalized();
    for (const Vector3f& hinge : {plane, tilted}) {
        edit::LimbSetup setup;
        setup.hinge = hinge;
        i32 turned = 0;
        // 7³ = 343 targets: more than the plan's 256, and in every octant.
        for (const Vector3f& target : Targets(Vector3f{0, 0, 20}, 30.0f, 7)) {
            edit::IkGoal goal;
            goal.position = target;
            goal.orientation = press.endWorld;
            const edit::LimbSolve solve = edit::SolveLimb(press, setup, goal);
            REQUIRE(solve.ok);
            // No bone changes length.
            const Landed landed = Apply(press, solve);
            CHECK(std::abs(Gap(landed.lower, press.upper) - Gap(press.lower, press.upper)) < 1e-4f);
            CHECK(std::abs(Gap(landed.end, landed.lower) - Gap(press.end, press.lower)) < 1e-4f);
            // The knee's own turn, in the frame the thigh's turn left it: about
            // the hinge the press gave, to a tenth of a degree.
            const Quaternion local = Conj(solve.upperDelta) * solve.lowerDelta * solve.upperDelta;
            const f32 angle = AngleDeg(local, Quaternion::identity());
            if (angle < 0.05f)
                continue;
            ++turned;
            CHECK(std::abs(std::abs(TwistDeg(local, hinge)) - angle) < 0.1f);
        }
        CHECK(turned > 200);
    }
}

TEST_CASE("Auto IK's knee does not flip as the target crosses the thigh's line", "[ik][auto-ik]") {
    // D§1.3: the old solve's knee jumped 27 units here, because it took its
    // pole from the knee's offset to the line to the target, and that offset
    // changes sign as the target crosses the thigh. The hinge is taken once, at
    // the press, so nothing here has a sign to change.
    const edit::LimbPress press = Leg();
    const edit::LimbSetup setup = SetupOf(press);
    const Vector3f thigh = (press.lower - press.upper).normalized();
    const Vector3f onLine = press.upper + thigh * 16.0f;
    const Vector3f inPlane = ::whiteout::cross(thigh, setup.hinge).normalized();
    for (const Vector3f& across : {inPlane, setup.hinge}) {
        constexpr i32 kSteps = 200;
        const f32 step = 16.0f / kSteps;
        Vector3f previous{0, 0, 0};
        f32 worst = 0.0f;
        for (i32 i = 0; i <= kSteps; ++i) {
            edit::IkGoal goal;
            goal.position = onLine + across * (-8.0f + step * static_cast<f32>(i));
            goal.orientation = press.endWorld;
            const edit::LimbSolve solve = edit::SolveLimb(press, setup, goal);
            REQUIRE(solve.ok);
            CHECK(Gap(solve.end, goal.position) < 1e-3f);
            if (i > 0)
                worst = std::max(worst, Gap(solve.lower, previous));
            previous = solve.lower;
        }
        CHECK(worst <= 2.0f * step);
    }
}

TEST_CASE("Auto IK eases into full reach and never snaps or stretches", "[ik][auto-ik]") {
    // D§1.3's snap: the old solve took the knee from 17° to 1.6° over the last
    // half unit of reach. Soft reach eases toward full extension and never gets
    // there; past it the limb points at the target and stops short.
    const edit::LimbPress press = Leg();
    const edit::LimbSetup setup = SetupOf(press);
    const f32 a = Gap(press.lower, press.upper);
    const f32 b = Gap(press.end, press.lower);
    const f32 length = a + b;
    const Vector3f aim = (press.end - press.upper).normalized();
    constexpr i32 kSteps = 200;
    f32 previousBend = 180.0f;
    f32 worstStep = 0.0f;
    for (i32 i = 0; i <= kSteps; ++i) {
        const f32 dist = length * (0.5f + static_cast<f32>(i) / kSteps);
        edit::IkGoal goal;
        goal.position = press.upper + aim * dist;
        goal.orientation = press.endWorld;
        const edit::LimbSolve solve = edit::SolveLimb(press, setup, goal);
        REQUIRE(solve.ok);
        const f32 bend = BendBetween(solve.lower - press.upper, solve.end - solve.lower);
        // Monotonic: further out never bends the knee more.
        CHECK(bend <= previousBend + 1e-3f);
        if (i > 0)
            worstStep = std::max(worstStep, previousBend - bend);
        previousBend = bend;
        // Never a length changed, never past the limb's length, and pointing
        // at the target all the way out.
        CHECK(std::abs(Gap(solve.lower, press.upper) - a) < 1e-5f * length);
        CHECK(std::abs(Gap(solve.end, solve.lower) - b) < 1e-5f * length);
        CHECK(Gap(solve.end, press.upper) <= length);
        CHECK(Gap((solve.end - press.upper).normalized(), aim) < 1e-4f);
    }
    // A step of a two-hundredth of the sweep takes the knee through a few
    // degrees at most; a hard reach takes it through its last ~11° at once.
    CHECK(worstStep < 4.0f);
    // A target exactly the limb's length out leaves the knee visibly bent.
    edit::IkGoal full;
    full.position = press.upper + aim * length;
    full.orientation = press.endWorld;
    const edit::LimbSolve atFull = edit::SolveLimb(press, setup, full);
    CHECK(BendBetween(atFull.lower - press.upper, atFull.end - atFull.lower) > 1.0f);
    CHECK_FALSE(atFull.reached);
}

TEST_CASE("Auto IK holds the End's world rotation", "[ik][auto-ik]") {
    const edit::LimbPress press = Leg();
    const edit::LimbSetup setup = SetupOf(press);
    const Quaternion wanted = Quaternion::from_axis_angle(Vector3f{1, 2, 3}.normalized(), 1.3f);
    for (const Vector3f& target : Targets(Vector3f{0, 0, 15}, 15.0f, 4)) {
        edit::IkGoal goal;
        goal.position = target;
        goal.orientation = wanted;
        const edit::LimbSolve solve = edit::SolveLimb(press, setup, goal);
        REQUIRE(solve.ok);
        CHECK(AngleDeg(Apply(press, solve).endWorld, wanted) < 0.05f);
        // Not held: the End rides the shin, and its own turn is none.
        goal.holdOrientation = false;
        const edit::LimbSolve free = edit::SolveLimb(press, setup, goal);
        CHECK(AngleDeg(free.endDelta, Quaternion::identity()) < 1e-3f);
    }
}

TEST_CASE("Auto IK keeps a Bend joint's limits, and stops at them", "[ik][auto-ik]") {
    // The knee is bent about 23° at the press; its joint allows [0°, 150°]. A
    // target behind the knee, right at the hip, would fold it past 150°: it
    // stops there, short, pointing at the target.
    const edit::LimbPress press = Leg();
    edit::LimbSetup setup = SetupOf(press);
    setup.bendDeg = BendBetween(press.lower - press.upper, press.end - press.lower);
    setup.bendLimitsDeg = std::pair{0.0f, 150.0f};
    for (const Vector3f& target : Targets(Vector3f{0, 0, 30}, 25.0f, 6)) {
        edit::IkGoal goal;
        goal.position = target;
        goal.orientation = press.endWorld;
        const edit::LimbSolve solve = edit::SolveLimb(press, setup, goal);
        REQUIRE(solve.ok);
        const Quaternion local = Conj(solve.upperDelta) * solve.lowerDelta * solve.upperDelta;
        const f32 bend = setup.bendDeg + TwistDeg(local, setup.hinge);
        CHECK(bend >= -0.01f);
        CHECK(bend <= 150.01f);
    }
    edit::IkGoal behind;
    behind.position = press.upper + (press.lower - press.upper).normalized() * 1.0f;
    behind.orientation = press.endWorld;
    const edit::LimbSolve solve = edit::SolveLimb(press, setup, behind);
    REQUIRE(solve.ok);
    CHECK_FALSE(solve.reached);
    const Quaternion local = Conj(solve.upperDelta) * solve.lowerDelta * solve.upperDelta;
    CHECK(std::abs(setup.bendDeg + TwistDeg(local, setup.hinge) - 150.0f) < 0.01f);
    CHECK(Gap((solve.end - press.upper).normalized(),
              (behind.position - press.upper).normalized()) < 1e-3f);

    // A clip that already bends the knee past a limit keeps its bend: the
    // limits only stop the drag taking it further out.
    edit::LimbSetup past = setup;
    past.bendLimitsDeg = std::pair{40.0f, 90.0f};
    edit::IkGoal still;
    still.position = press.end;
    still.orientation = press.endWorld;
    const edit::LimbSolve kept = edit::SolveLimb(press, past, still);
    REQUIRE(kept.ok);
    CHECK(AngleDeg(kept.lowerDelta, Quaternion::identity()) < 1e-3f);
}

TEST_CASE("Auto IK dragged back to the press gives back the press", "[ik][auto-ik]") {
    // Every frame solves from the press, so a drag out and back again returns
    // keys equal to the press: here straight, nearly straight (inside the soft
    // zone) and well bent.
    for (const f32 knee : {0.0f, 0.4f, 4.0f, 9.0f}) {
        CAPTURE(knee);
        edit::LimbPress press;
        const f32 drop = std::sqrt(400.0f - knee * knee);
        press.upper = Vector3f{0, 0, 40};
        press.lower = Vector3f{knee, 0, 40 - drop};
        press.end = Vector3f{0, 0, 40 - 2 * drop};
        press.endWorld = Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.3f);
        edit::LimbPress rest = press;
        rest.lower = Vector3f{4, 0, 20.4f};
        const edit::LimbSetup setup{edit::FallbackHinge(press, rest, Vector3f{1, 0, 0}, true)};
        for (const Vector3f& away : {Vector3f{10, 5, 10}, Vector3f{-3, 0, 20}, Vector3f{0, 0, -30}}) {
            edit::IkGoal goal;
            goal.position = press.end + away;
            goal.orientation = press.endWorld;
            REQUIRE(edit::SolveLimb(press, setup, goal).ok);
        }
        edit::IkGoal back;
        back.position = press.end;
        back.orientation = press.endWorld;
        const edit::LimbSolve solve = edit::SolveLimb(press, setup, back);
        REQUIRE(solve.ok);
        CHECK(Close(solve.upperDelta, Quaternion::identity(), 1e-5f));
        CHECK(Close(solve.lowerDelta, Quaternion::identity(), 1e-5f));
        CHECK(Close(solve.endDelta, Quaternion::identity(), 1e-5f));
    }
}

TEST_CASE("Auto IK's three-joint leg keeps its Hock and lands the foot", "[ik][auto-ik]") {
    // A tauren's or a wolf's hind leg: hip, knee, hock, foot (D§1.6). The Hock
    // keeps its press bend, so the knee to the foot is one rigid segment and
    // the two-joint solve places it whole.
    edit::LimbPress press;
    press.upper = Vector3f{0, 0, 30};
    press.lower = Vector3f{4, 0, 20};
    press.hock = Vector3f{-3, 0, 10};
    press.end = Vector3f{0, 0, 0};
    const edit::LimbSetup setup = SetupOf(press);
    const f32 hockBend = BendBetween(*press.hock - press.lower, press.end - *press.hock);
    for (const Vector3f& target : Targets(Vector3f{0, 0, 8}, 6.0f, 4)) {
        edit::IkGoal goal;
        goal.position = target;
        goal.orientation = press.endWorld;
        const edit::LimbSolve solve = edit::SolveLimb(press, setup, goal);
        REQUIRE(solve.ok);
        REQUIRE(solve.hock.has_value());
        const Landed landed = Apply(press, solve);
        CHECK(Gap(landed.end, target) < 0.01f);
        CHECK(Gap(landed.hock, *solve.hock) < 1e-3f);
        CHECK(std::abs(BendBetween(landed.hock - landed.lower, landed.end - landed.hock) -
                       hockBend) < 0.01f);
        CHECK(std::abs(Gap(landed.lower, press.upper) - Gap(press.lower, press.upper)) < 1e-4f);
        CHECK(std::abs(Gap(landed.hock, landed.lower) - Gap(*press.hock, press.lower)) < 1e-4f);
        CHECK(std::abs(Gap(landed.end, landed.hock) - Gap(press.end, *press.hock)) < 1e-4f);
    }
}

TEST_CASE("Auto IK's chain of any length reaches without twisting a bone", "[ik][auto-ik]") {
    // A five-joint tail, curling. FABRIK from the press, then one shortest-arc
    // turn per joint: each joint's own turn is square to its segment, so none
    // twists about itself.
    const std::vector<Vector3f> press = {Vector3f{0, 0, 10}, Vector3f{-3, 0, 9},
                                         Vector3f{-6, 1, 7}, Vector3f{-8, 2, 4},
                                         Vector3f{-9, 2, 1}, Vector3f{-9, 1, -2}};
    f32 total = 0.0f;
    for (usize i = 0; i + 1 < press.size(); ++i)
        total += Gap(press[i + 1], press[i]);
    const Quaternion tipWorld = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.4f);
    for (const Vector3f& target : {Vector3f{-4, 5, 2}, Vector3f{3, -3, 4}, Vector3f{-12, 0, 8},
                                   Vector3f{-2, 1, -1}}) {
        edit::IkGoal goal;
        goal.position = target;
        goal.orientation = tipWorld;
        const edit::ChainSolve solve = edit::SolveChain(press, tipWorld, goal);
        REQUIRE(solve.ok);
        REQUIRE(solve.deltas.size() == press.size() - 1);
        CHECK(solve.reached);
        CHECK(Gap(solve.points.back(), target) <= total * edit::kChainTolerance);
        // The turns applied root down land every point where the solve said,
        // with every length exact and no joint twisted about its own segment.
        std::vector<Vector3f> at = press;
        Quaternion carried = Quaternion::identity();
        for (usize i = 0; i + 1 < press.size(); ++i) {
            const Vector3f pivot = at[i];
            for (usize j = i + 1; j < at.size(); ++j)
                at[j] = pivot + edit::Rotate(solve.deltas[i], at[j] - pivot);
            const Quaternion own = Conj(carried) * solve.deltas[i] * carried;
            CHECK(std::abs(TwistDeg(own, press[i + 1] - press[i])) < 0.1f);
            carried = solve.deltas[i] * carried;
        }
        for (usize i = 0; i < press.size(); ++i)
            CHECK(Gap(at[i], solve.points[i]) < 1e-3f);
        for (usize i = 0; i + 1 < press.size(); ++i)
            CHECK(std::abs(Gap(at[i + 1], at[i]) - Gap(press[i + 1], press[i])) < 1e-5f * total);
        CHECK(AngleDeg(solve.endDelta * carried * tipWorld, tipWorld) < 0.05f);
    }
    // Past its length it straightens toward the target, lengths kept.
    edit::IkGoal far;
    far.position = Vector3f{40, 0, 10};
    const edit::ChainSolve straight = edit::SolveChain(press, tipWorld, far);
    REQUIRE(straight.ok);
    CHECK_FALSE(straight.reached);
    CHECK(std::abs(Gap(straight.points.back(), press[0]) - total) < 1e-4f * total);
    // A drag back to the press is the press.
    edit::IkGoal back;
    back.position = press.back();
    back.orientation = tipWorld;
    for (const Quaternion& delta : edit::SolveChain(press, tipWorld, back).deltas)
        CHECK(Close(delta, Quaternion::identity(), 1e-5f));
    // One point is no chain.
    CHECK_FALSE(
        edit::SolveChain(std::span<const Vector3f>(press.data(), 1), tipWorld, back).ok);
}

TEST_CASE("Auto IK's swivel keeps the End where it is", "[ik][auto-ik]") {
    edit::LimbPress press = Leg();
    press.hock = Vector3f{1, 0, 5};
    for (i32 i = -8; i <= 8; ++i) {
        const f32 angle = kPi * static_cast<f32>(i) / 8.0f;
        const edit::LimbSolve solve = edit::SwivelLimb(press, angle);
        REQUIRE(solve.ok);
        const Landed landed = Apply(press, solve);
        CHECK(Gap(landed.end, press.end) < 1e-4f);
        CHECK(Gap(solve.end, press.end) < 1e-4f);
        CHECK(AngleDeg(landed.endWorld, press.endWorld) < 0.05f);
        // The knee swings about the hip-to-foot line, keeping its length.
        CHECK(std::abs(Gap(landed.lower, press.upper) - Gap(press.lower, press.upper)) < 1e-4f);
        CHECK(Gap(landed.lower, solve.lower) < 1e-4f);
    }
}

TEST_CASE("Auto IK's fallback hinge bends a straight knee forward and an elbow back",
          "[ik][auto-ik]") {
    // Straight at the press and at rest: the hinge comes from the limb and the
    // figure's forward (+X), and a target nearer the hip bends the knee out in
    // front and the elbow out behind.
    edit::LimbPress straight;
    straight.upper = Vector3f{0, 0, 40};
    straight.lower = Vector3f{0, 0, 20};
    straight.end = Vector3f{0, 0, 0};
    for (const bool forward : {true, false}) {
        const edit::LimbSetup setup{
            edit::FallbackHinge(straight, straight, Vector3f{1, 0, 0}, forward)};
        edit::IkGoal goal;
        goal.position = Vector3f{0, 0, 10};
        goal.holdOrientation = false;
        const edit::LimbSolve solve = edit::SolveLimb(straight, setup, goal);
        REQUIRE(solve.ok);
        CHECK(Gap(solve.end, goal.position) < 1e-3f);
        CHECK((forward ? solve.lower.x > 1.0f : solve.lower.x < -1.0f));
    }
    // Bent at the press: the press's own plane, whatever the rest says.
    edit::LimbPress bent = straight;
    bent.lower = Vector3f{0, 3, 20};
    const Vector3f hinge = edit::FallbackHinge(bent, straight, Vector3f{1, 0, 0}, true);
    CHECK(std::abs(std::abs(hinge.x) - 1.0f) < 1e-4f);
    // Straight at the press, bent at rest: the rest's plane.
    const Vector3f fromRest = edit::FallbackHinge(straight, bent, Vector3f{1, 0, 0}, true);
    CHECK(Gap(fromRest, hinge) < 1e-4f);
    // No length, no hinge.
    const edit::LimbPress point;
    CHECK(edit::FallbackHinge(point, point, Vector3f{1, 0, 0}, true).length() < 1e-6f);
    CHECK_FALSE(edit::SolveLimb(point, edit::LimbSetup{Vector3f{0, 1, 0}}, edit::IkGoal{}).ok);
}
