// The UV workspace's tools, each held to what EDIT_MODE_UV_DESIGN.md §5-§8
// says it makes -- not to "one journal entry", which uv_edits_test holds them
// to, but to the layout that comes out: an unwrap with no flipped face, a
// projection that keeps proportions, a straightened run on one line, a
// rectangle's boundary on four sides, a stack corner for corner, a pack with
// nothing on anything, a mirror that copies only what was marked.
//
// Driven through the session and the element levels' views, as the
// workspace's buttons drive them.

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/uv_edits.h"
#include "edit/uv_pick.h"
#include "export/uv_charts.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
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

wem::Document DocumentOf(wem::Mesh mesh) {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    document.name = "tools";
    wem::Model model;
    model.name = "tools";
    model.meshes.push_back(std::move(mesh));
    model.addSlot("tools");
    document.models.push_back(std::move(model));
    return document;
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
        offered.assign(model.meshes.size(), 1);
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

} // namespace

// ---- Unwrap (§6.1) --------------------------------------------------------------

TEST_CASE("uv tools: Unwrap refuses a closed island and flattens a cut cube with nothing turned over",
          "[edit][uv][tools]") {
    Bench bench(Cube());
    bench.SelectAllFaces();
    const edit::UvRefusal closed = edit::Unwrap(bench.Scope());
    REQUIRE(closed.Refused());
    CHECK(std::string(closed.key) == "edit.uv.refused.closed");

    // The cross: the top's four edges but one, and the four vertical edges
    // but one, open the cube into a single disc.
    bench.Mark({bench.EdgeAt({0, 0, 1}, {1, 0, 1}), bench.EdgeAt({1, 0, 1}, {1, 1, 1}),
                bench.EdgeAt({1, 1, 1}, {0, 1, 1}), bench.EdgeAt({0, 0, 0}, {0, 0, 1}),
                bench.EdgeAt({1, 0, 0}, {1, 0, 1}), bench.EdgeAt({1, 1, 0}, {1, 1, 1}),
                bench.EdgeAt({0, 1, 0}, {0, 1, 1})});
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(MeanStretch(bench.View(), islands, 0) < 1.25f);
}

TEST_CASE("uv tools: Unwrap with nothing selected re-solves the marked islands where they were",
          "[edit][uv][tools]") {
    // A map true to scale: each half re-solves onto itself.
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    const std::vector<Vector2f> before = bench.Uvs();
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    bench.session.UvView().level = edit::UvLevel::Face;
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 2u);
    INFO(Describe(bench.View(), islands, bench.Uvs()));
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(Overlap(bench.View(), islands, bench.Uvs()) == 0u);
    const std::vector<Vector2f> after = bench.Uvs();
    f32 moved = 0.0f;
    for (const u32 c : bench.Corners())
        moved = std::max(moved, (after[c] - before[c]).length());
    CHECK(moved < 1e-3f);
    CHECK(uv::IslandIsFree(bench.View(), islands, 0, 0));
}

TEST_CASE("uv tools: a re-unwrap of a squashed map stays upright, its size, on its place", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    const std::vector<Vector2f> before = bench.Uvs();
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    INFO(Describe(bench.View(), islands, bench.Uvs()));
    const std::vector<Vector2f> uvs = bench.Uvs();
    CHECK(Flipped(bench.View(), islands, uvs) == 0u);
    // Upright: the sheet's bottom edge is still level in the map.
    const u32 a = bench.SideAt({0, 0, 0}, {1, 0, 0});
    const u32 b = bench.SideAt({3, 0, 0}, {4, 0, 0});
    CHECK(uvs[a].y == Catch::Approx(uvs[b].y).margin(1e-3));
    // Its old area (1), about its old centre (0.5, 0.5).
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const Vector2f& p : bench.FaceUvs()) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    CHECK((high.x - low.x) * (high.y - low.y) == Catch::Approx(1.0f).epsilon(0.01));
    CHECK((high.x - low.x) / (high.y - low.y) == Catch::Approx(2.0f).epsilon(0.01));
    CHECK((low.x + high.x) * 0.5f == Catch::Approx(0.5f).margin(1e-3));
    CHECK((low.y + high.y) * 0.5f == Catch::Approx(0.5f).margin(1e-3));
    (void)before;
}

