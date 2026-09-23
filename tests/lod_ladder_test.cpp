// G29, the ladder and the simplifier (EDIT_MODE_MODELLING_DESIGN.md §8.3,
// EDIT_MODE_MODELLING_PLAN.md MX2).
//
// The ladder half runs the real export, `io::ConvertWemToMdx`, on a hand-built
// model and reads the `.mdx` it would write: the order, all or nothing, what
// each generated geoset copies, and every way to get none. The simplifier half
// runs `MakeLodSimplifier` on the HD footman's meshes and holds each output to
// the design's five claims, and the client's rule is read back from a written
// file: as many geosets at each of LOD 1-3 as at LOD 0.

#include "export/lod_simplify.h"
#include "io/wem/wem_export.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/checks.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/skinning/points.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <numeric>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace mdx = ::whiteout::mdx;

namespace {

constexpr u32 kEveryLevel = 0xFFFFFFFFu;

/// An @p n by @p n grid of quads at height @p z, two triangles each.
mdx::Geoset Grid(u32 n, f32 z, u32 material, u32 lod, const std::string& name) {
    mdx::Geoset g;
    for (u32 y = 0; y <= n; ++y)
        for (u32 x = 0; x <= n; ++x) {
            g.vertexPositions.push_back(Vector3f{static_cast<f32>(x), static_cast<f32>(y), z});
            g.vertexNormals.push_back(Vector3f{0, 0, 1});
        }
    std::vector<Vector2f> uvs;
    for (const Vector3f& p : g.vertexPositions)
        uvs.push_back(Vector2f{p.x / static_cast<f32>(n), p.y / static_cast<f32>(n)});
    g.textureCoordinateSets.push_back(uvs);
    const u32 row = n + 1;
    for (u32 y = 0; y < n; ++y)
        for (u32 x = 0; x < n; ++x) {
            const u32 a = y * row + x;
            for (const u32 v : {a, a + 1, a + row + 1, a, a + row + 1, a + row})
                g.faces.push_back(static_cast<u16>(v));
        }
    g.materialId = material;
    g.lod = lod;
    g.lodName = name;
    g.matrixIndices = {0};
    g.matrixGroups = {1};
    g.vertexGroups.assign(g.vertexPositions.size(), 0);
    return g;
}

/// Grid A (LOD 0, a geoset animation keyed on alpha, gated by the bone), an
/// every-level grid, grid B (LOD 0, another material and selection group), and
/// a two-triangle card (LOD 0, too small to reduce).
mdx::Model LadderModel() {
    mdx::Model model;
    model.version = 1000;
    model.modelName = "ladder";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    for (u32 m = 0; m < 2; ++m) {
        mdx::Material material;
        mdx::Layer layer;
        layer.filterMode = mdx::Layer::FilterMode::None;
        mdx::Layer::SubTexture sub;
        sub.textureId = 0;
        layer.subTextures.push_back(sub);
        material.layers.push_back(layer);
        model.materials.push_back(material);
    }
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.geosetId = 0;
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);

    model.geosets.push_back(Grid(10, 0.0f, 0, 0, "Body"));
    model.geosets.push_back(Grid(6, 2.0f, 0, kEveryLevel, "Shadow"));
    mdx::Geoset b = Grid(8, 4.0f, 1, 0, "Cloak:Back");
    b.selectionGroup = 3;
    b.selectionFlags = 4;
    model.geosets.push_back(b);
    model.geosets.push_back(Grid(1, 6.0f, 1, 0, "Card")); // two triangles

    mdx::GeosetAnimation fade;
    fade.geosetId = 0;
    fade.flags = mdx::GeosetAnimation::Flag::Color;
    fade.alphaTracks.isUsed = true;
    fade.alphaTracks.interpolationType = mdx::InterpolationType::Linear;
    fade.alphaTracks.timestamps = {0, 500, 1000};
    fade.alphaTracks.keys_data = {1.0f, 0.25f, 1.0f};
    fade.alphaTracks.keyCount = 3;
    model.geosetAnimations.push_back(fade);
    return model;
}

wem::Document Import(const mdx::Model& source) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(source);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

