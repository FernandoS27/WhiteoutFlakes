//===----------------------------------------------------------------------===//
// snowball/tree_mesh.h -- an arbitrary triangle mesh behind a baked BVH.
//
// The other half of world collision. Where a height field is a grid whose triangles are
// arithmetic, this is an authored mesh: explicit vertices, explicit topology, and a bounding
// volume hierarchy to find the few triangles a query touches.
//
// **The tree is baked, not built.** `Create` adopts three spans out of the asset and computes
// nothing, because the hierarchy is produced offline by the content pipeline. The node
// encoding is therefore a fixed asset format the traversal must consume exactly as stored,
// while `BuildTree` is a convenience for meshes that arrive without a tree and is free to
// choose its strategy. A host that has its own baked trees should feed them straight in.
//
// This is modern Domino's format: 32-byte nodes with float bounds, 32-byte triangles carrying a
// mask, one uniform scale and no vertex offset. 2014's quantised int16 nodes are gone. The mask
// is the change with teeth: it is ANDed with the colliding fixture's category bits (and a
// query's own mask), so it now decides which fixtures a triangle collides with, not only which
// rays it stops.
//===----------------------------------------------------------------------===//
#pragma once

#include <span>

#include "snowball/common_types.h"
#include "snowball/raycast.h"
#include "snowball/transform.h"
#include "snowball/triangle.h"
#include "snowball/alloc.h"

namespace snowball {

/// One node of the baked hierarchy, exactly as the asset stores it.
///
/// `payload` means different things by node kind, which is why it is one field: on a leaf it is
/// the first triangle index, on an interior node it is the distance **in nodes** to the right
/// child. The left child is always the next node, so it needs no storage.
struct MeshNode {
    f32 lower[3]{};
    f32 upper[3]{};
    i32 payload{0};
    u16 mask{0xFFFF};     ///< the OR of the masks below; a query sharing no bit skips the subtree
    u8 axis{0};           ///< split axis, read only by the ray cast to visit the near side first
    u8 triangleCount{0};  ///< triangles in this leaf; zero means an interior node

    bool IsLeaf() const { return triangleCount != 0; }
};

/// A triangle's topology: three corners, and the far corner of each neighbour. `-1` marks an
/// open edge, and unlike a height field a mesh really can have them -- which is what makes
/// `hasAdjacent` a variable rather than a constant on this side.
struct MeshTriangle {
    i32 vertex[3]{-1, -1, -1};
    i32 adjacent[3]{-1, -1, -1};
    u16 material{0};
    u16 flags{0};

    /// ANDed with the colliding fixture's category bits and with a ray's or query's mask; a
    /// triangle sharing no bit is skipped by all three.
    u16 mask{0xFFFF};
};

/// The asset side: everything a mesh needs, none of it owned.
struct MeshData {
    std::span<const MeshNode> nodes;
    std::span<const Vec4> vertices;
    std::span<const MeshTriangle> triangles;

    /// The traversal stack is a fixed 128 entries, and this baked figure is what gets checked
    /// against that limit -- the descent never tracks its own depth.
    i32 treeDepth{0};
};

class TreeMesh {
public:
    /// @brief Adopt a baked mesh at a uniform `scale`.
    ///
    /// Refuses (returns false and stays empty) a mesh whose indices leave their arrays, whose
    /// adjacency is below -1, whose vertices are not all finite, whose nodes point outside the
    /// node array, nest deeper than the fixed traversal stack or are not a tree (a node reached
    /// from two parents, `payload == 1` included), or a scale that is not positive and finite.
    /// Mirroring is not supported: a host mirrors the vertices itself. The traversal trusts the
    /// asset, so this is where it is checked.
    bool Create(const MeshData& data, f32 scale);

    /// @brief Rescale in place. A product `Create` would refuse leaves the scale as it was.
    void ApplyScale(f32 scale);

    i32 TriangleCount() const { return triangleCount_; }

    const MeshData& Data() const { return data_; }
    f32 Scale() const { return scale_; }
    f32 InverseScale() const { return inverseScale_; }

    /// @brief The `index`-th triangle in the mesh's frame: `vertex * scale`.
    Triangle GetTriangle(i32 index) const;

    /// @brief The same, plus adjacency, identity and material.
    Triangle GetTriangleFull(i32 index) const;

    /// @brief Append every triangle that overlaps `bounds` and shares a bit with `mask`.
    ///
    /// Two filters: the descent rejects whole subtrees on their bounds and masks, and then each
    /// triangle of a surviving leaf faces a full triangle/box separating-axis test -- the box's
    /// three axes, the face normal, and the nine edge-cross axes (with a 0.005 tolerance on the
    /// last nine). 2014 tested only the triangle's bounds. A node's bounds are tested by the
    /// sign bits of the two gaps, as the engine does, so a -0 or NaN bound meets the same nodes.
    void Query(const Aabb& bounds, u16 mask, Vector<i32>& out) const;

    /// @brief The nearest triangle a ray hits, or false.
    ///
    /// The world cast's mesh walk (`CastMesh`, D4 0x141A571C0) with nothing swept, so it answers
    /// exactly as `Scene::RayCast` does against the same mesh. Each node is rejected by a
    /// segment/box separating-axis test rather than by bounds overlap alone, which is far
    /// tighter for a long thin ray. And a node's `axis` names its split, so the child on the
    /// ray's own side is visited first and the far one is usually rejected outright by the
    /// shortened `maxFraction`; an exact tie goes to the triangle met last. A non-finite ray or
    /// transform hits nothing.
    bool RayCast(const RayCastInput& input, const Transform& xf, RayCastOutput& out) const;

    /// @brief World bounds of the root node's box, expanded by `radius`.
    ///
    /// A mesh with no nodes reports the zero box at the transform's origin, not inverted bounds,
    /// as modern Domino does (2014 reported the unit cube).
    Aabb GetAabb(const Transform& xf, f32 radius = 0.0f) const;

private:
    MeshData data_{};
    f32 scale_{1.0f};
    f32 inverseScale_{1.0f};
    i32 triangleCount_{0};
};

/// @brief Build a hierarchy over `triangles`, and fill in their adjacency.
///
/// Only the node encoding is contractual (see the header note); the strategy is a free
/// choice: median split on the widest axis, leaves of at most `kMaxLeafTriangles`. Node masks
/// are the OR of their triangles'.
///
/// Adjacency is derived by matching each directed edge against its reverse: an edge a -> b used
/// once, whose reverse b -> a is used once by another triangle, links the two, and every other
/// edge is reset to open (-1), whatever the input carried. That deliberately refuses to link an
/// edge shared by three or more faces, where there is no single neighbour to name, and one two
/// faces run the same way (a duplicate, or a neighbour wound the other way).
Vector<MeshNode> BuildTree(std::span<const Vec4> vertices,
                                Vector<MeshTriangle>& triangles);

/// A leaf holds a byte's worth of triangles; the builder keeps them small.
inline constexpr i32 kMaxLeafTriangles = 15;

}  // namespace snowball
