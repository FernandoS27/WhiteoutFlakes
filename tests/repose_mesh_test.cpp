// ============================================================================
// G-mesh (EDIT_MODE_REPOSING_PLAN.md P0; the DESIGN's §1.6).
//
// The mesh a person judges a repose by is the renderer's, not WEM's: the pose
// feed writes the posed matrices onto the actor's own hierarchy, and the actor
// skins with its own palette. So this poses the DE footman as the viewer opens
// it — `ExportModelToWem` with the viewer's optimize, and again without it —
// solves it against its HD twin, stores the pose, and skins the mesh twice:
// WEM-side over the influences, and renderer-side through `toMdx`, the feed's
// overrides on `MdxHierarchy::Evaluate` and the adapter's skin weights. The
// two must agree on every vertex.
//
// Reads the Warcraft III install through the shared CASC storage, and skips
// without one.
// ============================================================================

#include "io/file_content_provider.h"
#include "io/mdx_animation.h"
#include "io/mdx_model_adapter.h"
#include "io/storage/casc_registry.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"

#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/pose_feed.h"
#include "edit/profile_edits.h"
#include "edit/skin_edits.h"
#include "edit/tpose_edits.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/optimize.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

Vector3f Apply(const Matrix44f& m, const Vector3f& p) {
    return Vector3f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

/// The DE footman and its HD twin out of the install, or nothing without one.
/// An install with a CASC storage but no footman fails rather than passing
/// unmeasured.
struct Install {
    std::vector<u8> de;
    std::vector<u8> hd;
};

std::optional<Install> ReadFootman() {
    io::FileContentProvider p;
    if (p.GamePath(ProductId::Wc3).empty())
        return std::nullopt;
    p.SetGame(ProductId::Wc3);
    if (!p.HasCasc())
        return std::nullopt;
    io::CascOpenKey key;
    key.root = p.InstallPath();
    std::string err;
    const auto casc = io::AcquireSharedCasc(key, err);
    INFO(err);
    REQUIRE(casc != nullptr);
    std::string dePath;
    casc->Storage().enumerate([&](const whiteout::storages::casc::EnumerateEntry& e) {
        const std::string low = Lower(std::string(e.path));
        if (dePath.empty() && low.find("_de.w3mod:units") != std::string::npos && low.size() > 12 &&
            low.compare(low.size() - 12, 12, "\\footman.mdx") == 0)
            dePath = std::string(e.path);
        return true;
    });
    REQUIRE_FALSE(dePath.empty());
    std::string hdPath = dePath;
    hdPath.replace(Lower(hdPath).find("_de.w3mod:"), 10, "_hd.w3mod:");
    const auto de = p.ReadFile(dePath);
    const auto hd = p.ReadFile(hdPath);
    REQUIRE((de && !de->empty() && hd && !hd->empty()));
    return Install{std::vector<u8>(de->begin(), de->end()), std::vector<u8>(hd->begin(), hd->end())};
}

/// The twin as the viewer reads it today: imported raw.
std::optional<wem::RigDirections> TwinOf(const std::vector<u8>& bytes) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    if (!imported.ok() || imported.value->models.empty())
        return std::nullopt;
    wem::EnsureRig(imported.value->models[0]);
    wem::RigDirections directions = wem::DirectionsAtBind(imported.value->models[0]);
    if (directions.limbs.empty())
        return std::nullopt;
    return directions;
}

struct Posed {
    u32 vertices = 0;
    u32 overrides = 0;
    u32 mapped = 0;   ///< Nodes the feed could reach: numbered by the file, not billboarded.
    std::vector<std::string> unfed; ///< Of those, the ones the renderer has no node for.
    f32 worst = 0;    ///< Renderer against WEM, as a share of the model.
    f32 furthest = 0; ///< The largest distance a vertex was posed, in units.
    /// Q7: the geosets the armed mode hides, and every node their vertices are
    /// bound to, by name.
    std::vector<i32> unseen;
    std::vector<std::string> unseenBoundTo;
};

