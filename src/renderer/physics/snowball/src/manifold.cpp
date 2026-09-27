#include "snowball/manifold.h"

#include "snowball/partial_polytope.h"

#include <algorithm>
#include <cmath>

#include "snowball/distance.h"
#include "snowball/mesh_contact.h"
#include "snowball/alloc.h"

namespace snowball {
namespace {

constexpr f32 kEpsilon = 1.1920929e-07f;

u32 MakeId(i32 indexA, i32 indexB, i32 typeA, i32 typeB) {
    return static_cast<u32>((indexA & 0xFF) | ((indexB & 0xFF) << 8) |
                            ((typeA & 0xFF) << 16) | ((typeB & 0xFF) << 24));
}

/// Unguarded, as dmPartialPolytope::Create (0x1434BF8B0) and dmTSManifold normalise a
/// triangle's face: a length floor zeroed the normal of every triangle under ~1.7e-4 in area,
/// and with it the one-sided test.
Vec4 Normalize3(const Vec4& v) { return v * (1.0f / std::sqrt(LengthSquared3(v))); }

/// Closest point on a convex proxy to another, via the distance solver.
struct Witness {
    Vec4 onA{};
    Vec4 onB{};
    f32 distance{0.0f};
    Vec4 normal{};
};

/// GJK from a warm simplex, written back -- a mesh keeps one per triangle (shared with the TOI
/// core), a convex contact one per pair.
Witness WarmClosestPoints(const Shape& a, const Shape& b, GjkCache& cache) {
    DistanceInput input;
    input.proxyA = SupportProxy(a);
    input.proxyB = SupportProxy(b);
    const DistanceOutput out = Distance(input, cache);
    return Witness{out.pointA, out.pointB, out.distance, out.normal};
}

// -- the face clip ---------------------------------------------------------------------------
//
// Modern Domino's clip runs in the reference shape's own frame. The incident face is walked
// from its first half-edge, clipped against the reference face's side planes in the reference
// loop's order, filtered by separation and projected onto the reference plane. Only more than
// four survivors are reduced; four or fewer keep the clip's order, which is therefore part of
// the contract (the solver is sequential).

/// A point travelling through the clip: where it is, the incident half-edge pair leaving it,
/// and its feature id.
struct ClipPoint {
    Vec4 point{};
    i32 segKey{0};
    u32 id{0};
};

struct SidePlane {
    Vec4 normal{};
    f32 offset{0.0f};
    i32 key{0};
};

f32 PlaneDistance(const SidePlane& s, const Vec4& p) {
    return ((s.normal.x * p.x + s.normal.y * p.y) + s.normal.z * p.z) - s.offset;
}

/// The crossing on `from -> to`, named by the plane's key and the segment it cuts.
ClipPoint Crossing(const ClipPoint& from, const ClipPoint& to, f32 dFrom, f32 dTo, i32 key) {
    ClipPoint x;
    x.point = (to.point - from.point) * (dFrom / (dFrom - dTo)) + from.point;
    x.segKey = from.segKey;
    x.id = MakeId(key, from.segKey & 0xFF, 1, 1);
    return x;
}

/// One Sutherland-Hodgman pass that starts from the LAST vertex and emits each previous vertex
/// before the crossing that follows it -- so a pass that keeps every vertex rotates the polygon
/// right by one. A two-point polygon is a segment: both ends, then its one crossing.
Vector<ClipPoint> ClipPolygon(const Vector<ClipPoint>& polygon, const SidePlane& plane) {
    Vector<ClipPoint> out;
    const usize n = polygon.size();
    if (n > 2) {
        out.reserve(n + 1);
        ClipPoint prev = polygon[n - 1];
        f32 dPrev = PlaneDistance(plane, prev.point);
        for (const ClipPoint& cur : polygon) {
            const f32 dCur = PlaneDistance(plane, cur.point);
            if (dPrev <= 0.0f) {
                out.push_back(prev);
            }
            if (dCur * dPrev < 0.0f) {
                out.push_back(Crossing(prev, cur, dPrev, dCur, plane.key));
            }
            prev = cur;
            dPrev = dCur;
        }
    } else if (n == 2) {
        const f32 d0 = PlaneDistance(plane, polygon[0].point);
        const f32 d1 = PlaneDistance(plane, polygon[1].point);
        if (d0 <= 0.0f) {
            out.push_back(polygon[0]);
        }
        if (d1 <= 0.0f) {
            out.push_back(polygon[1]);
        }
        if (d0 * d1 < 0.0f) {
            out.push_back(Crossing(polygon[0], polygon[1], d0, d1, plane.key));
        }
    } else if (n == 1 && PlaneDistance(plane, polygon[0].point) <= 0.0f) {
        out.push_back(polygon[0]);
    }
    return out;
}

/// A hull face's side planes, pushed out by `margin`, in the face loop's order.
Vector<SidePlane> FaceSidePlanes(const Polytope& p, i32 face, f32 margin) {
    Vector<SidePlane> planes;
    const HullFace& f = p.hull.faces[static_cast<usize>(face)];
    const i32 first = f.firstEdge;
    i32 r = first;
    Vec4 a = p.hull.vertices[static_cast<usize>(p.hull.edges[static_cast<usize>(r)].origin)];
    do {
        const i32 rn = p.hull.edges[static_cast<usize>(r)].next;
        const Vec4 b = p.hull.vertices[static_cast<usize>(p.hull.edges[static_cast<usize>(rn)].origin)];
        Vec4 s = Cross3(b - a, f.normal);
        s = s * (1.0f / std::sqrt(LengthSquared3(s)));
        planes.push_back(SidePlane{s, Dot3(s, a) + margin, r & 0xFE});
        r = rn;
        a = b;
    } while (r != first);
    return planes;
}

/// A triangle's side planes: v3->v1, v1->v2, v2->v3, keyed 0, 1, 2.
Vector<SidePlane> TriangleSidePlanes(const Triangle& t, const Vec4& normal, f32 margin) {
    Vector<SidePlane> planes;
    const Vec4 tails[3] = {t.v3, t.v1, t.v2};
    const Vec4 heads[3] = {t.v1, t.v2, t.v3};
    for (i32 k = 0; k < 3; ++k) {
        Vec4 s = Cross3(heads[k] - tails[k], normal);
        s = s * (1.0f / std::sqrt(LengthSquared3(s)));
        planes.push_back(SidePlane{s, Dot3(s, tails[k]) + margin, k});
    }
    return planes;
}

bool FaceHasVertex(const Polytope& p, i32 face, i32 vertex) {
    const i32 first = p.hull.faces[static_cast<usize>(face)].firstEdge;
    i32 e = first;
    do {
        if (p.hull.edges[static_cast<usize>(e)].origin == vertex) {
            return true;
        }
        e = p.hull.edges[static_cast<usize>(e)].next;
    } while (e != first);
    return false;
}

/// The incident face: the one most anti-parallel to the reference normal among the faces that
/// contain the SAT's support vertex, the first winning a tie.
i32 SupportFace(const Polytope& p, const Vec4& direction, i32 hint) {
    f32 best = -constants::kMaxFloat.x;
    i32 index = 0;
    for (i32 f = 0; f < static_cast<i32>(p.hull.faces.size()); ++f) {
        const Vec4& n = p.hull.faces[static_cast<usize>(f)].normal;
        const f32 d = (direction.y * n.y + direction.x * n.x) + direction.z * n.z;
        if (d > best && FaceHasVertex(p, f, hint)) {
            best = d;
            index = f;
        }
    }
    return index;
}

/// Clip, filter and place, all in the reference frame.
ContactManifold ClipPatch(Vector<ClipPoint> polygon, const Vector<SidePlane>& planes,
                          const Vec4& normal, f32 offset, f32 margin) {
    for (const SidePlane& plane : planes) {
        polygon = ClipPolygon(polygon, plane);
    }
    Vector<ManifoldPoint> kept;
    for (const ClipPoint& p : polygon) {
        const f32 distance = ((p.point.x * normal.x + p.point.y * normal.y) + p.point.z * normal.z) - offset;
        if (distance <= margin && kept.size() < 32) {
            ManifoldPoint point;
            point.point = p.point - normal * distance;
            point.separation = distance - margin;
            point.id = p.id;
            kept.push_back(point);
        }
    }
    ContactManifold m;
    if (kept.empty()) {
        return m;
    }
    m.normal = normal;
    if (kept.size() > 4) {
        Manifold reduced;
        reduced.normal = normal;
        ReducePoints(reduced, kept);
        m.count = reduced.count;
        for (i32 i = 0; i < m.count; ++i) {
            const ManifoldPoint& p = reduced.points[static_cast<usize>(i)];
            m.points[static_cast<usize>(i)] = ContactPoint{p.point, p.separation, static_cast<u32>(p.id)};
        }
    } else {
        m.count = static_cast<i32>(kept.size());
        for (i32 i = 0; i < m.count; ++i) {
            const ManifoldPoint& p = kept[static_cast<usize>(i)];
            m.points[static_cast<usize>(i)] = ContactPoint{p.point, p.separation, static_cast<u32>(p.id)};
        }
    }
    return m;
}

// -- the polytope/polytope separating-axis sweep ---------------------------------------------

/// A candidate separating axis. `indexA`/`indexB` name faces for the two face kinds and edges
/// for the edge kind -- the same two fields, read differently depending on `kind`.
struct SatAxis {
    enum Kind { kNone = 0, kFaceA = 1, kFaceB = 2, kEdge = 3 };
    f32 separation{-constants::kMaxFloat.x};
    i32 indexA{-1};
    i32 indexB{-1};
    i32 kind{kNone};
};

/// What B's faces must beat the incumbent by before the reference frame moves across, and what
/// the edge axis must beat the winning face by before it takes over.
///
/// Both are hysteresis rather than geometry. A box resting square on another separates by the
/// same amount along either shape's face to the last bit, and an unbiased comparison lets the
/// reference flip from step to step -- which renames every feature id the warm-start matcher
/// keys on, so the accumulated impulses reset and the stack sags.
constexpr f32 kFaceBias = 0.98f;
constexpr f32 kEdgeBias = 0.9f;

}  // namespace

// -- round pairs ---------------------------------------------------------------------------

ContactManifold CollideSphereSphere(const Sphere& a, const Sphere& b) {
    // Inline in dmConvexContact::ComputeManifold (WoW 0x1434C40F0): a true square root and
    // divide, and the point midway between the two surfaces.
    ContactManifold m;
    const f32 reach = b.radius + a.radius;
    const Vec4 d = b.centre - a.centre;
    const f32 dd = LengthSquared3(d);
    if (reach * reach < dd) {
        return m;
    }
    m.count = 1;
    m.points[0].id = MakeId(0, 0, 0, 0);
    if (dd < kEpsilon * kEpsilon) {
        m.normal = constants::kUnitY;
        m.points[0].point = a.centre;
        m.points[0].separation = -reach;
    } else {
        const f32 distance = std::sqrt(dd);
        m.normal = d * (1.0f / distance);
        m.points[0].point = (m.normal * (a.radius - b.radius) + (b.centre + a.centre)) * 0.5f;
        m.points[0].separation = distance - reach;
    }
    return m;
}

ContactManifold CollideCapsuleSphere(const Capsule& a, const Sphere& b) {
    // dmCSManifold (WoW 0x1434CC420). The projection is its own: ClosestPointOnSegment snaps a
    // segment whose squared length is under 1.19e-7 to p1, and the engine projects any length.
    ContactManifold m;
    const Vec4 axis = a.p2 - a.p1;
    const f32 along = Dot3(b.centre - a.p1, axis);
    Vec4 q = a.p1;
    if (!(along <= 0.0f)) {
        const f32 lengthSquared = LengthSquared3(axis);
        q = lengthSquared <= along ? a.p2 : a.p1 + axis * (along / lengthSquared);
    }
    const Vec4 d = b.centre - q;
    const f32 dd = LengthSquared3(d);
    const f32 distance = dd > constants::kZeroSafe.x ? std::sqrt(dd) : 0.0f;
    const f32 reach = b.radius + a.radius;
    if (reach < distance) {
        return m;
    }
    m.count = 1;
    m.points[0].id = MakeId(0, 0, 0, 0);
    if (distance < kEpsilon) {
        // The centre is on the axis: out sideways, perpendicular to it.
        const Vec4 u = axis * (1.0f / std::sqrt(LengthSquared3(axis)));
        const Vec4 side = std::abs(u.z) > 0.5f ? Vec4{u.z, 0.0f, -u.x, 0.0f}
                                               : Vec4{u.y, -u.x, 0.0f, 0.0f};
        m.normal = side * (1.0f / std::sqrt(LengthSquared3(side)));
        if (!(std::isfinite(m.normal.x) && std::isfinite(m.normal.y) &&
              std::isfinite(m.normal.z))) {
            // V4: an axis of no length has no side, and the engine's normal is NaN. The capsule
            // is a sphere there, so take the coincident sphere/sphere rule.
            m.normal = constants::kUnitY;
        }
        m.points[0].point = q;
        m.points[0].separation = -reach;
    } else {
        m.normal = Vec4{d.x / distance, d.y / distance, d.z / distance, d.w / distance};
        m.points[0].point = (m.normal * (a.radius - b.radius) + (q + b.centre)) * 0.5f;
        m.points[0].separation = distance - reach;
    }
    return m;
}

namespace {

/// Modern Domino's round-pair point: the midpoint between the two surfaces, placed from A's
/// point, with (1,0,0) as the normal when the two points coincide.
bool CapsulePoint(const Vec4& onA, const Vec4& onB, f32 radiusA, f32 radiusB, u32 id,
                  ContactPoint& out, Vec4* normal) {
    const Vec4 delta = onB - onA;
    const f32 lengthSquared = LengthSquared3(delta);
    const f32 radius = radiusA + radiusB;
    if (!(lengthSquared <= radius * radius)) {
        return false;
    }
    constexpr f32 kTiny = 1.1754944e-35f;
    Vec4 n = constants::kUnitX;
    f32 distance = 0.0f;
    if (kTiny < lengthSquared) {
        distance = std::sqrt(lengthSquared);
        n = delta * Rsqrt(lengthSquared);
    }
    out.point = onA + n * (((distance + radiusA) - radiusB) * 0.5f);
    out.separation = distance - radius;
    out.id = id;
    if (normal != nullptr) {
        *normal = n;
    }
    return true;
}

f32 Clamp01(f32 v) { return std::max(0.0f, std::min(v, 1.0f)); }

}  // namespace

ContactManifold CollideCapsuleCapsule(const Capsule& a, const Capsule& b) {
    // Three regimes, as modern Domino's dmCCManifold has them: a point-like capsule, crossing
    // segments (one point, 2014's closest-point pair), and near-parallel segments, which clip
    // A's two endpoints against B and emit up to two points -- where 2014 gave one.
    ContactManifold m;
    const Vec4 d1 = a.p2 - a.p1;
    const Vec4 d2 = b.p2 - b.p1;
    const Vec4 r = a.p1 - b.p1;
    const f32 aa = Dot3(d1, d1);
    const f32 ee = Dot3(d2, d2);
    const f32 c = Dot3(r, d1);
    const f32 f = Dot3(r, d2);
    const f32 bb = Dot3(d2, d1);
    constexpr f32 kTiny = 1.1754944e-35f;

    // The degeneracy test is the squared length of the splatted dot product: three lanes.
    const f32 aaTest = (aa * aa + aa * aa) + aa * aa;
    const f32 eeTest = (ee * ee + ee * ee) + ee * ee;
    if (aaTest <= kTiny || eeTest <= kTiny) {
        Vec4 onA = a.p1;
        Vec4 onB = b.p1;
        if (aaTest <= kTiny) {
            if (eeTest > kTiny) {
                onB = b.p1 + d2 * Clamp01(f / ee);
            }
        } else {
            onA = d1 * Clamp01(-c / aa) + a.p1;
        }
        Vec4 normal;
        if (CapsulePoint(onA, onB, a.radius, b.radius, MakeId(0, 0, 0, 0), m.points[0], &normal)) {
            m.count = 1;
            m.normal = normal;
        }
        return m;
    }

    const f32 cosSquared = (bb * bb) / (ee * aa);
    if (cosSquared < 0.99878204f) {
        const f32 invA = Rsqrt(aa);
        const f32 invE = Rsqrt(ee);
        const Vec4 u1 = d1 * invA;
        const Vec4 u2 = d2 * invE;
        f32 s = Clamp01((((Dot3(u2, r) * Dot3(u1, u2)) - Dot3(u1, r)) * invA) /
                        (1.0f - cosSquared));
        f32 t = (s * bb + f) / ee;
        if (t < 0.0f) {
            t = 0.0f;
            s = Clamp01(-c / aa);
        } else if (1.0f < t) {
            t = 1.0f;
            s = Clamp01((bb - c) / aa);
        }
        const Vec4 onA = d1 * s + a.p1;
        const Vec4 onB = d2 * t + b.p1;
        // An endpoint is a vertex (type 2) and names which; an interior point is the edge (1).
        const i32 indexA = s == 1.0f ? 1 : 0;
        const i32 typeA = (s == 0.0f || s == 1.0f) ? 2 : 1;
        const i32 indexB = t == 1.0f ? 1 : 0;
        const i32 typeB = (t == 0.0f || t == 1.0f) ? 2 : 1;
        Vec4 normal;
        if (CapsulePoint(onA, onB, a.radius, b.radius, MakeId(indexA, indexB, typeA, typeB),
                         m.points[0], &normal)) {
            m.count = 1;
            m.normal = normal;
        }
        return m;
    }

    // Near-parallel: each of A's endpoints against B, then back onto A. The normal is the
    // normalised sum of the point pairs' offsets.
    Vec4 sum{};
    Vec4 onAs[2];
    const Vec4 ends[2] = {a.p1, a.p2};
    for (i32 k = 0; k < 2; ++k) {
        const f32 t = Dot3(ends[k] - b.p1, d2) / ee;
        Vec4 onA;
        Vec4 onB;
        i32 indexA = 0;
        i32 indexB = 0;
        i32 typeA = 1;
        i32 typeB = 2;
        if (t <= 0.0f || 1.0f <= t) {
            onB = t <= 0.0f ? b.p1 : b.p2;
            indexB = t <= 0.0f ? 0 : 1;
            const f32 back = Dot3(onB - a.p1, d2) / bb;
            if (back <= 0.0f) {
                onA = a.p1;
                typeA = 2;
            } else if (1.0f <= back) {
                onA = a.p2;
                indexA = 1;
                typeA = 2;
            } else {
                onA = d1 * back + a.p1;
            }
        } else {
            onA = ends[k];
            onB = d2 * t + b.p1;
            indexA = k;
            typeA = 2;
            typeB = 1;
        }
        onAs[k] = onA;
        if (CapsulePoint(onA, onB, a.radius, b.radius, MakeId(indexA, indexB, typeA, typeB),
                         m.points[static_cast<usize>(m.count)], nullptr)) {
            ++m.count;
            sum = (onB - onA) + sum;
        }
    }
    const f32 sumSquared = LengthSquared3(sum);
    m.normal = kTiny < sumSquared ? sum * Rsqrt(sumSquared) : constants::kUnitX;
    if (m.count != 0 && onAs[0].x == onAs[1].x && onAs[0].y == onAs[1].y &&
        onAs[0].z == onAs[1].z) {
        m.count = 1;
    }
    return m;
}

// -- polytope pairs ------------------------------------------------------------------------

namespace {

/// dmPSManifold (0x1434CD030), shared by the polytope and triangle entries, for a sphere within
/// `reach`: one point, the full skin depth below the sphere's centre. GJK has no normal once
/// the centre reaches the core, so below 5e-4 the contact comes from `planes` instead -- the
/// one the centre is furthest outside, the first winning a tie.
ContactManifold SphereContact(const Witness& w, const Sphere& b, f32 reach,
                              const Vector<Plane>& planes) {
    ContactManifold m;
    m.count = 1;
    m.points[0].id = 0;  // there is no feature to name on a sphere
    const f32 normalSquared = LengthSquared3(w.normal);
    if (normalSquared <= constants::kZeroSafe.x || w.distance < 5e-4f) {
        usize best = 0;
        f32 separation = planes[0].Distance(b.centre);
        for (usize k = 1; k < planes.size(); ++k) {
            const f32 d = planes[k].Distance(b.centre);
            if (separation < d) {
                separation = d;
                best = k;
            }
        }
        m.normal = planes[best].normal;
        m.points[0].separation = separation - reach;
    } else {
        m.normal = w.normal * (1.0f / std::sqrt(normalSquared));
        m.points[0].separation = w.distance - reach;
    }
    m.points[0].point = b.centre - m.normal * reach;
    return m;
}

/// dmDistance_SegmentSegment (0x1434C2A90) with both radii zero. Its degeneracy tests -- the
/// squared length of a splatted dot, against 1000 * FLT_MIN -- are not
/// ClosestPointsBetweenSegments', and the capsule's edge contact keeps them.
void SegmentClosestPoints(const Vec4& p1, const Vec4& q1, const Vec4& p2, const Vec4& q2,
                          Vec4& on1, Vec4& on2) {
    constexpr f32 kTiny = 1.1754944e-35f;
    const auto degenerate = [](f32 v) { return (v * v + v * v) + v * v <= kTiny; };
    const Vec4 d1 = q1 - p1;
    const Vec4 d2 = q2 - p2;
    const Vec4 r = p1 - p2;
    const f32 a = Dot3(d1, d1);
    const f32 e = Dot3(d2, d2);
    if (degenerate(a) && degenerate(e)) {
        on1 = p1;
        on2 = LengthSquared3(p2 - p1) <= kTiny ? p1 : p2;
        return;
    }
    const f32 f = Dot3(r, d2);
    f32 s = 0.0f;
    f32 t = 0.0f;
    if (degenerate(a)) {
        t = Clamp01(f / e);
    } else {
        const f32 c = Dot3(r, d1);
        if (degenerate(e)) {
            s = Clamp01(-c / a);
        } else {
            const f32 b = Dot3(d2, d1);
            const f32 denom = e * a - b * b;
            if (!degenerate(denom)) {
                s = Clamp01((b * f - c * e) / denom);
            }
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = Clamp01(-c / a);
            } else if (1.0f < t) {
                t = 1.0f;
                s = Clamp01((b - c) / a);
            }
        }
    }
    on1 = d1 * s + p1;
    on2 = d2 * t + p2;
    if (LengthSquared3(on2 - on1) <= kTiny) {
        on2 = on1;
    }
}

/// dmPCCollider::ComputeFV (0x1434CD2B0): the capsule's segment clipped to face `face`'s bare
/// side planes, then each end kept if it reaches the face. Every clip has to leave both ends --
/// a segment that loses one along the way makes no contact on this face at all.
ContactManifold CapsuleFaceContact(const Polytope& a, const Capsule& b, i32 face) {
    struct End {
        Vec4 point{};
        u32 id{0};
    };
    const HullFace& f = a.hull.faces[static_cast<usize>(face)];
    std::array<End, 2> ends = {End{b.p1, MakeId(face, 0, 0, 2)}, End{b.p2, MakeId(face, 1, 0, 2)}};
    i32 kept = 0;
    const i32 first = f.firstEdge;
    i32 e = first;
    Vec4 tail = a.hull.vertices[static_cast<usize>(a.hull.edges[static_cast<usize>(e)].origin)];
    for (;;) {
        const i32 next = a.hull.edges[static_cast<usize>(e)].next;
        const Vec4 head =
            a.hull.vertices[static_cast<usize>(a.hull.edges[static_cast<usize>(next)].origin)];
        Vec4 side = Cross3(head - tail, f.normal);
        const f32 sideSquared = LengthSquared3(side);
        if (sideSquared > constants::kZeroSafe.x) {
            side = side * (1.0f / std::sqrt(sideSquared));
            const f32 offset = Dot3(side, tail);
            const f32 d0 = Dot3(ends[0].point, side) - offset;
            const f32 d1 = Dot3(ends[1].point, side) - offset;
            // Survivors first, the crossing last -- so the end inside the plane leads.
            std::array<End, 2> clipped{};
            kept = 0;
            if (d0 <= 0.0f) {
                clipped[static_cast<usize>(kept++)] = ends[0];
            }
            if (d1 <= 0.0f) {
                clipped[static_cast<usize>(kept++)] = ends[1];
            }
            if (d1 * d0 < 0.0f) {
                clipped[static_cast<usize>(kept++)] =
                    End{ends[0].point + (ends[1].point - ends[0].point) * (d0 / (d0 - d1)),
                        MakeId(e & 0xFE, 0, 1, 1)};
            }
            ends = clipped;
        }
        e = next;
        tail = head;
        if (e == first) {
            break;
        }
        if (kept != 2) {
            return {};
        }
    }
    ContactManifold m;
    if (kept != 2) {
        return m;
    }
    const f32 reach = a.margin + b.radius;
    for (const End& end : ends) {
        const f32 separation = (Dot3(end.point, f.normal) - f.offset) - reach;
        if (separation <= 0.0f) {
            m.points[static_cast<usize>(m.count++)] =
                ContactPoint{end.point - f.normal * b.radius, separation, end.id};
        }
    }
    m.normal = f.normal;
    return m;
}

/// dmPCCollider::ComputeEE (0x1434CD680): half-edge `edge` against the capsule's segment, one
/// point midway between the two closest points.
ContactManifold CapsuleEdgeContact(const Polytope& a, const Capsule& b, i32 edge) {
    const HalfEdge& he = a.hull.edges[static_cast<usize>(edge)];
    const Vec4 tail = a.hull.vertices[static_cast<usize>(he.origin)];
    const Vec4 head = a.hull.vertices[static_cast<usize>(
        a.hull.edges[static_cast<usize>(he.twin)].origin)];
    Vec4 onEdge;
    Vec4 onCapsule;
    SegmentClosestPoints(tail, head, b.p1, b.p2, onEdge, onCapsule);
    ContactManifold m;
    const Vec4 cross = Cross3(head - tail, b.p2 - b.p1);
    const f32 lengthSquared = LengthSquared3(cross);
    if (!(lengthSquared >= kEpsilon)) {
        return m;
    }
    Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
    if (Dot3(tail - a.centroid, axis) < 0.0f) {
        axis = -axis;
    }
    m.count = 1;
    m.normal = axis;
    m.points[0].point = (onEdge + onCapsule) * 0.5f;
    m.points[0].separation = Dot3(onCapsule - onEdge, axis) - (b.radius + a.margin);
    m.points[0].id = MakeId(edge, 0, 1, 1);
    return m;
}

/// The witness point's feature id, read off the simplex GJK ended on: a vertex of A, or the
/// half-edge its first two distinct vertices span (type 3 when no half-edge joins them); a
/// vertex of the capsule, or its segment.
u32 CapsuleWitnessId(const Polytope& a, const GjkCache& simplex) {
    const i32 count = simplex.count;
    const i32 a0 = simplex.indexA[0];
    i32 other = -1;
    if (count >= 2 && simplex.indexA[1] != a0) {
        other = simplex.indexA[1];
    } else if (count == 3 && simplex.indexA[2] != a0) {
        other = simplex.indexA[2];
    }
    i32 indexA = a0;
    i32 typeA = 2;
    if (other >= 0) {
        indexA = 0;
        typeA = 3;
        for (i32 e = 0; e < static_cast<i32>(a.hull.edges.size()); ++e) {
            const HalfEdge& he = a.hull.edges[static_cast<usize>(e)];
            if (he.origin == a0 &&
                a.hull.edges[static_cast<usize>(he.twin)].origin == other) {
                indexA = e & 0xFE;
                typeA = 1;
                break;
            }
        }
    }
    const i32 b0 = simplex.indexB[0];
    const bool segment = (count >= 2 && simplex.indexB[1] != b0) ||
                         (count == 3 && simplex.indexB[2] != b0);
    return segment ? MakeId(indexA, 0, typeA, 1) : MakeId(indexA, b0, typeA, 2);
}

}  // namespace

