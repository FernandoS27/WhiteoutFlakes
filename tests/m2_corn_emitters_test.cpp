// G0 (M2_CORN_EMITTER_DESIGN.md §11): the WoW emitter -> CORN crossing, pure.
//
// The CFX text layer's formats, the bundles the writer spells for hand-built
// emitters (exact, against goldens in tests/data/m2_corn/), the planner's
// refusals and sharing, and the lane plan — none of it runs cornsyrup.
//
// Goldens change only through WDX_REGEN_CORN_GOLDENS=1, and the diff is read.

#include <catch2/catch_test_macros.hpp>

#include "export/cfx_text.h"
#include "export/linear_light.h"
#include "export/m2_corn_emitters.h"
#include "export/m2_corn_lanes.h"
#include "export/m2_corn_writer.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace wem = ::whiteout::models::wem;
namespace cross = ::whiteout::models::cross;

using namespace whiteout::flakes;
using PF = ::whiteout::m2::ParticleFlag;

namespace {

// ---------------------------------------------------------------------------
// Documents
// ---------------------------------------------------------------------------

u32 Flag(PF f) {
    return static_cast<u32>(f);
}

/// A plain emitter: a 0.6 x 0.4 yard plane (staged: x100), 10 a second,
/// 1.2 s, speed 2, one texture, a 2x2 sheet.
wem::M2ParticleEmitterPayload PlaneEmitter() {
    wem::M2ParticleEmitterPayload m;
    m.emitterType = 1;
    m.texture = 0;
    m.blend = 4;
    m.rows = 2;
    m.columns = 2;
    m.speed = 200.0f;
    m.speedVariation = 0.1f;
    m.verticalRange = 0.35f;
    m.horizontalRange = 3.1416f;
    m.gravity = {0.0f, 0.0f, -80.0f};
    m.lifespan = 1.2f;
    m.lifespanVariation = 0.0f;
    m.emissionRate = 10.0f;
    m.width = 60.0f;
    m.length = 40.0f;
    m.colorTimes = {0.0f, 0.5f, 1.0f};
    m.colors = {{1.0f, 0.5f, 0.25f}, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    m.alphaTimes = {0.0f, 0.5f, 1.0f};
    m.alphas = {0.0f, 1.0f, 0.0f};
    m.scaleTimes = {0.0f};
    m.scales = {{30.0f, 30.0f}};
    m.headCellTimes = {0.0f, 0.5f, 0.5f, 1.0f};
    m.headCells = {0, 1, 2, 3};
    m.twinkleScale = {1.0f, 1.0f};
    m.twinklePercent = 1.0f;
    return m;
}

struct Doc {
    wem::Document document;

    Doc() {
        document.declare(wem::ProfileId::Wc3Reforged);
        document.textures.resize(2);
        document.models.emplace_back();
    }

    u32 AddEmitter(const std::string& name, const wem::M2ParticleEmitterPayload& payload) {
        wem::Node node;
        node.name = name;
        node.kind = wem::NodeKind::M2ParticleEmitter;
        node.resetPayloadForKind();
        node.payload = payload;
        const u32 index = static_cast<u32>(document.models[0].nodes.size());
        document.models[0].nodes.add(std::move(node));
        return index;
    }

    u32 AddClip(const std::string& name, f32 duration, bool global = false) {
        wem::Clip& clip = document.clips.emplace_back();
        clip.name = name;
        clip.model = 0;
        clip.duration = duration;
        clip.containers.emplace_back();
        if (global) {
            clip.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
        }
        return static_cast<u32>(document.clips.size() - 1);
    }

    /// A channel on @p node: an `M2ParticleProperty`, or `enabled` (Visibility).
    u32 AddChannel(u32 node, M2CornTrack track) {
        wem::AnimChannel channel;
        channel.id = document.models[0].animChannels.nextFreeId();
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = node;
        if (track == M2CornTrack::Enabled) {
            channel.target.channel = wem::Channel::Visibility;
            channel.valueType = wem::geom::AttrType::F32;
        } else {
            channel.target.channel = wem::Channel::EmitterProperty;
            channel.target.sub = wem::EmitterPropertySub(static_cast<u32>(track));
            channel.valueType = track == M2CornTrack::Gravity ? wem::geom::AttrType::F32x3
                                                               : wem::geom::AttrType::F32;
        }
        return document.models[0].animChannels.add(channel);
    }

    void Key(u32 clip, u32 channel, wem::Interpolation interp, std::vector<f32> times,
             std::vector<f32> values) {
        wem::SubTrack sub;
        sub.channel = channel;
        sub.interp = interp;
        sub.times = std::move(times);
        const auto* bytes = reinterpret_cast<const u8*>(values.data());
        sub.values.assign(bytes, bytes + values.size() * sizeof(f32));
        document.clips[clip].containers[0].subTracks.push_back(std::move(sub));
    }
};

M2CornOptions Options() {
    M2CornOptions options;
    options.texturePath = [](u32 texture) { return "test_fx/texture" + std::to_string(texture) + ".dds"; };
    return options;
}

// ---------------------------------------------------------------------------
// Goldens
// ---------------------------------------------------------------------------

fs::path GoldenDir(const std::string& name) {
    return fs::path(WDX_M2_CORN_GOLDENS) / name;
}

/// A golden as the writer spells it: a checkout with `core.autocrlf` hands
/// the file back with CRLF line ends, and the writer writes LF.
std::string ReadFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    std::string text = s.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

void CheckGolden(const std::string& name, const std::vector<std::pair<std::string, std::string>>& files) {
    const fs::path dir = GoldenDir(name);
    if (std::getenv("WDX_REGEN_CORN_GOLDENS") != nullptr) {
        std::error_code ec;
        fs::create_directories(dir, ec);
        for (const auto& [file, text] : files) {
            std::ofstream out(dir / file, std::ios::binary);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
        WARN("regenerated goldens in " << dir.string());
        return;
    }
    for (const auto& [file, text] : files) {
        INFO(name << "/" << file);
        const std::string golden = ReadFile(dir / file);
        REQUIRE_FALSE(golden.empty());
        CHECK(text == golden);
    }
}

const CfxBundle& OnlyBundle(const M2CornPlan& plan) {
    REQUIRE(plan.bundles.size() == 1);
    return plan.bundles[0];
}

std::string FileOf(const CfxBundle& bundle, const std::string& name) {
    for (const auto& [file, text] : bundle.files)
        if (file == name)
            return text;
    return {};
}

} // namespace

// ===========================================================================
// P1b: the CFX text layer
// ===========================================================================

TEST_CASE("a float is written as the shortest decimal that reads back exactly", "[corn][cfx]") {
    CHECK(CfxFloat(0.1f) == "0.1");
    CHECK(CfxFloat(1.0f) == "1.0");
    CHECK(CfxFloat(-2.0f) == "-2.0");
    CHECK(CfxFloat(1e-7f) == "1e-07");
    CHECK(CfxFloat(-0.0f) == "-0.0");
    CHECK(CfxFloat(std::numeric_limits<f32>::infinity()) == "inf");
    CHECK(CfxFloat(-std::numeric_limits<f32>::infinity()) == "-inf");
    // Every bit pattern of a spread comes back through strtof, as cornsyrup's
    // own parse does (§15, P0.1).
    u32 x = 0x2545F491u;
    for (int k = 0; k < 20000; ++k) {
        x = x * 1664525u + 1013904223u;
        const f32 v = std::bit_cast<f32>(x & 0xFF7FFFFFu);
        if (!std::isfinite(v))
            continue;
        const std::string text = CfxFloat(v);
        INFO(text);
        CHECK(std::bit_cast<u32>(std::strtof(text.c_str(), nullptr)) == std::bit_cast<u32>(v));
    }
}

TEST_CASE("an identifier is ASCII behind its prefix and never a reserved word", "[corn][cfx]") {
    CHECK(CfxIdent("w_", "Fire Glow#2") == "w_Fire_Glow_2");
    CHECK(CfxIdent("p_", "raw") == "p_raw");
    CHECK(CfxReserved("raw"));
    CHECK(CfxReserved("transmute"));
    CHECK(CfxReserved("scene"));
    CHECK(CfxReserved("Wc3"));
    CHECK(CfxReserved("v12"));
    CHECK_FALSE(CfxReserved("v"));
    CHECK_FALSE(CfxReserved("w_raw"));
    // With no prefix a reserved or numeric name still gets one.
    CHECK(CfxIdent("", "raw") == "w_raw");
    CHECK(CfxIdent("", "9lives") == "w_9lives");
    CHECK(CfxIdent("", "v7") == "w_v7");
}

TEST_CASE("a lifetime track is keyed where the client's key finder reads it", "[corn][cfx]") {
    // Two keys span the life whatever their times.
    auto keys = CfxLifetimeKeys({0.2f, 0.7f}, {{1.0f}, {3.0f}});
    REQUIRE(keys.size() == 2);
    CHECK(keys[0].time == 0.0f);
    CHECK(keys[1].time == 1.0f);
    // Three split at the middle key, the ends at 0 and 1.
    keys = CfxLifetimeKeys({0.1f, 0.3f, 0.9f}, {{0.0f}, {1.0f}, {2.0f}});
    REQUIRE(keys.size() == 3);
    CHECK(keys[0].time == 0.0f);
    CHECK(keys[1].time == 0.3f);
    CHECK(keys[2].time == 1.0f);
    // More: at their times, the lines past the ends extended to 0 and 1.
    keys = CfxLifetimeKeys({0.2f, 0.4f, 0.6f, 0.8f, 0.9f},
                           {{2.0f}, {4.0f}, {6.0f}, {8.0f}, {9.0f}});
    REQUIRE(keys.size() == 7);
    CHECK(keys[0].time == 0.0f);
    CHECK(std::fabs(keys[0].values[0] - 0.0f) < 1e-5f);
    CHECK(keys[6].time == 1.0f);
    CHECK(std::fabs(keys[6].values[0] - 10.0f) < 1e-5f);
    // A key on the one before it moves up by one ulp: times rise strictly.
    keys = CfxLifetimeKeys({0.0f, 0.5f, 0.5f, 1.0f}, {{0.0f}, {1.0f}, {2.0f}, {3.0f}});
    REQUIRE(keys.size() == 4);
    CHECK(keys[2].time > keys[1].time);
    CHECK(keys[2].time == std::nextafter(0.5f, 1.0f));
}

TEST_CASE("a bundle's hash is of its files, in any order", "[corn][cfx]") {
    const u64 a = ContentHash({{"code.cfx", "x"}, {"effect.cfx", "y"}});
    const u64 b = ContentHash({{"effect.cfx", "y"}, {"code.cfx", "x"}});
    const u64 c = ContentHash({{"code.cfx", "x"}, {"effect.cfx", "z"}});
    const u64 d = ContentHash({{"code.cfx", "xe"}, {"ffect.cfx", "y"}});
    CHECK(a == b);
    CHECK(a != c);
    CHECK(a != d);
}

TEST_CASE("a cell curve's floor is the reader's cell at every t", "[corn][cfx]") {
    // Evaluated the way PopcornFX's Linear curve evaluates: the key pair about
    // a change is one step (or ulp) wide, so no t lands between.
    const auto evaluate = [](const std::vector<CfxCurveKey>& keys, f32 t) {
        if (t <= keys.front().time)
            return keys.front().values[0];
        for (std::size_t k = 1; k < keys.size(); ++k) {
            if (t <= keys[k].time) {
                const f32 span = keys[k].time - keys[k - 1].time;
                const f32 f = (t - keys[k - 1].time) / span;
                return keys[k - 1].values[0] + (keys[k].values[0] - keys[k - 1].values[0]) * f;
            }
        }
        return keys.back().values[0];
    };
    std::vector<wem::M2ParticleEmitterPayload> cases;
    wem::M2ParticleEmitterPayload e = PlaneEmitter(); // simple: 0 1 | 2 3
    cases.push_back(e);
    e.headCellTimes = {0.0f, 0.5f, 0.5f, 1.0f};
    e.headCells = {0, 7, 8, 16};
    cases.push_back(e);
    e.lifespanVariation = 0.2f; // general
    cases.push_back(e);
    e.headCellTimes = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    e.headCells = {0, 4, 12, 30, 63};
    cases.push_back(e);
    e.headCellTimes = {0.0f, 1.0f};
    e.headCells = {9, 3};
    cases.push_back(e);
    for (std::size_t c = 0; c < cases.size(); ++c) {
        const cross::M2CellReader reader = cross::M2CellReader::Head(cases[c]);
        const std::vector<CfxCurveKey> keys = M2CornCellCurve(reader);
        for (int k = 0; k <= 10000; ++k) {
            f32 t = static_cast<f32>(k) / 10000.0f;
            if (reader.simple())
                t = std::floor(t * 65536.0f) / 65536.0f;
            INFO("case " << c << " t " << t);
            REQUIRE(static_cast<i32>(std::floor(evaluate(keys, t))) == reader.at(t));
        }
    }
}

// ===========================================================================
// P1d: the planner and the writer
// ===========================================================================

TEST_CASE("a world-space plane with a simple step cell track writes its golden", "[corn][writer]") {
    Doc doc;
    doc.AddEmitter("Fire Glow", PlaneEmitter());
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    CHECK(plan.refused == 0u);
    const CfxBundle& bundle = OnlyBundle(plan);
    CHECK(bundle.name == "fire_glow");
    REQUIRE(bundle.textures.size() == 1);
    CHECK(bundle.textures[0].documentTexture == 0u);
    CheckGolden("plane_world", bundle.files);
    // The cells walk the simple path: 16.16 steps.
    CHECK(FileOf(bundle, "code.cfx").find("wow.cell_time(w_t, 1.0)") != std::string::npos);
    // Planning twice spells the same bytes.
    const M2CornPlan again = PlanM2CornEmitters(doc.document, Options());
    CHECK(again.bundles[0].files == bundle.files);
    CHECK(again.bundles[0].contentHash == bundle.contentHash);
}

TEST_CASE("a model-space sphere that spins writes its golden", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.emitterType = 2;
    e.flags = Flag(PF::WorldSpace) | Flag(PF::NegateSpinRandom);
    e.width = 10.0f;
    e.length = 50.0f;
    e.spin = 2.0f;
    e.spinVariation = 0.5f;
    e.baseSpin = 1.0f;
    e.baseSpinVariation = 3.1416f;
    e.lifespanVariation = 0.3f; // general cell path
    e.scaleVariation = {0.25f, 0.0f};
    Doc doc;
    doc.AddEmitter("orb", e);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const CfxBundle& bundle = OnlyBundle(plan);
    CheckGolden("sphere_model_spin", bundle.files);
    const std::string code = FileOf(bundle, "code.cfx");
    CHECK(code.find("wow.now_to_world(w_p1)") != std::string::npos);
    // Staged lengths in sim units (÷ 100), rounded as a division rounds.
    CHECK(code.find("wow.sphere_radius(0.1, 0.5)") != std::string::npos);
    CHECK(code.find("\"Rotation\" -> Rotation;") != std::string::npos);
    CHECK(code.find("wow.cell_time(w_t, 0.0)") != std::string::npos);
}

TEST_CASE("a tight imploding sphere with the motion options writes its golden", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.emitterType = 2;
    e.flags = Flag(PF::ImplosionFilter) | Flag(PF::FollowPosition) | Flag(PF::InheritVelocity);
    e.width = 50.0f;
    e.length = 50.0f;
    e.speed = -100.0f;
    e.emissionRate = 6.0f;
    e.lifespan = 1.0f;
    e.zSource = 30.0f;
    e.followSpeed2 = 200.0f;
    e.followScale2 = 1.0f;
    e.inheritVelocityScale = 0.5f;
    e.twinklePercent = 0.7f;
    e.twinkleScale = {0.5f, 1.5f};
    e.twinkleSpeed = 8.0f;
    Doc doc;
    doc.AddEmitter("drake", e);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const CfxBundle& bundle = OnlyBundle(plan);
    CheckGolden("sphere_tight_motion", bundle.files);
    const std::string code = FileOf(bundle, "code.cfx");
    // The client's pool, `(int)(6 * 1.15 * 1)`, as six slots of the ring.
    CHECK(code.find("let w_free : f32 = 6.0 - w_alive;") != std::string::npos);
    CHECK(code.find("self.kill(dot(w_disp, w_rel) > 0.0);") != std::string::npos);
    CHECK(code.find("wow.aim_from(w_local, w_zs)") != std::string::npos);
    CHECK(code.find("wow.follow_factor(w_tr, 0.5, 0.0)") != std::string::npos);
    CHECK(code.find("wow.twinkle_time(w_tsd, w_age1, 8.0)") != std::string::npos);
}

TEST_CASE("a velocity-oriented head with a tail writes its golden", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.flags = Flag(PF::HeadStyle) | Flag(PF::TailStyle) | Flag(PF::VelocityOrient) | Flag(PF::ClampTailToAge);
    e.tailLength = 0.5f;
    e.tailCellTimes = {0.0f, 1.0f};
    e.tailCells = {3, 0};
    Doc doc;
    doc.AddEmitter("streak", e);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    CHECK(plan.refused == 0u);
    const CfxBundle& bundle = OnlyBundle(plan);
    CheckGolden("plane_velocity_tail", bundle.files);
    const std::string code = FileOf(bundle, "code.cfx");
    CHECK(code.find("Renderers = [&w_head, &w_still, &w_tail, &w_stub];") != std::string::npos);
    CHECK(code.find("min(0.5, w_age1)") != std::string::npos);
}

TEST_CASE("a spline emitter writes its golden", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.emitterType = 3;
    e.splinePoints = {{0.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f}, {100.0f, 100.0f, 50.0f}};
    e.width = 0.0f;
    e.length = 100.0f;
    Doc doc;
    doc.AddEmitter("vine", e);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    CHECK(plan.refused == 0u);
    const CfxBundle& bundle = OnlyBundle(plan);
    CheckGolden("spline", bundle.files);
    CHECK(FileOf(bundle, "code.cfx").find("wow.spline_dir(w_tan, 0.35, 3.1416)") != std::string::npos);
}

TEST_CASE("a baked sheet's variants are drawn per particle into its base cell", "[corn][writer]") {
    // What the multi-texture bake leaves: a 4x4 grid of four variants of four
    // frames, the head's cells walking the first.
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.rows = 4;
    e.columns = 4;
    e.headCellTimes = {0.0f, 1.0f};
    e.headCells = {0, 3};
    Doc doc;
    const u32 node = doc.AddEmitter("orbs", e);
    doc.document.models[0].nodes.nodes[node].native.set("m2CornVariants", 4);
    doc.document.models[0].nodes.nodes[node].native.set("m2CornVariantStride", 4);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const std::string code = FileOf(OnlyBundle(plan), "code.cfx");
    CHECK(code.find("w_base = w_basecell + min(floor(w_vd * 4.0), 3.0) * 4.0;") != std::string::npos);
    CHECK(code.find("wow.cell_index(w_cv, w_b as i32, 15)") != std::string::npos);
}

TEST_CASE("an alpha-keyed particle whose map was keyed draws unblended at full alpha", "[corn][writer]") {
    // The client discards texture alpha under 128/255 and draws the quad
    // unblended; with the key in the texture's alpha, AlphaBlend at alpha 1 is
    // the same picture.
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.blend = 1;
    Doc keyed;
    const u32 node = keyed.AddEmitter("key", e);
    keyed.document.models[0].nodes.nodes[node].native.set("m2CornAlphaKeyed", 1);
    const M2CornPlan plan = PlanM2CornEmitters(keyed.document, Options());
    const CfxBundle& bundle = OnlyBundle(plan);
    CHECK(FileOf(bundle, "renderers.cfx").find("Transparent.Type = AlphaBlend;") != std::string::npos);
    CHECK(FileOf(bundle, "code.cfx").find("Color = #f32x4(w_rgb.x, w_rgb.y, w_rgb.z, 1.0);") != std::string::npos);
    bool noted = false;
    for (const auto& d : plan.diagnostics.all())
        noted = noted || d.message.find("not keyed") != std::string::npos;
    CHECK_FALSE(noted);

    // Unkeyed, it blends by its curve and says so.
    Doc plain;
    plain.AddEmitter("key", e);
    const M2CornPlan blended = PlanM2CornEmitters(plain.document, Options());
    CHECK(FileOf(OnlyBundle(blended), "code.cfx").find("w_al") != std::string::npos);
    bool said = false;
    for (const auto& d : blended.diagnostics.all())
        said = said || d.message.find("not keyed") != std::string::npos;
    CHECK(said);
}

TEST_CASE("each WoW blend draws with PopcornFX's own", "[corn][writer]") {
    // 3 adds its colour alone and 7 adds it over a dimmed background, neither
    // weighing it by the alpha; 4 is Additive, the default, which does.
    const auto typeOf = [](u32 blend) {
        wem::M2ParticleEmitterPayload e = PlaneEmitter();
        e.blend = blend;
        Doc doc;
        doc.AddEmitter("glow", e);
        const std::string text = FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "renderers.cfx");
        const std::string key = "Transparent.Type = ";
        const std::size_t at = text.find(key);
        return at == std::string::npos
                   ? std::string()
                   : text.substr(at + key.size(), text.find(';', at) - at - key.size());
    };
    CHECK(typeOf(2) == "AlphaBlend");
    CHECK(typeOf(3) == "AdditiveNoAlpha");
    CHECK(typeOf(4).empty());
    CHECK(typeOf(7) == "PremultipliedAlpha");
}

TEST_CASE("a spinning XY quad writes its golden", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.flags = Flag(PF::XYQuad);
    e.spin = 1.0f;
    Doc doc;
    doc.AddEmitter("ring", e);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const CfxBundle& bundle = OnlyBundle(plan);
    CheckGolden("plane_xy_spin", bundle.files);
    CHECK(FileOf(bundle, "renderers.cfx").find("BillboardingMode = PlaneAligned;") != std::string::npos);
    CHECK(FileOf(bundle, "code.cfx").find("wow.xy_up(w_qx, w_qy, w_ang)") != std::string::npos);
}

TEST_CASE("a lit particle takes Warcraft III's lighting through the game's flat normal and ORM",
          "[corn][writer]") {
    // 12.1 lights a particle unless flag 0x1 (which the multi-texture bake
    // sets) or blend 5 or 6 says not (M2_FLAGS_RE.md §5.1d).
    const auto plan = [](const wem::M2ParticleEmitterPayload& e) {
        Doc doc;
        doc.AddEmitter("lit", e);
        return PlanM2CornEmitters(doc.document, Options());
    };
    const M2CornPlan lit = plan(PlaneEmitter());
    const std::string renderers = FileOf(OnlyBundle(lit), "renderers.cfx");
    CHECK(renderers.find("Lit = true;") != std::string::npos);
    // Named from the `war3.w3mod` root, as the game stores them (`war3.w3mod:_hd.w3mod:textures\...`).
    CHECK(renderers.find("Lit.NormalMap = \"_hd.w3mod/textures/normal.dds\";") != std::string::npos);
    CHECK(renderers.find("Lit.SpecularMap = \"_hd.w3mod/textures/orm.dds\";") != std::string::npos);
    CHECK(OnlyBundle(lit).generated.empty());

    wem::M2ParticleEmitterPayload unlit = PlaneEmitter();
    unlit.flags = Flag(PF::Unlit);
    CHECK(FileOf(OnlyBundle(plan(unlit)), "renderers.cfx").find("Lit") == std::string::npos);
    CHECK(OnlyBundle(plan(unlit)).generated.empty());
    wem::M2ParticleEmitterPayload mod = PlaneEmitter();
    mod.blend = 5;
    CHECK(FileOf(OnlyBundle(plan(mod)), "renderers.cfx").find("Lit") == std::string::npos);
}

TEST_CASE("a model whose particles are soft fades them at their mean half size", "[corn][writer]") {
    // Model flag 0x1000; 12.1's length is the half-extents' geometric mean,
    // clamped to [0.01, 2.5] yards: here 0.3.
    Doc soft;
    soft.AddEmitter("soft", PlaneEmitter());
    wem::ProfileMaterialSet set;
    set.profile = wem::ProfileId::Wow;
    set.native.set("globalFlags", 0x1000);
    soft.document.models[0].profileSets.push_back(set);
    const std::string renderers =
        FileOf(OnlyBundle(PlanM2CornEmitters(soft.document, Options())), "renderers.cfx");
    CHECK(renderers.find("SoftParticles = true;") != std::string::npos);
    CHECK(renderers.find("SoftParticles.SoftnessDistance = 0.3;") != std::string::npos);

    Doc hard;
    hard.AddEmitter("hard", PlaneEmitter());
    CHECK(FileOf(OnlyBundle(PlanM2CornEmitters(hard.document, Options())), "renderers.cfx")
              .find("SoftParticles") == std::string::npos);
}

TEST_CASE("the camera fade takes the opacity, and a premultiplied quad's colour too", "[corn][writer]") {
    Doc doc;
    doc.AddEmitter("add", PlaneEmitter());
    const std::string code = FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "code.cfx");
    CHECK(code.find("let w_cf : f32 = wow.camera_fade(w_cp);") != std::string::npos);
    CHECK(code.find("Color = #f32x4(w_rgb.x, w_rgb.y, w_rgb.z, w_alf);") != std::string::npos);

