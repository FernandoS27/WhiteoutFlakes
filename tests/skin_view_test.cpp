// The Skin workspace's view half (EDIT_MODE_SKIN_DESIGN.md §4.2, §4.3, §5.3).
//
// Two claims:
//
//   1. Every Problems kind of §4.2 fires on a fixture built to carry it, and
//      only on the vertices that carry it.
//   2. The element mapping equals `toMdx`'s own vertex order, geoset by geoset:
//      the map is built from `MdxGeosetVertices`, and the export is asked
//      separately, so a map built from the wrong slice would not line up.

#include "edit/edit_session.h"
#include "edit/skin_edits.h"
#include "edit/skin_state.h"
#include "edit/skin_view.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/skinning/points.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;
namespace skinning = ::whiteout::models::wem::skinning;

namespace {

/// A quad, each corner given its own influences below.
mdx::Geoset Quad(f32 x, u32 bone = 0) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{x, 0, 0}, Vector3f{x + 1, 0, 0}, Vector3f{x + 1, 1, 0},
                              Vector3f{x, 1, 0}};
    geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back(
        {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = 0;
    geoset.matrixIndices = {bone};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(4, 0);
    return geoset;
}

/// @p bones bones in a chain, plus @p helpers helper nodes after them — a
/// non-Bone a vertex can be made to name (§4.2).
mdx::Model MakeMdx(std::vector<mdx::Geoset> geosets, u32 bones, u32 helpers = 0) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "skinview";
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
    for (u32 b = 0; b < bones; ++b) {
        mdx::Bone bone;
        bone.node.name = "bone" + std::to_string(b);
        bone.node.objectId = static_cast<i32>(b);
        bone.node.parentId = b == 0 ? mdx::Node::NO_PARENT : 0;
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, static_cast<f32>(b)});
    }
    for (u32 h = 0; h < helpers; ++h) {
        mdx::Helper helper;
        helper.node.name = "helper" + std::to_string(h);
        helper.node.objectId = static_cast<i32>(bones + h);
        helper.node.parentId = 0;
        model.helpers.push_back(helper);
        model.pivotPoints.push_back(Vector3f{1, 0, 0});
    }
    for (mdx::Geoset& geoset : geosets)
        model.geosets.push_back(std::move(geoset));
    return model;
}

/// A plain layer imports as a classic material, so every section would be
/// drawn by Classic alone; the cases read the Reforged encoding of the same
/// geometry too, so the fixture's sections are drawn by both.
wem::Document Import(const mdx::Model& file) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(file);
    REQUIRE(result.ok());
    for (wem::Mesh& mesh : result.value->models.front().meshes)
        for (wem::MeshSection& section : mesh.sections)
            section.profiles |= wem::ProfileBit(wem::ProfileId::Wc3Reforged);
    return std::move(*result.value);
}

/// Replace one vertex's influences outright.
void SetVertex(wem::Mesh& mesh, u32 vertex, std::vector<wem::geom::Influence> influences) {
    mesh.skin.assignVertex(vertex, influences);
}

std::vector<skinning::PointTable> TablesOf(const wem::Model& model) {
    std::vector<skinning::PointTable> tables;
    for (const wem::Mesh& mesh : model.meshes)
        tables.push_back(skinning::BuildPointTable(mesh));
    return tables;
}

} // namespace

// ---- 1. The Problems kinds -------------------------------------------------------