/// @p bytes opened as the viewer opens it, @p optimize or not, solved against
/// @p twin, stored, and posed both ways.
Posed PoseBothWays(const std::vector<u8>& bytes, const wem::RigDirections& twin, bool optimize) {
    Posed out;
    mdx::Parser parser;
    io::MdxModelAdapter adapter(parser.parse(std::span<const u8>(bytes.data(), bytes.size())));
    io::WemExportOptions options;
    options.documentName = "footman";
    if (optimize) {
        options.optimize = wem::OptimizeOptions{};
        options.optimize->keepNodes = wem::TPoseNodes;
    }
    io::WemExportResult exported = io::ExportModelToWem(adapter, nullptr, options);
    REQUIRE(exported.ok());
    const wem::ProfileId profile = exported.document->carries(wem::ProfileId::Wc3Reforged)
                                       ? wem::ProfileId::Wc3Reforged
                                       : exported.document->defaultProfile;
    edit::EditSession session(std::move(*exported.document), profile);
    wem::Document& doc = session.Document();
    const u32 m = session.ModelIndex();
    wem::Model& model = doc.models[m];

    wem::TPoseInputs inputs;
    inputs.donor = &twin;
    const wem::TPoseResult solved = wem::SolveTPose(doc, m, wem::TPoseRules{}, inputs);
    REQUIRE_FALSE(solved.joints.empty());
    edit::StoreTPose(model, solved);
    const edit::NodePose pose =
        edit::PoseNodes(doc, m, edit::PoseTime{}, edit::TestPoseDeltas(model, model.tPose));

    // The actor, as the viewer builds it from the document.
    const wem::ProfileId drawn = session.DrawnProfile();
    io::WemDocument staged;
    staged.document = doc;
    staged.name = "footman.mdx";
    edit::StageDrawnSet(staged.document, session.Profile());
    io::WemMdxOptions mdxOptions;
    mdxOptions.bakeStages = false;
    const io::WemSourceResult built =
        io::BuildWemSource(staged, drawn, {}, nullptr, nullptr, mdxOptions, /*oneSet=*/false);
    REQUIRE(built.ok());
    auto* rendered = dynamic_cast<io::MdxModelAdapter*>(built.source.get());
    REQUIRE(rendered != nullptr);
    const io::MdxHierarchy& hierarchy = rendered->Hierarchy();
    const wem::MdxExportMap map = wem::MdxExportMapOf(doc, m, drawn);

    // `RendererNodeOf`'s crossing, on the hierarchy it would ask.
    std::vector<i32> targets(model.nodes.size(), -1);
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const u32 id = n < map.nodeObjectId.size() ? map.nodeObjectId[n] : wem::kInvalidIndex;
        targets[n] = id == wem::kInvalidIndex ? -1 : hierarchy.ObjectIdToNodeIndex(static_cast<i32>(id));
        // A node the file numbers no object (a camera, the FaceFX actor) has
        // no renderer node for the feed to reach.
        if (id != wem::kInvalidIndex && !edit::Billboarded(model.nodes, n)) {
            ++out.mapped;
            if (targets[n] < 0)
                out.unfed.push_back(model.nodes.nodes[n].name + " (" + wem::ToString(model.nodes.nodes[n].kind) + ")");
        }
    }
    const std::vector<NodeOverride> overrides = edit::MdxPoseOverrides(doc, m, pose, targets);
    out.overrides = static_cast<u32>(overrides.size());

    const mdx::Model& file = rendered->SourceModel();
    std::vector<Matrix44f> bones, all;
    io::MdxBillboardCamera camera;
    camera.eye = Vector3f{300, -200, 300};
    camera.forward = (Vector3f{0, 0, 50} - camera.eye).normalized();
    hierarchy.Evaluate(0, 0, 0, file.globalSequences, bones, all, &camera, 0, /*bindPose=*/true, overrides);

    // The renderer's skinning: the adapter's weights over the palette.
    const std::vector<renderer::model::SkinWeightData> weights = rendered->GetSkinWeights();
    const auto skinned = [&](usize g, usize v, const Vector3f& rest) {
        const renderer::model::SkinWeightData* sw = nullptr;
        for (const auto& s : weights)
            if (s.geosetId == static_cast<i32>(g))
                sw = &s;
        if (!sw || v >= sw->influences.size())
            return rest;
        Vector3f sum{0, 0, 0};
        f32 total = 0;
        for (int k = 0; k < 4; ++k) {
            const f32 w = sw->influences[v].weight[k];
            if (w <= 0)
                continue;
            const i32 local = sw->influences[v].boneIdx[k];
            Matrix44f mtx = Matrix44f::identity();
            if (local >= 0 && local < static_cast<i32>(sw->subsetNodeIndices.size())) {
                const i32 node = sw->subsetNodeIndices[static_cast<usize>(local)];
                if (node >= 0 && node < static_cast<i32>(all.size()))
                    mtx = all[static_cast<usize>(node)];
            } else {
                for (const auto& rec : sw->groupAverages) {
                    if (rec.pseudoSlot != local || rec.nodeIndices.empty())
                        continue;
                    Matrix44f acc = Matrix44f::zero();
                    for (const i32 ni : rec.nodeIndices)
                        acc += all[static_cast<usize>(ni)];
                    acc *= 1.0f / static_cast<f32>(rec.nodeIndices.size());
                    mtx = acc;
                }
            }
            sum = sum + Apply(mtx, rest) * w;
            total += w;
        }
        return total > 0 ? sum * (1.0f / total) : rest;
    };

    // WEM's, per geoset vertex through the export's own vertex map.
    const Matrix44f space = edit::DocumentToRender(Matrix44f::identity(), 1.0f, doc.space);
    const std::vector<std::vector<u32>> geoVerts = wem::MdxGeosetVertices(doc, m, drawn);
    std::vector<u32> meshOfGeoset(file.geosets.size(), wem::kInvalidIndex);
    for (u32 mesh = 0; mesh < map.geosetsOfMesh.size(); ++mesh)
        for (const u32 g : map.geosetsOfMesh[mesh])
            if (g < meshOfGeoset.size())
                meshOfGeoset[g] = mesh;

    Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    std::vector<std::pair<Vector3f, Vector3f>> pairs; // renderer, WEM
    for (usize g = 0; g < file.geosets.size(); ++g) {
        const u32 mesh = meshOfGeoset[g];
        REQUIRE(mesh != wem::kInvalidIndex);
        REQUIRE(g < geoVerts.size());
        const wem::Mesh& wm = model.meshes[mesh];
        const auto positions =
            wm.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        u32 rigid = wem::kInvalidNode;
        for (const wem::MeshSection& section : wm.sections)
            if (section.rigidNode.has_value())
                rigid = *section.rigidNode;
        const mdx::Geoset& geoset = file.geosets[g];
        for (usize v = 0; v < geoset.vertexPositions.size() && v < geoVerts[g].size(); ++v) {
            const u32 wv = geoVerts[g][v];
            REQUIRE(wv < positions.size());
            const Vector3f p = positions[wv];
            Vector3f sum{0, 0, 0};
            f32 total = 0;
            if (wv < wm.skin.vertexCount())
                for (const wem::geom::Influence& one : wm.skin.forVertex(wv)) {
                    if (one.weight <= 0 || one.bone >= pose.skin.size())
                        continue;
                    sum = sum + Apply(pose.skin[one.bone], p) * one.weight;
                    total += one.weight;
                }
            if (total <= 0 && rigid < pose.skin.size()) {
                sum = Apply(pose.skin[rigid], p);
                total = 1;
            }
            const Vector3f wemPosed = Apply(space, total > 0 ? sum * (1.0f / total) : p);
            const Vector3f rest = geoset.vertexPositions[v];
            const Vector3f rendererPosed = skinned(g, v, rest);
            pairs.emplace_back(rendererPosed, wemPosed);
            out.furthest = std::max(out.furthest, (rendererPosed - rest).length());
            low = Vector3f{std::min(low.x, rest.x), std::min(low.y, rest.y), std::min(low.z, rest.z)};
            high = Vector3f{std::max(high.x, rest.x), std::max(high.y, rest.y), std::max(high.z, rest.z)};
        }
    }
    const Vector3f span = high - low;
    const f32 size = std::max(1.0f, std::max(span.x, std::max(span.y, span.z)));
    for (const auto& [a, b] : pairs)
        out.worst = std::max(out.worst, (a - b).length() / size);
    out.vertices = static_cast<u32>(pairs.size());

    out.unseen = edit::GeosetsUnseenAtStand(doc, m, map.geosetsOfMesh);
    for (const i32 g : out.unseen) {
        const u32 mesh = meshOfGeoset[static_cast<usize>(g)];
        const wem::Mesh& wm = model.meshes[mesh];
        for (u32 v = 0; v < wm.skin.vertexCount(); ++v)
            for (const wem::geom::Influence& one : wm.skin.forVertex(v))
                if (one.weight > 0 && one.bone < model.nodes.size())
                    out.unseenBoundTo.push_back(model.nodes.nodes[one.bone].name);
        for (const wem::MeshSection& section : wm.sections)
            if (section.rigidNode && *section.rigidNode < model.nodes.size())
                out.unseenBoundTo.push_back(model.nodes.nodes[*section.rigidNode].name);
    }
    std::sort(out.unseenBoundTo.begin(), out.unseenBoundTo.end());
    out.unseenBoundTo.erase(std::unique(out.unseenBoundTo.begin(), out.unseenBoundTo.end()),
                            out.unseenBoundTo.end());
    return out;
}

} // namespace

