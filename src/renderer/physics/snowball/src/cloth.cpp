//===----------------------------------------------------------------------===//
// cloth.cpp -- modern Domino cloth, transcribed from Diablo IV's dmCloth (Create 0x141A40E50,
// Step 0x141A48570 and the passes it calls; SNOWBALL_MODERN_PLAN.md M5).
//
// The engine runs these passes as SSE code. Everything below is written lane by lane in the
// engine's evaluation order: which products are summed first, where it uses rsqrtps/rcpps
// instead of a divide, and how its min/max treat NaN. `S(v)` is the (y, z, x, w) shuffle the
// engine builds every cross product from.
//===----------------------------------------------------------------------===//
#include "snowball/cloth.h"

#include <cmath>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#define SNOWBALL_SSE_ESTIMATES 1
#endif
#include "snowball/alloc.h"

namespace snowball {
namespace {

constexpr f32 kTiny = 1.1754943508222875e-35f;   // 0x057A0000
constexpr f32 kEps = 1.1920928955078125e-07f;    // 2^-23
constexpr f32 kTwoPi = 6.2831854820251465f;
constexpr f32 kMinDt = 0.0027777778f;            // 1/360
constexpr f32 kMaxDt = 0.06666667f;              // 1/15
constexpr f32 kScaleFloor = 0.1f;
constexpr f32 kHugeSquared = 1e10f;

const Vec4 kOnes = Vec4::Splat(1.0f);
const Vec4 kQuatIdentity{0.0f, 0.0f, 0.0f, 1.0f};
const ClothFrame kIdentityFrame{Vec4{1.0f, 0.0f, 0.0f, 0.0f}, Vec4{0.0f, 1.0f, 0.0f, 0.0f},
                                Vec4{0.0f, 0.0f, 1.0f, 0.0f}, Vec4{0.0f, 0.0f, 0.0f, 1.0f}};

Vec4 Sp(f32 s) { return Vec4::Splat(s); }
// divps: a true lane-wise divide.
Vec4 Div(const Vec4& a, const Vec4& b) { return {a.x / b.x, a.y / b.y, a.z / b.z, a.w / b.w}; }
Vec4 S(const Vec4& a) { return {a.y, a.z, a.x, a.w}; }
Vec4 Conj(const Vec4& q) { return {-q.x, -q.y, -q.z, q.w}; }

// maxps/minps: the first operand only when the comparison holds, so a NaN yields the second.
f32 Max(f32 a, f32 b) { return a > b ? a : b; }
f32 Min(f32 a, f32 b) { return a < b ? a : b; }
Vec4 Max(const Vec4& a, const Vec4& b) {
    return {Max(a.x, b.x), Max(a.y, b.y), Max(a.z, b.z), Max(a.w, b.w)};
}
Vec4 Min(const Vec4& a, const Vec4& b) {
    return {Min(a.x, b.x), Min(a.y, b.y), Min(a.z, b.z), Min(a.w, b.w)};
}

// |x| > FLT_MIN*1000 ? 1/x : 0 -- the engine's guarded divide.
f32 SafeInv(f32 x) { return kTiny < std::fabs(x) ? 1.0f / x : 0.0f; }

// A particle takes part unless its weight is zero or NaN (ucomiss + jz).
bool Active(f32 w) { return !(w == 0.0f || std::isnan(w)); }

f32 Clamp01(f32 k) {
    if (!(k >= 0.0f)) {
        return 0.0f;
    }
    return k <= 1.0f ? k : 1.0f;
}

/// Rotate `p` by the unit quaternion `q`: p + 2 q x (q x p + w p).
Vec4 QRot(const Vec4& q, const Vec4& p) {
    const Vec4 a = S(p) * q - p * S(q);
    const Vec4 u = S(a) + p * Sp(q.w);
    const Vec4 b = S(u) * q - u * S(q);
    const Vec4 c = S(b);
    return (c + c) + p;
}

/// The Hamilton product b (x) a, summed ((t_x + t_w) + t_y) + t_z.
Vec4 QMul(const Vec4& b, const Vec4& a) {
    return {((b.w * a.x + a.w * b.x) - b.z * a.y) + b.y * a.z,
            ((b.z * a.x + a.w * b.y) + b.w * a.y) - b.x * a.z,
            ((-b.y * a.x + a.w * b.z) + b.x * a.y) + b.w * a.z,
            ((-b.x * a.x + a.w * b.w) - b.y * a.y) - b.z * a.z};
}

/// The rotation rows of `q` (row i is the image of axis i), w lanes zero.
std::array<Vec4, 3> QMat(const Vec4& q) {
    const Vec4 d = q + q;
    const Vec4 sq = d * q;
    const f32 d0 = (1.0f - sq.y) - sq.z;
    const f32 d1 = (1.0f - sq.x) - sq.z;
    const f32 d2 = (1.0f - sq.x) - sq.y;
    const Vec4 p{q.x * d.z, q.x * d.y, q.y * d.z, q.w * d.w};
    const Vec4 w{d.y * q.w, d.z * q.w, d.x * q.w, d.w * q.w};
    const Vec4 sum = w + p;
    const Vec4 dif = p - w;
    return {Vec4{d0, sum.y, dif.x, 0.0f}, Vec4{dif.y, d1, sum.z, 0.0f},
            Vec4{sum.x, dif.z, d2, 0.0f}};
}

/// The matrix carrying frame `from` onto frame `to`: x_to = (R x_from) * s + t, with R the
/// relative rotation and s = to.scale / from.scale per lane.
ClothFrame DeltaMatrix(const ClothSqt& from, const ClothSqt& to) {
    const Vec4 r = QMul(to.rotation, Conj(from.rotation));
    const Vec4 s = Div(kOnes, from.scale) * to.scale;
    const auto rows = QMat(r);
    return {rows[0] * s, rows[1] * s, rows[2] * s,
            to.position - QRot(r, from.position) * s};
}

/// A rotation+scale matrix with its origin: the capsules' prev/cur frames.
ClothFrame PoseMatrix(const Vec4& q, const Vec4& s, const Vec4& t) {
    const auto rows = QMat(q);
    return {rows[0] * s, rows[1] * s, rows[2] * s, t};
}

/// The general inverse of a 3x4 by cofactors, determinant guarded.
ClothFrame Inverse(const ClothFrame& m) {
    const Vec4& r0 = m[0];
    const Vec4& r1 = m[1];
    const Vec4& r2 = m[2];
    const Vec4 c2 = S(r0 * S(r1) - r1 * S(r0));
    const Vec4 c0 = S(S(r2) * r1 - r2 * S(r1));
    const Vec4 c1 = S(r2 * S(r0) - S(r2) * r0);
    const Vec4 dm = c0 * r0;
    const f32 inv = SafeInv((dm.x + dm.y) + dm.z);
    const Vec4 a0 = Sp(inv) * c0;
    const Vec4 a1 = c1 * Sp(inv);
    const Vec4 a2 = c2 * Sp(inv);
    const Vec4 i0{a0.x, a1.x, a2.x, 0.0f};
    const Vec4 i1{a0.y, a1.y, a2.y, 0.0f};
    const Vec4 i2{a0.z, a1.z, a2.z, 0.0f};
    const Vec4& t = m[3];
    return {i0, i1, i2, -((Sp(t.y) * i1 + Sp(t.x) * i0) + Sp(t.z) * i2)};
}

/// The world colliders' inverse: a plain transpose, exact only for unit cloth scale.
ClothFrame Transpose(const ClothFrame& m) {
    const Vec4 i0{m[0].x, m[1].x, m[2].x, 0.0f};
    const Vec4 i1{m[0].y, m[1].y, m[2].y, 0.0f};
    const Vec4 i2{m[0].z, m[1].z, m[2].z, 0.0f};
    const Vec4& t = m[3];
    return {i0, i1, i2, -((Sp(t.y) * i1 + Sp(t.x) * i0) + Sp(t.z) * i2)};
}

// The 3x3 part of a frame applied to a direction, the association the integrator uses for
// positions; the velocity terms sum y first.
Vec4 MulRows(const std::array<Vec4, 3>& r, const Vec4& v) {
    return (Sp(v.x) * r[0] + Sp(v.y) * r[1]) + Sp(v.z) * r[2];
}

f32 Dot4Pairs(const Vec4& m) { return (m.z + m.w) + (m.x + m.y); }

// Hemisphere-corrected nlerp of `to` from `from`, the teleport and relax ramps.
Vec4 NLerp(const Vec4& from, const Vec4& to, f32 f) {
    const Vec4 qs = 0.0f < Dot4Pairs(to * from) ? to : -to;
    const Vec4 q = ((qs - from) * Sp(f)) + from;
    return Sp(1.0f / std::sqrt(Dot4Pairs(q * q))) * q;
}

bool NotFinite3(const Vec4& p) {
    const auto bad = [](f32 v) {
        u32 bits;
        std::memcpy(&bits, &v, 4);
        return (bits & 0x7F800000u) == 0x7F800000u;
    };
    return bad(p.x) || bad(p.y) || bad(p.z);
}

bool SignBit(f32 v) { return std::signbit(v); }

}  // namespace

// rsqrtps/rcpps where the engine uses them (no refinement); exact when verifying against the
// emulator, which computes both correctly rounded.
// Without SSE (ARM) there is no matching estimate, so both are exact there.
f32 Cloth::Rsqrt(f32 x) const {
#if SNOWBALL_SSE_ESTIMATES
    if (!exactEstimates_)
        return _mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(x)));
