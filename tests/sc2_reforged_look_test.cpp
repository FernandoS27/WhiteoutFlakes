// StarCraft II's surfaces solved for Reforged's shader
// (tools/editor/export/sc2_reforged_look.h) and the export that wears them
// (sc2_pbr_export.h, sc2_passes.h). Maps made here and served from memory: no install.

#include "export/sc2_layer_rest.h"
#include "export/sc2_passes.h"
#include "export/sc2_pbr_export.h"
#include "export/sc2_reforged_look.h"

#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/materials/features.h>
#include <whiteout/models/wem/materials/native.h>
#include <whiteout/models/wem/model.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace whiteout::flakes;
namespace nat = ::whiteout::models::wem::native;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

namespace {

using Texel = std::array<u8, 4>;
using Paint = std::function<Texel(u32, u32)>;

constexpr u32 kSide = 32;

tx::Texture Map(const Paint& paint, u32 side = kSide) {
    tx::Texture map = tx::Texture::create2D(tx::PixelFormat::RGBA8, side, side, 1);
    const std::span<u8> pixels = map.mipData(0);
    for (u32 y = 0; y < side; ++y)
        for (u32 x = 0; x < side; ++x)
            std::ranges::copy(paint(x, y), pixels.begin() + (y * side + x) * 4);
    return map;
}
Paint Solid(Texel t) {
    return [t](u32, u32) { return t; };
}
/// @p left on the left half, @p right on the other.
Paint Halves(Texel left, Texel right) {
    return [=](u32 x, u32) { return x < kSide / 2 ? left : right; };
}
Texel At(const tx::Texture& map, f32 u, f32 v = 0.5f) {
    const std::span<const u8> pixels = map.mipData(0);
    const std::size_t p =
        (static_cast<std::size_t>(v * static_cast<f32>(map.height())) * map.width() +
         static_cast<std::size_t>(u * static_cast<f32>(map.width()))) *
        4;
    return {pixels[p], pixels[p + 1], pixels[p + 2], pixels[p + 3]};
}
std::vector<u8> Bytes(const tx::Texture& map) {
    const std::span<const u8> pixels = map.mipData(0);
    return {pixels.begin(), pixels.end()};
}

/// The maps @p source comes to: an ORM of @ref kSide, a base colour of the same.
struct Solved {
    tx::Texture orm = Map(Solid({200, 1, 2, 3}));
    tx::Texture base = Map(Solid({9, 9, 9, 77}));
    std::optional<Sc2LookGlow> glow;

    explicit Solved(const Sc2LookSource& source) {
        Sc2ReforgedLook look(source);
        glow = look.PaintOrm(orm);
        look.PaintBase(base);
    }
};

Sc2LookSource Source(const tx::Texture& diffuse, bool teamMasked) {
    Sc2LookSource source;
    source.diffuse.texture = &diffuse;
    source.diffuse.alpha = {.whole = true, .scale = 1.0f};
    source.teamMasked = teamMasked;
    source.rim = 0.45f;
    return source;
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
        if (result.ok)
            result.data = hit->second;
        result.actualExt = ".tga";
        cb(std::move(result));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}
};

/// A model of one StarCraft II material.
struct Unit {
    wem::Document document;
    Memory provider;
    nat::M3Standard standard;
    wem::CompositeBody stack; ///< the layers as an importer lists them
    wem::Diagnostics diagnostics;
    Sc2PbrBakeResult result;

    Unit() {
        standard.specularExponent = 80.0f;
        standard.hdrSpecularMultiplier = 1.0f;
        standard.hdrEmissiveMultiplier = 1.0f;
        standard.layerBlendMode = nat::M3LayerBlendOp::Mod;
        standard.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
        standard.emissiveBlendMode2 = nat::M3LayerBlendOp::Add;
        document.declare(wem::ProfileId::Sc2);
        document.defaultProfile = wem::ProfileId::Sc2;
        wem::Model model;
        model.addSlot("unit");
        wem::ProfileMaterialSet set;
        set.profile = wem::ProfileId::Sc2;
        set.looks.looks.push_back(wem::Look{});
        set.resizeBindings(1);
        set.slotBindings[0].byLook[0] = 0;
        set.materials.emplace_back();
        set.materials[0].name = "unit";
        model.profileSets.push_back(std::move(set));
        document.models.push_back(std::move(model));
    }

