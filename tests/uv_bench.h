#pragma once

// The UV tests' bench: a few meshes -- a mapped grid, an unmapped cube and
// tube -- in a session with the element levels' views refreshed as the overlay
// refreshes them, and the measures a layout is held to (turned-over faces,
// overlap, stretch). Shared by uv_tools_test and uv_workflow_test; one
// translation unit each, so everything here is internal.

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/uv_edits.h"
#include "edit/uv_pick.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

using namespace ::whiteout;
using namespace ::whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

namespace {


/// @p columns x @p rows quads over [x0, x0 + columns] x [y0, y0 + rows] at
/// height @p z(x, y), set 0 the tile -- squashed into it, or, @p true to
/// scale, at the sheet's own proportions.
wem::Mesh Grid(u32 columns, u32 rows, f32 x0, f32 y0, const std::function<f32(f32, f32)>& z = {},
               bool trueToScale = false) {
    const f32 across = static_cast<f32>(trueToScale ? std::max(columns, rows) : columns);
    const f32 down = static_cast<f32>(trueToScale ? std::max(columns, rows) : rows);
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "grid";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    std::vector<geom::VertexId> v;
    for (u32 y = 0; y <= rows; ++y)
        for (u32 x = 0; x <= columns; ++x) {
            const f32 px = x0 + static_cast<f32>(x);
            const f32 py = y0 + static_cast<f32>(y);
            v.push_back(builder.addVertex(Vector3f{px, py, z ? z(px, py) : 0.0f}));
        }
    const auto at = [&](u32 x, u32 y) { return v[y * (columns + 1) + x]; };
    for (u32 y = 0; y < rows; ++y)
        for (u32 x = 0; x < columns; ++x) {
            const geom::VertexId corners[4] = {at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)};
            const u32 cx[4] = {x, x + 1, x + 1, x};
            const u32 cy[4] = {y, y, y + 1, y + 1};
            const geom::FaceId face = builder.addFace(corners, 0);
            for (u32 c = 0; c < 4; ++c) {
                builder.setCornerAttr(face, c, geom::names::kNormal, Vector3f{0, 0, 1});
                builder.setCornerAttr(face, c, geom::names::uv(0),
                                      Vector2f{static_cast<f32>(cx[c]) / across, static_cast<f32>(cy[c]) / down});
            }
        }
    return builder.build().mesh;
}

/// A closed unit cube of six quads, every corner at the UV origin: new
/// geometry with no map, one closed island.
wem::Mesh Cube() {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "cube";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    std::vector<geom::VertexId> v;
    for (u32 i = 0; i < 8; ++i)
        v.push_back(builder.addVertex(
            Vector3f{static_cast<f32>(i & 1), static_cast<f32>((i >> 1) & 1), static_cast<f32>((i >> 2) & 1)}));
    // Outward, counter-clockwise.
    const u32 quads[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (const auto& q : quads) {
        const geom::VertexId corners[4] = {v[q[0]], v[q[1]], v[q[2]], v[q[3]]};
        const geom::FaceId face = builder.addFace(corners, 0);
        for (u32 c = 0; c < 4; ++c)
            builder.setCornerAttr(face, c, geom::names::uv(0), Vector2f{0, 0});
    }
    return builder.build().mesh;
}

/// An open tube of @p segments round the z axis, two rings high, unmapped.
wem::Mesh Tube(u32 segments) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "tube";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    std::vector<geom::VertexId> v;
    for (u32 ring = 0; ring < 3; ++ring)
        for (u32 s = 0; s < segments; ++s) {
            const f32 a = 6.2831853f * static_cast<f32>(s) / static_cast<f32>(segments);
            v.push_back(builder.addVertex(Vector3f{std::cos(a), std::sin(a), static_cast<f32>(ring)}));
        }
    for (u32 ring = 0; ring < 2; ++ring)
        for (u32 s = 0; s < segments; ++s) {
            const u32 n = (s + 1) % segments;
            const geom::VertexId corners[4] = {v[ring * segments + s], v[ring * segments + n],
                                               v[(ring + 1) * segments + n], v[(ring + 1) * segments + s]};
            const geom::FaceId face = builder.addFace(corners, 0);
            for (u32 c = 0; c < 4; ++c)
                builder.setCornerAttr(face, c, geom::names::uv(0), Vector2f{0, 0});
        }
    return builder.build().mesh;
}