ContactManifold CollidePolytopeSphere(const Polytope& a, const Sphere& b, GjkCache* cache) {
    const f32 reach = a.margin + b.radius;
    GjkCache cold;
    const Witness w = WarmClosestPoints(a, b, cache != nullptr ? *cache : cold);
    if (reach < w.distance) {
        return {};
    }
    Vector<Plane> planes;
    for (const HullFace& f : a.hull.faces) {
        planes.push_back(Plane{f.normal, f.offset});
    }
    return SphereContact(w, b, reach, planes);
}

// dmPCCollider::Collide (0x1434CD880). A clear GJK answer -- a normal, a distance of at least
// half the skin, a simplex short of a tetrahedron -- is trusted: within 5 degrees of a face the
// segment is clipped to that face, and otherwise (or if the clip keeps nothing) the contact is
// the single witness point. Anything less clear runs a SAT over A's faces and the edge axes the
// segment makes with A's edges, and collides on the winner.
ContactManifold CollidePolytopeCapsule(const Polytope& a, const Capsule& b, GjkCache* cache) {
    GjkCache cold;
    GjkCache& simplex = cache != nullptr ? *cache : cold;
    const Witness w = WarmClosestPoints(a, b, simplex);
    const f32 reach = b.radius + a.margin;
    if (reach < w.distance) {
        return {};
    }
    const f32 normalSquared = LengthSquared3(w.normal);
    if (!(normalSquared <= constants::kZeroSafe.x) && !(w.distance < a.margin * 0.5f) &&
        simplex.count != 4) {
        const Vec4 n = w.normal * (1.0f / std::sqrt(normalSquared));
        f32 aligned = -constants::kMaxFloat.x;
        i32 face = 0;
        for (i32 f = 0; f < static_cast<i32>(a.hull.faces.size()); ++f) {
            const f32 d = Dot3(a.hull.faces[static_cast<usize>(f)].normal, n);
            if (d > aligned) {
                aligned = d;
                face = f;
            }
        }
        if (aligned > 0.99619472f) {
            const ContactManifold m = CapsuleFaceContact(a, b, face);
            if (m.count > 0) {
                return m;
            }
        }
        ContactManifold m;
        m.count = 1;
        m.normal = n;
        m.points[0].point = w.onB - n * b.radius;
        m.points[0].separation = w.distance - reach;
        m.points[0].id = CapsuleWitnessId(a, simplex);
        return m;
    }

    // The SAT, unmargined against `reach`. Faces take the lead on a plain `<`; an edge axis
    // has to beat 0.9 of it plus half a slop, the polytope pair's edge hysteresis.
    f32 best = -constants::kMaxFloat.x;
    i32 winner = -1;
    bool edgeWins = false;
    for (i32 f = 0; f < static_cast<i32>(a.hull.faces.size()); ++f) {
        const HullFace& face = a.hull.faces[static_cast<usize>(f)];
        const f32 d1 = Dot3(b.p1, face.normal);
        const f32 d2 = Dot3(face.normal, b.p2);
        const f32 separation = (d1 < d2 ? d1 : d2) - face.offset;
        if (reach < separation) {
            return {};
        }
        if (best < separation) {
            best = separation;
            winner = f;
        }
    }
    const Vec4 segment = b.p2 - b.p1;
    for (i32 e = 0; e < static_cast<i32>(a.hull.edges.size()); e += 2) {
        const HalfEdge& he = a.hull.edges[static_cast<usize>(e)];
        const HalfEdge& twin = a.hull.edges[static_cast<usize>(he.twin)];
        const f32 c1 = Dot3(a.hull.faces[static_cast<usize>(he.face)].normal, segment);
        const f32 c2 = Dot3(a.hull.faces[static_cast<usize>(twin.face)].normal, segment);
        if (0.0f <= c2 * c1) {
            continue;  // the segment's direction does not cross this edge's arc
        }
        const Vec4 tail = a.hull.vertices[static_cast<usize>(he.origin)];
        const Vec4 cross = Cross3(a.hull.vertices[static_cast<usize>(twin.origin)] - tail, segment);
        const f32 lengthSquared = LengthSquared3(cross);
        f32 separation = -constants::kMaxFloat.x;
        if (lengthSquared >= kEpsilon) {
            Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
            if (Dot3(tail - a.centroid, axis) < 0.0f) {
                axis = -axis;
            }
            separation = Dot3(b.p1 - tail, axis);
        }
        if (reach < separation) {
            return {};
        }
        if (best * kEdgeBias + 0.5f * constants::kLinearSlop.x < separation) {
            best = separation;
            winner = e;
            edgeWins = true;
        }
    }
    if (winner < 0) {
        return {};
    }
    return edgeWins ? CapsuleEdgeContact(a, b, winner) : CapsuleFaceContact(a, b, winner);
}

