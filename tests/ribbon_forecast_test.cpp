// EDIT_MODE_SC2_EFFECTS_PLAN.md X8, G-X14: the ribbon forecast is the live
// strip. A live emitter, driven from its spawn by scripted states on the
// stage's own step pattern, runs for twice the window; the forecast replays
// the last window from the same states. Node for node, the two agree: the same
// count, every position within 1e-4 of the strip's length, the forecast's
// extension aside. X8b: what Waves reads off a forecast, and what it finds.

#include "edit/effect_gizmo_math.h"
#include "edit/ribbon_forecast_view.h"
#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "oracle_golden.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_forecast.h"
#include "renderer/ribbon/ribbon_frame_state.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::ribbon;

namespace {

/// The stage's steps at 60 Hz: 16, 17, 17 ms, repeating.
i32 StepMs(usize i) {
    constexpr i32 kPattern[] = {16, 17, 17};
    return kPattern[i % 3];
}

struct Script {
    /// Emitter motion: a circle of this radius at this many turns a second;
    /// 0 holds it still.
    f32 radius = 3.0f;
    f32 turns = 0.4f;
    f32 speed = 4.0f;
    f32 lifetime = 0.5f;
    f32 maxLength = 2.0f;
    f32 yawAmp = 0.0f, yawFreq = 0.0f;
    f32 pitchAmp = 0.0f, pitchFreq = 0.0f;
};

RibbonState StateAt(const Script& s, i32 ms) {
    const f32 t = static_cast<f32>(ms) * 0.001f;
    const f32 a = 6.2831853f * s.turns * t;
    RibbonState st;
    st.transform = Matrix44f::identity();
    // Turned as it travels, so a launch leaves along a moving direction.
    const f32 c = std::cos(a), sn = std::sin(a);
    st.transform.data[0][0] = c;
    st.transform.data[0][1] = sn;
    st.transform.data[1][0] = -sn;
    st.transform.data[1][1] = c;
    st.transform.data[3][0] = s.radius * c;
    st.transform.data[3][1] = s.radius * sn;
    st.transform.data[3][2] = 0.3f * std::sin(2.0f * a);
    st.visibility = 1.0f;
    st.unitScale = 1.0f;
    st.sc2.speed = s.speed;
    st.sc2.yawDeg = 15.0f;
    st.sc2.pitchDeg = 30.0f;
    st.sc2.lifetime = s.lifetime;
    st.sc2.maxLength = s.maxLength;
    st.sc2.size3 = {0.4f, 0.3f, 0.1f};
    st.sc2.active = true;
    st.sc2.sequence = 0;
    st.sc2.waveAmp[WaveChannel::Yaw] = s.yawAmp;
    st.sc2.waveFreq[WaveChannel::Yaw] = s.yawFreq;
    st.sc2.waveAmp[WaveChannel::Pitch] = s.pitchAmp;
    st.sc2.waveFreq[WaveChannel::Pitch] = s.pitchFreq;
    return st;
}

f32 StripLength(const std::vector<Sc2Node>& nodes) {
    f32 length = 0.0f;
    for (usize i = 1; i < nodes.size(); ++i)
        length += (nodes[i].pos - nodes[i - 1].pos).length();
    return length;
}

/// Runs the live emitter for @p liveMs, forecasts its last @p windowMs, and
/// checks the two strips agree. Returns the worst gap over the strip's length.
f32 Compare(const RibbonDesc& desc, const Script& script, i32 liveMs, i32 windowMs) {
    RibbonEmitter live(desc);
    live.KeepReplayHistory(1000);
    std::vector<i32> steps;
    i32 now = 0;
    live.SetState(StateAt(script, 0));
    for (usize i = 0; now < liveMs; ++i) {
        const i32 step = StepMs(i);
        now += step;
        steps.push_back(step);
        live.SetState(StateAt(script, now));
        live.Update(static_cast<f32>(step) * 0.001f);
    }
    std::vector<Sc2Node> held;
    live.Sc2Nodes(held);
    REQUIRE(held.size() >= 2);

    ForecastRequest request;
    i32 covered = 0;
    for (usize i = steps.size(); i-- > 0 && covered < windowMs;) {
        request.steps.insert(request.steps.begin(), steps[i]);
        covered += steps[i];
    }
    const Sc2Runtime& clock = *live.Sc2State();
    request.endWallMs = clock.wallMs;
    request.timeOffset = clock.timeOffset;
    request.seeded = live.ReplaySeedAt(static_cast<u32>(request.steps.size() - 1), request.seed);
    REQUIRE(request.seeded);
    const auto poseAt = [&](usize, i32 back) { return StateAt(script, now - back); };
    RibbonForecast forecast;
    REQUIRE(ForecastSc2(desc, poseAt, request, {}, forecast));

    // The forecast's own strip: what lies before its extension, and the cut.
    std::vector<Vector3f> drawn;
    for (const ForecastNode& n : forecast.nodes)
        if (!n.extended)
            drawn.push_back(n.position);
    INFO("live nodes " << held.size() << ", forecast drawn " << drawn.size() << " of " << forecast.nodes.size());
    REQUIRE(drawn.size() == held.size());
    const f32 length = (std::max)(StripLength(held), 1e-3f);
    f32 worst = 0.0f;
    for (usize i = 0; i < held.size(); ++i)
        worst = (std::max)(worst, (drawn[i] - held[i].pos).length() / length);
    return worst;
}

Sc2RibbonEmitterConfig Config(u32 flags, u8 cull) {
    Sc2RibbonEmitterConfig cfg;
    cfg.flags = flags;
    cfg.additionalFlags = 0x8; // world space, as 99 % of trails
    cfg.cullMethod = cull;
    cfg.divisions = 20.0f;
    cfg.drag = 0.5f;
    cfg.mass = 1.0f;
    return cfg;
}

} // namespace

