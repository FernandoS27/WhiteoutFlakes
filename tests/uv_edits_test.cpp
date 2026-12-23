// U8 -- the UV workspace's commands (EDIT_MODE_UV_DESIGN.md §5-§8, §11;
// EDIT_MODE_UV_PLAN.md §13.2).
//
// A 4 x 2 sheet with two sets and a Reforged material whose normal map reads
// set 0, driven through the session and the element levels' views as the
// workspace drives them. Every command is one journal entry that undoes byte
// for byte; the first edit welds and a no-op leaves nothing behind; a cut stops
// the modelling tools' Linked; the tangents follow the normal map's set alone;
// a separating seam moves nothing, a slit re-solves and a locked one waits
// (EDIT_MODE_UV_REDESIGN.md §4.5); Sew brings the smaller side.

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/uv_edits.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/materials/material.h>
#include <whiteout/models/wem/native/m3_material.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <set>
#include <source_location>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

namespace {

constexpr u32 kColumns = 4;
constexpr u32 kRows = 2;

/// The sheet: @p columns x @p rows quads in the xy plane, set 0 the tile,
/// set 1 the tile at half size.
wem::Mesh Sheet(u32 columns, u32 rows) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "sheet";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    std::vector<geom::VertexId> v;
    for (u32 y = 0; y <= rows; ++y)
        for (u32 x = 0; x <= columns; ++x)
            v.push_back(builder.addVertex(Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0.0f}));
    const auto at = [&](u32 x, u32 y) { return v[y * (columns + 1) + x]; };
    for (u32 y = 0; y < rows; ++y) {
        for (u32 x = 0; x < columns; ++x) {
            const geom::VertexId corners[4] = {at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)};
            const u32 cx[4] = {x, x + 1, x + 1, x};
            const u32 cy[4] = {y, y, y + 1, y + 1};
            const geom::FaceId face = builder.addFace(corners, 0);
            for (u32 c = 0; c < 4; ++c) {
                const Vector2f tile{static_cast<f32>(cx[c]) / columns, static_cast<f32>(cy[c]) / rows};
                builder.setCornerAttr(face, c, geom::names::kNormal, Vector3f{0, 0, 1});
                builder.setCornerAttr(face, c, geom::names::uv(0), tile);
                builder.setCornerAttr(face, c, geom::names::uv(1), Vector2f{tile.x * 0.5f, tile.y * 0.5f});
            }
        }
    }
    return builder.build().mesh;
}

/// A Reforged layer with a diffuse and a normal map, both through set 0.
wem::Material Material() {
    wem::native::MdxMaterial block;
    wem::native::MdxLayer layer;
    layer.coordId = 0;
    layer.alpha = 1.0f;
    layer.isHd = true;
    layer.subTextures.push_back({0, wem::native::MdxSlotType::DiffuseMap});
    layer.subTextures.push_back({1, wem::native::MdxSlotType::NormalMap});
    block.layers.push_back(layer);
    wem::Material material;
    material.name = "sheet";
    wem::CompositeBody body;
    for (const auto& [texture, target] :
         {std::pair{0u, wem::SurfaceChannel::Color}, std::pair{1u, wem::SurfaceChannel::Normal}}) {
        wem::CompositeLayer l;
        l.input.texture = texture;
        l.input.uvSet = 0;
        l.target = target;
        body.layers.push_back(l);
    }
    material.InitCommon().body = std::move(body);
    material.SetNativeAuthoritative(std::move(block));
    return material;
}

wem::Document Fixture(u32 columns, u32 rows) {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    document.name = "sheet";
    wem::TextureRef diffuse;
    diffuse.path = "sheet.png";
    wem::TextureRef normal;
    normal.path = "sheet_normal.png";
    document.textures = {diffuse, normal};
    wem::Model model;
    model.name = "sheet";
    model.meshes.push_back(Sheet(columns, rows));
    model.addSlot("sheet");
    wem::ProfileMaterialSet set;
    set.profile = wem::ProfileId::Wc3Reforged;
    set.looks.looks.push_back(wem::Look{});
    set.resizeBindings(1);
    set.slotBindings[0].byLook[0] = 0;
    set.materials.push_back(Material());
    model.profileSets.push_back(std::move(set));
    document.models.push_back(std::move(model));
    return document;
}

/// The session and the levels' views, refreshed as the overlay does.
struct Bench {
    edit::EditSession session;
    edit::ElementViews views;
    std::vector<u8> offered;

    explicit Bench(u32 columns = kColumns, u32 rows = kRows)
        : session(Fixture(columns, rows), wem::ProfileId::Wc3Reforged) {
        session.UvView().live = false;
        session.UvView().mirror = false;
        Refresh();
    }
    edit::ElementScope Scope() {
        Refresh();
        return {session, views, offered};
    }
    wem::Mesh& Mesh() {
        return session.Document().models[0].meshes[0];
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
            const edit::ViewKey key{session.MeshNumbering(), session.TopologyNumbering(m),
                                    session.PositionNumbering(m), 0};
            std::unique_ptr<edit::PreparedMesh>& have = views.views[m];
            if (have && have->key == key)
                continue;
            wem::Mesh& document = model.meshes[m];
            have = std::make_unique<edit::PreparedMesh>(geom::IsModelled(document) ? edit::ModelledView(document, key)
                                                                                    : edit::PrepareView(document, key));
        }
    }
    u32 VertexAt(f32 x, f32 y) {
        const edit::PreparedMesh& view = *views.views[0];
        for (u32 v = 0; v < view.cast.positions.size(); ++v)
            if (view.cast.positions[v] == Vector3f{x, y, 0})
                return v;
        return wem::kInvalidIndex;
    }
    /// The side of the edge between two grid points whose face is on the
    /// left of it (the UV edge the selection names).
    u32 SideAt(f32 ax, f32 ay, f32 bx, f32 by) {
        const wem::Mesh& view = View();
        const geom::HalfedgeId h =
            view.topology().findHalfedge(geom::VertexId(VertexAt(ax, ay)), geom::VertexId(VertexAt(bx, by)));
        REQUIRE(h.valid());
        return view.topology().face(h).valid() ? h.value() : view.topology().opposite(h).value();
    }
    /// The vertical edges at column @p x, as UV edges.
    std::vector<u32> Column(u32 x) {
        std::vector<u32> out;
        for (u32 y = 0; y < kRows; ++y)
            out.push_back(SideAt(static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(x), static_cast<f32>(y + 1)));
        std::sort(out.begin(), out.end());
        return out;
    }
    void SelectEdges(const std::vector<u32>& edges) {
        session.UvView().level = edit::UvLevel::Edge;
        session.UvPicksToChange().ClearAt(edit::UvLevel::Edge);
        session.UvPicksToChange().Of(0).edges.SetAll(edges);
    }
    void SelectAllFaces() {
        session.UvView().level = edit::UvLevel::Face;
        std::vector<u32> faces(kColumns * kRows);
        for (u32 f = 0; f < faces.size(); ++f)
            faces[f] = f;
        session.UvPicksToChange().Of(0).faces.SetAll(faces);
    }
    void SelectFaces(const std::vector<u32>& faces) {
        session.UvView().level = edit::UvLevel::Face;
        session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
        session.UvPicksToChange().Of(0).faces.SetAll(faces);
    }
    u32 Islands(u32 set) {
        return uv::BuildUvIslands(View(), set).count;
    }
};

