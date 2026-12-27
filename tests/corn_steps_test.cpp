// A frame's effects run side by side (CornEffectsService::SetWorkers): what each
// simulates is the same, bit for bit, however many threads step them and in
// whatever order they are reached.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "corn_sim.h"
#include "numbering_device.h"

#include "export/m2_corn_emitters.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/corn_effects/corn_effects_emitter.h"
#include "renderer/corn_effects/corn_effects_service.h"

#include <whiteout/interfaces.h>
#include <whiteout/utils/simple_thread_pool.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer;
using corn_effects::CornEffectsEmitter;
using corn_effects::CornEffectsService;

namespace {

constexpr const char* kEffects[] = {"plane_world",       "plane_xy_spin", "plane_velocity_tail",
                                    "sphere_model_spin", "spline",        "sphere_tight_motion"};
constexpr u32 kFrames = 90;

std::string ReadText(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// The effects of `tests/data/m2_corn`, built. The first emits two hundred times
/// as many particles as there: one large effect among small ones.
const std::vector<std::string>& Built() {
    static const std::vector<std::string> built = [] {
        std::vector<std::string> out;
        for (const std::string name : kEffects) {
            std::vector<corn_sim::BundleFile> files;
            for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(WDX_M2_CORN_GOLDENS) / name)) {
                std::string text = ReadText(entry.path());
                const std::string rate = "let w_amount : f32 = wow.emit_amount(w_rate";
                if (const auto at = text.find(rate); at != text.npos && name == kEffects[0])
                    text.insert(at + rate.size(), " * 200.0");
                files.emplace_back(name + ".cfxb/" + entry.path().filename().string(), std::move(text));
            }
            for (const CfxLibraryFile& lib : WowCfxLibrary())
                files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
            const corn_sim::Built effect = corn_sim::BuildBundle(files, name + ".cfxb");
            INFO(name << ": " << effect.log);
            REQUIRE(effect.ok);
            out.push_back(ReadText(effect.pkb));
        }
        return out;
    }();
    return built;
}

struct Run {
    std::vector<u64> digests; ///< Every emitter's, frame by frame.
    std::size_t issues = 0;
    std::size_t living = 0; ///< Particles, over all frames.
    std::size_t dying = 0;  ///< Instances living out beside a live one.
    u32 most = 0;           ///< Particles of one layer at once.
};

/// The same scene of effects, @p copies of each: every one in its own place,
/// turning and moving, with some switched off and on again on the way.
Run Play(::whiteout::interfaces::WorkerPool* workers, u32 copies) {
    tests::NumberingDevice device;
    assets::TextureAssetManager textures(device);
    assets::AssetManager assets(textures);
    assets.SetGfxDevice(&device);
    CornEffectsService service;
    service.SetGameToCornEffectsScale(0.01f);
    service.SetWorkers(workers);

    constexpr corn_effects::ActorId kModel = 1;
    const std::vector<std::string>& effects = Built();
    const i32 count = static_cast<i32>(effects.size() * copies);
    for (i32 e = 0; e < count; ++e) {
        const std::string path = std::string("fx/") + kEffects[e % effects.size()] + ".pkb";
        auto emitter = std::make_unique<CornEffectsEmitter>(assets, path, "Death=off", 0, true);
        emitter->SetFixedSeed(0x1000u + static_cast<u32>(e) * 7919u);
        service.AddCornEmitter(kModel, e, std::move(emitter));
    }
    for (std::size_t k = 0; k < effects.size(); ++k) {
        const std::span<const u8> bytes(reinterpret_cast<const u8*>(effects[k].data()), effects[k].size());
        REQUIRE(assets.ApplyPrepared(assets::AssetKind::Effect, assets::kSoleSubKind,
                                     std::string("fx/") + kEffects[k] + ".pkb", bytes));
    }
    assets.CommitPrepared();

    Run run;
    for (u32 f = 0; f < kFrames; ++f) {
        service.ForModelEmitters(kModel, [&](i32 e, CornEffectsEmitter& emitter) {
            const f32 a = 0.03f * static_cast<f32>(f) + static_cast<f32>(e);
            Matrix44f at = Matrix44f::identity();
            at.data[0][0] = at.data[1][1] = std::cos(a);
            at.data[0][1] = std::sin(a);
            at.data[1][0] = -std::sin(a);
            at.data[3][0] = 100.0f * static_cast<f32>(e) + 20.0f * std::cos(a);
            at.data[3][1] = 15.0f * std::sin(a);
            at.data[3][2] = 40.0f;
            emitter.SetModelToWorld(at);
            // Switched off, an effect lives out; back on, another starts beside it.
            emitter.SetCurrentAnimationName(e % 3 == 0 && f >= 40 && f < 44 ? "Death" : "Stand");
        });
        // An owner that is hidden and comes back far away starts its effects anew.
        service.SetOwningAgentVisibilityForModel(kModel, f < 60 || f > 63);
        service.Simulate(f % 11 == 10 ? 0.0f : 1.0f / 60.0f);
        run.living += static_cast<std::size_t>(service.TotalParticleCount());
        service.ForModelEmitters(kModel, [&](i32, CornEffectsEmitter& emitter) {
            run.digests.push_back(emitter.DigestCombined());
            run.dying += emitter.DyingCount();
            for (std::size_t layer = 0; layer < 3; ++layer)
                run.most = std::max(run.most, emitter.AliveCount(layer));
            run.issues += f + 1 == kFrames ? emitter.Issues().size() : 0;
        });
    }
    return run;
}

} // namespace

