// ============================================================================
// The print colour evaluator (PRINT_EXPORT_DESIGN.md §7): a Warcraft III stack
// folded over its team plate, an added layer left out as light, a combiner
// chain, Reforged's team blend, the vertex colour, the glow, and a texture
// that will not read. Hand-built materials and pixels, so a G0 test.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "export/print/print_colour.h"

#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::print;
using ::whiteout::Vector2f;
using ::whiteout::Vector3f;
using ::whiteout::Vector4f;
namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;
using Catch::Approx;

namespace {

/// A 2 x 1 picture, one texel each side; clamped, its texel centres read exact.
tx::Texture TwoTexels(std::array<u8, 4> left, std::array<u8, 4> right) {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, 2, 1, 1);
    const std::span<u8> px = t.mipData(0);
    for (u32 c = 0; c < 4; ++c) {
        px[c] = left[c];
        px[4 + c] = right[c];
    }
    return t;
}

const Vector2f kLeft{0.25f, 0.5f};
const Vector2f kRight{0.75f, 0.5f};

wem::TextureInput Input(u32 texture) {
    wem::TextureInput in;
    in.texture = texture;
    in.wrapU = wem::WrapMode::Clamp;
    in.wrapV = wem::WrapMode::Clamp;
    return in;
}

wem::TextureRef Ref(std::string path, u32 replaceable = 0) {
    wem::TextureRef ref;
    ref.path = std::move(path);
    ref.replaceableId = replaceable;
    return ref;
}

/// A staged document with one model and one material in @p profile, and the
/// pixels of every texture handed in as the staging's bake.
struct Fixture {
    StagedInterchange staged;
    wem::Diagnostics diagnostics;

    Fixture(wem::ProfileId profile, std::vector<wem::TextureRef> textures, wem::Material material,
            std::vector<std::pair<u32, tx::Texture>> pixels) {
        wem::Document document;
        document.declare(profile);
        document.defaultProfile = profile;
        document.textures = std::move(textures);
        wem::Model model;
        model.addSlot("m");
        wem::ProfileMaterialSet set;
        set.profile = profile;
        set.looks.looks.push_back(wem::Look{});
        set.resizeBindings(1);
        set.slotBindings[0].byLook[0] = 0;
        set.materials.push_back(std::move(material));
        model.profileSets.push_back(std::move(set));
        document.models.push_back(std::move(model));
        staged.document = std::move(document);
        staged.profile = profile;
        for (auto& [index, texture] : pixels)
            staged.baked.baked.emplace(index, BakedTexture::BoxFiltered(std::move(texture), tx::PixelFormat::RGBA8));
    }

    Vector4f at(const PrintColourAt& where, Vector2f uv, Vector4f tint = {1.0f, 1.0f, 1.0f, 1.0f}) {
        PrintTextures textures(staged, nullptr);
        const MaterialColour colour(*staged.document, where, textures, diagnostics);
        const Vector2f sets[1] = {uv};
        return colour.at(sets, tint);
    }
};

PrintColourAt At(wem::ProfileId profile, Vector3f team = {1.0f, 0.0f, 0.0f}) {
    PrintColourAt at;
    at.profile = profile;
    at.teamColour = team;
    return at;
}

void RequireRgb(const Vector4f& c, f32 r, f32 g, f32 b) {
    REQUIRE(c.x == Approx(r).margin(0.01));
    REQUIRE(c.y == Approx(g).margin(0.01));
    REQUIRE(c.z == Approx(b).margin(0.01));
}

} // namespace

