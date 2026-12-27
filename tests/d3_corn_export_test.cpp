// The Diablo III crossing's writer against our PopcornFX runtime
// (D3_CORN_EXPORT_DESIGN.md §11): a hand-made `.prt` description written as a
// bundle, built with CornSyrup and stepped in corn_sim.

#include <catch2/catch_test_macros.hpp>

#include "corn_sim.h"

#include "export/d3_corn_writer.h"
#include "export/m2_corn_writer.h"
#include "export/mdx_export.h"

#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"
#include "io/file_content_provider.h"
#include "io/mdx_model_adapter.h"
#include "renderer/particle/d3/d3_channels.h"
#include "renderer/particle/d3/d3_emitter_desc.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/mdx/parser.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace whiteout::flakes;
using namespace whiteout::flakes::corn_sim;
namespace pd3 = whiteout::flakes::renderer::particle::d3;

pd3::Path Constant(f32 v) {
    pd3::Path p;
    p.components = 1;
    p.nodes.push_back({{v, 0, 0, 0}, {v, 0, 0, 0}, 0.0f});
    return p;
}

/// One system: emitted at @p perFrame particles a frame (0: none), living
/// @p lifeFrames, a target population of @p target (0: the default one).
std::shared_ptr<pd3::EmitterDesc> System(u32 flags, f32 perFrame, f32 lifeFrames, f32 target = 0.0f) {
    auto d = std::make_shared<pd3::EmitterDesc>();
    d->prtFlags = flags;
    d->lifetime = 0.5f;
    d->renderMode = pd3::PrtRenderMode::CameraGated;
    if (perFrame > 0.0f)
        d->channels[pd3::kChEmissionRate] = Constant(perFrame);
    d->channels[pd3::kChParticleLife] = Constant(lifeFrames);
    d->channels[pd3::kChBirthSize] = Constant(1.0f);
    if (target > 0.0f)
        d->channels[pd3::kChTargetCount] = Constant(target);
    d->DeriveCapabilities();
    return d;
}

D3CornEffect EffectOf(std::shared_ptr<pd3::EmitterDesc> desc, bool laned = false) {
    D3CornEffect effect;
    D3CornSystem system;
    system.desc = std::move(desc);
    effect.systems.push_back(system);
    effect.launches.push_back({0, 0.0f, false});
    effect.laned = laned;
    return effect;
}

std::unique_ptr<Effect> Build(const D3CornEffect& effect, const std::string& name) {
    const D3CornBundleText text = WriteD3CornBundle(effect);
    std::vector<BundleFile> files;
    for (const CfxLibraryFile& lib : D3CfxLibrary())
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

// Graph order: Root, Gate, the system, its particles.
constexpr std::size_t kSystem = 2;
constexpr std::size_t kParticles = 3;

void RequireClean(const Effect& effect, std::size_t layers = 4) {
    std::string issues;
    for (const std::string& issue : effect.Issues())
        issues += issue + "\n";
    INFO(issues);
    REQUIRE(effect.Issues().empty());
    REQUIRE(effect.LayerCount() == layers);
}

/// The lane through a clip's event at @p frames frames a step, from @p from
/// to @p to.
void Ramp(Effect& effect, f32 from, f32 to, u32 frames) {
    for (u32 f = 0; f < frames; ++f) {
        const f32 v = from + (to - from) * static_cast<f32>(f + 1) / static_cast<f32>(frames);
        effect.SetAttribute("Game.EmissionRateMultiplier", {v, 0.0f, 0.0f, 0.0f});
        effect.Run(1, 1.0f / 60.0f);
    }
}

constexpr u32 kPersistent = static_cast<u32>(pd3::PrtFlag::Persistent);
constexpr u32 kDies = static_cast<u32>(pd3::PrtFlag::ParticleUnwrapped);

} // namespace

TEST_CASE("D3 CORN: a rate keeps rate times life alive", "[corn][d3corn]") {
    // 0.5 a frame is 30 a second; half a second of life holds 15.
    auto effect = Build(EffectOf(System(kPersistent | kDies, 0.5f, 30.0f)), "rate");
    effect->Run(120, 1.0f / 60.0f);
    RequireClean(*effect);
    CHECK(effect->Alive(kSystem) == 1);
    const std::size_t alive = effect->Alive(kParticles);
    CHECK(alive >= 13);
    CHECK(alive <= 17);
}

