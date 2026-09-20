// SK4 — the organic tools (EDIT_MODE_SKIN_DESIGN.md §7, §8.2).
//
// The brush, the clipboard, the mirror, the transfer and the envelopes, each
// asked the question its gate asks:
//
//   S2  a dab equals the operation it applies;
//   S3  Connected stops at the surface's edge where Through does not;
//   S6  one stroke of many dabs is one entry, Esc restores the captures bit for
//       bit, a stroke across a seam writes both twins, and an envelope drag is
//       one entry with its Apply another.
//
// Driven through `EditSession`, the way the ribbon drives it.

#include "edit/edit_session.h"
#include "edit/skin_brush.h"
#include "edit/skin_edits.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/points.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;
namespace skinning = ::whiteout::models::wem::skinning;

namespace {

/// The rig: a root on the plane and a left and a right arm named so that §7.5's
/// token swap has something to find.
void AddRig(mdx::Model& model) {
    struct Bone {
        const char* name;
        i32 parent;
        Vector3f pivot;
    };
    const Bone bones[5]{{"root", mdx::Node::NO_PARENT, {0, 0, 0}},
                        {"arm_L", 0, {0, 1, 0}},
                        {"arm_R", 0, {0, -1, 0}},
                        {"tip_L", 1, {0, 2, 0}},
                        {"tip_R", 2, {0, -2, 0}}};
    for (u32 b = 0; b < 5; ++b) {
        mdx::Bone bone;
        bone.node.name = bones[b].name;
        bone.node.objectId = static_cast<i32>(b);
        bone.node.parentId = bones[b].parent;
        model.bones.push_back(bone);
        model.pivotPoints.push_back(bones[b].pivot);
    }
}

/// Every vertex of @p geoset bound wholly to @p bone.
void BindAll(mdx::Geoset& geoset, u32 bone) {
    geoset.matrixIndices = {bone};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(geoset.vertexPositions.size(), 0);
}

/**
 * @brief The strip: two halves meeting at `y = 0` with their OWN vertices.
 *
 * That is the UV seam of §3.2 — one position, two vertices, and faces on
 * either side that do not share an edge — so a dab over the middle has both
 * twins to write or to miss.
 *
 * The quads' diagonals are mirrored about the plane as well as their corners,
 * because a mirrored mesh has mirrored TOPOLOGY and the point map's walk can
 * only be right where the ring itself mirrors.
 *
 * A detached quad hangs half a unit above it: inside a brush sphere centred on
 * the strip, but not on the surface under the pointer.
 */
mdx::Geoset Strip() {
    mdx::Geoset geoset;
    const f32 rows[6]{-2, -1, 0, 0, 1, 2};
    for (const f32 y : rows) {
        geoset.vertexPositions.push_back(Vector3f{0, y, 0});
        geoset.vertexPositions.push_back(Vector3f{1, y, 0});
    }
    // The island, over the strip and joined to nothing.
    geoset.vertexPositions.push_back(Vector3f{0, -0.5f, 0.5f});
    geoset.vertexPositions.push_back(Vector3f{1, -0.5f, 0.5f});
    geoset.vertexPositions.push_back(Vector3f{1, 0.5f, 0.5f});
    geoset.vertexPositions.push_back(Vector3f{0, 0.5f, 0.5f});

    geoset.vertexNormals.assign(geoset.vertexPositions.size(), Vector3f{0, 0, 1});
    std::vector<Vector2f> uv;
    for (u32 v = 0; v < geoset.vertexPositions.size(); ++v) {
        // The twins differ in UV, which is what made them two vertices.
        const f32 u = geoset.vertexPositions[v].x;
        const f32 t = v < 6 ? 0.25f : 0.75f;
        uv.push_back(Vector2f{u, t});
    }
    geoset.textureCoordinateSets.push_back(std::move(uv));

    const auto quad = [&geoset](u16 a, u16 b, u16 c, u16 d, bool flip) {
        if (flip) {
            // The diagonal runs d-b rather than a-c: the mirror of the one
            // below the plane.
            geoset.faces.insert(geoset.faces.end(), {a, b, d, b, c, d});
        } else {
            geoset.faces.insert(geoset.faces.end(), {a, b, c, a, c, d});
        }
    };
    quad(0, 1, 3, 2, false); // y -2 -> -1
    quad(2, 3, 5, 4, false); // y -1 -> 0
    quad(6, 7, 9, 8, true);  // y 0 -> 1
    quad(8, 9, 11, 10, true);// y 1 -> 2
    quad(12, 13, 14, 15, false);
    geoset.materialId = 0;
    BindAll(geoset, 0);
    return geoset;
}

/// A coarse stand-in for the strip: what To LODs has to fill in (§7.6).
mdx::Geoset Coarse() {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{0, -2, 0}, Vector3f{1, -2, 0}, Vector3f{1, 2, 0},
                              Vector3f{0, 2, 0}};
    geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back(
        {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = 0;
    BindAll(geoset, 0);
    return geoset;
}

mdx::Model MakeMdx() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "skinorganic";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    material.layers.push_back(layer);
    model.materials.push_back(material);

    AddRig(model);
    model.geosets.push_back(Strip());
    model.geosets.push_back(Coarse());
    return model;
}

wem::Document Import() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(MakeMdx());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

constexpr u32 kRoot = 0;
constexpr u32 kArmL = 1;
constexpr u32 kArmR = 2;
constexpr u32 kStrip = 0;
constexpr u32 kCoarse = 1;

struct Fixture {
    edit::EditSession session{Import(), wem::ProfileId::Wc3Classic};
    std::vector<skinning::PointTable> tables;

