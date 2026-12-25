// R6 -- EDIT_MODE_UV_REDESIGN.md §13's workflows, W1-W17, each driven through
// the commands in its diagram's order on a fixture that has what the diagram's
// model has (a folded sleeve, a closed helm, a belt, a locked face), and held
// to the state the diagram ends in; W8-W17 to their Rule column. Each counts
// the gestures it stands for against §14.9's Rev 3 column: a key, a click in a
// view (a marquee, a notice's button, a wheel sector), a trip to the panel.
//
// A notice is read as the overlay reads it (`UvOverlay::Run`): what the command
// said, else what the checks say it made.

#include "uv_bench.h"

#include "edit/edit_step.h"
#include "edit/uv_sets.h"

#include "io/file_content_provider.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>

#include <array>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

using Command = std::function<edit::UvRefusal(const edit::ElementScope&)>;

/// The gestures a case stands for.
struct Gestures {
    u32 keys = 0;
    u32 clicks = 0;
    u32 trips = 0;

    void Key(u32 n = 1) {
        keys += n;
    }
    void Click(u32 n = 1) {
        clicks += n;
    }
    void Trip() {
        ++trips;
    }
    /// §14.9's row.
    void Expect(u32 k, u32 c, u32 t) const {
        CHECK(keys == k);
        CHECK(clicks == c);
        CHECK(trips == t);
    }
};

/// What the overlay would say after @p command.
edit::UvRefusal Said(Bench& bench, const Command& command) {
    const edit::UvProblems before = edit::CachedProblems(bench.Scope());
    edit::UvRefusal said = command(bench.Scope());
    if (!said.Refused())
        said = edit::CheckNotice(bench.Scope(), before);
    return said;
}

std::string KeyOf(const edit::UvRefusal& said) {
    return said.key ? said.key : "";
}

/// Point @p s of @p segments round a tube of @p radius, at height @p ring.
Vector3f TubePoint(u32 segments, f32 radius, u32 s, u32 ring) {
    const f32 a = 6.2831853f * static_cast<f32>(s % segments) / static_cast<f32>(segments);
    return Vector3f{radius * std::cos(a), radius * std::sin(a), static_cast<f32>(ring)};
}

/// A closed tube of @p segments round the z axis, @p rings high, mapped the way
/// a game model often is: folded, the back laid over the front, so no edge is
/// cut and the tube is one island.
wem::Mesh FoldedTube(u32 segments, u32 rings, f32 radius) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "arm";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    std::vector<geom::VertexId> v;
    for (u32 ring = 0; ring <= rings; ++ring)
        for (u32 s = 0; s < segments; ++s)
            v.push_back(builder.addVertex(TubePoint(segments, radius, s, ring)));
    const auto fold = [&](u32 s, u32 ring) {
        const f32 around = static_cast<f32>(s) / static_cast<f32>(segments);
        return Vector2f{1.0f - std::abs(2.0f * around - 1.0f), static_cast<f32>(ring) / static_cast<f32>(rings)};
    };
    for (u32 ring = 0; ring < rings; ++ring)
        for (u32 s = 0; s < segments; ++s) {
            const u32 n = (s + 1) % segments;
            const geom::VertexId corners[4] = {v[ring * segments + s], v[ring * segments + n],
                                               v[(ring + 1) * segments + n], v[(ring + 1) * segments + s]};
            const Vector2f uvs[4] = {fold(s, ring), fold(s + 1, ring), fold(s + 1, ring + 1), fold(s, ring + 1)};
            const geom::FaceId face = builder.addFace(corners, 0);
            for (u32 c = 0; c < 4; ++c)
                builder.setCornerAttr(face, c, geom::names::uv(0), uvs[c]);
        }
    return builder.build().mesh;
}

/// Quads over the columns @p ys (across y, which a Warcraft III model is
/// mirrored across) by @p rows along x, mapped true to scale: a sheet whose
/// two halves are not mirrors.
wem::Mesh Strips(const std::vector<f32>& ys, u32 rows) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "strips";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    const u32 columns = static_cast<u32>(ys.size());
    std::vector<geom::VertexId> v;
    for (u32 row = 0; row <= rows; ++row)
        for (const f32 y : ys)
            v.push_back(builder.addVertex(Vector3f{static_cast<f32>(row), y, 0.0f}));
    for (u32 y = 0; y < rows; ++y)
        for (u32 x = 0; x + 1 < columns; ++x) {
            const u32 at[4] = {y * columns + x, y * columns + x + 1, (y + 1) * columns + x + 1, (y + 1) * columns + x};
            const geom::VertexId corners[4] = {v[at[0]], v[at[1]], v[at[2]], v[at[3]]};
            const geom::FaceId face = builder.addFace(corners, 0);
            for (u32 c = 0; c < 4; ++c) {
                const f32 across = ys[at[c] % columns];
                const f32 along = static_cast<f32>(at[c] / columns);
                builder.setCornerAttr(face, c, geom::names::uv(0),
                                      Vector2f{(across - ys.front()) / 4.0f, along / 4.0f});
            }
        }
    return builder.build().mesh;
}

/// Separate rectangles of quads, each over the `across` (y, the mirrored
/// axis) and `along` (x) it lists, all mapped by one linear map of the plane:
/// limbs apart on a figure.
struct Patch {
    std::vector<f32> across;
    std::vector<f32> along;
};
wem::Mesh Patches(const std::vector<Patch>& patches) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "limbs";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    for (const Patch& p : patches) {
        std::vector<geom::VertexId> v;
        for (const f32 x : p.along)
            for (const f32 y : p.across)
                v.push_back(builder.addVertex(Vector3f{x, y, 0.0f}));
        const u32 across = static_cast<u32>(p.across.size());
        for (u32 y = 0; y + 1 < p.along.size(); ++y)
            for (u32 x = 0; x + 1 < across; ++x) {
                const u32 at[4] = {y * across + x, y * across + x + 1, (y + 1) * across + x + 1, (y + 1) * across + x};
                const geom::VertexId corners[4] = {v[at[0]], v[at[1]], v[at[2]], v[at[3]]};
                const geom::FaceId face = builder.addFace(corners, 0);
                for (u32 c = 0; c < 4; ++c)
                    builder.setCornerAttr(face, c, geom::names::uv(0),
                                          Vector2f{(p.across[at[c] % across] + 7.0f) / 14.0f,
                                                   p.along[at[c] / across] / 5.0f});
            }
    }
    return builder.build().mesh;
}

/// The faces of mesh @p m whose centre passes @p keep.
std::vector<u32> FacesWhere(Bench& bench, const std::function<bool(const Vector3f&)>& keep, u32 m = 0) {
    const wem::Mesh& view = bench.ViewOf(m);
    const std::span<const Vector3f> positions =
        view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const geom::Topology& topology = view.topology();
    std::vector<u32> out;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (topology.isDeleted(geom::FaceId(f)))
            continue;
        Vector3f sum{0, 0, 0};
        f32 n = 0.0f;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            sum = sum + positions[topology.from(h).index()];
            n += 1.0f;
        }
        if (n > 0.0f && keep(sum * (1.0f / n)))
            out.push_back(f);
    }
    return out;
}

u32 IslandOf(Bench& bench, u32 face) {
    return bench.Islands().islandOf(face);
}

bool Touched(Bench& bench, u32 face) {
    const uv::UvIslands islands = bench.Islands();
    return uv::IslandIsFree(bench.View(), islands, islands.islandOf(face), bench.session.UvView().set);
}