    void Layer(std::optional<nat::M3TextureLayer>& layer, wem::SurfaceChannel target,
               const std::string& path, const Paint& paint,
               nat::M3ColorChannelSelect select = nat::M3ColorChannelSelect::RGB) {
        std::vector<u8> tga = {0, 0, 2, 0,         0, 0,         0, 0,  0,
                               0, 0, 0, u8(kSide), 0, u8(kSide), 0, 32, 0x28};
        for (u32 y = 0; y < kSide; ++y)
            for (u32 x = 0; x < kSide; ++x) {
                const Texel t = paint(x, y);
                tga.insert(tga.end(), {t[2], t[1], t[0], t[3]});
            }
        provider.files[path] = std::move(tga);
        wem::TextureRef ref;
        ref.path = path;
        stack.layers.emplace_back().target = target;
        stack.layers.back().input.texture = static_cast<u32>(document.textures.size());
        document.textures.push_back(ref);
        layer.emplace().texturePath = path;
        layer->colorType = select;
        layer->uvTiling.initValue = {1.0f, 1.0f};
    }

    void Bake(const Sc2PbrBakeOptions& options) {
        nat::M3Material block;
        block.body = standard;
        wem::Material& material = document.models[0].setFor(wem::ProfileId::Sc2)->materials[0];
        material.MutableCommon().body = stack;
        material.SetNativeAuthoritative(block);
        result = BakeSc2AsReforgedPbr(document, &provider, {}, diagnostics, options);
    }
    const wem::CommonMaterial& Written() {
        const wem::ProfileMaterialSet* set = document.models[0].setFor(wem::ProfileId::Wc3Reforged);
        REQUIRE(set != nullptr);
        return set->materials.at(0).Common();
    }
    const tx::Texture* Baked(wem::PbrSlot slot) {
        const wem::TextureInput* input = Written().pbr()->find(slot);
        if (input == nullptr)
            return nullptr;
        const auto at = result.baked.find(input->texture);
        return at != result.baked.end() ? &at->second.texture : nullptr;
    }
    /// Scrolls the layer at @p ordinal and returns the feature that does.
    u32 Scroll(u32 ordinal) {
        std::vector<wem::MaterialFeature>& features = document.models[0]
                                                          .setFor(wem::ProfileId::Sc2)
                                                          ->materials[0]
                                                          .MutableCommon()
                                                          .features;
        wem::MaterialFeature feature;
        feature.id = wem::NextFeatureId(features);
        feature.layer = ordinal;
        feature.payload = wem::UvAnimationFeature{};
        features.push_back(feature);
        return feature.id;
    }
    std::vector<u32> Scrolled() {
        std::vector<u32> ordinals;
        for (const wem::MaterialFeature& feature : Written().features)
            if (feature.kind() == wem::FeatureKind::UvAnimation)
                ordinals.push_back(feature.layer);
        return ordinals;
    }
    /// One clip that slides each feature of @p gone that far.
    void Slide(const std::vector<std::pair<u32, Vector2f>>& gone) {
        wem::Clip& clip = document.clips.emplace_back();
        clip.model = 0;
        clip.duration = 1.0f;
        wem::SubTrackContainer& container = clip.containers.emplace_back();
        for (const auto& [feature, end] : gone) {
            wem::AnimChannel channel;
            channel.id = feature + 1;
            channel.target.kind = wem::TrackTarget::Kind::MaterialFeature;
            channel.target.material.profile = wem::ProfileId::Sc2;
            channel.target.material.slot = 0;
            channel.target.sub = feature;
            channel.target.channel = wem::Channel::UvTranslate;
            channel.valueType = wem::geom::AttrType::F32x2;
            document.models[0].animChannels.add(channel);
            wem::SubTrack& track = container.subTracks.emplace_back();
            track.channel = channel.id;
            track.times = {0.0f, 1.0f};
            const std::array<Vector2f, 2> values = {Vector2f{0.0f, 0.0f}, end};
            const auto* bytes = reinterpret_cast<const u8*>(values.data());
            track.values.assign(bytes, bytes + sizeof(values));
        }
    }
    /// Where the Reforged material's maps have slid to at the end of the clip.
    std::vector<Vector2f> Slid() {
        std::vector<Vector2f> ends;
        for (const wem::AnimChannel& made : document.models[0].animChannels.channels)
            if (made.target.material.profile == wem::ProfileId::Wc3Reforged)
                if (const wem::SubTrack* track = wem::FindSubTrack(document.clips[0], made.id))
                    ends.push_back(reinterpret_cast<const Vector2f*>(track->values.data())[1]);
        return ends;
    }
    const wem::FresnelFeature* Rim() {
        for (const wem::MaterialFeature& feature : Written().features)
            if (feature.kind() == wem::FeatureKind::Fresnel)
                return &std::get<wem::FresnelFeature>(feature.payload);
        return nullptr;
    }
};

