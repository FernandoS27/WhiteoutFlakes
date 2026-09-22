#include "edit/ik_solve.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
/// Below this a length is a point, and a direction from it is noise.
constexpr f32 kTiny = 1e-6f;

/// The shortest turn taking direction @p from onto direction @p to.
Quaternion Between(const Vector3f& from, const Vector3f& to) {
    const Vector3f u = from.normalized();
    const Vector3f v = to.normalized();
    const f32 cosine = std::clamp(u.dot(v), -1.0f, 1.0f);
    Vector3f axis = ::whiteout::cross(u, v);
    const f32 sine = axis.length();
    if (sine < kTiny) {
        if (cosine > 0.0f)
            return Quaternion::identity();
        // Opposite: any axis square to them does, and the one found from the
        // world axis least like them is never degenerate.
        const Vector3f seed = std::abs(u.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
        return Quaternion::from_axis_angle(::whiteout::cross(u, seed).normalized(), kPi);
    }
    return Quaternion::from_axis_angle(axis * (1.0f / sine), std::atan2(sine, cosine));
}

} // namespace

Vector3f Rotate(const Quaternion& q, const Vector3f& v) {
    const Vector3f u{q.x, q.y, q.z};
    const Vector3f t = ::whiteout::cross(u, v) * 2.0f;
    return v + t * q.w + ::whiteout::cross(u, t);
}

TwoBoneSolve SolveTwoBone(const Vector3f& root, const Vector3f& mid, const Vector3f& tip,
                          const Vector3f& target) {
    TwoBoneSolve solve;
    const Vector3f upper = mid - root;
    const Vector3f lower = tip - mid;
    const f32 a = upper.length();
    const f32 b = lower.length();
    if (a < kTiny || b < kTiny)
        return solve;

    // Where the tip is going, from the root; a target on the root keeps the
    // way the chain already points, which is the least surprising non-answer.
    Vector3f toward = target - root;
    if (toward.length() < kTiny)
        toward = tip - root;
    if (toward.length() < kTiny)
        toward = upper;
    const Vector3f aim = toward.normalized();
    const f32 reach = std::max(std::abs(a - b), kTiny);
    const f32 margin = std::max((a + b) * 1e-4f, kTiny);
    const f32 d = std::clamp(toward.length(), reach + margin, a + b - margin);

    // The pole: the mid's own offset from the line it is being asked to bend
    // about. A chain lying straight along that line has none, and then any
    // side will do — the bend's own axis, taken from the lower bone, first.
    Vector3f pole = upper - aim * upper.dot(aim);
    if (pole.length() < kTiny * a)
        pole = lower - aim * lower.dot(aim);
    if (pole.length() < kTiny * b) {
        const Vector3f seed = std::abs(aim.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
        pole = ::whiteout::cross(aim, seed);
    }
    const Vector3f side = pole.normalized();

    // The law of cosines at the root: the angle between R->P and R->M'.
    const f32 cosine = std::clamp((a * a + d * d - b * b) / (2.0f * a * d), -1.0f, 1.0f);
    const f32 sine = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
    solve.mid = root + (aim * cosine + side * sine) * a;
    solve.tip = root + aim * d;

    solve.rootDelta = Between(upper, solve.mid - root);
    solve.midDelta = Between(Rotate(solve.rootDelta, lower), solve.tip - solve.mid);
    solve.ok = true;
    return solve;
}

OneBoneSolve SolveOneBone(const Vector3f& pivot, const Vector3f& tip, const Vector3f& target) {
    OneBoneSolve solve;
    const Vector3f bone = tip - pivot;
    const Vector3f toward = target - pivot;
    if (bone.length() < kTiny || toward.length() < kTiny)
        return solve;
    solve.delta = Between(bone, toward);
    solve.tip = pivot + toward.normalized() * bone.length();
    solve.ok = true;
    return solve;
}

} // namespace whiteout::flakes::edit
