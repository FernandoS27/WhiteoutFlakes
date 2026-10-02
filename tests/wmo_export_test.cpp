// A WMO through every export an `.m2` takes (WMO_PLAN.md W11): its WEM
// document, the doodads the placement draws as models of their own, and the
// MDX, M3 and glTF files written from it. The Stormwind mage tower, read from
// the install by FileDataID: doodads named by id, MNLD lights, LOD files.

#include <catch2/catch_test_macros.hpp>

#include "export/export_common.h"
#include "export/gltf_export.h"
#include "export/m3_export.h"
#include "export/mdx_export.h"
#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "io/wow/wmo_model_adapter.h"

#include <whiteout/models/gltf/parser.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/models/wow/wmo/wmo.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <variant>

using namespace whiteout;
using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = whiteout::models::wem;
namespace wmo = whiteout::models::wow::wmo;

namespace {

constexpr u32 kMageTower = 2391709;

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() /
               ("wdx_wmo_export_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

/// The WMO as the viewer loads it, its set-0 doodads placed as the loader
/// places them: one adapter per model.
struct Loaded {
    std::shared_ptr<io::WmoModelAdapter> wmo;
    u32 placements = 0;
    u32 models = 0;
};

Loaded LoadTower(io::FileContentProvider& provider) {
    Loaded out;
    io::ContentProviderCascFs fs(&provider);
    const std::vector<u8> bytes = fs.readFile(kMageTower);
    out.wmo = io::WmoModelAdapter::Load(ContentRef::FromFileId(kMageTower), bytes, &provider);
    if (!out.wmo)
        return out;
    const wmo::Model& model = out.wmo->SourceModel();
    std::vector<std::shared_ptr<io::M2ModelAdapter>> placed(model.root.doodadDefs.size());
    std::map<u32, std::shared_ptr<io::M2ModelAdapter>> byFile;
    for (const wmo::PlacedDoodad& d : wmo::placedDoodads(model, {})) {
        const u32 id = wmo::doodadModel(model.root, model.root.doodadDefs[d.index]).fileId;
        if (id == 0)
            continue;
        auto& m2 = byFile[id];
        if (!m2) {
            const std::vector<u8> m2Bytes = fs.readFile(id);
            m2 = io::M2ModelAdapter::Load(ContentRef::FromFileId(id), m2Bytes, &provider);
        }
        if (m2) {
            placed[d.index] = m2;
            ++out.placements;
        }
    }
    for (const auto& [id, m2] : byFile)
        out.models += m2 ? 1u : 0u;
    out.wmo->SetPlacedDoodads({}, std::move(placed));
    return out;
}

} // namespace

TEST_CASE("a WMO converts to WEM with its doodads as models of their own", "[wow][wmo][export][install]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    const Loaded tower = LoadTower(provider);
    REQUIRE(tower.wmo);
    REQUIRE(tower.placements > 0);

    REQUIRE(io::CanExportModelToWem(*tower.wmo));
    io::WemExportResult exported = io::ExportModelToWem(*tower.wmo, &provider, {});
    INFO(exported.error);
    REQUIRE(exported.ok());
    CHECK(exported.formatId == "wmo");
    const wem::Document& document = *exported.document;
    CHECK(document.defaultProfile == wem::ProfileId::Wow);
    REQUIRE(document.models.size() == 1 + tower.models);
    CHECK_FALSE(document.models[0].meshes.empty());

    // Every placement points at a model, and those models are the doodads'.
    u32 resolved = 0, lights = 0;
    std::set<u32> pointedAt;
    for (const wem::Node& node : document.models[0].nodes.nodes) {
        lights += node.kind == wem::NodeKind::Light ? 1u : 0u;
        if (const auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload)) {
            if (attachment->model != wem::kInvalidIndex) {
                ++resolved;
                pointedAt.insert(attachment->model);
            }
        }
    }
    CHECK(resolved == tower.placements);
    CHECK(pointedAt.size() == tower.models);
    CHECK(lights > 0);
    u32 sections = 0;
    for (const wem::Mesh& mesh : document.models[0].meshes)
        sections += static_cast<u32>(mesh.sections.size());
    WARN("mage tower: " << document.models[0].meshes.size() << " meshes, " << sections << " sections, "
                        << lights << " lights, " << tower.placements << " doodads of " << tower.models
                        << " models, " << document.textures.size() << " textures, "
                        << exported.diagnostics.size() << " diagnostics");