TEST_CASE("D3 CORN: a target count keeps its population", "[corn][d3corn]") {
    auto effect = Build(EffectOf(System(kPersistent | kDies, 0.0f, 20.0f, 6.0f)), "target");
    effect->Run(150, 1.0f / 60.0f);
    RequireClean(*effect);
    const std::size_t alive = effect->Alive(kParticles);
    CHECK(alive >= 5);
    CHECK(alive <= 7);
}

TEST_CASE("D3 CORN: a system without bit 0 releases at its lifetime, its particles with it",
          "[corn][d3corn]") {
    // Particles that would live two seconds, in a system of half a second.
    auto effect = Build(EffectOf(System(kDies, 0.5f, 120.0f)), "release");
    effect->Run(20, 1.0f / 60.0f);
    RequireClean(*effect);
    CHECK(effect->Alive(kParticles) > 0);
    effect->Run(20, 1.0f / 60.0f);
    CHECK(effect->Alive(kSystem) == 0);
    CHECK(effect->Alive(kParticles) == 0);
}

TEST_CASE("D3 CORN: a clip's effect fires on its lane and ends at -1", "[corn][d3corn]") {
    auto effect = Build(EffectOf(System(kPersistent | kDies, 0.5f, 30.0f), true), "lane");
    effect->SetAttribute("Game.EmissionRateMultiplier", {0.0f, 0.0f, 0.0f, 0.0f});
    effect->Run(10, 1.0f / 60.0f);
    RequireClean(*effect);
    CHECK(effect->Alive(kSystem) == 0);
    // The event: the lane rises through 1 and ramps on.
    effect->SetAttribute("Game.EmissionRateMultiplier", {1.0f, 0.0f, 0.0f, 0.0f});
    effect->Run(5, 1.0f / 60.0f);
    effect->SetAttribute("Game.EmissionRateMultiplier", {1.2f, 0.0f, 0.0f, 0.0f});
    effect->Run(25, 1.0f / 60.0f);
    CHECK(effect->Alive(kSystem) == 1);
    CHECK(effect->Alive(kParticles) > 0);
    // Another clip: everything goes. `-1 < -0.5` is two negative floats, which
    // our runtime once compared as their bits (`mathOpIsIntegral`).
    effect->SetAttribute("Game.EmissionRateMultiplier", {-1.0f, 0.0f, 0.0f, 0.0f});
    effect->Run(2, 1.0f / 60.0f);
    CHECK(effect->Alive(kSystem) == 0);
    CHECK(effect->Alive(kParticles) == 0);
}

// The lap's re-fire is `RequestStop` on the last lap's system
// (`d3_attachment_pool.cpp`): only a persistent one winds down.
TEST_CASE("D3 CORN: a lap's re-fire lets a system without bit 0 run on", "[corn][d3corn]") {
    auto desc = System(kDies, 0.5f, 30.0f);
    desc->lifetime = 2.0f;
    auto effect = Build(EffectOf(desc, true), "run_on");
    Ramp(*effect, 1.0f, 2.0f, 30);
    RequireClean(*effect);
    CHECK(effect->Alive(kSystem) == 1);
    // The clip wraps: the lane falls back to 1, and the Gate fires again.
    Ramp(*effect, 1.0f, 1.5f, 10);
    CHECK(effect->Alive(kSystem) == 2);
}

TEST_CASE("D3 CORN: a lap's re-fire winds a persistent system down, then releases it", "[corn][d3corn]") {
    auto desc = System(kPersistent | kDies, 0.5f, 120.0f);
    desc->emissionPeriod = 0.25f;
    auto effect = Build(EffectOf(desc, true), "wind_down");
    Ramp(*effect, 1.0f, 2.0f, 30);
    RequireClean(*effect);
    CHECK(effect->Alive(kSystem) == 1);
    // Wrapped: the old system winds down beside the new one for a quarter of a
    // second, and its release takes its two-second particles with it.
    Ramp(*effect, 1.0f, 1.1f, 6);
    CHECK(effect->Alive(kSystem) == 2);
    Ramp(*effect, 1.1f, 1.5f, 24);
    CHECK(effect->Alive(kSystem) == 1);
    CHECK(effect->Alive(kParticles) <= 31);
}

TEST_CASE("D3 CORN: a launch plays as its chance says", "[corn][d3corn]") {
    D3CornEffect never = EffectOf(System(kPersistent | kDies, 0.5f, 30.0f));
    never.launches[0].chance = 0.0f;
    auto effect = Build(never, "chance");
    effect->Run(30, 1.0f / 60.0f);
    RequireClean(*effect);
    CHECK(effect->Alive(kSystem) == 0);
}

