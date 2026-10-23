// ============================================================================
// StarCraft II's physics against the editor's, over the installs
// (EDIT_MODE_SC2_PHYSICS_PLAN.md S8a, S8b, export bake). Hidden, by hand:
//
//  - `[.sc2-switch-parity]`: for every shipped .m3 with a sampled
//    `dynamicState` or an *Inherit* body, each of its own clips at 30 Hz: the
//    switch rule's `active` on the WEM import is what `Sc2PhysicsStage`
//    publishes into `physicsBodyDynamic` on the original file.
//  - `[.sc2-stage-pause]`: the stages a host pauses come back from their bones,
//    and the cloth takes a host's wind, and nothing when it has none.
//  - `[.sc2-export-bake]`: an export's bake (`wem::BakeForExport`) on each
//    model with physics, against the game's stages: which bodies each moves
//    off the animation, clip by clip, and which cloths it keys. With
//    WDX_SC2_PHYSICS_MDX set, the whole export to Warcraft III too.
//
// WDX_SC2_PHYSICS_GAME is `sc2` (the default) or `heroes`; _LIMIT caps the
// models read, _FILTER keeps paths containing it, _SHARD (`i/n`) reads every
// n-th from the i-th.
// ============================================================================

#include "export/pose_stage_physics.h"
#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "renderer/model/native_stages.h"
#include "renderer/profiles/sc2_heroes/sc2_cloth.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#include "renderer/profiles/sc2_heroes/sc2_native_stage.h"
#include "renderer/profiles/sc2_heroes/sc2_physics.h"
#include "whiteout/flakes/pose_stage.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/switches.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace sc2 = ::whiteout::flakes::renderer::profiles::sc2_heroes;
using renderer::animation::IPoseStage;
using renderer::animation::PoseStageContext;
using renderer::animation::PoseStageList;
using renderer::model::FrameState;

namespace {

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// The game's `.m3` files, as the carry census lists them.
struct Storage {
    io::FileContentProvider provider;
    bool heroes = false;
    std::vector<std::string> paths;

    bool Open() {
        heroes = Lower(Env("WDX_SC2_PHYSICS_GAME")) == "heroes";
        provider.SetGame(ProductId::Sc2);
        const std::string root = heroes ? provider.HotsPath() : provider.GamePath(ProductId::Sc2);
        if (root.empty())
            return false;
        provider.SetInstallPath(root);
        provider.SetHotsInstallPath(root);
        if (!provider.HasCasc())
            return false;
        const u32 limit = Env("WDX_SC2_PHYSICS_LIMIT").empty() ? ~0u : std::atoi(Env("WDX_SC2_PHYSICS_LIMIT").c_str());
        const std::string filter = Lower(Env("WDX_SC2_PHYSICS_FILTER"));
        u32 shard = 0, shards = 1;
        if (const std::string named = Env("WDX_SC2_PHYSICS_SHARD"); !named.empty())
            std::sscanf(named.c_str(), "%u/%u", &shard, &shards);
        shards = std::max(shards, 1u);
        u32 candidate = 0;
        for (const std::string& path : provider.ListFiles("", true)) {
            const std::string lower = Lower(path);
            if (lower.size() < 3 || lower.compare(lower.size() - 3, 3, ".m3") != 0 ||
                (!filter.empty() && lower.find(filter) == std::string::npos))
                continue;
            if (candidate++ % shards == shard && paths.size() < limit)
                paths.push_back(path);
        }
        return true;
    }

    bool Read(const std::string& path, m3::Model& out) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->size() < 16)
            return false;
        m3::Parser parser;
        out = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        return out.getVersion() > 0;
    }
};

bool Sampled(const m3::RigidBody& rb) {
    return (rb.dynamicState.flags & 0x2u) != 0u;
}

bool Inherits(const m3::RigidBody& rb) {
    return (static_cast<u32>(rb.flags) & 0x40u) != 0u;
}

/// The stage of @p kind among @p stages, or null.
sc2::INativeStage* NativeOf(PoseStageList& stages, renderer::model::NativeStage kind, IPoseStage** as = nullptr) {
    for (auto& stage : stages)
        if (auto* native = dynamic_cast<sc2::INativeStage*>(stage.get()); native && native->Kind() == kind) {
            if (as)
                *as = stage.get();
            return native;
        }
    return nullptr;
}

