#pragma once

// ============================================================================
// Two-bone IK, analytic (EDIT_MODE_READABILITY_DESIGN.md §10.6): the Chain
// tool's arithmetic, and the one genuinely new piece of it.
//
// Positions in, two world-space turns out. No WEM, no pose, no session — a
// chain is three points and a target, and the caller writes the turns as
// ordinary rotation keys through the path every other drag uses.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// What `SolveTwoBone` turns: the root about its own point, then the mid about
/// where the first turn LEFT it. World space, the same for both.
struct TwoBoneSolve {
    Quaternion rootDelta = Quaternion::identity();
    Quaternion midDelta = Quaternion::identity();
    /// Where the mid and the tip stand once both are applied.
    Vector3f mid{0, 0, 0};
    Vector3f tip{0, 0, 0};
    bool ok = false;
};

/// Root `R`, mid `M`, tip `T`, target `P`, with `a = |RM|` and `b = |MT|`.
///
/// The elbow is the law of cosines on `(a, b, |RP|)`. The bend plane is the one
/// the chain is ALREADY bent in — the pole is `M`'s own offset from the line
/// `R -> P` — so a drag keeps the bend it started with instead of snapping to a
/// canonical one. `|RP|` is clamped to `[|a - b| + e, a + b - e]`, so a target
/// out of reach straightens the chain and points it there rather than asking
/// for the arccosine of something past one.
///
/// Not ok when either bone has no length: there is no angle to solve for.
TwoBoneSolve SolveTwoBone(const Vector3f& root, const Vector3f& mid, const Vector3f& tip,
                          const Vector3f& target);

/// A chain of one: the turn about @p pivot that points the tip at @p target.
/// The tip stays exactly as far from the pivot as it was, so a target nearer or
/// further only says which way — a bone is never stretched to reach.
struct OneBoneSolve {
    Quaternion delta = Quaternion::identity();
    /// Where the tip stands once @p delta is applied.
    Vector3f tip{0, 0, 0};
    bool ok = false;
};

/// Not ok when the tip sits on the pivot, or the target does: there is no
/// direction to turn from or to.
OneBoneSolve SolveOneBone(const Vector3f& pivot, const Vector3f& tip, const Vector3f& target);

/// @p v turned by @p q, as the rest of the solve turns things.
Vector3f Rotate(const Quaternion& q, const Vector3f& v);

} // namespace whiteout::flakes::edit