TEST_CASE("D3 CORN: a weighted group plays one member per fire", "[corn][d3corn]") {
    D3CornEffect effect = EffectOf(System(kPersistent | kDies, 0.5f, 30.0f));
    effect.launches.push_back(effect.launches[0]);
    effect.launches[0].choice = 0;
    effect.launches[0].member = 0;
    effect.launches[0].weight = 0;
    effect.launches[1].choice = 0;
    effect.launches[1].member = 1;
    effect.launches[1].weight = 100;
    auto built = Build(effect, "choice");
    built->Run(10, 1.0f / 60.0f);
    // Root, Gate, then each launch's system and particles.
    RequireClean(*built, 6);
    CHECK(built->Alive(2) == 0);
    CHECK(built->Alive(4) == 1);
}

TEST_CASE("D3 CORN: a mode-1 driver reads the event's t", "[corn][d3corn]") {
    auto desc = System(kPersistent | kDies, 0.5f, 30.0f);
    desc->channels[pd3::kChEmissionRate].driver = {1, 0.0f, 1.0f};
    D3CornEffect off = EffectOf(desc);
    off.launches[0].driverT = 0.0f;
    auto effect = Build(off, "driver");
    effect->Run(60, 1.0f / 60.0f);
    RequireClean(*effect);
    // No rate: only the target population of one.
    CHECK(effect->Alive(kParticles) <= 1);
}

/// @p effect with a second system its first's @p message starts.
D3CornEffect WithChild(D3CornEffect effect, std::shared_ptr<pd3::EmitterDesc> child, i32 message,
                       bool ownerStep = false) {
    D3CornSystem system;
    system.desc = std::move(child);
    effect.systems.push_back(system);
    D3CornLaunch launch;
    launch.system = 1;
    launch.parent = 0;
    launch.message = message;
    launch.detached = message != pd3::kPrtMsgSpawned;
    launch.ownerStep = ownerStep;
    effect.launches.push_back(launch);
    return effect;
}

// Root, Gate, the parent's system and particles, the child's.
constexpr std::size_t kChildSystems = 4;
constexpr std::size_t kChildParticles = 5;

TEST_CASE("D3 CORN: a system's 3000 starts its child once", "[corn][d3corn][events]") {
    auto effect = Build(WithChild(EffectOf(System(kPersistent | kDies, 0.1f, 120.0f)),
                                  System(kPersistent | kDies, 0.1f, 120.0f), pd3::kPrtMsgSpawned),
                        "ev3000");
    effect->Run(30, 1.0f / 60.0f);
    RequireClean(*effect, 6);
    CHECK(effect->Alive(kChildSystems) == 1);
    CHECK(effect->Alive(kChildParticles) > 0);
}

TEST_CASE("D3 CORN: each particle's 3500 starts a child of its own", "[corn][d3corn][events]") {
    // Parents that live two seconds, six a second; children that last.
    auto effect = Build(WithChild(EffectOf(System(kPersistent | kDies, 0.1f, 120.0f)),
                                  System(kPersistent | kDies, 0.0f, 120.0f), pd3::kPrtMsgParticleBorn, true),
                        "ev3500");
    effect->Run(60, 1.0f / 60.0f);
    RequireClean(*effect, 6);
    const auto parents = static_cast<long>(effect->Alive(kParticles));
    CHECK(parents >= 4);
    // A parent born this frame starts its child on its first step.
    CHECK(std::labs(static_cast<long>(effect->Alive(kChildSystems)) - parents) <= 1);
}

TEST_CASE("D3 CORN: a particle's 3501 starts its child as it dies", "[corn][d3corn][events]") {
    // Parents that live a sixth of a second; children that last.
    auto effect = Build(WithChild(EffectOf(System(kPersistent | kDies, 0.1f, 10.0f)),
                                  System(kPersistent | kDies, 0.0f, 120.0f), pd3::kPrtMsgParticleDied),
                        "ev3501");
    effect->Run(5, 1.0f / 60.0f);
    RequireClean(*effect, 6);
    CHECK(effect->Alive(kChildSystems) == 0);
    effect->Run(55, 1.0f / 60.0f);
    CHECK(effect->Alive(kChildSystems) >= 3);
}

