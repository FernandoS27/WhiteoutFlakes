//===----------------------------------------------------------------------===//
// snowball/mesh_contact.h -- turning a pile of queried triangles into contacts.
//
// A body resting on terrain does not touch one triangle, it touches five or six, and every one
// of them produces its own manifold with its own normal. Handing all of those to the solver is
// what makes a body on a mesh behave differently from the same body on a box: the patches fight
// each other, and the body buzzes or catches. This is the layer that stops that.
//
// It is three ideas, in order:
//
//   * **A triangle is not a plane -- for a capsule.** The capsule collider reads the
//     neighbour across each edge: a witness normal leaning into a real neighbour is left for
//     that neighbour to report, an edge axis stands only across an open edge or a real fold,
//     and a clip point on a seam flat to within 2 degrees is dropped. The sphere and polytope
//     colliders read no adjacency at all, as WoW 12.1's do; for them the reduction below is
//     the whole of the seam handling.
//   * **Manifolds are clustered by normal, not merged.** `ReduceManifolds` runs k-means over the
//     contact normals with a 5-degree seeding threshold, so a body in a valley keeps one patch
//     per wall and a body on a flat run of triangles collapses to one. At most three clusters
//     survive, which is a hard cap and not a hint.
//   * **Each cluster is reduced to four points**, by the same deepest-then-widest rule the
//     convex path uses.
//
// Warm starting survives all of it, which is the part that is easy to lose: the accumulated
// impulse is matched across steps by *contact id*. The round shapes' ids carry the triangle
// index in their high half; a polytope's carry it only where the engine's collider writes it,
// so its face-clip points on neighbouring triangles can share an id -- as the engine's do.
//===----------------------------------------------------------------------===//
#pragma once

#include <span>

#include "snowball/common_types.h"
#include "snowball/contact.h"
#include "snowball/heightfield.h"
#include "snowball/partial_polytope.h"
#include "snowball/toi.h"
#include "snowball/tree_mesh.h"
#include "snowball/triangle.h"
#include "snowball/alloc.h"

namespace snowball {

/// Two normals within this of each other are the same patch. `cos(5 degrees)`, spelled as the
/// exact float rather than re-derived at build time, so the threshold is bit-stable.
inline constexpr f32 kClusterCosine = 0.99619472f;

/// The cluster cap, and the size of every buffer that holds one per patch.
inline constexpr i32 kMaxMeshManifolds = 3;

/// Below this the reducer stops adding points: (2cm)^2 as a squared distance, and the same
/// number again as an area.
inline constexpr f32 kReduceTolerance = 0.00039999999f;

/// The 1% margin a candidate must beat the incumbent by at every stage of point reduction. The
/// same shape of bias as the SAT's face and edge preferences, and load-bearing for the same
/// reason: it keeps a manifold from flickering between two near-equal choices.
inline constexpr f32 kReduceBias = 0.99000001f;

/// @brief Choose at most four of `points` to represent the patch `normal` faces along.
///
/// Deepest point first, then the one farthest from it, then the one farthest off that line, then
/// the one lying most outside the triangle those three make. Each stage can stop early, so this
/// returns one, two, three or four points and never zero for a non-empty input.
///
/// `manifold.normal` must be set on entry -- the last two stages measure area against it, and a
/// zero normal collapses every candidate to the same score.
void ReducePoints(Manifold& manifold, std::span<const ManifoldPoint> points);

/// @brief Cluster `fresh` by normal, reduce each cluster, and warm start against `previous`.
///
/// `meshRotation` takes a normal from the mesh's frame to the world, and exists only so the new
/// normals can be compared against old ones that are already there. Contacts are matched to a
/// previous patch by normal to within `kClusterCosine`, an old patch may be claimed once, and a
/// new patch that matches nothing starts cold.
Vector<Manifold> ReduceManifolds(std::span<const Manifold> fresh,
                                      std::span<const Manifold> previous,
                                      const Vec4& meshRotation);

/// What the contact layer needs of a mesh: triangles by index, and "which triangles" for a
/// box. Height fields and tree meshes both answer it, and neither knows about the other.
///
/// Two triangle accessors on purpose: the narrowphase needs adjacency (the internal-edge fix
/// runs on it), the time-of-impact core does not, and a height field pays real work to invent
/// neighbours at its borders that the TOI loop would then ignore.
class TriangleSource {
public:
    virtual ~TriangleSource() = default;
    virtual Triangle FullTriangle(i32 index) const = 0;
    virtual Triangle PlainTriangle(i32 index) const = 0;

