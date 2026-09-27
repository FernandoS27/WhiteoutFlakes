#include "snowball/solver.h"

#include <algorithm>
#include <cmath>

#include "snowball/scene.h"
#include "snowball/alloc.h"

namespace snowball {
namespace {

constexpr f32 kTiny = 1.1754944e-35f;

/// The engine's guarded reciprocal: a true divide, and zero for anything within `kTiny` of zero.
f32 SafeRcp(f32 x) { return std::abs(x) > kTiny ? 1.0f / x : 0.0f; }

/// `M * v` with the columns summed in the engine's order.
Vec4 Mul(const Mtx& m, const Vec4& v) { return (m.c[1] * v.y + m.c[0] * v.x) + m.c[2] * v.z; }

Vec4 Normalize4(const Vec4& q) {
    const f32 lengthSquared = (q.x * q.x + q.y * q.y) + (q.z * q.z + q.w * q.w);
    return q * (1.0f / std::sqrt(lengthSquared));
}

/// `q * (t, 0)`: a body-frame angular displacement applied to an orientation, summed as
/// dmContactSolver::SolvePositionConstraints does (WoW 0x1434CBE50) -- q's t.y column, then
/// t.x's, then t.z's.
Vec4 QuatTimesVector(const Vec4& q, const Vec4& t) {
    const Vec4 x{q.w, q.z, -q.y, -q.x};
    const Vec4 y{-q.z, q.w, q.x, -q.y};
    const Vec4 z{q.y, -q.x, q.w, -q.z};
    return (y * t.y + x * t.x) + z * t.z;
}

/// Scale `v` onto the circle of radius `limit` if it lies outside it, as the velocity pass
/// does (WoW 0x1434CB680): one Newton step on the reciprocal square root, then `(v * r) *
/// limit`. The step starts from the correctly rounded `1/sqrt`, which is the estimate the
/// reference oracle executes for RSQRTPS; the hardware estimate differs by vendor.
Vec4 ClampLength(const Vec4& v, f32 limit) {
    const f32 lengthSquared = LengthSquared3(v);
    if (limit * limit < lengthSquared && kTiny < lengthSquared) {
        const f32 r = 1.0f / std::sqrt(lengthSquared);
        const f32 refined = (0.5f - (r * r) * (lengthSquared * 0.5f)) * r + r;
        return (v * refined) * limit;
    }
    return v;
}

f32 HertzOf(const Fixture& f) { return f.def.softContactHertz; }
f32 DampingOf(const Fixture& f) { return f.def.softContactDampingRatio; }

/// `(IA + IB)^-1` by cofactors, the rows stored as columns the way the setup writes them.
Mtx InvertSymmetric(const Mtx& m) {
    const Vec4 r0 = Cross3(m.c[1], m.c[2]);
    const Vec4 r1 = Cross3(m.c[2], m.c[0]);
    const Vec4 r2 = Cross3(m.c[0], m.c[1]);
    const f32 inv = SafeRcp(Dot3(r0, m.c[0]));
    const Vec4 a = r0 * inv;
    const Vec4 b = r1 * inv;
    const Vec4 c = r2 * inv;
    Mtx out;
    out.c[0] = {a.x, b.x, c.x, 0.0f};
    out.c[1] = {a.y, b.y, c.y, 0.0f};
    out.c[2] = {a.z, b.z, c.z, 0.0f};
    return out;
}

}  // namespace

Mtx WorldInverseInertia(const Vec4& q, const Mtx& local) { return Sandwich(SolverRotation(q), local); }

ContactSolver::ContactSolver(const Vector<Body>& bodies, const Vector<Fixture>& fixtures,
                             const Vector<IslandContact>& contacts, const SolverData& data)
    : bodies_(data.bodies) {
    const StepContext& step = *data.step;
    Vector<SolverBody>& sb = *data.bodies;
    for (const IslandContact& ic : contacts) {
        Contact& contact = *ic.contact;
        const Body& a = bodies[static_cast<usize>(contact.bodyA)];
        const Body& b = bodies[static_cast<usize>(contact.bodyB)];
        const Fixture& fa = fixtures[static_cast<usize>(contact.fixtureA)];
        const Fixture& fb = fixtures[static_cast<usize>(contact.fixtureB)];

        // Which pairs are soft, and how soft.
        bool soft = false;
        f32 hertz = 10.0f;
        f32 zeta = 0.7f;
        if (a.type == BodyType::Dynamic && b.type == BodyType::Dynamic) {
            soft = b.mass * 10.0f < a.mass || a.mass * 10.0f < b.mass;
        } else if (a.type == BodyType::Kinematic) {
            hertz = HertzOf(fb);
            zeta = DampingOf(fb);
            soft = 0.0f < hertz;
        } else if (b.type == BodyType::Kinematic) {
            hertz = HertzOf(fa);
            zeta = DampingOf(fa);
            soft = 0.0f < hertz;
        }

        SolverBody& sa = sb[static_cast<usize>(ic.indexA)];
        SolverBody& sbB = sb[static_cast<usize>(ic.indexB)];
        Vec4 vA = sa.v;
        Vec4 wA = sa.w;
        Vec4 vB = sbB.v;
        Vec4 wB = sbB.w;

        for (Manifold& manifold : contact.manifolds) {
            if (manifold.count <= 0) {
                continue;
            }
            Constraint c;
            c.manifold = &manifold;
            c.indexA = ic.indexA;
            c.indexB = ic.indexB;
            c.invMassA = a.invMass;
            c.invMassB = b.invMass;
            c.massA = a.mass;
            c.massB = b.mass;
            c.invIA = sa.invInertiaWorld;
            c.invIB = sbB.invInertiaWorld;
            c.localInvIA = a.invInertia;
            c.localInvIB = b.invInertia;
            c.normal = manifold.normal;
            c.count = manifold.count;
            // A soft pair is solved as a spring in the velocity pass alone: setup writes it no
            // position points (WoW 0x1434C9F20), and the position pass walks none.
            c.positionCount = soft ? 0 : manifold.count;
            const Vec4 n = c.normal;
            const f32 mAB = c.invMassB + c.invMassA;

            Vec4 patch{};
            for (i32 j = 0; j < c.count; ++j) {
                const ManifoldPoint& mp = manifold.points[static_cast<usize>(j)];
                Point& p = c.points[j];
                PositionPoint& pp = c.positionPoints[j];
                const Vec4 rA = mp.point - a.sweep.c;
                const Vec4 rB = mp.point - b.sweep.c;
                pp.localA = QuatInvRotate(a.sweep.q, rA);
                pp.localB = QuatInvRotate(b.sweep.q, rB);
                pp.separation = mp.separation;
                patch = patch + mp.point;

                p.rAxN = Cross3(rA, n);
                p.rBxN = Cross3(rB, n);
                p.iArAxN = Mul(c.invIA, p.rAxN);
                p.iBrBxN = Mul(c.invIB, p.rBxN);
                const f32 kA = Dot3(p.iArAxN, p.rAxN);
                const f32 kB = Dot3(p.iBrBxN, p.rBxN);
                const f32 k = (mAB + kA) + kB;
                p.normalMass = SafeRcp(k);

                f32 softBias = 0.0f;
                if (soft) {
                    const f32 omega = hertz * 6.2831855f;
                    const f32 kh = ((omega * p.normalMass) * omega) * step.dt;
                    const f32 denominator =
                        (((p.normalMass * 2.0f) * zeta) * omega + kh) * step.dt;
                    p.gamma = SafeRcp(denominator);
                    softBias = std::fmax(mp.separation, -0.25f) * (p.gamma * kh);
                    p.bias = softBias;
                    p.normalMass = SafeRcp(p.gamma + k);
                }
                pp.mass = SafeRcp(((kB + c.invMassB) * c.massB) + ((kA + c.invMassA) * c.massA));

                // Restitution, from the velocities the bodies arrived with.
                const Vec4 relative =
                    ((Cross3(b.angularVelocity, rB) + b.linearVelocity) - a.linearVelocity) -
                    Cross3(a.angularVelocity, rA);
                const f32 vn = Dot3(relative, n);
                if (vn + kVelocityThreshold < 0.0f) {
                    p.bias = vn * contact.restitution + softBias;
                }

                if (step.warmStarting) {
                    p.impulse = mp.normalImpulse * step.dtRatio;
                    const Vec4 impulse = n * p.impulse;
                    vA = vA - impulse * c.invMassA;
                    wA = wA - p.iArAxN * p.impulse;
                    vB = vB + impulse * c.invMassB;
                    wB = wB + p.iBrBxN * p.impulse;
                }
            }

            // Friction acts at the patch centre, in a tangent basis built from the normal.
            patch = patch * (1.0f / static_cast<f32>(c.count));
            const Vec4 rA = patch - a.sweep.c;
            const Vec4 rB = patch - b.sweep.c;
            const Vec4 seed = std::abs(n.y) > 0.5f ? Vec4{n.y, -n.x, 0.0f, 0.0f}
                                                   : Vec4{n.z, 0.0f, -n.x, 0.0f};
            c.tangent1 = seed * (1.0f / std::sqrt(LengthSquared3(seed)));
            c.tangent2 = Cross3(n, c.tangent1);
            c.rAxT1 = Cross3(rA, c.tangent1);
            c.rBxT1 = Cross3(rB, c.tangent1);
            c.rAxT2 = Cross3(rA, c.tangent2);
            c.rBxT2 = Cross3(rB, c.tangent2);
            c.iArAxT1 = Mul(c.invIA, c.rAxT1);
            c.iBrBxT1 = Mul(c.invIB, c.rBxT1);
            c.iArAxT2 = Mul(c.invIA, c.rAxT2);
            c.iBrBxT2 = Mul(c.invIB, c.rBxT2);
            const f32 k11 = (Dot3(c.iArAxT1, c.rAxT1) + mAB) + Dot3(c.iBrBxT1, c.rBxT1);
            const f32 k22 = (Dot3(c.iArAxT2, c.rAxT2) + mAB) + Dot3(c.iBrBxT2, c.rBxT2);
            const f32 k12 = Dot3(c.iArAxT2, c.rAxT1) + Dot3(c.iBrBxT2, c.rBxT1);
            const f32 invDet = SafeRcp(k22 * k11 - k12 * k12);
            c.k11 = invDet * k22;
            c.k12 = -invDet * k12;
            c.k22 = invDet * k11;
            c.twistMass = SafeRcp(Dot3(Mul(c.invIB, n), n) + Dot3(Mul(c.invIA, n), n));

            f32 spread = 0.0f;
            for (i32 j = 0; j < c.count; ++j) {
                spread = spread + LengthSquared3(manifold.points[static_cast<usize>(j)].point - patch);
            }
            const f32 radius = std::sqrt(spread * (1.0f / static_cast<f32>(c.count)));
            c.friction = contact.friction;
            c.twistFriction = (c.friction * 0.5f) * radius;
            c.rollingResistance = contact.rollingResistance;
            if (0.0f < c.rollingResistance) {
                Mtx sum;
                for (i32 k = 0; k < 3; ++k) {
                    sum.c[k] = c.invIB.c[k] + c.invIA.c[k];
                }
                c.rollingMass = InvertSymmetric(sum);
            }

            if (step.warmStarting) {
                c.frictionImpulse[0] = Dot3(manifold.frictionImpulse, c.tangent1) * step.dtRatio;
                c.frictionImpulse[1] = Dot3(manifold.frictionImpulse, c.tangent2) * step.dtRatio;
                c.twistImpulse = manifold.twistImpulse * step.dtRatio;
                c.rollingImpulse = manifold.rollingImpulse * step.dtRatio;
                const Vec4 impulse =
                    c.tangent2 * c.frictionImpulse[1] + c.tangent1 * c.frictionImpulse[0];
                const Vec4 twist = n * c.twistImpulse;
                vA = vA - impulse * c.invMassA;
                vB = vB + impulse * c.invMassB;
                const Vec4 angularA =
                    ((c.rAxT2 * c.frictionImpulse[1] + c.rAxT1 * c.frictionImpulse[0]) + twist) +
                    c.rollingImpulse;
                const Vec4 angularB =
                    ((c.rBxT2 * c.frictionImpulse[1] + c.rBxT1 * c.frictionImpulse[0]) + twist) +
                    c.rollingImpulse;
                wA = wA - Mul(c.invIA, angularA);
                wB = wB + Mul(c.invIB, angularB);
            }
            constraints_.push_back(c);
        }
        sa.v = vA;
        sa.w = wA;
        sbB.v = vB;
        sbB.w = wB;
    }
}

void ContactSolver::SolveVelocityConstraints() {
    Vector<SolverBody>& sb = *bodies_;
    for (Constraint& c : constraints_) {
        SolverBody& sa = sb[static_cast<usize>(c.indexA)];
        SolverBody& sbB = sb[static_cast<usize>(c.indexB)];
        Vec4 vA = sa.v;
        Vec4 wA = sa.w;
        Vec4 vB = sbB.v;
        Vec4 wB = sbB.w;
        const Vec4 n = c.normal;

        f32 totalNormal = 0.0f;
        for (i32 j = 0; j < c.count; ++j) {
            totalNormal = totalNormal + c.points[j].impulse;
        }

        // Rolling resistance.
        {
            const Vec4 old = c.rollingImpulse;
            const Vec4 wanted = Mul(c.rollingMass, wA - wB) + old;
            c.rollingImpulse = ClampLength(wanted, c.rollingResistance * totalNormal);
            const Vec4 delta = c.rollingImpulse - old;
            wA = wA - Mul(c.invIA, delta);
            wB = Mul(c.invIB, delta) + wB;
        }

        // Friction: a 2x2 block at the patch centre, clamped to a circle.
        {
            const Vec4 dv = vB - vA;
            const f32 vt1 = (Dot3(dv, c.tangent1) + Dot3(wB, c.rBxT1)) - Dot3(wA, c.rAxT1);
            const f32 vt2 = (Dot3(dv, c.tangent2) + Dot3(wB, c.rBxT2)) - Dot3(wA, c.rAxT2);
            const f32 lambda1 = -(c.k11 * vt1 + c.k12 * vt2);
            const f32 lambda2 = -(c.k22 * vt2 + c.k12 * vt1);
            const Vec4 old{c.frictionImpulse[0], c.frictionImpulse[1], 0.0f, 0.0f};
            const Vec4 wanted = Vec4{lambda1, lambda2, 0.0f, 0.0f} + old;
            const Vec4 clamped = ClampLength(wanted, c.friction * totalNormal);
            c.frictionImpulse[0] = clamped.x;
            c.frictionImpulse[1] = clamped.y;
            const f32 d1 = clamped.x - old.x;
            const f32 d2 = clamped.y - old.y;
            const Vec4 impulse = c.tangent2 * d2 + c.tangent1 * d1;
            vB = vB + impulse * c.invMassB;
            vA = vA - impulse * c.invMassA;
            wA = wA - (c.iArAxT2 * d2 + c.iArAxT1 * d1);
            wB = (c.iBrBxT2 * d2 + c.iBrBxT1 * d1) + wB;
        }

        // Twist about the normal.
        {
            const f32 spin = Dot3(wB - wA, n);
            const f32 limit = c.twistFriction * totalNormal;
            const f32 old = c.twistImpulse;
            const f32 wanted = -c.twistMass * spin + old;
            const f32 capped = wanted < limit ? wanted : limit;
            c.twistImpulse = -limit > capped ? -limit : capped;
            const f32 delta = c.twistImpulse - old;
            wA = wA - Mul(c.invIA, n * delta);
            wB = Mul(c.invIB, n * delta) + wB;
        }

        // Normal impulses, point by point. The relative velocity is combined lane by lane
        // before the lanes are summed, y first.
        for (i32 j = 0; j < c.count; ++j) {
            Point& p = c.points[j];
            const Vec4 lanes = ((vB - vA) * n + wB * p.rBxN) - wA * p.rAxN;
            const f32 vn = ((lanes.y + lanes.x) + lanes.z) + p.bias;
            const f32 raw = (vn + p.gamma * p.impulse) * -p.normalMass + p.impulse;
            const f32 wanted = raw > 0.0f ? raw : 0.0f;
            const f32 delta = wanted - p.impulse;
            p.impulse = wanted;
            const Vec4 impulse = n * delta;
            vB = vB + impulse * c.invMassB;
            vA = vA - impulse * c.invMassA;
            wA = wA - p.iArAxN * delta;
            wB = wB + p.iBrBxN * delta;
        }
        sa.v = vA;
        sa.w = wA;
        sbB.v = vB;
        sbB.w = wB;
    }
}

bool ContactSolver::SolvePositionConstraints(f32 baumgarte) {
    constexpr f32 kSlop = 0.005f;
    Vector<SolverBody>& sb = *bodies_;
    f32 minSeparation = 0.0f;
    for (Constraint& c : constraints_) {
        SolverBody& sa = sb[static_cast<usize>(c.indexA)];
        SolverBody& sbB = sb[static_cast<usize>(c.indexB)];
        Vec4 cA = sa.c;
        Vec4 qA = sa.q;
        Vec4 cB = sbB.c;
        Vec4 qB = sbB.q;
        const f32 moveA = c.invMassA * c.massA;
        const f32 moveB = c.invMassB * c.massB;
        // The local inverse tensors come pre-scaled by the mass, column by column.
        Mtx scaledA;
        Mtx scaledB;
        for (i32 k = 0; k < 3; ++k) {
            scaledA.c[k] = c.localInvIA.c[k] * c.massA;
            scaledB.c[k] = c.localInvIB.c[k] * c.massB;
        }
        for (i32 j = 0; j < c.positionCount; ++j) {
            const PositionPoint& pp = c.positionPoints[j];
            const Vec4 rA = QuatRotate(qA, pp.localA);
            const Vec4 rB = QuatRotate(qB, pp.localB);
            const f32 separation = Dot3((rB + cB) - (rA + cA), c.normal) + pp.separation;
            minSeparation = std::min(minSeparation, separation);
            const f32 correction = std::min((separation + kSlop) * baumgarte, 0.0f);
            if (!(correction < 0.0f)) {
                continue;
            }
            const Vec4 impulse = c.normal * (-pp.mass * correction);
            cA = cA - impulse * moveA;
            const Vec4 turnA = Mul(scaledA, QuatInvRotate(qA, Cross3(rA, impulse)));
            qA = Normalize4(qA - QuatTimesVector(qA, turnA) * 0.5f);
            cB = cB + impulse * moveB;
            const Vec4 turnB = Mul(scaledB, QuatInvRotate(qB, Cross3(rB, impulse)));
            qB = Normalize4(QuatTimesVector(qB, turnB) * 0.5f + qB);
        }
        sa.c = cA;
        sa.q = qA;
        sbB.c = cB;
        sbB.q = qB;
    }
    return -(0.5f * kSlop + kSlop) <= minSeparation;
}

void ContactSolver::StoreImpulses() {
    for (Constraint& c : constraints_) {
        for (i32 j = 0; j < c.count; ++j) {
            c.manifold->points[static_cast<usize>(j)].normalImpulse = c.points[j].impulse;
        }
        c.manifold->frictionImpulse =
            c.tangent2 * c.frictionImpulse[1] + c.tangent1 * c.frictionImpulse[0];
        c.manifold->twistImpulse = c.twistImpulse;
        c.manifold->rollingImpulse = c.rollingImpulse;
    }
}

}  // namespace snowball
