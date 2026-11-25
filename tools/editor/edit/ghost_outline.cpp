#include "edit/ghost_outline.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace whiteout::flakes::edit {

namespace geom = wem::geom;

namespace {

/// Each vertex's id among the distinct positions, so the copies a UV seam or a
/// hard normal makes are one vertex. Distinct to a hundred-thousandth of the
/// mesh's size: a seam an exporter computed twice is a few ulps apart.
std::vector<u32> WeldByPosition(std::span<const Vector3f> positions) {
    Vector3f low = positions[0], high = positions[0];
    for (const Vector3f& p : positions) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const f64 cell = std::max(1e-12, 1e-5 * std::max({high.x - low.x, high.y - low.y, high.z - low.z}));
    using Key = std::array<i64, 3>;
    std::vector<Key> keys(positions.size());
    for (usize v = 0; v < positions.size(); ++v)
        keys[v] = {std::llround(positions[v].x / cell), std::llround(positions[v].y / cell),
                   std::llround(positions[v].z / cell)};
    std::vector<u32> order(positions.size());
    std::iota(order.begin(), order.end(), 0u);
    const auto less = [&](u32 a, u32 b) { return keys[a] < keys[b]; };
    std::sort(order.begin(), order.end(), less);
    std::vector<u32> weld(positions.size());
    u32 id = 0;
    for (usize i = 0; i < order.size(); ++i) {
        if (i > 0 && less(order[i - 1], order[i]))
            ++id;
        weld[order[i]] = id;
    }
    return weld;
}

struct EdgeUse {
    u32 low = 0, high = 0; ///< The welded ends, ordered.
    u32 face = 0;
    u32 a = 0, b = 0; ///< The vertices the face names.
};

} // namespace

std::vector<u32> FeatureEdges(const wem::Mesh& mesh, f32 creaseDeg) {
    std::vector<u32> out;
    const std::span<const Vector3f> positions =
        mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const geom::FaceSet& faces = mesh.faceSet();
    if (positions.empty() || faces.faceValence.empty())
        return out;
    const std::vector<u32> weld = WeldByPosition(positions);

    // Newell's normal per face, and a face that repeats an earlier one's
    // corners dropped.
    std::vector<Vector3f> normals(faces.faceValence.size(), Vector3f{0, 0, 0});
    std::vector<u8> kept(faces.faceValence.size(), 0);
    std::vector<std::pair<std::vector<u32>, u32>> corners;
    std::vector<EdgeUse> uses;
    u32 start = 0;
    for (u32 f = 0; f < faces.faceValence.size(); ++f) {
        const u32 count = faces.faceValence[f];
        if (start + count > faces.cornerVertex.size())
            break;
        const std::span<const u32> ring(faces.cornerVertex.data() + start, count);
        start += count;
        if (count < 3 || std::any_of(ring.begin(), ring.end(), [&](u32 v) { return v >= positions.size(); }))
            continue;
        Vector3f normal{0, 0, 0};
        for (u32 c = 0; c < count; ++c) {
            const Vector3f &p = positions[ring[c]], &q = positions[ring[(c + 1) % count]];
            normal.x += (p.y - q.y) * (p.z + q.z);
            normal.y += (p.z - q.z) * (p.x + q.x);
            normal.z += (p.x - q.x) * (p.y + q.y);
        }
        std::vector<u32> key;
        key.reserve(count);
        for (const u32 v : ring)
            key.push_back(weld[v]);
        std::sort(key.begin(), key.end());
        corners.push_back({std::move(key), f});
        normals[f] = normal.length_squared() > 1e-20f ? normal.normalized() : Vector3f{0, 0, 0};
        for (u32 c = 0; c < count; ++c) {
            const u32 a = ring[c], b = ring[(c + 1) % count];
            if (weld[a] == weld[b])
                continue;
            uses.push_back({std::min(weld[a], weld[b]), std::max(weld[a], weld[b]), f, a, b});
        }
    }
    std::stable_sort(corners.begin(), corners.end(),
                     [](const auto& x, const auto& y) { return x.first < y.first; });
    for (usize i = 0; i < corners.size(); ++i)
        if (i == 0 || corners[i].first != corners[i - 1].first)
            kept[corners[i].second] = 1;
    std::erase_if(uses, [&](const EdgeUse& use) { return !kept[use.face]; });

    std::sort(uses.begin(), uses.end(), [](const EdgeUse& x, const EdgeUse& y) {
        return x.low != y.low ? x.low < y.low : x.high != y.high ? x.high < y.high : x.face < y.face;
    });
    const f32 creaseCos = std::cos(creaseDeg * 3.14159265358979f / 180.0f);
    for (usize i = 0; i < uses.size();) {
        usize j = i + 1;
        while (j < uses.size() && uses[j].low == uses[i].low && uses[j].high == uses[i].high)
            ++j;
        bool feature = j - i != 2;
        if (!feature) {
            const Vector3f &n = normals[uses[i].face], &m = normals[uses[i + 1].face];
            feature = n.length_squared() > 0.0f && m.length_squared() > 0.0f && n.dot(m) < creaseCos;
        }
        if (feature) {
            out.push_back(uses[i].a);
            out.push_back(uses[i].b);
        }
        i = j;
    }
    return out;
}

