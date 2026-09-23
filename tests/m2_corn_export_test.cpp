// G3 (M2_CORN_EMITTER_PLAN.md P1f): World of Warcraft emitters through a
// Reforged MDX export with PopcornFX particles on, end to end — the effects
// built with cornsyrup.exe beside the model, the model naming them, and what
// could not be built left a PRE2.
//
// Skips without cornsyrup; every file lands in a temporary folder.

#include <catch2/catch_test_macros.hpp>

#include "corn_sim.h"

#include "export/corn_effect_build.h"
#include "export/m2_corn_emitters.h"
#include "export/mdx_export.h"
#include "export/process_run.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = ::whiteout::models::wem;
using PF = ::whiteout::m2::ParticleFlag;

namespace {

/// A folder of its own under the system temp directory, removed afterwards.
struct TempDir {
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("m2_corn_export_test_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path path;
};

/// A plain world-space plane, 10 a second for 1.2 s: one the writer spells.
wem::M2ParticleEmitterPayload Plane(f32 speed) {
    wem::M2ParticleEmitterPayload m;
    m.emitterType = 1;
    m.texture = 0;
    m.blend = 4;
    m.rows = 1;
    m.columns = 1;
    m.speed = speed;
    m.verticalRange = 0.35f;
    m.horizontalRange = 3.1416f;
    m.gravity = {0.0f, 0.0f, -80.0f};
    m.lifespan = 1.2f;
    m.emissionRate = 10.0f;
    m.width = 60.0f;
    m.length = 40.0f;
    m.colorTimes = {0.0f, 1.0f};
    m.colors = {{1.0f, 0.5f, 0.25f}, {1.0f, 1.0f, 1.0f}};
    m.alphaTimes = {0.0f, 1.0f};
    m.alphas = {1.0f, 0.0f};
    m.scaleTimes = {0.0f};
    m.scales = {{30.0f, 30.0f}};
    m.headCellTimes = {0.0f};
    m.headCells = {0};
    m.twinkleScale = {1.0f, 1.0f};
    m.twinklePercent = 1.0f;
    return m;
}

/// Three emitters: `flame` and `smoke` the writer spells, `projected` it
/// refuses (a projected particle: P4). `flame`'s rate is keyed in Stand, 5 to
/// 15, and not in Attack, where the client reads 0.
struct Fixture {
    wem::Document document;
    u32 flame = 0;
    u32 smoke = 0;
    u32 projected = 0;

    Fixture() {
        document.declare(wem::ProfileId::Wc3Reforged);
        document.textures.resize(1);
        document.models.emplace_back();
        flame = Add("flame", Plane(200.0f));
        smoke = Add("smoke", Plane(50.0f));
        wem::M2ParticleEmitterPayload onGround = Plane(100.0f);
        onGround.flags = static_cast<u32>(PF::ProjectParticle);
        projected = Add("projected", onGround);

        const u32 stand = AddClip("Stand", 1.0f);
        AddClip("Attack", 1.0f);
        wem::AnimChannel channel;
        channel.id = document.models[0].animChannels.nextFreeId();
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = flame;
        channel.target.channel = wem::Channel::EmitterProperty;
        channel.target.sub = wem::EmitterPropertySub(static_cast<u32>(M2CornTrack::EmissionRate));
        channel.valueType = wem::geom::AttrType::F32;
        const u32 rate = document.models[0].animChannels.add(channel);
        wem::SubTrack sub;
        sub.channel = rate;
        sub.interp = wem::Interpolation::Linear;
        sub.times = {0.0f, 1.0f};
        const f32 values[2] = {5.0f, 15.0f};
        const auto* bytes = reinterpret_cast<const u8*>(values);
        sub.values.assign(bytes, bytes + sizeof(values));
        document.clips[stand].containers[0].subTracks.push_back(std::move(sub));
    }

    u32 Add(const std::string& name, const wem::M2ParticleEmitterPayload& payload) {
        wem::Node node;
        node.name = name;
        node.kind = wem::NodeKind::M2ParticleEmitter;
        node.resetPayloadForKind();
        node.payload = payload;
        const u32 index = static_cast<u32>(document.models[0].nodes.size());
        document.models[0].nodes.add(std::move(node));
        return index;
    }

