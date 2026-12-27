// G1 (M2_CORN_EMITTER_DESIGN.md §11): the `wow` CFX library's contract, each
// function built into a micro-effect with CornSyrup and stepped headless in
// our PopcornFX runtime, its particles compared against the renderer's C++.
//
// The `[.p0]` cases are the plan's P0 probes (M2_CORN_EMITTER_PLAN.md): what
// cornsyrup and the runtime do with the forms the library is written in. They
// are kept so they can be run again when cornsyrup changes.

#include <catch2/catch_test_macros.hpp>

#include "corn_sim.h"

#include "core/particle_dialect.h"
#include "export/m2_corn_emitters.h"
#include "export/m2_corn_lanes.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/base/particle_motion.h"
#include "renderer/particle/base/particle_shape.h"
#include "renderer/particle/base/rnd_seed.h"
#include "renderer/particle/output/particle_geometry.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::corn_sim;

namespace {

// ---------------------------------------------------------------------------
// A bundle around one Emitter layer and one Particles layer, the shape every
// generated effect has (§4): Root -> Emitter -> Particles.
// ---------------------------------------------------------------------------

std::string EffectCfx(const std::string& attributes) {
    return "header {\n"
           "    format = \"cfx/1\";\n"
           "    cfx_version = 100;\n"
           "    family = Warcraft3;\n"
           "    LayerGraphCompileCache = &graph;\n"
           "    AttributeFlatList = &attrs;\n"
           "}\n"
           "attributes {\n" +
           attributes +
           "}\n"
           "graph {\n"
           "    coordsys = (1, 5, 3, 1);\n"
           "    spawn &RootLayer;\n"
           "    &RootLayer emits \"Signal\" -> &Emitter;\n"
           "    &Emitter emits \"__e_Child\" -> &Particles;\n"
           "    entry;\n"
           "    entry \"Root\" fires &RootLayer.\"Signal\";\n"
           "}\n";
}

const char* kRateAttribute = "    \"Game.EmissionRateMultiplier\" : f32 {\n"
                             "        default = (1, 0, 0, 0);\n"
                             "    }\n";

std::vector<BundleFile> Bundle(const std::string& name, const std::string& attributes,
                               const std::string& code) {
    const std::string dir = name + ".cfxb/";
    return {
        {dir + "effect.cfx", EffectCfx(attributes)},
        {dir + "functions.cfx", "import \"stdlib/templates.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0];\n}\n"},
        {dir + "renderers.cfx", "renderer Head : Billboard {\n"
                                "    Transparent = true;\n"
                                "    Diffuse = true;\n"
                                "    EnableRendering = true;\n"
                                "    BillboardingMode = ScreenAligned;\n"
                                "}\n"},
        {dir + "code.cfx", "layer RootLayer extends RootLayerTemplate {\n"
                           "    using { \"_sd_eventStream\" = sd0; }\n"
                           "}\n" +
                               code},
    };
}

/// An emitter layer: `invLife`, the accumulator seed, and what it kicks with.
std::string EmitterLayer(const std::string& invLife, const std::string& accumSeed,
                         const std::string& extraInit = "", const std::string& extraNeeds = "") {
    return "layer Emitter {\n"
           "    properties {\n"
           "        Events = [];\n"
           "        NeedsEvolveOnDeath;\n"
           "        metaData;\n"
           "        attrib \"__a_Game.EmissionRateMultiplier\";\n"
           "    }\n"
           "    root;\n"
           "    event __e_Child;\n"
           "    init {\n"
           "        needs { \"EventAccum\" : i32x2; " +
           extraNeeds +
           " }\n"
           "        self.invLife = " +
           invLife +
           ";\n"
           "        EventAccum = " +
           accumSeed + ";\n" + extraInit +
           "    }\n"
           "    evolve {\n"
           "        needs { \"EventAccum\" : i32x2; }\n"
           "        let running : bool = effect.isRunning();\n"
           "        self.kill(lnot(running));\n"
           "        let prev : i32x2 = EventAccum;\n"
           "        let rate : f32 = Wc3.Attributes.EmissionRateMultiplier;\n"
           "        let gen : i32x3 = generate(prev, scene.dt * rate, 1.0, 0.0, 1.0);\n"
           "        let key : i32 = __e_Child.initPayload(0, gen);\n"
           "        __e_Child.kick(key);\n"
           "        EventAccum = gen.xy;\n"
           "    }\n"
           "}\n";
}

/// Particles that live @p life seconds and carry what @p init / @p evolve store.
std::string ParticleLayer(const std::string& life, const std::string& needs,
                          const std::string& init, const std::string& evolve,
                          const std::string& root = "root auto;") {
    return "layer Particles {\n"
           "    properties {\n"
           "        Renderers = [&Head];\n"
           "    }\n"
           "    " + root + "\n"
           "    init {\n"
           "        needs { \"Position\" : f32x3; \"Enabled\" : bool; \"Size\" : f32; " +
           needs +
           " }\n"
           "        self.invLife = " +
           life +
           ";\n"
           "        Position = #f32x3(0.0, 0.0, 0.0);\n"
           "        Enabled = true;\n"
           "        Size = 0.1;\n" +
           init +
           "    }\n"
           "    evolve {\n"
           "        needs { " +
           needs + " }\n" + evolve +
           "    }\n"
           "    bind Head {\n"
           "        \"Position\" -> Position;\n"
           "        \"Enabled\" -> Enabled;\n"
           "        \"Size\" -> SizeScale;\n"
           "    }\n"
           "}\n";
}

std::unique_ptr<Effect> BuildAndLoad(const std::vector<BundleFile>& files, const std::string& name) {
    const Built built = BuildBundle(files, name + ".cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    std::string error;
    auto effect = Effect::Load(built.pkb, error);
    INFO(error);
    REQUIRE(effect);
    return effect;
}

// A `.pkb` keeps no layer names: the layers are numbered in graph order,
// Root, Emitter, Particles.
std::optional<std::size_t> EmitterOf(const Effect& effect) {
    return effect.LayerCount() == 3 ? std::optional<std::size_t>(1) : std::nullopt;
}
/// The Particles layer, read after the effect has run: every read goes through
/// here, so it is also where a runtime complaint fails the case — an effect
/// whose bytecode the runtime cannot run reports it and never evolves.
std::optional<std::size_t> ParticlesOf(const Effect& effect) {
    std::string issues;
    for (const std::string& issue : effect.Issues())
        issues += issue + "\n";
    INFO(issues);
    CHECK(effect.Issues().empty());
    return effect.LayerCount() == 3 ? std::optional<std::size_t>(2) : std::nullopt;
}

u32 Bits(f32 v) {
    u32 b = 0;
    std::memcpy(&b, &v, sizeof(b));
    return b;
}

f32 FromBits(u32 b) {
    f32 v = 0;
    std::memcpy(&v, &b, sizeof(v));
    return v;
}

/// The floats P0.1 writes: the hard cases, then a spread of bit patterns
/// across every exponent.
std::vector<f32> HardFloats() {
    std::vector<f32> out = {0.1f,
                            1.0f / 3.0f,
                            2.0f / 3.0f,
                            1e-7f,
                            32767.0f / 32768.0f,
                            1.0f / 32767.0f,
                            0.000030518509f,
                            0.3f,
                            0.7f,
                            1e-45f,
                            FromBits(0x00000001),
                            FromBits(0x007FFFFF),
                            FromBits(0x00800000),
                            std::numeric_limits<f32>::max(),
                            -std::numeric_limits<f32>::max(),
                            std::numeric_limits<f32>::min(),
                            16777217.0f,
                            3.14159265f,
                            6.28318531f,
                            -0.0f,
                            0.0f,
                            1.0f,
                            -1.0f,
                            100.0f,
                            0.01f,
                            57.2957795f,
                            2.3841858e-7f,
                            0.99999f,
                            123456.789f,
                            -9.81f};
    u32 x = 0x2545F491u;
    while (out.size() < 200) {
        x = x * 1664525u + 1013904223u;
        const u32 bits = x & 0xFF7FFFFFu; // no infinities or NaNs
        const f32 v = FromBits(bits);
        if (std::isfinite(v))
            out.push_back(v);
    }
    return out;
}

std::string Shortest(f32 v) {
    char buffer[64];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v);
    std::string s(buffer, r.ptr);
    // CFX wants a float literal to read as a float: `1` would be an integer.
    if (s.find_first_of(".eEn") == std::string::npos)
        s += ".0";
    return s;
}

std::string NineDigits(f32 v) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(v));
    std::string s(buffer);
    if (s.find_first_of(".eEn") == std::string::npos)
        s += ".0";
    return s;
}

/// The P0.1 bundle: one immortal emitter particle whose fields hold @p values,
/// four to a field, each written by @p format.
std::vector<BundleFile> FloatBundle(const std::string& name, const std::vector<f32>& values,
                                    std::string (*format)(f32)) {
    std::string needs;
    std::string init;
    for (std::size_t k = 0; k < values.size(); k += 4) {
        const std::string field = "w_f" + std::to_string(k / 4);
        needs += "\"" + field + "\" : f32x4; ";
        init += "        " + field + " = #f32x4(";
        for (std::size_t c = 0; c < 4; ++c) {
            const f32 v = k + c < values.size() ? values[k + c] : 0.0f;
            init += (c ? ", " : "") + format(v);
        }
        init += ");\n";
    }
    return Bundle(name, kRateAttribute,
                  EmitterLayer("0.0", "#i32x2(0, 0)", init, needs) +
                      ParticleLayer("1.0", "", "", ""));
}

/// How many of @p values came back with other bits.
u32 CountMismatches(Effect& effect, const std::vector<f32>& values, std::string& report) {
    const auto emitter = EmitterOf(effect);
    REQUIRE(emitter);
    u32 bad = 0;
    for (std::size_t k = 0; k < values.size(); k += 4) {
        const auto field = effect.Field(*emitter, "w_f" + std::to_string(k / 4));
        REQUIRE(field.size() == 1);
        for (std::size_t c = 0; c < 4 && k + c < values.size(); ++c) {
            if (Bits(field[0][c]) != Bits(values[k + c])) {
                ++bad;
                char line[160];
                std::snprintf(line, sizeof(line), "  wrote %.9g (0x%08X), read %.9g (0x%08X)\n",
                              static_cast<double>(values[k + c]), Bits(values[k + c]),
                              static_cast<double>(field[0][c]), Bits(field[0][c]));
                report += line;
            }
        }
    }
    return bad;
}

} // namespace

TEST_CASE("P0.1: every float the writer spells comes back bit-exact", "[.p0][corn]") {
    const std::vector<f32> values = HardFloats();
    for (const auto& [label, format] :
         {std::pair{"shortest", &Shortest}, std::pair{"nine digits", &NineDigits}}) {
        auto effect = BuildAndLoad(FloatBundle("floats", values, format), "floats");
        effect->Run(2, 1.0f / 30.0f);
        std::string report;
        const u32 bad = CountMismatches(*effect, values, report);
        std::printf("P0.1 %s: %u of %zu floats differ\n%s", label, bad, values.size(),
                    report.c_str());
        CHECK(bad == 0u);
    }
}

TEST_CASE("P0.2: the immortal emitter idiom lives until the effect stops", "[.p0][corn]") {
    for (const std::string invLife : {"0.0", "inf"}) {
        auto effect = BuildAndLoad(Bundle("immortal", kRateAttribute,
                                          EmitterLayer(invLife, "#i32x2(0, 0)") +
                                              ParticleLayer("1.0", "", "", "")),
                                   "immortal");
        const auto emitter = EmitterOf(*effect);
        REQUIRE(emitter);
        effect->SetAttribute("Game.EmissionRateMultiplier", {10.0f, 0, 0, 0});
        std::size_t aliveAt600 = 0;
        for (u32 f = 0; f < 600; ++f)
            effect->Tick(1.0f / 30.0f);
        aliveAt600 = effect->Alive(*emitter);
        effect->SetRunning(false);
        effect->Run(3, 1.0f / 30.0f);
        const std::size_t aliveAfterStop = effect->Alive(*emitter);
        std::printf("P0.2 invLife = %s: emitter alive after 600 frames %zu, after the stop %zu\n",
                    invLife.c_str(), aliveAt600, aliveAfterStop);
        if (invLife == "0.0") {
            // Lives forever, and `kill(lnot(isRunning()))` ends it when the
            // game retires the instance.
            CHECK(aliveAt600 == 1u);
            CHECK(aliveAfterStop == 0u);
        } else {
            // `inf` is the one-frame life: the corpus' `invLife = inf` layers
            // are one-shot spawners, not immortal ones.
            CHECK(aliveAt600 == 0u);
        }
    }
}