io::MdxExportResult Export(const wem::Document& document, bool generate,
                           io::LodSimplifier simplify,
                           wem::ProfileId profile = wem::ProfileId::Wc3Reforged) {
    io::MdxExportOptions options;
    options.profile = profile;
    options.rescale = false;
    wem::LodExport lods;
    lods.generate = generate;
    lods.ratios = {0.8f, 0.5f, 0.25f};
    options.lodExport = lods;
    options.simplifyLod = std::move(simplify);
    io::MdxExportResult result = io::ConvertWemToMdx(document, options);
    INFO(result.error);
    REQUIRE(result.ok());
    return result;
}

u32 Triangles(const mdx::Geoset& g) {
    return static_cast<u32>(g.faces.size() / 3);
}

const mdx::GeosetAnimation* AnimationOf(const mdx::Model& model, u32 geoset) {
    for (const mdx::GeosetAnimation& a : model.geosetAnimations)
        if (a.geosetId == geoset)
            return &a;
    return nullptr;
}

} // namespace

TEST_CASE("The ladder follows every LOD 0 geoset level by level", "[lod]") {
    if (!LodSimplifierAvailable()) {
        WARN("built without meshoptimizer");
        return;
    }
    const wem::Document document = Import(LadderModel());
    const io::MdxExportResult result = Export(document, true, MakeLodSimplifier());
    INFO(result.lods.line);
    const mdx::Model& written = *result.model;
    CHECK(result.lods.perLevel == 3);
    // LOD 0 and the every-level geoset keep their numbering; then all of
    // LOD 1, all of LOD 2, all of LOD 3, each in LOD 0's order.
    REQUIRE(written.geosets.size() == 4 + 3 * 3);
    const u32 lod0[3] = {0, 2, 3};
    for (u32 g = 0; g < 4; ++g)
        CHECK(written.geosets[g].lod == (g == 1 ? kEveryLevel : 0u));
    for (u32 level = 1; level <= 3; ++level) {
        for (u32 i = 0; i < 3; ++i) {
            const u32 at = 4 + (level - 1) * 3 + i;
            const mdx::Geoset& made = written.geosets[at];
            const mdx::Geoset& base = written.geosets[lod0[i]];
            INFO("level " << level << " geoset " << at);
            CHECK(made.lod == level);
            CHECK(made.materialId == base.materialId);
            CHECK(made.selectionGroup == base.selectionGroup);
            CHECK(made.selectionFlags == base.selectionFlags);
            std::string name;
            for (const char c : base.lodName)
                if (c != ':')
                    name += c;
            CHECK(made.lodName == name + "_LOD" + std::to_string(level));
            CHECK(made.lodName.size() <= 80);
            CHECK(Triangles(made) <= Triangles(base));
            CHECK(Triangles(made) > 0);
        }
    }
    // The card is too small to reduce: copied unchanged, once per level.
    for (u32 level = 1; level <= 3; ++level)
        CHECK(Triangles(written.geosets[4 + (level - 1) * 3 + 2]) == Triangles(written.geosets[3]));
    // The grids were reduced towards their targets.
    CHECK(Triangles(written.geosets[4 + 2 * 3]) < Triangles(written.geosets[0]));
    // An every-level geoset is neither reduced nor copied.
    const auto everyLevel = std::count_if(written.geosets.begin(), written.geosets.end(),
                                          [](const mdx::Geoset& g) { return g.lod == kEveryLevel; });
    CHECK(everyLevel == 1);

    // Grid A's geoset animation is cloned onto each of its levels, keys and all,
    // and no bone gates a generated geoset.
    const mdx::GeosetAnimation* base = AnimationOf(written, 0);
    REQUIRE(base != nullptr);
    for (u32 level = 1; level <= 3; ++level) {
        const mdx::GeosetAnimation* made = AnimationOf(written, 4 + (level - 1) * 3);
        REQUIRE(made != nullptr);
        CHECK(made->alphaTracks.timestamps == base->alphaTracks.timestamps);
        CHECK(made->alphaTracks.keys_data == base->alphaTracks.keys_data);
    }
    CHECK(AnimationOf(written, 4 + 1) == nullptr); // grid B had none
    for (const mdx::Bone& bone : written.bones)
        CHECK((bone.geosetId == mdx::Bone::MULTIPLE_GEOSETS || bone.geosetId < 4));

    // The document itself is untouched: the ladder is the export's.
    CHECK(document.models[0].meshes.size() == 4);
}

