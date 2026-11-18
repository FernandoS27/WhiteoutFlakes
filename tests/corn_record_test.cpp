// The cornflakes recorder (WC3_CORN_TO_SC2_PLAN.md P0.3): a recording is
// deterministic for a seed, two seeds agree under Rule B, and a flown run
// leaves world-space particles behind while local ones follow the emitter.
//   [cornsc2][record]          a synthetic effect with one local and one world layer
//   [cornsc2][record][casc]    smokesmudge over seeds, arrowmissile flown

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "corn_sim.h"

#include "io/file_content_provider.h"
#include "renderer/effect_record/compare.h"
#include "renderer/effect_record/corn_record.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_map>

using namespace whiteout::flakes;
namespace er = whiteout::flakes::effect_record;

namespace {

std::vector<u8> ReadAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Root -> Emitter -> {Local, World}. Local draws at the emitter's position
// every frame; World keeps where it was born. No random draw in a drawn layer
// (a CornSyrup build would bind its renderer one field short, B9).
std::vector<corn_sim::BundleFile> SpaceBundle() {
    const std::string dir = "space.cfxb/";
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
                               "    &Emitter emits \"__e_Child\" -> [&Local, &World];\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &RootLayer.\"Signal\";\n"
                               "}\n";
    const std::string renderers = "renderer Near : Billboard {\n"
                                  "    Transparent = true;\n"
                                  "    Diffuse = true;\n"
                                  "    EnableRendering = true;\n"
                                  "    BillboardingMode = ScreenAligned;\n"
                                  "    Diffuse.DiffuseMap = \"Textures/near.tif\";\n"
                                  "}\n"
                                  "renderer Far : Billboard {\n"
                                  "    Transparent = true;\n"
                                  "    Diffuse = true;\n"
                                  "    EnableRendering = true;\n"
                                  "    BillboardingMode = ScreenAligned;\n"
                                  "    Diffuse.DiffuseMap = \"Textures/far.tif\";\n"
                                  "}\n";
    const auto drawn = [](const std::string& name, const std::string& renderer, const std::string& evolve) {
        return "layer " + name +
               " {\n"
               "    properties {\n"
               "        Renderers = [&" +
               renderer +
               "];\n"
               "    }\n"
               "    root auto;\n"
               "    init {\n"
               "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; }\n"
               "        self.invLife = 0.5;\n"
               "        Position = effect.position() + #f32x3(0.0, 0.0, 1.0);\n"
               "        Enabled = true;\n"
               "        Size = 0.5;\n"
               "    }\n"
               "    evolve {\n"
               "        needs { \"Position\" : f32x3; }\n" +
               evolve +
               "    }\n"
               "    bind " +
               renderer +
               " {\n"
               "        \"Position\" -> Position;\n"
               "        \"Enabled\" -> Enabled;\n"
               "        \"Size\" -> SizeScale;\n"
               "    }\n"
               "}\n";
    };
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
        "        let gen : i32x3 = generate(prev, scene.dt * 20.0, 1.0, 0.0, 1.0);\n"
        "        let key : i32 = __e_Child.initPayload(0, gen);\n"
        "        __e_Child.kick(key);\n"
        "        EventAccum = gen.xy;\n"
        "    }\n"
        "}\n" +
        drawn("Local", "Near", "        Position = effect.position() + #f32x3(0.0, 0.0, 1.0);\n") +
        drawn("World", "Far", "        Position = Position;\n");
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/templates.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0];\n}\n"},
        {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

std::optional<std::size_t> LayerDrawing(const er::Recording& r, const std::string& diffuse) {
    for (std::size_t l = 0; l < r.layers.size(); ++l)
        if (r.layers[l].diffuse == diffuse)
            return l;
    return std::nullopt;
}

/// The largest distance any particle of @p layer moved between two frames it
/// was alive in, and the emitter's.
std::pair<f64, f64> LargestStep(const er::Recording& r, std::size_t layer) {
    f64 particle = 0.0, emitter = 0.0;
    for (std::size_t f = 1; f < r.frames.size(); ++f) {
        std::unordered_map<u64, const er::Particle*> before;
        for (const er::Particle& p : r.frames[f - 1].layers[layer].particles)
            before[p.id] = &p;
        for (const er::Particle& p : r.frames[f].layers[layer].particles) {
            const auto it = before.find(p.id);
            if (it == before.end())
                continue;
            f64 d = 0.0;
            for (int k = 0; k < 3; ++k)
                d += std::pow(p[er::Stream::Position][k] - (*it->second)[er::Stream::Position][k], 2.0);
            particle = std::max(particle, std::sqrt(d));
        }
        f64 e = 0.0;
        for (int k = 0; k < 3; ++k)
            e += std::pow(r.frames[f].emitter[k][3] - r.frames[f - 1].emitter[k][3], 2.0);
        emitter = std::max(emitter, std::sqrt(e));
    }
    return {particle, emitter};
}

} // namespace