    const wem::Diagnostics report = wem::Validate(document, wem::ValidateLevel::Profile);
    INFO(io::DescribeWemDiagnostics(report, 20));
    CHECK_FALSE(report.hasErrors());

    // Written and read back whole.
    TempDir temp;
    const fs::path path = temp.path / "magetower.wem";
    std::string error;
    REQUIRE(io::WriteWemDocument(document, path, nullptr, &error));
    const auto parsed = io::ParseWemFile(path);
    REQUIRE(parsed);
    CHECK(parsed->document.models.size() == document.models.size());
    CHECK(parsed->document.models[0].meshes.size() == document.models[0].meshes.size());
    CHECK(parsed->document.textures.size() == document.textures.size());

    // And opened again as Warcraft III draws it.
    const io::WemSourceResult reopened = io::BuildWemSource(*parsed, wem::ProfileId::Wc3Reforged);
    INFO(reopened.error);
    REQUIRE(reopened.source);
    CHECK_FALSE(reopened.source->GetMeshes().empty());
}

TEST_CASE("a WMO writes as MDX, Classic MDX, M3 and glTF", "[wow][wmo][export][install]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    const Loaded tower = LoadTower(provider);
    REQUIRE(tower.wmo);
    TempDir temp;

    SECTION("mdx, reforged") {
        MdxExportRequest request;
        request.subject = {tower.wmo.get(), &provider, temp.path / "tower.mdx", "tower"};
        const MdxExportReport report = ExportModelAsMdx(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(report.textures.exported > 0);
        CHECK(report.textures.failed == 0);
        whiteout::mdx::Parser parser(whiteout::mdx::Parser::UpgradeMode::PreserveOriginal);
        const whiteout::mdx::Model back = parser.parse((temp.path / "tower.mdx").string());
        CHECK_FALSE(back.geosets.empty());
        // The doodads stay where they stand, as attachment points, and their
        // models go in beside the tower's own geosets.
        CHECK(back.attachments.size() >= tower.placements);
        const io::WemExportResult document = io::ExportModelToWem(*tower.wmo, &provider, {});
        REQUIRE(document.ok());
        usize own = 0;
        for (const wem::Mesh& mesh : document.document->models[0].meshes)
            own += std::max<usize>(1, mesh.sections.size());
        CHECK(back.geosets.size() > own);
        // Every light is down to under half at the end of its reach.
        REQUIRE_FALSE(back.lights.empty());
        for (const whiteout::mdx::Light& light : back.lights) {
            const f32 d = light.attenuationEnd;
            if (d > 0.0f)
                CHECK(std::exp(-light.damping * d * d) /
                          (1.0f + light.linearFalloff * d + light.quadraticFalloff * d * d) <
                      0.5f);
        }
    }
    SECTION("mdx, classic") {
        MdxExportRequest request;
        request.subject = {tower.wmo.get(), &provider, temp.path / "tower.mdx", "tower"};
        request.options.profile = wem::ProfileId::Wc3Classic;
        request.options.textures = false;
        const MdxExportReport report = ExportModelAsMdx(request);
        INFO(report.error);
        REQUIRE(report.ok);
        whiteout::mdx::Parser parser(whiteout::mdx::Parser::UpgradeMode::PreserveOriginal);
        const whiteout::mdx::Model back = parser.parse((temp.path / "tower.mdx").string());
        CHECK(back.version == 800);
        CHECK_FALSE(back.geosets.empty());
    }
    SECTION("m3") {
        M3ExportRequest request;
        request.subject = {tower.wmo.get(), &provider, temp.path / "tower.m3", "tower"};
        request.options.textures = false;
        const M3ExportReport report = ExportModelAsM3(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(fs::file_size(temp.path / "tower.m3") > 0);
    }
    SECTION("glb, a copy of each doodad per placement") {
        GltfExportRequest request;
        request.subject = {tower.wmo.get(), &provider, temp.path / "tower.glb", "tower"};
        request.options.textures = false;
        const GltfExportReport report = ExportModelAsGltf(request);
        INFO(report.error);
        REQUIRE(report.ok);
        std::ifstream file(temp.path / "tower.glb", std::ios::binary);
        const std::vector<u8> glb((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const auto parsed = whiteout::models::gltf::Parser::FromBytes(glb);
        REQUIRE(parsed.ok());
        // Each placed doodad rides its own skin.
        CHECK(parsed.asset->skins.size() >= tower.placements);
    }
}