constexpr Sc2PbrBakeOptions kForReforged{.fadesCross = true, .matchLook = true};

} // namespace

TEST_CASE("sc2 look: a dull surface stays dull, a glossy one shines", "[sc2_look]") {
    const tx::Texture diffuse = Map(Solid({96, 88, 80, 255}));
    const tx::Texture specular = Map(Halves({0, 0, 0, 255}, {200, 200, 200, 255}));
    Sc2LookSource source = Source(diffuse, false);
    source.specular.texture = &specular;
    source.exponent = 80.0f;
    const Solved solved(source);
    const Texel dull = At(solved.orm, 0.2f), glossy = At(solved.orm, 0.8f);
    CHECK(dull[2] < 26);             // no metal in what reflects nothing
    CHECK(glossy[1] + 40 < dull[1]); // smoother
    CHECK(glossy[2] > dull[2] + 40); // and reflecting
    // No paint: no team mask. The occlusion and the base's alpha are not its own.
    CHECK(dull[3] == 0);
    CHECK(glossy[3] == 0);
    CHECK(dull[0] == 200);
    CHECK(At(solved.base, 0.2f)[3] == 77);
    CHECK_FALSE(solved.glow.has_value());
}

TEST_CASE("sc2 look: a half painted surface is half painted", "[sc2_look]") {
    // The Hydralisk's skin: a violet under half a team colour.
    const tx::Texture diffuse = Map(Halves({120, 80, 130, 128}, {120, 80, 130, 255}));
    const Solved solved(Source(diffuse, true));
    const f32 mask = At(solved.orm, 0.2f)[3] / 255.0f;
    CHECK(mask > 0.1f);
    CHECK(mask < 0.85f);
    CHECK(At(solved.orm, 0.8f)[3] < 8);
}

TEST_CASE("sc2 look: one input gives one map, at any size", "[sc2_look]") {
    const tx::Texture diffuse = Map([](u32 x, u32 y) {
        return Texel{u8(40 + x * 5), u8(60 + y * 4), u8(90 + (x ^ y)), u8(x * 8)};
    });
    const Sc2LookSource source = Source(diffuse, true);
    const Solved first(source), second(source);
    CHECK(Bytes(first.orm) == Bytes(second.orm));
    CHECK(Bytes(first.base) == Bytes(second.base));

    Sc2ReforgedLook look(source);
    tx::Texture small = Map(Solid({255, 0, 0, 0}), 8), large = Map(Solid({0, 0, 0, 255}), 64);
    CHECK_FALSE(look.PaintOrm(small).has_value());
    look.PaintBase(large);
    CHECK(std::abs(At(large, 0.51f)[0] - At(first.base, 0.51f)[0]) < 12);
}

TEST_CASE("sc2 look: a team glow opens the mask and lights the map, and nothing beside it",
          "[sc2_look]") {
    const tx::Texture diffuse = Map(Solid({70, 70, 76, 255}));
    const tx::Texture light = Map(Halves({0, 0, 0, 255}, {0, 0, 0, 0}));
    Sc2LookSource source = Source(diffuse, true);
    source.teamGlow.texture = &light;
    source.teamGlow.channel = tx::Channel::A;
    const Solved solved(source);
    REQUIRE(solved.glow.has_value());
    CHECK(solved.glow->gain > 0.05f);
    CHECK(solved.glow->teamShare == Catch::Approx(1.0f).margin(0.01));
    CHECK(At(solved.orm, 0.2f)[3] > 250);
    CHECK(At(solved.orm, 0.8f)[3] < 8);
    const Texel lit = At(solved.glow->map, 0.2f), unlit = At(solved.glow->map, 0.8f);
    CHECK(lit[0] > 200);
    CHECK(lit[0] == lit[1]);
    CHECK(lit[1] == lit[2]);
    CHECK(unlit[0] < 8);
}