#endif
    return 1.0f / std::sqrt(x);
}

f32 Cloth::Rcp(f32 x) const {
#if SNOWBALL_SSE_ESTIMATES
    if (!exactEstimates_)
        return _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(x)));
#endif
    return 1.0f / x;
}

// -- Create and parameters -------------------------------------------------------------------

void Cloth::InitCapsule(Capsule& c, const ClothCapsuleDef& def, const i16* boneMap) {
    c.prevPosition = c.position = Vec4{};
    c.prevRotation = c.rotation = kQuatIdentity;
    c.prevScale = c.scale = kOnes;
    c.prevMatrix = c.matrix = c.inverse = kIdentityFrame;
    c.localPosition = def.position;
    c.localRotation = def.rotation;
    Vec4 s = Max(Sp(0.5f), Min(def.scale, Sp(2.0f)));
    s.w = 1.0f;
    c.shapeScale = s;
    c.inverseShapeScale = {SafeInv(s.x), SafeInv(s.y), SafeInv(s.z), SafeInv(s.w)};
    c.type = 0;
    c.bone = (boneMap == nullptr || def.bone == -1) ? i16{-1} : boneMap[def.bone];

    f32 r0 = def.radius0;
    f32 r1 = def.radius1;
    const f32 length = def.length;
    if (!(r0 > 0.005f) || !(r1 > 0.005f) || !(length >= 0.0f)) {
        // D4 (0x141A40B80) returns here with the shape lanes unwritten, so a world capsule
        // shrunk to nothing kept colliding as the slot's previous occupant. Zeroed, it is
        // inert whatever the slot held before (V5).
        c.shape = Vec4{};
        c.taper = Vec4{};
        c.mode = 0;
        c.flag = false;
        return;
    }
    const f32 d = std::fabs(r0 - r1);
    f32 sine = 0.0f;
    f32 cosine = 1.0f;
    if (length < d || length < kTiny) {
        c.type = 1;
        r0 = r1 = Max(r1, r0);
    } else if (d >= 0.005f) {
        c.type = 3;
        const f32 inv = 1.0f / length;
        const f32 t = r1 - r0;
        sine = inv * t;
        cosine = std::sqrt(length * length - t * t) * inv;
    } else {
        c.type = 2;
        r0 = r1 = Max(r1, r0);
    }
    c.shape = {r0, r1, length * 0.5f, def.friction};
    c.taper = {sine, sine / cosine, 0.0f, 0.0f};
    c.mode = def.mode;
    c.flag = def.flag != 0;
}

bool ValidClothAsset(const ClothAsset& a) {
    const i32 n = a.count;
    const i32 np = a.padded;
    if (n < 0 || np < n || (np & 3) != 0 || a.firstSimulated < 0 || a.firstSimulated > n) {
        return false;
    }
    const auto holds = [np](const auto& v) { return v.size() >= static_cast<size_t>(np); };
    if (!holds(a.rest) || !holds(a.weight) || !holds(a.pullWeight) || !holds(a.skinBlend) ||
        !holds(a.attachNormal) || !holds(a.refFrame) || !holds(a.level) ||
        !holds(a.tetherLength) || !holds(a.parent) || !holds(a.tetherRoot) ||
        !holds(a.frameNeighbour) || !holds(a.skinWeights) || !holds(a.skinBones) ||
        !holds(a.outputMap)) {
        return false;
    }
    const auto particle = [np](i32 i) { return i >= 0 && i < np; };
    const auto particleOrNone = [np](i32 i) { return i >= -1 && i < np; };
    for (i32 i = 0; i < np; ++i) {
        if (!particleOrNone(a.parent[i]) || !particleOrNone(a.tetherRoot[i]) ||
            !particle(a.frameNeighbour[i])) {
            return false;
        }
    }
    for (const auto& t : a.triangles) {
        if (!particle(t[0]) || !particle(t[1]) || !particle(t[2])) {
            return false;
        }
    }
    for (const auto& t : a.bendTriangles) {
        if (!particle(t[0]) || !particle(t[1]) || !particle(t[2])) {
            return false;
        }
    }
    if (!a.windDensity.empty() && !holds(a.windDensity)) {
        return false;
    }
    if (a.bendWeights.size() < a.bendTriangles.size() || a.restLength.size() < a.pairs.size()) {
        return false;
    }
    for (const auto& p : a.pairs) {
        if (!particle(p[0]) || !particle(p[1])) {
            return false;
        }
    }
    for (const auto& phase : a.phases) {
        for (const ClothBatch& b : phase) {
            // The solver runs whole quads from `start`, so the last one must be readable too.
            const size_t quads = b.end > b.start ? (b.end - b.start + 3u) / 4u : 0u;
            if (b.start + 4u * quads > a.pairs.size()) {
                return false;
            }
        }
    }
    const i32 bones = static_cast<i32>(a.bind.size());
    for (const i16 b : a.boneMap) {
        if (b < -1 || b >= bones) {
            return false;
        }
    }
    if (!a.boneMap.empty()) {
        for (i32 i = 0; i < np; ++i) {
            for (const i16 b : a.skinBones[i]) {
                if (b < 0 || b >= bones) {
                    return false;
                }
            }
        }
    }
    const i32 skeleton = static_cast<i32>(a.boneMap.size());
    for (const ClothCapsuleDef& c : a.capsules) {
        if (c.bone < -1 || (skeleton > 0 && c.bone >= skeleton)) {
            return false;
        }
    }
    for (const ClothPlaneDef& p : a.planes) {
        if (p.bone < -1 || (skeleton > 0 && p.bone >= skeleton)) {
            return false;
        }
    }
    if (a.lutLevels > 0) {
        for (i32 i = a.firstSimulated; i < n; ++i) {
            if (a.level[i] < 0 || a.level[i] > a.lutLevels) {
                return false;
            }
        }
    }
    return true;
}

bool Cloth::Create(const ClothAsset& asset, const ClothSqt& world, const ClothSqt* bones,
                   const ClothParams& params) {
    if (!ValidClothAsset(asset) || (bones == nullptr && !asset.boneMap.empty())) {
        asset_ = ClothAsset{};
        return false;
    }
    asset_ = asset;
    const i32 n = asset_.count;
    const i32 np = asset_.padded;
    const auto sized = [np](auto& v, const auto& value) { v.assign(np, value); };
    sized(pos_, Vec4{});
    sized(prev_, Vec4{});
    sized(start_, Vec4{});
    sized(vel_, Vec4{});
    sized(vel2_, Vec4{});
    sized(normals_, Vec4{1.0f, 0.0f, 0.0f, 0.0f});
    sized(skin_, Vec4{});
    sized(outNormals_, Vec4{});
    sized(attachAnchor_, Vec4{});
    sized(attachNormal_, Vec4{1.0f, 0.0f, 0.0f, 0.0f});
    sized(simFrames_, kIdentityFrame);
    sized(outFrames_, ClothFrame{});
    for (i32 i = 0; i < n; ++i) {
        pos_[i] = prev_[i] = start_[i] = attachAnchor_[i] = asset_.rest[i];
        normals_[i] = attachNormal_[i] = Vec4{};
    }
    worldPrev_ = worldCur_ = world;
    worldSnap_ = ClothSqt{Vec4{}, Vec4{}, Vec4{}};

    const size_t boneCount = asset_.bind.size();
    bonePrev_.assign(boneCount, ClothSqt{Vec4{}, Vec4{}, Vec4{}});
    boneCur_ = bonePrev_;
    motion_.assign(boneCount, ClothFrame{});
    skinMats_.assign(boneCount, ClothFrame{});
    for (size_t i = 0; i < asset_.boneMap.size(); ++i) {
        const i16 b = asset_.boneMap[i];
        if (b == -1) {
            continue;
        }
        bonePrev_[b] = boneCur_[b] = bones[i];
        bonePrev_[b].scale = Max(bonePrev_[b].scale, Sp(kScaleFloor));
        boneCur_[b].scale = Max(boneCur_[b].scale, Sp(kScaleFloor));
        motion_[b] = kIdentityFrame;
        skinMats_[b] = DeltaMatrix(asset_.bind[b], boneCur_[b]);
    }

    // Create places the cooked colliders through the WORLD transform, where every step
    // keeps them in cloth space; the first step rolls these into "previous".
    const ClothSqt& w = worldPrev_;
    // D4 tests the bone map's pointer: with no map every collider bone resolves to -1.
    const i16* boneMap = asset_.boneMap.empty() ? nullptr : asset_.boneMap.data();
    capsules_.assign(asset_.capsules.size(), Capsule{});
    for (size_t k = 0; k < capsules_.size(); ++k) {
        Capsule& c = capsules_[k];
        InitCapsule(c, asset_.capsules[k], boneMap);
        Vec4 p, q, s;
        if (c.bone == -1) {
            s = w.scale * kOnes;
            p = QRot(w.rotation, w.scale * c.localPosition) + w.position;
            q = QMul(w.rotation, c.localRotation);
        } else {
            const ClothSqt& x = bonePrev_[c.bone];
            const Vec4 bp = (QRot(x.rotation, x.scale * c.localPosition) + x.position) *
                            w.scale;
            p = QRot(w.rotation, bp) + w.position;
            q = QMul(w.rotation, QMul(x.rotation, c.localRotation));
            s = (x.scale * kOnes) * w.scale;
        }
        c.prevPosition = c.position = p;
        c.prevRotation = c.rotation = q;
        c.prevScale = c.scale = s;
        c.prevMatrix = c.matrix = PoseMatrix(q, s, p);
        c.inverse = Inverse(c.matrix);
    }
    planes_.assign(asset_.planes.size(), Plane{});
    for (size_t k = 0; k < planes_.size(); ++k) {
        Plane& pl = planes_[k];
        const ClothPlaneDef& def = asset_.planes[k];
        pl.origin = def.origin;
        pl.localRotation = def.rotation;
        pl.push = def.push;
        pl.friction = def.friction;
        pl.bone = (boneMap == nullptr || def.bone == -1) ? i16{-1} : boneMap[def.bone];
        if (pl.bone == -1) {
            pl.position = w.position;
            pl.rotation = w.rotation;
            pl.scale = w.scale;
        } else {
            const ClothSqt& x = bonePrev_[pl.bone];
            pl.position = QRot(w.rotation, w.scale * x.position) + w.position;
            pl.rotation = QMul(w.rotation, x.rotation);
            pl.scale = w.scale * x.scale;
        }
        pl.prevPosition = pl.position;
        pl.prevRotation = pl.rotation;
        pl.prevScale = pl.scale;
    }
    worldCapsules_.clear();
    worldPlanes_.clear();
    globalWind_ = Vec4{};
    dt_ = 1.0f / 60.0f;
    invDt_ = 60.0f;
    frameCount_ = 0;
    SetParams(params);

    // The broadphase margin: the longest rest length among the last two phases' pairs.
    maxRest_ = 0.0f;
    for (i32 phase : {2, 3}) {
        for (const ClothBatch& b : asset_.phases[phase]) {
            for (u32 j = b.start; j < b.end; ++j) {
                const auto& pr = asset_.pairs[j];
                if (pr[0] < n && pr[1] < n && asset_.restLength[j] > maxRest_) {
                    maxRest_ = asset_.restLength[j];
                }
            }
        }
    }
    collideScale_ = 1.0f;
    forceTeleport_ = false;
    skipPlanes_ = false;
    BuildOutputFrames(Vec4{}, false);
    return true;
}