TEST_CASE("X8: the forecast is the live strip, for each technique", "[ribbon][x8]") {
    struct Arm {
        const char* name;
        u32 flags;
        u8 cull;
        SimTechnique technique;
    };
    const Arm arms[] = {
        {"time-ended", 0u, 0, SimTechnique::GpuOnly},
        {"length-ended", 0u, 1, SimTechnique::MixedLength},
        {"accurate tangents", 0x2000u, 1, SimTechnique::MixedTangent},
        {"legacy", 0x200u, 0, SimTechnique::Legacy},
    };
    for (const Arm& arm : arms) {
        INFO(arm.name);
        const RibbonDesc desc = DescFromSc2Config(Config(arm.flags, arm.cull));
        REQUIRE(desc.sc2.simTechnique == arm.technique);
        Script script;
        CHECK(Compare(desc, script, 2000, 1000) <= 1e-4f);
    }
}

TEST_CASE("X8: a wave travels down the forecast as down the live strip, random ones too", "[ribbon][x8]") {
    for (const u32 type : {1u, 5u, 6u}) {
        INFO("wave " << type);
        Sc2RibbonEmitterConfig cfg = Config(0u, 0);
        cfg.waveTypes[WaveChannel::Yaw] = type;
        const RibbonDesc desc = DescFromSc2Config(cfg);
        Script script;
        script.yawAmp = 30.0f;
        script.yawFreq = 9.0f;
        CHECK(Compare(desc, script, 2000, 1000) <= 1e-4f);
    }
}

TEST_CASE("X8: a pre-rolled trail is forecast on its own clock", "[ribbon][x8]") {
    // SimulateInit: the live emitter runs ahead of the scene at its spawn.
    Sc2RibbonEmitterConfig cfg = Config(0x800u, 0);
    cfg.waveTypes[WaveChannel::Yaw] = 1u;
    const RibbonDesc desc = DescFromSc2Config(cfg);
    Script script;
    script.yawAmp = 20.0f;
    script.yawFreq = 7.0f;
    CHECK(Compare(desc, script, 2000, 1000) <= 1e-4f);
}

TEST_CASE("X8: the extension runs past the true end, flagged", "[ribbon][x8]") {
    for (const u8 cull : {u8{0}, u8{1}}) {
        INFO("cull " << int(cull));
        const RibbonDesc desc = DescFromSc2Config(Config(0u, cull));
        Script script;
        RibbonForecast forecast;
        ForecastRequest request;
        for (usize i = 0; i < 90; ++i)
            request.steps.push_back(StepMs(i));
        request.endWallMs = 3000;
        const auto poseAt = [&](usize, i32 back) { return StateAt(script, 3000 - back); };
        REQUIRE(ForecastSc2(desc, poseAt, request, {}, forecast));
        usize extended = 0;
        for (const ForecastNode& n : forecast.nodes)
            extended += n.extended ? 1 : 0;
        CHECK(extended > 0);
        CHECK(extended < forecast.nodes.size());
        // Oldest first: the extension is the old end, all of it.
        CHECK(forecast.nodes.front().extended);
        CHECK_FALSE(forecast.nodes.back().extended);
        CHECK(forecast.flightLines.size() <= request.flightLines);
        CHECK_FALSE(forecast.flightLines.empty());
    }
}

TEST_CASE("X8: the forecast holds on a window off the step pattern and odd periods", "[ribbon][x8]") {
    // Nothing lands on a whole period here: the carried clocks the seed brings
    // are what keeps the replay's segments on the live ones'.
    for (const u8 cull : {u8{0}, u8{1}}) {
        for (const i32 window : {1003, 1150}) {
            INFO("cull " << int(cull) << ", window " << window);
            Sc2RibbonEmitterConfig cfg = Config(0u, cull);
            cfg.divisions = 13.0f;
            cfg.waveTypes[WaveChannel::Pitch] = 2u;
            const RibbonDesc desc = DescFromSc2Config(cfg);
            Script script;
            script.lifetime = 0.43f;
            script.maxLength = 1.7f;
            script.turns = 0.37f;
            script.pitchAmp = 25.0f;
            script.pitchFreq = 5.3f;
            CHECK(Compare(desc, script, 2311, window) <= 1e-4f);
        }
    }
}

TEST_CASE("X8: the section the forecast draws is the ring BUILD draws", "[ribbon][x8]") {
    // A tube and a star: each node's ring points against the strip's own
    // vertices at that node, for the same camera.
    for (const u8 type : {u8{2}, u8{3}}) {
        INFO("cross-section " << int(type));
        Sc2RibbonEmitterConfig cfg = Config(0u, 0);
        cfg.ribbonType = type;
        cfg.edges = 6;
        cfg.innerRadius = 0.4f;
        const RibbonDesc desc = DescFromSc2Config(cfg);
        RibbonEmitter e(desc);
        Script script;
        i32 now = 0;
        e.SetState(StateAt(script, 0));
        for (usize i = 0; now < 800; ++i) {
            now += StepMs(i);
            RibbonState st = StateAt(script, now);
            st.sc2.rotation3 = {0.3f, 0.9f, 1.7f};
            e.SetState(st);
            e.Update(static_cast<f32>(StepMs(i)) * 0.001f);
        }
        std::vector<Sc2Node> nodes;
        e.Sc2Nodes(nodes);
        REQUIRE(nodes.size() >= 3);
        RibbonBuildContext ctx;
        ctx.cameraDir = Vector3f{0.3f, -0.9f, -0.3f};
        std::vector<renderer::Vertex> flat;
        std::vector<RibbonDrawList> draws;
        std::vector<renderer::sc2::M3WorldVertex> strip;
        e.BuildStage(ctx, flat, draws, &strip);
        const Sc2Section section = Sc2SectionFor(desc.sc2, UsesSmoothFrame(desc.sc2.simTechnique, false));
        REQUIRE(section.tube);
        const usize ring = static_cast<usize>(section.ringEdges);
        REQUIRE(strip.size() == (nodes.size() - 1) * ring * 6);
        f32 worst = 0.0f;
        std::vector<Vector3f> points;
        for (usize i = 0; i + 1 < nodes.size(); ++i) {
            const Sc2Node& n = nodes[i];
            Sc2SectionPoints(section, n.pos, n.tangent, n.up, n.size, n.twist, desc.sc2.innerRadius, ctx.cameraDir,
                             points);
            REQUIRE(points.size() == ring);
            for (usize k = 0; k < ring; ++k)
                worst = (std::max)(worst, (points[k] - strip[(i * ring + k) * 6].position).length());
        }
        CHECK(worst <= 1e-5f);
    }
}