/// Runs @p command and holds it to one journal entry that undoes byte for
/// byte, the selection included, and redoes to what it made.
void JournalsOnce(Bench& bench, const std::function<edit::UvRefusal(const edit::ElementScope&)>& command,
                  const std::source_location where = std::source_location::current()) {
    INFO("called from line " << where.line());
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());
    const edit::UvSelections picks = bench.session.UvPicks();
    const usize entries = bench.session.JournalSize();
    const edit::UvRefusal refused = command(bench.Scope());
    INFO("refused: " << (refused.key ? refused.key : "(none)"));
    REQUIRE_FALSE(refused.Refused());
    REQUIRE(bench.session.JournalSize() == entries + 1);
    const std::vector<u8> after = wem::ReflectBytes(bench.session.Document());
    CHECK(after != before);
    REQUIRE(bench.session.Undo());
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
    CHECK(bench.session.UvPicks().meshes.size() == picks.meshes.size());
    REQUIRE(bench.session.Redo());
    CHECK(wem::ReflectBytes(bench.session.Document()) == after);
}

std::vector<Vector2f> UvsOf(const wem::Mesh& mesh, u32 set) {
    const std::span<const Vector2f> uvs = mesh.attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
    return std::vector<Vector2f>(uvs.begin(), uvs.end());
}

} // namespace

TEST_CASE("uv edits: the first edit welds, a no-op leaves nothing behind", "[edit][uv]") {
    Bench bench;
    REQUIRE_FALSE(geom::IsModelled(bench.Mesh()));
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());
    // Nothing is pinned: Unpin all changes nothing, journals nothing, and
    // leaves the file's mesh unwelded.
    CHECK_FALSE(edit::UnpinAll(bench.Scope()).Refused());
    CHECK(bench.session.JournalSize() == 0u);
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
    CHECK_FALSE(geom::IsModelled(bench.Mesh()));

    bench.session.UvView().level = edit::UvLevel::Vertex;
    const u32 corner = bench.SideAt(1, 1, 2, 1);
    bench.session.UvPicksToChange().Of(0).corners.SetAll({corner});
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Pin(s); });
    CHECK(geom::IsModelled(bench.Mesh()));
}

TEST_CASE("uv edits: a first visit alone is no edit, and Unwrap with nothing to do says so", "[edit][uv]") {
    // EDIT_MODE_UV_AUDIT.md U2: EnsureUvSet writes the file's layout as layers
    // and changes nothing, so a command that did only that journals nothing.
    Bench bench;
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());
    bench.session.UvView().level = edit::UvLevel::Face;
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    const edit::UvRefusal said = edit::Unwrap(bench.Scope());
    REQUIRE(said.key != nullptr);
    CHECK(std::string(said.key) == "edit.uv.unwrap.nothing");
    CHECK(bench.session.JournalSize() == 0u);
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
    CHECK_FALSE(geom::IsModelled(bench.Mesh()));
    CHECK_FALSE(edit::UnwrapHasWork(bench.Scope()));
    // Mirror marks with nothing marked to mirror.
    bench.session.UvView().mirror = true;
    CHECK_FALSE(edit::MirrorMarksCmd(bench.Scope()).Refused());
    CHECK(bench.session.JournalSize() == 0u);
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
}

TEST_CASE("uv edits: a slit waits dashed until Unwrap opens it", "[edit][uv]") {
    // EDIT_MODE_UV_AUDIT.md U4, with Live off: the lower half of column 2 is a
    // slit into the one island, pending; Unwrap opens it; the upper half then
    // separates the sheet in two, which is a cut with no solve at all.
    Bench bench;
    const u32 lower = bench.SideAt(2, 0, 2, 1);
    const u32 edge = geom::Topology::edge(geom::HalfedgeId(lower)).value();
    bench.SelectEdges({lower});
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    const auto stateOf = [&](u32 e) { return edit::MakeUvPickTarget(bench.View(), 0, 0).EdgeStateOf(e); };
    CHECK((stateOf(edge) & edit::UvPickTarget::kEdgePending) != 0);
    CHECK(edit::UnwrapHasWork(bench.Scope()));

    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Edge);
    bench.session.UvView().level = edit::UvLevel::Face;
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
    CHECK((stateOf(edge) & edit::UvPickTarget::kEdgePending) == 0);
    CHECK((stateOf(edge) & edit::UvPickTarget::kEdgeCut) != 0);
    CHECK_FALSE(edit::UnwrapHasWork(bench.Scope()));

    const u32 upper = bench.SideAt(2, 1, 2, 2);
    bench.SelectEdges({upper});
    const std::vector<Vector2f> opened = UvsOf(bench.View(), 0);
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    const u32 upperEdge = geom::Topology::edge(geom::HalfedgeId(upper)).value();
    CHECK((stateOf(upperEdge) & edit::UvPickTarget::kEdgePending) == 0);
    CHECK((stateOf(upperEdge) & edit::UvPickTarget::kEdgeCut) != 0);
    // No solve: not a coordinate moved.
    const std::vector<Vector2f> cut = UvsOf(bench.View(), 0);
    REQUIRE(cut.size() == opened.size());
    CHECK(std::memcmp(cut.data(), opened.data(), cut.size() * sizeof(Vector2f)) == 0);
}

