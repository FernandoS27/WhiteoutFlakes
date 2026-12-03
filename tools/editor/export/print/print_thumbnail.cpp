// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "print_thumbnail.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace whiteout::flakes::print {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace tx = ::whiteout::textures;

/// Samples a side of each pixel; their share covered is the pixel's alpha.
constexpr u32 kSamples = 3;
/// The share of the picture the model's widest side spans.
constexpr f32 kFrame = 0.92f;
/// What a face turned from the light keeps of its colour.
constexpr f32 kAmbient = 0.35f;
/// An uncoloured solid's grey, sRGB.
constexpr f32 kGrey = 0.68f;

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vector3f Normalized(const Vector3f& a) {
    const f32 length = std::sqrt(Dot(a, a));
    return length > 0.0f ? a * (1.0f / length) : a;
}

} // namespace

std::optional<tx::Texture> RenderPrintThumbnail(const wem::Mesh& mesh, const tx::Texture* atlas, u32 size) {
    namespace names = geom::names;
    if (size == 0 || !mesh.hasConnectivity())
        return std::nullopt;
    const geom::Topology& topology = mesh.topology();
    const std::span<const Vector3f> positions =
        mesh.attributes.get<const Vector3f>(names::kPosition, geom::Domain::Vertex);
    const std::span<const Vector2f> uvs = mesh.attributes.get<const Vector2f>(names::uv(0), geom::Domain::Halfedge);
    const bool textured = atlas != nullptr && atlas->format() == tx::PixelFormat::RGBA8 && !uvs.empty();
    const std::span<const std::array<u8, 4>> corner =
        textured ? std::span<const std::array<u8, 4>>{}
                 : mesh.attributes.get<const std::array<u8, 4>>(names::color(0), geom::Domain::Halfedge);

    // WEM's axes: +Z up, the model facing +X.
    const Vector3f eye = Normalized({1.0f, -0.6f, 0.45f});
    const Vector3f forward = eye * -1.0f;
    const Vector3f right = Normalized(Cross(forward, {0.0f, 0.0f, 1.0f}));
    const Vector3f up = Cross(right, forward);
    const Vector3f light = Normalized(eye + Vector3f{0.0f, 0.0f, 0.4f});

    f32 low[2] = {std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    f32 high[2] = {std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest()};
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (topology.isDeleted(geom::FaceId(f)))
            continue;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const Vector3f& p = positions[topology.from(h).index()];
            const f32 s[2] = {Dot(p, right), Dot(p, up)};
            for (u32 a = 0; a < 2; ++a) {
                low[a] = std::min(low[a], s[a]);
                high[a] = std::max(high[a], s[a]);
            }
        }
    }
    const f32 extent = std::max(high[0] - low[0], high[1] - low[1]);
    if (!(extent > 0.0f))
        return std::nullopt;

    const u32 n = size * kSamples;
    const f32 scale = kFrame * static_cast<f32>(n) / extent;
    const f32 centre[2] = {(low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f};
    std::vector<f32> depth(static_cast<std::size_t>(n) * n, std::numeric_limits<f32>::lowest());
    std::vector<std::array<f32, 3>> colour(static_cast<std::size_t>(n) * n, {0.0f, 0.0f, 0.0f});

    const u32 tw = textured ? atlas->width() : 0;
    const u32 th = textured ? atlas->height() : 0;
    const std::span<const u8> texels = textured ? atlas->mipData(0) : std::span<const u8>{};
    std::vector<geom::HalfedgeId> corners;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (topology.isDeleted(geom::FaceId(f)))
            continue;
        corners.clear();
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
            corners.push_back(h);
        // A polygon is drawn as the fan from its first corner.
        for (std::size_t k = 1; k + 1 < corners.size(); ++k) {
            const geom::HalfedgeId h[3] = {corners[0], corners[k], corners[k + 1]};
            Vector3f p[3];
            f32 sx[3];
            f32 sy[3];
            f32 sd[3];
            for (u32 c = 0; c < 3; ++c) {
                p[c] = positions[topology.from(h[c]).index()];
                sx[c] = (Dot(p[c], right) - centre[0]) * scale + 0.5f * static_cast<f32>(n);
                sy[c] = 0.5f * static_cast<f32>(n) - (Dot(p[c], up) - centre[1]) * scale;
                sd[c] = Dot(p[c], eye);
            }
            const Vector3f normal = Normalized(Cross(p[1] - p[0], p[2] - p[0]));
            const f32 shade = kAmbient + (1.0f - kAmbient) * std::max(0.0f, Dot(normal, light));
            const f32 area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
            if (std::fabs(area) < 1e-12f)
                continue;
            const f32 inv = 1.0f / area;
            const i32 x0 = std::max(0, static_cast<i32>(std::floor(std::min({sx[0], sx[1], sx[2]}))));
            const i32 y0 = std::max(0, static_cast<i32>(std::floor(std::min({sy[0], sy[1], sy[2]}))));
            const i32 x1 = std::min(static_cast<i32>(n) - 1, static_cast<i32>(std::floor(std::max({sx[0], sx[1], sx[2]}))));
            const i32 y1 = std::min(static_cast<i32>(n) - 1, static_cast<i32>(std::floor(std::max({sy[0], sy[1], sy[2]}))));
            for (i32 y = y0; y <= y1; ++y) {
                for (i32 x = x0; x <= x1; ++x) {
                    const f32 px = static_cast<f32>(x) + 0.5f;
                    const f32 py = static_cast<f32>(y) + 0.5f;
                    const f32 b1 = ((px - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (py - sy[0])) * inv;
                    const f32 b2 = ((sx[1] - sx[0]) * (py - sy[0]) - (px - sx[0]) * (sy[1] - sy[0])) * inv;
                    const f32 b0 = 1.0f - b1 - b2;
                    if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
                        continue;
                    const std::size_t i = static_cast<std::size_t>(y) * n + static_cast<std::size_t>(x);
                    const f32 d = b0 * sd[0] + b1 * sd[1] + b2 * sd[2];
                    if (d <= depth[i])
                        continue;
                    depth[i] = d;
                    std::array<f32, 3> c{kGrey, kGrey, kGrey};
                    if (textured) {
                        const Vector2f uv = uvs[h[0].index()] * b0 + uvs[h[1].index()] * b1 + uvs[h[2].index()] * b2;
                        const u32 tu = static_cast<u32>(std::clamp(static_cast<i32>(std::floor(uv.x * static_cast<f32>(tw))), 0,
                                                                   static_cast<i32>(tw) - 1));
                        const u32 tv = static_cast<u32>(std::clamp(static_cast<i32>(std::floor(uv.y * static_cast<f32>(th))), 0,
                                                                   static_cast<i32>(th) - 1));
                        const std::size_t t = (static_cast<std::size_t>(tv) * tw + tu) * 4;
                        c = {texels[t] / 255.0f, texels[t + 1] / 255.0f, texels[t + 2] / 255.0f};
                    } else if (!corner.empty()) {
                        const f32 b[3] = {b0, b1, b2};
                        c = {0.0f, 0.0f, 0.0f};
                        for (u32 k = 0; k < 3; ++k)
                            for (u32 a = 0; a < 3; ++a)
                                c[a] += b[k] * (corner[h[k].index()][a] / 255.0f);
                    }
                    colour[i] = {c[0] * shade, c[1] * shade, c[2] * shade};
                }
            }
        }
    }

    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, size, size, 1);
    const std::span<u8> px = out.mipData(0);
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            f32 sum[3] = {0.0f, 0.0f, 0.0f};
            u32 covered = 0;
            for (u32 sy = 0; sy < kSamples; ++sy) {
                for (u32 sx = 0; sx < kSamples; ++sx) {
                    const std::size_t i = static_cast<std::size_t>(y * kSamples + sy) * n + (x * kSamples + sx);
                    if (depth[i] == std::numeric_limits<f32>::lowest())
                        continue;
                    for (u32 c = 0; c < 3; ++c)
                        sum[c] += colour[i][c];
                    ++covered;
                }
            }
            u8* texel = px.data() + (static_cast<std::size_t>(y) * size + x) * 4;
            if (covered == 0) {
                texel[0] = texel[1] = texel[2] = texel[3] = 0;
                continue;
            }
            for (u32 c = 0; c < 3; ++c)
                texel[c] = static_cast<u8>(std::lround(std::clamp(sum[c] / static_cast<f32>(covered), 0.0f, 1.0f) * 255.0f));
            texel[3] = static_cast<u8>(std::lround(255.0f * static_cast<f32>(covered) / (kSamples * kSamples)));
        }
    }
    return out;
}

} // namespace whiteout::flakes::print