TEST_CASE("every Problems kind fires on the vertex that carries it", "[skin_view]") {
    // Eight corners in one mesh so each vertex can carry a different fault.
    // Three triangles with area: a lone one, then a quad whose two corners 4
    // and 5 sit at the same place, which makes them one point (§3.2).
    mdx::Geoset wide;
    wide.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0},
                            Vector3f{3, 0, 0}, Vector3f{4, 0, 0}, Vector3f{4, 0, 0},
                            Vector3f{3, 1, 0}, Vector3f{4, 1, 0}};
    wide.vertexNormals.assign(8, Vector3f{0, 0, 1});
    wide.textureCoordinateSets.push_back(std::vector<Vector2f>(8, Vector2f{0, 0}));
    wide.faces = {0, 1, 2, 3, 4, 6, 5, 7, 6};
    wide.materialId = 0;
    wide.matrixIndices = {0};
    wide.matrixGroups = {1};
    wide.vertexGroups.assign(8, 0);
    wem::Document document = Import(MakeMdx({wide}, /*bones=*/6, /*helpers=*/1));
    wem::Model& model = document.models[0];
    wem::Mesh& mesh = model.meshes[0];
    const u32 helper = 6; // the one non-Bone node

    // 0: nothing at all.
    SetVertex(mesh, 0, {});
    // 1: sums to 0.8.
    SetVertex(mesh, 1, {{0, 0.8f}});
    // 2: six influences, past Reforged's four.
    SetVertex(mesh, 2, {{0, 0.3f}, {1, 0.2f}, {2, 0.2f}, {3, 0.1f}, {4, 0.1f}, {5, 0.1f}});
    // 3: a helper, which is not a Bone.
    SetVertex(mesh, 3, {{helper, 1.0f}});
    // 4 and 5 sit at the same position, so they are one point; giving them
    // different weights makes the point disagree (§3.2).
    SetVertex(mesh, 4, {{0, 1.0f}});
    SetVertex(mesh, 5, {{1, 1.0f}});
    // 6 and 7: clean.
    SetVertex(mesh, 6, {{0, 1.0f}});
    SetVertex(mesh, 7, {{0, 1.0f}});

    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const edit::WrittenSkins written =
        edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Reforged);
    // The file must hold the mesh at all, or every vertex would read as
    // differing from it and the kinds below would prove nothing.
    REQUIRE(mesh.faceSet().faceCount() == 3u);
    REQUIRE_FALSE(written.meshes[0].geosets.empty());
    REQUIRE_FALSE(written.meshes[0].geosets.front().vertices.empty());
    const edit::SkinProblems problems =
        edit::FindSkinProblems(model, wem::ProfileId::Wc3Reforged, written, tables);
    REQUIRE(problems.meshes.size() == 1u);
    const std::vector<u8>& flags = problems.meshes[0];
    // The import may split a corner into a new vertex, which it appends, so the
    // eight the fixture named keep their indices.
    REQUIRE(flags.size() >= 8u);

    CHECK((flags[0] & edit::kSkinProblemUnskinned) != 0);
    CHECK((flags[1] & edit::kSkinProblemUnnormalised) != 0);
    CHECK((flags[2] & edit::kSkinProblemOverLimit) != 0);
    CHECK((flags[3] & edit::kSkinProblemNonBone) != 0);
    CHECK((flags[4] & edit::kSkinProblemPointDisagrees) != 0);
    CHECK((flags[5] & edit::kSkinProblemPointDisagrees) != 0);
    // The clean ones are clean.
    CHECK(flags[6] == 0);
    CHECK(flags[7] == 0);
    // And each kind is only on its own vertex.
    CHECK((flags[6] & edit::kSkinProblemUnskinned) == 0);
    CHECK((flags[0] & edit::kSkinProblemOverLimit) == 0);
    CHECK((flags[3] & edit::kSkinProblemUnnormalised) == 0);

    // Over the limit means the file cannot hold it, so the file's four differ
    // from the document's six: the two kinds land together, by construction.
    CHECK((flags[2] & edit::kSkinProblemWrittenDiffers) != 0);

    // The counts are per point, and the disagreeing pair is ONE point.
    CHECK(problems.points[0] == 1u); // unskinned
    CHECK(problems.points[5] == 1u); // the seam point
    CHECK(problems.flaggedVertices >= 6u);
}