TEST_CASE("uv tools: a pin holds through Unwrap", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.session.UvView().level = edit::UvLevel::Vertex;
    const u32 corner = bench.SideAt({2, 1, 0}, {3, 1, 0});
    const uv::UvIslands islands = bench.Islands();
    std::vector<u32> corners;
    for (const u32 c : islands.cornersOf(islands.wedgeOf(geom::HalfedgeId(corner))))
        corners.push_back(c);
    bench.session.UvPicksToChange().Of(0).corners.SetAll(corners);
    Ran(edit::Pin(bench.Scope()));
    // Moved off true by hand, then unwrapped: the pin stays where it was put.
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.1f, 0.05f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    const Vector2f held = bench.Uvs()[corner];
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    const Vector2f after = bench.Uvs()[corner];
    CHECK(after.x == Catch::Approx(held.x).margin(1e-4));
    CHECK(after.y == Catch::Approx(held.y).margin(1e-4));
}

// ---- Relax, Straighten, Rectangle (§6.3, §6.4) ---------------------------------

TEST_CASE("uv tools: Relax takes the stretch out of a dragged vertex", "[edit][uv][tools]") {
    Bench bench(Grid(4, 4, 0, 0));
    bench.session.UvView().level = edit::UvLevel::Vertex;
    const u32 corner = bench.SideAt({2, 2, 0}, {3, 2, 0});
    bench.session.UvPicksToChange().Of(0).corners.SetAll({corner});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.15f, 0.1f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    const f32 dragged = MeanStretch(bench.View(), bench.Islands(), 0);
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({corner});
    Ran(edit::RelaxCmd(bench.Scope(), 20));
    const f32 relaxed = MeanStretch(bench.View(), bench.Islands(), 0);
    CHECK(relaxed < dragged);
    CHECK(Flipped(bench.View(), bench.Islands(), bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: Straighten puts a run of edges on one line", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.SelectAllFaces();
    Ran(edit::FreeLock(bench.Scope()));
    // The bottom row's inner points pushed off their line.
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt({2, 0, 0}, {3, 0, 0})});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.0f, 0.08f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    std::vector<u32> run;
    for (u32 x = 0; x < 4; ++x)
        run.push_back(bench.SideAt({static_cast<f32>(x), 0, 0}, {static_cast<f32>(x + 1), 0, 0}));
    bench.SelectEdges(run);
    Ran(edit::StraightenCmd(bench.Scope()));
    const std::vector<Vector2f> uvs = bench.Uvs();
    const f32 v = uvs[run.front()].y;
    for (const u32 h : run) {
        CHECK(uvs[h].y == Catch::Approx(v).margin(1e-4));
        CHECK(uvs[bench.View().topology().next(geom::HalfedgeId(h)).index()].y == Catch::Approx(v).margin(1e-4));
    }
    CHECK(Flipped(bench.View(), bench.Islands(), uvs) == 0u);
}

TEST_CASE("uv tools: Rectangle lays a bent island's boundary on four sides", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.SelectAllFaces();
    Ran(edit::FreeLock(bench.Scope()));
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt({4, 2, 0}, {3, 2, 0})});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.1f, 0.1f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({0});
    Ran(edit::RectangleCmd(bench.Scope()));
    const std::vector<Vector2f> uvs = bench.Uvs();
    const uv::UvIslands islands = bench.Islands();
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const u32 f : islands.facesOf(0))
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f))) {
            low = {std::min(low.x, uvs[h.index()].x), std::min(low.y, uvs[h.index()].y)};
            high = {std::max(high.x, uvs[h.index()].x), std::max(high.y, uvs[h.index()].y)};
        }
    // Every boundary corner on a side of the rectangle.
    const geom::Topology& topology = bench.View().topology();
    for (u32 h = 0; h < topology.halfedgeCount(); ++h) {
        if (!topology.face(geom::HalfedgeId(h)).valid() || topology.face(topology.opposite(geom::HalfedgeId(h))).valid())
            continue;
        const Vector2f p = uvs[h];
        const f32 off = std::min({std::abs(p.x - low.x), std::abs(p.x - high.x), std::abs(p.y - low.y),
                                  std::abs(p.y - high.y)});
        CHECK(off < 1e-4f);
    }
    // And the sides are the boundary's own lengths: twice as wide as high.
    CHECK((high.x - low.x) / (high.y - low.y) == Catch::Approx(2.0f).epsilon(0.02));
    CHECK(Flipped(bench.View(), islands, uvs) == 0u);
}

