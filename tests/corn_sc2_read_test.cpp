// The CORN → StarCraft II reader (WC3_CORN_TO_SC2_PLAN.md P0.1, gates G0 and
// G1): an effect resolved by CornSyrup Lib, its graph, samplers, renderers,
// programs and attributes read as the plan's traps say.
//   [cornsc2][read]          synthetic effects that state their own answer
//   [cornsc2][read][casc]    the five cross-check carriers, against values read
//                            by hand from their CFX
//   [.corn-census]           G0: the reader's view of the whole corpus, pinned

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "corn_sim.h"

#include "export/corn_dag.h"
#include "export/corn_fit.h"
#include "export/corn_read.h"

#include "io/file_content_provider.h"
#include "renderer/corn_effects/corn_guide.h"
#include "renderer/effect_record/compare.h"

#include <whiteout/models/mdx/parser.h>

#include <cornflakes/interface/asset/pkb_reader.hpp>
#include <cornflakes/interface/binding/effect_execution_plan.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>

using namespace whiteout::flakes;
using Catch::Matchers::WithinAbs;
namespace cr = whiteout::flakes::corn_read;
namespace corn_dag = whiteout::flakes::corn_dag;
namespace er = whiteout::flakes::effect_record;

namespace {

std::vector<u8> ReadAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// A Root -> Emitter -> Particles effect with the reader's traps in it: a
// cylinder authored Y-up in degrees, attributes with and without defaults, a
// coordinate attribute, a clamped one, an infinite constant, and a layer the
// root never reaches.
std::vector<corn_sim::BundleFile> TrapBundle() {
    const std::string dir = "traps.cfxb/";
    const std::string effect = "header {\n"
                               "    format = \"cfx/1\";\n"
                               "    cfx_version = 100;\n"
                               "    family = Warcraft3;\n"
                               "    LayerGraphCompileCache = &graph;\n"
                               "    AttributeFlatList = &attrs;\n"
                               "}\n"
                               "attributes {\n"
                               "    \"EjectionSpeed\" : f32 {\n"
                               "        max = (1, 0, 0, 0);\n"
                               "    }\n"
                               "    \"Size_Multiplier\" : f32 {\n"
                               "        default = (3, 0, 0, 0);\n"
                               "        max = (10, 0, 0, 0);\n"
                               "    }\n"
                               "    \"Wind\" : f32x3 {\n"
                               "        Semantic = 1;\n"
                               "        default = (0, -5, 0, 0);\n"
                               "    }\n"
                               "    \"Clamped\" : f32 {\n"
                               "        HasMax = true;\n"
                               "        default = (5, 0, 0, 0);\n"
                               "        max = (2, 0, 0, 0);\n"
                               "    }\n"
                               "}\n"
                               "graph {\n"
                               "    coordsys = (1, 5, 3, 1);\n"
                               "    spawn &RootLayer;\n"
                               "    &RootLayer emits \"Signal\" -> &Emitter;\n"
                               "    &Emitter emits \"__e_Child\" -> &Particles;\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &RootLayer.\"Signal\";\n"
                               "}\n";
    const std::string samplers = "sampler sd0 : EventStream {\n    Times = [0];\n}\n"
                                 "sampler Ring : Shape {\n"
                                 "    Position = (0, 0.5, 0);\n"
                                 "    EulerOrientation = (90, 0, 0);\n"
                                 "    ShapeType = Cylinder;\n"
                                 "    Radius = 0.6;\n"
                                 "    InnerRadius = 0.075;\n"
                                 "}\n"
                                 "sampler Grow : Curve {\n"
                                 "    keys 2 {\n"
                                 "        0 = 0.4  in 2.2704422 out 2.2704422\n"
                                 "        1 = 1.7882134  in 0.24369483 out 0.24369484\n"
                                 "    }\n"
                                 "}\n";
    const std::string renderers = "renderer Head : Billboard {\n"
                                  "    DrawOrder = 3;\n"
                                  "    Transparent = true;\n"
                                  "    Diffuse = true;\n"
                                  "    EnableRendering = true;\n"
                                  "    BillboardingMode = ScreenAligned;\n"
                                  "    Transparent.Type = AlphaBlend;\n"
                                  "    Diffuse.DiffuseMap = \"Textures/probe.tif\";\n"
                                  "}\n";
    const std::string code =
        "layer RootLayer extends RootLayerTemplate {\n"
        "    using { \"_sd_eventStream\" = sd0; }\n"
        "}\n"
        "layer Emitter {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        metaData;\n"
        "        sampler \"Sampler4\" : Shape = &Ring;\n"
        "    }\n"
        "    root;\n"
        "    event __e_Child;\n"
        "    init {\n"
        "        needs { \"EventAccum\" : i32x2; \"Spot\" : f32x3; }\n"
        "        self.invLife = 0.0;\n"
        "        EventAccum = #i32x2(0, 0);\n"
        "        Spot = Sampler4.samplePosition();\n"
        "    }\n"
        "    evolve {\n"
        "        needs { \"EventAccum\" : i32x2; }\n"
        "        let running : bool = effect.isRunning();\n"
        "        self.kill(lnot(running));\n"
        "        let prev : i32x2 = EventAccum;\n"
        "        let gen : i32x3 = generate(prev, scene.dt * 10.0, 1.0, 0.0, 1.0);\n"
        "        let key : i32 = __e_Child.initPayload(0, gen);\n"
        "        __e_Child.kick(key);\n"
        "        EventAccum = gen.xy;\n"
        "    }\n"
        "}\n"
        "layer Particles {\n"
        "    properties {\n"
        "        Renderers = [&Head];\n"
        "        sampler \"Sampler2\" : Curve = &Grow;\n"
        "        attrib \"__a_Size_Multiplier\";\n"
        "        attrib \"__a_Wind\";\n"
        "    }\n"
        "    root auto;\n"
        "    init {\n"
        "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; \"Far\" : f32; "
        "\"Drift\" : f32x3; }\n"
        "        self.invLife = 0.5;\n"
        // No random draw in the drawn layer: CornSyrup then writes its stream
        // indices one short (CORN_SC2_BUGS_HANDOFF.md B9).
        "        Position = #f32x3(0.0, 0.0, 0.0);\n"
        "        Enabled = true;\n"
        "        Size = 0.4;\n"
        "        Far = inf;\n"
        "        Drift = __a_Wind;\n"
        "    }\n"
        "    evolve {\n"
        "        needs { \"Size\" : f32; }\n"
        "        Size = Sampler2.sample(self.lifeRatio) * __a_Size_Multiplier;\n"
        "    }\n"
        "    bind Head {\n"
        "        \"Position\" -> Position;\n"
        "        \"Enabled\" -> Enabled;\n"
        "        \"Size\" -> SizeScale;\n"
        "    }\n"
        "}\n"
        "layer Orphan {\n"
        "    properties {\n"
        "        Renderers = [&Head];\n"
        "    }\n"
        "    root auto;\n"
        "    init {\n"
        "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; }\n"
        "        self.invLife = 1.0;\n"
        "        Position = #f32x3(0.0, 0.0, 0.0);\n"
        "        Enabled = true;\n"
        "        Size = 1.0;\n"
        "    }\n"
        "    bind Head {\n"
        "        \"Position\" -> Position;\n"
        "        \"Enabled\" -> Enabled;\n"
        "        \"Size\" -> SizeScale;\n"
        "    }\n"
        "}\n";
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/templates.cfx\";\n"},
        {dir + "samplers.cfx", samplers},
        {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

// What the cornflakes binder makes of the same bytes: every renderer input as
// "semantic:index:extra name", all layers pooled. The reader must see the same
// inputs (they are what the crossing fits); names cannot be compared, as the
// decompiler renames a bound field (`Position` reads back as `pPosition`).
std::multiset<std::string> CornflakesInputs(std::span<const u8> bytes, std::string& error) {
    namespace cf = ::whiteout::cornflakes;
    std::multiset<std::string> out;
    std::vector<std::byte> raw(bytes.size());
    std::memcpy(raw.data(), bytes.data(), bytes.size());
    cf::ExpandingArena assetArena{1U << 16};
    cf::ExpandingArena bindArena{1U << 16};
    cf::ExpandingArena frameArena{1U << 20};
    cf::PkbReader reader;
    cf::IssueBag issues;
    cf::BakedSource src{"probe.pkb", std::span<const std::byte>(raw.data(), raw.size())};
    std::optional<cf::EffectAssetModel> model = reader.read(src, assetArena, issues);
    if (!model || issues.hasFatal()) {
        error = "cornflakes cannot read it";
        return out;
    }
    cf::EffectRuntime rt(*model, cf::EffectId{1}, bindArena, frameArena, issues);
    if (!rt.isValid() || rt.plan() == nullptr) {
        error = "cornflakes cannot bind it";
        return out;
    }
    for (const cf::LayerProgram& lp : rt.plan()->layers)
        for (const cf::LayerRenderer& r : lp.renderers)
            for (const cf::RendererParticleInput& in : r.particleInputs) {
                out.insert(std::to_string(in.semantic) + ":" + std::to_string(in.indexInStorage) +
                           ":" + std::string(in.additionalFieldName));
            }
    return out;
}

std::multiset<std::string> ReaderInputs(const cr::EffectModel& m) {
    std::multiset<std::string> out;
    for (const cr::Layer& l : m.layers)
        for (const cr::Renderer& r : l.renderers)
            for (const cr::RendererInput& in : r.inputs)
                out.insert(std::to_string(in.semantic) + ":" + std::to_string(in.indexInStorage) +
                           ":" + in.additional);
    return out;
}

// A `.pkb` keeps no layer names (the decompiler names a layer after its
// texture), so the synthetic effect's layers are found by their place.
const cr::Layer* LiveDrawn(const cr::EffectModel& m) {
    for (const cr::Layer& l : m.layers)
        if (l.Drawn())
            return &l;
    return nullptr;
}

const cr::Layer* AtDepth(const cr::EffectModel& m, i32 depth) {
    for (const cr::Layer& l : m.layers)
        if (l.live && l.depth == depth)
            return &l;
    return nullptr;
}

const cr::Layer* Dead(const cr::EffectModel& m) {
    for (const cr::Layer& l : m.layers)
        if (!l.live)
            return &l;
    return nullptr;
}

const cr::DagNode* FindConst(const cr::Program& p, f64 value) {
    for (const cr::DagNode& n : p.nodes)
        if (n.op == cr::NodeOp::Const && n.value[0] == value)
            return &n;
    return nullptr;
}

} // namespace

TEST_CASE("corn_read: a synthetic effect's traps read as the plan says", "[cornsc2][read]") {
    const corn_sim::Built built = corn_sim::BuildBundle(TrapBundle(), "traps.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> bytes = ReadAll(built.pkb);
    const cr::ReadResult read = cr::ReadEffect(bytes);
    INFO(read.error);
    REQUIRE(read.model);
    const cr::EffectModel& m = *read.model;
    std::string names;
    for (const cr::Layer& l : m.layers) {
        names += l.name + (l.live ? " [" : "(dead) [");
        for (const cr::Field& f : l.fields)
            names += f.name + " ";
        names += "] ";
    }
    INFO("layers: " << names);

    SECTION("the graph is pruned to what the root reaches") {
        const cr::Layer* particles = LiveDrawn(m);
        REQUIRE(particles);
        CHECK(particles->live);
        CHECK(particles->depth == 2);
        CHECK(particles->Drawn());
        const cr::Layer* emitter = AtDepth(m, 1);
        REQUIRE(emitter);
        CHECK(emitter->live);
        CHECK_FALSE(emitter->Drawn());
        // A layer no event reaches is dead, whether or not the build kept it.
        if (const cr::Layer* orphan = Dead(m)) {
            CHECK_FALSE(orphan->live);
            CHECK_FALSE(orphan->Drawn());
        }
    }

    SECTION("a shape is turned out of its Y-up, degree frame (trap 5) and samples its surface "
            "(trap 6)") {
        const cr::Layer* emitter = AtDepth(m, 1);
        REQUIRE(emitter);
        const cr::Sampler* ring = emitter->FindSampler("Sampler4");
        REQUIRE(ring);
        REQUIRE(ring->kind == cr::SamplerKind::Shape);
        CHECK(ring->shape.type == cr::ShapeType::Cylinder);
        CHECK(ring->shape.dimensionality == cr::Dimensionality::Surface);
        CHECK_THAT(ring->shape.radius, WithinAbs(0.6, 1e-6));
        CHECK_THAT(ring->shape.innerRadius, WithinAbs(0.075, 1e-6));
        CHECK_THAT(ring->shape.position[0], WithinAbs(0.0, 1e-6));
        CHECK_THAT(ring->shape.position[1], WithinAbs(0.0, 1e-6));
        CHECK_THAT(ring->shape.position[2], WithinAbs(0.5, 1e-6));
        CHECK_THAT(ring->shape.euler[0], WithinAbs(std::numbers::pi / 2, 1e-5));
    }

    SECTION("a curve samples as the runtime does") {
        const cr::Layer* particles = LiveDrawn(m);
        REQUIRE(particles);
        const cr::Sampler* grow = particles->FindSampler("Sampler2");
        REQUIRE(grow);
        REQUIRE(grow->kind == cr::SamplerKind::Curve);
        CHECK(grow->curve.components == 1);
        CHECK_THAT(grow->curve.Sample(0.0f)[0], WithinAbs(0.4, 1e-6));
        CHECK_THAT(grow->curve.Sample(1.0f)[0], WithinAbs(1.7882134, 1e-6));
        // Hermite at the middle: (p0 + p1) / 2 + (m0 − m1) / 8.
        CHECK_THAT(grow->curve.Sample(0.5f)[0],
                   WithinAbs(0.5 * (0.4 + 1.7882134) + (2.2704422 - 0.24369483) / 8.0, 1e-5));
    }

    SECTION("attributes fold by §14.5") {
        const auto ejection = cr::AttributeValue(m, "EjectionSpeed");
        REQUIRE(ejection);
        CHECK((*ejection)[0] == 0.0f); // rule 1: no default is 0
        const auto size = cr::AttributeValue(m, "Size_Multiplier");
        REQUIRE(size);
        CHECK((*size)[0] == 3.0f);
        const auto clamped = cr::AttributeValue(m, "Clamped");
        REQUIRE(clamped);
        CHECK((*clamped)[0] == 2.0f); // rule 2: clamped where a max is declared
        const auto wind = cr::AttributeValue(m, "Wind");
        REQUIRE(wind);
        CHECK_THAT((*wind)[0], WithinAbs(0.0, 1e-6)); // rule 3: (0, −5, 0) Y-up points down
        CHECK_THAT((*wind)[1], WithinAbs(0.0, 1e-6));
        CHECK_THAT((*wind)[2], WithinAbs(-5.0, 1e-6));
        CHECK_FALSE(cr::AttributeValue(m, "Game.Scale")); // rule 4: undeclared is ignored
    }

    SECTION("programs are DAGs with their receivers split off and infinity read from its bits") {
        const cr::Layer* particles = LiveDrawn(m);
        REQUIRE(particles);
        REQUIRE(particles->init);
        REQUIRE(particles->evolve);
        CHECK(particles->init->StoreOf("pPosition") >= 0);
        CHECK(particles->evolve->StoreOf("pSize") >= 0);
        const cr::DagNode* inf = FindConst(*particles->init, std::numeric_limits<f64>::infinity());
        CHECK(inf != nullptr);
        bool sampleSplit = false;
        for (const cr::DagNode& n : particles->evolve->nodes)
            if (n.op == cr::NodeOp::Call && n.object == "Sampler2" && n.name == "sample")
                sampleSplit = true;
        CHECK(sampleSplit);
    }

    SECTION("the renderer reads as the cornflakes binder reads it") {
        const cr::Layer* particles = LiveDrawn(m);
        REQUIRE(particles);
        REQUIRE(particles->renderers.size() == 1);
        const cr::Renderer& r = particles->renderers[0];
        std::string inputs;
        for (const cr::RendererInput& in : r.inputs)
            inputs += std::to_string(in.semantic) + ":" + std::to_string(in.indexInStorage) + ":" +
                      in.field + " ";
        INFO("inputs: " << inputs);
        CHECK(r.cls == cr::RendererClass::Billboard);
        CHECK(r.blend == cr::Blend::Blend);
        CHECK(r.billboardMode == 0);
        CHECK(r.drawOrder == 3);
        CHECK(r.diffuse == "Textures/probe.tif");
        CHECK(r.InputForField("pPosition") != nullptr);
        CHECK(r.InputForField("pSize") != nullptr);
    }

    SECTION("the renderer inputs name the fields cornflakes binds") {
        std::string error;
        const std::multiset<std::string> theirs = CornflakesInputs(bytes, error);
        INFO(error);
        REQUIRE(error.empty());
        CHECK(ReaderInputs(m) == theirs);
    }

    SECTION("a second read of the same bytes is the cached model") {
        const cr::ReadResult again = cr::ReadEffect(bytes);
        CHECK(again.model.get() == read.model.get());
    }
}

// ---------------------------------------------------------------------------
// P0.2: the evaluator and the classifiers on an effect that states its own
// answer, and the evaluator held to cornflakes particle by particle.
// ---------------------------------------------------------------------------

namespace {

// Root -> Emitter -> {Forms, Drifter}. Forms has one stream of each form and
// integrates gravity with drag toward a wind; Drifter's wind is its own birth
// velocity (trap 7).
std::vector<corn_sim::BundleFile> FormsBundle() {
    const std::string dir = "forms.cfxb/";
    const std::string effect = "header {\n"
                               "    format = \"cfx/1\";\n"
                               "    cfx_version = 100;\n"
                               "    family = Warcraft3;\n"
                               "    LayerGraphCompileCache = &graph;\n"
                               "    AttributeFlatList = &attrs;\n"
                               "}\n"
                               "attributes {\n"
                               "}\n"
                               "graph {\n"
                               "    coordsys = (1, 5, 3, 1);\n"
                               "    spawn &RootLayer;\n"
                               "    &RootLayer emits \"Signal\" -> &Emitter;\n"
                               "    &Emitter emits \"__e_Child\" -> [&Forms, &Drifter];\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &RootLayer.\"Signal\";\n"
                               "}\n";
    const std::string samplers = "sampler sd0 : EventStream {\n    Times = [0];\n}\n"
                                 "sampler Grow : Curve {\n"
                                 "    keys 2 {\n"
                                 "        0 = 0.4  in 2.2704422 out 2.2704422\n"
                                 "        1 = 1.7882134  in 0.24369483 out 0.24369484\n"
                                 "    }\n"
                                 "}\n"
                                 "sampler Fade : Curve {\n"
                                 "    Interpolator = Linear;\n"
                                 "    keys 3 {\n"
                                 "        0 = (1, 0.5, 0.25, 0)\n"
                                 "        0.3 = (1, 0.5, 0.25, 1)\n"
                                 "        1 = (0.2, 0.1, 0.05, 0)\n"
                                 "    }\n"
                                 "}\n";
    const std::string renderers = "renderer Head : Billboard {\n"
                                  "    Transparent = true;\n"
                                  "    Diffuse = true;\n"
                                  "    EnableRendering = true;\n"
                                  "    BillboardingMode = ScreenAligned;\n"
                                  "}\n"
                                  "renderer Tail : Billboard {\n"
                                  "    Transparent = true;\n"
                                  "    Diffuse = true;\n"
                                  "    EnableRendering = true;\n"
                                  "    BillboardingMode = ScreenAligned;\n"
                                  "}\n";
    const std::string code =
        "layer RootLayer extends RootLayerTemplate {\n"
        "    using { \"_sd_eventStream\" = sd0; }\n"
        "}\n"
        "layer Emitter {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        metaData;\n"
        "    }\n"
        "    root;\n"
        "    event __e_Child;\n"
        "    init {\n"
        "        needs { \"EventAccum\" : i32x2; }\n"
        "        self.invLife = 0.0;\n"
        "        EventAccum = #i32x2(0, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs { \"EventAccum\" : i32x2; }\n"
        "        let running : bool = effect.isRunning();\n"
        "        self.kill(lnot(running));\n"
        "        let prev : i32x2 = EventAccum;\n"
        "        let gen : i32x3 = generate(prev, scene.dt * 30.0, 1.0, 0.0, 1.0);\n"
        "        let key : i32 = __e_Child.initPayload(0, gen);\n"
        "        __e_Child.kick(key);\n"
        "        EventAccum = gen.xy;\n"
        "    }\n"
        "}\n"
        "layer Forms {\n"
        "    properties {\n"
        "        Renderers = [&Head];\n"
        "        sampler \"Sampler2\" : Curve = &Grow;\n"
        "        sampler \"Sampler3\" : Curve = &Fade;\n"
        "    }\n"
        "    root auto;\n"
        "    init {\n"
        "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; \"Velocity\" : "
        "f32x3; "
        "\"Tint\" : f32; \"Still\" : f32; }\n"
        "        self.invLife = rcp(rand(1.5, 2.5));\n"
        "        Position = #f32x3(0.0, 0.0, 0.0);\n"
        "        Enabled = true;\n"
        "        Size = rand(0.2, 0.6);\n"
        "        Velocity = #f32x3(1.0, 0.0, 2.0);\n"
        "        Tint = rand(0.5, 1.0);\n"
        "        Still = 0.25;\n"
        "    }\n"
        "    evolve {\n"
        "        needs { \"Position\" : f32x3; \"Velocity\" : f32x3; \"Color\" : f32x4; \"Glow\" : "
        "f32; "
        "\"Tint\" : f32; }\n"
        "        let p : f32x3 = Position;\n"
        "        let v : f32x3 = Velocity;\n"
        "        physics.integrate(position = p, velocity = v, acceleration = #f32x3(0.0, 0.0, "
        "-9.8), "
        "wind = #f32x3(1.0, 0.0, 0.0), mass = 2.0, drag = 1.0);\n"
        "        Position = p;\n"
        "        Velocity = v;\n"
        "        Color = Sampler3.sample(self.lifeRatio) * Tint.xxxx;\n"
        "        Glow = Sampler2.sample(self.lifeRatio);\n"
        "    }\n"
        "    bind Head {\n"
        "        \"Position\" -> Position;\n"
        "        \"Enabled\" -> Enabled;\n"
        "        \"Size\" -> SizeScale;\n"
        "        \"Color\" -> Color;\n"
        "    }\n"
        "}\n"
        "layer Drifter {\n"
        "    properties {\n"
        "        Renderers = [&Tail];\n"
        "    }\n"
        "    root auto;\n"
        "    init {\n"
        "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; \"Velocity\" : "
        "f32x3; "
        "\"Wind\" : f32x3; }\n"
        "        self.invLife = 1.0;\n"
        "        let push : f32x3 = vrand() * 3.0.xxx;\n"
        "        Position = #f32x3(0.0, 0.0, 0.0);\n"
        "        Enabled = true;\n"
        "        Size = 1.0;\n"
        "        Velocity = push;\n"
        "        Wind = push;\n"
        "    }\n"
        "    evolve {\n"
        "        needs { \"Position\" : f32x3; \"Velocity\" : f32x3; \"Wind\" : f32x3; }\n"
        "        let p : f32x3 = Position;\n"
        "        let v : f32x3 = Velocity;\n"
        "        physics.integrate(position = p, velocity = v, wind = Wind, drag = 1.0);\n"
        "        Position = p;\n"
        "        Velocity = v;\n"
        "    }\n"
        "    bind Tail {\n"
        "        \"Position\" -> Position;\n"
        "        \"Enabled\" -> Enabled;\n"
        "        \"Size\" -> SizeScale;\n"
        "    }\n"
        "}\n";
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx",
         "import \"stdlib/templates.cfx\";\nimport \"stdlib/physics.cfx\";\n"},
        {dir + "samplers.cfx", samplers},
        {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

/// The decompiled name of a field authored as @p authored (`Size` reads back
/// as `pSize` when a renderer binds it, `sTint` when none does).
std::string FieldNamed(const cr::Layer& l, const std::string& authored) {
    for (const cr::Field& f : l.fields)
        if (f.name.size() == authored.size() + 1 &&
            f.name.compare(1, std::string::npos, authored) == 0)
            return f.name;
    return {};
}

/// The drawn layer that has a field authored as @p authored.
const cr::Layer* LayerWithField(const cr::EffectModel& m, const std::string& authored) {
    for (const cr::Layer& l : m.layers)
        if (l.Drawn() && !FieldNamed(l, authored).empty())
            return &l;
    return nullptr;
}

const corn_dag::StreamReading* StreamOf(const corn_dag::LayerReading& r, const std::string& field) {
    for (const corn_dag::StreamReading& s : r.streams)
        if (s.field == field)
            return &s;
    return nullptr;
}

} // namespace

TEST_CASE("corn_dag: the classifiers recover the forms an effect states", "[cornsc2][dag]") {
    const corn_sim::Built built = corn_sim::BuildBundle(FormsBundle(), "forms.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> bytes = ReadAll(built.pkb);
    const cr::ReadResult read = cr::ReadEffect(bytes);
    INFO(read.error);
    REQUIRE(read.model);
    const cr::EffectModel& m = *read.model;
    const cr::Layer* forms = LayerWithField(m, "Tint");
    REQUIRE(forms);
    const cr::Layer* drifter = LayerWithField(m, "Wind");
    REQUIRE(drifter);

    // Fields by name: a random draw in a CornSyrup-built drawn layer shifts its
    // renderer's stream indices (B9), so the streams are not taken from it.
    corn_dag::ClassifyOptions options;
    for (const char* f : {"Size", "Glow", "Color", "Still", "Tint"})
        options.fields.push_back(FieldNamed(*forms, f));
    options.position = FieldNamed(*forms, "Position");
    const corn_dag::LayerReading reading = corn_dag::Classify(m, *forms, options);

    SECTION("the lifetime range") {
        const corn_dag::LifetimeReading& lt = reading.lifetime;
        INFO(lt.why);
        REQUIRE(lt.classified);
        CHECK_FALSE(lt.infinite);
        CHECK(lt.lo >= 1.5);
        CHECK(lt.lo < 1.52);
        CHECK(lt.hi <= 2.5);
        CHECK(lt.hi > 2.48);
    }

    SECTION("each stream's form") {
        const auto* size = StreamOf(reading, FieldNamed(*forms, "Size"));
        REQUIRE(size);
        INFO(size->why);
        CHECK(size->form == corn_dag::Form::AffineRandom);
        CHECK_THAT(size->lo[0], WithinAbs(0.2, 0.01));
        CHECK_THAT(size->hi[0], WithinAbs(0.6, 0.01));
        CHECK((size->depends & corn_dag::kBirthRandom) != 0);

        const auto* still = StreamOf(reading, FieldNamed(*forms, "Still"));
        REQUIRE(still);
        CHECK(still->form == corn_dag::Form::Constant);
        CHECK_THAT(still->lo[0], WithinAbs(0.25, 1e-9));

        const auto* glow = StreamOf(reading, FieldNamed(*forms, "Glow"));
        REQUIRE(glow);
        INFO(glow->why);
        REQUIRE(glow->form == corn_dag::Form::LifeCurve);
        const cr::Sampler* grow = forms->FindSampler("Sampler2");
        REQUIRE(grow);
        for (std::size_t k = 0; k < glow->table.size(); ++k) {
            const f32 lr = static_cast<f32>(glow->at[k]);
            CHECK_THAT(glow->table[k][0], WithinAbs(grow->curve.Sample(lr)[0], 1e-6));
        }

        const auto* colour = StreamOf(reading, FieldNamed(*forms, "Color"));
        REQUIRE(colour);
        INFO(colour->why);
        CHECK(colour->form == corn_dag::Form::LifeTimesRandom);
        // A draw over [0.5, 1] about its middle 0.75.
        CHECK_THAT(colour->lo[0], WithinAbs(0.5 / 0.75, 0.02));
        CHECK_THAT(colour->hi[0], WithinAbs(1.0 / 0.75, 0.02));
    }

    SECTION("drag toward a wind reads as gravity a + k w") {
        const corn_dag::MotionReading& mo = reading.motion;
        INFO(mo.why);
        REQUIRE(mo.classified);
        CHECK(mo.velocity == FieldNamed(*forms, "Velocity"));
        CHECK(mo.exact);
        CHECK_THAT(mo.drag, WithinAbs(0.5, 1e-4));
        CHECK_THAT(mo.gravity[0], WithinAbs(0.5, 1e-3));
        CHECK_THAT(mo.gravity[1], WithinAbs(0.0, 1e-3));
        CHECK_THAT(mo.gravity[2], WithinAbs(-9.8, 1e-3));
        CHECK_FALSE(mo.constantVelocity);
    }

    SECTION("trap 7: a wind that is the birth velocity keeps it") {
        corn_dag::ClassifyOptions o;
        o.fields = {FieldNamed(*drifter, "Size")};
        o.position = FieldNamed(*drifter, "Position");
        const corn_dag::LayerReading r = corn_dag::Classify(m, *drifter, o);
        INFO(r.motion.why);
        REQUIRE(r.motion.classified);
        CHECK(r.motion.constantVelocity);
    }
}

TEST_CASE("corn_dag: the evaluator agrees with cornflakes particle by particle", "[cornsc2][dag]") {
    const corn_sim::Built built = corn_sim::BuildBundle(FormsBundle(), "forms.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const cr::ReadResult read = cr::ReadEffect(ReadAll(built.pkb));
    REQUIRE(read.model);
    const cr::Layer* forms = LayerWithField(*read.model, "Tint");
    REQUIRE(forms);
    REQUIRE(forms->evolve);

    std::string error;
    std::unique_ptr<corn_sim::Effect> effect = corn_sim::Effect::Load(built.pkb, error);
    INFO(error);
    REQUIRE(effect);
    effect->Run(45, 1.0f / 30.0f);
    std::optional<std::size_t> layer;
    for (std::size_t l = 0; l < effect->LayerCount(); ++l)
        if (!effect->Field(l, "Tint").empty())
            layer = l;
    REQUIRE(layer);
    const auto tint = effect->Field(*layer, "Tint");
    const auto size = effect->Field(*layer, "Size");
    const auto colour = effect->Field(*layer, "Color");
    const auto glow = effect->Field(*layer, "Glow");
    const auto invLife = effect->Field(*layer, "self.invLife");
    const auto ratios = effect->LifeRatios(*layer);
    REQUIRE(tint.size() > 20);
    REQUIRE(colour.size() == tint.size());

    corn_dag::Evaluator evolve(*read.model, *forms, *forms->evolve);
    const std::string tintName = FieldNamed(*forms, "Tint");
    const std::string colourName = FieldNamed(*forms, "Color");
    const std::string glowName = FieldNamed(*forms, "Glow");
    double worst = 0.0;
    for (std::size_t i = 0; i < tint.size(); ++i) {
        // The birth draws land where the reading says they do.
        CHECK(size[i][0] >= 0.2f - 1e-6f);
        CHECK(size[i][0] <= 0.6f + 1e-6f);
        if (!invLife.empty()) {
            CHECK(1.0 / invLife[i][0] >= 1.5 - 1e-4);
            CHECK(1.0 / invLife[i][0] <= 2.5 + 1e-4);
        }
        // The look streams, recomputed from the particle's own state.
        corn_dag::Fields f;
        corn_dag::Value t;
        t.v[0] = tint[i][0];
        f[tintName] = t;
        f["self.lifeRatio"] = corn_dag::Value{{ratios[i], 0, 0, 0}, 1, false};
        corn_dag::Rng rng(1);
        corn_dag::Scene scene;
        evolve.Run(f, scene, rng);
        for (int k = 0; k < 4; ++k)
            worst = std::max(worst, std::abs(f[colourName].v[k] - colour[i][k]));
        worst = std::max(worst, std::abs(f[glowName].v[0] - glow[i][0]));
    }
    INFO("particles " << tint.size());
    CHECK(worst < 1e-4);

    SECTION("one integration step, particle by particle") {
        const auto ids = effect->Ids(*layer);
        const auto pos = effect->Field(*layer, "Position");
        const auto vel = effect->Field(*layer, "Velocity");
        effect->Tick(1.0f / 30.0f);
        const auto ids2 = effect->Ids(*layer);
        const auto pos2 = effect->Field(*layer, "Position");
        const auto vel2 = effect->Field(*layer, "Velocity");
        const auto ratios2 = effect->LifeRatios(*layer);
        const std::string posName = FieldNamed(*forms, "Position");
        const std::string velName = FieldNamed(*forms, "Velocity");
        u32 stepped = 0;
        double err = 0.0;
        for (std::size_t j = 0; j < ids2.size(); ++j) {
            const auto it = std::find(ids.begin(), ids.end(), ids2[j]);
            if (it == ids.end())
                continue;
            const std::size_t i = static_cast<std::size_t>(it - ids.begin());
            corn_dag::Fields f;
            f[tintName] = corn_dag::Value{{tint[i][0], 0, 0, 0}, 1, false};
            f[posName] = corn_dag::Value{{pos[i][0], pos[i][1], pos[i][2], 0}, 3, false};
            f[velName] = corn_dag::Value{{vel[i][0], vel[i][1], vel[i][2], 0}, 3, false};
            f["self.lifeRatio"] = corn_dag::Value{{ratios2[j], 0, 0, 0}, 1, false};
            corn_dag::Rng rng(1);
            corn_dag::Scene scene;
            scene.dt = 1.0 / 30.0;
            evolve.Run(f, scene, rng);
            for (int k = 0; k < 3; ++k) {
                err = std::max(err, std::abs(f[posName].v[k] - pos2[j][k]));
                err = std::max(err, std::abs(f[velName].v[k] - vel2[j][k]));
            }
            ++stepped;
        }
        INFO("particles stepped " << stepped);
        CHECK(stepped > 10);
        CHECK(err < 1e-4);
    }

    SECTION("births per frame from the emitter's generate") {
        const cr::Layer* emitter = AtDepth(*read.model, 1);
        REQUIRE(emitter);
        REQUIRE(emitter->init);
        REQUIRE(emitter->evolve);
        // Our emitter alone, frame by frame, against cornflakes' running total.
        const auto lag = [&](bool newbornShare) {
            std::unique_ptr<corn_sim::Effect> fresh = corn_sim::Effect::Load(built.pkb, error);
            REQUIRE(fresh);
            fresh->SetNewbornShare(newbornShare);
            corn_dag::Evaluator init(*read.model, *emitter, *emitter->init);
            corn_dag::Evaluator step(*read.model, *emitter, *emitter->evolve);
            corn_dag::Fields f;
            corn_dag::Rng rng(1);
            corn_dag::Scene scene;
            init.Run(f, scene, rng);
            u64 ours = 0;
            std::vector<long long> offsets;
            for (int frame = 0; frame < 30; ++frame) {
                fresh->Tick(1.0f / 30.0f);
                step.Run(f, scene, rng);
                for (const auto& [event, n] : step.Kicked())
                    ours += n;
                offsets.push_back(static_cast<long long>(fresh->Spawned(*layer)) -
                                  static_cast<long long>(ours));
            }
            // The same count every frame, up to a constant lag of whole frames.
            std::string trace;
            for (const long long o : offsets)
                trace += std::to_string(o) + " ";
            INFO("cornflakes - ours, per frame: " << trace);
            for (std::size_t k = 1; k < offsets.size(); ++k)
                CHECK(offsets[k] == offsets.back());
            return offsets.back();
        };
        // Cornflakes runs the emitter a frame after the root spawns it. B2
        // leaves that be: the timeline's event at 0 opens its frame, so, as
        // the game's EventStream places it, the emitter has the whole frame.
        CHECK(lag(false) == -1);
        CHECK(lag(true) == -1);
    }
}

// ---------------------------------------------------------------------------
// The five carriers out of the Warcraft III storage (Definitive art), held to
// values read by hand from their decompiled CFX.
// ---------------------------------------------------------------------------

namespace {

struct Wc3Storage {
    io::FileContentProvider provider;
    std::vector<std::string> pkbs, mdxs;
    std::string skip;

    Wc3Storage() {
        provider.SetGame(ProductId::Wc3);
        const std::string root = provider.GamePath(ProductId::Wc3);
        if (root.empty()) {
            skip = "no Warcraft III install";
            return;
        }
        provider.SetInstallPath(root);
        if (!provider.HasCasc()) {
            skip = "no Warcraft III storage at " + root;
            return;
        }
        provider.SetArtTier(Wc3ArtTier::Definitive);
        for (const std::string& file : provider.ListFiles("", true)) {
            std::string l = file;
            for (char& c : l)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (l.size() > 4 && l.compare(l.size() - 4, 4, ".pkb") == 0)
                pkbs.push_back(file);
            else if (l.size() > 4 && l.compare(l.size() - 4, 4, ".mdx") == 0)
                mdxs.push_back(file);
        }
    }

    std::shared_ptr<const cr::EffectModel> Read(const std::string& leaf) {
        for (const std::string& file : pkbs) {
            std::string l = file;
            for (char& c : l)
                c = static_cast<char>(
                    std::tolower(static_cast<unsigned char>(c == '\\' ? '/' : c)));
            if (l.size() < leaf.size() ||
                l.compare(l.size() - leaf.size(), leaf.size(), leaf) != 0 ||
                (l.size() > leaf.size() && l[l.size() - leaf.size() - 1] != '/'))
                continue;
            const std::optional<std::vector<u8>> bytes = provider.ReadFile(file);
            REQUIRE(bytes);
            const cr::ReadResult read = cr::ReadEffect(*bytes);
            INFO(file << ": " << read.error);
            REQUIRE(read.model);
            return read.model;
        }
        FAIL("no " << leaf << " among " << pkbs.size() << " .pkb, e.g. "
                   << (pkbs.empty() ? "" : pkbs.front()));
        return nullptr;
    }
};

Wc3Storage& Storage() {
    static Wc3Storage storage;
    return storage;
}

std::vector<const cr::Layer*> DrawnLayers(const cr::EffectModel& m) {
    std::vector<const cr::Layer*> out;
    for (const cr::Layer& l : m.layers)
        if (l.Drawn())
            out.push_back(&l);
    return out;
}

const cr::Sampler* SamplerOfKind(const cr::Layer& l, cr::SamplerKind kind, std::size_t nth = 0) {
    for (const cr::Sampler& s : l.samplers)
        if (s.kind == kind && nth-- == 0)
            return &s;
    return nullptr;
}

} // namespace

TEST_CASE("corn_read: the cross-check carriers read as by hand", "[cornsc2][read][casc]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);

    SECTION("smokesmudge: one alpha-blended 8 x 8 flipbook with soft edges") {
        const auto m = storage.Read("doodads/lordaeronsummer/props/smokesmudge/smokesmudge.pkb");
        const auto drawn = DrawnLayers(*m);
        REQUIRE(drawn.size() == 1);
        const cr::Layer& smoke = *drawn[0];
        CHECK(smoke.depth == 2);
        REQUIRE(smoke.renderers.size() == 1);
        const cr::Renderer& r = smoke.renderers[0];
        CHECK(r.blend == cr::Blend::Blend);
        CHECK(r.billboardMode == 0);
        CHECK(r.drawOrder == -1);
        CHECK(r.atlas);
        CHECK(r.atlasX == 8);
        CHECK(r.atlasY == 8);
        CHECK(r.softParticles);
        CHECK_THAT(r.softDistance, WithinAbs(1.0, 1e-6));
        CHECK(r.diffuse == "_DE.w3mod/Textures/FX/Flipbooks/FB_SmokeBlur_BW_8x8.tif");
        const cr::Sampler* size = smoke.FindSampler("Sampler2");
        REQUIRE(size);
        REQUIRE(size->kind == cr::SamplerKind::Curve);
        CHECK_THAT(size->curve.Sample(0.0f)[0], WithinAbs(0.74312663, 1e-6));
        CHECK_THAT(size->curve.Sample(1.0f)[0], WithinAbs(1.6375641, 1e-6));
        const cr::Sampler* colour = smoke.FindSampler("Sampler4");
        REQUIRE(colour);
        CHECK(colour->curve.components == 4);
        CHECK(colour->curve.times.size() == 3);
        CHECK_THAT(colour->curve.Sample(0.19146864f)[3], WithinAbs(0.3647059, 1e-6));
    }

    SECTION("stampede: the dust cylinder stands half a unit up, not sideways") {
        const auto m = storage.Read("abilities/spells/other/stampede/stampedeimpactdust.pkb");
        bool found = false;
        for (const cr::Layer* l : DrawnLayers(*m)) {
            for (const cr::Sampler& s : l->samplers) {
                if (s.kind != cr::SamplerKind::Shape || s.shape.type != cr::ShapeType::Cylinder ||
                    std::abs(s.shape.radius - 0.6f) > 1e-6f)
                    continue;
                found = true;
                CHECK_THAT(s.shape.innerRadius, WithinAbs(0.075, 1e-6));
                CHECK(s.shape.dimensionality == cr::Dimensionality::Surface);
                CHECK_THAT(s.shape.position[1], WithinAbs(0.0, 1e-6));
                CHECK_THAT(s.shape.position[2], WithinAbs(0.5, 1e-6));
            }
        }
        CHECK(found);
    }

    SECTION("sentryward: a half-unit sphere and a linear colour curve") {
        const auto m = storage.Read("units/orc/sentryward/sentryward.pkb");
        const auto drawn = DrawnLayers(*m);
        REQUIRE(drawn.size() == 2);
        const cr::Sampler* sphere = nullptr;
        const cr::Sampler* colour = nullptr;
        for (const cr::Layer* l : drawn) {
            if (const cr::Sampler* s = SamplerOfKind(*l, cr::SamplerKind::Shape))
                sphere = s;
            if (const cr::Sampler* s = l->FindSampler("Sampler2");
                s && s->kind == cr::SamplerKind::Curve)
                colour = s;
        }
        REQUIRE(sphere);
        CHECK(sphere->shape.type == cr::ShapeType::Sphere);
        CHECK_THAT(sphere->shape.radius, WithinAbs(0.5, 1e-6));
        REQUIRE(colour);
        CHECK(colour->curve.tangents.empty());
        // Halfway between the first two keys, linearly.
        const f32 mid = 0.4264917f / 2;
        CHECK_THAT(colour->curve.Sample(mid)[0], WithinAbs((0.46590543 + 0.35089967) / 2, 1e-5));
        CHECK_THAT(colour->curve.Sample(mid)[3], WithinAbs(0.5, 1e-5));
    }

    SECTION("arrowmissile: the impact sparks hang off the head's death") {
        const auto m = storage.Read("abilities/weapons/arrow/arrowmissile.pkb");
        const cr::Layer* head = nullptr;
        for (const cr::Layer& l : m->layers)
            for (const i32 e : l.events)
                if (m->eventSlots[static_cast<std::size_t>(e)].name == "__e_OnDeath" &&
                    m->eventSlots[static_cast<std::size_t>(e)].targets.size() == 2)
                    head = &l;
        REQUIRE(head);
        CHECK(head->live);
        CHECK(head->needsEvolveOnDeath);
        const cr::Sampler* volume = nullptr;
        for (const cr::Layer* l : DrawnLayers(*m))
            for (const cr::Sampler& s : l->samplers)
                if (s.kind == cr::SamplerKind::Shape && std::abs(s.shape.radius - 2.0f) < 1e-6f)
                    volume = &s;
        REQUIRE(volume);
        CHECK(volume->shape.dimensionality == cr::Dimensionality::Volume);
        CHECK_THAT(volume->shape.innerRadius, WithinAbs(1.16, 1e-6));
        CHECK_THAT(volume->shape.height, WithinAbs(2.0, 1e-6));
        CHECK_THAT(volume->shape.position[2], WithinAbs(1.5, 1e-6));
    }

    SECTION("hero_glow: plane-aligned flares drawn behind the rest") {
        const auto m = storage.Read("sharedfx/hero_glow/hero_glow.pkb");
        const auto drawn = DrawnLayers(*m);
        REQUIRE_FALSE(drawn.empty());
        for (const cr::Layer* l : drawn)
            for (const cr::Renderer& r : l->renderers) {
                CHECK(r.billboardMode == 5);
                CHECK(r.drawOrder == -10);
                CHECK(r.softParticles);
            }
    }
}

// P3.6: a step that casts rays at the scene, stepped into a ground plane: its
// bounce and the hit that kills, against the constants of its program.
TEST_CASE("corn_dag: a step's bounce off the ground reads as its program states",
          "[cornsc2][dag][casc]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    // Each drawn layer's in the tier's file, read in a calm scene as the fit
    // reads it.
    const auto collisions = [&](const std::string& leaf, Wc3ArtTier tier = Wc3ArtTier::Definitive) {
        std::vector<corn_dag::MotionReading::Collision> out;
        storage.provider.SetArtTier(tier);
        const auto m = storage.Read(leaf);
        storage.provider.SetArtTier(Wc3ArtTier::Definitive);
        corn_dag::ClassifyOptions o;
        o.calm = true;
        o.seeds = 16;
        o.corners = 4;
        for (const cr::Layer* l : DrawnLayers(*m))
            if (const auto c = corn_dag::Classify(*m, *l, o).motion.collision; c.collides)
                out.push_back(c);
        return out;
    };
    const auto has = [](const std::vector<corn_dag::MotionReading::Collision>& cs, f64 e, u32 dieOn) {
        for (const auto& c : cs)
            if (c.read && std::abs(c.restitution - e) < 1e-4 && std::abs(c.friction - e) < 1e-4 &&
                c.dieOn == dieOn)
                return true;
        return false;
    };

    SECTION("the building's sparks: 0.18 off along the ground, 1.82 off into it, never killed") {
        const auto cs = collisions("sharedfx/humanbuildingbirth_small/humanbuildingbirth_small.pkb",
                                   Wc3ArtTier::Reforged);
        REQUIRE_FALSE(cs.empty());
        CHECK(has(cs, 0.82, 0));
    }

    SECTION("the mortar's sparks: 0.5 and 1.5 off, killed past 50 bounces") {
        const auto cs = collisions("abilities/weapons/mortar/mortarmissile.pkb");
        REQUIRE_FALSE(cs.empty());
        CHECK(has(cs, 0.5, 51));
    }

    SECTION("the rocket's embers: killed by the hit, which leaves their velocity") {
        const auto cs = collisions("abilities/weapons/rocketmissile/rocketmissile.pkb");
        bool killed = false;
        for (const auto& c : cs)
            killed = killed || (c.read && c.dieOn == 1);
        CHECK(killed);
    }
}

TEST_CASE("corn_dag: a position no velocity moves is read off its path", "[cornsc2][dag][casc]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    const auto readings = [&](const std::string& leaf, Wc3ArtTier tier) {
        std::vector<std::pair<std::string, corn_dag::MotionReading>> out;
        storage.provider.SetArtTier(tier);
        const auto m = storage.Read(leaf);
        storage.provider.SetArtTier(Wc3ArtTier::Definitive);
        corn_dag::ClassifyOptions o;
        o.calm = true;
        o.seeds = 16;
        o.corners = 4;
        for (const cr::Layer* l : DrawnLayers(*m))
            out.emplace_back(l->name, corn_dag::Classify(*m, *l, o).motion);
        return out;
    };

    SECTION(
        "the headhunter's whisps: a shape offset a constant steps up, no velocity and no gravity") {
        // sPosition is the shape's draw, stepped by (0, 0, 0.5)·dt; the drawn
        // position reads it. It was taken for a velocity under a gravity.
        bool found = false;
        for (const auto& [name, mo] :
             readings("abilities/spells/orc/trollberserk/headhunterweaponsleft.pkb",
                      Wc3ArtTier::Reforged)) {
            if (name != "FBWhispBW8x8")
                continue;
            found = true;
            INFO(mo.why);
            REQUIRE(mo.classified);
            CHECK(mo.pathRead);
            CHECK(mo.velocity.empty());
            CHECK(mo.pathError < 1e-3);
            CHECK(mo.drag == 0.0);
            CHECK(std::abs(mo.gravity[0]) + std::abs(mo.gravity[1]) + std::abs(mo.gravity[2]) <
                  1e-6);
            REQUIRE_FALSE(mo.birthVelocities.empty());
            for (const auto& v : mo.birthVelocities) {
                CHECK(std::abs(v[0]) + std::abs(v[1]) < 1e-6);
                CHECK(std::abs(v[2] - 0.5) < 1e-6);
            }
        }
        CHECK(found);
    }
}

TEST_CASE("corn_dag: spun offsets and what spawners hand are read, not refused",
          "[cornsc2][dag][casc]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    const auto reading = [&](const std::string& leaf, Wc3ArtTier tier, const std::string& name) {
        storage.provider.SetArtTier(tier);
        const auto m = storage.Read(leaf);
        storage.provider.SetArtTier(Wc3ArtTier::Definitive);
        corn_dag::ClassifyOptions o;
        o.calm = true;
        o.seeds = 32;
        o.corners = 4;
        for (const cr::Layer* l : DrawnLayers(*m))
            if (l->name == name)
                return std::optional(corn_dag::Classify(*m, *l, o));
        return std::optional<corn_dag::LayerReading>();
    };

    SECTION("flame strike's sparks: an offset spun about z each step, read as an orbit") {
        // The step turns its offset by dt·ω, ω = −0.63 to −3.77 rad/s, and
        // adds a rise: no scalar damping of a velocity, but an orbit.
        const auto r = reading("abilities/spells/human/flamestrike/flamestrike.pkb",
                               Wc3ArtTier::Reforged, "FlareAmberBW4x2");
        REQUIRE(r);
        const corn_dag::MotionReading& mo = r->motion;
        INFO(mo.why);
        REQUIRE(mo.classified);
        CHECK(mo.pathRead);
        CHECK(mo.velocity.empty());
        CHECK(mo.pathError <= 0.1);
        REQUIRE(mo.orbits.size() >= mo.seeded);
        u32 turning = 0;
        for (std::size_t i = 0; i < mo.seeded; ++i) {
            CHECK(mo.orbits[i] <= 1e-9);
            CHECK(mo.orbits[i] >= -3.8);
            turning += mo.orbits[i] < -0.6 ? 1 : 0;
        }
        // Those born near the axis read no turn.
        CHECK(turning * 2 > mo.seeded);
    }

    SECTION("the flamelord's whisps: a turn by now less the time kept last step, an orbit") {
        // (scene.time − the time it kept) is the step's own length: born
        // later, the path is the same, so it is read as the age reads it.
        const auto r = reading("sharedfx/heroflamelord/heroflamelordbase.pkb", Wc3ArtTier::Reforged,
                               "FBWhispBW8x8");
        REQUIRE(r);
        const corn_dag::MotionReading& mo = r->motion;
        INFO(mo.why);
        REQUIRE(mo.classified);
        CHECK(mo.pathRead);
        REQUIRE(mo.orbits.size() >= mo.seeded);
        REQUIRE(mo.seeded > 0);
        for (std::size_t i = 0; i < mo.seeded; ++i) {
            CHECK(mo.orbits[i] >= 1.2);
            CHECK(mo.orbits[i] <= 1.95);
        }
    }

    SECTION("the firewall's sparks: each lives as long as its own spawn hands it") {
        // Two spawners hand a life each of their own: 0.02 to 0.12 s and
        // 0.11 to 0.81 s, one draw per spawner particle.
        const auto r = reading("doodads/cinematic/firewall/firewall.pkb", Wc3ArtTier::Classic,
                               "FlareSimpleBW3");
        REQUIRE(r);
        const corn_dag::LifetimeReading& life = r->lifetime;
        INFO(life.why);
        REQUIRE(life.classified);
        CHECK(life.handed);
        CHECK_FALSE(life.infinite);
        CHECK(life.lo >= 0.02 - 1e-4);
        CHECK(life.lo < 0.12);
        CHECK(life.hi > 0.4);
        CHECK(life.hi <= 0.81 + 1e-4);
    }

    SECTION("the crypt fiend's missile: a size handed only in flight is read flying") {
        // Its spawner lays a trail by distance and hands each spawn a size
        // (15 to 25, on a curve peaking near 0.03 as the source draws it): at
        // rest it hands nothing, and the size was held at 0.
        const auto r = reading("abilities/weapons/cryptfiendmissile/cryptfiendmissile.pkb",
                               Wc3ArtTier::Reforged, "CleanwaveSoftBW");
        REQUIRE(r);
        CHECK(r->handedMeans);
        const corn_dag::StreamReading* size = nullptr;
        for (const corn_dag::StreamReading& stream : r->streams)
            if (stream.field == "pSize")
                size = &stream;
        REQUIRE(size != nullptr);
        INFO(size->why);
        CHECK(size->form != corn_dag::Form::Unclassified);
        f64 peak = 0.0;
        for (f64 at = 0.0; at <= 1.0; at += 0.125)
            peak = std::max(peak, size->At(at)[0]);
        CHECK(peak > 0.01);
    }
}

TEST_CASE("corn_dag: an axial quad's centre against the point its velocity moves",
          "[cornsc2][dag][casc]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    const auto reading = [&](const std::string& leaf, Wc3ArtTier tier, const std::string& layer) {
        storage.provider.SetArtTier(tier);
        const auto m = storage.Read(leaf);
        storage.provider.SetArtTier(Wc3ArtTier::Definitive);
        // As the fit reads it, corners and all.
        corn_dag::ClassifyOptions o;
        o.calm = o.persist = o.emitterAtRest = true;
        for (const cr::Layer* l : DrawnLayers(*m))
            if (l->name == layer)
                return std::optional(corn_dag::Classify(*m, *l, o));
        return std::optional<corn_dag::LayerReading>();
    };
    const auto ahead = [](const corn_dag::LayerReading& r, const std::string& field) {
        for (const corn_dag::StreamReading& s : r.streams)
            if (s.field == field)
                return s.ahead;
        return 0.0;
    };

    SECTION("the Ascended Light's rays start at their emitter: read at that point") {
        // pPosition is sPosition + 0.468·pAxis, pAxis = −(21 + 9·life)·r·sVelocity:
        // the quad trails the point sVelocity moves by about half its length.
        const auto r = reading("sharedfx/ascendedlight/ascendedlightdim.pkb", Wc3ArtTier::Classic,
                               "LightconeV");
        REQUIRE(r);
        const corn_dag::MotionReading& mo = r->motion;
        INFO(mo.why);
        REQUIRE(mo.classified);
        CHECK(mo.velocity == "sVelocity");
        CHECK(mo.anchorAxis == "pAxis");
        CHECK(std::abs(mo.anchor - 0.468) < 1e-6);
        CHECK(std::abs(ahead(*r, "pAxis") + 0.468) < 1e-6);
        // The point sVelocity moves starts at the emitter, the push toward the
        // camera dropped.
        CHECK(mo.birthPosition.form == corn_dag::Form::Constant);
        for (const auto& p : mo.birthPoints)
            CHECK(std::abs(p[0]) + std::abs(p[1]) + std::abs(p[2]) < 1e-6);
    }

    SECTION("the priest's spheroids stand a quarter of their length off the point: no Trail") {
        // A spheroid's caps reach a size past each end of its axis, so a
        // Trail would not draw it from its point; the drawn position stays,
        // and each flare launches along its place from the emitter.
        const auto r = reading("units/human/priest/priestattack.pkb", Wc3ArtTier::Definitive,
                               "FlareSimple01BW");
        REQUIRE(r);
        const corn_dag::MotionReading& mo = r->motion;
        INFO(mo.why);
        REQUIRE(mo.classified);
        CHECK(mo.anchorAxis.empty());
        CHECK(std::abs(ahead(*r, "pAxis") + 0.286) < 1e-6);
        CHECK(std::abs(ahead(*r, "pAxis2") + 0.26) < 1e-6);
        REQUIRE(mo.birthPoints.size() == mo.birthVelocities.size());
        f64 farthest = 0.0;
        for (const auto& p : mo.birthPoints)
            farthest = std::max(farthest, std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]));
        INFO("frames " << static_cast<int>(mo.positionFrame) << " "
                       << static_cast<int>(mo.velocityFrame));
        CHECK(farthest > 0.01);
        for (std::size_t i = 0; i < mo.birthPoints.size(); ++i) {
            const auto& p = mo.birthPoints[i];
            const auto& v = mo.birthVelocities[i];
            const std::array<f64, 3> c{p[1] * v[2] - p[2] * v[1], p[2] * v[0] - p[0] * v[2],
                                       p[0] * v[1] - p[1] * v[0]};
            const f64 pp = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            const f64 vv = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            INFO(i << ": (" << p[0] << " " << p[1] << " " << p[2] << ") (" << v[0] << " " << v[1]
                   << " " << v[2] << ")");
            CHECK(std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]) <= 1e-6 * (pp * vv + 1e-9));
        }
    }
}