TEST_CASE("sc2 look: the export wears the solved maps, a black rim and the team's glow",
          "[sc2_look]") {
    Unit unit;
    unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Marine_Diffuse.tga",
               Halves({110, 100, 90, 128}, {110, 100, 90, 255}), nat::M3ColorChannelSelect::RGBA);
    unit.Layer(unit.standard.specularLayer, wem::SurfaceChannel::Specular, "Marine_Specular.tga",
               Solid({120, 120, 130, 255}));
    unit.Layer(unit.standard.emissiveLayer1, wem::SurfaceChannel::Emissive, "Marine_Glow.tga",
               Halves({0, 0, 0, 0}, {0, 0, 0, 255}), nat::M3ColorChannelSelect::RGBA);
    unit.standard.emissiveBlendMode1 = nat::M3LayerBlendOp::TeamColorEmissiveAdd;
    unit.Bake(kForReforged);

    const tx::Texture* orm = unit.Baked(wem::PbrSlot::Orm);
    REQUIRE(orm != nullptr);
    CHECK(orm->width() == kSide);
    CHECK(At(*orm, 0.8f)[3] > 250); // open under the glow
    CHECK(At(*orm, 0.2f)[3] < 220); // and only as painted elsewhere
    REQUIRE(unit.Baked(wem::PbrSlot::BaseColor) != nullptr);
    const tx::Texture* glow = unit.Baked(wem::PbrSlot::Emissive);
    REQUIRE(glow != nullptr);
    CHECK(At(*glow, 0.8f)[0] > 200);
    CHECK(At(*glow, 0.2f)[0] < 8);
    CHECK(unit.Written().pbr()->emissiveFactor.x > 0.05f);
    REQUIRE(unit.Rim() != nullptr);
    CHECK(unit.Rim()->color == Vector3f{0.0f, 0.0f, 0.0f});
    CHECK(unit.Rim()->outMax == Catch::Approx(0.45f));
    REQUIRE(unit.result.glows.size() == 1);
    CHECK(unit.result.glows.begin()->second[0] == Catch::Approx(1.0f).margin(0.01));
}

TEST_CASE("sc2 look: a light beside the team's glow is held as it mostly is", "[sc2_look]") {
    // The Sentry's: low in every Stand, full in a cast. One gain fades both.
    const auto lit = [](f32 multiply) {
        Unit unit;
        unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Sentry_Diffuse.tga",
                   Solid({70, 70, 76, 255}), nat::M3ColorChannelSelect::RGBA);
        unit.Layer(unit.standard.emissiveLayer1, wem::SurfaceChannel::Emissive, "Sentry_Glow.tga",
                   Halves({0, 0, 0, 0}, {0, 0, 0, 160}), nat::M3ColorChannelSelect::Alpha);
        unit.Layer(unit.standard.emissiveLayer2, wem::SurfaceChannel::Emissive, "Sentry_Light.tga",
                   Halves({40, 90, 170, 255}, {0, 0, 0, 255}));
        unit.standard.emissiveBlendMode1 = nat::M3LayerBlendOp::TeamColorEmissiveAdd;
        unit.standard.emissiveLayer2->rgbMultiply.initValue = multiply;
        sc2layer::MakeRead(*unit.standard.emissiveLayer2, sc2layer::kReadsMultiply);
        return unit;
    };
    Unit still = lit(0.5f);
    still.Bake(kForReforged);

    Unit casts = lit(1.0f);
    wem::AnimChannel channel;
    channel.id = 1;
    channel.target.kind = wem::TrackTarget::Kind::MaterialLayer;
    channel.target.material.profile = wem::ProfileId::Sc2;
    channel.target.material.slot = 0;
    channel.target.sub = 2; // the second emissive, in the layers' order
    channel.target.channel = wem::Channel::Weight;
    channel.valueType = wem::geom::AttrType::F32;
    casts.document.models[0].animChannels.add(channel);
    const auto clip = [&](const char* name, f32 duration, f32 value) {
        wem::Clip& made = casts.document.clips.emplace_back();
        made.name = name;
        made.model = 0;
        made.duration = duration;
        wem::SubTrack& track = made.containers.emplace_back().subTracks.emplace_back();
        track.channel = 1;
        track.times = {0.0f, duration};
        const std::array<f32, 2> values = {value, value};
        const auto* bytes = reinterpret_cast<const u8*>(values.data());
        track.values.assign(bytes, bytes + sizeof(values));
    };
    clip("Stand", 3.0f, 0.5f);
    clip("Spell", 1.0f, 1.0f);
    casts.Bake(kForReforged);
    CrossSc2LayerFades(casts.document, casts.diagnostics, wem::ProfileId::Wc3Reforged,
                       casts.result.glows);

    // The map is the one of a light that never leaves its Stand's strength...
    REQUIRE(casts.Baked(wem::PbrSlot::Emissive) != nullptr);
    const bool sameMap =
        Bytes(*casts.Baked(wem::PbrSlot::Emissive)) == Bytes(*still.Baked(wem::PbrSlot::Emissive));
    CHECK(sameMap);
    // ... whose gain the Stand plays, and the cast more.
    const auto gainIn = [&](std::size_t at) {
        for (const wem::AnimChannel& made : casts.document.models[0].animChannels.channels)
            if (made.target.channel == wem::Channel::Emissive)
                if (const wem::SubTrack* track =
                        wem::FindSubTrack(casts.document.clips[at], made.id))
                    return *reinterpret_cast<const f32*>(track->values.data());
        return 0.0f;
    };
    CHECK(gainIn(0) == Catch::Approx(still.Written().pbr()->emissiveFactor.x).epsilon(0.001));
    CHECK(gainIn(1) > gainIn(0) * 1.05f);
}

