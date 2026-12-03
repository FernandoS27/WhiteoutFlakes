// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "print_atlas.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace whiteout::flakes::print {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace uvs = ::whiteout::models::wem::geom::uv;
namespace tx = ::whiteout::textures;

/// The share of the picture the islands are sized to fill before the pack.
constexpr f32 kFill = 0.6f;
/// Texels of clear space round every island, and as many rings of dilation.
constexpr u32 kPadding = 4;
/// An island laid out this many times larger than its shape asks for is a
/// source layout stretched to a line; it is charted from its faces instead.
constexpr f32 kStretched = 4.0f;
constexpr const char* kPartLayer = "print.part";

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

f32 Length(const Vector3f& a) {
    return std::sqrt(Dot(a, a));
}

/// The three corner halfedges of a triangle face, or false for anything else.
bool Corners(const geom::Topology& topology, geom::FaceId face, std::array<geom::HalfedgeId, 3>& out) {
    u32 n = 0;
    for (const geom::HalfedgeId h : topology.fh(face)) {
        if (n == 3)
            return false;
        out[n++] = h;
    }
    return n == 3;
}

/// What one texel holds: its colour and how sure it is. 0 is empty, 1 a
/// fallback (a face too small to cover a sample, or the dilation), 1 + n a
/// face that covered n of its four samples.
struct Canvas {
    u32 size = 0;
    std::vector<std::array<u8, 4>> colour;
    std::vector<u8> weight;

    explicit Canvas(u32 resolution)
        : size(resolution), colour(static_cast<std::size_t>(resolution) * resolution, {0, 0, 0, 255}),
          weight(static_cast<std::size_t>(resolution) * resolution, 0) {}

    void put(u32 x, u32 y, const Vector4f& c, u8 sure) {
        const std::size_t i = static_cast<std::size_t>(y) * size + x;
        if (sure < weight[i])
            return;
        weight[i] = sure;
        colour[i] = {static_cast<u8>(std::lround(std::clamp(c.x, 0.0f, 1.0f) * 255.0f)),
                     static_cast<u8>(std::lround(std::clamp(c.y, 0.0f, 1.0f) * 255.0f)),
                     static_cast<u8>(std::lround(std::clamp(c.z, 0.0f, 1.0f) * 255.0f)), 255};
    }

    /// Spreads the painted texels @p rings rings outward, so a sampler's
    /// filter at an island's edge reads the island's colour, not the gap's.
    void dilate(u32 rings) {
        const i32 n = static_cast<i32>(size);
        std::vector<std::pair<std::size_t, std::array<u8, 4>>> grown;
        for (u32 ring = 0; ring < rings; ++ring) {
            grown.clear();
            for (i32 y = 0; y < n; ++y) {
                for (i32 x = 0; x < n; ++x) {
                    const std::size_t i = static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x);
                    if (weight[i] != 0)
                        continue;
                    u32 sum[3] = {0, 0, 0};
                    u32 count = 0;
                    for (i32 dy = -1; dy <= 1; ++dy) {
                        for (i32 dx = -1; dx <= 1; ++dx) {
                            const i32 nx = x + dx;
                            const i32 ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= n || ny >= n)
                                continue;
                            const std::size_t j = static_cast<std::size_t>(ny) * size + static_cast<std::size_t>(nx);
                            if (weight[j] == 0)
                                continue;
                            for (u32 c = 0; c < 3; ++c)
                                sum[c] += colour[j][c];
                            ++count;
                        }
                    }
                    if (count != 0)
                        grown.push_back({i,
                                         {static_cast<u8>(sum[0] / count), static_cast<u8>(sum[1] / count),
                                          static_cast<u8>(sum[2] / count), 255}});
                }
            }
            for (const auto& [i, c] : grown) {
                colour[i] = c;
                weight[i] = 1;
            }
        }
    }

    /// What no island reaches takes the mean of what they paint, returned.
    std::array<u8, 4> fillGaps() {
        u64 sum[3] = {0, 0, 0};
        u64 count = 0;
        for (std::size_t i = 0; i < weight.size(); ++i) {
            if (weight[i] == 0)
                continue;
            for (u32 c = 0; c < 3; ++c)
                sum[c] += colour[i][c];
            ++count;
        }
        if (count == 0)
            return {128, 128, 128, 255};
        const std::array<u8, 4> mean{static_cast<u8>(sum[0] / count), static_cast<u8>(sum[1] / count),
                                     static_cast<u8>(sum[2] / count), 255};
        for (std::size_t i = 0; i < weight.size(); ++i)
            if (weight[i] == 0)
                colour[i] = mean;
        return mean;
    }
};

} // namespace