namespace {

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

// The corpus arm (hidden): every StarCraft II or Heroes trail from CASC, each
// driven through its own model's sampler (`M3ModelAdapter::Evaluate`, then
// `ToRibbonState`) on its first clip from the spawn, run for twice its window
// and held, against its forecast. WDX_FORECAST_GAME is `sc2` or `heroes`;
// WDX_FORECAST_LIMIT caps the models, WDX_FORECAST_FILTER keeps paths holding
// it, WDX_FORECAST_SHARD (`i/n`) reads every n-th from the i-th, and
// WDX_FORECAST_VERBOSE lists a miss node by node.
TEST_CASE("X8: every shipped trail is its forecast", "[.ribbon-forecast-corpus]") {
    namespace wio = whiteout::flakes::io;
    const bool heroes = Lower(Env("WDX_FORECAST_GAME")) == "heroes";
    const u32 limit = Env("WDX_FORECAST_LIMIT").empty() ? ~0u : static_cast<u32>(std::atoi(Env("WDX_FORECAST_LIMIT").c_str()));
    const std::string filter = Lower(Env("WDX_FORECAST_FILTER"));
    const bool verbose = !Env("WDX_FORECAST_VERBOSE").empty();
    u32 shard = 0, shards = 1;
    if (const std::string named = Env("WDX_FORECAST_SHARD"); !named.empty())
        std::sscanf(named.c_str(), "%u/%u", &shard, &shards);
    shards = (std::max)(shards, 1u);

    wio::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    const std::string root = heroes ? provider.HotsPath() : provider.GamePath(ProductId::Sc2);
    if (root.empty())
        SKIP("no install");
    provider.SetInstallPath(root);
    provider.SetHotsInstallPath(root);
    REQUIRE(provider.HasCasc());

    u32 candidate = 0, models = 0, trails = 0, matched = 0, empty = 0, longer = 0;
    std::vector<std::string> misses;
    std::vector<std::string> edgeOn;
    for (const std::string& path : provider.ListFiles("", true)) {
        const std::string lower = Lower(path);
        if (lower.size() < 3 || lower.compare(lower.size() - 3, 3, ".m3") != 0 ||
            (!filter.empty() && lower.find(filter) == std::string::npos))
            continue;
        if (candidate++ % shards != shard || models >= limit)
            continue;
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes)
            continue;
        static constexpr char kTag[] = {'_', 'B', 'I', 'R'};
        if (std::search(bytes->begin(), bytes->end(), std::begin(kTag), std::end(kTag)) == bytes->end())
            continue;
        auto adapter = wio::M3ModelAdapter::Load(ContentRef::FromPath(path), *bytes);
        if (!adapter)
            continue;
        const auto configs = adapter->GetSc2RibbonConfigs();
        if (configs.empty())
            continue;
        ++models;
        for (usize i = 0; i < configs.size(); ++i) {
            if (!configs[i].splines.empty())
                continue;
            const RibbonDesc desc = DescFromSc2Config(configs[i]);
            // The trail as its model's first clip plays it.
            const auto stateAt = [&](i32 ms) {
                ClipRef clip;
                clip.sequence = 0;
                clip.timeMs = ms;
                clip.elapsedMs = ms;
                PoseRequest request = PoseRequest::OneClip(clip);
                request.globalTimeMs = ms;
                const auto frame = adapter->Evaluate(request);
                for (const auto& rs : frame.ribbonStates)
                    if (rs.emitterId == static_cast<i32>(i))
                        return ToRibbonState(rs, {});
                return RibbonState{};
            };
            const RibbonState rest = stateAt(0);
            const bool lengthEnded = desc.sc2.cullMethod == CullMethod::Length;
            f32 window = (std::min)(lengthEnded && std::abs(rest.sc2.speed) > 1e-4f
                                        ? 2.0f * rest.sc2.maxLength / std::abs(rest.sc2.speed)
                                        : 2.0f * rest.sc2.lifetime,
                                    10.0f);
            window = (std::max)(window, 0.1f);
            ++trails;
            // As the workspace asks: the window doubles while the strip reaches
            // back to its opening, up to 10 s.
            std::vector<Sc2Node> held;
            RibbonForecast forecast;
            bool beyond = false, ran = false;
            std::string clockNote;
            for (;;) {
                const i32 windowMs = static_cast<i32>(window * 1000.0f);
                RibbonEmitter live(desc);
                live.KeepReplayHistory(2000);
                std::vector<i32> steps;
                i32 now = 0;
                live.SetState(stateAt(0));
                for (usize k = 0; now < 2 * windowMs; ++k) {
                    const i32 step = StepMs(k);
                    now += step;
                    steps.push_back(step);
                    live.SetState(stateAt(now));
                    live.Update(static_cast<f32>(step) * 0.001f);
                }
                live.Sc2Nodes(held);
                ForecastRequest request;
                i32 covered = 0;
                for (usize k = steps.size(); k-- > 0 && covered < windowMs;) {
                    request.steps.insert(request.steps.begin(), steps[k]);
                    covered += steps[k];
                }
                const Sc2Runtime& clock = *live.Sc2State();
                request.endWallMs = clock.wallMs;
                request.timeOffset = clock.timeOffset;
                clockNote = "\n    clock " + std::to_string(clock.wallMs) + " ms, offset " +
                            std::to_string(clock.timeOffset) + ", " + std::to_string(clock.historyCount) +
                            " ticks kept for " + std::to_string(request.steps.size()) + " steps";
                request.seeded = live.ReplaySeedAt(static_cast<u32>(request.steps.size() - 1), request.seed);
                if (!live.Edges().empty())
                    request.liveOldestU = live.Edges().front().birthU;
                const auto poseAt = [&](usize, i32 back) { return stateAt(now - back); };
                ran = ForecastSc2(desc, poseAt, request, {}, forecast);
                if (!ran)
                    break;
                // The workspace's own rule, on the stage's 60 Hz step.
                const bool reachesBack = edit::ForecastWindowShort(forecast, forecast.headU - window, 1.0f / 60.0f);
                if (!reachesBack)
                    break;
                if (window >= 10.0f) {
                    beyond = true;
                    break;
                }
                window = (std::min)(window * 2.0f, 10.0f);
            }
            if (!ran)
                continue;
            if (beyond) {
                ++longer;
                continue;
            }
            std::vector<Vector3f> drawn;
            for (const ForecastNode& n : forecast.nodes)
                if (!n.extended)
                    drawn.push_back(n.position);
            if (held.size() < 2 && drawn.size() < 2) {
                ++empty;
                ++matched;
                continue;
            }
            const f32 length = (std::max)(StripLength(held), 1e-3f);
            f32 worst = drawn.size() == held.size() ? 0.0f : 1.0f;
            for (usize k = 0; k < held.size() && drawn.size() == held.size(); ++k)
                worst = (std::max)(worst, (drawn[k] - held[k].pos).length() / length);
            // The trails the forecast finds edge-on: X8b's `edgeon` is the first.
            {
                edit::TrailFacts facts;
                for (const edit::TrailFinding& x : edit::FindTrail(forecast, facts))
                    if (x.kind == edit::TrailFindingKind::EdgeOn && edgeOn.size() < 20) {
                        char line[512];
                        std::snprintf(line, sizeof line, "%s #%zu: edge-on over %.0f %%", path.c_str(), i,
                                      static_cast<double>(100.0f * x.measure));
                        edgeOn.push_back(line);
                    }
            }
            if (worst <= 1e-4f) {
                ++matched;
            } else {
                char line[512];
                std::snprintf(line, sizeof line, "%s #%zu: %zu live, %zu forecast, worst %.2e (window %.2f s)",
                              path.c_str(), i, held.size(), drawn.size(), static_cast<double>(worst),
                              static_cast<double>(window));
                std::string where = line;
                // The oldest births of each, the forecast's marked when extended.
                where += "\n    live:";
                for (usize k = 0; k < (std::min)(held.size(), usize{8}); ++k)
                    where += " " + std::to_string(held[k].birthU);
                where += "\n    forecast:";
                for (usize k = 0; k < (std::min)(forecast.nodes.size(), usize{10}); ++k)
                    where += " " + std::to_string(forecast.nodes[k].birthU) + (forecast.nodes[k].extended ? "x" : "");
                where += "\n    head " + std::to_string(forecast.headU) + ", cut " + std::to_string(forecast.cut) +
                         ", technique " + std::to_string(static_cast<int>(desc.sc2.simTechnique)) + ", cull " +
                         std::to_string(static_cast<int>(desc.sc2.cullMethod));
                if (verbose)
                    where += clockNote;
                for (usize k = 0; k < held.size() && drawn.size() == held.size(); ++k)
                    if ((drawn[k] - held[k].pos).length() / length > 1e-4f) {
                        where += "\n    off from node " + std::to_string(k) + " of " + std::to_string(held.size());
                        break;
                    }
                // WDX_FORECAST_VERBOSE: every node's birth and offset, or the two
                // births side by side when the counts differ.
                std::vector<f32> trueBirths;
                for (const ForecastNode& n : forecast.nodes)
                    if (!n.extended)
                        trueBirths.push_back(n.birthU);
                for (usize k = 0; verbose && drawn.size() != held.size() && k < (std::max)(held.size(), trueBirths.size());
                     ++k) {
                    char node[160];
                    std::snprintf(node, sizeof node, "\n    %2zu live %.4f, forecast %.4f", k,
                                  k < held.size() ? static_cast<double>(held[k].birthU) : -1.0,
                                  k < trueBirths.size() ? static_cast<double>(trueBirths[k]) : -1.0);
                    where += node;
                }
                for (usize k = 0; verbose && k < held.size() && drawn.size() == held.size(); ++k) {
                    char node[160];
                    std::snprintf(node, sizeof node, "\n    %2zu born %.4f: off %.2e, (%.4f %.4f %.4f)", k,
                                  static_cast<double>(held[k].birthU),
                                  static_cast<double>((drawn[k] - held[k].pos).length() / length),
                                  static_cast<double>(held[k].pos.x), static_cast<double>(held[k].pos.y),
                                  static_cast<double>(held[k].pos.z));
                    where += node;
                }
                misses.push_back(where);
            }
        }
    }
    for (const std::string& line : edgeOn)
        std::printf("[edge-on] %s\n", line.c_str());
    for (const std::string& miss : misses)
        std::printf("[forecast] %s\n", miss.c_str());
    std::printf("[forecast] %u models, %u trails: %u the forecast (%u lay nothing), %u longer than 10 s, %zu not\n",
                models, trails, matched, empty, longer, misses.size());
    CHECK(misses.empty());
}