TEST_CASE("P0.3: what generate does with a negative amount", "[.p0][corn]") {
    auto effect = BuildAndLoad(Bundle("negative", kRateAttribute,
                                      EmitterLayer("0.0", "#i32x2(0, 0)") +
                                          ParticleLayer("0.01", "", "", "")),
                               "negative");
    const auto particles = ParticlesOf(*effect);
    REQUIRE(particles);
    // The emitter is alive and evolving before the amounts start: the root
    // spawns it on the first tick.
    effect->SetAttribute("Game.EmissionRateMultiplier", {0.0f, 0, 0, 0});
    effect->Run(5, 0.1f);
    REQUIRE(effect->Alive(*EmitterOf(*effect)) == 1u);
    // dt 0.1, so the rate lane is ten times the amount.
    const std::vector<f32> amounts = {0.7f, -0.9f, 0.7f, 0.7f, -0.5f, 0.3f, 0.9f, -2.0f, 0.8f,
                                      0.8f, 0.8f, 0.6f, -0.3f, 0.9f, 0.9f, 0.4f, 1.7f, -0.2f,
                                      0.5f, 0.5f};
    std::vector<i64> seen;
    u64 before = effect->Spawned(*particles);
    for (const f32 a : amounts) {
        effect->SetAttribute("Game.EmissionRateMultiplier", {a * 10.0f, 0, 0, 0});
        effect->Tick(0.1f);
        const u64 total = effect->Spawned(*particles);
        seen.push_back(static_cast<i64>(total - before));
        before = total;
    }
    // Three readings of the accumulator: signed (a negative amount drains it),
    // clamped at zero, and a negative amount ignored. The amount in the
    // effect's own f32 arithmetic: `scene.dt * rate`.
    const auto model = [&](int kind) {
        std::vector<i64> out;
        f32 acc = 0.0f;
        for (const f32 given : amounts) {
            const f32 a = 0.1f * (given * 10.0f);
            if (kind == 2 && a < 0.0f) {
                out.push_back(0);
                continue;
            }
            acc += a;
            if (kind == 1 && acc < 0.0f)
                acc = 0.0f;
            const i64 n = acc >= 1.0f ? static_cast<i64>(std::floor(acc)) : 0;
            acc -= static_cast<f32>(n);
            out.push_back(n);
        }
        return out;
    };
    std::string line = "P0.3 spawns:";
    for (const i64 n : seen)
        line += " " + std::to_string(n);
    std::printf("%s\n", line.c_str());
    const char* names[3] = {"signed", "clamped at 0", "negative ignored"};
    for (int kind = 0; kind < 3; ++kind)
        std::printf("P0.3   %s model matches: %s\n", names[kind],
                    model(kind) == seen ? "yes" : "no");
    // The design's accumulator (§6.3) needs the signed one.
    CHECK(model(0) == seen);
}

TEST_CASE("P0.4: which transform xform_l2w reads in a child layer", "[.p0][corn]") {
    const std::string needs = "\"w_born\" : f32x3; \"w_now\" : f32x3; \"w_back\" : f32x3; ";
    const std::string init =
        "        let born : f32x3 = xform_l2w_f_masked(#f32x3(0.0, 0.0, 0.0), 17);\n"
        "        w_born = born;\n";
    const std::string evolve =
        "        let now : f32x3 = xform_l2w_f_masked(#f32x3(0.0, 0.0, 0.0), 17);\n"
        "        let back : f32x3 = xform_w2l_f_masked(#f32x3(0.0, 0.0, 0.0), 67);\n"
        "        w_now = now;\n"
        "        w_back = back;\n";
    auto effect = BuildAndLoad(Bundle("xform", kRateAttribute,
                                      EmitterLayer("0.0", "#i32x2(0, 0)") +
                                          ParticleLayer("0.2", needs, init, evolve)),
                               "xform");
    const auto particles = ParticlesOf(*effect);
    REQUIRE(particles);
    effect->SetAttribute("Game.EmissionRateMultiplier", {30.0f, 0, 0, 0});
    // The emitter walks +x one unit a frame.
    for (u32 f = 0; f < 12; ++f) {
        effect->SetEmitterPosition(static_cast<f32>(f), 0.0f, 0.0f);
        effect->Tick(1.0f / 30.0f);
    }
    const auto born = effect->Field(*particles, "w_born");
    const auto now = effect->Field(*particles, "w_now");
    const auto back = effect->Field(*particles, "w_back");
    REQUIRE_FALSE(born.empty());
    REQUIRE(born.size() == now.size());
    u32 nowIsCurrent = 0;
    u32 nowIsBirth = 0;
    for (std::size_t k = 0; k < born.size(); ++k) {
        std::printf("P0.4 particle %zu: born %.3f, l2w now %.3f, w2l(0) %.3f (emitter at 11)\n", k,
                    static_cast<double>(born[k][0]), static_cast<double>(now[k][0]),
                    static_cast<double>(back[k][0]));
        nowIsCurrent += std::fabs(now[k][0] - 11.0f) < 1e-4f ? 1 : 0;
        nowIsBirth += std::fabs(now[k][0] - born[k][0]) < 1e-4f ? 1 : 0;
    }
    std::printf("P0.4 l2w in evolve reads the current transform for %u of %zu, the birth one for "
                "%u\n",
                nowIsCurrent, born.size(), nowIsBirth);
    CHECK(true);
}

TEST_CASE("P0.1b: which vector forms the runtime can decode", "[.p0][corn]") {
    const std::pair<const char*, const char*> forms[] = {
        {"literal zero vector times a broadcast",
         "        let w_z : f32x3 = #f32x3(0.0, 0.0, 0.0) * w_dt.xxx;\n"},
        {"literal vector times a broadcast", "        let w_z : f32x3 = #f32x3(1.0, 2.0, 3.0) * w_dt.xxx;\n"},
        {"literal zero vector added", "        let w_z : f32x3 = w_p + #f32x3(0.0, 0.0, 0.0);\n"},
        {"zero vector through a typed let",
         "        let w_zz : f32x3 = #f32x3(0.0, 0.0, 0.0);\n        let w_z : f32x3 = w_p + w_zz * w_dt.xxx;\n"},
        {"a vector built of a lane", "        let w_s : f32 = Wc3.Attributes.EmissionRateMultiplier;\n"
                                     "        let w_z : f32x3 = #f32x3(0.0, 0.0, w_s) * w_dt.xxx;\n"},
    };
    for (const auto& [label, body] : forms) {
        const std::string needs = "\"w_p\" : f32x3; \"w_out\" : f32x3; ";
        const std::string evolve = std::string("        let w_p : f32x3 = w_out;\n"
                                               "        let w_dt : f32 = scene.dt;\n") +
                                   body + "        w_out = w_z;\n";
        auto effect = BuildAndLoad(Bundle("vectors", kRateAttribute,
                                          EmitterLayer("0.0", "#i32x2(0, 0)") +
                                              ParticleLayer("1.0", needs, "        w_out = #f32x3(1.0, 1.0, 1.0);\n",
                                                            evolve)),
                                   "vectors");
        effect->SetAttribute("Game.EmissionRateMultiplier", {30.0f, 0, 0, 0});
        effect->Run(5, 1.0f / 30.0f);
        std::printf("P0.1b %-40s: %s\n", label,
                    effect->Issues().empty() ? "runs" : effect->Issues()[0].c_str());
    }
    CHECK(true);
}

TEST_CASE("P0.12: which view queries cornsyrup compiles, and what they read", "[.p0][corn]") {
    // The screen axes a tail and a head offset need: the guide documents only
    // `view.distance` and `view.resolution`, the corpus reads `view.position`,
    // and our runtime also dispatches `view.direction` and `view.axis*`.
    const char* forms[] = {
        "view.position(0)",    "view.direction(0)", "view.axisUp(0)",      "view.axisRight(0)",
        "view.axisForward(0)", "view.axisLeft(0)",  "view.axisBackward(0)", "view.axisDown(0)",
        "view.axisUp()",       "view.direction()",
    };
    for (const char* form : forms) {
        const std::string needs = "\"w_out\" : f32x3; ";
        const std::string evolve = std::string("        let w_v : f32x3 = ") + form + ";\n        w_out = w_v;\n";
        const auto files = Bundle("view", kRateAttribute,
                                  EmitterLayer("0.0", "#i32x2(0, 0)") +
                                      ParticleLayer("1.0", needs, "        w_out = #f32x3(9.0, 9.0, 9.0);\n",
                                                    evolve));
        const Built built = BuildBundle(files, "view.cfxb");
        if (!built.ok) {
            const std::size_t at = built.log.find("rror");
            std::printf("P0.12 %-22s: cornsyrup refuses: %s\n", form,
                        built.log.substr(at == std::string::npos ? 0 : at - 1, 160).c_str());
            continue;
        }
        std::string error;
        auto effect = Effect::Load(built.pkb, error);
        if (!effect) {
            std::printf("P0.12 %-22s: builds, does not load: %s\n", form, error.c_str());
            continue;
        }
        // An eye at (3, -20, 4) looking at the origin is not our default view,
        // so print what the fixed view reads.
        effect->SetEye(3.0f, -20.0f, 4.0f);
        effect->SetAttribute("Game.EmissionRateMultiplier", {30.0f, 0, 0, 0});
        effect->Run(3, 1.0f / 30.0f);
        const auto out = effect->Field(2, "w_out");
        if (out.empty())
            std::printf("P0.12 %-22s: builds, no particle\n", form);
        else
            std::printf("P0.12 %-22s: builds, reads (%.3f, %.3f, %.3f)%s\n", form,
                        static_cast<double>(out[0][0]), static_cast<double>(out[0][1]),
                        static_cast<double>(out[0][2]),
                        effect->Issues().empty() ? "" : (" | " + effect->Issues()[0]).c_str());
    }
    CHECK(true);
}

TEST_CASE("P0.14: a vector built of scaled lanes", "[.p0][corn]") {
    // A model particle's scale, (2s, s, 1.5s), read back (0 on its third lane
    // in our runtime, 2026-10-02): which spellings of it survive.
    const std::pair<const char*, const char*> forms[] = {
        {"literals before", "        let w_z : f32x3 = #f32x3(2.0 * w_s, w_s, 1.5 * w_s);\n"},
        {"literals after", "        let w_z : f32x3 = #f32x3(w_s * 2.0, w_s, w_s * 1.5);\n"},
        {"one scaled lane last", "        let w_z : f32x3 = #f32x3(w_s, w_s, 1.5 * w_s);\n"},
        {"one scaled lane first", "        let w_z : f32x3 = #f32x3(1.5 * w_s, w_s, w_s);\n"},
        {"lanes through lets", "        let w_a : f32 = 2.0 * w_s;\n        let w_c : f32 = 1.5 * w_s;\n"
                               "        let w_z : f32x3 = #f32x3(w_a, w_s, w_c);\n"},
        {"a literal vector times a broadcast", "        let w_z : f32x3 = #f32x3(2.0, 1.0, 1.5) * w_s.xxx;\n"},
    };
    for (const auto& [label, body] : forms) {
        const std::string needs = "\"w_out\" : f32x3; ";
        const std::string evolve =
            std::string("        let w_s : f32 = Wc3.Attributes.EmissionRateMultiplier;\n") + body +
            "        w_out = w_z;\n";
        auto effect = BuildAndLoad(Bundle("lanes", kRateAttribute,
                                          EmitterLayer("0.0", "#i32x2(0, 0)") +
                                              ParticleLayer("1.0", needs, "        w_out = #f32x3(9.0, 9.0, 9.0);\n",
                                                            evolve)),
                                   "lanes");
        effect->SetAttribute("Game.EmissionRateMultiplier", {30.0f, 0, 0, 0});
        effect->Run(3, 1.0f / 30.0f);
        const auto out = effect->Field(2, "w_out");
        std::printf("P0.14 %-36s: %s\n", label,
                    out.empty() ? "no particle"
                                : (std::to_string(out[0][0]) + ", " + std::to_string(out[0][1]) + ", " +
                                   std::to_string(out[0][2]))
                                      .c_str());
    }
    CHECK(true);
}

TEST_CASE("P0.13: what a child layer's init and evolve read of an attribute", "[.p0][corn]") {
    const std::string needs = "\"w_born\" : f32; \"w_now\" : f32; ";
    const std::string init = "        let w_a : f32 = Wc3.Attributes.EmissionRateMultiplier;\n"
                             "        w_born = w_a;\n";
    const std::string evolve = "        let w_b : f32 = Wc3.Attributes.EmissionRateMultiplier;\n"
                               "        w_now = w_b;\n";
    std::string particles = ParticleLayer("5.0", needs, init, evolve);
    particles.insert(particles.find("Renderers = [&Head];") + 20, "\n        attrib \"__a_Game.EmissionRateMultiplier\";");
    auto effect = BuildAndLoad(Bundle("attrib", kRateAttribute, EmitterLayer("0.0", "#i32x2(0, 0)") + particles),
                               "attrib");
    effect->SetAttribute("Game.EmissionRateMultiplier", {30.0f, 0, 0, 0});
    effect->Run(10, 1.0f / 30.0f);
    const auto born = effect->Field(2, "w_born");
    const auto now = effect->Field(2, "w_now");
    REQUIRE_FALSE(born.empty());
    std::printf("P0.13 with the attribute at 30: init read %g, evolve read %g (%zu particles)\n",
                static_cast<double>(born[0][0]), static_cast<double>(now[0][0]), born.size());
    CHECK(true);
}