TEST_CASE("a vertex no geoset holds is not reported as differing", "[skin_view]") {
    // An eighth vertex no face uses: the export writes nothing for it, which
    // says nothing about its weights rather than contradicting them (§4.2).
    mdx::Geoset spare = Quad(0);
    spare.vertexPositions.push_back(Vector3f{9, 9, 0});
    spare.vertexNormals.push_back(Vector3f{0, 0, 1});
    spare.textureCoordinateSets[0].push_back(Vector2f{0, 0});
    spare.vertexGroups.push_back(0);
    wem::Document document = Import(MakeMdx({spare}, /*bones=*/2));
    wem::Mesh& mesh = document.models[0].meshes[0];
    const u32 loose = mesh.skin.vertexCount() - 1;
    SetVertex(mesh, loose, {{1, 1.0f}});

    const std::vector<skinning::PointTable> tables = TablesOf(document.models[0]);
    const edit::WrittenSkins written =
        edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Reforged);
    const edit::SkinProblems problems =
        edit::FindSkinProblems(document.models[0], wem::ProfileId::Wc3Reforged, written, tables);
    REQUIRE(problems.meshes[0].size() > loose);
    // It is skinned, and the file is silent about it: neither kind fires.
    CHECK((problems.meshes[0][loose] & edit::kSkinProblemWrittenDiffers) == 0);
    CHECK((problems.meshes[0][loose] & edit::kSkinProblemUnskinned) == 0);
}

TEST_CASE("a clean model has no problems at all", "[skin_view]") {
    const wem::Document document = Import(MakeMdx({Quad(0), Quad(4)}, /*bones=*/2));
    const wem::Model& model = document.models[0];
    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const edit::WrittenSkins written =
        edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Reforged);
    const edit::SkinProblems problems =
        edit::FindSkinProblems(model, wem::ProfileId::Wc3Reforged, written, tables);
    CHECK_FALSE(problems.Any());
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k)
        CHECK(problems.points[k] == 0u);
}

TEST_CASE("the classic snap is not reported as a difference", "[skin_view]") {
    // A weight the byte encoding cannot hold exactly: 1/3 each over three
    // bones. Written as Classic it becomes a group, which is a whole encoding
    // away from the document's floats; that is §12.6's tolerance's business,
    // not this kind's (§4.2).
    wem::Document document = Import(MakeMdx({Quad(0)}, /*bones=*/3));
    wem::Mesh& mesh = document.models[0].meshes[0];
    for (u32 v = 0; v < 4; ++v)
        SetVertex(mesh, v, {{0, 1.0f / 3.0f}, {1, 1.0f / 3.0f}, {2, 1.0f / 3.0f}});
    const std::vector<skinning::PointTable> tables = TablesOf(document.models[0]);
    const edit::WrittenSkins classic =
        edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Classic);
    REQUIRE(classic.classic);
    const edit::SkinProblems problems =
        edit::FindSkinProblems(document.models[0], wem::ProfileId::Wc3Classic, classic, tables);
    for (const u8 flag : problems.meshes[0])
        CHECK((flag & edit::kSkinProblemWrittenDiffers) == 0);
}

// ---- 2. The element mapping -------------------------------------------------------