TEST_CASE("corn_record: a recording is deterministic and holds the drawn world", "[cornsc2][record]") {
    const corn_sim::Built built = corn_sim::BuildBundle(SpaceBundle(), "space.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);

    er::CornRecordOptions o;
    o.frames = 60;
    o.path.velocity = {6.0f, 0.0f, 0.0f};
    std::string error;
    const std::optional<er::Recording> a = er::RecordCorn(pkb, o, error);
    INFO(error);
    REQUIRE(a);
    const std::optional<er::Recording> b = er::RecordCorn(pkb, o, error);
    REQUIRE(b);

    SECTION("the same seed records the same bytes") {
        CHECK(a->Bytes() == b->Bytes());
        CHECK(a->Bytes().size() > 1000);
    }

    SECTION("births come at the emitter's rate") {
        const auto local = LayerDrawing(*a, "Textures/near.tif");
        REQUIRE(local);
        // 20 a second for two seconds, give or take the frame the root takes.
        CHECK(a->Births(*local) >= 38);
        CHECK(a->Births(*local) <= 40);
    }

    SECTION("flown: the local layer follows the emitter, the world layer stays") {
        const auto local = LayerDrawing(*a, "Textures/near.tif");
        const auto world = LayerDrawing(*a, "Textures/far.tif");
        REQUIRE(local);
        REQUIRE(world);
        const auto [localStep, emitterStep] = LargestStep(*a, *local);
        const auto [worldStep, unused] = LargestStep(*a, *world);
        CHECK_THAT(emitterStep, Catch::Matchers::WithinAbs(0.2, 1e-4));
        CHECK_THAT(localStep, Catch::Matchers::WithinAbs(emitterStep, 1e-4));
        CHECK(worldStep < 1e-5);
        // Every particle carries what the renderer reads.
        for (const er::Particle* p : er::AllSeen(*a, *world))
            CHECK((p->Has(er::Stream::Position) && p->Has(er::Stream::Size)));
    }
}

// ---------------------------------------------------------------------------
// Shipped carriers out of the Warcraft III storage.
// ---------------------------------------------------------------------------

namespace {

std::vector<u8> FromStorage(const std::string& leaf, std::string& skip) {
    static io::FileContentProvider provider;
    static std::vector<std::string> pkbs;
    static std::string why;
    static bool opened = false;
    if (!opened) {
        opened = true;
        provider.SetGame(ProductId::Wc3);
        const std::string root = provider.GamePath(ProductId::Wc3);
        if (root.empty())
            why = "no Warcraft III install";
        else {
            provider.SetInstallPath(root);
            if (!provider.HasCasc())
                why = "no Warcraft III storage";
            else {
                provider.SetArtTier(Wc3ArtTier::Definitive);
                for (const std::string& f : provider.ListFiles("", true))
                    if (f.size() > 4 && f.compare(f.size() - 4, 4, ".pkb") == 0)
                        pkbs.push_back(f);
            }
        }
    }
    skip = why;
    for (const std::string& f : pkbs) {
        std::string l = f;
        for (char& c : l)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c == '\\' ? '/' : c)));
        if (l.size() >= leaf.size() && l.compare(l.size() - leaf.size(), leaf.size(), leaf) == 0)
            return provider.ReadFile(f).value_or(std::vector<u8>{});
    }
    return {};
}

} // namespace

TEST_CASE("corn_record: two seeds of a shipped effect agree under Rule B", "[cornsc2][record][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("doodads/lordaeronsummer/props/smokesmudge/smokesmudge.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    er::CornRecordOptions o;
    o.frames = 900; // 30 s: the noise floor needs the particles (D§3.3)
    std::string error;
    o.seed = 1;
    const std::optional<er::Recording> a = er::RecordCorn(pkb, o, error);
    o.seed = 2;
    const std::optional<er::Recording> b = er::RecordCorn(pkb, o, error);
    INFO(error);
    REQUIRE(a);
    REQUIRE(b);
    std::optional<std::size_t> smoke;
    for (std::size_t l = 0; l < a->layers.size(); ++l)
        if (a->layers[l].drawn)
            smoke = l;
    REQUIRE(smoke);
    const f64 n = static_cast<f64>(std::min(a->Births(*smoke), b->Births(*smoke)));
    INFO("births " << n);
    REQUIRE(n > 100);
    const f64 critical = er::RuleBCritical(n);
    const f64 life = er::KsDistance(er::Lifetimes(*a, *smoke), er::Lifetimes(*b, *smoke));
    const f64 rotation = er::KsDistance(er::BirthValues(*a, *smoke, er::Stream::Rotation, 0),
                                        er::BirthValues(*b, *smoke, er::Stream::Rotation, 0));
    INFO("KS lifetime " << life << ", rotation " << rotation << ", critical " << critical);
    CHECK(er::Judge(life, critical).pass);
    CHECK(er::Judge(rotation, critical).pass);
    // Different seeds, different particles.
    CHECK(a->Bytes() != b->Bytes());
}

