#include "snowball/polytope.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace snowball {
namespace {

/// Every face fanned from its first half-edge's origin, relative to vertex 0 -- the walk both
/// dmPolytopeData::ComputeMassProperties (WoW 0x1434927E0) and dmPolytope::ComputeMass
/// (0x1434BEA80) make, so their sums run in this order.
template <typename Fn>
void ForEachFanTriangle(const Hull& hull, Fn&& fn) {
    if (hull.vertices.empty()) {
        return;
    }
    const Vec4 ref = hull.vertices[0];
    const auto origin = [&](i32 e) {
        return hull.vertices[static_cast<usize>(hull.edges[static_cast<usize>(e)].origin)] - ref;
    };
    const auto next = [&](i32 e) { return hull.edges[static_cast<usize>(e)].next; };
    for (const HullFace& face : hull.faces) {
        const i32 e0 = face.firstEdge;
        const i32 e1 = next(e0);
        const Vec4 p0 = origin(e0);
        Vec4 p1 = origin(e1);
        usize guard = hull.edges.size();
        for (i32 e = next(e1); e != e0 && guard-- > 0; e = next(e)) {
            const Vec4 p2 = origin(e);
            fn(p0, p1, p2);
            p1 = p2;
        }
    }
}

constexpr f32 kSixth = 0.16666667f;          // 0x3E2AAAAB
constexpr f32 kTwentyFourth = 0.041666668f;  // 0x3D2AAAAB
constexpr f32 kSixtieth = 0.016666668f;      // 0x3C888889
constexpr f32 kOneTwentieth = 0.0083333338f; // 0x3C088889

Vec4 Yzx(const Vec4& v) { return {v.y, v.z, v.x, 0.0f}; }

/// dmPolytopeData::ComputeMassProperties: the volume from the fans' x terms, the centroid from
/// their first moments, both about vertex 0.
void ComputeMassData(Polytope& p) {
    f32 volume6 = 0.0f;
    Vec4 moment{};
    ForEachFanTriangle(p.hull, [&](const Vec4& p0, const Vec4& p1, const Vec4& p2) {
        const Vec4 d = Cross3(p1 - p0, p2 - p0);
        const Vec4 s01 = p1 + p0;
        const Vec4 f1 = s01 + p2;
        volume6 = volume6 + d.x * f1.x;
        moment = moment + ((s01 * p1 + p0 * p0) + p2 * f1) * d;
    });
    p.volume = kSixth * volume6;
    const Vec4 ref = p.hull.vertices.empty() ? Vec4{} : p.hull.vertices[0];
    p.centroid = 0.0f < p.volume
                     ? Vec4{(0.25f * moment.x) * kSixth / p.volume,
                            (0.25f * moment.y) * kSixth / p.volume,
                            (0.25f * moment.z) * kSixth / p.volume, 0.0f} +
                           ref
                     : ref;
}

Polytope Finished(Hull hull, f32 scale) {
    Polytope p;
    p.hull = std::move(hull);
    ScaleHull(p.hull, scale);
    p.margin = kPolytopeMargin;
    ComputeMassData(p);
    return p;
}

}  // namespace

Polytope MakePolytope(std::span<const Vec4> points, f32 scale) {
    return Finished(BuildHull(points), scale);
}

Polytope MakePolytope(std::span<const Vec4> points, i32 maxVertices, bool simplify, f32 scale) {
    return Finished(BuildHull(points, maxVertices, simplify), scale);
}

void ScalePolytope(Polytope& p, f32 scale) {
    Hull& hull = p.hull;
    for (Vec4& v : hull.vertices) {
        v = Vec4{v.x * scale, v.y * scale, v.z * scale, 0.0f};
    }
    if (hull.vertices.empty()) {
        return;
    }
    const Vec4 ref = hull.vertices[0];
    const auto origin = [&](i32 e) {
        return hull.vertices[static_cast<usize>(hull.edges[static_cast<usize>(e)].origin)] - ref;
    };
    for (HullFace& face : hull.faces) {
        Vec4 normal{};
        Vec4 sum{};
        i32 count = 0;
        i32 e = face.firstEdge;
        usize guard = hull.edges.size();
        do {
            const i32 next = hull.edges[static_cast<usize>(e)].next;
            const Vec4 a = origin(e);
            sum = sum + a;
            normal = normal + Cross3(a, origin(next));
            ++count;
            e = next;
        } while (e != face.firstEdge && guard-- > 0);
        const f32 len2 = LengthSquared3(normal);
        if (len2 > 1.1754944e-35f && count > 0) {
            face.normal = normal * (1.0f / std::sqrt(len2));
            face.offset = Dot3(sum * (1.0f / static_cast<f32>(count)) + ref, face.normal);
        }
    }
    ComputeMassData(p);
}

