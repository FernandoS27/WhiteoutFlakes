//===----------------------------------------------------------------------===//
// distance.cpp -- GJK, transcribed from WoW 12.1's dmDistance (0x1434C1BE0) and its simplex
// solvers dmSimplex__Solve2/3/4 (0x1434BFCD0, 0x1434BFEA0, 0x1434C0580).
//
// Box2D's distance algorithm in 3D: each solver reduces the simplex to the Voronoi region of
// the origin and hands back the next search direction, and the loop ends on a repeated
// support pair, on no progress (the previous simplex is restored), on a full tetrahedron, or
// after 20 supports. The engine's arithmetic order is kept lane for lane; its cross products
// all agree with Cross3 bit for bit, or are its exact negation.
//===----------------------------------------------------------------------===//
#include "snowball/distance.h"
#include "snowball/shape_cast.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace snowball {
namespace {

constexpr i32 kMaxIterations = 20;
constexpr f32 kEpsilon = 1.1920929e-07f;
constexpr f32 kTiny = 1.1754943508222875e-35f;   // 0x057A0000
constexpr i32 kFrameCapacity = 96;              // the engine's stack arrays

// dmDistance's own quaternion-to-matrix: its diagonal is (1 - 2y^2) - 2z^2, where
// RotationMatrix rounds 1 - 2(y^2 + z^2).
Mtx DistanceRotation(const Vec4& q) {
    const Vec4 q2 = q + q;
    const f32 xx = q2.x * q.x;
    const f32 yy = q2.y * q.y;
    const f32 zz = q2.z * q.z;
    Mtx m;
    m.c[0] = {(1.0f - yy) - zz, q2.z * q.w + q2.y * q.x, q2.z * q.x - q2.y * q.w, 0.0f};
    m.c[1] = {q2.y * q.x - q2.z * q.w, (1.0f - xx) - zz, q2.x * q.w + q2.z * q.y, 0.0f};
    m.c[2] = {q2.y * q.w + q2.z * q.x, q2.z * q.y - q2.x * q.w, (1.0f - xx) - yy, 0.0f};
    return m;
}

/// A proxy's vertices where the engine does its arithmetic: world space, less the world
/// position of B's first vertex, so the solve runs near the origin however far out the pair
/// is. The engine transforms both sets up front into 96-entry stack arrays; a larger hull is
/// transformed on demand here -- the same arithmetic, so the same bits.
class Frame {
public:
    Frame(const SupportProxy& proxy, const Transform& xf)
        : proxy_(proxy), rotation_(DistanceRotation(xf.rotation)), position_(xf.position) {}

    Vec4 World(i32 i) const {
        const Vec4& v = proxy_.Vertex(i);
        return ((rotation_.c[0] * v.x + position_) + rotation_.c[1] * v.y) + rotation_.c[2] * v.z;
    }

    void Shift(const Vec4& origin) {
        origin_ = origin;
        cached_ = std::min(proxy_.Count(), kFrameCapacity);
        for (i32 i = 0; i < cached_; ++i) {
            const Vec4 v = World(i) - origin_;
            f32* slot = vertices_[i];
            slot[0] = v.x;
            slot[1] = v.y;
            slot[2] = v.z;
            slot[3] = v.w;
        }
    }

    Vec4 operator[](i32 i) const {
        if (i < cached_) {
            const f32* slot = vertices_[i];
            return Vec4{slot[0], slot[1], slot[2], slot[3]};
        }
        return World(i) - origin_;
    }