/// The faces of @p face's island.
std::vector<u32> IslandFaces(Bench& bench, u32 face) {
    const uv::UvIslands islands = bench.Islands();
    const std::span<const u32> faces = islands.facesOf(islands.islandOf(face));
    return {faces.begin(), faces.end()};
}

/// Turned-over faces in @p face's island alone.
u32 FlippedIn(Bench& bench, u32 face) {
    const uv::UvIslands islands = bench.Islands();
    const std::vector<Vector2f> uvs = bench.Uvs();
    u32 positive = 0;
    u32 negative = 0;
    for (const u32 f : islands.facesOf(islands.islandOf(face)))
        (SignedArea(bench.View(), uvs, f) > 0.0f ? positive : negative) += 1;
    return std::min(positive, negative);
}

std::vector<u32> LoopSides(Bench& bench, u32 edge) {
    return edit::UvSidesOfEdges(bench.View(), bench.Islands(), edit::LoopOf(bench.Scope(), 0, edge));
}

void AddEdges(Bench& bench, const std::vector<u32>& sides) {
    bench.session.UvView().level = edit::UvLevel::Edge;
    bench.session.UvPicksToChange().Of(0).edges.AddAll(sides);
}

/// `J` from the primary edge to @p to: the path, added to the selection.
void PathTo(Bench& bench, u32 from, u32 to, const Vector3f& visible) {
    const std::vector<u32> path = edit::PreviewPath(bench.Scope(), 0, from, to, visible);
    REQUIRE_FALSE(path.empty());
    AddEdges(bench, edit::UvSidesOfEdges(bench.View(), bench.Islands(), path));
}

void Move(Bench& bench, const Vector2f& by) {
    edit::UvTransformGesture gesture;
    REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
    edit::TrackTransform(bench.Scope(), gesture, by, 0.0f, Vector2f{1, 1});
    REQUIRE(edit::EndTransform(bench.Scope(), gesture));
}

bool InTile(const std::vector<Vector2f>& uvs) {
    for (const Vector2f& p : uvs)
        if (p.x < -1e-3f || p.y < -1e-3f || p.x > 1.001f || p.y > 1.001f)
            return false;
    return true;
}

/// Whether an overlap row pair names the island of @p face.
bool OverlapsWith(Bench& bench, u32 face) {
    const u32 island = IslandOf(bench, face);
    for (const auto& [a, b] : edit::CachedProblems(bench.Scope()).overlapPairs)
        if ((a.mesh == 0 && a.island == island) || (b.mesh == 0 && b.island == island))
            return true;
    return false;
}

std::vector<Vector2f> UvsOfSet(const wem::Mesh& mesh, u32 set) {
    const std::span<const Vector2f> uvs = mesh.attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
    return {uvs.begin(), uvs.end()};
}

} // namespace

/// A sheet as a game's file holds it: @p columns x @p rows quads, each two
/// triangles, mapped at its own proportions.
wem::Mesh TriangleSheet(u32 columns, u32 rows) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "sheet";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    std::vector<geom::VertexId> v;
    for (u32 y = 0; y <= rows; ++y)
        for (u32 x = 0; x <= columns; ++x)
            v.push_back(builder.addVertex(Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0.0f}));
    const f32 size = static_cast<f32>(std::max(columns, rows));
    for (u32 y = 0; y < rows; ++y)
        for (u32 x = 0; x < columns; ++x) {
            const u32 cx[4] = {x, x + 1, x + 1, x};
            const u32 cy[4] = {y, y, y + 1, y + 1};
            for (const auto& t : {std::array<u32, 3>{0, 1, 2}, std::array<u32, 3>{0, 2, 3}}) {
                const geom::VertexId corners[3] = {v[cy[t[0]] * (columns + 1) + cx[t[0]]],
                                                   v[cy[t[1]] * (columns + 1) + cx[t[1]]],
                                                   v[cy[t[2]] * (columns + 1) + cx[t[2]]]};
                const geom::FaceId face = builder.addFace(corners, 0);
                for (u32 c = 0; c < 3; ++c) {
                    builder.setCornerAttr(face, c, geom::names::kNormal, Vector3f{0, 0, 1});
                    builder.setCornerAttr(face, c, geom::names::uv(0),
                                          Vector2f{static_cast<f32>(cx[t[c]]) / size, static_cast<f32>(cy[t[c]]) / size});
                }
            }
        }
    return builder.build().mesh;
}

// ---- The common paths --------------------------------------------------------------

TEST_CASE("uv workflow: Loop and Ring walk a triangulated mesh as its quads, and say when they cannot",
          "[edit][uv][workflow]") {
    Bench bench(TriangleSheet(4, 4));
    REQUIRE(bench.View().topology().faceCount() == 32u);
    const auto p = [](u32 x, u32 y) { return Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0.0f}; };
    const auto selected = [&] { return edit::ActiveUvPicks(bench.session).Find(0)->edges.Items(); };
    const auto sides = [&](std::vector<u32> list) {
        std::sort(list.begin(), list.end());
        return list;
    };

    // The line y = 2 from one edge of it, and the ring across it.
    bench.SelectEdges({bench.SideAt(p(1, 2), p(2, 2))});
    Ran(edit::UvSelect(bench.Scope(), edit::ElementCommand::Loop));
    CHECK(selected() == sides({bench.SideAt(p(0, 2), p(1, 2)), bench.SideAt(p(1, 2), p(2, 2)),
                               bench.SideAt(p(2, 2), p(3, 2)), bench.SideAt(p(3, 2), p(4, 2))}));
    // Again, with the line already held: nothing to add, and nothing to say.
    Ran(edit::UvSelect(bench.Scope(), edit::ElementCommand::Loop));
    bench.SelectEdges({bench.SideAt(p(1, 2), p(2, 2))});
    Ran(edit::UvSelect(bench.Scope(), edit::ElementCommand::Ring));
    CHECK(selected() == sides({bench.SideAt(p(1, 0), p(2, 0)), bench.SideAt(p(1, 1), p(2, 1)),
                               bench.SideAt(p(1, 2), p(2, 2)), bench.SideAt(p(1, 3), p(2, 3)),
                               bench.SideAt(p(1, 4), p(2, 4))}));

    // The cut across a quad has no ring, and the command says so.
    const u32 cut = bench.SideAt(p(1, 1), p(2, 2));
    bench.SelectEdges({cut});
    const edit::UvRefusal said = edit::UvSelect(bench.Scope(), edit::ElementCommand::Ring);
    REQUIRE(said.Refused());
    CHECK(std::string(said.key) == "edit.uv.refused.walk_none");
    CHECK(selected() == std::vector<u32>{cut});
    // Faces are no start for either.
    bench.SelectFaces({0});
    const edit::UvRefusal level = edit::UvSelect(bench.Scope(), edit::ElementCommand::Loop);
    REQUIRE(level.Refused());
    CHECK(std::string(level.key) == "edit.uv.refused.walk_level");
}