void Cloth::SetParams(const ClothParams& params) {
    params_ = params;
    const i32 levels = asset_.lutLevels;
    const f32 inv = levels > 0 ? 1.0f / static_cast<f32>(levels) : 0.0f;
    lut_.assign(static_cast<size_t>(levels < 0 ? 0 : levels) + 1, 0.0f);
    for (i32 i = 0; i <= levels; ++i) {
        lut_[i] = std::pow(static_cast<f32>(i) * inv, params_.lutExponent) * params_.lutScale;
    }
}

void Cloth::SetWind(const Vec4& local, const Vec4& global) {
    params_.localWind = local;
    globalWind_ = global;
}

// -- frame roll ------------------------------------------------------------------------------

void Cloth::RollBones(const ClothSqt* bones) {
    for (size_t i = 0; i < asset_.boneMap.size(); ++i) {
        const i16 b = asset_.boneMap[i];
        if (b == -1) {
            continue;
        }
        bonePrev_[b] = boneCur_[b];
        boneCur_[b] = bones[i];
        bonePrev_[b].scale = Max(bonePrev_[b].scale, Sp(kScaleFloor));
        boneCur_[b].scale = Max(boneCur_[b].scale, Sp(kScaleFloor));
        motion_[b] = DeltaMatrix(bonePrev_[b], boneCur_[b]);
        skinMats_[b] = DeltaMatrix(asset_.bind[b], boneCur_[b]);
    }
}

/// Places every cooked capsule on its bone (cloth space). `rollPrevious` first moves the
/// current pose into the previous one, as a step does; otherwise both ends get the new pose.
void Cloth::PlaceCapsules(const ClothSqt* bones, bool rollPrevious) {
    for (Capsule& c : capsules_) {
        if (rollPrevious) {
            c.prevPosition = c.position;
            c.prevRotation = c.rotation;
            c.prevScale = c.scale;
            c.prevMatrix = c.matrix;
        }
        Vec4 s;
        if (c.bone == -1) {
            c.position = c.localPosition;
            c.rotation = c.localRotation;
            s = kOnes;
        } else {
            const ClothSqt& b = bones[c.bone];
            s = b.scale * kOnes;
            c.position = QRot(b.rotation, b.scale * c.localPosition) + b.position;
            c.rotation = QMul(b.rotation, c.localRotation);
        }
        c.scale = s;
        c.matrix = PoseMatrix(c.rotation, s, c.position);
        if (!rollPrevious) {
            c.prevPosition = c.position;
            c.prevRotation = c.rotation;
            c.prevScale = c.scale;
            c.prevMatrix = c.matrix;
        }
        c.inverse = Inverse(c.matrix);
    }
}

void Cloth::PlacePlanes(const ClothSqt* bones, bool rollPrevious) {
    for (Plane& p : planes_) {
        if (rollPrevious) {
            p.prevPosition = p.position;
            p.prevRotation = p.rotation;
            p.prevScale = p.scale;
        }
        if (p.bone == -1) {
            p.position = Vec4{};
            p.rotation = kQuatIdentity;
            p.scale = kOnes;
        } else {
            p.position = bones[p.bone].position;
            p.rotation = bones[p.bone].rotation;
            p.scale = bones[p.bone].scale;
        }
        if (!rollPrevious) {
            p.prevPosition = p.position;
            p.prevRotation = p.rotation;
            p.prevScale = p.scale;
        }
    }
}

void Cloth::StageWorldColliders(const ClothStepInput& input) {
    const Vec4 cq = Conj(worldCur_.rotation);
    const Vec4 origin = worldCur_.position;
    const auto toLocal = [&](const Vec4& p) {
        return QRot(cq, p - origin) * Div(kOnes, worldCur_.scale);
    };
    // Every lane a slot is read by is rewritten here, so whether resize kept or reset a slot
    // never matters (D4's ResizeExtraCapsules differs from resize on both).
    worldCapsules_.resize(input.capsules != nullptr ? input.capsuleCount : 0);
    for (size_t i = 0; i < worldCapsules_.size(); ++i) {
        const ClothWorldCapsule& src = input.capsules[i];
        Capsule& c = worldCapsules_[i];
        ClothCapsuleDef def;
        def.radius0 = def.radius1 = src.radius;
        def.length = src.length;
        def.friction = 0.1f;
        def.bone = 0;
        def.mode = 4;
        InitCapsule(c, def, nullptr);
        c.prevPosition = toLocal(src.prevPosition);
        c.prevRotation = QMul(cq, src.prevRotation);
        c.prevScale = kOnes * Div(kOnes, worldCur_.scale);
        c.position = toLocal(src.position);
        c.rotation = QMul(cq, src.rotation);
        c.scale = Div(kOnes, worldCur_.scale) * kOnes;
        c.prevMatrix = PoseMatrix(c.prevRotation, c.prevScale, c.prevPosition);
        c.matrix = PoseMatrix(c.rotation, c.scale, c.position);
        c.inverse = Transpose(c.matrix);
    }
    worldPlanes_.resize(input.planes != nullptr ? input.planeCount : 0);
    for (size_t i = 0; i < worldPlanes_.size(); ++i) {
        const ClothWorldPlane& src = input.planes[i];
        Plane& p = worldPlanes_[i];
        p.origin = Vec4{};
        p.localRotation = kQuatIdentity;
        p.push = 1.0f;
        p.friction = 0.1f;
        p.bone = -1;
        p.prevPosition = toLocal(src.prevPosition);
        p.prevRotation = QMul(cq, src.prevRotation);
        p.prevScale = kOnes * Div(kOnes, worldCur_.scale);
        p.position = toLocal(src.position);
        p.rotation = QMul(cq, src.rotation);
        p.scale = kOnes * Div(kOnes, worldCur_.scale);
    }
}

// -- the step ----------------------------------------------------------------------------------

Vec4 Cloth::SkinPoint(i32 i, const Vec4& p, const Vector<ClothFrame>& mats) const {
    const auto& idx = asset_.skinBones[i];
    const Vec4& w = asset_.skinWeights[i];
    Vec4 t[4];
    for (i32 j = 0; j < 4; ++j) {
        const ClothFrame& m = mats[idx[j]];
        t[j] = ((Sp(p.x) * m[0] + m[3]) + Sp(p.y) * m[1]) + Sp(p.z) * m[2];
    }
    return ((((t[0] * Sp(w.x)) + Vec4{}) + t[1] * Sp(w.y)) + t[2] * Sp(w.z)) + t[3] * Sp(w.w);
}