    /// The furthest vertex along `d`, measured from vertex 0; ties keep the lower index.
    i32 Support(const Vec4& d) const {
        const Vec4 base = (*this)[0];
        i32 best = 0;
        f32 bestValue = 0.0f;
        for (i32 i = 1; i < proxy_.Count(); ++i) {
            const f32 value = Dot3((*this)[i] - base, d);
            if (bestValue < value) {
                bestValue = value;
                best = i;
            }
        }
        return best;
    }

private:
    const SupportProxy& proxy_;
    Mtx rotation_;
    Vec4 position_;
    Vec4 origin_{};
    i32 cached_{0};
    f32 vertices_[kFrameCapacity][4];  // uninitialised on purpose: only `cached_` are read
};

struct SimplexVertex {
    Vec4 w{};  ///< wB - wA
    Vec4 wA{};
    Vec4 wB{};
    f32 a{0.0f};
    i32 indexA{0};
    i32 indexB{0};
};

struct Simplex {
    SimplexVertex v[4]{};
    i32 count{0};
};

/// Toward the origin, square to the edge: cross(cross(p + q, e), e) for the edge p -> q.
Vec4 EdgeDirection(const Vec4& sum, const Vec4& e) { return Cross3(Cross3(sum, e), e); }

/// The face normal on the origin's side. The engine flips on `0 < -side`, so a side of
/// exactly zero takes -n.
Vec4 FaceDirection(const Vec4& n, f32 side) { return 0.0f < -side ? n : -n; }

bool Solve2(Simplex& s, Vec4& d) {
    const Vec4 w1 = s.v[0].w;
    const Vec4 w2 = s.v[1].w;
    const Vec4 e12 = w2 - w1;
    const f32 d12_2 = -Dot3(e12, w1);
    if (d12_2 <= 0.0f) {
        s.v[0].a = 1.0f;
        s.count = 1;
        d = -w1;
        return true;
    }
    const f32 d12_1 = Dot3(e12, w2);
    if (d12_1 <= 0.0f) {
        s.v[1].a = 1.0f;
        s.v[0] = s.v[1];
        s.count = 1;
        d = -w2;
        return true;
    }
    const f32 sum = d12_1 + d12_2;
    if (sum <= 0.0f) {
        return false;
    }
    const f32 inv = kTiny < std::fabs(sum) ? 1.0f / sum : 0.0f;
    s.v[0].a = inv * d12_1;
    s.v[1].a = inv * d12_2;
    s.count = 2;
    d = EdgeDirection(w2 + w1, e12);
    return true;
}

bool Solve3(Simplex& s, Vec4& d) {
    const Vec4 w1 = s.v[0].w;
    const Vec4 w2 = s.v[1].w;
    const Vec4 w3 = s.v[2].w;
    const Vec4 e12 = w2 - w1;
    const f32 d12_1 = Dot3(e12, w2);
    const f32 d12_2 = -Dot3(e12, w1);
    const Vec4 e13 = w3 - w1;
    const f32 d13_1 = Dot3(e13, w3);
    const f32 d13_2 = -Dot3(e13, w1);
    const Vec4 e23 = w3 - w2;
    const f32 d23_1 = Dot3(e23, w3);
    const f32 d23_2 = -Dot3(e23, w2);
    const Vec4 n123 = Cross3(e12, e13);
    const f32 d123_1 = Dot3(Cross3(w2, w3), n123);
    const f32 d123_2 = Dot3(Cross3(w3, w1), n123);
    const f32 d123_3 = Dot3(Cross3(w1, w2), n123);

    if (d12_2 <= 0.0f && d13_2 <= 0.0f) {
        s.v[0].a = 1.0f;
        s.count = 1;
        d = -w1;
        return true;
    }
    if (d12_1 <= 0.0f && d23_2 <= 0.0f) {
        s.v[1].a = 1.0f;
        s.v[0] = s.v[1];
        s.count = 1;
        d = -w2;
        return true;
    }
    if (d13_1 <= 0.0f && d23_1 <= 0.0f) {
        s.v[2].a = 1.0f;
        s.v[0] = s.v[2];
        s.count = 1;
        d = -w3;
        return true;
    }
    if (0.0f < d12_1 && 0.0f < d12_2 && d123_3 <= 0.0f) {
        const f32 inv = 1.0f / (d12_2 + d12_1);
        s.v[0].a = inv * d12_1;
        s.v[1].a = inv * d12_2;
        s.count = 2;
        d = EdgeDirection(w2 + w1, e12);
        return true;
    }
    if (0.0f < d13_1 && 0.0f < d13_2 && d123_2 <= 0.0f) {
        const f32 inv = 1.0f / (d13_2 + d13_1);
        s.v[0].a = inv * d13_1;
        s.v[2].a = inv * d13_2;
        s.v[1] = s.v[2];
        s.count = 2;
        d = EdgeDirection(w3 + w1, e13);
        return true;
    }
    if (0.0f < d23_1 && 0.0f < d23_2 && d123_1 <= 0.0f) {
        const f32 inv = 1.0f / (d23_2 + d23_1);
        s.v[1].a = inv * d23_1;
        s.v[2].a = inv * d23_2;
        s.v[0] = s.v[2];
        s.count = 2;
        d = EdgeDirection(w3 + w2, e23);
        return true;
    }
    const f32 sum = (d123_2 + d123_1) + d123_3;
    if (sum <= 0.0f) {
        return false;  // a degenerate triangle: the caller restores the previous simplex
    }
    const f32 inv = 1.0f / sum;
    s.v[0].a = inv * d123_1;
    s.v[1].a = inv * d123_2;
    s.v[2].a = inv * d123_3;
    s.count = 3;
    d = FaceDirection(n123, Dot3((w2 + w1) + w3, n123));
    return true;
}

bool Solve4(Simplex& s, Vec4& d) {
    // Wind the tetrahedron one way first, so each face's barycentric signs mean one thing.
    if (Dot3(Cross3(s.v[1].w - s.v[0].w, s.v[2].w - s.v[0].w), s.v[0].w - s.v[3].w) < 0.0f) {
        std::swap(s.v[1], s.v[2]);
    }
    const Vec4 w1 = s.v[0].w;
    const Vec4 w2 = s.v[1].w;
    const Vec4 w3 = s.v[2].w;
    const Vec4 w4 = s.v[3].w;

    const Vec4 e12 = w2 - w1;
    const f32 d12_1 = Dot3(e12, w2);
    const f32 d12_2 = -Dot3(e12, w1);
    const Vec4 e13 = w3 - w1;
    const f32 d13_1 = Dot3(e13, w3);
    const f32 d13_2 = -Dot3(e13, w1);
    const Vec4 e14 = w4 - w1;
    const f32 d14_1 = Dot3(e14, w4);
    const f32 d14_2 = -Dot3(e14, w1);
    const Vec4 e23 = w3 - w2;
    const f32 d23_1 = Dot3(e23, w3);
    const f32 d23_2 = -Dot3(e23, w2);
    const Vec4 e24 = w4 - w2;
    const f32 d24_1 = Dot3(e24, w4);
    const f32 d24_2 = -Dot3(e24, w2);
    const Vec4 e34 = w4 - w3;
    const f32 d34_1 = Dot3(e34, w4);
    const f32 d34_2 = -Dot3(e34, w3);

    // Per face, the barycentric weight of each of its vertices (named for the vertex), and
    // the signed volume to the origin opposite the vertex the face leaves out.
    const Vec4 n234 = Cross3(e24, e23);
    const f32 f234_2 = Dot3(Cross3(w4, w3), n234);
    const f32 f234_3 = Dot3(Cross3(w2, w4), n234);
    const f32 f234_4 = Dot3(Cross3(w3, w2), n234);
    const Vec4 n134 = Cross3(e13, e14);
    const f32 f134_1 = Dot3(Cross3(w3, w4), n134);
    const f32 f134_3 = Dot3(Cross3(w4, w1), n134);
    const f32 f134_4 = Dot3(Cross3(w1, w3), n134);
    const Vec4 n124 = Cross3(e14, e12);
    const f32 f124_1 = Dot3(Cross3(w4, w2), n124);
    const f32 f124_2 = Dot3(Cross3(w1, w4), n124);
    const f32 f124_4 = Dot3(Cross3(w2, w1), n124);
    const Vec4 n123 = Cross3(e12, e13);
    const f32 f123_1 = Dot3(Cross3(w2, w3), n123);
    const f32 f123_2 = Dot3(Cross3(w3, w1), n123);
    const f32 f123_3 = Dot3(Cross3(w1, w2), n123);
    const f32 v1 = Dot3((w3 + w2) + w4, n234);
    const f32 v2 = Dot3((w3 + w1) + w4, n134);
    const f32 v3 = Dot3((w4 + w1) + w2, n124);
    const f32 v4 = Dot3((w2 + w1) + w3, n123);

    const auto vertex = [&](i32 k, const Vec4& w) {
        s.v[k].a = 1.0f;
        s.v[0] = s.v[k];
        s.count = 1;
        d = -w;
        return true;
    };
    if (d12_2 <= 0.0f && d13_2 <= 0.0f && d14_2 <= 0.0f) {
        return vertex(0, w1);
    }
    if (d12_1 <= 0.0f && d23_2 <= 0.0f && d24_2 <= 0.0f) {
        return vertex(1, w2);
    }
    if (d13_1 <= 0.0f && d23_1 <= 0.0f && d34_2 <= 0.0f) {
        return vertex(2, w3);
    }
    if (d14_1 <= 0.0f && d24_1 <= 0.0f && d34_1 <= 0.0f) {
        return vertex(3, w4);
    }

    // Edges keep the lower-numbered vertex first, except that 2-3 and 2-4 lead with the
    // higher one, as the engine's copies do.
    if (0.0f < d12_1 && 0.0f < d12_2 && f123_3 <= 0.0f && f124_4 <= 0.0f) {
        const f32 inv = 1.0f / (d12_2 + d12_1);
        s.v[0].a = inv * d12_1;
        s.v[1].a = inv * d12_2;
        s.count = 2;
        d = EdgeDirection(w2 + w1, e12);
        return true;
    }
    if (0.0f < d13_1 && 0.0f < d13_2 && f123_2 <= 0.0f && f134_4 <= 0.0f) {
        const f32 inv = 1.0f / (d13_2 + d13_1);
        s.v[0].a = inv * d13_1;
        s.v[2].a = inv * d13_2;
        s.v[1] = s.v[2];
        s.count = 2;
        d = EdgeDirection(w3 + w1, e13);
        return true;
    }
    if (0.0f < d14_1 && 0.0f < d14_2 && f134_3 <= 0.0f && f124_2 <= 0.0f) {
        const f32 inv = 1.0f / (d14_2 + d14_1);
        s.v[0].a = inv * d14_1;
        s.v[3].a = inv * d14_2;
        s.v[1] = s.v[3];
        s.count = 2;
        d = EdgeDirection(w4 + w1, e14);
        return true;
    }
    if (0.0f < d23_1 && 0.0f < d23_2 && f123_1 <= 0.0f && f234_4 <= 0.0f) {
        const f32 inv = 1.0f / (d23_2 + d23_1);
        s.v[1].a = inv * d23_1;
        s.v[2].a = inv * d23_2;
        s.v[0] = s.v[2];
        s.count = 2;
        d = EdgeDirection(w3 + w2, e23);
        return true;
    }
    if (0.0f < d24_1 && 0.0f < d24_2 && f124_1 <= 0.0f && f234_3 <= 0.0f) {
        const f32 inv = 1.0f / (d24_2 + d24_1);
        s.v[1].a = inv * d24_1;
        s.v[3].a = inv * d24_2;
        s.v[0] = s.v[3];
        s.count = 2;
        d = EdgeDirection(w4 + w2, e24);
        return true;
    }
    if (0.0f < d34_1 && 0.0f < d34_2 && f134_1 <= 0.0f && f234_2 <= 0.0f) {
        const f32 inv = 1.0f / (d34_2 + d34_1);
        s.v[2].a = inv * d34_1;
        s.v[3].a = inv * d34_2;
        s.v[0] = s.v[2];
        s.v[1] = s.v[3];
        s.count = 2;
        d = EdgeDirection(w4 + w3, e34);
        return true;
    }

    if (v1 <= 0.0f && 0.0f < f234_2 && 0.0f < f234_4 && 0.0f < f234_3) {
        const f32 inv = 1.0f / ((f234_4 + f234_2) + f234_3);
        s.v[1].a = inv * f234_2;
        s.v[2].a = inv * f234_3;
        s.v[3].a = inv * f234_4;
        s.v[0] = s.v[3];
        s.count = 3;
        d = FaceDirection(Cross3(e23, e34), Dot3(Cross3(e23, e34), (w3 + w2) + w4));
        return true;
    }
    if (v2 <= 0.0f && 0.0f < f134_1 && 0.0f < f134_3 && 0.0f < f134_4) {
        const f32 inv = 1.0f / ((f134_3 + f134_1) + f134_4);
        s.v[0].a = inv * f134_1;
        s.v[2].a = inv * f134_3;
        s.v[3].a = inv * f134_4;
        s.v[1] = s.v[3];
        s.count = 3;
        d = FaceDirection(Cross3(e13, e34), Dot3(Cross3(e13, e34), (w3 + w1) + w4));
        return true;
    }
    if (v3 <= 0.0f && 0.0f < f124_1 && 0.0f < f124_4 && 0.0f < f124_2) {
        const f32 inv = 1.0f / ((f124_4 + f124_1) + f124_2);
        s.v[0].a = inv * f124_1;
        s.v[1].a = inv * f124_2;
        s.v[3].a = inv * f124_4;
        s.v[2] = s.v[3];
        s.count = 3;
        d = FaceDirection(Cross3(e12, e14), Dot3(Cross3(e12, e14), (w2 + w1) + w4));
        return true;
    }
    if (v4 <= 0.0f && 0.0f < f123_1 && 0.0f < f123_2 && 0.0f < f123_3) {
        const f32 inv = 1.0f / ((f123_2 + f123_1) + f123_3);
        s.v[0].a = inv * f123_1;
        s.v[1].a = inv * f123_2;
        s.v[2].a = inv * f123_3;
        s.count = 3;
        d = FaceDirection(n123, v4);
        return true;
    }

    const f32 sum = ((v2 + v1) + v3) + v4;
    if (sum <= 0.0f) {
        return false;
    }
    const f32 inv = 1.0f / sum;
    s.v[0].a = inv * v1;
    s.v[1].a = inv * v2;
    s.v[2].a = inv * v3;
    s.v[3].a = inv * v4;
    s.count = 4;
    d = Vec4{};
    return true;
}

/// A weighted sum over the simplex, in the engine's order. One vertex is taken as it is: its
/// weight is not always written.
Vec4 Combine(const Simplex& s, Vec4 SimplexVertex::*field) {
    if (s.count < 1 || s.count > 4) {
        return Vec4{};
    }
    if (s.count == 1) {
        return s.v[0].*field;
    }
    Vec4 p = s.v[0].*field * s.v[0].a;
    for (i32 i = 1; i < s.count; ++i) {
        p = p + s.v[i].*field * s.v[i].a;
    }
    return p;
}

/// The simplex's size as the cache stores it: squared length, squared area, signed volume.
f32 Metric(const Simplex& s) {
    const Vec4 e1 = s.v[1].w - s.v[0].w;
    switch (s.count) {
    case 2: return LengthSquared3(e1);
    case 3: return LengthSquared3(Cross3(s.v[2].w - s.v[0].w, e1));
    case 4: return Dot3(Cross3(s.v[2].w - s.v[0].w, e1), s.v[3].w - s.v[0].w);
    default: return 0.0f;
    }
}

}  // namespace