TEST_CASE("uv workflow W1: hand-cut an arm with edge loops", "[edit][uv][workflow]") {
    Bench bench(FoldedTube(8, 4, 1.0f));
    bench.session.UvView().live = true;
    const auto at = [](u32 s, u32 ring) { return TubePoint(8, 1.0f, s, ring); };
    const std::vector<u32> torso = FacesWhere(bench, [](const Vector3f& c) { return c.z < 1.0f; });
    const std::vector<u32> hand = FacesWhere(bench, [](const Vector3f& c) { return c.z > 3.0f; });
    const std::vector<u32> sleeve = FacesWhere(bench, [](const Vector3f& c) { return c.z > 1.0f && c.z < 3.0f; });
    const std::vector<Vector2f> torsoBefore = CornersOfFaces(bench, torso);
    const std::vector<Vector2f> handBefore = CornersOfFaces(bench, hand);
    Gestures g;

    // The shoulder's loop, the wrist's added, the armpit's edge made primary.
    bench.SelectEdges(LoopSides(bench, bench.EdgeAt(at(0, 1), at(1, 1))));
    g.Click();
    AddEdges(bench, LoopSides(bench, bench.EdgeAt(at(0, 3), at(1, 3))));
    g.Click();
    const u32 armpit = bench.EdgeAt(at(4, 1), at(5, 1));
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = bench.SideAt(at(4, 1), at(5, 1));
    g.Click();
    // J to the wrist edge below it, round the back of a camera on +X.
    PathTo(bench, armpit, bench.EdgeAt(at(4, 3), at(5, 3)), Vector3f{1, 0, 0});
    g.Key();
    const edit::UvRefusal said = Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();

    // The loops separate, the path slits the sleeve: it alone re-solves.
    CHECK(bench.Islands().count == 3u);
    CHECK(SameBits(CornersOfFaces(bench, torso), torsoBefore));
    CHECK(SameBits(CornersOfFaces(bench, hand), handBefore));
    CHECK(Touched(bench, sleeve.front()));
    CHECK_FALSE(Touched(bench, torso.front()));
    CHECK_FALSE(Touched(bench, hand.front()));
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.loops[IslandOf(bench, sleeve.front())] == 1u);
    CHECK(FlippedIn(bench, sleeve.front()) == 0u);

    // Unfolded, the sleeve is wider than its folded footprint: the notice's Pack.
    INFO(Describe(bench.View(), bench.Islands(), bench.Uvs()));
    REQUIRE(KeyOf(said) == "edit.uv.overlap.new");
    REQUIRE(said.next.kind == edit::UvNextKind::Pack);
    edit::SelectNext(bench.Scope(), said.next);
    Ran(edit::PackCmd(bench.Scope(), edit::PackOptionsOf(bench.session.UvView()), edit::UvPackScope::Selection));
    g.Click();
    INFO("packed:\n" << Describe(bench.View(), bench.Islands(), bench.Uvs()));
    CHECK(SameBits(CornersOfFaces(bench, torso), torsoBefore));
    CHECK(SameBits(CornersOfFaces(bench, hand), handBefore));
    CHECK_FALSE(OverlapsWith(bench, sleeve.front()));
    g.Expect(2, 4, 0);
}

TEST_CASE("uv workflow W2: a group of polygons unwrapped as its own island", "[edit][uv][workflow]") {
    // Squashed into the tile, so the faces' own solve moves them: a map that
    // came out the same would touch nothing (§4.1).
    Bench bench(Grid(4, 2, 0, 0));
    const std::vector<u32> shield = FacesWhere(bench, [](const Vector3f& c) { return c.x > 1.0f && c.x < 3.0f; });
    const std::vector<u32> rest = FacesWhere(bench, [](const Vector3f& c) { return c.x < 1.0f || c.x > 3.0f; });
    const std::vector<Vector2f> restBefore = CornersOfFaces(bench, rest);
    Gestures g;

    bench.SelectFaces(shield); // the marquee: Auto's drag takes faces
    g.Click();
    Said(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
    g.Key();

    // Exactly those faces, one island; the border only separated the rest.
    CHECK(IslandFaces(bench, shield.front()) == shield);
    CHECK(Touched(bench, shield.front()));
    for (const u32 f : rest)
        CHECK_FALSE(Touched(bench, f));
    CHECK(SameBits(CornersOfFaces(bench, rest), restBefore));
    CHECK(FlippedIn(bench, shield.front()) == 0u);
    g.Expect(1, 1, 0);
}

TEST_CASE("uv workflow W3: box-map a hard-surface prop", "[edit][uv][workflow]") {
    Bench bench(Cube());
    Gestures g;
    bench.SelectAllFaces(); // double-click: the connected part
    g.Click();
    g.Click(3); // right click, Project, Box
    Ran(edit::ProjectCmd(bench.Scope(), uv::ProjectShape::Box,
                         edit::ProjectFrameOf(bench.Scope(), uv::ProjectShape::Box, edit::UvProjectAxis::Fit)));
    // Six square panels, axis-aligned, together on the tile.
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 6u);
    for (u32 island = 0; island < islands.count; ++island) {
        const uv::UvBounds b = uv::BoundsOf(bench.View(), islands, island, 0);
        CHECK(b.width() == Catch::Approx(b.height()).epsilon(0.01));
    }
    CHECK(InTile(bench.FaceUvs()));
    CHECK(Overlap(bench.View(), islands, bench.Uvs()) == 0u);
    // Shift+P at the Face level: the crate's islands.
    Ran(edit::PackCmd(bench.Scope(), edit::PackOptionsOf(bench.session.UvView())));
    g.Key();
    CHECK(InTile(bench.FaceUvs()));
    CHECK(Overlap(bench.View(), bench.Islands(), bench.Uvs()) == 0u);
    CHECK(edit::CachedProblems(bench.Scope()).Problems() == 0u);
    g.Expect(1, 4, 0);
}

TEST_CASE("uv workflow W4: a quick character unwrap from nothing", "[edit][uv][workflow]") {
    // An arm bound half to an upper joint and half to a lower one.
    wem::Mesh arm = FoldedTube(12, 4, 1.0f);
    arm.skin.reset(0);
    {
        const std::span<const Vector3f> positions =
            arm.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < arm.vertexCount(); ++v) {
            geom::Influence influence;
            influence.bone = positions[v].z < 2.0f ? 0u : 1u;
            influence.weight = 1.0f;
            arm.skin.appendVertex(std::span<const geom::Influence>(&influence, 1));
        }
    }
    wem::Document document = DocumentOf(std::move(arm));
    wem::Node upper;
    upper.name = "upper";
    upper.rig.role = wem::RigRole::Upper;
    wem::Node lower;
    lower.name = "lower";
    lower.rig.role = wem::RigRole::Lower;
    document.models[0].nodes.nodes.push_back(std::move(upper));
    document.models[0].nodes.nodes.push_back(std::move(lower));
    document.models[0].nodes.nodes[1].parent = 0;
    Bench bench(std::move(document));
    bench.session.UvView().live = true;
    Gestures g;

    g.Trip(); // Start, Start over
    Ran(edit::ClearSetCmd(bench.Scope()));
    g.Click();
    Ran(edit::PresetCmd(bench.Scope(), edit::UvPreset::Character)); // Quick unwrap, Character
    g.Click();
    {
        const edit::UvProblems& problems = edit::CachedProblems(bench.Scope());
        INFO(Describe(bench.View(), bench.Islands(), bench.Uvs()));
        std::string windings;
        {
            const uv::UvIslands islands = bench.Islands();
            const std::vector<Vector2f> uvs = bench.Uvs();
            for (u32 island = 0; island < islands.count; ++island) {
                u32 positive = 0;
                u32 negative = 0;
                for (const u32 f : islands.facesOf(island))
                    (SignedArea(bench.View(), uvs, f) > 0.0f ? positive : negative) += 1;
                windings += std::to_string(island) + ": " + std::to_string(positive) + "+ " +
                            std::to_string(negative) + "- ";
            }
            // A quad whose triangles disagree: concave in UV.
            const geom::Topology& topology = bench.View().topology();
            for (u32 f = 0; f < topology.faceCount(); ++f) {
                std::vector<Vector2f> q;
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                    q.push_back(uvs[h.index()]);
                if (q.size() != 4)
                    continue;
                const auto tri = [&](u32 a, u32 b, u32 c) {
                    return (q[b].x - q[a].x) * (q[c].y - q[a].y) - (q[c].x - q[a].x) * (q[b].y - q[a].y);
                };
                if (tri(0, 1, 2) <= 0.0f || tri(0, 2, 3) <= 0.0f || tri(1, 2, 3) <= 0.0f || tri(1, 3, 0) <= 0.0f) {
                    char line[200];
                    std::snprintf(line, sizeof(line), " face %u (%.4f %.4f)(%.4f %.4f)(%.4f %.4f)(%.4f %.4f)", f,
                                  q[0].x, q[0].y, q[1].x, q[1].y, q[2].x, q[2].y, q[3].x, q[3].y);
                    windings += line;
                }
            }
        }
        INFO("windings " << windings);
        CHECK(bench.Islands().count >= 2u);
        CHECK(problems.Row(edit::UvCheckRow::Overlapping).empty());
        CHECK(problems.Row(edit::UvCheckRow::Flipped).empty());
        CHECK(problems.Row(edit::UvCheckRow::Outside).empty());
        CHECK(problems.Row(edit::UvCheckRow::NoMap).empty());
        CHECK(Flipped(bench.View(), bench.Islands(), bench.Uvs()) == 0u);
    }
    // The Stretched row's Select (or the first island, when the head came out
    // clean), then a loop cut across the upper arm, then Shift+P.
    {
        const edit::UvProblems& problems = edit::CachedProblems(bench.Scope());
        const std::vector<edit::UvProblemRef>& stretched = problems.Row(edit::UvCheckRow::Stretched);
        bench.SelectFaces(IslandFaces(bench, stretched.empty() ? 0u : stretched.front().face));
        g.Click();
    }
    bench.SelectEdges(LoopSides(bench, bench.EdgeAt(TubePoint(12, 1.0f, 0, 1), TubePoint(12, 1.0f, 1, 1))));
    g.Click();
    Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    Ran(edit::PackCmd(bench.Scope(), edit::PackOptionsOf(bench.session.UvView())));
    g.Key();
    const edit::UvProblems& problems = edit::CachedProblems(bench.Scope());
    CHECK(problems.Row(edit::UvCheckRow::Overlapping).empty());
    CHECK(problems.Row(edit::UvCheckRow::Outside).empty());
    g.Expect(2, 4, 1);
}