    wem::M2ParticleEmitterPayload premul = PlaneEmitter();
    premul.blend = 7;
    Doc pdoc;
    pdoc.AddEmitter("premul", premul);
    const std::string pcode = FileOf(OnlyBundle(PlanM2CornEmitters(pdoc.document, Options())), "code.cfx");
    CHECK(pcode.find("let w_rgbf : f32x3 = w_rgb * w_cf.xxx;") != std::string::npos);
    CHECK(pcode.find("Color = #f32x4(w_rgbf.x, w_rgbf.y, w_rgbf.z, w_alf);") != std::string::npos);
}

TEST_CASE("an alpha cutoff is drawn by AlphaRemap over a cursor bound per particle", "[corn][writer]") {
    wem::M2ParticleEmitterPayload cut = PlaneEmitter();
    cut.alphaCutoffTimes = {0.0f, 1.0f};
    cut.alphaCutoffs = {0.0f, 0.5f};
    Doc doc;
    doc.AddEmitter("cut", cut);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const CfxBundle& bundle = OnlyBundle(plan);
    const std::string renderers = FileOf(bundle, "renderers.cfx");
    CHECK(renderers.find("AlphaRemap = true;") != std::string::npos);
    CHECK(renderers.find("AlphaRemap.AlphaMap = \"textures/wow_alpha_cutoff.dds\";") != std::string::npos);
    const std::string code = FileOf(bundle, "code.cfx");
    CHECK(code.find("w_cursor = w_cut * w_alf;") != std::string::npos);
    CHECK(code.find("\"w_cursor\" -> Cursor;") != std::string::npos);
    CHECK(std::find(bundle.generated.begin(), bundle.generated.end(), CornGeneratedTexture::CutoffLut) !=
          bundle.generated.end());
}

