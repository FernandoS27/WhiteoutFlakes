#include "snowball/mesh_contact.h"

#include <algorithm>
#include <cmath>

#include "snowball/manifold.h"
#include "snowball/shape.h"
#include "snowball/alloc.h"

namespace snowball {
namespace {

f32 SignedArea(const Vec4& normal, const Vec4& a, const Vec4& b) {
    return Dot3(Cross3(a, b), normal);
}

/// Cluster normals are renormalised through a true divide (sqrtss + divss in ReduceManifolds,
/// 0x1434A54F0), not the engine's reciprocal estimate.
Vec4 Normalize(const Vec4& v) { return v * (1.0f / std::sqrt(LengthSquared3(v))); }

/// Every triangle the mesh paths collide carries this radius -- neither triangle accessor
/// sets one, so each loop stamps it onto its local copy. The discrete colliders hard-code
/// their own 0.01 and ignore it; the TOI core's proxy reads it.
constexpr f32 kMeshTriangleRadius = 0.01f;

}  // namespace

void ReducePoints(Manifold& manifold, std::span<const ManifoldPoint> points) {
    manifold.count = 0;
    if (points.empty()) {
        return;
    }
    const Vec4& normal = manifold.normal;

    // 1. The point farthest along a tangent seeded from the normal. Every stage compares the
    //    candidate scaled by the 1% bias against the unscaled best, so which of two equal
    //    candidates wins depends on the value's sign.
    Vec4 tangent = std::abs(normal.y) > 0.5f ? Vec4{normal.y, -normal.x, 0.0f, 0.0f}
                                             : Vec4{normal.z, 0.0f, -normal.x, 0.0f};
    tangent = tangent * (1.0f / std::sqrt(LengthSquared3(tangent)));
    i32 best = 0;
    f32 bestExtent = -constants::kMaxFloat.x;
    for (usize i = 0; i < points.size(); ++i) {
        const Vec4& p = points[i].point;
        const f32 d = (p.y * tangent.y + p.x * tangent.x) + p.z * tangent.z;
        if (d * kReduceBias > bestExtent) {
            bestExtent = d;
            best = static_cast<i32>(i);
        }
    }
    manifold.points[0] = points[static_cast<usize>(best)];
    manifold.count = 1;

    // 2. The point farthest from it.
    i32 second = 0;
    f32 bestDistance = -constants::kMaxFloat.x;
    for (usize i = 0; i < points.size(); ++i) {
        const f32 d = LengthSquared3(points[i].point - manifold.points[0].point);
        if (d * kReduceBias > bestDistance) {
            bestDistance = d;
            second = static_cast<i32>(i);
        }
    }
    if (bestDistance < kReduceTolerance) {
        return;
    }
    manifold.points[1] = points[static_cast<usize>(second)];
    manifold.count = 2;

    // 3. The point farthest off the line the first two make, by area rather than by distance.
    const Vec4 arm1 = manifold.points[1].point - manifold.points[0].point;
    i32 third = 0;
    f32 bestArea = -constants::kMaxFloat.x;
    for (usize i = 0; i < points.size(); ++i) {
        const f32 area =
            std::abs(SignedArea(normal, arm1, points[i].point - manifold.points[0].point));
        if (area * kReduceBias > bestArea) {
            bestArea = area;
            third = static_cast<i32>(i);
        }
    }
    if (bestArea < kReduceTolerance) {
        return;
    }
    manifold.points[2] = points[static_cast<usize>(third)];
    manifold.count = 3;

    // 4. The point lying most outside that triangle, measured in barycentric terms so that a
    //    point far away but inside cannot win.
    const Vec4 p1 = manifold.points[0].point;
    const Vec4 p2 = manifold.points[1].point;
    const Vec4 p3 = manifold.points[2].point;
    const f32 denominator = SignedArea(normal, arm1, p3 - p1);
    const f32 inverse = 1.0f / denominator;
    i32 fourth = 0;
    f32 bestOutside = constants::kMaxFloat.x;
    for (usize i = 0; i < points.size(); ++i) {
        const Vec4& p = points[i].point;
        const f32 u = SignedArea(normal, arm1, p - p1) * inverse;
        const f32 v = SignedArea(normal, p3 - p2, p - p2) * inverse;
        const f32 w = SignedArea(normal, p1 - p3, p - p3) * inverse;
        const f32 outside = std::min(v, std::min(w, u));
        if (outside * kReduceBias < bestOutside) {
            bestOutside = outside;
            fourth = static_cast<i32>(i);
        }
    }
    if (bestOutside <= 0.0f && std::abs(denominator * bestOutside) >= kReduceTolerance) {
        manifold.points[3] = points[static_cast<usize>(fourth)];
        manifold.count = 4;
    }
}

Vector<Manifold> ReduceManifolds(std::span<const Manifold> fresh,
                                      std::span<const Manifold> previous,
                                      const Vec4& meshRotation) {
    Vector<Manifold> out;
    if (fresh.empty()) {
        return out;
    }

    // -- seed: distinct normals, more than 5 degrees apart, at most three of them ------------
    Vector<Vec4> clusters;
    clusters.push_back(fresh[0].normal);
    for (usize i = 1; i < fresh.size() && clusters.size() < kMaxMeshManifolds; ++i) {
        f32 closest = -constants::kMaxFloat.x;
        for (const Vec4& c : clusters) {
            closest = std::max(closest, Dot3(c, fresh[i].normal));
        }
        if (closest < kClusterCosine) {
            clusters.push_back(fresh[i].normal);
        }
    }

    // -- refine: Lloyd's algorithm, four passes at most, stopping as soon as nothing moves ---
    Vector<i32> assignment(fresh.size(), -1);
    for (i32 pass = 0; pass < 4; ++pass) {
        Vector<Vec4> sum(clusters.size());
        bool moved = false;
        for (usize i = 0; i < fresh.size(); ++i) {
            i32 best = 0;
            f32 bestDot = -constants::kMaxFloat.x;
            for (usize k = 0; k < clusters.size(); ++k) {
                // A cluster that collapsed to zero is skipped rather than removed, so the
                // remaining ones keep their indices.
                if (LengthSquared3(clusters[k]) == 0.0f) {
                    continue;
                }
                const f32 d = Dot3(clusters[k], fresh[i].normal);
                if (d > bestDot) {
                    bestDot = d;
                    best = static_cast<i32>(k);
                }
            }
            sum[static_cast<usize>(best)] = sum[static_cast<usize>(best)] + fresh[i].normal;
            if (assignment[i] != best) {
                assignment[i] = best;
                moved = true;
            }
        }
        if (!moved) {
            break;
        }
        for (usize k = 0; k < clusters.size(); ++k) {
            const f32 length = LengthSquared3(sum[k]);
            clusters[k] = length > constants::kZeroSafe.x ? Normalize(sum[k]) : constants::kZero;
        }
    }

    // -- gather: every point of every manifold, into its cluster ------------------------------
    Vector<Vector<ManifoldPoint>> gathered(clusters.size());
    for (usize i = 0; i < fresh.size(); ++i) {
        const Manifold& m = fresh[i];
        auto& bucket = gathered[static_cast<usize>(assignment[i])];
        for (i32 p = 0; p < m.count; ++p) {
            bucket.push_back(m.points[static_cast<usize>(p)]);
        }
    }

    // -- reduce: one manifold per non-empty cluster -------------------------------------------
    for (usize k = 0; k < clusters.size(); ++k) {
        if (gathered[k].empty()) {
            continue;
        }
        Manifold m;
        m.normal = clusters[k];
        ReducePoints(m, gathered[k]);
        out.push_back(m);
    }

    // -- warm start: match each new patch to an old one by normal, then by point id -----------
    Vector<bool> claimed(previous.size(), false);
    for (Manifold& m : out) {
        const Vec4 worldNormal = QuatRotate(meshRotation, m.normal);
        for (usize j = 0; j < previous.size(); ++j) {
            if (claimed[j] || Dot3(worldNormal, previous[j].normal) <= kClusterCosine) {
                continue;
            }
            claimed[j] = true;
            MatchManifold(previous[j], m);
            break;
        }
    }
    return out;
}

namespace {

/// The shared tail of all three entry points: collide every queried triangle in the mesh's own
/// frame, keep the manifolds that touched, reduce them, then lift the survivors into the world.
///
/// The high half of each id is the warm-start matcher's too. The sphere and capsule loops
/// stamp the triangle's index onto every point (`stamp`); the polytope loop stamps nothing
/// and keeps what the collider wrote (`ContactManifold::idHigh`) -- so a polytope's face-clip
/// points on two neighbouring triangles can share an id, and warm-start from each other,
/// exactly as the engine's do.
template <typename Collide>
Vector<Manifold> CollideMesh(const TriangleSource& mesh,
                                  std::span<MeshTriangleEntry> entries,
                                  const Transform& xfMesh, std::span<const Manifold> previous,
                                  bool stamp, Collide&& collide) {
    Vector<Manifold> touched;
    for (usize i = 0; i < entries.size(); ++i) {
        Triangle triangle = mesh.FullTriangle(entries[i].triangle);
        triangle.radius = kMeshTriangleRadius;
        const ContactManifold hit = collide(triangle, i);
        if (hit.count <= 0) {
            continue;
        }
        Manifold m;
        m.count = hit.count;
        m.normal = hit.normal;
        for (i32 p = 0; p < hit.count; ++p) {
            const ContactPoint& source = hit.points[static_cast<usize>(p)];
            ManifoldPoint& point = m.points[static_cast<usize>(p)];
            point.point = source.point;
            point.separation = source.separation;
            const u32 high =
                stamp ? static_cast<u32>(triangle.index) : hit.idHigh[static_cast<usize>(p)];
            point.id = static_cast<u64>(source.id) | (static_cast<u64>(high) << 32);
        }
        touched.push_back(m);
    }

    Vector<Manifold> out = ReduceManifolds(touched, previous, xfMesh.rotation);
    for (Manifold& m : out) {
        m.normal = QuatRotate(xfMesh.rotation, m.normal);
        for (i32 p = 0; p < m.count; ++p) {
            ManifoldPoint& point = m.points[static_cast<usize>(p)];
            point.point = QuatRotate(xfMesh.rotation, point.point) + xfMesh.position;
        }
    }
    return out;
}

}  // namespace

Vector<Manifold> CollideMeshSphere(const TriangleSource& mesh,
                                        std::span<MeshTriangleEntry> entries,
                                        const Sphere& sphere, const Transform& xfMesh,
                                        std::span<const Manifold> previous) {
    return CollideMesh(mesh, entries, xfMesh, previous, true, [&](const Triangle& t, usize i) {
        return CollideTriangleSphere(t, sphere, &entries[i].cache);
    });
}

Vector<Manifold> CollideMeshCapsule(const TriangleSource& mesh,
                                         std::span<MeshTriangleEntry> entries,
                                         const Capsule& capsule, const Transform& xfMesh,
                                         std::span<const Manifold> previous) {
    return CollideMesh(mesh, entries, xfMesh, previous, true, [&](const Triangle& t, usize i) {
        return CollideTriangleCapsule(t, capsule, &entries[i].cache);
    });
}

Vector<Manifold> CollideMeshPolytope(const TriangleSource& mesh,
                                          std::span<MeshTriangleEntry> entries,
                                          const Polytope& polytope, const Transform& xfShape,
                                          const Transform& xfMesh,
                                          std::span<const Manifold> previous, bool invalidateSat) {
    return CollideMesh(mesh, entries, xfMesh, previous, false, [&](const Triangle& t, usize i) {
        // The TOI advance teleported the body; whatever axis separated it before the advance
        // says nothing now. Cooling happens per triangle as it is visited: clearing the type
        // byte marks the cache cold before the SAT reads it.
        if (invalidateSat) {
            entries[i].sat.type = 0;
        }
        return CollideTrianglePolytope(t, polytope, xfShape, &entries[i].sat);
    });
}

// -- the triangle buffer and the mesh half of continuous collision ---------------------------

namespace {

/// The axis quantisation pair: the store scale, and the load scale kept as an exact literal
/// rather than re-derived as `1/32767`, so the decode is bit-stable across builds.
constexpr f32 kAxisStore = 32767.0f;
constexpr f32 kAxisLoad = 0.000030518509f;



}  // namespace

void UpdateTriangleBuffer(MeshContactState& state, const TriangleSource& mesh,
                          const Aabb& localBounds, f32 margin) {
    // The reuse check, xyz lanes only (dmMeshContact::UpdateTriangleBuffer, WoW 0x1434A4E80):
    // the previous triangle set AND its warm state stand while the query box still fits inside
    // the cached one, and the cached one is no looser than four margins on any side.
    const Aabb& c = state.cached;
    const Aabb& b = localBounds;
    const f32 slack = margin * 4.0f;
    if (state.primed && b.upper.x <= c.upper.x && b.upper.y <= c.upper.y &&
        b.upper.z <= c.upper.z && c.lower.x <= b.lower.x && c.lower.y <= b.lower.y &&
        c.lower.z <= b.lower.z && c.upper.x <= b.upper.x + slack &&
        c.upper.y <= b.upper.y + slack && c.upper.z <= b.upper.z + slack &&
        b.lower.x - slack <= c.lower.x && b.lower.y - slack <= c.lower.y &&
        b.lower.z - slack <= c.lower.z) {
        return;
    }
    state.primed = true;

    // The query box grown by the fixture's own margin, as centre and half extent.
    const Vec4 centre = (b.upper + b.lower) * 0.5f;
    const Vec4 reach = (b.upper - b.lower) * 0.5f + Vec4::Splat(margin);
    state.cached = Aabb{centre - reach, centre + reach};

    Vector<i32> indices;
    mesh.Query(state.cached, indices);

    // Sorted merge -- both sides ascend by triangle index, which `TriangleSource::Query`
    // guarantees; an unsorted query would silently shed warm state here. A survivor keeps
    // its whole entry; a newcomer starts with a cold cache and a zero axis.
    Vector<MeshTriangleEntry> merged;
    merged.reserve(indices.size());
    auto old = state.entries.begin();
    for (const i32 triangle : indices) {
        while (old != state.entries.end() && old->triangle < triangle) {
            ++old;
        }
        if (old != state.entries.end() && old->triangle == triangle) {
            merged.push_back(*old);
            ++old;
        } else {
            MeshTriangleEntry fresh;
            fresh.triangle = triangle;
            merged.push_back(fresh);
        }
    }
    state.entries = std::move(merged);
}

ToiOutput MeshTimeOfImpact(MeshContactState& state, const TriangleSource& mesh,
                           const Sweep& sweepMesh, const Vec4& localCentreMesh,
                           const SupportProxy& convex, const Vec4& convexCentroid,
                           const Sweep& sweepConvex, const Vec4& localCentreConvex) {
    ToiOutput out;
    out.state = ToiState::Separated;
    out.t = constants::kMaxFloat.x;   // "no hit" until some triangle proves otherwise

    // The convex shape's centroid at sweep start, in the mesh's own frame -- what the
    // back-face cull tests every triangle against.
    const Vec4 originMesh = sweepMesh.c0 - QuatRotate(sweepMesh.q0, localCentreMesh);
    const Vec4 originConvex = sweepConvex.c0 - QuatRotate(sweepConvex.q0, localCentreConvex);
    const Vec4 endMesh = sweepMesh.c - QuatRotate(sweepMesh.q, localCentreMesh);
    const Vec4 endConvex = sweepConvex.c - QuatRotate(sweepConvex.q, localCentreConvex);
    const Vec4 centroidLocal = QuatInvRotate(
        sweepMesh.q0, QuatRotate(sweepConvex.q0, convexCentroid) + originConvex - originMesh);

    for (MeshTriangleEntry& entry : state.entries) {
        Triangle tri = mesh.PlainTriangle(entry.triangle);
        tri.radius = kMeshTriangleRadius;
        const SupportProxy triProxy{Shape{tri}};

        // Triangles are one-sided: a convex centred behind the face is culled first.
        const Vec4 raw = tri.RawNormal();
        const Vec4 normal = raw * (1.0f / std::sqrt(LengthSquared3(raw)));
        if (!(Dot3(normal, centroidLocal - tri.v1) > 0.0f)) {
            continue;
        }

        // Then the pair is skipped outright while it stays clear along one axis at both sweep
        // ends -- the axis the last separated sweep cached, or else the face normal. "Clear"
        // is beyond the convex's radius less the triangle's 0.01, which is zero for a
        // polytope: a body resting just above the face with nothing closing never reaches the
        // time-of-impact solve at all.
        Vec4 axis{static_cast<f32>(entry.axis[0]) * kAxisLoad,
                  static_cast<f32>(entry.axis[1]) * kAxisLoad,
                  static_cast<f32>(entry.axis[2]) * kAxisLoad};
        if (Dot3(axis, axis) == 0.0f) {
            axis = QuatRotate(sweepMesh.q0, normal);
        }
        // Both ends are the sweeps' stored poses, not a SweepTransform, and the supports are
        // measured from vertex 0 (dmMeshContact::TimeOfImpact, WoW 0x1434A3F30).
        const auto separation = [&](const Vec4& qMesh, const Vec4& atMesh, const Vec4& qConvex,
                                    const Vec4& atConvex) {
            const Vec4 supportA =
                triProxy.Vertex(triProxy.SupportFromFirst(QuatInvRotate(qMesh, axis)));
            const Vec4 supportB =
                convex.Vertex(convex.SupportFromFirst(QuatInvRotate(qConvex, axis) * -1.0f));
            return Dot3((QuatRotate(qConvex, supportB) + atConvex) -
                            (QuatRotate(qMesh, supportA) + atMesh),
                        axis);
        };
        const f32 clear = std::fmax(convex.Radius() - kMeshTriangleRadius, 0.0f);
        if (separation(sweepMesh.q0, originMesh, sweepConvex.q0, originConvex) > clear &&
            separation(sweepMesh.q, endMesh, sweepConvex.q, endConvex) > clear) {
            continue;
        }

        ToiInput input;
        input.proxyA = triProxy;
        input.proxyB = convex;
        input.sweepA = sweepMesh;
        input.sweepB = sweepConvex;
        input.localCentreA = localCentreMesh;
        input.localCentreB = localCentreConvex;
        const ToiOutput o = TimeOfImpact(input, &entry.cache);

        // The axis write-back happens whatever the state: a separated result with a real
        // witness pair stores its direction, anything else clears the slot.
        entry.axis = {0, 0, 0};
        if (o.state == ToiState::Separated) {
            const Vec4 d = o.witnessB - o.witnessA;
            const f32 lengthSquared = LengthSquared3(d);
            if (lengthSquared > constants::kZeroSafe.x) {
                const Vec4 scaled = d * (1.0f / std::sqrt(lengthSquared)) * kAxisStore;
                entry.axis = {
                    static_cast<i16>(std::clamp(scaled.x, -kAxisStore, kAxisStore)),
                    static_cast<i16>(std::clamp(scaled.y, -kAxisStore, kAxisStore)),
                    static_cast<i16>(std::clamp(scaled.z, -kAxisStore, kAxisStore))};
            }
        }

        if (o.state == ToiState::Overlap) {
            // Overlap on ANY triangle wins instantly: return mid-scan, discarding an
            // already-found smaller touching t and every remaining triangle. Deliberate --
            // overlap means "resolve in place, do not advance", callers rely on that, and
            // the regression suite pins the mid-scan result. Do not fold this into min-t.
            return o;
        }
        if (o.state == ToiState::Touching && o.t < out.t) {
            out = o;
        }
    }
    return out;
}

}  // namespace snowball