// P0.2: the five carriers run in cornflakes, and every stateless drawn stream
// of every drawn layer recomputed by the evaluator from each particle's own
// fields. A stream is stateless when its evolve store reads no field evolve
// stores (itself included) and nothing but life, draws, attributes and dt.
TEST_CASE("corn_dag: the carriers' look streams agree with cornflakes", "[cornsc2][dag][casc]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    // Frames run, flight speed (sim units/s), and whether a stateless stream
    // must be found: hero_glow's are driven by the scene clock, left to G2.
    struct Carrier {
        const char* leaf;
        u32 frames;
        f32 speed;
        bool expect;
    };
    const Carrier carriers[] = {
        {"doodads/lordaeronsummer/props/smokesmudge/smokesmudge.pkb", 60, 0.0f, true},
        {"abilities/spells/other/stampede/stampedeimpactdust.pkb", 8, 0.0f, true},
        {"units/orc/sentryward/sentryward.pkb", 60, 0.0f, true},
        {"abilities/weapons/arrow/arrowmissile.pkb", 20, 9.0f, true},
        {"sharedfx/hero_glow/hero_glow.pkb", 60, 0.0f, false},
    };
    for (const Carrier& carrier : carriers) {
        const char* leaf = carrier.leaf;
        INFO(leaf);
        std::vector<u8> bytes;
        for (const std::string& file : storage.pkbs) {
            std::string l = file;
            for (char& c : l)
                c = static_cast<char>(
                    std::tolower(static_cast<unsigned char>(c == '\\' ? '/' : c)));
            if (l.size() >= std::strlen(leaf) &&
                l.compare(l.size() - std::strlen(leaf), std::string::npos, leaf) == 0) {
                bytes = *storage.provider.ReadFile(file);
                break;
            }
        }
        REQUIRE_FALSE(bytes.empty());
        const cr::ReadResult read = cr::ReadEffect(bytes);
        REQUIRE(read.model);
        const std::filesystem::path pkb =
            std::filesystem::temp_directory_path() / "corn_dag_carrier.pkb";
        std::ofstream(pkb, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        std::string error;
        std::unique_ptr<corn_sim::Effect> effect = corn_sim::Effect::Load(pkb, error);
        INFO(error);
        REQUIRE(effect);
        for (u32 frame = 0; frame < carrier.frames; ++frame) {
            effect->SetEmitterPosition(carrier.speed * frame / 30.0f, 0.0f, 0.0f);
            effect->Tick(1.0f / 30.0f);
        }

        u32 streamsChecked = 0;
        for (const cr::Layer& layer : read.model->layers) {
            if (!layer.Drawn() || !layer.evolve)
                continue;
            // The cornflakes layer: the same number of fields and the same
            // textures. A field is then the one at the same place in `Fields[]`
            // (a shipped effect's names are hashed, the decompiler's renamed).
            std::optional<std::size_t> match;
            for (std::size_t l = 0; l < effect->LayerCount() && !match; ++l) {
                if (effect->Alive(l) == 0 ||
                    effect->StorageFieldNames(l).size() != layer.fields.size())
                    continue;
                const std::vector<corn_sim::Effect::Renderer> rs = effect->Renderers(l);
                bool same = rs.size() == layer.renderers.size();
                for (std::size_t r = 0; same && r < rs.size(); ++r)
                    same = rs[r].diffuse == layer.renderers[r].diffuse;
                if (same)
                    match = l;
            }
            if (!match) {
                std::printf("[corn-dag]   layer %s: no live cornflakes layer like it\n",
                            layer.name.c_str());
                continue;
            }
            const std::vector<std::string> storage = effect->StorageFieldNames(*match);
            const auto theirs = [&](std::size_t, const std::string& name) {
                for (std::size_t i = 0; i < layer.fields.size(); ++i)
                    if (layer.fields[i].name == name)
                        return effect->Field(*match, storage[i]);
                return std::vector<corn_sim::Lanes>{};
            };
            corn_dag::Evaluator evolve(*read.model, layer, *layer.evolve);
            std::vector<std::string> evolveStores;
            for (const cr::Stmt& s : layer.evolve->stmts)
                if (s.op == cr::StmtOp::Store)
                    evolveStores.push_back(s.target);
            std::vector<std::string> streams;
            for (const cr::Renderer& r : layer.renderers)
                for (const cr::RendererInput& in : r.inputs) {
                    if (in.field.empty() ||
                        std::find(streams.begin(), streams.end(), in.field) != streams.end())
                        continue;
                    const u32 d = evolve.StoreDepends(in.field);
                    if (d == 0 ||
                        (d & ~(corn_dag::kLife | corn_dag::kBirthRandom | corn_dag::kAttribute |
                               corn_dag::kDt | corn_dag::kField)) != 0) {
                        std::printf("[corn-dag]   layer %s stream %s: depends 0x%x, skipped\n",
                                    layer.name.c_str(), in.field.c_str(), d);
                        continue;
                    }
                    bool stateless = true;
                    for (const std::string& f : evolve.StoreReads(in.field))
                        stateless = stateless && std::find(evolveStores.begin(), evolveStores.end(),
                                                           f) == evolveStores.end();
                    if (stateless)
                        streams.push_back(in.field);
                    else
                        std::printf(
                            "[corn-dag]   layer %s stream %s: reads evolve state, skipped\n",
                            layer.name.c_str(), in.field.c_str());
                }
            if (streams.empty())
                continue;
            std::map<std::string, std::vector<corn_sim::Lanes>> values;
            for (const cr::Field& f : layer.fields)
                values[f.name] = theirs(*match, f.name);
            const std::vector<f32> ratios = effect->LifeRatios(*match);
            for (const std::string& s : streams) {
                const std::vector<corn_sim::Lanes>& want = values[s];
                REQUIRE(want.size() == ratios.size());
                double worst = 0.0;
                for (std::size_t i = 0; i < ratios.size() && i < 256; ++i) {
                    corn_dag::Fields f;
                    for (const cr::Field& field : layer.fields) {
                        const std::vector<corn_sim::Lanes>& v = values[field.name];
                        if (i >= v.size())
                            continue;
                        corn_dag::Value x;
                        const bool integral = field.type < 31;
                        x.integral = integral;
                        for (int k = 0; k < 4; ++k)
                            x.v[k] =
                                integral ? static_cast<f64>(corn_sim::AsInt(v[i][k])) : v[i][k];
                        f[field.name] = x;
                    }
                    f["self.lifeRatio"] = corn_dag::Value{{ratios[i], 0, 0, 0}, 1, false};
                    corn_dag::Rng rng(1);
                    corn_dag::Scene scene;
                    evolve.Run(f, scene, rng);
                    f64 err = 0.0;
                    for (int k = 0; k < std::max<int>(1, f[s].width);
                         ++k) // cornflakes leaves leftovers past the width
                        err = std::max(err, std::abs(f[s].v[k] - want[i][k]));
                    if (err >= 1e-4 && worst < 1e-4) {
                        std::printf("[corn-dag]     %s particle %zu: lifeRatio %g, ours %g, theirs "
                                    "%g; inputs:",
                                    s.c_str(), i, ratios[i], f[s].v[0], want[i][0]);
                        for (std::size_t q = 0; q < layer.fields.size(); ++q) {
                            const std::vector<corn_sim::Lanes>& v = values[layer.fields[q].name];
                            if (i < v.size())
                                std::printf(" %s(%s)=%g", layer.fields[q].name.c_str(),
                                            storage[q].c_str(), v[i][0]);
                        }
                        std::printf("\n");
                    }
                    worst = std::max(worst, static_cast<double>(err));
                }
                INFO("layer " << layer.name << " stream " << s << " over " << ratios.size()
                              << " particles");
                CHECK(worst < 1e-4);
                ++streamsChecked;
            }
        }
        std::printf("[corn-dag] %s: %u stateless drawn streams checked against cornflakes\n", leaf,
                    streamsChecked);
        if (carrier.expect)
            CHECK(streamsChecked > 0);
    }
}

// ---------------------------------------------------------------------------
// G2 (plan §3): the static reading against cornflakes over the corpus. Each
// effect runs 60 frames in cornflakes; every frame, each drawn layer's
// classified streams are held to its live particles (Rule A): a constant to
// its value, a draw to its range, a life curve to its table within 10% of the
// peak, a life curve times a draw to its factor range, the lifetime to its
// range. Each particle's draws, taken once, are held to the reading's under
// Rule B. A stream the classifier cannot read is counted, not failed.
// ---------------------------------------------------------------------------

TEST_CASE("corn_read: G2, the classified streams agree with cornflakes", "[.corn-crosscheck]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    // A path fragment narrows the run to its effects and prints each reading.
    const char* filter = std::getenv("WDX_TEST_CORN_G2_FILTER");
    std::vector<std::pair<std::string, std::vector<u8>>> effects;
    {
        std::set<std::vector<u8>> seen;
        for (const auto tier :
             {Wc3ArtTier::Classic, Wc3ArtTier::Reforged, Wc3ArtTier::Definitive}) {
            storage.provider.SetArtTier(tier);
            for (const std::string& path : storage.pkbs) {
                if (filter != nullptr && path.find(filter) == std::string::npos)
                    continue;
                std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
                if (bytes && !bytes->empty() && seen.insert(*bytes).second)
                    effects.emplace_back(path, std::move(*bytes));
            }
        }
        storage.provider.SetArtTier(Wc3ArtTier::Definitive);
    }
    struct Tally {
        u64 checked = 0, passed = 0;
    };
    std::map<std::string, Tally> tally;
    std::map<std::string, u64> unmatched;
    std::vector<std::string> failures;
    // Rule B: each distribution's two-sample KS distance against its critical
    // value at α = 0.05 (one in twenty fails by chance, reported) and at
    // 0.05 over the number of tests (the gate: Bonferroni, so the run as a
    // whole fails by chance one time in twenty).
    const auto critical = [](f64 alpha, std::size_t n, std::size_t m) {
        return std::sqrt(-0.5 * std::log(alpha / 2.0)) *
               std::sqrt(static_cast<f64>(n + m) / (static_cast<f64>(n) * static_cast<f64>(m)));
    };
    struct Distribution {
        std::string kind, what;
        f64 d = 0.0;
        std::size_t n = 0, m = 0;
    };
    std::vector<Distribution> distributions;
    std::mutex mutex;
    std::atomic<std::size_t> next{0};
    std::atomic<u32> fileId{0};
    const unsigned threads = std::max(1u, std::min(12u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (std::size_t i = next++; i < effects.size(); i = next++) {
                const auto& [name, bytes] = effects[i];
                const cr::ReadResult read = cr::ReadEffect(bytes);
                if (!read.model)
                    continue;
                const std::filesystem::path pkb = std::filesystem::temp_directory_path() /
                                                  ("corn_g2_" + std::to_string(fileId++) + ".pkb");
                std::ofstream(pkb, std::ios::binary)
                    .write(reinterpret_cast<const char*>(bytes.data()),
                           static_cast<std::streamsize>(bytes.size()));
                std::string error;
                std::unique_ptr<corn_sim::Effect> effect = corn_sim::Effect::Load(pkb, error);
                std::error_code ec;
                std::filesystem::remove(pkb, ec);
                if (!effect)
                    continue;
                std::map<std::string, Tally> local;
                std::map<std::string, u64> localUnmatched;
                std::vector<std::string> localFailures;
                std::vector<Distribution> localDistributions;
                const auto fail = [&](const std::string& kind, const std::string& what) {
                    if (local[kind + " failures"].checked++ < 2)
                        localFailures.push_back(kind + ": " + name + " " + what);
                };

                // Each drawn layer, matched and read once.
                struct Watch {
                    const cr::Layer* layer = nullptr;
                    std::size_t match = 0;
                    std::vector<std::string> storage;
                    corn_dag::LayerReading reading;
                    std::set<u64> seen;
                    bool alive = false;
                    std::vector<f64> lifeDraws;
                    std::vector<std::vector<f64>> draws; ///< Per stream.
                    std::vector<std::set<u64>> drawn;    ///< Per stream: ids already sampled.
                };
                std::vector<Watch> watches;
                for (const cr::Layer& layer : read.model->layers) {
                    if (!layer.Drawn())
                        continue;
                    // Cornflakes numbers the layers it binds in slot order; when
                    // it bound them all, the slot is the layer. Otherwise only a
                    // layer alone in its likeness is taken.
                    const auto like = [&](std::size_t l) {
                        if (effect->StorageFieldNames(l).size() != layer.fields.size())
                            return false;
                        const auto rs = effect->Renderers(l);
                        bool same = rs.size() == layer.renderers.size();
                        for (std::size_t r = 0; same && r < rs.size(); ++r)
                            same = rs[r].diffuse == layer.renderers[r].diffuse;
                        return same;
                    };
                    std::optional<std::size_t> match;
                    if (effect->LayerCount() == read.model->layers.size()) {
                        if (layer.slot < effect->LayerCount() && like(layer.slot))
                            match = layer.slot;
                    } else {
                        u32 alike = 0;
                        for (std::size_t l = 0; l < effect->LayerCount(); ++l)
                            if (like(l) && alike++ == 0)
                                match = l;
                        if (alike > 1)
                            match.reset();
                    }
                    if (!match) {
                        ++localUnmatched["no layer surely like it"];
                        continue;
                    }
                    Watch w;
                    w.layer = &layer;
                    w.match = *match;
                    w.storage = effect->StorageFieldNames(*match);
                    w.reading = corn_dag::Classify(*read.model, layer, corn_dag::ClassifyOptions{});
                    w.draws.resize(w.reading.streams.size());
                    w.drawn.resize(w.reading.streams.size());
                    if (filter != nullptr) {
                        std::lock_guard lock(mutex);
                        std::printf("[corn-g2] %s %s: lifetime %g..%g%s\n", name.c_str(),
                                    layer.name.c_str(), w.reading.lifetime.lo,
                                    w.reading.lifetime.hi, w.reading.lifetime.why.c_str());
                        for (const cr::Renderer& r : layer.renderers)
                            for (const cr::RendererInput& in : r.inputs)
                                std::printf("[corn-g2]   input %u %s <- %s\n", in.semantic,
                                            in.additional.c_str(), in.field.c_str());
                        for (const corn_dag::StreamReading& s : w.reading.streams)
                            std::printf("[corn-g2]   %s %s lo %g %g %g %g hi %g %g %g %g %s\n",
                                        s.field.c_str(), corn_dag::FormName(s.form), s.lo[0],
                                        s.lo[1], s.lo[2], s.lo[3], s.hi[0], s.hi[1], s.hi[2],
                                        s.hi[3], s.why.c_str());
                    }
                    watches.push_back(std::move(w));
                }

                // Every frame of 2 s: every live particle's value under Rule A,
                // and each particle's birth values, seen once, for Rule B.
                for (u32 frame = 0; frame < 60; ++frame) {
                    effect->Tick(1.0f / 30.0f);
                    for (Watch& w : watches) {
                        if (effect->Alive(w.match) == 0)
                            continue;
                        w.alive = true;
                        const cr::Layer& layer = *w.layer;
                        const auto values = [&](const std::string& field) {
                            for (std::size_t q = 0; q < layer.fields.size(); ++q)
                                if (layer.fields[q].name == field)
                                    return effect->Field(w.match, w.storage[q]);
                            return std::vector<corn_sim::Lanes>{};
                        };
                        const std::vector<f32> ratios = effect->LifeRatios(w.match);
                        const std::vector<std::pair<u64, u64>> ids = effect->Ids(w.match);
                        // The lifetime, once per particle.
                        const corn_dag::LifetimeReading& lt = w.reading.lifetime;
                        if (lt.classified && !lt.infinite) {
                            const auto inv = values("self.invLife");
                            for (std::size_t p = 0; p < inv.size() && p < ids.size(); ++p) {
                                if (inv[p][0] <= 0.0f || w.seen.count(ids[p].first) != 0)
                                    continue;
                                const f64 life = 1.0 / inv[p][0];
                                Tally& t = local["lifetime"];
                                ++t.checked;
                                const f64 tol = 1e-3 * std::max(1.0, lt.hi);
                                if (life >= lt.lo - tol && life <= lt.hi + tol)
                                    ++t.passed;
                                else
                                    fail("lifetime", layer.name + " " + std::to_string(life) +
                                                         " outside " + std::to_string(lt.lo) +
                                                         ".." + std::to_string(lt.hi));
                                w.lifeDraws.push_back(life);
                            }
                        }
                        for (std::size_t si = 0; si < w.reading.streams.size(); ++si) {
                            const corn_dag::StreamReading& s = w.reading.streams[si];
                            // Each particle's own rows are the evaluator's, not
                            // a reading to hold the runtime to.
                            if (s.form == corn_dag::Form::Unclassified ||
                                s.form == corn_dag::Form::PerParticle)
                                continue;
                            auto got = values(s.field);
                            if (got.size() != ratios.size() || got.empty())
                                continue;
                            // An integer or bool field carries its bits: a bool's
                            // true is all ones, which reads as a NaN.
                            for (const cr::Field& fd : layer.fields)
                                if (fd.name == s.field && fd.type < 31)
                                    for (auto& v : got)
                                        for (auto& x : v)
                                            x = static_cast<f32>(
                                                fd.type == 1 ? (corn_sim::AsInt(x) != 0 ? 1 : 0)
                                                             : corn_sim::AsInt(x));
                            const std::string form = corn_dag::FormName(s.form);
                            f64 peak = 1e-6, tablePeak = 1e-6;
                            std::size_t lead = 0;
                            for (u8 k = 0; k < s.width; ++k) {
                                peak = std::max({peak, std::abs(s.lo[k]), std::abs(s.hi[k])});
                                for (const auto& row : s.table) {
                                    peak = std::max(peak, std::abs(row[k]));
                                    tablePeak = std::max(tablePeak, std::abs(row[k]));
                                }
                                if (std::abs(s.hi[k] - s.lo[k]) > std::abs(s.hi[lead] - s.lo[lead]))
                                    lead = k;
                            }
                            for (std::size_t p = 0; p < got.size(); ++p) {
                                const f64 lr = ratios[p];
                                const bool curve = s.form == corn_dag::Form::LifeCurve ||
                                                   s.form == corn_dag::Form::LifeTimesRandom;
                                const corn_dag::Lanes c = curve ? s.At(lr) : corn_dag::Lanes{};
                                bool ok = true;
                                u8 bad = 0;
                                for (u8 k = 0; k < s.width && ok; ++k) {
                                    bad = k;
                                    const f64 v = got[p][k];
                                    switch (s.form) {
                                    case corn_dag::Form::Constant:
                                        ok = std::abs(v - s.lo[k]) <= 1e-3 * peak;
                                        break;
                                    case corn_dag::Form::AffineRandom:
                                        ok = v >= std::min(s.lo[k], s.hi[k]) - 1e-3 * peak &&
                                             v <= std::max(s.lo[k], s.hi[k]) + 1e-3 * peak;
                                        break;
                                    case corn_dag::Form::LifeCurve:
                                        ok = std::abs(v - c[k]) <= 0.1 * peak;
                                        break;
                                    case corn_dag::Form::LinePerParticle: {
                                        // Between the lowest and the highest line, give
                                        // or take the gap a sample of births leaves at
                                        // each end (2 / (n + 1) of the span): a line
                                        // drawn off a shape has no corner to reach.
                                        const f64 a = s.lineRange[0] + s.lineRange[2] * lr;
                                        const f64 b = s.lineRange[1] + s.lineRange[3] * lr;
                                        const f64 c0 = s.lineRange[0] + s.lineRange[3] * lr;
                                        const f64 c1 = s.lineRange[1] + s.lineRange[2] * lr;
                                        const f64 lo = std::min({a, b, c0, c1});
                                        const f64 hi = std::max({a, b, c0, c1});
                                        const f64 seeds = corn_dag::ClassifyOptions{}.seeds;
                                        const f64 tol =
                                            1e-3 * std::max({1.0, std::abs(lo), std::abs(hi)}) +
                                            (hi - lo) * 2.0 / (seeds + 1.0);
                                        ok = k > 0 || (v >= lo - tol && v <= hi + tol);
                                        break;
                                    }
                                    case corn_dag::Form::LifeTimesRandom: {
                                        // Within the curve times the factor's ends, to
                                        // 10% of the largest product.
                                        const f64 tol =
                                            0.1 * tablePeak *
                                            std::max(std::abs(s.lo[k]), std::abs(s.hi[k]));
                                        ok = v >= std::min(c[k] * s.lo[k], c[k] * s.hi[k]) - tol &&
                                             v <= std::max(c[k] * s.lo[k], c[k] * s.hi[k]) + tol;
                                        break;
                                    }
                                    default:
                                        break;
                                    }
                                }
                                Tally& t = local[form];
                                ++t.checked;
                                if (ok)
                                    ++t.passed;
                                else
                                    fail(form, layer.name + " " + s.field + "[" +
                                                   std::to_string(bad) + "] at life " +
                                                   std::to_string(lr) + ": got " +
                                                   std::to_string(got[p][bad]) + ", read lo " +
                                                   std::to_string(s.lo[bad]) + " hi " +
                                                   std::to_string(s.hi[bad]) +
                                                   (curve ? " curve " + std::to_string(c[bad])
                                                          : std::string()));
                                // The draw, once per particle: an affine stream's
                                // place between its ends; a scaled curve's factor
                                // where the curve is clear of zero.
                                if (p >= ids.size() || w.drawn[si].count(ids[p].first) != 0)
                                    continue;
                                if (s.form == corn_dag::Form::AffineRandom &&
                                    s.hi[lead] != s.lo[lead]) {
                                    w.draws[si].push_back((got[p][lead] - s.lo[lead]) /
                                                          (s.hi[lead] - s.lo[lead]));
                                    w.drawn[si].insert(ids[p].first);
                                } else if (s.form == corn_dag::Form::LifeTimesRandom &&
                                           s.hi[0] > s.lo[0]) {
                                    std::size_t l = 0;
                                    for (std::size_t k = 1; k < s.width; ++k)
                                        if (std::abs(c[k]) > std::abs(c[l]))
                                            l = k;
                                    if (std::abs(c[l]) > 0.2 * tablePeak) {
                                        w.draws[si].push_back((got[p][l] / c[l] - s.lo[0]) /
                                                              (s.hi[0] - s.lo[0]));
                                        w.drawn[si].insert(ids[p].first);
                                    }
                                }
                            }
                        }
                        for (const auto& [self, parent] : ids)
                            w.seen.insert(self);
                    }
                }

                // Rule B over the births.
                const auto ruleB = [&](const std::string& kind, const std::string& what,
                                       std::vector<f64> ours, std::vector<f64> theirs) {
                    if (ours.size() < 8 || theirs.size() < 8)
                        return;
                    const f64 d = er::KsDistance(ours, theirs);
                    ++local[kind + " (alpha 0.05)"].checked;
                    if (d <= critical(0.05, ours.size(), theirs.size()))
                        ++local[kind + " (alpha 0.05)"].passed;
                    localDistributions.push_back(
                        {kind, name + " " + what, d, ours.size(), theirs.size()});
                };
                for (Watch& w : watches) {
                    if (!w.alive) {
                        ++localUnmatched["no live particles in 2 s"];
                        continue;
                    }
                    const corn_dag::LifetimeReading& lt = w.reading.lifetime;
                    if (lt.classified && !lt.infinite && lt.hi > lt.lo)
                        ruleB("lifetime distribution", w.layer->name, lt.draws, w.lifeDraws);
                    for (std::size_t si = 0; si < w.reading.streams.size(); ++si) {
                        const corn_dag::StreamReading& s = w.reading.streams[si];
                        if (!s.draws.empty())
                            ruleB(std::string(corn_dag::FormName(s.form)) + " distribution",
                                  w.layer->name + " " + s.field, s.draws, w.draws[si]);
                    }
                }

                std::lock_guard lock(mutex);
                for (const auto& [k, v] : local) {
                    tally[k].checked += v.checked;
                    tally[k].passed += v.passed;
                }
                for (const auto& [k, v] : localUnmatched)
                    unmatched[k] += v;
                for (const std::string& f : localFailures)
                    if (failures.size() < 400)
                        failures.push_back(f);
                distributions.insert(distributions.end(), localDistributions.begin(),
                                     localDistributions.end());
            }
        });
    for (std::thread& t : pool)
        t.join();
    const f64 alpha = 0.05 / static_cast<f64>(std::max<std::size_t>(1, distributions.size()));
    for (const Distribution& d : distributions) {
        Tally& t = tally[d.kind];
        ++t.checked;
        if (d.d <= critical(alpha, d.n, d.m))
            ++t.passed;
        else if (failures.size() < 400)
            failures.push_back(d.kind + ": " + d.what + ": KS " + std::to_string(d.d) + " over " +
                               std::to_string(d.m) + " births");
    }
    u64 failed = 0;
    for (const auto& [k, v] : tally) {
        if (k.find(" failures") != std::string::npos)
            continue;
        if (k.find("not checked") != std::string::npos ||
            k.find("alpha 0.05") != std::string::npos) {
            std::printf("[corn-g2] %-34s %llu, %llu pass (not gated)\n", k.c_str(),
                        (unsigned long long)v.checked, (unsigned long long)v.passed);
            continue;
        }
        std::printf("[corn-g2] %-34s %llu checked, %llu pass\n", k.c_str(),
                    (unsigned long long)v.checked, (unsigned long long)v.passed);
        failed += v.checked - v.passed;
    }
    for (const auto& [k, v] : unmatched)
        std::printf("[corn-g2] drawn layers not checked (%s): %llu\n", k.c_str(),
                    (unsigned long long)v);
    // A few examples of each kind of failure.
    std::map<std::string, int> shown;
    for (const std::string& f : failures)
        if (shown[f.substr(0, f.find(':'))]++ < 8)
            std::printf("[corn-g2]   %s\n", f.c_str());
    CHECK(failed == 0);
}

// ---------------------------------------------------------------------------
// G0: the reader's view of the corpus, pinned (plan P0.1). Every distinct
// `.pkb` of the storage across the three art tiers, read once; every distinct
// `.mdx` host and its CORN nodes, each node's effect resolved in its tier. The
// pins carry the Warcraft III build they were taken on; on another build the
// counts are printed and the case skips. WDX_TEST_CORN_PKB_DIR reads a folder
// of `.pkb` instead (file by file, as the design's census did) and only prints.
// ---------------------------------------------------------------------------

namespace {

// The pins of G0 and the build they were taken on; plan §14 sets each against
// the design's census of D:\PKBs.
constexpr const char* kPinnedBuild = "3.0.1.24371";
struct Pins {
    u64 effects, layers, live, drawn, hosts, nodes, unitLayers;
};
constexpr Pins kPinned{1973, 22795, 22286, 10202, 2556, 5066, 25476};
// The classifier's view (P0.2): drawn layers whose lifetime and motion it reads,
// and drawn streams by form. A change to the classifier moves these on purpose.
struct ClassPins {
    u64 lifetimes, motions, affine, constant, lifeCurve, lifeTimesDraw, line, perParticle,
        unclassified;
};
constexpr ClassPins kClassPinned{10131, 9546, 6179, 22432, 11495, 6677, 1559, 4278, 15671};

/// The `Version` of the install's active `w3` build, from its `.build.info`.
std::string Wc3Build(const std::string& root) {
    std::ifstream in(std::filesystem::path(root) / ".build.info");
    std::string line;
    std::vector<std::string> header;
    const auto split = [](const std::string& l) {
        std::vector<std::string> out(1);
        for (const char c : l) {
            if (c == '|')
                out.emplace_back();
            else if (c != '\r')
                out.back() += c;
        }
        return out;
    };
    while (std::getline(in, line)) {
        std::vector<std::string> cells = split(line);
        if (header.empty()) {
            header = std::move(cells);
            continue;
        }
        std::string version, product, active;
        for (std::size_t i = 0; i < header.size() && i < cells.size(); ++i) {
            const std::string name = header[i].substr(0, header[i].find('!'));
            if (name == "Version")
                version = cells[i];
            else if (name == "Product")
                product = cells[i];
            else if (name == "Active")
                active = cells[i];
        }
        if (product == "w3" && active == "1")
            return version;
    }
    return {};
}

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c == '\\' ? '/' : c)));
    return s;
}