TEST_CASE("a restated particle's colour goes out as light", "[corn][writer]") {
    // What fades a colour comes before the power, and only an add's alpha is light.
    const auto codeOf = [](u32 blend, i64 light, bool cuts, i64 fade = 0) {
        wem::M2ParticleEmitterPayload e = PlaneEmitter();
        e.blend = blend;
        if (cuts) {
            e.alphaCutoffTimes = {0.0f, 1.0f};
            e.alphaCutoffs = {0.0f, 0.5f};
        }
        Doc doc;
        const u32 node = doc.AddEmitter("glow", e);
        doc.document.models[0].nodes.nodes[node].native.set(kM2CornLightNative, light);
        if (fade > 0)
            doc.document.models[0].nodes.nodes[node].native.set(kM2CornFadeNative, fade);
        return FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "code.cfx");
    };
    const std::string cover = codeOf(2, 2200, true);
    CHECK(cover.find("let w_rgbl : f32x3 = wow.light(w_rgb, 2.2);") != std::string::npos);
    CHECK(cover.find("Color = #f32x4(w_rgbl.x, w_rgbl.y, w_rgbl.z, w_alf);") != std::string::npos);
    CHECK(cover.find("w_cursor = w_cut * w_alf;") != std::string::npos);
    const std::string add = codeOf(4, 1400, true);
    CHECK(add.find("let w_all : f32 = wow.light_alpha(w_alf, 1.4);") != std::string::npos);
    CHECK(add.find("Color = #f32x4(w_rgbl.x, w_rgbl.y, w_rgbl.z, w_all);") != std::string::npos);
    CHECK(add.find("w_cursor = wow.light_alpha(w_cut, 1.4) * w_all;") != std::string::npos);
    const std::string both = codeOf(7, 1800, false);
    CHECK(both.find("let w_rgbl : f32x3 = wow.light(w_rgbf, 1.8);") != std::string::npos);
    CHECK(both.find("Color = #f32x4(w_rgbl.x, w_rgbl.y, w_rgbl.z, w_alf);") != std::string::npos);
    // A pile's light takes the camera fade by a power of its own; what covers, as it is.
    const std::string pile = codeOf(4, 1400, false, 1200);
    CHECK(pile.find("let w_cfl : f32 = wow.light_alpha(w_cf, 1.2);") != std::string::npos);
    CHECK(pile.find("let w_alf : f32 = w_al * w_cfl;") != std::string::npos);
    const std::string cloud = codeOf(7, 1800, false, 1200);
    CHECK(cloud.find("let w_rgbf : f32x3 = w_rgb * w_cfl.xxx;") != std::string::npos);
    CHECK(cloud.find("let w_alf : f32 = w_al * w_cf;") != std::string::npos);
}