// -- the polytope/polytope collider --------------------------------------------------------
//
// dmPolytopeCollider (WoW 0x1434CF730) runs in A's frame with B placed by the matrix it builds
// from the relative quaternion, and it writes every transform out lane by lane in one
// association: points as `((c0 x + t) + c1 y) + c2 z`, directions as `(c1 y + c0 x) + c2 z`.
// The helpers below keep those orders, because a resting pair's separation is the difference
// of two nearly equal sums and its last bit decides how the stack settles.
namespace {

constexpr f32 kPairMargin = 0.02f;   // both skins, a constant in the collider (0x3CA3D70A)
constexpr f32 kPairTiny = 1.1754944e-35f;

struct PairFrame {
    Vec4 c[3];    ///< B's rotation in A's frame, as columns
    Vec4 t;       ///< B's origin in A's frame
    Vec4 rt[3];   ///< the transpose: A's rotation in B's frame
    Vec4 it;      ///< A's origin in B's frame
};

PairFrame MakePairFrame(const Transform& xf) {
    const Vec4& q = xf.rotation;
    const Vec4 q2 = q + q;
    const Vec4 sq = q2 * q;
    const Vec4 cross{q2.z * q.x, q2.y * q.x, q2.z * q.y, 0.0f};
    const Vec4 spin{q.w * q2.y, q.w * q2.z, q.w * q2.x, 0.0f};
    const Vec4 sum = spin + cross;
    const Vec4 difference = cross - spin;
    PairFrame f;
    f.c[0] = {(1.0f - sq.y) - sq.z, sum.y, difference.x, 0.0f};
    f.c[1] = {difference.y, (1.0f - sq.x) - sq.z, sum.z, 0.0f};
    f.c[2] = {sum.x, difference.z, (1.0f - sq.x) - sq.y, 0.0f};
    f.t = Vec4{xf.position.x, xf.position.y, xf.position.z, 0.0f};
    f.rt[0] = {f.c[0].x, f.c[1].x, f.c[2].x, 0.0f};
    f.rt[1] = {f.c[0].y, f.c[1].y, f.c[2].y, 0.0f};
    f.rt[2] = {f.c[0].z, f.c[1].z, f.c[2].z, 0.0f};
    f.it = -((f.rt[1] * f.t.y + f.rt[0] * f.t.x) + f.rt[2] * f.t.z);
    return f;
}

Vec4 FramePoint(const Vec4 (&c)[3], const Vec4& t, const Vec4& v) {
    return ((c[0] * v.x + t) + c[1] * v.y) + c[2] * v.z;
}

Vec4 FrameDirection(const Vec4 (&c)[3], const Vec4& v) {
    return (c[1] * v.y + c[0] * v.x) + c[2] * v.z;
}

/// SSE's max and min: the second operand wins a tie or a NaN.
f32 MaxPs(f32 a, f32 b) { return a > b ? a : b; }
f32 MinPs(f32 a, f32 b) { return a < b ? a : b; }
f32 ClampPs01(f32 v) { return MaxPs(0.0f, MinPs(v, 1.0f)); }

const Vec4& Tail(const Polytope& p, i32 edge) {
    return p.hull.vertices[static_cast<usize>(p.hull.edges[static_cast<usize>(edge)].origin)];
}

const Vec4& Head(const Polytope& p, i32 edge) {
    return Tail(p, p.hull.edges[static_cast<usize>(edge)].twin);
}

const Vec4& EdgeNormal(const Polytope& p, i32 edge) {
    return p.hull.faces[static_cast<usize>(p.hull.edges[static_cast<usize>(edge)].face)].normal;
}

/// The vertex farthest along `direction`, measured from vertex 0; the first wins a tie.
i32 SupportIndex(const Polytope& p, const Vec4& direction) {
    const Vector<Vec4>& v = p.hull.vertices;
    f32 best = 0.0f;
    i32 index = 0;
    for (usize j = 1; j < v.size(); ++j) {
        const f32 d = Dot3(v[j] - v[0], direction);
        if (best < d) {
            best = d;
            index = static_cast<i32>(j);
        }
    }
    return index;
}

/// A's face against B's support (dmPolytope::GetSupport, WoW 0x1434CDFE0).
SatAxis FaceAAxis(const Polytope& a, const Polytope& b, const PairFrame& f, i32 face) {
    const HullFace& plane = a.hull.faces[static_cast<usize>(face)];
    const Vec4& n = plane.normal;
    const i32 support = SupportIndex(b, -FrameDirection(f.rt, n));
    const f32 d = Dot3(FramePoint(f.c, f.t, b.hull.vertices[static_cast<usize>(support)]), n);
    return SatAxis{(d - plane.offset) - kPairMargin, face, support, SatAxis::kFaceA};
}

/// B's face against A's support (WoW 0x1434CE150, and inline in the sweep).
SatAxis FaceBAxis(const Polytope& a, const Polytope& b, const PairFrame& f, i32 face) {
    const HullFace& plane = b.hull.faces[static_cast<usize>(face)];
    const Vec4& n = plane.normal;
    const i32 support = SupportIndex(a, -FrameDirection(f.c, n));
    const f32 d = Dot3(FramePoint(f.rt, f.it, a.hull.vertices[static_cast<usize>(support)]), n);
    return SatAxis{(d - plane.offset) - kPairMargin, support, face, SatAxis::kFaceB};
}

/// The axis two edges span, out of A by A's centroid alone, and B's separation along it
/// (WoW 0x1434CE2C0). A degenerate pair reads -FLT_MAX.
SatAxis EdgePairAxis(const Polytope& a, const Polytope& b, const PairFrame& f, i32 ea, i32 eb) {
    const Vec4& tailA = Tail(a, ea);
    const Vec4& tailB = Tail(b, eb);
    const Vec4 cross = Cross3(Head(a, ea) - tailA, FrameDirection(f.c, Head(b, eb) - tailB));
    const f32 lengthSquared = LengthSquared3(cross);
    if (!(lengthSquared > kPairTiny)) {
        return SatAxis{-constants::kMaxFloat.x, ea, eb, SatAxis::kEdge};
    }
    Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
    if (Dot3(tailA - a.centroid, axis) < 0.0f) {
        axis = -axis;
    }
    return SatAxis{Dot3(FramePoint(f.c, f.t, tailB) - tailA, axis) - kPairMargin, ea, eb,
                   SatAxis::kEdge};
}

/// Whether a cached edge pair still builds a Minkowski face (WoW 0x1434CE490).
bool EdgePairStillCrosses(const Polytope& a, const Polytope& b, const PairFrame& f, i32 ea,
                          i32 eb) {
    const Vec4 dirA = Head(a, ea) - Tail(a, ea);
    const Vec4 dirB = FrameDirection(f.c, Head(b, eb) - Tail(b, eb));
    const f32 b1 = Dot3(FrameDirection(f.c, EdgeNormal(b, eb)), dirA);
    const f32 b2 = Dot3(FrameDirection(f.c, EdgeNormal(b, eb + 1)), dirA);
    const f32 a1 = Dot3(-EdgeNormal(a, ea), dirB);
    const f32 a2 = Dot3(-EdgeNormal(a, ea + 1), dirB);
    return !(0.0f <= b2 * b1) && !(0.0f <= a1 * a2) && !(a2 * b1 <= 0.0f);
}

/// Every edge pair that builds a Minkowski face (WoW 0x1434CE6B0). False when one separates,
/// with the cache written; otherwise `best` holds the deepest.
bool TestEdgePairs(const Polytope& a, const Polytope& b, const PairFrame& f, SatAxis& best,
                   SatCache* cache) {
    best = SatAxis{};
    const i32 edgesA = static_cast<i32>(a.hull.edges.size());
    const i32 edgesB = static_cast<i32>(b.hull.edges.size());
    for (i32 eb = 0; eb < edgesB; eb += 2) {
        const Vec4 normalB1 = FrameDirection(f.c, EdgeNormal(b, eb));
        const Vec4 normalB2 = FrameDirection(f.c, EdgeNormal(b, eb + 1));
        const Vec4& tailB = Tail(b, eb);
        const Vec4 dirB = FrameDirection(f.c, Head(b, eb) - tailB);
        for (i32 ea = 0; ea + 1 < edgesA; ea += 2) {
            const Vec4& tailA = Tail(a, ea);
            const Vec4 dirA = Head(a, ea) - tailA;
            const f32 cba = Dot3(dirA, normalB2);
            const f32 dba = Dot3(dirA, normalB1);
            const f32 adc = Dot3(EdgeNormal(a, ea), dirB);
            const f32 bdc = Dot3(EdgeNormal(a, ea + 1), dirB);
            if (0.0f <= MaxPs(MaxPs(cba * dba, adc * bdc), bdc * dba)) {
                continue;
            }
            const Vec4 cross = Cross3(dirA, dirB);
            const f32 lengthSquared = LengthSquared3(cross);
            if (!(lengthSquared > kPairTiny)) {
                continue;
            }
            Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
            // Out of A by whichever centroid gives the longer arm along it.
            const f32 armA = Dot3(tailA - a.centroid, axis);
            const f32 armB = Dot3(FrameDirection(f.c, tailB - b.centroid), axis);
            const bool flip = std::abs(armB) < std::abs(armA) ? armA < 0.0f : 0.0f < armB;
            if (flip) {
                axis = -axis;
            }
            const f32 separation = Dot3(FramePoint(f.c, f.t, tailB) - tailA, axis) - kPairMargin;
            if (0.0f < separation) {
                if (cache != nullptr) {
                    *cache = SatCache{separation, static_cast<u8>(ea), static_cast<u8>(eb), 3};
                }
                return false;
            }
            if (best.separation < separation) {
                best = SatAxis{separation, ea, eb, SatAxis::kEdge};
            }
        }
    }
    return true;
}

/// The closest points of two segments and their distance (dmDistance_SegmentSegment, WoW
/// 0x1434C2A90, with both radii zero). Zero when the points coincide.
f32 SegmentDistance(const Vec4& p1, const Vec4& q1, const Vec4& p2, const Vec4& q2, Vec4& onA,
                    Vec4& onB) {
    const Vec4 d1 = q1 - p1;
    const Vec4 d2 = q2 - p2;
    const Vec4 r = p1 - p2;
    const f32 a = LengthSquared3(d1);
    const f32 e = LengthSquared3(d2);
    const bool longA = (a * a + a * a) + a * a > kPairTiny;
    const bool longB = (e * e + e * e) + e * e > kPairTiny;
    if (!longA && !longB) {
        onA = p1;
        onB = p2;
    } else {
        const f32 fr = Dot3(r, d2);
        f32 s = 0.0f;
        f32 t = 0.0f;
        if (!longA) {
            t = ClampPs01(fr / e);
        } else {
            const f32 c = Dot3(r, d1);
            if (longB) {
                const f32 b = Dot3(d2, d1);
                const f32 denom = e * a - b * b;
                if ((denom * denom + denom * denom) + denom * denom > kPairTiny) {
                    s = ClampPs01((b * fr - c * e) / denom);
                }
                t = (b * s + fr) / e;
                if (t < 0.0f) {
                    t = 0.0f;
                    s = ClampPs01(-c / a);
                } else if (1.0f < t) {
                    t = 1.0f;
                    s = ClampPs01((b - c) / a);
                }
            } else {
                s = ClampPs01(-c / a);
            }
        }
        onB = d2 * t + p2;
        onA = d1 * s + p1;
    }
    const f32 dd = LengthSquared3(onB - onA);
    if (dd <= kPairTiny) {
        onB = onA;
        return 0.0f;
    }
    return std::sqrt(dd);
}

/// The one-point manifold of an edge pair (WoW 0x1434CF300). The cached path first checks the
/// pair is still what the stored separation said -- against half the witness distance.
ContactManifold PairEdges(const Polytope& a, const Polytope& b, const PairFrame& f, i32 ea, i32 eb,
                          const f32* cachedSeparation) {
    ContactManifold m;
    const Vec4& tailA = Tail(a, ea);
    const Vec4& headA = Head(a, ea);
    const Vec4 tailB = FramePoint(f.c, f.t, Tail(b, eb));
    const Vec4 headB = FramePoint(f.c, f.t, Head(b, eb));
    Vec4 onA{};
    Vec4 onB{};
    const f32 distance = SegmentDistance(tailA, headA, tailB, headB, onA, onB);
    if (cachedSeparation != nullptr &&
        std::abs(kPairMargin + *cachedSeparation) < 0.5f * distance) {
        return m;
    }
    const Vec4 cross = Cross3(headA - tailA, headB - tailB);
    const f32 lengthSquared = LengthSquared3(cross);
    if (!(lengthSquared > kPairTiny)) {
        return m;
    }
    Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
    if (Dot3(tailA - a.centroid, axis) < 0.0f) {
        axis = -axis;
    }
    m.count = 1;
    m.normal = axis;
    m.points[0].point = (onA + onB) * 0.5f;
    m.points[0].separation = Dot3(onB - onA, axis) - kPairMargin;
    m.points[0].id = MakeId(ea, eb, 1, 1);
    return m;
}

/// Reference face `face` of `ref` against face `incident` of `inc`, which `c`/`t` place in the
/// reference frame (dmPolytopeCollider::Clip, WoW 0x1434CEC60).
ContactManifold PairClip(const Polytope& ref, i32 face, const Polytope& inc, i32 incident,
                         const Vec4 (&c)[3], const Vec4& t) {
    Vector<ClipPoint> polygon;
    const i32 first = inc.hull.faces[static_cast<usize>(incident)].firstEdge;
    i32 e = first;
    do {
        const HalfEdge& edge = inc.hull.edges[static_cast<usize>(e)];
        polygon.push_back(ClipPoint{
            FramePoint(c, t, inc.hull.vertices[static_cast<usize>(edge.origin)]), e & 0xFFFE,
            MakeId(face, edge.origin, 0, 2)});
        e = edge.next;
    } while (e != first && polygon.size() < 32);
    const HullFace& plane = ref.hull.faces[static_cast<usize>(face)];
    return ClipPatch(std::move(polygon), FaceSidePlanes(ref, face, kPairMargin), plane.normal,
                     plane.offset, kPairMargin);
}

/// A's face as the reference (the collider's ClipFaceA, WoW 0x1434CF630).
ContactManifold PairClipFaceA(const Polytope& a, const Polytope& b, const PairFrame& f,
                              const SatAxis& axis) {
    const Vec4& n = a.hull.faces[static_cast<usize>(axis.indexA)].normal;
    const i32 incident = SupportFace(b, -FrameDirection(f.rt, n), axis.indexB);
    return PairClip(a, axis.indexA, b, incident, f.c, f.t);
}

/// B's face as the reference, clipped in B's frame and brought back (WoW 0x1434CF180).
ContactManifold PairClipFaceB(const Polytope& a, const Polytope& b, const PairFrame& f,
                              const SatAxis& axis) {
    const Vec4& n = b.hull.faces[static_cast<usize>(axis.indexB)].normal;
    const i32 incident = SupportFace(a, -FrameDirection(f.c, n), axis.indexA);
    ContactManifold m = PairClip(b, axis.indexB, a, incident, f.rt, f.it);
    m.normal = -FrameDirection(f.c, m.normal);
    for (i32 i = 0; i < m.count; ++i) {
        ContactPoint& p = m.points[static_cast<usize>(i)];
        const u32 id = p.id;
        p.id = ((id & 0xFF) << 8) | ((id >> 8) & 0xFF) | (((id >> 16) & 0xFF) << 24) |
               (((id >> 24) & 0xFF) << 16);
        p.point = FramePoint(f.c, f.t, p.point);
    }
    return m;
}

ContactManifold PairManifold(const Polytope& a, const Polytope& b, const PairFrame& f,
                             const SatAxis& axis) {
    switch (axis.kind) {
        case SatAxis::kFaceA: return PairClipFaceA(a, b, f, axis);
        case SatAxis::kFaceB: return PairClipFaceB(a, b, f, axis);
        case SatAxis::kEdge: return PairEdges(a, b, f, axis.indexA, axis.indexB, nullptr);
        default: break;
    }
    return {};
}

/// The warm path's tolerance, compared in double as the engine does.
bool Stale(f32 separation, f32 cached) {
    return static_cast<double>(std::abs(separation - cached)) >= 0.0049999999;
}

}  // namespace

