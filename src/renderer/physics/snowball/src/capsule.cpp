#include "snowball/capsule.h"

#include "snowball/math.h"
#include "snowball/transform.h"

#include <cmath>

namespace snowball {

f32 Volume(const Capsule& c) {
    const f32 r2 = c.radius * c.radius;
    const f32 length = std::sqrt(LengthSquared3(c.p2 - c.p1));
    const f32 cylinder = (r2 * constants::kPi.x) * length;
    const f32 caps =
        (((constants::kTwo.x * constants::kTwoPi.x) * constants::kOneThird.x) * r2) * c.radius;
    return cylinder + caps;
}

MassProperties ComputeMass(const Capsule& c, f32 density, const Vec4& about) {
    const Vec4 d = c.p2 - c.p1;
    const f32 lengthSquared = LengthSquared3(d);
    const f32 length = std::sqrt(lengthSquared);
    // No guard on the length, as in the engine: a zero-length capsule's axis below is NaN, which
    // takes the half-turn branch, and the tensor comes out a sphere's.

    const f32 r2 = c.radius * c.radius;
    // Each cap is a true hemisphere, (2pi/3) r^3 rho, so the mass is exactly density times
    // Volume(). 2014 dropped the pi from the caps; modern Domino restored it. The association
    // of every term below is the modern build's.
    const f32 cylinderMass = (length * density) * (r2 * 3.1415927f);
    const f32 capMass = (r2 * c.radius) * (density * 2.0943952f);
    const f32 mass = (capMass + capMass) + cylinderMass;

    // Local diagonal, built with the capsule lying along +Y; the two caps are folded into one
    // term each (0.8 = 2 * 2/5, 0.51875 = 2 * 83/320).
    const f32 axial = ((cylinderMass * 0.5f) * r2) + ((r2 * capMass) * 0.80000001f);
    // A hemisphere's centroid is 3r/8 from its flat face, which sits L/2 from the centre.
    const f32 capOffset = (length * 0.5f) + (c.radius * 0.375f);
    const f32 transverse =
        (((capOffset + capOffset) * (capOffset * capMass)) + ((r2 * capMass) * 0.51875001f)) +
        ((((length * length) * 0.083333336f) + (r2 * 0.25f)) * cylinderMass);

    // The rotation that carries +Y onto the segment, via the half-vector trick: for unit `u` and
    // `v`, `h = normalize(u + v)` bisects them, and `(cross(u, v), dot(u, v))` built from the
    // bisector is the half-angle quaternion. `h` is left unnormalised here and the quaternion is
    // normalised instead, which is the same rotation and one square root cheaper. Both
    // normalisations are true divides, as in dmCapsule::ComputeMass (WoW 0x1434BDF80).
    const Vec4 axis = d * (1.0f / length);
    const Vec4 h = (axis + constants::kUnitY) * constants::kOneHalf;
    const Vec4 cross = Cross3(constants::kUnitY, h);
    Vec4 q{cross.x, cross.y, cross.z, Dot3(constants::kUnitY, h)};

    const f32 qLengthSquared = (q.x * q.x + q.y * q.y) + (q.z * q.z + q.w * q.w);
    if (qLengthSquared > 5.684342e-12f) {
        q = q * (1.0f / std::sqrt(qLengthSquared));
    } else {
        // `axis` within a few millionths of `-Y`: the bisector vanishes and the rotation is a half
        // turn about any axis perpendicular to Y. The general perpendicular-picking logic, fed
        // the constant +Y reference, always lands on this one answer, so the whole choice is
        // folded down to a single literal -- there is no live branch to take here.
        q = Vec4{0.0f, 0.0f, -1.0f, 0.0f};
    }

    const Vec4 centre = (c.p1 + c.p2) * constants::kOneHalf;

    // `R diag(transverse, axial, transverse) R^T`, the lower triangle mirrored.
    Mtx local;
    local.c[0] = {transverse, 0.0f, 0.0f, 0.0f};
    local.c[1] = {0.0f, axial, 0.0f, 0.0f};
    local.c[2] = {0.0f, 0.0f, transverse, 0.0f};
    const Mtx inertia = Sandwich(SolverRotation(q), local);

    // Parallel axis onto `about`, in dmSphere::ComputeMass's order as dmCapsule::ComputeMass
    // (WoW 0x1434BDF80) ends.
    MassProperties out;
    out.inertia.c[0] = inertia.c[0];
    out.inertia.c[1] = inertia.c[1];
    out.inertia.c[2] = inertia.c[2];
    ShiftInertia(out.inertia, centre - about, mass);
    out.centre = centre;
    out.mass = mass;
    return out;
}

}  // namespace snowball