TEST_CASE("a model-space XY quad takes its plane from the emitter's frame", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.flags = Flag(PF::XYQuad) | Flag(PF::WorldSpace) | Flag(PF::VelocityOrient);
    Doc doc;
    doc.AddEmitter("xy", e);
    const std::string code = FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "code.cfx");
    CHECK(code.find("let w_qx0 : f32x3 = wow.now_dir_to_world(#f32x3(1.0, 0.0, 0.0));") != std::string::npos);
    // Turned toward the velocity in the plane, and not on the camera's plane.
    CHECK(code.find("w_xysize = #f32x2(w_hx * w_qk, w_hx * w_qkeep);") != std::string::npos);
    CHECK(code.find("wow.velocity_up") == std::string::npos);
}

TEST_CASE("trail emitters become layers every particle drives", "[corn][writer]") {
    Doc doc;
    doc.AddEmitter("parent", PlaneEmitter());
    M2CornOptions options = Options();
    wem::M2ParticleEmitterPayload trail = PlaneEmitter();
    trail.rows = 1;
    trail.columns = 1;
    trail.headCellTimes.clear();
    trail.headCells.clear();
    options.foreign[{0u, 0u}].trails.push_back({trail, "trail.dds"});
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, options);
    const CfxBundle& bundle = OnlyBundle(plan);
    const std::string effect = FileOf(bundle, "effect.cfx");
    const std::string code = FileOf(bundle, "code.cfx");
    const std::string renderers = FileOf(bundle, "renderers.cfx");
    CHECK(effect.find("&w_particles emits \"__e_Trail0\" -> &w_trail0;") != std::string::npos);
    CHECK(code.find("layer w_trail0") != std::string::npos);
    // cornsyrup keeps a layer's events only beside its `Events` list.
    CHECK(code.find("layer w_particles {\n    properties {\n        Events = [];\n        Renderers = [&w_head];") !=
          std::string::npos);
    CHECK(code.find("event __e_Trail0 {") != std::string::npos);
    CHECK(code.find("__e_Trail0.kick(w_tq0b);") != std::string::npos);
    CHECK(code.find("buildPayloadElement(w_tg0, w_cp, w_cp, 0)") != std::string::npos);
    CHECK(renderers.find("renderer w_t0_w_head : Billboard") != std::string::npos);
    CHECK(renderers.find("Diffuse.DiffuseMap = \"trail.dds\";") != std::string::npos);
    // A fifth is never adopted (`MAX_CHILD_EMITTERS`).
    for (int k = 0; k < 4; ++k)
        options.foreign[{0u, 0u}].trails.push_back({trail, "trail.dds"});
    CHECK(FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, options)), "code.cfx").find("w_trail4") ==
          std::string::npos);
}

TEST_CASE("a model particle draws its MDX through a Mesh renderer", "[corn][writer]") {
    Doc doc;
    doc.AddEmitter("rocks", PlaneEmitter());
    M2CornOptions options = Options();
    options.foreign[{0u, 0u}].particleModelPath = "unit_particle_123.mdx";
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, options);
    const CfxBundle& bundle = OnlyBundle(plan);
    const std::string renderers = FileOf(bundle, "renderers.cfx");
    const std::string code = FileOf(bundle, "code.cfx");
    CHECK(renderers.find("renderer w_model : Mesh") != std::string::npos);
    CHECK(renderers.find("path = \"unit_particle_123.mdx\";") != std::string::npos);
    CHECK(renderers.find("Billboard") == std::string::npos);
    CHECK(code.find("\"w_morient\" -> Orientation;") != std::string::npos);
    CHECK(code.find("\"w_msize\" -> SizeScale;") != std::string::npos);
}

TEST_CASE("a squirting emitter bursts on its rising edge and ignores the view with the flag", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.flags = Flag(PF::Squirt) | Flag(PF::LodIgnoreDistance);
    Doc doc;
    doc.AddEmitter("burst", e);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const std::string code = FileOf(OnlyBundle(plan), "code.cfx");
    CHECK(code.find("wow.squirt_amount(w_rate, w_keye, w_sl)") != std::string::npos);
    CHECK(code.find("wow.emit_amount") == std::string::npos);
    CHECK(code.find("wow.lod") == std::string::npos);
}

TEST_CASE("the blends map as the game draws them", "[corn][writer]") {
    const auto blendOf = [](u32 blend) {
        wem::M2ParticleEmitterPayload e = PlaneEmitter();
        e.blend = blend;
        Doc doc;
        doc.AddEmitter("e", e);
        const std::string renderers = FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())),
                                             "renderers.cfx");
        const std::size_t at = renderers.find("Transparent.Type = ");
        if (at == std::string::npos)
            return std::string("Additive");
        return renderers.substr(at + 19, renderers.find(';', at) - at - 19);
    };
    // BlendAdd (7) is One, InvSrcAlpha: premultiplied, not additive.
    CHECK(blendOf(7) == "PremultipliedAlpha");
    CHECK(blendOf(4) == "Additive");
    CHECK(blendOf(3) == "AdditiveNoAlpha");
    CHECK(blendOf(2) == "AlphaBlend");
    CHECK(blendOf(1) == "AlphaBlend");
}

TEST_CASE("two identical emitters share one bundle", "[corn][writer]") {
    Doc doc;
    doc.AddEmitter("hand_left", PlaneEmitter());
    doc.AddEmitter("hand_right", PlaneEmitter());
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    CHECK(plan.bundles.size() == 1u);
    REQUIRE(plan.nodes.size() == 2u);
    CHECK(plan.nodes[0].bundle == plan.nodes[1].bundle);
    // A different one gets its own, and a clashing name a suffix.
    wem::M2ParticleEmitterPayload other = PlaneEmitter();
    other.emissionRate = 20.0f;
    doc.AddEmitter("hand_left", other);
    const M2CornPlan three = PlanM2CornEmitters(doc.document, Options());
    REQUIRE(three.bundles.size() == 2u);
    CHECK(three.bundles[1].name == "hand_left_2");
}

