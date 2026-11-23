#include "renderer/sc2/sc2_splat.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::sc2 {

namespace {
// The game's ortho takes either edge order (left > right mirrors); only an
// axis with no extent has no box.
bool Flat(const Vector3f& lo, const Vector3f& hi) {
    return !(std::abs(hi.x - lo.x) > 0.0f) || !(std::abs(hi.y - lo.y) > 0.0f) || !(std::abs(hi.z - lo.z) > 0.0f);
}
} // namespace

f32 Sc2SplatFadeScale(const Sc2SplatBox& box) {
    if (box.bake || !(box.attenuation >= 0.001f))
        return 0.0f;
    const Matrix44f& m = box.transform;
    const f32 h = 0.5f * std::abs(box.boxMax.z - box.boxMin.z) *
                  Vector3f{m.data[2][0], m.data[2][1], m.data[2][2]}.length();
    return h / std::max(h / box.attenuation, 0.001f);
}

u32 BuildSc2Splat(const Sc2SplatBox& box, f32 groundZ, f32 lift, std::vector<M3WorldVertex>& out,
                  Vector3f* centroid) {
    const Matrix44f& m = box.transform;
    const Vector3f lo = box.boxMin, hi = box.boxMax;
    if (Flat(lo, hi))
        return 0;
    // Height above the plane of a box-space point, which is linear in it.
    const auto above = [&](const Vector3f& p) {
        return p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2] - groundZ;
    };
    Vector3f corner[8];
    f32 h[8];
    for (u32 i = 0; i < 8; ++i) {
        corner[i] = {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
        h[i] = above(corner[i]);
    }
    // The cut is convex: where the plane crosses the box's twelve edges.
    std::vector<Vector3f> cut;
    for (u32 a = 0; a < 8; ++a) {
        for (u32 bit = 1; bit < 8; bit <<= 1) {
            const u32 b = a | bit;
            if (b == a || (h[a] > 0.0f) == (h[b] > 0.0f))
                continue;
            const f32 t = h[a] / (h[a] - h[b]);
            cut.push_back(corner[a] + (corner[b] - corner[a]) * t);
        }
    }
    if (cut.size() < 3)
        return 0;

    std::vector<M3WorldVertex> ring(cut.size());
    Vector3f mid = {0, 0, 0};
    for (std::size_t i = 0; i < cut.size(); ++i) {
        ring[i].position = transform_point(cut[i], m);
        mid = mid + ring[i].position;
    }
    mid = mid * (1.0f / static_cast<f32>(cut.size()));
    if (centroid)
        *centroid = mid;

    const f32 fadeScale = Sc2SplatFadeScale(box), alpha = box.bake ? 1.0f : box.alpha;
    // The box's x axis on the ground; splat.fx's p_vTangent, with its binormal.
    const Vector3f n = {0, 0, 1};
    Vector3f t = {m.data[0][0], m.data[0][1], 0.0f};
    t = t.length() > 1e-6f ? t.normalized() : Vector3f{1, 0, 0};
    const Vector3f bn = cross(t, n);
    for (std::size_t i = 0; i < cut.size(); ++i) {
        const Vector3f& p = cut[i];
        M3WorldVertex& v = ring[i];
        const f32 u = (p.x - lo.x) / (hi.x - lo.x);
        const f32 w = (hi.y - p.y) / (hi.y - lo.y);
        f32 fade = 1.0f;
        if (fadeScale > 0.0f)
            fade = std::clamp((1.0f - std::abs(2.0f * (p.z - lo.z) / (hi.z - lo.z) - 1.0f)) * fadeScale, 0.0f, 1.0f);
        v.position.z = groundZ + lift;
        v.normal = n;
        v.tangent = {t.x, t.y, t.z, 0.0f};
        v.binormal = {bn.x, bn.y, bn.z, 0.0f};
        v.color = {1.0f, 1.0f, 1.0f, alpha * fade};
        v.uv = {u, w, u, w};
    }
    // Around the centroid, so the fan is the polygon.
    std::vector<u32> order(ring.size());
    for (u32 i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
        return std::atan2(ring[a].position.y - mid.y, ring[a].position.x - mid.x) <
               std::atan2(ring[b].position.y - mid.y, ring[b].position.x - mid.x);
    });
    const std::size_t before = out.size();
    for (std::size_t k = 1; k + 1 < order.size(); ++k) {
        out.push_back(ring[order[0]]);
        out.push_back(ring[order[k]]);
        out.push_back(ring[order[k + 1]]);
    }
    return static_cast<u32>(out.size() - before);
}

Matrix44f Sc2SplatToBox(const Sc2SplatBox& box) {
    const Vector3f lo = box.boxMin, hi = box.boxMax;
    if (Flat(lo, hi))
        return Matrix44f::identity();
    Matrix44f unit = Matrix44f::identity();
    unit.data[0][0] = 1.0f / (hi.x - lo.x);
    unit.data[1][1] = -1.0f / (hi.y - lo.y);
    unit.data[2][2] = 1.0f / (hi.z - lo.z);
    unit.data[3][0] = -lo.x / (hi.x - lo.x);
    unit.data[3][1] = hi.y / (hi.y - lo.y);
    unit.data[3][2] = -lo.z / (hi.z - lo.z);
    return Matrix44f::inverse(box.transform) * unit;
}

bool Sc2SplatTouches(const Matrix44f& toBox, const Vector3f& lo, const Vector3f& hi, const Matrix44f& world) {
    const Matrix44f m = world * toBox;
    Vector3f mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
    for (u32 i = 0; i < 8; ++i) {
        const Vector3f c = transform_point({(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z}, m);
        mn = {std::min(mn.x, c.x), std::min(mn.y, c.y), std::min(mn.z, c.z)};
        mx = {std::max(mx.x, c.x), std::max(mx.y, c.y), std::max(mx.z, c.z)};
    }
    return mx.x >= 0.0f && mn.x <= 1.0f && mx.y >= 0.0f && mn.y <= 1.0f && mx.z >= 0.0f && mn.z <= 1.0f;
}

} // namespace whiteout::flakes::renderer::sc2