    Fixture() {
        // The coarse mesh is the strip's LOD 1: what To LODs walks.
        Model().meshes[kCoarse].lodLevel = 1;
        for (const wem::Mesh& mesh : Model().meshes)
            tables.push_back(skinning::BuildPointTable(mesh));
        session.SkinPicks().Resize(static_cast<u32>(Model().meshes.size()));
    }

    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[session.ModelIndex()];
    }
    std::span<const skinning::PointTable> Points() const {
        return tables;
    }
    const skinning::PointTable& Table(u32 mesh) const {
        return tables[mesh];
    }
    std::span<const Vector3f> Positions(u32 mesh) {
        return Model().meshes[mesh].attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                             wem::geom::Domain::Vertex);
    }

    void Select(u32 mesh, const std::vector<u32>& vertices) {
        session.SkinPicks().Of(mesh).SetAll(vertices);
        session.SkinPicks().primaryMesh = mesh;
        session.SkinPicks().primaryVertex = vertices.empty() ? wem::kInvalidIndex : vertices[0];
    }
    void SelectAll(u32 mesh) {
        std::vector<u32> all(Model().meshes[mesh].vertexCount());
        for (u32 v = 0; v < all.size(); ++v)
            all[v] = v;
        Select(mesh, all);
    }
    void SelectNone() {
        session.SkinPicks().Clear();
    }

    edit::SkinRun Run(const edit::SkinOpRequest& request) {
        edit::SkinRun run = edit::RunSkin(Model(), session.SkinPicks(), Points(), request);
        if (!run.edit.empty())
            session.Commit(run.edit);
        return run;
    }

    /// Bind every vertex above the plane to the left arm and every one below it
    /// to the right: the asymmetric start a mirror has something to do to.
    void SplitByHand() {
        const std::span<const Vector3f> at = Positions(kStrip);
        std::vector<u32> upper;
        std::vector<u32> lower;
        for (u32 v = 0; v < at.size(); ++v) {
            if (at[v].y > 0.25f)
                upper.push_back(v);
            else if (at[v].y < -0.25f)
                lower.push_back(v);
        }
        edit::SkinOpRequest request;
        request.op = edit::SkinOp::Rigid;
        request.bone = kArmL;
        Select(kStrip, upper);
        Run(request);
        request.bone = kArmR;
        Select(kStrip, lower);
        Run(request);
        SelectNone();
    }
};

f32 WeightOn(const wem::Mesh& mesh, u32 vertex, u32 bone) {
    for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex)) {
        if (influence.bone == bone)
            return influence.weight;
    }
    return 0.0f;
}

/// A brush that writes whatever it covers, whole: the one shape a dab can be
/// compared with a command.
edit::BrushState FlatBrush(edit::BrushMode mode) {
    edit::BrushState brush;
    brush.mode = mode;
    brush.strength = 1.0f;
    brush.falloff = edit::BrushFalloff::Constant;
    brush.footprint = edit::BrushFootprint::Through;
    brush.limit = false;
    return brush;
}

} // namespace

