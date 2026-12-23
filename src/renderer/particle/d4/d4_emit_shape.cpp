// `ParticleEmitter_SamplePosition` (0x140F5D2F0) and the parameters
// `ParticleSystem_BuildEmitterParams` (0x1407DD610) builds for it, in the
// game's order of operations (tests/d4_particle_oracle_test.cpp).
#include "renderer/particle/d4/d4_emitter.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kPi = 3.1415927f;
constexpr f32 kHalfPi = 1.5707964f;
constexpr f32 kEps = 0.000001f;

} // namespace

namespace {

// The game's sine, SVML's sinf4 (sub_1422F0B70 and its AVX twin, the same
// arithmetic): |x| less a multiple of π taken off in four parts, then an odd
// degree-9 polynomial. Past 1e4 it takes a slow path; std::sin stands in.
f32 Sin(f32 x) {
    const f32 a = std::fabs(x);
    if (!(a <= 10000.0f))
        return std::sin(x);
    const f32 k = a * std::bit_cast<f32>(0x3EA2F983u) + 12582912.0f;
    const u32 odd = std::bit_cast<u32>(k) << 31;
    const f32 n = k - 12582912.0f;
    f32 r = a - n * 3.140625f;
    r = r - n * std::bit_cast<f32>(0x3A7DA000u);
    r = r - n * std::bit_cast<f32>(0x34222000u);
    r = r - n * std::bit_cast<f32>(0x2CB4611Au);
    const f32 r2 = r * r;
    r = std::bit_cast<f32>(std::bit_cast<u32>(r) ^ odd);
    f32 p = std::bit_cast<f32>(0x362EDEF8u) * r2 + std::bit_cast<f32>(0xB94FB7FFu);
    p = p * r2 + std::bit_cast<f32>(0x3C088766u);
    p = p * r2 + std::bit_cast<f32>(0xBE2AAAA6u);
    const f32 s = r + (r2 * p) * r;
    return std::bit_cast<f32>(std::bit_cast<u32>(s) ^ (std::bit_cast<u32>(x) & 0x80000000u));
}

} // namespace

void SinCos(f32 x, f32& s, f32& c) {
    const f32 a = std::fabs(x);
    if (a < 0.00012207031f) { // 2^-13
        s = x;
        c = 1.0f - a * a * 0.5f;
        return;
    }
    s = Sin(x);
    c = Sin(a + kHalfPi);
}

std::array<f32, 4> SinCos2(f32 a, f32 b) {
    return {Sin(a), Sin(a + kHalfPi), Sin(b), Sin(b + kHalfPi)};
}

f32 AcosApprox(f32 x) {
    const f32 c = x >= 0.0f ? (x < 1.0f ? x : 1.0f) : 0.0f;
    const f32 s = std::sqrt(1.0f - c);
    f32 p = std::bit_cast<f32>(0x3D981627u) - c * std::bit_cast<f32>(0x3C996E30u);
    p = p * c - std::bit_cast<f32>(0x3E593484u);
    p = p * c + std::bit_cast<f32>(0x3FC90DA4u);
    return s * p;
}