// ---- X8b: what Waves reads, and what the forecast finds ----------------------

namespace {

namespace wem = ::whiteout::models::wem;

/// A forecast laid by hand: a node every @p gap seconds of birth from @p first,
/// along X, with tangents along @p tangent; the last at the head.
RibbonForecast Laid(f32 first, f32 gap, usize count, const Vector3f& tangent = {1, 0, 0}) {
    RibbonForecast f;
    for (usize i = 0; i < count; ++i) {
        ForecastNode n;
        n.birthU = first + gap * static_cast<f32>(i);
        n.position = {0.1f * static_cast<f32>(i), 0, 0};
        n.tangent = tangent;
        n.halfWidth = 0.05f;
        f.nodes.push_back(n);
    }
    f.headU = f.nodes.back().birthU;
    return f;
}

} // namespace

TEST_CASE("X8b: a wave's crests stand on its peaks, newest first, and a period gives back its frequency",
          "[ribbon][x8b]") {
    // A sine of one cycle a second: its peaks are born at 0.25 and 1.25.
    const RibbonForecast f = Laid(0.0f, 0.05f, 41);
    edit::TrailWave wave;
    wave.type = wem::Sc2WaveCurve::Sine;
    wave.amplitude = 20.0f;
    wave.frequency = 6.28318531f;
    const std::vector<usize> crests = edit::WaveCrests(f, wave);
    REQUIRE(crests.size() == 2);
    CHECK(std::abs(f.nodes[crests[0]].birthU - 1.25f) < 1e-4f);
    CHECK(std::abs(f.nodes[crests[1]].birthU - 0.25f) < 1e-4f);
    // Its ruler runs crest to crest: one period.
    const std::optional<edit::WaveRuler> ruler = edit::WaveRulerFrom(f, wave, crests);
    REQUIRE(ruler);
    CHECK_FALSE(ruler->half);
    CHECK(std::abs(f.nodes[ruler->from].birthU - f.nodes[ruler->to].birthU - 1.0f) < 1e-4f);
    // One crest on the strip: half a period, to the trough.
    const RibbonForecast shorter = Laid(0.8f, 0.05f, 25);
    const std::vector<usize> one = edit::WaveCrests(shorter, wave);
    REQUIRE(one.size() == 1);
    const std::optional<edit::WaveRuler> half = edit::WaveRulerFrom(shorter, wave, one);
    REQUIRE(half);
    CHECK(half->half);
    CHECK(std::abs(shorter.nodes[half->from].birthU - shorter.nodes[half->to].birthU - 0.45f) < 1e-4f);
    // The period's rule, both ways: radians a second for sine and cosine,
    // cycles a second for sawtooth and square.
    CHECK(std::abs(edit::Sc2WaveFrequency(wem::Sc2WaveCurve::Sine, 0.8f) - 6.28318531f / 0.8f) < 1e-4f);
    CHECK(std::abs(edit::Sc2WaveFrequency(wem::Sc2WaveCurve::Cosine, 0.8f) - 6.28318531f / 0.8f) < 1e-4f);
    CHECK(std::abs(edit::Sc2WaveFrequency(wem::Sc2WaveCurve::Sawtooth, 0.8f) - 1.25f) < 1e-5f);
    CHECK(std::abs(edit::Sc2WaveFrequency(wem::Sc2WaveCurve::Square, 0.8f) - 1.25f) < 1e-5f);
    for (const auto type : {wem::Sc2WaveCurve::Sine, wem::Sc2WaveCurve::Sawtooth})
        CHECK(std::abs(edit::Sc2WavePeriod(type, edit::Sc2WaveFrequency(type, 0.8f)) - 0.8f) < 1e-5f);
    // The swing a launch takes on each channel, by the runtime's basis.
    const Vector3f leaned = edit::RibbonLaunchDir(15.0f + 20.0f, 30.0f, false);
    CHECK(std::abs(edit::Sc2WaveSwing(leaned, 15.0f, 30.0f, false, false) - 20.0f) < 1e-3f);
    const Vector3f tipped = edit::RibbonLaunchDir(15.0f, 30.0f - 12.0f, false);
    CHECK(std::abs(edit::Sc2WaveSwing(tipped, 15.0f, 30.0f, false, true) + 12.0f) < 1e-3f);
}