std::array<f32, 5> Cloth::Stiffnesses() const {
    const f32 e = dt_ / params_.referenceDt;
    const auto map = [e](f32 k) { return 1.0f - std::pow(1.0f - Clamp01(k), e); };
    return {map(params_.stiffness0), map(params_.stiffness1), map(params_.stiffness2),
            map(params_.stiffness3), map(params_.tetherStiffness)};
}

void Cloth::Iterate(const std::array<f32, 5>& k) {
    for (i32 it = 0; it < params_.iterations; ++it) {
        DistancePhase(asset_.phases[0], k[0]);
        if (params_.mode == 0) {
            DistancePhase(asset_.phases[1], k[1]);
        } else if (params_.mode == 1) {
            Bend(k[1]);
        }
        DistancePhase(asset_.phases[2], k[2]);
        DistancePhase(asset_.phases[3], k[3]);
    }
    Tethers(k[4]);
    Attachments();
}

void Cloth::Step(const ClothStepInput& input) {
    if (input.bones == nullptr && !asset_.boneMap.empty()) {
        return;  // a skinned cloth cannot step without its bones
    }
    if (input.capsuleCount < 0 || input.planeCount < 0) {
        return;  // refused, as the C API's CountOk does, before a resize to size_t(-1)
    }
    if (input.kinematic) {
        Kinematic(input);
        return;
    }
    const f32 smoothed = ((input.dt - dt_) * 0.05f) + dt_;
    dt_ = smoothed;
    f32 dt = kMinDt;
    if (smoothed >= kMinDt) {
        dt = smoothed <= kMaxDt ? smoothed : kMaxDt;
    }
    ++frameCount_;
    invDt_ = 1.0f / dt;
    dt_ = dt;

    if (!params_.frozenFrame) {
        worldPrev_ = worldCur_;
        worldCur_.position = input.world.position;
        worldCur_.rotation = input.world.rotation;
        worldCur_.scale = Max(input.world.scale, Sp(kScaleFloor));
        RollBones(input.bones);
        PlaceCapsules(boneCur_.data(), true);
        PlacePlanes(boneCur_.data(), true);
    }
    StageWorldColliders(input);

    const i32 first = asset_.firstSimulated;
    const i32 n = asset_.count;
    for (i32 i = first; i < n; ++i) {
        prev_[i] = pos_[i];
    }
    const f32 idt = SafeInv(dt_);
    bool hard = false;
    if (params_.frozenFrame) {
        worldSnap_ = worldCur_;
    } else {
        hard = PreSolve(input.blend);
    }

    if (0.001f > input.blend) {
        const f32 w = Max(0.0f, Min(params_.skinBlend, 1.0f));
        if (0.0f < w || input.perParticleBlend) {
            Skin();
            BuildOutputFrames(Sp(w), input.perParticleBlend);
        } else {
            BuildOutputFrames(Vec4{}, false);
        }
        return;
    }

    if (!hard) {
        Vec4 wind = QRot(params_.windRotation, params_.localWind);
        // D4 reads any wind bone but -1; one outside the host's array is skipped here.
        if (params_.windBone >= 0 && input.bones != nullptr &&
            (input.boneCount < 0 || params_.windBone < input.boneCount)) {
            wind = QRot(input.bones[params_.windBone].rotation, wind);
        }
        Wind(wind);
    }

    // Integrate in the moving frame: carry last frame's local positions into this frame's
    // cloth space (the snapshot frame PreSolve chose), then semi-implicit Euler.
    const f32 damp = std::exp(-(dt_ * params_.drag));
    const Vec4 cq = Conj(worldCur_.rotation);
    const auto r = QMat(QMul(cq, worldSnap_.rotation));
    const Vec4 tr = QRot(cq, worldCur_.position - worldSnap_.position);
    const Vec4 gl = QRot(cq, Sp(dt_) * params_.gravity);
    for (i32 i = first; i < n; ++i) {
        if (!Active(asset_.weight[i])) {
            continue;
        }
        const Vec4 p = pos_[i];
        const Vec4 v = vel_[i] * Sp(damp);
        start_[i] = p;
        const Vec4 nv = ((Sp(v.y) * r[1] + Sp(v.x) * r[0]) + Sp(v.z) * r[2]) + gl;
        pos_[i] = (MulRows(r, p) - tr) + nv * Sp(dt_);
        vel_[i] = nv;
    }

    f32 pullB = input.pullFrequencyB;
    if (!(pullB >= 0.0f)) {
        pullB = params_.pullFrequencyB;
    }
    f32 blendArg = input.skinBlend;
    if (!(blendArg >= 0.0f)) {
        blendArg = params_.skinBlend;
    }
    const f32 skinW = Max(0.0f, Min(blendArg, 1.0f));
    // comiss/jbe, then comiss/jnb (0x141A49B9B-0x141A49BAC): a NaN A counts as on and a NaN B
    // as off. Only whether Skin runs depends on it; RestPull tests both again.
    const bool pull = !(kEps > params_.pullFrequencyA) || pullB >= kEps;
    const bool doSkin = input.perParticleBlend || 0.0f < skinW;
    if (pull || doSkin) {
        Skin();
        if (pull) {
            RestPull(params_.pullFrequencyA, pullB, params_.pullDamping);
        }
    }

    Iterate(Stiffnesses());
    if (params_.heightField) {
        CollideHeightField(input.heightField, hard);
    }
    Collide(hard);

    // Velocities from the step's displacement: +vel in the snapshot frame, vel2 across the
    // true previous -> current world frame.
    auto s = QMat(QMul(cq, worldPrev_.rotation));
    Vec4 pt = QRot(cq, worldCur_.position - worldPrev_.position);
    if (hard) {
        s = r;
        pt = tr;
    }
    for (i32 i = first; i < n; ++i) {
        if (!Active(asset_.weight[i])) {
            continue;
        }
        Vec4 p = pos_[i];
        if (NotFinite3(p) || kHugeSquared < Dot3(p, p)) {
            // Reset to the rest pose -- placed in WORLD space, as the engine does.
            p = QRot(worldCur_.rotation, asset_.rest[i] * worldCur_.scale) +
                worldCur_.position;
            pos_[i] = p;
        }
        const Vec4 q = start_[i];
        vel_[i] = ((p + tr) - MulRows(r, q)) * Sp(idt);
        const Vec4 o = prev_[i];
        vel2_[i] = ((p + pt) - ((Sp(o.y) * s[1] + Sp(o.x) * s[0]) + Sp(o.z) * s[2])) * Sp(idt);
        pos_[i] = ((p - start_[i]) * Sp(input.blend)) + start_[i];
    }
    BuildOutputFrames(Sp(skinW), input.perParticleBlend);
}

bool Cloth::PreSolve(f32 blend) {
    const i32 first = asset_.firstSimulated;
    const i32 n = asset_.count;
    const bool skinned = !asset_.boneMap.empty();
    f32 jump = 0.0f;
    if (skinned) {
        // Kinematic particles follow their bones; the largest jump feeds the teleport test.
        for (i32 i = 0; i < n; ++i) {
            if (!(asset_.weight[i] <= 0.0f)) {
                continue;
            }
            const Vec4 old = pos_[i];
            const Vec4 nw = SkinPoint(i, asset_.rest[i], skinMats_);
            pos_[i] = nw;
            const Vec4 d = nw - old;
            jump = Max(jump, Dot3(d, d));
        }
    }
    // ucomiss: a NaN parameter compares equal to zero here.
    const auto zero = [](f32 v) { return v == 0.0f || std::isnan(v); };
    if (zero(params_.teleportFrame) && zero(params_.teleportParent) && !forceTeleport_) {
        worldSnap_ = worldPrev_;
        return false;
    }

    const auto stopAll = [&] {
        for (i32 i = first; i < n; ++i) {
            vel_[i] = Vec4{};
            vel2_[i] = Vec4{};
        }
    };
    bool hard = false;
    const Vec4 d = worldCur_.position - worldPrev_.position;
    if (forceTeleport_ || 0.5f < Dot3(d, d)) {
        worldSnap_ = worldCur_;
        stopAll();
        hard = true;
    } else {
        const f32 f = ((params_.teleportFrame - 1.0f) * blend) + 1.0f;
        worldSnap_.position = (d * Sp(f)) + worldPrev_.position;
        worldSnap_.rotation = NLerp(worldPrev_.rotation, worldCur_.rotation, f);
        worldSnap_.scale = ((worldCur_.scale - worldPrev_.scale) * Sp(f)) + worldPrev_.scale;
    }
    f32 g = 1.0f;
    if (forceTeleport_ || 0.5f < jump) {
        stopAll();
        hard = true;
    } else {
        g = ((params_.teleportParent - 1.0f) * blend) + 1.0f;
    }
    if (skinned) {
        // Simulated particles ride along with their root's bones, fully on a teleport.
        for (i32 i = first; i < n; ++i) {
            const i16 root = asset_.tetherRoot[i];
            if (!Active(asset_.weight[i]) || root == -1 || root == i) {
                continue;
            }
            const Vec4 t = SkinPoint(root, pos_[i], motion_);
            if (hard) {
                pos_[i] = t;
                prev_[i] = t;
            } else {
                pos_[i] = ((t - pos_[i]) * Sp(g)) + pos_[i];
            }
        }
    }
    forceTeleport_ = false;
    return hard;
}