Vector3f Origin(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

} // namespace

TEST_CASE("the switch rule reads every shipped body as StarCraft II does", "[.sc2-switch-parity]") {
    Storage storage;
    REQUIRE(storage.Open());
    const wem::ProfileId profile = storage.heroes ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
    const wem::M3Converter converter;
    u32 models = 0, clips = 0, frames = 0, compared = 0, missing = 0, mismatched = 0, atEnd = 0, looped = 0;
    // WDX_SC2_PHYSICS_SHOW: rows printed a model (3).
    const u32 shown = Env("WDX_SC2_PHYSICS_SHOW").empty() ? 3u : std::atoi(Env("WDX_SC2_PHYSICS_SHOW").c_str());
    std::map<std::string, u32> byModel;
    for (const std::string& path : storage.paths) {
        m3::Model original;
        if (!storage.Read(path, original) || original.rigidBodies.empty())
            continue;
        if (std::none_of(original.rigidBodies.begin(), original.rigidBodies.end(),
                         [](const m3::RigidBody& rb) { return Sampled(rb) || Inherits(rb); }))
            continue;
        wem::Result<wem::Document> imported = converter.fromM3(original, profile);
        if (!imported.ok() || imported.value->models.empty())
            continue;
        const wem::Document& document = *imported.value;
        if (document.models[0].physics.bodies.size() != original.rigidBodies.size()) {
            std::printf("[parity] %s: %zu bodies imported of %zu\n", path.c_str(),
                        document.models[0].physics.bodies.size(), original.rigidBodies.size());
            continue;
        }
        // The game's actor drops a death model whole, which its stage alone never does.
        if (wem::IsDeathModel(document, 0))
            continue;
        ++models;
        // The bodies the stage links: the first on each bone, StarCraft II's.
        const std::size_t boneCount = original.bones.size();
        std::vector<u8> linked(original.rigidBodies.size(), 0);
        std::vector<u8> taken(boneCount, 0);
        for (std::size_t b = 0; b < original.rigidBodies.size(); ++b) {
            const std::size_t bone = original.rigidBodies[b].parentBoneIndex;
            if (bone < boneCount && taken[bone] == 0) {
                taken[bone] = 1;
                linked[b] = 1;
            }
        }
        const io::M3ModelAdapter adapter(original);
        const auto skeleton = const_cast<io::M3ModelAdapter&>(adapter).GetSkeleton();
        PoseStageContext ctx;
        ctx.nodeParents = skeleton.nodeParents;
        ctx.frameDtMs = 33;
        const auto sequences = adapter.GetSequences();
        for (std::size_t s = 0; s < sequences.size(); ++s) {
            // By name, to the file string's terminator the adapter keeps.
            const u32 clip = wem::FindClipNamed(document, 0, std::string(sequences[s].name.c_str()));
            if (clip == wem::kInvalidIndex) {
                if (++missing <= 5) {
                    std::string names;
                    for (const wem::Clip& c : document.clips)
                        names += " '" + c.name + "'";
                    std::printf("[parity] %s: no clip '%s' among%s\n", path.c_str(), sequences[s].name.c_str(),
                                names.c_str());
                }
                continue;
            }
            ++clips;
            // A fresh stage each clip, as a reader starts each with no last step.
            std::unique_ptr<IPoseStage> stage = sc2::CreateSc2PhysicsStage(original);
            const wem::SwitchReader reader(document, 0, clip, wem::SwitchScope::Clip);
            std::vector<wem::BodySwitch> previous, now;
            const i32 span = std::max(1, sequences[s].endMs - sequences[s].startMs);
            for (i32 t = 0; t <= span; t += 33) {
                ClipRef at;
                at.sequence = static_cast<i32>(s);
                at.timeMs = t;
                at.elapsedMs = t;
                FrameState fs = adapter.Evaluate(PoseRequest::OneClip(at));
                const std::vector<u8> sampled = fs.physicsBodyDynamic;
                if (stage)
                    stage->Run(fs, ctx);
                reader.read(static_cast<f32>(t) / 1000.0f, previous, now);
                ++frames;
                for (std::size_t b = 0; b < original.rigidBodies.size() && b < now.size(); ++b) {
                    if (linked[b] == 0)
                        continue;
                    // No stage means no body ever goes dynamic.
                    const bool game = stage && b < fs.physicsBodyDynamic.size() && fs.physicsBodyDynamic[b] != 0;
                    ++compared;
                    if (game != now[b].active) {
                        if (++byModel[path] <= shown)
                            std::printf("[parity] %s %s t=%dms body %zu: game %d (keyed %d), rule %d (why %d)\n",
                                        path.c_str(), sequences[s].name.c_str(), t, b, game ? 1 : 0,
                                        b < sampled.size() ? sampled[b] : -1, now[b].active ? 1 : 0,
                                        static_cast<int>(now[b].why));
                        ++mismatched;
                        // The adapter wraps a looping clip's track at its own
                        // last key, and at the clip's end reads its start.
                        atEnd += t + 33 > span ? 1u : 0u;
                        looped += sequences[s].nonLooping ? 0u : 1u;
                    }
                }
                previous = now;
            }
        }
    }
    std::printf("[parity] %s: %u models, %u clips (%u unnamed), %u frames, %u body reads, %u differ in %zu models "
                "(%u on a clip's last frame, %u in a looping clip)\n",
                storage.heroes ? "heroes" : "sc2", models, clips, missing, frames, compared, mismatched,
                byModel.size(), atEnd, looped);
    CHECK(models > 0);
    CHECK(mismatched == 0);
}

