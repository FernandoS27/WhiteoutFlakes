#include "snowball/shape.h"

#include <algorithm>
#include <cmath>

namespace snowball {
namespace {

/// SSE's minps and maxps: the second operand wins a tie and a NaN, which sets a zero bound's
/// sign.
Vec4 MinPs(const Vec4& a, const Vec4& b) {
    return {a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z, 0.0f};
}

Vec4 MaxPs(const Vec4& a, const Vec4& b) {
    return {a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z, 0.0f};
}

Vec4 ToWorld(const Transform& xf, const Vec4& p) {
    return RotationMatrix(xf.rotation).Transform(p) + xf.position;
}

}  // namespace

ShapeType TypeOf(const Shape& shape) {
    return Visit(
        [](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere>) {
                return ShapeType::Sphere;
            } else if constexpr (std::is_same_v<T, Capsule>) {
                return ShapeType::Capsule;
            } else if constexpr (std::is_same_v<T, Triangle>) {
                return ShapeType::Triangle;
            } else if constexpr (std::is_same_v<T, TreeMesh>) {
                return ShapeType::TreeMesh;
            } else if constexpr (std::is_same_v<T, HeightField>) {
                return ShapeType::HeightField;
            } else {
                return ShapeType::Polytope;
            }
        },
        shape);
}

f32 Margin(const Shape& shape) {
    return Visit(
        [](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Polytope>) {
                return s.margin;
            } else if constexpr (std::is_same_v<T, TreeMesh> ||
                                 std::is_same_v<T, HeightField>) {
                // The margin is a property of the code path, not the mesh: each queried
                // triangle carries its own 0.01 skin at collide time, and the mesh object's
                // radius stays at its zero-fill.
                return 0.0f;
            } else {
                return s.radius;
            }
        },
        shape);
}

Vec4 ShapeCentroid(const Shape& shape) {
    return Visit(
        [](const auto& s) -> Vec4 {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere>) {
                return s.centre;
            } else if constexpr (std::is_same_v<T, Capsule>) {
                return (s.p1 + s.p2) * 0.5f;
            } else if constexpr (std::is_same_v<T, Polytope>) {
                return s.centroid;
            } else if constexpr (std::is_same_v<T, Triangle>) {
                return Centroid(s);
            } else {
                return Vec4{};
            }
        },
        shape);
}

f32 Volume(const Shape& shape) {
    return Visit(
        [](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere> || std::is_same_v<T, Capsule> ||
                          std::is_same_v<T, Polytope>) {
                return Volume(s);
            } else {
                return 0.0f;
            }
        },
        shape);
}

Shape TransformShape(const Shape& shape, const Transform& xf) {
    const Mtx rotation = RotationMatrix(xf.rotation);
    return Visit(
        [&](const auto& s) -> Shape {
            using T = std::decay_t<decltype(s)>;
            T out = s;
            if constexpr (std::is_same_v<T, TreeMesh> || std::is_same_v<T, HeightField>) {
                // Unreachable: a mesh contact runs in the mesh's own frame and applies the
                // transform to the *results* (mesh_contact.cpp), so nothing ever asks for a
                // world-space copy of the triangles.
                return out;
            } else if constexpr (std::is_same_v<T, Sphere>) {
                out.centre = ToWorld(xf, s.centre);
            } else if constexpr (std::is_same_v<T, Capsule>) {
                out.p1 = ToWorld(xf, s.p1);
                out.p2 = ToWorld(xf, s.p2);
            } else if constexpr (std::is_same_v<T, Triangle>) {
                out.v1 = ToWorld(xf, s.v1);
                out.v2 = ToWorld(xf, s.v2);
                out.v3 = ToWorld(xf, s.v3);
                // The far vertices move with the corners, and an open edge's is corner (k+2)%3
                // whatever the host left there, as TreeMesh::GetTriangleFull writes it.
                const Vec4 corner[3] = {out.v1, out.v2, out.v3};
                for (usize k = 0; k < 3; ++k) {
                    out.adjacent[k] = s.adjacentId[k] < 0 ? corner[(k + 2) % 3]
                                                          : ToWorld(xf, s.adjacent[k]);
                }
            } else {
                for (Vec4& v : out.hull.vertices) {
                    v = ToWorld(xf, v);
                }
                for (HullFace& face : out.hull.faces) {
                    face.normal = rotation.Transform(face.normal);
                    // The plane offset has to be re-derived rather than rotated: it is a
                    // distance from the origin, and the origin moved.
                    face.offset = Dot3(face.normal,
                                       out.hull.vertices[static_cast<usize>(
                                           out.hull.edges[static_cast<usize>(face.firstEdge)]
                                               .origin)]);
                }
                out.centroid = ToWorld(xf, s.centroid);
            }
            return out;
        },
        shape);
}