TEST_CASE("uv edits: new pieces keep a slit open, and a locked island's slit waits", "[edit][uv]") {
    // U4 on the other paths: a new piece's landing would round a one-ulp
    // parting shut, so it is parted after the landing; and a locked island's
    // mark stays dashed for Unlock to open, not parted through its pins.
    const auto stateOf = [](Bench& bench, u32 e) { return edit::MakeUvPickTarget(bench.View(), 0, 0).EdgeStateOf(e); };
    {
        Bench bench;
        const u32 lower = bench.SideAt(2, 0, 2, 1);
        const u32 edge = geom::Topology::edge(geom::HalfedgeId(lower)).value();
        bench.SelectEdges({lower});
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
        bench.SelectAllFaces();
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
        CHECK((stateOf(bench, edge) & edit::UvPickTarget::kEdgePending) == 0);
        CHECK((stateOf(bench, edge) & edit::UvPickTarget::kEdgeCut) != 0);
        CHECK_FALSE(edit::UnwrapHasWork(bench.Scope()));
    }
    {
        Bench bench;
        bench.SelectAllFaces();
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::LockCmd(s); });
        const u32 lower = bench.SideAt(2, 0, 2, 1);
        const u32 edge = geom::Topology::edge(geom::HalfedgeId(lower)).value();
        bench.SelectEdges({lower});
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
        bench.SelectFaces({});
        edit::Unwrap(bench.Scope());
        CHECK((stateOf(bench, edge) & edit::UvPickTarget::kEdgePending) != 0);
    }
}

TEST_CASE("uv edits: three slits meeting all open, and a slit touching nothing is no work", "[edit][uv]") {
    // Where three slits meet inside an island, each ulp parting could land a
    // wedge where one parted before it lies, closing that mark again; each
    // goes to a place of its own. A slit with both ends inside and no other
    // mark shares its wedges at both ends: no solve opens it, so U has
    // nothing to do for it.
    const auto stateOf = [](Bench& bench, u32 e) { return edit::MakeUvPickTarget(bench.View(), 0, 0).EdgeStateOf(e); };
    {
        // Square, so its map is already conformal and LSCM gives it back to
        // the bit: every slit comes out of the solve closed, for the parting.
        Bench bench(6, 6);
        bench.session.UvView().unwrapMethod = 0;
        std::vector<u32> slits = {bench.SideAt(2, 3, 3, 3), bench.SideAt(3, 3, 4, 3), bench.SideAt(3, 2, 3, 3)};
        std::sort(slits.begin(), slits.end());
        bench.SelectEdges(slits);
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
        for (const u32 side : slits)
            CHECK((stateOf(bench, geom::Topology::edge(geom::HalfedgeId(side)).value()) &
                   edit::UvPickTarget::kEdgePending) != 0);
        bench.SelectFaces({});
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
        for (const u32 side : slits) {
            const u8 state = stateOf(bench, geom::Topology::edge(geom::HalfedgeId(side)).value());
            CHECK((state & edit::UvPickTarget::kEdgePending) == 0);
            CHECK((state & edit::UvPickTarget::kEdgeCut) != 0);
        }
        CHECK_FALSE(edit::UnwrapHasWork(bench.Scope()));
    }
    {
        Bench bench(6, 4);
        const u32 lone = bench.SideAt(1, 1, 1, 2);
        const u32 edge = geom::Topology::edge(geom::HalfedgeId(lone)).value();
        bench.SelectEdges({lone});
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
        const u8 state = stateOf(bench, edge);
        CHECK((state & edit::UvPickTarget::kEdgeMarked) != 0);
        CHECK((state & edit::UvPickTarget::kEdgePending) == 0);
        CHECK((state & edit::UvPickTarget::kEdgeCut) == 0);
        CHECK_FALSE(edit::UnwrapHasWork(bench.Scope()));
    }
}

TEST_CASE("uv edits: a cut is a stop for the modelling tools' Linked", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().live = true;
    bench.SelectEdges(bench.Column(2));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    CHECK(bench.Islands(0) == 2u);
    // The seam only separated the halves, so their corners still agree; one
    // moved, and the texture parts there.
    bench.SelectFaces({0, 1, 4, 5});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{-0.1f, 0.0f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }

    // `seam` was re-derived in the same commit: Linked from the left stops.
    const wem::Mesh& view = bench.View();
    const edit::PreparedMesh& prepared = *bench.views.views[0];
    geom::ElementSet start;
    start.faces = {0};
    const geom::ElementSet linked = geom::Linked(view, prepared.points, start, geom::LinkDelimit::Seam);
    CHECK(linked.faces.size() == kRows * 2);
}

TEST_CASE("uv edits: the tangents follow the normal map's set alone", "[edit][uv]") {
    Bench bench;
    REQUIRE(edit::NormalMapSets(bench.session.Document(), 0) == std::vector<u32>{0});
    const auto tangents = [&]() {
        const std::span<const Vector4f> t =
            bench.Mesh().attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
        return std::vector<Vector4f>(t.begin(), t.end());
    };
    // A commit on set 0 makes the tangents: the normal map reads it.
    bench.session.UvView().set = 0;
    bench.SelectAllFaces();
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Rotate90(s, true); });
    const std::vector<Vector4f> first = tangents();
    REQUIRE_FALSE(first.empty());

    // One on set 1 leaves them alone.
    bench.session.UvView().set = 1;
    bench.SelectAllFaces();
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Rotate90(s, true); });
    const std::vector<Vector4f> second = tangents();
    REQUIRE(second.size() == first.size());
    bool same = true;
    for (usize i = 0; i < first.size(); ++i)
        same = same && first[i].x == second[i].x && first[i].y == second[i].y && first[i].z == second[i].z;
    CHECK(same);

    // And one more on set 0 turns them with the map.
    bench.session.UvView().set = 0;
    bench.SelectAllFaces();
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Rotate90(s, true); });
    const std::vector<Vector4f> third = tangents();
    REQUIRE(third.size() == second.size());
    bool moved = false;
    for (usize i = 0; i < third.size(); ++i)
        moved = moved || third[i].x != second[i].x || third[i].y != second[i].y;
    CHECK(moved);
}