TEST_CASE("the element map is toMdx's own vertex order, geoset by geoset", "[skin_view]") {
    const wem::Document document = Import(MakeMdx({Quad(0), Quad(4), Quad(8)}, /*bones=*/2));
    const wem::Model& model = document.models[0];
    // A plain layer is a classic material, so a classic-only file is what this
    // fixture is; the export refuses a profile the document does not carry.
    const wem::ProfileId profile = wem::ProfileId::Wc3Classic;

    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, profile);
    const std::vector<std::vector<u32>> geosetVertices = wem::MdxGeosetVertices(document, 0, profile);
    REQUIRE(map.geosetsOfMesh.size() == model.meshes.size());
    // A section both profiles draw is sliced alike for both (§12.4): only a
    // profile mask, never the profile itself, takes a geoset out.
    CHECK(wem::MdxGeosetVertices(document, 0, wem::ProfileId::Wc3Reforged) == geosetVertices);

    std::vector<u32> counts;
    for (const wem::Mesh& mesh : model.meshes)
        counts.push_back(static_cast<u32>(
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size()));
    const edit::SkinElementMap elements =
        edit::BuildSkinElementMap(map.geosetsOfMesh, geosetVertices, counts);
    REQUIRE(elements.meshes.size() == model.meshes.size());

    // The export itself, asked separately: the geoset a WEM vertex is in and
    // the index it sits at there must be what the map says.
    const wem::MdxConverter converter;
    wem::Result<mdx::Model> exported = converter.toMdx(document, profile, 800);
    INFO(exported.diagnostics.formatHistogram());
    REQUIRE(exported.ok());

    for (u32 m = 0; m < model.meshes.size(); ++m) {
        std::vector<u32> all(counts[m]);
        for (u32 v = 0; v < counts[m]; ++v)
            all[v] = v;
        const std::vector<edit::GeosetElements> where = edit::ElementsOf(elements, m, all);
        // Every geoset the mesh writes appears, and no other.
        REQUIRE(where.size() == map.geosetsOfMesh[m].size());
        for (const edit::GeosetElements& row : where) {
            const u32 geoset = static_cast<u32>(row.geoset);
            REQUIRE(std::find(map.geosetsOfMesh[m].begin(), map.geosetsOfMesh[m].end(), geoset) !=
                    map.geosetsOfMesh[m].end());
            REQUIRE(geoset < exported.value->geosets.size());
            // Every vertex of the geoset is named exactly once.
            CHECK(row.elements.size() == exported.value->geosets[geoset].vertexPositions.size());
            CHECK(row.elements.size() == geosetVertices[geoset].size());
            // And each element's POSITION is the WEM vertex's, which is what
            // makes the two orders the same order rather than the same length.
            const auto positions = model.meshes[m].attributes.get<const Vector3f>(
                wem::geom::names::kPosition, wem::geom::Domain::Vertex);
            for (const u32 element : row.elements) {
                const u32 vertex = geosetVertices[geoset][element];
                const Vector3f& a = exported.value->geosets[geoset].vertexPositions[element];
                const Vector3f& b = positions[vertex];
                CHECK(a.x == Catch::Approx(b.x).margin(1e-4f));
                CHECK(a.y == Catch::Approx(b.y).margin(1e-4f));
                CHECK(a.z == Catch::Approx(b.z).margin(1e-4f));
            }
        }
    }
}

TEST_CASE("one vertex in two geosets lands in both", "[skin_view]") {
    // Two sections of one mesh sharing a vertex slice the mesh into two
    // geosets, and a vertex on the border is in both (§4.3).
    const wem::Document document = Import(MakeMdx({Quad(0)}, /*bones=*/2));
    const wem::Model& model = document.models[0];
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, wem::ProfileId::Wc3Classic);
    const std::vector<std::vector<u32>> geosetVertices =
        wem::MdxGeosetVertices(document, 0, wem::ProfileId::Wc3Classic);
    const std::vector<u32> counts = {4};
    const edit::SkinElementMap elements =
        edit::BuildSkinElementMap(map.geosetsOfMesh, geosetVertices, counts);
    // One section here, so one entry per vertex — the shape the CSR promises.
    const std::vector<u32> corners = {0, 1, 2, 3};
    const std::vector<edit::GeosetElements> where = edit::ElementsOf(elements, 0, corners);
    REQUIRE(where.size() == 1u);
    CHECK(where.front().elements.size() == 4u);
    // A vertex nothing writes gives nothing rather than a bad element.
    const std::vector<u32> past = {99};
    const std::vector<u32> first = {0};
    CHECK(edit::ElementsOf(elements, 0, past).empty());
    CHECK(edit::ElementsOf(elements, 7, first).empty());
}