Aabb ComputeAabb(const Shape& shape, const Transform& xf) {
    // dmFixture::GetAABB (WoW 0x14349C500, D4 0x141A32360): the core geometry through the
    // body's matrix, then the margin -- a sphere's radius and a polytope's 0.01 skin on the same
    // footing, so a half-0.5 box bounds one skin wider than a radius-0.5 sphere. A polytope
    // rotates its vertices and adds the skin and then the translation after the min/max. A
    // triangle, Snowball's own fixture, is bounded as the capsule is.
    const Mtx r = SolverRotation(xf.rotation);
    const Vec4& p = xf.position;
    return Visit(
        [&](const auto& s) -> Aabb {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere>) {
                const Vec4 c = PlacePoint(r, p, s.centre);
                const Vec4 skin = Vec4::Splat(s.radius);
                return Aabb{c - skin, c + skin};
            } else if constexpr (std::is_same_v<T, Capsule>) {
                const Vec4 a = PlacePoint(r, p, s.p1);
                const Vec4 b = PlacePoint(r, p, s.p2);
                const Vec4 skin = Vec4::Splat(s.radius);
                return Aabb{MinPs(a, b) - skin, MaxPs(a, b) + skin};
            } else if constexpr (std::is_same_v<T, Triangle>) {
                const Vec4 a = PlacePoint(r, p, s.v1);
                const Vec4 b = PlacePoint(r, p, s.v2);
                const Vec4 c = PlacePoint(r, p, s.v3);
                const Vec4 skin = Vec4::Splat(s.radius);
                return Aabb{MinPs(MinPs(a, b), c) - skin, MaxPs(MaxPs(a, b), c) + skin};
            } else if constexpr (std::is_same_v<T, TreeMesh>) {
                return s.GetAabb(xf);
            } else if constexpr (std::is_same_v<T, HeightField>) {
                return HeightFieldAabb(s, xf);
            } else {
                Vec4 lower = Vec4::Splat(constants::kMaxFloat.x);
                Vec4 upper = Vec4::Splat(-constants::kMaxFloat.x);
                for (const Vec4& v : s.hull.vertices) {
                    const Vec4 q = r.Transform(v);
                    lower = MinPs(lower, q);
                    upper = MaxPs(upper, q);
                }
                const Vec4 skin = Vec4::Splat(s.margin);
                return Aabb{(lower - skin) + p, (p + upper) + skin};
            }
        },
        shape);
}

Aabb SweptAabb(const Shape& shape, const Transform& start, const Transform& end) {
    // dmFixture::Synchronize (WoW 0x14349C7C0, D4 0x141A32610): both poses' points placed as
    // ComputeAabb places them -- a polytope's translation included, before one min/max over
    // both -- then the margin. A mesh bounds each pose as ComputeAabb does. The engine leaves a
    // height field's box where it was, stale once its body has moved; Snowball bounds both poses
    // (DOMINO_SPEC 1.9).
    const Mtx r0 = SolverRotation(start.rotation);
    const Mtx r1 = SolverRotation(end.rotation);
    const Vec4& p0 = start.position;
    const Vec4& p1 = end.position;
    return Visit(
        [&](const auto& s) -> Aabb {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere>) {
                const Vec4 a = PlacePoint(r0, p0, s.centre);
                const Vec4 b = PlacePoint(r1, p1, s.centre);
                const Vec4 skin = Vec4::Splat(s.radius);
                return Aabb{MinPs(a, b) - skin, MaxPs(a, b) + skin};
            } else if constexpr (std::is_same_v<T, Capsule>) {
                const Vec4 a0 = PlacePoint(r0, p0, s.p1);
                const Vec4 b0 = PlacePoint(r0, p0, s.p2);
                const Vec4 a1 = PlacePoint(r1, p1, s.p1);
                const Vec4 b1 = PlacePoint(r1, p1, s.p2);
                const Vec4 skin = Vec4::Splat(s.radius);
                return Aabb{MinPs(MinPs(a0, b0), MinPs(a1, b1)) - skin,
                            MaxPs(MaxPs(a0, b0), MaxPs(a1, b1)) + skin};
            } else if constexpr (std::is_same_v<T, Triangle>) {
                const Vec4 a0 = PlacePoint(r0, p0, s.v1);
                const Vec4 b0 = PlacePoint(r0, p0, s.v2);
                const Vec4 c0 = PlacePoint(r0, p0, s.v3);
                const Vec4 a1 = PlacePoint(r1, p1, s.v1);
                const Vec4 b1 = PlacePoint(r1, p1, s.v2);
                const Vec4 c1 = PlacePoint(r1, p1, s.v3);
                const Vec4 skin = Vec4::Splat(s.radius);
                return Aabb{MinPs(MinPs(MinPs(a0, b0), c0), MinPs(MinPs(a1, b1), c1)) - skin,
                            MaxPs(MaxPs(MaxPs(a0, b0), c0), MaxPs(MaxPs(a1, b1), c1)) + skin};
            } else if constexpr (std::is_same_v<T, Polytope>) {
                Vec4 lower = Vec4::Splat(constants::kMaxFloat.x);
                Vec4 upper = Vec4::Splat(-constants::kMaxFloat.x);
                for (const Vec4& v : s.hull.vertices) {
                    const Vec4 a = PlacePoint(r0, p0, v);
                    lower = MinPs(lower, a);
                    upper = MaxPs(upper, a);
                    const Vec4 b = PlacePoint(r1, p1, v);
                    lower = MinPs(lower, b);
                    upper = MaxPs(upper, b);
                }
                const Vec4 skin = Vec4::Splat(s.margin);
                return Aabb{lower - skin, skin + upper};
            } else {
                const Aabb from = ComputeAabb(shape, start);
                const Aabb to = ComputeAabb(shape, end);
                return Aabb{MinPs(from.lower, to.lower), MaxPs(from.upper, to.upper)};
            }
        },
        shape);
}