// ---- Project (§6.2) -------------------------------------------------------------

TEST_CASE("uv tools: a planar projection keeps proportions and waits in the strip, free", "[edit][uv][tools]") {
    // A tilted plane: its fit normal is not an axis.
    Bench bench(Grid(4, 2, 0, 0, [](f32 x, f32) { return 0.5f * x; }));
    bench.SelectAllFaces();
    const edit::ElementScope scope = bench.Scope();
    Ran(edit::ProjectCmd(scope, uv::ProjectShape::Planar,
                         edit::ProjectFrameOf(scope, uv::ProjectShape::Planar, edit::UvProjectAxis::Fit)));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(MeanStretch(bench.View(), islands, 0) == Catch::Approx(1.0f).margin(0.02));
    CHECK(uv::IslandIsFree(bench.View(), islands, 0, 0));
    for (const Vector2f& p : bench.FaceUvs())
        CHECK((p.x >= 1.0f - 1e-3f && p.x <= 2.001f));
}

TEST_CASE("uv tools: a cylinder projection opens a tube along one meridian", "[edit][uv][tools]") {
    Bench bench(Tube(8));
    bench.SelectAllFaces();
    const edit::ElementScope scope = bench.Scope();
    Ran(edit::ProjectCmd(scope, uv::ProjectShape::Cylinder,
                         edit::ProjectFrameOf(scope, uv::ProjectShape::Cylinder, edit::UvProjectAxis::Z)));
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    // Round in arc length against the height: an octagon's chords are within
    // a few percent of the circle's arc.
    CHECK(MeanStretch(bench.View(), islands, 0) < 1.05f);
    // The tube had no map at all, so there is no density to match: it waits
    // in the strip at a tile's size, not at the model's scale.
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const Vector2f& p : bench.FaceUvs()) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    INFO(Describe(bench.View(), islands, bench.Uvs()));
    CHECK(low.x >= 1.0f - 1e-3f);
    CHECK(std::max(high.x - low.x, high.y - low.y) < 2.0f);
    CHECK(std::max(high.x - low.x, high.y - low.y) > 0.1f);
    // Its wrap is a cut, and one ring of edges high.
    CHECK(bench.Marks().size() == 2u);
}

// ---- Arrange (§7) ---------------------------------------------------------------

TEST_CASE("uv tools: Flip, Rotate 90 and Align act on the selection's bounds", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.SelectAllFaces();
    const std::vector<Vector2f> start = bench.Uvs();
    Ran(edit::Flip(bench.Scope(), edit::UvAxis::U));
    std::vector<Vector2f> uvs = bench.Uvs();
    for (const u32 c : bench.Corners()) {
        CHECK(uvs[c].x == Catch::Approx(1.0f - start[c].x).margin(1e-5));
        CHECK(uvs[c].y == Catch::Approx(start[c].y).margin(1e-5));
    }
    CHECK(Flipped(bench.View(), bench.Islands(), uvs) == 0u);

    bench.SelectAllFaces();
    Ran(edit::Rotate90(bench.Scope(), true));
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const Vector2f& p : bench.FaceUvs()) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    CHECK(high.x - low.x == Catch::Approx(1.0f).margin(1e-5));
    CHECK(high.y - low.y == Catch::Approx(1.0f).margin(1e-5));

    // Two halves, the right one moved up; Align bottom brings both to one line.
    Bench two(Grid(4, 2, 0, 0));
    two.Mark({two.EdgeAt({2, 0, 0}, {2, 1, 0}), two.EdgeAt({2, 1, 0}, {2, 2, 0})});
    two.SelectFaces({2, 3, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(two.Scope(), gesture).Refused());
        edit::TrackTransform(two.Scope(), gesture, Vector2f{0.0f, -0.2f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(two.Scope(), gesture));
    }
    two.SelectAllFaces();
    Ran(edit::Align(two.Scope(), edit::UvAlign::Bottom));
    const uv::UvIslands islands = two.Islands();
    const std::vector<Vector2f> aligned = two.Uvs();
    REQUIRE(islands.count == 2u);
    f32 bottoms[2] = {-1e9f, -1e9f};
    for (u32 island = 0; island < 2; ++island)
        for (const u32 f : islands.facesOf(island))
            for (const geom::HalfedgeId h : two.View().topology().fh(geom::FaceId(f)))
                bottoms[island] = std::max(bottoms[island], aligned[h.index()].y);
    CHECK(bottoms[0] == Catch::Approx(bottoms[1]).margin(1e-5));
}