TEST_CASE("uv workflow W5: relieve stretch on a shipped model without disturbing the rest", "[edit][uv][workflow]") {
    // Cut into three, the cape the middle, with a ridge down its back the map
    // lays flat: the faces either side of it are stretched against the rest.
    Bench bench(Grid(8, 4, 0, 0, [](f32 x, f32) { return x == 4.0f ? 4.0f : 0.0f; }, true));
    {
        std::vector<u32> cuts;
        for (const f32 x : {2.0f, 6.0f})
            for (u32 y = 0; y < 4; ++y)
                cuts.push_back(bench.EdgeAt({x, static_cast<f32>(y), 0}, {x, static_cast<f32>(y + 1), 0}));
        bench.Mark(cuts);
    }
    bench.session.UvView().live = true;
    const std::vector<u32> cape = FacesWhere(bench, [](const Vector3f& c) { return c.x > 2.0f && c.x < 6.0f; });
    const std::vector<u32> rest = FacesWhere(bench, [](const Vector3f& c) { return c.x < 2.0f || c.x > 6.0f; });
    const std::vector<Vector2f> restBefore = CornersOfFaces(bench, rest);
    const auto capeStretched = [&]() {
        const u32 island = IslandOf(bench, cape.front());
        for (const edit::UvProblemRef& ref : edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Stretched))
            if (ref.mesh == 0 && ref.island == island)
                return true;
        return false;
    };
    Gestures g;

    bench.session.UvView().stretch = true;
    g.Click();
    {
        std::string stretch;
        const std::vector<f32> each = uv::FaceStretch(bench.View(), bench.Islands(), 0);
        for (const u32 f : cape)
            stretch += std::to_string(each[f]) + " ";
        INFO("cape stretch: " << stretch);
        REQUIRE(capeStretched());
    }
    // The hem's centre edge on the ridge, then J to an edge halfway up it.
    const u32 hem = bench.EdgeAt({4, 0, 4}, {4, 1, 4});
    bench.SelectEdges({bench.SideAt({4, 0, 4}, {4, 1, 4})});
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = bench.SideAt({4, 0, 4}, {4, 1, 4});
    g.Click();
    PathTo(bench, hem, bench.EdgeAt({4, 1, 4}, {4, 2, 4}), Vector3f{0, 0, 1});
    g.Key();
    Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    CHECK(SameBits(CornersOfFaces(bench, rest), restBefore));
    CHECK(Touched(bench, cape.front()));
    for (const u32 f : rest)
        CHECK_FALSE(Touched(bench, f));
    CHECK_FALSE(capeStretched());
    // Shift+P at the Edge level: the touched, which is the cape alone.
    Ran(edit::PackCmd(bench.Scope(), edit::PackOptionsOf(bench.session.UvView())));
    g.Key();
    CHECK(SameBits(CornersOfFaces(bench, rest), restBefore));
    CHECK(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Overlapping).empty());
    g.Expect(3, 2, 0);
}

TEST_CASE("uv workflow W6: map newly modelled geometry", "[edit][uv][workflow]") {
    // The body along the tile's foot, at a density the cube's cross fits over.
    std::vector<wem::Mesh> meshes;
    meshes.push_back(Grid(8, 2, 0, 0, {}, true));
    meshes.push_back(Cube());
    Bench bench(std::move(meshes));
    bench.session.UvView().live = true;
    const std::vector<Vector2f> bodyBefore = UvsOfSet(bench.ViewOf(0), 0);
    Gestures g;

    g.Trip(); // the UV tab
    g.Click(); // the Check card: No map
    const std::vector<edit::UvProblemRef> noMap = edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::NoMap);
    REQUIRE(noMap.size() == 1u);
    CHECK(noMap.front().mesh == 1u);
    // The row's Select: its islands' faces, at the Face level.
    bench.session.UvView().level = edit::UvLevel::Face;
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    {
        const wem::Mesh& cube = bench.ViewOf(1);
        std::vector<u32> faces(cube.topology().faceCount());
        for (u32 f = 0; f < faces.size(); ++f)
            faces[f] = f;
        bench.session.UvPicksToChange().Of(1).faces.SetAll(faces);
    }
    g.Click();
    Said(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
    g.Key();
    const std::vector<Vector2f> body = UvsOfSet(bench.ViewOf(0), 0);
    CHECK(SameBits(body, bodyBefore));
    const edit::UvProblems& problems = edit::CachedProblems(bench.Scope());
    CHECK(problems.Row(edit::UvCheckRow::NoMap).empty());
    CHECK(problems.Row(edit::UvCheckRow::Overlapping).empty());
    CHECK(problems.Row(edit::UvCheckRow::Outside).empty());
    g.Expect(1, 2, 1);
}