TEST_CASE("corn_record: flown, an arrow's trail stays behind its head", "[cornsc2][record][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/weapons/arrow/arrowmissile.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    er::CornRecordOptions o;
    o.frames = 30;
    o.path.velocity = {9.0f, 0.0f, 0.0f}; // 900 Warcraft III units a second
    std::string error;
    const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
    INFO(error);
    REQUIRE(r);
    // The head: one particle that lives the whole flight; the trail: many.
    std::optional<std::size_t> head, trail;
    for (std::size_t l = 0; l < r->layers.size(); ++l) {
        if (!r->layers[l].drawn || r->Births(l) == 0)
            continue;
        if (r->Births(l) == 1)
            head = l;
        else if (!trail || r->Births(l) > r->Births(*trail))
            trail = l;
    }
    REQUIRE(head);
    REQUIRE(trail);
    const auto [headStep, emitterStep] = LargestStep(*r, *head);
    const auto [trailStep, unused] = LargestStep(*r, *trail);
    INFO("head " << headStep << ", trail " << trailStep << ", emitter " << emitterStep);
    CHECK_THAT(headStep, Catch::Matchers::WithinRel(emitterStep, 0.05));
    CHECK(trailStep < 0.25 * emitterStep);
}

// ---------------------------------------------------------------------------
// P0.4: the parity fixes (CORN_SC2_BUGS_HANDOFF.md B1–B3).
// ---------------------------------------------------------------------------