wem::Document DocumentOf(std::vector<wem::Mesh> meshes) {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    document.name = "tools";
    wem::Model model;
    model.name = "tools";
    for (wem::Mesh& mesh : meshes)
        model.meshes.push_back(std::move(mesh));
    model.addSlot("tools");
    document.models.push_back(std::move(model));
    return document;
}

wem::Document DocumentOf(wem::Mesh mesh) {
    std::vector<wem::Mesh> one;
    one.push_back(std::move(mesh));
    return DocumentOf(std::move(one));
}

/// The session and the levels' views, refreshed as the overlay does.
struct Bench {
    edit::EditSession session;
    edit::ElementViews views;
    std::vector<u8> offered;

    explicit Bench(wem::Mesh mesh) : session(DocumentOf(std::move(mesh)), wem::ProfileId::Wc3Reforged) {
        session.UvView().live = false;
        session.UvView().mirror = false;
        Refresh();
    }
    explicit Bench(std::vector<wem::Mesh> meshes)
        : session(DocumentOf(std::move(meshes)), wem::ProfileId::Wc3Reforged) {
        session.UvView().live = false;
        session.UvView().mirror = false;
        Refresh();
    }
    /// A whole document: a rig, a file.
    explicit Bench(wem::Document document, wem::ProfileId profile = wem::ProfileId::Wc3Reforged)
        : session(std::move(document), profile) {
        session.UvView().live = false;
        session.UvView().mirror = false;
        Refresh();
    }
    const wem::Mesh& ViewOf(u32 m) {
        Refresh();
        return views.views[m]->View(session.Document().models[0], m);
    }
    edit::ElementScope Scope() {
        Refresh();
        return {session, views, offered};
    }
    const wem::Mesh& View() {
        Refresh();
        return views.views[0]->View(session.Document().models[0], 0);
    }
    void Refresh() {
        wem::Model& model = session.Document().models[0];
        views.views.resize(model.meshes.size());
        // Every mesh offered, unless a test took one out as the window's list does.
        offered.resize(model.meshes.size(), 1);
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            const edit::ViewKey key{session.MeshNumbering(), session.TopologyNumbering(m), session.PositionNumbering(m),
                                    0};
            std::unique_ptr<edit::PreparedMesh>& have = views.views[m];
            if (have && have->key == key)
                continue;
            wem::Mesh& document = model.meshes[m];
            have = std::make_unique<edit::PreparedMesh>(geom::IsModelled(document) ? edit::ModelledView(document, key)
                                                                                    : edit::PrepareView(document, key));
        }
    }
    uv::UvIslands Islands() {
        return uv::BuildUvIslands(View(), session.UvView().set);
    }
    std::vector<Vector2f> Uvs() {
        const std::span<const Vector2f> uvs =
            View().attributes.get<const Vector2f>(geom::names::uv(session.UvView().set), geom::Domain::Halfedge);
        return {uvs.begin(), uvs.end()};
    }
    /// The corners that belong to a face: a border halfedge's slot holds
    /// whatever it held, and no layout is read from it.
    std::vector<u32> Corners() {
        std::vector<u32> out;
        const geom::Topology& topology = View().topology();
        for (u32 h = 0; h < topology.halfedgeCount(); ++h)
            if (!topology.isDeleted(geom::HalfedgeId(h)) && topology.face(geom::HalfedgeId(h)).valid())
                out.push_back(h);
        return out;
    }
    /// The layout: the UVs of every face's corners.
    std::vector<Vector2f> FaceUvs() {
        const std::vector<Vector2f> uvs = Uvs();
        std::vector<Vector2f> out;
        for (const u32 h : Corners())
            out.push_back(uvs[h]);
        return out;
    }
    u32 VertexAt(const Vector3f& p) {
        const std::span<const Vector3f> positions =
            View().attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size(); ++v)
            if ((positions[v] - p).length() < 1e-4f)
                return v;
        return wem::kInvalidIndex;
    }
    /// The mesh edge between two positions.
    u32 EdgeAt(const Vector3f& a, const Vector3f& b) {
        const geom::HalfedgeId h =
            View().topology().findHalfedge(geom::VertexId(VertexAt(a)), geom::VertexId(VertexAt(b)));
        REQUIRE(h.valid());
        return geom::Topology::edge(h).value();
    }
    /// The UV edge (the side the pick names) of the edge between two positions.
    u32 SideAt(const Vector3f& a, const Vector3f& b) {
        const wem::Mesh& view = View();
        geom::HalfedgeId h = view.topology().findHalfedge(geom::VertexId(VertexAt(a)), geom::VertexId(VertexAt(b)));
        REQUIRE(h.valid());
        if (!view.topology().face(h).valid())
            h = view.topology().opposite(h);
        return edit::UvEdgeSide(view, Islands(), h.value());
    }
    void SelectFaces(std::vector<u32> faces) {
        session.UvView().level = edit::UvLevel::Face;
        session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
        session.UvPicksToChange().Of(0).faces.SetAll(faces);
    }
    void SelectAllFaces() {
        std::vector<u32> all(View().topology().faceCount());
        for (u32 f = 0; f < all.size(); ++f)
            all[f] = f;
        SelectFaces(all);
    }
    void SelectEdges(std::vector<u32> sides) {
        std::sort(sides.begin(), sides.end());
        session.UvView().level = edit::UvLevel::Edge;
        session.UvPicksToChange().ClearAt(edit::UvLevel::Edge);
        session.UvPicksToChange().Of(0).edges.SetAll(sides);
    }
    void Mark(const std::vector<u32>& edges) {
        REQUIRE_FALSE(edit::MarkEdges(Scope(), 0, edges, true).Refused());
    }
    std::set<u32> Marks() {
        std::set<u32> out;
        const wem::Mesh& view = View();
        const std::string name = geom::names::uvSeam(session.UvView().set);
        if (view.attributes.has(name, geom::Domain::Edge)) {
            const std::span<const u8> bits = view.attributes.get<const u8>(name, geom::Domain::Edge);
            for (u32 e = 0; e < bits.size(); ++e)
                if (bits[e] != 0)
                    out.insert(e);
        }
        return out;
    }
};