TEST_CASE("P0.11: what a child reads of its parent's lerped payload", "[.p0][corn]") {
    // The generated Emitter's payload: its origin lerped over the frame, a
    // constant beside it. The child reads both, and its own l2w(0).
    const std::string emitter =
        "layer Emitter {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        metaData;\n"
        "        attrib \"__a_Game.EmissionRateMultiplier\";\n"
        "    }\n"
        "    root;\n"
        "    event __e_Child {\n"
        "        w_origin : f32x3 = 0;\n"
        "        w_basecell : f32 = 0;\n"
        "    }\n"
        "    init {\n"
        "        needs { \"w_acc\" : i32x2; \"w_prev\" : f32x3; }\n"
        "        self.invLife = 0.0;\n"
        "        w_acc = #i32x2(0, 0);\n"
        "        let w_o : f32x3 = xform_l2w_f_masked(#f32x3(0.0, 0.0, 0.0), 17);\n"
        "        w_prev = w_o;\n"
        "    }\n"
        "    evolve {\n"
        "        needs { \"w_acc\" : i32x2; \"w_prev\" : f32x3; }\n"
        "        let w_last : f32x3 = w_prev;\n"
        "        let w_now : f32x3 = xform_l2w_f_masked(#f32x3(0.0, 0.0, 0.0), 17);\n"
        "        let w_accum : i32x2 = w_acc;\n"
        "        let w_rate : f32 = Wc3.Attributes.EmissionRateMultiplier;\n"
        "        let w_gen : i32x3 = generate(w_accum, w_rate * scene.dt, 1.0, 0.0, 1.0);\n"
        "        let w_key : i32 = __e_Child.initPayload(0, w_gen);\n"
        "        let w_e0 : i32 = buildPayloadElement(w_gen, w_last, w_now, 1);\n"
        "        let w_k0 : i32 = __e_Child.appendPayload(w_key, 0, w_e0);\n"
        "        let w_seven : f32 = 7.0;\n"
        "        let w_e1 : i32 = buildPayloadElement(w_gen, w_seven, w_seven, 0);\n"
        "        let w_k1 : i32 = __e_Child.appendPayload(w_k0, 1, w_e1);\n"
        "        __e_Child.kick(w_k1);\n"
        "        w_acc = w_gen.xy;\n"
        "        w_prev = w_now;\n"
        "    }\n"
        "}\n";
    const std::string needs = "\"w_payload\" : f32x3; \"w_const\" : f32; \"w_l2w\" : f32x3; ";
    const std::string init = "        let w_p : f32x3 = extractPayloadElementF3(0);\n"
                             "        let w_c : f32 = extractPayloadElementF1(1);\n"
                             "        let w_x : f32x3 = xform_l2w_f_masked(#f32x3(0.0, 0.0, 0.0), 17);\n"
                             "        w_payload = w_p;\n"
                             "        w_const = w_c;\n"
                             "        w_l2w = w_x;\n";
    // `root auto` derives only canonical payload names; ours must be listed.
    for (const std::string root :
         {std::string("root auto;"),
          std::string("root {\n        w_origin : f32x3 = 1;\n        w_basecell : f32 = 1;\n    }")}) {
        auto effect = BuildAndLoad(
            Bundle("payload", kRateAttribute, emitter + ParticleLayer("5.0", needs, init, "", root)), "payload");
        effect->SetAttribute("Game.EmissionRateMultiplier", {60.0f, 0, 0, 0});
        for (u32 f = 0; f < 8; ++f) {
            effect->SetEmitterPosition(10.0f + static_cast<f32>(f), 0.0f, 0.0f);
            effect->Tick(1.0f / 30.0f);
        }
        const auto payload = effect->Field(2, "w_payload");
        const auto constant = effect->Field(2, "w_const");
        const auto l2w = effect->Field(2, "w_l2w");
        std::printf("P0.11 with %s\n", root.substr(0, 9).c_str());
        for (std::size_t k = 0; k < payload.size() && k < 8; ++k)
            std::printf("P0.11 child %zu: payload x %.3f, constant %.3f, l2w x %.3f\n", k,
                        static_cast<double>(payload[k][0]), static_cast<double>(constant[k][0]),
                        static_cast<double>(l2w[k][0]));
        for (const std::string& issue : effect->Issues())
            std::printf("P0.11 issue: %s\n", issue.c_str());
    }
    CHECK(true);
}

// ===========================================================================
// G1: the writer's own bundles, built and stepped, against the renderer's C++
// ===========================================================================

namespace {

namespace wem = ::whiteout::models::wem;
namespace rp = ::whiteout::flakes::renderer::particle;
using PF = ::whiteout::m2::ParticleFlag;

/// A still emitter the tests vary: sizes in staged units (x100).
wem::M2ParticleEmitterPayload G1Emitter() {
    wem::M2ParticleEmitterPayload m;
    m.emitterType = 1;
    m.texture = 0;
    m.blend = 4;
    m.speed = 0.0f;
    m.gravity = {0.0f, 0.0f, 0.0f};
    m.lifespan = 10.0f;
    m.emissionRate = 3000.0f;
    m.colorTimes = {0.0f};
    m.colors = {{1.0f, 1.0f, 1.0f}};
    m.alphaTimes = {0.0f};
    m.alphas = {1.0f};
    m.scaleTimes = {0.0f};
    m.scales = {{10.0f, 10.0f}};
    m.twinkleScale = {1.0f, 1.0f};
    return m;
}

/// A document of one model holding @p e as its node 0.
wem::Document EmitterDoc(const wem::M2ParticleEmitterPayload& e) {
    wem::Document doc;
    doc.declare(wem::ProfileId::Wc3Reforged);
    doc.textures.resize(1);
    wem::Model& model = doc.models.emplace_back();
    wem::Node node;
    node.name = "g1";
    node.kind = wem::NodeKind::M2ParticleEmitter;
    node.resetPayloadForKind();
    node.payload = e;
    model.nodes.add(std::move(node));
    return doc;
}

/// Keys node 0's emission rate over a one-second clip, so the effect reads
/// it from a lane; returns the `Game.*` attribute that carries it.
std::string AnimateRate(wem::Document& doc, f32 from, f32 to) {
    wem::Clip& clip = doc.clips.emplace_back();
    clip.name = "Stand";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.containers.emplace_back();
    wem::AnimChannel channel;
    channel.id = doc.models[0].animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = 0;
    channel.target.channel = wem::Channel::EmitterProperty;
    channel.target.sub = wem::EmitterPropertySub(static_cast<u32>(M2CornTrack::EmissionRate));
    channel.valueType = wem::geom::AttrType::F32;
    wem::SubTrack sub;
    sub.channel = doc.models[0].animChannels.add(channel);
    sub.interp = wem::Interpolation::Linear;
    sub.times = {0.0f, 1.0f};
    const f32 values[2] = {from, to};
    const auto* bytes = reinterpret_cast<const u8*>(values);
    sub.values.assign(bytes, bytes + sizeof(values));
    clip.containers[0].subTracks.push_back(std::move(sub));
    const M2CornLanePlan lanes = PlanM2CornLanes(doc, 0, 0);
    const M2CornTrackRead& rate = lanes.tracks[static_cast<std::size_t>(M2CornTrack::EmissionRate)];
    REQUIRE(rate.animated);
    REQUIRE_FALSE(rate.clocked);
    return CornLaneAttribute(rate.lanes[0]);
}

std::unique_ptr<Effect> BuildDoc(const wem::Document& doc) {
    const M2CornPlan plan = PlanM2CornEmitters(doc, M2CornOptions{});
    const std::string firstNote =
        plan.diagnostics.all().empty() ? std::string() : plan.diagnostics.all()[0].message;
    INFO(firstNote);
    REQUIRE(plan.bundles.size() == 1);
    std::vector<BundleFile> files;
    const CfxBundle& bundle = plan.bundles[0];
    for (const auto& [file, text] : bundle.files)
        files.emplace_back(bundle.name + ".cfxb/" + file, text);
    for (const CfxLibraryFile& lib : WowCfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    auto effect = BuildAndLoad(files, bundle.name);
    effect->SetAttribute("Game.Scale", {1.0f, 0, 0, 0});
    return effect;
}

std::unique_ptr<Effect> BuildEmitter(const wem::M2ParticleEmitterPayload& e) {
    return BuildDoc(EmitterDoc(e));
}

struct Moments {
    f64 mean[3] = {0, 0, 0};
    f64 var[3] = {0, 0, 0};
};

Moments Of(const std::vector<std::array<f32, 3>>& v) {
    Moments m;
    for (const auto& x : v)
        for (int c = 0; c < 3; ++c)
            m.mean[c] += x[c];
    for (int c = 0; c < 3; ++c)
        m.mean[c] /= static_cast<f64>(v.size());
    for (const auto& x : v)
        for (int c = 0; c < 3; ++c)
            m.var[c] += (x[c] - m.mean[c]) * (x[c] - m.mean[c]);
    for (int c = 0; c < 3; ++c)
        m.var[c] /= static_cast<f64>(v.size());
    return m;
}

std::vector<std::array<f32, 3>> Xyz(const std::vector<Lanes>& lanes, f32 dx = 0, f32 dy = 0, f32 dz = 0) {
    std::vector<std::array<f32, 3>> out;
    for (const Lanes& l : lanes)
        out.push_back({l[0] - dx, l[1] - dy, l[2] - dz});
    return out;
}

/// The renderer's spawn draws, @p n of them.
std::pair<Moments, Moments> Reference(const rp::IParticleShape& shape, const rp::SpawnParams& p, int n) {
    rp::RndSeed rnd;
    rnd.SetSeed(1234u);
    std::vector<std::array<f32, 3>> pos;
    std::vector<std::array<f32, 3>> vel;
    for (int k = 0; k < n; ++k) {
        rp::SpawnSample s;
        shape.Sample(s, p, rnd);
        pos.push_back({s.localPos.x, s.localPos.y, s.localPos.z});
        vel.push_back({s.localVel.x, s.localVel.y, s.localVel.z});
    }
    return {Of(pos), Of(vel)};
}

void CheckMoments(const Moments& got, const Moments& want, f64 meanTol, f64 varRel, const char* what) {
    for (int c = 0; c < 3; ++c) {
        INFO(what << " component " << c << ": mean " << got.mean[c] << " vs " << want.mean[c]
                  << ", var " << got.var[c] << " vs " << want.var[c]);
        CHECK(std::fabs(got.mean[c] - want.mean[c]) <= meanTol);
        CHECK(std::fabs(got.var[c] - want.var[c]) <= varRel * std::max(want.var[c], 1e-6) + 1e-6);
    }
}

} // namespace

TEST_CASE("G1: a plane emitter spawns over its rectangle and cone as the renderer does", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.width = 60.0f;  // 0.6 yards
    e.length = 40.0f; // 0.4
    e.speed = 200.0f; // 2 a second
    e.speedVariation = 0.2f;
    e.verticalRange = 0.35f;
    e.horizontalRange = 3.1416f;
    rp::SpawnParams params;
    params.width = 0.6f;
    params.height = 0.4f;
    params.latitude = 0.35f;
    params.horizontalRange = 3.1416f;
    params.speed.base = 2.0f;
    params.speed.variance = 0.2f;
    const auto [refPos, refVel] = Reference(rp::WowPlaneShape{}, params, 40000);

    // Velocities: a step with no forces leaves them as they were born.
    {
        auto effect = BuildEmitter(e);
        effect->Run(6, 1.0f / 30.0f);
        const auto v = effect->Field(*ParticlesOf(*effect), "w_vel");
        REQUIRE(v.size() > 300u);
        CheckMoments(Of(Xyz(v)), refVel, 0.03, 0.08, "velocity");
    }
    // Positions: at speed 0 they stay where they were born, about the emitter.
    {
        e.speed = 0.0f;
        auto effect = BuildEmitter(e);
        effect->SetEmitterPosition(5.0f, 7.0f, 0.0f);
        effect->Run(6, 1.0f / 30.0f);
        const auto p = effect->Field(*ParticlesOf(*effect), "w_pos");
        REQUIRE(p.size() > 300u);
        CheckMoments(Of(Xyz(p, 5.0f, 7.0f, 0.0f)), refPos, 0.02, 0.1, "position");
    }
}

TEST_CASE("G1: a sphere emitter spawns on its shell as the renderer does", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.emitterType = 2;
    e.width = 10.0f;  // min radius 0.1
    e.length = 50.0f; // max 0.5
    e.speed = 0.0f;
    e.verticalRange = 1.2f;
    e.horizontalRange = 3.1416f;
    auto effect = BuildEmitter(e);
    // The emitter itself is a newborn and lives only its share of its first
    // frame (CORN_SC2_BUGS_HANDOFF.md B2), so 14 frames hold what 12 did.
    effect->Run(14, 1.0f / 30.0f);
    const auto p = effect->Field(*ParticlesOf(*effect), "w_pos");
    REQUIRE(p.size() > 1000u);
    rp::SpawnParams params;
    params.width = 0.1f;
    params.height = 0.5f;
    params.latitude = 1.2f;
    params.horizontalRange = 3.1416f;
    const auto [refPos, refVel] = Reference(rp::WowSphereShape{}, params, 40000);
    (void)refVel;
    CheckMoments(Of(Xyz(p)), refPos, 0.05, 0.25, "position");
}

TEST_CASE("G1: a spline emitter spawns along its polyline as the renderer does", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.emitterType = 3;
    e.splinePoints = {{0.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f}, {100.0f, 100.0f, 50.0f}, {0.0f, 150.0f, 50.0f}};
    // Its parameter range, staged as the area floats are (x100): 0.2 to 0.9.
    e.width = 20.0f;
    e.length = 90.0f;
    e.verticalRange = 0.3f;
    e.horizontalRange = 3.1416f;
    rp::SpawnParams params;
    params.width = 0.2f;
    params.height = 0.9f;
    params.latitude = 0.3f;
    params.horizontalRange = 3.1416f;
    params.speed.base = 2.0f;
    const rp::WowSplineShape shape({{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.5f}, {0.0f, 1.5f, 0.5f}});
    const auto [refPos, refVel] = Reference(shape, params, 40000);
    {
        e.speed = 200.0f;
        auto effect = BuildEmitter(e);
        // Enough draws that the mean's standard error sits well inside the
        // tolerance (about 0.025 here); six frames gave about 0.06.
        effect->Run(30, 1.0f / 30.0f);
        const auto v = effect->Field(*ParticlesOf(*effect), "w_vel");
        REQUIRE(v.size() > 2000u);
        CheckMoments(Of(Xyz(v)), refVel, 0.05, 0.1, "velocity");
    }
    {
        e.speed = 0.0f;
        auto effect = BuildEmitter(e);
        effect->Run(6, 1.0f / 30.0f);
        const auto p = effect->Field(*ParticlesOf(*effect), "w_pos");
        REQUIRE(p.size() > 300u);
        CheckMoments(Of(Xyz(p)), refPos, 0.03, 0.1, "position");
    }
}

TEST_CASE("G1: a particle steps as the renderer's MoveParticleWow does", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.speed = 300.0f;                    // 3 up
    e.gravity = {0.0f, 0.0f, -150.0f};   // 1.5 down
    e.wind = {20.0f, 0.0f, 0.0f};        // 0.2 along x
    e.drag = 0.5f;
    e.emissionRate = 30.0f;
    auto effect = BuildEmitter(e);
    constexpr f32 kDt = 1.0f / 30.0f;
    effect->Run(40, kDt);
    const auto p = effect->Field(*ParticlesOf(*effect), "w_pos");
    const auto v = effect->Field(*ParticlesOf(*effect), "w_vel");
    REQUIRE(p.size() > 10u);
    // The renderer's step from the same birth state, k times.
    rp::MotionParams m;
    m.gravity = {0.0f, 0.0f, -1.5f};
    m.wind = {0.2f, 0.0f, 0.0f};
    m.drag = 0.5f;
    const rp::ParticleForces forces = rp::CalculateForcesWow(m, kDt);
    std::vector<rp::Particle2> track;
    rp::Particle2 q;
    q.position = {0, 0, 0};
    q.velocity = {0, 0, 3.0f};
    for (int k = 0; k <= 60; ++k) {
        track.push_back(q);
        rp::MoveParticleWow(q, forces, kDt, false, {0, 0, 0});
    }
    u32 matched = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        for (const rp::Particle2& r : track) {
            const f32 dp = std::fabs(r.position.z - p[i][2]) + std::fabs(r.position.x - p[i][0]);
            const f32 dv = std::fabs(r.velocity.z - v[i][2]) + std::fabs(r.velocity.x - v[i][0]);
            if (dp <= 1e-5f * (1.0f + std::fabs(r.position.z)) && dv <= 1e-5f * (1.0f + std::fabs(r.velocity.z))) {
                ++matched;
                break;
            }
        }
    }
    INFO(matched << " of " << p.size() << " particles on the renderer's path");
    CHECK(matched == p.size());
}