TEST_CASE("uv workflow W7: a second set keeps the painted layout while set 0 is re-laid", "[edit][uv][workflow]") {
    // The Re-bake itself, Materials > Textures, is uv_transfer_test's; this is
    // the UV side: the copy, the re-lay, the copy intact, the delete.
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    const std::vector<Vector2f> painted = UvsOfSet(bench.View(), 0);
    {
        edit::UvSetEdit add;
        REQUIRE_FALSE(edit::AddUvSet(bench.Scope(), 0, add).has_value());
        const u32 active = add.activeAfter;
        bench.session.Commit(std::move(add));
        bench.session.UvView().set = active;
    }
    REQUIRE(edit::UvSetCount(bench.session.Document().models[0]) == 2u);
    CHECK(SameBits(UvsOfSet(bench.View(), 1), painted));
    // Set 0 re-laid.
    bench.session.UvView().set = 0;
    bench.SelectAllFaces();
    Ran(edit::Rotate90(bench.Scope(), true));
    const std::vector<Vector2f> relaid = UvsOfSet(bench.View(), 0);
    CHECK_FALSE(SameBits(relaid, painted));
    CHECK(SameBits(UvsOfSet(bench.View(), 1), painted));
    // Back in UV, Delete set 1.
    {
        edit::UvSetEdit remove;
        REQUIRE_FALSE(edit::DeleteUvSet(bench.Scope(), 1, remove).has_value());
        bench.session.Commit(std::move(remove));
    }
    CHECK(edit::UvSetCount(bench.session.Document().models[0]) == 1u);
    CHECK(SameBits(UvsOfSet(bench.View(), 0), relaid));
}

// ---- Particular situations: each Rule column ----------------------------------------

TEST_CASE("uv workflow W8: a separating seam moves nothing", "[edit][uv][workflow]") {
    Bench bench(Grid(6, 2, 0, 0, {}, true));
    bench.session.UvView().live = true;
    const std::vector<u32> pauldron = FacesWhere(bench, [](const Vector3f& c) { return c.x < 2.0f; });
    const std::vector<u32> torso = FacesWhere(bench, [](const Vector3f& c) { return c.x > 2.0f; });
    const std::vector<Vector2f> before = bench.FaceUvs();
    const std::vector<Vector2f> torsoBefore = CornersOfFaces(bench, torso);
    Gestures g;

    bench.SelectEdges(LoopSides(bench, bench.EdgeAt({2, 0, 0}, {2, 1, 0})));
    g.Click();
    Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    CHECK(bench.Islands().count == 2u);
    CHECK(SameBits(bench.FaceUvs(), before));
    CHECK_FALSE(Touched(bench, pauldron.front()));
    CHECK_FALSE(Touched(bench, torso.front()));
    // Double-click inside the pauldron, W, drag it to an empty corner.
    bench.SelectFaces(pauldron);
    g.Click();
    g.Key();
    Move(bench, Vector2f{0.0f, 0.5f});
    g.Click();
    CHECK(Touched(bench, pauldron.front()));
    CHECK_FALSE(Touched(bench, torso.front()));
    CHECK(SameBits(CornersOfFaces(bench, torso), torsoBefore));
    g.Expect(2, 3, 0);
}

TEST_CASE("uv workflow W9: a closed part gets a seam, and it can be moved", "[edit][uv][workflow]") {
    Bench bench(Cube());
    bench.session.UvView().live = true;
    Gestures g;
    bench.SelectAllFaces();
    g.Click();
    const edit::UvRefusal closing = Said(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
    g.Key();
    REQUIRE(KeyOf(closing) == "edit.uv.unwrap.closing_seam");
    REQUIRE(closing.next.kind == edit::UvNextKind::Select);
    {
        const uv::UvIslands islands = bench.Islands();
        REQUIRE(islands.count == 1u);
        CHECK(islands.closed[0] == 0u);
        CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    }
    // The notice's Select: the added seam, at the Edge level. Then Shift+C.
    edit::SelectNext(bench.Scope(), closing.next);
    g.Click();
    REQUIRE(bench.session.UvView().level == edit::UvLevel::Edge);
    const std::vector<Vector2f> opened = bench.FaceUvs();
    const edit::UvRefusal closed = Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
    g.Key();
    // Closed again, and Live never adds a seam: the coordinates stay.
    CHECK(KeyOf(closed) == "edit.uv.seam.left_closed");
    CHECK(SameBits(bench.FaceUvs(), opened));
    CHECK(bench.Marks().empty());
    // An edge at the crest, J to one at the brow, C: a slit into a disc.
    const u32 crest = bench.EdgeAt({0, 0, 1}, {1, 0, 1});
    bench.SelectEdges({bench.SideAt({0, 0, 1}, {1, 0, 1})});
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = bench.SideAt({0, 0, 1}, {1, 0, 1});
    g.Click();
    PathTo(bench, crest, bench.EdgeAt({0, 1, 1}, {1, 1, 1}), Vector3f{1, 0, 0});
    g.Key();
    Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    CHECK(islands.closed[0] == 0u);
    CHECK(islands.loops[0] == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK_FALSE(SameBits(bench.FaceUvs(), opened));
    g.Expect(4, 3, 0);
}

TEST_CASE("uv workflow W10: a ring is said and cut, then laid as a rectangle", "[edit][uv][workflow]") {
    Bench bench(Tube(8));
    bench.session.UvView().live = true;
    Gestures g;
    bench.SelectAllFaces();
    g.Click();
    const edit::UvRefusal ring = Said(bench, [](const edit::ElementScope& s) { return edit::Unwrap(s); });
    g.Key();
    REQUIRE(KeyOf(ring) == "edit.uv.ring.made");
    REQUIRE(ring.next.kind == edit::UvNextKind::CutRing);
    CHECK(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Rings).size() == 1u);
    // The notice's Cut it.
    edit::SelectNext(bench.Scope(), ring.next);
    Ran(edit::CutRingCmd(bench.Scope()));
    g.Click();
    REQUIRE(bench.Islands().count == 1u);
    CHECK(bench.Islands().loops[0] == 1u);
    // Right click, Rectangle.
    Ran(edit::RectangleCmd(bench.Scope()));
    g.Click(2);
    CHECK(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Rings).empty());
    CHECK(Flipped(bench.View(), bench.Islands(), bench.Uvs()) == 0u);
    // Every border corner on the box's four sides.
    const uv::UvIslands islands = bench.Islands();
    const uv::UvBounds b = uv::BoundsOf(bench.View(), islands, 0, 0);
    const std::vector<Vector2f> uvs = bench.Uvs();
    const geom::Topology& topology = bench.View().topology();
    const f32 tolerance = 1e-3f * std::max(b.width(), b.height());
    for (u32 h = 0; h < topology.halfedgeCount(); ++h) {
        const geom::HalfedgeId side(h);
        if (topology.isDeleted(side) || !topology.face(side).valid())
            continue;
        const geom::HalfedgeId across = topology.opposite(side);
        const bool border = !topology.face(across).valid() ||
                            edit::UvEdgeSide(bench.View(), islands, h) != edit::UvEdgeSide(bench.View(), islands, across.value());
        if (!border)
            continue;
        const Vector2f p = uvs[h];
        const bool onSide = std::abs(p.x - b.low.x) < tolerance || std::abs(p.x - b.high.x) < tolerance ||
                            std::abs(p.y - b.low.y) < tolerance || std::abs(p.y - b.high.y) < tolerance;
        CHECK(onSide);
    }
    g.Expect(1, 4, 0);
}