TEST_CASE("X8b: the findings fire on what they name, each with its fix", "[ribbon][x8b]") {
    const auto has = [](const std::vector<edit::TrailFinding>& found, edit::TrailFindingKind kind) {
        return std::find_if(found.begin(), found.end(), [&](const edit::TrailFinding& x) { return x.kind == kind; });
    };
    // Edge-on: the segments fly across a strip that runs along X, on its newer half.
    RibbonForecast across = Laid(0.0f, 0.05f, 21);
    across.technique = SimTechnique::GpuOnly;
    for (usize i = 10; i < across.nodes.size(); ++i)
        across.nodes[i].tangent = {0, 1, 0};
    edit::TrailFacts facts;
    facts.lifetime = 1.0f;
    facts.divisions = 20.0f;
    std::vector<edit::TrailFinding> found = edit::FindTrail(across, facts);
    auto edge = has(found, edit::TrailFindingKind::EdgeOn);
    REQUIRE(edge != found.end());
    CHECK(std::abs(edge->measure - 0.5f) < 0.06f);
    REQUIRE(edge->stretches.size() == 1);
    CHECK(edge->stretches[0].second == across.nodes.size() - 1);
    // Accurate tangents, technique 3, takes the width across the strip.
    across.technique = SimTechnique::MixedTangent;
    found = edit::FindTrail(across, facts);
    CHECK(has(found, edit::TrailFindingKind::EdgeOn) == found.end());

    // Faceted, and short of its length: a length-ended strip of 4 segments, 0.4 long, uncut.
    RibbonForecast few = Laid(0.0f, 0.1f, 5);
    edit::TrailFacts length;
    length.lengthEnded = true;
    length.maxLength = 2.0f;
    length.divisions = 9.0f;
    found = edit::FindTrail(few, length);
    const auto faceted = has(found, edit::TrailFindingKind::Faceted);
    REQUIRE(faceted != found.end());
    CHECK(faceted->measure == 4.0f);
    CHECK(faceted->fix == std::ceil(9.0f * 6.0f / 4.0f));
    const auto shortOf = has(found, edit::TrailFindingKind::ShortOfLength);
    REQUIRE(shortOf != found.end());
    CHECK(std::abs(shortOf->measure - 0.4f) < 1e-4f);
    few.cut = 0;
    found = edit::FindTrail(few, length);
    CHECK(has(found, edit::TrailFindingKind::ShortOfLength) == found.end());

    // A billboard's twist is never read.
    edit::TrailFacts twisted = facts;
    twisted.billboard = true;
    twisted.twisted = true;
    found = edit::FindTrail(Laid(0.0f, 0.05f, 21), twisted);
    CHECK(has(found, edit::TrailFindingKind::BillboardTwist) != found.end());
}