bool EndsWith(const std::string& s, const char* tail) {
    const std::size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

struct EffectCounts {
    u64 effects = 0, failed = 0, empty = 0, layers = 0, live = 0, drawn = 0, renderers = 0,
        wrongStreams = 0;
    std::map<std::string, u64> readers; ///< game-written attribute -> effects declaring it
    std::vector<std::string> failures;

    void Add(const std::string& name, const cr::ReadResult& read) {
        ++effects;
        if (!read.model) {
            ++failed;
            if (failures.size() < 20)
                failures.push_back(name + ": " + read.error);
            return;
        }
        const cr::EffectModel& m = *read.model;
        empty += m.layers.empty() ? 1 : 0;
        layers += m.layers.size();
        for (const cr::Layer& l : m.layers) {
            live += l.live ? 1 : 0;
            drawn += l.Drawn() ? 1 : 0;
            if (!l.live)
                continue;
            renderers += l.renderers.size();
            for (const cr::Renderer& r : l.renderers)
                for (const cr::RendererInput& in : r.inputs) {
                    if (!in.additional.empty() || in.semantic > 2)
                        continue;
                    const u32 want = in.semantic == 0 ? 33u : in.semantic == 1 ? 31u : 1u;
                    const u32 got =
                        in.indexInStorage < l.fields.size() ? l.fields[in.indexInStorage].type : 0u;
                    if (got != want && !(in.semantic == 1 && (got == 32u || got == 33u)))
                        ++wrongStreams;
                }
        }
        for (const std::string_view a : cr::GameWrittenAttributes())
            if (m.FindAttribute(a))
                ++readers[std::string(a)];
    }

    void Print() const {
        std::printf("[corn-census] effects %llu (empty %llu), failed %llu\n",
                    (unsigned long long)effects, (unsigned long long)empty,
                    (unsigned long long)failed);
        for (const std::string& f : failures)
            std::printf("  %s\n", f.c_str());
        std::printf("[corn-census] layers %llu / live %llu / live drawn %llu; live renderers %llu; "
                    "streams of the wrong type %llu\n",
                    (unsigned long long)layers, (unsigned long long)live, (unsigned long long)drawn,
                    (unsigned long long)renderers, (unsigned long long)wrongStreams);
        for (const auto& [name, n] : readers)
            std::printf("[corn-census] declares %-28s %llu effects\n", name.c_str(),
                        (unsigned long long)n);
    }
};

template <typename Item, typename Fn>
void ParallelFor(const std::vector<Item>& items, Fn fn) {
    std::atomic<std::size_t> next{0};
    const unsigned threads = std::max(1u, std::min(12u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (std::size_t i = next++; i < items.size(); i = next++)
                fn(items[i]);
        });
    for (std::thread& t : pool)
        t.join();
}

} // namespace