TEST_CASE("emitters that cannot share a draw call take 12.1's order as their DrawOrder", "[corn][writer]") {
    // The game sorts draw calls by the centres of their boxes, so two calls
    // swap as those pass; DrawOrder pins them, by priority plane and then the
    // first emitter. One sharing a call (texture, blend, lit) keeps its group's.
    Doc doc;
    wem::M2ParticleEmitterPayload top = PlaneEmitter();
    top.priorityPlane = 1;
    doc.AddEmitter("top", top);
    wem::M2ParticleEmitterPayload a = PlaneEmitter();
    a.texture = 1;
    doc.AddEmitter("a", a);
    doc.AddEmitter("base", PlaneEmitter());
    wem::M2ParticleEmitterPayload a2 = a;
    a2.emissionRate = 20.0f;
    doc.AddEmitter("a2", a2);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    REQUIRE(plan.nodes.size() == 4u);
    const auto drawOrder = [&](std::size_t node) {
        const std::string renderers = FileOf(plan.bundles[plan.nodes[node].bundle], "renderers.cfx");
        const std::size_t at = renderers.find("DrawOrder = ");
        return at == std::string::npos ? 0 : std::stoi(renderers.substr(at + 12));
    };
    CHECK(drawOrder(0) == 2);
    CHECK(drawOrder(1) == 0);
    CHECK(drawOrder(2) == 1);
    CHECK(drawOrder(3) == 0);
}

TEST_CASE("a layer that kills keeps the kill bit, and no renderer turns Enabled", "[corn][writer]") {
    // Without `self.metaData` the game's kill does nothing; a computed Enabled
    // has Blizzard's hide task write past a page's vertices.
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.emitterType = 2;
    e.flags = Flag(PF::ImplosionFilter) | Flag(PF::TailStyle) | Flag(PF::HeadStyle) | Flag(PF::VelocityOrient);
    e.twinklePercent = 0.5f;
    Doc doc;
    doc.AddEmitter("implode", e);
    const std::string code = FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "code.cfx");
    const std::size_t particles = code.find("layer w_particles {");
    REQUIRE(particles != std::string::npos);
    const std::string properties = code.substr(particles, code.find("    }", particles) - particles);
    CHECK(properties.find("NeedsEvolveOnDeath;") != std::string::npos);
    CHECK(properties.find("metaData;") != std::string::npos);
    CHECK(code.find("self.kill(dot(w_disp, w_rel) > 0.0);") != std::string::npos);
    // Enabled is written once, in init, and every renderer binds it as it is.
    CHECK(code.find("Enabled = true;") != std::string::npos);
    CHECK(code.find("Enabled = ", code.find("evolve {", particles)) == std::string::npos);
    const auto count = [&](const std::string& what) {
        std::size_t n = 0;
        for (std::size_t at = code.find(what); at != std::string::npos; at = code.find(what, at + 1))
            ++n;
        return n;
    };
    CHECK(count("-> Enabled;") == 4u);
    CHECK(count("\"Enabled\" -> Enabled;") == 4u);
    CHECK(code.find("w_tsize = #f32x2(select(w_tshow, w_tl * w_thalf, 0.0), select(w_tshow, w_twl, 0.0));") !=
          std::string::npos);
    CHECK(code.find("w_stsize = select(w_stshow, w_hx, 0.0);") != std::string::npos);
}

TEST_CASE("a variation below zero waits in the emitter's debt, as the client's signed accumulator", "[corn][writer]") {
    // The game's `generate` clamps at zero, so it never sees the negative part.
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.emissionRateVariation = 30.0f;
    Doc doc;
    doc.AddEmitter("walk", e);
    const std::string code = FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "code.cfx");
    CHECK(code.find("let w_dbs : f32 = w_dbr + w_amt;") != std::string::npos);
    CHECK(code.find("w_debt = min(w_dbs, 0.0);") != std::string::npos);
    CHECK(code.find("let w_amount : f32 = max(w_dbs, 0.0);") != std::string::npos);
    CHECK(code.find("wow.rate(") != std::string::npos);

    // Without a variation, no draw and no debt.
    Doc plain;
    plain.AddEmitter("steady", PlaneEmitter());
    const std::string steady = FileOf(OnlyBundle(PlanM2CornEmitters(plain.document, Options())), "code.cfx");
    CHECK(steady.find("w_debt") == std::string::npos);
    CHECK(steady.find("wow.rate(") == std::string::npos);
    CHECK(steady.find("w_varq") == std::string::npos);
    // Nor an age drawn from init's dt, which the game reads as 0.
    CHECK(steady.find("w_age = 0.0;") != std::string::npos);
}

TEST_CASE("only an emitter whose rate or enabled track is keyed takes update 1's share from its root", "[corn][writer]") {
    const auto codeOf = [](std::optional<M2CornTrack> keyed) {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        const u32 stand = doc.AddClip("Stand", 1.0f);
        if (keyed)
            doc.Key(stand, doc.AddChannel(node, *keyed), wem::Interpolation::Step, {0.0f, 0.5f}, {1.0f, 0.0f});
        return FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "code.cfx");
    };
    for (const M2CornTrack track : {M2CornTrack::EmissionRate, M2CornTrack::Enabled}) {
        const std::string code = codeOf(track);
        INFO(code);
        CHECK(code.find("layer w_root extends wow.RootKeyed {") != std::string::npos);
        CHECK(code.find("w_owed = 0.0;") != std::string::npos);
    }
    for (const std::string& code : {codeOf(std::nullopt), codeOf(M2CornTrack::Speed)}) {
        CHECK(code.find("layer w_root extends wow.Root {") != std::string::npos);
        CHECK(code.find("w_owed") == std::string::npos);
    }
}

TEST_CASE("an emitter the writer cannot spell yet stays an M2 emitter", "[corn][writer]") {
    wem::M2ParticleEmitterPayload bone = PlaneEmitter();
    bone.emitterType = 4;
    wem::M2ParticleEmitterPayload three = PlaneEmitter();
    three.flags = Flag(PF::MultiTexture);
    Doc doc;
    const u32 b = doc.AddEmitter("bone", bone);
    const u32 t = doc.AddEmitter("three", three);
    const u32 ok = doc.AddEmitter("plain", PlaneEmitter());
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    CHECK(plan.refused == 2u);
    REQUIRE(plan.nodes.size() == 1u);
    CHECK(plan.nodes[0].node == ok);
    const std::vector<std::optional<CornEffectUse>> uses(plan.bundles.size(), CornEffectUse{"test_fx\\plain.pkb"});
    ApplyM2CornEmitters(doc.document, plan, uses);
    const auto& nodes = doc.document.models[0].nodes.nodes;
    CHECK(nodes[b].kind == wem::NodeKind::M2ParticleEmitter);
    CHECK(nodes[t].kind == wem::NodeKind::M2ParticleEmitter);
    REQUIRE(nodes[ok].kind == wem::NodeKind::Wc3CornEmitter);
    const auto& corn = std::get<wem::Wc3CornEmitterPayload>(nodes[ok].payload);
    CHECK(corn.effect.path == "test_fx\\plain.pkb");
    CHECK(corn.popcornScaling);
    // A bundle that did not build leaves its nodes as they were.
    Doc failed;
    failed.AddEmitter("plain", PlaneEmitter());
    const M2CornPlan plan2 = PlanM2CornEmitters(failed.document, Options());
    ApplyM2CornEmitters(failed.document, plan2, std::vector<std::optional<CornEffectUse>>(1));
    CHECK(failed.document.models[0].nodes.nodes[0].kind == wem::NodeKind::M2ParticleEmitter);
}

TEST_CASE("a projected particle is dropped at birth, unless it rides its emitter", "[corn][writer]") {
    const auto codeOf = [](u32 flags) {
        wem::M2ParticleEmitterPayload e = PlaneEmitter();
        e.flags = flags | Flag(PF::ProjectParticle);
        Doc doc;
        doc.AddEmitter("ground", e);
        const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
        CHECK(plan.refused == 0u);
        return FileOf(OnlyBundle(plan), "code.cfx");
    };
    // An upright quad stands on the ground, by its first size: 30 units.
    CHECK(codeOf(0).find("w_pos = wow.on_ground(w_bp, w_gh, 20.25, 0.25, 0.3);") != std::string::npos);
    CHECK(codeOf(Flag(PF::XYQuad)).find("w_pos = wow.on_ground(w_bp, w_gh, 20.25, 0.25, 0.05);") != std::string::npos);
    CHECK(codeOf(Flag(PF::WorldSpace)).find("scene.intersect") == std::string::npos);
}