ContactManifold CollidePolytopePolytope(const Polytope& a, const Polytope& b,
                                        const Transform& xfB, SatCache* cache) {
    const PairFrame f = MakePairFrame(xfB);
    const f32 halfSlop = 0.5f * constants::kLinearSlop.x;

    // -- the cached axis: re-measured, and trusted unless it drifted a slop. A cached collide
    // that makes no points always falls through to the full sweep. ------------------------
    if (cache != nullptr && cache->type >= 1 && cache->type <= 3) {
        SatAxis axis;
        bool measure = true;
        if (cache->type == 1) {
            axis = FaceAAxis(a, b, f, cache->indexA);
        } else if (cache->type == 2) {
            axis = FaceBAxis(a, b, f, cache->indexB);
        } else if (EdgePairStillCrosses(a, b, f, cache->indexA, cache->indexB)) {
            axis = EdgePairAxis(a, b, f, cache->indexA, cache->indexB);
        } else {
            measure = false;
        }
        if (measure) {
            if (0.0f < axis.separation) {
                return {};  // still separated; the cache keeps its stale value on purpose
            }
            if (!Stale(axis.separation, cache->separation)) {
                const ContactManifold m =
                    axis.kind == SatAxis::kEdge
                        ? PairEdges(a, b, f, axis.indexA, axis.indexB, &axis.separation)
                        : PairManifold(a, b, f, axis);
                if (m.count > 0) {
                    return m;
                }
            }
        }
    }

    // -- the full sweep: A's faces, then B's against the running best, which they have to
    // clear by `kFaceBias` times it plus half a slop. Every exit writes the cache. ----------
    SatAxis best;
    for (i32 face = 0; face < static_cast<i32>(a.hull.faces.size()); ++face) {
        const SatAxis axis = FaceAAxis(a, b, f, face);
        if (0.0f < axis.separation) {
            if (cache != nullptr) {
                *cache = SatCache{axis.separation, static_cast<u8>(face),
                                  static_cast<u8>(axis.indexB), 1};
            }
            return {};
        }
        if (best.separation < axis.separation) {
            best = axis;
        }
    }
    for (i32 face = 0; face < static_cast<i32>(b.hull.faces.size()); ++face) {
        const SatAxis axis = FaceBAxis(a, b, f, face);
        if (0.0f < axis.separation) {
            if (cache != nullptr) {
                *cache = SatCache{axis.separation, static_cast<u8>(axis.indexA),
                                  static_cast<u8>(face), 2};
            }
            return {};
        }
        if (kFaceBias * best.separation + halfSlop < axis.separation) {
            best = axis;
        }
    }
    SatAxis edge;
    if (!TestEdgePairs(a, b, f, edge, cache)) {
        return {};
    }

    ContactManifold m = PairManifold(a, b, f, best);
    // The edge axis is weighed against the face manifold's own deepest point, not the face
    // query -- a clipped patch routinely holds points shallower than its axis.
    f32 deepest = 0.0f;
    for (i32 i = 0; i < m.count; ++i) {
        deepest = MinPs(deepest, m.points[static_cast<usize>(i)].separation);
    }
    const bool edgeWins =
        edge.kind == SatAxis::kEdge &&
        ((m.count < 2 && best.separation * kEdgeBias + halfSlop < edge.separation) ||
         deepest * kEdgeBias + halfSlop < edge.separation);
    const SatAxis& won = edgeWins ? edge : best;
    if (edgeWins) {
        m = PairManifold(a, b, f, edge);
    }
    if (cache != nullptr && won.kind != SatAxis::kNone) {
        *cache = SatCache{won.separation, static_cast<u8>(won.indexA),
                          static_cast<u8>(won.indexB), static_cast<u8>(won.kind)};
    }
    return m;
}