TEST_CASE("Off or classic or without a simplifier the export writes LOD 0 alone", "[lod]") {
    const wem::Document document = Import(LadderModel());
    const io::MdxExportResult off = Export(document, false, MakeLodSimplifier());
    CHECK(off.model->geosets.size() == 4);
    CHECK(off.lods.perLevel == 0);
    CHECK(off.lods.line.empty());

    const io::MdxExportResult classic =
        Export(document, true, MakeLodSimplifier(), wem::ProfileId::Wc3Classic);
    CHECK(classic.model->geosets.size() == 4);
    CHECK(classic.lods.line.find("classic") != std::string::npos);

    const io::MdxExportResult none = Export(document, true, {});
    CHECK(none.model->geosets.size() == 4);
    CHECK(none.lods.line.find("no simplifier") != std::string::npos);

    // A model that had a ladder and exports without one says so.
    wem::Document had = document;
    had.models[0].lodExport.sourceHadLevels = true;
    io::MdxExportOptions options;
    options.profile = wem::ProfileId::Wc3Reforged;
    options.simplifyLod = MakeLodSimplifier();
    const io::MdxExportResult lost = io::ConvertWemToMdx(had, options);
    REQUIRE(lost.ok());
    CHECK(lost.model->geosets.size() == 4);
    CHECK(lost.lods.line.find("generating them is off") != std::string::npos);
}

TEST_CASE("A simplifier that fails on one mesh leaves no ladder at all", "[lod]") {
    const wem::Document document = Import(LadderModel());
    const io::LodSimplifier failsOnCloak = [](const wem::Mesh& lod0, u32 target, bool,
                                              wem::Mesh& out, io::LodReport& report) {
        if (lod0.name.find("Cloak") != std::string::npos) {
            report.stoppedBecause = "refused";
            return false;
        }
        out = lod0;
        report.triangles = target;
        return true;
    };
    const io::MdxExportResult result = Export(document, true, failsOnCloak);
    CHECK(result.model->geosets.size() == 4);
    CHECK(result.lods.perLevel == 0);
    CHECK(result.lods.line.find("Cloak") != std::string::npos);
    CHECK(result.lods.line.find("refused") != std::string::npos);
}

TEST_CASE("A generated name drops colons and stays within 80 characters", "[lod]") {
    wem::Document document = Import(LadderModel());
    wem::Mesh& body = document.models[0].meshes[0];
    body.name = std::string(50, 'a') + ":" + std::string(40, 'b');
    body.sections[0].name = body.name;
    wem::LodExport lods;
    lods.generate = true;
    const io::LodSimplifier copy = [](const wem::Mesh& lod0, u32, bool, wem::Mesh& out,
                                      io::LodReport&) {
        out = lod0;
        return true;
    };
    const io::MdxLodResult result = io::GenerateLodLadder(document, lods, copy, 1000);
    REQUIRE(result.perLevel == 3);
    const auto& meshes = document.models[0].meshes;
    REQUIRE(meshes.size() == 4 + 9);
    for (u32 level = 1; level <= 3; ++level) {
        // The mesh's name and its section's, which is what `toMdx` writes.
        const wem::Mesh& made = meshes[4 + (level - 1) * 3];
        REQUIRE_FALSE(made.sections.empty());
        for (const std::string& name : {made.name, made.sections[0].name}) {
            CHECK(name.size() <= 80);
            CHECK(name.find(':') == std::string::npos);
            CHECK(name.ends_with("_LOD" + std::to_string(level)));
        }
        CHECK(made.name.size() == 80);
    }
}

