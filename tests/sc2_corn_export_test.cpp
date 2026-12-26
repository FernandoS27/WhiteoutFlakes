// The StarCraft II crossing's writer against our PopcornFX runtime
// (SC2_CORN_EXPORT_DESIGN.md §13, G1): a hand-made `PAR_` written as a bundle,
// built with CornSyrup and stepped in corn_sim, its particles read back and
// held to the viewer's own kernels.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "corn_sim.h"

#include "export/mdx_export.h"
#include "export/sc2_corn_lanes.h"
#include "export/sc2_corn_sheet.h"
#include "export/sc2_corn_writer.h"
#include "export/sc2_ribbon_writer.h"

#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/mdx_model_adapter.h"
#include "whiteout/flakes/pose_request.h"
#include "renderer/particle/base/emitter_desc.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/particle/sc2/sc2_kernels_move.h"
#include "renderer/ribbon/ribbon_desc.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/sc2/sc2_element_math.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace whiteout::flakes;
using namespace whiteout::flakes::corn_sim;
namespace wem = ::whiteout::models::wem;
namespace psc2 = ::whiteout::flakes::renderer::particle::sc2;
using P = wem::Sc2ParticleProperty;
using PF = ::whiteout::m3::ParticleFlag;
using AF = ::whiteout::m3::ParticleAdditionalFlag;

u32 Sub(P p) {
    return wem::EmitterPropertySub(static_cast<u32>(p));
}

/// A plain world-space point emitter: 20 a second, a second of life, a cone
/// straight up at 2 units a second, no drag, gravity -1.
struct Made {
    renderer::effects::Sc2ParticleEmitterConfig config;
    Sc2CornLanePlan lanes;

    Made() {
        config.additionalFlags = static_cast<u32>(AF::WorldSpace);
        config.drag = 0.0f;
        config.mass = 1.0f;
        config.gravity3 = {0.0f, 0.0f, -1.0f};
        config.maxParticles = 1000;
        Set(P::EmissionRate, {20.0f});
        Set(P::Lifetime, {1.0f});
        Set(P::InitialSpeed, {2.0f});
        Set(P::SizeAnimation, {0.5f, 0.5f, 0.5f});
        Set(P::ColorStart, {1.0f, 0.5f, 0.25f, 1.0f});
        Set(P::ColorMid, {1.0f, 0.5f, 0.25f, 1.0f});
        Set(P::ColorEnd, {1.0f, 0.5f, 0.25f, 0.0f});
    }

    void Set(P p, std::vector<f32> value) {
        Sc2CornRead read;
        read.components = static_cast<u32>(value.size());
        for (std::size_t c = 0; c < value.size(); ++c)
            read.value[c] = value[c];
        lanes.reads[Sub(p)] = read;
    }

    Sc2CornEmitter Emitter() const {
        Sc2CornEmitter e;
        e.desc = renderer::particle::DescFromSc2ParticleConfig(config, {});
        e.lanes = lanes;
        e.sheet.vertexColour = true;
        e.sheet.vertexAlpha = true;
        e.sheet.transparentType = "AlphaBlend";
        return e;
    }
};

std::unique_ptr<Effect> Build(const Sc2CornEmitter& emitter, const std::string& name) {
    const Sc2CornBundleText text = WriteSc2CornBundle(emitter);
    std::vector<BundleFile> files;
    for (const CfxLibraryFile& lib : Sc2CfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    for (const auto& [file, body] : text.files)
        files.emplace_back(name + ".cfxb/" + file, body);
    const Built built = BuildBundle(files, name + ".cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    std::string error;
    auto loaded = Effect::Load(built.pkb, error);
    INFO(error);
    REQUIRE(loaded);
    return loaded;
}

// Graph order: Root, Emitter, Part.
constexpr std::size_t kEmitter = 1;
constexpr std::size_t kPart = 2;

void RequireClean(const Effect& effect) {
    std::string issues;
    for (const std::string& issue : effect.Issues())
        issues += issue + "\n";
    INFO(issues);
    REQUIRE(effect.Issues().empty());
    REQUIRE(effect.LayerCount() == 3);
}

} // namespace

TEST_CASE("SC2 CORN: a rate keeps rate times life alive", "[corn][sc2corn]") {
    const Made made;
    auto effect = Build(made.Emitter(), "rate");
    effect->Run(120, 1.0f / 60.0f);
    RequireClean(*effect);
    CHECK(effect->Alive(kEmitter) == 1);
    const std::size_t alive = effect->Alive(kPart);
    CHECK(alive >= 17);
    CHECK(alive <= 23);
}

TEST_CASE("SC2 CORN: the closed form matches the shader's", "[corn][sc2corn]") {
    Made made;
    made.config.drag = 0.5f;
    made.config.mass = 0.25f;
    auto effect = Build(made.Emitter(), "flight");
    effect->SetEmitterPosition(1.0f, 2.0f, 3.0f);
    effect->Run(40, 1.0f / 60.0f);
    RequireClean(*effect);
    const auto position = effect->Field(kPart, "Position");
    const auto p0 = effect->Field(kPart, "w_qp0");
    const auto v0 = effect->Field(kPart, "w_qv0");
    const auto age = effect->Field(kPart, "w_qage");
    REQUIRE(!position.empty());
    REQUIRE(position.size() == p0.size());
    for (std::size_t i = 0; i < position.size(); ++i) {
        // `CalculateDisplacementAndVelocity` with the floored drag, the shader's
        // negated gravity lane.
        const psc2::DragLanes drag = psc2::ComputeDragLanes(0.5f);
        const auto r = renderer::sc2::vs::CalculateDisplacementAndVelocity(
            age[i][0], {v0[i][0], v0[i][1], v0[i][2]}, 0.25f, 4.0f, drag.drag, drag.invDrag, 1.0f);
        INFO("particle " << i << " age " << age[i][0]);
        CHECK_THAT(position[i][0], Catch::Matchers::WithinAbs(p0[i][0] + r.displacement.x, 1e-4));
        CHECK_THAT(position[i][1], Catch::Matchers::WithinAbs(p0[i][1] + r.displacement.y, 1e-4));
        CHECK_THAT(position[i][2], Catch::Matchers::WithinAbs(p0[i][2] + r.displacement.z, 1e-4));
    }
}

// A team diffuse (RGBA, its alpha the team mask) is SC2's `lerp(team, rgb, a)`:
// the sheet keeps `rgb·a` and the team sheet `1 − a`; with no rgb left the
// sheet is the team's alone, and with no mask there is no team (§7.6).
TEST_CASE("SC2 CORN: a team diffuse splits into a sheet and a team sheet", "[corn][sc2corn]") {
    namespace nat = wem::native;
    namespace tx = whiteout::textures;
    nat::M3Standard m;
    m.blendMode = static_cast<decltype(m.blendMode)>(1);
    nat::M3TextureLayer diffuse;
    diffuse.texturePath = "team.dds";
    diffuse.colorType = static_cast<nat::M3ColorChannelSelect>(1);
    m.diffuseLayer = diffuse;
    const auto byte = [](f32 x) { return static_cast<int>(std::lround(x * 255.0f)); };
    for (const u8 mask : {u8{128}, u8{0}, u8{255}}) {
        tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, 4, 4, 1);
        const std::span<u8> px = image.data();
        for (std::size_t i = 0; i < px.size(); i += 4) {
            px[i] = 200;
            px[i + 1] = 100;
            px[i + 2] = 50;
            px[i + 3] = mask;
        }
        const Sc2CornTextureFetch fetch = [&](const std::string&) { return &image; };
        const f32 a = static_cast<f32>(mask) / 255.0f;
        Sc2CornSheetBake particle = BakeSc2CornSheet(m, {}, fetch);
        Sc2RibbonSheetBake ribbon = BakeSc2RibbonSheet(m, {}, 0, fetch);
        const auto check = [&](const Sc2CornSheet& s, std::optional<tx::Texture>& pixels,
                               std::optional<tx::Texture>& team) {
            INFO("mask " << static_cast<int>(mask));
            REQUIRE(pixels);
            const std::span<u8> sheet = pixels->data();
            if (mask == 255) {
                CHECK(s.team == Sc2CornTeam::None);
                CHECK(!team);
                CHECK(static_cast<int>(sheet[0]) == 200);
            } else if (mask == 0) {
                CHECK(s.team == Sc2CornTeam::Whole);
                CHECK(!team);
                CHECK(static_cast<int>(sheet[0]) == 255);
                CHECK(static_cast<int>(sheet[2]) == 255);
            } else {
                CHECK(s.team == Sc2CornTeam::Added);
                CHECK(s.teamType.empty());
                REQUIRE(team);
                CHECK(std::abs(static_cast<int>(sheet[0]) - byte(200.0f / 255.0f * a)) <= 1);
                CHECK(std::abs(static_cast<int>(sheet[2]) - byte(50.0f / 255.0f * a)) <= 1);
                CHECK(std::abs(static_cast<int>(team->data()[0]) - byte(1.0f - a)) <= 1);
                CHECK(std::abs(static_cast<int>(team->data()[2]) - byte(1.0f - a)) <= 1);
                CHECK(team->data()[3] == sheet[3]);
            }
        };
        check(particle.sheet, particle.pixels, particle.teamPixels);
        check(ribbon.sheet.look, ribbon.pixels, ribbon.teamPixels);
    }
}