TEST_CASE("effects stepped side by side simulate what they do one after the other", "[corn][threads]") {
    // Of many effects each runs on one core; the one that is large among a few
    // shares its particles out.
    const u32 copies = GENERATE(8u, 1u);
    const Run alone = Play(nullptr, copies);
    CHECK(alone.living > 10000);
    CHECK(alone.dying > 0);
    CHECK(alone.most > 500);

    ::whiteout::utils::SimpleThreadPool pool(6);
    for (int again = 0; again < 3; ++again) {
        const Run together = Play(&pool, copies);
        CHECK(together.living == alone.living);
        CHECK(together.dying == alone.dying);
        CHECK(together.issues == alone.issues);
        REQUIRE(together.digests == alone.digests);
    }
}

namespace {

/// An effect of @p count events announced by one root, each its own generate,
/// of which only the one `Game.SpeedMultiplier` names falls in the window: the
/// root an effect packed of a whole model's has.
std::string EventsBundle(u32 count) {
    std::string code = R"(layer w_root {
    properties {
        Events = [];
        NeedsEvolveOnDeath;
        sampler "EventStream" : EventStream = &w_sd0;
        attrib "__a_Game.SpeedMultiplier";
    }
)";
    for (u32 k = 0; k < count; ++k)
        code += "    event Signal" + std::to_string(k) + ";\n";
    code += R"(    root;
    init {
        needs {
            "w_seen" : f32;
            "w_acc" : i32x2;
        }
        self.invLife = 0.0;
        w_seen = 0.0;
        w_acc = #i32x2(0, 0);
    }
    evolve {
        needs {
            "EventStream" : samplerEventStreamC;
            "w_seen" : f32;
            "w_acc" : i32x2;
        }
        let w_n : f32 = Wc3.Attributes.SpeedMultiplier;
        let w_a : f32 = w_seen;
        let w_b : f32 = effect.age();
        let w_c : i32x2 = w_acc;
)";
    for (u32 k = 0; k < count; ++k) {
        const std::string n = std::to_string(k);
        code += "        let w_o" + n + " : f32 = select(abs(w_n - " + n + ".0) < 0.5, 0.0, 1000.0);\n" +
                "        let w_g" + n + " : i32x3 = EventStream.generate(w_c, w_a + w_o" + n + ", w_b + w_o" + n +
                ", 0.0, scene.dt);\n" + "        let w_k" + n + " : i32 = Signal" + n + ".initPayload(" + n +
                ", w_g" + n + ");\n" + "        Signal" + n + ".kick(w_k" + n + ");\n";
    }
    code += "        w_seen = w_b;\n    }\n}\n";
    for (u32 k = 0; k < count; ++k)
        code += "\nlayer w_dot" + std::to_string(k) + " {\n    root;\n    init {\n        self.invLife = 0.0;\n    }\n}\n";
    return code;
}

} // namespace

TEST_CASE("a root announces as many events as its effect has", "[corn]") {
    constexpr u32 kEvents = 100;
    std::string effect = R"(header {
    format = "cfx/1";
    cfx_version = 100;
    family = Warcraft3;
    LayerGraphCompileCache = &graph;
    AttributeFlatList = &attrs;
}
attributes {
    "Game.SpeedMultiplier" : f32 {
        default = (0.0, 0, 0, 0);
    }
}
graph {
    coordsys = (1, 5, 3, 1);
    spawn &w_root;
)";
    for (u32 k = 0; k < kEvents; ++k)
        effect += "    &w_root emits \"Signal" + std::to_string(k) + "\" -> &w_dot" + std::to_string(k) + ";\n";
    effect += "    entry;\n    entry \"Root\" fires &w_root.\"Signal0\";\n}\n";
    const corn_sim::Built built = corn_sim::BuildBundle(
        {{"events.cfxb/code.cfx", EventsBundle(kEvents)},
         {"events.cfxb/effect.cfx", effect},
         {"events.cfxb/samplers.cfx", "sampler w_sd0 : EventStream {\n    Times = [0];\n}\n"}},
        "events.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);

    for (const u32 row : {0u, 14u, 15u, 16u, 63u, 99u, 100u}) {
        std::string error;
        const auto played = corn_sim::Effect::Load(built.pkb, error);
        INFO("row " << row << " " << error);
        REQUIRE(played);
        REQUIRE(played->LayerCount() == kEvents + 1);
        played->SetAttribute("Game.SpeedMultiplier", {static_cast<f32>(row), 0.0f, 0.0f, 0.0f});
        played->Run(5, 1.0f / 60.0f);
        CHECK(played->Issues().empty());
        // Layer 0 is the root; what it announces lives on.
        for (u32 k = 0; k < kEvents; ++k) {
            INFO("event " << k);
            CHECK(played->Alive(k + 1) == (k == row ? 1u : 0u));
        }
    }
}
