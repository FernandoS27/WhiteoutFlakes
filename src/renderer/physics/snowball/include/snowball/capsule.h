//===----------------------------------------------------------------------===//
// snowball/capsule.h -- a segment with a radius.
//===----------------------------------------------------------------------===//
#pragma once

#include "snowball/common_types.h"
#include "snowball/mass.h"
#include "snowball/vec.h"

namespace snowball {

struct Capsule {
    Vec4 p1{};
    Vec4 p2{};
    f32 radius{0.0f};
};

/// @brief pi r^2 L + (4/3) pi r^3 -- a cylinder plus two hemispherical caps.
///
/// Built from the shared constants in one fixed association,
/// `(r*r * pi) * L + (((2 * 2pi) * (1/3)) * r*r) * r`. The grouping is deliberate: any
/// reassociation can shift the last ULP, and the exact bits are part of the numeric contract.
f32 Volume(const Capsule& c);

/// @brief Mass and inertia about `about`, the origin by default.
///
/// The caps are true hemispheres, `(2pi/3) r^3 rho` each, so the mass is exactly density
/// times @ref Volume. 2014 Domino left pi off the caps and modern Domino restored it; assets
/// tuned against the old arithmetic come out heavier, which is the newest build's behaviour.
///
/// The tensor is not the textbook assembly: the local diagonal is built with
/// **+Y as the capsule axis** and then rotated by the quaternion that carries `+Y` onto
/// the segment, rather than assembled in place. Cap and cylinder are separate rigid
/// bodies joined by the parallel-axis theorem -- hemisphere transverse `0.259375 m r^2`
/// (83/320, about its own centroid) offset by `3r/8 + L/2`, cylinder `r^2/4 + L^2/12`.
///
/// A zero-length capsule is a sphere, mass and tensor alike. Nothing guards the length, as in
/// dmCapsule::ComputeMass (WoW 0x1434BDF80): the axis goes NaN, which takes the half-turn
/// branch, and the two caps make `0.4 m r^2` on the diagonal.
MassProperties ComputeMass(const Capsule& c, f32 density, const Vec4& about = Vec4{});

}  // namespace snowball
