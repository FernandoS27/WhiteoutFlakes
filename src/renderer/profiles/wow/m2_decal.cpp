#include "m2_decal.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

// 12.1's degenerate-edge test in the plane solve.
constexpr f32 kSolveEpsilon = 0.00000023841858f;

f32 OrOne(f32 v) {
    return v == 0.0f ? 1.0f : v;
}

} // namespace

M2DecalStencil M2DecalStencilFor(bool paintsModels) {
    if (paintsModels)
        return {.readMask = 0x06, .ref = 0x00, .compare = gfx::CompareOp::NotEqual};
    return {.readMask = 0x02, .ref = 0x02, .compare = gfx::CompareOp::Equal};
}

M2Blend M2DecalBlend(M2Blend batchBlend) {
    switch (batchBlend) {
    case M2Blend::Add:
        return M2Blend::Add;
    case M2Blend::BlendAdd:
        return M2Blend::BlendAdd;
    default:
        return M2Blend::Alpha;
    }
}

Vector4f M2DecalFog(M2Blend boxBlend, f32 strength) {
    return {static_cast<f32>(M2FogMode::FogColor), boxBlend == M2Blend::BlendAdd ? 1.0f : 0.0f,
            strength, 0.0f};
}

Vector3f SkinM2DecalVertex(const M2DecalVertex& v, std::span<const Matrix44f> nodes) {
    Vector3f out{0.0f, 0.0f, 0.0f};
    for (u32 i = 0; i < 4; ++i) {
        if (v.weights[i] == 0)
            continue;
        const Matrix44f m = v.bones[i] < nodes.size() ? nodes[v.bones[i]] : Matrix44f::identity();
        const Vector3f p = whiteout::transform_point(v.position, m);
        const f32 w = static_cast<f32>(v.weights[i]) / 255.0f;
        out = {out.x + w * p.x, out.y + w * p.y, out.z + w * p.z};
    }
    return out;
}

M2DecalBox BuildM2DecalBox(const std::array<Vector3f, 4>& pm, f32 pad) {
    Vector3f sum{0.0f, 0.0f, 0.0f};
    Vector3f maxAbs{0.0f, 0.0f, 0.0f};
    for (const Vector3f& p : pm) {
        sum = {sum.x + p.x, sum.y + p.y, sum.z + p.z};
        maxAbs = {std::max(std::fabs(p.x), maxAbs.x), std::max(std::fabs(p.y), maxAbs.y),
                  std::max(std::fabs(p.z), maxAbs.z)};
    }
    const Vector3f c{sum.x * 0.25f, sum.y * 0.25f, sum.z * 0.25f};
    // |maxAbs - c|, 12.1's half extent: exact for a quad about the origin or
    // on the positive side of it, wider on the negative.
    const Vector3f half{std::fabs(maxAbs.x - c.x), std::fabs(maxAbs.y - c.y),
                        std::fabs(maxAbs.z - c.z)};
    // The pad is 12.1's `+0x740`, times 0.56 for a model a SpellVisualEffectName
    // row flags 0x1 or 0x20 (`sub_140309E30`), which the viewer never loads.
    M2DecalBox box;
    box.rasterCentre = c;
    box.rasterSize = {2.0f * OrOne(half.x), 2.0f * OrOne(half.y), OrOne(pad)};
    box.clipSize = {OrOne(2.0f * maxAbs.x), OrOne(2.0f * maxAbs.y), OrOne(pad)};
    return box;
}

bool SolveM2DecalPlanes(const std::array<Vector3f, 3>& rel, const std::array<Vector2f, 3>& uv,
                        const Vector3f& camera, f32 unitScale, M2DecalPlanes& planes) {
    // `sub_141910E20`, world-scene branch: a map along world Z. Sorted once by y
    // to find dU/dx on the long edge's level with the middle point, then by x
    // for dU/dy; ties go to the later point, as the client's compares do.
    const f32 x[3] = {rel[0].x, rel[1].x, rel[2].x};
    const f32 y[3] = {rel[0].y, rel[1].y, rel[2].y};
    const f32 u[3] = {uv[0].x, uv[1].x, uv[2].x};
    const f32 v[3] = {uv[0].y, uv[1].y, uv[2].y};

    f32 dUdx = 1.0f, dUdy = 0.0f, dVdx = 0.0f, dVdy = 1.0f, u0 = 0.0f, v0 = 0.0f;
    const auto emit = [&] {
        const f32 s = unitScale > 0.0f ? unitScale : 1.0f;
        planes.u = {dUdx / s, dUdy / s, 0.0f, u0 - (dUdx * camera.x + dUdy * camera.y) / s};
        planes.v = {dVdx / s, dVdy / s, 0.0f, v0 - (dVdx * camera.x + dVdy * camera.y) / s};
        return true;
    };

    const u32 a = y[1] <= y[0] ? 1u : 0u;
    const u32 yMin = y[2] <= y[a] ? 2u : a;
    const u32 b = y[0] <= y[1] ? 1u : 0u;
    const u32 yMax = y[2] < y[b] ? b : 2u;
    const u32 yMid = 3u - yMax - yMin;
    // Three points level in y: the client falls through to its defaults, the
    // identity map, and reports success.
    if (yMid >= 3u)
        return emit();
    if (std::fabs(y[yMin] - y[yMax]) < kSolveEpsilon)
        return false;
    const f32 t = (y[yMid] - y[yMin]) / (y[yMax] - y[yMin]);
    const f32 px = (x[yMax] - x[yMin]) * t + x[yMin];
    const f32 pu = (u[yMax] - u[yMin]) * t + u[yMin];
    const f32 pv = (v[yMax] - v[yMin]) * t + v[yMin];
    const f32 dx = px - x[yMid];
    if (std::fabs(dx) < kSolveEpsilon)
        return false;
    const f32 gUx = (pu - u[yMid]) * (1.0f / dx);
    const f32 gVx = (pv - v[yMid]) * (1.0f / dx);

    const u32 c = x[1] <= x[0] ? 1u : 0u;
    const u32 xMin = x[2] > x[c] ? c : 2u;
    const u32 d = x[0] <= x[1] ? 1u : 0u;
    const u32 xMax = x[2] < x[d] ? d : 2u;
    if (std::fabs(x[xMin] - x[xMax]) < kSolveEpsilon)
        return false;
    const u32 xMid = 3u - xMax - xMin;
    const f32 t2 = (x[xMid] - x[xMin]) / (x[xMax] - x[xMin]);
    const f32 qy = (y[xMax] - y[xMin]) * t2 + y[xMin];
    const f32 qu = (u[xMax] - u[xMin]) * t2 + u[xMin];
    const f32 qv = (v[xMax] - v[xMin]) * t2 + v[xMin];
    const f32 dy = qy - y[xMid];
    if (std::fabs(dy) < kSolveEpsilon)
        return false;

    dUdx = gUx;
    dVdx = gVx;
    dUdy = (qu - u[xMid]) * (1.0f / dy);
    dVdy = (qv - v[xMid]) * (1.0f / dy);
    u0 = (u[0] - x[0] * dUdx) - y[0] * dUdy;
    v0 = (v[0] - x[0] * dVdx) - dVdy * y[0];
    return emit();
}

