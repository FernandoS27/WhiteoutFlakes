// StarCraft II's surfaces solved for Reforged's shader
// (tools/editor/export/sc2_reforged_look.h) and the export that wears them
// (sc2_pbr_export.h, sc2_passes.h). Maps made here and served from memory: no install.

#include "export/sc2_layer_rest.h"
#include "export/sc2_passes.h"
#include "export/sc2_pbr_export.h"
#include "export/sc2_reforged_look.h"

#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/anim/track_read.h>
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
