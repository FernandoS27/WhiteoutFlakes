// ============================================================================
// Overwatch heroes and Diablo IV actors written as Warcraft III's and StarCraft
// II's own models (mdx_export.h, m3_export.h), read back from the disk.
//
// Every texture the file names is beside it, no larger than asked, in the
// container the game reads; the clips that were kept are there, and the hero's
// cloth moves in them. The colours themselves are pbr_encode_test's.
//
// `[install]`: reads the games' own storages (detected, or Overwatch's named by
// WHITEOUT_CASC_OW). Without one a case skips, and skipped is not passed.
// WDX_PBR_OUT names a folder to keep what was written.
// ============================================================================

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif

#include <catch2/catch_test_macros.hpp>

#include "export/m3_export.h"
#include "export/mdx_export.h"
#include "export/texture_io.h"
#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"
#include "whiteout/flakes/content_ref.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_player.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_paths.h"
#endif

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/mdx/parser.h>
#if WDX_ENABLE_D4
#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/material.h>
#endif
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace ::whiteout;
using namespace ::whiteout::flakes;
namespace fs = std::filesystem;
namespace rm = ::whiteout::flakes::renderer::model;
namespace wem = ::whiteout::models::wem;

namespace {

/// Where the exports go: a folder of the caller's to look at, or one removed.
struct Folder {
    fs::path path;
    bool keep = false;
    explicit Folder(const std::string& name) {
        const char* named = std::getenv("WDX_PBR_OUT");
        keep = named && *named;
        path = keep ? fs::path(named) / name
                    : fs::temp_directory_path() /
                          ("wdx_pbr_" + name + "_" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~Folder() {
        std::error_code ignored;
        if (!keep)
            fs::remove_all(path, ignored);
    }
};

std::vector<u8> Bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

/// The first two clips and no more, so a hero of 200 takes seconds.
/// WDX_PBR_CLIPS: every one whose name starts so, or all of them for `*`.
std::vector<ClipPick> FirstTwo(const rm::IModelSource& source) {
    std::vector<ClipPick> out;
    if (const char* wanted = std::getenv("WDX_PBR_CLIPS")) {
        const auto heads = io::LiveClipHeads(source);
        for (u32 i = 0; i < heads.size(); ++i)
            if (std::string_view(wanted) != "*" && !heads[i].name.starts_with(wanted))
                out.push_back({i, false, {}});
        return out;
    }
    for (u32 i = 2; i < source.GetSequences().size(); ++i)
        out.push_back({i, false, {}});
    return out;
}

/// The files @p names say, beside the model in @p folder: there, decodable, in
/// a container of @p extensions and no longer on a side than @p longest.
void CheckTextures(const std::vector<std::string>& names, const fs::path& folder,
                   const std::vector<std::string>& extensions, u32 longest, const char* what) {
    std::vector<std::string> once = names;
    std::sort(once.begin(), once.end());
    once.erase(std::unique(once.begin(), once.end()), once.end());
    usize bytes = 0;
    for (std::string name : once) {
        INFO(what << ": " << name);
        std::replace(name.begin(), name.end(), '\\', '/');
        const fs::path file = folder / fs::path(name);
        REQUIRE(fs::exists(file));
        std::string extension = file.extension().string();
        CHECK(std::find(extensions.begin(), extensions.end(), extension) != extensions.end());
        const std::vector<u8> data = Bytes(file);
        bytes += data.size();
        const TextureDecode decoded = DecodeTexture(data, extension);
        INFO(decoded.problem);
        REQUIRE(decoded.texture);
        CHECK(std::max(decoded.texture->width(), decoded.texture->height()) <= longest);
        if (std::getenv("WDX_PBR_OUT"))
            std::printf("    %-72s %4u x %u\n", name.c_str(), decoded.texture->width(), decoded.texture->height());
    }
    std::printf("[pbr-export] %s: %zu textures, %.1f MB\n", what, once.size(), static_cast<double>(bytes) / 1e6);
}

struct Clock {
    std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
    double Seconds() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    }
};

void Tell(const ConversionReport& report) {
    if (!std::getenv("WDX_PBR_OUT"))
        return;
    for (const wem::Diagnostic& d : report.diagnostics.all())
        std::printf("    - %s\n", d.message.c_str());
}

void ExportMdx(rm::IModelSource& source, io::IContentProvider& provider, const std::string& name,
               wem::ProfileId profile) {
    const bool classic = profile == wem::ProfileId::Wc3Classic;
    const std::string what = name + (classic ? " classic" : " reforged");
    Folder folder(name + (classic ? "_classic" : "_reforged"));
    const std::vector<ClipPick> clips = FirstTwo(source);
    MdxExportRequest request;
    request.subject = {&source, &provider, folder.path / (name + ".mdx"), name};
    request.options.profile = profile;
    request.options.maxTextureSize = 1024;
    if (const char* percent = std::getenv("WDX_PBR_REDUCE"))
        request.options.reduceKeysPercent = static_cast<f32>(std::atof(percent));
    request.options.clips = clips;
    const Clock clock;
    const MdxExportReport report = ExportModelAsMdx(request);
    INFO(what << ": " << report.error);
    REQUIRE(report.ok);
    std::printf("[pbr-export] %s: %.1f s, %d written, %d failed\n", what.c_str(), clock.Seconds(),
                report.textures.exported, report.textures.failed);
    Tell(report);
    CHECK(report.textures.failed == 0);
    ::whiteout::mdx::Parser parser(::whiteout::mdx::Parser::UpgradeMode::PreserveOriginal);
    const ::whiteout::mdx::Model back = parser.parse(request.subject.outPath.string());
    CHECK(back.version == (classic ? 800u : 1800u));
    CHECK(back.sequences.size() == source.GetSequences().size() - clips.size());
    CHECK(back.geosets.size() > 0);
    // What plays on its own, and the points every unit has.
    CHECK(back.sequences.front().name == "Stand");
    for (const char* point : {"Origin Ref", "Overhead Ref", "Chest Ref"}) {
        INFO(point);
        CHECK(std::any_of(back.attachments.begin(), back.attachments.end(),
                          [&](const auto& a) { return a.node.name == point; }));
    }
    if (std::getenv("WDX_PBR_OUT")) {
        for (const auto& sequence : back.sequences)
            std::printf("    clip %s\n", sequence.name.c_str());
        for (const auto& a : back.attachments) {
            const Vector3f p = a.node.objectId < back.pivotPoints.size() ? back.pivotPoints[a.node.objectId] : Vector3f{};
            std::printf("    point %-28s %7.1f %7.1f %7.1f\n", a.node.name.c_str(), p.x, p.y, p.z);
        }
    }
    std::vector<std::string> names;
    // The game's own go by name: its reflections, and black for no light.
    for (const auto& texture : back.textures)
        if (!texture.fileName.empty() && !texture.fileName.starts_with("ReplaceableTextures") &&
            !texture.fileName.starts_with("Textures"))
            names.push_back(texture.fileName);
    CHECK(names.size() > 0);
    CheckTextures(names, folder.path,
                  classic ? std::vector<std::string>{".blp", ".tga"} : std::vector<std::string>{".dds"}, 1024,
                  what.c_str());
}

void ExportM3(rm::IModelSource& source, io::IContentProvider& provider, const std::string& name) {
    const std::string what = name + " sc2";
    Folder folder(name + "_sc2");
    const std::vector<ClipPick> clips = FirstTwo(source);
    M3ExportRequest request;
    request.subject = {&source, &provider, folder.path / (name + ".m3"), name};
    request.options.maxTextureSize = 1024;
    if (const char* percent = std::getenv("WDX_PBR_REDUCE"))
        request.options.reduceKeysPercent = static_cast<f32>(std::atof(percent));
    request.options.clips = clips;
    const Clock clock;
    const M3ExportReport report = ExportModelAsM3(request);
    INFO(what << ": " << report.error);
    REQUIRE(report.ok);
    std::printf("[pbr-export] %s: %.1f s, %d written, %d failed\n", what.c_str(), clock.Seconds(),
                report.textures.exported, report.textures.failed);
    Tell(report);
    for (const std::string& check : report.checks)
        std::printf("    ! %s\n", check.c_str());
    CHECK(report.textures.failed == 0);
    const ::whiteout::m3::Model back = ::whiteout::m3::Parser().parse(Bytes(request.subject.outPath));
    CHECK(back.sequences.size() == source.GetSequences().size() - clips.size());
    REQUIRE(back.standardMaterials.size() > 0);
    CHECK(std::string(back.sequences.front().name.c_str()).starts_with("Stand"));
    for (const char* point : {"Ref_Origin", "Ref_Overhead", "Ref_Chest", "Ref_Target", "Ref_Center"}) {
        INFO(point);
        CHECK(std::any_of(back.attachmentPoints.begin(), back.attachmentPoints.end(),
                          [&](const auto& a) { return std::string(a.name.c_str()) == point; }));
    }
    CHECK(back.attachmentVolumes.size() == 1);
    std::vector<std::string> names;
    usize cubes = 0;
    for (const auto& material : back.standardMaterials)
        for (const auto* layer : {&material.diffuseLayer, &material.specularLayer, &material.normalLayer,
                                  &material.emissiveLayer1, &material.ambientOcclusionLayer,
                                  &material.environmentLayer, &material.environmentMaskLayer,
                                  &material.alphaLayer1})
            // The file's strings end in the zero they are stored with.
            if (const std::string path = *layer ? (*layer)->texturePath.c_str() : ""; !path.empty()) {
                names.push_back(path);
                cubes += layer == &material.environmentLayer;
            }
    CHECK(cubes > 0); // the game's own reflections
    // Masked in linear light, which the specular's map is not.
    for (const auto& material : back.standardMaterials)
        if (material.environmentLayer) {
            REQUIRE(material.environmentMaskLayer);
            CHECK(std::string(material.environmentMaskLayer->texturePath.c_str()) !=
                  std::string(material.specularLayer->texturePath.c_str()));
            CHECK(material.hdrEnvironmentConstant > 0.0f);
            CHECK(material.hdrEnvironmentConstant <= 1.0f);
        }
    CheckTextures(names, folder.path, {".dds"}, 1024, what.c_str());
}

} // namespace

#if WDX_ENABLE_OVERWATCH
namespace {

struct OwInstall {
    io::FileContentProvider reader;
    io::OwAssetCache cache{&reader};
    OwInstall() {
        const char* named = std::getenv("WHITEOUT_CASC_OW");
        const std::string root = named && *named ? named : reader.GamePath(ProductId::Overwatch);
        if (root.empty())
            SKIP("no Overwatch install found");
        reader.SetGame(ProductId::Overwatch);
        reader.SetInstallPath(root);
    }
    std::shared_ptr<io::OwModelAdapter> Open(::whiteout::models::ow::Guid guid) {
        const std::string path = io::OwAssetPath(guid);
        const auto bytes = reader.ReadFile(path);
        REQUIRE(bytes);
        auto adapter = io::OwModelAdapter::Load(ContentRef::FromPath(path), *bytes, cache);
        REQUIRE(adapter);
        return adapter;
    }
};
constexpr ::whiteout::models::ow::Guid kReinhardt = 0x02E0000000000007ull;

} // namespace

/// What the table of io/ow/ow_names_points is filled from: every hardpoint of
/// every hero, where it stands in the rest clip in the hero's own heights, and
/// the bone it is on. WDX_OW_POINTS names the file.
TEST_CASE("Where Overwatch's hardpoints stand", "[.ow-points]") {
    const char* named = std::getenv("WDX_OW_POINTS");
    if (!named || !*named)
        SKIP("WDX_OW_POINTS names no file");
    OwInstall install;
    const auto* catalog = install.cache.Catalog();
    REQUIRE(catalog);
    std::ofstream out(named);
    for (u32 index = 1; index < 0x600; ++index) {
        const ::whiteout::models::ow::Guid guid = 0x02E0000000000000ull | index;
        const std::string* name = catalog->HeroName(guid);
        if (!name)
            continue;
        const auto bytes = install.reader.ReadFile(io::OwAssetPath(guid));
        const auto adapter = bytes ? io::OwModelAdapter::Load(ContentRef::FromPath(io::OwAssetPath(guid)), *bytes, install.cache) : nullptr;
        if (!adapter || !adapter->Animation() || adapter->Pieces().empty())
            continue;
        ClipRef clip;
        clip.sequence = adapter->RestSequence();
        PoseRequest pose;
        pose.clips = {&clip, 1};
        const auto frame = adapter->Evaluate(pose);
        const auto& model = adapter->Pieces()[0].model;
        const ModelBounds box = adapter->GetBounds();
        out << "hero " << std::hex << index << std::dec << " " << box.max.z - box.min.z << " " << *name << "\n";
        for (const auto& point : model.hardpoints) {
            ::whiteout::models::ow::BoneTransform local;
            local.rotation = point.rotation;
            local.translation = point.position;
            Matrix44f at = io::OwLocalMatrix(local);
            u32 bone = 0;
            if (point.bone) {
                const usize node = static_cast<usize>(adapter->FirstNode(0)) + *point.bone;
                bone = model.skeleton.bones[*point.bone].id.value_or(0);
                if (node < frame.boneWorldMatrices.size())
                    at = at * frame.boneWorldMatrices[node];
            }
            out << "point " << std::hex << static_cast<u32>(point.id) << " " << bone << std::dec << " " << at.data[3][0]
                << " " << at.data[3][1] << " " << at.data[3][2] << "\n";
        }
    }
}

/// Which heroes' surfaces go over to another colour as they turn away
/// (OwSurfaceDesc::rim), into the file WDX_OW_RIMS names.
TEST_CASE("Overwatch's rims", "[.ow-rims]") {
    const char* named = std::getenv("WDX_OW_RIMS");
    if (!named || !*named)
        SKIP("WDX_OW_RIMS names no file");
    OwInstall install;
    const auto* catalog = install.cache.Catalog();
    REQUIRE(catalog);
    std::ofstream out(named);
    for (u32 index = 1; index < 0x600; ++index) {
        const ::whiteout::models::ow::Guid guid = 0x02E0000000000000ull | index;
        const std::string* name = catalog->HeroName(guid);
        if (!name)
            continue;
        const auto bytes = install.reader.ReadFile(io::OwAssetPath(guid));
        const auto adapter = bytes ? io::OwModelAdapter::Load(ContentRef::FromPath(io::OwAssetPath(guid)), *bytes, install.cache) : nullptr;
        if (!adapter)
            continue;
        u32 standard = 0;
        std::string rims;
        for (const auto& piece : adapter->Pieces())
            for (const auto& surface : piece.surfaces) {
                standard += surface.desc.kind == io::OwSurfaceDesc::Kind::Standard ? 1u : 0u;
                for (const auto& rim : surface.desc.rim)
                    if (rim.exponent > 0.0f)
                        rims += " (" + std::to_string(rim.color.x) + " " + std::to_string(rim.color.y) + " " +
                                std::to_string(rim.color.z) + " ^" + std::to_string(rim.exponent) + ")";
            }
        out << std::hex << index << std::dec << " " << *name << ": " << standard << " standard," << rims << std::endl;
    }
}

TEST_CASE("An Overwatch hero is written for Reforged", "[ow][install][reforged]") {
    OwInstall install;
    ExportMdx(*install.Open(kReinhardt), install.reader, "reinhardt", wem::ProfileId::Wc3Reforged);
}
TEST_CASE("An Overwatch hero is written for Classic", "[ow][install][classic]") {
    OwInstall install;
    ExportMdx(*install.Open(kReinhardt), install.reader, "reinhardt", wem::ProfileId::Wc3Classic);
}
TEST_CASE("An Overwatch hero is written for StarCraft II", "[ow][install][sc2]") {
    OwInstall install;
    ExportM3(*install.Open(kReinhardt), install.reader, "reinhardt");
}
#endif

#if WDX_ENABLE_D4
namespace {

struct D4Install {
    io::FileContentProvider reader;
    std::unique_ptr<io::D4AssetCache> cache;
    D4Install() {
        const std::string root = reader.GamePath(ProductId::D4);
        if (root.empty())
            SKIP("no Diablo IV install found");
        reader.SetGame(ProductId::D4);
        reader.SetInstallPath(root);
        cache = std::make_unique<io::D4AssetCache>(&reader);
    }
    /// The actor @p name, dressed by @p words when it is a player.
    std::shared_ptr<io::D4ModelAdapter> Open(const std::string& name, const char* words = nullptr) {
        const ContentRef path = ContentRef::FromPath("base:meta\\Actor\\" + name + ".acr");
        if (!words) {
            auto adapter = io::D4ModelAdapter::Load(path, *cache);
            REQUIRE(adapter);
            return adapter;
        }
        const auto* game = cache->Game();
        REQUIRE(game);
        const auto* entry = game->find(sno::SnoGroup::Actor, name);
        REQUIRE(entry);
        const auto actor = game->actor(entry->snoId);
        REQUIRE(actor);
        std::vector<std::string> issues;
        const io::D4PlayerDesc outfit = io::D4PlayerDesc::Parse(*game, *actor, words, &issues);
        CHECK(issues.empty());
        auto adapter = io::D4ModelAdapter::Load(path, *cache, &outfit);
        REQUIRE(adapter);
        return adapter;
    }
};

} // namespace

/// What the tables of io/d4/d4_names.h are filled from: every name the actors
/// of the game play a clip under, and every hardpoint they have, with how many
/// do. WDX_D4_NAMES names the file; every WDX_D4_STEP-th actor is read.
TEST_CASE("Diablo IV clip and hardpoint names", "[.d4-names]") {
    const char* named = std::getenv("WDX_D4_NAMES");
    if (!named || !*named)
        SKIP("WDX_D4_NAMES names no file");
    const char* every = std::getenv("WDX_D4_STEP");
    const usize step = every ? std::max(1, std::atoi(every)) : 20;
    D4Install install;
    const auto* game = install.cache->Game();
    REQUIRE(game);
    std::map<std::string, u32> clips;
    std::map<u32, u32> points;
    u32 read = 0;
    const auto entries = game->toc().entriesForGroup(sno::SnoGroup::Actor);
    for (usize i = 0; i < entries.size(); i += step) {
        const auto adapter = io::D4ModelAdapter::LoadActor(install.cache->SharedGame(), entries[i].snoId, *install.cache, {});
        if (!adapter || !adapter->Animation() || adapter->GetSequences().size() < 2)
            continue;
        ++read;
        for (const auto& sequence : adapter->GetSequences())
            ++clips[sequence.name.substr(0, sequence.name.find(" ("))];
        for (const auto& point : adapter->Appearance().skeleton.hardpoints)
            ++points[point.hash];
    }
    std::ofstream out(named);
    out << "actors " << read << "\n";
    for (const auto& [name, count] : clips)
        out << "clip " << count << " " << name << "\n";
    for (const auto& [hash, count] : points)
        out << "point " << count << " " << std::hex << hash << std::dec << "\n";
}

/// What of the actors' surfaces a map at rest does not say: a character's
/// fresnel, and the maps that scroll. WDX_D4_MOTION names the file; every
/// WDX_D4_STEP-th actor is read.
TEST_CASE("Diablo IV fresnels and scrolls", "[.d4-motion]") {
    const char* named = std::getenv("WDX_D4_MOTION");
    if (!named || !*named)
        SKIP("WDX_D4_MOTION names no file");
    const char* every = std::getenv("WDX_D4_STEP");
    const usize step = every ? std::max(1, std::atoi(every)) : 20;
    D4Install install;
    const auto* game = install.cache->Game();
    REQUIRE(game);
    std::ofstream out(named);
    u32 read = 0;
    const auto entries = game->toc().entriesForGroup(sno::SnoGroup::Actor);
    for (usize i = 0; i < entries.size(); i += step) {
        const auto adapter = io::D4ModelAdapter::LoadActor(install.cache->SharedGame(), entries[i].snoId, *install.cache, {});
        if (!adapter || !adapter->Animation())
            continue;
        ++read;
        std::map<const io::D4ModelAdapter::MaterialEntry*, bool> once;
        for (usize g = 0; g < adapter->GetMeshes().size(); ++g) {
            const auto* entry = adapter->MaterialOf(g);
            if (!entry || !entry->material || !once.emplace(entry, true).second)
                continue;
            const auto& block = entry->block;
            out << "material " << static_cast<int>(block.family) << " " << entry->shader << " " << entries[i].name << " "
                << entry->name << "\n";
            if (block.family == renderer::profiles::diablo4::D4Family::Actor && block.data.v[1].w * block.data.v[1].z != 0.0f)
                out << "fresnel " << entry->name << " power " << block.data.v[1].x << " slope " << block.data.v[1].y
                    << " strength " << block.data.v[1].z << " toggle " << block.data.v[1].w << "\n";
            for (const auto& texture : entry->material->textures)
                for (const auto& layer : texture.animation)
                    if (layer.kind != sno::d4::TexAnimKind::Scale)
                        out << "moves " << entry->name << " slot " << texture.slot << " kind " << static_cast<int>(layer.kind)
                            << " flags " << layer.animFlags << " u " << layer.uRange.a << ".." << layer.uRange.b << " v "
                            << layer.vRange.a << ".." << layer.vRange.b << "\n";
        }
    }
    out << "actors " << read << "\n";
}

TEST_CASE("A Diablo IV monster is written for Reforged", "[d4][install][reforged]") {
    D4Install install;
    ExportMdx(*install.Open("fallen_shaman"), install.reader, "shaman", wem::ProfileId::Wc3Reforged);
}
TEST_CASE("A Diablo IV monster is written for Classic", "[d4][install][classic]") {
    D4Install install;
    ExportMdx(*install.Open("fallen_shaman"), install.reader, "shaman", wem::ProfileId::Wc3Classic);
}
TEST_CASE("A Diablo IV monster is written for StarCraft II", "[d4][install][sc2]") {
    D4Install install;
    ExportM3(*install.Open("fallen_shaman"), install.reader, "shaman");
}
TEST_CASE("A dressed Diablo IV player is written for Reforged", "[d4][install][reforged]") {
    D4Install install;
    ExportMdx(*install.Open("barbarianM", "tier:0"), install.reader, "barbarian", wem::ProfileId::Wc3Reforged);
}
TEST_CASE("A dressed Diablo IV player is written for StarCraft II", "[d4][install][sc2]") {
    D4Install install;
    ExportM3(*install.Open("barbarianM", "tier:0"), install.reader, "barbarian");
}
#endif