// ---- 3. The weight table ----------------------------------------------------------

TEST_CASE("the weight table reads the selection, heaviest first", "[skin_view]") {
    wem::Document document = Import(MakeMdx({Quad(0)}, /*bones=*/3));
    wem::Mesh& mesh = document.models[0].meshes[0];
    SetVertex(mesh, 0, {{0, 0.6f}, {1, 0.4f}});
    SetVertex(mesh, 1, {{0, 0.6f}, {1, 0.4f}});
    SetVertex(mesh, 2, {{0, 0.2f}, {2, 0.8f}});
    SetVertex(mesh, 3, {{0, 1.0f}});

    const edit::WrittenSkins written =
        edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Reforged);

    // Two vertices that agree: one row each, neither mixed.
    edit::SkinSelection pair;
    pair.Resize(1);
    pair.Of(0).SetAll({0, 1});
    const std::vector<edit::SkinWeightRow> rows =
        edit::SkinWeightRows(document.models[0], pair, written, TablesOf(document.models[0]));
    REQUIRE(rows.size() == 2u);
    CHECK(rows[0].node == 0u);
    CHECK(rows[0].value == Catch::Approx(0.6f).margin(1e-4f));
    CHECK_FALSE(rows[0].mixed);
    CHECK(rows[1].node == 1u);
    CHECK(rows[1].value == Catch::Approx(0.4f).margin(1e-4f));
    CHECK_FALSE(rows[1].mixed);

    // Add one that disagrees: bone 0 becomes mixed, and bone 2 appears with a
    // low of 0 because two of the three selected vertices do not name it.
    edit::SkinSelection three;
    three.Resize(1);
    three.Of(0).SetAll({0, 1, 2});
    const std::vector<edit::SkinWeightRow> mixed =
        edit::SkinWeightRows(document.models[0], three, written, TablesOf(document.models[0]));
    REQUIRE(mixed.size() == 3u);
    const auto row = [&](u32 node) {
        return *std::find_if(mixed.begin(), mixed.end(),
                             [&](const edit::SkinWeightRow& r) { return r.node == node; });
    };
    CHECK(row(0).mixed);
    CHECK(row(0).points == 3u);
    CHECK(row(2).mixed);
    CHECK(row(2).points == 1u);
    CHECK(row(2).low == Catch::Approx(0.0f).margin(1e-4f));
    CHECK(row(2).high == Catch::Approx(0.8f).margin(1e-4f));
    // The rows are heaviest first.
    CHECK(mixed[0].value >= mixed[1].value);
    CHECK(mixed[1].value >= mixed[2].value);
}

TEST_CASE("a row shows the file's value where it differs", "[skin_view]") {
    // Five influences: Reforged writes four, so the fifth is folded and the
    // row's document value is not the file's (§5.3, §12.3).
    wem::Document document = Import(MakeMdx({Quad(0)}, /*bones=*/5));
    wem::Mesh& mesh = document.models[0].meshes[0];
    for (u32 v = 0; v < 4; ++v)
        SetVertex(mesh, v, {{0, 0.4f}, {1, 0.3f}, {2, 0.15f}, {3, 0.1f}, {4, 0.05f}});
    const edit::WrittenSkins written =
        edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Reforged);
    edit::SkinSelection all;
    all.Resize(1);
    all.Of(0).SetAll({0, 1, 2, 3});
    const std::vector<edit::SkinWeightRow> rows =
        edit::SkinWeightRows(document.models[0], all, written, TablesOf(document.models[0]));
    // The lightest bone is the one the file drops.
    const auto fifth = std::find_if(rows.begin(), rows.end(),
                                    [](const edit::SkinWeightRow& r) { return r.node == 4u; });
    REQUIRE(fifth != rows.end());
    CHECK(fifth->value == Catch::Approx(0.05f).margin(1e-4f));
    CHECK(fifth->written == Catch::Approx(0.0f).margin(1e-4f));
    CHECK(fifth->differs);
    // The fold does not throw the weight away: it goes to the bones the file
    // keeps, over the skeleton, so the heaviest one comes out HEAVIER than the
    // document says (reference_influence_fold).
    const auto first = std::find_if(rows.begin(), rows.end(),
                                    [](const edit::SkinWeightRow& r) { return r.node == 0u; });
    REQUIRE(first != rows.end());
    CHECK(first->written > first->value);
    // And the file still sums to one over the four it keeps.
    f32 total = 0.0f;
    for (const edit::SkinWeightRow& row : rows)
        total += row.written;
    CHECK(total == Catch::Approx(1.0f).margin(2.0f / 255.0f));
}