TEST_CASE("sc2 look: only the paint's own motion moves the paint", "[sc2_look]") {
    // Void Narud's skin under a reflection that turns, Amon's under a glow that scrolls.
    for (const bool paintMoves : {false, true}) {
        Unit unit;
        unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Narud_Diffuse.tga",
                   Solid({110, 100, 90, 255}));
        unit.Layer(unit.standard.emissiveLayer1, wem::SurfaceChannel::Emissive, "Narud_Glow.tga",
                   Halves({0, 0, 0, 255}, {90, 10, 10, 255}));
        unit.Layer(unit.standard.environmentLayer, wem::SurfaceChannel::Environment,
                   "Narud_Sky.tga", Solid({60, 60, 70, 255}));
        unit.standard.environmentLayer->uvMapping = nat::M3UVMappingMode::ReflectCubicEnvio;
        unit.Scroll(1);
        unit.Scroll(2);
        if (paintMoves)
            unit.Scroll(0);
        unit.Bake(kForReforged);
        CHECK(unit.Scrolled() == (paintMoves ? std::vector<u32>{0} : std::vector<u32>{}));
    }
}

TEST_CASE("sc2 look: a rim is as bright as the glow mostly is, and flashes where a clip does",
          "[sc2_look]") {
    // Amon's: a purple at a fifth of its strength in every Stand, twenty times that at his birth.
    Unit unit;
    unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Amon_Diffuse.tga",
               Solid({17, 15, 15, 255}));
    unit.Layer(unit.standard.emissiveLayer1, wem::SurfaceChannel::Emissive, "Amon_Rim.tga",
               Solid({91, 37, 218, 255}));
    nat::M3TextureLayer& rim = *unit.standard.emissiveLayer1;
    rim.fresnelMode = nat::M3FresnelMode::Standard;
    rim.fresnelExponent = 2.0f;
    rim.fresnelMin = 0.0f;
    rim.fresnelMax = 1.0f;
    rim.rgbMultiply.initValue = 0.2f;
    sc2layer::MakeRead(rim, sc2layer::kReadsMultiply);

    wem::AnimChannel channel;
    channel.id = 1;
    channel.target.kind = wem::TrackTarget::Kind::MaterialLayer;
    channel.target.material.profile = wem::ProfileId::Sc2;
    channel.target.material.slot = 0;
    channel.target.sub = 1;
    channel.target.channel = wem::Channel::Weight;
    channel.valueType = wem::geom::AttrType::F32;
    unit.document.models[0].animChannels.add(channel);
    for (const auto& [name, strength] : {std::pair{"Stand", 0.2f}, std::pair{"Walk", 0.2f},
                                         std::pair{"Birth", 4.0f}}) {
        wem::Clip& made = unit.document.clips.emplace_back();
        made.name = name;
        made.model = 0;
        made.duration = 1.0f;
        wem::SubTrack& track = made.containers.emplace_back().subTracks.emplace_back();
        track.channel = 1;
        track.times = {0.0f, 1.0f};
        const std::array<f32, 2> values = {strength, strength};
        const auto* bytes = reinterpret_cast<const u8*>(values.data());
        track.values.assign(bytes, bytes + sizeof(values));
    }
    unit.Bake(kForReforged);
    REQUIRE(unit.Rim() != nullptr);
    const wem::FresnelFeature rest = *unit.Rim();
    CHECK(rest.color.z > rest.color.x);
    CHECK(rest.color.z * rest.outMax < 0.1f);
    CHECK(rest.outMax >= 0.45f);

    CrossSc2LayerFades(unit.document, unit.diagnostics, wem::ProfileId::Wc3Reforged,
                       unit.result.glows, unit.result.rims);
    const auto blueIn = [&](std::size_t clip) {
        for (const wem::AnimChannel& made : unit.document.models[0].animChannels.channels)
            if (made.target.kind == wem::TrackTarget::Kind::MaterialFeature &&
                made.target.channel == wem::Channel::Color)
                if (const wem::SubTrack* track =
                        wem::FindSubTrack(unit.document.clips[clip], made.id))
                    return reinterpret_cast<const f32*>(track->values.data())[2];
        return -1.0f;
    };
    CHECK(blueIn(0) == Catch::Approx(rest.color.z).margin(0.001));
    CHECK(blueIn(2) > 0.5f);
}