namespace {

// `Rng_RangeFloat` (0x14067EAF0): a + [0, 1) * b, no draw when b is 0.
f32 RangeFloat(MwcRng& rng, f32 a, f32 b) {
    if (!(b != 0.0f))
        return a;
    return rng.NextUnit() * b + a;
}

// `Emitter_ApplyFacingAxis` (0x140F5CF80): +Z onto the facing's axis, a
// quarter turn built as axis * +-sqrt(1/2).
Vector3f ApplyFacing(i32 facing, const Vector3f& v) {
    constexpr f32 h = 0.70710677f;
    const auto turn = [](f32 x, f32 y, f32 z, f32 k) { return Quat{x * k, y * k, z * k, h}; };
    Quat q;
    switch (facing) {
    case 1: q = turn(0, 1, 0, h); break;
    case 2: q = turn(1, 0, 0, -h); break;
    case 3: q = {1, 0, 0, std::bit_cast<f32>(0xB33BBD2Eu)}; break;
    case 4: q = turn(0, 1, 0, -h); break;
    case 5: q = turn(1, 0, 0, h); break;
    default: return v;
    }
    return QuatRotate(q, v);
}

// sub_1406FA110: scaled by the reciprocal length; left alone at 1e-6.
void Normalize(Vector3f& v) {
    const f32 l = std::sqrt((v.x * v.x + v.y * v.y) + v.z * v.z);
    if (!(l > kEps))
        return;
    const f32 k = 1.0f / l;
    v = {v.x * k, v.y * k, v.z * k};
}

f32 ClampArc(f32 w) {
    return w >= 0.0f ? std::min(w, kPi) : 0.0f;
}

// sub_1419B9140 for x >= 0 (both callers): pi/2 - `Math_AcosApprox`.
f32 AsinApprox(f32 x) {
    return kHalfPi - AcosApprox(x);
}

// The edge band's limits, shared by the wedge disc and the even ring: false
// fails the sample, @p band says whether the angle moves into the band.
bool EdgeLimits(f32 w, f32 e, f32 rHi, f32 r, bool outer, bool& band) {
    band = false;
    f32 q = 0.0f;
    if (std::fabs(w - kPi) > kEps && w > kEps)
        q = e / std::sin(w);
    if (q > rHi + kEps || q < -kEps)
        return false;
    if (w >= 1.5707954f && e > r - kEps)
        return false;
    if (!(w > 1.5707973f) && !(r > q + kEps))
        return true;
    if (outer && r >= rHi - e)
        return true;
    if (!(r > kEps))
        return true;
    band = true;
    return true;
}

// The band itself: an angle off the wedge's edges by at least the edge
// width. False when e / r leaves asin's range (the game logs it). On a draw
// at the band's middle (exactly, or within 1e-6 for the even ring) a coin is
// tossed (sub_140728820(rng, 0, 1)) and the angle kept.
bool BandAngle(MwcRng& rng, f32 w, f32 e, f32 r, bool near, f32& angle) {
    const f32 x = e / r;
    if (x > 0.99999899f || x < -0.99999899f)
        return false;
    const f32 a = std::fabs(AsinApprox(x));
    const f32 v = RangeFloat(rng, 0.0f, a + a);
    if (near ? !(std::fabs(v - a) > kEps) : !(v < a || v > a)) {
        rng.Next();
        return true;
    }
    angle = v >= a ? w - (v - a) : v - w;
    return true;
}

// `Emitter_SampleWedgeDisc` (0x14182A420): a point on the disc of radius
// @p r inside the wedge, kept the edge width off its sides.
bool WedgeDisc(MwcRng& rng, f32 r, f32 wedge, f32 edge, f32 rHi, bool outer, Vector3f& out) {
    const f32 w = ClampArc(wedge);
    const f32 e = edge >= 0.0f ? std::min(edge, rHi) : 0.0f;
    f32 angle = -w;
    if (w + w != 0.0f)
        angle = rng.NextUnit() * (w + w) + -w;
    if (e > kEps) {
        bool band = false;
        if (!EdgeLimits(w, e, rHi, r, outer, band))
            return false;
        if (band && !BandAngle(rng, w, e, r, false, angle))
            return false;
    }
    f32 s = 0.0f, c = 0.0f;
    SinCos(angle, s, c);
    out = {c * r, s * r, 0.0f};
    return true;
}

// sub_140F5D0B0: the even ring's edge band, on the unclamped edge width.
bool EvenEdge(MwcRng& rng, f32& angle, f32 wedge, f32 edge, f32 rHi, f32 r, bool outer) {
    const f32 w = ClampArc(wedge);
    bool band = false;
    if (!EdgeLimits(w, edge, rHi, r, outer, band))
        return false;
    return !band || BandAngle(rng, w, edge, r, true, angle);
}

} // namespace