TEST_CASE("the renderer skins the repose the way WEM does", "[repose][mesh][corpus]") {
    const std::optional<Install> install = ReadFootman();
    if (!install)
        SKIP("no Warcraft III install with a CASC storage: G-mesh not measured");
    const std::optional<wem::RigDirections> twin = TwinOf(install->hd);
    REQUIRE(twin.has_value());
    for (const bool optimize : {true, false}) {
        INFO("optimize " << optimize);
        const Posed posed = PoseBothWays(install->de, *twin, optimize);
        std::printf("[g-mesh] optimize %-3s %u vertices, %u of %u nodes fed; furthest vertex posed %.1f units, "
                    "renderer against WEM worst %.3e of the model\n",
                    optimize ? "on" : "off", posed.vertices, posed.overrides, posed.mapped,
                    static_cast<double>(posed.furthest), static_cast<double>(posed.worst));
        // Every node the feed can reach is mapped onto the actor...
        for (const std::string& name : posed.unfed)
            UNSCOPED_INFO("no renderer node for " << name);
        CHECK(posed.overrides == posed.mapped);
        // ...the pose moved the mesh, so the comparison is not of two rests...
        CHECK(posed.furthest > 1.0f);
        // ...and the renderer's mesh is WEM's.
        CHECK(posed.vertices == 7332u);
        CHECK(posed.worst < 1e-4f);

        // Q7: what the armed mode hides is the decay gore and nothing else.
        std::string names;
        for (const std::string& name : posed.unseenBoundTo)
            names += name + " ";
        std::printf("[q7] optimize %-3s hides %zu geoset(s), bound to: %s\n", optimize ? "on" : "off",
                    posed.unseen.size(), names.c_str());
        CHECK(posed.unseen.size() == 1u);
        CHECK(posed.unseenBoundTo == std::vector<std::string>{"classic_gutz_static"});
    }
}
