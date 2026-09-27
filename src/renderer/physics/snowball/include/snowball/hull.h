//===----------------------------------------------------------------------===//
// snowball/hull.h -- convex hulls as a half-edge mesh.
//
// Modern Domino's quickhull (`dmHull::Build`) followed by `dmPolytopeData::BuildEdges`, and the
// OUTPUT ORDER is the contract, not just the combinatorics: vertices keep their input order,
// faces come out newest first, and half-edges are twin pairs (`twin == e ^ 1`) in the order a
// hash map of the directed edges happens to list them, each face starting at its
// lowest-numbered half-edge. The face-clip walks those loops, so contact points come out in
// this order and a sequential solver sees it.
//
// **Faces are polygons, not triangles**: a cube is 8 vertices, 6 faces and 24 half-edges.
//===----------------------------------------------------------------------===//
#pragma once

#include <span>

#include "snowball/common_types.h"
#include "snowball/vec.h"
#include "snowball/alloc.h"

namespace snowball {

struct HalfEdge {
    i32 origin{-1};   ///< vertex this edge leaves
    i32 twin{-1};     ///< the same edge walked the other way, on the adjacent face
    i32 face{-1};
    i32 next{-1};     ///< next edge around `face`
};

struct HullFace {
    i32 firstEdge{-1};
    Vec4 normal{};
    f32 offset{0.0f};     ///< plane is dot(normal, x) == offset
};

struct Hull {
    Vector<Vec4> vertices;
    Vector<HullFace> faces;
    Vector<HalfEdge> edges;

    bool IsValid() const { return !faces.empty(); }

    /// @brief Walk a face's edge loop, returning its vertices in winding order.
    Vector<i32> FaceVertices(i32 face) const;
};

/// Every index in a cooked polytope is a byte, so a hull must have fewer than these many
/// vertices, faces and edges (twin pairs); the builder refuses one that would not fit.
inline constexpr i32 kHullVertexLimit = 255;
inline constexpr i32 kHullFaceLimit = 256;
inline constexpr i32 kHullEdgeLimit = 128;

/// @brief The convex hull of a point cloud, cooked as `dmHull::Build` does.
///
/// Returns an empty hull when the input encloses no volume -- fewer than four distinct points,
/// or all of them collinear or coplanar. That is a real answer, not a failure: a degenerate
/// hull has no volume and weighs nothing, and the caller has to decide what that means.
///
/// A cloud whose bounding box is thinner than 0.02 on any axis is refused as well, and so is
/// one with any coordinate that is not finite, where the engine faults. Points are welded
/// first: a point is dropped when it is closer than max(1e-5 x the cloud's extent, 0.005) to
/// an earlier kept point on every axis -- a per-axis box, the extent taken per axis too, so a
/// cloud 2000 units wide welds points up to 0.02 apart on each axis. A hull past the limits
/// above is refused, as is a cloud that would overrun the builder's fixed arena, where the
/// engine would write over its own memory. The edge limit binds first, so a cloud of more than
/// a few dozen points on a sphere needs one of:
///
/// - `maxVertices`, which caps quickhull's insertions at `maxVertices - 4`. Points left
///   outside the capped hull stay outside; it is a budget, not a fit.
/// - `simplify`, which merges faces whose normals are within 5 degrees and rebuilds the hull
///   from the merged planes (each pushed out to its farthest vertex). When that cannot finish,
///   or moves the area or volume by more than 20%, the plain hull is kept.
///
/// The one-argument form is the shipped box path: no cap beyond the point count, no merging.
Hull BuildHull(std::span<const Vec4> points, i32 maxVertices, bool simplify = false);
Hull BuildHull(std::span<const Vec4> points);

/// @brief Scale every vertex about the origin. Topology is untouched.
///
/// The trap, and it is silent: a scale of zero collapses every vertex to the origin while
/// leaving the combinatorics perfect, so the shape inspects as a valid cube that encloses no
/// volume and weighs nothing. Nothing asserts. A host adapter must default the field to 1.0.
///
/// A negative or non-finite scale empties the hull instead. Mirroring is not supported -- a
/// negative scale would reflect the vertices and leave every face facing inward -- so a host
/// that wants a mirrored shape mirrors its points before building.
void ScaleHull(Hull& hull, f32 scale);

}  // namespace snowball