namespace {

// One particle, born at the first frame, in each of four layers: Drop falls
// from 2 units onto the ground and stops; Through falls with collision off;
// Snap probes the ground at birth with a length-0 ray, which misses; Rest is
// born on the ground at the end of its frame, so its first step is 0 long.
std::vector<corn_sim::BundleFile> DropBundle() {
    const std::string dir = "drop.cfxb/";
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
                               "    &Emitter emits \"__e_Child\" -> [&Drop, &Through, &Snap, &Rest];\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &RootLayer.\"Signal\";\n"
                               "}\n";
    std::string renderers;
    for (const char* r : {"A", "B", "C", "D"})
        renderers += std::string("renderer ") + r +
                     " : Billboard {\n"
                     "    Transparent = true;\n"
                     "    Diffuse = true;\n"
                     "    EnableRendering = true;\n"
                     "    BillboardingMode = ScreenAligned;\n"
                     "    Diffuse.DiffuseMap = \"Textures/" +
                     r + ".tif\";\n}\n";
    const auto layer = [](const std::string& name, const std::string& renderer, const std::string& init,
                          const std::string& evolve) {
        return "layer " + name + " {\n    properties {\n        Renderers = [&" + renderer +
               "];\n    }\n    root auto;\n    init {\n"
               "        needs { \"Position\" : f32x3; \"Velocity\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; }\n"
               "        self.invLife = 0.5;\n"
               "        Enabled = true;\n"
               "        Size = 0.2;\n"
               "        Velocity = #f32x3(0.0, 0.0, 0.0);\n" +
               init + "    }\n    evolve {\n        needs { \"Position\" : f32x3; \"Velocity\" : f32x3; }\n" + evolve +
               "    }\n    bind " + renderer +
               " {\n        \"Position\" -> Position;\n        \"Enabled\" -> Enabled;\n"
               "        \"Size\" -> SizeScale;\n    }\n}\n";
    };
    const std::string fall = "        let prev : f32x3 = Position;\n"
                             "        let p : f32x3 = Position;\n"
                             "        let v : f32x3 = Velocity;\n"
                             "        physics.integrate(position = p, velocity = v, acceleration = #f32x3(0.0, 0.0, -9.8));\n";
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
        "        needs { \"EventAccum\" : i32x2; \"Done\" : i32; }\n"
        "        self.invLife = 0.0;\n"
        "        EventAccum = #i32x2(0, 0);\n"
        "        Done = 0;\n"
        "    }\n"
        "    evolve {\n"
        "        needs { \"EventAccum\" : i32x2; \"Done\" : i32; }\n"
        "        let prev : i32x2 = EventAccum;\n"
        "        let n : f32 = select(Done == 0, 1.0, 0.0);\n"
        "        let gen : i32x3 = generate(prev, n, 1.0, 0.0, 1.0);\n"
        "        let key : i32 = __e_Child.initPayload(0, gen);\n"
        "        __e_Child.kick(key);\n"
        "        EventAccum = gen.xy;\n"
        "        Done = 1;\n"
        "    }\n"
        "}\n" +
        layer("Drop", "A", "        Position = #f32x3(0.0, 0.0, 2.0);\n",
              fall + "        physics.collision(position = p, velocity = v, previous = prev, restitution = 0.0);\n"
                     "        Position = p;\n        Velocity = v;\n") +
        layer("Through", "B", "        Position = #f32x3(1.0, 0.0, 2.0);\n",
              fall + "        physics.collision(position = p, velocity = v, previous = prev, restitution = 0.0, "
                     "enabled = false);\n"
                     "        Position = p;\n        Velocity = v;\n") +
        layer("Snap", "C",
              "        let start : f32x3 = #f32x3(2.0, 0.0, 3.0);\n"
              "        let hit : f32x4 = scene.intersect(start, #f32x3(0.0, 0.0, -1.0), 0.0, true, 0);\n"
              "        Position = select(isfinite(hit.w), start + #f32x3(0.0, 0.0, -1.0) * hit.www, start);\n",
              "        Position = Position;\n") +
        layer("Rest", "D", "        Position = #f32x3(3.0, 0.0, 0.0);\n",
              fall + "        physics.collision(position = p, velocity = v, previous = prev, restitution = 0.0);\n"
                     "        Position = p;\n        Velocity = v;\n");
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/templates.cfx\";\nimport \"stdlib/physics.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0];\n}\n"},
        {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

// The timeline kicks Spark straight off two events, at 0 and at 0.05 s.
std::vector<corn_sim::BundleFile> TimelineBundle() {
    const std::string dir = "timeline.cfxb/";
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
                               "    &RootLayer emits \"Signal\" -> &Spark;\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &RootLayer.\"Signal\";\n"
                               "}\n";
    const std::string renderers = "renderer S : Billboard {\n"
                                  "    Transparent = true;\n"
                                  "    Diffuse = true;\n"
                                  "    EnableRendering = true;\n"
                                  "    BillboardingMode = ScreenAligned;\n"
                                  "    Diffuse.DiffuseMap = \"Textures/spark.tif\";\n"
                                  "}\n";
    const std::string code = "layer RootLayer extends RootLayerTemplate {\n"
                             "    using { \"_sd_eventStream\" = sd0; }\n"
                             "}\n"
                             "layer Spark {\n"
                             "    properties {\n"
                             "        Renderers = [&S];\n"
                             "    }\n"
                             "    root auto;\n"
                             "    init {\n"
                             "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; }\n"
                             "        self.invLife = 0.5;\n"
                             "        Position = #f32x3(0.0, 0.0, 1.0);\n"
                             "        Enabled = true;\n"
                             "        Size = 0.2;\n"
                             "    }\n"
                             "    evolve {\n"
                             "        needs { \"Position\" : f32x3; }\n"
                             "        Position = Position;\n"
                             "    }\n"
                             "    bind S {\n"
                             "        \"Position\" -> Position;\n"
                             "        \"Enabled\" -> Enabled;\n"
                             "        \"Size\" -> SizeScale;\n"
                             "    }\n"
                             "}\n";
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/templates.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0, 0.05];\n}\n"},
        {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

// The timeline's event at 0 kicks two spawners that kick one Spark each on
// their first step: Empty's carry starts at 0, Part's at 0.75 (an i32x2 of its
// bits; the shipped spawners' 0.99999994 passes through f32 in the compiler
// and comes out 1.0).
std::vector<corn_sim::BundleFile> SpawnerBundle() {
    const std::string dir = "spawner.cfxb/";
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
                               "    &RootLayer emits \"Signal\" -> [&Empty, &Part];\n"
                               "    &Empty emits \"__e_Child\" -> &SparkEmpty;\n"
                               "    &Part emits \"__e_Child\" -> &SparkPart;\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &RootLayer.\"Signal\";\n"
                               "}\n";
    std::string renderers;
    for (const char* r : {"E", "P"})
        renderers += std::string("renderer ") + r +
                     " : Billboard {\n"
                     "    Transparent = true;\n"
                     "    Diffuse = true;\n"
                     "    EnableRendering = true;\n"
                     "    BillboardingMode = ScreenAligned;\n"
                     "    Diffuse.DiffuseMap = \"Textures/" +
                     r + ".tif\";\n}\n";
    const auto spawner = [](const std::string& name, const std::string& carry) {
        return "layer " + name +
               " {\n"
               "    properties {\n"
               "        Events = [];\n"
               "        metaData;\n"
               "    }\n"
               "    root;\n"
               "    event __e_Child;\n"
               "    init {\n"
               "        needs { \"EventAccum\" : i32x2; \"Done\" : i32; }\n"
               "        self.invLife = 0.0;\n"
               "        EventAccum = #i32x2(" +
               carry +
               ", 0);\n"
               "        Done = 0;\n"
               "    }\n"
               "    evolve {\n"
               "        needs { \"EventAccum\" : i32x2; \"Done\" : i32; }\n"
               "        let prev : i32x2 = EventAccum;\n"
               "        let n : f32 = select(Done == 0, 1.0, 0.0);\n"
               "        let gen : i32x3 = generate(prev, n, 1.0, 0.0, 1.0);\n"
               "        let key : i32 = __e_Child.initPayload(0, gen);\n"
               "        __e_Child.kick(key);\n"
               "        EventAccum = gen.xy;\n"
               "        Done = 1;\n"
               "    }\n"
               "}\n";
    };
    const auto spark = [](const std::string& name, const std::string& renderer) {
        return "layer " + name + " {\n    properties {\n        Renderers = [&" + renderer +
               "];\n    }\n    root auto;\n    init {\n"
               "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; }\n"
               "        self.invLife = 0.5;\n"
               "        Position = #f32x3(0.0, 0.0, 1.0);\n"
               "        Enabled = true;\n"
               "        Size = 0.2;\n"
               "    }\n    evolve {\n        needs { \"Position\" : f32x3; }\n"
               "        Position = Position;\n    }\n    bind " +
               renderer +
               " {\n        \"Position\" -> Position;\n        \"Enabled\" -> Enabled;\n"
               "        \"Size\" -> SizeScale;\n    }\n}\n";
    };
    const std::string code = "layer RootLayer extends RootLayerTemplate {\n"
                             "    using { \"_sd_eventStream\" = sd0; }\n"
                             "}\n" +
                             spawner("Empty", "0") + spawner("Part", "1061158912") +
                             spark("SparkEmpty", "E") + spark("SparkPart", "P");
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/templates.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0];\n}\n"},
        {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

/// Each frame's z of the one particle of the layer drawing @p diffuse.
std::vector<f32> HeightTrack(const er::Recording& r, const std::string& diffuse) {
    std::vector<f32> z;
    const auto layer = LayerDrawing(r, diffuse);
    if (!layer)
        return z;
    for (const er::Frame& f : r.frames)
        z.push_back(f.layers[*layer].particles.empty() ? std::nanf("")
                                                       : f.layers[*layer].particles[0][er::Stream::Position][2]);
    return z;
}

} // namespace

TEST_CASE("corn_record: B3, scene.intersect hits the ground", "[cornsc2][record][parity]") {
    const corn_sim::Built built = corn_sim::BuildBundle(DropBundle(), "drop.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    er::CornRecordOptions o;
    o.frames = 45;
    std::string error;
    const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
    INFO(error);
    REQUIRE(r);

    const std::vector<f32> drop = HeightTrack(*r, "Textures/A.tif");
    const std::vector<f32> through = HeightTrack(*r, "Textures/B.tif");
    const std::vector<f32> snap = HeightTrack(*r, "Textures/C.tif");
    REQUIRE(drop.size() == 45);
    // Lands sqrt(2 h / g) after its birth (its first frame less the age it
    // has there) and stays on the ground.
    const f64 landing = std::sqrt(2.0 * 2.0 / 9.8);
    std::optional<f64> born, landed;
    const auto dropLayer = LayerDrawing(*r, "Textures/A.tif");
    REQUIRE(dropLayer);
    for (std::size_t f = 0; f < drop.size(); ++f) {
        if (std::isnan(drop[f]))
            continue;
        const er::Particle& p = r->frames[f].layers[*dropLayer].particles[0];
        if (!born)
            born = r->frames[f].time - p.lifeRatio * p.life;
        CHECK(drop[f] >= -1e-4f);
        if (!landed && drop[f] < 1e-3f)
            landed = r->frames[f].time - *born;
    }
    REQUIRE(landed);
    INFO("landed " << *landed << " after its birth, analytic " << landing);
    CHECK(std::abs(*landed - landing) <= 2.0 * o.dt);
    // `enabled = false` misses: it falls through.
    CHECK(through[40] < -1.0f);
    // A length-0 probe misses, as the game's does: it stays where it was put.
    CHECK_THAT(snap[5], Catch::Matchers::WithinAbs(3.0, 1e-5));
    // Born on the ground with none of its frame left, its first step casts a
    // length-0 ray, which misses; it stays finite and on the ground.
    const auto restLayer = LayerDrawing(*r, "Textures/D.tif");
    REQUIRE(restLayer);
    std::size_t restFrames = 0;
    for (const er::Frame& f : r->frames)
        for (const er::Particle& p : f.layers[*restLayer].particles) {
            ++restFrames;
            CHECK(std::isfinite(p[er::Stream::Position][2]));
            CHECK_THAT(p[er::Stream::Position][2], Catch::Matchers::WithinAbs(0.0, 1e-4));
        }
    CHECK(restFrames > 10);

    SECTION("without a scene every ray misses, as before the fix") {
        er::CornRecordOptions none = o;
        none.ground.reset();
        const std::optional<er::Recording> m = er::RecordCorn(pkb, none, error);
        REQUIRE(m);
        CHECK(HeightTrack(*m, "Textures/A.tif")[40] < -1.0f);
    }
}

TEST_CASE("corn_record: B2, a newborn lives its share of its spawn frame", "[cornsc2][record][parity]") {
    const corn_sim::Built built = corn_sim::BuildBundle(SpaceBundle(), "space.cfxb");
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    er::CornRecordOptions o;
    o.frames = 60;
    std::string error;
    const auto shares = [&](bool on) {
        er::CornRecordOptions oo = o;
        oo.newbornShare = on;
        const std::optional<er::Recording> r = er::RecordCorn(pkb, oo, error);
        REQUIRE(r);
        const auto layer = LayerDrawing(*r, "Textures/near.tif");
        REQUIRE(layer);
        std::vector<f64> out;
        for (const er::Particle& p : er::FirstSeen(*r, *layer))
            out.push_back(p.lifeRatio * p.life / o.dt);
        return out;
    };
    const std::vector<f64> before = shares(false);
    const std::vector<f64> after = shares(true);
    REQUIRE(before.size() > 30);
    for (const f64 s : before)
        CHECK_THAT(s, Catch::Matchers::WithinAbs(1.0, 1e-4));
    // 20 a second at 30 frames a second: cursors at 2/3 and 1/3 of a frame.
    const auto [mn, mx] = std::minmax_element(after.begin(), after.end());
    INFO("first frame share: " << *mn << " .. " << *mx);
    CHECK(*mn >= -1e-6);
    CHECK(*mx < 1.0 - 1e-3);
    CHECK(*mx - *mn > 0.2);
}

TEST_CASE("corn_record: B2, a timeline child lives from its event to the frame's end", "[cornsc2][record][parity]") {
    // As the game's EventStream places it: the event at 0 has its whole
    // frame, the one at 0.05 s (1.5 frames at 30 a second) half of one.
    const corn_sim::Built built = corn_sim::BuildBundle(TimelineBundle(), "timeline.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    er::CornRecordOptions o;
    o.frames = 10;
    std::string error;
    const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
    INFO(error);
    REQUIRE(r);
    const auto layer = LayerDrawing(*r, "Textures/spark.tif");
    REQUIRE(layer);
    std::vector<f64> shares;
    for (const er::Particle& p : er::FirstSeen(*r, *layer))
        shares.push_back(p.lifeRatio * p.life / o.dt);
    REQUIRE(shares.size() == 2);
    std::sort(shares.begin(), shares.end());
    CHECK_THAT(shares[0], Catch::Matchers::WithinAbs(0.5, 1e-3));
    CHECK_THAT(shares[1], Catch::Matchers::WithinAbs(1.0, 1e-3));
}

TEST_CASE("corn_record: B2, a newborn's init reads scene.time at its birth", "[cornsc2][record][parity]") {
    // The game serves `scene.time` as the frame's end less the window's end
    // (`CParticleEvaluator_CPU::Eval`), and a spawn's window sits at its birth.
    // Each of the timeline's sparks (born 0.05 s apart) keeps the time its
    // init reads in x and its first step's in y: they differ by its age.
    std::vector<corn_sim::BundleFile> files = TimelineBundle();
    const auto swap = [&files](const std::string& from, const std::string& to) {
        for (corn_sim::BundleFile& f : files)
            if (const std::size_t at = f.second.find(from); at != std::string::npos)
                f.second.replace(at, from.size(), to);
    };
    swap("Position = #f32x3(0.0, 0.0, 1.0);", "Position = #f32x3(scene.time, 0.0, 1.0);");
    swap("Position = Position;", "Position = #f32x3(Position.x, scene.time, 1.0);");
    const corn_sim::Built built = corn_sim::BuildBundle(files, "timeline.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    std::string error;
    struct Born {
        f64 init = 0.0, step = 0.0, age = 0.0;
    };
    const auto births = [&](bool on) {
        er::CornRecordOptions o;
        o.frames = 10;
        o.newbornShare = on;
        const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
        REQUIRE(r);
        const auto layer = LayerDrawing(*r, "Textures/spark.tif");
        REQUIRE(layer);
        std::vector<Born> out;
        for (const er::Particle& p : er::FirstSeen(*r, *layer))
            out.push_back({p[er::Stream::Position][0], p[er::Stream::Position][1],
                           p.lifeRatio * p.life});
        std::sort(out.begin(), out.end(), [](const Born& a, const Born& b) { return a.init < b.init; });
        return out;
    };
    const std::vector<Born> at = births(true);
    REQUIRE(at.size() == 2);
    CHECK_THAT(at[1].init - at[0].init, Catch::Matchers::WithinAbs(0.05, 1e-4));
    for (const Born& b : at) {
        INFO("init " << b.init << ", first step " << b.step << ", age " << b.age);
        CHECK_THAT(b.step - b.init, Catch::Matchers::WithinAbs(b.age, 1e-4));
    }
    // Upstream reads the frame's end in both.
    for (const Born& b : births(false))
        CHECK_THAT(b.step - b.init, Catch::Matchers::WithinAbs(0.0, 1e-6));
}

TEST_CASE("corn_record: B2, a spawner's child lives from its place in the spawner's window", "[cornsc2][record][parity]") {
    // The game's generate places a child one step past the carry inside its
    // spawner's window (the whole frame here): an empty carry at the window's
    // end, none of the frame left; a carry of 0.75 a quarter in, 0.75 left.
    const corn_sim::Built built = corn_sim::BuildBundle(SpawnerBundle(), "spawner.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    er::CornRecordOptions o;
    o.frames = 10;
    std::string error;
    const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
    INFO(error);
    REQUIRE(r);
    const auto share = [&](const std::string& diffuse) {
        const auto layer = LayerDrawing(*r, diffuse);
        REQUIRE(layer);
        const std::vector<er::Particle> seen = er::FirstSeen(*r, *layer);
        REQUIRE(seen.size() == 1);
        return seen[0].lifeRatio * seen[0].life / o.dt;
    };
    CHECK_THAT(share("Textures/E.tif"), Catch::Matchers::WithinAbs(0.0, 1e-3));
    CHECK_THAT(share("Textures/P.tif"), Catch::Matchers::WithinAbs(0.75, 1e-3));
}

TEST_CASE("corn_record: B1, an arrow's impact sparks fire when its head is killed", "[cornsc2][record][parity][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/weapons/arrow/arrowmissile.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    // The game stops the missile on impact: the head kills itself, and the
    // evolve its layer owes on death runs in that frame (the updater's +232,
    // `NeedsEvolveOnDeath`), whose kicks set the sparks off.
    er::CornRecordOptions o;
    o.frames = 45;
    o.stopAt = 0.5f;
    o.path.velocity = {9.0f, 0.0f, 0.0f};
    u32 stopFrame = 0;
    while (static_cast<f32>(stopFrame) * o.dt < o.stopAt)
        ++stopFrame;
    const auto record = [&](bool fix, u32 seed) {
        o.seed = seed;
        o.evolveOnDeath = fix;
        std::string error;
        std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
        REQUIRE(r);
        return std::move(*r);
    };
    u32 fired = 0, onTime = 0;
    for (u32 seed = 1; seed <= 8; ++seed) {
        const er::Recording off = record(false, seed);
        const er::Recording on = record(true, seed);
        // A layer that never spawns without the fix, and does with it, first
        // on the frame the head dies.
        bool sparks = false, stopped = false;
        for (std::size_t l = 0; l < on.layers.size(); ++l)
            if (off.Births(l) == 0 && on.Births(l) > 0) {
                sparks = true;
                const std::vector<u32> frames = on.BirthsPerFrame(l);
                const auto first =
                    std::find_if(frames.begin(), frames.end(), [](u32 n) { return n > 0; });
                stopped = stopped || static_cast<u32>(first - frames.begin()) == stopFrame;
            }
        fired += sparks ? 1 : 0;
        onTime += stopped ? 1 : 0;
    }
    CHECK(fired == 8);
    CHECK(onTime == 8);
}

TEST_CASE("corn_record: B3, rock debris stays above the ground", "[cornsc2][record][parity][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("cinematics/a0m2c030_captainssacrifice/vfx/rocks.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    const auto below = [&](bool ground) {
        er::CornRecordOptions o;
        o.frames = 150;
        if (!ground)
            o.ground.reset();
        std::string error;
        const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
        REQUIRE(r);
        u64 seen = 0, under = 0;
        for (std::size_t l = 0; l < r->layers.size(); ++l)
            for (const er::Particle* p : er::AllSeen(*r, l))
                if (p->Has(er::Stream::Position)) {
                    ++seen;
                    under += (*p)[er::Stream::Position][2] < -0.01f ? 1 : 0;
                }
        return seen > 0 ? static_cast<f64>(under) / static_cast<f64>(seen) : 0.0;
    };
    const f64 before = below(false);
    const f64 after = below(true);
    INFO("particle frames below the ground: " << before << " before, " << after << " after");
    CHECK(before > 0.2);
    CHECK(after < 0.05);
}

// ---------------------------------------------------------------------------
// P0.9, M1: what a KPPE gate does to cornflakes' emission carry. 10 a second
// through `Game.EmissionRateMultiplier`, gated off from 1 s to 2 s. Written in
// the decompiler's layout (B9).
// ---------------------------------------------------------------------------

namespace {

std::vector<corn_sim::BundleFile> GateBundle() {
    const std::string dir = "gate.cfxb/";
    const std::string effect = "header {\n"
                               "    format = \"cfx/1\";\n"
                               "    cfx_version = 100;\n"
                               "    family = Warcraft3;\n"
                               "    LayerGraphCompileCache = &graph;\n"
                               "    AttributeFlatList = &attrs;\n"
                               "}\n"
                               "attributes {\n"
                               "    \"Game.EmissionRateMultiplier\" : f32 {\n"
                               "        default = (1, 0, 0, 0);\n"
                               "    }\n"
                               "}\n"
                               "graph {\n"
                               "    coordsys = (1, 5, 3, 1);\n"
                               "    spawn &L0;\n"
                               "    &L0 emits \"Signal\" -> &L1;\n"
                               "    &L1 emits \"__e_Child\" -> &L2;\n"
                               "    &L1 emits \"__e_OnDeath\";\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &L0.\"Signal\";\n"
                               "}\n";
    const std::string code =
        "layer L0 {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        sampler \"EventStream\" : EventStream = &sd0;\n"
        "    }\n"
        "    event Signal;\n"
        "    root;\n"
        "    init {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        self.invLife = 0.0;\n"
        "        PrevAge = 0.0;\n"
        "        EventAccum = #i32x2(0, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        let v1 : f32 = PrevAge;\n"
        "        let v2 : f32 = effect.age();\n"
        "        let v3 : i32x2 = EventAccum;\n"
        "        let v4 : i32x3 = EventStream.generate(v3, v1, v2, 0.0, scene.dt);\n"
        "        PrevAge = v2;\n"
        "        EventAccum = v4.xy;\n"
        "        let v5 : i32 = Signal.initPayload(0, v4);\n"
        "        Signal.kick(v5);\n"
        "        let v6 : f32 = self.lifeRatio;\n"
        "        let v7 : bool = effect.isRunning();\n"
        "        let v8 : f32 = EventStream.duration();\n"
        "        self.lifeRatio = select(v7 & v2 <= v8, v6, 1.0);\n"
        "    }\n"
        "}\n"
        "layer L1 {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        metaData;\n"
        "        attrib \"__a_Game.EmissionRateMultiplier\";\n"
        "    }\n"
        "    event __e_Child;\n"
        "    event __e_OnDeath;\n"
        "    root;\n"
        "    init {\n"
        "        needs {\n"
        "            \"internal_285275af\" : i32x2;\n"
        "        }\n"
        "        self.invLife = 0.0;\n"
        "        internal_285275af = #i32x2(1065353048, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs {\n"
        "            \"internal_285275af\" : i32x2;\n"
        "        }\n"
        "        let v1 : bool = effect.isRunning();\n"
        "        self.kill(lnot(v1));\n"
        "        let v2 : i32x2 = internal_285275af;\n"
        "        let m : f32 = __a_Game.EmissionRateMultiplier;\n"
        "        let v3 : i32x3 = generate(v2, scene.dt * 10.0 * m, 1.0, 0.0, 1.0);\n"
        "        let v4 : i32 = __e_Child.initPayload(0, v3);\n"
        "        __e_Child.kick(v4);\n"
        "        internal_285275af = v3.xy;\n"
        "    }\n"
        "}\n"
        "layer L2 {\n"
        "    properties {\n"
        "        Renderers = [&rend0];\n"
        "    }\n"
        "    root auto;\n"
        "    init {\n"
        "        needs {\n"
        "            \"n28__Enabled\" : bool;\n"
        "        }\n"
        "        self.invLife = 0.5;\n"
        "        n28__Enabled = true;\n"
        "    }\n"
        "    evolve physics {\n"
        "        needs {\n"
        "            \"n28__Position\" : f32x3;\n"
        "            \"n28__Size\" : f32;\n"
        "        }\n"
        "        n28__Position = #f32x3(0.0, 0.0, 0.0);\n"
        "        n28__Size = 0.5;\n"
        "    }\n"
        "    bind rend0 {\n"
        "        \"n28__Position\" -> Position;\n"
        "        \"n28__Size\" -> SizeScale;\n"
        "        \"n28__Enabled\" -> Enabled;\n"
        "    }\n"
        "}\n";
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/physics.cfx\";\nimport \"stdlib/life.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0];\n}\n"},
        {dir + "renderers.cfx", "renderer rend0 : Billboard {\n    Transparent = true;\n    Diffuse = true;\n"
                                "    EnableRendering = true;\n    BillboardingMode = ScreenAligned;\n"
                                "    Diffuse.DiffuseMap = \"Textures/gate.dds\";\n}\n"},
        {dir + "code.cfx", code},
    };
}

} // namespace

TEST_CASE("corn_record: M1, a KPPE gate pauses the emission carry", "[cornsc2][record][m1]") {
    const corn_sim::Built built = corn_sim::BuildBundle(GateBundle(), "gate.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    const auto births = [&](bool gated) {
        er::CornRecordOptions o;
        o.frames = 120;
        if (gated)
            o.schedule = [](f32 t, std::vector<er::Attribute>& attributes) {
                for (er::Attribute& a : attributes)
                    if (a.first == "Game.EmissionRateMultiplier")
                        a.second[0] = (t >= 1.0f - 1e-4f && t < 2.0f - 1e-4f) ? 0.0f : 1.0f;
            };
        std::string error;
        const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
        REQUIRE(r);
        const auto layer = LayerDrawing(*r, "Textures/gate.dds");
        REQUIRE(layer);
        return r->BirthsPerFrame(*layer);
    };
    const std::vector<u32> free = births(false);
    const std::vector<u32> gated = births(true);
    // Nothing is born while the gate is shut.
    for (std::size_t f = 31; f < 60; ++f)
        CHECK(gated[f] == 0u);
    // After it, the births are the ungated run's, 30 frames late: the carry
    // waited at the gate, neither spent nor reset.
    std::string trace;
    for (std::size_t f = 60; f < 90; ++f)
        trace += std::to_string(gated[f]) + "/" + std::to_string(free[f - 30]) + " ";
    INFO("gated / ungated 30 frames earlier: " << trace);
    for (std::size_t f = 61; f < gated.size(); ++f)
        CHECK(gated[f] == free[f - 30]);
    // And the first child comes in the emitter's first frame (trap 8's carry).
    std::size_t first = 0;
    while (first < free.size() && free[first] == 0)
        ++first;
    INFO("first birth in frame " << first);
    CHECK(first <= 2);
}