TEST_CASE("uv edits: a StarCraft II normal map names the set it reads, an empty slot none", "[edit][uv][sc2]") {
    wem::native::M3Standard standard;
    standard.diffuseLayer.emplace().texturePath = "diffuse.dds";
    standard.normalLayer.emplace().uvMapping = wem::native::M3UVMappingMode::ExplicitUV1;
    wem::Document document;
    document.models.emplace_back();
    wem::ProfileMaterialSet& set = document.models[0].profileSets.emplace_back();
    set.profile = wem::ProfileId::Sc2;
    const auto wear = [&](const wem::native::M3Standard& body) {
        wem::native::M3Material block;
        block.body = body;
        set.materials.assign(1, wem::Material{});
        set.materials[0].SetNativeAuthoritative(block);
    };
    // Shipped materials carry every slot; one with no texture draws nothing.
    wear(standard);
    CHECK(edit::NormalMapSets(document, 0).empty());
    standard.normalLayer->texturePath = "normal.dds";
    wear(standard);
    CHECK(edit::NormalMapSets(document, 0) == std::vector<u32>{1});
}

namespace {

/// Whether the two sides of the edge the UV edge @p h names hold one UV at
/// both ends: a mark there has moved nothing yet.
bool SidesAgree(Bench& bench, u32 h) {
    const std::vector<Vector2f> uvs = UvsOf(bench.View(), 0);
    const geom::Topology& topology = bench.View().topology();
    const geom::HalfedgeId side(h);
    const geom::HalfedgeId across = topology.opposite(side);
    const auto same = [&](geom::HalfedgeId a, geom::HalfedgeId b) {
        return uvs[a.value()].x == uvs[b.value()].x && uvs[a.value()].y == uvs[b.value()].y;
    };
    return same(side, topology.next(across)) && same(topology.next(side), across);
}

bool AnyTouched(Bench& bench) {
    const uv::UvIslands islands = uv::BuildUvIslands(bench.View(), 0);
    for (u32 island = 0; island < islands.count; ++island)
        if (uv::IslandIsFree(bench.View(), islands, island, 0))
            return true;
    return false;
}

void MoveSelection(Bench& bench, const Vector2f& by) {
    edit::UvTransformGesture gesture;
    REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
    edit::TrackTransform(bench.Scope(), gesture, by, 0.0f, Vector2f{1, 1});
    REQUIRE(edit::EndTransform(bench.Scope(), gesture));
}

} // namespace

TEST_CASE("uv edits: a separating seam moves nothing, a slit re-solves, a locked slit waits", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().live = true;
    const std::vector<Vector2f> start = UvsOf(bench.View(), 0);
    // Across the sheet: two pieces, each still a valid map of itself, so no
    // coordinate is written and nothing is touched (R§4.5).
    bench.SelectEdges(bench.Column(2));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    CHECK(bench.Islands(0) == 2u);
    {
        const std::vector<Vector2f> uvs = UvsOf(bench.View(), 0);
        const geom::Topology& topology = bench.View().topology();
        u32 moved = 0;
        for (u32 f = 0; f < kColumns * kRows; ++f)
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                moved += (uvs[h.value()].x != start[h.value()].x || uvs[h.value()].y != start[h.value()].y) ? 1 : 0;
        CHECK(moved == 0u);
        CHECK_FALSE(AnyTouched(bench));
    }
    REQUIRE(bench.session.Undo());

    // Half way up from the border: one piece on both sides, a slit, which
    // re-solves the sheet where it lies. Its map was squashed 2:1 into the
    // tile, so a re-solve moves it.
    const auto moved = [&]() {
        const std::vector<Vector2f> uvs = UvsOf(bench.View(), 0);
        const geom::Topology& topology = bench.View().topology();
        f32 most = 0.0f;
        for (u32 f = 0; f < kColumns * kRows; ++f)
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                most = std::max(most, (uvs[h.value()] - start[h.value()]).length());
        return most;
    };
    const u32 slit = bench.SideAt(2, 0, 2, 1);
    bench.SelectEdges({slit});
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    CHECK(bench.Islands(0) == 1u);
    CHECK(moved() > 0.05f);
    CHECK(AnyTouched(bench));
    REQUIRE(bench.session.Undo());

    // Locked: the slit waits, and the notice names the island and offers
    // Unlock, which re-solves it.
    bench.SelectAllFaces();
    REQUIRE_FALSE(edit::LockCmd(bench.Scope()).Refused());
    bench.SelectEdges({slit});
    const edit::UvRefusal waits = edit::MarkSelection(bench.Scope(), true);
    REQUIRE(waits.key != nullptr);
    CHECK(std::string(waits.key) == "edit.uv.live.locked_waits");
    CHECK(waits.name == "sheet");
    REQUIRE(waits.next.kind == edit::UvNextKind::Unlock);
    REQUIRE(waits.next.parts.size() == 1u);
    CHECK_FALSE(waits.next.parts[0].faces.empty());
    CHECK(moved() == 0.0f);
    bench.SelectAllFaces();
    REQUIRE_FALSE(edit::LockCmd(bench.Scope()).Refused());
    CHECK(moved() > 0.05f);
}

TEST_CASE("uv edits: a notice's button runs on what it names, as one step", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().live = true;
    bench.SelectAllFaces();
    REQUIRE_FALSE(edit::LockCmd(bench.Scope()).Refused());
    bench.SelectEdges({bench.SideAt(2, 0, 2, 1)});
    const edit::UvRefusal waits = edit::MarkSelection(bench.Scope(), true);
    REQUIRE(waits.next.kind == edit::UvNextKind::Unlock);
    // Whatever is selected when the button is pressed, it is the island the
    // notice names that the command runs on.
    for (const edit::UvLevel level :
         {edit::UvLevel::Vertex, edit::UvLevel::Edge, edit::UvLevel::Face, edit::UvLevel::Island})
        bench.session.UvPicksToChange().ClearAt(level);
    edit::SelectNext(bench.Scope(), waits.next);
    CHECK(bench.session.UvView().level == edit::UvLevel::Island);
    CHECK(bench.session.UvPicks().Find(0)->faces.Items().size() == kColumns * kRows);
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::LockCmd(s); });
    const uv::UvIslands islands = uv::BuildUvIslands(bench.View(), 0);
    CHECK_FALSE(uv::IslandIsPinned(bench.View(), islands, 0, 0));
}