std::optional<M2Projector> BuildM2Projector(std::span<const Vector3f> points, f32 pad) {
    if (points.size() < 4)
        return std::nullopt;
    M2Projector p;
    p.min = p.max = points[0];
    for (const Vector3f& q : points) {
        p.min = {std::min(p.min.x, q.x), std::min(p.min.y, q.y), std::min(p.min.z, q.z)};
        p.max = {std::max(p.max.x, q.x), std::max(p.max.y, q.y), std::max(p.max.z, q.z)};
    }
    p.min.z -= pad * 0.5f;
    p.max.z += pad * 0.5f;
    p.zScale = 1.0f / (p.max.z - p.min.z);
    return p;
}

std::optional<f32> M2ProjectorFade(f32 x, f32 y, const M2Projector& projector, f32 farClip) {
    const Vector3f& mn = projector.min;
    const Vector3f& mx = projector.max;
    const f32 nx = x >= mn.x ? std::min(mx.x, x) : mn.x;
    const f32 ny = y >= mn.y ? std::min(mx.y, y) : mn.y;
    if ((ny - y) * (ny - y) + (nx - x) * (nx - x) < 1111.1111f)
        return 1.0f;
    const f32 reach = farClip - 66.666664f;
    const f32 cx = x - (mx.x + mn.x) * 0.5f;
    const f32 cy = y - (mx.y + mn.y) * 0.5f;
    const f32 d =
        std::sqrt(cy * cy + cx * cx) + std::max((mx.x - mn.x) * 0.5f, (mx.y - mn.y) * 0.5f);
    f32 fade = 1.0f;
    if (d > reach) {
        fade = (reach + 33.333332f - d) * 0.030000001f;
        if (fade < 0.0f)
            return std::nullopt;
    }
    return std::min(fade, 1.0f);
}

Vector4f M2ProjectorReceiverRect(const M2Projector& projector) {
    constexpr f32 kChunk = 100.0f / 3.0f;
    return {std::floor(projector.min.x / kChunk) * kChunk,
            std::floor(projector.min.y / kChunk) * kChunk,
            (std::floor(projector.max.x / kChunk) + 1.0f) * kChunk,
            (std::floor(projector.max.y / kChunk) + 1.0f) * kChunk};
}

M2ProjectedProgram M2ProjectedProgramFor(u32 textureCount, M2Blend blend, u16 materialFlags) {
    // `byte_1439E40C0`: every blend but 5 and 6 is lit, unless the material is not.
    const bool lit =
        (materialFlags & kM2Unlit) == 0 && blend != M2Blend::Mod && blend != M2Blend::Mod2x;
    switch (textureCount) {
    case 1:
        return {blend == M2Blend::Mod ? M2ProjectedKind::AddSingle : M2ProjectedKind::Single, lit};
    case 2:
        return {M2ProjectedKind::Two, lit};
    case 3:
        return {M2ProjectedKind::Three, lit};
    default:
        return {M2ProjectedKind::None, lit};
    }
}

M2BatchColor M2ProjectedColorFor(bool lit, const Vector3f& track, const Vector3f& diffuse,
                                 const Vector3f& emissive) {
    // (int)(sat(x) · 255), then back through /255.
    const auto byte = [](f32 x) {
        return static_cast<f32>(static_cast<i32>(std::clamp(x, 0.0f, 1.0f) * 255.0f)) / 255.0f;
    };
    M2BatchColor out;
    out.in = {byte(diffuse.x * track.x + emissive.x), byte(diffuse.y * track.y + emissive.y),
              byte(diffuse.z * track.z + emissive.z)};
    if (lit)
        out.ambientAdd = emissive;
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::wow