TEST_CASE("a paused StarCraft II stage comes back from its bones", "[.sc2-stage-pause]") {
    Storage storage;
    REQUIRE(storage.Open());
    // The first model whose every body is on from its first frame, unkeyed,
    // and jointed: a ragdoll the game drops whole, with nothing to hold it.
    m3::Model model;
    std::string found;
    for (const std::string& path : storage.paths) {
        m3::Model candidate;
        if (!storage.Read(path, candidate) || candidate.physicsJoints.empty())
            continue;
        const bool alwaysOn = std::all_of(candidate.rigidBodies.begin(), candidate.rigidBodies.end(), [](const m3::RigidBody& rb) {
            return !Sampled(rb) && !Inherits(rb) && rb.dynamicState.initValue != 0 &&
                   !(rb.getVersion() >= 3 && rb.simulationType == 2) && !rb.rigidBodyShape.empty();
        });
        if (alwaysOn) {
            model = std::move(candidate);
            found = path;
            break;
        }
    }
    REQUIRE_FALSE(found.empty());
    INFO("model " << found);
    const io::M3ModelAdapter adapter(model);
    const auto skeleton = const_cast<io::M3ModelAdapter&>(adapter).GetSkeleton();
    PoseStageList stages;
    adapter.CreatePoseStages(stages);
    IPoseStage* rigid = nullptr;
    sc2::INativeStage* native = NativeOf(stages, renderer::model::NativeStage::Rigid, &rigid);
    REQUIRE(native != nullptr);
    PoseStageContext ctx;
    ctx.nodeParents = skeleton.nodeParents;
    ctx.frameDtMs = 16;
    const FrameState rest = adapter.Evaluate(PoseRequest());

    // Each 16 ms frame banks under a 60 Hz step: the first frame after a
    // build or a reseed steps nothing, the next steps once.
    const auto speedOff = [&](IPoseStage& stage, const FrameState& from) {
        FrameState next = rest;
        stage.Run(next, ctx);
        f32 fastest = 0.0f;
        for (const auto& claim : stage.Claims())
            fastest = std::max(fastest, (Origin(next.boneWorldMatrices[claim.node]) -
                                         Origin(from.boneWorldMatrices[claim.node])).length() /
                                            (static_cast<f32>(ctx.frameDtMs) * 0.001f));
        return fastest;
    };
    // What a stage made afresh does on its first step: the bar a resumed one
    // is held to, since a reseed is that stage's creation again.
    f32 fresh = 0.0f;
    {
        PoseStageList again;
        adapter.CreatePoseStages(again);
        IPoseStage* made = nullptr;
        REQUIRE(NativeOf(again, renderer::model::NativeStage::Rigid, &made) != nullptr);
        FrameState built = rest;
        made->Run(built, ctx);
        built = rest;
        made->Run(built, ctx);
        fresh = speedOff(*made, built);
    }

    // Two seconds unpaused: the dropped bodies leave their bones.
    FrameState fs;
    for (int frame = 0; frame < 120; ++frame) {
        fs = rest;
        rigid->Run(fs, ctx);
    }
    std::vector<i32> moving;
    for (const auto& claim : rigid->Claims())
        moving.push_back(claim.node);
    REQUIRE_FALSE(moving.empty());
    f32 away = 0.0f;
    for (const i32 bone : moving)
        away = std::max(away, (Origin(fs.boneWorldMatrices[bone]) - Origin(rest.boneWorldMatrices[bone])).length());
    CHECK(away > 1e-3f);

    // Paused, the stage does not run; resumed, it starts from the bones.
    native->Reseed();
    fs = rest;
    rigid->Run(fs, ctx);
    f32 worst = 0.0f;
    for (const i32 bone : moving)
        worst = std::max(worst, (Origin(fs.boneWorldMatrices[bone]) - Origin(rest.boneWorldMatrices[bone])).length());
    CHECK(worst < 1e-4f);
    // And moves off them as a stage made afresh does, nothing it held carried.
    const f32 resumed = speedOff(*rigid, fs);
    INFO("first step: fresh " << fresh << ", resumed " << resumed);
    CHECK(resumed <= fresh * 1.25f + 0.25f);
}