// The team sheet's renderer draws after the sheet's in the particle's colour
// times the player's, at its own gain; a sheet of the team alone takes the
// player's colour itself (§7.6).
TEST_CASE("SC2 CORN: a team sheet is drawn in the player's colour", "[corn][sc2corn]") {
    using Catch::Matchers::WithinAbs;
    const Made made;
    const Lanes player{0.0f, 0.25f, 1.0f, 1.0f};
    for (const Sc2CornTeam mode : {Sc2CornTeam::Added, Sc2CornTeam::Whole}) {
        Sc2CornEmitter e = made.Emitter();
        e.sheet.team = mode;
        e.sheet.teamGain = 2.0f;
        e.texturePath = "base.dds";
        e.teamTexturePath = "team.dds";
        auto effect = Build(e, mode == Sc2CornTeam::Added ? "team_added" : "team_whole");
        effect->SetAttribute("Game.TeamColor", player);
        effect->Run(30, 1.0f / 60.0f);
        RequireClean(*effect);
        const auto colour = effect->Field(kPart, "Color");
        REQUIRE(!colour.empty());
        if (mode == Sc2CornTeam::Whole) {
            // (1, 0.5, 0.25) times (0, 0.25, 1).
            CHECK(effect->Renderers(kPart).size() == 1);
            for (const auto& c : colour) {
                CHECK_THAT(c[0], WithinAbs(0.0, 1e-6));
                CHECK_THAT(c[2], WithinAbs(2.0f * c[1], 1e-5));
            }
            continue;
        }
        CHECK(effect->Renderers(kPart).size() == 2);
        const auto team = effect->Field(kPart, "w_color1");
        REQUIRE(team.size() == colour.size());
        for (std::size_t i = 0; i < colour.size(); ++i) {
            for (int k = 0; k < 3; ++k)
                CHECK_THAT(team[i][k], WithinAbs(colour[i][k] * 2.0f * player[k], 1e-5));
            CHECK_THAT(team[i][3], WithinAbs(colour[i][3], 1e-6));
        }
    }
}

namespace {

/// One model out of the StarCraft II storage, exported as a Reforged `.mdx` with
/// PopcornFX particles on. The folder goes with it unless WDX_TEST_SC2_CORN_KEEP
/// is set, which keeps the source beside it to draw against.
struct StorageExport {
    io::FileContentProvider provider;
    std::string path;
    std::vector<u8> bytes;
    std::shared_ptr<io::M3ModelAdapter> model;
    std::filesystem::path dir;
    MdxExportReport report;
    whiteout::mdx::Model out;