TEST_CASE("corn_read: census of the Warcraft III corpus", "[.corn-census]") {
    std::mutex mutex;
    if (const char* dir = std::getenv("WDX_TEST_CORN_PKB_DIR")) {
        std::vector<std::filesystem::path> files;
        for (const auto& e : std::filesystem::recursive_directory_iterator(dir))
            if (e.is_regular_file() && Lower(e.path().extension().string()) == ".pkb")
                files.push_back(e.path());
        EffectCounts counts;
        ParallelFor(files, [&](const std::filesystem::path& f) {
            const std::vector<u8> bytes = ReadAll(f);
            const cr::ReadResult read = cr::ReadEffect(bytes);
            std::lock_guard lock(mutex);
            counts.Add(f.string(), read);
        });
        std::printf("[corn-census] folder %s: %zu files\n", dir, files.size());
        counts.Print();
        CHECK(counts.failed == 0);
        return;
    }

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    const std::string root = provider.GamePath(ProductId::Wc3);
    if (root.empty())
        SKIP("no Warcraft III install");
    provider.SetInstallPath(root);
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    const std::string build = Wc3Build(root);

    std::vector<std::string> pkbPaths, mdxPaths;
    for (const std::string& file : provider.ListFiles("", true)) {
        const std::string l = Lower(file);
        if (EndsWith(l, ".pkb"))
            pkbPaths.push_back(file);
        else if (EndsWith(l, ".mdx"))
            mdxPaths.push_back(file);
    }
    const std::pair<Wc3ArtTier, const char*> tiers[] = {
        {Wc3ArtTier::Classic, "sd"}, {Wc3ArtTier::Reforged, "hd"}, {Wc3ArtTier::Definitive, "de"}};

    // Effects: every tier's bytes, deduplicated by content.
    std::vector<std::pair<std::string, std::vector<u8>>> effects;
    std::set<std::vector<u8>> seen;
    for (const auto& [tier, label] : tiers) {
        provider.SetArtTier(tier);
        for (const std::string& path : pkbPaths) {
            std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
            if (!bytes || bytes->empty() || !seen.insert(*bytes).second)
                continue;
            effects.emplace_back(std::string(label) + ":" + path, std::move(*bytes));
        }
    }
    EffectCounts counts;
    ParallelFor(effects, [&](const std::pair<std::string, std::vector<u8>>& e) {
        const cr::ReadResult read = cr::ReadEffect(e.second);
        std::lock_guard lock(mutex);
        counts.Add(e.first, read);
    });
    // The effects as files, for the research census scripts (plan P0.1).
    if (const char* dump = std::getenv("WDX_TEST_CORN_DUMP_DIR")) {
        for (const auto& [name, bytes] : effects) {
            const std::filesystem::path out = std::filesystem::path(dump) / name.substr(0, 2) /
                                              std::filesystem::path(name.substr(3));
            std::filesystem::create_directories(out.parent_path());
            std::ofstream(out, std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
        }
    }
    std::printf("[corn-census] Warcraft III %s: %zu .pkb paths, %zu distinct effects\n",
                build.c_str(), pkbPaths.size(), effects.size());
    counts.Print();

    // P0.2 on the corpus: what the classifier makes of every drawn stream. A
    // stream it cannot read is counted, not failed (G2); the counts are pinned.
    std::map<std::string, u64> forms;
    std::map<std::string, u64> reasons;
    u64 lifetimes = 0, lifetimesRead = 0, motions = 0, motionsRead = 0;
    ParallelFor(effects, [&](const std::pair<std::string, std::vector<u8>>& e) {
        const cr::ReadResult read = cr::ReadEffect(e.second);
        if (!read.model)
            return;
        corn_dag::ClassifyOptions o;
        o.seeds = 32;
        o.lifeSteps = 9;
        for (const cr::Layer& l : read.model->layers) {
            if (!l.Drawn())
                continue;
            const corn_dag::LayerReading r = corn_dag::Classify(*read.model, l, o);
            std::lock_guard lock(mutex);
            ++lifetimes;
            lifetimesRead += r.lifetime.classified ? 1 : 0;
            ++motions;
            motionsRead += r.motion.classified ? 1 : 0;
            if (!r.motion.classified)
                ++reasons["motion: " + r.motion.why];
            for (const corn_dag::StreamReading& s : r.streams) {
                ++forms[corn_dag::FormName(s.form)];
                if (s.form == corn_dag::Form::Unclassified)
                    ++reasons["stream: " + s.why];
            }
        }
    });
    std::printf(
        "[corn-census] drawn layers: lifetime read %llu of %llu, motion read %llu of %llu\n",
        (unsigned long long)lifetimesRead, (unsigned long long)lifetimes,
        (unsigned long long)motionsRead, (unsigned long long)motions);
    for (const auto& [name, n] : forms)
        std::printf("[corn-census] streams %-22s %llu\n", name.c_str(), (unsigned long long)n);
    for (const auto& [why, n] : reasons)
        std::printf("[corn-census]   %-90s %llu\n", why.c_str(), (unsigned long long)n);

    // Hosts: every tier's `.mdx`, deduplicated by content; a CORN node's effect
    // is its path with `.pkb` for `.pkfx`, read in the host's tier. A unit is
    // a node whose effect draws (D§21.1).
    u64 hostFiles = 0, cornNodes = 0, resolved = 0, units = 0, unitLayers = 0;
    std::set<std::string> unitHosts;
    std::set<u64> hostedDrawn;
    std::set<std::vector<u8>> seenHosts;
    std::FILE* nodesOut = nullptr;
    if (const char* out = std::getenv("WDX_TEST_CORN_NODES_OUT"))
        nodesOut = std::fopen(out, "wb");
    for (const auto& [tier, label] : tiers) {
        provider.SetArtTier(tier);
        for (const std::string& path : mdxPaths) {
            std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
            if (!bytes || bytes->empty() || !seenHosts.insert(*bytes).second)
                continue;
            whiteout::mdx::Model model;
            try {
                model = whiteout::mdx::Parser().parse(
                    std::span<const u8>(bytes->data(), bytes->size()));
            } catch (...) {
                continue;
            }
            if (model.cornEmitters.empty())
                continue;
            ++hostFiles;
            for (const whiteout::mdx::CornEmitter& c : model.cornEmitters) {
                ++cornNodes;
                std::string p = c.path;
                const std::string l = Lower(p);
                if (EndsWith(l, ".pkfx") || EndsWith(l, ".pkb"))
                    p = p.substr(0, p.rfind('.'));
                std::optional<std::vector<u8>> pkb = provider.ReadFile(p + ".pkb");
                if (!pkb || pkb->empty())
                    continue;
                ++resolved;
                const cr::ReadResult read = cr::ReadEffect(*pkb);
                if (!read.model)
                    continue;
                u64 drawn = 0;
                for (const cr::Layer& layer : read.model->layers)
                    drawn += layer.Drawn() ? 1 : 0;
                if (drawn == 0)
                    continue;
                ++units;
                unitLayers += drawn;
                unitHosts.insert(std::string(label) + ":" + path);
                hostedDrawn.insert(read.model->hash);
                // The node table the coverage is re-taken from (plan P0.1).
                if (nodesOut != nullptr)
                    std::fprintf(
                        nodesOut,
                        "{\"tier\":\"%s\",\"host\":\"%s\",\"node\":\"%s\",\"hash\":\"%016llx\","
                        "\"kppe\":%d,\"drawn\":%llu}\n",
                        label, path.c_str(), c.node.name.c_str(),
                        (unsigned long long)read.model->hash, c.emissionRateTracks.isUsed ? 1 : 0,
                        (unsigned long long)drawn);
            }
        }
    }
    if (nodesOut != nullptr)
        std::fclose(nodesOut);
    u64 drawnEffects = 0;
    for (const auto& e : effects) {
        const cr::ReadResult read = cr::ReadEffect(e.second);
        if (!read.model)
            continue;
        for (const cr::Layer& layer : read.model->layers)
            if (layer.Drawn()) {
                ++drawnEffects;
                break;
            }
    }
    {
        std::map<std::string, u64> byTier;
        std::map<std::string, u64> byTop;
        for (const std::string& h : unitHosts) {
            ++byTier[h.substr(0, 2)];
            const std::string rest = h.substr(3);
            ++byTop[h.substr(0, 2) + ":" + rest.substr(0, rest.find('/'))];
        }
        for (const auto& [k, n] : byTier)
            std::printf("[corn-census]   unit hosts in %s: %llu\n", k.c_str(),
                        (unsigned long long)n);
        for (const auto& [k, n] : byTop)
            std::printf("[corn-census]     %-40s %llu\n", k.c_str(), (unsigned long long)n);
    }
    std::printf("[corn-census] hosts: %llu .mdx with CORN nodes, %llu nodes, %llu resolved\n",
                (unsigned long long)hostFiles, (unsigned long long)cornNodes,
                (unsigned long long)resolved);
    std::printf("[corn-census] units (a node whose effect draws): hosts %zu / nodes %llu / drawn "
                "layers %llu\n",
                unitHosts.size(), (unsigned long long)units, (unsigned long long)unitLayers);
    std::printf("[corn-census] effects that draw %llu, hosted %zu, matched no host %llu\n",
                (unsigned long long)drawnEffects, hostedDrawn.size(),
                (unsigned long long)(drawnEffects - hostedDrawn.size()));

    CHECK(counts.failed == 0);
    CHECK(counts.wrongStreams == 0);
    if (build != kPinnedBuild)
        SKIP("pins taken on Warcraft III " << kPinnedBuild << "; this is " << build);
    CHECK(effects.size() == kPinned.effects);
    CHECK(counts.layers == kPinned.layers);
    CHECK(counts.live == kPinned.live);
    CHECK(counts.drawn == kPinned.drawn);
    CHECK(unitHosts.size() == kPinned.hosts);
    CHECK(units == kPinned.nodes);
    CHECK(unitLayers == kPinned.unitLayers);
    CHECK(lifetimesRead == kClassPinned.lifetimes);
    CHECK(motionsRead == kClassPinned.motions);
    CHECK(forms["affine in one draw"] == kClassPinned.affine);
    CHECK(forms["constant"] == kClassPinned.constant);
    CHECK(forms["life curve"] == kClassPinned.lifeCurve);
    CHECK(forms["life curve x draw"] == kClassPinned.lifeTimesDraw);
    CHECK(forms["a line per particle"] == kClassPinned.line);
    CHECK(forms["each particle its own curve"] == kClassPinned.perParticle);
    CHECK(forms["unclassified"] == kClassPinned.unclassified);
}

// Every `.pkb` under WDX_TEST_CORN_BIND_DIR (default: the corn_sim temp folder,
// which holds the WoW, Diablo III and StarCraft II exporters' test effects):
// does each renderer stream bind a field of its slot's type? Position must
// read a float3, SizeScale a float, Enabled a bool.
TEST_CASE("corn_read: renderer streams bind fields of their slot's type", "[.corn-bindcheck]") {
    const char* env = std::getenv("WDX_TEST_CORN_BIND_DIR");
    const std::filesystem::path dir = env != nullptr
                                          ? std::filesystem::path(env)
                                          : std::filesystem::temp_directory_path() / "wf_corn_sim";
    u64 files = 0, streams = 0, bad = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".pkb")
            continue;
        const std::vector<u8> bytes = ReadAll(entry.path());
        const cr::ReadResult read = cr::ReadEffect(bytes);
        if (!read.model)
            continue;
        ++files;
        for (const cr::Layer& l : read.model->layers)
            for (const cr::Renderer& r : l.renderers)
                for (const cr::RendererInput& in : r.inputs) {
                    if (!in.additional.empty() || in.semantic > 2)
                        continue;
                    ++streams;
                    const u32 want = in.semantic == 0 ? 33u : in.semantic == 1 ? 31u : 1u;
                    const u32 got =
                        in.indexInStorage < l.fields.size() ? l.fields[in.indexInStorage].type : 0u;
                    if (got != want && !(in.semantic == 1 && got == 32u)) {
                        if (++bad <= 20)
                            std::printf("  %s: layer %s semantic %u -> field %s (type %u)\n",
                                        entry.path().string().c_str(), l.name.c_str(), in.semantic,
                                        in.field.c_str(), got);
                    }
                }
    }
    std::printf("[corn-bindcheck] %llu effects, %llu streams, %llu of the wrong type\n",
                (unsigned long long)files, (unsigned long long)streams, (unsigned long long)bad);
    CHECK(bad == 0);
}