Polytope MakeBox(const Vec4& halfExtents, const Transform& xf, f32 scale) {
    // The minimum first, so a NaN extent clamps to it as the builder's maxps does (a NaN
    // hands back its second operand, the minimum).
    const Vec4 h{std::max(kMinBoxHalfExtent, halfExtents.x),
                 std::max(kMinBoxHalfExtent, halfExtents.y),
                 std::max(kMinBoxHalfExtent, halfExtents.z)};
    // The engine's corner order -- the bottom ring then the top, each counter-clockwise from
    // (-x, -z) seen from above -- which fixes the hull's vertex numbering.
    const Vec4 signs[8] = {{-1, -1, -1, 0}, {1, -1, -1, 0}, {1, -1, 1, 0}, {-1, -1, 1, 0},
                           {-1, 1, -1, 0},  {1, 1, -1, 0},  {1, 1, 1, 0},  {-1, 1, 1, 0}};
    std::array<Vec4, 8> corners{};
    for (usize i = 0; i < 8; ++i) {
        const Vec4 p{h.x * signs[i].x, h.y * signs[i].y, h.z * signs[i].z, 0.0f};
        corners[i] = QuatRotate(xf.rotation, p) + xf.position;
    }
    return MakePolytope(corners, scale);
}

f32 Volume(const Polytope& p) { return p.volume; }

MassProperties ComputeMass(const Polytope& p, f32 density, const Vec4& about) {
    // dmPolytope::ComputeMass (WoW 0x1434BEA80): the fan integrals about vertex 0, moved to
    // the centroid and from there to `about`, each move in dmSphere::ComputeMass's order.
    Vec4 volume6{};
    Vec4 moment{};
    Vec4 products{};
    Vec4 squares{};
    ForEachFanTriangle(p.hull, [&](const Vec4& p0, const Vec4& p1, const Vec4& p2) {
        const Vec4 p0sq = p0 * p0;
        const Vec4 s01 = p1 + p0;
        const Vec4 f1 = p2 + s01;
        const Vec4 t1 = s01 * p1 + p0sq;
        const Vec4 d = Cross3(p1 - p0, p2 - p0);
        const Vec4 f2 = p2 * f1 + t1;
        volume6 = volume6 + Vec4::Splat(f1.x * d.x);
        moment = moment + f2 * d;
        squares = squares + ((t1 * p1 + p0sq * p0) + p2 * f2) * d;
        const Vec4 g0 = (f1 + p0) * p0 + f2;
        const Vec4 g1 = (f1 + p1) * p1 + f2;
        const Vec4 g2 = (p2 + f1) * p2 + f2;
        products = products + ((g1 * Yzx(p1) + g0 * Yzx(p0)) + g2 * Yzx(p2)) * d;
    });

    MassProperties out;
    const Vec4 sq = squares * kSixtieth;
    const Vec4 pr = products * kOneTwentieth;
    const f32 volume = kSixth * volume6.x;
    const f32 mass = volume * density;
    out.mass = mass;
    Vec4 cc{};  // the centroid, still about vertex 0
    if (0.0f < volume) {
        const Vec4 scaled = moment * kTwentyFourth;
        cc = {scaled.x / volume, scaled.y / volume, scaled.z / volume, 0.0f};
    }
    out.centre = cc + (p.hull.vertices.empty() ? Vec4{} : p.hull.vertices[0]);

    // Unit-density rows about vertex 0, then the move to the centroid (subtracting the
    // centroid's own term).
    const Vec4 row0 = Vec4{sq.z + sq.y, -pr.x, -pr.z, 0.0f} * density;
    const Vec4 row1 = Vec4{-pr.x, sq.z + sq.x, -pr.y, 0.0f} * density;
    const Vec4 row2 = Vec4{-pr.z, -pr.y, sq.y + sq.x, 0.0f} * density;
    const f32 negM = -mass;
    const f32 cxm = cc.x * negM;
    Mtx& I = out.inertia;
    I.c[0] = {((cc.z * cc.z + cc.y * cc.y) * negM) + row0.x, row0.y - cc.y * cxm,
              row0.z - cc.z * cxm, 0.0f};
    const f32 i12 = row1.z - (cc.y * negM) * cc.z;
    I.c[1] = {I.c[0].y, ((cc.x * cc.x + cc.z * cc.z) * negM) + row1.y, i12, 0.0f};
    I.c[2] = {I.c[0].z, i12, ((cc.x * cc.x + cc.y * cc.y) * negM) + row2.z, 0.0f};
    ShiftInertia(I, out.centre - about, mass);
    return out;
}

}  // namespace snowball