    ~StorageExport() {
        if (dir.empty())
            return;
        if (std::getenv("WDX_TEST_SC2_CORN_KEEP") != nullptr) {
            std::ofstream(dir / std::filesystem::path(path).filename(), std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            WARN("kept in " << dir.string() << "; source: " << path);
            return;
        }
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// Empty when it ran; otherwise why the case skips.
std::string ExportFromStorage(const std::string& leaf, StorageExport& e) {
    e.provider.SetGame(ProductId::Sc2);
    const std::string root = e.provider.GamePath(ProductId::Sc2);
    if (root.empty())
        return "no StarCraft II install";
    e.provider.SetInstallPath(root);
    if (!e.provider.HasCasc())
        return "no StarCraft II storage at " + root;
    const auto lower = [](std::string s) {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string want = lower(leaf);
    for (const std::string& file : e.provider.ListFiles("", true)) {
        const std::string l = lower(file);
        if (l.size() >= want.size() + 1 && l.compare(l.size() - want.size(), want.size(), want) == 0 &&
            (l[l.size() - want.size() - 1] == '/' || l[l.size() - want.size() - 1] == '\\')) {
            e.path = file;
            break;
        }
    }
    if (e.path.empty())
        return "no " + leaf + " in the storage";
    std::optional<std::vector<u8>> bytes = e.provider.ReadFile(e.path);
    REQUIRE(bytes);
    e.bytes = std::move(*bytes);
    e.model = io::M3ModelAdapter::Load(ContentRef::FromPath(e.path), e.bytes);
    REQUIRE(e.model);

    e.dir = std::filesystem::temp_directory_path() /
            ("sc2_corn_export_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(e.dir);
    MdxExportRequest request;
    request.subject.source = e.model.get();
    request.subject.provider = &e.provider;
    request.subject.outPath = e.dir / "model.mdx";
    request.subject.modelName = "model";
    request.options.profile = wem::ProfileId::Wc3Reforged;
    request.options.textures = true;
    request.options.particles = MdxParticles::PopcornFx;
    request.options.keepEffectSources = true;
    e.report = ExportModelAsMdx(request);
    INFO(e.report.error);
    REQUIRE(e.report.ok);
    e.out = whiteout::mdx::Parser().parse(io::PathToUtf8(request.subject.outPath));
    return {};
}

} // namespace

// G3 (SC2_CORN_EXPORT_DESIGN.md §13): a real model through a Reforged MDX
// export with PopcornFX particles on, end to end: its particle systems become
// CORN nodes naming effects built beside it, and each effect loads and runs.
// WDX_TEST_SC2_CORN_MODEL picks the model by its file name (SCV.m3 by
// default); WDX_TEST_SC2_CORN_KEEP keeps the folder. Skips without the install.
TEST_CASE("SC2 CORN: a model's particle systems become PopcornFX nodes", "[corn][sc2corn][casc]") {
    namespace mdx = whiteout::mdx;
    const char* chosen = std::getenv("WDX_TEST_SC2_CORN_MODEL");
    StorageExport e;
    if (const std::string skip = ExportFromStorage(chosen != nullptr ? chosen : "SCV.m3", e); !skip.empty())
        SKIP(skip);
    const auto& model = e.model;
    const mdx::Model& out = e.out;
    CHECK(!out.cornEmitters.empty());

    // Each CORN node sits where its `PAR_` does at the first frame, turned from
    // StarCraft II's frame to Warcraft III's and x100. Four of the SCV's hang on
    // stretched jet bones, whose split once put them 50 units off.
    ClipRef clip;
    clip.sequence = 0;
    PoseRequest pose = PoseRequest::OneClip(clip);
    pose.globalTimeMs = 0;
    pose.world = Matrix44f::identity();
    const FrameState native = model->Evaluate(pose);
    const io::MdxModelAdapter adapter(out);
    // An .m3 name is fixed-width: NULs (or blanks) pad it, which the export trims.
    const auto trimmed = [](std::string name) {
        while (!name.empty() && (name.back() == '\0' || std::isspace(static_cast<unsigned char>(name.back()))))
            name.pop_back();
        return name;
    };
    const std::string first = trimmed(model->GetSequences().front().name);
    for (std::size_t s = 0; s < out.sequences.size(); ++s)
        if (trimmed(out.sequences[s].name) == first) {
            clip.sequence = static_cast<i32>(s);
            clip.timeMs = static_cast<i32>(out.sequences[s].intervalStart);
        }
    REQUIRE(clip.timeMs != 0);
    PoseRequest exported = PoseRequest::OneClip(clip);
    exported.globalTimeMs = 0;
    exported.world = Matrix44f::identity();
    const FrameState wc3 = adapter.Evaluate(exported);
    // A refused system leaves no CORN node, and then the two lists do not pair.
    if (wc3.cornStates.size() == native.particleStates.size()) {
        using Catch::Matchers::WithinAbs;
        for (std::size_t k = 0; k < wc3.cornStates.size(); ++k) {
            const Matrix44f& a = native.particleStates[k].transform;
            const Matrix44f& b = wc3.cornStates[k].transform;
            INFO("particle system " << k);
            CHECK_THAT(b.data[3][0], WithinAbs(-100.0f * a.data[3][1], 0.5));
            CHECK_THAT(b.data[3][1], WithinAbs(100.0f * a.data[3][0], 0.5));
            CHECK_THAT(b.data[3][2], WithinAbs(100.0f * a.data[3][2], 0.5));
        }
    }
    // A lane keys every sequence: Reforged reads 1 from a KPPE keyed only in
    // others, so a sequence left to its rest would emit where the model is quiet.
    for (const mdx::CornEmitter& corn : out.cornEmitters) {
        const mdx::Track<f32>& rate = corn.emissionRateTracks;
        if (!rate.isUsed || rate.globalSequenceId != mdx::Track<f32>::kNoGlobalSequence)
            continue;
        for (const mdx::Sequence& sequence : out.sequences) {
            const bool keyed = std::any_of(rate.timestamps.begin(), rate.timestamps.end(), [&](u32 t) {
                return t >= sequence.intervalStart && t <= sequence.intervalEnd;
            });
            INFO(corn.node.name << " in " << sequence.name);
            CHECK(keyed);
        }
    }

    u32 ran = 0;
    for (const mdx::CornEmitter& corn : out.cornEmitters) {
        std::string file = corn.path;
        for (char& c : file)
            if (c == '\\')
                c = '/';
        INFO(corn.node.name << " -> " << file);
        std::string error;
        auto effect = Effect::Load(e.dir / io::FsPathFromUtf8(file), error);
        INFO(error);
        REQUIRE(effect);
        effect->SetAttribute("Game.Scale", {1.0f, 0.0f, 0.0f, 0.0f});
        effect->SetAttribute("Game.EmissionRateMultiplier", {corn.emissionRate, 0.0f, 0.0f, 0.0f});
        effect->Run(90, 1.0f / 60.0f);
        std::string issues;
        for (const std::string& issue : effect->Issues())
            issues += issue + "\n";
        INFO(issues);
        CHECK(effect->Issues().empty());
        ++ran;
    }
    CHECK(ran == out.cornEmitters.size());
}

// An effect model's materials, not its particles: a glow with no diffuse map
// starts from black in StarCraft II, where Reforged's empty slot is white; a
// displacement material warps what is behind it and is left out; and a layer's
// fade rides the geoset's colour. zealotdeath.m3 went out as white sheets and a
// rainbow ring around a dying zealot.
TEST_CASE("SC2 export: an effect model's glows, warps and fades", "[sc2corn][casc]") {
    StorageExport e;
    if (const std::string skip = ExportFromStorage("zealotdeath.m3", e); !skip.empty())
        SKIP(skip);
    for (const auto& texture : e.out.textures) {
        INFO(texture.fileName);
        CHECK(texture.fileName.find("white.dds") == std::string::npos);
    }
    bool fades = false;
    for (const auto& animation : e.out.geosetAnimations)
        fades = fades || animation.colorTracks.isUsed;
    CHECK(fades);
    std::string left;
    for (const auto& d : e.report.diagnostics.all())
        if (d.message.find("displacement") != std::string::npos)
            left = d.message;
    CHECK(!left.empty());
}

// The cinematic and story-mode models: their skin is a `CMP_` stack of whole
// materials, which a Reforged material has no room for, so each is drawn as
// passes of one surface over the other. Every such region once went out in one
// blank white material.
namespace {

/// The file name @p layer wears in @p slot, folder and case dropped.
std::string TextureOf(const whiteout::mdx::Model& out, const whiteout::mdx::Layer& layer,
                      whiteout::mdx::Layer::SlotType slot) {
    for (const auto& sub : layer.subTextures) {
        if (sub.slot != slot || sub.textureId >= out.textures.size())
            continue;
        std::string name = out.textures[sub.textureId].fileName;
        name = name.substr(name.find_last_of("\\/") + 1);
        for (char& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return name;
    }
    return {};
}

/// What holds for every geoset of a story model: a surface to show, a UV set
/// the file has, and no lens flare standing as a card. An additive glow may be
/// painted from a flare's map: the eyes of the Protoss are.
void CheckStorySurfaces(const whiteout::mdx::Model& out) {
    using Slot = whiteout::mdx::Layer::SlotType;
    REQUIRE(!out.geosets.empty());
    for (std::size_t g = 0; g < out.geosets.size(); ++g) {
        const auto& geoset = out.geosets[g];
        REQUIRE(geoset.materialId < out.materials.size());
        for (const auto& layer : out.materials[geoset.materialId].layers) {
            const std::string diffuse = TextureOf(out, layer, Slot::DiffuseMap);
            const std::string glow = TextureOf(out, layer, Slot::EmissiveMap);
            INFO("geoset " << g << " " << geoset.lodName << " material " << geoset.materialId
                           << ": " << diffuse << " + " << glow);
            CHECK_FALSE((diffuse == "white.dds" && glow == "black32.dds"));
            const bool glows = layer.filterMode == whiteout::mdx::Layer::FilterMode::Additive ||
                               layer.filterMode == whiteout::mdx::Layer::FilterMode::AddAlpha;
            CHECK((glows || diffuse.find("lensflare") == std::string::npos));
            CHECK(layer.coordId < geoset.textureCoordinateSets.size());
            // StarCraft II's per-layer alpha factor and flipbook frame are no
            // track of a Reforged layer's: one faded the whole surface, the
            // other named textures by the frame's number.
            CHECK_FALSE(layer.alphaTracks.isUsed);
            CHECK_FALSE(layer.textureIdTracks.isUsed);
            for (const auto& sub : layer.subTextures)
                CHECK_FALSE(sub.tracks.isUsed);
        }
    }
}

} // namespace

TEST_CASE("SC2 export: a story model's composite materials", "[sc2corn][casc]") {
    using Slot = whiteout::mdx::Layer::SlotType;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("smx1_kerriganinfestedt1.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    // A skin and its glow are two passes: the same region, two geosets.
    bool passes = false;
    for (std::size_t a = 0; a < e.out.geosets.size() && !passes; ++a)
        for (std::size_t b = a + 1; b < e.out.geosets.size() && !passes; ++b)
            passes = e.out.geosets[a].vertexPositions.size() ==
                         e.out.geosets[b].vertexPositions.size() &&
                     e.out.geosets[a].faces == e.out.geosets[b].faces &&
                     e.out.geosets[a].materialId != e.out.geosets[b].materialId;
    CHECK(passes);
    std::vector<std::string> skins;
    for (const auto& geoset : e.out.geosets)
        for (const auto& layer : e.out.materials[geoset.materialId].layers)
            skins.push_back(TextureOf(e.out, layer, Slot::DiffuseMap));
    std::sort(skins.begin(), skins.end());
    skins.erase(std::unique(skins.begin(), skins.end()), skins.end());
    CHECK(skins.size() >= 4);
}

// The marine's armour decals lie on its third UV set, where an .mdx holds two;
// Alarak's eyes carry lens flares.
TEST_CASE("SC2 export: a story model's decals and lens flares", "[sc2corn][casc]") {
    for (const char* leaf : {"sm_raynormarine.m3", "smx2_alarak.m3"}) {
        INFO(leaf);
        StorageExport e;
        if (const std::string skip = ExportFromStorage(leaf, e); !skip.empty())
            SKIP(skip);
        CheckStorySurfaces(e.out);
    }
}

// The hologram is drawn by fresnels on its masks, there at the silhouette and
// near nothing facing the camera: a layer of little alpha with a rim that
// raises it.
TEST_CASE("SC2 export: a hologram's opacity goes by the angle", "[sc2corn][casc]") {
    StorageExport e;
    if (const std::string skip = ExportFromStorage("smx2_rohanna_hologram.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    u32 sheer = 0;
    for (const auto& geoset : e.out.geosets)
        for (const auto& layer : e.out.materials[geoset.materialId].layers)
            sheer +=
                layer.alpha > 0.0f && layer.alpha < 0.5f && layer.fresnelOpacity > 0.1f ? 1 : 0;
    CHECK(sheer >= 3);
}

// The Adjutant's eyes blink over a sheet of eight frames, which steps by its
// texture animation, an eighth of the sheet at a time.
TEST_CASE("SC2 export: a story model's flipbook", "[sc2corn][casc]") {
    using Slot = whiteout::mdx::Layer::SlotType;
    using Catch::Matchers::WithinAbs;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("sm_adjutant.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    u32 eyes = 0;
    for (const auto& material : e.out.materials)
        for (const auto& layer : material.layers) {
            if (TextureOf(e.out, layer, Slot::DiffuseMap).find("adjutant_eyes") ==
                std::string::npos)
                continue;
            ++eyes;
            REQUIRE(layer.textureAnimationId < e.out.textureAnimations.size());
            const auto& animation = e.out.textureAnimations[layer.textureAnimationId];
            REQUIRE_FALSE(animation.scalingTracks.keys_data.empty());
            const auto& cell = animation.scalingTracks.keys_data.front();
            CHECK_THAT(cell.x * cell.y, WithinAbs(1.0 / 8.0, 1e-4));
            CHECK(animation.translationTracks.interpolationType ==
                  whiteout::mdx::InterpolationType::None);
            CHECK(animation.translationTracks.keys_data.size() >= 6);
        }
    CHECK(eyes == 1);
}

// Ouros' glow lies on its own UV set over a tile repeated five times, which
// crosses as its colour. The layer is the glow's: neither the tile's repeat nor
// its stillness is left on it.
TEST_CASE("SC2 export: a glow leads the layer its paint gave way to", "[sc2corn][casc]") {
    using Slot = whiteout::mdx::Layer::SlotType;
    using Catch::Matchers::WithinAbs;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("smx2_ouros.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    u32 glows = 0;
    for (const auto& material : e.out.materials)
        for (const auto& layer : material.layers) {
            if (TextureOf(e.out, layer, Slot::DiffuseMap).find("glowmask") == std::string::npos)
                continue;
            ++glows;
            REQUIRE(layer.textureAnimationId < e.out.textureAnimations.size());
            const auto& animation = e.out.textureAnimations[layer.textureAnimationId];
            CHECK_FALSE(animation.translationTracks.keys_data.empty());
            for (const auto& scale : animation.scalingTracks.keys_data)
                CHECK_THAT(scale.x, WithinAbs(1.0, 1e-4));
        }
    CHECK(glows >= 1);
}

// --- ribbons (SC2_RIBBON_CORN_EXPORT_DESIGN.md §13, G1) ------------------------

namespace {

using RR = wem::Sc2RibbonProperty;
using RAF = ::whiteout::m3::RibbonAdditionalFlag;
namespace rib = ::whiteout::flakes::renderer::ribbon;

u32 RSub(RR r) {
    return wem::EmitterPropertySub(static_cast<u32>(r));
}

/// A world-space trail on the first technique: 20 segments over a second's
/// life, launched along +X at rest, a unit wide.
struct MadeRibbon {
    renderer::effects::Sc2RibbonEmitterConfig config;
    Sc2CornLanePlan lanes;

    MadeRibbon() {
        config.additionalFlags = static_cast<u32>(RAF::WorldSpace);
        config.divisions = 20.0f;
        Set(RR::Active, {2.0f});
        Set(RR::Lifetime, {1.0f});
        Set(RR::InitialYaw, {90.0f});
        Set(RR::SizeAnimation, {1.0f, 1.0f, 1.0f});
        Set(RR::ColorStart, {1.0f, 1.0f, 1.0f, 1.0f});
        Set(RR::ColorMid, {1.0f, 1.0f, 1.0f, 1.0f});
        Set(RR::ColorEnd, {1.0f, 1.0f, 1.0f, 0.0f});
    }

    void Set(RR r, std::vector<f32> value) {
        Sc2CornRead read;
        read.components = static_cast<u32>(value.size());
        for (std::size_t c = 0; c < value.size(); ++c)
            read.value[c] = value[c];
        lanes.reads[RSub(r)] = read;
    }

    /// A spline from the emitter up along +Z to two units out along +X, its
    /// end bone the emitter's own.
    void MakeSpline() {
        config.additionalFlags = 0;
        config.cullMethod = 1; // a length-mode spline never dies
        renderer::effects::Sc2SplineRibbonConfig s;
        s.emissionVector = {0.0f, 0.0f, 1.0f};
        s.endTangent = {1.0f, 0.0f, 1.0f};
        s.endOffset = {2.0f, 0.0f, 0.0f};
        config.splines = {s};
        lanes.reads.erase(RSub(RR::Lifetime));
        lanes.reads.erase(RSub(RR::InitialYaw));
        Set(RR::SplineVelocityBaseFactor, {1.0f});
        Set(RR::SplineVelocityEndFactor, {1.0f});
    }

    Sc2RibbonCorn Ribbon() const {
        Sc2RibbonCorn e;
        e.desc = std::make_shared<rib::RibbonDesc>(rib::DescFromSc2Config(config));
        e.lanes = lanes;
        e.sheet.look.vertexColour = true;
        e.sheet.look.vertexAlpha = true;
        e.sheet.look.transparentType = "AlphaBlend";
        return e;
    }
};

std::unique_ptr<Effect> BuildRibbon(const Sc2RibbonCorn& ribbon, const std::string& name) {
    const Sc2CornBundleText text = WriteSc2RibbonBundle(ribbon);
    std::vector<BundleFile> files;
    for (const CfxLibraryFile& lib : Sc2CfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    std::string code;
    for (const auto& [file, body] : text.files) {
        files.emplace_back(name + ".cfxb/" + file, body);
        if (file == "code.cfx")
            code = body;
    }
    const Built built = BuildBundle(files, name + ".cfxb");
    INFO(built.log);
    INFO(code);
    REQUIRE(built.ok);
    std::string error;
    auto loaded = Effect::Load(built.pkb, error);
    INFO(error);
    REQUIRE(loaded);
    return loaded;
}

// Graph order: Root, Emitter, Node.
constexpr std::size_t kNode = 2;

void RequireRibbonClean(const Effect& effect) {
    std::string issues;
    for (const std::string& issue : effect.Issues())
        issues += issue + "\n";
    INFO(issues);
    REQUIRE(effect.Issues().empty());
    REQUIRE(effect.LayerCount() == 3);
}

/// The node layer's live particles as the game strings them: one parent's,
/// newest first (`CRibbon_ThreadSort_Policy::FillSource`).
std::vector<std::size_t> NewestFirst(const Effect& effect) {
    const auto ids = effect.Ids(kNode);
    std::vector<std::size_t> order(ids.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return ids[a].first > ids[b].first; });
    return order;
}

Vector3f Bezier(const Vector3f (&c)[4], f32 t) {
    const f32 u = 1.0f - t;
    const f32 w0 = u * u * u, w1 = 3.0f * t * u * u, w2 = 3.0f * t * t * u, w3 = t * t * t;
    return {c[0].x * w0 + c[1].x * w1 + c[2].x * w2 + c[3].x * w3,
            c[0].y * w0 + c[1].y * w1 + c[2].y * w2 + c[3].y * w3,
            c[0].z * w0 + c[1].z * w1 + c[2].z * w2 + c[3].z * w3};
}

} // namespace

TEST_CASE("SC2 ribbon: a trail is one strip, its head at the emitter", "[corn][sc2corn][ribbon]") {
    const MadeRibbon made;
    auto effect = BuildRibbon(made.Ribbon(), "trail");
    for (u32 f = 0; f < 120; ++f) {
        effect->SetEmitterPosition(0.0f, static_cast<f32>(f) / 60.0f, 0.0f);
        effect->Tick(1.0f / 60.0f);
    }
    RequireRibbonClean(*effect);
    const auto ids = effect->Ids(kNode);
    // Twenty segments a second over a second's life, and the head.
    CHECK(ids.size() >= 19);
    CHECK(ids.size() <= 23);
    for (const auto& [self, parent] : ids)
        CHECK(parent == ids.front().second);
    const auto position = effect->Field(kNode, "Position");
    const auto half = effect->Field(kNode, "w_half");
    REQUIRE(position.size() == ids.size());
    const std::vector<std::size_t> order = NewestFirst(*effect);
    using Catch::Matchers::WithinAbs;
    CHECK_THAT(position[order.front()][1], WithinAbs(119.0f / 60.0f, 1e-3));
    for (std::size_t k = 1; k < order.size(); ++k) {
        INFO("node " << k << " back");
        CHECK(position[order[k]][1] <= position[order[k - 1]][1] + 1e-4f);
        CHECK(half[order[k]][0] > 0.0f);
    }
    const auto renderers = effect->Renderers(kNode);
    REQUIRE(renderers.size() == 1);
    CHECK(renderers[0].ribbon);
    // A billboard on the launch's tangent faces the camera across it.
    CHECK(renderers[0].billboardingMode == 2);
}

TEST_CASE("SC2 ribbon: a length-mode trail is cut at its length", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    made.config.cullMethod = 1;
    made.config.divisions = 10.0f;
    made.lanes.reads.erase(RSub(RR::Lifetime));
    made.Set(RR::MaxLength, {1.0f});
    auto effect = BuildRibbon(made.Ribbon(), "length");
    for (u32 f = 0; f < 120; ++f) {
        effect->SetEmitterPosition(0.0f, 2.0f * static_cast<f32>(f) / 60.0f, 0.0f);
        effect->Tick(1.0f / 60.0f);
    }
    RequireRibbonClean(*effect);
    const auto position = effect->Field(kNode, "Position");
    const std::vector<std::size_t> order = NewestFirst(*effect);
    REQUIRE(order.size() >= 3);
    // A segment every tenth of a second at two units a second: the tail is
    // within one segment short of the length.
    const f32 reach = position[order.front()][1] - position[order.back()][1];
    CHECK(reach <= 1.0f + 1e-3f);
    CHECK(reach >= 0.6f);
}

// The zealot's strands and the high templar's cape: a length-mode trail that
// stands still, its segments launched and falling, hangs its length below the
// emitter, its end held at the cut frame after frame (a segment that went
// whole would pull it a segment short).
TEST_CASE("SC2 ribbon: a still length-mode trail hangs its length", "[corn][sc2corn][ribbon]") {
    for (const bool legacy : {true, false}) {
        INFO((legacy ? "technique 4" : "the closed form"));
        MadeRibbon made;
        made.config.cullMethod = 1;
        made.config.divisions = 10.0f;
        made.config.gravity3 = {0.0f, 0.0f, -4.0f};
        if (legacy)
            made.config.flags = static_cast<u32>(::whiteout::m3::RibbonFlag::ForceCPUSim);
        made.lanes.reads.erase(RSub(RR::Lifetime));
        made.Set(RR::MaxLength, {1.0f});
        made.Set(RR::InitialSpeed, {0.5f});
        auto effect = BuildRibbon(made.Ribbon(), legacy ? "hang4" : "hang2");
        effect->Run(180, 1.0f / 60.0f);
        f32 shortest = 2.0f;
        f32 longest = 0.0f;
        for (int frame = 0; frame < 60; ++frame) {
            effect->Run(1, 1.0f / 60.0f);
            RequireRibbonClean(*effect);
            const auto position = effect->Field(kNode, "Position");
            const std::vector<std::size_t> order = NewestFirst(*effect);
            REQUIRE(order.size() >= 3);
            f32 arc = 0.0f;
            for (std::size_t k = 1; k < order.size(); ++k) {
                const auto& a = position[order[k - 1]];
                const auto& b = position[order[k]];
                arc += std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) +
                                 (a[2] - b[2]) * (a[2] - b[2]));
            }
            shortest = std::min(shortest, arc);
            longest = std::max(longest, arc);
            CHECK(position[order.back()][2] < position[order.front()][2] - 0.5f);
        }
        CHECK(longest <= 1.0f + 1e-3f);
        CHECK(shortest >= 0.95f);
    }
}

TEST_CASE("SC2 ribbon: a spline's samples sit on its Bezier", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    made.MakeSpline();
    auto effect = BuildRibbon(made.Ribbon(), "spline");
    effect->Run(10, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto position = effect->Field(kNode, "Position");
    const auto t = effect->Field(kNode, "w_qt");
    REQUIRE(position.size() == 32);
    const Vector3f c[4] = {{0, 0, 0}, {0, 0, 1}, {1, 0, 1}, {2, 0, 0}};
    std::vector<std::size_t> order = NewestFirst(*effect);
    std::reverse(order.begin(), order.end());
    using Catch::Matchers::WithinAbs;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const std::size_t p = order[i];
        INFO("sample " << i);
        CHECK_THAT(t[p][0], WithinAbs(static_cast<f32>(i) / 31.0f, 1e-6));
        const Vector3f want = Bezier(c, static_cast<f32>(i) / 31.0f);
        CHECK_THAT(position[p][0], WithinAbs(want.x, 1e-4));
        CHECK_THAT(position[p][1], WithinAbs(want.y, 1e-4));
        CHECK_THAT(position[p][2], WithinAbs(want.z, 1e-4));
    }
}

// The high templar's cape: its team sheet is a second strip over the first, in
// the strip's colour times the player's, at its own gain (§7.6).
TEST_CASE("SC2 ribbon: its team sheet is drawn in the player's colour", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.sheet.look.team = Sc2CornTeam::Added;
    ribbon.sheet.look.teamGain = 2.0f;
    ribbon.texturePath = "base.dds";
    ribbon.teamTexturePath = "team.dds";
    auto effect = BuildRibbon(ribbon, "team");
    const Lanes player{0.0f, 0.25f, 1.0f, 1.0f};
    effect->SetAttribute("Game.TeamColor", player);
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    CHECK(effect->Renderers(kNode).size() == 2);
    const auto colour = effect->Field(kNode, "Color");
    const auto team = effect->Field(kNode, "w_tcolor0");
    REQUIRE(!colour.empty());
    REQUIRE(team.size() == colour.size());
    for (std::size_t i = 0; i < colour.size(); ++i) {
        for (int k = 0; k < 3; ++k)
            CHECK_THAT(team[i][k], WithinAbs(colour[i][k] * 2.0f * player[k], 1e-5));
        CHECK_THAT(team[i][3], WithinAbs(colour[i][3], 1e-6));
    }
}

// A tube is drawn from every side (`DrawRibbon` culls nothing): a see-through
// one shows its far wall behind the near one, an opaque one hides it. The
// hybrid nemesis's lightning is a four-edged additive tube whose flame lies
// away from the ring's seam, which a near wall on face 0 alone drew black.
TEST_CASE("SC2 ribbon: a see-through tube bakes its far wall", "[corn][sc2corn][ribbon]") {
    namespace nat = wem::native;
    namespace tx = whiteout::textures;
    // Black on the ring's first half, white on its second.
    tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, 8, 8, 1);
    const std::span<u8> px = image.data();
    for (u32 y = 0; y < 8; ++y)
        for (u32 x = 0; x < 8; ++x) {
            u8* p = px.data() + (static_cast<std::size_t>(y) * 8 + x) * 4;
            p[0] = p[1] = p[2] = x < 4 ? 0 : 255;
            p[3] = 255;
        }
    const Sc2CornTextureFetch fetch = [&](const std::string&) { return &image; };
    nat::M3Standard m;
    nat::M3TextureLayer glow;
    glow.texturePath = "ring.dds";
    m.emissiveLayer1 = glow;
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
    m.blendMode = nat::M3BlendMode::Add;
    m.flags = nat::M3MaterialFlag::Unshaded;
    const auto middle = [](const std::optional<tx::Texture>& t) {
        const std::size_t at = (static_cast<std::size_t>(t->height() / 2) * t->width() + t->width() / 2) * 4;
        return static_cast<int>(t->data()[at]);
    };

    const Sc2RibbonSheetBake tube = BakeSc2RibbonSheet(m, {}, 4, fetch);
    REQUIRE(tube.pixels);
    REQUIRE(tube.far);
    REQUIRE(tube.far->pixels);
    CHECK(!tube.sheet.lit);
    // The near wall is face 2, across from the seam, on U 0.5-0.75; face 0
    // behind it spans 0-0.25.
    CHECK(middle(tube.pixels) > 247);
    CHECK(middle(tube.far->pixels) < 8);

    CHECK(!BakeSc2RibbonSheet(m, {}, 0, fetch).far);
    m.blendMode = nat::M3BlendMode::Opaque;
    m.flags = nat::M3MaterialFlag::None;
    const Sc2RibbonSheetBake opaque = BakeSc2RibbonSheet(m, {}, 4, fetch);
    CHECK(!opaque.far);
    CHECK(opaque.sheet.lit);
}

// The far wall's strips draw first, each in its own sheet's gain; a lit
// material's strip goes out `Lit`, as the game builds a ribbon's normals.
TEST_CASE("SC2 ribbon: a far wall draws first, and a lit strip is lit", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.sheet.lit = true;
    ribbon.generatedFolder = "fx";
    ribbon.texturePath = "near.dds";
    ribbon.drawOrder = kSc2RibbonFarOrders;
    Sc2RibbonWall& far = ribbon.far.emplace();
    far.sheet = ribbon.sheet;
    far.sheet.look.gain = 2.0f;
    far.texturePath = "far.dds";
    const Sc2CornBundleText text = WriteSc2RibbonBundle(ribbon);
    for (const auto& [file, body] : text.files) {
        if (file == "code.cfx")
            CHECK(body.find("Renderers = [&w_r4, &w_r0];") != std::string::npos);
        if (file == "renderers.cfx") {
            const std::size_t nearAt = body.find("renderer w_r0");
            const std::size_t farAt = body.find("renderer w_r4");
            REQUIRE(nearAt != std::string::npos);
            REQUIRE(farAt != std::string::npos);
            CHECK(body.find("DrawOrder = 2;", nearAt) < farAt);
            CHECK(body.find("DrawOrder", farAt) == std::string::npos);
        }
    }
    auto effect = BuildRibbon(ribbon, "far");
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto renderers = effect->Renderers(kNode);
    REQUIRE(renderers.size() == 2);
    for (const auto& r : renderers) {
        CHECK(r.ribbon);
        CHECK(r.lit);
    }
    const auto colour = effect->Field(kNode, "Color");
    const auto farColour = effect->Field(kNode, "w_fcolor0");
    REQUIRE(!colour.empty());
    REQUIRE(farColour.size() == colour.size());
    for (std::size_t i = 0; i < colour.size(); ++i) {
        for (int k = 0; k < 3; ++k)
            CHECK_THAT(farColour[i][k], WithinAbs(colour[i][k] * 2.0f, 1e-5));
        CHECK_THAT(farColour[i][3], WithinAbs(colour[i][3], 1e-6));
    }
}

TEST_CASE("SC2 ribbon: its noise is StarCraft II's", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    made.MakeSpline();
    made.config.noiseAmplitude = 0.25f;
    made.config.noiseFrequency = 3.0f;
    made.config.noiseCoherence = 0.5f;
    made.config.noiseEdge = 0.2f;
    auto effect = BuildRibbon(made.Ribbon(), "noise");
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto position = effect->Field(kNode, "Position");
    const auto t = effect->Field(kNode, "w_qt");
    const auto age = effect->Field(kNode, "w_qage");
    REQUIRE(position.size() == 32);
    const Vector3f c[4] = {{0, 0, 0}, {0, 0, 1}, {1, 0, 1}, {2, 0, 0}};
    using Catch::Matchers::WithinAbs;
    f32 largest = 0.0f;
    for (std::size_t p = 0; p < position.size(); ++p) {
        const Vector3f at = Bezier(c, t[p][0]);
        const Vector3f n = rib::sc2::NoiseDisplacement(t[p][0], age[p][0], 0.25f, 3.0f, 0.5f, 0.2f, true);
        // StarCraft II's world axes, turned into Warcraft III's.
        const Vector3f want{at.x - n.y, at.y + n.x, at.z + n.z};
        INFO("t " << t[p][0] << " age " << age[p][0]);
        CHECK_THAT(position[p][0], WithinAbs(want.x, 1e-3));
        CHECK_THAT(position[p][1], WithinAbs(want.y, 1e-3));
        CHECK_THAT(position[p][2], WithinAbs(want.z, 1e-3));
        largest = std::max(largest, std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z));
    }
    CHECK(largest > 0.01f);
}

TEST_CASE("SC2 ribbon: its gate hides the strip, and a resume joins it unseen", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    Sc2CornRead& gate = made.lanes.reads[RSub(RR::Active)];
    gate.animated = true;
    gate.lanes[0] = CornLane::EmissionRate;
    auto effect = BuildRibbon(made.Ribbon(), "gate");
    u32 frame = 0;
    const auto run = [&](f32 g, u32 frames) {
        effect->SetAttribute("Game.EmissionRateMultiplier", {g, 0.0f, 0.0f, 0.0f});
        for (u32 f = 0; f < frames; ++f, ++frame) {
            effect->SetEmitterPosition(0.0f, static_cast<f32>(frame) / 60.0f, 0.0f);
            effect->Tick(1.0f / 60.0f);
        }
    };
    const auto shown = [&] {
        std::size_t n = 0;
        for (const Lanes& e : effect->Field(kNode, "Enabled"))
            n += AsInt(e[0]) != 0 ? 1 : 0;
        return n;
    };
    run(2.0f, 60);
    RequireRibbonClean(*effect);
    const u64 laid = effect->Spawned(kNode);
    CHECK(laid >= 19);
    // Drawn but not laid: no new segment past the next lapse, the head gone.
    run(1.0f, 30);
    const u64 held = effect->Spawned(kNode);
    CHECK(held <= laid + 4);
    CHECK(shown() == effect->Alive(kNode));
    // Hidden: every node, none laid.
    run(0.0f, 2);
    CHECK(shown() == 0);
    CHECK(effect->Spawned(kNode) == held);
    // Laid again over the live trail: the joint's two nodes have no width.
    run(2.0f, 6);
    std::size_t joint = 0;
    for (const Lanes& h : effect->Field(kNode, "w_half"))
        joint += h[0] == 0.0f ? 1 : 0;
    CHECK(joint == 2);
    CHECK(shown() == effect->Alive(kNode));
}

// G3 (SC2_RIBBON_CORN_EXPORT_DESIGN.md §13): a model's ribbons through a
// Reforged MDX export, end to end: each becomes a CORN node whose effect strings
// one strip and runs clean. WDX_TEST_SC2_RIBBON_MODEL picks the model by file
// name (AiurOvermindTentacle.m3 by default). Skips without the install.
TEST_CASE("SC2 ribbon: a model's ribbons become PopcornFX strips", "[corn][sc2corn][ribbon][casc]") {
    namespace mdx = whiteout::mdx;
    const char* chosen = std::getenv("WDX_TEST_SC2_RIBBON_MODEL");
    StorageExport e;
    if (const std::string skip = ExportFromStorage(chosen != nullptr ? chosen : "AiurOvermindTentacle.m3", e); !skip.empty())
        SKIP(skip);
    std::string log;
    for (const auto& d : e.report.diagnostics.all())
        log += d.message + "\n";
    INFO(log);
    u32 strips = 0;
    for (const mdx::CornEmitter& corn : e.out.cornEmitters) {
        std::string file = corn.path;
        for (char& c : file)
            if (c == '\\')
                c = '/';
        INFO(corn.node.name << " -> " << file);
        std::string error;
        auto effect = Effect::Load(e.dir / io::FsPathFromUtf8(file), error);
        INFO(error);
        REQUIRE(effect);
        if (effect->LayerCount() != 3)
            continue;
        const auto renderers = effect->Renderers(kNode);
        if (renderers.empty() || !renderers[0].ribbon)
            continue;
        ++strips;
        // The gate open as a sequence opens it: `active` rests off and is
        // keyed on where the ribbon lays.
        f32 gate = corn.emissionRate;
        for (const f32 key : corn.emissionRateTracks.keys_data)
            gate = std::max(gate, key);
        effect->SetAttribute("Game.Scale", {1.0f, 0.0f, 0.0f, 0.0f});
        effect->SetAttribute("Game.EmissionRateMultiplier", {gate, 0.0f, 0.0f, 0.0f});
        for (u32 f = 0; f < 90; ++f) {
            effect->SetEmitterPosition(0.0f, static_cast<f32>(f) / 30.0f, 0.0f);
            effect->Tick(1.0f / 60.0f);
        }
        std::string issues;
        for (const std::string& issue : effect->Issues())
            issues += issue + "\n";
        INFO(issues);
        CHECK(effect->Issues().empty());
        // Whether it shows is its gate's, which may ride the clock: a sequence's
        // to say, not a rest's.
        const auto ids = effect->Ids(kNode);
        CHECK(!ids.empty());
        for (const auto& [self, parent] : ids)
            CHECK(parent == ids.front().second);
    }
    CHECK(strips > 0);
}

// The hybrid nemesis, end to end: its tail blades glow at the rim from an
// emissive of one colour and no map, which crossed as nothing; its lightning
// is two additive tubes whose flame lies on the far faces; its three
// tentacles are lit.
TEST_CASE("SC2 export: the hybrid nemesis's rim glow, lightning and tentacles", "[sc2corn][ribbon][casc]") {
    namespace mdx = whiteout::mdx;
    using Catch::Matchers::WithinAbs;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("hybrid_nemesis.m3", e); !skip.empty())
        SKIP(skip);
    u32 rims = 0;
    for (const mdx::Material& material : e.out.materials)
        for (const mdx::Layer& layer : material.layers) {
            if (layer.fresnelOpacity <= 0.0f)
                continue;
            ++rims;
            // (73, 216, 218) linear, at its peak. The ramp is 0.1 + 0.9 rim^1.5,
            // and the `Add` op weighs the colour by it twice: 0.8425 is what
            // that leaves at the silhouette once it runs as Reforged's rim^2.
            CHECK(layer.fresnelColor.x < 0.2f);
            CHECK(layer.fresnelColor.y > 0.9f);
            CHECK_THAT(layer.fresnelOpacity, WithinAbs(0.8425, 1e-3));
        }
    CHECK(rims == 1);
    // The ramp's 0.1 floor times the material's 3, the glow facing the camera,
    // is a map of its own.
    CHECK(std::any_of(e.out.textures.begin(), e.out.textures.end(),
                      [](const auto& t) { return t.fileName.find("_rim") != std::string::npos; }));
    u32 walls = 0;
    u32 lit = 0;
    for (const mdx::CornEmitter& corn : e.out.cornEmitters) {
        std::string file = corn.path;
        for (char& c : file)
            if (c == '\\')
                c = '/';
        std::string error;
        auto effect = Effect::Load(e.dir / io::FsPathFromUtf8(file), error);
        INFO(corn.node.name << " -> " << file << ": " << error);
        REQUIRE(effect);
        if (effect->LayerCount() != 3)
            continue;
        const auto renderers = effect->Renderers(kNode);
        walls += renderers.size() == 2 ? 1 : 0;
        lit += std::any_of(renderers.begin(), renderers.end(), [](const auto& r) { return r.lit; }) ? 1 : 0;
    }
    CHECK(walls == 2);
    CHECK(lit == 3);
}
