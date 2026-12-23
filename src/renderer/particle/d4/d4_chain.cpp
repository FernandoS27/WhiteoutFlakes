#include "renderer/particle/d4/d4_chain.h"

#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kTiny = 0.000001f;

f32 Length(const Vector3f& v) {
    return std::sqrt((v.y * v.y + v.x * v.x) + v.z * v.z);
}

// The game's clamp: a NaN lands on the low end.
f32 Within(f32 x, f32 limit) {
    return x >= -limit ? std::fmin(x, limit) : -limit;
}

// @p v cut to @p max when it is longer.
void CutTo(Vector3f& v, f32 max) {
    const f32 len = Length(v);
    if (!(len > max))
        return;
    if (len > kTiny) {
        const f32 k = 1.0f / len;
        v = {v.x * k, v.y * k, v.z * k};
    }
    v = {v.x * max, v.y * max, v.z * max};
}

// The world's one fixture: does a sphere at @p at touch it, its place before
// the step moves it (`sub_141A8C7B0`'s strict test, on a level triangle).
bool TouchesGround(const Vector3f& at, f32 radius) {
    return at.z * at.z < radius * radius;
}

// A touching mass moving into the ground: its speed along the surface loses the
// friction, the rest is thrown back, and one that already lay on it rolls to a
// stop. The mass is not pushed out.
void Collide(PointMass& m, bool lay, const ChainPhysics& ph) {
    constexpr Vector3f n{0.0f, 0.0f, 1.0f};
    const f32 vn = (m.vel.x * n.x + m.vel.y * n.y) + n.z * m.vel.z;
    if (!(vn < 0.0f))
        return;
    const f32 slide = 1.0f - ph.friction;
    m.vel = {(m.vel.x - n.x * vn) * slide - (n.x * vn) * ph.restitution,
             (m.vel.y - n.y * vn) * slide - (n.y * vn) * ph.restitution,
             (m.vel.z - n.z * vn) * slide - (n.z * vn) * ph.restitution};
    if (lay) {
        const f32 k = 1.0f - ph.rollingResistance;
        m.vel = {m.vel.x * k, m.vel.y * k, m.vel.z * k};
    }
    m.touching = true;
}

// `VerletChain_Integrate` (0x140DBAAD0).
void Integrate(std::span<PointMass> masses, const ChainPhysics& ph, const ChainWorld& w, f32 dt) {
    Vector3f base{0.0f, 0.0f, 0.0f};
    if (ph.flags & 0x40000u)
        base = {ph.airBuoyancy * 0.0f, ph.airBuoyancy * 0.0f, ph.airBuoyancy};
    if (ph.flags & 4u)
        base.z = base.z - ph.gravityMultiplier * 9.8000002f;
    const auto draw = [&](const DrawRange& r) {
        return r.delta != 0.0f && w.rng ? w.rng->NextUnit() * r.delta + r.min : r.min;
    };
    for (PointMass& m : masses) {
        if (!(m.invMass > kTiny))
            continue;
        Vector3f a = base;
        if (ph.flags & 0x4000u) {
            const f32 x = draw(ph.randomAccel), y = draw(ph.randomAccel), z = draw(ph.randomAccel);
            a = {x + a.x, y + a.y, z + a.z};
        }
        if (ph.dragCoeff > 0.0f) {
            Vector3f v = m.vel;
            if (ph.flags & 8u)
                v = {v.x - w.wind.x, v.y - w.wind.y, v.z - w.wind.z};
            const f32 len = Length(v);
            if (len > 0.00050000002f) {
                const f32 k = 1.0f / len;
                // At most what stops it within the step.
                const f32 drag = std::fmin((m.invMass * ph.dragCoeff) * (len * len), len) / dt;
                a = {a.x - (v.x * k) * drag, a.y - (v.y * k) * drag, a.z - (v.z * k) * drag};
            }
        }
        if (ph.flags & 0x100u)
            CutTo(a, ph.accelerationMax);
        m.vel = {a.x * dt + m.vel.x, a.y * dt + m.vel.y, a.z * dt + m.vel.z};
        const bool lay = m.touching;
        m.touching = false;
        if (w.collides && TouchesGround(m.pos, w.radius))
            Collide(m, lay, ph);
        if (ph.flags & 0x200u)
            CutTo(m.vel, ph.speedMax);
        constexpr f32 kMax = 3.4028235e38f;
        m.pos = {Within(m.vel.x * dt + m.pos.x, kMax), Within(m.vel.y * dt + m.pos.y, kMax),
                 Within(m.vel.z * dt + m.pos.z, kMax)};
    }
}