TEST_CASE("x8b-coarse-finding: a sine at 3 segments a cycle is coarse, its fix lays 8, and the wave as authored is "
          "the strip after the fix",
          "[ribbon][x8b]") {
    // A still streamer, a segment every 0.1 s, a yaw sine of 0.3 s: 3 a cycle.
    constexpr f32 kPeriod = 0.3f;
    Sc2RibbonEmitterConfig cfg = Config(0u, 0);
    cfg.divisions = 10.0f;
    cfg.waveTypes[WaveChannel::Yaw] = 1u;
    Script script;
    script.radius = 0.0f;
    script.turns = 0.0f;
    script.lifetime = 1.0f;
    script.yawAmp = 30.0f;
    script.yawFreq = 6.28318531f / kPeriod;
    const auto forecastOf = [&](f32 divisions, f32 scale) {
        Sc2RibbonEmitterConfig c = cfg;
        c.divisions = divisions;
        ForecastRequest request;
        for (usize i = 0; i < 120; ++i)
            request.steps.push_back(StepMs(i));
        request.endWallMs = 3000;
        request.divisionsScale = scale;
        const auto poseAt = [&](usize, i32 back) { return StateAt(script, 3000 - back); };
        RibbonForecast f;
        REQUIRE(ForecastSc2(DescFromSc2Config(c), poseAt, request, {}, f));
        return f;
    };
    const RibbonForecast coarse = forecastOf(cfg.divisions, 1.0f);
    edit::TrailFacts facts;
    facts.lifetime = script.lifetime;
    facts.divisions = cfg.divisions;
    facts.waves[0] = {wem::Sc2WaveCurve::Sine, script.yawAmp, script.yawFreq, 0.0f};
    std::vector<edit::TrailFinding> found = edit::FindTrail(coarse, facts);
    const auto finding = std::find_if(found.begin(), found.end(),
                                      [](const edit::TrailFinding& x) { return x.kind == edit::TrailFindingKind::Coarse; });
    REQUIRE(finding != found.end());
    CHECK(finding->channel == 0u);
    CHECK(std::abs(finding->measure - 3.0f) < 1e-3f);
    CHECK_FALSE(finding->aliased);
    // Its fix lays 8 a cycle, and is found coarse no more.
    facts.divisions = finding->fix;
    CHECK(std::abs(facts.divisions / facts.lifetime * kPeriod - 8.0f) < 1e-3f);
    const RibbonForecast fixed = forecastOf(finding->fix, 1.0f);
    found = edit::FindTrail(fixed, facts);
    CHECK(std::none_of(found.begin(), found.end(),
                       [](const edit::TrailFinding& x) { return x.kind == edit::TrailFindingKind::Coarse; }));
    // The dotted wave, the coarse strip laid 8 times as densely, holds every
    // segment the fix lays: the same birth, the same place.
    const RibbonForecast authored = forecastOf(cfg.divisions, 8.0f);
    f32 length = 0.0f;
    for (usize i = 1; i < authored.nodes.size(); ++i)
        if (!authored.nodes[i - 1].extended)
            length += (authored.nodes[i].position - authored.nodes[i - 1].position).length();
    usize matched = 0, laid = 0;
    for (const ForecastNode& n : fixed.nodes) {
        if (n.extended)
            continue;
        ++laid;
        for (const ForecastNode& a : authored.nodes)
            if (a.birthU == n.birthU && (a.position - n.position).length() <= 1e-4f * (std::max)(length, 1e-3f)) {
                ++matched;
                break;
            }
    }
    INFO(matched << " of " << laid << " laid after the fix are on the wave as authored");
    CHECK(laid > 8);
    CHECK(matched == laid);
}