bool SampleEmitter(MwcRng& rng, const EmitterParams& p, i32 count, i32 index, f32& evenPhase, Vector3f& pos,
                   Vector3f& normal, i32* bone) {
    // A place on a surface is the world's already.
    i32 under = -1;
    const bool surface = p.kind == ShapeKind::SubObject && SampleSurface(rng, p, pos, normal, under);
    if (bone)
        *bone = under;
    if (surface)
        return true;
    pos = {0, 0, 0};
    normal = {0, 0, 0};
    switch (p.kind) {
    case ShapeKind::Point:
    case ShapeKind::SubObject: // no surface there: the offset
        break;
    case ShapeKind::SphericalCap: {
        const f32 r = DrawDistributed(rng, p.distribution) * p.radiusRange + p.radiusLo;
        f32 theta = 0.0f;
        if (p.arc >= 0.0f) {
            const f32 cone = std::min(p.arc, kPi);
            if (cone != 0.0f)
                theta = rng.NextUnit() * cone;
        }
        const f32 e = kHalfPi - theta;
        const f32 phi = static_cast<f32>(rng.Next()) * 1.4629179e-9f; // 2pi / 2^32
        const auto sc = SinCos2(phi, e);
        const Vector3f v{(sc[0] * r) * sc[3], (sc[1] * r) * sc[3], sc[2] * r};
        pos = normal = ApplyFacing(p.facing, v);
        Normalize(normal);
        break;
    }
    case ShapeKind::Cylinder: {
        const f32 r = DrawDistributed(rng, p.distribution) * p.radiusRange + p.radiusLo;
        const f32 rHi = p.radiusRange + p.radiusLo;
        Vector3f v{0, 0, 0};
        if (p.even) {
            f32 u = 0.0f;
            if (index == 0)
                evenPhase = rng.NextUnit();
            else
                u = static_cast<f32>(index) / static_cast<f32>(count);
            const f32 x = u + evenPhase;
            f32 angle = (p.arc + p.arc) * ((x - std::floor(x)) - 0.5f);
            if (p.edge > kEps && !EvenEdge(rng, angle, p.arc, p.edge, rHi, r, p.outer))
                return false;
            // (r, 0, 0) turned about +Z, the turn written out inline.
            f32 s = 0.0f, c = 0.0f;
            SinCos(angle * 0.5f, s, c);
            v = QuatRotate({s * 0.0f, s * 0.0f, s * 1.0f, c}, {r * 1.0f, r * 0.0f, r * 0.0f});
        } else if (!WedgeDisc(rng, r, p.arc, p.edge, rHi, p.outer, v)) {
            return false;
        }
        v.z = RangeFloat(rng, p.heightLo, p.heightRange);
        pos = normal = ApplyFacing(p.facing, v);
        if ((normal.x * normal.x + normal.y * normal.y) + normal.z * normal.z >= 0.0000099999997f)
            Normalize(normal);
        else
            normal = {0, 0, 1};
        break;
    }
    case ShapeKind::Box: {
        f32 xLo = p.boxLo.x, yLo = p.boxLo.y;
        f32 xRange = p.boxHi.x - p.boxLo.x, yRange = p.boxHi.y - p.boxLo.y;
        const f32 zRange = p.boxHi.z - p.boxLo.z;
        if (p.even && count > 0) {
            // A grid of n columns, count / n rows rounded up; the particle
            // takes cell index.
            const f32 fc = static_cast<f32>(count);
            const i32 n = static_cast<i32>(std::sqrt(fc));
            const f32 inv = 1.0f / static_cast<f32>(n);
            xRange *= inv;
            const i32 rows = static_cast<i32>(std::ceil(inv * fc));
            yRange /= static_cast<f32>(rows);
            xLo += static_cast<f32>(index % n) * xRange;
            yLo += static_cast<f32>(index / n) * yRange;
        }
        pos.x = RangeFloat(rng, xLo, xRange);
        pos.y = RangeFloat(rng, yLo, yRange);
        pos.z = RangeFloat(rng, p.boxLo.z, zRange);
        normal = pos;
        Normalize(normal);
        break;
    }
    }
    pos = QuatRotate(p.quat, pos);
    pos = {pos.x + p.offset.x, pos.y + p.offset.y, pos.z + p.offset.z};
    normal = QuatRotate(p.quat, normal);
    if (!((normal.x * normal.x + normal.y * normal.y) + normal.z * normal.z > kEps && std::isfinite(normal.x) &&
          std::isfinite(normal.y) && std::isfinite(normal.z)))
        normal = {0, 0, 1};
    return true;
}

EmitterParams Emitter::BuildParams() const {
    const EmitterDesc& d = *desc_;
    const EmitShape& s = d.shape;
    EvalCtx c = SystemCtx();
    c.outroWeight = 1.0f;
    EmitterParams p;
    p.kind = s.kind;
    p.quat = quat_;
    p.offset = pos_;
    p.facing = s.facing;
    // A path's lanes, min clamped at 0; an empty path is 0 with distribution 0.
    const auto lanes = [&](const Path& path, f32& lo, f32& range, i32* dist) {
        f32 hi = 0.0f;
        lo = 0.0f;
        if (!path.Empty()) {
            EvalLanes(path, c, lo, hi);
            lo = std::fmax(lo, 0.0f);
            if (dist)
                *dist = path.distribution;
        }
        range = std::fmax(hi - lo, 0.0f);
    };
    switch (s.kind) {
    case ShapeKind::SphericalCap:
        lanes(s.radius, p.radiusLo, p.radiusRange, &p.distribution);
        p.arc = DrawFloat(s.cone, 70, seed_, c, kPi);
        break;
    case ShapeKind::Cylinder:
        lanes(s.radius, p.radiusLo, p.radiusRange, &p.distribution);
        p.arc = DrawFloat(s.wedge, 71, seed_, c, kPi);
        lanes(s.height, p.heightLo, p.heightRange, nullptr);
        if (!s.edgeWidth.Empty() && s.edgeWidthEnabled) {
            p.edge = std::fmax(DrawFloat(s.edgeWidth, 59, seed_, c, 0.0f), 0.0f);
            p.outer = s.outerEdge;
        }
        p.even = s.even;
        break;
    case ShapeKind::Box:
        p.even = s.even;
        // sub_1407DD260: the extents path at r 0 and r 1.
        if (!s.extents.Empty()) {
            p.boxLo = EvalVec3(s.extents, {0, 0, 0}, c);
            p.boxHi = EvalVec3(s.extents, {1, 1, 1}, c);
        }
        break;
    case ShapeKind::SubObject:
        // The surface is in the world already.
        p.quat = {};
        p.offset = {0, 0, 0};
        p.surface = HasEmitMesh() ? &surface_ : nullptr;
        p.part = surfacePart_;
        p.sub = surfaceSub_;
        p.sequential = s.sequential;
        if (s.sequential && !s.sequentialRange.Empty())
            EvalLanes(s.sequentialRange, SystemCtx(), p.seqLo, p.seqHi);
        break;
    default: break;
    }
    return p;
}

} // namespace whiteout::flakes::renderer::particle::d4