TEST_CASE("uv edits: By angle's preview is what the command marks, and writes nothing", "[edit][uv]") {
    // The sheet folded up at its third column.
    Bench bench;
    const std::vector<u32> fold = bench.Column(3);
    for (Vector3f& p : bench.Mesh().attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        if (p.x > 3.0f)
            p = {3.0f, p.y, p.x - 3.0f};
    bench.views.views.clear();
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());
    std::vector<std::vector<u32>> edges;
    REQUIRE(edit::PreviewSeamsByAngle(bench.Scope(), 60.0f, edges));
    REQUIRE(edges.size() == 1);
    std::vector<u32> want;
    for (const u32 h : fold)
        want.push_back(geom::Topology::edge(geom::HalfedgeId(h)).value());
    std::sort(want.begin(), want.end());
    CHECK(edges[0] == want);
    // Flatter than the angle asks, and only among the faces selected.
    REQUIRE(edit::PreviewSeamsByAngle(bench.Scope(), 100.0f, edges));
    CHECK(edges[0].empty());
    bench.SelectFaces({0});
    REQUIRE(edit::PreviewSeamsByAngle(bench.Scope(), 60.0f, edges));
    CHECK(edges[0].empty());
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);

    bench.SelectFaces({});
    REQUIRE_FALSE(edit::SeamsByAngleCmd(bench.Scope(), 60.0f).Refused());
    const wem::Mesh& view = bench.View();
    const std::span<const u8> marks = view.attributes.get<const u8>(geom::names::uvSeam(0), geom::Domain::Edge);
    std::vector<u32> marked;
    for (u32 e = 0; e < marks.size(); ++e)
        if (marks[e] != 0)
            marked.push_back(e);
    CHECK(marked == want);
}

TEST_CASE("uv edits: Sew brings the smaller side to the larger", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().live = true;
    // Cut one column off, 2 faces against 6, and move it away.
    bench.SelectEdges(bench.Column(1));
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    REQUIRE(bench.Islands(0) == 2u);
    bench.SelectFaces({0, 4});
    MoveSelection(bench, Vector2f{-0.2f, 0.1f});
    // Faces 1..3 and 5..7 are the larger side: it does not move.
    const std::vector<Vector2f> before = UvsOf(bench.View(), 0);
    bench.SelectEdges(bench.Column(1));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Sew(s); });
    CHECK(bench.Islands(0) == 1u);
    const std::vector<Vector2f> after = UvsOf(bench.View(), 0);
    const wem::Mesh& view = bench.View();
    u32 moved = 0;
    for (const u32 f : {1u, 2u, 3u, 5u, 6u, 7u})
        for (const geom::HalfedgeId h : view.topology().fh(geom::FaceId(f)))
            moved += (before[h.value()].x != after[h.value()].x || before[h.value()].y != after[h.value()].y) ? 1 : 0;
    CHECK(moved == 0u);
    for (const u32 h : bench.Column(1))
        CHECK(SidesAgree(bench, h));
}

TEST_CASE("uv edits: Clear seam sews what it joins", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().live = true;
    // Cut off and moved, as above; Shift+C over the cut is the Sew.
    bench.SelectEdges(bench.Column(1));
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    bench.SelectFaces({0, 4});
    MoveSelection(bench, Vector2f{-0.2f, 0.1f});
    bench.SelectEdges(bench.Column(1));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
    CHECK(bench.Islands(0) == 1u);
    for (const u32 h : bench.Column(1))
        CHECK(SidesAgree(bench, h));
}

TEST_CASE("uv edits: Clear wipes the active set alone, and it can be laid out again", "[edit][uv]") {
    Bench bench;
    bench.SelectEdges(bench.Column(2));
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt(1, 1, 2, 1)});
    REQUIRE_FALSE(edit::Pin(bench.Scope()).Refused());
    REQUIRE(bench.Islands(0) == 2u);
    const std::vector<Vector2f> other = UvsOf(bench.View(), 1);

    bench.session.UvView().set = 0;
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::ClearSetCmd(s); });
    const wem::Mesh& view = bench.View();
    CHECK(bench.Islands(0) == 1u);
    for (const Vector2f& p : UvsOf(view, 0))
        CHECK((p.x == 0.0f && p.y == 0.0f));
    for (const char* name : {"marks", "pins"}) {
        INFO(name);
        const std::string attribute = name[0] == 'm' ? geom::names::uvSeam(0) : geom::names::uvPin(0);
        const geom::Domain domain = name[0] == 'm' ? geom::Domain::Edge : geom::Domain::Halfedge;
        u32 set = 0;
        if (view.attributes.has(attribute, domain))
            for (const u8 bit : view.attributes.get<const u8>(attribute, domain))
                set += bit != 0 ? 1 : 0;
        CHECK(set == 0u);
    }
    CHECK(UvsOf(view, 1) == other);

    // And laid out again: a mark, then Unwrap over everything.
    bench.SelectEdges(bench.Column(2));
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    bench.SelectAllFaces();
    REQUIRE_FALSE(edit::Unwrap(bench.Scope()).Refused());
    CHECK(bench.Islands(0) == 2u);
    bool laid = false;
    for (const Vector2f& p : UvsOf(bench.View(), 0))
        laid = laid || p.x != 0.0f || p.y != 0.0f;
    CHECK(laid);
}

TEST_CASE("uv edits: every command is one entry that undoes", "[edit][uv]") {
    Bench bench;
    bench.SelectAllFaces();
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::LockCmd(s); });
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::LockCmd(s); });

    // An interior UV vertex dragged off true, then relaxed back.
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt(2, 1, 3, 1)});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.1f, 0.05f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt(2, 1, 3, 1)});
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::RelaxCmd(s, 4); });

    bench.SelectAllFaces();
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::U); });
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Rotate90(s, false); });
    JournalsOnce(bench, [](const edit::ElementScope& s) {
        uv::PackOptions options;
        options.resolution = 256;
        return edit::PackCmd(s, options);
    });
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::RectangleCmd(s); });

    // Two halves the same shape, stacked from the left.
    bench.SelectEdges(bench.Column(2));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    bench.SelectAllFaces();
    REQUIRE_FALSE(edit::Unwrap(bench.Scope()).Refused());
    // Align needs two islands in different places, which the two halves are
    // now: each moves whole until its right edge meets the selection's.
    bench.SelectAllFaces();
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Align(s, edit::UvAlign::Right); });
    bench.SelectAllFaces();
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = 0;
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::StackCmd(s); });

    // Straighten at the Edge level, over a run bent first: the unwrap left it
    // straight, and a straighten of a straight run changes nothing.
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt(1, 0, 2, 0)});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.0f, 0.05f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectEdges({bench.SideAt(0, 0, 1, 0), bench.SideAt(1, 0, 2, 0)});
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::StraightenCmd(s); });

    // Match density: the left half scaled up, and the right brought to the
    // median, which with every island touched is the median of them all.
    bench.SelectFaces({0, 1, 4, 5});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0, 0}, 0.0f, Vector2f{2, 2});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({2, 3, 6, 7});
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, 256); });

}