// -- triangle pairs ------------------------------------------------------------------------
//
// The mesh contact's three per-triangle colliders. None of them reads the triangle's radius:
// each hard-codes the triangle's 0.01 skin. Unlike the convex entries they normalise through a
// true divide (sqrtss + divss), as the engine's triangle colliders do.

namespace {

constexpr f32 kCos2Degrees = 0.99939084f;
constexpr f32 kCos5Degrees = 0.99619472f;


/// dmAtan2 (0x14349A720): the one-term approximation, with its own zero and NaN handling.
f32 Atan2(f32 y, f32 x) {
    constexpr f32 kPi = 3.1415927f;
    if (x != 0.0f) {
        const f32 z = y / x;
        if (std::abs(z) < 1.0f) {
            const f32 a = z / ((z * 0.28f) * z + 1.0f);
            if (x < 0.0f) {
                return y >= 0.0f ? a + kPi : a - kPi;
            }
            return a;
        }
        const f32 a = 1.5707964f - z / (z * z + 0.28f);
        return y < 0.0f ? a - kPi : a;
    }
    if (y <= 0.0f) {
        return y == 0.0f ? 0.0f : -1.5707964f;
    }
    return 1.5707964f;
}

/// dmTCCollider's working set: the corners, the unit face normal, and the unit normal of the
/// triangle across each edge, built from the far vertex whether or not that neighbour exists.
/// Only the feature tests ask `adjacentId` whether it does; the face clip never does.
struct CapsuleOnTriangle {
    const Triangle& t;
    const Capsule& c;
    Vec4 v[3];
    Vec4 n;
    Vec4 neighbour[3];