// `VerletChain_SolveConstraints` (0x140DBB450): one pass; the sum of the
// corrections is what stops the passes.
f32 Solve(std::span<PointMass> masses, std::span<const ChainConstraint> constraints) {
    f32 sum = 0.0f;
    for (const ChainConstraint& c : constraints) {
        PointMass& a = masses[static_cast<usize>(c.a)];
        PointMass& b = masses[static_cast<usize>(c.b)];
        const f32 wa = a.invMass, wb = b.invMass;
        if (wa < kTiny && wb < kTiny)
            continue;
        f32 r = 0.0f;
        const Vector3f d{b.pos.x - a.pos.x, b.pos.y - a.pos.y, b.pos.z - a.pos.z};
        const f32 len = Length(d);
        if (len >= kTiny) {
            const f32 den = (wa + wb) * len;
            if (den > kTiny) {
                r = (len - c.rest) / den;
                const Vector3f m{d.x * r, d.y * r, d.z * r};
                a.pos = {wa * m.x + a.pos.x, m.y * wa + a.pos.y, m.z * wa + a.pos.z};
                b.pos = {b.pos.x - wb * m.x, b.pos.y - m.y * wb, b.pos.z - m.z * wb};
            }
        } else {
            // Stacked: half the rest each way along a's velocity, or up, and
            // without the masses.
            r = c.rest * 0.5f;
            if (c.rest > kTiny) {
                Vector3f dir{0.0f, 0.0f, 0.001f};
                const f32 speed = Length(a.vel);
                if (speed > kTiny) {
                    const f32 k = 1.0f / speed;
                    dir = {a.vel.x * k, a.vel.y * k, a.vel.z * k};
                }
                const Vector3f m{dir.x * r, dir.y * r, dir.z * r};
                a.pos = {m.x + a.pos.x, m.y + a.pos.y, m.z + a.pos.z};
                b.pos = {b.pos.x - m.x, b.pos.y - m.y, b.pos.z - m.z};
            }
        }
        sum = sum + r;
    }
    return sum;
}

} // namespace

bool ChainStep(std::span<PointMass> masses, std::span<const ChainConstraint> constraints, const ChainPhysics& physics,
               const ChainWorld& world, f32 dt) {
    // Without a mass it is not stepped, so it is awake for the first one.
    if (masses.empty())
        return true;
    for (PointMass& m : masses)
        m.prev = m.pos;
    Integrate(masses, physics, world, dt);
    i32 left = physics.maxIterations;
    f32 err = 0.0f;
    do {
        err = Solve(masses, constraints);
        for (PointMass& m : masses)
            m.pos = {Within(m.pos.x, 100000.0f), Within(m.pos.y, 100000.0f), Within(m.pos.z, 100000.0f)};
    } while (--left > 0 && std::fabs(err) > 0.1f);
    const f32 perSecond = 1.0f / dt;
    f32 moving = 0.0f;
    for (PointMass& m : masses) {
        m.vel = {(m.pos.x - m.prev.x) * perSecond, (m.pos.y - m.prev.y) * perSecond,
                 (m.pos.z - m.prev.z) * perSecond};
        moving = moving + ((m.vel.x * m.vel.x + m.vel.y * m.vel.y) + m.vel.z * m.vel.z);
    }
    return (physics.flags & 2u) != 0 || !(moving <= 9.9999997e-5f);
}

} // namespace whiteout::flakes::renderer::particle::d4
