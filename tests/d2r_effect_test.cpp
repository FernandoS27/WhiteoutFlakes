// ============================================================================
// Diablo II Resurrected effects in cornflakes.
//
// D2R ships its effects as `.particles`: PopcornFX 2.9.5 baked effects, the
// same runtime and container as Warcraft III's `.pkb`. These read them from
// the installed game and run them headless.
//
// `[install]`: reads the install through CASC. Without one it skips, and
// skipped is not passed. The hidden cases (`[.d2r-fx-probe]`, `-sweep`,
// `-census`, `-fields`) print what a sample, or every effect, does;
// `[.d2r-dump]` writes one file of the install to disk.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "corn_sim.h"

#include <cornflakes/asset/object_accessors.hpp>
#include <cornflakes/interface/asset/pkb_reader.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/vm/cbem_interpreter.hpp>
#include <whiteout/models/d2r/animation.h>
#include <whiteout/models/d2r/parser.h>
#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_paths.h"
#include "io/file_content_provider.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cctype>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::io::FileContentProvider;
namespace corn_sim = ::whiteout::flakes::corn_sim;

namespace {

std::unique_ptr<FileContentProvider> OpenInstall() {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D2r);
    if (root.empty())
        return nullptr;
    auto reader = std::make_unique<FileContentProvider>();
    reader->SetGame(ProductId::D2r);
    reader->SetInstallPath(root);
    return reader;
}

// D2R's effects run in PopcornFX's Y-up frame; @p yUp false runs one as
// Warcraft III's would be.
std::unique_ptr<corn_sim::Effect> LoadEffect(FileContentProvider& reader, const std::string& path,
                                             std::string& error, bool yUp = true) {
    const auto bytes = reader.ReadFile(::whiteout::flakes::io::D2rCascPath(path));
    if (!bytes || bytes->empty()) {
        error = "not shipped";
        return nullptr;
    }
    return corn_sim::Effect::LoadBytes(std::as_bytes(std::span<const unsigned char>(*bytes)), path, error, yUp);
}

// The first live particle's value of the renderer input a material names.
std::optional<corn_sim::Lanes> InputValue(const corn_sim::Effect& effect, std::size_t layer, std::string_view name) {
    for (const auto& in : effect.Inputs(layer)) {
        if (in.additional != name)
            continue;
        const auto values = effect.Field(layer, in.field);
        if (!values.empty())
            return values[0];
    }
    return std::nullopt;
}

bool Stubbed(const corn_sim::Effect& effect, std::string_view function) {
    return std::any_of(effect.Issues().begin(), effect.Issues().end(),
                       [&](const std::string& issue) { return issue.find(function) != std::string::npos; });
}

corn_sim::Lanes IntLanes(int value) {
    float bits = 0.0f;
    std::memcpy(&bits, &value, sizeof(bits));
    return {bits, 0, 0, 0};
}

constexpr float kTick = 1.0f / 30.0f;

} // namespace