// ---- S2: a dab is the operation it applies ------------------------------------

TEST_CASE("S2 a dab at full strength is the command it applies", "[skin_organic]") {
    Fixture f;
    const edit::BrushState brush = FlatBrush(edit::BrushMode::Set);
    const edit::BrushDab dab =
        edit::DabAt(f.Table(kStrip), f.Positions(kStrip), {}, 0, Vector3f{0.5f, 0, 0}, 100.0f,
                    brush, Vector3f{0, 0, 10});
    REQUIRE(dab.points.size() == f.Table(kStrip).pointCount);

    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Set;
    request.bone = kArmL;
    request.value = 0.5f;

    // What the command does to a copy of the model, through the ribbon's path.
    f.SelectAll(kStrip);
    const wem::Model expected = [&] {
        Fixture other;
        other.SelectAll(kStrip);
        other.Run(request);
        return other.Model();
    }();

    f.SelectNone();
    edit::WriteDab(f.Model(), kStrip, f.Points(), dab, brush.mode, request, brush.limit);
    for (u32 v = 0; v < f.Model().meshes[kStrip].vertexCount(); ++v) {
        CHECK(WeightOn(f.Model().meshes[kStrip], v, kArmL) ==
              Catch::Approx(WeightOn(expected.meshes[kStrip], v, kArmL)));
        CHECK(WeightOn(f.Model().meshes[kStrip], v, kRoot) ==
              Catch::Approx(WeightOn(expected.meshes[kStrip], v, kRoot)));
    }
}

// ---- S3: what a footprint reaches ---------------------------------------------

TEST_CASE("S3 Connected stops at the surface where Through does not",
          "[skin_organic]") {
    Fixture f;
    const skinning::PointTable& table = f.Table(kStrip);
    const std::span<const Vector3f> at = f.Positions(kStrip);
    const u32 seed = table.pointOfVertex(4); // the welded point on the plane
    REQUIRE(seed != wem::kInvalidIndex);

    edit::BrushState brush = FlatBrush(edit::BrushMode::Add);
    brush.footprint = edit::BrushFootprint::Connected;
    const edit::BrushDab walked =
        edit::DabAt(table, at, {}, seed, Vector3f{0.5f, 0, 0}, 1.2f, brush, Vector3f{0, 0, 10});
    brush.footprint = edit::BrushFootprint::Through;
    const edit::BrushDab sphere =
        edit::DabAt(table, at, {}, seed, Vector3f{0.5f, 0, 0}, 1.2f, brush, Vector3f{0, 0, 10});

    // The island hangs inside the sphere but off the surface, so the walk never
    // reaches it and the sphere takes it.
    const u32 island = table.pointOfVertex(12);
    REQUIRE(island != wem::kInvalidIndex);
    CHECK(std::find(walked.points.begin(), walked.points.end(), island) == walked.points.end());
    CHECK(std::find(sphere.points.begin(), sphere.points.end(), island) != sphere.points.end());
    CHECK(walked.points.size() < sphere.points.size());

    SECTION("and a point past the radius is in neither") {
        const u32 far = table.pointOfVertex(0); // y = -2
        CHECK(std::find(walked.points.begin(), walked.points.end(), far) == walked.points.end());
        CHECK(std::find(sphere.points.begin(), sphere.points.end(), far) == sphere.points.end());
    }
}

// ---- S6: a stroke is one entry ------------------------------------------------

TEST_CASE("S6 one stroke of many dabs is one entry", "[skin_organic]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const skinning::PointTable& table = f.Table(kStrip);

    edit::BrushState brush = FlatBrush(edit::BrushMode::Add);
    brush.strength = 0.2f;
    brush.footprint = edit::BrushFootprint::Connected;
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Add;
    request.bone = kArmL;
    request.value = 1.0f;

    const usize before = f.session.JournalSize();
    // The press captures nothing; each dab captures what it is about to write
    // and only if the stroke has not captured it already (§7.2).
    edit::SkinCapture capture;
    for (u32 step = 0; step < 5; ++step) {
        const f32 y = -1.0f + 0.5f * static_cast<f32>(step);
        const u32 seed = table.pointOfVertex(4);
        const edit::BrushDab dab = edit::DabAt(table, f.Positions(kStrip), {}, seed,
                                               Vector3f{0.5f, y, 0}, 1.2f, brush,
                                               Vector3f{0, 0, 10});
        edit::CaptureDab(capture, f.Model(), kStrip, f.Points(), dab);
        edit::WriteDab(f.Model(), kStrip, f.Points(), dab, brush.mode, request, brush.limit);
    }
    const edit::SkinEdit stroke = edit::MakeSkinEdit(f.Model(), std::move(capture));
    REQUIRE(!stroke.empty());
    f.session.Commit(stroke);

    CHECK(f.session.JournalSize() == before + 1);
    CHECK(WeightOn(f.Model().meshes[kStrip], 4, kArmL) > 0.0f);
    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
    f.session.Redo();
    CHECK(WeightOn(f.Model().meshes[kStrip], 4, kArmL) > 0.0f);
}