    u32 AddClip(const std::string& name, f32 duration) {
        wem::Clip& clip = document.clips.emplace_back();
        clip.name = name;
        clip.model = 0;
        clip.duration = duration;
        clip.containers.emplace_back();
        return static_cast<u32>(document.clips.size() - 1);
    }
};

MdxExportReport Export(const Fixture& fixture, const fs::path& out, const std::string& cornSyrup,
                       bool keepSources = false) {
    MdxExportRequest request;
    request.subject.outPath = out;
    request.subject.modelName = "g3";
    request.subject.document = &fixture.document;
    request.options.profile = wem::ProfileId::Wc3Reforged;
    request.options.textures = false;
    request.options.particles = MdxParticles::PopcornFx;
    request.options.keepEffectSources = keepSources;
    request.options.cornSyrup = cornSyrup;
    return ExportModelAsMdx(request);
}

mdx::Model ReadBack(const fs::path& path) {
    mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
    return parser.parse(io::PathToUtf8(path));
}

fs::path Archive(const fs::path& root, const std::string& mdxPath) {
    std::string forward = mdxPath;
    std::replace(forward.begin(), forward.end(), '\\', '/');
    return root / io::FsPathFromUtf8(forward);
}

const mdx::CornEmitter* CornNamed(const mdx::Model& model, const std::string& name) {
    for (const mdx::CornEmitter& corn : model.cornEmitters)
        if (corn.node.name == name)
            return &corn;
    return nullptr;
}

std::string Messages(const wem::Diagnostics& diagnostics) {
    std::string all;
    for (const wem::Diagnostic& d : diagnostics.all())
        all += d.message + "\n";
    return all;
}

} // namespace

TEST_CASE("a Reforged export builds the emitters it can and leaves the rest PRE2", "[corn][g3]") {
    const std::optional<fs::path> cornSyrup = corn_sim::TestCornSyrup();
    if (!cornSyrup)
        SKIP("cornsyrup.exe not found");
    const Fixture fixture;
    const TempDir temp;
    const fs::path out = temp.path / "g3.mdx";
    const MdxExportReport report = Export(fixture, out, io::PathToUtf8(*cornSyrup));
    INFO(Messages(report.diagnostics));
    REQUIRE(report.ok);

    const mdx::Model model = ReadBack(out);
    CHECK(model.version == 1800);
    REQUIRE(model.cornEmitters.size() == 2u);
    CHECK(model.particleEmitters2.size() == 1u);

    // Every effect is where the model says, and cornsyrup reads it back.
    for (const mdx::CornEmitter& corn : model.cornEmitters) {
        INFO(corn.path);
        CHECK(corn.path.rfind("g3_fx\\", 0) == 0);
        const fs::path pkb = Archive(temp.path, corn.path);
        REQUIRE(fs::is_regular_file(pkb));
        const ProcessResult decompiled =
            RunProcess(*cornSyrup, {"decompile", io::PathToUtf8(pkb), io::PathToUtf8(temp.path / "back.cfxb")},
                       {}, 30000);
        INFO(decompiled.out << decompiled.err);
        CHECK(decompiled.Succeeded());
        std::error_code ec;
        fs::remove_all(temp.path / "back.cfxb", ec);
        std::string error;
        CHECK(corn_sim::Effect::Load(pkb, error) != nullptr);
    }

    // flame's rate rides KPPE: Stand's keys, and Attack filled with the 0 the
    // client reads there.
    const mdx::CornEmitter* flame = CornNamed(model, "flame");
    REQUIRE(flame != nullptr);
    CHECK(flame->path == "g3_fx\\flame.pkb");
    const mdx::Track<f32>& rate = flame->emissionRateTracks;
    REQUIRE(rate.isUsed);
    const auto sequence = [&](const std::string& name) -> const mdx::Sequence* {
        for (const mdx::Sequence& s : model.sequences)
            if (s.name == name)
                return &s;
        return nullptr;
    };
    const mdx::Sequence* stand = sequence("Stand");
    const mdx::Sequence* attack = sequence("Attack");
    REQUIRE(stand != nullptr);
    REQUIRE(attack != nullptr);
    const auto keyAt = [&](u32 frame) -> std::optional<f32> {
        for (std::size_t k = 0; k < rate.timestamps.size(); ++k)
            if (rate.timestamps[k] == frame)
                return rate.keys()[k];
        return std::nullopt;
    };
    CHECK(keyAt(stand->intervalStart) == std::optional<f32>(5.0f));
    CHECK(keyAt(stand->intervalStart + 1000) == std::optional<f32>(15.0f));
    CHECK(keyAt(attack->intervalStart) == std::optional<f32>(0.0f));
    // smoke has no animated track, and nothing rides its lanes.
    const mdx::CornEmitter* smoke = CornNamed(model, "smoke");
    REQUIRE(smoke != nullptr);
    CHECK_FALSE(smoke->emissionRateTracks.isUsed);
    CHECK_FALSE(smoke->visibilityTracks.isUsed);

    // The summary says what happened.
    bool summary = false;
    for (const wem::Diagnostic& d : report.diagnostics.all())
        summary = summary || d.message.find("2 World of Warcraft particle emitter(s) became 2 PopcornFX "
                                            "effect(s); 1 stay PRE2") != std::string::npos;
    CHECK(summary);
    // Nothing left behind but the effects: no sources unless asked.
    CHECK_FALSE(fs::exists(temp.path / "g3_fx" / "src"));
}

TEST_CASE("kept effect sources rebuild with cornsyrup alone", "[corn][g3]") {
    const std::optional<fs::path> cornSyrup = corn_sim::TestCornSyrup();
    if (!cornSyrup)
        SKIP("cornsyrup.exe not found");
    const Fixture fixture;
    const TempDir temp;
    const MdxExportReport report =
        Export(fixture, temp.path / "g3.mdx", io::PathToUtf8(*cornSyrup), /*keepSources=*/true);
    INFO(Messages(report.diagnostics));
    REQUIRE(report.ok);
    const fs::path src = temp.path / "g3_fx" / "src";
    CHECK(fs::is_regular_file(src / "cfxlib" / "wow" / "root.cfx"));
    REQUIRE(fs::is_regular_file(src / "flame.cfxb" / "effect.cfx"));
    const ProcessResult rebuilt = RunProcess(*cornSyrup, {"build", "flame.cfxb", "again.pkb"}, src, 30000);
    INFO(rebuilt.out << rebuilt.err);
    CHECK(rebuilt.Succeeded());
    CHECK(fs::is_regular_file(src / "again.pkb"));
}

TEST_CASE("without cornsyrup the export is all PRE2 and says why once", "[corn][g3]") {
    // The fallback on PATH would find one.
    if (FindCornSyrup({}))
        SKIP("cornsyrup.exe is on PATH");
    const Fixture fixture;
    const TempDir temp;
    const fs::path out = temp.path / "g3.mdx";
    const MdxExportReport report = Export(fixture, out, io::PathToUtf8(temp.path / "no_cornsyrup.exe"));
    INFO(Messages(report.diagnostics));
    REQUIRE(report.ok);
    const mdx::Model model = ReadBack(out);
    CHECK(model.cornEmitters.empty());
    CHECK(model.particleEmitters2.size() == 3u);
    u32 why = 0;
    for (const wem::Diagnostic& d : report.diagnostics.all())
        why += d.message.find("cornsyrup.exe was not found") != std::string::npos ? 1 : 0;
    CHECK(why == 1u);
    CHECK_FALSE(fs::exists(temp.path / "g3_fx"));
}

TEST_CASE("a bundle that does not build sends only its own emitters to PRE2", "[corn][g3]") {
    const std::optional<fs::path> cornSyrup = corn_sim::TestCornSyrup();
    if (!cornSyrup)
        SKIP("cornsyrup.exe not found");
    const std::optional<CornSyrupTool> tool = FindCornSyrup(*cornSyrup);
    REQUIRE(tool);
    Fixture fixture;
    M2CornPlan plan = PlanM2CornEmitters(fixture.document, {});
    REQUIRE(plan.bundles.size() == 2u);
    REQUIRE(plan.bundles[0].name == "flame");
    // A call to nothing: cornsyrup skips junk between a layer's blocks and
    // after the last one without a word, but not a script that does not parse.
    bool corrupted = false;
    for (auto& [file, text] : plan.bundles[0].files) {
        const std::size_t at = text.find("wow.step_pos(");
        if (file == "code.cfx" && at != std::string::npos) {
            text.replace(at, 12, "wow.no_such_fn");
            corrupted = true;
        }
    }
    REQUIRE(corrupted);

    const TempDir temp;
    CornBuildContext context;
    context.tool = *tool;
    context.outputDir = temp.path;
    context.modelStem = "g3";
    wem::Diagnostics diagnostics;
    const std::vector<std::optional<std::string>> paths = BuildM2CornBundles(plan, context, diagnostics);
    INFO(Messages(diagnostics));
    REQUIRE(paths.size() == 2u);
    CHECK_FALSE(paths[0].has_value());
    CHECK(paths[1] == std::optional<std::string>("g3_fx\\smoke.pkb"));
    CHECK_FALSE(fs::exists(temp.path / "g3_fx" / "flame.pkb"));
    CHECK(fs::is_regular_file(temp.path / "g3_fx" / "smoke.pkb"));
    // The failure names the effect and what cornsyrup said.
    bool named = false;
    for (const wem::Diagnostic& d : diagnostics.all())
        named = named || (d.message.find("'flame' did not build (") != std::string::npos &&
                          d.message.find("unknown function 'wow.no_such_fn'") != std::string::npos &&
                          d.message.find("(cornsyrup: ") != std::string::npos);
    CHECK(named);

    ApplyM2CornEmitters(fixture.document, plan, paths);
    const auto& nodes = fixture.document.models[0].nodes.nodes;
    CHECK(nodes[fixture.flame].kind == wem::NodeKind::M2ParticleEmitter);
    CHECK(nodes[fixture.smoke].kind == wem::NodeKind::Wc3CornEmitter);
    CHECK(nodes[fixture.projected].kind == wem::NodeKind::M2ParticleEmitter);
}
