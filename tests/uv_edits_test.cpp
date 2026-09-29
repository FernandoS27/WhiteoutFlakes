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
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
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

/// The sheet: `kColumns` x `kRows` quads in the xy plane, set 0 the tile,
/// set 1 the tile at half size.
wem::Mesh Sheet() {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "sheet";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    std::vector<geom::VertexId> v;
    for (u32 y = 0; y <= kRows; ++y)
        for (u32 x = 0; x <= kColumns; ++x)
            v.push_back(builder.addVertex(Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0.0f}));
    const auto at = [&](u32 x, u32 y) { return v[y * (kColumns + 1) + x]; };
    for (u32 y = 0; y < kRows; ++y) {
        for (u32 x = 0; x < kColumns; ++x) {
            const geom::VertexId corners[4] = {at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)};
            const u32 cx[4] = {x, x + 1, x + 1, x};
            const u32 cy[4] = {y, y, y + 1, y + 1};
            const geom::FaceId face = builder.addFace(corners, 0);
            for (u32 c = 0; c < 4; ++c) {
                const Vector2f tile{static_cast<f32>(cx[c]) / kColumns, static_cast<f32>(cy[c]) / kRows};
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

wem::Document Fixture() {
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
    model.meshes.push_back(Sheet());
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

    Bench() : session(Fixture(), wem::ProfileId::Wc3Reforged) {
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