namespace {

std::vector<u8> ReadFile(const char* path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

constexpr const char* kFootman =
    "C:/Projects/WhiteoutLib/Corpus/MDL/war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";

/// What identifies a render vertex across the simplifier: its position, normal
/// and `uv0`, bit for bit (the output copies them).
using VertexKey = std::array<u32, 8>;

VertexKey KeyOf(const Vector3f& p, const Vector3f& n, const Vector2f& uv) {
    const f32 values[8] = {p.x, p.y, p.z, n.x, n.y, n.z, uv.x, uv.y};
    VertexKey key{};
    std::memcpy(key.data(), values, sizeof(values));
    return key;
}

struct View {
    geom::RenderMesh render;
    std::vector<Vector3f> positions;
    std::vector<Vector3f> normals;
    std::vector<Vector2f> uv0;
};

View ViewOf(const wem::Mesh& mesh) {
    View v;
    v.render = geom::BuildRenderMesh(mesh, wem::MdxGeosetRenderDesc(mesh, wem::ProfileId::Wc3Reforged));
    v.positions = v.render.vertices.getPositions();
    v.normals = v.render.vertices.getNormals();
    v.uv0 = v.render.vertices.getUVs(0);
    return v;
}

u32 Find(std::vector<u32>& parent, u32 x) {
    while (parent[x] != x)
        x = parent[x] = parent[parent[x]];
    return x;
}

} // namespace

TEST_CASE("The simplifier keeps islands and skin and locks and a clean surface", "[lod][corpus]") {
    if (!LodSimplifierAvailable()) {
        WARN("built without meshoptimizer");
        return;
    }
    const std::vector<u8> bytes = ReadFile(kFootman);
    if (bytes.empty()) {
        WARN("no footman at " << kFootman);
        return;
    }
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    const wem::Model& model = imported->models[0];
    const io::LodSimplifier simplify = MakeLodSimplifier();
    u32 checked = 0;
    u32 targets = 0;
    u32 made = 0;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& lod0 = model.meshes[m];
        if (lod0.lodLevel != 0)
            continue;
        INFO("mesh " << m << " " << lod0.name);
        // The source as the simplifier sees it: the same prepare, run again
        // (it is deterministic), and its render view.
        wem::Mesh prepared = lod0;
        geom::PrepareForModelling(prepared);
        const View source = ViewOf(prepared);
        const u32 sourceTriangles = static_cast<u32>(source.render.indices.size() / 3);
        const u32 target = sourceTriangles / 2;

        wem::Mesh out;
        io::LodReport report;
        REQUIRE(simplify(lod0, target, false, out, report));
        // Each target is met, or stopped with its reason shown.
        CHECK((report.triangles <= target || !report.stoppedBecause.empty()));
        // And on the footman every one is met: a simplifier that locks too
        // much, or lets the error rather than the count decide, stops short.
        INFO(sourceTriangles << " -> " << report.triangles << " (target " << target << ", error "
                             << report.error << ") " << report.stoppedBecause);
        CHECK(report.triangles <= target);
        targets += target;
        made += report.triangles;

        // Structural- and Manifold-clean.
        wem::Diagnostics checks;
        geom::CheckStructural(out, m, checks);
        geom::CheckManifold(out, m, checks);
        CHECK_FALSE(checks.hasErrors());

        // Each source render vertex's UV island, and the islands each key
        // names: both sides of a mirrored seam share a position, a normal and
        // a `uv0`, and differ only in the tangent the output recomputes.
        std::vector<u32> island(source.render.vertexCount());
        std::iota(island.begin(), island.end(), 0u);
        for (usize t = 0; t + 2 < source.render.indices.size(); t += 3) {
            const u32 a = Find(island, source.render.indices[t]);
            island[Find(island, source.render.indices[t + 1])] = a;
            island[Find(island, source.render.indices[t + 2])] = a;
        }
        std::map<VertexKey, u32> sourceOf;
        std::map<VertexKey, std::vector<u32>> sourcesOf;
        std::map<VertexKey, std::vector<u32>> islandsOf;
        for (u32 v = 0; v < source.render.vertexCount(); ++v) {
            const VertexKey key = KeyOf(source.positions[v], source.normals[v], source.uv0[v]);
            sourceOf.emplace(key, v);
            sourcesOf[key].push_back(v);
            std::vector<u32>& in = islandsOf[key];
            const u32 root = Find(island, v);
            if (std::find(in.begin(), in.end(), root) == in.end())
                in.push_back(root);
        }

        const View made = ViewOf(out);
        // The output keeps a subset of the source's drawn vertices, one WEM
        // vertex each: written, it splits no further than the source did.
        INFO("vertices: source " << source.render.vertexCount() << " drawn, output " << out.vertexCount()
                                 << " WEM, " << made.render.vertexCount() << " drawn");
        CHECK(made.render.vertexCount() <= source.render.vertexCount());
        CHECK(made.render.vertexCount() == out.vertexCount());
        u32 unmatched = 0;
        for (u32 v = 0; v < made.render.vertexCount(); ++v) {
            const auto it = sourceOf.find(KeyOf(made.positions[v], made.normals[v], made.uv0[v]));
            if (it == sourceOf.end()) {
                ++unmatched;
                continue;
            }
            // Every output vertex binds what its source bound, bit for bit.
            // (Any source vertex under the key: they are one point, and a
            // point whose members bind differently is locked whole.)
            const std::span<const geom::Influence> got =
                out.skin.forVertex(made.render.vertexToWemVertex[v]);
            bool bound = false;
            for (const u32 s : sourcesOf[it->first]) {
                if (bound)
                    break;
                const std::span<const geom::Influence> want =
                    prepared.skin.forVertex(source.render.vertexToWemVertex[s]);
                bool same = got.size() == want.size();
                for (usize k = 0; same && k < got.size(); ++k)
                    same = got[k].bone == want[k].bone &&
                           std::memcmp(&got[k].weight, &want[k].weight, sizeof(f32)) == 0;
                bound = same;
            }
            CHECK(bound);
        }
        // Every corner value is copied: every output vertex is one of the
        // source's.
        CHECK(unmatched == 0);
        // No output triangle takes corners from two of the source's islands:
        // one island holds all three.
        u32 crossing = 0;
        for (usize t = 0; t + 2 < made.render.indices.size(); t += 3) {
            std::vector<u32> common;
            for (u32 c = 0; c < 3; ++c) {
                const u32 v = made.render.indices[t + c];
                const auto it = islandsOf.find(KeyOf(made.positions[v], made.normals[v], made.uv0[v]));
                const std::vector<u32> in = it == islandsOf.end() ? std::vector<u32>{} : it->second;
                if (c == 0) {
                    common = in;
                    continue;
                }
                std::vector<u32> kept;
                for (const u32 i : common)
                    if (std::find(in.begin(), in.end(), i) != in.end())
                        kept.push_back(i);
                common = std::move(kept);
            }
            crossing += common.empty() ? 1u : 0u;
        }
        CHECK(crossing == 0);
        // Every locked vertex survives: each point whose members bind
        // differently is still there.
        const wem::skinning::PointTable points = wem::skinning::BuildPointTable(prepared);
        const auto prepPositions = prepared.attributes.get<const Vector3f>(geom::names::kPosition,
                                                                           geom::Domain::Vertex);
        std::vector<std::array<u32, 3>> outPositions;
        for (const Vector3f& p : made.positions) {
            std::array<u32, 3> bits;
            std::memcpy(bits.data(), &p, sizeof(bits));
            outPositions.push_back(bits);
        }
        std::sort(outPositions.begin(), outPositions.end());
        for (const u32 p : wem::skinning::DisagreeingPoints(prepared, points)) {
            const Vector3f& at = prepPositions[points.members[points.memberOffsets[p]]];
            std::array<u32, 3> bits;
            std::memcpy(bits.data(), &at, sizeof(bits));
            CHECK(std::binary_search(outPositions.begin(), outPositions.end(), bits));
        }
        ++checked;
    }
    CHECK(checked > 0);
    CHECK(made <= targets);
}

