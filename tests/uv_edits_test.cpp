// U8 -- the UV workspace's commands (EDIT_MODE_UV_DESIGN.md §5-§8, §11;
// EDIT_MODE_UV_PLAN.md §13.2).
//
// A 4 x 2 sheet with two sets and a Reforged material whose normal map reads
// set 0, driven through the session and the element levels' views as the
// workspace drives them. Every command is one journal entry that undoes byte
// for byte; the first edit welds and a no-op leaves nothing behind; a cut stops
// the modelling tools' Linked; the tangents follow the normal map's set alone;
// Live re-solves a free island and leaves a locked one's mark dashed; Sew
// brings the smaller side.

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
    // Freed, so Live re-solves it and the cut is a cut, not a dashed mark.
    bench.SelectAllFaces();
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::FreeLock(s); });
    bench.SelectEdges(bench.Column(2));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    CHECK(bench.Islands(0) == 2u);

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

TEST_CASE("uv edits: Live re-solves a free island and leaves a locked one's mark dashed", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().live = true;
    // Locked (the file placed it): the mark stays a mark.
    bench.SelectEdges(bench.Column(2));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    CHECK(bench.Islands(0) == 2u); // a mark cuts the island by definition
    {
        const std::vector<Vector2f> uvs = UvsOf(bench.View(), 0);
        const wem::Mesh& view = bench.View();
        const u32 h = bench.Column(2).front();
        const geom::HalfedgeId across = view.topology().opposite(geom::HalfedgeId(h));
        // Both sides still hold the same UVs: dashed.
        CHECK(uvs[h].x == uvs[view.topology().next(across).value()].x);
    }
    REQUIRE(bench.session.Undo());
    // Free: the same mark re-solves, and the two sides part.
    bench.SelectAllFaces();
    REQUIRE_FALSE(edit::FreeLock(bench.Scope()).Refused());
    bench.SelectEdges(bench.Column(2));
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    const std::vector<Vector2f> uvs = UvsOf(bench.View(), 0);
    const wem::Mesh& view = bench.View();
    const u32 h = bench.Column(2).front();
    const geom::HalfedgeId across = view.topology().opposite(geom::HalfedgeId(h));
    const Vector2f a = uvs[h];
    const Vector2f b = uvs[view.topology().next(across).value()];
    CHECK((a.x != b.x || a.y != b.y));
}

TEST_CASE("uv edits: Sew brings the smaller side to the larger", "[edit][uv]") {
    Bench bench;
    bench.session.UvView().live = true;
    bench.SelectAllFaces();
    REQUIRE_FALSE(edit::FreeLock(bench.Scope()).Refused());
    // Cut one column off: 2 faces against 6.
    bench.SelectEdges(bench.Column(1));
    REQUIRE_FALSE(edit::MarkSelection(bench.Scope(), true).Refused());
    REQUIRE(bench.Islands(0) == 2u);
    // Faces 1..3 and 5..7 are the larger side: it does not move.
    const std::vector<Vector2f> before = UvsOf(bench.View(), 0);
    bench.SelectEdges(bench.Column(1));
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::Sew(s); });
    CHECK(bench.Islands(0) == 1u);
    const std::vector<Vector2f> after = UvsOf(bench.View(), 0);
    const wem::Mesh& view = bench.View();
    u32 moved = 0;
    for (const u32 f : {2u, 3u, 6u, 7u})
        for (const geom::HalfedgeId h : view.topology().fh(geom::FaceId(f)))
            moved += (before[h.value()].x != after[h.value()].x || before[h.value()].y != after[h.value()].y) ? 1 : 0;
    CHECK(moved == 0u);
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
    JournalsOnce(bench, [](const edit::ElementScope& s) { return edit::FreeLock(s); });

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

    // Match density: the left half scaled up, the right half locked, and the
    // left brought back to the locked median.
    bench.SelectFaces({0, 1, 4, 5});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0, 0}, 0.0f, Vector2f{2, 2});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({2, 3, 6, 7});
    REQUIRE_FALSE(edit::FreeLock(bench.Scope()).Refused());
    bench.SelectFaces({0, 1, 4, 5});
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