// ---- The per-mesh reuse ----------------------------------------------------------

TEST_CASE("a refresh re-exports the mesh that moved and no other", "[skin_view]") {
    // `SkinFrameState::Refresh` runs on every generation change, and a live
    // weight gesture bumps that every frame — so an unchanged mesh must not be
    // re-exported, and a changed one must not be served from the cache. A
    // stale answer would pass every other case in this file, which is why the
    // claim is held against a FRESH full read rather than against itself.
    wem::Document document = Import(MakeMdx({Quad(0.0f, 0), Quad(10.0f, 1)}, 2));
    wem::Model& model = document.models.front();

    edit::WrittenSkins skins;
    edit::RefreshWrittenSkins(skins, document, 0, wem::ProfileId::Wc3Classic, std::nullopt, {});
    REQUIRE(skins.meshes.size() == 2u);
    REQUIRE(skins.prints.size() == 2u);
    const u64 printBefore0 = skins.prints[0];
    const u64 printBefore1 = skins.prints[1];

    // Nothing moved: both fingerprints stand, and both readings still equal a
    // fresh one.
    edit::RefreshWrittenSkins(skins, document, 0, wem::ProfileId::Wc3Classic, std::nullopt, {});
    CHECK(skins.prints[0] == printBefore0);
    CHECK(skins.prints[1] == printBefore1);

    // One mesh moves.
    SetVertex(model.meshes[1], 0, {{0, 0.5f}, {1, 0.5f}});
    edit::RefreshWrittenSkins(skins, document, 0, wem::ProfileId::Wc3Classic, std::nullopt, {});
    CHECK(skins.prints[0] == printBefore0);
    CHECK(skins.prints[1] != printBefore1);

    // A geometry edit of mesh 0 moves its topology counter and no weight: its
    // faces decide which geoset a vertex lands in, so it is read again
    // (EDIT_MODE_MODELLING_DESIGN.md §7.2), and mesh 1 is not.
    const u64 printAfter1 = skins.prints[1];
    const u32 counters[] = {1, 0};
    edit::RefreshWrittenSkins(skins, document, 0, wem::ProfileId::Wc3Classic, std::nullopt, counters);
    CHECK(skins.prints[0] != printBefore0);
    CHECK(skins.prints[1] == printAfter1);

    const edit::WrittenSkins fresh =
        edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Classic);
    REQUIRE(fresh.meshes.size() == skins.meshes.size());
    for (u32 mesh = 0; mesh < 2; ++mesh) {
        REQUIRE(fresh.meshes[mesh].geosets.size() == skins.meshes[mesh].geosets.size());
        for (u32 g = 0; g < fresh.meshes[mesh].geosets.size(); ++g) {
            const wem::WrittenGeosetSkin& a = fresh.meshes[mesh].geosets[g];
            const wem::WrittenGeosetSkin& b = skins.meshes[mesh].geosets[g];
            REQUIRE(a.influences.size() == b.influences.size());
            for (u32 v = 0; v < a.influences.size(); ++v) {
                REQUIRE(a.influences[v].size() == b.influences[v].size());
                for (u32 k = 0; k < a.influences[v].size(); ++k) {
                    CHECK(a.influences[v][k].node == b.influences[v][k].node);
                    CHECK(a.influences[v][k].weight ==
                          Catch::Approx(b.influences[v][k].weight));
                }
            }
        }
    }

    // A classic PIN is not a weight, and `writtenSkin` reads it: it has to move
    // the fingerprint too, or a pin would never show.
    const std::span<u16> pins = model.meshes[0].attributes.getOrCreate<u16>(
        wem::geom::names::kClassicBones, wem::geom::Domain::Vertex, wem::geom::AttrType::U16);
    REQUIRE(pins.size() == 4u);
    pins[0] = 1;
    edit::RefreshWrittenSkins(skins, document, 0, wem::ProfileId::Wc3Classic, std::nullopt, {});
    CHECK(skins.prints[0] != printBefore0);

    // And the other profile is a different FILE, so nothing is reused across it.
    edit::WrittenSkins other = skins;
    edit::RefreshWrittenSkins(other, document, 0, wem::ProfileId::Wc3Reforged,
                              wem::ProfileId::Wc3Reforged, {});
    CHECK_FALSE(other.classic);
    CHECK(skins.classic);
}

