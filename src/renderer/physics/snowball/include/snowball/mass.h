//===----------------------------------------------------------------------===//
// snowball/mass.h -- what a shape weighs and how it resists rotation.
//
// Only the values here are contractual: the computed mass, centre, and tensor feed the solver
// bit-for-bit, so the mass routines that fill this struct must not be "improved". The layout
// is not -- nothing keys off field offsets or struct size, so the ordering stays whatever
// reads best.
//===----------------------------------------------------------------------===//
#pragma once

#include "snowball/common_types.h"
#include "snowball/math.h"
#include "snowball/vec.h"

namespace snowball {

struct MassProperties {
    Mtx inertia{};      ///< symmetric, so the column/row distinction does not bite here
    Vec4 centre{};      ///< centre of mass, local space
    f32 mass{0.0f};
};

/// @brief Move a tensor about its centre of mass to a point `offset` away from it.
///
/// dmSphere::ComputeMass's association (WoW 0x1434BE4A0), which every modern shape's inertia
/// passes through on its way to the body's centre in dmBody::SetMassFromFixtures.
inline void ShiftInertia(Mtx& inertia, const Vec4& offset, f32 mass) {
    const Vec4& o = offset;
    const f32 xm = o.x * mass;
    const f32 xx = o.x * o.x;
    const f32 yy = o.y * o.y;
    const f32 zz = o.z * o.z;
    const f32 i00 = inertia.c[0].x + (zz + yy) * mass;
    const f32 i11 = inertia.c[1].y + (xx + zz) * mass;
    const f32 i22 = (xx + yy) * mass + inertia.c[2].z;
    const f32 i01 = inertia.c[0].y - o.y * xm;
    const f32 i02 = inertia.c[0].z - o.z * xm;
    const f32 i12 = inertia.c[1].z - (o.y * mass) * o.z;
    inertia.c[0] = {i00, i01, i02, 0.0f};
    inertia.c[1] = {i01, i11, i12, 0.0f};
    inertia.c[2] = {i02, i12, i22, 0.0f};
}

}  // namespace snowball
