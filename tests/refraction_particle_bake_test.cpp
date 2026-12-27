// ============================================================================
// World of Warcraft's distortion particles baked into the map a PopcornFX
// distortion renderer bends the scene by: a texel points where the client
// samples the scene, as far as the client does at the distance the map is made
// for, and a turned variant's points turn with it. Hand-built maps, a G0 test.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "export/refraction_particle_bake.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
using ::whiteout::Vector2f;
using ::whiteout::Vector3f;
using PF = ::whiteout::m2::ParticleFlag;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kHalfTurn = std::numbers::pi_v<f32>;

u32 Bit(PF flag) {
    return static_cast<u32>(flag);
}

/// A map whose red rises to its middle column and falls again, five levels a
/// texel, and whose green and blue are @p green and @p blue throughout.
tx::Texture Tent(u8 green = 255, u8 blue = 255) {
    constexpr u32 kSide = 16;
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, kSide, kSide);
    const std::span<u8> px = t.mipData(0);
    for (u32 y = 0; y < kSide; ++y) {
        for (u32 x = 0; x < kSide; ++x) {
            const std::size_t at = (y * kSide + x) * 4;
            px[at] = static_cast<u8>(10 + 5 * std::min(x, kSide - 1 - x));
            px[at + 1] = green;
            px[at + 2] = blue;
            px[at + 3] = 255;
        }
    }
    return t;
}

/// Alive a second, a yard to each side, blend 7: the height is the mask.
wem::M2ParticleEmitterPayload Emitter() {
    wem::M2ParticleEmitterPayload m;
    m.flags = Bit(PF::Refraction) | Bit(PF::HeadStyle);
    m.blend = 7;
    m.texture = 0;
    m.rows = 1;
    m.columns = 1;
    m.lifespan = 1.0f;
    m.scaleTimes = {0.0f};
    m.scales = {{100.0f, 100.0f}};
    m.twinkleScale = {1.0f, 1.0f};
    m.texture2Scale = 1.0f;
    m.texture3Scale = 1.0f;
    return m;
}

BendMapSettings Settings() {
    BendMapSettings settings;
    settings.yard = 100.0f;
    return settings;
}

BendMap Baked(const wem::M2ParticleEmitterPayload& m, const tx::Texture& map,
              const BendMapSettings& settings = Settings()) {
    std::string whyNot;
    std::optional<BendMap> bend = BakeBendMap(m, map, settings, whyNot);
    INFO(whyNot);
    REQUIRE(bend);
    CHECK(whyNot.empty());
    return std::move(*bend);
}

/// Which way frame @p frame bends at (@p u, @p v) of it, right and down, -1..1.
Vector2f BendAt(const BendMap& bend, u32 frame, f32 u, f32 v) {
    const MultiTexParticleSheet& s = bend.sheet;
    const u32 x = frame % s.columns * s.frameWidth + static_cast<u32>(u * static_cast<f32>(s.frameWidth));
    const u32 y = frame / s.columns * s.frameHeight + static_cast<u32>(v * static_cast<f32>(s.frameHeight));
    const std::span<const u8> px = s.pixels.mipData(0);
    const std::size_t at = (static_cast<std::size_t>(y) * s.pixels.width() + x) * 4;
    return {(static_cast<f32>(px[at]) - 128.0f) / 127.0f, (static_cast<f32>(px[at + 1]) - 128.0f) / 127.0f};
}

/// Textures by path, answered at once.
class Memory final : public io::IContentProvider {
public:
    using IContentProvider::Request;
    std::map<std::string, std::vector<u8>> files;

    io::RequestId Request(const ContentRef& ref, io::CompletionCallback cb) override {
        io::RequestResult result;
        const auto hit = files.find(ref.path);
        result.ok = hit != files.end();
        if (result.ok) {
            result.data = hit->second;
        }
        result.actualExt = ".tga";
        cb(std::move(result));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}
};

/// @p image as document texture @p path, a 32-bit TGA from the top.
void Serve(wem::Document& document, Memory& provider, const std::string& path, const tx::Texture& image) {
    const u32 side = image.width();
    std::vector<u8> tga = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, u8(side), 0, u8(side), 0, 32, 0x28};
    const std::span<const u8> px = image.mipData(0);
    for (std::size_t at = 0; at < px.size(); at += 4) {
        tga.insert(tga.end(), {px[at + 2], px[at + 1], px[at], px[at + 3]});
    }
    document.textures.emplace_back().path = path;
    provider.files[path] = std::move(tga);
}

} // namespace