// ---------------------------------------------------------------------------
// P1's reach, step by step: every distinct effect of the corpus through the
// fit; how many drawn layers cross, and why the others do not (the first
// ledger line that stops each). Printed, not gated: the gate is the sweep.
// ---------------------------------------------------------------------------

namespace {

/// A program's stores as expressions, for reading what a layer does.
std::string ExprOf(const cr::Program& p, i32 id, int depth = 0) {
    const cr::DagNode* n = p.Node(id);
    if (n == nullptr)
        return "?";
    // WDX_TEST_CORN_FIT_DEPTH: how deep an expression prints (12).
    static const int deepest = std::getenv("WDX_TEST_CORN_FIT_DEPTH") != nullptr
                                   ? std::atoi(std::getenv("WDX_TEST_CORN_FIT_DEPTH"))
                                   : 12;
    if (depth > deepest)
        return "...";
    const auto args = [&](std::size_t from = 0) {
        std::string s;
        for (std::size_t i = from; i < n->args.size(); ++i)
            s += (i > from ? ", " : "") + ExprOf(p, n->args[i], depth + 1);
        return s;
    };
    char buf[96];
    switch (n->op) {
    case cr::NodeOp::Const:
        std::snprintf(buf, sizeof buf, "%g", n->value[0]);
        return buf;
    case cr::NodeOp::Vector: {
        std::string s = "#(";
        for (u8 k = 0; k < n->width; ++k) {
            std::snprintf(buf, sizeof buf, "%s%g", k ? ", " : "", n->value[k]);
            s += buf;
        }
        return s + ")";
    }
    case cr::NodeOp::External:
        return n->name;
    case cr::NodeOp::Swizzle:
        return ExprOf(p, n->args.empty() ? -1 : n->args[0], depth + 1) + "." + n->lanes;
    case cr::NodeOp::Binary:
        return "(" + ExprOf(p, n->args.size() > 0 ? n->args[0] : -1, depth + 1) + " " + n->oper +
               " " + ExprOf(p, n->args.size() > 1 ? n->args[1] : -1, depth + 1) + ")";
    case cr::NodeOp::Unary:
        return n->oper + ExprOf(p, n->args.empty() ? -1 : n->args[0], depth + 1);
    case cr::NodeOp::Select:
        return "select(" + args() + ")";
    case cr::NodeOp::Math:
    case cr::NodeOp::Call:
        return (n->object.empty() ? "" : n->object + ".") + n->name + "(" + args() + ")";
    default:
        return n->type + "(" + args() + ")";
    }
}

void PrintProgram(const cr::Program& p) {
    for (const cr::Stmt& st : p.stmts)
        if (st.op == cr::StmtOp::Store)
            std::printf("    %s = %s\n", st.target.c_str(), ExprOf(p, st.value).c_str());
        else if (st.op == cr::StmtOp::Eval && st.value >= 0)
            std::printf("    %s\n", ExprOf(p, st.value).c_str());
}

/// The art tier a triage path names: `_de.w3mod:` Definitive, `war3.w3mod:` alone
/// Classic, else Reforged.
Wc3ArtTier TierOf(std::string_view path) {
    if (path.find("_de.w3mod:") != std::string_view::npos)
        return Wc3ArtTier::Definitive;
    if (path.starts_with("war3.w3mod:") && path.find("_hd.w3mod:") == std::string_view::npos)
        return Wc3ArtTier::Classic;
    return Wc3ArtTier::Reforged;
}

} // namespace