TEST_CASE("G1: the life clock is age over life", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.lifespan = 0.8f;
    e.lifespanVariation = 0.3f;
    e.emissionRate = 60.0f;
    auto effect = BuildEmitter(e);
    effect->Run(30, 1.0f / 30.0f);
    const auto age = effect->Field(*ParticlesOf(*effect), "w_age");
    const auto varq = effect->Field(*ParticlesOf(*effect), "w_varq");
    const auto ratio = effect->LifeRatios(*ParticlesOf(*effect));
    REQUIRE(age.size() == ratio.size());
    REQUIRE(age.size() > 10u);
    for (std::size_t k = 0; k < age.size(); ++k) {
        const f32 life = std::max(varq[k][0] * 0.3f + 0.8f, 0.001f);
        INFO("particle " << k);
        // The VM's division is not bit-for-bit C++'s: a few ulp.
        CHECK(std::fabs(ratio[k] - age[k][0] / life) <= 2e-6f * std::max(ratio[k], 1e-3f));
        CHECK(ratio[k] < 1.0f);
    }
}

TEST_CASE("G1: cells are the reader's, exactly, on both paths", "[corn][g1]") {
    for (const bool simple : {true, false}) {
        wem::M2ParticleEmitterPayload e = G1Emitter();
        e.rows = 4;
        e.columns = 4;
        e.lifespan = 1.0f;
        e.headCellTimes = {0.0f, 0.5f, 0.5f, 1.0f};
        e.headCells = {0, 7, 8, 16};
        e.lifespanVariation = simple ? 0.0f : 0.25f;
        e.emissionRate = 200.0f;
        auto effect = BuildEmitter(e);
        const ::whiteout::models::cross::M2CellReader reader = ::whiteout::models::cross::M2CellReader::Head(e);
        REQUIRE(reader.simple() == simple);
        u32 checked = 0;
        for (int f = 0; f < 40; ++f) {
            effect->Run(1, 1.0f / 30.0f);
            const auto age = effect->Field(*ParticlesOf(*effect), "w_age");
            const auto varq = effect->Field(*ParticlesOf(*effect), "w_varq");
            const auto cell = effect->Field(*ParticlesOf(*effect), "w_cell");
            // No variation, no draw: the field is not written.
            REQUIRE(varq.size() == (simple ? 0u : age.size()));
            for (std::size_t k = 0; k < age.size(); ++k) {
                const f32 life = simple ? 1.0f : std::max(varq[k][0] * e.lifespanVariation + 1.0f, 0.001f);
                const f32 t = std::clamp(age[k][0] / life, 0.0f, 1.0f);
                const f32 q = simple ? std::floor(t * 65536.0f) * 0.0000152587890625f : t;
                const i32 want = reader.at(q) & 15;
                INFO("simple " << simple << " t " << t);
                REQUIRE(static_cast<i32>(cell[k][0]) == want);
                ++checked;
            }
        }
        CHECK(checked > 1000u);
    }
}

TEST_CASE("G1: a spinning particle turns at its rate from its base", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.spin = 2.0f;
    e.baseSpin = 1.0f;
    e.emissionRate = 60.0f;
    auto effect = BuildEmitter(e);
    effect->Run(20, 1.0f / 30.0f);
    const auto age = effect->Field(*ParticlesOf(*effect), "w_age");
    const auto rot = effect->Field(*ParticlesOf(*effect), "Rotation");
    REQUIRE(age.size() == rot.size());
    REQUIRE_FALSE(age.empty());
    for (std::size_t k = 0; k < age.size(); ++k)
        CHECK(rot[k][0] == age[k][0] * 2.0f + 1.0f);
}

TEST_CASE("G1: an emitter settles at its rate times its life", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.emissionRate = 40.0f;
    e.lifespan = 1.5f;
    auto effect = BuildEmitter(e);
    effect->Run(120, 1.0f / 30.0f);
    const std::size_t alive = effect->Alive(*ParticlesOf(*effect));
    INFO("alive " << alive);
    CHECK(alive >= 55u);
    CHECK(alive <= 65u);
}

TEST_CASE("G1: a rate keyed to zero with a variation walks, it does not stream", "[corn][g1]") {
    // The client never clamps the draw: `max(key, 0) + frand * variation`
    // drains the accumulator as often as it fills it, and spawns only when the
    // walk reaches 1. Clamped at 0, the same emitter would stream at a
    // quarter of the variation — 12.5 a second here, 250 over the run.
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.emissionRate = 0.0f;
    e.emissionRateVariation = 50.0f;
    e.lifespan = 0.1f;
    auto effect = BuildEmitter(e);
    effect->Run(600, 1.0f / 30.0f);
    const u64 spawned = effect->Spawned(*ParticlesOf(*effect));
    INFO("spawned " << spawned);
    CHECK(spawned < 120u);
}

TEST_CASE("G1: a model-space particle is drawn through the emitter's current transform", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::WorldSpace);
    e.width = 100.0f;
    e.length = 100.0f;
    e.emissionRate = 60.0f;
    // Moving, so a position read before this frame's step differs from after.
    e.speed = 100.0f;
    e.verticalRange = 0.5f;
    e.horizontalRange = 3.0f;
    auto effect = BuildEmitter(e);
    // Turned a quarter about Z and moved, after the particles were born.
    effect->Run(10, 1.0f / 30.0f);
    effect->SetEmitter({{{0.0f, -1.0f, 0.0f, 3.0f}, {1.0f, 0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 1.0f, 5.0f}}});
    effect->Run(1, 1.0f / 30.0f);
    const auto local = effect->Field(*ParticlesOf(*effect), "w_pos");
    const auto drawn = effect->Field(*ParticlesOf(*effect), "Position");
    REQUIRE(local.size() == drawn.size());
    REQUIRE_FALSE(local.empty());
    for (std::size_t k = 0; k < local.size(); ++k) {
        const f32 x = -local[k][1] + 3.0f;
        const f32 y = local[k][0] + 4.0f;
        const f32 z = local[k][2] + 5.0f;
        CHECK(std::fabs(drawn[k][0] - x) < 1e-5f);
        CHECK(std::fabs(drawn[k][1] - y) < 1e-5f);
        CHECK(std::fabs(drawn[k][2] - z) < 1e-5f);
    }
}

// ---------------------------------------------------------------------------
// P2: the emitter's options
// ---------------------------------------------------------------------------

TEST_CASE("G1: the rate fades with the view's distance unless the emitter ignores it", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.emissionRate = 40.0f;
    e.lifespan = 1.5f;
    const auto settle = [](const wem::M2ParticleEmitterPayload& m, f32 eye) {
        auto effect = BuildEmitter(m);
        effect->SetEye(0.0f, 0.0f, eye);
        effect->Run(120, 1.0f / 30.0f);
        return effect->Alive(*ParticlesOf(*effect));
    };
    // `(50 - d) * 0.02 + 1` in [0.25, 1]: whole at 10 yards, 0.6 at 70, a
    // quarter from 87.5 on — of 60 alive at full rate.
    const std::size_t near = settle(e, 10.0f);
    const std::size_t mid = settle(e, 70.0f);
    const std::size_t far = settle(e, 200.0f);
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    const std::size_t ignored = settle(e, 200.0f);
    INFO("alive " << near << " / " << mid << " / " << far << ", ignoring " << ignored);
    CHECK(near >= 55u);
    CHECK(near <= 65u);
    CHECK(mid >= 32u);
    CHECK(mid <= 40u);
    CHECK(far >= 12u);
    CHECK(far <= 18u);
    CHECK(ignored >= 55u);
    CHECK(ignored <= 65u);
}

TEST_CASE("G1: zSource aims each particle from its point on the axis", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.width = 60.0f;
    e.length = 40.0f;
    e.speed = 200.0f;
    e.verticalRange = 0.35f;
    e.horizontalRange = 3.1416f;
    e.zSource = 50.0f; // half a yard up
    e.emissionRate = 60.0f;
    auto effect = BuildEmitter(e);
    effect->Run(10, 1.0f / 30.0f);
    const auto p = effect->Field(*ParticlesOf(*effect), "w_pos");
    const auto v = effect->Field(*ParticlesOf(*effect), "w_vel");
    REQUIRE(p.size() == v.size());
    REQUIRE(p.size() > 5u);
    // Born on the plane and flown along the aim, a particle stays on the line
    // from the source through its birth point (`AimFromZSource`).
    for (std::size_t k = 0; k < p.size(); ++k) {
        const f32 q[3] = {p[k][0], p[k][1], p[k][2] - 0.5f};
        const f32 cx = q[1] * v[k][2] - q[2] * v[k][1];
        const f32 cy = q[2] * v[k][0] - q[0] * v[k][2];
        const f32 cz = q[0] * v[k][1] - q[1] * v[k][0];
        const f32 qn = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        const f32 vn = std::sqrt(v[k][0] * v[k][0] + v[k][1] * v[k][1] + v[k][2] * v[k][2]);
        INFO("particle " << k);
        CHECK(std::sqrt(cx * cx + cy * cy + cz * cz) <= 1e-5f * qn * vn + 1e-7f);
        CHECK(q[0] * v[k][0] + q[1] * v[k][1] + q[2] * v[k][2] > 0.0f);
        CHECK(std::fabs(vn - 2.0f) <= 1e-5f);
        CHECK(v[k][2] < 0.0f);
    }
}

TEST_CASE("G1: an imploding sphere kills a particle once it passes the centre", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.emitterType = 2;
    e.width = 50.0f; // a shell of half a yard
    e.length = 50.0f;
    e.speed = -100.0f; // inward at a yard a second: the centre after half a second
    e.verticalRange = 1.2f;
    e.horizontalRange = 3.1416f;
    e.emissionRate = 60.0f;
    const auto run = [](const wem::M2ParticleEmitterPayload& m) {
        auto effect = BuildEmitter(m);
        effect->SetEmitterPosition(5.0f, 7.0f, 0.0f);
        effect->Run(60, 1.0f / 30.0f);
        return effect;
    };
    e.flags = static_cast<u32>(PF::ImplosionFilter);
    {
        auto effect = run(e);
        const auto p = effect->Field(*ParticlesOf(*effect), "w_pos");
        const auto v = effect->Field(*ParticlesOf(*effect), "w_vel");
        INFO("alive " << p.size());
        CHECK(p.size() >= 25u);
        CHECK(p.size() <= 35u);
        // Everything left is still on its way in, about the emitter's pivot.
        for (std::size_t k = 0; k < p.size(); ++k) {
            const f32 in = (p[k][0] - 5.0f) * v[k][0] + (p[k][1] - 7.0f) * v[k][1] + p[k][2] * v[k][2];
            CHECK(in < 0.0f);
        }
    }
    // Only a sphere implodes: the flag on a plane, and a sphere without it,
    // keep every particle.
    e.emitterType = 1;
    auto plane = run(e);
    CHECK(plane->Alive(*ParticlesOf(*plane)) >= 110u);
    e.emitterType = 2;
    e.flags = 0;
    auto whole = run(e);
    CHECK(whole->Alive(*ParticlesOf(*whole)) >= 110u);
}

TEST_CASE("G1: a squirting emitter bursts as its rate rises, its birth in, and never streams", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::Squirt);
    e.emissionRate = 0.0f;
    wem::Document doc = EmitterDoc(e);
    const std::string lane = AnimateRate(doc, 0.0f, 20.0f);
    auto effect = BuildDoc(doc);
    const std::size_t particles = *ParticlesOf(*effect);
    const auto frames = [&](f32 rate, u32 n) {
        effect->SetAttribute(lane, {rate, 0.0f, 0.0f, 0.0f});
        effect->Run(n, 1.0f / 30.0f);
        return effect->Spawned(particles);
    };
    // Up as it is born: the client's last key starts at none, so that is an
    // edge, once.
    CHECK(frames(20.0f, 5) == 20u);
    CHECK(frames(0.0f, 2) == 20u);
    // Through 0.02: `(int)rate` at once, then nothing while it stays up.
    CHECK(frames(20.0f, 1) == 40u);
    CHECK(frames(20.0f, 30) == 40u);
    CHECK(frames(0.02f, 1) == 40u);
    CHECK(frames(7.9f, 1) == 47u);
}