TEST_CASE("a distortion particle draws with the game's distortion, once its bend map is baked", "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.flags = Flag(PF::Refraction) | Flag(PF::HeadStyle);
    Doc doc;
    const u32 haze = doc.AddEmitter("haze", e);
    // Without one it is neither written nor called a PRE2: the export leaves it out.
    const M2CornPlan none = PlanM2CornEmitters(doc.document, Options());
    CHECK(none.nodes.empty());
    CHECK(none.refused == 0u);

    doc.document.models[0].nodes.nodes[haze].native.set("m2CornBend", std::bit_cast<u32>(0.5f));
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    CHECK(plan.refused == 0u);
    const std::string renderers = FileOf(OnlyBundle(plan), "renderers.cfx");
    CHECK(renderers.find("Distortion = true;") != std::string::npos);
    CHECK(renderers.find("Distortion.DistortionMap = \"test_fx/texture0.dds\";") != std::string::npos);
    // Transparent, the game would draw it in the translucent pass too, and what
    // draws after it into the distortion buffer.
    CHECK(renderers.find("Transparent") == std::string::npos);
    CHECK(renderers.find("Diffuse") == std::string::npos);
    CHECK(FileOf(OnlyBundle(plan), "code.cfx").find("Color = wow.bend(w_bs, w_bz, 1.0);") != std::string::npos);
}

TEST_CASE("a multiplying particle draws black through the multiply map, once its texture is read",
          "[corn][writer]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.blend = 5;
    Doc doc;
    const u32 node = doc.AddEmitter("shade", e);
    const std::string plain = FileOf(OnlyBundle(PlanM2CornEmitters(doc.document, Options())), "renderers.cfx");
    CHECK(plain.find("AlphaRemap") == std::string::npos);
    doc.document.models[0].nodes.nodes[node].native.set("m2CornDarkens", 1);
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const std::string renderers = FileOf(OnlyBundle(plan), "renderers.cfx");
    CHECK(renderers.find(std::string("AlphaRemap.AlphaMap = \"textures/") + CornGeneratedName(CornGeneratedTexture::Sc2MultiplyLut) +
                         "\";") != std::string::npos);
    CHECK(renderers.find("Transparent.Type = AlphaBlend;") != std::string::npos);
}

TEST_CASE("what the effect cannot carry is said, once, and only where it matters",
          "[corn][writer]") {
    const auto said = [](const M2CornPlan& plan, std::string_view what) {
        std::size_t n = 0;
        for (const wem::Diagnostic& d : plan.diagnostics.all()) {
            n += d.message.find(what) != std::string::npos ? 1 : 0;
        }
        return n;
    };
    // The EXP2 cutoff is drawn (AlphaRemap), so says nothing; a cutoff of
    // zero the whole way is no cutoff, and names no map.
    wem::M2ParticleEmitterPayload cut = PlaneEmitter();
    cut.alphaCutoffTimes = {0.0f, 1.0f};
    cut.alphaCutoffs = {0.0f, 0.5f};
    Doc cutDoc;
    cutDoc.AddEmitter("cut", cut);
    CHECK(said(PlanM2CornEmitters(cutDoc.document, Options()), "alpha cutoff") == 0u);
    wem::M2ParticleEmitterPayload flat = PlaneEmitter();
    flat.alphaCutoffTimes = {0.0f, 1.0f};
    flat.alphaCutoffs = {0.0f, 0.0f};
    Doc flatDoc;
    flatDoc.AddEmitter("flat", flat);
    const M2CornPlan flatPlan = PlanM2CornEmitters(flatDoc.document, Options());
    CHECK(said(flatPlan, "alpha cutoff") == 0u);
    CHECK(FileOf(OnlyBundle(flatPlan), "renderers.cfx").find("AlphaRemap") == std::string::npos);

    // The priority plane goes out as `DrawOrder`, so nothing is lost.
    wem::M2ParticleEmitterPayload high = PlaneEmitter();
    high.priorityPlane = 5;
    Doc mixed;
    mixed.AddEmitter("under", PlaneEmitter());
    mixed.AddEmitter("over", high);
    const M2CornPlan mixedPlan = PlanM2CornEmitters(mixed.document, Options());
    CHECK(said(mixedPlan, "priority plane") == 0u);
}

// ===========================================================================
// P1e: the lanes
// ===========================================================================

TEST_CASE("rate and enabled on different timelines ride two lanes, enabled stepped", "[corn][lanes]") {
    Doc doc;
    const u32 node = doc.AddEmitter("e", PlaneEmitter());
    const u32 stand = doc.AddClip("Stand", 2.0f);
    const u32 walk = doc.AddClip("Walk", 1.0f);
    const u32 loop = doc.AddClip("globalSequence_0", 3.0f, true);
    const u32 rate = doc.AddChannel(node, M2CornTrack::EmissionRate);
    doc.Key(stand, rate, wem::Interpolation::Linear, {0.0f, 2.0f}, {5.0f, 15.0f});
    doc.Key(walk, rate, wem::Interpolation::Linear, {0.0f}, {8.0f});
    const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
    doc.Key(loop, enabled, wem::Interpolation::Step, {0.0f, 1.5f}, {1.0f, 0.0f});

    const M2CornLanePlan plan = PlanM2CornLanes(doc.document, 0, node);
    const auto& r = plan.tracks[static_cast<std::size_t>(M2CornTrack::EmissionRate)];
    const auto& en = plan.tracks[static_cast<std::size_t>(M2CornTrack::Enabled)];
    REQUIRE(r.animated);
    REQUIRE(en.animated);
    CHECK(r.lanes[0] == CornLane::EmissionRate);
    CHECK(en.lanes[0] != CornLane::Count);
    CHECK(en.lanes[0] != CornLane::EmissionRate);
    CHECK(en.step);
    CHECK(en.globalClip == loop);
    CHECK_FALSE(plan.clock.used);

    // Re-labelled: the rate channel on KPPE, enabled on its own lane, stepped,
    // and nothing left on Visibility (KPPV, which the game never reads).
    Doc applied = doc;
    wem::Node& n = applied.document.models[0].nodes.nodes[node];
    n.kind = wem::NodeKind::Wc3CornEmitter;
    n.payload = wem::Wc3CornEmitterPayload{};
    ApplyM2CornLanes(applied.document, 0, node, plan);
    u32 onVisibility = 0;
    const wem::AnimChannel* rateLane = nullptr;
    const wem::AnimChannel* enabledLane = nullptr;
    for (const wem::AnimChannel& c : applied.document.models[0].animChannels.channels) {
        if (c.target.channel == wem::Channel::Visibility)
            ++onVisibility;
        if (c.target.channel == wem::Channel::EmitterProperty &&
            c.target.sub == wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::EmissionRate)))
            rateLane = &c;
        else
            enabledLane = &c;
    }
    CHECK(onVisibility == 0u);
    REQUIRE(rateLane != nullptr);
    REQUIRE(enabledLane != nullptr);
    const wem::SubTrack* enabledKeys = applied.document.clips[loop].containers[0].find(enabledLane->id);
    REQUIRE(enabledKeys != nullptr);
    CHECK(enabledKeys->interp == wem::Interpolation::Step);
}