// The geometric helpers below divide rather than routing through Rcp, and that is deliberate:
// the approximate-math contract covers the solver path, not the barycentric weights. An
// approximate reciprocal here would cost the exact 0.5 on a symmetric simplex, turning a
// witness of exactly (0,0,0) into 3e-08 and unsettling every regression value pinned on it.
f32 ClosestPointOnSegment(const Vec4& a, const Vec4& b, const Vec4& p) {
    const Vec4 ab = b - a;
    const f32 denom = LengthSquared3(ab);
    if (denom <= kEpsilon) {
        return 0.0f;
    }
    return std::clamp(Dot3(p - a, ab) / denom, 0.0f, 1.0f);
}

void ClosestPointsBetweenSegments(const Vec4& p1, const Vec4& q1, const Vec4& p2, const Vec4& q2,
                                  f32& s, f32& t) {
    const Vec4 d1 = q1 - p1;
    const Vec4 d2 = q2 - p2;
    const Vec4 r = p1 - p2;
    const f32 a = LengthSquared3(d1);
    const f32 e = LengthSquared3(d2);
    const f32 f = Dot3(d2, r);

    if (a <= kEpsilon && e <= kEpsilon) {
        s = t = 0.0f;
        return;
    }
    if (a <= kEpsilon) {
        s = 0.0f;
        t = std::clamp(f / e, 0.0f, 1.0f);
        return;
    }
    const f32 c = Dot3(d1, r);
    if (e <= kEpsilon) {
        t = 0.0f;
        s = std::clamp(-c / a, 0.0f, 1.0f);
        return;
    }

    const f32 b = Dot3(d1, d2);
    const f32 denom = a * e - b * b;
    // Parallel segments leave the denominator at zero, and s = 0 is then taken. The capsule
    // manifold does not rely on this for parallel pairs: it clips the shared segment and emits
    // both ends (see manifold.h).
    s = denom > kEpsilon ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
    t = (b * s + f) / e;
    if (t < 0.0f) {
        t = 0.0f;
        s = std::clamp(-c / a, 0.0f, 1.0f);
    } else if (t > 1.0f) {
        t = 1.0f;
        s = std::clamp((b - c) / a, 0.0f, 1.0f);
    }
}