TEST_CASE("a distortion bends the scene up its height's slope, as far as the client does", "[convert][particle]") {
    const BendMap bend = Baked(Emitter(), Tent());
    REQUIRE(bend.sheet.frames == 1u);
    REQUIRE(bend.sheet.frameWidth == 16u);
    // Red samples the scene further right, where the height rises that way.
    for (u32 v = 0; v < bend.sheet.variants; ++v) {
        INFO("variant " << v);
        CHECK(BendAt(bend, v, 0.25f, 0.5f).x > 0.9f);
        CHECK(BendAt(bend, v, 0.75f, 0.5f).x < -0.9f);
        CHECK(std::fabs(BendAt(bend, v, 0.25f, 0.5f).y) < 0.01f);
    }
    // The client at 16.5 yards: the height 0.5 · 4 · red · (1 - 0.165), doubled,
    // over a quad two yards wide; two pixels of 1080 a yard away see it rise
    // by that much, refracted at 1/1.33.
    const f32 height = 0.5f * 4.0f * (1.0f - 0.165f) * 2.0f;
    const f32 slope = height * (5.0f * 16.0f / 255.0f) / 2.0f;
    const f32 share = slope * 16.5f * 4.0f * (1.0f - 1.0f / 1.33f) / 1080.0f * 9.0f / 16.0f;
    // Warcraft III's full texel bends by 1.375 % of the screen.
    const f32 strength = bend.gain * 16.5f * (1.0f - 0.165f) / 1.0f;
    CHECK(strength * 0.01375f == Catch::Approx(share).epsilon(0.02));
    CHECK_FALSE(bend.held);
}

TEST_CASE("a distortion's colour is its strength, not its map's", "[convert][particle]") {
    wem::M2ParticleEmitterPayload dim = Emitter();
    dim.colorTimes = {0.0f};
    dim.colors = {Vector3f{0.5f, 1.0f, 1.0f}};
    const BendMap whole = Baked(Emitter(), Tent());
    const BendMap half = Baked(dim, Tent());
    // Under the height's fold the bend goes with the colour, so what a
    // particle's own colour multiplies is the same.
    CHECK(half.gain == Catch::Approx(whole.gain).epsilon(0.02));
    CHECK(BendAt(half, 0, 0.25f, 0.5f).x == Catch::Approx(BendAt(whole, 0, 0.25f, 0.5f).x).margin(0.02));

    // A black one bends nothing, and neither does a map without blue, which is
    // what a two-channel one decodes to.
    dim.colors = {Vector3f{0.0f, 1.0f, 1.0f}};
    std::string whyNot;
    CHECK_FALSE(BakeBendMap(dim, Tent(), Settings(), whyNot));
    CHECK_FALSE(whyNot.empty());
    whyNot.clear();
    CHECK_FALSE(BakeBendMap(Emitter(), Tent(255, 0), Settings(), whyNot));
    CHECK_FALSE(whyNot.empty());
}

TEST_CASE("a turned distortion's map points where the turned height rises", "[convert][particle]") {
    // Standing at a quarter turn: what rose to the right rises up the screen.
    wem::M2ParticleEmitterPayload m = Emitter();
    m.baseSpin = 0.5f * kHalfTurn;
    m.spin = 0.001f;
    REQUIRE(M2BendStance(m).turn == BendTurn::Fixed);
    const BendMap standing = Baked(m, Tent());
    CHECK(BendAt(standing, 0, 0.5f, 0.75f).y < -0.9f);
    CHECK(BendAt(standing, 0, 0.5f, 0.25f).y > 0.9f);
    CHECK(std::fabs(BendAt(standing, 0, 0.5f, 0.75f).x) < 0.02f);

    // One that spins has the whole turn in its variants, of one picture. The
    // same way is a smaller share of the screen across it than down it.
    m.baseSpin = 0.0f;
    m.spin = 4.0f;
    REQUIRE(M2BendStance(m).turn == BendTurn::Live);
    const BendMap spinning = Baked(m, Tent());
    REQUIRE(spinning.sheet.variants == 8u);
    CHECK(BendAt(spinning, 0, 0.3f, 0.5f).x == Catch::Approx(9.0f / 16.0f).margin(0.02));
    CHECK(BendAt(spinning, 2, 0.5f, 0.7f).y < -0.9f);
    CHECK(BendAt(spinning, 4, 0.7f, 0.5f).x == Catch::Approx(-9.0f / 16.0f).margin(0.02));
    CHECK(BendAt(spinning, 6, 0.5f, 0.3f).y > 0.9f);
    CHECK(BendAt(spinning, 6, 0.5f, 0.7f).y < -0.9f);
}