TEST_CASE("A written HD footman holds as many geosets at each level", "[lod][corpus]") {
    if (!LodSimplifierAvailable()) {
        WARN("built without meshoptimizer");
        return;
    }
    const std::vector<u8> bytes = ReadFile(kFootman);
    if (bytes.empty()) {
        WARN("no footman at " << kFootman);
        return;
    }
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    // The import records the file's ladder and leaves generation off.
    CHECK(imported->models[0].lodExport.sourceHadLevels);
    CHECK_FALSE(imported->models[0].lodExport.generate);
    wem::Document document = std::move(*imported.value);
    document.models[0].lodExport.generate = true;

    io::MdxExportOptions options;
    options.profile = wem::ProfileId::Wc3Reforged;
    options.simplifyLod = MakeLodSimplifier();
    const io::MdxExportResult result = io::ConvertWemToMdx(document, options);
    INFO(result.error << " / " << result.lods.line);
    REQUIRE(result.ok());
    REQUIRE(result.lods.perLevel > 0);

    // Through the writer and back: the client counts the file's geosets.
    mdx::Writer writer;
    const std::vector<u8> file = writer.write(*result.model);
    mdx::Parser parser;
    const mdx::Model read = parser.parse(std::span<const u8>(file));
    std::array<u32, 4> perLevel{};
    for (const mdx::Geoset& g : read.geosets)
        if (g.lod < 4)
            ++perLevel[g.lod];
    CHECK(perLevel[0] == result.lods.perLevel);
    CHECK(perLevel[1] == perLevel[0]);
    CHECK(perLevel[2] == perLevel[0]);
    CHECK(perLevel[3] == perLevel[0]);
}
