#include "io/wem/uv_raster.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::io {

namespace wem = ::whiteout::models::wem;

namespace {

/// 0 for a NaN.
f32 Clamped(f32 v) {
    return v >= 0.0f ? (v <= 1.0f ? v : 1.0f) : 0.0f;
}

} // namespace

Vector2f ApplyUv(const wem::Matrix3x2f& m, Vector2f uv) {
    return {m.m[0][0] * uv.x + m.m[0][1] * uv.y + m.m[0][2], m.m[1][0] * uv.x + m.m[1][1] * uv.y + m.m[1][2]};
}

/// The affine inverse; the identity for a singular one.
wem::Matrix3x2f InverseUv(const wem::Matrix3x2f& m) {
    const f32 det = m.m[0][0] * m.m[1][1] - m.m[0][1] * m.m[1][0];
    wem::Matrix3x2f out;
    if (std::fabs(det) < 1e-12f)
        return out;
    out.m[0][0] = m.m[1][1] / det;
    out.m[0][1] = -m.m[0][1] / det;
    out.m[1][0] = -m.m[1][0] / det;
    out.m[1][1] = m.m[0][0] / det;
    out.m[0][2] = -(out.m[0][0] * m.m[0][2] + out.m[0][1] * m.m[1][2]);
    out.m[1][2] = -(out.m[1][0] * m.m[0][2] + out.m[1][1] * m.m[1][2]);
    return out;
}

UvRaster::UvRaster(std::span<const UvCorner> corners, const wem::Matrix3x2f& toMap)
    : corners_(corners.begin(), corners.end()) {
    constexpr u32 kNone = 0xFFFFFFFFu;
    owner_.assign(static_cast<usize>(kSize) * kSize, kNone);
    places_.reserve(corners_.size());
    for (const UvCorner& c : corners_)
        places_.push_back(ApplyUv(toMap, c.uv0));
    const auto wrapped = [](i64 at) { return static_cast<u32>(((at % kSize) + kSize) % kSize); };
    usize covered = 0, again = 0;
    for (u32 t = 0; t + 2 < places_.size(); t += 3) {
        const Vector2f a{places_[t].x * kSize, places_[t].y * kSize};
        const Vector2f b{places_[t + 1].x * kSize, places_[t + 1].y * kSize};
        const Vector2f c{places_[t + 2].x * kSize, places_[t + 2].y * kSize};
        const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        const f32 left = std::floor(std::min({a.x, b.x, c.x})), right = std::ceil(std::max({a.x, b.x, c.x}));
        const f32 top = std::floor(std::min({a.y, b.y, c.y})), bottom = std::ceil(std::max({a.y, b.y, c.y}));
        // One that tiles many times over says nothing a map could hold.
        if (area == 0.0f || !(right - left <= 4.0f * kSize) || !(bottom - top <= 4.0f * kSize))
            continue;
        for (i64 y = static_cast<i64>(top); y < static_cast<i64>(bottom); ++y)
            for (i64 x = static_cast<i64>(left); x < static_cast<i64>(right); ++x) {
                const f32 px = static_cast<f32>(x) + 0.5f - a.x, py = static_cast<f32>(y) + 0.5f - a.y;
                const f32 j = (px * (c.y - a.y) - py * (c.x - a.x)) / area;
                const f32 k = (py * (b.x - a.x) - px * (b.y - a.y)) / area;
                if (j < 0.0f || k < 0.0f || j + k > 1.0f)
                    continue;
                u32& owner = owner_[static_cast<usize>(wrapped(y)) * kSize + wrapped(x)];
                ++(owner == kNone ? covered : again);
                owner = t;
            }
    }
    if (covered == 0) {
        corners_.clear();
        return;
    }
    shared_ = static_cast<f32>(again) / static_cast<f32>(covered);
    // The rest goes to its nearest neighbour's triangle, for the mips.
    std::vector<u32> reached;
    for (u32 i = 0; i < owner_.size(); ++i)
        if (owner_[i] != kNone)
            reached.push_back(i);
    for (usize n = 0; n < reached.size(); ++n) {
        const u32 x = reached[n] % kSize, y = reached[n] / kSize;
        const u32 around[4] = {y * kSize + (x + 1) % kSize, y * kSize + (x + kSize - 1) % kSize,
                               (y + 1) % kSize * kSize + x, (y + kSize - 1) % kSize * kSize + x};
        for (const u32 next : around)
            if (owner_[next] == kNone) {
                owner_[next] = owner_[reached[n]];
                reached.push_back(next);
            }
    }
}

UvCorner UvRaster::At(Vector2f at) const {
    const auto texel = [](f32 v) { return std::min(static_cast<u32>((v - std::floor(v)) * kSize), kSize - 1); };
    const u32 t = owner_[static_cast<usize>(texel(at.y)) * kSize + texel(at.x)];
    const Vector2f a = places_[t], b = places_[t + 1], c = places_[t + 2];
    // The tile the triangle is in.
    const Vector2f middle{(a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f};
    const Vector2f p{at.x + std::round(middle.x - at.x) - a.x, at.y + std::round(middle.y - at.y) - a.y};
    const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    f32 j = (p.x * (c.y - a.y) - p.y * (c.x - a.x)) / area, k = (p.y * (b.x - a.x) - p.x * (b.y - a.y)) / area;
    f32 i = Clamped(1.0f - j - k);
    j = Clamped(j), k = Clamped(k);
    const f32 sum = i + j + k;
    i /= sum, j /= sum, k /= sum;
    const UvCorner &u = corners_[t], &v = corners_[t + 1], &w = corners_[t + 2];
    UvCorner out;
    out.uv0 = {u.uv0.x * i + v.uv0.x * j + w.uv0.x * k, u.uv0.y * i + v.uv0.y * j + w.uv0.y * k};
    out.uv1 = {u.uv1.x * i + v.uv1.x * j + w.uv1.x * k, u.uv1.y * i + v.uv1.y * j + w.uv1.y * k};
    out.normal = (u.normal * i + v.normal * j + w.normal * k).normalized();
    const Vector3f tangent = Vector3f{u.tangent.x, u.tangent.y, u.tangent.z} * i +
                             Vector3f{v.tangent.x, v.tangent.y, v.tangent.z} * j +
                             Vector3f{w.tangent.x, w.tangent.y, w.tangent.z} * k;
    const Vector3f along = tangent.normalized();
    out.tangent = {along.x, along.y, along.z, u.tangent.w};
    return out;
}

} // namespace whiteout::flakes::io
