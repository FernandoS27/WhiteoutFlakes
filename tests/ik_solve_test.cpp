// ============================================================================
// G-A4 — the Chain tool's two-bone solve, and its chain of one
// (EDIT_MODE_READABILITY_DESIGN.md §10.6).
//
// Three points and a target in, two turns out. What it owes the user, in the
// order a drag meets them: a target it can reach is reached; one it cannot
// straightens the chain and points it there instead of producing a NaN; the
// bend the limb already had is the bend it keeps; and a chain with no length
// refuses rather than divides. The round trip through real keys and
// `PoseNodes` is anim_key_test's.
//
// Device-free, WEM-free: nothing here but vectors.
// ============================================================================

#include "edit/ik_solve.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

constexpr f32 kEps = 1e-4f;

f32 Gap(const Vector3f& a, const Vector3f& b) {
    return (a - b).length();
}

/// The two turns applied to the chain they were solved for, the way the keys
/// will apply them: the root about the root, then the mid about where that
/// left it.
void Apply(const edit::TwoBoneSolve& solve, const Vector3f& root, const Vector3f& mid,
           const Vector3f& tip, Vector3f* newMid, Vector3f* newTip) {
    *newMid = root + edit::Rotate(solve.rootDelta, mid - root);
    const Vector3f lower = edit::Rotate(solve.rootDelta, tip - mid);
    *newTip = *newMid + edit::Rotate(solve.midDelta, lower);
}

} // namespace

TEST_CASE("a reachable target is where the tip ends up", "[ik]") {
    const Vector3f root{0, 0, 0};
    const Vector3f mid{1, 1, 0};
    const Vector3f tip{2, 0, 0};
    for (const Vector3f target : {Vector3f{1.5f, 0.5f, 0}, Vector3f{0.2f, 1.1f, 0.4f},
                                  Vector3f{-1.0f, 0.3f, -0.8f}}) {
        const edit::TwoBoneSolve solve = edit::SolveTwoBone(root, mid, tip, target);
        REQUIRE(solve.ok);
        CHECK(Gap(solve.tip, target) < kEps);
        // And the turns are what put it there, not just the reported points:
        // the bones keep their lengths and the tip lands on the target.
        Vector3f m;
        Vector3f t;
        Apply(solve, root, mid, tip, &m, &t);
        CHECK(Gap(m, solve.mid) < kEps);
        CHECK(Gap(t, target) < kEps);
        CHECK(std::abs(Gap(m, root) - Gap(mid, root)) < kEps);
        CHECK(std::abs(Gap(t, m) - Gap(tip, mid)) < kEps);
    }
}

TEST_CASE("a target out of reach straightens the chain and points it there", "[ik]") {
    const Vector3f root{0, 0, 0};
    const Vector3f mid{1, 1, 0};
    const Vector3f tip{2, 0, 0};
    const Vector3f target{10, 3, 0};
    const edit::TwoBoneSolve solve = edit::SolveTwoBone(root, mid, tip, target);
    REQUIRE(solve.ok);
    const f32 full = Gap(mid, root) + Gap(tip, mid);
    // As far as it goes, along the line to the target, and no NaN on the way.
    CHECK(std::abs(Gap(solve.tip, root) - full) < full * 1e-3f);
    const Vector3f aim = (target - root).normalized();
    CHECK(Gap(solve.tip.normalized(), aim) < 1e-3f);
    CHECK(std::isfinite(solve.mid.x));
    // And too close folds it as far as the two lengths allow, not past it.
    const edit::TwoBoneSolve fold = edit::SolveTwoBone(root, mid, tip, Vector3f{0.001f, 0, 0});
    REQUIRE(fold.ok);
    CHECK(std::isfinite(fold.tip.x));
}

TEST_CASE("the bend the chain had is the bend it keeps", "[ik]") {
    // A knee bent forward stays bent forward: the pole is the mid's own offset
    // from the line to the target, so the new mid is in the plane of the root,
    // the target and the OLD mid, on the same side.
    const Vector3f root{0, 0, 10};
    const Vector3f mid{0, 1, 5};
    const Vector3f tip{0, 0, 0};
    const Vector3f target{0.5f, 0.2f, 1.5f};
    const edit::TwoBoneSolve solve = edit::SolveTwoBone(root, mid, tip, target);
    REQUIRE(solve.ok);
    const Vector3f normal = ::whiteout::cross(target - root, mid - root).normalized();
    CHECK(std::abs(normal.dot(solve.mid - root)) < kEps);
    // Same side of the line to the target as before.
    const Vector3f aim = (target - root).normalized();
    const Vector3f before = (mid - root) - aim * (mid - root).dot(aim);
    const Vector3f after = (solve.mid - root) - aim * (solve.mid - root).dot(aim);
    CHECK(before.dot(after) > 0.0f);
}

TEST_CASE("a chain with no length refuses", "[ik]") {
    const Vector3f p{3, 4, 5};
    CHECK_FALSE(edit::SolveTwoBone(p, p, p, Vector3f{0, 0, 0}).ok);
    CHECK_FALSE(edit::SolveTwoBone(p, p, Vector3f{4, 4, 5}, Vector3f{0, 0, 0}).ok);
    CHECK_FALSE(edit::SolveTwoBone(Vector3f{0, 0, 0}, p, p, Vector3f{0, 0, 0}).ok);
    // A straight chain is NOT degenerate: it has lengths, just no bend yet,
    // and a side is chosen for it.
    const edit::TwoBoneSolve straight =
        edit::SolveTwoBone(Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{2, 0, 0}, Vector3f{1, 1, 0});
    REQUIRE(straight.ok);
    CHECK(Gap(straight.tip, Vector3f{1, 1, 0}) < kEps);
}

TEST_CASE("a chain of one points the tip at the target and never stretches it", "[ik]") {
    // The chain the Chain tool falls back to when the grandparent branches: the
    // parent turns, and the tip stays one bone's length from it whether the
    // target is nearer, further or somewhere else entirely.
    const Vector3f pivot{1, 2, 3};
    const Vector3f tip{1, 2, 7};
    for (const Vector3f target : {Vector3f{5, 2, 3}, Vector3f{1, 2.5f, 3.2f}, Vector3f{-40, 9, 3},
                                  Vector3f{1, 2, -1}}) {
        const edit::OneBoneSolve aim = edit::SolveOneBone(pivot, tip, target);
        REQUIRE(aim.ok);
        const Vector3f turned = pivot + edit::Rotate(aim.delta, tip - pivot);
        CHECK(Gap(turned, aim.tip) < kEps);
        CHECK(std::abs(Gap(turned, pivot) - Gap(tip, pivot)) < kEps);
        CHECK(Gap((turned - pivot).normalized(), (target - pivot).normalized()) < 1e-3f);
    }
    // No direction to turn from, or to.
    CHECK_FALSE(edit::SolveOneBone(pivot, pivot, Vector3f{0, 0, 0}).ok);
    CHECK_FALSE(edit::SolveOneBone(pivot, tip, pivot).ok);
}