// ---- Found by the review of 2026-09-22 ----------------------------------------

TEST_CASE("a vertex the file binds by its fallback is still unskinned", "[skin_view]") {
    // Both encodings name a bone for every vertex of a skinned geoset, so a
    // vertex that binds nothing is written to the first bound vertex's bone --
    // and the file then "holds" it, which read as skinned.
    wem::Document document = Import(MakeMdx({Quad(0)}, /*bones=*/2));
    wem::Mesh& mesh = document.models[0].meshes[0];
    SetVertex(mesh, 0, {});
    const std::vector<skinning::PointTable> tables = TablesOf(document.models[0]);
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged}) {
        CAPTURE(static_cast<u32>(profile));
        const edit::WrittenSkins written = edit::ReadWrittenSkins(document, 0, profile);
        const edit::SkinProblems problems =
            edit::FindSkinProblems(document.models[0], profile, written, tables);
        CHECK((problems.meshes[0][0] & edit::kSkinProblemUnskinned) != 0);
        CHECK((problems.meshes[0][1] & edit::kSkinProblemUnskinned) == 0);
    }
}

TEST_CASE("a node change moves the written fingerprint", "[skin_view]") {
    // `writtenSkin` reads the skeleton -- the fold walks the parents, and the
    // kind decides what the file writes -- so a Nodes edit, or its undo, has to
    // move the fingerprint even though no weight changed.
    wem::Document document = Import(MakeMdx({Quad(0.0f, 0), Quad(10.0f, 1)}, 2));
    edit::WrittenSkins skins;
    edit::RefreshWrittenSkins(skins, document, 0, wem::ProfileId::Wc3Reforged, std::nullopt, {});
    const u64 before = skins.prints[0];
    wem::Node& bone = document.models[0].nodes.nodes[1];
    bone.kind = wem::NodeKind::Helper;
    bone.resetPayloadForKind();
    edit::RefreshWrittenSkins(skins, document, 0, wem::ProfileId::Wc3Reforged, std::nullopt, {});
    CHECK(skins.prints[0] != before);
}

// ---- The Problems section's Fix (EDIT_MODE_SKIN_UX_PLAN.md U3) --------------------