    CapsuleOnTriangle(const Triangle& triangle, const Capsule& capsule)
        : t(triangle), c(capsule), v{triangle.v1, triangle.v2, triangle.v3},
          n(Normalize3(Cross3(triangle.v2 - triangle.v1, triangle.v3 - triangle.v1))),
          neighbour{Normalize3(Cross3(v[1] - t.adjacent[0], v[0] - t.adjacent[0])),
                    Normalize3(Cross3(v[2] - t.adjacent[1], v[1] - t.adjacent[1])),
                    Normalize3(Cross3(v[0] - t.adjacent[2], v[2] - t.adjacent[2]))} {}

    bool Open(i32 edge) const { return t.adjacentId[static_cast<usize>(edge)] == -1; }

    /// A normal leaning across edge `edge` (tail -> head) into a real neighbour's side.
    bool Leans(const Vec4& normal, i32 edge, const Vec4& tail, const Vec4& head) const {
        return !Open(edge) &&
               Dot3(Cross3(normal, neighbour[static_cast<usize>(edge)]), head - tail) < 0.0f;
    }

    /// dmTCCollider::ComputeFV (0x1434C62D0): the segment clipped to the side planes pushed out
    /// by the triangle's 0.01, both ends surviving every plane; then each end within reach of
    /// the face. A point the clip made on an edge whose neighbour lies within 2 degrees of the
    /// face is the neighbour's to report, and is dropped here.
    ContactManifold FaceClip() const {
        struct End {
            Vec4 point{};
            u32 id{0};
        };
        std::array<End, 2> ends = {End{c.p1, MakeId(0, 0, 0, 2)}, End{c.p2, MakeId(0, 1, 0, 2)}};
        for (i32 k = 0; k < 3; ++k) {
            const Vec4 side = Normalize3(Cross3(v[(k + 1) % 3] - v[k], n));
            const f32 offset = Dot3(side, v[k]) + kTriangleContactMargin;
            const f32 d0 = Dot3(side, ends[0].point) - offset;
            const f32 d1 = Dot3(side, ends[1].point) - offset;
            std::array<End, 2> kept{};
            i32 count = 0;
            if (d0 <= 0.0f) {
                kept[static_cast<usize>(count++)] = ends[0];
            }
            if (d1 <= 0.0f) {
                kept[static_cast<usize>(count++)] = ends[1];
            }
            if (d1 * d0 < 0.0f && count < 2) {
                kept[static_cast<usize>(count++)] =
                    End{(ends[1].point - ends[0].point) * (d0 / (d0 - d1)) + ends[0].point,
                        MakeId(k, 0, 1, 1)};
            }
            if (count < 2) {
                return {};
            }
            ends = kept;
        }
        const f32 reach = c.radius + kTriangleContactMargin;
        ContactManifold m;
        m.normal = n;
        for (const End& e : ends) {
            const i32 edge = static_cast<i32>(e.id & 0xFF);
            if (((e.id >> 16) & 0xFF) == 1 && kCos2Degrees < Dot3(neighbour[edge], n)) {
                continue;
            }
            const f32 separation = Dot3(e.point - v[0], n);
            if (separation <= reach) {
                // An end keeps the triangle's index in its id; a crossing is made zeroed.
                m.idHigh[static_cast<usize>(m.count)] =
                    ((e.id >> 16) & 0xFF) == 0 ? static_cast<u32>(t.index) : 0u;
                m.points[static_cast<usize>(m.count++)] =
                    ContactPoint{e.point - n * c.radius, separation - reach, e.id};
            }
        }
        return m;
    }

    /// dmTCCollider::ComputeEE (0x1434C6AE0): edge `k` against the segment, one point on the
    /// capsule's surface, the axis turned away from the opposite corner.
    ContactManifold EdgeCross(i32 k) const {
        const Vec4& tail = v[k];
        const Vec4& head = v[(k + 1) % 3];
        Vec4 onEdge;
        Vec4 onCapsule;
        SegmentClosestPoints(tail, head, c.p1, c.p2, onEdge, onCapsule);
        const Vec4 cross = Cross3(head - tail, c.p2 - c.p1);
        const f32 lengthSquared = LengthSquared3(cross);
        if (!(lengthSquared > constants::kZeroSafe.x)) {
            return {};
        }
        Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
        if (Dot3(tail - v[(k + 2) % 3], axis) < 0.0f) {
            axis = -axis;
        }
        const f32 separation =
            Dot3(onCapsule - onEdge, axis) - (kTriangleContactMargin + c.radius);
        if (0.0f < separation) {
            return {};
        }
        ContactManifold m;
        m.count = 1;
        m.normal = axis;
        m.points[0] = ContactPoint{onCapsule - axis * c.radius, separation, MakeId(k, 0, 1, 1)};
        return m;
    }
};

}  // namespace

ContactManifold CollideTriangleSphere(const Triangle& a, const Sphere& b, GjkCache* cache) {
    // dmTSManifold (0x1434C60D0): one-sided -- the back of a mesh triangle does not collide,
    // however deep the overlap, and a NaN normal (a zero-area triangle) collides with nothing
    // -- then dmPSManifold on the triangle as a two-faced polytope.
    const Vec4 normal = Normalize3(a.RawNormal());
    if (!(Dot3(b.centre - a.v1, normal) >= 0.0f)) {
        return {};
    }
    const f32 reach = kTriangleContactMargin + b.radius;
    GjkCache cold;
    const Witness w = WarmClosestPoints(a, b, cache != nullptr ? *cache : cold);
    if (reach < w.distance) {
        return {};
    }
    const f32 offset = Dot3(Centroid(a), normal);
    ContactManifold m =
        SphereContact(w, b, reach, {Plane{normal, offset}, Plane{-normal, -offset}});
    m.idHigh[0] = static_cast<u32>(a.index);
    return m;
}