SupportProxy::SupportProxy(const Shape& shape) {
    Visit(
        [this](const auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, Sphere>) {
                local_[0] = s.centre;
                count_ = 1;
                radius_ = s.radius;
            } else if constexpr (std::is_same_v<T, Capsule>) {
                local_[0] = s.p1;
                local_[1] = s.p2;
                count_ = 2;
                radius_ = s.radius;
            } else if constexpr (std::is_same_v<T, Triangle>) {
                local_[0] = s.v1;
                local_[1] = s.v2;
                local_[2] = s.v3;
                count_ = 3;
                radius_ = s.radius;
            } else if constexpr (std::is_same_v<T, Polytope>) {
                external_ = s.hull.vertices.data();
                count_ = static_cast<i32>(s.hull.vertices.size());
                radius_ = s.margin;
            } else {
                // A mesh never reaches GJK whole; the mesh paths hand this constructor one
                // *triangle* at a time instead, so an empty proxy is the correct answer here.
                count_ = 0;
                radius_ = 0.0f;
            }
        },
        shape);
}

i32 SupportProxy::Support(const Vec4& direction) const {
    i32 best = 0;
    f32 bestDot = Dot3(Vertex(0), direction);
    for (i32 i = 1; i < count_; ++i) {
        const f32 d = Dot3(Vertex(i), direction);
        if (d > bestDot) {
            bestDot = d;
            best = i;
        }
    }
    return best;
}