TEST_CASE("sc2 look: maps that repeat apart are redrawn over one tile", "[sc2_look]") {
    // The void thrasher's ring: paint two by three, masks once by four and once by two.
    Unit unit;
    unit.standard.blendMode = nat::M3BlendMode::AlphaBlend;
    unit.standard.flags = nat::M3MaterialFlag::Unshaded;
    unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Ring_Paint.tga",
               Halves({200, 40, 10, 255}, {90, 20, 10, 255}));
    unit.Layer(unit.standard.alphaLayer1, wem::SurfaceChannel::Coverage, "Ring_Mask.tga",
               Halves({0, 0, 0, 0}, {0, 0, 0, 255}), nat::M3ColorChannelSelect::Alpha);
    unit.Layer(unit.standard.alphaLayer2, wem::SurfaceChannel::Coverage, "Ring_Edge.tga",
               Solid({0, 0, 0, 255}), nat::M3ColorChannelSelect::Alpha);
    for (auto* layer : {&unit.standard.diffuseLayer, &unit.standard.alphaLayer1,
                        &unit.standard.alphaLayer2})
        (*layer)->flags |=
            nat::M3TextureLayerFlag::UVWrapX | nat::M3TextureLayerFlag::UVWrapY;
    unit.standard.diffuseLayer->uvTiling.initValue = {2.0f, 3.0f};
    unit.standard.alphaLayer1->uvTiling.initValue = {1.0f, 4.0f};
    unit.standard.alphaLayer2->uvTiling.initValue = {1.0f, 2.0f};
    unit.Bake(kForReforged);

    const tx::Texture* base = unit.Baked(wem::PbrSlot::BaseColor);
    REQUIRE(base != nullptr);
    // One tile is once across and once down: the mask cuts it in half, the paint
    // lies in it twice.
    CHECK(At(*base, 0.3f)[3] < 8);
    CHECK(At(*base, 0.7f)[3] > 247);
    CHECK(At(*base, 0.95f)[0] > At(*base, 0.55f)[0] + 40);
    const wem::TextureInput* input = unit.Written().pbr()->find(wem::PbrSlot::BaseColor);
    REQUIRE(input != nullptr);
    CHECK(input->uvTransform.m[0][0] == Catch::Approx(1.0f));
    CHECK(input->uvTransform.m[1][1] == Catch::Approx(1.0f));
}

TEST_CASE("sc2 look: the tile moves as the first mask, along the axes it loops on", "[sc2_look]") {
    // A tendril's: the paint turned and faster, the first mask three laps a clip.
    // Down, that mask lies in the tile twice and ends one of its repeats on.
    Unit unit;
    unit.standard.blendMode = nat::M3BlendMode::AlphaBlend;
    unit.standard.flags = nat::M3MaterialFlag::Unshaded;
    unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Tendril_Paint.tga",
               Halves({200, 40, 10, 255}, {90, 20, 10, 255}));
    unit.Layer(unit.standard.alphaLayer1, wem::SurfaceChannel::Coverage, "Tendril_Mask.tga",
               Halves({0, 0, 0, 90}, {0, 0, 0, 255}), nat::M3ColorChannelSelect::Alpha);
    unit.Layer(unit.standard.alphaLayer2, wem::SurfaceChannel::Coverage, "Tendril_Edge.tga",
               Solid({0, 0, 0, 255}), nat::M3ColorChannelSelect::Alpha);
    for (auto* layer : {&unit.standard.diffuseLayer, &unit.standard.alphaLayer1,
                        &unit.standard.alphaLayer2})
        (*layer)->flags |=
            nat::M3TextureLayerFlag::UVWrapX | nat::M3TextureLayerFlag::UVWrapY;
    unit.standard.diffuseLayer->uvAngle.initValue.z = -1.5707964f;
    unit.standard.diffuseLayer->uvTiling.initValue = {1.0f, 3.0f};
    unit.standard.alphaLayer1->uvTiling.initValue = {2.0f, 2.0f};
    const u32 paint = unit.Scroll(0), mask = unit.Scroll(1);
    unit.Slide({{paint, {6.0f, 0.0f}}, {mask, {3.0f, 0.5f}}});
    unit.Bake(kForReforged);

    CHECK(unit.Scrolled() == std::vector<u32>{0});
    const std::vector<Vector2f> ends = unit.Slid();
    REQUIRE(ends.size() == 1);
    CHECK(ends[0].x == Catch::Approx(3.0f));
    CHECK(ends[0].y == Catch::Approx(0.0f));
}