// One effect's layers and their programs, for triage (fix plan F0.1):
// WDX_TEST_CORN_EFFECT=<path>, `_de.w3mod:` before it for Definitive art,
// `war3.w3mod:` alone for Classic.
TEST_CASE("corn_read: one effect's programs", "[.corn-effect]") {
    const char* env = std::getenv("WDX_TEST_CORN_EFFECT");
    if (env == nullptr)
        SKIP("WDX_TEST_CORN_EFFECT names the effect");
    std::string path = env;
    const Wc3ArtTier tier = TierOf(path);
    if (const std::size_t colon = path.rfind(':'); colon != std::string::npos && colon > 1)
        path = path.substr(colon + 1);
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(tier);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    REQUIRE(bytes);
    const cr::ReadResult read = cr::ReadEffect(*bytes);
    REQUIRE(read.model);
    for (const cr::Layer& l : read.model->layers) {
        std::printf("[corn-effect] %s%s%s\n", l.name.c_str(), l.Drawn() ? "" : " (not drawn)",
                    l.needsEvolveOnDeath ? " (evolves on death)" : "");
        for (const i32 e : l.parentEvents) {
            const bool known = e >= 0 && static_cast<std::size_t>(e) < read.model->eventSlots.size();
            const i32 parent = known ? read.model->eventSlots[e].parentLayer : -1;
            std::printf("  spawned by %s\n",
                        parent >= 0 && static_cast<std::size_t>(parent) < read.model->layers.size()
                            ? read.model->layers[parent].name.c_str()
                            : "the root");
        }
        for (const cr::Sampler& sm : l.samplers) {
            std::printf("  sampler %s: %s\n", sm.name.c_str(), sm.cls.c_str());
            if (sm.kind != cr::SamplerKind::Shape)
                continue;
            const cr::Shape& s = sm.shape;
            std::printf(
                "    type %u, dimensionality %u, box (%g %g %g), radius %g, inner %g, height %g%s, "
                "at (%g %g %g), euler (%g %g %g), scale (%g %g %g)\n",
                static_cast<u32>(s.type), static_cast<u32>(s.dimensionality), s.box[0], s.box[1],
                s.box[2], s.radius, s.innerRadius, s.height, s.hemisphere ? ", hemisphere" : "",
                s.position[0], s.position[1], s.position[2], s.euler[0], s.euler[1], s.euler[2],
                s.scale[0], s.scale[1], s.scale[2]);
            if (s.type == cr::ShapeType::Mesh) {
                const auto mesh = provider.ReadFile(s.mesh);
                std::printf("    mesh %s: %zu bytes\n", s.mesh.c_str(), mesh ? mesh->size() : 0);
                // Unresolved: what the storage holds under its name.
                const auto lower = [](std::string t) {
                    for (char& c : t)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    return t;
                };
                const std::size_t slash = s.mesh.find_last_of("/\\");
                std::string stem = lower(s.mesh.substr(slash == std::string::npos ? 0 : slash + 1));
                stem = stem.substr(0, stem.rfind('.'));
                if (!mesh || mesh->empty())
                    for (const std::string& f : provider.ListFiles("", true))
                        if (lower(f).find(stem) != std::string::npos)
                            std::printf("      beside it: %s\n", f.c_str());
            }
        }
        static constexpr const char* kClass[] = {"billboard", "ribbon", "mesh", "light"};
        for (const cr::Renderer& r : l.renderers) {
            std::printf("  renderer %s%s:", kClass[static_cast<u32>(r.cls) & 3u],
                        r.enabled ? "" : " (off)");
            for (const cr::RendererInput& in : r.inputs)
                std::printf(" %s", in.field.c_str());
            std::printf("\n");
            for (const cr::RendererProperty& p : r.properties)
                if (p.hasBits)
                    std::printf("    %s = %g\n", p.name.c_str(), p.AsFloat());
                else if (!p.text.empty())
                    std::printf("    %s = %s\n", p.name.c_str(), p.text.c_str());
        }
        std::printf("  init\n");
        if (l.init)
            PrintProgram(*l.init);
        std::printf("  evolve\n");
        if (l.evolve)
            PrintProgram(*l.evolve);
    }
}

// One layer's drawn position over a few lives, about the emitter's z (fix
// plan F8): WDX_TEST_CORN_EFFECT as above, WDX_TEST_CORN_LAYER the layer.
// Prints each life's place, radius and angle, then the motion the reader
// takes from it.
TEST_CASE("corn_read: one layer's path about the emitter's axis", "[.corn-orbit]") {
    const char* env = std::getenv("WDX_TEST_CORN_EFFECT");
    const char* named = std::getenv("WDX_TEST_CORN_LAYER");
    if (env == nullptr || named == nullptr)
        SKIP("WDX_TEST_CORN_EFFECT and WDX_TEST_CORN_LAYER name the layer");
    std::string path = env;
    const Wc3ArtTier tier = TierOf(path);
    if (const std::size_t colon = path.rfind(':'); colon != std::string::npos && colon > 1)
        path = path.substr(colon + 1);
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(tier);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    REQUIRE(bytes);
    const cr::ReadResult read = cr::ReadEffect(*bytes);
    REQUIRE(read.model);
    const cr::Layer* layer = nullptr;
    for (const cr::Layer& l : read.model->layers)
        if (l.name == named)
            layer = &l;
    REQUIRE(layer != nullptr);
    REQUIRE(layer->init);
    REQUIRE(layer->evolve);
    std::string drawn;
    for (const cr::Renderer& r : layer->renderers)
        for (const cr::RendererInput& in : r.inputs)
            if (drawn.empty() && in.semantic == 0 && in.additional.empty())
                drawn = in.field;
    REQUIRE(!drawn.empty());
    corn_dag::Evaluator init(*read.model, *layer, *layer->init);
    corn_dag::Evaluator evolve(*read.model, *layer, *layer->evolve);
    for (u64 seed = 1; seed <= 3; ++seed) {
        corn_dag::Rng rng(seed);
        corn_dag::Scene scene;
        corn_dag::Fields f;
        f["self.lifeRatio"] = corn_dag::Value{{0.0, 0.0, 0.0, 0.0}, 1};
        init.Run(f, scene, rng);
        const f64 inv = f.count("self.invLife") ? f["self.invLife"].v[0] : 0.0;
        const f64 life = inv > 0.0 && std::isfinite(inv) ? 1.0 / inv : 2.0;
        std::printf("[corn-orbit] seed %llu, life %.3f\n", static_cast<unsigned long long>(seed),
                    life);
        for (u32 k = 0; k * (1.0 / 30.0) <= life; k += 6) {
            const f64 t = k / 30.0;
            corn_dag::Fields g = f;
            corn_dag::Rng step(seed);
            corn_dag::Scene s;
            s.dt = t;
            s.time = s.effectAge = t;
            g["self.lifeRatio"] = corn_dag::Value{{std::min(1.0, t / life), 0.0, 0.0, 0.0}, 1};
            evolve.Run(g, s, step);
            const corn_dag::Lanes& p = g[drawn].v;
            std::printf("[corn-orbit]   t %.3f  (%.4f %.4f %.4f)  r %.4f  angle %.1f\n", t, p[0],
                        p[1], p[2], std::hypot(p[0], p[1]),
                        std::atan2(p[1], p[0]) * 180.0 / std::numbers::pi);
        }
    }
    // The same star born later: a clock read as its age takes the same path.
    for (const f64 born : {0.0, 7.25}) {
        corn_dag::Rng rng(1);
        corn_dag::Scene scene;
        scene.time = scene.effectAge = born;
        corn_dag::Fields f;
        f["self.lifeRatio"] = corn_dag::Value{{0.0, 0.0, 0.0, 0.0}, 1};
        init.Run(f, scene, rng);
        for (const f64 t : {0.0, 0.5, 1.0}) {
            corn_dag::Fields g = f;
            corn_dag::Rng step(1);
            corn_dag::Scene s;
            s.dt = t;
            s.time = s.effectAge = born + t;
            g["self.lifeRatio"] = corn_dag::Value{{t / 2.0, 0.0, 0.0, 0.0}, 1};
            evolve.Run(g, s, step);
            const corn_dag::Lanes& p = g[drawn].v;
            std::printf("[corn-orbit] born at %.2f, age %.2f: (%.5f %.5f %.5f)\n", born, t, p[0],
                        p[1], p[2]);
        }
    }
    const corn_dag::LayerReading reading = corn_dag::Classify(*read.model, *layer);
    const corn_dag::MotionReading& mo = reading.motion;
    std::printf("[corn-orbit] motion: classified %d, why '%s', path %d off %.4f, drag %.3f, "
                "gravity (%.4f %.4f %.4f), %zu orbits\n",
                mo.classified ? 1 : 0, mo.why.c_str(), mo.pathRead ? 1 : 0, mo.pathError, mo.drag,
                mo.gravity[0], mo.gravity[1], mo.gravity[2], mo.orbits.size());
    for (std::size_t i = 0; i < std::min<std::size_t>(mo.orbits.size(), 8); ++i)
        std::printf("[corn-orbit]   orbit %.1f degrees a second\n",
                    mo.orbits[i] * 180.0 / std::numbers::pi);
}

// One layer's quad over a few lives, a line a frame: WDX_TEST_CORN_EFFECT and
// WDX_TEST_CORN_LAYER as above. Each input of its first billboard renderer as
// the step leaves it, stepped at 30 Hz as the runtime steps it, then how its
// motion and its axis read.
TEST_CASE("corn_read: one layer's quad over a few lives", "[.corn-quad]") {
    const char* env = std::getenv("WDX_TEST_CORN_EFFECT");
    const char* named = std::getenv("WDX_TEST_CORN_LAYER");
    if (env == nullptr || named == nullptr)
        SKIP("WDX_TEST_CORN_EFFECT and WDX_TEST_CORN_LAYER name the layer");
    std::string path = env;
    const Wc3ArtTier tier = TierOf(path);
    if (const std::size_t colon = path.rfind(':'); colon != std::string::npos && colon > 1)
        path = path.substr(colon + 1);
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(tier);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    REQUIRE(bytes);
    const cr::ReadResult read = cr::ReadEffect(*bytes);
    REQUIRE(read.model);
    const cr::Layer* layer = nullptr;
    for (const cr::Layer& l : read.model->layers)
        if (l.name == named)
            layer = &l;
    REQUIRE(layer != nullptr);
    REQUIRE(layer->init);
    REQUIRE(layer->evolve);
    const cr::Renderer* renderer = nullptr;
    for (const cr::Renderer& r : layer->renderers)
        if (renderer == nullptr && r.enabled && r.cls == cr::RendererClass::Billboard)
            renderer = &r;
    REQUIRE(renderer != nullptr);
    corn_dag::Evaluator init(*read.model, *layer, *layer->init);
    corn_dag::Evaluator evolve(*read.model, *layer, *layer->evolve);
    constexpr f64 kStep = 1.0 / 30.0;
    for (u64 seed = 1; seed <= 3; ++seed) {
        corn_dag::Rng rng(seed);
        corn_dag::Scene scene;
        corn_dag::Fields f;
        f["self.lifeRatio"] = corn_dag::Value{{0.0, 0.0, 0.0, 0.0}, 1};
        init.Run(f, scene, rng);
        const f64 inv = f.count("self.invLife") ? f["self.invLife"].v[0] : 0.0;
        const f64 life = inv > 0.0 && std::isfinite(inv) ? 1.0 / inv : 2.0;
        std::printf("[corn-quad] seed %llu, life %.4f\n", static_cast<unsigned long long>(seed),
                    life);
        corn_dag::Rng step(seed);
        for (u32 k = 0; k * kStep <= life; ++k) {
            corn_dag::Scene s;
            s.dt = k == 0 ? 0.0 : kStep;
            s.time = s.effectAge = k * kStep;
            f["self.lifeRatio"] = corn_dag::Value{{std::min(1.0, k * kStep / life), 0.0, 0.0, 0.0}, 1};
            evolve.Run(f, s, step);
            std::printf("[corn-quad]   t %.4f", k * kStep);
            for (const cr::RendererInput& in : renderer->inputs) {
                const auto it = f.find(in.field);
                if (it == f.end())
                    continue;
                std::printf("  %s", in.field.c_str());
                for (u8 lane = 0; lane < it->second.width && lane < 4; ++lane)
                    std::printf(" %.5g", it->second.v[lane]);
            }
            std::printf("\n");
        }
    }
    const corn_dag::LayerReading reading = corn_dag::Classify(*read.model, *layer);
    const corn_dag::MotionReading& mo = reading.motion;
    std::printf("[corn-quad] motion: classified %d, why '%s', velocity '%s', path %d off %.4f, "
                "drag %.3f, gravity (%.4f %.4f %.4f)\n",
                mo.classified ? 1 : 0, mo.why.c_str(), mo.velocity.c_str(), mo.pathRead ? 1 : 0,
                mo.pathError, mo.drag, mo.gravity[0], mo.gravity[1], mo.gravity[2]);
    if (!mo.beam.axis.empty()) {
        f64 slowest = std::numeric_limits<f64>::infinity(), fastest = 0.0;
        for (const std::array<f64, 3>& v : mo.birthVelocities) {
            const f64 speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            slowest = std::min(slowest, speed);
            fastest = std::max(fastest, speed);
        }
        std::printf("[corn-quad] a beam on '%s' standing on its %s end, caps '%s': off %.4f of "
                    "its length, the end drifting %.3f; launched at %.2f to %.2f\n",
                    mo.beam.axis.c_str(), mo.anchor > 0.0 ? "-Axis0" : "+Axis0",
                    mo.beam.cap.c_str(), mo.beam.error, mo.beam.drift, slowest, fastest);
    }
}

