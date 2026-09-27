//===----------------------------------------------------------------------===//
// snowball/manifold.h -- the nine narrowphase entry points.
//
// Nine, not four: the small-shape cases are each written out rather than routed through one
// generic path. That matters because the entries do **not** agree with each other about
// margins, and those disagreements are deliberate behaviour, not accidents to unify:
//
//   * The triangle entries ignore the triangle's own radius and apply a hard-coded 0.01 -- the
//     triangle's skin in every mesh collider -- where the convex entries read each shape's.
//   * Two overlapping parallel capsules produce TWO contact points, at the ends of the shared
//     segment (modern dmCCManifold; 2014 produced one).
//
// Feature ids only have to be *distinct and stable* -- the exact values are a free choice --
// but stability is load-bearing: the id is the key the warm-start matcher carries accumulated
// impulse across on, so an entry that emits the same contacts in a different order warm-starts
// each one from another point's impulse.
//===----------------------------------------------------------------------===//
#pragma once

#include <array>

#include "snowball/common_types.h"
#include "snowball/shape.h"
#include "snowball/transform.h"

namespace snowball {

struct GjkCache;

/// What every triangle entry adds for the triangle, regardless of the triangle's own radius.
inline constexpr f32 kTriangleContactMargin = 0.01f;

struct ContactPoint {
    Vec4 point{};
    f32 separation{0.0f};
    u32 id{0};
};

struct ContactManifold {
    i32 count{0};
    Vec4 normal{};
    std::array<ContactPoint, 4> points{};
    /// The upper half of each point's 64-bit mesh id: the triangle's index where the engine's
    /// triangle colliders write it, and zero where they write none -- a clip crossing, a
    /// capsule's witness or edge point, a point clipped against a polytope's face. Only the
    /// polytope's survive into a mesh contact; the mesh stamps the index onto every sphere and
    /// capsule point itself.
    std::array<u32, 4> idHigh{};
};

/// The polytope SAT's warm axis: which axis won -- or separated -- last time, and at what
/// separation. The update protocol is asymmetric on purpose: **written on every full SAT
/// run, never refreshed on a hit.** A hit re-derives the separation along the cached axis
/// fresh; only drifting more than a linearSlop from the stored value forces the full sweep
/// again. `type` 0 is empty -- the only cold marker; the other fields start stale and mean
/// nothing until type says otherwise.
struct SatCache {
    f32 separation{0.0f};
    u8 indexA{0};
    u8 indexB{0};
    u8 type{0};   ///< 0 empty, 1 faceA, 2 faceB, 3 edge pair
};

ContactManifold CollideSphereSphere(const Sphere& a, const Sphere& b);
ContactManifold CollideCapsuleSphere(const Capsule& a, const Sphere& b);
ContactManifold CollideCapsuleCapsule(const Capsule& a, const Capsule& b);
/// `cache`, when given, is the contact's warm simplex: GJK starts from it and writes it back.
ContactManifold CollidePolytopeSphere(const Polytope& a, const Sphere& b,
                                      GjkCache* cache = nullptr);
ContactManifold CollidePolytopeCapsule(const Polytope& a, const Capsule& b,
                                       GjkCache* cache = nullptr);

/// With a warm `cache` this runs the same cached-axis fast path as the triangle collider --
/// but with one structural difference: a cached-axis collide that produces no points here
/// ALWAYS falls back to the full sweep. The empty-manifold-no-fallback defect belongs to the
/// triangle path alone (see CollideTrianglePolytope).
ContactManifold CollidePolytopePolytope(const Polytope& a, const Polytope& b,
                                        const Transform& xfB, SatCache* cache = nullptr);

/// Triangles are one-sided: only the side the winding normal points to generates contacts.
/// `cache` is the triangle's GJK simplex, read and rewritten -- the mesh keeps one per
/// triangle -- and null means a cold start.
ContactManifold CollideTriangleSphere(const Triangle& a, const Sphere& b,
                                      GjkCache* cache = nullptr);

/// The one triangle entry that reads adjacency: a witness normal leaning into a real
/// neighbour (`adjacentId` not -1) across its vertex or edge is refused, and an edge axis in
/// the SAT stands only across an open edge or a real fold.
ContactManifold CollideTriangleCapsule(const Triangle& a, const Capsule& b,
                                       GjkCache* cache = nullptr);

/// With a warm `cache` this runs the cached-axis fast path first, and it carries this engine's
/// one DELIBERATE collision defect: a cached **edge** pair whose collide finds it degenerate
/// returns an empty manifold with NO full-SAT fallback. (A pair already degenerate when its
/// separation is measured goes to the sweep, as the engine's does, so this takes a cross
/// product right at the threshold.) Intentional, preserved for compatibility with the
/// reference engine; adding the fallback diverges from the pinned behaviour. Null cache =
/// always the full sweep, no writes -- the direct narrowphase entry.
///
/// Adjacency plays no part: the SAT runs over the triangle's face, B's faces and the edge
/// pairs, as the engine's collider does. The internal-edge handling a mesh gets comes from
/// the manifold reduction, not from here.
ContactManifold CollideTrianglePolytope(const Triangle& a, const Polytope& b,
                                        const Transform& xfB, SatCache* cache = nullptr);

}  // namespace snowball