TEST_CASE("sc2 look: a mask that stays holds the paint that slides under it", "[sc2_look]") {
    // The void thrasher's torus: a band across, its paint sliding both ways.
    Unit unit;
    unit.standard.blendMode = nat::M3BlendMode::AlphaAdd;
    unit.standard.flags = nat::M3MaterialFlag::Unshaded;
    unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Torus_Fire.tga",
               Solid({200, 90, 10, 255}));
    unit.Layer(unit.standard.alphaLayer1, wem::SurfaceChannel::Coverage, "Torus_Band.tga",
               Halves({0, 0, 0, 0}, {0, 0, 0, 255}), nat::M3ColorChannelSelect::Alpha);
    for (auto* layer : {&unit.standard.diffuseLayer, &unit.standard.alphaLayer1})
        (*layer)->flags |=
            nat::M3TextureLayerFlag::UVWrapX | nat::M3TextureLayerFlag::UVWrapY;
    unit.Slide({{unit.Scroll(0), {1.0f, 2.0f}}});
    unit.Bake(kForReforged);
    const std::vector<Vector2f> ends = unit.Slid();
    REQUIRE(ends.size() == 1);
    CHECK(ends[0].x == Catch::Approx(0.0f));
    CHECK(ends[0].y == Catch::Approx(2.0f));
}

TEST_CASE("sc2 look: a diffuse whose inverted alpha is nothing paints nothing", "[sc2_look]") {
    // The void thrasher's ring: clouds nobody sees under its glow.
    for (const bool inverted : {false, true}) {
        Unit unit;
        unit.standard.blendMode = nat::M3BlendMode::AlphaBlend;
        unit.standard.flags = nat::M3MaterialFlag::Unshaded;
        unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Ring_Clouds.tga",
                   Solid({120, 120, 130, 255}));
        unit.Layer(unit.standard.emissiveLayer1, wem::SurfaceChannel::Emissive, "Ring_Glow.tga",
                   Solid({200, 60, 10, 255}));
        unit.Layer(unit.standard.alphaLayer1, wem::SurfaceChannel::Coverage, "Ring_Mask.tga",
                   Halves({0, 0, 0, 0}, {0, 0, 0, 255}), nat::M3ColorChannelSelect::Alpha);
        if (inverted)
            unit.standard.diffuseLayer->flags |= nat::M3TextureLayerFlag::ColorInvert;
        unit.Bake(kForReforged);
        const tx::Texture* base = unit.Baked(wem::PbrSlot::BaseColor);
        REQUIRE(base != nullptr);
        CHECK(At(*base, 0.75f)[3] > 247);
        CHECK((At(*base, 0.75f)[0] < 4) == inverted);
    }
}

TEST_CASE("sc2 look: a solid colour laid on thinly gives way to the glow over it", "[sc2_look]") {
    // Amon's specks: a purple under a red ten times as strong, a fifth covered.
    for (const u8 covered : {u8(48), u8(255)}) {
        Unit unit;
        unit.standard.blendMode = nat::M3BlendMode::AlphaBlend;
        unit.standard.flags = nat::M3MaterialFlag::Unshaded;
        unit.standard.hdrEmissiveMultiplier = 10.0f;
        nat::M3TextureLayer& solid = unit.standard.diffuseLayer.emplace();
        solid.flags = nat::M3TextureLayerFlag::Color;
        solid.colorType = nat::M3ColorChannelSelect::RGBA;
        solid.color.initValue.r = 120;
        solid.color.initValue.b = 255;
        solid.color.initValue.a = 255;
        unit.stack.layers.emplace_back().target = wem::SurfaceChannel::Color;
        unit.Layer(unit.standard.emissiveLayer1, wem::SurfaceChannel::Emissive, "Specks_Glow.tga",
                   Solid({200, 40, 10, 255}));
        unit.Layer(unit.standard.alphaLayer1, wem::SurfaceChannel::Coverage, "Specks_Mask.tga",
                   Halves({0, 0, 0, 0}, {0, 0, 0, covered}), nat::M3ColorChannelSelect::Alpha);
        unit.Bake(kForReforged);
        const tx::Texture* base = unit.Baked(wem::PbrSlot::BaseColor);
        REQUIRE(base != nullptr);
        const Texel at = At(*base, 0.75f);
        CHECK(int(at[3]) == Catch::Approx(covered).margin(2));
        if (covered == 255)
            CHECK(at[2] > 250);
        else
            CHECK((at[2] > 80 && at[2] < 130));
    }
}