TEST_CASE("uv edits: a gesture journals once, on release", "[edit][uv]") {
    Bench bench;
    bench.SelectFaces({0});
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());
    edit::UvTransformGesture gesture;
    REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
    for (u32 frame = 1; frame <= 5; ++frame)
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.01f * frame, 0.0f}, 0.0f, Vector2f{1, 1});
    CHECK(bench.session.JournalSize() == 0u);
    REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    CHECK(bench.session.JournalSize() == 1u);
    REQUIRE(bench.session.Undo());
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);

    // Cancel puts it back with nothing journalled.
    REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
    edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.2f, 0.1f}, 0.3f, Vector2f{2, 2});
    edit::CancelTransform(bench.Scope(), gesture);
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
}

TEST_CASE("uv edits: selection commands in wedges", "[edit][uv]") {
    Bench bench;
    bench.SelectFaces({0});
    REQUIRE_FALSE(edit::UvSelect(bench.Scope(), edit::ElementCommand::Linked).Refused());
    CHECK(bench.session.UvPicks().Find(0)->faces.Count() == kColumns * kRows);
    REQUIRE_FALSE(edit::UvSelect(bench.Scope(), edit::ElementCommand::Invert).Refused());
    CHECK(bench.session.UvPicks().Find(0)->faces.Empty());
    REQUIRE_FALSE(edit::UvSelect(bench.Scope(), edit::ElementCommand::All).Refused());
    CHECK(bench.session.UvPicks().Find(0)->faces.Count() == kColumns * kRows);
    bench.SelectFaces({0});
    REQUIRE_FALSE(edit::UvSelect(bench.Scope(), edit::ElementCommand::Grow).Refused());
    CHECK(bench.session.UvPicks().Find(0)->faces.Count() > 1u);
}

TEST_CASE("uv edits: a Shift-click takes the way to it, at each level", "[edit][uv]") {
    // EDIT_MODE_REFINEMENT_PLAN.md §7.1: the way joins what is selected, the
    // click's own element with it, and nothing where there is nothing to start.
    Bench bench;
    const Vector3f none{0, 0, 0};
    bench.SelectFaces({});
    CHECK(edit::UvPathTo(bench.Scope(), edit::UvLevel::Face, 0, 3, none).empty());
    bench.SelectFaces({0});
    std::vector<u32> faces = edit::UvPathTo(bench.Scope(), edit::UvLevel::Face, 0, 3, none);
    std::sort(faces.begin(), faces.end());
    CHECK(faces == std::vector<u32>{0, 1, 2, 3});
    CHECK(edit::UvPathTo(bench.Scope(), edit::UvLevel::Island, 0, 3, none).empty());

    // Edges: up a column from its first to its last, as `J` walks it.
    const std::vector<u32> column = bench.Column(1);
    bench.SelectEdges({bench.SideAt(1, 0, 1, 1)});
    const u32 last = bench.SideAt(1, kRows - 1, 1, kRows);
    std::vector<u32> sides = edit::UvPathTo(bench.Scope(), edit::UvLevel::Edge, 0, last, none);
    sides.push_back(bench.SideAt(1, 0, 1, 1));
    std::sort(sides.begin(), sides.end());
    sides.erase(std::unique(sides.begin(), sides.end()), sides.end());
    for (const u32 side : column)
        CHECK(std::binary_search(sides.begin(), sides.end(), side));

    // Vertices, with column 2 cut: the way along the cut stays in the island it
    // was picked in, so no corner of the other side comes with it.
    bench.SelectEdges(bench.Column(2));
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    REQUIRE(bench.Islands(0) == 2u);
    const uv::UvIslands islands = uv::BuildUvIslands(bench.View(), 0);
    const auto wedge = [&](u32 corner) {
        const std::span<const u32> of = islands.cornersOf(islands.wedgeOf(geom::HalfedgeId(corner)));
        return std::vector<u32>(of.begin(), of.end());
    };
    const geom::Topology& topology = bench.View().topology();
    // The side whose face is on the left of the cut runs up it.
    const u32 up = topology.findHalfedge(geom::VertexId(bench.VertexAt(2, 0)), geom::VertexId(bench.VertexAt(2, 1))).value();
    const u32 top =
        topology.findHalfedge(geom::VertexId(bench.VertexAt(2, kRows)), geom::VertexId(bench.VertexAt(1, kRows))).value();
    const u32 island = islands.islandOf(topology.face(geom::HalfedgeId(up)).value());
    REQUIRE(islands.islandOf(topology.face(geom::HalfedgeId(top)).value()) == island);
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Vertex);
    bench.session.UvPicksToChange().Of(0).corners.SetAll(wedge(up));
    const std::vector<u32> corners = edit::UvPathTo(bench.Scope(), edit::UvLevel::Vertex, 0, top, none);
    REQUIRE_FALSE(corners.empty());
    std::set<u32> wedges;
    for (const u32 corner : corners) {
        wedges.insert(islands.wedgeOf(geom::HalfedgeId(corner)));
        CHECK(islands.islandOf(topology.face(geom::HalfedgeId(corner)).value()) == island);
    }
    CHECK(wedges.size() == kRows + 1);
}

TEST_CASE("uv edits: one selection, converted on every change of level", "[edit][uv]") {
    // EDIT_MODE_UV_AUDIT.md S4, Blender's rule: down takes what it touches, up
    // what it encloses, else what it touches -- so a round trip gives back a
    // selection like this one, not every one (a ring of faces gains its middle).
    Bench bench;
    bench.SelectFaces({0, 1});
    const auto picks = [&]() { return *bench.session.UvPicks().Find(0); };
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Vertex);
    CHECK(picks().faces.Empty());
    CHECK_FALSE(picks().corners.Empty());
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Face);
    CHECK(picks().faces.Items() == std::vector<u32>{0, 1});
    CHECK(picks().corners.Empty());
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Edge);
    CHECK(picks().edges.Count() == 7u); // two quads side by side: 4 + 4 - 1
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Face);
    CHECK(picks().faces.Items() == std::vector<u32>{0, 1});
    // One vertex encloses no face, so up takes the faces it touches.
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Vertex);
    const u32 corner = bench.SideAt(1, 1, 2, 1);
    const uv::UvIslands islands = uv::BuildUvIslands(bench.View(), 0);
    std::vector<u32> corners;
    for (const u32 c : islands.cornersOf(islands.wedgeOf(geom::HalfedgeId(corner))))
        corners.push_back(c);
    bench.session.UvPicksToChange().Of(0).corners.SetAll(corners);
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Face);
    CHECK(picks().faces.Count() == 4u); // the grid vertex at (1, 1) touches four quads
    // The Island level takes whole islands; a Replace clears every kind.
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Island);
    CHECK(picks().faces.Count() == kColumns * kRows);
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Island);
    CHECK(picks().faces.Empty());
    CHECK(picks().corners.Empty());
    CHECK(picks().edges.Empty());
}