TEST_CASE("G1: what the first update emits reaches an emitter born on the second", "[corn][g1]") {
    // The first update runs the root alone, so a rate that is up on it and gone
    // by the next would emit nothing: an impact's one-particle flash.
    const auto pulse = [](u32 flags, f32 rate, u32 ticks, f32 dt) {
        wem::M2ParticleEmitterPayload e = G1Emitter();
        e.flags = flags;
        e.emissionRate = 0.0f;
        wem::Document doc = EmitterDoc(e);
        const std::string lane = AnimateRate(doc, 0.0f, rate);
        auto effect = BuildDoc(doc);
        effect->SetAttribute(lane, {rate, 0.0f, 0.0f, 0.0f});
        effect->Run(ticks, dt);
        effect->SetAttribute(lane, {0.0f, 0.0f, 0.0f, 0.0f});
        effect->Run(30, dt);
        CHECK(effect->Issues().empty());
        return effect->Spawned(*ParticlesOf(*effect));
    };
    const auto near = [](u64 got, u64 want) { return got + 1u >= want && got <= want + 1u; };
    constexpr f32 k30 = 1.0f / 30.0f;
    CHECK(near(pulse(0, 600.0f, 1, k30), 20u));
    CHECK(near(pulse(0, 600.0f, 2, k30), 40u));
    CHECK(near(pulse(0, 600.0f, 10, k30), 200u));
    // 1.27 particles over two frames: neither frame holds one alone.
    CHECK(pulse(0, 38.0f, 2, 1.0f / 60.0f) == 1u);
    // A squirt's burst is one burst, however long its key stays up.
    const u32 squirt = static_cast<u32>(PF::Squirt);
    CHECK(pulse(squirt, 20.0f, 1, k30) == 20u);
    CHECK(pulse(squirt, 20.0f, 5, k30) == 20u);
}

TEST_CASE("G1: a twinkling particle reads the renderer's table at its seed and age", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.twinklePercent = 0.5f;
    e.twinkleScale = {0.5f, 1.5f};
    e.twinkleSpeed = 10.0f;
    e.emissionRate = 60.0f;
    auto effect = BuildEmitter(e);
    const f32* table = renderer::particle::TwinkleTable();
    u32 shown = 0;
    u32 hidden = 0;
    for (int f = 0; f < 30; ++f) {
        effect->Run(1, 1.0f / 30.0f);
        const auto seed = effect->Field(*ParticlesOf(*effect), "w_tseed");
        const auto age = effect->Field(*ParticlesOf(*effect), "w_age");
        const auto size = effect->Field(*ParticlesOf(*effect), "Size");
        const auto enabled = effect->Field(*ParticlesOf(*effect), "Enabled");
        REQUIRE(seed.size() == age.size());
        REQUIRE(size.size() == age.size());
        REQUIRE(enabled.size() == age.size());
        for (std::size_t k = 0; k < age.size(); ++k) {
            REQUIRE(seed[k][0] == std::floor(seed[k][0]));
            REQUIRE(seed[k][0] >= 0.0f);
            REQUIRE(seed[k][0] <= 255.0f);
            const u32 idx = renderer::particle::TwinkleIndex(static_cast<u16>(seed[k][0]), age[k][0], 10.0f);
            // Hidden by its size: Enabled never changes in the game's eyes.
            const bool drawn = size[k][0] != 0.0f;
            INFO("seed " << seed[k][0] << " age " << age[k][0] << " index " << idx);
            CHECK(Bits(enabled[k][0]) != 0);
            CHECK(drawn == (0.5f >= table[idx]));
            if (drawn)
                CHECK(std::fabs(size[k][0] - 0.1f * (0.5f + table[idx])) <= 1e-6f);
            (drawn ? shown : hidden) += 1;
        }
    }
    INFO(shown << " shown, " << hidden << " hidden");
    CHECK(shown > 200u);
    CHECK(hidden > 200u);
}

TEST_CASE("G1: a following particle takes its share of the emitter's travel", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::FollowPosition);
    e.emissionRate = 30.0f;
    // None of it standing, all of it at two yards a second: half a share per
    // yard a second.
    e.followSpeed1 = 0.0f;
    e.followScale1 = 0.0f;
    e.followSpeed2 = 200.0f;
    e.followScale2 = 1.0f;
    constexpr f32 kDt = 1.0f / 30.0f;
    auto effect = BuildEmitter(e);
    effect->Run(20, kDt);
    const auto age0 = effect->Field(*ParticlesOf(*effect), "w_age");
    const auto pos0 = effect->Field(*ParticlesOf(*effect), "w_pos");
    effect->SetEmitterPosition(0.01f, 0.0f, 0.0f);
    effect->Run(1, kDt);
    const auto age1 = effect->Field(*ParticlesOf(*effect), "w_age");
    const auto pos1 = effect->Field(*ParticlesOf(*effect), "w_pos");
    // The renderer's line: 0.3 yards a second is 0.15 of the travel.
    const f32 share = std::clamp(0.01f / kDt * 0.5f, 0.0f, 1.0f);
    u32 followed = 0;
    for (std::size_t k = 0; k < age1.size(); ++k) {
        for (std::size_t j = 0; j < age0.size(); ++j) {
            if (age0[j][0] + kDt != age1[k][0])
                continue;
            const f32 want = (kDt + kDt < age1[k][0]) ? 0.01f * share : 0.0f;
            INFO("age " << age1[k][0]);
            CHECK(std::fabs((pos1[k][0] - pos0[j][0]) - want) <= 1e-6f);
            CHECK(pos1[k][1] == pos0[j][1]);
            CHECK(pos1[k][2] == pos0[j][2]);
            ++followed;
            break;
        }
    }
    CHECK(followed >= 15u);
}

TEST_CASE("G1: a particle inherits the emitter's sampled travel", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::InheritVelocity);
    e.inheritVelocityScale = 1.0f;
    e.emissionRate = 150.0f;
    constexpr f32 kDt = 1.0f / 30.0f;
    auto effect = BuildEmitter(e);
    // A tenth of a yard a frame. Sampled every other frame at 1/30 s, over
    // the two frames: `travel * (1/30) / (2/30) * scale` = 0.05.
    for (int f = 1; f <= 40; ++f) {
        effect->SetEmitterPosition(0.1f * static_cast<f32>(f), 0.0f, 0.0f);
        effect->Run(1, kDt);
    }
    const auto age = effect->Field(*ParticlesOf(*effect), "w_age");
    const auto v = effect->Field(*ParticlesOf(*effect), "w_vel");
    REQUIRE(age.size() == v.size());
    f64 sum = 0.0;
    u32 n = 0;
    for (std::size_t k = 0; k < v.size(); ++k) {
        CHECK(v[k][1] == 0.0f);
        CHECK(v[k][2] == 0.0f);
        // Born once the first sample was taken: `ev * (1 + frand * scale)`.
        if (age[k][0] < 30.0f * kDt) {
            CHECK(v[k][0] >= 0.0f);
            CHECK(v[k][0] <= 0.1f + 1e-6f);
            sum += v[k][0];
            ++n;
        }
    }
    REQUIRE(n > 100u);
    INFO("mean " << sum / n << " over " << n);
    CHECK(std::fabs(sum / n - 0.05) <= 0.006);
}

TEST_CASE("G1: a projected particle is born on the ground, as the renderer's is", "[corn][g1]") {
    // 12.1's `CreateParticle`: straight down, 20 yards at most, then a flat quad
    // 0.05 above what it met and an upright one by its first size, whatever the
    // node's scale.
    struct Case {
        u32 flags;
        std::optional<f32> ground;
        f32 z;
    };
    constexpr f32 kBorn = 8.0f;
    const u32 xy = static_cast<u32>(PF::XYQuad);
    const u32 rides = static_cast<u32>(PF::WorldSpace);
    for (const Case& c : {Case{xy, 3.0f, 3.05f}, Case{0, 3.0f, 3.4f}, Case{0, std::nullopt, kBorn},
                          Case{0, kBorn - 21.0f, kBorn}, Case{0, kBorn, kBorn + 0.4f}, Case{rides, 3.0f, kBorn}}) {
        INFO("flags " << c.flags << ", ground " << (c.ground ? *c.ground : -1e9f));
        wem::M2ParticleEmitterPayload e = G1Emitter();
        e.flags = c.flags | static_cast<u32>(PF::ProjectParticle);
        e.scales = {{40.0f, 20.0f}};
        for (const f32 scale : {1.0f, 2.0f}) {
            auto effect = BuildEmitter(e);
            effect->SetAttribute("Game.Scale", {scale, 0, 0, 0});
            if (c.ground)
                effect->SetGround(*c.ground);
            effect->SetEmitterPosition(5.0f, 0.0f, kBorn);
            effect->Run(4, 1.0f / 30.0f);
            const auto pos = effect->Field(*ParticlesOf(*effect), "Position");
            REQUIRE_FALSE(pos.empty());
            for (const Lanes& p : pos)
                CHECK(std::fabs(p[2] - c.z) <= 1e-3f);
        }

        if (c.flags == rides)
            continue; // `DescFromM2Config` never asks for it there.
        auto desc = std::make_shared<rp::EmitterDesc>();
        desc->shape = std::make_shared<rp::WowPlaneShape>();
        desc->lifeSpan = 10.0f;
        desc->sheet.Set(1, 1);
        desc->projectToGround = true;
        desc->xyQuads = c.flags == xy;
        desc->curves.size.AddKey(0.0f, Vector2f{0.4f, 0.2f});
        rp::Emitter2 em;
        em.SetDesc(desc);
        em.SetBehavior(renderer::core::ParticleBehavior::Wow());
        em.SetSeed(1234u);
        em.SetEmissionRate(300.0f);
        em.SetLifeSpan(10.0f);
        em.SetModelToWorld(Matrix44f::translation({5.0f, 0.0f, kBorn}));
        em.SetWorldPosition({5.0f, 0.0f, kBorn});
        em.SetGroundQuery([&c](const Vector3f& p, f32 up, f32 down, f32& outZ) {
            if (!c.ground || *c.ground > p.z + up || *c.ground < p.z - down)
                return false;
            outZ = *c.ground;
            return true;
        });
        em.SetVisible(true);
        em.Update(1.0f / 30.0f, 1.0f);
        REQUIRE(em.Pool().AliveCount() > 0u);
        for (usize k = 0; k < em.Pool().AliveCount(); ++k)
            CHECK(std::fabs(em.Pool()[em.Pool().AliveAt(k)].position.z - c.z) <= 1e-3f);
    }
}

TEST_CASE("G1: a tight pool thins the population as the renderer's does", "[corn][g1]") {
    // The netherdrake's spheres: 6 a second for a second is a pool of
    // `(int)(6 * 1.15 * 1)` = 6, and spawns come before deaths, so a slot
    // frees a frame late and every so often a spawn finds none.
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.emissionRate = 6.0f;
    e.lifespan = 1.0f;
    constexpr f32 kDt = 1.0f / 30.0f;
    constexpr int kWarm = 90;
    constexpr int kFrames = 900;

    auto effect = BuildEmitter(e);
    effect->Run(kWarm, kDt);
    f64 corn = 0.0;
    for (int f = 0; f < kFrames; ++f) {
        effect->Run(1, kDt);
        corn += static_cast<f64>(effect->Alive(*ParticlesOf(*effect)));
    }
    corn /= kFrames;

    auto desc = std::make_shared<rp::EmitterDesc>();
    desc->shape = std::make_shared<rp::WowPlaneShape>();
    desc->lifeSpan = 1.0f;
    desc->sheet.Set(1, 1);
    rp::Emitter2 em;
    em.SetDesc(desc);
    em.SetBehavior(renderer::core::ParticleBehavior::Wow());
    em.SetSeed(1234u);
    em.SetEmissionRate(6.0f);
    em.SetLifeSpan(1.0f);
    const auto step = [&em] {
        em.SetVisible(true);
        em.Update(kDt, 1.0f);
    };
    for (int f = 0; f < kWarm; ++f)
        step();
    f64 ref = 0.0;
    for (int f = 0; f < kFrames; ++f) {
        step();
        ref += static_cast<f64>(em.TotalAlive());
    }
    ref /= kFrames;

    INFO("alive on average: CORN " << corn << ", renderer " << ref);
    CHECK(ref < 5.5);
    CHECK(std::fabs(corn - ref) <= 0.05 * ref);
}

// ---------------------------------------------------------------------------
// P2: how a particle is drawn. Each quad the effect's renderers would build
// from its fields is compared, corner by corner and matched on UV, with the
// quad the renderer's WoW builder (`BuildWowGeometry`) makes of the same
// particles. The view is unturned (right +X, up +Y, looking down -Z) and far,
// so PopcornFX's per-particle eye ray is the camera's forward.
// ---------------------------------------------------------------------------