TEST_CASE("sc2 look: a map spread over the screen lies on the mesh as the camera sees it",
          "[sc2_look]") {
    Unit unit;
    unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Stars.tga",
               Solid({20, 10, 30, 255}));
    unit.standard.diffuseLayer->uvMapping = nat::M3UVMappingMode::ScreenSpace;
    nat::M3Material block;
    block.body = unit.standard;
    wem::Model& model = unit.document.models[0];
    wem::Material& material = model.setFor(wem::ProfileId::Sc2)->materials[0];
    material.MutableCommon().body = unit.stack;
    material.SetNativeAuthoritative(block);

    // A wall the camera faces and one it sees edge on.
    wem::geom::MeshBuilder builder;
    for (const Vector3f& at :
         {Vector3f{-2, 0, 0}, Vector3f{2, 0, 0}, Vector3f{2, 0, 3}, Vector3f{-2, 0, 3},
          Vector3f{5, -2, 0}, Vector3f{5, 2, 0}, Vector3f{5, 2, 3}, Vector3f{5, -2, 3}})
        builder.addVertex(at);
    using V = wem::geom::VertexId;
    const std::array<V, 4> faced = {V(0), V(1), V(2), V(3)}, edgeOn = {V(4), V(5), V(6), V(7)};
    builder.addFace(faced);
    builder.addFace(edgeOn);
    wem::MeshSection section;
    section.materialSlot = 0;
    builder.addSection(section);
    model.meshes.push_back(std::move(builder.build().mesh));

    PlaceSc2Projections(unit.document, {}, unit.diagnostics);

    const nat::M3Standard* standard = Sc2StandardOf(material);
    REQUIRE(standard != nullptr);
    CHECK(standard->diffuseLayer->uvMapping == nat::M3UVMappingMode::ExplicitUV0);
    const wem::Mesh& mesh = model.meshes.back();
    const auto uv = mesh.attributes.get<Vector2f>(wem::geom::names::uv(0),
                                                  wem::geom::Domain::Halfedge);
    REQUIRE_FALSE(uv.empty());
    const auto spanOf = [&](u32 face) {
        Vector2f least{1e9f, 1e9f}, most{-1e9f, -1e9f};
        wem::geom::HalfedgeId h = mesh.topology().halfedge(wem::geom::FaceId(face));
        for (u32 k = 0; k < 4; ++k, h = mesh.topology().next(h)) {
            least = {std::min(least.x, uv[h.index()].x), std::min(least.y, uv[h.index()].y)};
            most = {std::max(most.x, uv[h.index()].x), std::max(most.y, uv[h.index()].y)};
        }
        return most - least;
    };
    // Four units of a screen 29.9 wide, on both.
    CHECK(spanOf(0).x == Catch::Approx(4.0f / 29.92f).margin(0.001));
    CHECK(spanOf(1).x == Catch::Approx(4.0f / 29.92f).margin(0.001));
    CHECK(spanOf(0).y > 0.05f);
    CHECK(spanOf(1).y > 0.05f);
}

TEST_CASE("sc2 look: other renderers and surfaces that blend keep the formulas", "[sc2_look]") {
    const auto bake = [](const Sc2PbrBakeOptions& options, nat::M3BlendMode blend,
                         nat::M3MaterialFlag flags) {
        Unit unit;
        unit.Layer(unit.standard.diffuseLayer, wem::SurfaceChannel::Color, "Marine_Diffuse.tga",
                   Solid({110, 100, 90, 128}), nat::M3ColorChannelSelect::RGBA);
        unit.Layer(unit.standard.specularLayer, wem::SurfaceChannel::Specular,
                   "Marine_Specular.tga", Solid({120, 120, 130, 255}));
        unit.standard.blendMode = blend;
        unit.standard.flags = flags;
        unit.Bake(options);
        REQUIRE(unit.Baked(wem::PbrSlot::Orm) != nullptr);
        return std::pair{Bytes(*unit.Baked(wem::PbrSlot::Orm)), unit.Rim() != nullptr};
    };
    using Blend = nat::M3BlendMode;
    using Flag = nat::M3MaterialFlag;
    const auto formula = bake({}, Blend::Opaque, Flag::None);
    CHECK_FALSE(formula.second);
    CHECK(bake(kForReforged, Blend::AlphaBlend, Flag::None) == formula);
    CHECK(bake(kForReforged, Blend::Opaque, Flag::Unshaded) == formula);
    const auto solved = bake(kForReforged, Blend::Opaque, Flag::None);
    CHECK(solved.second);
    CHECK(solved.first != formula.first);
}