void Cloth::Wind(const Vec4& windLocal) {
    const bool run = params_.windGain > 0.0f || !(0.0f >= params_.aeroVelocity) ||
                     Dot3(windLocal, windLocal) != 0.0f;
    if (!run) {
        return;
    }
    const Vec4 flow = (QRot(Conj(worldCur_.rotation), globalWind_) * Sp(params_.windGain)) +
                      windLocal;
    const Vec4 k = Sp(0.6125f / asset_.density) * Sp(dt_);
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        if (!Active(asset_.weight[i])) {
            continue;
        }
        const Vec4 v = vel_[i];
        const f32 vv = Dot3(v, v);
        const Vec4 vc = 16.0f < vv ? (Sp(1.0f / std::sqrt(vv)) * v) * Sp(4.0f) : v;
        const Vec4 rel = (vc * Sp(params_.aeroVelocity)) - flow;
        const f32 r2 = Dot3(rel, rel);
        if (r2 < kTiny) {
            continue;
        }
        const f32 y = Rsqrt(r2);
        const Vec4 dir = Sp(((0.5f - (y * y) * (0.5f * r2)) * y) + y) * rel;
        const Vec4& nrm = normals_[i];
        const f32 dn = Dot3(nrm, dir);
        const Vec4 ns = 0.0f < dn ? nrm : -nrm;
        const Vec4 cv = S(S(dir) * ns - S(ns) * dir);
        const Vec4 e = S(cv * S(dir) - S(cv) * dir);
        const Vec4 ki = asset_.windDensity.empty() || !(asset_.windDensity[i] > 0.0f)
                            ? k
                            : Sp(0.6125f / asset_.windDensity[i]) * Sp(dt_);
        vel_[i] = (((e * Sp(params_.lift)) - dir) * (Sp(std::fabs(dn)) * (Sp(r2) * ki))) + v;
    }
}

void Cloth::Skin() {
    const bool skinned = !asset_.boneMap.empty();
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        skin_[i] = skinned ? SkinPoint(i, asset_.rest[i], skinMats_) : asset_.rest[i];
    }
}

void Cloth::RestPull(f32 frequencyA, f32 frequencyB, f32 damping) {
    // comiss/jnb, comiss/jb (0x141A450FF-0x141A4510A): a NaN frequency counts as off, so the
    // pull never runs with one.
    if (!(frequencyA >= kEps || frequencyB >= kEps)) {
        return;
    }
    if (dt_ == 0.0f || std::isnan(dt_)) {
        return;
    }
    // An implicit spring-damper toward the skinned pose, capped at a quarter of the step rate.
    const f32 cap = invDt_ * 0.25f;
    const f32 wa = Min(cap, frequencyA) * kTwoPi;
    const f32 wb = Min(cap, frequencyB) * kTwoPi;
    const f32 z2 = damping + damping;
    const Vec4 dt = Sp(dt_);
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        if (!Active(asset_.weight[i])) {
            continue;
        }
        const f32 w = asset_.pullWeight[i] * wb + wa;
        const f32 k = (w * w) * dt_;
        const f32 r = Rcp((((w * z2) + k) * dt_) + 1.0f);
        const Vec4& v = vel_[i];
        pos_[i] = ((((Sp(r) * v) - ((pos_[i] - skin_[i]) * Sp(k * r))) - v) * dt) + pos_[i];
    }
}

// -- constraints -----------------------------------------------------------------------------

void Cloth::DistancePhase(const Vector<ClothBatch>& batches, f32 stiffness) {
    for (const ClothBatch& b : batches) {
        for (i32 k = b.start; k < b.end; k += 4) {
            // A quad reads every endpoint before it writes any; a repeated index keeps the
            // later lane's write.
            Vec4 pi[4], pj[4], e[4];
            f32 a[4], bw[4];
            i16 ii[4], jj[4];
            for (i32 l = 0; l < 4; ++l) {
                ii[l] = asset_.pairs[k + l][0];
                jj[l] = asset_.pairs[k + l][1];
                pi[l] = pos_[ii[l]];
                pj[l] = pos_[jj[l]];
            }
            for (i32 l = 0; l < 4; ++l) {
                e[l] = pj[l] - pi[l];
                const f32 d2 = ((e[l].x * e[l].x + e[l].y * e[l].y) + e[l].z * e[l].z) + kEps;
                const f32 r = Rsqrt(d2);
                const f32 s = stiffness - r * (stiffness * asset_.restLength[k + l]);
                const f32 wi = asset_.weight[ii[l]];
                const f32 wj = asset_.weight[jj[l]];
                const f32 q = Rcp(wj + wi);
                a[l] = (s * wj) * q;
                bw[l] = (s * wi) * q;
            }
            for (i32 l = 0; l < 4; ++l) {
                pos_[ii[l]] = Sp(bw[l]) * e[l] + pi[l];
                pos_[jj[l]] = pj[l] - Sp(a[l]) * e[l];
            }
        }
    }
}

void Cloth::Bend(f32 stiffness) {
    for (size_t t = 0; t < asset_.bendTriangles.size(); ++t) {
        const auto& tri = asset_.bendTriangles[t];
        const auto& w = asset_.bendWeights[t];
        const Vec4 pb = pos_[tri[1]];
        const Vec4 pc = pos_[tri[2]];
        const Vec4 centre = ((pb + pos_[tri[0]]) + pc) * Sp(0.33333334f);
        const Vec4 d = (pc - centre) * Sp(stiffness);
        pos_[tri[0]] = Sp(w[0]) * d + pos_[tri[0]];
        pos_[tri[1]] = Sp(w[1]) * d + pb;
        pos_[tri[2]] = Sp(w[2]) * d + pc;
    }
}

void Cloth::Tethers(f32 stiffness) {
    if (!(stiffness >= kEps)) {
        return;
    }
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        const i16 root = asset_.tetherRoot[i];
        if (root == -1) {
            continue;
        }
        const f32 limit = asset_.tetherLength[i];
        const Vec4 p = pos_[i];
        const Vec4 pr = pos_[root];
        const Vec4 e = p - pr;
        const f32 d2 = Dot3(e, e);
        if (!(d2 > kTiny) || !(limit * limit < d2)) {
            continue;
        }
        f32 r = Rsqrt(d2);
        r = ((0.5f - (r * r) * (0.5f * d2)) * r) + r;
        const Vec4 target = ((Sp(r) * e) * Sp(limit)) + pr;
        pos_[i] = (target - p) * Sp(stiffness) + p;
    }
}

void Cloth::Attachments() {
    const f32 k = params_.attachStiffness;
    if (!(k >= kEps) && asset_.lutLevels > 0) {
        return;
    }
    const f32 negK = -Max(0.0f, Min(k, 1.0f));
    const bool skinned = !asset_.boneMap.empty();
    // With lutLevels <= 0 the levels (also the collider batching key) are not checked, and D4
    // reads past its one-entry table; clamped, every level reads lut_[0] (V6).
    const i32 top = static_cast<i32>(lut_.size()) - 1;
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        if (!Active(asset_.weight[i])) {
            continue;
        }
        const i32 level = asset_.level[i];
        const f32 off = lut_[level < 0 ? 0 : (level > top ? top : level)];
        Vec4 anchor = asset_.rest[i];
        Vec4 nrm = asset_.attachNormal[i];
        if (skinned) {
            const auto& idx = asset_.skinBones[i];
            const Vec4& w = asset_.skinWeights[i];
            Vec4 t[4], m[4];
            for (i32 j = 0; j < 4; ++j) {
                const ClothFrame& mat = skinMats_[idx[j]];
                t[j] = ((mat[0] * Sp(anchor.x) + mat[3]) + mat[1] * Sp(anchor.y)) +
                       mat[2] * Sp(anchor.z);
                m[j] = ((mat[1] * Sp(nrm.y)) + (mat[0] * Sp(nrm.x))) + mat[2] * Sp(nrm.z);
            }
            anchor = ((((t[0] * Sp(w.x)) + Vec4{}) + t[1] * Sp(w.y)) + t[2] * Sp(w.z)) +
                     t[3] * Sp(w.w);
            const Vec4 nn = ((((m[0] * Sp(w.x)) + Vec4{}) + m[1] * Sp(w.y)) + m[2] * Sp(w.z)) +
                            m[3] * Sp(w.w);
            nrm = Sp(Rsqrt(Dot3(nn, nn) + kEps)) * nn;
        }
        const Vec4 v = (pos_[i] - anchor) * nrm;
        const f32 d = (v.x + v.y) + v.z;
        const f32 x = (d - off) * negK;
        pos_[i] = Sp(Max(0.0f, x)) * nrm + pos_[i];
        attachAnchor_[i] = anchor;
        attachNormal_[i] = nrm;
    }
}