void Ran(const edit::UvRefusal& refusal) {
    INFO("refused: " << (refusal.key ? refusal.key : "(none)"));
    REQUIRE_FALSE(refusal.Refused());
}

/// Twice the signed UV area of face @p f.
f32 SignedArea(const wem::Mesh& mesh, const std::vector<Vector2f>& uvs, u32 f) {
    std::vector<Vector2f> ring;
    for (const geom::HalfedgeId h : mesh.topology().fh(geom::FaceId(f)))
        ring.push_back(uvs[h.index()]);
    f32 area = 0.0f;
    for (usize i = 0; i < ring.size(); ++i) {
        const Vector2f& a = ring[i];
        const Vector2f& b = ring[(i + 1) % ring.size()];
        area += a.x * b.y - b.x * a.y;
    }
    return area;
}

/// What a flattened layout must be: every face of an island turned the same
/// way and none of zero area. Counts the faces that are not.
u32 Flipped(const wem::Mesh& mesh, const uv::UvIslands& islands, const std::vector<Vector2f>& uvs) {
    u32 bad = 0;
    for (u32 island = 0; island < islands.count; ++island) {
        u32 positive = 0;
        u32 negative = 0;
        for (const u32 f : islands.facesOf(island)) {
            const f32 a = SignedArea(mesh, uvs, f);
            if (a > 1e-9f)
                ++positive;
            else if (a < -1e-9f)
                ++negative;
            else
                ++bad;
        }
        bad += std::min(positive, negative);
    }
    return bad;
}