TEST_CASE("D2R effects run as the game runs them", "[install]") {
    auto reader = OpenInstall();
    if (!reader)
        SKIP("no Diablo II Resurrected install");
    std::string error;

    SECTION("Tyrael's wings show while he stands, with their material's constants") {
        for (const int mode : {1, 0}) {
            auto wings =
                LoadEffect(*reader, "data/hd/vfx/particles/character/npc/tyrael1/vfx_tyrael_wings.particles", error);
            REQUIRE(wings);
            // The unit's mode: 1 is neutral (NU), 0 death (DT).
            wings->SetAttribute("MonsterState", IntLanes(mode));
            wings->Run(30, kTick);
            CHECK(wings->Issues().empty());
            REQUIRE(wings->LayerCount() >= 2);
            CHECK(wings->Alive(1) == 1);
            const auto color = InputValue(*wings, 1, "Color.Color");
            REQUIRE(color);
            CHECK((*color)[3] == (mode == 1 ? 1.0f : 0.0f));
            // Constant fields, read from the layer's ConstantData.
            CHECK(InputValue(*wings, 1, "Blend.BlendContribution").value_or(corn_sim::Lanes{})[0] == 1.25f);
            CHECK(InputValue(*wings, 1, "Exposure.ExposureMultiplier").value_or(corn_sim::Lanes{})[0] == 1.5f);
        }
    }

    SECTION("the fallen's skill is one burst, its ring flat on the Y-up ground") {
        auto skill =
            LoadEffect(*reader, "data/hd/vfx/particles/character/enemy/fallen1/skill1/vfx_fallen_skill1.particles", error);
        REQUIRE(skill);
        skill->Run(10, kTick);
        std::size_t ring = 0;
        float highest = -1e9f;
        for (std::size_t l = 0; l < skill->LayerCount(); ++l) {
            if (skill->Spawned(l) > skill->Spawned(ring))
                ring = l;
            std::array<float, 3> lo{}, hi{};
            if (skill->Spread(l, lo, hi))
                highest = std::max(highest, hi[1]);
        }
        std::array<float, 3> lo{}, hi{};
        REQUIRE(skill->Spread(ring, lo, hi));
        CHECK(hi[0] - lo[0] > 4.0f);
        CHECK(hi[2] - lo[2] > 4.0f);
        CHECK(hi[1] - lo[1] < 1.0f);
        // Its sparks rise along +Y.
        CHECK(highest > 2.0f);
        // Its spawners' lives are constants (1/0 s): one burst, then nothing.
        skill->Run(80, kTick);
        std::size_t alive = 0;
        for (std::size_t l = 1; l < skill->LayerCount(); ++l)
            alive += skill->Alive(l);
        CHECK(alive == 0);
        CHECK_FALSE(Stubbed(*skill, "lodQueryPoint"));
    }

    SECTION("a flame sword burns along its blade, the frame's +Y") {
        // Its shapes and axes are the Y-up frame's: run Z-up, it lies along Z.
        for (const bool yUp : {true, false}) {
            auto sword = LoadEffect(
                *reader, "data/hd/vfx/particles/character/enemy/ancientbarb1/vfx_ancientbarb1_flamesword.particles",
                error, yUp);
            REQUIRE(sword);
            sword->Run(20, kTick);
            std::array<float, 3> lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
            for (std::size_t l = 0; l < sword->LayerCount(); ++l) {
                std::array<float, 3> a{}, b{};
                if (sword->Alive(l) < 4 || !sword->Spread(l, a, b))
                    continue;
                for (int k = 0; k < 3; ++k) {
                    lo[k] = std::min(lo[k], a[k]);
                    hi[k] = std::max(hi[k], b[k]);
                }
            }
            const int along = yUp ? 1 : 2;
            CHECK(hi[along] - lo[along] > 1.0f);
            CHECK(hi[0] - lo[0] < 0.5f);
            CHECK(hi[3 - along] - lo[3 - along] < 0.5f);
        }
    }

    SECTION("the fire golem's head fire burns upward, with its noise, in time") {
        auto fire =
            LoadEffect(*reader, "data/hd/vfx/particles/character/enemy/firegolem/vfx_fire_golem_head_fire.particles", error);
        REQUIRE(fire);
        fire->SetAttribute("MonsterState", IntLanes(1));
        const auto t0 = std::chrono::steady_clock::now();
        fire->Run(60, kTick);
        // Its turbulence's octaves are a float: read as an int, 8 frames took 72 s.
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(10));
        CHECK_FALSE(Stubbed(*fire, "fast.noise"));
        bool rising = false;
        for (std::size_t l = 0; l < fire->LayerCount(); ++l) {
            std::array<float, 3> lo{}, hi{};
            rising = rising || (fire->Spread(l, lo, hi) && hi[1] > 1.0f && lo[1] > -0.5f);
        }
        CHECK(rising);
    }

    SECTION("an effect on the move reads how fast it goes") {
        // A dropped torch's embers take the torch's speed (`effect.velocity`),
        // the bone spear's trail its transform's (`dxformdt_l2w_f`).
        for (const char* path : {"data/hd/vfx/particles/items/misc/torch/vfx_item_misc_torch_dropped.particles",
                                 "data/hd/vfx/particles/missiles/bone_spear/vfx_bone_spear.particles"}) {
            auto effect = LoadEffect(*reader, path, error);
            REQUIRE(effect);
            float x = 0.0f;
            for (int f = 0; f < 45; ++f) {
                x += 3.0f * kTick;
                effect->SetEmitterPosition(x, 0.0f, 0.0f);
                effect->Tick(kTick);
            }
            CHECK_FALSE(Stubbed(*effect, "effect.velocity"));
            CHECK_FALSE(Stubbed(*effect, "dxformdt"));
            CHECK(effect->Issues().empty());
        }
    }

    SECTION("a light holds while its handle does, and fades in on a masked clock") {
        // The torch's light kills itself once `vvKillLightImmediate` says the
        // game dropped its handle; the fire golem's fades in by
        // `asfloat(asint(dt) & cond)`, which needs a true bool all ones.
        const auto lightPower = [&](const char* path) {
            auto effect = LoadEffect(*reader, path, error);
            REQUIRE(effect);
            effect->SetAttribute("MonsterState", IntLanes(1));
            effect->Run(30, kTick);
            for (std::size_t l = 0; l < effect->LayerCount(); ++l)
                if (effect->Alive(l) > 0)
                    if (const auto power = InputValue(*effect, l, "Light.Power"))
                        return (*power)[0];
            return -1.0f;
        };
        CHECK(lightPower("data/hd/vfx/particles/items/misc/torch/vfx_item_misc_torch_flame.particles") > 0.0f);
        CHECK(lightPower("data/hd/vfx/particles/character/enemy/firegolem/vfx_fire_golem_head_fire.particles") > 0.0f);
    }

    SECTION("a 2.9 shape reads its fields in D2R's order") {
        // Arcane Sanctuary's stars sample a volume ellipsoid by a random
        // context; read in another order its type was no shape at all.
        auto stars = LoadEffect(*reader, "data/hd/vfx/particles/env/act2/arcane/fx_stars.particles", error);
        REQUIRE(stars);
        stars->Run(10, kTick);
        CHECK(stars->Issues().empty());
    }
}