TEST_CASE("D3 CORN: a graceful stop on the lane releases a persistent system", "[corn][d3corn]") {
    auto effect = Build(EffectOf(System(kPersistent | kDies, 0.5f, 120.0f), true), "stop");
    Ramp(*effect, 1.0f, 1.5f, 20);
    RequireClean(*effect);
    CHECK(effect->Alive(kSystem) == 1);
    // The stop's band: no new fire, and its release takes its particles.
    effect->SetAttribute("Game.EmissionRateMultiplier", {0.5f, 0.0f, 0.0f, 0.0f});
    effect->Run(5, 1.0f / 60.0f);
    CHECK(effect->Alive(kSystem) == 0);
    CHECK(effect->Alive(kParticles) == 0);
}

TEST_CASE("D3 CORN: a stop cancels a spawn still waiting on its delay", "[corn][d3corn]") {
    D3CornEffect delayed = EffectOf(System(kPersistent | kDies, 0.5f, 30.0f), true);
    delayed.launches[0].delay = 0.5f;
    auto effect = Build(delayed, "cancel");
    Ramp(*effect, 1.0f, 1.1f, 6);
    RequireClean(*effect);
    effect->SetAttribute("Game.EmissionRateMultiplier", {0.5f, 0.0f, 0.0f, 0.0f});
    effect->Run(60, 1.0f / 60.0f);
    CHECK(effect->Alive(kSystem) == 0);
}

TEST_CASE("D3 CORN: a sheet that fades does from cell to cell, one that does not steps", "[corn][d3corn]") {
    const auto textOf = [](const D3CornEffect& effect) {
        std::string all;
        for (const auto& [name, body] : WriteD3CornBundle(effect).files)
            all += body;
        return all;
    };
    // Two flip-book frames of four phases, five cells each.
    D3CornEffect moving = EffectOf(System(kPersistent | kDies, 0.5f, 30.0f));
    D3CornSheet& s = moving.systems[0].sheet;
    s.columns = 4;
    s.rows = 3;
    s.frames = s.flipCount = 2;
    s.flipBase = 1;
    s.phases = 4;
    s.phasePeriod = 0.8f;
    for (const bool fade : {true, false}) {
        INFO("fade " << fade);
        s.phaseFade = fade;
        CHECK((textOf(moving).find("Atlas.Blending = 1;") != std::string::npos) == fade);
        auto built = Build(moving, fade ? "fading" : "stepping");
        built->Run(60, 1.0f / 60.0f);
        RequireClean(*built);
        const std::vector<Lanes> cells = built->Field(kParticles, "w_cell");
        REQUIRE(cells.size() > 5);
        bool between = false;
        for (const Lanes& c : cells) {
            // The second frame's cells, the one to fade into left out.
            const f32 first = static_cast<f32>(s.PhaseCells());
            CHECK(c[0] >= first);
            CHECK(c[0] < first + 4.0f);
            between = between || std::abs(c[0] - std::round(c[0])) > 0.05f;
        }
        CHECK(between == fade);
    }
}

TEST_CASE("D3 CORN: a dissolve draws through its erosion map", "[corn][d3corn]") {
    D3CornEffect effect = EffectOf(System(kPersistent | kDies, 0.5f, 30.0f));
    effect.systems[0].sheet.erosion = true;
    effect.generatedFolder = "fx";
    const D3CornBundleText text = WriteD3CornBundle(effect);
    std::string all;
    for (const auto& [name, body] : text.files)
        all += body;
    CHECK(all.find("AlphaRemap.AlphaMap = \"fx/d3_alpha.dds\"") != std::string::npos);
    CHECK(all.find("\"w_cursor\" -> Cursor") != std::string::npos);
    CHECK(text.generated.size() == 1);
    auto built = Build(effect, "erosion");
    built->Run(30, 1.0f / 60.0f);
    RequireClean(*built);
    CHECK(built->Alive(kParticles) > 0);
}

TEST_CASE("D3 CORN: an alpha gain is clamped by its map, not the vertex colour", "[corn][d3corn]") {
    D3CornEffect effect = EffectOf(System(kPersistent | kDies, 0.5f, 30.0f));
    effect.systems[0].sheet.alphaMapGain = 4.0f;
    effect.generatedFolder = "fx";
    const D3CornBundleText text = WriteD3CornBundle(effect);
    std::string all;
    for (const auto& [name, body] : text.files)
        all += body;
    CHECK(all.find("AlphaRemap.AlphaMap = \"fx/d3_alpha_x4.dds\"") != std::string::npos);
    CHECK(all.find("\"w_cursor\" -> Cursor") != std::string::npos);
    CHECK(all.find("* 4.0") == std::string::npos);
    REQUIRE(text.generated.size() == 1);
    CHECK(D3AlphaLutGain(text.generated[0]) == 4.0f);
    auto built = Build(effect, "alphagain");
    built->Run(30, 1.0f / 60.0f);
    RequireClean(*built);
    CHECK(built->Alive(kParticles) > 0);
}

