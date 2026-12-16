#include "snowball/joint.h"

#include <algorithm>
#include <cmath>

#include "snowball/scene.h"
#include "snowball/solver.h"
#include "snowball/alloc.h"

namespace snowball {
namespace {

constexpr f32 kTiny = 1.1754944e-35f;
constexpr f32 kTwoPi = 6.2831855f;
constexpr f32 kPi = 3.1415927f;
constexpr f32 kFltMax = 3.4028235e38f;

/// The engine's guarded reciprocal: a true divide, and zero for anything within `kTiny` of zero.
f32 SafeRcp(f32 x) { return std::abs(x) > kTiny ? 1.0f / x : 0.0f; }

/// `M * v` with the columns summed in the engine's order.
Vec4 Mul(const Mtx& m, const Vec4& v) { return (m.c[1] * v.y + m.c[0] * v.x) + m.c[2] * v.z; }

Vec4 Conj(const Vec4& q) { return {-q.x, -q.y, -q.z, q.w}; }

/// RSQRTPS plus one Newton step (dmWeldJoint, WoW 0x1434BC657; dmShoulderJoint), from the
/// correctly rounded `1/sqrt` the reference oracle executes for the estimate.
f32 ClampScale(f32 lengthSquared) {
    const f32 r = 1.0f / std::sqrt(lengthSquared);
    return (0.5f - (r * r) * (lengthSquared * 0.5f)) * r + r;
}

Vec4 Xyz(const Vec4& v) { return {v.x, v.y, v.z, 0.0f}; }

Vec4 Normalize4(const Vec4& q) {
    const f32 lengthSquared = (q.w * q.w + q.z * q.z) + (q.y * q.y + q.x * q.x);
    return q * (1.0f / std::sqrt(lengthSquared));
}

/// `a * b`, summed as the joints do (dmWeldJoint, WoW 0x1434BB480): b.x's column and b.w's
/// first, then b.y's, then b.z's.
Vec4 QuatProduct(const Vec4& a, const Vec4& b) {
    return ((Vec4{a.w, a.z, -a.y, -a.x} * b.x + a * b.w) + Vec4{-a.z, a.w, a.x, -a.y} * b.y) +
           Vec4{a.y, -a.x, a.w, -a.z} * b.z;
}

/// Turn an orientation through a world-frame rotation vector: `q +- (w, 0) q / 2`, the
/// derivative summed w.y, w.x, w.z as the position passes do (WoW 0x1434BC920).
Vec4 TurnWorld(const Vec4& q, const Vec4& w, f32 sign) {
    const Vec4 x{q.w, -q.z, q.y, -q.x};
    const Vec4 y{q.z, q.w, -q.x, -q.y};
    const Vec4 z{-q.y, q.x, q.w, -q.z};
    const Vec4 dq = ((y * w.y + x * w.x) + z * w.z) * 0.5f;
    return Normalize4(sign < 0.0f ? q - dq : dq + q);
}

/// Turn an orientation through a body-frame rotation vector: `q +- q (u, 0) / 2`, summed
/// u.y, u.x, u.z as the contact position pass does (WoW 0x1434CBE50).
Vec4 TurnLocal(const Vec4& q, const Vec4& u, f32 sign) {
    const Vec4 x{q.w, q.z, -q.y, -q.x};
    const Vec4 y{-q.z, q.w, q.x, -q.y};
    const Vec4 z{q.y, -q.x, q.w, -q.z};
    const Vec4 dq = ((y * u.y + x * u.x) + z * u.z) * 0.5f;
    return Normalize4(sign < 0.0f ? q - dq : dq + q);
}

Mtx Add3(const Mtx& a, const Mtx& b) {
    Mtx m;
    for (i32 i = 0; i < 3; ++i) {
        m.c[i] = a.c[i] + b.c[i];
    }
    m.c[3] = constants::kUnitW;
    return m;
}

/// The inverse of a symmetric 3x3 by cofactors; singular gives zero.
Mtx Inverse3(const Mtx& m) {
    const Vec4 bc = Cross3(m.c[1], m.c[2]);
    const Vec4 ca = Cross3(m.c[2], m.c[0]);
    const Vec4 ab = Cross3(m.c[0], m.c[1]);
    const f32 s = SafeRcp(Dot3(bc, m.c[0]));
    const Vec4 x = bc * s, y = ca * s, z = ab * s;
    Mtx out;
    out.c[0] = {x.x, y.x, z.x, 0.0f};
    out.c[1] = {x.y, y.y, z.y, 0.0f};
    out.c[2] = {x.z, y.z, z.z, 0.0f};
    out.c[3] = constants::kUnitW;
    return out;
}

/// `K x = b` by Cramer's rule, for a symmetric K.
Vec4 Solve3(const Mtx& k, const Vec4& b) {
    const Vec4 bc = Cross3(k.c[1], k.c[2]);
    const f32 s = SafeRcp(Dot3(bc, k.c[0]));
    return Vec4{Dot3(bc, b), Dot3(Cross3(b, k.c[2]), k.c[0]), Dot3(Cross3(k.c[1], b), k.c[0]),
                0.0f} *
           s;
}

/// `R L R^T`: a body's world inverse inertia at orientation `q`, as the island builds it.
Mtx WorldInertia(const Vec4& q, const Mtx& local) { return WorldInverseInertia(q, local); }

/// `S I S^T` for S the skew matrix of `-r`, with the engine's signed zeros.
Mtx SkewSandwich(const Vec4& r, const Mtx& inertia) {
    Mtx s;
    s.c[0] = {0.0f, -r.z, r.y, 0.0f};
    s.c[1] = {r.z, -0.0f, -r.x, 0.0f};
    s.c[2] = {-r.y, r.x, -0.0f, 0.0f};
    return Sandwich(s, inertia);
}

/// The spherical joint's point mass `K = ([rA]^T IA [rA] + [rB]^T IB [rB]) + m`, summed in that
/// order (dmSphericalJoint::InitVelocityConstraints, WoW 0x1434B9C60). The other joints build it
/// by columns: ColumnPointMass.
Mtx PointMass(f32 mSum, const Vec4& rA, const Mtx& iA, const Vec4& rB, const Mtx& iB) {
    const Mtx a = SkewSandwich(rA, iA);
    const Mtx b = SkewSandwich(rB, iB);
    Mtx k;
    for (i32 i = 0; i < 3; ++i) {
        Vec4 e{};
        (&e.x)[i] = mSum;
        k.c[i] = e + (a.c[i] + b.c[i]);
    }
    k.c[3] = constants::kUnitW;
    return k;
}

/// The engine's `atan2`: a one-term Pade approximation, not the library function -- where a
/// twist limit sits depends on it.
f32 Atan2(f32 y, f32 x) {
    if (x == 0.0f || x != x) {
        if (y > 0.0f) {
            return 1.5707964f;
        }
        return y == 0.0f ? 0.0f : -1.5707964f;
    }
    const f32 z = y / x;
    if (std::abs(z) < 1.0f) {
        const f32 a = z / ((z * 0.28f) * z + 1.0f);
        if (x >= 0.0f) {
            return a;
        }
        return y < 0.0f ? a - kPi : a + kPi;
    }
    const f32 a = 1.5707964f - z / (z * z + 0.28f);
    return y >= 0.0f ? a : a - kPi;
}

/// The world-frame angle that turns frame A onto frame B: `rot(qAf, 2 (1 - dq) dq*)`, which
/// is about `-2 rot(qAf, dq.xyz)` for the short way round.
Vec4 AngularError(const Vec4& qAf, const Vec4& qBf) {
    Vec4 dq = QuatProduct(Conj(qAf), qBf);
    if (dq.w < 0.0f) {
        dq = dq * -1.0f;
    }
    const Vec4 e = QuatProduct(constants::kQuatIdentity - dq, Conj(dq)) * 2.0f;
    return QuatRotate(qAf, Xyz(e));
}

struct Pair {
    const Body& a;
    const Body& b;
    SolverBody& sa;
    SolverBody& sb;
};

/// The soft-constraint coefficients for an effective mass `m`: gamma and the bias rate
/// `gamma h k`, with `k = m w^2` and `d = 2 m zeta w`.
struct Soft {
    f32 gamma{0.0f};
    f32 biasRate{0.0f};
};

Soft SoftOf(f32 hertz, f32 dampingRatio, f32 m, f32 h) {
    const f32 omega = hertz * kTwoPi;
    const f32 k = omega * omega * m;
    const f32 d = ((dampingRatio + dampingRatio) * omega) * m;
    Soft s;
    s.gamma = SafeRcp((d + k * h) * h);
    s.biasRate = (s.gamma * h) * k;
    return s;
}

/// Full Newton correction of a point constraint at local lever arms `dA`, `dB`, turning the
/// bodies in their own frames. The engine works through `J = R [d]x` and the local inertias
/// (dmWeldJoint::SolvePositionConstraints, WoW 0x1434BC920), not world lever arms.
void CorrectPoint(Pair p, const Vec4& dA, const Vec4& dB) {
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    const Mtx rotA = SolverRotation(p.sa.q);
    const Mtx rotB = SolverRotation(p.sb.q);
    const auto lever = [](const Mtx& rot, const Vec4& d) {
        Mtx j;
        j.c[0] = Mul(rot, Vec4{0.0f, d.z, -d.y, -0.0f});
        j.c[1] = Mul(rot, Vec4{-d.z, -0.0f, d.x, 0.0f});
        j.c[2] = Mul(rot, Vec4{d.y, -d.x, -0.0f, -0.0f});
        return j;
    };
    const Mtx jA = lever(rotA, dA);
    const Mtx jB = lever(rotB, dB);
    const Mtx kA = Sandwich(jA, p.a.invInertia);
    const Mtx kB = Sandwich(jB, p.b.invInertia);
    Mtx k;
    for (i32 i = 0; i < 3; ++i) {
        Vec4 e{};
        (&e.x)[i] = mB + mA;
        k.c[i] = e + (kA.c[i] + kB.c[i]);
    }
    k.c[3] = constants::kUnitW;
    const Vec4 C = (Mul(rotB, dB) + (p.sb.c - p.sa.c)) - Mul(rotA, dA);
    const Vec4 P = Solve3(k, C * -1.0f);
    p.sa.c = p.sa.c - P * mA;
    p.sb.c = P * mB + p.sb.c;
    const auto turn = [&P](const Mtx& j, const Mtx& inertia) {
        return Mul(inertia, Vec4{Dot3(P, j.c[0]), Dot3(P, j.c[1]), Dot3(P, j.c[2]), 0.0f}) * -1.0f;
    };
    p.sa.q = TurnLocal(p.sa.q, turn(jA, p.a.invInertia), -1.0f);
    p.sb.q = TurnLocal(p.sb.q, turn(jB, p.b.invInertia), 1.0f);
}

/// Solve a ball-joint velocity row set: `P = -K^-1 Cdot`, applied at `rA`, `rB`.
Vec4 PointImpulse(const Mtx& mass, Pair p, const Vec4& rA, const Vec4& rB) {
    const Vec4 cdot = ((Cross3(p.sb.w, rB) + p.sb.v) - p.sa.v) - Cross3(p.sa.w, rA);
    return Mul(mass, cdot * -1.0f);
}

void ApplyPoint(Pair p, const Vec4& P, const Vec4& rA, const Vec4& rB) {
    p.sa.v = p.sa.v - P * p.a.invMass;
    p.sa.w = p.sa.w - Mul(p.sa.invInertiaWorld, Cross3(rA, P));
    p.sb.v = P * p.b.invMass + p.sb.v;
    p.sb.w = Mul(p.sb.invInertiaWorld, Cross3(rB, P)) + p.sb.w;
}

void ApplyAngular(Pair p, const Vec4& L) {
    p.sa.w = p.sa.w - Mul(p.sa.invInertiaWorld, L);
    p.sb.w = Mul(p.sb.invInertiaWorld, L) + p.sb.w;
}

/// `-I [r]x^T` by columns: the spin one unit of point impulse along each axis gives a body.
Mtx SpinPerImpulse(const Mtx& inertia, const Vec4& r) {
    Mtx g;
    for (i32 i = 0; i < 3; ++i) {
        Vec4 e{};
        (&e.x)[i] = 1.0f;
        g.c[i] = Mul(inertia, Cross3(e, r)) * -1.0f;
    }
    return g;
}

/// The point mass from the spin matrices, every column in full: `(gA x rA + gB x rB) + m e`
/// (dmRevoluteJoint::InitVelocityConstraints, WoW 0x1434B3BB0; the weld's is the same bits).
Mtx ColumnPointMass(f32 mSum, const Mtx& gA, const Vec4& rA, const Mtx& gB, const Vec4& rB) {
    Mtx k;
    for (i32 i = 0; i < 3; ++i) {
        Vec4 e{};
        (&e.x)[i] = mSum;
        k.c[i] = e + (Cross3(gA.c[i], rA) + Cross3(gB.c[i], rB));
    }
    k.c[3] = constants::kUnitW;
    return k;
}

/// The ball row of the revolute and the shoulder: the relative point velocity summed
/// `(wB x rB + (vB - vA)) - wA x rA`, and the impulse turned through the spin matrices
/// (dmRevoluteJoint::SolveVelocityConstraints, WoW 0x1434B4D10).
void SolvePointRow(Pair p, const Mtx& mass, const Vec4& rA, const Vec4& rB, const Mtx& gA,
                   const Mtx& gB, Vec4& accumulated) {
    const Vec4 cdot = (Cross3(p.sb.w, rB) + (p.sb.v - p.sa.v)) - Cross3(p.sa.w, rA);
    const Vec4 P = Mul(mass, cdot * -1.0f);
    accumulated = P + accumulated;
    p.sa.w = p.sa.w - Mul(gA, P);
    p.sa.v = p.sa.v - P * p.a.invMass;
    p.sb.v = P * p.b.invMass + p.sb.v;
    p.sb.w = p.sb.w + Mul(gB, P);
}

// -- position (type 1) ----------------------------------------------------------------------

void InitPosition(Joint& joint, Pair p, const StepContext& step, bool touching) {
    Joint::Position& s = joint.position;
    const f32 mSum = p.a.invMass + p.b.invMass;
    s.mass = SafeRcp(mSum);
    const f32 hertz = touching ? joint.def.hertz * 0.1f : joint.def.hertz;
    if (hertz <= 0.0f) {
        s.gamma = 0.0f;
        s.bias = Vec4{};
    } else {
        const Soft soft = SoftOf(hertz, joint.def.dampingRatio, s.mass, step.dt);
        s.gamma = soft.gamma;
        s.mass = SafeRcp(soft.gamma + mSum);
        s.bias = (p.sb.c - p.sa.c) * soft.biasRate;
    }
    if (step.warmStarting) {
        s.impulse = s.impulse * step.dtRatio;
        p.sa.v = p.sa.v - s.impulse * p.a.invMass;
        p.sb.v = s.impulse * p.b.invMass + p.sb.v;
    } else {
        s.impulse = Vec4{};
    }
}

void SolvePosition(Joint& joint, Pair p) {
    Joint::Position& s = joint.position;
    const Vec4 d = (((p.sb.v - p.sa.v) + s.bias) + s.impulse * s.gamma) * -s.mass;
    s.impulse = d + s.impulse;
    p.sa.v = p.sa.v - d * p.a.invMass;
    p.sb.v = p.sb.v + d * p.b.invMass;
}

// -- distance (type 2) ---------------------------------------------------------------------

void InitDistance(Joint& joint, Pair p, const StepContext& step) {
    Joint::Distance& d = joint.distance;
    const JointDef& def = joint.def;
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    const Vec4 rA = QuatRotate(p.sa.q, def.localAnchorA - p.a.localCentre);
    const Vec4 rB = QuatRotate(p.sb.q, def.localAnchorB - p.b.localCentre);
    const Vec4 delta = (p.sb.c - p.sa.c) + (rB - rA);
    const f32 lengthSquared = LengthSquared3(delta);
    f32 k = 0.0f;
    if (0.005f * 0.005f < lengthSquared) {
        d.axis = delta * (1.0f / std::sqrt(lengthSquared));
        d.rAxU = Cross3(rA, d.axis);
        d.rBxU = Cross3(rB, d.axis);
        d.iArAxU = Mul(p.sa.invInertiaWorld, d.rAxU);
        d.iBrBxU = Mul(p.sb.invInertiaWorld, d.rBxU);
        k = (Dot3(d.iArAxU, d.rAxU) + (mB + mA)) + Dot3(d.iBrBxU, d.rBxU);
        d.mass = SafeRcp(k);
    } else {
        d = Joint::Distance{};
    }
    const f32 length = std::sqrt(lengthSquared);
    const f32 lowerC = length - def.minLength;
    const f32 upperC = def.maxLength - length;
    if (def.hertz <= 0.0f) {
        // Rigid: only the part of the error that opens a gap is fed back as speed.
        d.gamma = 0.0f;
        d.lowerBias = std::max(0.0f, lowerC) * step.invDt;
        d.upperBias = std::max(0.0f, upperC) * step.invDt;
    } else {
        const Soft soft = SoftOf(def.hertz, def.dampingRatio, d.mass, step.dt);
        d.gamma = soft.gamma;
        d.mass = 1.0f / (d.gamma + k);
        d.lowerBias = soft.biasRate * lowerC;
        d.upperBias = upperC * soft.biasRate;
    }
    if (step.warmStarting) {
        d.lowerImpulse *= step.dtRatio;
        d.upperImpulse *= step.dtRatio;
        const f32 impulse = d.lowerImpulse - d.upperImpulse;
        const Vec4 P = d.axis * impulse;
        p.sa.v = p.sa.v - P * mA;
        p.sa.w = p.sa.w - d.iArAxU * impulse;
        p.sb.v = P * mB + p.sb.v;
        p.sb.w = d.iBrBxU * impulse + p.sb.w;
    } else {
        d.lowerImpulse = 0.0f;
        d.upperImpulse = 0.0f;
    }
}

void SolveDistance(Joint& joint, Pair p) {
    Joint::Distance& d = joint.distance;
    const JointDef& def = joint.def;
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    Vec4 vA = p.sa.v, wA = p.sa.w, vB = p.sb.v, wB = p.sb.w;
    if (def.minLength > 0.0f) {
        const f32 cdot = (Dot3(wB, d.rBxU) + Dot3(vB - vA, d.axis)) - Dot3(wA, d.rAxU);
        f32 impulse;
        if (def.minLength == def.maxLength) {
            // A rod: one unclamped row, and the upper row is skipped.
            impulse = ((cdot + d.lowerBias) + d.lowerImpulse * d.gamma) * -d.mass;
            d.lowerImpulse = impulse + d.lowerImpulse;
        } else {
            const f32 old = d.lowerImpulse;
            d.lowerImpulse =
                std::max(0.0f, ((cdot + d.lowerBias) + old * d.gamma) * -d.mass + old);
            impulse = d.lowerImpulse - old;
        }
        const Vec4 P = d.axis * impulse;
        vB = vB + P * mB;
        vA = vA - P * mA;
        wA = wA - d.iArAxU * impulse;
        wB = wB + d.iBrBxU * impulse;
        if (def.minLength == def.maxLength) {
            p.sa.v = vA, p.sa.w = wA, p.sb.v = vB, p.sb.w = wB;
            return;
        }
    }
    if (def.maxLength > 0.0f) {
        const Vec4 u = d.axis * -1.0f;
        const f32 cdot = (Dot3(vB - vA, u) - Dot3(wB, d.rBxU)) + Dot3(wA, d.rAxU);
        const f32 old = d.upperImpulse;
        d.upperImpulse =
            std::max(0.0f, ((cdot + d.upperBias) + old * d.gamma) * -d.mass + old);
        const f32 impulse = d.upperImpulse - old;
        const Vec4 P = u * impulse;
        vB = vB + P * mB;
        vA = vA - P * mA;
        wA = wA + d.iArAxU * impulse;
        wB = wB - d.iBrBxU * impulse;
    }
    p.sa.v = vA, p.sa.w = wA, p.sb.v = vB, p.sb.w = wB;
}

void SolveDistancePosition(Joint& joint, Pair p) {
    const JointDef& def = joint.def;
    if (def.hertz > 0.0f) {
        return;  // a spring's error is its own business
    }
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    const Vec4 rA = QuatRotate(p.sa.q, def.localAnchorA - p.a.localCentre);
    const Vec4 rB = QuatRotate(p.sb.q, def.localAnchorB - p.b.localCentre);
    const Vec4 delta = (rB - rA) + (p.sb.c - p.sa.c);
    const f32 length = std::sqrt(LengthSquared3(delta));
    if (!(length >= 0.0f)) {
        return;
    }
    const Vec4 u = delta * (1.0f / length);
    const Vec4 rAxU = Cross3(rA, u);
    const Vec4 rBxU = Cross3(rB, u);
    const Vec4 iA = QuatRotate(p.sa.q, Mul(p.a.invInertia, QuatInvRotate(p.sa.q, rAxU)));
    const Vec4 iB = QuatRotate(p.sb.q, Mul(p.b.invInertia, QuatInvRotate(p.sb.q, rBxU)));
    const f32 mass = SafeRcp((Dot3(iA, rAxU) + (mB + mA)) + Dot3(iB, rBxU));

    f32 C = 0.0f;
    if (def.minLength > 0.0f && def.minLength == def.maxLength) {
        C = length - def.maxLength;
    } else if (def.minLength > 0.0f && length < def.minLength) {
        C = length - def.minLength;
    } else if (def.maxLength > 0.0f && def.maxLength < length) {
        C = length - def.maxLength;
    } else {
        return;
    }
    const f32 impulse = -mass * C;
    const Vec4 P = u * impulse;
    p.sa.q = TurnWorld(p.sa.q, iA * impulse, -1.0f);
    p.sb.q = TurnWorld(p.sb.q, iB * impulse, 1.0f);
    p.sa.c = p.sa.c - P * mA;
    p.sb.c = P * mB + p.sb.c;
}

// -- mouse (type 4) ------------------------------------------------------------------------

void InitMouse(Joint& joint, Pair p, const StepContext& step) {
    Joint::Mouse& s = joint.mouse;
    const JointDef& def = joint.def;
    const f32 h = step.dt;
    const f32 mass = p.b.mass;
    const f32 omega = def.hertz * kTwoPi;
    const f32 hk = (h * omega) * (omega * mass);
    f32 gamma = ((((mass + mass) * def.dampingRatio) * omega) + hk) * h;
    if (gamma > 0.0f) {
        gamma = 1.0f / gamma;
    }
    s.gamma = gamma;
    const f32 beta = gamma * hk;

    // Measured from B's transform, relative to its origin -- not the island's centre of mass.
    const Transform& xf = p.b.transform;
    const Vec4 anchor = QuatRotate(xf.rotation, def.localAnchorB);
    s.bias = ((def.target - xf.position) - anchor) * beta;

    const Vec4 rB = QuatRotate(xf.rotation, def.localAnchorB - p.b.localCentre);
    const Mtx& iB = p.sb.invInertiaWorld;
    Mtx k;
    for (i32 i = 0; i < 3; ++i) {
        Vec4 e{};
        (&e.x)[i] = 1.0f;
        s.cross.c[i] = Cross3(e, rB);
        s.angular.c[i] = Mul(iB, Cross3(rB, e));
        k.c[i] = e * (gamma + p.b.invMass) + Cross3(s.angular.c[i], rB);
    }
    k.c[3] = constants::kUnitW;
    s.mass = Inverse3(k);

    // Always warm-started, never scaled by dtRatio, and B's spin is damped first.
    p.sb.w = p.sb.w * 0.98f;
    p.sb.v = s.impulse * p.b.invMass + p.sb.v;
    p.sb.w = Mul(s.angular, s.impulse) + p.sb.w;
}

void SolveMouse(Joint& joint, Pair p, const StepContext& step) {
    Joint::Mouse& s = joint.mouse;
    const Vec4 old = s.impulse;
    const f32 maxImpulse = joint.def.maxForce * step.dt;
    const Vec4 cdot = Mul(s.cross, p.sb.w) + p.sb.v;
    const Vec4 rhs = (s.bias - cdot) - old * s.gamma;
    Vec4 impulse = Mul(s.mass, rhs) + old;
    const f32 lengthSquared = LengthSquared3(impulse);
    if (maxImpulse * maxImpulse < lengthSquared) {
        impulse = (impulse * (1.0f / std::sqrt(lengthSquared))) * maxImpulse;
    }
    s.impulse = impulse;
    const Vec4 d = impulse - old;
    p.sb.v = d * p.b.invMass + p.sb.v;
    p.sb.w = Mul(s.angular, d) + p.sb.w;
}

// -- prismatic (type 5) --------------------------------------------------------------------

void InitPrismatic(Joint& joint, Pair p, const StepContext& step) {
    Joint::Prismatic& s = joint.prismatic;
    const JointDef& def = joint.def;
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    const f32 mSum = mB + mA;
    const Mtx& iA = p.sa.invInertiaWorld;
    const Mtx& iB = p.sb.invInertiaWorld;
    s.localCentreA = p.a.localCentre;
    s.localCentreB = p.b.localCentre;
    const Mtx frame = SolverRotation(QuatProduct(p.sa.q, def.localFrameA));
    s.perp1 = frame.c[0];
    s.perp2 = frame.c[1];
    s.axis = frame.c[2];

    const Vec4 rA = QuatRotate(p.sa.q, def.localAnchorA - s.localCentreA);
    const Vec4 rB = QuatRotate(p.sb.q, def.localAnchorB - s.localCentreB);
    const Vec4 d = (p.sb.c - p.sa.c) + (rB - rA);
    const Vec4 lever = d + rA;
    const f32 translation = Dot3(d, s.axis);

    s.aA = Cross3(s.axis, lever);
    s.aB = Cross3(rB, s.axis);
    const Vec4 iAaA = Mul(iA, s.aA);
    const Vec4 iBaB = Mul(iB, s.aB);
    const f32 k = (Dot3(iAaA, s.aA) + mSum) + Dot3(iBaB, s.aB);
    s.axialMass = SafeRcp(k);

    switch (def.motorMode) {
        case MotorMode::Off:
            s.motorMass = 0.0f;
            s.maxMotor = 0.0f;
            s.motorImpulse = 0.0f;
            s.motorBias = 0.0f;
            s.motorGamma = 0.0f;
            break;
        case MotorMode::Spring: {
            const Soft soft = SoftOf(def.motorHertz, def.motorDampingRatio, s.axialMass, step.dt);
            s.motorGamma = soft.gamma;
            s.motorMass = SafeRcp(soft.gamma + k);
            s.motorBias = soft.biasRate * (translation - s.referenceTranslation);
            s.maxMotor = kFltMax;
            break;
        }
        default:
            s.maxMotor = def.maxMotorTorque;
            s.motorMass = s.axialMass;
            s.motorBias = -def.motorSpeed;
            s.motorGamma = 0.0f;
            break;
    }

    bool keep = false;
    if (s.limitState != 0) {
        // Negated as the engine's `comiss; jnb` (0x1434B145F), so NaN limits lock the slide.
        if (!(std::abs(def.upper - def.lower) >= 0.0099999998f)) {
            s.limitState = 4;
            keep = true;
        } else if (translation <= def.lower) {
            keep = s.limitState == 2;
            s.limitState = 2;
        } else if (translation < def.upper) {
            s.limitState = 1;
        } else {
            keep = s.limitState == 3;
            s.limitState = 3;
        }
    }
    if (!keep) {
        s.limitImpulse = 0.0f;
    }

    s.angularMass = Inverse3(Add3(iA, iB));

    s.s1A = Cross3(s.perp1, lever);
    s.s1B = Cross3(rB, s.perp1);
    s.s2A = Cross3(s.perp2, lever);
    s.s2B = Cross3(rB, s.perp2);
    const Vec4 iAs1 = Mul(iA, s.s1A), iAs2 = Mul(iA, s.s2A);
    const Vec4 iBs1 = Mul(iB, s.s1B), iBs2 = Mul(iB, s.s2B);
    const f32 k11 = (Dot3(iAs1, s.s1A) + mSum) + Dot3(iBs1, s.s1B);
    const f32 k12 = Dot3(iAs2, s.s1A) + Dot3(iBs2, s.s1B);
    const f32 k22 = (Dot3(iAs2, s.s2A) + mSum) + Dot3(iBs2, s.s2B);
    const f32 inv = SafeRcp(k22 * k11 - k12 * k12);
    s.k11 = inv * k22;
    s.k12 = -inv * k12;
    s.k22 = inv * k11;

    if (step.warmStarting) {
        const f32 r = step.dtRatio;
        s.perpImpulse = s.perpImpulse * r;
        s.angularImpulse = s.angularImpulse * r;
        s.limitImpulse *= r;
        s.motorImpulse *= r;
        const f32 axial = s.motorImpulse + s.limitImpulse;
        const Vec4 P = s.axis * axial;
        p.sa.v = p.sa.v - P * mA;
        p.sb.v = P * mB + p.sb.v;
        p.sa.w = iAaA * axial + p.sa.w;
        p.sb.w = iBaB * axial + p.sb.w;
        ApplyAngular(p, s.angularImpulse);
        const f32 l1 = s.perpImpulse.x, l2 = s.perpImpulse.y;
        const Vec4 Pp = s.perp2 * l2 + s.perp1 * l1;
        p.sa.v = p.sa.v - Pp * mA;
        p.sb.v = Pp * mB + p.sb.v;
        p.sa.w = (iAs2 * l2 + iAs1 * l1) + p.sa.w;
        p.sb.w = (iBs2 * l2 + iBs1 * l1) + p.sb.w;
    } else {
        s.perpImpulse = Vec4{};
        s.angularImpulse = Vec4{};
        s.motorImpulse = 0.0f;
        s.limitImpulse = 0.0f;
    }
}

void SolvePrismatic(Joint& joint, Pair p, const StepContext& step) {
    Joint::Prismatic& s = joint.prismatic;
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    const Mtx& iA = p.sa.invInertiaWorld;
    const Mtx& iB = p.sb.invInertiaWorld;
    const Vec4 iAaA = Mul(iA, s.aA);
    const Vec4 iBaB = Mul(iB, s.aB);
    const auto applyAxial = [&](f32 dl) {
        p.sa.w = iAaA * dl + p.sa.w;
        p.sb.w = iBaB * dl + p.sb.w;
        p.sb.v = (s.axis * dl) * mB + p.sb.v;
        p.sa.v = p.sa.v - (s.axis * dl) * mA;
    };
    const auto axialCdot = [&]() {
        return (Dot3(p.sb.v - p.sa.v, s.axis) + Dot3(s.aA, p.sa.w)) + Dot3(s.aB, p.sb.w);
    };

    {
        const f32 maxImpulse = s.maxMotor * step.dt;
        const f32 old = s.motorImpulse;
        f32 impulse = old + -s.motorMass * (axialCdot() + ((old * s.motorGamma) + s.motorBias));
        impulse = std::max(-maxImpulse, std::min(impulse, maxImpulse));
        s.motorImpulse = impulse;
        applyAxial(impulse - old);
    }
    if (s.limitState >= 2) {
        f32 dl = axialCdot() * -s.axialMass;
        const f32 old = s.limitImpulse;
        if (s.limitState == 4) {
            s.limitImpulse = old + dl;
        } else if (s.limitState == 2) {
            s.limitImpulse = std::max(old + dl, 0.0f);
            dl = s.limitImpulse - old;
        } else {
            s.limitImpulse = std::min(old + dl, 0.0f);
            dl = s.limitImpulse - old;
        }
        applyAxial(dl);
    }

    const Vec4 lambda = Mul(s.angularMass, p.sa.w - p.sb.w);
    s.angularImpulse = lambda + s.angularImpulse;
    ApplyAngular(p, lambda);

    const Vec4 dv = p.sb.v - p.sa.v;
    const f32 cdot1 = (Dot3(s.perp1, dv) + Dot3(s.s1A, p.sa.w)) + Dot3(s.s1B, p.sb.w);
    const f32 cdot2 = (Dot3(s.perp2, dv) + Dot3(s.s2A, p.sa.w)) + Dot3(s.s2B, p.sb.w);
    const f32 l1 = -(s.k11 * cdot1 + cdot2 * s.k12);
    const f32 l2 = -(s.k22 * cdot2 + cdot1 * s.k12);
    s.perpImpulse = s.perpImpulse + Vec4{l1, l2, 0.0f, 0.0f};
    const Vec4 P = s.perp2 * l2 + s.perp1 * l1;
    p.sa.v = p.sa.v - P * mA;
    p.sa.w = (Mul(iA, s.s2A) * l2 + Mul(iA, s.s1A) * l1) + p.sa.w;
    p.sb.v = P * mB + p.sb.v;
    p.sb.w = (Mul(iB, s.s2B) * l2 + Mul(iB, s.s1B) * l1) + p.sb.w;
}

void SolvePrismaticPosition(Joint& joint, Pair p) {
    Joint::Prismatic& s = joint.prismatic;
    const JointDef& def = joint.def;
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    const f32 mSum = mB + mA;
    const Mtx frame = SolverRotation(def.localFrameA);
    const Vec4 dA = def.localAnchorA - s.localCentreA;
    const Vec4 dB = def.localAnchorB - s.localCentreB;

    if (s.limitState != 0) {
        const Mtx rotA = SolverRotation(p.sa.q);
        const Mtx iA = WorldInertia(p.sa.q, p.a.invInertia);
        const Mtx iB = WorldInertia(p.sb.q, p.b.invInertia);
        const Vec4 rA = rotA.Transform(dA);
        const Vec4 rB = SolverRotation(p.sb.q).Transform(dB);
        const Vec4 d = (rB - rA) + (p.sb.c - p.sa.c);
        const Vec4 axis = rotA.Transform(frame.c[2]);
        const f32 t = Dot3(d, axis);
        const Vec4 a1 = Cross3(d + rA, axis);
        const Vec4 a2 = Cross3(rB, axis);
        const Vec4 iAa1 = Mul(iA, a1);
        const Vec4 iBa2 = Mul(iB, a2);
        const f32 invK = SafeRcp((Dot3(iAa1, a1) + mSum) + Dot3(iBa2, a2));
        f32 C = 0.0f;
        if (s.limitState == 4) {
            C = std::max(-0.25f, std::min(t, 0.25f));
        } else if (t <= def.lower) {
            C = std::max(-0.25f, std::min((t - def.lower) + 0.005f, 0.0f));
        } else if (def.upper <= t) {
            C = std::max(0.0f, std::min((t - def.upper) - 0.005f, 0.25f));
        }
        const f32 impulse = (-invK * C) * 0.2f;
        const Vec4 P = axis * impulse;
        p.sa.c = p.sa.c - P * mA;
        p.sb.c = p.sb.c + P * mB;
        p.sa.q = TurnWorld(p.sa.q, iAa1 * impulse, -1.0f);
        p.sb.q = TurnWorld(p.sb.q, iBa2 * impulse, 1.0f);
    }

    {
        // All three rotations, driven fully to frame B's relative orientation.
        const Mtx iA = WorldInertia(p.sa.q, p.a.invInertia);
        const Mtx iB = WorldInertia(p.sb.q, p.b.invInertia);
        const Vec4 C = AngularError(QuatProduct(p.sa.q, def.localFrameA),
                                    QuatProduct(p.sb.q, def.localFrameB));
        const Vec4 lambda = Solve3(Add3(iA, iB), C);
        p.sa.q = TurnWorld(p.sa.q, Mul(iA, lambda), -1.0f);
        p.sb.q = TurnWorld(p.sb.q, Mul(iB, lambda), 1.0f);
    }

    {
        const Mtx rotA = SolverRotation(p.sa.q);
        const Mtx iA = WorldInertia(p.sa.q, p.a.invInertia);
        const Mtx iB = WorldInertia(p.sb.q, p.b.invInertia);
        const Vec4 rA = rotA.Transform(dA);
        const Vec4 rB = SolverRotation(p.sb.q).Transform(dB);
        const Vec4 p1 = rotA.Transform(frame.c[0]);
        const Vec4 p2 = rotA.Transform(frame.c[1]);
        const Vec4 d = (rB - rA) + (p.sb.c - p.sa.c);
        const Vec4 lever = rA + d;
        const f32 c1 = Dot3(p1, d);
        const f32 c2 = Dot3(p2, d);
        const Vec4 s1A = Cross3(p1, lever), s1B = Cross3(rB, p1);
        const Vec4 s2A = Cross3(p2, lever), s2B = Cross3(rB, p2);
        const Vec4 iAs1 = Mul(iA, s1A), iAs2 = Mul(iA, s2A);
        const Vec4 iBs1 = Mul(iB, s1B), iBs2 = Mul(iB, s2B);
        const f32 k11 = (Dot3(s1A, iAs1) + mSum) + Dot3(s1B, iBs1);
        const f32 k12 = Dot3(s1A, iAs2) + Dot3(s1B, iBs2);
        const f32 k22 = (Dot3(s2A, iAs2) + mSum) + Dot3(s2B, iBs2);
        const f32 inv = SafeRcp(k22 * k11 - k12 * k12);
        const f32 n12 = -inv * k12;
        const f32 l1 = -(((inv * k22) * c1) + c2 * n12);
        const f32 l2 = -(((inv * k11) * c2) + c1 * n12);
        const Vec4 P = p2 * l2 + p1 * l1;
        p.sa.q = TurnWorld(p.sa.q, iAs2 * l2 + iAs1 * l1, 1.0f);
        p.sb.q = TurnWorld(p.sb.q, iBs2 * l2 + iBs1 * l1, 1.0f);
        p.sa.c = p.sa.c - P * mA;
        p.sb.c = P * mB + p.sb.c;
    }
}

// -- revolute (type 6) ---------------------------------------------------------------------

/// Into [-pi, pi]: the one shift a double-cover angle within a turn of it needs.
f32 FoldTurn(f32 angle) {
    if (angle < -kPi) {
        return angle + kTwoPi;
    }
    return angle > kPi ? angle - kTwoPi : angle;
}

/// The twist about frame A's z, relative to the middle of the limit range, and the raw angle.
///
/// The engine reads both over the quaternion's double cover, so `q` and `-q` are a full turn
/// apart and a pose whose frames meet in the other hemisphere starts 360 degrees past its limit
/// (V16). A range that fits in one turn has one reading of each pose, so both are folded; a
/// wider one keeps the engine's reading, which needs the host to keep its hemispheres.
f32 RevoluteTwist(const Vec4& qRel, f32 mid, f32 halfRange, f32& raw) {
    const f32 a = Atan2(qRel.z, qRel.w);
    raw = a + a;
    f32 twist = raw - mid;
    if (twist < -kTwoPi) {
        twist += 12.566371f;
    } else if (twist > kTwoPi) {
        twist += -12.566371f;
    }
    if (halfRange <= kPi) {
        raw = FoldTurn(raw);
        twist = FoldTurn(twist);
    }
    return twist;
}

/// The two swing rows: `0.5 rot(qAf, vec(qRel (e_k, 0)))`.
void SwingJacobian(const Vec4& qAf, const Vec4& qRel, Vec4& j0, Vec4& j1) {
    const Vec4 rel = Xyz(qRel);
    j0 = QuatRotate(qAf, Vec4{qRel.w, 0.0f, 0.0f, 0.0f} + Cross3(rel, constants::kUnitX)) * 0.5f;
    j1 = QuatRotate(qAf, Vec4{0.0f, qRel.w, 0.0f, 0.0f} + Cross3(rel, constants::kUnitY)) * 0.5f;
}

/// The 2x2 swing mass `J (IA + IB) J^T`: a00, a01, a11, every product summed `(z + y) + x`
/// over the stored transpose of J (dmRevoluteJoint::InitVelocityConstraints, WoW 0x1434B3BB0).
void SwingMass(const Mtx& sum, const Vec4& j0, const Vec4& j1, f32& a00, f32& a01, f32& a11) {
    const auto times = [&](const Vec4& j) {
        return (sum.c[2] * j.z + sum.c[1] * j.y) + sum.c[0] * j.x;
    };
    const auto dot = [](const Vec4& a, const Vec4& b) { return (a.z * b.z + a.y * b.y) + a.x * b.x; };
    const Vec4 s0 = times(j0);
    const Vec4 s1 = times(j1);
    a00 = dot(j0, s0);
    a01 = dot(j1, s0);
    a11 = dot(j1, s1);
}

void InitRevolute(Joint& joint, Pair p, const StepContext& step) {
    Joint::Revolute& s = joint.revolute;
    const JointDef& def = joint.def;
    const f32 mA = p.a.invMass;
    const f32 mB = p.b.invMass;
    const Mtx& iA = p.sa.invInertiaWorld;
    const Mtx& iB = p.sb.invInertiaWorld;
    s.localCentreA = p.a.localCentre;
    s.localCentreB = p.b.localCentre;
    const Vec4 qAf = QuatProduct(p.sa.q, def.localFrameA);
    const Vec4 qBf = QuatProduct(p.sb.q, def.localFrameB);
    const Vec4 qRel = QuatProduct(Conj(qAf), qBf);

    s.axis = QuatRotate(qAf, constants::kUnitZ);
    s.iAaxis = Mul(iA, s.axis);
    s.iBaxis = Mul(iB, s.axis);
    const f32 kAxial = Dot3(s.iBaxis + s.iAaxis, s.axis);
    s.axialMass = SafeRcp(kAxial);

    SwingJacobian(qAf, qRel, s.j0, s.j1);
    f32 a00, a01, a11;
    SwingMass(Add3(iB, iA), s.j0, s.j1, a00, a01, a11);
    const f32 id = SafeRcp(a11 * a00 - a01 * a01);
    s.s00 = a11 * id;
    s.s01 = -a01 * id;
    s.s11 = a00 * id;

    s.rA = QuatRotate(p.sa.q, def.localAnchorA - s.localCentreA);
    s.rB = QuatRotate(p.sb.q, def.localAnchorB - s.localCentreB);
    s.gA = SpinPerImpulse(iA, s.rA);
    s.gB = SpinPerImpulse(iB, s.rB);
    s.pointMass = Inverse3(ColumnPointMass(mB + mA, s.gA, s.rA, s.gB, s.rB));

    f32 raw;
    const f32 twist = RevoluteTwist(qRel, s.mid, s.halfRange, raw);
    if (s.limitState != 0) {
        if (s.halfRange < 0.034906585f) {
            s.limitState = 4;
        } else if (twist > -s.halfRange) {
            if (twist < s.halfRange) {
                s.limitState = 1;
                s.limitImpulse = 0.0f;
            } else if (s.limitState != 3) {
                s.limitState = 3;
                s.limitImpulse = 0.0f;
            }
        } else if (s.limitState != 2) {
            s.limitState = 2;
            s.limitImpulse = 0.0f;
        }
    } else {
        s.limitImpulse = 0.0f;
    }

    switch (def.motorMode) {
        case MotorMode::Off:
            s.motorMass = 0.0f;
            s.maxMotor = 0.0f;
            s.motorImpulse = 0.0f;
            s.motorBias = 0.0f;
            s.motorGamma = 0.0f;
            break;
        case MotorMode::Spring: {
            const Soft soft = SoftOf(def.motorHertz, def.motorDampingRatio, s.axialMass, step.dt);
            s.motorMass = SafeRcp(soft.gamma + kAxial);
            s.motorBias = soft.biasRate * (twist - s.springTarget);
            s.motorGamma = soft.gamma;
            s.maxMotor = kFltMax;
            break;
        }
        default:
            s.motorMass = s.axialMass;
            s.maxMotor = def.maxMotorTorque;
            s.motorBias = -def.motorSpeed;
            s.motorGamma = 0.0f;
            break;
    }

    if (step.warmStarting) {
        const f32 r = step.dtRatio;
        s.linearImpulse = s.linearImpulse * r;
        s.swingImpulse = s.swingImpulse * r;
        s.limitImpulse *= r;
        s.motorImpulse *= r;
        const Vec4 L = s.linearImpulse;
        p.sa.v = p.sa.v - L * mA;
        p.sa.w = p.sa.w - Mul(s.gA, L);
        p.sb.v = L * mB + p.sb.v;
        p.sb.w = Mul(s.gB, L) + p.sb.w;
        const Vec4 swing = s.j0 * s.swingImpulse.x + s.j1 * s.swingImpulse.y;
        ApplyAngular(p, swing);
        const f32 axial = s.limitImpulse + s.motorImpulse;
        p.sa.w = p.sa.w - s.iAaxis * axial;
        p.sb.w = s.iBaxis * axial + p.sb.w;
    } else {
        s.linearImpulse = Vec4{};
        s.swingImpulse = Vec4{};
        s.motorImpulse = 0.0f;
        s.limitImpulse = 0.0f;
    }
}

void SolveRevolute(Joint& joint, Pair p, const StepContext& step) {
    Joint::Revolute& s = joint.revolute;
    {
        const f32 maxImpulse = step.dt * s.maxMotor;
        const f32 cdot = Dot3(p.sb.w - p.sa.w, s.axis);
        const f32 lambda = ((cdot + s.motorBias) + s.motorImpulse * s.motorGamma) * s.motorMass;
        const f32 old = s.motorImpulse;
        const f32 wanted = old - lambda;
        s.motorImpulse = wanted >= -maxImpulse ? std::min(maxImpulse, wanted) : -maxImpulse;
        const f32 d = s.motorImpulse - old;
        p.sa.w = p.sa.w - s.iAaxis * d;
        p.sb.w = p.sb.w + s.iBaxis * d;
    }
    if (s.limitState >= 2) {
        f32 impulse = -(Dot3(p.sb.w - p.sa.w, s.axis) * s.axialMass);
        const f32 old = s.limitImpulse;
        if (s.limitState == 4) {
            s.limitImpulse = impulse + old;
        } else if (s.limitState == 2) {
            s.limitImpulse = std::max(old + impulse, 0.0f);
            impulse = s.limitImpulse - old;
        } else if (s.limitState == 3) {
            s.limitImpulse = std::min(old + impulse, 0.0f);
            impulse = s.limitImpulse - old;
        }
        p.sb.w = p.sb.w + s.iBaxis * impulse;
        p.sa.w = p.sa.w - s.iAaxis * impulse;
    }
    {
        const Vec4 dw = p.sb.w - p.sa.w;
        const f32 n0 = -Dot3(s.j0, dw);
        const f32 n1 = -Dot3(s.j1, dw);
        const f32 l0 = n1 * s.s01 + n0 * s.s00;
        const f32 l1 = n1 * s.s11 + n0 * s.s01;
        s.swingImpulse = s.swingImpulse + Vec4{l0, l1, 0.0f, 0.0f};
        ApplyAngular(p, s.j0 * l0 + s.j1 * l1);
    }
    SolvePointRow(p, s.pointMass, s.rA, s.rB, s.gA, s.gB, s.linearImpulse);
}

void SolveRevolutePosition(Joint& joint, Pair p) {
    Joint::Revolute& s = joint.revolute;
    const JointDef& def = joint.def;
    if (s.limitState != 0) {
        const Vec4 qAf = QuatProduct(p.sa.q, def.localFrameA);
        const Vec4 qRel = QuatProduct(Conj(qAf), QuatProduct(p.sb.q, def.localFrameB));
        f32 raw;
        const f32 twist = RevoluteTwist(qRel, s.mid, s.halfRange, raw);
        const Vec4 a = QuatRotate(qAf, constants::kUnitZ);
        const Vec4 aA = QuatRotate(p.sa.q, Mul(p.a.invInertia, QuatInvRotate(p.sa.q, a)));
        const Vec4 aB = QuatRotate(p.sb.q, Mul(p.b.invInertia, QuatInvRotate(p.sb.q, a)));
        const f32 invK = SafeRcp(Dot3(aB + aA, a));
        constexpr f32 kMaxCorrection = 0.52359879f;
        constexpr f32 kSlop = 0.034906585f;
        f32 C = 0.0f;
        if (s.limitState == 4) {
            // The raw angle, neither centred on the range nor wrapped.
            C = std::clamp(raw, -kMaxCorrection, kMaxCorrection) * 0.2f;
        } else if (twist <= -s.halfRange) {
            C = (s.halfRange + twist) + kSlop;
            C = C < -kMaxCorrection ? -kMaxCorrection : std::min(C, 0.0f);
            C *= 0.2f;
        } else if (twist >= s.halfRange) {
            C = (twist - s.halfRange) - kSlop;
            C = C < 0.0f ? 0.0f : std::min(C, kMaxCorrection);
            C *= 0.2f;
        }
        const f32 impulse = -invK * C;
        p.sa.q = TurnWorld(p.sa.q, aA * impulse, -1.0f);
        p.sb.q = TurnWorld(p.sb.q, aB * impulse, 1.0f);
    }
    {
        const Mtx iA = WorldInertia(p.sa.q, p.a.invInertia);
        const Mtx iB = WorldInertia(p.sb.q, p.b.invInertia);
        const Vec4 qAf = QuatProduct(p.sa.q, def.localFrameA);
        const Vec4 qRel = QuatProduct(Conj(qAf), QuatProduct(p.sb.q, def.localFrameB));
        Vec4 j0, j1;
        SwingJacobian(qAf, qRel, j0, j1);
        f32 a00, a01, a11;
        SwingMass(Add3(iB, iA), j0, j1, a00, a01, a11);
        const f32 id = SafeRcp(a11 * a00 - a01 * a01);
        const f32 c0 = -qRel.x, c1 = -qRel.y;
        const f32 l0 = (a11 * c0 - a01 * c1) * id;
        const f32 l1 = (c1 * a00 - c0 * a01) * id;
        // Applied through the Jacobian from the step's start, as the engine does.
        const Vec4 w = s.j0 * l0 + s.j1 * l1;
        p.sa.q = TurnWorld(p.sa.q, Mul(iA, w), -1.0f);
        p.sb.q = TurnWorld(p.sb.q, Mul(iB, w), 1.0f);
    }
    CorrectPoint(p, def.localAnchorA - s.localCentreA, def.localAnchorB - s.localCentreB);
}

// -- shoulder (type 7) ---------------------------------------------------------------------

constexpr f32 kLimitSlop = 0.034906585f;          ///< 2 degrees
constexpr f32 kMaxLimitCorrection = 0.52359879f;  ///< 30 degrees
constexpr f32 kSwingSingular = 2.9670599f;        ///< past 170 degrees the twist is undefined

/// The swing: the angle between the frames' z axes, and the unit axis it turns about.
f32 SwingAngle(const Vec4& qAf, const Vec4& qBf, Vec4& axis) {
    const Vec4 zA = QuatRotate(qAf, constants::kUnitZ);
    const Vec4 zB = QuatRotate(qBf, constants::kUnitZ);
    axis = Cross3(zA, zB);
    const f32 lengthSquared = LengthSquared3(axis);
    f32 y = 0.0f;
    if (lengthSquared > kTiny) {
        y = std::sqrt(lengthSquared);
        axis = axis * (1.0f / y);
    }
    return Atan2(y, (zA.y * zB.y + zA.x * zB.x) + zA.z * zB.z);
}

/// The twist about frame A's z, wrapped to [-pi, pi], and the (not unit) axis its rate is
/// measured along.
f32 ShoulderTwist(const Vec4& qAf, const Vec4& qBf, Vec4& axis) {
    const Vec4 qR = QuatProduct(Conj(qAf), qBf);
    const f32 a = Atan2(qR.z, qR.w);
    f32 twist = a + a;
    if (twist < -kPi) {
        twist += kTwoPi;
    } else if (twist > kPi) {
        twist += -kTwoPi;
    }
    const Vec4 u = (Cross3(Xyz(qR), constants::kUnitZ) + constants::kUnitZ * qR.w) * qR.w +
                   Xyz(qR) * qR.z;
    axis = QuatRotate(qAf, u) * SafeRcp(qR.z * qR.z + qR.w * qR.w);
    return twist;
}

/// A body's inverse inertia applied to a world vector at orientation `q`, through its local one.
Vec4 LocalInertia(const Vec4& q, const Mtx& local, const Vec4& v) {
    return QuatRotate(q, Mul(local, QuatInvRotate(q, v)));
}

void InitShoulder(Joint& joint, Pair p, const StepContext& step) {
    Joint::Shoulder& s = joint.shoulder;
    const JointDef& def = joint.def;
    const f32 h = step.dt;
    const Mtx& iA = p.sa.invInertiaWorld;
    const Mtx& iB = p.sb.invInertiaWorld;
    s.localCentreA = p.a.localCentre;
    s.localCentreB = p.b.localCentre;

    if (def.motorMode == MotorMode::Off) {
        s.motorMass = Mtx{};
        s.motorBias = Vec4{};
        s.motorImpulse = Vec4{};
        s.maxMotor = 0.0f;
        s.motorGamma = Vec4{};
    } else {
        const Mtx k = Add3(iA, iB);
        s.motorMass = Inverse3(k);
        if (def.motorMode != MotorMode::Spring) {
            s.motorBias = QuatRotate(p.sa.q, s.motorVelocity) * -1.0f;
            s.maxMotor = def.maxMotorTorque;
            s.motorGamma = Vec4{};
        } else {
            Vec4 qRel = QuatProduct(Conj(p.sa.q), p.sb.q);
            const Vec4 t = s.motorTarget;
            if ((qRel.x * t.x + qRel.y * t.y) + (qRel.z * t.z + qRel.w * t.w) < 0.0f) {
                qRel = qRel * -1.0f;
            }
            const Vec4 e = QuatProduct(t - qRel, Conj(qRel)) * 2.0f;
            const Vec4 error = QuatRotate(p.sa.q, Xyz(e));
            Mtx softened = k;
            for (i32 i = 0; i < 3; ++i) {
                const Soft soft = SoftOf(def.motorHertz, def.motorDampingRatio,
                                         (&s.motorMass.c[i].x)[i], h);
                (&s.motorGamma.x)[i] = soft.gamma;
                (&s.motorBias.x)[i] = -(&error.x)[i] * soft.biasRate;
                (&softened.c[i].x)[i] += soft.gamma;
            }
            s.motorGamma.w = 0.0f;
            s.motorBias.w = 0.0f;
            s.motorMass = Inverse3(softened);
            s.maxMotor = kFltMax;
        }
    }

    const Vec4 qAf = QuatProduct(p.sa.q, def.localFrameA);
    const Vec4 qBf = QuatProduct(p.sb.q, def.localFrameB);
    Vec4 swingAxis;
    const f32 swing = SwingAngle(qAf, qBf, swingAxis);

    if (s.limitState == 0) {
        s.twistImpulse = 0.0f;
    } else {
        const u8 old = s.limitState;
        Vec4 twistAxis;
        const f32 twist = ShoulderTwist(qAf, qBf, twistAxis);
        bool rebuild = true;
        // Negated as the engine's (0x1434B74BF), so NaN limits lock the twist.
        if (!(std::abs(def.upper - def.lower) >= 0.06981317f)) {
            s.limitState = 4;
        } else if (twist <= def.lower) {
            if (old != 2) {
                s.limitState = 2;
                s.twistImpulse = 0.0f;
            }
        } else if (twist < def.upper) {
            s.limitState = 1;
            s.twistImpulse = 0.0f;
            rebuild = false;
        } else if (old != 3) {
            s.limitState = 3;
            s.twistImpulse = 0.0f;
        }
        // Near the singularity the axis and mass keep the previous values.
        if (rebuild && swing < kSwingSingular) {
            s.twistAxis = twistAxis;
            s.iAtwist = Mul(iA, twistAxis);
            s.iBtwist = Mul(iB, twistAxis);
            s.twistMass = SafeRcp(Dot3(s.iBtwist + s.iAtwist, twistAxis));
        }
    }

    if (swing < joint.coneAngle) {
        s.swingState = 1;
        s.swingImpulse = 0.0f;
    } else {
        if (s.swingState != 3) {
            s.swingState = 3;
            s.swingImpulse = 0.0f;
        }
        s.swingAxis = swingAxis;
        s.iBswing = Mul(iB, swingAxis);
        s.iAswing = Mul(iA, swingAxis);
        s.swingMass = SafeRcp(Dot3(s.iBswing + s.iAswing, swingAxis));
    }

    s.rA = QuatRotate(p.sa.q, def.localAnchorA - s.localCentreA);
    s.rB = QuatRotate(p.sb.q, def.localAnchorB - s.localCentreB);
    s.gA = SpinPerImpulse(iA, s.rA);
    s.gB = SpinPerImpulse(iB, s.rB);
    s.pointMass = Inverse3(ColumnPointMass(p.b.invMass + p.a.invMass, s.gA, s.rA, s.gB, s.rB));

    if (step.warmStarting) {
        const f32 r = step.dtRatio;
        s.linearImpulse = s.linearImpulse * r;
        s.motorImpulse = s.motorImpulse * r;
        s.twistImpulse *= r;
        s.swingImpulse *= r;
        const Vec4 P = s.linearImpulse;
        p.sa.v = p.sa.v - P * p.a.invMass;
        p.sa.w = p.sa.w - (Mul(iA, s.motorImpulse) + Mul(s.gA, P));
        p.sa.w = p.sa.w - (s.iAtwist * s.twistImpulse + s.iAswing * s.swingImpulse);
        p.sb.v = P * p.b.invMass + p.sb.v;
        p.sb.w = (Mul(iB, s.motorImpulse) + Mul(s.gB, P)) + p.sb.w;
        p.sb.w = (s.iBtwist * s.twistImpulse + s.iBswing * s.swingImpulse) + p.sb.w;
    } else {
        s.linearImpulse = Vec4{};
        s.motorImpulse = Vec4{};
        s.twistImpulse = 0.0f;
        s.swingImpulse = 0.0f;
    }
}

void SolveShoulder(Joint& joint, Pair p, const StepContext& step) {
    Joint::Shoulder& s = joint.shoulder;
    {
        const f32 maxImpulse = s.maxMotor * step.dt;
        const Vec4 old = s.motorImpulse;
        const Vec4 cdot = ((p.sb.w - p.sa.w) + s.motorBias) + old * s.motorGamma;
        Vec4 impulse = Mul(s.motorMass, cdot) * -1.0f + old;
        const f32 lengthSquared = LengthSquared3(impulse);
        if (maxImpulse * maxImpulse < lengthSquared) {
            // The clamp estimates: rsqrtps and one Newton step, as the weld's does.
            impulse = (impulse * ClampScale(lengthSquared)) * maxImpulse;
        }
        s.motorImpulse = impulse;
        ApplyAngular(p, impulse - old);
    }
    if (s.limitState >= 2) {
        f32 impulse = -s.twistMass * Dot3(p.sb.w - p.sa.w, s.twistAxis);
        const f32 old = s.twistImpulse;
        if (s.limitState == 4) {
            s.twistImpulse = impulse + old;
        } else if (s.limitState == 2) {
            s.twistImpulse = std::max(old + impulse, 0.0f);
            impulse = s.twistImpulse - old;
        } else if (s.limitState == 3) {
            s.twistImpulse = std::min(old + impulse, 0.0f);
            impulse = s.twistImpulse - old;
        }
        p.sb.w = p.sb.w + s.iBtwist * impulse;
        p.sa.w = p.sa.w - s.iAtwist * impulse;
    }
    if (s.swingState == 3) {
        const f32 cdot = Dot3(p.sb.w - p.sa.w, s.swingAxis);
        const f32 old = s.swingImpulse;
        s.swingImpulse = std::min(-s.swingMass * cdot + old, 0.0f);
        const f32 impulse = s.swingImpulse - old;
        p.sb.w = p.sb.w + s.iBswing * impulse;
        p.sa.w = p.sa.w - s.iAswing * impulse;
    }
    SolvePointRow(p, s.pointMass, s.rA, s.rB, s.gA, s.gB, s.linearImpulse);
}

void SolveShoulderPosition(Joint& joint, Pair p) {
    Joint::Shoulder& s = joint.shoulder;
    const JointDef& def = joint.def;
    const Mtx& lA = p.a.invInertia;
    const Mtx& lB = p.b.invInertia;

    if (s.limitState != 0) {
        const Vec4 qAf = QuatProduct(p.sa.q, def.localFrameA);
        const Vec4 qBf = QuatProduct(p.sb.q, def.localFrameB);
        Vec4 swingAxis;
        if (SwingAngle(qAf, qBf, swingAxis) < kSwingSingular) {
            Vec4 axis;
            const f32 twist = ShoulderTwist(qAf, qBf, axis);
            const Vec4 iAa = LocalInertia(p.sa.q, lA, axis);
            const Vec4 iBa = LocalInertia(p.sb.q, lB, axis);
            const f32 mass = SafeRcp(Dot3(iBa + iAa, axis));
            f32 C = 0.0f;
            if (s.limitState == 4) {
                // Equal limits drive the twist to zero, wherever the range sits.
                C = std::clamp(twist, -kMaxLimitCorrection, kMaxLimitCorrection);
            } else if (twist <= def.lower) {
                C = (twist - def.lower) + kLimitSlop;
                C = C < -kMaxLimitCorrection ? -kMaxLimitCorrection : std::min(C, 0.0f);
            } else if (twist >= def.upper) {
                C = (twist - def.upper) - kLimitSlop;
                C = C < 0.0f ? 0.0f : std::min(C, kMaxLimitCorrection);
            }
            const f32 impulse = -mass * (C * 0.2f);
            p.sa.q = TurnWorld(p.sa.q, iAa * impulse, -1.0f);
            p.sb.q = TurnWorld(p.sb.q, iBa * impulse, 1.0f);
        }
    }
    {
        const Vec4 qAf = QuatProduct(p.sa.q, def.localFrameA);
        const Vec4 qBf = QuatProduct(p.sb.q, def.localFrameB);
        Vec4 axis;
        const f32 swing = SwingAngle(qAf, qBf, axis);
        if (swing >= joint.coneAngle) {
            const Vec4 iAa = LocalInertia(p.sa.q, lA, axis);
            const Vec4 iBa = LocalInertia(p.sb.q, lB, axis);
            const f32 mass = SafeRcp(Dot3(iBa + iAa, axis));
            f32 C = (swing - joint.coneAngle) - kLimitSlop;
            C = C >= 0.0f ? std::min(C, kMaxLimitCorrection) : 0.0f;
            const f32 impulse = -mass * (C * 0.2f);
            p.sa.q = TurnWorld(p.sa.q, iAa * impulse, -1.0f);
            p.sb.q = TurnWorld(p.sb.q, iBa * impulse, 1.0f);
        }
    }
    CorrectPoint(p, Xyz(def.localAnchorA - s.localCentreA),
                 Xyz(def.localAnchorB - s.localCentreB));
}

// -- spherical (type 8) --------------------------------------------------------------------

void InitSpherical(Joint& joint, Pair p, const StepContext& step) {
    Joint::Spherical& s = joint.spherical;
    const JointDef& def = joint.def;
    const Mtx& iA = p.sa.invInertiaWorld;
    const Mtx& iB = p.sb.invInertiaWorld;
    s.rA = QuatRotate(p.sa.q, def.localAnchorA - p.a.localCentre);
    s.rB = QuatRotate(p.sb.q, def.localAnchorB - p.b.localCentre);
    s.linearMass = Inverse3(PointMass(p.b.invMass + p.a.invMass, s.rA, iA, s.rB, iB));
    if (def.frictionTorque <= 0.0f) {
        s.angularImpulse = Vec4{};
    } else {
        s.angularMass = Inverse3(Add3(iA, iB));
    }
    if (step.warmStarting) {
        s.linearImpulse = s.linearImpulse * step.dtRatio;
        s.angularImpulse = s.angularImpulse * step.dtRatio;
        const Vec4 P = s.linearImpulse;
        p.sa.v = p.sa.v - P * p.a.invMass;
        p.sa.w = p.sa.w - Mul(iA, Cross3(s.rA, P) + s.angularImpulse);
        p.sb.v = P * p.b.invMass + p.sb.v;
        p.sb.w = Mul(iB, Cross3(s.rB, P) + s.angularImpulse) + p.sb.w;
    } else {
        s.linearImpulse = Vec4{};
        s.angularImpulse = Vec4{};
    }
}

void SolveSpherical(Joint& joint, Pair p, const StepContext& step) {
    Joint::Spherical& s = joint.spherical;
    const Vec4 P = PointImpulse(s.linearMass, p, s.rA, s.rB);
    ApplyPoint(p, P, s.rA, s.rB);
    s.linearImpulse = P + s.linearImpulse;

    const f32 friction = joint.def.frictionTorque;
    if (friction > 0.0f) {
        const f32 maxImpulse = friction * step.dt;
        const Vec4 old = s.angularImpulse;
        Vec4 impulse = Mul(s.angularMass, (p.sb.w - p.sa.w) * -1.0f) + old;
        const f32 lengthSquared = LengthSquared3(impulse);
        if (maxImpulse * maxImpulse < lengthSquared && lengthSquared > kTiny) {
            impulse = (impulse * (1.0f / std::sqrt(lengthSquared))) * maxImpulse;
        }
        s.angularImpulse = impulse;
        ApplyAngular(p, impulse - old);
    }
}

void SolveSphericalPosition(Joint& joint, Pair p) {
    CorrectPoint(p, Xyz(joint.def.localAnchorA - p.a.localCentre),
                 Xyz(joint.def.localAnchorB - p.b.localCentre));
}

// -- weld (type 9) -------------------------------------------------------------------------

/// A body's share of the soft angular clamp: the trace of its inertia, or none when static.
bool InertiaTrace(const Body& body, f32& trace) {
    if (body.type != BodyType::Dynamic) {
        return false;
    }
    trace = (body.inertia.c[0].x + body.inertia.c[1].y) + body.inertia.c[2].z;
    return true;
}

void InitWeld(Joint& joint, Pair p, const StepContext& step) {
    Joint::Weld& s = joint.weld;
    const JointDef& def = joint.def;
    const f32 h = step.dt;
    const Mtx& iA = p.sa.invInertiaWorld;
    const Mtx& iB = p.sb.invInertiaWorld;
    s.localCentreA = p.a.localCentre;
    s.localCentreB = p.b.localCentre;

    const Mtx angularSum = Add3(iA, iB);
    s.angularMass = Inverse3(angularSum);
    if (def.angularHertz > 0.0f) {
        const Vec4 C = AngularError(QuatProduct(p.sa.q, def.localFrameA),
                                    QuatProduct(p.sb.q, def.localFrameB)) *
                       -1.0f;
        const Vec4 diagonal{s.angularMass.c[0].x, s.angularMass.c[1].y, s.angularMass.c[2].z,
                            0.0f};
        Mtx softened = angularSum;
        for (i32 i = 0; i < 3; ++i) {
            const Soft soft =
                SoftOf(def.angularHertz, def.angularDampingRatio, (&diagonal.x)[i], h);
            (&s.angularGamma.x)[i] = soft.gamma;
            (&s.angularBias.x)[i] = (&C.x)[i] * soft.biasRate;
            (&softened.c[i].x)[i] += soft.gamma;
        }
        s.angularMass = Inverse3(softened);

        // At most a quarter turn's worth of impulse per step, sized by the lighter body.
        f32 tA = 0.0f, tB = 0.0f;
        const bool hasA = InertiaTrace(p.a, tA);
        const bool hasB = InertiaTrace(p.b, tB);
        f32 limit = kFltMax;
        if (hasA || hasB) {
            const f32 trace = hasA && hasB ? std::min(tA, tB) : (hasA ? tA : tB);
            limit = (step.invDt * trace) * 0.78539819f;
        }
        s.maxAngular = limit;
        s.maxAngularSquared = limit * limit;
        if (s.maxAngularSquared <= kTiny) {
            s.maxAngular = kFltMax;
            s.maxAngularSquared = kFltMax;
        }
    } else {
        s.angularGamma = Vec4{};
        s.angularBias = Vec4{};
        s.maxAngular = kFltMax;
        s.maxAngularSquared = kFltMax;
    }

    s.rA = QuatRotate(p.sa.q, def.localAnchorA - s.localCentreA);
    s.rB = QuatRotate(p.sb.q, def.localAnchorB - s.localCentreB);
    const Mtx linearK = ColumnPointMass(p.a.invMass + p.b.invMass, SpinPerImpulse(iA, s.rA), s.rA,
                                        SpinPerImpulse(iB, s.rB), s.rB);
    s.linearMass = Inverse3(linearK);
    if (def.linearHertz <= 0.0f) {
        s.linearGamma = Vec4{};
        s.linearBias = Vec4{};
    } else {
        const Vec4 C = (p.sb.c - p.sa.c) + (s.rB - s.rA);
        const Vec4 diagonal{s.linearMass.c[0].x, s.linearMass.c[1].y, s.linearMass.c[2].z, 0.0f};
        Mtx softened = linearK;
        for (i32 i = 0; i < 3; ++i) {
            const Soft soft =
                SoftOf(def.linearHertz, def.linearDampingRatio, (&diagonal.x)[i], h);
            (&s.linearGamma.x)[i] = soft.gamma;
            (&s.linearBias.x)[i] = soft.biasRate * (&C.x)[i];
            (&softened.c[i].x)[i] += soft.gamma;
        }
        s.linearMass = Inverse3(softened);
    }

    if (step.warmStarting) {
        s.linearImpulse = s.linearImpulse * step.dtRatio;
        s.angularImpulse = s.angularImpulse * step.dtRatio;
        const Vec4 P = s.linearImpulse;
        p.sa.v = p.sa.v - P * p.a.invMass;
        p.sa.w = p.sa.w - Mul(iA, s.angularImpulse + Cross3(s.rA, P));
        p.sb.v = P * p.b.invMass + p.sb.v;
        p.sb.w = Mul(iB, s.angularImpulse + Cross3(s.rB, P)) + p.sb.w;
    } else {
        s.linearImpulse = Vec4{};
        s.angularImpulse = Vec4{};
    }
}

void SolveWeld(Joint& joint, Pair p) {
    Joint::Weld& s = joint.weld;
    {
        const Vec4 old = s.angularImpulse;
        const Vec4 cdot = ((p.sb.w - p.sa.w) + s.angularBias) + s.angularGamma * old;
        Vec4 impulse = Mul(s.angularMass, cdot) * -1.0f + old;
        const f32 lengthSquared = LengthSquared3(impulse);
        if (s.maxAngularSquared < lengthSquared) {
            impulse = (impulse * ClampScale(lengthSquared)) * s.maxAngular;
        }
        s.angularImpulse = impulse;
        ApplyAngular(p, impulse - old);
    }
    {
        const Vec4 cdot =
            (((((Cross3(p.sb.w, s.rB) + p.sb.v) - p.sa.v) - Cross3(p.sa.w, s.rA)) +
              s.linearBias) +
             s.linearImpulse * s.linearGamma);
        const Vec4 P = Mul(s.linearMass, cdot) * -1.0f;
        ApplyPoint(p, P, s.rA, s.rB);
        s.linearImpulse = P + s.linearImpulse;
    }
}

void SolveWeldPosition(Joint& joint, Pair p) {
    Joint::Weld& s = joint.weld;
    const JointDef& def = joint.def;
    // Only an exactly rigid half is corrected here; a soft one is left to its spring.
    if (!(def.angularHertz != 0.0f)) {
        const Mtx iA = WorldInertia(p.sa.q, p.a.invInertia);
        const Mtx iB = WorldInertia(p.sb.q, p.b.invInertia);
        const Vec4 rhs = AngularError(QuatProduct(p.sa.q, def.localFrameA),
                                      QuatProduct(p.sb.q, def.localFrameB));
        const Vec4 lambda = Solve3(Add3(iB, iA), rhs);
        p.sa.q = TurnWorld(p.sa.q, Mul(iA, lambda), -1.0f);
        p.sb.q = TurnWorld(p.sb.q, Mul(iB, lambda), 1.0f);
    }
    if (!(def.linearHertz != 0.0f)) {
        CorrectPoint(p, Xyz(def.localAnchorA - s.localCentreA),
                     Xyz(def.localAnchorB - s.localCentreB));
    }
}

}  // namespace

Joint MakeJoint(const JointDef& def) {
    Joint joint;
    joint.def = def;
    joint.bodyA = def.bodyA;
    joint.bodyB = def.bodyB;
    joint.collideConnected = def.collideConnected;
    switch (def.kind) {
        case JointKind::Shoulder:
            joint.coneAngle = def.coneAngle >= kMinConeAngle
                                  ? (def.coneAngle <= kMaxConeAngle ? def.coneAngle
                                                                    : kMaxConeAngle)
                                  : kMinConeAngle;
            joint.shoulder.limitState = def.enableLimit ? 1 : 0;
            break;
        case JointKind::Revolute: {
            // The engine's tests are `jb`/`jnb` (0x1434986E0, 0x143498701): a NaN lower becomes
            // -2pi and a NaN upper the lower bound, so the negated forms here.
            f32 lower = def.lower;
            if (!(lower >= -kMaxRevoluteAngle)) {
                lower = -kMaxRevoluteAngle;
            } else if (lower > kMaxRevoluteAngle) {
                lower = kMaxRevoluteAngle;
            }
            f32 upper = def.upper;
            if (!(upper >= lower)) {
                upper = lower;
            } else if (upper > kMaxRevoluteAngle) {
                upper = kMaxRevoluteAngle;
            }
            joint.def.lower = lower;
            joint.def.upper = upper;
            joint.revolute.halfRange = (upper - lower) * 0.5f;
            joint.revolute.mid = (upper + lower) * 0.5f;
            joint.revolute.limitState = def.enableLimit ? 1 : 0;
            break;
        }
        case JointKind::Prismatic:
            joint.prismatic.limitState = def.enableLimit ? 1 : 0;
            break;
        default: break;
    }
    return joint;
}

void SetSpringTarget(Joint& joint, const Vec4& qA, const Vec4& qB) {
    switch (joint.def.kind) {
        case JointKind::Revolute: {
            const Vec4 qRel = QuatProduct(Conj(QuatProduct(qA, joint.def.localFrameA)),
                                          QuatProduct(qB, joint.def.localFrameB));
            f32 raw;
            joint.revolute.springTarget =
                RevoluteTwist(qRel, joint.revolute.mid, joint.revolute.halfRange, raw);
            break;
        }
        case JointKind::Shoulder:
            joint.shoulder.motorTarget = QuatProduct(Conj(qA), qB);
            break;
        default: break;
    }
}

JointSolver::JointSolver(const Vector<Body>& bodies, const Vector<IslandJoint>& joints,
                         const SolverData& data)
    : bodies_(&bodies), joints_(joints), data_(&data) {
    const StepContext& step = *data.step;
    for (IslandJoint& ij : joints_) {
        Joint& j = *ij.joint;
        const Pair p{bodies[static_cast<usize>(j.bodyA)], bodies[static_cast<usize>(j.bodyB)],
                     (*data.bodies)[static_cast<usize>(ij.indexA)],
                     (*data.bodies)[static_cast<usize>(ij.indexB)]};
        switch (j.def.kind) {
            case JointKind::Position: InitPosition(j, p, step, ij.touching); break;
            case JointKind::Distance: InitDistance(j, p, step); break;
            case JointKind::Mouse: InitMouse(j, p, step); break;
            case JointKind::Prismatic: InitPrismatic(j, p, step); break;
            case JointKind::Revolute: InitRevolute(j, p, step); break;
            case JointKind::Shoulder: InitShoulder(j, p, step); break;
            case JointKind::Spherical: InitSpherical(j, p, step); break;
            case JointKind::Weld: InitWeld(j, p, step); break;
            default: break;
        }
    }
}

void JointSolver::SolveVelocityConstraints() {
    const StepContext& step = *data_->step;
    for (IslandJoint& ij : joints_) {
        Joint& j = *ij.joint;
        const Pair p{(*bodies_)[static_cast<usize>(j.bodyA)],
                     (*bodies_)[static_cast<usize>(j.bodyB)],
                     (*data_->bodies)[static_cast<usize>(ij.indexA)],
                     (*data_->bodies)[static_cast<usize>(ij.indexB)]};
        switch (j.def.kind) {
            case JointKind::Position: SolvePosition(j, p); break;
            case JointKind::Distance: SolveDistance(j, p); break;
            case JointKind::Mouse: SolveMouse(j, p, step); break;
            case JointKind::Prismatic: SolvePrismatic(j, p, step); break;
            case JointKind::Revolute: SolveRevolute(j, p, step); break;
            case JointKind::Shoulder: SolveShoulder(j, p, step); break;
            case JointKind::Spherical: SolveSpherical(j, p, step); break;
            case JointKind::Weld: SolveWeld(j, p); break;
            default: break;
        }
    }
}

void JointSolver::SolvePositionConstraints() {
    for (IslandJoint& ij : joints_) {
        Joint& j = *ij.joint;
        const Pair p{(*bodies_)[static_cast<usize>(j.bodyA)],
                     (*bodies_)[static_cast<usize>(j.bodyB)],
                     (*data_->bodies)[static_cast<usize>(ij.indexA)],
                     (*data_->bodies)[static_cast<usize>(ij.indexB)]};
        switch (j.def.kind) {
            case JointKind::Distance: SolveDistancePosition(j, p); break;
            case JointKind::Prismatic: SolvePrismaticPosition(j, p); break;
            case JointKind::Revolute: SolveRevolutePosition(j, p); break;
            case JointKind::Shoulder: SolveShoulderPosition(j, p); break;
            case JointKind::Spherical: SolveSphericalPosition(j, p); break;
            case JointKind::Weld: SolveWeldPosition(j, p); break;
            default: break;
        }
    }
}

}  // namespace snowball