    /// Triangle indices overlapping `bounds`, in the mesh's own frame, **strictly ascending**
    /// -- both implementations below produce them sorted and the buffer merge relies on it.
    virtual void Query(const Aabb& bounds, Vector<i32>& out) const = 0;
};

class HeightFieldSource final : public TriangleSource {
public:
    explicit HeightFieldSource(const HeightField& field) : field_(&field) {}
    Triangle FullTriangle(i32 index) const override {
        return HeightFieldTriangleFull(*field_, index);
    }
    Triangle PlainTriangle(i32 index) const override {
        return HeightFieldTriangle(*field_, index);
    }
    void Query(const Aabb& bounds, Vector<i32>& out) const override {
        HeightFieldQuery(*field_, bounds, out);
    }

private:
    const HeightField* field_;
};

/// `mask` is the colliding fixture's category bits: a triangle whose mask shares none of them
/// is invisible to that fixture.
class TreeMeshSource final : public TriangleSource {
public:
    explicit TreeMeshSource(const TreeMesh& mesh, u16 mask = 0xFFFF) : mesh_(&mesh), mask_(mask) {}
    Triangle FullTriangle(i32 index) const override { return mesh_->GetTriangleFull(index); }
    Triangle PlainTriangle(i32 index) const override { return mesh_->GetTriangle(index); }
    void Query(const Aabb& bounds, Vector<i32>& out) const override {
        mesh_->Query(bounds, mask_, out);
    }

private:
    const TreeMesh* mesh_;
    u16 mask_;
};

/// @brief Collide a shape against every triangle the entries name, and reduce the result.
///
/// `xfMesh` places the mesh in the world and is applied **last**: everything upstream of it runs
/// in the mesh's own frame, which is why a mesh never has to transform its triangles. The shape
/// arrives already expressed in that frame -- a whole transform for the polytope, a transformed
/// copy for the sphere and capsule.
///
/// Every entry is stateful. The sphere and capsule warm-start GJK from each triangle's
/// simplex and write it back -- the capsule names its witness features from that simplex, so
/// the warm start is part of the answer -- and the TOI core reads the same cache. The polytope
/// runs each triangle's `SatCache` protocol instead, and `invalidateSat` -- set by a TOI
/// advance -- cools every cache first, because a freshly teleported body's pre-advance
/// separating axes mean nothing.
Vector<Manifold> CollideMeshSphere(const TriangleSource& mesh,
                                        std::span<MeshTriangleEntry> entries,
                                        const Sphere& sphere, const Transform& xfMesh,
                                        std::span<const Manifold> previous);
Vector<Manifold> CollideMeshCapsule(const TriangleSource& mesh,
                                         std::span<MeshTriangleEntry> entries,
                                         const Capsule& capsule, const Transform& xfMesh,
                                         std::span<const Manifold> previous);
Vector<Manifold> CollideMeshPolytope(const TriangleSource& mesh,
                                          std::span<MeshTriangleEntry> entries,
                                          const Polytope& polytope, const Transform& xfShape,
                                          const Transform& xfMesh,
                                          std::span<const Manifold> previous, bool invalidateSat);

// -- the triangle buffer: which triangles this contact is near, with per-triangle warm state --
//
// `MeshTriangleEntry` and `MeshContactState` live in contact.h -- the Contact owns one -- and
// the two functions below are their whole behaviour.

/// @brief Refresh `state` for a convex fixture whose swept bounds are `localBounds` (already
/// in the mesh's frame) and whose broadphase margin is `margin`.
///
/// The triangles are gathered over the box grown by `margin`. While the box still fits inside
/// that cached one, and the cached one is no looser than four margins on any side, the
/// previous triangle set and all of its warm state are kept untouched -- a body settling on
/// terrain re-queries nothing. On a refresh, entries are merged by ascending triangle index: a
/// survivor keeps its cache and axis, a newcomer starts cold.
void UpdateTriangleBuffer(MeshContactState& state, const TriangleSource& mesh,
                          const Aabb& localBounds, f32 margin);

/// @brief The mesh half of continuous collision: the convex core once per candidate triangle,
/// wrapped in per-triangle early-outs and a deliberately asymmetric reduction.
///
/// Per triangle, in order: the cached-axis skip (separated at both sweep endpoints and
/// closing by less than 0.005 over the step -- against zero, not the core's target, so a
/// triangle inside the target band can legitimately be skipped); the back-face cull against
/// the convex shape's centroid at sweep start, in mesh space; then `TimeOfImpact` with the
/// entry's warm cache, every triangle proxy carrying radius 0.01.
///
/// The reduction is min-t over touching results -- but an **overlap on any triangle wins
/// instantly**, returning mid-scan and discarding an already-found earlier touch. That early
/// return is intended behaviour, not an optimisation to tidy (see the loop). No triangle
/// touching returns `{Separated, FLT_MAX}`.
ToiOutput MeshTimeOfImpact(MeshContactState& state, const TriangleSource& mesh,
                           const Sweep& sweepMesh, const Vec4& localCentreMesh,
                           const SupportProxy& convex, const Vec4& convexCentroid,
                           const Sweep& sweepConvex, const Vec4& localCentreConvex);

}  // namespace snowball