TEST_CASE("uv edits: level conversion across a cut, and between vertices and edges", "[edit][uv]") {
    // Column 2 cut: its edges are two UV edges each, its vertices two wedges.
    Bench bench;
    bench.SelectEdges(bench.Column(2));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    REQUIRE(bench.Islands(0) == 2u);
    const auto picks = [&]() { return *bench.session.UvPicks().Find(0); };
    // Two quads either side of the cut: 4 + 4, the edge between them twice.
    bench.SelectFaces({1, 2});
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Edge);
    CHECK(picks().edges.Count() == 8u);
    // Up again: all eight held, so it is the two faces.
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Face);
    CHECK(picks().faces.Items() == std::vector<u32>{1, 2});
    // One UV edge on the cut is its own side's two wedges: face 2's at (2, 0)
    // and the one face 2 and face 6 share at (2, 1), three corners, where
    // the uncut edge's six would be.
    bench.SelectEdges({bench.SideAt(2, 1, 2, 0)});
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Vertex);
    CHECK(picks().corners.Count() == 3u);
    // Vertex to Edge: the two wedges enclose that one UV edge alone.
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Edge);
    CHECK(picks().edges.Items() == std::vector<u32>{bench.SideAt(2, 1, 2, 0)});
    // One wedge encloses no edge, so up takes the three it touches: face 2's
    // and face 6's sides of the cut, and the edge between the two faces.
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Vertex);
    const uv::UvIslands islands = uv::BuildUvIslands(bench.View(), 0);
    const std::span<const u32> wedge = islands.cornersOf(islands.wedgeOf(geom::HalfedgeId(bench.SideAt(2, 1, 2, 0))));
    bench.session.UvPicksToChange().Of(0).corners.SetAll(std::vector<u32>(wedge.begin(), wedge.end()));
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Edge);
    CHECK(picks().edges.Count() == 3u);
}

TEST_CASE("uv edits: a vertex selection goes through its faces to another set", "[edit][uv]") {
    // Set 1 is cut down column 1 where set 0 is not, so face 0's wedges there
    // are its own: after the switch it holds set 1's corners, fewer of them.
    Bench bench;
    bench.session.UvView().set = 1;
    bench.SelectEdges(bench.Column(1));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    bench.session.UvView().set = 0;
    bench.SelectFaces({0});
    edit::SetUvLevel(bench.Scope(), edit::UvLevel::Vertex);
    // (0, 0) one corner, (1, 0) two, (1, 1) four, (0, 1) two.
    CHECK(bench.session.UvPicks().Find(0)->corners.Count() == 9u);
    edit::SwitchUvSet(bench.Scope(), 1);
    CHECK(bench.session.UvView().set == 1u);
    const uv::UvIslands islands = uv::BuildUvIslands(bench.View(), 1);
    std::vector<u32> expected;
    for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(0)))
        for (const u32 c : islands.cornersOf(islands.wedgeOf(h)))
            expected.push_back(c);
    std::sort(expected.begin(), expected.end());
    std::vector<u32> held = bench.session.UvPicks().Find(0)->corners.Items();
    std::sort(held.begin(), held.end());
    CHECK(held == expected);
    CHECK(held.size() == 6u);
}

TEST_CASE("uv edits: a transform works about the pivot the workspace chose", "[edit][uv]") {
    // W3, on the sheet cut in two down column 2: turned half round about the
    // selection, the halves swap; about each island, each stays on itself;
    // scaled about the 2D cursor at the origin, the left half shrinks into
    // the tile's corner.
    const auto boundsOf = [](Bench& bench, u32 face) {
        const wem::Mesh& view = bench.View();
        const uv::UvIslands islands = uv::BuildUvIslands(view, 0);
        return uv::BoundsOf(view, islands, islands.islandOf(face), 0);
    };
    const auto near = [](const uv::UvBounds& b, Vector2f low, Vector2f high) {
        return std::abs(b.low.x - low.x) < 1e-5f && std::abs(b.low.y - low.y) < 1e-5f &&
               std::abs(b.high.x - high.x) < 1e-5f && std::abs(b.high.y - high.y) < 1e-5f;
    };
    const auto cut = [](Bench& bench) {
        bench.SelectEdges(bench.Column(2));
        REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
        bench.SelectAllFaces();
    };
    constexpr f32 kHalfTurn = 3.14159265358979f;
    {
        Bench bench;
        cut(bench);
        JournalsOnce(bench, [&](const edit::ElementScope& s) {
            return edit::TransformCmd(s, Vector2f{0, 0}, kHalfTurn, Vector2f{1, 1});
        });
        CHECK(near(boundsOf(bench, 0), Vector2f{0.5f, 0.0f}, Vector2f{1.0f, 1.0f}));
    }
    {
        Bench bench;
        cut(bench);
        bench.session.UvView().pivot = edit::UvPivot::Islands;
        JournalsOnce(bench, [&](const edit::ElementScope& s) {
            return edit::TransformCmd(s, Vector2f{0, 0}, kHalfTurn, Vector2f{1, 1});
        });
        CHECK(near(boundsOf(bench, 0), Vector2f{0.0f, 0.0f}, Vector2f{0.5f, 1.0f}));
        CHECK(near(boundsOf(bench, 2), Vector2f{0.5f, 0.0f}, Vector2f{1.0f, 1.0f}));
    }
    {
        Bench bench;
        cut(bench);
        bench.session.UvView().pivot = edit::UvPivot::Cursor;
        bench.session.UvView().cursor = Vector2f{0.0f, 0.0f};
        JournalsOnce(bench, [&](const edit::ElementScope& s) {
            return edit::TransformCmd(s, Vector2f{0, 0}, 0.0f, Vector2f{0.5f, 0.5f});
        });
        CHECK(near(boundsOf(bench, 0), Vector2f{0.0f, 0.0f}, Vector2f{0.25f, 0.5f}));
    }
}