TEST_CASE("A Warcraft III stack folds its skin over the team plate", "[print][colour]") {
    wem::Material material;
    material.InitCommon().setKind(wem::MaterialKind::Composite);
    wem::CompositeBody& body = *material.MutableCommon().composite();
    body.layers.push_back({Input(0), wem::SurfaceChannel::Color, wem::CompositeOp::Set});
    body.layers.push_back({Input(1), wem::SurfaceChannel::Color, wem::CompositeOp::AlphaBlend});
    SECTION("the skin's alpha opens onto the team colour") {
        Fixture f(wem::ProfileId::Wc3Classic, {Ref("", 1), Ref("skin.blp")}, material,
                  {{1, TwoTexels({0, 255, 0, 0}, {0, 255, 0, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Wc3Classic, {0.0f, 0.0f, 1.0f}), kLeft), 0.0f, 0.0f, 1.0f);
        RequireRgb(f.at(At(wem::ProfileId::Wc3Classic, {0.0f, 0.0f, 1.0f}), kRight), 0.0f, 1.0f, 0.0f);
    }
    SECTION("an added layer is light and prints nothing") {
        wem::Material glowing = material;
        glowing.MutableCommon().composite()->layers.push_back(
            {Input(2), wem::SurfaceChannel::Color, wem::CompositeOp::Add});
        Fixture f(wem::ProfileId::Wc3Classic, {Ref("", 1), Ref("skin.blp"), Ref("glow.blp")}, glowing,
                  {{1, TwoTexels({0, 255, 0, 0}, {0, 255, 0, 255})},
                   {2, TwoTexels({255, 255, 255, 255}, {255, 255, 255, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Wc3Classic), kRight), 0.0f, 1.0f, 0.0f);
    }
    SECTION("the team glow is light too") {
        wem::Material glow;
        glow.InitCommon().setKind(wem::MaterialKind::Composite);
        glow.MutableCommon().composite()->layers.push_back(
            {Input(0), wem::SurfaceChannel::Color, wem::CompositeOp::Set});
        glow.MutableCommon().composite()->layers.push_back(
            {Input(1), wem::SurfaceChannel::Color, wem::CompositeOp::Modulate});
        Fixture f(wem::ProfileId::Wc3Classic, {Ref("skin.blp"), Ref("", 2)}, glow,
                  {{0, TwoTexels({200, 100, 50, 255}, {200, 100, 50, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Wc3Classic), kLeft), 200 / 255.0f, 100 / 255.0f, 50 / 255.0f);
    }
}

TEST_CASE("A combiner chain runs stage by stage", "[print][colour]") {
    wem::Material material;
    material.InitCommon().setKind(wem::MaterialKind::Combiners);
    wem::CombinersBody& body = *material.MutableCommon().combiners();
    body.stages.push_back({Input(0), wem::CombinerOp::Opaque, wem::CombinerOp::Opaque});
    SECTION("Mod2x by mid grey keeps the base") {
        body.stages.push_back({Input(1), wem::CombinerOp::Mod2x, wem::CombinerOp::Pass});
        Fixture f(wem::ProfileId::Wow, {Ref("a.blp"), Ref("b.blp")}, material,
                  {{0, TwoTexels({200, 100, 50, 255}, {200, 100, 50, 255})},
                   {1, TwoTexels({128, 128, 128, 255}, {128, 128, 128, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Wow), kLeft), 200 / 255.0f, 100 / 255.0f, 50 / 255.0f);
    }
    SECTION("a masked modulate reaches only where the seed's alpha is closed") {
        body.stages.push_back({Input(1), wem::CombinerOp::MaskedMod, wem::CombinerOp::Pass});
        Fixture f(wem::ProfileId::Wow, {Ref("a.blp"), Ref("b.blp")}, material,
                  {{0, TwoTexels({255, 255, 255, 0}, {255, 255, 255, 255})},
                   {1, TwoTexels({0, 0, 0, 255}, {0, 0, 0, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Wow), kLeft), 0.0f, 0.0f, 0.0f);
        RequireRgb(f.at(At(wem::ProfileId::Wow), kRight), 1.0f, 1.0f, 1.0f);
    }
    SECTION("an added stage is light") {
        body.stages.push_back({Input(1), wem::CombinerOp::Add, wem::CombinerOp::Pass});
        Fixture f(wem::ProfileId::Wow, {Ref("a.blp"), Ref("b.blp")}, material,
                  {{0, TwoTexels({100, 100, 100, 255}, {100, 100, 100, 255})},
                   {1, TwoTexels({255, 255, 255, 255}, {255, 255, 255, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Wow), kLeft), 100 / 255.0f, 100 / 255.0f, 100 / 255.0f);
    }
}

TEST_CASE("Reforged blends the team colour through the ORM's alpha", "[print][colour]") {
    wem::Material material;
    material.InitCommon().setKind(wem::MaterialKind::PBRDeferred);
    wem::PbrDeferredBody& body = *material.MutableCommon().pbr();
    body.set(wem::PbrSlot::BaseColor, Input(0));
    body.set(wem::PbrSlot::Orm, Input(1));
    body.set(wem::PbrSlot::TeamColorMask, Input(2));
    // Grey under no team on the left, under the whole team on the right.
    Fixture f(wem::ProfileId::Wc3Reforged, {Ref("base.dds"), Ref("orm.dds"), Ref("", 1)}, material,
              {{0, TwoTexels({128, 128, 128, 255}, {128, 128, 128, 255})},
               {1, TwoTexels({255, 255, 255, 0}, {255, 255, 255, 255})}});
    const PrintColourAt blue = At(wem::ProfileId::Wc3Reforged, {0.0f, 0.0f, 1.0f});
    RequireRgb(f.at(blue, kLeft), 128 / 255.0f, 128 / 255.0f, 128 / 255.0f);
    // The hue is the team's, the brightness the art's.
    RequireRgb(f.at(blue, kRight), 0.0f, 0.0f, 128 / 255.0f);
}

namespace {

/// A channel on layer @p layer of slot 0, resting at @p rest.
template <class T>
u32 AddLayerChannel(wem::Model& model, wem::ProfileId profile, u32 layer, wem::Channel channel,
                    wem::geom::AttrType type, T rest) {
    wem::AnimChannel c;
    c.id = model.animChannels.nextFreeId();
    c.target.kind = wem::TrackTarget::Kind::MaterialLayer;
    c.target.material = {profile, 0, 0};
    c.target.sub = layer;
    c.target.channel = channel;
    c.valueType = type;
    c.initValue.resize(sizeof(T));
    std::memcpy(c.initValue.data(), &rest, sizeof(T));
    model.animChannels.add(c);
    return c.id;
}

/// One clip of model 0 keying @p channel at @p times with @p values.
template <class T>
void AddClip(wem::Document& document, u32 channel, wem::Interpolation interp, std::vector<f32> times,
             std::vector<T> values) {
    wem::SubTrack track;
    track.channel = channel;
    track.interp = interp;
    track.times = std::move(times);
    track.values.resize(values.size() * sizeof(T));
    std::memcpy(track.values.data(), values.data(), track.values.size());
    wem::Clip clip;
    clip.model = 0;
    clip.duration = 1.0f;
    clip.containers.emplace_back().subTracks.push_back(std::move(track));
    document.clips.push_back(std::move(clip));
}

PrintColourAt AtTime(wem::ProfileId profile, f32 seconds) {
    PrintColourAt at = At(profile);
    at.pose = wem::PoseAt{0, seconds};
    return at;
}

} // namespace

TEST_CASE("Material values are read at the drawn moment", "[print][colour]") {
    constexpr wem::ProfileId kWc3 = wem::ProfileId::Wc3Classic;
    wem::Material material;
    material.InitCommon().setKind(wem::MaterialKind::Composite);
    wem::CompositeBody& body = *material.MutableCommon().composite();
    body.layers.push_back({Input(0), wem::SurfaceChannel::Color, wem::CompositeOp::Set});
    body.layers.push_back({Input(1), wem::SurfaceChannel::Color, wem::CompositeOp::AlphaBlend});
    const auto green = TwoTexels({0, 255, 0, 255}, {0, 255, 0, 255});
    const auto red = TwoTexels({255, 0, 0, 255}, {255, 0, 0, 255});
    SECTION("a layer's fixed alpha is its channel's rest") {
        Fixture f(kWc3, {Ref("a.blp"), Ref("b.blp")}, material, {{0, green}, {1, red}});
        RequireRgb(f.at(At(kWc3), kLeft), 1.0f, 0.0f, 0.0f);
        AddLayerChannel(f.staged.document->models[0], kWc3, 1, wem::Channel::Alpha, wem::geom::AttrType::F32, 0.0f);
        RequireRgb(f.at(At(kWc3), kLeft), 0.0f, 1.0f, 0.0f);
    }
    SECTION("a keyed alpha fades the layer in") {
        Fixture f(kWc3, {Ref("a.blp"), Ref("b.blp")}, material, {{0, green}, {1, red}});
        const u32 alpha = AddLayerChannel(f.staged.document->models[0], kWc3, 1, wem::Channel::Alpha,
                                          wem::geom::AttrType::F32, 1.0f);
        AddClip<f32>(*f.staged.document, alpha, wem::Interpolation::Linear, {0.0f, 1.0f}, {0.0f, 1.0f});
        RequireRgb(f.at(AtTime(kWc3, 0.0f), kLeft), 0.0f, 1.0f, 0.0f);
        RequireRgb(f.at(AtTime(kWc3, 0.5f), kLeft), 0.5f, 0.5f, 0.0f);
        RequireRgb(f.at(AtTime(kWc3, 1.0f), kLeft), 1.0f, 0.0f, 0.0f);
        // Without the clip the rest holds.
        RequireRgb(f.at(At(kWc3), kLeft), 1.0f, 0.0f, 0.0f);
    }
    SECTION("a flipbook shows the frame of the moment") {
        const auto blue = TwoTexels({0, 0, 255, 255}, {0, 0, 255, 255});
        Fixture f(kWc3, {Ref("a.blp"), Ref("b.blp"), Ref("c.blp")}, material, {{0, green}, {1, red}, {2, blue}});
        const u32 frame = AddLayerChannel(f.staged.document->models[0], kWc3, 1, wem::Channel::TextureIndex,
                                          wem::geom::AttrType::U32, u32{1});
        AddClip<u32>(*f.staged.document, frame, wem::Interpolation::Step, {0.0f, 0.5f}, {1u, 2u});
        RequireRgb(f.at(AtTime(kWc3, 0.25f), kLeft), 1.0f, 0.0f, 0.0f);
        RequireRgb(f.at(AtTime(kWc3, 0.75f), kLeft), 0.0f, 0.0f, 1.0f);
    }
    SECTION("a scrolling layer has moved on") {
        wem::Material scrolling = material;
        scrolling.MutableCommon().composite()->layers.pop_back();
        wem::MaterialFeature feature;
        feature.id = 1;
        feature.layer = 0;
        wem::UvAnimationFeature uv;
        uv.scrollRate = {0.5f, 0.0f};
        feature.payload = uv;
        scrolling.MutableCommon().features.push_back(feature);
        Fixture f(kWc3, {Ref("a.blp")}, scrolling, {{0, TwoTexels({255, 0, 0, 255}, {0, 0, 255, 255})}});
        AddClip<f32>(*f.staged.document, 999, wem::Interpolation::Linear, {}, {});
        RequireRgb(f.at(AtTime(kWc3, 0.0f), kLeft), 1.0f, 0.0f, 0.0f);
        RequireRgb(f.at(AtTime(kWc3, 1.0f), kLeft), 0.0f, 0.0f, 1.0f);
    }
}

TEST_CASE("The vertex colour multiplies, the glow adds, a missing map is grey", "[print][colour]") {
    wem::Material material;
    material.InitCommon().setKind(wem::MaterialKind::LegacyDeferred);
    wem::LegacyDeferredBody& body = *material.MutableCommon().legacy();
    body.set(wem::LegacySlot::Diffuse, Input(0));
    SECTION("vertex colour") {
        Fixture f(wem::ProfileId::Generic, {Ref("d.png")}, material,
                  {{0, TwoTexels({255, 255, 255, 255}, {255, 255, 255, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Generic), kLeft, {1.0f, 0.5f, 0.0f, 1.0f}), 1.0f, 0.5f, 0.0f);
        // A map object's is its baked light.
        PrintColourAt lit = At(wem::ProfileId::Generic);
        lit.tintIsLight = true;
        RequireRgb(f.at(lit, kLeft, {1.0f, 0.5f, 0.0f, 1.0f}), 1.0f, 1.0f, 1.0f);
    }
    SECTION("Diablo III's vertex colour is light") {
        Fixture f(wem::ProfileId::Diablo3, {Ref("d.tex")}, material,
                  {{0, TwoTexels({255, 255, 255, 255}, {255, 255, 255, 255})}});
        RequireRgb(f.at(At(wem::ProfileId::Diablo3), kLeft, {0.0f, 0.0f, 0.0f, 1.0f}), 1.0f, 1.0f, 1.0f);
    }
    SECTION("glow as colour") {
        wem::Material glowing = material;
        glowing.MutableCommon().legacy()->set(wem::LegacySlot::Emissive, Input(1));
        glowing.MutableCommon().legacy()->emissiveFactor = {1.0f, 1.0f, 1.0f, 1.0f};
        Fixture f(wem::ProfileId::Diablo3, {Ref("d.tex"), Ref("e.tex")}, glowing,
                  {{0, TwoTexels({0, 0, 0, 255}, {0, 0, 0, 255})},
                   {1, TwoTexels({0, 255, 0, 255}, {0, 255, 0, 255})}});
        PrintColourAt lit = At(wem::ProfileId::Diablo3);
        RequireRgb(f.at(lit, kLeft), 0.0f, 1.0f, 0.0f);
        lit.glowAsColour = false;
        RequireRgb(f.at(lit, kLeft), 0.0f, 0.0f, 0.0f);
    }
    SECTION("a map that will not read") {
        Fixture f(wem::ProfileId::Diablo3, {Ref("gone.tex")}, material, {});
        RequireRgb(f.at(At(wem::ProfileId::Diablo3), kLeft), 0.5f, 0.5f, 0.5f);
        REQUIRE(f.diagnostics.byCode(wem::DiagCode::TextureUnresolved).size() == 1);
    }
}