// -- collision -------------------------------------------------------------------------------

void Cloth::Collide(bool hard) {
    if (!params_.collide) {
        return;
    }
    const Vec4 friction = hard ? Vec4{} : Sp(collideScale_ * params_.frictionScale);
    for (Capsule& c : worldCapsules_) {
        CollideCapsule(c, 1, 0.005f, friction);
    }
    for (Capsule& c : capsules_) {
        i32 mode = params_.capsuleMode;
        if (mode < 1 || mode > 3) {
            mode = c.mode;
        }
        const f32 margin = mode == 1 ? 0.005f : mode == 2 ? 0.5f * maxRest_ : 0.1f * maxRest_;
        CollideCapsule(c, mode, margin, friction);
    }
    for (const Plane& p : worldPlanes_) {
        CollidePlane(p, friction, true);
    }
    if (!skipPlanes_) {
        for (const Plane& p : planes_) {
            CollidePlane(p, friction, false);
        }
    }
}

void Cloth::CollideCapsule(Capsule& c, i32 mode, f32 margin, const Vec4& friction) {
    const Vec4 sc = c.shapeScale * c.scale;
    const f32 ms = Max(Max(sc.x, sc.y), sc.z);
    const f32 r0 = c.shape.x;
    const f32 r1 = c.shape.y;
    const f32 h = c.shape.z;
    const f32 rad = Max(r0 * ms, r1 * ms) + margin;
    const Vec4 axis = QRot(c.rotation, Vec4{1.0f, 0.0f, 0.0f, 0.0f});
    const Vec4 hv = Sp(h * sc.x) * axis;
    const Vec4 a = c.position - hv;
    const Vec4 b = c.position + hv;
    c.boundsMin = Min(a, b) - Sp(rad);
    c.boundsMax = Max(a, b) + Sp(rad);

    const f32 sine = c.taper.x;
    const f32 tangent = c.taper.y;
    const f32 mu = c.shape.w * friction.x;
    const auto toLocal = [&](const Vec4& p) {
        const ClothFrame& m = c.inverse;
        return (((m[0] * Sp(p.x) + m[1] * Sp(p.y)) + m[2] * Sp(p.z)) + m[3]) *
               c.inverseShapeScale;
    };
    const auto axisParam = [&](f32 x, f32 yz2) {
        return Max(-h, Min(((Rsqrt(yz2 + kEps) * yz2) * tangent) + x, h));
    };
    const auto radiusAt = [&](f32 t) { return sine * (t + h) + r0; };
    const auto transform = [](const ClothFrame& m, const Vec4& u) {
        return ((m[0] * Sp(u.x) + m[1] * Sp(u.y)) + m[2] * Sp(u.z)) + m[3];
    };

    const auto run = [&](const i32 (&idx)[4]) {
        Vec4 p[4], pp[4], guide[4];
        for (i32 l = 0; l < 4; ++l) {
            p[l] = pos_[idx[l]];
            pp[l] = prev_[idx[l]];
            const i16 par = asset_.parent[idx[l]];
            guide[l] = mode == 1 || par == -1 ? p[l] : pos_[par];
        }
        Vec4 local[4], nrm[4];
        f32 depth[4];
        bool any = false;
        for (i32 l = 0; l < 4; ++l) {
            const Vec4 lp = toLocal(p[l]);
            const Vec4 g = mode == 1 ? lp : toLocal(guide[l]);
            const f32 yz2 = g.z * g.z + g.y * g.y;
            const f32 t = axisParam(g.x, yz2);
            const f32 dx = g.x - t;
            const f32 rq = Rsqrt((dx * dx + yz2) + kEps);
            nrm[l] = {rq * dx, rq * g.y, rq * g.z, 0.0f};
            const Vec4& nl = nrm[l];
            depth[l] = mode == 1 ? ((nl.x * dx + nl.y * g.y) + nl.z * g.z) - radiusAt(t)
                                 : (((lp.x - t) * nl.x + nl.y * lp.y) + nl.z * lp.z) -
                                       radiusAt(t);
            local[l] = lp;
            any = any || !(0.0f < depth[l]);
        }
        if (!any) {
            return;
        }
        Vec4 out[4];
        for (i32 l = 0; l < 4; ++l) {
            const Vec4& nl = nrm[l];
            const f32 d = Min(depth[l], 0.0f);
            Vec4 q{local[l].x - d * nl.x, local[l].y - d * nl.y, local[l].z - d * nl.z,
                   local[l].w};
            if (mode != 1 && mode != 2) {
                // Refine: back onto the surface, but never further than the first push.
                const f32 yz2 = q.z * q.z + q.y * q.y;
                const f32 t2 = axisParam(q.x, yz2);
                const f32 dx2 = q.x - t2;
                const f32 len2 = yz2 + dx2 * dx2;
                const f32 e = (Rsqrt(len2 + kEps) * len2) - radiusAt(t2);
                const f32 m = Min(e, -d);
                q = {q.x - m * nl.x, q.y - m * nl.y, q.z - m * nl.z, q.w};
            }
            const Vec4 u = q * c.shapeScale;
            const Vec4 cp = transform(c.matrix, u);
            const Vec4 delta = cp - p[l];
            const f32 rd = Rsqrt(((delta.y * delta.y + delta.x * delta.x) + delta.z * delta.z) +
                                 kEps);
            const Vec4 nn = Sp(rd) * delta;
            const Vec4 was = transform(c.prevMatrix, u);
            const Vec4 slip = was - pp[l];
            const f32 sd = (slip.y * nn.y + slip.x * nn.x) + slip.z * nn.z;
            const Vec4 tg = slip - Sp(sd) * nn;
            const f32 pen = (nn.y * delta.y + nn.x * delta.x) + nn.z * delta.z;
            const f32 k = Min(Rsqrt(((tg.y * tg.y + tg.x * tg.x) + tg.z * tg.z) + kEps) *
                                  (pen * mu),
                              1.0f);
            // The batch transposes back from x/y/z lanes, which leaves w a copy of z.
            const Vec4 r = cp - Sp(k) * tg;
            out[l] = Vec4{r.x, r.y, r.z, r.z};
        }
        for (i32 l = 0; l < 4; ++l) {
            pos_[idx[l]] = out[l];
        }
    };

    // Particles are batched four at a time in order, a batch closing early whenever the
    // level rises; a short batch repeats its first particle.
    i32 batch[4];
    i32 count = 0;
    i32 level = 1;
    const auto flush = [&] {
        for (i32 l = count; l < 4; ++l) {
            batch[l] = batch[0];
        }
        run(batch);
        count = 0;
    };
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        if (!Active(asset_.weight[i])) {
            continue;
        }
        const Vec4& p = pos_[i];
        const Vec4 lo = p - c.boundsMin;
        const Vec4 hi = c.boundsMax - p;
        if (SignBit(lo.x) || SignBit(hi.x) || SignBit(lo.y) || SignBit(hi.y) ||
            SignBit(lo.z) || SignBit(hi.z)) {
            continue;
        }
        const i32 li = asset_.level[i];
        if (li <= level) {
            batch[count++] = i;
            if (count == 4) {
                run(batch);
                count = 0;
            }
        } else {
            if (count > 0) {
                flush();
            }
            batch[0] = i;
            count = 1;
            level = li;
        }
    }
    if (count > 0) {
        flush();
    }
}

void Cloth::CollidePlane(const Plane& pl, const Vec4& friction, bool writeAlways) {
    const Vec4 origin = QRot(pl.rotation, pl.scale * pl.origin) + pl.position;
    const Vec4 nrm = QRot(pl.rotation, QRot(pl.localRotation, Vec4{0.0f, 0.0f, 1.0f, 0.0f}));
    const f32 limitScale = pl.friction * friction.x;
    const Vec4 inv = Div(kOnes, pl.scale);
    const Vec4 cq = Conj(pl.rotation);
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        if (!Active(asset_.weight[i])) {
            continue;
        }
        Vec4 p = pos_[i];
        const f32 d = Dot3(p - origin, nrm);
        if (d < 0.0f) {
            const f32 a = (-pl.push) * d;
            const Vec4 p1 = p + Sp(a) * nrm;
            // Where this contact sat on the plane last frame: friction acts on the slip
            // relative to the plane's own motion.
            const Vec4 lp = QRot(cq, p1 - pl.position) * inv;
            const Vec4 was = QRot(pl.prevRotation, lp * pl.prevScale) + pl.prevPosition;
            const Vec4 rel = (p1 - prev_[i]) - (p1 - was);
            const f32 sd = Dot3(rel, nrm);
            Vec4 tg = rel - Sp(sd) * nrm;
            const f32 len = std::sqrt(Dot3(tg, tg));
            const f32 lim = a * limitScale;
            if (lim <= len) {
                tg = tg * Sp(Min(SafeInv(len) * lim, 1.0f));
            }
            p = p1 - tg;
            pos_[i] = p;
        } else if (writeAlways) {
            pos_[i] = p;
        }
    }
}