TEST_CASE("uv tools: Stack lays a twin corner for corner on the primary", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    // Unwrapped, the halves are twins in different places.
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    REQUIRE(bench.Islands().count == 2u);
    REQUIRE(uv::FindStacks(bench.View(), bench.Islands(), 0).empty());
    bench.SelectAllFaces();
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = 0;
    Ran(edit::StackCmd(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    const std::vector<std::vector<u32>> stacks = uv::FindStacks(bench.View(), islands, 0);
    REQUIRE(stacks.size() == 1u);
    CHECK(stacks[0].size() == 2u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: Match density brings a scaled island to the locked ones", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    // The right half at half size and locked out of the median; the left
    // locked at its size.
    bench.SelectFaces({2, 3, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0, 0}, 0.0f, Vector2f{0.5f, 0.5f});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({0, 1, 4, 5});
    Ran(edit::FreeLock(bench.Scope())); // Unwrap freed both: lock the left
    bench.SelectFaces({2, 3, 6, 7});
    Ran(edit::MatchDensityCmd(bench.Scope(), 1024));
    const uv::UvIslands islands = bench.Islands();
    const u32 left = islands.islandOf(0);
    const u32 right = islands.islandOf(2);
    CHECK(uv::TexelDensity(bench.View(), islands, right, 0, 1024) ==
          Catch::Approx(uv::TexelDensity(bench.View(), islands, left, 0, 1024)).epsilon(0.01));
}

// ---- Pack (§8) ------------------------------------------------------------------

TEST_CASE("uv tools: Pack lays the free islands in the tile round the locked ones", "[edit][uv][tools]") {
    // True to scale, so the column locked below stays inside the tile: a
    // locked island outside it is a tiling map, which Pack refuses.
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    // Four islands, one per column pair of rows, all stacked at the origin.
    bench.Mark({bench.EdgeAt({1, 0, 0}, {1, 1, 0}), bench.EdgeAt({1, 1, 0}, {1, 2, 0}),
                bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0}),
                bench.EdgeAt({3, 0, 0}, {3, 1, 0}), bench.EdgeAt({3, 1, 0}, {3, 2, 0})});
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    REQUIRE(bench.Islands().count == 4u);
    // The first column locked where it is.
    bench.SelectFaces({0, 4});
    Ran(edit::FreeLock(bench.Scope()));
    const std::vector<Vector2f> before = bench.Uvs();
    uv::PackOptions pack;
    pack.resolution = 256;
    pack.padding = 2;
    Ran(edit::PackCmd(bench.Scope(), pack));
    const std::vector<Vector2f> uvs = bench.Uvs();
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count == 4u);
    CHECK(Overlap(bench.View(), islands, uvs) == 0u);
    CHECK(Flipped(bench.View(), islands, uvs) == 0u);
    for (const Vector2f& p : bench.FaceUvs())
        CHECK((p.x >= -1e-4f && p.x <= 1.0001f && p.y >= -1e-4f && p.y <= 1.0001f));
    // The locked column did not move.
    for (const u32 f : {0u, 4u})
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f)))
            CHECK((uvs[h.index()].x == before[h.index()].x && uvs[h.index()].y == before[h.index()].y));
}