TEST_CASE("what a sample of D2R effects does", "[.d2r-fx-probe]") {
    auto reader = OpenInstall();
    if (!reader)
        SKIP("no Diablo II Resurrected install");
    std::vector<std::string> sample = {
        "data/hd/vfx/particles/character/npc/tyrael1/vfx_tyrael_wings.particles",
        "data/hd/vfx/particles/character/npc/tyrael1/vfx_tyrael_wings_shell.particles",
        "data/hd/vfx/particles/character/npc/tyrael1/vfx_tyrael_lights.particles",
        "data/hd/vfx/particles/character/enemy/fallen1/death/vfx_fallen_bloodarc.particles",
        "data/hd/vfx/particles/character/enemy/fallen1/skill1/vfx_fallen_skill1.particles",
        "data/hd/vfx/particles/character/enemy/fallen1/death/vfx_fallen_bloodspray.particles",
        "data/hd/vfx/particles/character/enemy/firegolem/vfx_fire_golem_head_fire.particles",
    };
    if (const char* only = std::getenv("D2R_FX_PATH"))
        sample = {only};
    for (const std::string& path : sample) {
        std::string error;
        auto effect = LoadEffect(*reader, path, error);
        std::printf("== %s\n", path.c_str());
        if (!effect) {
            std::printf("   FAILED: %s\n", error.c_str());
            continue;
        }
        // The unit's mode, as the game sends it: 1 is neutral (NU).
        if (const char* state = std::getenv("D2R_FX_STATE")) {
            const int mode = std::atoi(state);
            float bits = 0.0f;
            std::memcpy(&bits, &mode, sizeof(bits));
            effect->SetAttribute("MonsterState", {std::getenv("D2R_FX_STATE_FLOAT") ? float(mode) : bits, 0, 0, 0});
        }
        if (std::getenv("D2R_FX_COUNT")) {
            ::whiteout::cornflakes::vmResetFunctionCallCounts();
            ::whiteout::cornflakes::vmSetFunctionCallCounting(true);
            effect->Run(10, 1.0f / 30.0f);
            ::whiteout::cornflakes::vmSetFunctionCallCounting(false);
            for (const auto& [name, n] : ::whiteout::cornflakes::vmFunctionCallCounts())
                std::printf("   calls %10llu %s\n", static_cast<unsigned long long>(n), name.c_str());
        }
        for (int step = 0; step < 6; ++step) {
            const auto t0 = std::chrono::steady_clock::now();
            effect->Run(10, 1.0f / 30.0f);
            std::printf("   step %d: %.1f ms\n", step, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            for (std::size_t l = 0; l < effect->LayerCount(); ++l) {
                std::array<float, 3> lo{}, hi{};
                if (!effect->Spread(l, lo, hi))
                    continue;
                std::printf("   t=%.2f layer %zu: %zu in (%.2f %.2f %.2f)..(%.2f %.2f %.2f)\n", (step + 1) / 3.0, l,
                            effect->Alive(l), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
                for (const auto& in : effect->Inputs(l)) {
                    if (in.additional != "Color.Color" || effect->Alive(l) > 4)
                        continue;
                    const auto c = effect->Field(l, in.field);
                    if (!c.empty())
                        std::printf("      color (%.3f %.3f %.3f %.3f)\n", c[0][0], c[0][1], c[0][2], c[0][3]);
                }
                if (effect->Alive(l) > 10) {
                    const auto p = effect->Field(l, "0");
                    const auto v = effect->Field(l, "9");
                    const auto life = effect->LifeRatios(l);
                    if (!p.empty() && !v.empty() && !life.empty())
                        std::printf("      first: life %.3f p (%.3f %.3f %.3f) v (%.3f %.3f %.3f)\n", life[0], p[0][0],
                                    p[0][1], p[0][2], v[0][0], v[0][1], v[0][2]);
                }
            }
        }
        for (std::size_t l = 0; l < effect->LayerCount(); ++l) {
            std::printf("   layer %zu: alive %zu spawned %llu\n", l, effect->Alive(l),
                        static_cast<unsigned long long>(effect->Spawned(l)));
            for (const auto& r : effect->Renderers(l))
                std::printf("     renderer ribbon=%d lit=%d mode=%u diffuse=%s\n", r.ribbon, r.lit,
                            r.billboardingMode, r.diffuse.c_str());
            for (const auto& in : effect->Inputs(l)) {
                const auto values = effect->Field(l, in.field);
                std::string v;
                if (!values.empty())
                    for (int c = 0; c < 4; ++c)
                        v += std::to_string(values[0][c]) + " ";
                std::printf("     input r%u sem %u %-50s %s = %s\n", in.renderer, in.semantic, in.additional.c_str(),
                            in.field.c_str(), v.c_str());
            }
            std::string all;
            for (const auto& name : effect->FieldNames(l)) {
                const auto values = effect->Field(l, name);
                if (values.empty())
                    continue;
                char buf[128];
                std::snprintf(buf, sizeof(buf), " [%s]=%.3g,%.3g,%.3g,%.3g", name.c_str(), values.back()[0],
                              values.back()[1], values.back()[2], values.back()[3]);
                all += buf;
            }
            std::printf("     fields:%s\n", all.c_str());
        }
        for (const auto& issue : effect->Issues())
            std::printf("   issue: %s\n", issue.c_str());
    }
}

TEST_CASE("every D2R effect loads and runs", "[.d2r-fx-sweep]") {
    auto reader = OpenInstall();
    if (!reader)
        SKIP("no Diablo II Resurrected install");
    std::vector<std::string> paths;
    for (std::string p : reader->ListFiles("data:data/hd/vfx/particles", true)) {
        std::replace(p.begin(), p.end(), '\\', '/');
        if (p.size() > 10 && p.ends_with(".particles"))
            paths.push_back(p);
    }
    std::printf("%zu effects\n", paths.size());
    std::map<std::string, int> failures;
    std::map<std::string, int> issues;
    int loaded = 0, ran = 0, drew = 0;
    for (const std::string& path : paths) {
        // An effect slower than 0.5 s to load and run: D2R_FX_SLOW=1.
        const auto started = std::chrono::steady_clock::now();
        struct Report {
            const std::string& path;
            std::chrono::steady_clock::time_point started;
            ~Report() {
                const double ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
                if (ms > 500.0 && std::getenv("D2R_FX_SLOW"))
                    std::printf("SLOW %8.0f ms %s\n", ms, path.c_str());
            }
        } report{path, started};
        std::string error;
        auto effect = LoadEffect(*reader, path, error);
        if (!effect) {
            const auto bar = error.find(" | ");
            ++failures[error.substr(0, std::min<std::size_t>(error.size(), bar == std::string::npos ? 200 : bar + 120))];
            continue;
        }
        ++loaded;
        if (std::getenv("D2R_FX_LIGHTS"))
            effect->SetAttribute("MonsterState", IntLanes(1));
        effect->Run(60, 1.0f / 30.0f);
        bool any = false;
        for (std::size_t l = 0; l < effect->LayerCount(); ++l)
            any = any || effect->Spawned(l) > 0;
        ran += effect->Issues().empty() ? 1 : 0;
        drew += any ? 1 : 0;
        if (!any && std::getenv("D2R_FX_QUIET"))
            std::printf("QUIET %s\n", path.c_str());
        // The lights an effect holds after its 60 frames: D2R_FX_LIGHTS=1.
        if (std::getenv("D2R_FX_LIGHTS"))
            for (std::size_t l = 0; l < effect->LayerCount(); ++l)
                for (const auto& in : effect->Inputs(l))
                    if (in.additional == "Light.Power" && effect->Alive(l) > 0) {
                        const auto power = effect->Field(l, in.field);
                        std::optional<corn_sim::Lanes> color, range;
                        for (const auto& other : effect->Inputs(l)) {
                            if (other.additional == "Light.Color" && !effect->Field(l, other.field).empty())
                                color = effect->Field(l, other.field)[0];
                            if (other.additional == "LightAttenuation.Range" && !effect->Field(l, other.field).empty())
                                range = effect->Field(l, other.field)[0];
                        }
                        std::printf("LIGHT %s layer %zu alive %zu power %g color %g %g %g range %g\n", path.c_str(), l,
                                    effect->Alive(l), power.empty() ? -1.0f : power[0][0], color ? (*color)[0] : -1.0f,
                                    color ? (*color)[1] : -1.0f, color ? (*color)[2] : -1.0f, range ? (*range)[0] : -1.0f);
                    }
        for (const auto& issue : effect->Issues()) {
            ++issues[issue.substr(0, 160)];
            // Which effects hit an issue: D2R_FX_WHO=<part of its text>.
            if (const char* who = std::getenv("D2R_FX_WHO"); who && issue.find(who) != std::string::npos)
                std::printf("WHO %s: %s\n", path.c_str(), issue.substr(0, 120).c_str());
        }
    }
    std::printf("loaded %d, ran clean %d, spawned something %d\n", loaded, ran, drew);
    for (const auto& [k, n] : failures)
        std::printf("FAIL %4d %s\n", n, k.c_str());
    for (const auto& [k, n] : issues)
        std::printf("ISSUE %4d %s\n", n, k.c_str());
}

TEST_CASE("how long D2R effects' lights live", "[.d2r-fx-lights]") {
    auto reader = OpenInstall();
    if (!reader)
        SKIP("no Diablo II Resurrected install");
    std::vector<std::string> paths;
    const char* only = std::getenv("D2R_FX_PATH");
    for (std::string p : reader->ListFiles("data:data/hd/vfx/particles", true)) {
        std::replace(p.begin(), p.end(), '\\', '/');
        if (p.ends_with(".particles") && (!only || p.find(only) != std::string::npos))
            paths.push_back(p);
    }
    for (const std::string& path : paths) {
        std::string error;
        auto effect = LoadEffect(*reader, path, error);
        if (!effect)
            continue;
        effect->SetAttribute("MonsterState", IntLanes(1));
        effect->Run(1, kTick);
        std::vector<std::size_t> lights;
        for (std::size_t l = 0; l < effect->LayerCount(); ++l) {
            const auto inputs = effect->Inputs(l);
            const auto has = [&](std::string_view prefix) {
                return std::any_of(inputs.begin(), inputs.end(),
                                   [&](const auto& in) { return in.additional.starts_with(prefix); });
            };
            if (has("Light.Power") && !has("Decal."))
                lights.push_back(l);
        }
        if (lights.empty())
            continue;
        std::vector<int> framesLit(effect->LayerCount()), maxAlive(effect->LayerCount());
        for (int f = 0; f < 60; ++f) {
            if (f > 0)
                effect->Run(1, kTick);
            for (const std::size_t l : lights) {
                framesLit[l] += effect->Alive(l) > 0 ? 1 : 0;
                maxAlive[l] = std::max<int>(maxAlive[l], static_cast<int>(effect->Alive(l)));
            }
        }
        for (const std::size_t l : lights)
            std::printf("LITE %s layer %zu spawned %llu lit %d/60 max %d\n", path.c_str(), l,
                        static_cast<unsigned long long>(effect->Spawned(l)), framesLit[l], maxAlive[l]);
    }
}

TEST_CASE("what D2R effects' renderers ask for", "[.d2r-fx-census]") {
    namespace cf = ::whiteout::cornflakes;
    auto reader = OpenInstall();
    if (!reader)
        SKIP("no Diablo II Resurrected install");
    std::vector<std::string> paths;
    for (std::string p : reader->ListFiles("data:data/hd/vfx/particles", true)) {
        std::replace(p.begin(), p.end(), '\\', '/');
        if (p.ends_with(".particles"))
            paths.push_back(p);
    }
    std::map<std::string, int> classes, props, values, materials, functions, inputs;
    for (const std::string& path : paths) {
        const auto bytes = reader->ReadFile(::whiteout::flakes::io::D2rCascPath(path));
        if (!bytes)
            continue;
        {
            // The host functions an effect calls, by the names its link table spells.
            const std::string text(bytes->begin(), bytes->end());
            std::set<std::string> seen;
            for (std::size_t at = text.find("_pksi_"); at != std::string::npos; at = text.find("_pksi_", at + 6)) {
                std::size_t end = at;
                while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_'))
                    ++end;
                seen.insert(text.substr(at, end - at));
            }
            for (const auto& s : seen)
                ++functions[s];
            // What reads the runtime's coordinate frame.
            for (const char* frame : {"scene.orientation", "orientation_axisUp", "orientation_axisForward",
                                      "effect.axis", "view.axisUp", "view.axisForward", "axisVertical",
                                      "axisDepth", "CParticleNodeSamplerData_Shape", "Turbulence"})
                if (text.find(frame) != std::string::npos)
                    ++functions[std::string("frame ") + frame];
        }
        cf::ExpandingArena arena{1U << 16};
        cf::IssueBag issues;
        cf::PkbReader pkb;
        const auto model = pkb.read(cf::BakedSource{path, std::as_bytes(std::span<const unsigned char>(*bytes))},
                                    arena, issues);
        if (!model)
            continue;
        for (const cf::AssetObject& o : model->objects) {
            if (o.type == "CLayerCompileCacheRenderer") {
                ++classes["class " + std::to_string(cf::fieldInt(o, "RendererClass").value_or(-1))];
                ++materials[std::string(cf::fieldString(o, "FeatureSetPath"))];
                for (const auto uid : cf::fieldLinks(o, "Streams")) {
                    const cf::AssetObject* so = cf::findObjectByUid(*model, uid);
                    if (!so)
                        continue;
                    const std::string name(cf::fieldString(*so, "AdditionalFieldName"));
                    ++inputs[std::string(cf::fieldString(o, "FeatureSetPath")) + " | " +
                             (name.empty() ? "sem " + std::to_string(cf::fieldUint(*so, "Semantic").value_or(0)) : name) +
                             " t" + std::to_string(cf::fieldInt(*so, "AdditionalFieldType").value_or(-1))];
                }
                for (const auto uid : cf::fieldLinks(o, "Properties")) {
                    const cf::AssetObject* po = cf::findObjectByUid(*model, uid);
                    if (!po)
                        continue;
                    const std::string name(cf::fieldString(*po, "PropertyName"));
                    const int type = cf::fieldInt(*po, "PropertyType").value_or(-1);
                    ++props[name + " t" + std::to_string(type)];
                    ++props["@" + std::string(cf::fieldString(o, "FeatureSetPath")) + " " + name];
                    const auto str = cf::fieldString(*po, "PropertyValueStr");
                    const auto num = cf::fieldBytes(*po, "PropertyValueNumeric");
                    if (!str.empty() && name == "General.Mesh") {
                        ++values[name + " " + std::string(str)];
                        // Which effect draws which mesh: D2R_FX_MESHES=1.
                        if (std::getenv("D2R_FX_MESHES"))
                            std::printf("MESHFX %s %s %s\n", path.c_str(), std::string(str).c_str(),
                                        std::string(cf::fieldString(o, "FeatureSetPath")).c_str());
                    }
                    if (str.empty() && num.size() >= 16) {
                        unsigned v[4] = {};
                        float f[4] = {};
                        std::memcpy(v, num.data(), 16);
                        std::memcpy(f, num.data(), 16);
                        // Which effects turn a toggle on: D2R_FX_ON=<property>.
                        if (const char* on = std::getenv("D2R_FX_ON"); on && name == on && v[0] != 0)
                            std::printf("ON %s %s\n", path.c_str(), std::string(cf::fieldString(o, "FeatureSetPath")).c_str());
                        char buf[160];
                        std::snprintf(buf, sizeof(buf), " t%d u=%u,%u f=%g,%g,%g,%g", type, v[0], v[1], f[0], f[1],
                                      f[2], f[3]);
                        ++values[name + buf];
                    }
                }
            }
            if (o.type == "CCompilerBlobCache") {
                for (std::uint32_t slot = 0; slot < 256; ++slot) {
                    const auto link = cf::readFunctionCallLink(*model, o, slot);
                    if (!link)
                        break;
                    ++functions[std::string(link->symbolName)];
                }
            }
        }
    }
    for (const auto& [k, n] : classes)
        std::printf("CLASS %5d %s\n", n, k.c_str());
    for (const auto& [k, n] : props)
        std::printf("PROP %5d %s\n", n, k.c_str());
    for (const auto& [k, n] : values)
        std::printf("VALUE %5d %s\n", n, k.c_str());
    for (const auto& [k, n] : materials)
        std::printf("MATERIAL %5d %s\n", n, k.c_str());
    for (const auto& [k, n] : inputs)
        std::printf("INPUT %5d %s\n", n, k.c_str());
    for (const auto& [k, n] : functions)
        std::printf("FUNC %5d %s\n", n, k.c_str());
}

TEST_CASE("one file of the install, to disk", "[.d2r-dump]") {
    auto reader = OpenInstall();
    const char* path = std::getenv("D2R_DUMP_PATH");
    const char* out = std::getenv("D2R_DUMP_OUT");
    if (!reader || !path || !out)
        SKIP("D2R_DUMP_PATH and D2R_DUMP_OUT name the file and where it goes");
    const auto bytes = reader->ReadFile(::whiteout::flakes::io::D2rCascPath(path));
    REQUIRE(bytes);
    if (FILE* f = std::fopen(out, "wb")) {
        std::fwrite(bytes->data(), 1, bytes->size(), f);
        std::fclose(f);
    }
}

TEST_CASE("files of the install under a folder that hold a text", "[.d2r-grep]") {
    auto reader = OpenInstall();
    const char* folder = std::getenv("D2R_GREP_PATH");
    const char* text = std::getenv("D2R_GREP_TEXT");
    if (!reader || !folder || !text)
        SKIP("D2R_GREP_PATH and D2R_GREP_TEXT name the folder and the text");
    for (std::string p : reader->ListFiles(std::string("data:") + folder, true)) {
        std::replace(p.begin(), p.end(), '\\', '/');
        const auto bytes = reader->ReadFile(::whiteout::flakes::io::D2rCascPath(p));
        if (bytes && std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()).find(text) !=
                         std::string_view::npos)
            std::printf("GREP %s\n", p.c_str());
    }
}

TEST_CASE("one D2R effect's field table", "[.d2r-fx-fields]") {
    namespace cf = ::whiteout::cornflakes;
    auto reader = OpenInstall();
    if (!reader)
        SKIP("no Diablo II Resurrected install");
    const char* env = std::getenv("D2R_FX_PATH");
    const std::string path = env ? env : "data/hd/vfx/particles/character/enemy/fallen1/skill1/vfx_fallen_skill1.particles";
    const auto bytes = reader->ReadFile(::whiteout::flakes::io::D2rCascPath(path));
    REQUIRE(bytes);
    cf::ExpandingArena arena{1U << 16};
    cf::IssueBag issues;
    cf::PkbReader pkb;
    const auto model =
        pkb.read(cf::BakedSource{path, std::as_bytes(std::span<const unsigned char>(*bytes))}, arena, issues);
    REQUIRE(model);
    for (const cf::AssetObject& o : model->objects) {
        // The objects printed whole: D2R_FX_OBJ=<part of their type>, Turbulence by default.
        const char* objType = std::getenv("D2R_FX_OBJ");
        if (o.type.find(objType ? objType : "Turbulence") == std::string_view::npos)
            continue;
        std::printf("== %s\n", std::string(o.type).c_str());
        for (const cf::FieldRaw& f : o.fields) {
            std::string hex;
            for (std::size_t b = 0; b < std::min<std::size_t>(f.bytes.size(), 8); ++b) {
                char buf[4];
                std::snprintf(buf, sizeof(buf), "%02x", static_cast<unsigned>(f.bytes[b]));
                hex += buf;
            }
            std::printf("   %-24s %-10s %s\n", std::string(f.name).c_str(), std::string(f.type).c_str(), hex.c_str());
        }
    }
    int layer = 0;
    for (const cf::AssetObject& o : model->objects) {
        if (o.type != "CLayerCompileCache")
            continue;
        std::printf("== layer cache %d\n", layer++);
        {
            std::string table;
            int k = 0;
            for (const auto s : cf::fieldStringArray(o, "StringTable"))
                table += " " + std::to_string(k++) + ":" + std::string(s);
            std::printf("  strings:%s\n", table.c_str());
        }
        if (const cf::FieldRaw* cd = cf::findField(o, "ConstantData"); cd && cd->bytes.size() >= 4) {
            unsigned count = 0;
            std::memcpy(&count, cd->bytes.data(), 4);
            std::printf("  constants: %u (%zu bytes)", count, cd->bytes.size());
            for (unsigned k = 0; k < count && 4 + (k + 1) * 16 <= cd->bytes.size(); ++k) {
                float f[4];
                std::memcpy(f, cd->bytes.data() + 4 + k * 16, 16);
                std::printf(" [%u]=%g,%g,%g,%g", k, f[0], f[1], f[2], f[3]);
            }
            std::printf("\n");
        }
        for (const auto auid : cf::fieldLinks(o, "Attribs")) {
            const cf::AssetObject* a = cf::findObjectByUid(*model, auid);
            if (!a)
                continue;
            float d[4] = {};
            const auto bytes = cf::fieldBytes(*a, "AttrDefaultValueF4");
            if (bytes.size() >= 16)
                std::memcpy(d, bytes.data(), 16);
            std::printf("  attrib type %u %s = %g %g %g %g\n", cf::fieldUint(*a, "AttrType").value_or(0),
                        std::string(cf::fieldString(*a, "AttrName")).c_str(), d[0], d[1],
                        d[2], d[3]);
        }
        for (const auto buid : cf::fieldLinks(o, "BlobCache_Backends")) {
            const cf::AssetObject* b = cf::findObjectByUid(*model, buid);
            if (!b)
                continue;
            std::printf("  blob %u %s\n", cf::fieldUint(*b, "Identifier").value_or(0),
                        std::string(cf::fieldString(*b, "ClassName")).c_str());
            const auto names = cf::fieldStringArray(*b, "RuntimeExternalNames");
            const auto meta = cf::fieldUintArray(*b, "RuntimeExternalsBlob");
            for (std::size_t e = 0; e < names.size(); ++e) {
                std::string m;
                for (std::size_t w = 0; w < 5 && e * 5 + w < meta.size(); ++w)
                    m += " " + std::to_string(meta[e * 5 + w]);
                std::printf("    ext %2zu %-16s%s\n", e, std::string(names[e]).c_str(), m.c_str());
            }
        }
        int i = 0;
        for (const auto uid : cf::fieldLinks(o, "Fields")) {
            const cf::AssetObject* f = cf::findObjectByUid(*model, uid);
            if (!f)
                continue;
            std::printf("  field %2d id %X type %u size %u flags %X const %d range %d\n", i++,
                        cf::fieldUint(*f, "FieldNameID").value_or(0) & 0x7FFFFFFF, cf::fieldUint(*f, "FieldType").value_or(0),
                        cf::fieldUint(*f, "FieldStorageSize").value_or(0), cf::fieldUint(*f, "FieldFlags").value_or(0),
                        cf::fieldInt(*f, "FieldConstantSlot").value_or(-9), cf::fieldInt(*f, "FieldRangeSlot").value_or(-9));
        }
        for (const auto ruid : cf::fieldLinks(o, "Renderers")) {
            const cf::AssetObject* r = cf::findObjectByUid(*model, ruid);
            if (!r)
                continue;
            std::printf("  renderer class %d %s\n", cf::fieldInt(*r, "RendererClass").value_or(0),
                        std::string(cf::fieldString(*r, "FeatureSetPath")).c_str());
            for (const auto puid : cf::fieldLinks(*r, "Properties")) {
                const cf::AssetObject* po = cf::findObjectByUid(*model, puid);
                if (!po)
                    continue;
                unsigned v[4] = {};
                float f[4] = {};
                const auto num = cf::fieldBytes(*po, "PropertyValueNumeric");
                std::memcpy(v, num.data(), std::min<std::size_t>(num.size(), 16));
                std::memcpy(f, num.data(), std::min<std::size_t>(num.size(), 16));
                std::printf("    prop %-40s u=%d f=%g,%g %s\n", std::string(cf::fieldString(*po, "PropertyName")).c_str(),
                            static_cast<int>(v[0]), f[0], f[1], std::string(cf::fieldString(*po, "PropertyValueStr")).c_str());
            }
            for (const auto suid : cf::fieldLinks(*r, "Streams")) {
                const cf::AssetObject* s = cf::findObjectByUid(*model, suid);
                if (!s)
                    continue;
                std::printf("  stream sem %u index %u %s t%d\n", cf::fieldUint(*s, "Semantic").value_or(0),
                            cf::fieldUint(*s, "IndexInStorage").value_or(0),
                            std::string(cf::fieldString(*s, "AdditionalFieldName")).c_str(),
                            cf::fieldInt(*s, "AdditionalFieldType").value_or(-1));
            }
        }
    }
}

TEST_CASE("an animated effect mesh: its model, skeleton and clip", "[.d2r-fx-anim]") {
    // D2R_FX_MODEL, D2R_FX_SKELETON and D2R_FX_ANIM name the three files.
    auto reader = OpenInstall();
    const char* modelPath = std::getenv("D2R_FX_MODEL");
    const char* skeletonPath = std::getenv("D2R_FX_SKELETON");
    const char* animPath = std::getenv("D2R_FX_ANIM");
    if (!reader || !modelPath || !skeletonPath || !animPath)
        SKIP("D2R_FX_MODEL, D2R_FX_SKELETON and D2R_FX_ANIM name the files");
    namespace d2r = ::whiteout::models::d2r;
    const auto read = [&](std::string path) {
        auto bytes = reader->ReadFile(::whiteout::flakes::io::D2rCascPath(path));
        if (!bytes && path.ends_with(".model"))
            bytes = reader->ReadFile(::whiteout::flakes::io::D2rCascPath(path.substr(0, path.size() - 6) + "_lod0.model"));
        return bytes;
    };
    const auto modelBytes = read(modelPath);
    const auto skeletonBytes = read(skeletonPath);
    std::string anim = animPath;
    const std::string stem = anim.substr(anim.find_last_of('/') + 1, anim.find_last_of('.') - anim.find_last_of('/') - 1);
    const auto animBytes = read(anim.substr(0, anim.find_last_of('/') + 1) + "combined.animations");
    REQUIRE(modelBytes);
    REQUIRE(skeletonBytes);
    REQUIRE(animBytes);
    d2r::Parser parser;
    const auto model = parser.parseModel(*modelBytes);
    const auto skeleton = parser.parseSkeleton(*skeletonBytes);
    const auto set = parser.parseAnimations(*animBytes);
    REQUIRE(model);
    REQUIRE(skeleton);
    REQUIRE(set);
    for (const auto& mesh : model->meshes) {
        std::string names;
        for (const auto& n : mesh.boneNames)
            names += " " + n;
        std::printf("mesh %s layout %d verts %zu skin %zu single %d bones:%s\n", mesh.name.c_str(),
                    static_cast<int>(mesh.layout), mesh.positions.size(), mesh.boneIndices.size(),
                    mesh.singleJointSkinning ? 1 : 0, names.c_str());
    }
    std::printf("skeleton %zu bones, clips %zu\n", skeleton->bones.size(), set->clips().size());
    for (const auto& c : set->clips())
        std::printf("clip %s %.3f s loops %d\n", c.name.c_str(), c.duration, c.defaultLoopCount);
    std::vector<std::string> names;
    for (const auto& b : skeleton->bones)
        names.push_back(b.name);
    const auto clip = set->find(stem);
    REQUIRE(clip);
    std::printf("clip %s is %u\n", stem.c_str(), *clip);
    const auto binding = set->bind(*clip, names);
    const auto worlds = [&](float t) {
        std::vector<d2r::BoneTransform> pose(skeleton->bones.size());
        for (std::size_t b = 0; b < pose.size(); ++b)
            pose[b] = skeleton->bones[b].local;
        set->sample(*clip, t, false, binding, pose);
        std::vector<::whiteout::flakes::Matrix44f> w(pose.size());
        for (std::size_t b = 0; b < pose.size(); ++b) {
            const auto local = ::whiteout::flakes::io::D2rLocalMatrix(pose[b]);
            const int parent = skeleton->bones[b].parent;
            w[b] = parent >= 0 ? local * w[static_cast<std::size_t>(parent)] : local;
        }
        return w;
    };
    const float duration = set->clips()[*clip].duration;
    const auto a = worlds(0.0f);
    const auto z = worlds(duration);
    const auto mid = worlds(duration * 0.5f);
    for (std::size_t b = 0; b < a.size() && b < 12; ++b)
        std::printf("bone %-24s track %3d  at (%.2f %.2f %.2f)  y t0 (%.2f %.2f %.2f) mid (%.2f %.2f %.2f) end "
                    "(%.2f %.2f %.2f)\n",
                    skeleton->bones[b].name.c_str(), b < binding.size() ? binding[b] : -1, a[b].data[3][0],
                    a[b].data[3][1], a[b].data[3][2], a[b].data[1][0], a[b].data[1][1], a[b].data[1][2],
                    mid[b].data[1][0], mid[b].data[1][1], mid[b].data[1][2], z[b].data[1][0], z[b].data[1][1],
                    z[b].data[1][2]);
}