TEST_CASE("uv workflow W11: a mirrored mark with no twin is said", "[edit][uv][workflow]") {
    // One side has a strap: four columns where the other has one.
    Bench bench(Strips({-2.0f, -1.0f, 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 2.0f}, 2));
    bench.session.UvView().mirror = true;
    Gestures g;
    const auto side = [&](f32 a, f32 b) { return bench.SideAt({1, a, 0}, {1, b, 0}); };
    const auto edge = [&](f32 a, f32 b) { return bench.EdgeAt({1, a, 0}, {1, b, 0}); };
    // The left shoulder's line.
    bench.SelectEdges({side(-2, -1), side(-1, 0)});
    g.Click();
    const edit::UvRefusal said = Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    REQUIRE(KeyOf(said) == "edit.uv.mirror.partial");
    CHECK(said.count == 1u);
    CHECK(said.other == 2u);
    {
        const std::set<u32> marks = bench.Marks();
        CHECK(marks.count(edge(-2, -1)) == 1u);
        CHECK(marks.count(edge(-1, 0)) == 1u);
        CHECK(marks.count(edge(1, 2)) == 1u);
        CHECK(marks.count(edge(0, 0.25f)) == 0u);
    }
    // The four under the strap, by hand.
    bench.SelectEdges({side(0, 0.25f), side(0.25f, 0.5f), side(0.5f, 0.75f), side(0.75f, 1)});
    g.Click(4);
    Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    const std::set<u32> marks = bench.Marks();
    for (const auto& [a, b] : {std::pair{0.0f, 0.25f}, std::pair{0.25f, 0.5f}, std::pair{0.5f, 0.75f},
                               std::pair{0.75f, 1.0f}, std::pair{1.0f, 2.0f}})
        CHECK(marks.count(edge(a, b)) == 1u);
    g.Expect(2, 5, 0);
}

TEST_CASE("uv workflow W12: a seam across a locked island waits for Unlock", "[edit][uv][workflow]") {
    // Squashed into the tile, so a re-solve moves what it opens.
    Bench bench(Grid(6, 2, 0, 0));
    CutInThree(bench);
    bench.session.UvView().live = true;
    const std::vector<u32> neck = FacesWhere(bench, [](const Vector3f& c) { return c.x < 2.0f; });
    const std::vector<u32> face = FacesWhere(bench, [](const Vector3f& c) { return c.x > 2.0f && c.x < 4.0f; });
    const std::vector<u32> rest = FacesWhere(bench, [](const Vector3f& c) { return c.x > 4.0f; });
    // Finished and locked earlier.
    bench.SelectFaces(face);
    Ran(edit::LockCmd(bench.Scope()));
    const std::vector<Vector2f> faceBefore = CornersOfFaces(bench, face);
    const std::vector<Vector2f> restBefore = CornersOfFaces(bench, rest);
    Gestures g;

    const u32 collar = bench.EdgeAt({1, 1, 0}, {2, 1, 0});
    bench.SelectEdges({bench.SideAt({1, 1, 0}, {2, 1, 0})});
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = bench.SideAt({1, 1, 0}, {2, 1, 0});
    g.Click();
    PathTo(bench, collar, bench.EdgeAt({2, 1, 0}, {3, 1, 0}), Vector3f{0, 0, 1});
    g.Key();
    const edit::UvRefusal said = Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    REQUIRE(KeyOf(said) == "edit.uv.live.locked_waits");
    REQUIRE(said.next.kind == edit::UvNextKind::Unlock);
    CHECK(Touched(bench, neck.front()));
    CHECK(SameBits(CornersOfFaces(bench, face), faceBefore));
    CHECK(SameBits(CornersOfFaces(bench, rest), restBefore));
    // The notice's Unlock: the face opens where it lies.
    edit::SelectNext(bench.Scope(), said.next);
    Ran(edit::LockCmd(bench.Scope()));
    g.Click();
    CHECK_FALSE(SameBits(CornersOfFaces(bench, face), faceBefore));
    CHECK_FALSE(uv::IslandIsPinned(bench.View(), bench.Islands(), IslandOf(bench, face.front()), 0));
    CHECK(SameBits(CornersOfFaces(bench, rest), restBefore));
    g.Expect(2, 2, 0);
}

TEST_CASE("uv workflow W13: Stack mirrored leaves a twin that differs, and names it", "[edit][uv][workflow]") {
    // Arm, leg and hand either side of y = 0; the right hand grips a sword and
    // has a face more.
    Bench bench(Patches({{{-4, -3, -2}, {0, 1}},
                         {{2, 3, 4}, {0, 1}},
                         {{-4, -3, -2}, {3, 4}},
                         {{2, 3, 4}, {3, 4}},
                         {{-6, -5}, {0, 1}},
                         {{5, 5.5f, 6}, {0, 1}}}));
    // Across is y, along is x.
    const auto where = [&](f32 a0, f32 a1, f32 l0, f32 l1) {
        return FacesWhere(bench, [=](const Vector3f& c) { return c.y > a0 && c.y < a1 && c.x > l0 && c.x < l1; });
    };
    const std::vector<u32> leftArm = where(-4, -2, 0, 1);
    const std::vector<u32> leftLeg = where(-4, -2, 3, 4);
    const std::vector<u32> leftHand = where(-6, -5, 0, 1);
    const std::vector<u32> rightArm = where(2, 4, 0, 1);
    const std::vector<u32> rightHand = where(5, 6, 0, 1);
    const std::vector<Vector2f> rightHandBefore = CornersOfFaces(bench, rightHand);
    const std::vector<Vector2f> leftArmBefore = CornersOfFaces(bench, leftArm);
    Gestures g;

    std::vector<u32> selected = leftArm;
    selected.insert(selected.end(), leftLeg.begin(), leftLeg.end());
    selected.insert(selected.end(), leftHand.begin(), leftHand.end());
    std::sort(selected.begin(), selected.end());
    bench.SelectFaces(selected); // a marquee and two Shift+marquees
    g.Click(3);
    const edit::UvRefusal said =
        Said(bench, [](const edit::ElementScope& s) { return edit::StackMirroredCmd(s); });
    g.Key();
    INFO(Describe(bench.View(), bench.Islands(), bench.Uvs()));
    REQUIRE(KeyOf(said) == "edit.uv.stack.partial");
    CHECK(said.count == 2u);
    CHECK(said.other == 3u);
    CHECK(said.next.kind == edit::UvNextKind::Select);
    // The arm's twin lies on it; the hands stay; stacks are not overlaps.
    CHECK(SameBits(CornersOfFaces(bench, leftArm), leftArmBefore));
    CHECK(Touched(bench, rightArm.front()));
    CHECK(SameBits(CornersOfFaces(bench, rightHand), rightHandBefore));
    const edit::UvProblems& problems = edit::CachedProblems(bench.Scope());
    CHECK(problems.stacks >= 2u);
    CHECK(problems.Row(edit::UvCheckRow::Overlapping).empty());
    g.Expect(1, 3, 0);
}

TEST_CASE("uv workflow W14: two meshes on one texture pack on one map", "[edit][uv][workflow]") {
    // The body's map and the cape's, both in the tile's lower-left quarter.
    const auto quarter = [](wem::Mesh mesh) {
        for (Vector2f& p : mesh.attributes.edit<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge))
            p = p * 0.5f;
        return mesh;
    };
    std::vector<wem::Mesh> meshes;
    meshes.push_back(quarter(Grid(2, 2, 0, 0, {}, true)));
    meshes.push_back(quarter(Grid(2, 2, 10, 0, {}, true)));
    Bench bench(std::move(meshes));
    const std::vector<Vector2f> bodyBefore = UvsOfSet(bench.ViewOf(0), 0);
    // The cape re-solved where it lies (W2, Ctrl+U): touched, and over the body.
    bench.session.UvView().level = edit::UvLevel::Face;
    bench.session.UvPicksToChange().Of(1).faces.SetAll({0, 1, 2, 3});
    Ran(edit::ReSolve(bench.Scope()));
    REQUIRE_FALSE(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Overlapping).empty());
    Gestures g;
    Ran(edit::PackCmd(bench.Scope(), edit::PackOptionsOf(bench.session.UvView())));
    g.Key();
    CHECK(SameBits(UvsOfSet(bench.ViewOf(0), 0), bodyBefore));
    CHECK(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Overlapping).empty());
    CHECK(InTile(UvsOfSet(bench.ViewOf(1), 0)));
    g.Expect(1, 0, 0);
}