TEST_CASE("uv tools: an island with no area does not stop Pack placing the rest", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    REQUIRE(bench.Islands().count == 2u);
    // The right half squeezed to a point, the left moved off the tile; both
    // free (the unwrap freed them).
    bench.SelectFaces({2, 3, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0, 0}, 0.0f, Vector2f{0, 0});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({0, 1, 4, 5});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{3.0f, 0.0f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    uv::PackOptions pack;
    pack.resolution = 256;
    Ran(edit::PackCmd(bench.Scope(), pack));
    const std::vector<Vector2f> uvs = bench.Uvs();
    for (const u32 f : {0u, 1u, 4u, 5u})
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f)))
            CHECK((uvs[h.index()].x >= -1e-4f && uvs[h.index()].x <= 1.0001f));
}

TEST_CASE("uv tools: after Clear, Unwrap with nothing marked lays out what has no map", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    Ran(edit::ClearSetCmd(bench.Scope()));
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    bench.session.UvView().level = edit::UvLevel::Face;
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    const uv::UvBounds bounds = uv::BoundsOf(bench.View(), islands, 0, 0);
    CHECK((bounds.high.x - bounds.low.x) * (bounds.high.y - bounds.low.y) > 1e-3f);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
}

// ---- Seams (§5) -----------------------------------------------------------------

TEST_CASE("uv tools: Seams from shape then Unwrap make a cube's map with nothing on anything",
          "[edit][uv][tools]") {
    if (!ShapeChartsAvailable())
        SKIP("built without xatlas");
    Bench bench(Cube());
    Ran(edit::SeamsFromShapeCmd(bench.Scope(), 2.0f));
    CHECK_FALSE(bench.Marks().empty());
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    Ran(edit::Unwrap(bench.Scope()));
    uv::PackOptions pack;
    pack.resolution = 256;
    Ran(edit::PackCmd(bench.Scope(), pack));
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count >= 1u);
    for (u8 closed : islands.closed)
        CHECK(closed == 0);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(Overlap(bench.View(), islands, bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: Cut with Mirror copies what it marks, and a clear, and nothing else", "[edit][uv][tools]") {
    // Symmetric about y = 0, the rig's mirror plane.
    Bench bench(Grid(2, 4, 0, -2));
    const u32 old = bench.EdgeAt({1, 1, 0}, {1, 2, 0});
    bench.Mark({old}); // Mirror off: one side only
    REQUIRE(bench.Marks() == std::set<u32>{old});

    bench.session.UvView().mirror = true;
    const u32 cut = bench.EdgeAt({0, 1, 0}, {1, 1, 0});
    const u32 twin = bench.EdgeAt({0, -1, 0}, {1, -1, 0});
    bench.SelectEdges({bench.SideAt({0, 1, 0}, {1, 1, 0})});
    Ran(edit::MarkSelection(bench.Scope(), true));
    CHECK(bench.Marks() == std::set<u32>{old, cut, twin});

    bench.SelectEdges({bench.SideAt({0, 1, 0}, {1, 1, 0})});
    Ran(edit::MarkSelection(bench.Scope(), false));
    CHECK(bench.Marks() == std::set<u32>{old});
}

// ---- Selection (§10.2) ----------------------------------------------------------

TEST_CASE("uv tools: selection commands at the Edge level keep the sides the pick names", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    for (const edit::ElementCommand command :
         {edit::ElementCommand::Linked, edit::ElementCommand::Grow, edit::ElementCommand::All}) {
        bench.SelectEdges({bench.SideAt({1, 1, 0}, {2, 1, 0})});
        Ran(edit::UvSelect(bench.Scope(), command));
        const uv::UvIslands islands = bench.Islands();
        const std::vector<u32> items = bench.session.UvPicks().Find(0)->edges.Items();
        CHECK(items.size() > 1u);
        u32 foreign = 0;
        for (const u32 h : items)
            foreign += edit::UvEdgeSide(bench.View(), islands, h) != h ? 1 : 0;
        INFO("command " << static_cast<int>(command));
        CHECK(foreign == 0u);
    }
}