std::optional<PrintAtlas> BakePrintAtlas(wem::Mesh& mesh, u32 resolution, f32 mmPerUnit, const FaceColour& colour) {
    namespace names = geom::names;
    if (resolution == 0 || (!mesh.hasConnectivity() && !mesh.ensureConnectivity().ok()))
        return std::nullopt;
    const geom::Topology& topology = std::as_const(mesh).topology();
    const u32 halfedges = topology.halfedgeCount();
    const u32 faces = topology.faceCount();

    // The source's sets and colours, kept aside: the atlas takes uv0's place.
    std::vector<Vector2f> source[2];
    for (u32 s = 0; s < 2; ++s) {
        const std::span<const Vector2f> uv = mesh.attributes.get<const Vector2f>(names::uv(s), geom::Domain::Halfedge);
        source[s].assign(uv.begin(), uv.end());
        source[s].resize(halfedges, Vector2f{0.0f, 0.0f});
    }
    std::vector<std::array<u8, 4>> tints;
    {
        const std::span<const std::array<u8, 4>> c =
            mesh.attributes.get<const std::array<u8, 4>>(names::color(0), geom::Domain::Halfedge);
        tints.assign(c.begin(), c.end());
        tints.resize(halfedges, {255, 255, 255, 255});
    }
    std::vector<u32> parts;
    {
        const std::span<const u32> p = mesh.attributes.get<const u32>(kPartLayer, geom::Domain::Face);
        parts.assign(p.begin(), p.end());
        parts.resize(faces, 0);
    }
    // Every layer made before any span is held: a new layer may move the rest.
    mesh.attributes.getOrCreate<Vector2f>(names::uv(0), geom::Domain::Halfedge, geom::AttrType::F32x2);
    mesh.attributes.getOrCreate<u8>(names::uvSeam(0), geom::Domain::Edge, geom::AttrType::Bool);
    const std::span<const Vector3f> positions =
        mesh.attributes.get<const Vector3f>(names::kPosition, geom::Domain::Vertex);
    {
        // One material's island never shares texels with another's.
        const std::span<u8> seam = mesh.attributes.getOrCreate<u8>(names::uvSeam(0), geom::Domain::Edge, geom::AttrType::Bool);
        std::fill(seam.begin(), seam.end(), u8{0});
        for (u32 e = 0; e < topology.edgeCount() && e < seam.size(); ++e) {
            const geom::EdgeId edge(e);
            if (topology.isDeleted(edge) || topology.isBoundary(edge))
                continue;
            const geom::FaceId a = topology.face(geom::Topology::halfedge(edge, 0));
            const geom::FaceId b = topology.face(geom::Topology::halfedge(edge, 1));
            if (parts[a.index()] != parts[b.index()])
                seam[e] = 1;
        }
    }

    f64 area = 0.0;
    for (u32 f = 0; f < faces; ++f) {
        std::array<geom::HalfedgeId, 3> h;
        if (topology.isDeleted(geom::FaceId(f)) || !Corners(topology, geom::FaceId(f), h))
            continue;
        const Vector3f a = positions[topology.from(h[0]).index()];
        area += 0.5 * Length(Cross(positions[topology.from(h[1]).index()] - a, positions[topology.from(h[2]).index()] - a));
    }
    if (area <= 0.0)
        return std::nullopt;
    const f32 density = static_cast<f32>(resolution) * std::sqrt(kFill / static_cast<f32>(area));
    const f32 uvPerUnit = density / static_cast<f32>(resolution);

    PrintAtlas out;
    uvs::UvIslands islands = uvs::BuildUvIslands(mesh, 0);
    {
        std::vector<u32> all(islands.count);
        for (u32 i = 0; i < islands.count; ++i)
            all[i] = i;
        uvs::MatchDensity(mesh, islands, all, 0, density, resolution);
    }

    // A source layout stretched to a line, or with no area but some length,
    // cannot be scaled to its shape: each of its faces is charted on its own.
    {
        std::vector<u32> chart;
        for (u32 i = 0; i < islands.count; ++i) {
            const uvs::UvBounds bounds = uvs::BoundsOf(mesh, islands, i, 0);
            if (bounds.empty)
                continue;
            Vector3f low{0.0f, 0.0f, 0.0f};
            Vector3f high{0.0f, 0.0f, 0.0f};
            bool first = true;
            for (const u32 f : islands.facesOf(i)) {
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                    const Vector3f& p = positions[topology.from(h).index()];
                    if (first) {
                        low = high = p;
                        first = false;
                    }
                    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
                }
            }
            const f32 expected = uvPerUnit * Length(high - low);
            const f32 laid = std::sqrt(bounds.width() * bounds.width() + bounds.height() * bounds.height());
            if (laid > kStretched * expected + 1.0f / static_cast<f32>(resolution))
                chart.push_back(i);
        }
        if (!chart.empty()) {
            const std::span<Vector2f> atlas = mesh.attributes.get<Vector2f>(names::uv(0), geom::Domain::Halfedge);
            const std::span<u8> seam = mesh.attributes.get<u8>(names::uvSeam(0), geom::Domain::Edge);
            for (const u32 i : chart) {
                for (const u32 f : islands.facesOf(i)) {
                    std::array<geom::HalfedgeId, 3> h;
                    if (!Corners(topology, geom::FaceId(f), h))
                        continue;
                    const Vector3f p0 = positions[topology.from(h[0]).index()];
                    const Vector3f e1 = positions[topology.from(h[1]).index()] - p0;
                    const Vector3f e2 = positions[topology.from(h[2]).index()] - p0;
                    const Vector3f normal = Cross(e1, e2);
                    const f32 l1 = Length(e1);
                    const f32 ln = Length(normal);
                    for (u32 k = 0; k < 3; ++k) {
                        Vector2f uv{0.0f, 0.0f};
                        if (l1 > 0.0f && ln > 0.0f) {
                            const Vector3f u = e1 * (1.0f / l1);
                            const Vector3f v = Cross(normal * (1.0f / ln), u);
                            const Vector3f d = positions[topology.from(h[k]).index()] - p0;
                            uv = {Dot(d, u) * uvPerUnit, Dot(d, v) * uvPerUnit};
                        }
                        atlas[h[k].index()] = uv;
                        seam[geom::Topology::edge(h[k]).index()] = 1;
                    }
                    ++out.charted;
                }
            }
            islands = uvs::BuildUvIslands(mesh, 0);
        }
    }

    std::vector<u8> movable(islands.count, 1);
    uvs::PackOptions pack;
    pack.resolution = resolution;
    pack.padding = kPadding;
    pack.rotate = true;
    // Two parts the source stacked on one patch may differ in colour here.
    pack.keepStacks = false;
    pack.movable = movable;
    pack.leavePinned = false;
    pack.allowScale = true;
    pack.refuseTiling = false;
    const uvs::PackResult packed = uvs::Pack(mesh, islands, 0, pack);
    out.islands = islands.count;
    out.packScale = packed.scaled;
    out.texelsPerMm = mmPerUnit > 0.0f ? density * packed.scaled / mmPerUnit : 0.0f;

    // The raster: four samples a texel, each the print colour where it lands.
    const std::span<const Vector2f> atlas = mesh.attributes.get<const Vector2f>(names::uv(0), geom::Domain::Halfedge);
    Canvas canvas(resolution);
    const f32 res = static_cast<f32>(resolution);
    constexpr f32 kSub[4][2] = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}};
    const auto tintOf = [&](geom::HalfedgeId h) {
        const std::array<u8, 4>& t = tints[h.index()];
        return Vector4f{t[0] / 255.0f, t[1] / 255.0f, t[2] / 255.0f, t[3] / 255.0f};
    };
    for (u32 f = 0; f < faces; ++f) {
        std::array<geom::HalfedgeId, 3> h;
        if (topology.isDeleted(geom::FaceId(f)) || !Corners(topology, geom::FaceId(f), h))
            continue;
        Vector2f p[3];
        Vector2f src[3][2];
        Vector4f tint[3];
        for (u32 k = 0; k < 3; ++k) {
            p[k] = atlas[h[k].index()] * res;
            src[k][0] = source[0][h[k].index()];
            src[k][1] = source[1][h[k].index()];
            tint[k] = tintOf(h[k]);
        }
        const auto at = [&](f32 b0, f32 b1, f32 b2) {
            const Vector2f uv[2] = {src[0][0] * b0 + src[1][0] * b1 + src[2][0] * b2,
                                    src[0][1] * b0 + src[1][1] * b1 + src[2][1] * b2};
            return colour(f, uv, tint[0] * b0 + tint[1] * b1 + tint[2] * b2);
        };
        const f32 area2 = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
        bool covered = false;
        if (std::fabs(area2) > 1e-8f) {
            const f32 inv = 1.0f / area2;
            const i32 x0 = std::max(0, static_cast<i32>(std::floor(std::min({p[0].x, p[1].x, p[2].x}))));
            const i32 y0 = std::max(0, static_cast<i32>(std::floor(std::min({p[0].y, p[1].y, p[2].y}))));
            const i32 x1 = std::min(static_cast<i32>(resolution) - 1,
                                    static_cast<i32>(std::floor(std::max({p[0].x, p[1].x, p[2].x}))));
            const i32 y1 = std::min(static_cast<i32>(resolution) - 1,
                                    static_cast<i32>(std::floor(std::max({p[0].y, p[1].y, p[2].y}))));
            for (i32 y = y0; y <= y1; ++y) {
                for (i32 x = x0; x <= x1; ++x) {
                    Vector4f sum{0.0f, 0.0f, 0.0f, 0.0f};
                    u32 hits = 0;
                    for (const auto& s : kSub) {
                        const f32 sx = static_cast<f32>(x) + s[0];
                        const f32 sy = static_cast<f32>(y) + s[1];
                        const f32 b1 = ((sx - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (sy - p[0].y)) * inv;
                        const f32 b2 = ((p[1].x - p[0].x) * (sy - p[0].y) - (sx - p[0].x) * (p[1].y - p[0].y)) * inv;
                        const f32 b0 = 1.0f - b1 - b2;
                        constexpr f32 kEdge = -1e-4f;
                        if (b0 < kEdge || b1 < kEdge || b2 < kEdge)
                            continue;
                        sum = sum + at(b0, b1, b2);
                        ++hits;
                    }
                    if (hits == 0)
                        continue;
                    canvas.put(static_cast<u32>(x), static_cast<u32>(y), sum * (1.0f / static_cast<f32>(hits)),
                               static_cast<u8>(1 + hits));
                    covered = true;
                }
            }
        }
        if (!covered) {
            // Smaller than a sample: its texels still say its colour.
            const Vector4f c = at(1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f);
            const Vector2f centre = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
            for (const Vector2f& q : {centre, p[0], p[1], p[2]}) {
                const i32 x = std::clamp(static_cast<i32>(std::floor(q.x)), 0, static_cast<i32>(resolution) - 1);
                const i32 y = std::clamp(static_cast<i32>(std::floor(q.y)), 0, static_cast<i32>(resolution) - 1);
                canvas.put(static_cast<u32>(x), static_cast<u32>(y), c, 1);
            }
        }
    }
    canvas.dilate(kPadding);
    out.mean = canvas.fillGaps();

    out.image = tx::Texture::create2D(tx::PixelFormat::RGBA8, resolution, resolution, 1);
    const std::span<u8> px = out.image.mipData(0);
    for (std::size_t i = 0; i < canvas.colour.size(); ++i)
        std::copy(canvas.colour[i].begin(), canvas.colour[i].end(), px.begin() + static_cast<std::ptrdiff_t>(i * 4));
    mesh.attributes.remove(names::uvSeam(0), geom::Domain::Edge);
    mesh.attributes.remove(names::uv(1), geom::Domain::Halfedge);
    return out;
}

} // namespace whiteout::flakes::print
