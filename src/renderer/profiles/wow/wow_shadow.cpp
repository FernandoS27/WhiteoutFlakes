#include "renderer/profiles/wow/wow_shadow.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

// (shadowMode, shadowTextureSize, shadowSoft, shadowBlendCascades,
// shadowNumCascades) at graphics rows 0, 3, 4, 5, 7 and 8.
constexpr WowShadowSettings kPresets[kWowShadowQualityCount] = {
    {0, 1024, false, false, 1, true}, {1, 1024, false, false, 1, true},
    {2, 1024, false, false, 2, true}, {3, 2048, false, true, 3, true},
    {3, 2048, true, true, 3, true},   {4, 2048, true, true, 4, true},
};

// `CSM_FillPCFOffsets` 0x1419DDCA0: the 4-tap disk at 0x144440960 and the
// 32-tap one at flt_144440860, as (x, y) pairs.
constexpr f32 kPcf4[8] = {-0.942016244f, -0.399062157f, 0.945586085f,  -0.768907249f,
                          -0.0941841006f, -0.929388702f, 0.344959378f, 0.293877602f};
constexpr f32 kPcf32[64] = {
    0.0177294407f,  -0.533363998f,  -0.433155686f, -0.532939374f,  -0.0886811018f, -0.291390687f,
    0.166997403f,   -0.219953105f,  -0.0826918781f, -0.800112605f, -0.359636396f,  -0.262209088f,
    0.179935694f,   -0.810721695f,  0.458954602f,  -0.399450213f,  -0.0886034369f, 0.145951793f,
    -0.42295301f,   0.0351787284f,  0.387486488f,  0.148384005f,   0.562933683f,   -0.06987001f,
    0.474628806f,   -0.742815316f,  0.859161913f,  -0.255683988f,  0.750862718f,   -0.519094586f,
    -0.426690996f,  -0.900379181f,  -0.510058284f, 0.383661389f,   -0.88834852f,   0.191083804f,
    -0.647686779f,  -0.201796904f,  -0.76293093f,  0.492734104f,   -0.968689084f,  -0.0577306002f,
    0.847013712f,   0.134327397f,   0.763821125f,  0.501111925f,   0.216204494f,   0.357804209f,
    -0.729641378f,  -0.478157699f,  0.483925998f,  0.623355091f,   0.163687304f,   0.794261873f,
    -0.266258389f,  0.593599617f,   -0.0554204509f, 0.435820013f,  -0.587377787f,  0.717190325f,
    -0.0578567684f, 0.959392071f,   -0.32626161f,  0.849917829f,
};