TEST_CASE("uv edits: a drag in the session's slot: Undo cancels it, a command settles it", "[edit][uv]") {
    // W3 and §4.1, as the window holds its drag.
    Bench bench;
    bench.SelectFaces({0});
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());
    std::shared_ptr<edit::UvTransformGesture> gesture;
    const auto hold = [&]() {
        gesture = std::make_shared<edit::UvTransformGesture>();
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), *gesture).Refused());
        edit::EditSession::HostGesture host;
        std::shared_ptr<edit::UvTransformGesture> held = gesture;
        host.apply = [held](edit::EditSession& s) { edit::EndTransform(s, *held); };
        host.cancel = [held](edit::EditSession& s) { edit::CancelTransform(s, *held); };
        host.token = held.get();
        bench.session.BeginHostGesture(std::move(host));
        edit::TrackTransform(bench.Scope(), *gesture, Vector2f{0.1f, 0.0f}, 0.0f, Vector2f{1, 1});
    };
    hold();
    CHECK(bench.session.CanUndo());
    CHECK(bench.session.Unsaved());
    REQUIRE(bench.session.Undo());
    CHECK_FALSE(gesture->open);
    CHECK(bench.session.HostToken() == nullptr);
    CHECK(bench.session.JournalSize() == 0u);
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
    // A command lands the drag first, as its own entry, then does its own.
    hold();
    REQUIRE_FALSE(edit::Flip(bench.Scope(), edit::UvAxis::U).Refused());
    CHECK_FALSE(gesture->open);
    CHECK(bench.session.JournalSize() == 2u);
    REQUIRE(bench.session.Undo());
    REQUIRE(bench.session.Undo());
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
}

TEST_CASE("uv edits: entering with nothing selected takes the Mesh workspace's polygons", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().level = edit::UvLevel::Edge;
    bench.session.ElementPicksToChange().Of(0).At(edit::MeshLevel::Polygon).SetAll({2, 3});
    REQUIRE(edit::SeedUvSelection(bench.Scope()));
    CHECK(bench.session.UvView().level == edit::UvLevel::Face);
    CHECK(bench.session.UvPicks().Find(0)->faces.Items() == std::vector<u32>{2, 3});
    // A selection of its own is kept.
    bench.session.ElementPicksToChange().Of(0).At(edit::MeshLevel::Polygon).SetAll({5});
    CHECK_FALSE(edit::SeedUvSelection(bench.Scope()));
    CHECK(bench.session.UvPicks().Find(0)->faces.Items() == std::vector<u32>{2, 3});
}

TEST_CASE("uv edits: a first drag rebuilds at once, and a cancel puts it back", "[edit][uv]") {
    // EDIT_MODE_UV_AUDIT.md S6: the weld renumbers what the actor draws, so the
    // counters move as a first geometry edit's do.
    Bench bench;
    REQUIRE_FALSE(geom::IsModelled(bench.Mesh()));
    bench.SelectFaces({0});
    const u32 before = bench.session.TopologyNumbering(0);
    edit::UvTransformGesture gesture;
    REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
    CHECK(gesture.welded == std::vector<u32>{0});
    const u32 welded = bench.session.TopologyNumbering(0);
    CHECK(welded != before);
    edit::CancelTransform(bench.Scope(), gesture);
    CHECK_FALSE(geom::IsModelled(bench.Mesh()));
    CHECK(bench.session.TopologyNumbering(0) != welded);
    CHECK(bench.session.JournalSize() == 0u);
    // A drag that moved nothing ends as a cancel does.
    edit::UvTransformGesture still;
    REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), still).Refused());
    const u32 open = bench.session.TopologyNumbering(0);
    CHECK_FALSE(edit::EndTransform(bench.Scope(), still));
    CHECK_FALSE(geom::IsModelled(bench.Mesh()));
    CHECK(bench.session.TopologyNumbering(0) != open);
}

TEST_CASE("uv edits: the Mesh level sets the UV selection aside and gives it back", "[edit][uv]") {
    Bench bench;
    bench.SelectFaces({0, 1});
    const std::vector<u32> picked = bench.session.UvPicks().Find(0)->faces.Items();
    bench.session.UvView().meshLevel = true;
    CHECK(edit::ActiveUvPicks(bench.session).EmptyAt(edit::UvLevel::Face));
    // A command that needs a selection says so...
    const edit::UvRefusal flip = edit::Flip(bench.Scope(), edit::UvAxis::U);
    REQUIRE(flip.Refused());
    CHECK(std::string(flip.key) == "edit.uv.refused.empty_selection");
    // ...and one that does not does what it does with nothing selected: Unwrap
    // leaves the two faces joined, where at the Face level it cuts them out as
    // their own island, and makes the same bytes as a twin with none.
    Bench cut;
    cut.SelectFaces(picked);
    edit::Unwrap(cut.Scope());
    REQUIRE(cut.Islands(0) == 2u);
    Bench twin;
    twin.session.UvView().level = edit::UvLevel::Face;
    edit::Unwrap(twin.Scope());
    edit::Unwrap(bench.Scope());
    CHECK(bench.Islands(0) == 1u);
    CHECK(wem::ReflectBytes(bench.session.Document()) == wem::ReflectBytes(twin.session.Document()));
    // The selection commands are the meshes' here, which the overlay picks.
    REQUIRE_FALSE(edit::UvSelect(bench.Scope(), edit::ElementCommand::None).Refused());
    CHECK(bench.session.UvPicks().Find(0)->faces.Items() == picked);

    SECTION("a UV level brings it back") {
        bench.session.UvView().meshLevel = false;
        CHECK(edit::ActiveUvPicks(bench.session).Find(0)->faces.Items() == picked);
        JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::U); });
    }
    SECTION("a notice's button leaves the level for what it selects") {
        edit::UvNext next;
        next.kind = edit::UvNextKind::Select;
        next.parts.push_back({0, {}, {3}});
        edit::SelectNext(bench.Scope(), next);
        CHECK_FALSE(bench.session.UvView().meshLevel);
        CHECK(edit::ActiveUvPicks(bench.session).Find(0)->faces.Count() == kColumns * kRows);
    }
}
