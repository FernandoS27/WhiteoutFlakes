//===----------------------------------------------------------------------===//
// snowball/polytope.h -- a convex hull as a collidable shape.
//
// The volume is cached at construction rather than derived on demand: Volume() is not a
// computation at all, it returns the stored field. Worth knowing, because it means a polytope
// built badly reports a confident wrong number instead of failing.
//===----------------------------------------------------------------------===//
#pragma once

#include "snowball/common_types.h"
#include "snowball/hull.h"
#include "snowball/mass.h"
#include "snowball/transform.h"

namespace snowball {

/// Every polytope carries this collision margin; construction clamps to it as a minimum.
inline constexpr f32 kPolytopeMargin = 0.01f;

/// SetAsBox clamps each half extent to this before emitting corners.
inline constexpr f32 kMinBoxHalfExtent = 0.02f;

struct Polytope {
    Hull hull;
    f32 margin{kPolytopeMargin};
    f32 volume{0.0f};      ///< cached at construction, never recomputed
    Vec4 centroid{};
};

/// @brief Build a polytope from a point cloud, applying `scale` to the finished hull.
///
/// `scale` is a scale and not a margin -- passing 0 gives perfect topology enclosing no volume
/// (`ScaleHull`). A negative or non-finite scale, or a point that is not finite, gives an empty
/// hull, which a fixture refuses.
Polytope MakePolytope(std::span<const Vec4> points, f32 scale = 1.0f);
/// @brief The same through `BuildHull`'s cap and merge (`hull.h`): for a cloud the plain
/// build refuses, as the exporters' hulls are simplified to fit.
Polytope MakePolytope(std::span<const Vec4> points, i32 maxVertices, bool simplify, f32 scale = 1.0f);

/// @brief The eight corners of a box, transformed, run through the hull builder.
///
/// Deliberately not a special case: asking for a box exercises the real hull builder, which is
/// what makes a cube's 8-vertex/6-face/24-half-edge invariant worth checking at all. It refuses
/// what `MakePolytope` refuses, a negative scale among them.
Polytope MakeBox(const Vec4& halfExtents, const Transform& xf = {}, f32 scale = 1.0f);

f32 Volume(const Polytope& p);

/// @brief `dmPolytope::Scale` (WoW 0x1434BF160): every vertex times `scale` about the origin, each
/// face's plane rebuilt from its loop -- the Newell normal about the face's mean vertex -- and the
/// volume and centroid computed again. A face whose loop gives no normal keeps its plane.
void ScalePolytope(Polytope& p, f32 scale);

/// @brief Mass and inertia about `about` (the shape's origin by default), as
/// dmPolytope::ComputeMass computes them for dmBody::SetMassFromFixtures.
MassProperties ComputeMass(const Polytope& p, f32 density, const Vec4& about = Vec4{});

}  // namespace snowball