namespace {

/// The first case's eight corners, one fault each: 0 unskinned, 1 sums to 0.8,
/// 2 has six influences, 3 names a helper, 4 and 5 are one point that
/// disagrees, 6 and 7 are clean.
wem::Document EveryKind() {
    mdx::Geoset wide;
    wide.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0},
                            Vector3f{3, 0, 0}, Vector3f{4, 0, 0}, Vector3f{4, 0, 0},
                            Vector3f{3, 1, 0}, Vector3f{4, 1, 0}};
    wide.vertexNormals.assign(8, Vector3f{0, 0, 1});
    wide.textureCoordinateSets.push_back(std::vector<Vector2f>(8, Vector2f{0, 0}));
    wide.faces = {0, 1, 2, 3, 4, 6, 5, 7, 6};
    wide.materialId = 0;
    wide.matrixIndices = {0};
    wide.matrixGroups = {1};
    wide.vertexGroups.assign(8, 0);
    wem::Document document = Import(MakeMdx({wide}, /*bones=*/6, /*helpers=*/1));
    wem::Mesh& mesh = document.models[0].meshes[0];
    SetVertex(mesh, 0, {});
    SetVertex(mesh, 1, {{0, 0.8f}});
    SetVertex(mesh, 2, {{0, 0.3f}, {1, 0.2f}, {2, 0.2f}, {3, 0.1f}, {4, 0.1f}, {5, 0.1f}});
    SetVertex(mesh, 3, {{6, 1.0f}});
    SetVertex(mesh, 4, {{0, 1.0f}});
    SetVertex(mesh, 5, {{1, 1.0f}});
    SetVertex(mesh, 6, {{0, 1.0f}});
    SetVertex(mesh, 7, {{0, 1.0f}});
    return document;
}

edit::SkinProblems ProblemsOf(const wem::Document& document) {
    const std::vector<skinning::PointTable> tables = TablesOf(document.models[0]);
    const edit::WrittenSkins written = edit::ReadWrittenSkins(document, 0, wem::ProfileId::Wc3Reforged);
    return edit::FindSkinProblems(document.models[0], wem::ProfileId::Wc3Reforged, written, tables);
}

} // namespace

TEST_CASE("U3 a Fix clears its own kind over its own points and no other kind", "[skin_view]") {
    // Reforged writes four influences, which is what Over the limit is
    // measured against and so what its Fix limits to.
    constexpr u32 kReforgedLimit = 4;
    u32 fixable = 0;
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k) {
        const u8 kind = edit::SkinProblemBit(k);
        CAPTURE(k);
        const std::optional<edit::SkinOpRequest> fix = edit::SkinFixOf(kind, kReforgedLimit);
        if (!fix)
            continue;
        ++fixable;
        wem::Document document = EveryKind();
        wem::Model& model = document.models[0];
        const edit::SkinProblems before = ProblemsOf(document);
        REQUIRE(before.points[k] != 0u);

        // Exactly the flagged points, as the overlay's Fix selects them.
        edit::SkinSelection picks;
        picks.Resize(static_cast<u32>(model.meshes.size()));
        picks.Of(0).SetAll(before.VerticesOf(0, kind));
        const std::vector<skinning::PointTable> tables = TablesOf(model);
        const edit::SkinRun run = edit::RunSkin(model, picks, tables, *fix);
        CHECK_FALSE(run.edit.empty());

        const edit::SkinProblems after = ProblemsOf(document);
        CHECK(after.points[k] == 0u);
        for (u32 other = 0; other < edit::kSkinProblemKinds; ++other) {
            // What the file writes is the one kind a weight fix may move too:
            // six influences written as four is both kinds at once.
            if (other == k || edit::SkinProblemBit(other) == edit::kSkinProblemWrittenDiffers)
                continue;
            CAPTURE(other);
            CHECK(after.points[other] == before.points[other]);
        }
    }
    // Normalize, Limit and Unify; the rest are not a weight command's to fix.
    CHECK(fixable == 3u);
    CHECK_FALSE(edit::SkinFixOf(edit::kSkinProblemUnskinned, kReforgedLimit).has_value());
    CHECK_FALSE(edit::SkinFixOf(edit::kSkinProblemNonBone, kReforgedLimit).has_value());
    CHECK(edit::SkinFixOf(edit::kSkinProblemOverLimit, kReforgedLimit)->width == kReforgedLimit);
}