Vector3f TransformPoint(const Vector3f& p, const Matrix44f& m) {
    return {p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

// `sub_1405B9300`: the off-centre ortho, depth to [0, 1].
Matrix44f OrthoLH(f32 l, f32 r, f32 b, f32 t, f32 n, f32 f) {
    Matrix44f m{};
    m.data[0][0] = 2.0f / (r - l);
    m.data[1][1] = 2.0f / (t - b);
    m.data[2][2] = 1.0f / (f - n);
    m.data[3][0] = (l + r) / (l - r);
    m.data[3][1] = (t + b) / (b - t);
    m.data[3][2] = n / (n - f);
    m.data[3][3] = 1.0f;
    return m;
}

} // namespace

WowShadowSettings WowShadowQuality(u32 quality) {
    return kPresets[quality < kWowShadowQualityCount ? quality : kWowShadowQualityCount - 1];
}

i32 WowShadowQualityOf(const WowShadowSettings& s) {
    for (u32 q = 0; q < kWowShadowQualityCount; ++q) {
        const WowShadowSettings& p = kPresets[q];
        if (p.mode == s.mode && p.textureSize == s.textureSize && p.soft == s.soft &&
            p.blendCascades == s.blendCascades && p.numCascades == s.numCascades)
            return static_cast<i32>(q);
    }
    return -1;
}

bool WowShadowsEnabled(const WowShadowSettings& s) {
    return s.mode > 0 && s.useShadowMapping;
}

i32 WowAssaoQuality(u32 ssao) {
    constexpr i32 kQuality[4] = {-1, 0, 1, 3};
    return kQuality[ssao < 1u ? 0u : (ssao > 4u ? 3u : ssao - 1u)];
}

bool WowAoEnabled(const WowShadowSettings& shadows, u32 ssao) {
    return ssao != 0 && WowShadowsEnabled(shadows);
}

f32 WowCascadeSplit(u32 i, f32 farYd) {
    const f32 x = static_cast<f32>(i);
    return std::fmin(x * (x * x) * 26.666666f - x * x * 40.0f + x * 53.333332f + 20.0f, farYd);
}

f32 WowRoundRadius16th(f32 radius) {
    f32 v = radius * 16.0f;
    const i32 n = static_cast<i32>(v);
    if (static_cast<f32>(n) != v)
        v = static_cast<f32>(n + (std::signbit(v) ? 0 : 1));
    return v * 0.0625f;
}

Vector3f WowShadowLight(const Vector3f& sun) {
    return Vector3f{sun.x, sun.y, std::max(3.0f * sun.z, -1.2f)}.normalized();
}

WowCascades WowComputeCascades(const WowShadowView& view, const Vector3f& sunDirection,
                               const WowShadowSettings& settings) {
    WowCascades out;
    out.light = WowShadowLight(sunDirection);
    out.count = std::clamp(settings.numCascades, 1u, kWowMaxCascades);

    const f32 k = view.unitsPerYard;
    const Matrix44f viewToWorld = Matrix44f::inverse(view.view);
    const f32 tanY = view.tanHalfFovY;
    const f32 tanX = tanY * view.aspect;
    const f32 size = static_cast<f32>(settings.textureSize);
    const Matrix44f toYards = Matrix44f::scaling({1.0f / k, 1.0f / k, 1.0f / k});

    for (u32 i = 0; i < out.count; ++i) {
        WowCascade& c = out.layer[i];
        c.farYd = WowCascadeSplit(i, view.farYd);
        if (i == 0) {
            c.nearYd = view.nearYd;
        } else {
            const f32 prev = out.layer[i - 1].farYd;
            c.nearYd = settings.blendCascades ? prev - prev * 0.05f : prev;
        }

        // The slice's eight corners in world yards; the viewer's view looks down −z.
        Vector3f corners[8];
        Vector3f sum = {0.0f, 0.0f, 0.0f};
        u32 n = 0;
        for (const f32 d : {c.nearYd, c.farYd}) {
            for (const f32 sy : {-1.0f, 1.0f}) {
                for (const f32 sx : {-1.0f, 1.0f}) {
                    const Vector3f v = {sx * d * tanX * k, sy * d * tanY * k, -d * k};
                    corners[n] = TransformPoint(v, viewToWorld) * (1.0f / k);
                    sum = sum + corners[n];
                    ++n;
                }
            }
        }
        c.centre = sum * 0.125f;
        f32 longest = 0.0f;
        for (const Vector3f& p : corners) {
            const Vector3f d = p - c.centre;
            const f32 d2 = d.dot(d);
            longest = std::fmax(d2 <= 2.3841858e-7f ? 0.0f : std::sqrt(d2), longest);
        }
        c.radius = WowRoundRadius16th(longest);

        const Vector3f eye = c.centre - out.light * c.radius;
        c.lightView = Matrix44f::look_at_lh(eye, c.centre, {0.0f, 0.0f, 1.0f});
        c.projection = OrthoLH(-c.radius, c.radius, -c.radius, c.radius, 0.1f, c.radius + c.radius);

        // The world origin to a whole texel (0x1419DC6C7).
        const Vector3f o = TransformPoint(TransformPoint({0.0f, 0.0f, 0.0f}, c.lightView), c.projection);
        const f32 px = o.x * (size * 0.5f);
        const f32 py = o.y * (size * 0.5f);
        c.projection.data[3][0] += (std::round(px) - px) * (2.0f / size);
        c.projection.data[3][1] += (std::round(py) - py) * (2.0f / size);

        c.worldToClip = toYards * c.lightView * c.projection;
        const Matrix44f lightClip = c.lightView * c.projection;
        c.ndcMin = c.ndcMax = TransformPoint(corners[0], lightClip);
        for (const Vector3f& p : corners) {
            const Vector3f q = TransformPoint(p, lightClip);
            c.ndcMin = {std::min(c.ndcMin.x, q.x), std::min(c.ndcMin.y, q.y), std::min(c.ndcMin.z, q.z)};
            c.ndcMax = {std::max(c.ndcMax.x, q.x), std::max(c.ndcMax.y, q.y), std::max(c.ndcMax.z, q.z)};
        }
    }
    for (u32 i = 0; i < out.count; ++i) {
        WowCascade& c = out.layer[i];
        c.casterMin = {c.radius * c.ndcMin.x, c.radius * c.ndcMin.y, c.radius - 2.0f * out.layer[out.count - 1].radius};
        c.casterMax = {c.radius * c.ndcMax.x, c.radius * c.ndcMax.y, 2.0f * c.radius};
    }
    out.layer[out.count] = out.layer[0];
    return out;
}

bool WowCascadeTouches(const WowCascade& c, const Vector3f& lo, const Vector3f& hi) {
    // The box through the look (Arvo): the volume is a box there, so its six
    // planes are the look's axes.
    const Matrix44f& m = c.lightView;
    f32 outLo[3], outHi[3];
    for (u32 j = 0; j < 3; ++j) {
        outLo[j] = outHi[j] = m.data[3][j];
        const f32 a[3] = {lo.x, lo.y, lo.z};
        const f32 b[3] = {hi.x, hi.y, hi.z};
        for (u32 i = 0; i < 3; ++i) {
            const f32 e = a[i] * m.data[i][j];
            const f32 f = b[i] * m.data[i][j];
            outLo[j] += std::min(e, f);
            outHi[j] += std::max(e, f);
        }
    }
    constexpr f32 kSlack = 0.019444443f;
    const f32 vMin[3] = {c.casterMin.x, c.casterMin.y, c.casterMin.z};
    const f32 vMax[3] = {c.casterMax.x, c.casterMax.y, c.casterMax.z};
    for (u32 j = 0; j < 3; ++j)
        if (outHi[j] < vMin[j] - kSlack || outLo[j] > vMax[j] + kSlack)
            return false;
    return true;
}

WowShadowMaskBlock WowBuildShadowMaskBlock(const WowCascades& cascades,
                                           const WowShadowSettings& settings, const Matrix44f& view,
                                           f32 unitsPerYard, bool ambientOcclusion) {
    WowShadowMaskBlock b;
    const f32 k = unitsPerYard;
    // 12.1's view (yards, +z forward) → the viewer's (renderer units, −z) → world yards.
    const Matrix44f fromView = Matrix44f::scaling({k, k, -k}) * Matrix44f::inverse(view) *
                               Matrix44f::scaling({1.0f / k, 1.0f / k, 1.0f / k});
    const Matrix44f flip = Matrix44f::scaling({1.0f, -1.0f, 1.0f});
    const u32 layers = cascades.count + 1;
    for (u32 j = 0; j < layers; ++j) {
        const WowCascade& c = cascades.layer[j];
        const Matrix44f m = fromView * c.lightView * c.projection * flip;
        for (u32 r = 0; r < 4; ++r)
            b.row[6 * j + r] = {m.data[0][r], m.data[1][r], m.data[2][r], m.data[3][r]};
        // The bounds open toward where the point a yard ahead of the camera
        // lands in the (flipped) map.
        const f32 w = m.data[2][3] + m.data[3][3];
        const f32 ax = (m.data[2][0] + m.data[3][0]) * (1.0f / w);
        const f32 ay = (m.data[2][1] + m.data[3][1]) * (1.0f / w);
        const f32 x0 = ax < 0.0f ? 0.0f : (c.ndcMin.x + 1.0f) * 0.5f;
        const f32 x1 = ax > 0.0f ? 1.0f : (c.ndcMax.x + 1.0f) * 0.5f;
        const f32 y0 = ay < 0.0f ? 0.0f : 0.5f - c.ndcMax.y * 0.5f;
        const f32 y1 = ay > 0.0f ? 1.0f : 0.5f - c.ndcMin.y * 0.5f;
        b.row[6 * j + 4] = {x0, y0, x1, y1};
        b.row[6 * j + 5] = {c.farYd, c.radius, 0.0f, 0.0f};
    }
    const f32 texel = 1.0f / static_cast<f32>(settings.textureSize);
    const f32* taps = settings.soft ? kPcf32 : kPcf4;
    const u32 pairs = settings.soft ? 16u : 2u;
    for (u32 r = 0; r < pairs; ++r)
        b.row[30 + r] = {taps[4 * r] * texel, taps[4 * r + 1] * texel, taps[4 * r + 2] * texel,
                         taps[4 * r + 3] * texel};
    b.row[46] = {std::bit_cast<f32>(layers), std::bit_cast<f32>(1u), 0.0f, 0.0f};
    b.row[47] = {ambientOcclusion ? 1.0f : 0.0f, 0.0f, settings.blendCascades ? 1.0f : 0.0f, 0.0f};
    b.row[48] = {std::bit_cast<f32>(settings.soft ? 32u : 5u), 0.0f, 0.0f, 0.0f};
    const Vector3f& L = cascades.light;
    b.row[49] = {L.x * view.data[0][0] + L.y * view.data[1][0] + L.z * view.data[2][0],
                 L.x * view.data[0][1] + L.y * view.data[1][1] + L.z * view.data[2][1],
                 -(L.x * view.data[0][2] + L.y * view.data[1][2] + L.z * view.data[2][2]), 0.0f};
    return b;
}

WowCloudBlock WowBuildCloudBlock(std::span<const WowCloudLayer> clouds, u32 shadowMode, const Matrix44f& view,
                                 f32 unitsPerYard, const Vector2f& place,
                                 const std::function<bool(const WowCloudLayer&)>& loaded) {
    WowCloudBlock b;
    for (u32 i = 2; i < 5; ++i)
        b.row[i] = {0.0f, 1.0f, 0.0f, 0.0f};
    if (shadowMode < 2)
        return b;
    const f32 k = unitsPerYard;
    const Matrix44f fromView = Matrix44f::scaling({k, k, -k}) * Matrix44f::inverse(view) *
                               Matrix44f::scaling({1.0f / k, 1.0f / k, 1.0f / k});
    b.row[0] = {fromView.data[0][0], fromView.data[1][0], fromView.data[2][0], fromView.data[3][0] + place.x};
    b.row[1] = {fromView.data[0][1], fromView.data[1][1], fromView.data[2][1], fromView.data[3][1] + place.y};
    for (usize i = 0; i < std::min<usize>(clouds.size(), 3); ++i) {
        const WowCloudLayer& c = clouds[i];
        if (!loaded(c)) {
            b.row[2 + i] = {1.0f, 1.0f, 0.0f, 0.0f};
            continue;
        }
        b.layer[i] = &c;
        b.row[2 + i] = {c.intensity, 1.0f / std::fmax(c.scale, 1.0f), c.offset.x, c.offset.y};
    }
    return b;
}

bool WowCasterCasts(f32 alpha, u8 flags2) {
    return alpha > ((flags2 & 4) ? 1.0f / 255.0f : 0.55f);
}

bool WowCasterFading(f32 fade) {
    return fade < 0.999f;
}

bool WowCasterAlphaTest(u8 flags2) {
    return (flags2 & 2) == 0;
}

gfx::CullMode WowCasterCull(u8 flags2, bool mirrored) {
    // Index ~(flags2 << 1) & 2 into {none, back, front}; mirroring maps it to
    // (index == 0) + 1.
    u32 index = ~(static_cast<u32>(flags2) << 1) & 2u;
    if (mirrored)
        index = (index == 0 ? 1u : 0u) + 1u;
    return index == 0 ? gfx::CullMode::None
                      : (index == 1 ? gfx::CullMode::Back : gfx::CullMode::Front);
}

} // namespace whiteout::flakes::renderer::profiles::wow