i32 SupportProxy::SupportFromFirst(const Vec4& direction) const {
    const Vec4 first = Vertex(0);
    f32 best = 0.0f;
    i32 index = 0;
    for (i32 i = 1; i < count_; ++i) {
        const f32 d = Dot3(Vertex(i) - first, direction);
        if (best < d) {
            best = d;
            index = i;
        }
    }
    return index;
}

DistanceOutput Distance(const DistanceInput& input, GjkCache& cache) {
    Frame frameB(input.proxyB, input.xfB);
    const Vec4 origin = frameB.World(0);
    frameB.Shift(origin);
    Frame frameA(input.proxyA, input.xfA);
    frameA.Shift(origin);

    const auto vertex = [&](i32 indexA, i32 indexB) {
        SimplexVertex v;
        v.indexA = indexA;
        v.indexB = indexB;
        v.wA = frameA[indexA];
        v.wB = frameB[indexB];
        v.w = v.wB - v.wA;
        return v;
    };

    // Warm start from the cached simplex, unless its size has moved by more than a factor of
    // four either way (or it has collapsed): then it describes some other configuration.
    Simplex simplex;
    for (i32 i = 0; i < cache.count && i < 4; ++i) {
        const i32 indexA = cache.indexA[static_cast<usize>(i)];
        const i32 indexB = cache.indexB[static_cast<usize>(i)];
        if (indexA < 0 || indexA >= input.proxyA.Count() || indexB < 0 ||
            indexB >= input.proxyB.Count()) {
            simplex.count = 0;
            break;
        }
        simplex.v[simplex.count++] = vertex(indexA, indexB);
    }
    if (simplex.count > 1) {
        const f32 metric = Metric(simplex);
        if (!(metric >= cache.metric * 0.25f && cache.metric * 4.0f >= metric &&
              metric >= kEpsilon)) {
            simplex.count = 0;
        }
    }
    if (simplex.count == 0) {
        simplex.v[0] = vertex(0, 0);
        simplex.count = 1;
    }

    DistanceOutput out;
    Simplex backup = simplex;
    f32 previous = constants::kMaxFloat.x;
    for (;;) {
        i32 saveA[4], saveB[4];
        const i32 saveCount = simplex.count;
        for (i32 i = 0; i < saveCount; ++i) {
            saveA[i] = simplex.v[i].indexA;
            saveB[i] = simplex.v[i].indexB;
        }

        Vec4 d{};
        bool solved = true;
        switch (simplex.count) {
        case 1: d = -simplex.v[0].w; break;
        case 2: solved = Solve2(simplex, d); break;
        case 3: solved = Solve3(simplex, d); break;
        case 4: solved = Solve4(simplex, d); break;
        default: break;
        }
        // A degenerate simplex, or one no closer than the last: keep the last.
        if (!solved) {
            simplex = backup;
            break;
        }
        const f32 distanceSquared = LengthSquared3(Combine(simplex, &SimplexVertex::w));
        if (previous <= distanceSquared) {
            simplex = backup;
            break;
        }
        if (simplex.count == 4) {
            out.normal = Vec4{};  // the origin is enclosed: the cores overlap
            break;
        }
        if (LengthSquared3(d) <= kTiny) {
            out.normal = Vec4{};
            break;
        }

        out.normal = -d;
        SimplexVertex& next = simplex.v[simplex.count];
        next.indexA = frameA.Support(-d);
        next.indexB = frameB.Support(d);
        ++out.iterations;
        next.wA = frameA[next.indexA];
        next.wB = frameB[next.indexB];
        next.w = next.wB - next.wA;

        // A support pair already in the simplex cannot get any closer: this is the usual exit.
        bool duplicate = false;
        for (i32 i = 0; i < saveCount; ++i) {
            if (saveA[i] == next.indexA && saveB[i] == next.indexB) {
                duplicate = true;
                break;
            }
        }
        if (duplicate || out.iterations == kMaxIterations) {
            break;
        }
        backup = simplex;
        previous = distanceSquared;
        ++simplex.count;
    }

    const Vec4 pointA = Combine(simplex, &SimplexVertex::wA);
    const Vec4 pointB = Combine(simplex, &SimplexVertex::wB);
    out.distance = std::sqrt(LengthSquared3(pointB - pointA));
    out.pointA = pointA + origin;
    out.pointB = pointB + origin;

    cache.metric = Metric(simplex);
    cache.count = simplex.count;
    for (i32 i = 0; i < simplex.count; ++i) {
        cache.indexA[static_cast<usize>(i)] = simplex.v[i].indexA;
        cache.indexB[static_cast<usize>(i)] = simplex.v[i].indexB;
    }

    // The normal is the last search direction, not the witnesses' difference.
    const f32 normalSquared = LengthSquared3(out.normal);
    out.normal = normalSquared <= kTiny ? Vec4{} : out.normal * (1.0f / std::sqrt(normalSquared));

    if (input.useRadii) {
        const f32 total = input.proxyA.Radius() + input.proxyB.Radius();
        if (total < out.distance && kEpsilon < out.distance) {
            out.distance -= total;
            out.pointA = out.normal * input.proxyA.Radius() + out.pointA;
            out.pointB = out.pointB - out.normal * input.proxyB.Radius();
        } else {
            // Overlapping once the radii count: both witnesses on B's.
            out.pointA = out.pointB;
            out.distance = 0.0f;
        }
    }
    return out;
}