TEST_CASE("D3 CORN: an actor system draws its actor's model and keeps it until release", "[corn][d3corn]") {
    // Two actors at once, a particle life of a sixth of a second the actors
    // outlive (`Emitter::Release` alone takes them).
    auto desc = System(kPersistent | kDies, 0.0f, 10.0f, 2.0f);
    desc->systemType = pd3::SystemType::Ribbon;
    desc->snoActor = 6524;
    D3CornEffect effect = EffectOf(desc);
    CHECK_FALSE(D3CornRefusal(effect.systems[0]).empty());
    effect.systems[0].actorModel = "model_glow.mdx";
    CHECK(D3CornRefusal(effect.systems[0]).empty());
    const D3CornBundleText text = WriteD3CornBundle(effect);
    std::string all;
    for (const auto& [name, body] : text.files)
        all += body;
    CHECK(all.find("renderer w_r0 : Mesh") != std::string::npos);
    CHECK(all.find("path = \"model_glow.mdx\"") != std::string::npos);
    CHECK(all.find("\"w_morient\" -> Orientation") != std::string::npos);
    auto built = Build(effect, "actors");
    built->Run(60, 1.0f / 60.0f);
    RequireClean(*built);
    CHECK(built->Alive(kParticles) == 2);
}

TEST_CASE("D3 CORN: a surface's bone takes its share and is born in its box", "[corn][d3corn]") {
    auto desc = System(kPersistent | kDies, 0.5f, 30.0f, 4.0f);
    desc->shape = pd3::Shape::MeshRandom;
    D3CornEffect effect = EffectOf(desc);
    effect.launches[0].surface = true;
    effect.launches[0].shareFrom = 0.5f;
    effect.launches[0].share = 0.5f;
    effect.launches[0].surfaceLo = {-10.0f, -10.0f, 40.0f};
    effect.launches[0].surfaceHi = {10.0f, 10.0f, 60.0f};
    const D3CornBundleText text = WriteD3CornBundle(effect);
    std::string all;
    for (const auto& [name, body] : text.files)
        all += body;
    CHECK(all.find("d3.span(-10.0, 10.0)") != std::string::npos);
    CHECK(all.find("d3.span(40.0, 60.0)") != std::string::npos);
    auto built = Build(effect, "surface");
    built->Run(120, 1.0f / 60.0f);
    RequireClean(*built);
    // Half of 30 a second for half a second, and two of the four the target asks.
    const std::size_t alive = built->Alive(kParticles);
    CHECK(alive >= 6);
    CHECK(alive <= 9);
}