// dmTCCollider::Collide (0x1434C6D10). One-sided at the capsule's midpoint. A clear GJK answer
// -- a normal, a distance of at least a slop, a simplex short of a tetrahedron -- within 5
// degrees of the face clips the segment to it; otherwise (or if the clip keeps nothing) the
// contact is the single witness point, refused when its normal leans into a real neighbour
// across the vertex or edge it came from. Anything less clear runs a SAT over the face and
// the three edge-segment axes; an edge axis only wins across an open edge or a fold of more
// than 2 degrees that the segment actually crosses.
ContactManifold CollideTriangleCapsule(const Triangle& a, const Capsule& b, GjkCache* cache) {
    const Vec4 segment = b.p2 - b.p1;
    if (LengthSquared3(segment) <= constants::kZeroSafe.x) {
        return {};
    }
    const CapsuleOnTriangle tc(a, b);
    const Vec4& n = tc.n;
    if (Dot3((b.p2 + b.p1) * 0.5f - a.v1, n) < 0.0f) {
        return {};  // behind; a NaN normal passes, as the engine's does
    }
    GjkCache cold;
    GjkCache& simplex = cache != nullptr ? *cache : cold;
    const Witness w = WarmClosestPoints(a, b, simplex);
    const f32 reach = b.radius + kTriangleContactMargin;
    if (reach < w.distance) {
        return {};
    }

    const f32 normalSquared = LengthSquared3(w.normal);
    if (!(normalSquared <= constants::kZeroSafe.x) && !(w.distance < constants::kLinearSlop.x) &&
        simplex.count != 4) {
        const Vec4 normal = w.normal * (1.0f / std::sqrt(normalSquared));
        if (Dot3(n, normal) > kCos5Degrees) {
            const ContactManifold m = tc.FaceClip();
            if (m.count > 0) {
                return m;
            }
        }
        // The witness point's features, read off the simplex GJK ended on.
        bool usedA[3] = {false, false, false};
        bool usedB[2] = {false, false};
        for (i32 k = 0; k < simplex.count && k < 4; ++k) {
            const i32 ia = simplex.indexA[static_cast<usize>(k)];
            const i32 ib = simplex.indexB[static_cast<usize>(k)];
            if (ia >= 0 && ia < 3) {
                usedA[ia] = true;
            }
            if (ib >= 0 && ib < 2) {
                usedB[ib] = true;
            }
        }
        const i32 countA = static_cast<i32>(usedA[0]) + usedA[1] + usedA[2];
        i32 featureA = 0;
        i32 typeA = 0;
        if (countA == 1) {
            const i32 i = std::clamp(simplex.indexA[0], 0, 2);
            const i32 prev = (i + 2) % 3;
            const i32 next = (i + 1) % 3;
            if (tc.Leans(normal, prev, tc.v[prev], tc.v[i]) ||
                tc.Leans(normal, i, tc.v[i], tc.v[next])) {
                return {};
            }
            featureA = i;
            typeA = 2;
        } else if (countA == 2) {
            const i32 edge = !usedA[1] ? 2 : usedA[0] ? 0 : usedA[2] ? 1 : 2;
            if (tc.Leans(normal, edge, tc.v[edge], tc.v[(edge + 1) % 3])) {
                return {};
            }
            featureA = edge;
            typeA = 1;
        }
        const bool vertexB = static_cast<i32>(usedB[0]) + usedB[1] == 1;
        ContactManifold m;
        m.count = 1;
        m.normal = normal;
        m.points[0].point = w.onB - normal * b.radius;
        m.points[0].separation = w.distance - reach;
        m.points[0].id = vertexB ? MakeId(featureA, simplex.indexB[0], typeA, 2)
                                 : MakeId(featureA, 0, typeA, 1);
        return m;
    }

    // The SAT, unmargined: the face by the deeper end, then each edge crossed with the
    // segment, which must beat 0.9 of the incumbent plus half a slop.
    const f32 d1 = Dot3(b.p1 - a.v1, n);
    const f32 d2 = Dot3(b.p2 - a.v1, n);
    const f32 face = d1 < d2 ? d1 : d2;
    f32 best = -constants::kMaxFloat.x;
    i32 winner = -2;  // -1 the face, 0..2 an edge; a NaN face leaves nothing to collide on
    if (best < face) {
        best = face;
        winner = -1;
    }
    const Vec4 direction[3] = {Normalize3(tc.v[1] - tc.v[0]), Normalize3(tc.v[2] - tc.v[1]),
                               Normalize3(tc.v[0] - tc.v[2])};
    for (i32 k = 0; k < 3; ++k) {
        const Vec4 cross = Cross3(tc.v[(k + 1) % 3] - tc.v[k], segment);
        const f32 lengthSquared = LengthSquared3(cross);
        f32 separation = -constants::kMaxFloat.x;
        if (lengthSquared > constants::kZeroSafe.x) {
            Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
            if (Dot3(tc.v[k] - tc.v[(k + 2) % 3], axis) < 0.0f) {
                axis = -axis;
            }
            separation = Dot3(b.p1 - tc.v[k], axis);
        }
        if (!(best * 0.9f + 0.5f * constants::kLinearSlop.x < separation)) {
            continue;
        }
        // The fold across the edge, signed about the edge: past -2 degrees the neighbour bends
        // away from the face, and then the axis stands only if the segment crosses the fold.
        const Vec4& other = tc.neighbour[k];
        const f32 fold = Atan2(Dot3(Cross3(other, n), direction[k]), Dot3(other, n));
        if (tc.Open(k) ||
            (fold < -0.034906585f && !(0.0f <= Dot3(other, segment) * Dot3(n, segment)))) {
            best = separation;
            winner = k;
        }
    }
    if (winner == -2) {
        return {};
    }
    return winner < 0 ? tc.FaceClip() : tc.EdgeCross(winner);
}

namespace {

/// B's placement as dmTPCollider::Collide lays it out: rotation columns with the diagonal
/// summed (1 - 2a^2) - 2b^2, their transpose, both origins, and the collider's association
/// for moving a point, `((c0 x + p) + c1 y) + c2 z`.
struct TriangleFrame {
    Vec4 r[3]{};
    Vec4 p{};
    Vec4 inv[3]{};
    Vec4 invP{};

    explicit TriangleFrame(const Transform& xf) {
        const Mtx m = RotationMatrix(xf.rotation);
        const Vec4& q = xf.rotation;
        const f32 xx = 2.0f * (q.x * q.x);
        const f32 yy = 2.0f * (q.y * q.y);
        const f32 zz = 2.0f * (q.z * q.z);
        r[0] = m.c[0];
        r[1] = m.c[1];
        r[2] = m.c[2];
        r[0].x = (1.0f - yy) - zz;
        r[1].y = (1.0f - xx) - zz;
        r[2].z = (1.0f - xx) - yy;
        p = xf.position;
        inv[0] = Vec4{r[0].x, r[1].x, r[2].x, 0.0f};
        inv[1] = Vec4{r[0].y, r[1].y, r[2].y, 0.0f};
        inv[2] = Vec4{r[0].z, r[1].z, r[2].z, 0.0f};
        invP = -TurnToShape(p);
    }

    Vec4 ToMesh(const Vec4& v) const { return ((r[0] * v.x + p) + r[1] * v.y) + r[2] * v.z; }
    Vec4 ToShape(const Vec4& v) const {
        return ((inv[0] * v.x + invP) + inv[1] * v.y) + inv[2] * v.z;
    }
    Vec4 TurnToMesh(const Vec4& v) const { return (r[1] * v.y + r[0] * v.x) + r[2] * v.z; }
    Vec4 TurnToShape(const Vec4& v) const {
        return (inv[1] * v.y + inv[0] * v.x) + inv[2] * v.z;
    }
};

/// dmTPCollider's working set (WoW 0x1434C9420). The triangle's face plane and centroid are
/// dmPartialPolytope::Create's (0x1434BF8B0); that function builds the three adjacency edge
/// planes too, and nothing in this collider reads them -- the modern triangle/polytope pair
/// has no internal-edge fix at all.
///
/// Axis kinds match SatAxis: kFaceA is the triangle's face (indexB: B's support vertex),
/// kFaceB one of B's faces (indexA: the triangle's support corner), kEdge a triangle edge
/// against B's even half-edge. The SAT cache stores exactly those.
struct PolytopeOnTriangle {
    const Triangle& t;
    const Polytope& b;
    TriangleFrame frame;
    Vec4 v[3];
    Vec4 n;
    f32 offset;
    Vec4 centroid;
    f32 margin;

    PolytopeOnTriangle(const Triangle& triangle, const Polytope& polytope, const Transform& xf)
        : t(triangle), b(polytope), frame(xf), v{triangle.v1, triangle.v2, triangle.v3},
          n(Normalize3(Cross3(v[1] - v[0], v[2] - v[1]))), offset(Dot3(n, v[0])),
          centroid(Centroid(triangle)), margin(kTriangleContactMargin + polytope.margin) {}

    const Vec4& Vertex(i32 i) const { return b.hull.vertices[static_cast<usize>(i)]; }
    const HalfEdge& Edge(i32 e) const { return b.hull.edges[static_cast<usize>(e)]; }
    const HullFace& Face(i32 f) const { return b.hull.faces[static_cast<usize>(f)]; }

    /// The triangle's face: B's vertex deepest along it, found in B's frame relative to its
    /// first vertex (the first of equals), and measured back in the mesh's.
    SatAxis TestFace() const {
        const Vec4 direction = -frame.TurnToShape(n);
        i32 support = 0;
        f32 deepest = 0.0f;
        for (i32 i = 1; i < static_cast<i32>(b.hull.vertices.size()); ++i) {
            const f32 d = Dot3(Vertex(i) - Vertex(0), direction);
            if (deepest < d) {
                deepest = d;
                support = i;
            }
        }
        return SatAxis{(Dot3(frame.ToMesh(Vertex(support)), n) - offset) - margin, 0, support,
                       SatAxis::kFaceA};
    }

    /// B's face `f`: the triangle corner deepest along it (the first of equals), measured in
    /// B's frame.
    SatAxis TestFace(i32 f) const {
        const HullFace& face = Face(f);
        const Vec4 direction = -frame.TurnToMesh(face.normal);
        i32 support = 0;
        f32 deepest = Dot3(direction, v[0]);
        for (i32 k = 1; k < 3; ++k) {
            const f32 d = Dot3(direction, v[k]);
            if (deepest < d) {
                deepest = d;
                support = k;
            }
        }
        return SatAxis{(Dot3(frame.ToShape(v[support]), face.normal) - face.offset) - margin,
                       support, f, SatAxis::kFaceB};
    }

    /// The triangle, as a two-sided face, against half-edge `e`'s arc: both of the edge's
    /// faces on opposite sides of edge `k`'s direction, and the half-edge crossing the face.
    bool IsMinkowskiFace(i32 k, i32 e) const {
        const Vec4 edgeA = v[(k + 1) % 3] - v[k];
        const f32 c = Dot3(frame.TurnToMesh(Face(Edge(e).face).normal), edgeA);
        const f32 a = Dot3(frame.TurnToMesh(Face(Edge(e + 1).face).normal), edgeA);
        const Vec4 dirB =
            frame.TurnToMesh(Vertex(Edge(e + 1).origin) - Vertex(Edge(e).origin));
        return !(0.0f <= a * c) && !(0.0f <= Dot3(dirB, -n) * c);
    }

    /// The cached pair's axis: turned by the triangle's centroid alone; a degenerate one reads
    /// -FLT_MAX, which no stored separation is within a slop of.
    SatAxis TestEdgePair(i32 k, i32 e) const {
        const Vec4 tail = Vertex(Edge(e).origin);
        const Vec4 cross = Cross3(v[(k + 1) % 3] - v[k],
                                  frame.TurnToMesh(Vertex(Edge(e + 1).origin) - tail));
        const f32 lengthSquared = LengthSquared3(cross);
        if (!(lengthSquared > constants::kZeroSafe.x)) {
            return SatAxis{-constants::kMaxFloat.x, k, e, SatAxis::kEdge};
        }
        Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
        if (Dot3(v[k] - centroid, axis) < 0.0f) {
            axis = -axis;
        }
        return SatAxis{Dot3(frame.ToMesh(tail) - v[k], axis) - margin, k, e, SatAxis::kEdge};
    }