TEST_CASE("S6 Esc during a stroke puts the captures back", "[skin_organic]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const skinning::PointTable& table = f.Table(kStrip);
    const usize before = f.session.JournalSize();

    edit::BrushState brush = FlatBrush(edit::BrushMode::Set);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Set;
    request.bone = kArmL;
    request.value = 1.0f;

    edit::SkinCapture capture;
    for (u32 step = 0; step < 3; ++step) {
        const edit::BrushDab dab =
            edit::DabAt(table, f.Positions(kStrip), {}, table.pointOfVertex(4),
                        Vector3f{0.5f, static_cast<f32>(step) * 0.5f, 0}, 1.0f, brush,
                        Vector3f{0, 0, 10});
        edit::CaptureDab(capture, f.Model(), kStrip, f.Points(), dab);
        edit::WriteDab(f.Model(), kStrip, f.Points(), dab, brush.mode, request, brush.limit);
    }
    REQUIRE(!wem::SameReflected(f.Doc(), original));

    edit::RestoreSkin(f.Model(), capture);
    CHECK(wem::SameReflected(f.Doc(), original));
    // And nothing was journalled: Esc commits no entry at all.
    CHECK(f.session.JournalSize() == before);
}

TEST_CASE("S6 a stroke across a seam writes both twins", "[skin_organic]") {
    Fixture f;
    const skinning::PointTable& table = f.Table(kStrip);
    const u32 point = table.pointOfVertex(4);
    REQUIRE(point != wem::kInvalidIndex);
    // The seam: vertices 4 and 6 are one position and one point.
    const std::span<const u32> members = table.membersOf(point);
    REQUIRE(members.size() == 2u);

    edit::BrushState brush = FlatBrush(edit::BrushMode::Set);
    const edit::BrushDab dab = edit::DabAt(table, f.Positions(kStrip), {}, point,
                                           Vector3f{0.0f, 0, 0}, 0.1f, brush,
                                           Vector3f{0, 0, 10});
    REQUIRE(dab.points.size() == 1u);

    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Set;
    request.bone = kArmL;
    request.value = 1.0f;
    edit::WriteDab(f.Model(), kStrip, f.Points(), dab, brush.mode, request, brush.limit);

    const wem::Mesh& mesh = f.Model().meshes[kStrip];
    for (const u32 vertex : members)
        CHECK(WeightOn(mesh, vertex, kArmL) == Catch::Approx(1.0f));
}

// ---- S6: Copy and Paste (§7.4) ------------------------------------------------

