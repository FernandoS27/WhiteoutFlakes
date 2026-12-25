#include "core/mesh_overlay.h"

#include "core/tonemap_math.h"

#include <algorithm>
#include <bit>

namespace whiteout::flakes::renderer::core {

bool SetMeshElementFlags(MeshElementStates& states, MeshElementKind kind, u32 elementCount,
                         std::span<const u32> ids, u8 mask, u8 flags) {
    std::vector<u8>& v = kind == MeshElementKind::Vertex ? states.vertices
                         : kind == MeshElementKind::Face ? states.faces
                                                         : states.edges;
    bool changed = false;
    for (u32 id : ids) {
        if (id >= elementCount)
            continue;
        if (v.size() < elementCount) {
            // Clearing on an untouched geoset leaves it untouched.
            if ((flags & mask) == 0)
                continue;
            v.resize(elementCount, 0);
        }
        const u8 next = static_cast<u8>((v[id] & ~mask) | (flags & mask));
        changed |= next != v[id];
        v[id] = next;
    }
    return changed;
}

std::vector<MeshEdge> BuildMeshEdges(std::span<const u32> indices, u32 vertexCount) {
    std::vector<MeshEdge> edges;
    edges.reserve(indices.size() / 2);
    // The edges seen, in chains by bucket. An edge's bucket is its lower end
    // stepped by how far apart the ends are, so neighbours in the list have
    // neighbouring buckets, and a pole's edges each their own.
    constexpr u32 kNone = ~0u;
    const u32 buckets = std::bit_ceil(static_cast<u32>(indices.size() / 2) | 1u);
    std::vector<u32> first(buckets, kNone);
    std::vector<u32> next;
    next.reserve(indices.size() / 2);

    const u32 faceCount = static_cast<u32>(indices.size() / 3);
    for (u32 f = 0; f < faceCount; ++f) {
        const u32 tri[3] = {indices[3 * f], indices[3 * f + 1], indices[3 * f + 2]};
        if (tri[0] >= vertexCount || tri[1] >= vertexCount || tri[2] >= vertexCount)
            continue;
        for (u32 k = 0; k < 3; ++k) {
            const u32 a = std::min(tri[k], tri[(k + 1) % 3]);
            const u32 b = std::max(tri[k], tri[(k + 1) % 3]);
            if (a == b)
                continue;
            u32& chain = first[(a + (b - a) * 0x9E3779B1u) & (buckets - 1)];
            u32 at = chain;
            while (at != kNone && (edges[at].a != a || edges[at].b != b))
                at = next[at];
            if (at == kNone) {
                next.push_back(chain);
                chain = static_cast<u32>(edges.size());
                MeshEdge e;
                e.a = a;
                e.b = b;
                e.faces[0] = f;
                edges.push_back(e);
                continue;
            }
            MeshEdge& e = edges[at];
            // A triangle whose two corners repeat can name the same edge twice.
            if (e.faces[0] != f && e.faces[1] == kMeshNoFace)
                e.faces[1] = f;
        }
    }
    return edges;
}

namespace {

u8 StateAt(const std::vector<u8>& v, u32 i) {
    return i < v.size() ? v[i] : 0;
}

} // namespace

u8 MeshEdgeState(const MeshEdge& edge, const MeshElementStates& states) {
    const u8 ends = StateAt(states.vertices, edge.a) & StateAt(states.vertices, edge.b);
    u8 marks = ends & (kMeshElementSelected | kMeshElementHovered);
    bool allFacesHidden = true;
    for (u32 face : edge.faces) {
        if (face == kMeshNoFace)
            continue;
        const u8 s = StateAt(states.faces, face);
        marks |= s & (kMeshElementSelected | kMeshElementHovered);
        allFacesHidden &= (s & kMeshElementHidden) != 0;
    }
    const u8 anyEnd = StateAt(states.vertices, edge.a) | StateAt(states.vertices, edge.b);
    const bool hidden =
        (anyEnd & kMeshElementHidden) != 0 || (edge.faces[0] != kMeshNoFace && allFacesHidden);
    return static_cast<u8>(marks | (hidden ? kMeshElementHidden : 0));
}

bool AnyMarkedFace(const MeshElementStates& states) {
    return std::any_of(states.faces.begin(), states.faces.end(), [](u8 s) {
        return (s & (kMeshElementSelected | kMeshElementHovered)) != 0 &&
               (s & kMeshElementHidden) == 0;
    });
}

bool AnyMarkedElement(const MeshElementStates& states) {
    const auto marked = [](u8 s) {
        return (s & (kMeshElementSelected | kMeshElementHovered)) != 0 &&
               (s & kMeshElementHidden) == 0;
    };
    return std::any_of(states.vertices.begin(), states.vertices.end(), marked) ||
           std::any_of(states.faces.begin(), states.faces.end(), marked) ||
           std::any_of(states.edges.begin(), states.edges.end(), marked);
}

bool AnyElementFlag(const MeshElementStates& states) {
    const auto any = [](u8 s) { return s != 0; };
    return std::any_of(states.vertices.begin(), states.vertices.end(), any) ||
           std::any_of(states.faces.begin(), states.faces.end(), any) ||
           std::any_of(states.edges.begin(), states.edges.end(), any);
}

u8 GeosetMarkOf(std::span<const GeosetMark> marks, i32 geosetId) {
    const auto it = std::lower_bound(
        marks.begin(), marks.end(), geosetId,
        [](const GeosetMark& m, i32 id) { return m.geosetId < id; });
    return (it != marks.end() && it->geosetId == geosetId) ? it->flags : u8{0};
}

MeshOverlayLayout MeshOverlayLayoutFor(u32 vertexCount, u32 edgeCount, u32 faceCount,
                                       bool faceIds, bool faceGroups) {
    MeshOverlayLayout l;
    l.vertexCount = vertexCount;
    l.edgeCount = edgeCount;
    l.faceCount = faceCount;
    l.vertexBase = 0;
    l.edgeBase = vertexCount * kMeshOverlayVertexRecords;
    l.faceBase = l.edgeBase + edgeCount;
    l.faceIdBase = l.faceBase + faceCount;
    l.faceIdCount = faceIds ? (faceCount + 3) / 4 : 0;
    l.groupBase = l.faceIdBase + l.faceIdCount;
    l.groupCount = faceGroups ? (faceCount + 3) / 4 : 0;
    l.elementCount = l.groupBase + l.groupCount;
    return l;
}

void PackMeshOverlay(std::span<f32> out, const MeshOverlayGeometry& g,
                     const MeshElementStates* states, const MeshOverlayLayout& layout) {
    if (out.size() < static_cast<usize>(layout.elementCount) * 4)
        return;
    static const MeshElementStates kNone;
    const MeshElementStates& s = states ? *states : kNone;
    const bool skinned = g.boneWeights.size() >= static_cast<usize>(layout.vertexCount) * 4 &&
                         g.boneIndices.size() >= static_cast<usize>(layout.vertexCount) * 4;
    const bool normals = g.normals.size() >= layout.vertexCount;
    const bool soft = g.softWeights.size() >= layout.vertexCount;

    for (u32 v = 0; v < layout.vertexCount; ++v) {
        f32* r = &out[(layout.vertexBase + v * kMeshOverlayVertexRecords) * 4];
        const Vector3f p = v < g.positions.size() ? g.positions[v] : Vector3f{0, 0, 0};
        r[0] = p.x;
        r[1] = p.y;
        r[2] = p.z;
        r[3] = static_cast<f32>(StateAt(s.vertices, v));
        for (u32 k = 0; k < 4; ++k) {
            r[4 + k] = skinned ? static_cast<f32>(g.boneWeights[v * 4 + k]) / 255.0f : 0.0f;
            r[8 + k] = skinned ? static_cast<f32>(g.boneIndices[v * 4 + k]) : 0.0f;
        }
        const Vector3f n = normals ? g.normals[v] : Vector3f{0, 0, 0};
        r[12] = n.x;
        r[13] = n.y;
        r[14] = n.z;
        r[15] = soft ? g.softWeights[v] : 0.0f;
    }
    const bool faceIds = layout.faceIdCount != 0 && g.faceIds.size() >= layout.faceCount;
    for (u32 e = 0; e < layout.edgeCount && e < g.edges.size(); ++e) {
        f32* r = &out[(layout.edgeBase + e) * 4];
        const MeshEdge& edge = g.edges[e];
        r[0] = static_cast<f32>(edge.a);
        r[1] = static_cast<f32>(edge.b);
        r[2] = static_cast<f32>(MeshEdgeState(edge, s));
        // The edge's own state, which the shader ORs into the derived one.
        u8 own = StateAt(s.edges, e);
        if (faceIds && edge.faces[0] != kMeshNoFace && edge.faces[1] != kMeshNoFace &&
            g.faceIds[edge.faces[0]] == g.faceIds[edge.faces[1]])
            own |= kMeshElementDiagonal;
        r[3] = static_cast<f32>(own);
    }
    for (u32 f = 0; f < layout.faceCount; ++f) {
        f32* r = &out[(layout.faceBase + f) * 4];
        const bool valid = static_cast<usize>(f) * 3 + 2 < g.indices.size() &&
                           g.indices[f * 3] < layout.vertexCount &&
                           g.indices[f * 3 + 1] < layout.vertexCount &&
                           g.indices[f * 3 + 2] < layout.vertexCount;
        for (u32 k = 0; k < 3; ++k)
            r[k] = valid ? static_cast<f32>(g.indices[f * 3 + k]) : 0.0f;
        // A triangle that names a vertex the geoset does not have draws nothing.
        r[3] = static_cast<f32>(valid ? StateAt(s.faces, f) : kMeshElementHidden);
    }
    for (u32 q = 0; q < layout.faceIdCount; ++q) {
        f32* r = &out[(layout.faceIdBase + q) * 4];
        for (u32 k = 0; k < 4; ++k) {
            const u32 f = q * 4 + k;
            r[k] = faceIds && f < layout.faceCount ? static_cast<f32>(g.faceIds[f]) : 0.0f;
        }
    }
    const bool groups = g.faceGroups.size() >= layout.faceCount;
    for (u32 q = 0; q < layout.groupCount; ++q) {
        f32* r = &out[(layout.groupBase + q) * 4];
        for (u32 k = 0; k < 4; ++k) {
            const u32 f = q * 4 + k;
            r[k] = groups && f < layout.faceCount ? static_cast<f32>(g.faceGroups[f]) : 0.0f;
        }
    }
}

namespace {

void Rgb(f32 out[4], u32 packed, f32 alpha) {
    out[0] = static_cast<f32>(packed & 0xFFu) / 255.0f;
    out[1] = static_cast<f32>((packed >> 8) & 0xFFu) / 255.0f;
    out[2] = static_cast<f32>((packed >> 16) & 0xFFu) / 255.0f;
    out[3] = alpha;
}

void Set(f32 out[4], f32 r, f32 g, f32 b, f32 a) {
    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = a;
}

} // namespace

MeshOverlayColors MeshOverlayColorsFor(DebugView view, u32 teamColorRgb, u32 backgroundRgb,
                                       f32 hdrExposure, u32 selectedRgb, u32 hoveredRgb) {
    if (hdrExposure > 0.0f)
        return MeshOverlayColorsFor(view, teamColorRgb, backgroundRgb,
                                    DisplayCurve::Aces(hdrExposure), selectedRgb, hoveredRgb);
    return MeshOverlayDisplayColors(view, teamColorRgb, backgroundRgb, selectedRgb, hoveredRgb);
}

MeshOverlayColors MeshOverlayColorsFor(DebugView view, u32 teamColorRgb, u32 backgroundRgb,
                                       const DisplayCurve& hdr, u32 selectedRgb, u32 hoveredRgb) {
    MeshOverlayColors c =
        MeshOverlayDisplayColors(view, teamColorRgb, backgroundRgb, selectedRgb, hoveredRgb);
    for (f32* colour : {c.face, c.edge, c.vertex, c.selected, c.hovered, c.diagonal, c.wire})
        HdrMarkColorFor(hdr, colour);
    return c;
}

MeshOverlayColors MeshOverlayDisplayColors(DebugView view, u32 teamColorRgb, u32 backgroundRgb,
                                           u32 selectedRgb, u32 hoveredRgb) {
    MeshOverlayColors c;
    if (selectedRgb != kMeshMarkUnset)
        Rgb(c.selected, selectedRgb, 1.0f);
    if (hoveredRgb != kMeshMarkUnset)
        Rgb(c.hovered, hoveredRgb, 1.0f);
    f32 bg[4];
    Rgb(bg, backgroundRgb, 1.0f);
    const bool lightBackground = 0.2126f * bg[0] + 0.7152f * bg[1] + 0.0722f * bg[2] > 0.5f;
    // A see-through mesh is grey whatever team it is on, and has only the
    // background to read against too; the shader sets how much of it each face
    // lets through.
    if (view == DebugView::SeeThrough) {
        if (lightBackground)
            Set(c.face, 0.22f, 0.23f, 0.25f, 0.36f);
        else
            Set(c.face, 0.80f, 0.81f, 0.84f, 0.36f);
    } else {
        Rgb(c.face, teamColorRgb, 1.0f);
    }
    Set(c.vertex, 0.04f, 0.04f, 0.04f, 1.0f);
    if (lightBackground)
        Set(c.wire, 0.08f, 0.08f, 0.10f, 1.0f);
    else
        Set(c.wire, 0.85f, 0.87f, 0.90f, 1.0f);
    if (view == DebugView::Wireframe)
        for (i32 k = 0; k < 4; ++k)
            c.edge[k] = c.wire[k];
    else
        Set(c.edge, 0.02f, 0.02f, 0.02f, 0.85f);
    return c;
}

} // namespace whiteout::flakes::renderer::core