TEST_CASE("corn_fit: what the fit carries across the corpus", "[.corn-fit-census]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    std::vector<std::vector<u8>> effects;
    std::vector<std::string> paths;
    // An effect by its bytes' hash, for the hosts that place it.
    const auto bytesKey = [](const std::vector<u8>& b) {
        return std::hash<std::string_view>{}(
            std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
    };
    std::map<std::size_t, std::size_t> byKey;
    {
        std::set<std::vector<u8>> seen;
        for (const auto tier :
             {Wc3ArtTier::Classic, Wc3ArtTier::Reforged, Wc3ArtTier::Definitive}) {
            storage.provider.SetArtTier(tier);
            for (const std::string& path : storage.pkbs) {
                std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
                if (bytes && !bytes->empty() && seen.insert(*bytes).second) {
                    byKey.emplace(bytesKey(*bytes), effects.size());
                    effects.push_back(std::move(*bytes));
                    paths.push_back(path);
                }
            }
        }
        storage.provider.SetArtTier(Wc3ArtTier::Definitive);
    }
    // What each effect's drawn layers come to: how many cross, and why the
    // others stop.
    struct Fate {
        u32 drawn = 0, crossed = 0;
        std::set<std::string> stops;
        /// How long what is born once the effect stops shows past the stop
        /// (D§7.3); infinite for an endless rate, negative for none.
        f64 stopEnd = -1.0;
        /// Failing layers superposition brings within Rule A (M3), and those
        /// born as one burst at a constant life (M4): P4's held-out sample.
        u32 superposable = 0, bursts = 0;
    };
    std::vector<Fate> fates(effects.size());
    // WDX_TEST_CORN_FIT_SHOW=<text>: the first ledger lines holding it, with
    // their effect and layer (60, or WDX_TEST_CORN_FIT_SHOW_MOST).
    const char* show = std::getenv("WDX_TEST_CORN_FIT_SHOW");
    u32 showMost = 60;
    if (const char* most = std::getenv("WDX_TEST_CORN_FIT_SHOW_MOST"))
        showMost = static_cast<u32>(std::strtoul(most, nullptr, 10));
    // WDX_TEST_CORN_FIT_PROGRAM=<path fragment>: each drawn layer's programs.
    const char* programs = std::getenv("WDX_TEST_CORN_FIT_PROGRAM");
    u32 shown = 0;
    std::mutex mutex;
    std::atomic<std::size_t> next{0};
    u64 drawn = 0, crossed = 0;
    std::map<std::string, u64> stops, losses;
    // Layers whose records bounce off the ground (P3.6), by the hit that kills:
    // how many, and their bounces' range (WDX_TEST_CORN_FIT_SHOW=bounce lists
    // them).
    struct Bounces {
        u64 layers = 0;
        f32 lo = 1e9f, hi = -1e9f;
    };
    std::map<u32, Bounces> bounces;
    // Crossed layers whose records fade on their own material as the effect
    // stops (P2.3, D§14.4), and their effects.
    u64 fadedLayers = 0, fadedEffects = 0;
    // Crossed layers laid as trails by distance (P2.4, D§7.4), their effects,
    // and those thinned to their sprite's gap.
    u64 trailLayers = 0, trailEffects = 0, trailsThinned = 0;
    // Crossed layers laid behind moving heads as trail children (P2.5, D§7.4),
    // their effects, and those whose heads draw nothing.
    u64 laidLayers = 0, laidEffects = 0, laidByTwins = 0;
    // Crossed layers drawn as strips (P3.4, D§13), their RIB_ and effects.
    u64 stripLayers = 0, stripRecords = 0, stripEffects = 0;
    // Records StarCraft II steps by Euler (P2.6, D§9.1), by why, and the
    // errors of those that move at 60, 30 and 15 Hz, as fitted and as set.
    u64 eulerSorts = 0, eulerBounces = 0, eulerTrails = 0, eulerOther = 0, eulerSet = 0;
    // Layers whose turbulence is StarCraft II noise (P2.7): the drift's error,
    // its rate's, and two particles' correlation in the source and in ours.
    std::vector<f64> noiseErrors, noiseRates, noiseSource, noiseOurs;
    // Axial records whose texture reads mirrored (fix plan F1), by instance
    // type and tiling; atlases left as they are; layers whose renderer flips
    // its UVs, which the fit does not read.
    std::map<std::string, u64> mirrored;
    u64 atlasesUnmirrored = 0, flipLayers = 0;
    std::array<std::vector<f64>, 3> eulerBefore, eulerAfter;
    std::vector<f64> eulerSteps;
    // M3 (P4.4): crossed layers whose curve three keys miss under Rule A;
    // the added ones among them whose colour misses as shown, and those two
    // and three records summed bring within it.
    u64 curveFails = 0, addedFails = 0, passTwo = 0, passThree = 0;
    // M4 (P4.5): of those, the layers born as one burst at a constant life,
    // each particle at one life fraction with every other.
    u64 burstFails = 0;
    // P4.6: the layers drawn by a life flipbook, those it brings within Rule
    // A, and its cells over them.
    u64 flipbooked = 0, flipbookPasses = 0, flipbookCells = 0, flipbookEffects = 0;
    // G5: each drawn layer's rungs (D§4.1), which combine, and its highest.
    // L0 not crossed; L1 one record nothing lost; L2 one record fitted; L3
    // several (a split, a renderer each, summed); L4 structure (baked quads,
    // riders, keyed lives, spinning bones); L5 a texture (a life flipbook);
    // L6 a force (not built). Apart: the clip-time residual (I9).
    std::array<u64, 7> rungUses{}, rungTops{};
    u64 residualLayers = 0, rungless = 0;
    std::vector<std::thread> pool;
    const unsigned threads = std::max(1u, std::min(12u, std::thread::hardware_concurrency()));
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (std::size_t i = next++; i < effects.size(); i = next++) {
                const cr::ReadResult read = cr::ReadEffect(effects[i]);
                if (!read.model)
                    continue;
                if (programs != nullptr) {
                    if (paths[i].find(programs) == std::string::npos)
                        continue;
                    std::lock_guard lock(mutex);
                    for (const cr::Layer& l : read.model->layers) {
                        std::printf("[corn-fit] %s | %s%s\n", paths[i].c_str(), l.name.c_str(),
                                    l.Drawn() ? "" : " (not drawn)");
                        for (const i32 e : l.parentEvents) {
                            const bool known =
                                e >= 0 && static_cast<std::size_t>(e) < read.model->eventSlots.size();
                            const i32 parent = known ? read.model->eventSlots[e].parentLayer : -1;
                            std::printf("  spawned by %s\n",
                                        parent >= 0 && static_cast<std::size_t>(parent) <
                                                           read.model->layers.size()
                                            ? read.model->layers[parent].name.c_str()
                                            : "the root");
                        }
                        for (const cr::Sampler& sm : l.samplers)
                            std::printf("  sampler %s: %s\n", sm.name.c_str(), sm.cls.c_str());
                        std::printf("  init\n");
                        if (l.init)
                            PrintProgram(*l.init);
                        std::printf("  evolve\n");
                        if (l.evolve)
                            PrintProgram(*l.evolve);
                        if (!l.Drawn())
                            continue;
                        const corn_dag::LayerReading r = corn_dag::Classify(*read.model, l);
                        const corn_dag::MotionReading& m = r.motion;
                        std::printf("  motion: position %s velocity %s classified %d drag %g "
                                    "g (%g %g %g) why '%s'\n",
                                    m.position.c_str(), m.velocity.c_str(), m.classified ? 1 : 0,
                                    m.drag, m.gravity[0], m.gravity[1], m.gravity[2],
                                    m.why.c_str());
                        // The bounce, read in the calm scene the fit reads in.
                        corn_dag::ClassifyOptions calm;
                        calm.calm = true;
                        if (const corn_dag::MotionReading::Collision c =
                                corn_dag::Classify(*read.model, l, calm).motion.collision;
                            c.collides)
                            std::printf("  collision: read %d restitution %g friction %g, dies on "
                                        "hit %u, why '%s'\n",
                                        c.read ? 1 : 0, c.restitution, c.friction, c.dieOn,
                                        c.why.c_str());
                        for (const cr::Renderer& rr : l.renderers)
                            for (const cr::RendererProperty& prop : rr.properties)
                                std::printf("  renderer: %s = %u %u %u %u '%s'\n",
                                            prop.name.c_str(), prop.bits[0], prop.bits[1],
                                            prop.bits[2], prop.bits[3], prop.text.c_str());
                    }
                }
                corn_fit::FitOptions o;
                o.clips = {{1.0f}};
                o.classify.seeds = 64;
                o.threads = 1; // the census runs its own threads
                o.measure = true;
                // WDX_TEST_CORN_FIT_FLIPBOOK=1 (0): a colour its keys miss by
                // far baked into a life flipbook (its keys alone); unset, as
                // an export does.
                if (const char* on = std::getenv("WDX_TEST_CORN_FIT_FLIPBOOK"))
                    o.flipbook = std::string_view(on) != "0";
                const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, o);
                u64 d = 0;
                for (const cr::Layer& l : read.model->layers)
                    d += l.Drawn() ? 1 : 0;
                std::lock_guard lock(mutex);
                drawn += d;
                crossed += fit.layers.size();
                rungUses[0] += d - fit.layers.size();
                rungTops[0] += d - fit.layers.size();
                for (const corn_fit::LayerFit& lf : fit.layers) {
                    std::array<bool, 7> on{};
                    const std::size_t records = lf.particles.size() + lf.strips.size();
                    const bool lost = std::any_of(
                        fit.ledger.begin(), fit.ledger.end(),
                        [&](const corn_fit::LedgerLine& l) { return l.layer == lf.layer; });
                    on[1] = records == 1 && !lost;
                    on[2] = records == 1 && lost;
                    on[3] = records > 1;
                    on[4] = !lf.sprites.empty() || !lf.riding.empty() || !lf.lives.empty() ||
                            std::any_of(lf.particles.begin(), lf.particles.end(),
                                        [](const auto& p) { return p.spin != 0.0f; });
                    on[5] =
                        std::any_of(lf.flipbooks.begin(), lf.flipbooks.end(),
                                    [](const corn_fit::LifeFlipbook& f) { return f.Cells() > 0; });
                    std::size_t top = 0;
                    for (std::size_t r = 1; r < on.size(); ++r)
                        if (on[r]) {
                            ++rungUses[r];
                            top = r;
                        }
                    if (top == 0) {
                        ++rungless;
                        // WDX_TEST_CORN_FIT_SHOW=rungless lists them.
                        if (show && std::string_view(show) == "rungless" && shown++ < showMost)
                            std::printf("[corn-fit] %s | %s | crossed, no record of its own\n",
                                        paths[i].c_str(), lf.layer.c_str());
                    } else
                        ++rungTops[top];
                    residualLayers +=
                        std::any_of(lf.residuals.begin(), lf.residuals.end(),
                                    [](const corn_fit::Residual& r) { return !r.at.empty(); })
                            ? 1
                            : 0;
                }
                {
                    // A colour still missing keeps its note through the
                    // stages that restate it (the residual, a flipbook).
                    constexpr f64 kTau = 0.1;
                    std::set<std::string> missed;
                    for (const corn_fit::LedgerLine& l : fit.ledger)
                        if (l.note == corn_fit::Note::ColourMissed ||
                            l.what.find("in three keys, off by") != std::string::npos ||
                            l.what.find("their mean curve times a draw, off by") !=
                                std::string::npos)
                            missed.insert(l.layer);
                    bool anyFlipbook = false;
                    for (const corn_fit::LayerFit& lf : fit.layers) {
                        bool drawn = false, passes = true;
                        u32 cells = 0;
                        for (const corn_fit::LifeFlipbook& fb : lf.flipbooks)
                            if (fb.Cells() > 0) {
                                drawn = true;
                                passes = passes && fb.error <= kTau;
                                cells = std::max(cells, fb.Cells());
                            }
                        if (drawn && !passes)
                            missed.insert(lf.layer);
                        anyFlipbook = anyFlipbook || drawn;
                        flipbooked += drawn ? 1 : 0;
                        flipbookPasses += drawn && passes ? 1 : 0;
                        flipbookCells += drawn ? cells : 0;
                    }
                    flipbookEffects += anyFlipbook ? 1 : 0;
                    for (const corn_fit::LayerFit& lf : fit.layers) {
                        curveFails += missed.count(lf.layer);
                        bool burst = missed.count(lf.layer) != 0 && !lf.particles.empty() &&
                                     lf.births.size() == lf.particles.size();
                        for (std::size_t r = 0; burst && r < lf.births.size(); ++r) {
                            const corn_fit::Births& b = lf.births[r];
                            burst = b.rate == 0.0f && b.period == 0.0 && !b.squirts.empty() &&
                                    std::all_of(b.squirts.begin(), b.squirts.end(),
                                                [&](const std::pair<f64, u32>& q) {
                                                    return q.first == b.squirts[0].first;
                                                }) &&
                                    !::whiteout::m3::hasFlag(
                                        lf.particles[r].record.additionalFlags,
                                        ::whiteout::m3::ParticleAdditionalFlag::LifespanRandomize);
                        }
                        burstFails += burst ? 1 : 0;
                        fates[i].bursts += burst ? 1 : 0;
                        if (lf.superposed.empty())
                            continue;
                        ++addedFails;
                        bool two = true, three = true;
                        for (const std::array<f64, 3>& e : lf.superposed) {
                            two = two && e[1] <= kTau;
                            three = three && std::min(e[1], e[2]) <= kTau;
                        }
                        passTwo += two ? 1 : 0;
                        passThree += three ? 1 : 0;
                        fates[i].superposable += three ? 1 : 0;
                    }
                }
                for (const corn_fit::LayerFit& lf : fit.layers)
                    if (!lf.particles.empty() &&
                        (lf.particles[0].record.flags & ::whiteout::m3::ParticleFlag::CollideTerrain) !=
                            ::whiteout::m3::ParticleFlag::None) {
                        const auto& p = lf.particles[0].record;
                        Bounces& b = bounces[p.collisionDieBounce];
                        ++b.layers;
                        b.lo = std::min(b.lo, p.bounce);
                        b.hi = std::max(b.hi, p.bounce);
                        if (show && std::string_view(show) == "bounce" && shown++ < 60)
                            std::printf("[corn-fit] %s | %s | bounce %.3f, friction %.3f, dies on hit %u\n",
                                        paths[i].c_str(), lf.layer.c_str(), p.bounce, p.friction,
                                        p.collisionDieBounce);
                    }
                fates[i].drawn = static_cast<u32>(d);
                fates[i].crossed = static_cast<u32>(fit.layers.size());
                u64 fading = 0;
                for (const corn_fit::LayerFit& lf : fit.layers)
                    fading += std::any_of(lf.fades.begin(), lf.fades.end(),
                                          [](const corn_fit::Fade& f) {
                                              return !f.colour.empty() || !f.coverage.empty();
                                          })
                                  ? 1
                                  : 0;
                fadedLayers += fading;
                fadedEffects += fading > 0 ? 1 : 0;
                u64 trails = 0, laid = 0;
                for (const corn_fit::LedgerLine& l : fit.ledger)
                    if (std::any_of(
                            fit.layers.begin(), fit.layers.end(),
                            [&](const corn_fit::LayerFit& lf) { return lf.layer == l.layer; })) {
                        trails += l.what.rfind("spawn timing: a trail by distance, a birth every",
                                               0) == 0;
                        trailsThinned += l.what.find("as few as leave no gap") != std::string::npos;
                        laid += l.what.rfind("spawn timing: laid behind each of its heads", 0) == 0;
                        laidByTwins += l.what.rfind("spawn timing: its heads draw nothing", 0) == 0;
                    }
                trailLayers += trails;
                trailEffects += trails > 0 ? 1 : 0;
                for (const corn_fit::LayerFit& lf : fit.layers)
                    for (const auto& spec : lf.particles)
                        if (spec.look.uvTiling.x != 1.0f || spec.look.uvTiling.y != 1.0f)
                            ++mirrored["type " +
                                       std::to_string(static_cast<u32>(spec.record.instanceType)) +
                                       " tiling (" + std::to_string(static_cast<int>(spec.look.uvTiling.x)) +
                                       ", " + std::to_string(static_cast<int>(spec.look.uvTiling.y)) + ")"];
                for (const corn_fit::LedgerLine& l : fit.ledger)
                    atlasesUnmirrored +=
                        l.what.rfind("billboard: its atlas reads the texture the other way", 0) == 0;
                for (const cr::Layer& l : read.model->layers)
                    if (l.Drawn())
                        for (const cr::Renderer& rr : l.renderers)
                            if (rr.flipV) {
                                ++flipLayers;
                                break;
                            }
                laidLayers += laid;
                laidEffects += laid > 0 ? 1 : 0;
                u64 striped = 0;
                for (const corn_fit::LayerFit& lf : fit.layers) {
                    striped += lf.strips.empty() ? 0 : 1;
                    stripRecords += lf.strips.size();
                }
                stripLayers += striped;
                stripEffects += striped > 0 ? 1 : 0;
                for (const corn_fit::LayerFit& lf : fit.layers)
                    for (std::size_t r = 0; r < lf.euler.size() && r < lf.particles.size(); ++r) {
                        const corn_fit::LayerFit::Euler& e = lf.euler[r];
                        if (!e.on)
                            continue;
                        using F = ::whiteout::m3::ParticleFlag;
                        const F flags = lf.particles[r].record.flags;
                        if (::whiteout::m3::hasFlag(flags, F::Sort))
                            ++eulerSorts;
                        else if (::whiteout::m3::hasFlag(flags, F::CollideTerrain))
                            ++eulerBounces;
                        else if (::whiteout::m3::hasFlag(flags, F::SpawnTrailingParticles))
                            ++eulerTrails;
                        else
                            ++eulerOther;
                        if (e.before[1] <= 0.0)
                            continue;
                        for (std::size_t k = 0; k < 3; ++k) {
                            eulerBefore[k].push_back(e.before[k]);
                            eulerAfter[k].push_back(e.after[k]);
                        }
                        if (e.step > 0.0) {
                            ++eulerSet;
                            eulerSteps.push_back(1.0 / e.step);
                        }
                    }
                for (const corn_fit::LayerFit& lf : fit.layers)
                    if (lf.noise.on) {
                        noiseErrors.push_back(lf.noise.error);
                        noiseRates.push_back(lf.noise.rateError);
                        noiseSource.push_back(lf.noise.source);
                        noiseOurs.push_back(lf.noise.ours);
                    }
                const auto stopEnd = [&](const corn_fit::Births& b, const auto& spec) {
                    const corn_fit::Births::Stopped& s = b.stopped;
                    if (s == corn_fit::Births::Stopped{})
                        return;
                    f64 end = 0.0;
                    for (const auto& [at, n] : s.squirts)
                        end = std::max(end, at);
                    if (s.rate > 0.0f)
                        end = std::max(end, s.lasts > 0.0 ? s.delay + s.lasts
                                                          : std::numeric_limits<f64>::infinity());
                    end += std::max(spec.record.lifetime.initValue,
                                    spec.record.lifetimeRandom.initValue);
                    fates[i].stopEnd = std::max(fates[i].stopEnd, end);
                };
                for (const corn_fit::LayerFit& lf : fit.layers) {
                    // A fade on stop shows until it settles (P2.3).
                    for (const corn_fit::Fade& fd : lf.fades)
                        for (const auto* keys : {&fd.colour, &fd.coverage})
                            if (!keys->empty())
                                fates[i].stopEnd = std::max(fates[i].stopEnd, keys->back().first);
                    for (std::size_t k = 0; k < lf.births.size() && k < lf.particles.size(); ++k)
                        stopEnd(lf.births[k], lf.particles[k]);
                    for (const corn_fit::LayerFit::Ride& ride : lf.riding)
                        for (std::size_t k = 0; k < ride.births.size() && k < lf.particles.size();
                             ++k)
                            stopEnd(ride.births[k], lf.particles[k]);
                }
                for (const corn_fit::LedgerLine& l : fit.ledger) {
                    if (programs != nullptr)
                        std::printf("[corn-fit] %s | %s | %s\n", paths[i].c_str(), l.layer.c_str(),
                                    l.what.c_str());
                    if (show && l.what.find(show) != std::string::npos && shown++ < showMost)
                        std::printf("[corn-fit] %s | %s | %s\n", paths[i].c_str(), l.layer.c_str(),
                                    l.what.c_str());
                    // The reason, without what follows its second colon.
                    std::string what = l.what;
                    const std::size_t a = what.find(':');
                    std::size_t b = a == std::string::npos ? a : what.find(':', a + 1);
                    // An operation the evaluator does not run is named after a third.
                    if (b != std::string::npos && what.find("does not", a) != std::string::npos)
                        b = what.find(':', b + 1);
                    if (b != std::string::npos)
                        what = what.substr(0, b);
                    if (l.what.find("not carried") != std::string::npos) {
                        ++stops[what];
                        // Without its numbers, so one cause is one line.
                        std::string cause;
                        for (std::size_t k = 0; k < what.size(); ++k) {
                            const bool digit = std::isdigit(static_cast<unsigned char>(what[k])) != 0;
                            if (!digit && !(what[k] == '.' && !cause.empty() && cause.back() == '#'))
                                cause += what[k];
                            else if (cause.empty() || cause.back() != '#')
                                cause += '#';
                        }
                        fates[i].stops.insert(cause);
                    } else {
                        ++losses[what];
                    }
                }
            }
        });
    for (std::thread& t : pool)
        t.join();
    std::printf("[corn-fit] drawn layers %llu, crossed %llu (%.1f%%)\n", (unsigned long long)drawn,
                (unsigned long long)crossed,
                100.0 * static_cast<f64>(crossed) / static_cast<f64>(std::max<u64>(1, drawn)));
    {
        constexpr const char* kRungs[] = {"L0 not crossed",
                                          "L1 one record, nothing lost",
                                          "L2 one record, fitted",
                                          "L3 several records",
                                          "L4 structure",
                                          "L5 a life flipbook",
                                          "L6 a force"};
        std::printf("[corn-fit] rungs (G5): a drawn layer's highest, and every layer using it\n");
        for (std::size_t r = 0; r < std::size(kRungs); ++r)
            std::printf("[corn-fit]   %-28s highest %6llu (%5.1f%%)  uses %6llu\n", kRungs[r],
                        (unsigned long long)rungTops[r],
                        100.0 * static_cast<f64>(rungTops[r]) /
                            static_cast<f64>(std::max<u64>(1, drawn)),
                        (unsigned long long)rungUses[r]);
        std::printf("[corn-fit]   crossed with no record, quad or bone of its own %llu\n",
                    (unsigned long long)rungless);
        std::printf("[corn-fit]   and a clip-time residual on its material (I9) on %llu\n",
                    (unsigned long long)residualLayers);
    }
    std::vector<std::pair<u64, std::string>> sorted;
    for (const auto& [k, v] : stops)
        sorted.emplace_back(v, k);
    std::sort(sorted.rbegin(), sorted.rend());
    for (std::size_t i = 0; i < sorted.size() && i < 30; ++i)
        std::printf("[corn-fit]   stops %6llu  %s\n", (unsigned long long)sorted[i].first,
                    sorted[i].second.c_str());
    sorted.clear();
    for (const auto& [k, v] : losses)
        sorted.emplace_back(v, k);
    std::sort(sorted.rbegin(), sorted.rend());
    for (std::size_t i = 0; i < sorted.size() && i < 60; ++i)
        std::printf("[corn-fit]   loses %6llu  %s\n", (unsigned long long)sorted[i].first,
                    sorted[i].second.c_str());
    // WDX_TEST_CORN_FIT_LOSSES_OUT=<file>: every stop and loss with its count,
    // the rare ones too, for a diff between two runs.
    if (const char* out = std::getenv("WDX_TEST_CORN_FIT_LOSSES_OUT"))
        if (std::FILE* f = std::fopen(out, "wb")) {
            for (const auto& [what, n] : stops)
                std::fprintf(f, "stops\t%llu\t%s\n", (unsigned long long)n, what.c_str());
            for (const auto& [what, n] : losses)
                std::fprintf(f, "loses\t%llu\t%s\n", (unsigned long long)n, what.c_str());
            std::fclose(f);
        }
    std::printf("[corn-fit]   fade on stop: %llu layers in %llu effects, on their own material\n",
                (unsigned long long)fadedLayers, (unsigned long long)fadedEffects);
    std::printf("[corn-fit]   trails by distance: %llu layers in %llu effects, %llu thinned to "
                "their sprite's gap\n",
                (unsigned long long)trailLayers, (unsigned long long)trailEffects,
                (unsigned long long)trailsThinned);
    std::printf("[corn-fit]   trail children: %llu layers in %llu effects, %llu behind heads that "
                "draw nothing\n",
                (unsigned long long)laidLayers, (unsigned long long)laidEffects,
                (unsigned long long)laidByTwins);
    std::printf("[corn-fit]   strips: %llu layers in %llu effects, %llu RIB_\n",
                (unsigned long long)stripLayers, (unsigned long long)stripEffects,
                (unsigned long long)stripRecords);
    for (const auto& [what, n] : mirrored)
        std::printf("[corn-fit]   mirrored: %llu records, %s\n", (unsigned long long)n,
                    what.c_str());
    std::printf("[corn-fit]   mirrored: %llu atlases left as they are; %llu layers flip their V\n",
                (unsigned long long)atlasesUnmirrored, (unsigned long long)flipLayers);
    const auto median = [](std::vector<f64> v) {
        if (v.empty())
            return 0.0;
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    std::printf("[corn-fit]   Euler: %llu records sort, %llu bounce, %llu lay trails, %llu other; "
                "%zu move, %llu set for a step (median 1/%.0f s)\n",
                (unsigned long long)eulerSorts, (unsigned long long)eulerBounces,
                (unsigned long long)eulerTrails, (unsigned long long)eulerOther,
                eulerBefore[0].size(), (unsigned long long)eulerSet, median(eulerSteps));
    std::printf("[corn-fit]   Euler: median off at 60 / 30 / 15 Hz %.1f%% / %.1f%% / %.1f%% as "
                "fitted, %.1f%% / %.1f%% / %.1f%% as set\n",
                100.0 * median(eulerBefore[0]), 100.0 * median(eulerBefore[1]),
                100.0 * median(eulerBefore[2]), 100.0 * median(eulerAfter[0]),
                100.0 * median(eulerAfter[1]), 100.0 * median(eulerAfter[2]));
    std::printf(
        "[corn-fit]   M3: %llu crossed layers miss a curve under Rule A; %llu added "
        "ones miss their colour as shown: %llu pass as two records summed, %llu as "
        "three at most (%.1f%% of those missing; P4.4 pays at 5%%)\n",
        static_cast<unsigned long long>(curveFails), static_cast<unsigned long long>(addedFails),
        static_cast<unsigned long long>(passTwo), static_cast<unsigned long long>(passThree),
        curveFails > 0 ? 100.0 * static_cast<f64>(passThree) / curveFails : 0.0);
    std::printf("[corn-fit]   M4: %llu of those are one burst at a constant life (%.1f%%; P4.5 "
                "pays at 5%%)\n",
                static_cast<unsigned long long>(burstFails),
                curveFails > 0 ? 100.0 * static_cast<f64>(burstFails) / curveFails : 0.0);
    std::printf("[corn-fit]   P4.6: %llu layers in %llu effects drawn by a life flipbook, %llu "
                "of them within Rule A, %.1f cells each on average\n",
                static_cast<unsigned long long>(flipbooked),
                static_cast<unsigned long long>(flipbookEffects),
                static_cast<unsigned long long>(flipbookPasses),
                flipbooked > 0 ? static_cast<f64>(flipbookCells) / flipbooked : 0.0);
    {
        std::vector<f64> e = noiseErrors;
        std::sort(e.begin(), e.end());
        std::printf("[corn-fit]   noise: %zu layers, drift off by %.3f median, %.3f p90, %zu "
                    "over 0.1; rate off by %.3f median; correlation %.2f in the source, %.2f "
                    "ours (medians)\n",
                    e.size(), median(e), e.empty() ? 0.0 : e[e.size() * 9 / 10],
                    static_cast<std::size_t>(
                        std::count_if(e.begin(), e.end(), [](f64 x) { return x > 0.1; })),
                    median(noiseRates), median(noiseSource), median(noiseOurs));
    }
    for (const auto& [hit, b] : bounces)
        std::printf("[corn-fit]   bounces %6llu  %s, bounce %.3f..%.3f\n",
                    (unsigned long long)b.layers,
                    hit == 0 ? "never killed by a hit"
                             : ("killed by hit " + std::to_string(hit)).c_str(),
                    b.lo, b.hi);

    // The sweep over hosts (the P1 gate's measure): every tier's `.mdx`,
    // deduplicated by content, as the census counts them. A host crosses whole
    // when every drawn layer of every node's effect crosses; a stop counts the
    // hosts that lose a layer to it.
    u64 hosts = 0, whole = 0, nodes = 0, nodesWhole = 0, nodesNone = 0;
    std::map<std::string, u64> hostStops;
    std::map<std::string, std::pair<u64, u64>> byFolder;
    std::map<std::size_t, u64> effectHosts;
    std::map<std::string, std::optional<std::size_t>> resolved;
    std::set<std::size_t> seenHosts;
    // P2.2's question (D§7.3, M5): where a node whose effect births once it
    // stops has that played. Its nodes, hosts and a few of them, by kind.
    struct StopKind {
        u64 nodes = 0;
        std::set<std::string> hosts;
        std::vector<std::string> examples;
    };
    std::map<std::string, StopKind> stopKinds;
    const auto clipIs = [](const std::string& name, std::string_view kind) {
        std::size_t i = 0;
        while (i < name.size() && std::isspace(static_cast<unsigned char>(name[i])))
            ++i;
        if (name.size() - i < kind.size())
            return false;
        for (std::size_t k = 0; k < kind.size(); ++k)
            if (std::tolower(static_cast<unsigned char>(name[i + k])) != kind[k])
                return false;
        return true;
    };
    // WDX_TEST_CORN_FIT_HOSTS_OUT=<file>: a line per host, each node's effect
    // with its drawn and crossed layers and its stops.
    std::FILE* hostsOut = nullptr;
    if (const char* out = std::getenv("WDX_TEST_CORN_FIT_HOSTS_OUT"))
        hostsOut = std::fopen(out, "wb");
    const std::pair<Wc3ArtTier, const char*> tiers[] = {
        {Wc3ArtTier::Classic, "sd"}, {Wc3ArtTier::Reforged, "hd"}, {Wc3ArtTier::Definitive, "de"}};
    for (const auto& [tier, label] : tiers) {
        storage.provider.SetArtTier(tier);
        for (const std::string& path : storage.mdxs) {
            std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
            if (!bytes || bytes->empty() || !seenHosts.insert(bytesKey(*bytes)).second)
                continue;
            whiteout::mdx::Model model;
            try {
                model = whiteout::mdx::Parser().parse(
                    std::span<const u8>(bytes->data(), bytes->size()));
            } catch (...) {
                continue;
            }
            bool any = false, all = true;
            std::set<std::string> lost;
            std::set<std::size_t> placed;
            std::string line;
            for (const whiteout::mdx::CornEmitter& c : model.cornEmitters) {
                std::string p = c.path;
                const std::string l = Lower(p);
                if (EndsWith(l, ".pkfx") || EndsWith(l, ".pkb"))
                    p = p.substr(0, p.rfind('.'));
                std::optional<std::size_t>& effect = resolved[std::string(label) + ":" + p];
                if (!effect.has_value()) {
                    const std::optional<std::vector<u8>> pkb =
                        storage.provider.ReadFile(p + ".pkb");
                    const auto it = pkb && !pkb->empty() ? byKey.find(bytesKey(*pkb))
                                                         : byKey.end();
                    effect = it == byKey.end() ? effects.size() : it->second;
                }
                if (*effect >= effects.size() || fates[*effect].drawn == 0)
                    continue;
                const Fate& f = fates[*effect];
                if (f.stopEnd >= 0.0) {
                    const auto guide = whiteout::flakes::renderer::corn_effects::CornGuide::Parse(
                        c.animVisibilityGuide);
                    bool deathOff = false, death = false;
                    for (const whiteout::mdx::Sequence& s : model.sequences)
                        if (clipIs(s.name, "death")) {
                            death = true;
                            deathOff = deathOff || !guide.Allows(s.name);
                        }
                    std::string kind, clips;
                    if (model.sequences.empty()) {
                        kind = "no clips";
                    } else if (guide.defaultOn) {
                        f64 longest = -1.0;
                        for (const whiteout::mdx::Sequence& s : model.sequences) {
                            if (guide.Allows(s.name) || (deathOff && clipIs(s.name, "decay")))
                                continue;
                            const f64 seconds =
                                (static_cast<f64>(s.intervalEnd) - s.intervalStart) / 1000.0;
                            longest = std::max(longest, seconds);
                            char buf[96];
                            std::snprintf(buf, sizeof buf, "%s%s %.2f s", clips.empty() ? "" : ", ",
                                          s.name.c_str(), seconds);
                            clips += buf;
                        }
                        kind = longest < 0.0 ? (death ? "default on, nothing stops it, Death on"
                                                      : "default on, nothing stops it, no Death")
                               : std::isinf(f.stopEnd) ? "default on, stopped, an endless rate"
                               : longest < f.stopEnd
                                   ? "default on, every clip that stops it shorter"
                                   : "default on, a clip that stops it long enough";
                    } else {
                        bool loops = false, once = false;
                        for (const whiteout::mdx::Sequence& s : model.sequences)
                            if (guide.Allows(s.name)) {
                                const bool nonLooping =
                                    (static_cast<u32>(s.flags) &
                                     static_cast<u32>(whiteout::mdx::Sequence::Flag::NonLooping)) !=
                                    0;
                                (nonLooping ? once : loops) = true;
                                clips += (clips.empty() ? "" : ", ") + s.name +
                                         (nonLooping ? " (once)" : " (loops)");
                            }
                        kind = loops && once ? "default off, on in looping and one-shot clips"
                               : loops       ? "default off, on in looping clips"
                               : once        ? "default off, on in one-shot clips"
                                             : "default off, on in none";
                    }
                    StopKind& k = stopKinds[kind];
                    ++k.nodes;
                    k.hosts.insert(std::string(label) + ":" + path);
                    if (k.examples.size() < 6) {
                        char buf[64];
                        std::snprintf(buf, sizeof buf, " | content %.2f s | ", f.stopEnd);
                        k.examples.push_back(std::string(label) + ":" + path + " | " +
                                             paths[*effect] + buf + c.animVisibilityGuide + " | " +
                                             clips);
                    }
                }
                any = true;
                ++nodes;
                nodesWhole += f.crossed >= f.drawn ? 1 : 0;
                nodesNone += f.crossed == 0 ? 1 : 0;
                all = all && f.crossed >= f.drawn;
                lost.insert(f.stops.begin(), f.stops.end());
                placed.insert(*effect);
                if (hostsOut != nullptr) {
                    line += std::string(line.empty() ? "" : ",") + "{\"node\":\"" + c.node.name +
                            "\",\"effect\":\"" + paths[*effect] +
                            "\",\"drawn\":" + std::to_string(f.drawn) +
                            ",\"crossed\":" + std::to_string(f.crossed) +
                            ",\"superposable\":" + std::to_string(f.superposable) +
                            ",\"bursts\":" + std::to_string(f.bursts) + ",\"stops\":[";
                    bool first = true;
                    for (const std::string& stop : f.stops) {
                        std::string quoted;
                        for (const char ch : stop)
                            quoted += ch == '"' || ch == '\\' ? std::string("\\") + ch
                                                              : std::string(1, ch);
                        line += (first ? "\"" : ",\"") + quoted + "\"";
                        first = false;
                    }
                    line += "]}";
                }
            }
            if (!any)
                continue;
            if (hostsOut != nullptr)
                std::fprintf(hostsOut, "{\"tier\":\"%s\",\"host\":\"%s\",\"nodes\":[%s]}\n",
                             label, path.c_str(), line.c_str());
            ++hosts;
            whole += all ? 1 : 0;
            for (const std::string& s : lost)
                ++hostStops[s];
            for (const std::size_t e : placed)
                ++effectHosts[e];
            std::pair<u64, u64>& folder =
                byFolder[std::string(label) + ":" + Lower(path.substr(0, path.find_first_of("/\\")))];
            ++folder.first;
            folder.second += all ? 1 : 0;
        }
    }
    storage.provider.SetArtTier(Wc3ArtTier::Definitive);
    if (hostsOut != nullptr)
        std::fclose(hostsOut);
    std::printf("[corn-fit] hosts %llu, every drawn layer crossing %llu (%.1f%%); nodes %llu: "
                "whole %llu, none %llu\n",
                (unsigned long long)hosts, (unsigned long long)whole,
                100.0 * static_cast<f64>(whole) / static_cast<f64>(std::max<u64>(1, hosts)),
                (unsigned long long)nodes, (unsigned long long)nodesWhole,
                (unsigned long long)nodesNone);
    for (const auto& [folder, n] : byFolder)
        std::printf("[corn-fit]   hosts in %-24s %5llu, whole %5llu\n", folder.c_str(),
                    (unsigned long long)n.first, (unsigned long long)n.second);
    for (const auto& [kind, k] : stopKinds) {
        std::printf("[corn-fit]   stop content: %-46s nodes %5llu, hosts %5llu\n", kind.c_str(),
                    (unsigned long long)k.nodes, (unsigned long long)k.hosts.size());
        for (const std::string& e : k.examples)
            std::printf("[corn-fit]     %s\n", e.c_str());
    }
    sorted.clear();
    for (const auto& [k, v] : hostStops)
        sorted.emplace_back(v, k);
    std::sort(sorted.rbegin(), sorted.rend());
    for (std::size_t i = 0; i < sorted.size() && i < 40; ++i)
        std::printf("[corn-fit]   hosts losing a layer %5llu  %s\n",
                    (unsigned long long)sorted[i].first, sorted[i].second.c_str());
    // The effects most placed that lose a layer.
    std::vector<std::pair<u64, std::size_t>> placedMost;
    for (const auto& [e, n] : effectHosts)
        if (fates[e].crossed < fates[e].drawn)
            placedMost.emplace_back(n, e);
    std::sort(placedMost.rbegin(), placedMost.rend());
    for (std::size_t i = 0; i < placedMost.size() && i < 40; ++i) {
        const Fate& f = fates[placedMost[i].second];
        std::printf("[corn-fit]   placed on %4llu hosts, %u of %u cross: %s | %s\n",
                    (unsigned long long)placedMost[i].first, f.crossed, f.drawn,
                    paths[placedMost[i].second].c_str(),
                    f.stops.empty() ? "" : f.stops.begin()->c_str());
    }
}