TEST_CASE("S6 Paste gives every selected point the copied set", "[skin_organic]") {
    Fixture f;
    f.SplitByHand();
    const wem::Document original = f.Doc();

    // Copy from a point on the left arm.
    f.Select(kStrip, {8});
    const edit::SkinClipboard clip =
        edit::CopySkin(f.Model(), f.session.SkinPicks(), f.Points(), /*wholeSelection=*/false);
    REQUIRE(clip.weights.size() == 1u);
    CHECK(clip.weights[0].size() == 1u);
    CHECK(clip.weights[0][0].bone == kArmL);

    f.Select(kStrip, {0, 1});
    const usize before = f.session.JournalSize();
    edit::SkinRun run = edit::PasteSkin(f.Model(), f.session.SkinPicks(), f.Points(), clip);
    REQUIRE(!run.edit.empty());
    f.session.Commit(run.edit);
    CHECK(f.session.JournalSize() == before + 1);
    CHECK(WeightOn(f.Model().meshes[kStrip], 0, kArmL) == Catch::Approx(1.0f));
    CHECK(WeightOn(f.Model().meshes[kStrip], 1, kArmL) == Catch::Approx(1.0f));

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("S6 Paste Nearest takes each point's own nearest copy", "[skin_organic]") {
    Fixture f;
    f.SplitByHand();

    // Copy the whole strip, which keeps a position per point (§7.4).
    f.SelectAll(kStrip);
    const edit::SkinClipboard clip =
        edit::CopySkin(f.Model(), f.session.SkinPicks(), f.Points(), /*wholeSelection=*/true);
    REQUIRE(clip.weights.size() > 2u);
    REQUIRE(clip.at.size() == clip.weights.size());

    // Paste it onto the coarse mesh, whose corners sit at the strip's ends.
    f.Select(kCoarse, {0, 1, 2, 3});
    const edit::SkinRun run =
        edit::PasteNearestSkin(f.Model(), f.session.SkinPicks(), f.Points(), clip);
    CHECK(!run.edit.empty());
    const wem::Mesh& coarse = f.Model().meshes[kCoarse];
    // Corners 0 and 1 are at y = -2 and take the right arm; 2 and 3 at y = +2
    // take the left.
    CHECK(WeightOn(coarse, 0, kArmR) == Catch::Approx(1.0f));
    CHECK(WeightOn(coarse, 1, kArmR) == Catch::Approx(1.0f));
    CHECK(WeightOn(coarse, 2, kArmL) == Catch::Approx(1.0f));
    CHECK(WeightOn(coarse, 3, kArmL) == Catch::Approx(1.0f));
}

// ---- S6: Mirror (§7.5) --------------------------------------------------------

TEST_CASE("S6 Mirror writes the far side from the near one", "[skin_organic]") {
    Fixture f;
    // Only the positive side is painted; the negative side is still on the root.
    const std::span<const Vector3f> at = f.Positions(kStrip);
    std::vector<u32> upper;
    for (u32 v = 0; v < at.size(); ++v) {
        if (at[v].y > 0.25f)
            upper.push_back(v);
    }
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kArmL;
    f.Select(kStrip, upper);
    f.Run(request);
    f.SelectNone();
    const wem::Document before = f.Doc();

    edit::MirrorRequest mirror;
    mirror.axis = skinning::MirrorAxis::Y;
    mirror.positive = true;
    const usize entries = f.session.JournalSize();
    edit::MirrorRun run = edit::MirrorSkin(f.Model(), f.session.SkinPicks(), f.Points(), mirror);
    REQUIRE(!run.run.edit.empty());
    f.session.Commit(run.run.edit);
    CHECK(f.session.JournalSize() == entries + 1);
    CHECK(run.unmapped == 0u);

    const wem::Mesh& mesh = f.Model().meshes[kStrip];
    for (u32 v = 0; v < at.size(); ++v) {
        if (at[v].y < -0.25f) {
            // The bone's own mirror, found by the L/R token swap.
            CHECK(WeightOn(mesh, v, kArmR) == Catch::Approx(1.0f));
        } else if (at[v].y > 0.25f) {
            // The source side is untouched: a mirror writes one side.
            CHECK(WeightOn(mesh, v, kArmL) == Catch::Approx(1.0f));
        }
    }

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), before));
}

TEST_CASE("S6 a mirror override is one entry and beats the name", "[skin_organic]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const usize before = f.session.JournalSize();
    edit::SkinSetupEdit setup = edit::SetMirrorOverride(f.Model(), kArmL, kRoot);
    REQUIRE(!setup.empty());
    f.session.Commit(setup);
    CHECK(f.session.JournalSize() == before + 1);
    CHECK(f.Model().nodes.nodes[kArmL].skin.mirror == kRoot);

    const std::vector<skinning::BoneMirror> map =
        skinning::BuildBoneMirror(f.Model().nodes, skinning::MirrorAxis::Y);
    CHECK(map[kArmL].node == kRoot);
    CHECK(map[kArmL].source == skinning::MirrorSource::Override);

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
}

// ---- S6: Transfer and To LODs (§7.6) ------------------------------------------