// ---- X8c: a spline ribbon's curve, as RIBBON_RE §3.4 builds it --------------

namespace {

namespace fs = std::filesystem;

/// A spline ribbon's record and its frame state, as `o9` holds them: the
/// emitter at the origin, the end bone translated.
struct SplineCase {
    Vector3f emissionOffset{0, 0, 0}, emissionVector{0, 0, 1}, endTangent{0, 0, 1}, endOffset{0, 0, 4};
    f32 ribYaw = 0, ribPitch = 0, sribYaw = 0, sribPitch = 0;
    f32 baseFactor = 1, endFactor = 1;
    bool swap = false;
    Vector3f gravity{0, 0, 0}, nodeTranslate{0, 0, 0};
    f32 age = 0;
    // A wave on the start's yaw (the RIB_'s) or the end's (the SRIB's).
    u32 yawWave = 0, endYawWave = 0;
    f32 amp = 0, freq = 0, phase = 0;
};

RibbonForecast SplineForecast(const SplineCase& k, bool cones = false) {
    Sc2RibbonEmitterConfig cfg = Config(k.swap ? 0x8000u : 0u, 1);
    cfg.splines.resize(1);
    Sc2SplineRibbonConfig& sp = cfg.splines[0];
    sp.emissionOffset = k.emissionOffset;
    sp.emissionVector = k.emissionVector;
    sp.endTangent = k.endTangent;
    sp.endOffset = k.endOffset;
    sp.waveTypes[SplineWaveChannel::Yaw] = k.endYawWave;
    cfg.waveTypes[WaveChannel::Yaw] = k.yawWave;
    RibbonDesc desc = DescFromSc2Config(cfg);
    desc.sc2.gravity3 = k.gravity;
    RibbonState st;
    st.visibility = 1.0f;
    st.unitScale = 1.0f;
    st.sc2.active = true;
    st.sc2.lifetime = 1.0f;
    st.sc2.size3 = {0.4f, 0.3f, 0.1f};
    st.sc2.yawDeg = k.ribYaw;
    st.sc2.pitchDeg = k.ribPitch;
    st.sc2.splineYawDeg = k.sribYaw;
    st.sc2.splinePitchDeg = k.sribPitch;
    st.sc2.velocityBaseFactor = k.baseFactor;
    st.sc2.velocityEndFactor = k.endFactor;
    st.sc2.splineNodeTransform = Matrix44f::identity();
    st.sc2.splineNodeTransform.data[3][0] = k.nodeTranslate.x;
    st.sc2.splineNodeTransform.data[3][1] = k.nodeTranslate.y;
    st.sc2.splineNodeTransform.data[3][2] = k.nodeTranslate.z;
    st.sc2.waveAmp[WaveChannel::Yaw] = k.amp;
    st.sc2.waveFreq[WaveChannel::Yaw] = k.freq;
    st.sc2.splineWaveAmp[SplineWaveChannel::Yaw] = k.amp;
    st.sc2.splineWaveFreq[SplineWaveChannel::Yaw] = k.freq;
    st.sc2.overlayPhase = k.phase;
    ForecastRequest request;
    request.splineAge = k.age;
    request.cones = request.coneGrid = cones;
    RibbonForecast f;
    REQUIRE(ForecastSc2(desc, [&](usize, i32) { return st; }, request, {}, f));
    REQUIRE(!f.splines.empty());
    return f;
}

/// RIBBON_RE §3.4's control points, the algebra written out: a yaw wave
/// replaces its value.
void Algebra(const SplineCase& k, Vector3f (&p)[4]) {
    namespace vs = renderer::sc2::vs;
    const f32 ribYaw = k.yawWave ? renderer::sc2::SampleWave(k.yawWave, k.freq * k.age + k.phase, k.amp) : k.ribYaw;
    const f32 sribYaw =
        k.endYawWave ? renderer::sc2::SampleWave(k.endYawWave, k.freq * k.age + k.phase, k.amp) : k.sribYaw;
    const vs::Mat3 rRib = sc2::YawPitchBasis(ribYaw, k.ribPitch, k.swap);
    const vs::Mat3 rSrib = sc2::YawPitchBasis(sribYaw, k.sribPitch, k.swap);
    const f32 age2 = k.age * k.age;
    const Vector3f sag{k.gravity.x * age2, k.gravity.y * age2, k.gravity.z * age2};
    p[0] = k.emissionOffset + sag;
    p[1] = vs::Scale(vs::MulVecMat3(k.emissionVector, rRib), k.baseFactor) + sag;
    p[2] = vs::Scale(vs::MulVecMat3(k.endTangent, rSrib), k.endFactor) + k.nodeTranslate + sag;
    p[3] = vs::MulVecMat3(k.endOffset, rSrib) + k.nodeTranslate + sag;
}

} // namespace