TEST_CASE("a StarCraft II cape takes a host's wind, and nothing when it has none", "[.sc2-stage-pause]") {
    Storage storage;
    REQUIRE(storage.Open());
    m3::Model model;
    std::string found;
    for (const std::string& path : storage.paths) {
        m3::Model candidate;
        if (!storage.Read(path, candidate))
            continue;
        // On where nothing keys it, so it simulates at rest.
        const bool windy = std::any_of(candidate.clothPhysics.begin(), candidate.clothPhysics.end(), [](const m3::ClothPhysics& c) {
            return !c.simEnabled.empty() && c.windScale > 0.0f && c.active.initValue != 0;
        });
        if (windy && !sc2::Sc2BuildCloth(candidate).pieces.empty()) {
            model = std::move(candidate);
            found = path;
            break;
        }
    }
    REQUIRE_FALSE(found.empty());
    INFO("model " << found);
    const io::M3ModelAdapter adapter(model);
    const auto skeleton = const_cast<io::M3ModelAdapter&>(adapter).GetSkeleton();
    PoseStageContext ctx;
    ctx.nodeParents = skeleton.nodeParents;
    ctx.frameDtMs = 16;
    const FrameState rest = adapter.Evaluate(PoseRequest());
    const std::size_t bones = model.bones.size();

    // Three runs of one second: never handed a world, handed none each frame,
    // and blown across.
    renderer::model::HostClothWorld wind;
    wind.set = true;
    // Across every axis: air along a banner's plane pushes nothing.
    wind.wind = Vector3f{7.0f, 9.0f, 2.0f};
    const auto run = [&](int mode) {
        PoseStageList stages;
        adapter.CreatePoseStages(stages);
        IPoseStage* cloth = nullptr;
        sc2::INativeStage* native = NativeOf(stages, renderer::model::NativeStage::Cloth, &cloth);
        REQUIRE(native != nullptr);
        FrameState fs;
        for (int frame = 0; frame < 60; ++frame) {
            fs = rest;
            if (mode == 1)
                native->SetHostWorld(nullptr);
            if (mode == 2)
                native->SetHostWorld(&wind);
            cloth->Run(fs, ctx);
        }
        return std::vector<Matrix44f>(fs.boneWorldMatrices.begin() + static_cast<std::ptrdiff_t>(bones),
                                      fs.boneWorldMatrices.end());
    };
    const std::vector<Matrix44f> alone = run(0), none = run(1), blown = run(2);
    REQUIRE(alone.size() == none.size());
    CHECK(std::memcmp(alone.data(), none.data(), alone.size() * sizeof(Matrix44f)) == 0);
    f32 moved = 0.0f;
    for (std::size_t k = 0; k < alone.size() && k < blown.size(); ++k)
        moved = std::max(moved, (Origin(blown[k]) - Origin(alone[k])).length());
    CHECK(moved > 1e-3f);
}