std::vector<std::vector<u32>> ModelFeatureEdges(const wem::Model& model, usize budget, f32 creaseDeg) {
    std::vector<std::vector<u32>> edges;
    for (const f32 angle : {creaseDeg, std::max(creaseDeg, 60.0f), std::max(creaseDeg, 80.0f)}) {
        edges.clear();
        usize total = 0;
        for (const wem::Mesh& mesh : model.meshes) {
            edges.push_back(FeatureEdges(mesh, angle));
            total += edges.back().size() / 2;
        }
        if (total <= budget)
            break;
    }
    return edges;
}

std::vector<std::vector<u32>> OutlineEdges(const wem::Model& model, std::span<const std::vector<u32>> edges,
                                           std::span<const u8> nodes) {
    std::vector<std::vector<u32>> out(model.meshes.size());
    for (usize m = 0; m < model.meshes.size() && m < edges.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const auto touches = [&](u32 v) {
            if (v >= mesh.skin.vertexCount())
                return false;
            for (const geom::Influence& in : mesh.skin.forVertex(v))
                if (in.weight > 0.0f && in.bone < nodes.size() && nodes[in.bone])
                    return true;
            return false;
        };
        for (usize e = 0; e + 1 < edges[m].size(); e += 2)
            if (touches(edges[m][e]) || touches(edges[m][e + 1])) {
                out[m].push_back(edges[m][e]);
                out[m].push_back(edges[m][e + 1]);
            }
    }
    return out;
}

void SkinOutline(const wem::Model& model, std::span<const std::vector<u32>> outline,
                 std::span<const Matrix44f> skin, std::vector<Vector3f>& out) {
    for (usize m = 0; m < model.meshes.size() && m < outline.size(); ++m) {
        if (outline[m].empty())
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const Vector3f> rest =
            mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        // As `PosedPositions` skins, for the ends alone.
        const auto posed = [&](u32 v) {
            if (v >= rest.size())
                return Vector3f{0, 0, 0};
            if (v >= mesh.skin.vertexCount())
                return rest[v];
            Vector3f sum{0, 0, 0};
            f32 total = 0.0f;
            for (const geom::Influence& in : mesh.skin.forVertex(v))
                if (in.bone < skin.size()) {
                    sum = sum + transform_point(rest[v], skin[in.bone]) * in.weight;
                    total += in.weight;
                }
            return total > 0.0f ? sum * (1.0f / total) : rest[v];
        };
        for (const u32 v : outline[m])
            out.push_back(posed(v));
    }
}

} // namespace whiteout::flakes::edit