TEST_CASE("X8c: the spline's control points are RIBBON_RE 3.4's, in o9's cases and with waves", "[ribbon][x8c]") {
    const auto close = [](const Vector3f& got, const Vector3f& want) {
        return (got - want).length() <= 3e-4f * (std::max)(1.0f, want.length());
    };
    // o9's own cases, as the 4.8 client laid them (one call: our sag is the
    // age's, not retail's sum, a recorded deviation).
    u32 replayed = 0;
#ifdef WDX_SC2_RIBBON_GOLDEN_DIR
    const fs::path path = fs::path(WDX_SC2_RIBBON_GOLDEN_DIR) / "o9_spline.json";
    if (fs::exists(path)) {
        const auto doc = wdx_golden::Load(path.string());
        const auto& cases = (*doc)["cases"];
        const auto vec3 = [](const wdx_golden::Value& a) { return Vector3f{a[0].F(), a[1].F(), a[2].F()}; };
        for (std::size_t i = 0; i < cases.Size(); ++i) {
            const auto& in = cases[i]["in"];
            const auto& out = cases[i]["out"];
            if (in["calls"].I() != 1)
                continue;
            INFO("o9 case " << i);
            SplineCase k;
            k.emissionOffset = vec3(in["emissionOffset"]);
            k.emissionVector = vec3(in["emissionVector"]);
            k.endTangent = vec3(in["endTangent"]);
            k.endOffset = vec3(in["endOffset"]);
            k.ribYaw = in["ribYaw"].F();
            k.ribPitch = in["ribPitch"].F();
            k.sribYaw = in["sribYaw"].F();
            k.sribPitch = in["sribPitch"].F();
            k.baseFactor = in["velBaseFactor"].F();
            k.endFactor = in["velEndFactor"].F();
            k.swap = in["swap"].I() != 0;
            k.gravity = vec3(in["gravity"]);
            k.nodeTranslate = vec3(in["nodeTranslate"]);
            k.age = in["age"].F();
            const RibbonForecast f = SplineForecast(k);
            const auto& cp = out["cp"];
            for (int c = 0; c < 4; ++c) {
                INFO("C" << c);
                CHECK(close(f.splines[0].p[c], Vector3f{cp[c * 3].F(), cp[c * 3 + 1].F(), cp[c * 3 + 2].F()}));
            }
            // The runtime lays 32; a case recorded at another count has its
            // control points compared alone.
            const auto& samples = out["samples"];
            if (samples.Size() == f.splines[0].samples.size())
                for (std::size_t j = 0; j < samples.Size(); ++j)
                    CHECK(close(f.splines[0].samples[j], vec3(samples[j])));
            ++replayed;
        }
    }
#endif
    INFO(replayed << " o9 cases replayed");
    CHECK(replayed > 0);
    // Waves: a sine on the start's yaw, a cosine on the end's, each replacing
    // its value at the curve's age.
    SplineCase start;
    start.ribYaw = 40.0f;
    start.ribPitch = 15.0f;
    start.sribPitch = -10.0f;
    start.yawWave = 1;
    start.amp = 25.0f;
    start.freq = 3.0f;
    start.phase = 0.4f;
    start.age = 0.7f;
    start.nodeTranslate = {1, 2, 3};
    start.baseFactor = 1.5f;
    start.endFactor = 0.5f;
    SplineCase end = start;
    end.yawWave = 0;
    end.endYawWave = 2;
    end.swap = true;
    for (const SplineCase& k : {start, end}) {
        Vector3f want[4];
        Algebra(k, want);
        const RibbonForecast f = SplineForecast(k);
        for (int c = 0; c < 4; ++c) {
            INFO("wave case, C" << c);
            CHECK(close(f.splines[0].p[c], want[c]));
        }
    }
}

TEST_CASE("X8c: a spline sways by its middle, its ends pinned", "[ribbon][x8c]") {
    // Two instants of a curve from (0,0,0) to (4,0,0) whose middle swings 1.
    const std::vector<std::vector<Vector3f>> sweep = {
        {{4, 0, 0}, {2, 0.5f, 0}, {0, 0, 0}},
        {{4, 0, 0}, {2, -0.5f, 0}, {0, 0, 0}},
    };
    CHECK(edit::MeasureSweep(sweep).sway == 0.0f);
    CHECK(std::abs(edit::MeasureSplineSweep(sweep).sway - 1.0f) < 1e-5f);
    CHECK(std::abs(edit::MeasureSplineSweep(sweep).reach - 4.0f) < 1e-5f);
}

TEST_CASE("X8c: a cone spans its wave's amplitude about 0, the value the wave replaces", "[ribbon][x8c]") {
    const auto close = [](const Vector3f& got, const Vector3f& want) {
        return (got - want).length() <= 3e-4f * (std::max)(1.0f, want.length());
    };
    // Each yaw's value is far from 0, so a cone about it misses the curve.
    SplineCase start;
    start.ribYaw = 40.0f;
    start.ribPitch = 15.0f;
    start.sribYaw = 30.0f;
    start.sribPitch = -10.0f;
    start.yawWave = 1;
    start.amp = 25.0f;
    start.freq = 3.0f;
    start.age = 0.7f;
    start.nodeTranslate = {1, 2, 3};
    SplineCase end = start;
    end.yawWave = 0;
    end.endYawWave = 2;
    for (const SplineCase& k : {start, end}) {
        const RibbonForecast f = SplineForecast(k, true);
        const bool atStart = k.yawWave != 0;
        // The grid's middle column runs the yaw from -amplitude to +; the
        // pitch, which no wave turns, keeps its value.
        for (const auto [yaw, cell] : {std::pair{-25.0f, 10}, std::pair{0.0f, 220}, std::pair{25.0f, 430}}) {
            SplineCase still = k;
            still.yawWave = still.endYawWave = 0;
            (atStart ? still.ribYaw : still.sribYaw) = yaw;
            Vector3f want[4];
            Algebra(still, want);
            INFO((atStart ? "start" : "end") << " cone at yaw " << yaw);
            REQUIRE(f.cones[atStart ? 0 : 1].grid.size() == 441);
            CHECK(close(f.cones[atStart ? 0 : 1].grid[cell], want[atStart ? 1 : 2]));
            if (!atStart)
                CHECK(close(f.cones[2].grid[cell], want[3]));
            // Yaw +'s handle reaches the same point at the amplitude.
            if (yaw > 0.0f)
                CHECK(close(f.cones[atStart ? 0 : 1].reach[1][5], want[atStart ? 1 : 2]));
        }
    }
}