namespace {

struct Corner {
    f32 x, y, z, u, v;
};
using Quad = std::array<Corner, 4>;

constexpr f32 kEyeZ = 2000.0f;

f32 Len(f32 x, f32 y, f32 z) {
    return std::sqrt(x * x + y * y + z * z);
}

/// The Billboard renderer's quad, as `CornEffectsGfxBackend::submit` builds
/// it: ScreenAligned (0) from the camera's axes, spun; AxisAligned (2) along
/// Axis0 (its full length) and across the eye ray, Size wide; PlaneAligned
/// (5) across `Axis0 × Axis1` and up `Axis1 × that`. Corners `-r-u, +r-u,
/// +r+u, -r+u` at UV `(0,1) (1,1) (1,0) (0,0)`; RotateTexture maps `(u, v)`
/// to `(v, 1 - u)`.
Quad CornQuad(int mode, const Lanes& pos, const Lanes& axis0, const Lanes& axis1, f32 sx, f32 sy, f32 rot,
              bool rotateUV) {
    f32 r[3] = {1.0f, 0.0f, 0.0f};
    f32 u[3] = {0.0f, 1.0f, 0.0f};
    if (mode == 2) {
        sy = sx;
        const f32 inv = sx != 0.0f ? 1.0f / sx : 0.0f;
        for (int c = 0; c < 3; ++c)
            u[c] = axis0[c] * 0.5f * inv;
        const f32 al = Len(axis0[0], axis0[1], axis0[2]);
        const f32 a[3] = {axis0[0] / al, axis0[1] / al, axis0[2] / al};
        const f32 e[3] = {pos[0], pos[1], pos[2] - kEyeZ};
        const f32 cx = e[1] * a[2] - e[2] * a[1];
        const f32 cy = e[2] * a[0] - e[0] * a[2];
        const f32 cz = e[0] * a[1] - e[1] * a[0];
        const f32 cl = Len(cx, cy, cz);
        r[0] = cx / cl;
        r[1] = cy / cl;
        r[2] = cz / cl;
    } else if (mode == 5) {
        f32 wx = axis0[1] * axis1[2] - axis0[2] * axis1[1];
        f32 wy = axis0[2] * axis1[0] - axis0[0] * axis1[2];
        f32 wz = axis0[0] * axis1[1] - axis0[1] * axis1[0];
        const f32 wl = Len(wx, wy, wz);
        r[0] = wx / wl;
        r[1] = wy / wl;
        r[2] = wz / wl;
        u[0] = axis1[1] * r[2] - axis1[2] * r[1];
        u[1] = axis1[2] * r[0] - axis1[0] * r[2];
        u[2] = axis1[0] * r[1] - axis1[1] * r[0];
    } else if (rot != 0.0f) {
        const f32 c = std::cos(rot);
        const f32 s = std::sin(rot);
        const f32 r0[3] = {r[0], r[1], r[2]};
        const f32 u0[3] = {u[0], u[1], u[2]};
        for (int k = 0; k < 3; ++k) {
            r[k] = c * r0[k] + s * u0[k];
            u[k] = -s * r0[k] + c * u0[k];
        }
    }
    const f32 sign[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    const f32 uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    Quad q{};
    for (int k = 0; k < 4; ++k) {
        q[k].x = pos[0] + sign[k][0] * r[0] * sx + sign[k][1] * u[0] * sy;
        q[k].y = pos[1] + sign[k][0] * r[1] * sx + sign[k][1] * u[1] * sy;
        q[k].z = pos[2] + sign[k][0] * r[2] * sx + sign[k][1] * u[2] * sy;
        q[k].u = rotateUV ? uv[k][1] : uv[k][0];
        q[k].v = rotateUV ? 1.0f - uv[k][0] : uv[k][1];
    }
    return q;
}

/// The renderer's WoW builder over @p particles (world position, velocity,
/// age), one quad per six vertices.
std::vector<Quad> WowQuads(const std::shared_ptr<rp::EmitterDesc>& desc, const std::vector<Lanes>& pos,
                           const std::vector<Lanes>& vel, const std::vector<Lanes>& age) {
    desc->shape = std::make_shared<rp::WowPlaneShape>();
    desc->sheet.Set(1, 1);
    desc->curves.color.AddKey(0.0f, Vector3f{1.0f, 1.0f, 1.0f});
    desc->curves.alpha.AddKey(0.0f, 1.0f);
    rp::Emitter2 em;
    em.SetDesc(desc);
    em.SetBehavior(renderer::core::ParticleBehavior::Wow());
    em.SetLifeSpan(desc->lifeSpan);
    em.Pool().Sync(static_cast<u32>(pos.size()));
    for (std::size_t k = 0; k < pos.size(); ++k) {
        const u32 idx = em.Pool().PopDead();
        em.Pool().PushAlive(idx);
        rp::Particle2 p;
        p.position = {pos[k][0], pos[k][1], pos[k][2]};
        p.velocity = {vel[k][0], vel[k][1], vel[k][2]};
        p.age = age[k][0];
        p.SetVarianceAndSeed(0, 0);
        em.Pool()[idx] = p;
    }
    const Matrix44f view = Matrix44f::identity();
    rp::BuildGeometryInput in;
    in.worldToView = &view;
    std::vector<renderer::Vertex> out;
    rp::BuildEmitterGeometry(em, in, out);
    std::vector<Quad> quads;
    for (std::size_t k = 0; k + 6 <= out.size(); k += 6) {
        Quad q{};
        for (int c = 0; c < 4; ++c) {
            const renderer::Vertex& v = out[k + c];
            q[c] = {v.position.x, v.position.y, v.position.z, v.uv.x, v.uv.y};
        }
        quads.push_back(q);
    }
    return quads;
}

/// Each of @p want's corners is @p got's corner of the same UV, on screen
/// (x, y) and, with @p depth, along the view as well.
void CheckQuad(const Quad& want, const Quad& got, f32 tol, bool depth) {
    for (const Corner& w : want) {
        const Corner* match = nullptr;
        for (const Corner& g : got)
            if (std::fabs(g.u - w.u) < 1e-5f && std::fabs(g.v - w.v) < 1e-5f)
                match = &g;
        INFO("corner at uv (" << w.u << ", " << w.v << "): renderer (" << w.x << ", " << w.y << ", " << w.z
                              << ")");
        REQUIRE(match != nullptr);
        INFO("effect (" << match->x << ", " << match->y << ", " << match->z << ")");
        CHECK(std::fabs(match->x - w.x) <= tol);
        CHECK(std::fabs(match->y - w.y) <= tol);
        if (depth)
            CHECK(std::fabs(match->z - w.z) <= tol);
    }
}

/// The emitter the draw cases vary: a plane of half a yard, flying up and
/// out under gravity, 0.2 yards square, ignoring the view's distance.
wem::M2ParticleEmitterPayload DrawEmitter(u32 flags) {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = flags | static_cast<u32>(PF::LodIgnoreDistance);
    e.width = 50.0f;
    e.length = 50.0f;
    e.speed = 200.0f;
    e.verticalRange = 0.8f;
    e.horizontalRange = 3.1416f;
    e.gravity = {0.0f, 0.0f, -100.0f};
    e.emissionRate = 30.0f;
    e.lifespan = 2.0f;
    e.scales = {{20.0f, 20.0f}};
    return e;
}

std::unique_ptr<Effect> RunDraw(const wem::M2ParticleEmitterPayload& e) {
    auto effect = BuildEmitter(e);
    effect->SetEye(0.0f, 0.0f, kEyeZ);
    effect->Run(30, 1.0f / 30.0f);
    return effect;
}

std::shared_ptr<rp::EmitterDesc> DrawDesc(const wem::M2ParticleEmitterPayload& e) {
    auto d = std::make_shared<rp::EmitterDesc>();
    d->lifeSpan = e.lifespan;
    d->curves.size.AddKey(0.0f, Vector2f{e.scales[0].x / 100.0f, e.scales[0].y / 100.0f});
    return d;
}

} // namespace

TEST_CASE("G1: a tail runs back along the velocity as the renderer's strip does", "[corn][g1]") {
    // Fast particles draw their tails; slow ones, under a thirty-sixth of a
    // yard on the camera's plane, the stub.
    for (const f32 speed : {200.0f, 0.5f}) {
        wem::M2ParticleEmitterPayload e = DrawEmitter(static_cast<u32>(PF::TailStyle));
        e.speed = speed;
        e.gravity = {0.0f, 0.0f, 0.0f};
        e.tailLength = 0.3f;
        auto effect = RunDraw(e);
        const std::size_t layer = *ParticlesOf(*effect);
        const auto pos = effect->Field(layer, "w_pos");
        const auto vel = effect->Field(layer, "w_vel");
        const auto age = effect->Field(layer, "w_age");
        const auto tpos = effect->Field(layer, "w_tpos");
        const auto tup = effect->Field(layer, "w_tup");
        const auto tnormal = effect->Field(layer, "w_tnormal");
        const auto tsize = effect->Field(layer, "w_tsize");
        const auto size = effect->Field(layer, "w_stsize");
        REQUIRE(pos.size() > 10u);
        REQUIRE(tpos.size() == pos.size());
        REQUIRE(size.size() == pos.size());

        // The tail, then the stub, as the .pkb built them.
        const auto rs = effect->Renderers(layer);
        REQUIRE(rs.size() == 2u);
        CHECK(rs[0].billboardingMode == 5u);
        CHECK(rs[0].size2d);
        CHECK(rs[1].billboardingMode == 0u);

        auto desc = DrawDesc(e);
        desc->hasHead = false;
        desc->hasTail = true;
        desc->tailLength = 0.3f;
        const std::vector<Quad> want = WowQuads(desc, pos, vel, age);
        REQUIRE(want.size() == pos.size());
        u32 tails = 0;
        for (std::size_t k = 0; k < pos.size(); ++k) {
            INFO("speed " << speed << ", particle " << k);
            // The one not drawn has no size.
            const bool tailShown = tsize[k][0] != 0.0f;
            REQUIRE(tailShown != (size[k][0] != 0.0f));
            CHECK((tsize[k][1] != 0.0f) == tailShown);
            if (tailShown) {
                ++tails;
                CheckQuad(want[k],
                          CornQuad(static_cast<int>(rs[0].billboardingMode), tpos[k], tup[k], tnormal[k],
                                   tsize[k][0], tsize[k][1], 0.0f, rs[0].rotateTexture),
                          2e-5f, true);
            } else {
                CheckQuad(want[k],
                          CornQuad(static_cast<int>(rs[1].billboardingMode), pos[k], {}, {}, size[k][0],
                                   size[k][0], 0.0f, rs[1].rotateTexture),
                          2e-5f, true);
            }
        }
        // Fast, a tail unless it flies almost straight at the eye above.
        INFO(tails << " tails of " << pos.size());
        CHECK((speed > 1.0f ? tails * 2u > pos.size() : tails == 0u));
    }
}

TEST_CASE("G1: a velocity-oriented head lies along its velocity as the renderer's does", "[corn][g1]") {
    // Moving, it lies along the velocity; standing, under the client's
    // floor, it is the plain quad.
    for (const f32 speed : {200.0f, 0.0f}) {
        wem::M2ParticleEmitterPayload e =
            DrawEmitter(static_cast<u32>(PF::VelocityOrient) | static_cast<u32>(PF::HeadStyle));
        e.speed = speed;
        if (speed == 0.0f)
            e.gravity = {0.0f, 0.0f, 0.0f};
        e.scales = {{20.0f, 8.0f}};
        auto effect = RunDraw(e);
        const std::size_t layer = *ParticlesOf(*effect);
        const auto pos = effect->Field(layer, "w_pos");
        const auto vel = effect->Field(layer, "w_vel");
        const auto age = effect->Field(layer, "w_age");
        const auto up = effect->Field(layer, "w_vup");
        const auto normal = effect->Field(layer, "w_vnormal");
        const auto vsize = effect->Field(layer, "w_vsize");
        const auto size2 = effect->Field(layer, "w_size2");
        REQUIRE(pos.size() > 10u);
        REQUIRE(up.size() == pos.size());
        REQUIRE(size2.size() == pos.size());

        // The head along the velocity, then the one for a particle too slow
        // to orient.
        const auto rs = effect->Renderers(layer);
        REQUIRE(rs.size() == 2u);
        CHECK(rs[0].billboardingMode == 5u);
        CHECK(rs[0].size2d);
        CHECK(rs[1].billboardingMode == 0u);
        CHECK(rs[1].size2d);

        auto desc = DrawDesc(e);
        desc->velocityOrient = true;
        const std::vector<Quad> want = WowQuads(desc, pos, vel, age);
        REQUIRE(want.size() == pos.size());
        for (std::size_t k = 0; k < pos.size(); ++k) {
            INFO("speed " << speed << ", particle " << k);
            // The one not drawn has no size.
            const bool moving = vsize[k][1] != 0.0f;
            REQUIRE(moving != (size2[k][1] != 0.0f));
            CHECK(moving == (speed > 0.0f));
            if (moving)
                CheckQuad(want[k],
                          CornQuad(static_cast<int>(rs[0].billboardingMode), pos[k], up[k], normal[k], vsize[k][0],
                                   vsize[k][1], 0.0f, rs[0].rotateTexture),
                          2e-5f, true);
            else
                CheckQuad(want[k],
                          CornQuad(static_cast<int>(rs[1].billboardingMode), pos[k], {}, {}, size2[k][0],
                                   size2[k][1], 0.0f, rs[1].rotateTexture),
                          2e-4f, true);
        }
    }
}

TEST_CASE("G1: an XY quad lies flat in the world and spins about +Z", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = DrawEmitter(static_cast<u32>(PF::XYQuad));
    e.scales = {{20.0f, 8.0f}};
    e.spin = 1.5f;
    e.baseSpin = 0.4f;
    auto effect = RunDraw(e);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto pos = effect->Field(layer, "w_pos");
    const auto vel = effect->Field(layer, "w_vel");
    const auto age = effect->Field(layer, "w_age");
    const auto axis0 = effect->Field(layer, "w_xyaxis");
    const auto axis1 = effect->Field(layer, "w_xynormal");
    const auto size2 = effect->Field(layer, "w_size2");
    REQUIRE(pos.size() > 10u);
    REQUIRE(axis0.size() == pos.size());

    const auto rs = effect->Renderers(layer);
    REQUIRE(rs.size() == 1u);
    CHECK(rs[0].billboardingMode == 5u);
    CHECK(rs[0].size2d);

    auto desc = DrawDesc(e);
    desc->xyQuads = true;
    desc->spinSpeed = 1.5f;
    desc->baseSpin = 0.4f;
    const std::vector<Quad> want = WowQuads(desc, pos, vel, age);
    REQUIRE(want.size() == pos.size());
    for (std::size_t k = 0; k < pos.size(); ++k) {
        INFO("particle " << k << " age " << age[k][0]);
        CheckQuad(want[k],
                  CornQuad(static_cast<int>(rs[0].billboardingMode), pos[k], axis0[k], axis1[k], size2[k][0],
                           size2[k][1], 0.0f, rs[0].rotateTexture),
                  2e-5f, true);
    }
}

TEST_CASE("G1: OffsetHeadBySpin moves the head along its spun up axis", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = DrawEmitter(static_cast<u32>(PF::OffsetHeadBySpin));
    e.scales = {{20.0f, 8.0f}};
    e.spin = 2.5f;
    e.baseSpin = 0.3f;
    auto effect = RunDraw(e);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto pos = effect->Field(layer, "w_pos");
    const auto vel = effect->Field(layer, "w_vel");
    const auto age = effect->Field(layer, "w_age");
    const auto centre = effect->Field(layer, "Position");
    const auto rot = effect->Field(layer, "Rotation");
    const auto size2 = effect->Field(layer, "w_size2");
    REQUIRE(pos.size() > 10u);
    REQUIRE(centre.size() == pos.size());

    const auto rs = effect->Renderers(layer);
    REQUIRE(rs.size() == 1u);
    CHECK(rs[0].billboardingMode == 0u);

    auto desc = DrawDesc(e);
    desc->offsetHeadBySpin = true;
    desc->spinSpeed = 2.5f;
    desc->baseSpin = 0.3f;
    const std::vector<Quad> want = WowQuads(desc, pos, vel, age);
    REQUIRE(want.size() == pos.size());
    for (std::size_t k = 0; k < pos.size(); ++k) {
        INFO("particle " << k << " age " << age[k][0]);
        // Moved by the head's height, 0.08.
        const f32 moved = Len(centre[k][0] - pos[k][0], centre[k][1] - pos[k][1], centre[k][2] - pos[k][2]);
        CHECK(std::fabs(moved - 0.08f) <= 1e-6f);
        CheckQuad(want[k],
                  CornQuad(static_cast<int>(rs[0].billboardingMode), centre[k], {}, {}, size2[k][0], size2[k][1],
                           rot[k][0], rs[0].rotateTexture),
                  2e-5f, true);
    }
}

// ---------------------------------------------------------------------------
// The audit's fixes (2026-10-02): 12.1's camera fade, its XY plane, the alpha
// cutoff's cursor, our runtime's lerped payload, trails and model particles
// ---------------------------------------------------------------------------

namespace {

/// The plan of @p doc under @p options, its one bundle built and loaded.
std::unique_ptr<Effect> BuildDocWith(const wem::Document& doc, const M2CornOptions& options) {
    const M2CornPlan plan = PlanM2CornEmitters(doc, options);
    REQUIRE(plan.bundles.size() == 1);
    std::vector<BundleFile> files;
    const CfxBundle& bundle = plan.bundles[0];
    for (const auto& [file, text] : bundle.files)
        files.emplace_back(bundle.name + ".cfxb/" + file, text);
    for (const CfxLibraryFile& lib : WowCfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    auto effect = BuildAndLoad(files, bundle.name);
    effect->SetAttribute("Game.Scale", {1.0f, 0, 0, 0});
    return effect;
}

/// 12.1's camera fade at view depth @p z yards (M2_FLAGS_RE.md §5.1d).
f32 CameraFade(f32 z) {
    return std::clamp(5.0f - 5.0f * z / 1000.0f, 0.0f, 1.0f) * std::pow(std::clamp(z / 16.5f, 0.0f, 1.0f), 0.6f);
}

} // namespace

TEST_CASE("G1: a particle fades in toward the camera as 12.1's camera fade does", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    e.emissionRate = 30.0f;
    for (const f32 eye : {3.0f, 10.0f, 16.5f, 40.0f}) {
        auto effect = BuildEmitter(e);
        effect->SetEye(0.0f, 0.0f, eye);
        effect->Run(4, 1.0f / 30.0f);
        const std::size_t layer = *ParticlesOf(*effect);
        const auto pos = effect->Field(layer, "Position");
        const auto colour = effect->Field(layer, "Color");
        REQUIRE_FALSE(pos.empty());
        REQUIRE(colour.size() == pos.size());
        for (std::size_t k = 0; k < pos.size(); ++k) {
            // The fixed view looks down -Z (P0.12), so the depth is the eye's
            // height over the particle.
            INFO("eye " << eye << " particle " << k);
            CHECK(std::fabs(colour[k][3] - CameraFade(eye - pos[k][2])) <= 1e-4f);
            CHECK(colour[k][0] == 1.0f);
        }
    }
}

namespace {

/// @p e as the distortion bake leaves it: eight turns of one picture, drawn at
/// @p gain.
std::unique_ptr<Effect> BuildBend(wem::M2ParticleEmitterPayload e, f32 gain) {
    e.flags |= static_cast<u32>(PF::Refraction);
    e.rows = 2;
    e.columns = 4;
    e.headCellTimes = {0.0f};
    e.headCells = {0};
    wem::Document doc = EmitterDoc(e);
    wem::Node& node = doc.models[0].nodes.nodes[0];
    node.native.set("m2CornBend", std::bit_cast<u32>(gain));
    node.native.set("m2CornVariants", 8);
    node.native.set("m2CornVariantStride", 1);
    return BuildDoc(doc);
}

} // namespace

TEST_CASE("G1: a straight premultiplied particle keeps the client's light at every age", "[corn][g1]") {
    // The client's colour takes no alpha, so the light is `texture · colour ·
    // fade`; blended, it is the texture over its alpha, times both alphas.
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    e.blend = 2;
    e.lifespan = 1.0f;
    e.emissionRate = 60.0f;
    e.colorTimes = {0.0f, 1.0f};
    e.colors = {{1.0f, 0.5f, 0.25f}, {0.5f, 0.5f, 0.5f}};
    e.alphaTimes = {0.0f, 1.0f};
    e.alphas = {1.0f, 0.1f};
    e.alphaCutoffTimes = {0.0f, 1.0f};
    e.alphaCutoffs = {0.0f, 0.8f};
    wem::Document doc = EmitterDoc(e);
    doc.models[0].nodes.nodes[0].native.set("m2CornStraight", 1);
    auto effect = BuildDoc(doc);
    effect->SetEye(0.0f, 0.0f, 10.0f);
    effect->Run(40, 1.0f / 30.0f);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto age = effect->Field(layer, "w_age");
    const auto colour = effect->Field(layer, "Color");
    const auto cursor = effect->Field(layer, "w_cursor");
    REQUIRE(age.size() > 20u);
    REQUIRE(colour.size() == age.size());
    REQUIRE(cursor.size() == age.size());
    for (std::size_t k = 0; k < age.size(); ++k) {
        const f32 t = age[k][0];
        const f32 fade = CameraFade(10.0f);
        const f32 alpha = 1.0f - 0.9f * t;
        const f32 light[3] = {1.0f - 0.5f * t, 0.5f, 0.25f + 0.25f * t};
        INFO("particle " << k << " at " << t);
        CHECK(std::fabs(colour[k][3] - alpha * fade) <= 2e-3f);
        for (int c = 0; c < 3; ++c)
            CHECK(std::fabs(colour[k][c] * colour[k][3] - light[c] * fade) <= 2.0f / 255.0f);
        CHECK(std::fabs(cursor[k][0] - 0.8f * t * alpha * fade) <= 2e-3f);
    }
}

TEST_CASE("G1: a multiplying particle covers with black what it does not leave", "[corn][g1]") {
    // 12.1 fades it by nothing: neither its alpha nor the camera's distance.
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    e.blend = 5;
    e.emissionRate = 30.0f;
    e.colors = {{0.8f, 0.4f, 0.2f}};
    e.alphas = {0.3f};
    wem::Document doc = EmitterDoc(e);
    doc.models[0].nodes.nodes[0].native.set("m2CornDarkens", 1);
    auto effect = BuildDoc(doc);
    effect->SetEye(0.0f, 0.0f, 3.0f);
    effect->Run(4, 1.0f / 30.0f);
    const auto colour = effect->Field(*ParticlesOf(*effect), "Color");
    REQUIRE_FALSE(colour.empty());
    CHECK(colour[0][0] == 0.0f);
    CHECK(std::fabs(colour[0][3] - (0.3f * 0.8f + 0.59f * 0.4f + 0.11f * 0.2f)) <= 1e-5f);
}

TEST_CASE("G1: a distortion shows the variant turned as the renderer's quad is", "[corn][g1]") {
    struct Case {
        const char* what;
        u32 flags;
        f32 spin;
        f32 baseSpin;
    };
    const Case cases[] = {{"spinning", 0, 3.0f, 0.4f},
                          {"along its velocity", static_cast<u32>(PF::VelocityOrient) | static_cast<u32>(PF::HeadStyle),
                           0.0f, 0.0f},
                          {"flat and spinning", static_cast<u32>(PF::XYQuad), 1.5f, 0.4f}};
    for (const Case& c : cases) {
        INFO(c.what);
        wem::M2ParticleEmitterPayload e = DrawEmitter(c.flags);
        e.spin = c.spin;
        e.baseSpin = c.baseSpin;
        auto effect = BuildBend(e, 0.01f);
        effect->SetEye(0.0f, 0.0f, kEyeZ);
        effect->Run(30, 1.0f / 30.0f);
        const std::size_t layer = *ParticlesOf(*effect);
        const auto pos = effect->Field(layer, "w_pos");
        const auto vel = effect->Field(layer, "w_vel");
        const auto age = effect->Field(layer, "w_age");
        const auto cell = effect->Field(layer, "w_cell");
        REQUIRE(pos.size() > 10u);
        REQUIRE(cell.size() == pos.size());
        const bool flat = (c.flags & static_cast<u32>(PF::XYQuad)) != 0;
        const auto rs = effect->Renderers(layer);
        REQUIRE(rs.size() == 1u);
        CHECK(rs[0].billboardingMode == (flat ? 5u : 0u));

        auto desc = DrawDesc(e);
        desc->velocityOrient = (c.flags & static_cast<u32>(PF::VelocityOrient)) != 0;
        desc->xyQuads = flat;
        desc->spinSpeed = c.spin;
        desc->baseSpin = c.baseSpin;
        const std::vector<Quad> want = WowQuads(desc, pos, vel, age);
        REQUIRE(want.size() == pos.size());
        for (std::size_t k = 0; k < pos.size(); ++k) {
            // The picture's up, from the corner of its last row to its first's.
            const auto at = [&](f32 u, f32 v) {
                for (const Corner& corner : want[k])
                    if (std::fabs(corner.u - u) < 1e-5f && std::fabs(corner.v - v) < 1e-5f)
                        return corner;
                FAIL("no corner at the uv");
                return Corner{};
            };
            const Corner top = at(0.0f, 0.0f);
            const Corner bottom = at(0.0f, 1.0f);
            const f32 turn = std::atan2(bottom.x - top.x, top.y - bottom.y) / (2.0f * 3.14159265f) * 8.0f;
            INFO("particle " << k << " turned by " << turn << " eighths shows " << cell[k][0]);
            CHECK(std::fabs(std::remainder(cell[k][0] - turn, 8.0f)) <= 0.51f);
        }
        if (flat) {
            // Lying flat, the picture stands as the screen does.
            const auto axis = effect->Field(layer, "w_xyaxis");
            const auto normal = effect->Field(layer, "w_xynormal");
            REQUIRE(axis.size() == pos.size());
            CHECK(std::fabs(axis[0][1] - 1.0f) <= 1e-5f);
            CHECK(std::fabs(normal[0][2] - 1.0f) <= 1e-5f);
        }
    }
}

TEST_CASE("G1: a distortion turned at birth keeps its variant", "[corn][g1]") {
    // A quarter turn, one way or the other.
    wem::M2ParticleEmitterPayload e = DrawEmitter(static_cast<u32>(PF::NegateSpinRandom));
    e.baseSpin = 1.5707963f;
    e.spin = 0.01f;
    auto effect = BuildBend(e, 0.01f);
    effect->SetEye(0.0f, 0.0f, kEyeZ);
    effect->Run(45, 1.0f / 30.0f);
    const auto cell = effect->Field(*ParticlesOf(*effect), "w_cell");
    REQUIRE(cell.size() > 20u);
    const auto shown = [&](f32 which) {
        return std::count_if(cell.begin(), cell.end(), [&](const Lanes& l) { return l[0] == which; });
    };
    CHECK(shown(2.0f) > 0);
    CHECK(shown(6.0f) > 0);
    CHECK(shown(2.0f) + shown(6.0f) == static_cast<std::ptrdiff_t>(cell.size()));
}

TEST_CASE("G1: a distortion's strength is the client's at its distance", "[corn][g1]") {
    // Its blend decides whether the alpha weighs the height, and the fade twice.
    for (const u32 blend : {7u, 4u}) {
        for (const f32 eye : {4.0f, 30.0f}) {
            wem::M2ParticleEmitterPayload e = DrawEmitter(0);
            e.blend = blend;
            e.alphas = {0.5f};
            constexpr f32 kGain = 0.02f;
            auto effect = BuildBend(e, kGain);
            effect->SetEye(0.0f, 0.0f, eye);
            effect->Run(10, 1.0f / 30.0f);
            const std::size_t layer = *ParticlesOf(*effect);
            const auto pos = effect->Field(layer, "Position");
            const auto colour = effect->Field(layer, "Color");
            REQUIRE_FALSE(pos.empty());
            REQUIRE(colour.size() == pos.size());
            for (std::size_t k = 0; k < pos.size(); ++k) {
                const f32 z = eye - pos[k][2];
                const f32 fade = 1.0f - z / 100.0f;
                const f32 strength = kGain * z / 0.2f * (blend == 4 ? 0.5f * fade * fade : fade);
                const f32 alpha = std::clamp(strength, 0.0f, 1.0f);
                const f32 red = std::clamp(strength, 1.0f, 4.0f) * std::sqrt(z / 10.0f) / alpha;
                INFO("blend " << blend << " eye " << eye << " particle " << k << " strength " << strength);
                CHECK(std::fabs(colour[k][3] - alpha) <= 1e-3f);
                CHECK(std::fabs(colour[k][0] - red) <= 1e-2f * red);
                CHECK(colour[k][1] == colour[k][0]);
            }
        }
    }
}

TEST_CASE("the runtime's view axes are the ones Warcraft III's are", "[corn][g1]") {
    // The game's view rows are the camera's right, up and back, and its frame
    // reads the second for `view.direction` and the third for `view.axisUp`
    // (`pkSystem::UpdateView` 0x140307480, `CCoordinateFrame` frame 1). A
    // library that took the names at their word drew nothing in the game.
    const std::string needs = "\"w_dir\" : f32x3; \"w_up\" : f32x3; \"w_right\" : f32x3; ";
    const std::string zero = "#f32x3(9.0, 9.0, 9.0);\n";
    auto effect = BuildAndLoad(
        Bundle("axes", kRateAttribute,
               EmitterLayer("0.0", "#i32x2(0, 0)") +
                   ParticleLayer("1.0", needs,
                                 "        w_dir = " + zero + "        w_up = " + zero + "        w_right = " + zero,
                                 "        let w_d : f32x3 = view.direction(0);\n        w_dir = w_d;\n"
                                 "        let w_u : f32x3 = view.axisUp(0);\n        w_up = w_u;\n"
                                 "        let w_r : f32x3 = view.axisRight(0);\n        w_right = w_r;\n")),
        "axes");
    // From the south and above, as the game's camera stands: 3-4-5.
    effect->LookAt({0.0f, -3.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
    effect->SetAttribute("Game.EmissionRateMultiplier", {30.0f, 0, 0, 0});
    effect->Run(3, 1.0f / 30.0f);
    const std::pair<const char*, std::array<f32, 3>> axes[] = {
        {"w_dir", {0.0f, 0.8f, 0.6f}}, {"w_up", {0.0f, -0.6f, 0.8f}}, {"w_right", {1.0f, 0.0f, 0.0f}}};
    for (const auto& [field, want] : axes) {
        const auto got = effect->Field(2, field);
        REQUIRE_FALSE(got.empty());
        INFO(field << " reads (" << got[0][0] << ", " << got[0][1] << ", " << got[0][2] << ")");
        for (int k = 0; k < 3; ++k)
            CHECK(std::fabs(got[0][k] - want[k]) <= 1e-5f);
    }
}

TEST_CASE("G1: the camera fade reads the depth of a turned camera", "[corn][g1]") {
    // The game's own stand, over the lower half of the screen as well as the
    // upper: where the fade read the camera's up, half of these had no alpha.
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    e.width = 1000.0f;
    e.length = 1000.0f;
    e.emissionRate = 120.0f;
    auto effect = BuildEmitter(e);
    const std::array<f32, 3> eye = {2.0f, -9.0f, 13.0f};
    const f32 l = Len(eye[0], eye[1], eye[2]);
    effect->LookAt(eye, {0.0f, 0.0f, 0.0f});
    effect->Run(20, 1.0f / 30.0f);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto pos = effect->Field(layer, "Position");
    const auto colour = effect->Field(layer, "Color");
    REQUIRE(pos.size() > 30u);
    REQUIRE(colour.size() == pos.size());
    u32 low = 0;
    for (std::size_t k = 0; k < pos.size(); ++k) {
        f32 depth = 0.0f;
        for (int a = 0; a < 3; ++a)
            depth += (eye[a] - pos[k][a]) * eye[a] / l;
        INFO("particle " << k << " at depth " << depth);
        CHECK(std::fabs(colour[k][3] - CameraFade(depth)) <= 1e-4f);
        CHECK(colour[k][3] > 0.5f);
        low += depth < l ? 1u : 0u;
    }
    CHECK(low > 5u);
    CHECK(low + 5u < pos.size());
}

TEST_CASE("G1: a moving emitter's newborns of one frame spread along its path", "[corn][g1]") {
    // Two a frame from an emitter walking a yard a frame: the game lerps the
    // origin payload per newborn, so no two share a birth point — but those of
    // the emitter's first frame, which has not moved since it was made.
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    e.emissionRate = 60.0f;
    auto effect = BuildEmitter(e);
    for (u32 f = 0; f < 8; ++f) {
        effect->SetEmitterPosition(10.0f + static_cast<f32>(f), 0.0f, 0.0f);
        effect->Tick(1.0f / 30.0f);
    }
    const auto pos = effect->Field(*ParticlesOf(*effect), "w_pos");
    REQUIRE(pos.size() >= 12u);
    std::vector<f32> xs;
    for (const Lanes& p : pos)
        xs.push_back(p[0]);
    std::sort(xs.begin(), xs.end());
    std::string all;
    for (const f32 x : xs)
        all += std::to_string(x) + " ";
    INFO("births " << all);
    for (std::size_t k = 1; k < xs.size(); ++k) {
        if (xs[k - 1] == xs.front())
            continue;
        INFO("x " << xs[k - 1] << " then " << xs[k]);
        CHECK(xs[k] - xs[k - 1] > 0.25f);
    }
}

TEST_CASE("G1: an XY quad of a model-space emitter lies in the emitter's XY plane", "[corn][g1]") {
    // 12.1's plane is particle space's XY (`RenderParticlesPrep`): turned a
    // quarter about X, the emitter's Z is the world's -Y.
    wem::M2ParticleEmitterPayload e =
        DrawEmitter(static_cast<u32>(PF::XYQuad) | static_cast<u32>(PF::WorldSpace));
    auto effect = BuildEmitter(e);
    effect->SetEmitter({{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}}});
    effect->SetEye(0.0f, 0.0f, kEyeZ);
    effect->Run(20, 1.0f / 30.0f);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto axis0 = effect->Field(layer, "w_xyaxis");
    const auto axis1 = effect->Field(layer, "w_xynormal");
    REQUIRE(axis0.size() > 5u);
    for (std::size_t k = 0; k < axis0.size(); ++k) {
        INFO("particle " << k);
        CHECK(std::fabs(axis1[k][0]) < 1e-5f);
        CHECK(std::fabs(std::fabs(axis1[k][1]) - 1.0f) < 1e-5f);
        CHECK(std::fabs(axis1[k][2]) < 1e-5f);
        CHECK(std::fabs(axis0[k][1]) < 1e-5f);
    }
}

TEST_CASE("G1: an XY quad with VelocityOrient turns its X toward the velocity's XY", "[corn][g1]") {
    // `IBuildVertices_Unlit_A` with runtime 0x200000: X along -v.xy, shortened
    // by |v.xy| / |v|, so up is (-b, a) / |v.xy| in the world's plane, unspun.
    wem::M2ParticleEmitterPayload e =
        DrawEmitter(static_cast<u32>(PF::XYQuad) | static_cast<u32>(PF::VelocityOrient));
    auto effect = RunDraw(e);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto vel = effect->Field(layer, "w_vel");
    const auto axis0 = effect->Field(layer, "w_xyaxis");
    const auto size2 = effect->Field(layer, "w_xysize");
    REQUIRE(vel.size() > 5u);
    REQUIRE(size2.size() == vel.size());
    for (std::size_t k = 0; k < vel.size(); ++k) {
        const f32 a = -vel[k][0];
        const f32 b = -vel[k][1];
        const f32 ab = std::sqrt(a * a + b * b);
        const f32 v = std::sqrt(a * a + b * b + vel[k][2] * vel[k][2]);
        INFO("particle " << k);
        REQUIRE(ab > 1e-3f);
        // up = ey = (Y a - X b) / |ab|
        CHECK(std::fabs(axis0[k][0] - (-b / ab)) < 1e-5f);
        CHECK(std::fabs(axis0[k][1] - (a / ab)) < 1e-5f);
        CHECK(std::fabs(size2[k][0] - 0.2f * ab / v) < 1e-5f);
        CHECK(std::fabs(size2[k][1] - 0.2f) < 1e-6f);
    }
}

TEST_CASE("G1: an alpha cutoff's cursor is the cutoff times the drawn alpha", "[corn][g1]") {
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    e.emissionRate = 30.0f;
    e.alphaCutoffTimes = {0.0f};
    e.alphaCutoffs = {0.4f};
    auto effect = BuildEmitter(e);
    effect->Run(4, 1.0f / 30.0f);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto colour = effect->Field(layer, "Color");
    const auto cursor = effect->Field(layer, "w_cursor");
    REQUIRE_FALSE(colour.empty());
    REQUIRE(cursor.size() == colour.size());
    for (std::size_t k = 0; k < colour.size(); ++k)
        CHECK(std::fabs(cursor[k][0] - 0.4f * colour[k][3]) <= 1e-6f);
}

TEST_CASE("G1: every particle drives its trail emitter from where it is", "[corn][g1]") {
    // Parents fly straight up; a trail emits 60 a second from each, born on it
    // (M2_TRAIL_EMITTER_DESIGN.md D1) and standing still.
    wem::M2ParticleEmitterPayload parent = G1Emitter();
    parent.flags = static_cast<u32>(PF::LodIgnoreDistance);
    parent.emissionRate = 10.0f;
    parent.speed = 300.0f;
    parent.lifespan = 2.0f;
    wem::M2ParticleEmitterPayload trail = G1Emitter();
    trail.flags = static_cast<u32>(PF::LodIgnoreDistance);
    trail.emissionRate = 60.0f;
    trail.lifespan = 0.5f;
    M2CornOptions options;
    options.foreign[{0u, 0u}].trails.push_back({trail, "trail.dds"});
    auto effect = BuildDocWith(EmitterDoc(parent), options);
    effect->Run(20, 1.0f / 30.0f);
    REQUIRE(effect->LayerCount() == 4u);
    CHECK(effect->Issues().empty());
    const auto parents = effect->Field(2, "w_pos");
    const auto trails = effect->Field(3, "w_pos");
    REQUIRE_FALSE(parents.empty());
    REQUIRE(trails.size() > parents.size());
    f32 top = 0.0f;
    for (const Lanes& p : parents)
        top = std::max(top, p[2]);
    f32 trailTop = 0.0f;
    for (const Lanes& t : trails) {
        CHECK(std::fabs(t[0]) < 1e-5f);
        CHECK(std::fabs(t[1]) < 1e-5f);
        CHECK(t[2] >= -1e-5f);
        CHECK(t[2] <= top + 1e-5f);
        trailTop = std::max(trailTop, t[2]);
    }
    // Born up the parents' climb, not all on the emitter.
    CHECK(trailTop > 0.5f * top);
}

TEST_CASE("G1: a model particle tumbles at its drawn rate and takes the scale curve", "[corn][g1]") {
    // A tumble box of exactly (0, 0, pi) about Z, read as `range * (1 + u)` on
    // Y and Z (`CreateParticle(CModelParticle&)`): min on Z is the whole draw.
    wem::M2ParticleEmitterPayload e = G1Emitter();
    e.flags = static_cast<u32>(PF::LodIgnoreDistance);
    e.emissionRate = 30.0f;
    e.scales = {{200.0f, 100.0f}};
    e.tumbleMin = {0.0f, 0.0f, 0.0f};
    e.tumbleMax = {0.0f, 0.0f, 3.14159265f};
    M2CornOptions options;
    options.foreign[{0u, 0u}].particleModelPath = "model_particle.mdx";
    auto effect = BuildDocWith(EmitterDoc(e), options);
    effect->Run(6, 1.0f / 30.0f);
    const std::size_t layer = *ParticlesOf(*effect);
    const auto age = effect->Field(layer, "w_age");
    const auto tumble = effect->Field(layer, "w_tumble");
    const auto orient = effect->Field(layer, "w_morient");
    const auto size = effect->Field(layer, "w_msize");
    REQUIRE_FALSE(age.empty());
    REQUIRE(orient.size() == age.size());
    for (std::size_t k = 0; k < age.size(); ++k) {
        INFO("particle " << k << " size " << size[k][0] << " " << size[k][1] << " " << size[k][2]);
        // Z between pi and 2 pi, X and Y none.
        CHECK(tumble[k][0] == 0.0f);
        CHECK(tumble[k][1] == 0.0f);
        CHECK(tumble[k][2] >= 3.14159f);
        CHECK(tumble[k][2] <= 6.2832f);
        const f32 h = tumble[k][2] * age[k][0] * 0.5f;
        CHECK(std::fabs(orient[k][0]) < 1e-5f);
        CHECK(std::fabs(orient[k][1]) < 1e-5f);
        CHECK(std::fabs(orient[k][2] - std::sin(h)) < 1e-4f);
        CHECK(std::fabs(orient[k][3] - std::cos(h)) < 1e-4f);
        CHECK(std::fabs(size[k][0] - 2.0f) < 1e-6f);
        CHECK(std::fabs(size[k][1] - 1.0f) < 1e-6f);
        CHECK(std::fabs(size[k][2] - 1.5f) < 1e-6f);
    }
}