bool GjkCast(std::span<const Vec4> a, f32 radiusA, const Transform& xfA,
             std::span<const Vec4> b, f32 radiusB, const Transform& xfB,
             const Vec4& translation, f32 maxFraction, bool reportInitialOverlap, CastHit& out) {
    // The cast in B's frame of reference (D4 0x141A51E50): B's first vertex is the origin, A's
    // vertices are placed relative to it, and B moves by `lambda * translation`. Unlike Box2D's
    // shape cast the simplex is re-shifted rather than reset when lambda advances, and a
    // repeated support pair is not added twice.
    constexpr f32 kFloor = 0.0099999998f;     // 0x3C23D70A
    constexpr f32 kTolerance = 0.00125f;      // 0x3AA3D70A
    const i32 countA = static_cast<i32>(a.size());
    const i32 countB = static_cast<i32>(b.size());
    if (countA < 1 || countB < 1 || countB > kMaxCastVertices) {
        return false;
    }
    const auto maxps = [](f32 x, f32 y) { return x > y ? x : y; };
    const f32 rA = maxps(radiusA, kFloor);
    const f32 total = maxps(radiusB, kFloor) + rA;
    const Mtx cA = DistanceRotation(xfA.rotation);
    const Mtx cB = DistanceRotation(xfB.rotation);
    const auto place = [](const Mtx& c, const Vec4& p, const Vec4& v) {
        return ((c.c[0] * v.x + p) + c.c[1] * v.y) + c.c[2] * v.z;
    };
    const Vec4 origin = place(cB, xfB.position, b[0]);
    // A is the fixture, a hull of up to 85 vertices where D4 keeps 64 on its stack and overruns
    // them (V12). Past 64 its vertices are placed on demand: the same arithmetic, the same bits.
    Vec4 aw[kMaxCastVertices];
    Vec4 bw[kMaxCastVertices];
    for (i32 i = 0; i < std::min(countA, kMaxCastVertices); ++i) {
        aw[i] = place(cA, xfA.position, a[static_cast<usize>(i)]) - origin;
    }
    const auto vertexA = [&](i32 i) {
        return i < kMaxCastVertices ? aw[i]
                                    : place(cA, xfA.position, a[static_cast<usize>(i)]) - origin;
    };
    bw[0] = Vec4{};
    for (i32 i = 1; i < countB; ++i) {
        bw[i] = place(cB, xfB.position, b[static_cast<usize>(i)]) - origin;
    }

    const f32 sigma = total - kFloor;   // the core gap to stop at
    const f32 reach = kTolerance + sigma;
    const f32 reach2 = reach * reach;
    f32 lambda = 0.0f;
    Vec4 v = bw[0] - aw[0];
    Vec4 dir = v;
    Vec4 nhat{};
    Simplex simplex;
    for (i32 iterations = 0;;) {
        if (Dot3(v, v) < reach2) {
            if (!(lambda == 0.0f)) {
                break;   // converged after advancing: a hit
            }
            if (!reportInitialOverlap) {
                return false;
            }
            break;
        }
        // Both supports measured from vertex 0, strict improvement.
        i32 ia = 0;
        f32 best = 0.0f;
        for (i32 i = 1; i < countA; ++i) {
            const f32 value = Dot3(vertexA(i) - aw[0], dir);
            if (best < value) {
                best = value;
                ia = i;
            }
        }
        i32 ib = 0;
        best = 0.0f;
        const Vec4 away = -dir;
        for (i32 i = 1; i < countB; ++i) {
            const f32 value = Dot3(bw[i] - bw[0], away);
            if (best < value) {
                best = value;
                ib = i;
            }
        }
        nhat = dir * (1.0f / std::sqrt(Dot3(dir, dir)));
        const Vec4 p = vertexA(ia) - (translation * lambda + bw[ib]);
        const f32 vp = -Dot3(p, nhat);
        const f32 vr = -Dot3(nhat, translation);
        if (sigma < vp) {
            if (vr < kEpsilon) {
                return false;   // the support plane is ahead and B is not closing on it
            }
            lambda = (vp - sigma) / vr + lambda;
            if (maxFraction <= lambda) {
                return false;
            }
        }
        const Vec4 shift = translation * lambda;
        bool repeated = false;
        for (i32 j = 0; j < simplex.count; ++j) {
            SimplexVertex& sv = simplex.v[j];
            sv.wB = shift + bw[sv.indexB];
            sv.w = sv.wB - sv.wA;
            repeated = repeated || (sv.indexA == ia && sv.indexB == ib);
        }
        if (!repeated) {
            SimplexVertex& sv = simplex.v[simplex.count++];
            sv.wB = shift + bw[ib];
            sv.wA = vertexA(ia);
            sv.w = sv.wB - sv.wA;
            sv.a = 1.0f;
            sv.indexA = ia;
            sv.indexB = ib;
        }
        if (simplex.count == 1) {
            dir = simplex.v[0].w;
        } else {
            Vec4 d;
            const bool ok = simplex.count == 2   ? Solve2(simplex, d)
                            : simplex.count == 3 ? Solve3(simplex, d)
                                                 : Solve4(simplex, d);
            if (!ok) {
                return false;
            }
            dir = -d;
            if (simplex.count == 4) {
                if (!reportInitialOverlap) {
                    return false;   // the origin is enclosed: overlapping
                }
                break;
            }
        }
        v = Combine(simplex, &SimplexVertex::w);
        if (++iterations >= kMaxIterations) {
            break;
        }
    }

    const Vec4 wA = simplex.count > 0 ? Combine(simplex, &SimplexVertex::wA) : aw[0];
    Vec4 n = nhat;
    const f32 dd = Dot3(dir, dir);
    if (dd > kTiny) {
        n = dir * (1.0f / std::sqrt(dd));
    } else {
        const f32 rr = Dot3(translation, translation);
        if (rr > kTiny) {
            n = -(translation * (1.0f / std::sqrt(rr)));
        }
    }
    out.point = (wA + origin) + n * rA;
    out.normal = n;
    out.fraction = lambda;
    return true;
}

}  // namespace snowball