TEST_CASE("uv workflow: a mesh picked alone packs round the others on its texture", "[edit][uv][workflow]") {
    const auto quarter = [](wem::Mesh mesh) {
        for (Vector2f& p : mesh.attributes.edit<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge))
            p = p * 0.5f;
        return mesh;
    };
    std::vector<wem::Mesh> meshes;
    meshes.push_back(quarter(Grid(2, 2, 0, 0, {}, true)));
    meshes.push_back(quarter(Grid(2, 2, 10, 0, {}, true)));
    Bench bench(std::move(meshes));
    const std::vector<Vector2f> bodyBefore = UvsOfSet(bench.ViewOf(0), 0);
    // The cape alone in the window's mesh list: the body is not offered.
    bench.offered[0] = 0;
    SECTION("Pack") {
        bench.session.UvView().level = edit::UvLevel::Face;
        bench.session.UvPicksToChange().Of(1).faces.SetAll({0, 1, 2, 3});
        Ran(edit::PackCmd(bench.Scope(), edit::PackOptionsOf(bench.session.UvView()), edit::UvPackScope::Everything));
    }
    SECTION("a preset") {
        Ran(edit::PresetCmd(bench.Scope(), edit::UvPreset::HardSurface));
    }
    bench.offered[0] = 1;
    CHECK(SameBits(UvsOfSet(bench.ViewOf(0), 0), bodyBefore));
    CHECK(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Overlapping).empty());
    CHECK(InTile(UvsOfSet(bench.ViewOf(1), 0)));
}

TEST_CASE("uv workflow W15: a slit over Live's budget waits for U", "[edit][uv][workflow]") {
    Bench bench(Grid(8, 4, 0, 0));
    bench.session.UvView().live = true;
    // Past the budget from the first island: the 12,400-face torso, made
    // certain rather than timed.
    bench.session.UvView().liveBudgetMs = 0;
    const std::vector<Vector2f> before = bench.FaceUvs();
    Gestures g;
    const u32 waist = bench.EdgeAt({4, 0, 0}, {4, 1, 0});
    bench.SelectEdges({bench.SideAt({4, 0, 0}, {4, 1, 0})});
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = bench.SideAt({4, 0, 0}, {4, 1, 0});
    g.Click();
    PathTo(bench, waist, bench.EdgeAt({4, 1, 0}, {4, 2, 0}), Vector3f{0, 0, 1});
    g.Key();
    const edit::UvRefusal said = Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
    g.Key();
    REQUIRE(KeyOf(said) == "edit.uv.unwrap.live.paused");
    REQUIRE(said.next.kind == edit::UvNextKind::Unwrap);
    CHECK(SameBits(bench.FaceUvs(), before));
    CHECK(bench.Marks().count(waist) == 1u);
    // U with the edges selected: the islands they touch, with no budget.
    Ran(edit::Unwrap(bench.Scope()));
    g.Key();
    CHECK_FALSE(SameBits(bench.FaceUvs(), before));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    CHECK(islands.loops[0] == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    g.Expect(3, 1, 0);
}

TEST_CASE("uv workflow W16: a preset on a whole shipped model undoes to the byte", "[edit][uv][workflow]") {
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());
    Gestures g;
    g.Trip();
    g.Click(); // Quick unwrap, Prop, with nothing selected: the question
    CHECK(edit::PresetReplaces(bench.Scope()) == 1u);
    g.Click(); // Re-unwrap
    const usize entries = bench.session.JournalSize();
    Ran(edit::PresetCmd(bench.Scope(), edit::UvPreset::Prop));
    CHECK(bench.session.JournalSize() == entries + 1);
    const uv::UvIslands islands = bench.Islands();
    for (u32 island = 0; island < islands.count; ++island)
        CHECK(uv::IslandIsFree(bench.View(), islands, island, 0));
    REQUIRE(bench.session.Undo());
    g.Key();
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
    g.Expect(1, 2, 1);
}

TEST_CASE("uv workflow W17: sew two islands back together in the window", "[edit][uv][workflow]") {
    Bench bench(Grid(6, 2, 0, 0, {}, true));
    bench.session.UvView().live = true;
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    const std::vector<u32> inner = FacesWhere(bench, [](const Vector3f& c) { return c.x < 2.0f; });
    const std::vector<u32> outer = FacesWhere(bench, [](const Vector3f& c) { return c.x > 2.0f; });
    bench.SelectFaces(inner);
    Move(bench, Vector2f{0.0f, 0.5f});
    REQUIRE(bench.Islands().count == 2u);
    const std::vector<Vector2f> outerBefore = CornersOfFaces(bench, outer);
    Gestures g;
    // In the window, double-click the inner half's edge along the cut: its UV
    // loop, the inner island's border all round.
    const wem::Mesh& view = bench.View();
    geom::HalfedgeId h = view.topology().findHalfedge(geom::VertexId(bench.VertexAt({2, 0, 0})),
                                                      geom::VertexId(bench.VertexAt({2, 1, 0})));
    REQUIRE(h.valid());
    if (!std::binary_search(inner.begin(), inner.end(), view.topology().face(h).value()))
        h = view.topology().opposite(h);
    bench.SelectEdges(edit::UvLoopInWindow(view, bench.Islands(), h.value()));
    g.Click();
    Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
    g.Key();
    // The smaller half came round to the larger, which held.
    CHECK(bench.Islands().count == 1u);
    CHECK(SameBits(CornersOfFaces(bench, outer), outerBefore));
    CHECK(Touched(bench, outer.front()));
    g.Expect(1, 1, 0);
}

TEST_CASE("uv workflow: Clear seam on polygons clears the seams inside them, the border only when none is",
          "[edit][uv][workflow]") {
    Bench bench(Grid(6, 2, 0, 0, {}, true));
    bench.session.UvView().live = true;
    bench.session.UvView().mirror = false;
    const std::vector<u32> two = {bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})};
    const std::vector<u32> four = {bench.EdgeAt({4, 0, 0}, {4, 1, 0}), bench.EdgeAt({4, 1, 0}, {4, 2, 0})};
    const auto marked = [&](const std::vector<u32>& edges) {
        const std::set<u32> marks = bench.Marks();
        return std::all_of(edges.begin(), edges.end(), [&](u32 e) { return marks.count(e) != 0; });
    };
    const auto clear = [&](const std::vector<u32>& edges) {
        const std::set<u32> marks = bench.Marks();
        return std::none_of(edges.begin(), edges.end(), [&](u32 e) { return marks.count(e) != 0; });
    };
    bench.Mark(two);
    bench.Mark(four);
    REQUIRE(bench.Islands().count == 3u);
    SECTION("the seam inside goes, the one on the border stays") {
        bench.SelectFaces(FacesWhere(bench, [](const Vector3f& c) { return c.x < 4.0f; }));
        Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
        CHECK(clear(two));
        CHECK(marked(four));
        CHECK(bench.Islands().count == 2u);
    }
    SECTION("with none inside, the border goes, as before") {
        bench.SelectFaces(FacesWhere(bench, [](const Vector3f& c) { return c.x < 2.0f; }));
        Said(bench, [](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
        CHECK(clear(two));
        CHECK(marked(four));
        CHECK(bench.Islands().count == 2u);
    }
}

// ---- The presets on the corpus (R6's gate) -------------------------------------------

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

/// @p path, the corpus's own (`war3.w3mod/_hd.w3mod/units/...`), as a loose
/// file, else out of the Warcraft III install's CASC storage, which is where
/// the loose corpus came from and what is left of it. Empty with neither.
std::vector<u8> ReadCorpusFile(const std::string& path) {
    if (std::ifstream file(CorpusRoot() / path, std::ios::binary); file)
        return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    static io::FileContentProvider provider;
    static const bool casc = [] {
        if (provider.GamePath(ProductId::Wc3).empty())
            return false;
        provider.SetGame(ProductId::Wc3);
        return provider.HasCasc();
    }();
    if (!casc)
        return {};
    // `war3.w3mod/_hd.w3mod/units/x.mdx` is `war3.w3mod:_hd.w3mod:units\x.mdx`.
    std::string key = path;
    for (const char* mod : {"war3.w3mod/", "_hd.w3mod/"})
        if (const usize at = key.find(mod); at != std::string::npos)
            key[at + std::strlen(mod) - 1] = ':';
    std::replace(key.begin(), key.end(), '/', '\\');
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(key);
    return bytes ? *bytes : std::vector<u8>{};
}

/// The UV area on the tile, over every offered mesh: what a preset covers.
f32 Coverage(Bench& bench) {
    f32 area = 0.0f;
    for (u32 m = 0; m < bench.session.Document().models[0].meshes.size(); ++m) {
        const wem::Mesh& view = bench.ViewOf(m);
        if (!view.hasConnectivity())
            continue;
        const std::vector<Vector2f> uvs = UvsOfSet(view, 0);
        for (u32 f = 0; f < view.topology().faceCount(); ++f)
            if (!view.topology().isDeleted(geom::FaceId(f)))
                area += std::abs(SignedArea(view, uvs, f)) * 0.5f;
    }
    return area;
}

} // namespace