/// Grid cells (at @p resolution) whose centre lies in faces of two different
/// islands: overlap, counted the way a texture would show it.
u32 Overlap(const wem::Mesh& mesh, const uv::UvIslands& islands, const std::vector<Vector2f>& uvs,
            u32 resolution = 128) {
    std::vector<u32> owner(resolution * resolution, wem::kInvalidIndex);
    u32 shared = 0;
    const geom::Topology& topology = mesh.topology();
    for (u32 island = 0; island < islands.count; ++island) {
        std::vector<u8> mine(resolution * resolution, 0);
        for (const u32 f : islands.facesOf(island)) {
            std::vector<Vector2f> ring;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                ring.push_back(uvs[h.index()]);
            for (usize t = 1; t + 1 < ring.size(); ++t) {
                const Vector2f a = ring[0], b = ring[t], c = ring[t + 1];
                const f32 area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                if (std::abs(area) < 1e-12f)
                    continue;
                for (u32 y = 0; y < resolution; ++y)
                    for (u32 x = 0; x < resolution; ++x) {
                        const Vector2f p{(x + 0.5f) / resolution, (y + 0.5f) / resolution};
                        const f32 w0 = ((b.x - p.x) * (c.y - p.y) - (c.x - p.x) * (b.y - p.y)) / area;
                        const f32 w1 = ((c.x - p.x) * (a.y - p.y) - (a.x - p.x) * (c.y - p.y)) / area;
                        const f32 w2 = 1.0f - w0 - w1;
                        if (w0 >= 0 && w1 >= 0 && w2 >= 0)
                            mine[y * resolution + x] = 1;
                    }
            }
        }
        for (u32 i = 0; i < mine.size(); ++i) {
            if (!mine[i])
                continue;
            if (owner[i] != wem::kInvalidIndex)
                ++shared;
            owner[i] = island;
        }
    }
    return shared;
}

/// Each island's UV bounds, for a failure to say where things went.
std::string Describe(const wem::Mesh& mesh, const uv::UvIslands& islands, const std::vector<Vector2f>& uvs) {
    std::string out;
    for (u32 island = 0; island < islands.count; ++island) {
        Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
        for (const u32 f : islands.facesOf(island))
            for (const geom::HalfedgeId h : mesh.topology().fh(geom::FaceId(f))) {
                low = {std::min(low.x, uvs[h.index()].x), std::min(low.y, uvs[h.index()].y)};
                high = {std::max(high.x, uvs[h.index()].x), std::max(high.y, uvs[h.index()].y)};
            }
        char line[160];
        std::snprintf(line, sizeof(line), "island %u (%zu faces): [%.4f, %.4f] - [%.4f, %.4f]\n", island,
                      islands.facesOf(island).size(), low.x, low.y, high.x, high.y);
        out += line;
    }
    return out;
}

f32 MeanStretch(const wem::Mesh& mesh, const uv::UvIslands& islands, u32 set) {
    const std::vector<f32> stretch = uv::FaceStretch(mesh, islands, set);
    f64 sum = 0.0;
    u32 n = 0;
    for (const f32 s : stretch)
        if (s > 0.0f) {
            sum += s;
            ++n;
        }
    return n ? static_cast<f32>(sum / n) : 0.0f;
}



/// Every corner of every face, in face order: an island's layout to the bit.
std::vector<Vector2f> CornersOfFaces(Bench& bench, const std::vector<u32>& faces) {
    const std::vector<Vector2f> uvs = bench.Uvs();
    std::vector<Vector2f> out;
    for (const u32 f : faces)
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f)))
            out.push_back(uvs[h.index()]);
    return out;
}

bool SameBits(const std::vector<Vector2f>& a, const std::vector<Vector2f>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(Vector2f)) == 0;
}

/// @p bench's 6 x 2 sheet separated into three 2 x 2 islands. Nothing is
/// touched: a separating seam writes no coordinate.
void CutInThree(Bench& bench) {
    std::vector<u32> cuts;
    for (const f32 x : {2.0f, 4.0f})
        for (const f32 y : {0.0f, 1.0f})
            cuts.push_back(bench.EdgeAt({x, y, 0}, {x, y + 1, 0}));
    bench.Mark(cuts);
}


} // namespace