TEST_CASE("the visibility guide names the sequences the enabled track scopes", "[corn][lanes]") {
    std::vector<std::string> notes;

    SECTION("no enabled track at all is the empty guide, which the game reads as on") {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        doc.AddClip("Stand", 2.0f);
        doc.AddClip("Walk", 1.0f);
        CHECK(M2CornVisibilityGuide(doc.document, 0, node, notes).empty());
        CHECK(notes.empty());
    }

    SECTION("a track on a global loop is not scoped by sequence") {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        doc.AddClip("Stand", 2.0f);
        const u32 loop = doc.AddClip("globalSequence_0", 3.0f, true);
        const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
        doc.Key(loop, enabled, wem::Interpolation::Step, {0.0f, 1.5f}, {1.0f, 0.0f});
        CHECK(M2CornVisibilityGuide(doc.document, 0, node, notes).empty());
    }

    SECTION("the sequences it never fires in are named off, an unkeyed one left on") {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        const u32 stand = doc.AddClip("Stand", 2.0f);
        const u32 walk = doc.AddClip("Walk", 1.0f);
        doc.AddClip("Death", 1.0f); // no keys: the fill is 1
        const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
        doc.Key(stand, enabled, wem::Interpolation::Step, {0.0f, 1.0f}, {0.0f, 1.0f});
        doc.Key(walk, enabled, wem::Interpolation::Step, {0.0f}, {0.0f});
        CHECK(M2CornVisibilityGuide(doc.document, 0, node, notes) == "Walk=off");
    }

    SECTION("off in every sequence is always=off") {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        const u32 stand = doc.AddClip("Stand", 2.0f);
        const u32 walk = doc.AddClip("Walk", 1.0f);
        const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
        doc.Key(stand, enabled, wem::Interpolation::Step, {0.0f}, {0.0f});
        doc.Key(walk, enabled, wem::Interpolation::Step, {0.0f}, {0.0f});
        CHECK(M2CornVisibilityGuide(doc.document, 0, node, notes) == "always=off");
    }

    SECTION("the direction that mis-fires least wins, since a name matches as a substring") {
        // "Stand" is part of "Stand Ready", so naming Stand off would turn the
        // one sequence it does fire in off as well. The on-list is exact here.
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        const u32 stand = doc.AddClip("Stand", 2.0f);
        const u32 ready = doc.AddClip("Stand Ready", 2.0f);
        const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
        doc.Key(stand, enabled, wem::Interpolation::Step, {0.0f}, {0.0f});
        doc.Key(ready, enabled, wem::Interpolation::Step, {0.0f}, {1.0f});
        CHECK(M2CornVisibilityGuide(doc.document, 0, node, notes) == "always=off,Stand Ready");
        CHECK(notes.empty());
    }

    SECTION("a naming that cannot say it exactly says so in a note") {
        // Neither direction is clean: "Stand" is inside "Stand Ready" one way
        // and "Walk" is inside "Walk Backwards" the other. Off is only a
        // saving, so "Walk" is left running rather than its backwards hidden.
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        const u32 stand = doc.AddClip("Stand", 2.0f);
        const u32 ready = doc.AddClip("Stand Ready", 2.0f);
        const u32 walk = doc.AddClip("Walk", 1.0f);
        const u32 back = doc.AddClip("Walk Backwards", 1.0f);
        const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
        doc.Key(stand, enabled, wem::Interpolation::Step, {0.0f}, {1.0f});
        doc.Key(ready, enabled, wem::Interpolation::Step, {0.0f}, {0.0f});
        doc.Key(walk, enabled, wem::Interpolation::Step, {0.0f}, {0.0f});
        doc.Key(back, enabled, wem::Interpolation::Step, {0.0f}, {1.0f});
        const std::string guide = M2CornVisibilityGuide(doc.document, 0, node, notes);
        CHECK(guide == "Stand Ready=off");
        REQUIRE(notes.size() == 1);
        CHECK(notes[0].find("leaves it running in 1 sequence(s)") != std::string::npos);
    }

    // One emitter over sequences it is on or off in, each under its name.
    const auto guideOf = [&](const std::vector<std::pair<std::string, bool>>& clips,
                             std::span<const std::string> names = {}) {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        std::vector<u32> ids;
        for (const auto& [name, on] : clips)
            ids.push_back(doc.AddClip(name, 1.0f));
        const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
        for (std::size_t k = 0; k < clips.size(); ++k)
            doc.Key(ids[k], enabled, wem::Interpolation::Step, {0.0f}, {clips[k].second ? 1.0f : 0.0f});
        return M2CornVisibilityGuide(doc.document, 0, node, notes, names);
    };

    SECTION("a sequence is named as the file names it, not as the document does") {
        const std::vector<std::string> names = {"Stand", "Decay Swim"};
        CHECK(guideOf({{"Stand", true}, {"Drowned", false}}, names) == "Decay Swim=off");
        CHECK(notes.empty());
    }

    SECTION("a guide too long for its field leaves sequences running, and never cuts a name") {
        std::vector<std::pair<std::string, bool>> clips;
        for (int k = 0; k < 40; ++k)
            clips.push_back({"Attack Number " + std::to_string(100 + k), k % 2 == 0});
        const std::string guide = guideOf(clips);
        CHECK(guide.size() <= 259u);
        CHECK(guide.ends_with("=off"));
        CHECK(guide.starts_with("Attack Number 101=off,Attack Number 103=off"));
        REQUIRE(notes.size() == 1);
    }

    SECTION("a sequence on that cannot be named keeps the default on") {
        // An `always=off` that could not list it would hide it for good.
        for (const char* on : {"", "Spell, Two", "Walk=off"}) {
            notes.clear();
            const std::string guide =
                guideOf({{on, true}, {"Death", false}, {"Decay Flesh", false}, {"Birth", false}});
            INFO("on in \"" << on << "\"");
            CHECK(guide == "Death=off,Decay Flesh=off,Birth=off");
            CHECK(notes.empty());
        }
    }

    SECTION("a placed model's emitter has none: the guide reads the host's sequences") {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        const u32 walk = doc.AddClip("Walk", 1.0f);
        const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
        doc.Key(walk, enabled, wem::Interpolation::Step, {0.0f}, {0.0f});
        REQUIRE(M2CornVisibilityGuide(doc.document, 0, node, notes) == "always=off");
        doc.document.models.push_back(doc.document.models[0]);
        CHECK(M2CornVisibilityGuide(doc.document, 1, node, notes).empty());
    }
}

TEST_CASE("compressed gravity takes KPPC whole and the rate KPPE", "[corn][lanes]") {
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.flags = Flag(PF::CompressedGravity);
    Doc doc;
    const u32 node = doc.AddEmitter("e", e);
    const u32 stand = doc.AddClip("Stand", 1.0f);
    const u32 g = doc.AddChannel(node, M2CornTrack::Gravity);
    doc.Key(stand, g, wem::Interpolation::Linear, {0.0f, 1.0f}, {0.0f, 100.0f, -900.0f, 50.0f, 0.0f, -100.0f});
    const u32 rate = doc.AddChannel(node, M2CornTrack::EmissionRate);
    doc.Key(stand, rate, wem::Interpolation::Linear, {0.0f, 1.0f}, {1.0f, 2.0f});
    const M2CornLanePlan plan = PlanM2CornLanes(doc.document, 0, node);
    const auto& grav = plan.tracks[static_cast<std::size_t>(M2CornTrack::Gravity)];
    REQUIRE(grav.animated);
    CHECK(grav.components == 3u);
    CHECK(grav.lanes[0] == CornLane::ColorX);
    CHECK(grav.lanes[1] == CornLane::ColorY);
    CHECK(grav.lanes[2] == CornLane::ColorZ);
    // In sim units.
    CHECK(std::fabs(grav.value[2] - (-9.0f)) < 1e-5f);
    CHECK(plan.tracks[static_cast<std::size_t>(M2CornTrack::EmissionRate)].lanes[0] ==
          CornLane::EmissionRate);
}

TEST_CASE("four scalars fit the single lanes; five put three on KPPC", "[corn][lanes]") {
    const M2CornTrack tracks[5] = {M2CornTrack::Speed, M2CornTrack::Gravity, M2CornTrack::Lifespan,
                                   M2CornTrack::EmissionRate, M2CornTrack::Width};
    for (const int count : {4, 5}) {
        Doc doc;
        const u32 node = doc.AddEmitter("e", PlaneEmitter());
        const u32 stand = doc.AddClip("Stand", 1.0f);
        for (int k = 0; k < count; ++k) {
            const u32 c = doc.AddChannel(node, tracks[k]);
            if (tracks[k] == M2CornTrack::Gravity)
                doc.Key(stand, c, wem::Interpolation::Linear, {0.0f, 1.0f}, {0, 0, -1, 0, 0, -2});
            else
                doc.Key(stand, c, wem::Interpolation::Linear, {0.0f, 1.0f}, {1.0f, 2.0f});
        }
        const M2CornLanePlan plan = PlanM2CornLanes(doc.document, 0, node);
        u32 onColour = 0;
        for (int k = 0; k < count; ++k) {
            const auto& read = plan.tracks[static_cast<std::size_t>(tracks[k])];
            REQUIRE(read.animated);
            REQUIRE(read.lanes[0] != CornLane::Count);
            onColour += (read.lanes[0] == CornLane::ColorX || read.lanes[0] == CornLane::ColorY ||
                         read.lanes[0] == CornLane::ColorZ)
                            ? 1
                            : 0;
        }
        CHECK(onColour == (count == 4 ? 0u : 3u));
        CHECK_FALSE(plan.clock.used);
    }
}

TEST_CASE("vector gravity and five scalars on one timeline ride a clock", "[corn][lanes]") {
    // The one corpus misfit's shape (sporecreature #3): eight floats, seven lanes.
    const M2CornTrack tracks[5] = {M2CornTrack::Speed, M2CornTrack::SpeedVariation,
                                   M2CornTrack::Lifespan, M2CornTrack::EmissionRate,
                                   M2CornTrack::Width};
    wem::M2ParticleEmitterPayload e = PlaneEmitter();
    e.flags = Flag(PF::CompressedGravity);
    Doc doc;
    const u32 node = doc.AddEmitter("e", e);
    const u32 a = doc.AddClip("Stand", 1.0f);
    const u32 b = doc.AddClip("Walk", 2.0f);
    const u32 g = doc.AddChannel(node, M2CornTrack::Gravity);
    doc.Key(a, g, wem::Interpolation::Linear, {0.0f, 1.0f}, {0, 0, -1, 0, 0, -2});
    doc.Key(b, g, wem::Interpolation::Linear, {0.0f, 2.0f}, {0, 1, -1, 0, 2, -2});
    for (const M2CornTrack t : tracks) {
        const u32 c = doc.AddChannel(node, t);
        doc.Key(a, c, wem::Interpolation::Linear, {0.0f, 1.0f}, {1.0f, 2.0f});
        doc.Key(b, c, wem::Interpolation::Linear, {0.0f, 2.0f}, {3.0f, 4.0f});
    }
    const M2CornLanePlan plan = PlanM2CornLanes(doc.document, 0, node);
    REQUIRE(plan.clock.used);
    CHECK_FALSE(plan.overflow);
    u32 clocked = 0;
    for (const M2CornTrack t : tracks)
        clocked += plan.tracks[static_cast<std::size_t>(t)].clocked ? 1 : 0;
    CHECK(clocked >= 1u);
    // A clocked track's curve: sequence s's keys at 2s + t/duration, and the
    // gap between sequences never interpolated across.
    for (const M2CornTrack t : tracks) {
        if (!plan.tracks[static_cast<std::size_t>(t)].clocked)
            continue;
        const std::vector<CfxCurveKey> keys = M2CornClockedCurve(doc.document, 0, plan, t);
        REQUIRE(keys.size() == 4u);
        CHECK(keys[0].time == 0.0f);
        CHECK(keys[1].time == 1.0f);
        CHECK(keys[2].time == 2.0f);
        CHECK(keys[3].time == 3.0f);
        const f32 scale = t == M2CornTrack::Speed || t == M2CornTrack::Width || t == M2CornTrack::Length
                              ? 0.01f
                              : 1.0f;
        CHECK(keys[1].values[0] == 2.0f * scale);
        CHECK(keys[2].values[0] == 3.0f * scale);
    }
}