// R7 (D3_CORN_EXPORT_PLAN.md): a real actor exported, and every effect on an
// attachment checked where it plays. Rigid in two ways, at any pose: the
// effect is where Warcraft III puts the attachment, and the attachment is as
// far from its bone as their bind pivots are. A frame parked in the keys put
// both at twice the hardpoint's offset. WDX_TEST_D3_CORN_ACTOR picks the
// actor; skips without the install.
TEST_CASE("D3 CORN: an exported actor's effects ride their hardpoints", "[corn][d3corn][casc]") {
    namespace fs = std::filesystem;
    namespace mdx = whiteout::mdx;
    const char* chosen = std::getenv("WDX_TEST_D3_CORN_ACTOR");
    const std::string path = chosen != nullptr ? chosen : "Base/Actor/FallenShaman_A.acr";
    io::FileContentProvider provider;
    provider.SetGame(ProductId::D3);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(ContentRef::FromPath(path));
    if (!bytes)
        SKIP("no Diablo III install has " + path);
    io::D3SnoCache cache(&provider);
    const auto actor = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
    REQUIRE(actor);

    const fs::path dir = fs::temp_directory_path() /
                         ("d3_corn_place_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    MdxExportRequest request;
    request.subject.source = actor.get();
    request.subject.provider = &provider;
    request.subject.outPath = dir / "actor.mdx";
    request.subject.modelName = "actor";
    request.options.profile = whiteout::models::wem::ProfileId::Wc3Reforged;
    request.options.textures = false;
    request.options.particles = MdxParticles::PopcornFx;
    const MdxExportReport report = ExportModelAsMdx(request);
    REQUIRE(report.ok);

    mdx::Parser parser;
    const mdx::Model model = parser.parse(io::PathToUtf8(request.subject.outPath));
    REQUIRE(!model.sequences.empty());
    const io::MdxModelAdapter adapter(model);
    ClipRef clip;
    clip.sequence = 0;
    clip.timeMs = static_cast<i32>(model.sequences[0].intervalStart) + 250;
    PoseRequest pose = PoseRequest::OneClip(clip);
    pose.globalTimeMs = 250;
    pose.world = Matrix44f::identity();
    const FrameState frame = adapter.Evaluate(pose);

    const auto at = [](const Matrix44f& m) { return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]}; };
    const auto pivotOf = [&](u32 objectId) {
        return objectId < model.pivotPoints.size() ? model.pivotPoints[objectId] : Vector3f{0, 0, 0};
    };
    u32 checked = 0;
    for (const auto& state : frame.cornStates) {
        const mdx::CornEmitter& corn = model.cornEmitters[static_cast<std::size_t>(state.emitterId)];
        if (corn.node.name.rfind("D3FX_", 0) != 0)
            continue;
        for (std::size_t a = 0; a < model.attachments.size(); ++a) {
            const mdx::Attachment& hp = model.attachments[a];
            if (hp.node.objectId != corn.node.parentId)
                continue;
            INFO(corn.node.name << " on " << hp.node.name);
            const Vector3f attached = at(frame.attachmentStates[a].transform);
            const Vector3f effect = at(state.transform);
            CHECK((effect - attached).length() < 0.01f);
            const i32 bone = adapter.Hierarchy().ObjectIdToNodeIndex(static_cast<i32>(hp.node.parentId));
            if (bone >= 0 && static_cast<std::size_t>(bone) < frame.boneWorldMatrices.size()) {
                const Vector3f boneAt = whiteout::transform_point(
                    pivotOf(hp.node.parentId), frame.boneWorldMatrices[static_cast<std::size_t>(bone)]);
                const f32 bind = (pivotOf(hp.node.objectId) - pivotOf(hp.node.parentId)).length();
                CHECK(std::fabs((attached - boneAt).length() - bind) < 0.01f + 0.01f * bind);
            }
            ++checked;
        }
    }
    CHECK(checked > 0);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// §13: an actor an effect group spawns is its own `.mdx` beside the model,
// and an attachment on its hardpoint names it.
TEST_CASE("D3 CORN: an actor an effect spawns is a model its attachment names", "[corn][d3corn][casc]") {
    namespace fs = std::filesystem;
    namespace mdx = whiteout::mdx;
    const std::string path = "Base/Actor/caOut_Healthwell.acr";
    io::FileContentProvider provider;
    provider.SetGame(ProductId::D3);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(ContentRef::FromPath(path));
    if (!bytes)
        SKIP("no Diablo III install has " + path);
    io::D3SnoCache cache(&provider);
    const auto actor = io::D3ModelAdapter::LoadActor(ContentRef::FromPath(path), *bytes, cache, /*lazyClips=*/true);
    REQUIRE(actor);

    const fs::path dir = fs::temp_directory_path() /
                         ("d3_corn_child_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    MdxExportRequest request;
    request.subject.source = actor.get();
    request.subject.provider = &provider;
    request.subject.outPath = dir / "well.mdx";
    request.subject.modelName = "well";
    request.options.profile = whiteout::models::wem::ProfileId::Wc3Reforged;
    request.options.textures = false;
    request.options.particles = MdxParticles::PopcornFx;
    const MdxExportReport report = ExportModelAsMdx(request);
    REQUIRE(report.ok);

    mdx::Parser parser;
    const mdx::Model model = parser.parse(io::PathToUtf8(request.subject.outPath));
    u32 named = 0;
    for (const mdx::Attachment& attachment : model.attachments) {
        if (attachment.node.name.rfind("D3ACT_", 0) != 0)
            continue;
        INFO(attachment.path);
        CHECK(attachment.path.rfind("well_", 0) == 0);
        CHECK(fs::is_regular_file(dir / io::FsPathFromUtf8(attachment.path)));
        ++named;
    }
    CHECK(named > 0);
    std::error_code ec;
    fs::remove_all(dir, ec);
}