TEST_CASE("an export bakes a StarCraft II model's physics where the game moves it", "[.sc2-export-bake]") {
    Storage storage;
    REQUIRE(storage.Open());
    const wem::ProfileId profile = storage.heroes ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
    renderer::profiles::sc2_heroes::Sc2ModelCatalog catalog;
    catalog.SetContentProvider(&storage.provider);
    catalog.Prewarm();
    // Per body and clip, whether the game's stage and the bake move it off its
    // animation (by more than 1% of the skeleton's size), as the two disagree
    // in the step but not in where things fall.
    u32 figures = 0, clips = 0, bakedClips = 0, both = 0, gameOnly = 0, bakeOnly = 0, neither = 0;
    u32 cloths = 0, clothsBaked = 0, clothClips = 0, mdxFailed = 0;
    // WDX_SC2_PHYSICS_SHOW: the rows where the two disagree printed (0).
    const u32 shown = Env("WDX_SC2_PHYSICS_SHOW").empty() ? 0u : std::atoi(Env("WDX_SC2_PHYSICS_SHOW").c_str());
    u32 shownRows = 0;
    for (const std::string& path : storage.paths) {
        m3::Model original;
        if (!storage.Read(path, original))
            continue;
        const bool rigid = std::any_of(original.rigidBodies.begin(), original.rigidBodies.end(), [](const m3::RigidBody& rb) {
            return !rb.rigidBodyShape.empty() && !(rb.getVersion() >= 3 && rb.simulationType == 2);
        });
        if (!rigid && original.clothPhysics.empty())
            continue;
        io::M3ModelAdapter adapter(original);
        io::WemExportOptions options;
        options.m3Profile = profile;
        // The animation files the game data names, as the viewer attaches them.
        catalog.Apply(adapter, ContentRef::FromPath(path));
        const auto began = std::chrono::steady_clock::now();
        io::WemExportResult exported = io::ExportModelToWem(adapter, &storage.provider, options);
        const f64 importMs = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - began).count();
        if (!exported.ok() || !exported.document || exported.document->models.empty())
            continue;
        const wem::Document& document = *exported.document;
        ++figures;
        const std::vector<u32> unbaked = wem::UnbakedPhysicsClips(document);
        wem::Document baked = document;
        wem::Diagnostics out;
        const u32 count = wem::BakeForExport(baked, &StagePhysics::OwnBakeHooks, {}, out, &unbaked);
        bakedClips += count;
        const wem::Model& model = document.models[0];
        cloths += static_cast<u32>(model.physics.cloths.size());
        u32 driven = 0;
        for (const wem::Cloth& cloth : baked.models[0].physics.cloths)
            driven += wem::FindClothDriverChannel(baked.models[0], cloth.id, 0, wem::Channel::ClothDriverTranslation) !=
                              wem::kInvalidIndex
                          ? 1u
                          : 0u;
        clothsBaked += driven;
        // WDX_SC2_PHYSICS_MDX: the whole export to Warcraft III with Bake
        // physics on, as Export to MDX runs it on the converted model.
        if (!Env("WDX_SC2_PHYSICS_MDX").empty()) {
            StagePhysics stages;
            const wem::StageHooks hooks = stages.Hooks();
            io::MdxExportOptions mdx;
            mdx.stageHooks = &hooks;
            mdx.bakePhysics = true;
            mdx.bakeHooksFor = &StagePhysics::OwnBakeHooks;
            const io::MdxExportResult written = io::ConvertWemToMdx(document, mdx);
            usize errors = 0, asBones = 0;
            for (const wem::Diagnostic& d : written.diagnostics.all()) {
                errors += d.severity == wem::Severity::Error ? 1u : 0u;
                asBones += d.message.find("bones made from its drivers") != std::string::npos ? 1u : 0u;
            }
            std::printf("[export-bake] %s: .mdx %s%s, %zu bones, %zu cloths as bones, %zu errors\n", path.c_str(),
                        written.ok() ? "written" : "FAILED: ", written.error.c_str(),
                        written.ok() ? written.model->bones.size() : usize{0}, asBones, errors);
            mdxFailed += written.ok() ? 0u : 1u;
        }

        f32 size = 0.0f;
        const auto skeleton = adapter.GetSkeleton();
        PoseStageContext ctx;
        ctx.nodeParents = skeleton.nodeParents;
        ctx.frameDtMs = 33;
        const FrameState rest = adapter.Evaluate(PoseRequest());
        for (std::size_t i = 0; i < original.bones.size(); ++i)
            for (std::size_t j = i + 1; j < original.bones.size(); j += 7)
                size = std::max(size, (Origin(rest.boneWorldMatrices[i]) - Origin(rest.boneWorldMatrices[j])).length());
        const f32 moves = std::max(size * 0.01f, 1e-3f);

        const wem::Animator before(document, 0), after(baked, 0);
        const auto sequences = adapter.GetSequences();
        u32 modelBoth = 0, modelGame = 0, modelBake = 0;
        for (std::size_t s = 0; s < sequences.size(); ++s) {
            const u32 clip = wem::FindClipNamed(document, 0, std::string(sequences[s].name.c_str()));
            if (clip == wem::kInvalidIndex)
                continue;
            ++clips;
            const bool inSet = std::find(unbaked.begin(), unbaked.end(), clip) != unbaked.end();
            clothClips += inSet && !model.physics.cloths.empty() ? 1u : 0u;
            std::unique_ptr<IPoseStage> stage = sc2::CreateSc2PhysicsStage(original);
            const std::size_t bodies = std::min(original.rigidBodies.size(), model.physics.bodies.size());
            std::vector<f32> game(bodies, 0.0f), bake(bodies, 0.0f);
            const i32 span = std::max(1, sequences[s].endMs - sequences[s].startMs);
            for (i32 t = 0; t <= span; t += 33) {
                ClipRef at;
                at.sequence = static_cast<i32>(s);
                at.timeMs = t;
                at.elapsedMs = t;
                FrameState fs = adapter.Evaluate(PoseRequest::OneClip(at));
                const FrameState animated = fs;
                if (stage)
                    stage->Run(fs, ctx);
                wem::Mix mix;
                mix.plays.push_back(wem::Play{clip, static_cast<f32>(t) / 1000.0f, 1.0f, false});
                mix.globals = false;
                wem::Pose from, to;
                before.evaluate(mix, from);
                after.evaluate(mix, to);
                for (std::size_t b = 0; b < bodies; ++b) {
                    const u32 bone = original.rigidBodies[b].parentBoneIndex;
                    if (bone < fs.boneWorldMatrices.size())
                        game[b] = std::max(game[b], (Origin(fs.boneWorldMatrices[bone]) -
                                                     Origin(animated.boneWorldMatrices[bone])).length());
                    const u32 node = model.physics.bodies[b].node;
                    if (node < from.frame.size() && node < to.frame.size())
                        bake[b] = std::max(bake[b], (Origin(to.frame[node]) - Origin(from.frame[node])).length());
                }
            }
            for (std::size_t b = 0; b < bodies; ++b) {
                const bool g = game[b] > moves, k = bake[b] > moves;
                if (g != k && shownRows++ < shown)
                    std::printf("[export-bake] %s %s body %zu: the game moves it %.4f, the bake %.4f (1%% is %.4f)\n",
                                path.c_str(), sequences[s].name.c_str(), b, game[b], bake[b], moves);
                both += g && k;
                gameOnly += g && !k;
                bakeOnly += k && !g;
                neither += !g && !k;
                modelBoth += g && k;
                modelGame += g && !k;
                modelBake += k && !g;
            }
        }
        std::printf("[export-bake] %s (imported in %.0f ms): %zu clips, %zu in the bake set, %u baked; bodies moving "
                    "in both %u, the game only %u, the bake only %u; %zu cloths, %u keyed\n",
                    path.c_str(), importMs, document.clips.size(), unbaked.size(), count, modelBoth, modelGame,
                    modelBake, model.physics.cloths.size(), driven);
    }
    std::printf("[export-bake] %s: %u models, %u clips, %u baked; body-clips moving in both %u, the game only %u, the "
                "bake only %u, neither %u; %u cloths, %u keyed by the bake, %u clips with a cloth in the set\n",
                storage.heroes ? "heroes" : "sc2", figures, clips, bakedClips, both, gameOnly, bakeOnly, neither, cloths,
                clothsBaked, clothClips);
    CHECK(figures > 0);
    CHECK(mdxFailed == 0);
}