TEST_CASE("a distortion's angle is fixed, drawn at birth or followed", "[convert][particle]") {
    wem::M2ParticleEmitterPayload m = Emitter();
    CHECK_FALSE(M2BendStance(m).turned());
    // The client turns no particle without a spin.
    m.baseSpin = 1.0f;
    CHECK_FALSE(M2BendStance(m).turned());
    m.spin = 0.1f;
    CHECK(M2BendStance(m).turn == BendTurn::Fixed);
    CHECK(M2BendStance(m).angle == Catch::Approx(1.05f));
    m.baseSpinVariation = 3.0f;
    CHECK(M2BendStance(m).turn == BendTurn::AtBirth);
    m.spin = 2.0f;
    CHECK(M2BendStance(m).turn == BendTurn::Live);
    m = Emitter();
    m.flags |= Bit(PF::VelocityOrient);
    CHECK(M2BendStance(m).turn == BendTurn::Live);
    m.flags = Emitter().flags | Bit(PF::XYQuad);
    CHECK(M2BendStance(m).turn == BendTurn::Live);
}

TEST_CASE("a distortion's scrolling layer takes frames", "[convert][particle]") {
    // The tent as the second layer over a white first one.
    tx::Texture map = Tent();
    const std::span<u8> px = map.mipData(0);
    for (std::size_t at = 0; at < px.size(); at += 4) {
        px[at + 1] = static_cast<u8>(px[at] * 2);
        px[at] = 40;
    }
    wem::M2ParticleEmitterPayload m = Emitter();
    m.texture2ScrollMid = {1.0f, 0.0f};
    BendMapSettings settings = Settings();
    CHECK(Baked(m, map, settings).sheet.frames == 16u);
    settings.flipbook = false;
    CHECK(Baked(m, map, settings).sheet.frames == 1u);
}

TEST_CASE("the bake marks what it made, shares it and hides what bends nothing", "[convert][particle]") {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    Memory provider;
    Serve(document, provider, "tent.tga", Tent());
    Serve(document, provider, "two.tga", Tent(255, 0));
    document.models.emplace_back();
    const auto add = [&](u32 texture, u32 flags) {
        wem::Node node;
        node.name = "haze" + std::to_string(document.models[0].nodes.size());
        node.kind = wem::NodeKind::M2ParticleEmitter;
        node.resetPayloadForKind();
        wem::M2ParticleEmitterPayload m = Emitter();
        m.texture = texture;
        m.flags = flags;
        node.payload = m;
        document.models[0].nodes.add(std::move(node));
    };
    add(0, Emitter().flags);
    add(0, Emitter().flags);
    add(1, Emitter().flags);
    add(0, Bit(PF::HeadStyle));

    const auto bake = [&](EffectCardBake cards) {
        wem::Document copy = document;
        MdxExportOptions options;
        options.effectCards = cards;
        std::map<u32, BakedTexture> sheets;
        wem::Diagnostics diagnostics;
        BakeDistortionParticles(copy, &provider, options, sheets, diagnostics);
        return std::pair{std::move(copy.models[0].nodes.nodes), std::move(sheets)};
    };
    const auto [nodes, sheets] = bake(EffectCardBake::Flipbook);
    REQUIRE(sheets.size() == 1u);
    CHECK(sheets.begin()->second.format == tx::PixelFormat::BC5);
    const auto payload = [&](std::size_t n) { return std::get<wem::M2ParticleEmitterPayload>(nodes[n].payload); };
    for (const std::size_t n : {0u, 1u}) {
        INFO("node " << n);
        CHECK(payload(n).texture == sheets.begin()->first);
        CHECK((payload(n).flags & Bit(PF::Refraction)) != 0);
        const auto* gain = nodes[n].native.find(kM2CornBendNative);
        REQUIRE(gain != nullptr);
        CHECK(std::bit_cast<f32>(static_cast<u32>(gain->value)) > 0.0f);
        CHECK((nodes[n].flags & wem::NodeFlags::Hidden) == wem::NodeFlags::None);
    }
    CHECK((nodes[2].flags & wem::NodeFlags::Hidden) != wem::NodeFlags::None);
    CHECK(payload(3).texture == 0u);
    CHECK(nodes[3].native.find(kM2CornBendNative) == nullptr);

    const auto [left, none] = bake(EffectCardBake::Off);
    CHECK(none.empty());
    CHECK(left[0].native.find(kM2CornBendNative) == nullptr);
}