void ShapeExtents(const Shape& shape, f32& minExtent, f32& maxExtent) {
    Visit(
        [&](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere>) {
                // The max is the *centre's* distance from the body origin, not centre plus
                // radius: rotation sweeps the sphere's centre and the sphere itself is
                // rotation-invariant, so a centred sphere spinning in place is never fast.
                minExtent = s.radius;
                maxExtent = std::sqrt(LengthSquared3(s.centre));
            } else if constexpr (std::is_same_v<T, Capsule>) {
                minExtent = s.radius;
                maxExtent = std::max(std::sqrt(LengthSquared3(s.p1)),
                                     std::sqrt(LengthSquared3(s.p2)));
            } else if constexpr (std::is_same_v<T, Polytope>) {
                // The nearest face plane from the centroid, and the farthest vertex from the
                // body origin. A degenerate hull reports {FLT_MAX, 0}, which reads as "never
                // fast".
                minExtent = constants::kMaxFloat.x;
                for (const HullFace& face : s.hull.faces) {
                    minExtent =
                        std::min(minExtent, face.offset - Dot3(face.normal, s.centroid));
                }
                f32 far = 0.0f;
                for (const Vec4& v : s.hull.vertices) {
                    far = std::max(far, LengthSquared3(v));
                }
                maxExtent = std::sqrt(far);
            } else {
                // Triangles and meshes are never dynamic fixtures; their extents stay at the
                // zero-fill, which also reads as "never fast".
                minExtent = 0.0f;
                maxExtent = 0.0f;
            }
        },
        shape);
}

MassProperties ComputeMass(const Shape& shape, f32 density) {
    return Visit(
        [density](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere> || std::is_same_v<T, Polytope> ||
                          std::is_same_v<T, Capsule>) {
                return ComputeMass(s, density);
            } else {
                // Triangles and meshes are static geometry: a triangle has no volume to
                // weigh, and a fixture built on either is static by construction.
                return MassProperties{};
            }
        },
        shape);
}

MassProperties ComputeMass(const Shape& shape, f32 density, const Vec4& about) {
    return Visit(
        [density, &about](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere> || std::is_same_v<T, Polytope> ||
                          std::is_same_v<T, Capsule>) {
                return ComputeMass(s, density, about);
            } else {
                return MassProperties{};
            }
        },
        shape);
}

f32 MassVolume(const Shape& shape) {
    return Visit(
        [](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere>) {
                const f32 r = s.radius;
                return (r * r) * (r * 4.1887903f);
            } else if constexpr (std::is_same_v<T, Capsule>) {
                const f32 r = s.radius;
                const f32 length = std::sqrt(LengthSquared3(s.p2 - s.p1));
                return (r * r) * (r * 4.1887903f) + (r * length) * (r * 3.1415927f);
            } else if constexpr (std::is_same_v<T, Polytope>) {
                return s.volume;
            } else {
                return 0.0f;
            }
        },
        shape);
}

}  // namespace snowball