TEST_CASE("S6 To LODs gives the coarse mesh the fine one's weights", "[skin_organic]") {
    Fixture f;
    f.SplitByHand();
    const wem::Document before = f.Doc();

    const usize entries = f.session.JournalSize();
    edit::TransferRun run = edit::SkinToLods(f.Model(), f.Points());
    REQUIRE(!run.run.edit.empty());
    f.session.Commit(run.run.edit);
    CHECK(f.session.JournalSize() == entries + 1);
    CHECK(run.unreached == 0u);
    CHECK(run.transferred == f.Table(kCoarse).pointCount);

    const wem::Mesh& coarse = f.Model().meshes[kCoarse];
    CHECK(WeightOn(coarse, 0, kArmR) == Catch::Approx(1.0f));
    CHECK(WeightOn(coarse, 2, kArmL) == Catch::Approx(1.0f));
    // And the fine mesh it read from is untouched: a transfer writes one way.
    CHECK(WeightOn(f.Model().meshes[kStrip], 0, kArmR) == Catch::Approx(1.0f));

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), before));
}

TEST_CASE("S6 Transfer offers the LOD 0 meshes outside the selection",
          "[skin_organic]") {
    Fixture f;
    f.SelectAll(kCoarse);
    const std::vector<u32> sources =
        edit::DefaultTransferSources(f.Model(), f.session.SkinPicks());
    REQUIRE(sources.size() == 1u);
    CHECK(sources[0] == kStrip);

    SECTION("and a mesh that IS the selection is not its own source") {
        f.SelectAll(kStrip);
        CHECK(edit::DefaultTransferSources(f.Model(), f.session.SkinPicks()).empty());
    }
}

// ---- S6: Envelopes (§8.2) -----------------------------------------------------

TEST_CASE("S6 an envelope drag is one entry and its Apply is another",
          "[skin_organic]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const usize before = f.session.JournalSize();

    // What the bone has with nothing saved: the measured Organic default.
    const wem::Envelope measured =
        edit::EnvelopeOf(f.Model(), f.Points(), f.session.SkinPicks(), kArmL);
    CHECK(measured.outerStart >= measured.innerStart);
    CHECK(!f.Model().nodes.nodes[kArmL].skin.envelope.has_value());

    // The drag: one `SkinSetupEdit` on release (§8.2).
    wem::Envelope dragged = measured;
    dragged.outerStart = measured.outerStart + 1.0f;
    dragged.outerEnd = measured.outerEnd + 1.0f;
    edit::SkinSetupEdit saved = edit::SaveEnvelope(f.Model(), kArmL, dragged);
    REQUIRE(!saved.empty());
    f.session.Commit(saved);
    CHECK(f.session.JournalSize() == before + 1);
    REQUIRE(f.Model().nodes.nodes[kArmL].skin.envelope.has_value());
    CHECK(*f.Model().nodes.nodes[kArmL].skin.envelope == dragged);

    // Apply: a second entry, and it writes WEIGHTS rather than the recipe.
    f.SelectNone();
    edit::SkinRun applied = edit::ApplyEnvelopes(f.Model(), f.session.SkinPicks(), f.Points(), {});
    REQUIRE(!applied.edit.empty());
    f.session.Commit(applied.edit);
    CHECK(f.session.JournalSize() == before + 2);
    CHECK(applied.result.changed > 0u);

    // Undo the weights, and the envelope is still there: the recipe and what it
    // wrote are two entries.
    f.session.Undo();
    CHECK(f.Model().nodes.nodes[kArmL].skin.envelope.has_value());
    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("S6 an envelope preview is put back without an entry", "[skin_organic]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const usize before = f.session.JournalSize();

    // The preview is the same write, kept out of the journal: the capture is
    // what puts it back (§8.2).
    edit::SkinCapture capture;
    for (u32 mesh = 0; mesh < f.Model().meshes.size(); ++mesh) {
        std::vector<u32> all(f.Table(mesh).pointCount);
        for (u32 p = 0; p < all.size(); ++p)
            all[p] = p;
        edit::BrushDab dab;
        dab.points = all;
        edit::CaptureDab(capture, f.Model(), mesh, f.Points(), dab);
    }
    edit::SkinRun preview =
        edit::ApplyEnvelopes(f.Model(), f.session.SkinPicks(), f.Points(), {});
    REQUIRE(preview.result.changed > 0u);
    REQUIRE(!wem::SameReflected(f.Doc(), original));

    edit::RestoreSkin(f.Model(), capture);
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(f.session.JournalSize() == before);
}