void Cloth::CollideHeightField(const ClothHeightField* field, bool hard) {
    if (field == nullptr || field->heights == nullptr || field->countX < 1 ||
        field->countY < 1 || !(field->cellsPerUnit > 0.0f)) {
        return;
    }
    const f32 mu = field->friction * (hard ? 0.0f : 1.0f);
    const f32 cell = 1.0f / field->cellsPerUnit;
    const f32 maxX = static_cast<f32>(field->countX) - 1.0f;
    const f32 maxY = static_cast<f32>(field->countY) - 1.0f;
    const i32 nx = field->countX;
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        Vec4 p = pos_[i];
        const f32 gx = Max(0.0f, Min((p.x - field->origin.x) * field->cellsPerUnit, maxX));
        const f32 gy = Max(0.0f, Min((p.y - field->origin.y) * field->cellsPerUnit, maxY));
        if (!(gx >= 0.0f && gx <= maxX && gy >= 0.0f && gy <= maxY)) {
            continue;  // a non-finite particle: converting it to a cell would be undefined
        }
        const i32 x0 = static_cast<i32>(gx);
        const i32 y0 = static_cast<i32>(gy);
        const i32 x1 = x0 + 1 < nx - 1 ? x0 + 1 : nx - 1;
        const i32 y1 = y0 + 1 < field->countY - 1 ? y0 + 1 : field->countY - 1;
        const f32 fx = gx - static_cast<f32>(x0);
        const f32 fy = gy - static_cast<f32>(y0);
        const f32 h00 = field->heights[y0 * nx + x0];
        const f32 h10 = field->heights[y0 * nx + x1];
        const f32 h01 = field->heights[y1 * nx + x0];
        const f32 h11 = field->heights[y1 * nx + x1];
        const f32 hy0 = (h10 - h00) * fx + h00;
        const f32 hy1 = (h11 - h01) * fx + h01;
        const f32 hh = (hy1 - hy0) * fy + hy0;
        if (!(p.z < hh)) {
            pos_[i] = p;
            continue;
        }
        const Vec4 c00{0.0f, 0.0f, h00, 0.0f};
        const Vec4 c10{cell, 0.0f, h10, 0.0f};
        const Vec4 c01{0.0f, cell, h01, 0.0f};
        const Vec4 c11{cell, cell, h11, 0.0f};
        Vec4 ta, tb, tc;
        if (fy >= 0.5f) {
            if (fx >= 0.5f) {
                ta = c11, tb = c01, tc = c10;
            } else {
                ta = c01, tb = c00, tc = c11;
            }
        } else if (fx >= 0.5f) {
            ta = c10, tb = c11, tc = c00;
        } else {
            ta = c00, tb = c10, tc = c01;
        }
        Vec4 e1 = tb - ta;
        Vec4 e2 = tc - ta;
        e1 = e1 * Sp(1.0f / std::sqrt(Dot3(e1, e1)));
        e2 = e2 * Sp(1.0f / std::sqrt(Dot3(e2, e2)));
        const Vec4 nrm{e2.z * e1.y - e2.y * e1.z, e2.x * e1.z - e2.z * e1.x,
                       e2.y * e1.x - e2.x * e1.y, 0.0f};
        const Vec4 surface{p.x, p.y, hh, 0.0f};
        const f32 d = (0.0f - Dot3(surface, nrm)) + Dot3(nrm, p);
        if (d < 0.0f) {
            const f32 a = -1.0f * d;
            const f32 lim = a * mu;
            const Vec4 p1 = p + Sp(a) * nrm;
            const Vec4 rel = p1 - prev_[i];
            const f32 sd = Dot3(rel, nrm);
            Vec4 tg = rel - Sp(sd) * nrm;
            const f32 len = std::sqrt(Dot3(tg, tg));
            if (lim <= len) {
                tg = tg * Sp(Min(SafeInv(len) * lim, 1.0f));
            }
            p = p1 - tg;
        }
        pos_[i] = p;
    }
}

// -- output ----------------------------------------------------------------------------------

/// Per-particle frames from `positions`: N = the area-weighted vertex normal, T = the
/// direction to the frame neighbour with N removed, both refined once from rsqrt, B = N x T;
/// the output is the cooked reference frame applied to {T, B, N}.
void Cloth::FrameBasis(const Vector<Vec4>& positions, Vector<Vec4>& normals,
                       Vector<ClothFrame>& frames,
                       const Vector<Vec4>* framePositions) {
    for (i32 i = 0; i < asset_.count; ++i) {
        normals[i] = Vec4{};
    }
    const auto at = [&](i32 i) -> const Vec4& {
        return framePositions != nullptr ? (*framePositions)[i] : positions[i];
    };
    for (const auto& tri : asset_.triangles) {
        const Vec4 e1 = at(tri[2]) - at(tri[0]);
        const Vec4 e2 = at(tri[1]) - at(tri[0]);
        const Vec4 n{e1.z * e2.y - e2.z * e1.y, e1.x * e2.z - e2.x * e1.z,
                     e1.y * e2.x - e2.y * e1.x, e1.w * e2.w - e2.w * e1.w};
        normals[tri[0]] = normals[tri[0]] + n;
        normals[tri[1]] = normals[tri[1]] + n;
        normals[tri[2]] = normals[tri[2]] + n;
    }
    for (i32 i = 0; i < asset_.padded; ++i) {
        const Vec4 p = at(i);
        const Vec4 qn = at(asset_.frameNeighbour[i]);
        const Vec4& n = normals[i];
        const f32 d = (n.x * n.x + n.y * n.y) + n.z * n.z;
        const f32 y = Rsqrt(d);
        const f32 r = (0.5f - (y * y) * (0.5f * d)) * y + y;
        f32 nx = n.x * r;
        f32 ny = n.y * r;
        f32 nz = n.z * r;
        const f32 vx = qn.x - p.x;
        const f32 vy = qn.y - p.y;
        const f32 vz = qn.z - p.z;
        const f32 dt = (vx * nx + vy * ny) + vz * nz;
        f32 tx = vx - dt * nx;
        f32 ty = vy - dt * ny;
        f32 tz = vz - dt * nz;
        const f32 t2 = (tx * tx + ty * ty) + tz * tz;
        const f32 y2 = Rsqrt(t2);
        const f32 r2 = (0.5f - (y2 * y2) * (t2 * 0.5f)) * y2 + y2;
        if (kTiny < t2 && kTiny < d) {
            tx *= r2;
            ty *= r2;
            tz *= r2;
        } else {
            nx = 1.0f, ny = 0.0f, nz = 0.0f;
            tx = 0.0f, ty = 1.0f, tz = 0.0f;
        }
        const Vec4 tv{tx, ty, tz, tz};
        const Vec4 nv{nx, ny, nz, nz};
        const f32 bx = tz * ny - ty * nz;
        const f32 by = tx * nz - tz * nx;
        const f32 bz = ty * nx - tx * ny;
        const Vec4 bv{bx, by, bz, bz};
        const auto& ref = asset_.refFrame[i];
        ClothFrame& out = frames[i];
        for (i32 row = 0; row < 3; ++row) {
            out[row] = (Sp(ref[row].y) * bv + Sp(ref[row].x) * tv) + Sp(ref[row].z) * nv;
        }
        out[3] = p;
        normals[i] = nv;
    }
}

void Cloth::BuildOutputFrames(const Vec4& blend, bool perParticle) {
    FrameBasis(pos_, normals_, simFrames_, nullptr);
    const bool blended = perParticle || (0.0f < blend.x && 0.0f < blend.y &&
                                         0.0f < blend.z && 0.0f < blend.w);
    const i32 n = asset_.count;
    if (!blended) {
        for (i32 i = 0; i < n; ++i) {
            outFrames_[i] = simFrames_[i];
        }
        return;
    }
    // The host's pose: simulated particles pulled toward their skinned position, and the
    // frames rebuilt on that mesh.
    for (i32 i = 0; i < asset_.firstSimulated; ++i) {
        outFrames_[i][3] = pos_[i];
    }
    for (i32 i = asset_.firstSimulated; i < n; ++i) {
        Vec4 w = blend;
        if (perParticle) {
            w = Sp(Max(0.0f, Min(asset_.skinBlend[i], 1.0f)));
        }
        outFrames_[i][3] = ((kOnes - w) * pos_[i]) + (w * skin_[i]);
    }
    Vector<Vec4> points(asset_.padded);
    for (i32 i = 0; i < asset_.padded; ++i) {
        points[i] = outFrames_[i][3];
    }
    FrameBasis(points, outNormals_, outFrames_, nullptr);
}

// -- the alternate paths ---------------------------------------------------------------------

