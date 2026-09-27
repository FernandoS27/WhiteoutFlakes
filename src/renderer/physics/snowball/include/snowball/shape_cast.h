//===----------------------------------------------------------------------===//
// snowball/shape_cast.h -- sweeping a shape into one fixture's shape.
//
// Diablo IV's world cast (0x141A3E950) is a ray cast that can carry a shape: convex vertices
// with a rotation and a radius, or just a radius. Each fixture shape answers with its own
// routine, transcribed here from D4 in the engine's arithmetic order: closed forms for spheres
// and capsules, plane clipping for a ray into a polytope, a one-sided triple-product test for a
// ray into a triangle, and a GJK ray cast for everything that carries a shape or a radius. Tree
// meshes and height fields walk their triangles in D4's order, which decides exact ties. The
// world walk that feeds them is Scene::ShapeCast.
//===----------------------------------------------------------------------===//
#pragma once

#include <span>

#include "snowball/common_types.h"
#include "snowball/heightfield.h"
#include "snowball/polytope.h"
#include "snowball/transform.h"
#include "snowball/tree_mesh.h"
#include "snowball/vec.h"

namespace snowball {

/// The most vertices a swept shape may carry: the engine's GJK cast keeps 64 per side on its
/// stack, unchecked. A cast shape with more is refused. The fixture side is any hull (up to 85
/// vertices under the edge limit), where D4 overruns the array (V12) and Snowball casts normally.
inline constexpr i32 kMaxCastVertices = 64;

/// A cast as one shape's routine sees it: the segment, how far along it to look, and what is
/// swept along it.
struct CastInput {
    Vec4 p1{};
    Vec4 p2{};
    f32 maxFraction{1.0f};
    /// The swept shape's vertices, local to `rotation` and placed at `p1`. Empty for a ray or
    /// a swept sphere.
    std::span<const Vec4> vertices;
    Vec4 rotation{constants::kQuatIdentity};
    f32 radius{0.0f};
    /// A cast that starts inside reports a hit at fraction 0 instead of nothing.
    bool reportInitialOverlap{false};
};

struct CastHit {
    Vec4 point{};
    Vec4 normal{};
    f32 fraction{0.0f};
};

/// @brief The GJK ray cast (D4 0x141A51E50, WoW 12.1 0x1434C2FA0): convex `b` at `xfB`, swept
/// by `translation`, against convex `a` at `xfA`. Both radii are floored at 0.01 and the cast
/// stops with the cores that far apart less 0.01 (within 0.00125). The point lies on A's
/// rounded surface, the normal points from A toward B. `b` has at most kMaxCastVertices; `a`
/// any number.
bool GjkCast(std::span<const Vec4> a, f32 radiusA, const Transform& xfA,
             std::span<const Vec4> b, f32 radiusB, const Transform& xfB,
             const Vec4& translation, f32 maxFraction, bool reportInitialOverlap, CastHit& out);

/// @brief A sphere fixture (D4 0x141A5EB70). A ray or swept sphere is solved in closed form
/// against radius `R + r`; the reported point is on the fixture's own surface.
bool CastSphere(const Vec4& centre, f32 radius, const Transform& xf, const CastInput& in,
                CastHit& out);

/// @brief A capsule fixture (D4 0x141A5F0C0), the side in closed form and the caps as spheres.
bool CastCapsule(const Vec4& p1, const Vec4& p2, f32 radius, const Transform& xf,
                 const CastInput& in, CastHit& out);

/// @brief A polytope fixture (D4 0x141A533E0): a ray (radius at most 0.005) clips the face
/// planes; anything with a shape or a radius runs the GJK cast against the hull and 0.01.
bool CastPolytope(const Polytope& polytope, const Transform& xf, const CastInput& in,
                  CastHit& out);

/// @brief One triangle in its own frame (D4 0x141A60120). A ray is one-sided; the GJK cast a
/// swept shape takes is not.
bool CastTriangle(const Vec4& v1, const Vec4& v2, const Vec4& v3, const CastInput& in,
                  CastHit& out);

/// @brief A tree mesh's triangles, with `in` and the answer in the mesh's own frame (D4
/// 0x141A571C0). Nodes are culled by their box grown by `inflate` (the swept shape's reach) and
/// a segment/box test with no slop, and walked near child first; each hit clips the rest, so
/// the nearest wins and an exact tie goes to the triangle met last. `mask` is ANDed with the
/// nodes' and triangles' own. `triangle` receives the index hit.
bool CastMesh(const MeshData& mesh, const CastInput& in, const Vec4& inflate, u16 mask,
              CastHit& out, i32& triangle);

/// @brief A height field's triangles, in its own frame (D4 0x141A5A800, cell 0x141A5B3D0): the
/// cells are walked by a DDA of the swept footprint's leading edge, each step visiting the strip
/// of cells back to its trailing edge, and each cell is culled as a mesh node is before its two
/// triangles are cast. A segment reaching more than 16384 cells off the grid is walked only
/// from where its footprint comes within that margin, where D4 steps through every cell.
bool CastHeightField(const HeightField& field, const CastInput& in, const Vec4& inflate,
                     CastHit& out, i32& triangle);

}  // namespace snowball