// D§12.4, the bake: an immortal layer of at most eight particles becomes quads
// on bones keyed on a global loop. How many there are, what their loops come
// to, and what their particles spawn as they live and as they die.
// WDX_TEST_CORN_BAKE_SHOW=1 lists each.
TEST_CASE("corn_fit: the immortal layers a bake takes", "[.corn-bake-census]") {
    Wc3Storage& storage = Storage();
    if (!storage.skip.empty())
        SKIP(storage.skip);
    std::vector<std::vector<u8>> effects;
    std::vector<std::string> paths;
    {
        std::set<std::vector<u8>> seen;
        for (const auto tier :
             {Wc3ArtTier::Classic, Wc3ArtTier::Reforged, Wc3ArtTier::Definitive}) {
            storage.provider.SetArtTier(tier);
            for (const std::string& path : storage.pkbs) {
                std::optional<std::vector<u8>> bytes = storage.provider.ReadFile(path);
                if (bytes && !bytes->empty() && seen.insert(*bytes).second) {
                    effects.push_back(std::move(*bytes));
                    paths.push_back(path);
                }
            }
        }
        storage.provider.SetArtTier(Wc3ArtTier::Definitive);
    }
    const bool show = std::getenv("WDX_TEST_CORN_BAKE_SHOW") != nullptr;
    std::mutex mutex;
    std::atomic<std::size_t> next{0};
    std::map<std::string, u64> tally;
    std::set<std::size_t> effectsTaken;
    std::vector<std::thread> pool;
    const unsigned threads = std::max(1u, std::min(12u, std::thread::hardware_concurrency()));
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (std::size_t i = next++; i < effects.size(); i = next++) {
                const cr::ReadResult read = cr::ReadEffect(effects[i]);
                if (!read.model)
                    continue;
                const cr::EffectModel& model = *read.model;
                for (std::size_t li = 0; li < model.layers.size(); ++li) {
                    const cr::Layer& layer = model.layers[li];
                    if (!layer.Drawn())
                        continue;
                    std::vector<std::string> fields, angles;
                    std::string modes;
                    bool others = false;
                    for (const cr::Renderer& r : layer.renderers) {
                        if (!r.enabled)
                            continue;
                        if (r.cls != cr::RendererClass::Billboard) {
                            others = true;
                            continue;
                        }
                        modes += std::to_string(r.billboardMode);
                        for (const cr::RendererInput& in : r.inputs) {
                            if (in.field.empty() ||
                                std::find(fields.begin(), fields.end(), in.field) != fields.end())
                                continue;
                            fields.push_back(in.field);
                            if (in.semantic == 6 && in.additional.empty())
                                angles.push_back(in.field);
                        }
                    }
                    corn_dag::ClassifyOptions few;
                    few.seeds = 8;
                    few.corners = 2;
                    few.fields = {fields.empty() ? std::string() : fields.front()};
                    const corn_dag::LayerReading reading = corn_dag::Classify(model, layer, few);
                    if (!reading.lifetime.classified || !reading.lifetime.infinite)
                        continue;
                    const corn_fit::SpawnReading spawn = corn_fit::ReadSpawn(model, layer);
                    const u32 kept = spawn.stops > 0.0
                                         ? spawn.started
                                         : (spawn.burst > 0 ? spawn.burst : spawn.started);
                    std::string fate;
                    corn_dag::BakeReading bake;
                    if (!spawn.steady)
                        fate = "spawn: " + spawn.why;
                    else if (spawn.rate > 0.0 && spawn.stops <= 0.0)
                        fate = "more born at a steady rate";
                    else if (kept == 0)
                        fate = "none born";
                    else if (kept > 8)
                        fate = "more than eight";
                    else if (others || modes.empty())
                        fate = "not billboards alone";
                    else {
                        bake = corn_dag::ReadBake(model, layer, kept, fields, angles, spawn.delay,
                                                  spawn.share);
                        if (!bake.why.empty())
                            fate = "unread: " + bake.why;
                    }
                    // Its children, by how their event is kicked.
                    std::string children;
                    u32 trails = 0, distance = 0, deaths = 0, idle = 0;
                    for (const cr::Layer& child : model.layers)
                        for (const i32 e : child.parentEvents) {
                            if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size() ||
                                model.eventSlots[e].parentLayer != static_cast<i32>(li))
                                continue;
                            std::string name = model.eventSlots[e].name;
                            if (name.rfind("__e_", 0) == 0)
                                name = name.substr(4);
                            f64 life = 0.0, moving = 0.0, death = 0.0;
                            for (const auto& p : bake.particles) {
                                if (const auto it = p.kicks.find(name); it != p.kicks.end())
                                    life += it->second;
                                if (const auto it = p.movingKicks.find(name);
                                    it != p.movingKicks.end())
                                    moving += it->second;
                                if (const auto it = p.deathKicks.find(name);
                                    it != p.deathKicks.end())
                                    death += it->second;
                            }
                            const char* how = life > 0     ? "trail"
                                              : moving > 0 ? "distance"
                                              : death > 0  ? "death"
                                                           : "idle";
                            (life > 0     ? trails
                             : moving > 0 ? distance
                             : death > 0  ? deaths
                                          : idle) += 1;
                            children += std::string(" ") + child.name +
                                        (child.Drawn() ? "" : "(undrawn)") + "/" + how;
                        }
                    std::string loops;
                    bool intro = false, killed = false;
                    for (const auto& p : bake.particles) {
                        for (std::size_t f = 0; f < p.loops.size() && &p == &bake.particles.front();
                             ++f) {
                            char one[160];
                            const auto& v = p.values[f].front();
                            if (bake.widths[f] >= 3)
                                std::snprintf(one, sizeof(one), " %s=%.2f@(%.3g %.3g %.3g)",
                                              bake.fields[f].c_str(), p.loops[f] * bake.step, v[0],
                                              v[1], v[2]);
                            else
                                std::snprintf(one, sizeof(one), " %s=%.2f", bake.fields[f].c_str(),
                                              p.loops[f] * bake.step);
                            loops += one;
                        }
                        intro = intro || p.intro;
                        killed = killed || p.killedOnStop;
                    }
                    if (!bake.particles.empty())
                        for (const auto& [event, elements] : bake.particles.front().hands) {
                            const auto at = bake.particles.front().handsAt.find(event);
                            loops +=
                                " | " + event + " hands " +
                                (at != bake.particles.front().handsAt.end() ? at->second : "?") +
                                " of";
                            for (const auto& [element, value] : elements)
                                loops += " " + element;
                        }
                    std::lock_guard lock(mutex);
                    const bool taken = fate.empty();
                    const std::size_t colon = fate.find(':');
                    ++tally[taken ? "taken" : "left: " + fate.substr(0, colon)];
                    if (taken) {
                        effectsTaken.insert(i);
                        ++tally["taken, " + std::to_string(kept) + " particle(s)"];
                        ++tally["taken, modes " + modes];
                        bool still = true;
                        for (const auto& p : bake.particles)
                            for (const u32 l : p.loops)
                                still = still && l == 0;
                        ++tally[still ? "taken, still" : "taken, looping"];
                        if (intro)
                            ++tally["taken, an intro"];
                        if (killed)
                            ++tally["taken, killed on stop"];
                        if (trails > 0)
                            ++tally["taken, with trail children"];
                        if (distance > 0)
                            ++tally["taken, with trail children by distance"];
                        if (deaths > 0)
                            ++tally["taken, with death children"];
                        if (idle > 0)
                            ++tally["taken, with children never kicked"];
                    }
                    if (show)
                        std::printf("[corn-bake] %s | %s | %u | modes %s | %s |%s |%s%s%s\n",
                                    paths[i].c_str(), layer.name.c_str(), kept, modes.c_str(),
                                    taken ? "taken" : fate.c_str(), loops.c_str(), children.c_str(),
                                    intro ? " | intro" : "", killed ? " | killed on stop" : "");
                }
            }
        });
    for (std::thread& t : pool)
        t.join();
    std::printf("[corn-bake] effects %zu, effects with a layer taken %zu\n", effects.size(),
                effectsTaken.size());
    for (const auto& [what, n] : tally)
        std::printf("[corn-bake]   %6llu  %s\n", static_cast<unsigned long long>(n), what.c_str());
}