TEST_CASE("an unkeyed sequence is filled with what the client reads; a global lane is not", "[corn][lanes]") {
    Doc doc;
    const u32 node = doc.AddEmitter("e", PlaneEmitter());
    const u32 stand = doc.AddClip("Stand", 1.0f);
    const u32 attack = doc.AddClip("Attack", 1.0f); // no rate keys: the client reads 0
    const u32 loop = doc.AddClip("globalSequence_0", 2.0f, true);
    const u32 rate = doc.AddChannel(node, M2CornTrack::EmissionRate);
    doc.Key(stand, rate, wem::Interpolation::Linear, {0.0f}, {12.0f});
    const u32 life = doc.AddChannel(node, M2CornTrack::Lifespan);
    doc.Key(loop, life, wem::Interpolation::Linear, {0.0f, 2.0f}, {1.0f, 3.0f});
    const M2CornLanePlan plan = PlanM2CornLanes(doc.document, 0, node);
    // 12 in Stand, nothing in Attack: it animates, between sequences.
    REQUIRE(plan.tracks[static_cast<std::size_t>(M2CornTrack::EmissionRate)].animated);
    wem::Node& n = doc.document.models[0].nodes.nodes[node];
    n.kind = wem::NodeKind::Wc3CornEmitter;
    n.payload = wem::Wc3CornEmitterPayload{};
    ApplyM2CornLanes(doc.document, 0, node, plan);
    u32 rateId = 0;
    u32 lifeId = 0;
    for (const wem::AnimChannel& c : doc.document.models[0].animChannels.channels) {
        const u32 p = wem::EmitterPropertyOf(c.target.sub);
        if (p == static_cast<u32>(wem::Wc3CornProperty::EmissionRate))
            rateId = c.id;
        if (p == static_cast<u32>(wem::Wc3CornProperty::Lifespan))
            lifeId = c.id;
    }
    const wem::SubTrack* filled = doc.document.clips[attack].containers[0].find(rateId);
    REQUIRE(filled != nullptr);
    REQUIRE(filled->times.size() == 1u);
    f32 v = -1.0f;
    std::memcpy(&v, filled->values.data(), sizeof(f32));
    CHECK(v == 0.0f);
    // The global lane keys its loop only.
    CHECK(doc.document.clips[stand].containers[0].find(lifeId) == nullptr);
    CHECK(doc.document.clips[loop].containers[0].find(lifeId) != nullptr);
}

TEST_CASE("KPPC's merged keys read every member exactly", "[corn][lanes]") {
    // Five linear scalars on one timeline, so three share KPPC; each member,
    // sampled at 100 times in each clip, reads back from the merged channel.
    const M2CornTrack tracks[5] = {M2CornTrack::Speed, M2CornTrack::SpeedVariation,
                                   M2CornTrack::Lifespan, M2CornTrack::EmissionRate,
                                   M2CornTrack::VerticalRange};
    Doc doc;
    const u32 node = doc.AddEmitter("e", PlaneEmitter());
    const u32 clip = doc.AddClip("Stand", 1.0f);
    for (int k = 0; k < 5; ++k) {
        const u32 c = doc.AddChannel(node, tracks[k]);
        const f32 at = 0.1f * static_cast<f32>(k + 1);
        doc.Key(clip, c, wem::Interpolation::Linear, {0.0f, at, 1.0f},
                {static_cast<f32>(k), static_cast<f32>(k + 5), static_cast<f32>(k * 2)});
    }
    const M2CornLanePlan plan = PlanM2CornLanes(doc.document, 0, node);
    Doc applied = doc;
    wem::Node& n = applied.document.models[0].nodes.nodes[node];
    n.kind = wem::NodeKind::Wc3CornEmitter;
    n.payload = wem::Wc3CornEmitterPayload{};
    ApplyM2CornLanes(applied.document, 0, node, plan);
    const wem::AnimChannel* kppc = nullptr;
    for (const wem::AnimChannel& c : applied.document.models[0].animChannels.channels)
        if (c.target.channel == wem::Channel::Color)
            kppc = &c;
    REQUIRE(kppc != nullptr);
    const wem::SubTrack* merged = applied.document.clips[clip].containers[0].find(kppc->id);
    REQUIRE(merged != nullptr);
    const auto sample = [](const std::vector<f32>& times, const std::vector<f32>& values, u32 stride,
                           u32 comp, f32 t) {
        std::size_t after = 0;
        while (after < times.size() && times[after] <= t)
            ++after;
        if (after == 0)
            return values[comp];
        const std::size_t before = after - 1;
        if (after >= times.size())
            return values[before * stride + comp];
        const f32 f = (t - times[before]) / (times[after] - times[before]);
        const f32 a = values[before * stride + comp];
        return a + (values[after * stride + comp] - a) * f;
    };
    std::vector<f32> mergedValues(merged->values.size() / sizeof(f32));
    std::memcpy(mergedValues.data(), merged->values.data(), merged->values.size());
    for (int k = 0; k < 5; ++k) {
        const auto& read = plan.tracks[static_cast<std::size_t>(tracks[k])];
        if (read.lanes[0] != CornLane::ColorX && read.lanes[0] != CornLane::ColorY &&
            read.lanes[0] != CornLane::ColorZ)
            continue;
        const u32 comp = static_cast<u32>(read.lanes[0]) - static_cast<u32>(CornLane::ColorX);
        const wem::SubTrack* source = doc.document.clips[clip].containers[0].find(read.channel);
        REQUIRE(source != nullptr);
        std::vector<f32> sourceValues(source->values.size() / sizeof(f32));
        std::memcpy(sourceValues.data(), source->values.data(), source->values.size());
        const f32 scale = tracks[k] == M2CornTrack::Speed ? 0.01f : 1.0f;
        for (int s = 0; s <= 100; ++s) {
            const f32 t = static_cast<f32>(s) / 100.0f;
            INFO("track " << k << " t " << t);
            CHECK(std::fabs(sample(merged->times, mergedValues, 3, comp, t) -
                            scale * sample(source->times, sourceValues, 1, 0, t)) < 1e-5f);
        }
    }
}

TEST_CASE("the re-labelled lanes come out of toMdx as KPP tracks on their loops", "[corn][lanes]") {
    Doc doc;
    const u32 node = doc.AddEmitter("e", PlaneEmitter());
    const u32 stand = doc.AddClip("Stand", 1.0f);
    const u32 loop = doc.AddClip("globalSequence_0", 2.0f, true);
    doc.document.clips[loop].native.set("globalSequenceId", static_cast<i64>(0));
    const u32 rate = doc.AddChannel(node, M2CornTrack::EmissionRate);
    doc.Key(stand, rate, wem::Interpolation::Linear, {0.0f, 1.0f}, {5.0f, 10.0f});
    const u32 enabled = doc.AddChannel(node, M2CornTrack::Enabled);
    doc.Key(loop, enabled, wem::Interpolation::Step, {0.0f, 1.0f}, {1.0f, 0.0f});
    const M2CornPlan plan = PlanM2CornEmitters(doc.document, Options());
    const std::vector<std::optional<CornEffectUse>> uses(plan.bundles.size(), CornEffectUse{"fx\\e.pkb"});
    ApplyM2CornEmitters(doc.document, plan, uses);
    const wem::MdxConverter converter;
    auto mdx = converter.toMdx(doc.document, wem::ProfileId::Wc3Reforged, 1800);
    REQUIRE(mdx.ok());
    const auto model = mdx.take();
    REQUIRE(model.cornEmitters.size() == 1u);
    const auto& corn = model.cornEmitters[0];
    CHECK(corn.emissionRateTracks.isUsed);
    CHECK(corn.emissionRateTracks.globalSequenceId == corn.emissionRateTracks.kNoGlobalSequence);
    CHECK_FALSE(corn.visibilityTracks.isUsed);
    // Enabled rides a lane on the global loop.
    const bool enabledOnLoop = (corn.lifeSpanTracks.isUsed && corn.lifeSpanTracks.globalSequenceId == 0) ||
                               (corn.speedTracks.isUsed && corn.speedTracks.globalSequenceId == 0) ||
                               (corn.alphaTracks.isUsed && corn.alphaTracks.globalSequenceId == 0);
    CHECK(enabledOnLoop);
}