void Cloth::Kinematic(const ClothStepInput& input) {
    worldPrev_ = worldCur_ = input.world;
    for (size_t i = 0; i < asset_.boneMap.size(); ++i) {
        const i16 b = asset_.boneMap[i];
        if (b == -1) {
            continue;
        }
        bonePrev_[b] = boneCur_[b] = input.bones[i];
        bonePrev_[b].scale = Max(bonePrev_[b].scale, Sp(kScaleFloor));
        boneCur_[b].scale = Max(boneCur_[b].scale, Sp(kScaleFloor));
        motion_[b] = kIdentityFrame;
        skinMats_[b] = DeltaMatrix(asset_.bind[b], boneCur_[b]);
    }
    PlaceCapsules(bonePrev_.data(), false);
    PlacePlanes(bonePrev_.data(), false);
    const bool skinned = !asset_.boneMap.empty();
    for (i32 i = 0; i < asset_.count; ++i) {
        pos_[i] = skinned ? SkinPoint(i, asset_.rest[i], skinMats_) : asset_.rest[i];
        vel_[i] = Vec4{};
        vel2_[i] = Vec4{};
    }
    forceTeleport_ = false;
    BuildOutputFrames(Vec4{}, false);
}

i32 Cloth::Relax(const ClothRelaxInput& input) {
    if (input.steps <= 0 || (input.bones == nullptr && !asset_.boneMap.empty())) {
        return 0;
    }
    const i32 half = input.steps / 2;
    const f32 dt = input.dt >= 0.005f ? Min(input.dt, kMaxDt) : 0.005f;
    dt_ = dt;
    invDt_ = 1.0f / dt;
    const f32 invDt = 1.0f / dt;
    const std::array<f32, 5> k = Stiffnesses();
    const f32 damp = std::exp(-(dt * input.drag));
    const Vec4 g = QRot(Conj(input.world.rotation), Sp(dt) * params_.gravity);
    worldCur_ = {input.world.position, input.world.rotation,
                 Max(input.world.scale, Sp(kScaleFloor))};
    worldPrev_ = worldCur_;

    const i32 first = asset_.firstSimulated;
    const i32 n = asset_.count;
    for (i32 i = 0; i < n; ++i) {
        pos_[i] = asset_.rest[i];
        vel_[i] = Vec4{};
        vel2_[i] = Vec4{};
    }
    for (size_t b = 0; b < asset_.bind.size(); ++b) {
        bonePrev_[b] = asset_.bind[b];
        boneCur_[b] = bonePrev_[b];
        motion_[b] = skinMats_[b] = kIdentityFrame;
    }
    PlaceCapsules(bonePrev_.data(), false);
    PlacePlanes(bonePrev_.data(), false);
    worldCapsules_.clear();
    worldPlanes_.clear();
    collideScale_ = 0.0f;
    const f32 pullB = params_.pullFrequencyB;
    const bool doRest = params_.pullFrequencyA >= kEps || pullB >= kEps;
    f32 quiet = 0.0f;

    i32 s = 0;
    for (; s < input.steps; ++s) {
        const f32 alpha =
            half <= 0 ? 1.0f
                      : Min((static_cast<f32>(s) + 1.0f) / static_cast<f32>(half), 1.0f);
        // The bones ramp from the bind pose to the target over the first half.
        for (size_t i = 0; i < asset_.boneMap.size(); ++i) {
            const i16 b = asset_.boneMap[i];
            if (b == -1) {
                continue;
            }
            const ClothSqt& t = input.bones[i];
            const ClothSqt& bind = asset_.bind[b];
            bonePrev_[b] = boneCur_[b];
            boneCur_[b].rotation = NLerp(bind.rotation, t.rotation, alpha);
            boneCur_[b].position = (t.position - bind.position) * Sp(alpha) + bind.position;
            boneCur_[b].scale = (t.scale - bind.scale) * Sp(alpha) + bind.scale;
            bonePrev_[b].scale = Max(bonePrev_[b].scale, Sp(kScaleFloor));
            boneCur_[b].scale = Max(boneCur_[b].scale, Sp(kScaleFloor));
            motion_[b] = DeltaMatrix(bonePrev_[b], boneCur_[b]);
            skinMats_[b] = DeltaMatrix(bind, boneCur_[b]);
        }
        PlaceCapsules(boneCur_.data(), true);
        PlacePlanes(boneCur_.data(), true);
        for (i32 i = first; i < n; ++i) {
            prev_[i] = pos_[i];
        }
        const bool hard = PreSolve(1.0f);
        for (i32 i = first; i < n; ++i) {
            if (!Active(asset_.weight[i])) {
                continue;
            }
            start_[i] = pos_[i];
            vel_[i] = Sp(damp) * vel_[i];
            vel_[i] = g + vel_[i];
            pos_[i] = Sp(dt) * vel_[i] + start_[i];
        }
        if (doRest) {
            Skin();
            RestPull(params_.pullFrequencyA, pullB, params_.pullDamping);
        }
        Iterate(k);
        Collide(hard);
        quiet += dt_;
        for (i32 i = first; i < n; ++i) {
            if (!Active(asset_.weight[i])) {
                continue;
            }
            Vec4 p = pos_[i];
            if (NotFinite3(p) || kHugeSquared < Dot3(p, p)) {
                p = QRot(worldCur_.rotation, asset_.rest[i] * worldCur_.scale) +
                    worldCur_.position;
                pos_[i] = p;
            }
            const Vec4 v = (p - start_[i]) * Sp(invDt);
            vel_[i] = v;
            if (0.0025f < Dot3(v, v)) {
                quiet = 0.0f;
            }
            pos_[i] = p;
        }
        if (quiet >= 0.5f) {
            break;
        }
    }
    const f32 w = Max(0.0f, Min(params_.skinBlend, 1.0f));
    bool flag = input.perParticleBlend;
    if (flag || 0.0f < w) {
        Skin();
    } else {
        flag = false;
    }
    BuildOutputFrames(Sp(w), flag);
    collideScale_ = 1.0f;
    return s;
}

void Cloth::ApplyImpulse(const Vec4& centre, f32 radius, f32 strength, const Vec4* direction) {
    const f32 scale = params_.impulseScale;
    if (scale == 0.0f || !std::isfinite(strength) || !std::isfinite(scale)) {
        return;
    }
    f32 k = (strength * scale) / asset_.density;
    if (std::isnan(k)) {
        return;  // D4 adds it to every velocity in reach (V7)
    }
    if (params_.impulseClamp > 0.0f) {
        k = Min(params_.impulseClamp, k);  // minss clamp, k (0x141A42596)
    }
    const Vec4 c = QRot(Conj(worldCur_.rotation), centre - worldCur_.position) *
                   Div(kOnes, worldCur_.scale);
    const Vec4 r = Div(Sp(radius), worldCur_.scale);
    const Vec4 r2 = r * r;
    for (i32 i = asset_.firstSimulated; i < asset_.count; ++i) {
        const Vec4 v = pos_[i] - c;
        const f32 d2 = (v.x * v.x + v.y * v.y) + v.z * v.z;
        if (r2.x < d2 && r2.y < d2 && r2.z < d2 && r2.w < d2) {
            continue;
        }
        const Vec4 dir = direction != nullptr
                             ? Vec4{direction->x, direction->y, direction->z, 0.0f}
                             : v * Sp(Rsqrt(d2 + kEps));
        vel_[i] = dir * Sp(k) + vel_[i];
    }
}

void Cloth::SetCapsuleFriction(f32 friction) {
    for (Capsule& c : capsules_) {
        c.shape.w = friction;
    }
}

void Cloth::SetPlaneParams(f32 friction, f32 push) {
    for (Plane& p : planes_) {
        p.friction = friction;
        p.push = push;
    }
}

bool Cloth::CopyState(const Cloth& source) {
    // The counts the engine compares, cloth +252..+280 -- all but the bend count (+270).
    const ClothAsset& a = asset_;
    const ClothAsset& b = source.asset_;
    bool same = a.count == b.count && a.padded == b.padded &&
                a.triangles.size() == b.triangles.size() &&
                a.firstSimulated == b.firstSimulated && a.count268 == b.count268 &&
                a.lutLevels == b.lutLevels && a.boneMap.size() == b.boneMap.size() &&
                a.bind.size() == b.bind.size() && a.capsules.size() == b.capsules.size() &&
                a.planes.size() == b.planes.size();
    for (size_t k = 0; k < a.phases.size(); ++k) {
        same = same && a.phases[k].size() == b.phases[k].size();
    }
    if (!same) {
        return false;
    }
    pos_ = source.pos_;
    prev_ = source.prev_;
    start_ = source.start_;
    vel_ = source.vel_;
    vel2_ = source.vel2_;
    simFrames_ = source.simFrames_;
    normals_ = source.normals_;
    attachAnchor_ = source.attachAnchor_;
    attachNormal_ = source.attachNormal_;
    bonePrev_ = source.bonePrev_;
    boneCur_ = source.boneCur_;
    motion_ = source.motion_;
    skinMats_ = source.skinMats_;
    capsules_ = source.capsules_;
    planes_ = source.planes_;
    lut_ = source.lut_;
    worldPrev_ = source.worldPrev_;
    worldCur_ = source.worldCur_;
    worldSnap_ = source.worldSnap_;
    globalWind_ = source.globalWind_;
    skipPlanes_ = source.skipPlanes_;
    collideScale_ = source.collideScale_;
    maxRest_ = source.maxRest_;
    frameCount_ = source.frameCount_;
    params_ = source.params_;
    return true;
}

}  // namespace snowball