TEST_CASE("uv workflow: each preset on a footman, a doodad and a building", "[edit][uv][workflow][corpus]") {
    if (ReadCorpusFile("war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx").empty())
        SKIP("no Warcraft III corpus, loose or in an install");
    struct Case {
        const char* path;
        edit::UvPreset preset;
    };
    const Case cases[] = {
        {"war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx", edit::UvPreset::Character},
        {"war3.w3mod/doodads/lordaeronsummer/structures/windmill/windmill.mdx", edit::UvPreset::Prop},
        {"war3.w3mod/buildings/human/humanbarracks/humanbarracks.mdx", edit::UvPreset::HardSurface},
    };
    // Each preset under both methods (EDIT_MODE_UV_AUDIT.md U6): the default
    // held to the rows, the other measured beside it -- the gate's numbers.
    const u8 fallback = edit::UvViewOptions{}.unwrapMethod;
    for (const Case& c : cases)
    for (const u8 method : {fallback, static_cast<u8>(1 - fallback)}) {
        INFO(c.path << " method " << static_cast<u32>(method));
        const std::vector<u8> bytes = ReadCorpusFile(c.path);
        REQUIRE_FALSE(bytes.empty());
        wem::MdxConverter converter;
        wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
        REQUIRE(imported.ok());
        const wem::ProfileId profile = imported->defaultProfile;
        Bench bench(std::move(*imported.value), profile);
        bench.session.UvView().unwrapMethod = method;
        std::printf("[uv preset] %s as shipped: %zu flipped; %s\n", c.path,
                    edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Flipped).size(),
                    method == 1 ? "minimum stretch" : "conformal");
        edit::UvRefusal said = edit::PresetCmd(bench.Scope(), c.preset);
        // Character on a rig the record gives no limbs offers Prop: the button.
        if (KeyOf(said) == "edit.uv.refused.no_limbs") {
            REQUIRE(said.next.kind == edit::UvNextKind::Prop);
            said = edit::PresetCmd(bench.Scope(), edit::UvPreset::Prop);
        }
        INFO("said " << KeyOf(said));
        const edit::UvProblems& problems = edit::CachedProblems(bench.Scope());
        std::printf("[uv preset] %s: %zu overlapping, %zu flipped, %zu outside, %u stacks, coverage %.3f%s\n", c.path,
                    problems.Row(edit::UvCheckRow::Overlapping).size(), problems.Row(edit::UvCheckRow::Flipped).size(),
                    problems.Row(edit::UvCheckRow::Outside).size(), problems.stacks, Coverage(bench),
                    KeyOf(said).empty() ? "" : (" (" + KeyOf(said) + ")").c_str());
        for (const auto& [a, b] : problems.overlapPairs) {
            const auto describe = [&](const edit::UvProblemRef& r) {
                const wem::Mesh& view = bench.ViewOf(r.mesh);
                const uv::UvIslands islands = uv::BuildUvIslands(view, 0);
                const uv::UvBounds bounds = uv::BoundsOf(view, islands, r.island, 0);
                char line[160];
                std::snprintf(line, sizeof(line), "mesh %u island %u (%zu faces, closed %u) [%.3f %.3f]-[%.3f %.3f]",
                              r.mesh, r.island, islands.facesOf(r.island).size(),
                              r.island < islands.closed.size() ? islands.closed[r.island] : 0u, bounds.low.x,
                              bounds.low.y, bounds.high.x, bounds.high.y);
                return std::string(line);
            };
            bool stacked = false;
            if (a.mesh == b.mesh) {
                const wem::Mesh& view = bench.ViewOf(a.mesh);
                for (const std::vector<u32>& stack : uv::FindStacks(view, uv::BuildUvIslands(view, 0), 0))
                    stacked = stacked || (std::find(stack.begin(), stack.end(), a.island) != stack.end() &&
                                          std::find(stack.begin(), stack.end(), b.island) != stack.end());
            }
            std::printf("  overlap: %s  x  %s%s\n", describe(a).c_str(), describe(b).c_str(),
                        stacked ? " (a stack)" : "");
        }
        for (const edit::UvProblemRef& r : problems.Row(edit::UvCheckRow::Flipped)) {
            const wem::Mesh& view = bench.ViewOf(r.mesh);
            const uv::UvIslands islands = uv::BuildUvIslands(view, 0);
            const std::vector<Vector2f> uvs = UvsOfSet(view, 0);
            u32 positive = 0;
            u32 negative = 0;
            for (const u32 f : islands.facesOf(r.island))
                (SignedArea(view, uvs, f) > 0.0f ? positive : negative) += 1;
            std::printf("  flipped: mesh %u island %u, %u+ %u- faces, touched %d, loops %u\n", r.mesh, r.island,
                        positive, negative, r.touched ? 1 : 0,
                        r.island < islands.loops.size() ? islands.loops[r.island] : 0u);
        }
        f64 stretch = 0.0;
        std::vector<f32> each;
        for (u32 m = 0; m < bench.session.Document().models[0].meshes.size(); ++m) {
            const wem::Mesh& view = bench.ViewOf(m);
            if (!view.hasConnectivity())
                continue;
            for (const f32 v : uv::FaceStretch(view, uv::BuildUvIslands(view, 0), 0))
                if (v > 0.0f) {
                    stretch += v;
                    each.push_back(v);
                }
        }
        std::sort(each.begin(), each.end());
        const usize faces = each.size();
        std::printf("[uv preset] %s: stretch mean %.4f, median %.4f, 95th %.4f over %zu faces\n", c.path,
                    faces ? stretch / static_cast<f64>(faces) : 0.0, faces ? each[faces / 2] : 0.0f,
                    faces ? each[faces * 95 / 100] : 0.0f, faces);
        if (method != fallback)
            continue;
        CHECK(problems.Row(edit::UvCheckRow::Overlapping).empty());
        CHECK(problems.Row(edit::UvCheckRow::Flipped).empty());
        CHECK(problems.Row(edit::UvCheckRow::Outside).empty());
    }
}