    /// dmTPCollider::TestEdges (0x1434C7F60): B's edges outer, the triangle's inner. Returns
    /// false, with the cache written, at the first separating pair; otherwise `best` holds the
    /// widest, by a plain `<`. The axis turns by whichever centroid gives the longer arm.
    bool TestEdges(SatAxis& best, SatCache* cache) const {
        const Vec4 edgeA[3] = {v[1] - v[0], v[2] - v[1], v[0] - v[2]};
        const Vec4 down = -n;
        for (i32 e = 0; e + 1 < static_cast<i32>(b.hull.edges.size()); e += 2) {
            const Vec4 normalB1 = frame.TurnToMesh(Face(Edge(e).face).normal);
            const Vec4 normalB2 = frame.TurnToMesh(Face(Edge(e + 1).face).normal);
            const Vec4 tail = Vertex(Edge(e).origin);
            const Vec4 dirB = frame.TurnToMesh(Vertex(Edge(e + 1).origin) - tail);
            const f32 crossing = Dot3(dirB, down);
            for (i32 k = 0; k < 3; ++k) {
                const f32 c = Dot3(edgeA[k], normalB1);
                const f32 twice = Dot3(edgeA[k], normalB2) * c;
                const f32 across = c * crossing;
                if (0.0f <= (twice > across ? twice : across)) {
                    continue;
                }
                const Vec4 cross = Cross3(edgeA[k], dirB);
                const f32 lengthSquared = LengthSquared3(cross);
                if (!(lengthSquared > constants::kZeroSafe.x)) {
                    continue;
                }
                Vec4 axis = cross * (1.0f / std::sqrt(lengthSquared));
                const f32 armA = Dot3(v[k] - centroid, axis);
                const f32 armB = Dot3(frame.TurnToMesh(tail - b.centroid), axis);
                if (std::abs(armB) < std::abs(armA) ? armA < 0.0f : 0.0f < armB) {
                    axis = -axis;
                }
                const f32 separation = Dot3(frame.ToMesh(tail) - v[k], axis) - margin;
                if (0.0f < separation) {
                    if (cache != nullptr) {
                        *cache = SatCache{separation, static_cast<u8>(k), static_cast<u8>(e),
                                          SatAxis::kEdge};
                    }
                    return false;
                }
                if (best.separation < separation) {
                    best = SatAxis{separation, k, e, SatAxis::kEdge};
                }
            }
        }
        return true;
    }

    /// dmTPCollider::CollideEdges (0x1434C90E0): one point midway between the two edges.
    /// `consistent` is the cached path's check -- the pair's separation must be at least half
    /// the edges' distance -- and failing it leaves no points to send the caller to the sweep.
    /// False only for a degenerate cross product, which on the cached path means an empty
    /// manifold with no sweep behind it: a DELIBERATE defect, kept to match the engine.
    bool CollideEdges(ContactManifold& m, const SatAxis& axis, bool consistent) const {
        const i32 k = axis.indexA;
        const i32 e = axis.indexB;
        const Vec4& tailA = v[k];
        const Vec4& headA = v[(k + 1) % 3];
        const Vec4 tailB = frame.ToMesh(Vertex(Edge(e).origin));
        const Vec4 headB = frame.ToMesh(Vertex(Edge(e + 1).origin));
        const Vec4 cross = Cross3(headA - tailA, headB - tailB);
        const f32 lengthSquared = LengthSquared3(cross);
        if (lengthSquared <= constants::kZeroSafe.x) {
            return false;
        }
        Vec4 normal = cross * (1.0f / std::sqrt(lengthSquared));
        if (Dot3(tailA - centroid, normal) < 0.0f) {
            normal = -normal;
        }
        Vec4 onA;
        Vec4 onB;
        SegmentClosestPoints(tailA, headA, tailB, headB, onA, onB);
        const f32 gapSquared = LengthSquared3(onB - onA);
        const f32 gap = gapSquared > constants::kZeroSafe.x ? std::sqrt(gapSquared) : 0.0f;
        if (consistent && std::abs(axis.separation + margin) < 0.5f * gap) {
            return true;
        }
        m.count = 1;
        m.normal = normal;
        m.points[0] = ContactPoint{(onA + onB) * 0.5f, Dot3(onB - onA, normal) - margin,
                                   MakeId(k, e, 1, 1)};
        m.idHigh[0] = static_cast<u32>(t.index);
        return true;
    }

    /// dmTPCollider::CollideFaceB (0x1434C8410): the triangle's face as the reference, B's face
    /// most against it through the support vertex as the incident polygon, clipped to the
    /// triangle's bare side planes pushed out by the margin.
    ContactManifold CollideFaceTriangle(const SatAxis& axis) const {
        const i32 f = SupportFace(b, -frame.TurnToShape(n), axis.indexB);
        Vector<ClipPoint> polygon;
        const i32 first = Face(f).firstEdge;
        i32 e = first;
        do {
            const i32 origin = Edge(e).origin;
            polygon.push_back(ClipPoint{frame.ToMesh(Vertex(origin)), e & 0xFFFE,
                                        MakeId(0, origin, 0, 2)});
            e = Edge(e).next;
        } while (e != first && polygon.size() < 32);
        ContactManifold m =
            ClipPatch(polygon, TriangleSidePlanes(t, n, margin), n, offset, margin);
        // A clip crossing is made with a zeroed id; B's vertices carry the triangle's index.
        for (i32 i = 0; i < m.count; ++i) {
            const u32 id = m.points[static_cast<usize>(i)].id;
            m.idHigh[static_cast<usize>(i)] = ((id >> 16) & 0xFF) == 0 ? static_cast<u32>(t.index)
                                                                       : 0u;
        }
        return m;
    }

    /// dmTPCollider::CollideFaceA (0x1434C8A90): B's face `indexB` as the reference, the
    /// triangle as the incident polygon, all in B's frame; then back into the mesh's, the
    /// normal reversed and each id's halves swapped to name the triangle's features first --
    /// the swap clears the upper half, so none of these points carries the triangle's index.
    ContactManifold CollideFacePolytope(const SatAxis& axis) const {
        const i32 f = axis.indexB;
        const HullFace& face = Face(f);
        Vector<ClipPoint> polygon;
        for (i32 k = 0; k < 3; ++k) {
            polygon.push_back(ClipPoint{frame.ToShape(v[k]), k, MakeId(f, k, 0, 2)});
        }
        ContactManifold m =
            ClipPatch(polygon, FaceSidePlanes(b, f, margin), face.normal, face.offset, margin);
        m.normal = -frame.TurnToMesh(face.normal);
        for (i32 i = 0; i < m.count; ++i) {
            ContactPoint& point = m.points[static_cast<usize>(i)];
            point.point = frame.ToMesh(point.point);
            const u32 id = point.id;
            point.id = ((id & 0xFF) << 8) | ((id >> 8) & 0xFF) | (((id >> 16) & 0xFF) << 24) |
                       (((id >> 24) & 0xFF) << 16);
        }
        return m;
    }

    ContactManifold CollideOn(const SatAxis& axis) const {
        return axis.kind == SatAxis::kFaceA ? CollideFaceTriangle(axis)
                                            : CollideFacePolytope(axis);
    }
};

}  // namespace

// dmTPCollider::Collide (0x1434C9420). The SAT runs over the triangle's face, B's faces and
// the edge pairs -- never the adjacency planes -- with the cached axis tried first.
//
// The cache protocol: a cached axis still separating answers empty and leaves the cache
// alone; one that drifted a slop from its stored separation, or whose collide finds no
// points, goes to the full sweep; and the full sweep writes the cache on every exit. The
// cached edge pair is the exception (see CollideEdges).
ContactManifold CollideTrianglePolytope(const Triangle& a, const Polytope& b,
                                        const Transform& xfB, SatCache* cache) {
    if (b.hull.vertices.empty() || b.hull.faces.empty()) {
        return {};
    }
    // Culled against B's stored centroid, before the cache is even looked at.
    const Vec4 centroidB = QuatRotate(xfB.rotation, b.centroid) + xfB.position;
    if (Dot3(centroidB - a.v1, Cross3(a.v2 - a.v1, a.v3 - a.v2)) < 0.0f) {
        return {};
    }
    const PolytopeOnTriangle tp(a, b, xfB);
    const f32 stale = constants::kLinearSlop.x;

    if (cache != nullptr) {
        const i32 indexA = cache->indexA;
        const i32 indexB = cache->indexB;
        if (cache->type == SatAxis::kFaceA) {
            const SatAxis axis = tp.TestFace();
            if (0.0f < axis.separation) {
                return {};
            }
            if (!(std::abs(axis.separation - cache->separation) >= stale)) {
                const ContactManifold m = tp.CollideFaceTriangle(axis);
                if (m.count > 0) {
                    return m;
                }
            }
        } else if (cache->type == SatAxis::kFaceB &&
                   indexB < static_cast<i32>(b.hull.faces.size())) {
            const SatAxis axis = tp.TestFace(indexB);
            if (0.0f < axis.separation) {
                return {};
            }
            if (!(std::abs(axis.separation - cache->separation) >= stale)) {
                const ContactManifold m = tp.CollideFacePolytope(axis);
                if (m.count > 0) {
                    return m;
                }
            }
        } else if (cache->type == SatAxis::kEdge && indexA < 3 &&
                   indexB + 1 < static_cast<i32>(b.hull.edges.size()) &&
                   tp.IsMinkowskiFace(indexA, indexB)) {
            const SatAxis axis = tp.TestEdgePair(indexA, indexB);
            if (0.0f < axis.separation) {
                return {};
            }
            if (std::abs(axis.separation - cache->separation) < stale) {
                ContactManifold m;
                if (!tp.CollideEdges(m, axis, true)) {
                    return {};  // the DELIBERATE defect: empty, no full sweep behind it
                }
                if (m.count > 0) {
                    return m;
                }
            }
        }
    }

    // -- the full sweep. Every exit from here on writes the cache ------------------------------
    const auto write = [cache](const SatAxis& axis) {
        if (cache != nullptr) {
            *cache = SatCache{axis.separation, static_cast<u8>(axis.indexA),
                              static_cast<u8>(axis.indexB), static_cast<u8>(axis.kind)};
        }
    };
    // Faces take the lead only by half a slop; an edge must beat the winning face by a slop.
    const f32 halfSlop = 0.5f * constants::kLinearSlop.x;
    SatAxis best;
    const SatAxis face = tp.TestFace();
    if (0.0f < face.separation) {
        write(face);
        return {};
    }
    if (best.separation + halfSlop < face.separation) {
        best = face;
    }
    for (i32 f = 0; f < static_cast<i32>(b.hull.faces.size()); ++f) {
        const SatAxis axis = tp.TestFace(f);
        if (0.0f < axis.separation) {
            write(axis);
            return {};
        }
        if (best.separation + halfSlop < axis.separation) {
            best = axis;
        }
    }
    SatAxis edge;
    if (!tp.TestEdges(edge, cache)) {
        return {};
    }
    if (edge.kind == SatAxis::kEdge &&
        best.separation + constants::kLinearSlop.x < edge.separation) {
        ContactManifold m;
        tp.CollideEdges(m, edge, false);
        write(edge);
        return m;
    }
    write(best);
    return best.kind == SatAxis::kNone ? ContactManifold{} : tp.CollideOn(best);
}

}  // namespace snowball
