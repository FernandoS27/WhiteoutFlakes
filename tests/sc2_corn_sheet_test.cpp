// A StarCraft II material baked into a PopcornFX sheet, and what of it moves
// (SC2_CORN_EXPORT_DESIGN.md §7): each rule of `m3_standard.slang` on textures
// of one colour, its answer worked out by hand and apart from what a bake that
// broke the rule would give.

#include "sc2_corn_made.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "export/corn_effect_build.h"
#include "export/corn_lanes.h"
#include "export/m2_corn_writer.h"
#include "export/sc2_corn_gains.h"
#include "export/sc2_corn_lanes.h"
#include "export/sc2_corn_sheet.h"
#include "export/texture_bakes.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace whiteout::flakes;
using sc2corn_test::Shade;
using Catch::Matchers::WithinAbs;
namespace wem = ::whiteout::models::wem;
namespace nat = wem::native;
namespace tx = ::whiteout::textures;
using Rgba = std::array<f32, 4>;

constexpr u32 kWrap = 0x4 | 0x8;
constexpr u32 kClamp = 0x20;
constexpr u32 kMultiplyFlag = 0x80;
constexpr u32 kSolid = 0x400;
constexpr u32 kVertexColour = 0x4;
constexpr u32 kVertexAlpha = 0x8;
/// A byte's step, and the gain it may be read back through.
constexpr f64 kByte = 0.012;

/// The textures a case's layers name.
struct Images {
    std::map<std::string, tx::Texture> all;

    void Flat(const std::string& name, std::array<u8, 4> c, u32 side = 4) {
        Paint(name, side, side, [&](u32, u32) { return c; });
    }
    template <class F>
    void Paint(const std::string& name, u32 w, u32 h, const F& texel) {
        tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h, 1);
        for (u32 y = 0; y < h; ++y)
            for (u32 x = 0; x < w; ++x) {
                const std::array<u8, 4> c = texel(x, y);
                std::memcpy(t.data().data() + (static_cast<std::size_t>(y) * w + x) * 4, c.data(), 4);
            }
        all.insert_or_assign(name, std::move(t));
    }
    Sc2CornTextureFetch Fetch() const {
        return [this](const std::string& path) {
            const auto it = all.find(path);
            return it == all.end() ? nullptr : &it->second;
        };
    }
};

nat::M3TextureLayer LayerOf(const std::string& path, u32 channels = 0, u32 flags = kWrap) {
    nat::M3TextureLayer L;
    L.texturePath = path;
    L.colorType = static_cast<nat::M3ColorChannelSelect>(channels);
    L.flags = static_cast<nat::M3TextureLayerFlag>(flags);
    return L;
}

nat::M3Standard Material(u32 blend) {
    nat::M3Standard m;
    m.blendMode = static_cast<nat::M3BlendMode>(blend);
    return m;
}

/// The middle texel's bytes, 0 to 1.
Rgba Texel(const std::optional<tx::Texture>& t) {
    REQUIRE(t);
    const std::size_t at = (static_cast<std::size_t>(t->height() / 2) * t->width() + t->width() / 2) * 4;
    const std::span<const u8> px = t->data();
    return {px[at] / 255.0f, px[at + 1] / 255.0f, px[at + 2] / 255.0f, px[at + 3] / 255.0f};
}

/// The colour of StarCraft II's the middle texel stands for: the sheet's shade
/// times its gain.
Rgba Middle(const std::optional<tx::Texture>& t, f32 gain) {
    Rgba c = Texel(t);
    for (std::size_t k = 0; k < 3; ++k)
        c[k] = Shade(static_cast<u8>(std::lround(c[k] * 255.0f))) * gain;
    return c;
}

Rgba Baked(const nat::M3Standard& m, const Images& images) {
    const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    REQUIRE(bake.sheet.refusal.empty());
    return Middle(bake.pixels, bake.sheet.gain);
}

void Is(const Rgba& got, f32 r, f32 g, f32 b) {
    INFO(got[0] << " " << got[1] << " " << got[2] << " " << got[3]);
    CHECK_THAT(got[0], WithinAbs(r, kByte));
    CHECK_THAT(got[1], WithinAbs(g, kByte));
    CHECK_THAT(got[2], WithinAbs(b, kByte));
}

/// A document whose clips key a material's values: a two-second sequence and a
/// one-second loop on the world's clock.
struct Keyed {
    static constexpr u32 kSequence = 0;
    static constexpr u32 kLoop = 1;
    wem::Document doc;
    std::vector<u32> sourceOf{0, 1};

    Keyed() {
        wem::Model model;
        wem::Node node;
        node.kind = wem::NodeKind::Bone;
        node.name = "bone";
        model.nodes.add(node);
        doc.models.push_back(std::move(model));
        for (const bool loop : {false, true}) {
            wem::Clip clip;
            clip.name = loop ? "loop" : "Stand";
            clip.model = 0;
            clip.duration = loop ? 1.0f : 2.0f;
            clip.looping = true;
            clip.readRule = wem::ReadRule::Sc2;
            if (loop)
                clip.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
            clip.containers.emplace_back();
            doc.clips.push_back(std::move(clip));
        }
    }

    u32 Key(u32 clip, const std::vector<f32>& times, const std::vector<std::vector<f32>>& values) {
        wem::AnimChannel c;
        // An `animId` of 0 is none.
        c.id = std::max(doc.models[0].animChannels.nextFreeId(), 1u);
        c.target.kind = wem::TrackTarget::Kind::Node;
        c.target.node = 0;
        c.valueType = values.front().size() == 4 ? wem::geom::AttrType::F32x4 : wem::geom::AttrType::F32;
        const std::vector<f32> one(values.front().size(), 1.0f);
        c.initValue.resize(one.size() * sizeof(f32));
        std::memcpy(c.initValue.data(), one.data(), c.initValue.size());
        doc.clips[clip].containers[0].subTracks.push_back(
            CornSubTrack(c.id, wem::Interpolation::Linear, times, values));
        doc.models[0].animChannels.add(c);
        return c.id;
    }

    Sc2MaterialPlan Plan(const nat::M3Standard& m, const Images& images, bool lit = false) const {
        const Sc2MaterialTimelines timelines{doc, doc, 0, sourceOf};
        return PlanSc2Material(m, lit, images.Fetch(), &timelines);
    }
};

/// What a plan's gains @p of multiply to at @p t of the sequence.
f32 GainAt(const Sc2MaterialPlan& plan, const std::vector<Sc2CornProperty>& of, f32 t, u32 clip = Keyed::kSequence) {
    f32 out = 1.0f;
    for (const Sc2CornProperty property : of) {
        const auto made = std::find_if(plan.made.begin(), plan.made.end(),
                                       [&](const Sc2CornMadeSource& s) { return s.property == property; });
        REQUIRE(made != plan.made.end());
        out *= made->at(clip, t)[0];
    }
    return out;
}

} // namespace

TEST_CASE("SC2 sheet: a layer is StarCraft II's, rule by rule", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 128});
    images.Flat("half", {128, 128, 128, 255});
    images.Flat("red", {255, 0, 0, 128});
    constexpr f32 r = 200.0f / 255.0f, g = 100.0f / 255.0f, b = 50.0f / 255.0f, a = 128.0f / 255.0f;
    nat::M3Standard m = Material(1);

    SECTION("one channel goes to all") {
        m.diffuseLayer = LayerOf("paint", 4);
        Is(Baked(m, images), g, g, g);
        m.diffuseLayer = LayerOf("paint", 2);
        Is(Baked(m, images), a, a, a);
        // Luminance is not red.
        m.diffuseLayer = LayerOf("paint", 6);
        const f32 y = 0.3f * r + 0.59f * g + 0.11f * b;
        Is(Baked(m, images), y, y, y);
    }
    SECTION("multiply, add, invert") {
        m.diffuseLayer = LayerOf("paint");
        m.diffuseLayer->rgbMultiply.initValue = 2.0f;
        m.diffuseLayer->rgbAdd.initValue = 0.1f;
        Is(Baked(m, images), 2.0f * r + 0.1f, 2.0f * g + 0.1f, 2.0f * b + 0.1f);
        // Inverted ahead of the multiply.
        m.diffuseLayer->flags = static_cast<nat::M3TextureLayerFlag>(kWrap | 0x10);
        Is(Baked(m, images), 2.0f * (1.0f - r) + 0.1f, 2.0f * (1.0f - g) + 0.1f, 2.0f * (1.0f - b) + 0.1f);
    }
    SECTION("the clamp takes both flags") {
        m.diffuseLayer = LayerOf("paint", 0, kWrap | kClamp);
        m.diffuseLayer->rgbMultiply.initValue = 2.0f;
        Is(Baked(m, images), 2.0f * r, 2.0f * g, 2.0f * b);
        m.diffuseLayer->flags = static_cast<nat::M3TextureLayerFlag>(kWrap | kClamp | kMultiplyFlag);
        Is(Baked(m, images), 1.0f, 2.0f * g, 2.0f * b);
    }
    SECTION("a solid layer is its colour, multiplied like a texel") {
        m.diffuseLayer = LayerOf("", 0, kSolid);
        m.diffuseLayer->color.initValue = nat::M3ColorBGRA{51, 102, 204, 255};
        m.diffuseLayer->rgbMultiply.initValue = 0.5f;
        Is(Baked(m, images), 0.4f, 0.2f, 0.1f);
        // As a mask, its alpha times the map's.
        m.alphaLayer1 = LayerOf("", 0, kSolid);
        m.alphaLayer1->color.initValue = nat::M3ColorBGRA{0, 0, 0, 204};
        m.alphaLayer1->mapAlpha.initValue = 0.5f;
        CHECK_THAT(Baked(m, images)[3], WithinAbs(0.4, kByte));
    }
    SECTION("a textured layer has no colour of its own") {
        m.diffuseLayer = LayerOf("paint");
        m.diffuseLayer->color.initValue = nat::M3ColorBGRA{0, 0, 255, 255};
        Is(Baked(m, images), r, g, b);
    }
    SECTION("a decal lies over by its alpha, whatever the material's op") {
        m.diffuseLayer = LayerOf("half");
        m.decalLayer = LayerOf("red", 1);
        m.layerBlendMode = nat::M3LayerBlendOp::Add;
        const f32 h = 128.0f / 255.0f;
        Is(Baked(m, images), h + (1.0f - h) * a, h * (1.0f - a), h * (1.0f - a));
    }
    SECTION("an emissive folds in or is added") {
        m.diffuseLayer = LayerOf("half");
        m.emissiveLayer1 = LayerOf("paint", 1);
        m.hdrEmissiveMultiplier = 2.0f;
        const f32 h = 128.0f / 255.0f;
        // Folded in, the emissive gain does not touch it.
        m.emissiveBlendMode1 = nat::M3LayerBlendOp::Mod;
        Is(Baked(m, images), h * r, h * g, h * b);
        m.emissiveBlendMode1 = nat::M3LayerBlendOp::Mod2x;
        Is(Baked(m, images), 2.0f * h * r, 2.0f * h * g, 2.0f * h * b);
        m.emissiveBlendMode1 = nat::M3LayerBlendOp::Lerp;
        Is(Baked(m, images), h + (r - h) * a, h + (g - h) * a, h + (b - h) * a);
        m.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
        Is(Baked(m, images), h + 2.0f * a * r, h + 2.0f * a * g, h + 2.0f * a * b);
        m.emissiveBlendMode1 = nat::M3LayerBlendOp::AddNoAlpha;
        Is(Baked(m, images), h + 2.0f * r, h + 2.0f * g, h + 2.0f * b);
        // A second one that multiplies takes the added one, not the colour.
        m.emissiveLayer2 = LayerOf("half");
        m.emissiveBlendMode2 = nat::M3LayerBlendOp::Mod;
        Is(Baked(m, images), h + 2.0f * r * h, h + 2.0f * g * h, h + 2.0f * b * h);
    }
    SECTION("a doodad has no player") {
        m.diffuseLayer = LayerOf("paint", 1);
        const Sc2CornSheetBake unit = BakeSc2CornSheet(m, {}, {}, images.Fetch());
        CHECK(unit.sheet.team == Sc2CornTeam::Added);
        m.materialClass = static_cast<nat::M3MaterialClass>(2);
        const Sc2CornSheetBake doodad = BakeSc2CornSheet(m, {}, {}, images.Fetch());
        CHECK(doodad.sheet.team == Sc2CornTeam::None);
        Is(Middle(doodad.pixels, doodad.sheet.gain), r, g, b);
    }
    SECTION("a world-mapped layer is its texture's mean") {
        images.Paint("stripes", 16, 16, [](u32 x, u32) {
            const u8 v = x < 4 ? 255 : 0;
            return std::array<u8, 4>{v, v, v, 255};
        });
        m.diffuseLayer = LayerOf("stripes");
        m.diffuseLayer->uvMapping = nat::M3UVMappingMode::PlanarWorldZ;
        const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, {}, images.Fetch());
        const std::span<const u8> px = bake.pixels->data();
        for (std::size_t i = 0; i < px.size(); i += 4)
            REQUIRE_THAT(Shade(px[i]), WithinAbs(0.25, 0.005));
    }
}

// A cell keeps the texture's own detail however often it is laid on the quad.
TEST_CASE("SC2 sheet: a tiled layer keeps its detail", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("fine", {255, 255, 255, 255}, 64);
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("fine");
    CHECK(BakeSc2CornSheet(m, {}, {}, images.Fetch()).pixels->width() == 64);
    m.diffuseLayer->uvTiling.initValue = {4.0f, 2.0f};
    const Sc2CornSheetBake tiled = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    CHECK(tiled.pixels->width() == 256);
    CHECK(tiled.pixels->height() == 128);
    // Half a texture across the quad needs half its texels.
    m.diffuseLayer->uvTiling.initValue = {0.5f, 0.5f};
    CHECK(BakeSc2CornSheet(m, {}, {}, images.Fetch()).pixels->width() == 32);
}

// SC2 keeps a normal's x in the alpha and its y in the green.
TEST_CASE("SC2 sheet: a lit sheet has its normal map beside it", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Flat("bump", {10, 90, 20, 180}, 32);
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("paint");
    m.normalLayer = LayerOf("bump");
    const Sc2SheetPlan lit = PlanSc2Material(m, true, images.Fetch()).sheets;
    CHECK(lit.lit);
    const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, lit, images.Fetch());
    CHECK(bake.sheet.lit);
    REQUIRE(bake.normalPixels);
    CHECK(bake.normalPixels->width() == bake.pixels->width());
    const Rgba n = Texel(bake.normalPixels);
    CHECK_THAT(n[0], WithinAbs(180.0 / 255.0, 1e-3));
    CHECK_THAT(n[1], WithinAbs(90.0 / 255.0, 1e-3));
    // A strip's axes are the quad's swapped and turned.
    const Sc2RibbonSheetBake strip = BakeSc2RibbonSheet(m, lit, {}, 0, images.Fetch());
    const Rgba s = Texel(strip.normalPixels);
    CHECK_THAT(s[0], WithinAbs(165.0 / 255.0, 1e-3));
    CHECK_THAT(s[1], WithinAbs(75.0 / 255.0, 1e-3));
    // Unshaded, or an emitter SC2 does not light: none.
    CHECK(!BakeSc2CornSheet(m, {}, PlanSc2Material(m, false, images.Fetch()).sheets, images.Fetch()).normalPixels);
    m.flags = nat::M3MaterialFlag::Unshaded;
    CHECK(!PlanSc2Material(m, true, images.Fetch()).sheets.lit);
}

// Masks past 1 clamp at the draw, after the particle's fade: the sheet keeps
// them divided by a power of two, and the alpha map gives it back.
TEST_CASE("SC2 sheet: a mask past one outlasts the fade", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Flat("mask", {0, 0, 0, 204});
    nat::M3Standard m = Material(3);
    m.diffuseLayer = LayerOf("paint");
    m.alphaLayer1 = LayerOf("mask");
    m.alphaLayer1->rgbMultiply.initValue = 3.0f; // 2.4
    // Nothing fades it: what the draw clamps is all there is.
    CHECK(BakeSc2CornSheet(m, {}, {}, images.Fetch()).sheet.alphaSteps == 0);
    CHECK(Baked(m, images)[3] == 1.0f);
    m.additionalFlags = static_cast<nat::M3MaterialAdditionalFlag>(kVertexAlpha);
    const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    CHECK(bake.sheet.alphaSteps == 2);
    const f32 stored = Middle(bake.pixels, 1.0f)[3];
    CHECK_THAT(stored, WithinAbs(0.6, kByte));
    const CornGeneratedTexture map = Sc2AlphaLutFor(bake.sheet.alphaSteps, false);
    CHECK(Sc2AlphaLutGain(map) == 4.0f);
    // At a quarter of its life left it is still 0.6, where 1 faded is 0.25.
    CHECK_THAT(std::min(1.0f, Sc2AlphaLutGain(map) * stored * 0.25f), WithinAbs(0.6, 0.02));
    // Nor is the map of a WoW cutoff one of them.
    CHECK(Sc2AlphaLutGain(CornGeneratedTexture::CutoffLut) == 0.0f);

    // Read as the pixel shader does, bilinear and clamped: the gain, the clamp
    // and the test, with no bias at the faint end, which layers of smoke add up.
    for (const u32 steps : {0u, 1u, 3u}) {
        const f32 g = std::exp2(static_cast<f32>(steps));
        const tx::Texture plain = CornGeneratedPixels(Sc2AlphaLutFor(steps, false));
        const tx::Texture tested = CornGeneratedPixels(Sc2AlphaLutFor(steps, true));
        const auto read = [](const tx::Texture& lut, f32 alpha, f32 test) {
            return SampleBilinear(lut, {alpha, Sc2AlphaLutCursor(test)}, false, false)[0];
        };
        CHECK(read(plain, 0.0f, 0.0f) == 0.0f);
        CHECK(read(plain, 1.0f, 0.0f) == 1.0f);
        f64 off = 0.0;
        u32 count = 0;
        for (f32 u = 0.0f; u < 0.05f / g; u += 0.0001f, ++count)
            off += read(plain, u, 0.0f) - g * u;
        CHECK(std::fabs(off / count) < 0.0004);
        for (f32 u = 0.01f; u < 0.9f / g; u += 0.0007f) {
            CHECK_THAT(read(plain, u, 0.0f), WithinAbs(g * u, 0.003));
            CHECK_THAT(read(tested, u, 0.0f), WithinAbs(g * u, 0.003));
        }
        CHECK(read(tested, 0.45f / g, 0.5f) == 0.0f);
        CHECK_THAT(read(tested, 0.55f / g, 0.5f), WithinAbs(0.55, 0.004));
    }
}

// Add takes no alpha, so its test is cut into the colour.
TEST_CASE("SC2 sheet: an added material's alpha test cuts its colour", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Paint("mask", 32, 32, [](u32 x, u32) {
        const u8 v = x < 16 ? 60 : 180;
        return std::array<u8, 4>{v, v, v, v};
    });
    nat::M3Standard m = Material(2);
    m.diffuseLayer = LayerOf("paint");
    m.alphaLayer1 = LayerOf("mask");
    m.alphaTestThreshold = 128;
    const auto at = [&](const Sc2CornSheetBake& bake, u32 x) {
        return Shade(bake.pixels->data()[(static_cast<std::size_t>(8) * bake.pixels->width() + x) * 4]);
    };
    const Sc2CornSheetBake added = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    CHECK(added.sheet.transparentType == "AdditiveNoAlpha");
    CHECK(added.sheet.alphaTest == 0.0f);
    CHECK(at(added, 4) == 0.0f);
    CHECK_THAT(at(added, 28), WithinAbs(200.0 / 255.0, kByte));
    // One that weighs the alpha keeps its test for the draw, after the fade.
    m.blendMode = nat::M3BlendMode::AlphaBlend;
    const Sc2CornSheetBake blended = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    CHECK(blended.sheet.alphaTest > 0.5f);
    CHECK_THAT(at(blended, 4), WithinAbs(200.0 / 255.0, kByte));
}

// Light that is only added fades by its colour: the masks go into the sheet's,
// and the particle's alpha into the vertex colour, both ahead of the display's
// curve. What lies over keeps its coverage.
TEST_CASE("SC2 sheet: an added sheet's masks are in its colour", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Flat("mask", {0, 0, 0, 102});
    nat::M3Standard m = Material(3);
    m.diffuseLayer = LayerOf("paint");
    m.alphaLayer1 = LayerOf("mask");
    const Sc2CornSheetBake added = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    CHECK(added.sheet.alphaInColour);
    const Rgba c = Middle(added.pixels, added.sheet.gain);
    Is(c, 80.0f / 255.0f, 40.0f / 255.0f, 20.0f / 255.0f);
    CHECK(c[3] == 1.0f);
    m.blendMode = nat::M3BlendMode::AlphaBlend;
    const Sc2CornSheetBake over = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    CHECK_FALSE(over.sheet.alphaInColour);
    Is(Middle(over.pixels, over.sheet.gain), 200.0f / 255.0f, 100.0f / 255.0f, 50.0f / 255.0f);
    CHECK_THAT(Middle(over.pixels, 1.0f)[3], WithinAbs(0.4, kByte));
}

// A value a clip keys is taken as it is: 0 is off, where an unauthored 0 is 1.
// The curve of the display is matched where most of a sheet's light is: its
// shades weighed by themselves and by their coverage.
TEST_CASE("SC2 sheet: its level is where its light is", "[corn][sc2corn][sheet]") {
    Images images;
    images.Paint("spark", 256, 4, [](u32 x, u32) {
        return x < 64 ? std::array<u8, 4>{255, 128, 0, 255} : std::array<u8, 4>{51, 26, 0, 255};
    });
    images.Paint("half", 256, 4, [](u32 x, u32) {
        return x < 64 ? std::array<u8, 4>{255, 255, 255, 0} : std::array<u8, 4>{255, 255, 255, 255};
    });
    const auto level = [&](const nat::M3Standard& m) {
        return BakeSc2CornSheet(m, {}, {}, images.Fetch()).sheet.level;
    };
    nat::M3Standard m = Material(2);
    m.diffuseLayer = LayerOf("spark");
    // A quarter of it at 1 and the rest at 0.2.
    CHECK_THAT(level(m), WithinAbs((1.0 + 3.0 * 0.04) / (1.0 + 3.0 * 0.2), 0.01));
    // As a share of the brightest, however strong.
    m.diffuseLayer->rgbMultiply.initValue = 4.0f;
    CHECK_THAT(level(m), WithinAbs((1.0 + 3.0 * 0.04) / (1.0 + 3.0 * 0.2), 0.01));
    // What the masks hide does not count.
    m.diffuseLayer->rgbMultiply.initValue = 1.0f;
    m.blendMode = nat::M3BlendMode::AlphaBlend;
    m.alphaLayer1 = LayerOf("half", 2);
    CHECK_THAT(level(m), WithinAbs(0.2, 0.01));
    // One shade alone is its own.
    images.Flat("flat", {90, 90, 90, 255});
    m.diffuseLayer = LayerOf("flat");
    m.alphaLayer1.reset();
    CHECK_THAT(level(m), WithinAbs(90.0 / 255.0, 0.01));
}

TEST_CASE("SC2 gains: a layer keyed at nothing is off", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("glow", {200, 100, 50, 255});
    nat::M3Standard m = Material(2);
    m.emissiveLayer1 = LayerOf("glow");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::AddNoAlpha;
    Keyed keyed;
    CHECK_FALSE(keyed.Plan(m, images).dark);
    Is(Baked(m, images), 200.0f / 255.0f, 100.0f / 255.0f, 50.0f / 255.0f);
    m.emissiveLayer1->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f}, {{0.0f}});
    CHECK(keyed.Plan(m, images).dark);
    // Still at another value, it is baked there and nothing moves.
    Keyed half;
    m.emissiveLayer1->rgbMultiply.animId = half.Key(Keyed::kSequence, {0.0f, 1.0f}, {{0.5f}, {0.5f}});
    const Sc2MaterialPlan plan = half.Plan(m, images);
    CHECK_FALSE(plan.dark);
    CHECK(plan.made.empty());
    const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, plan.sheets, images.Fetch());
    Is(Middle(bake.pixels, bake.sheet.gain), 100.0f / 255.0f, 50.0f / 255.0f, 25.0f / 255.0f);
}

// A pulse is baked at its brightest, and a lane carries its share of that.
TEST_CASE("SC2 gains: a pulsing layer is its peak times a curve", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("glow", {204, 102, 51, 255});
    nat::M3Standard m = Material(2);
    m.emissiveLayer1 = LayerOf("glow");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::AddNoAlpha;
    Keyed keyed;
    m.emissiveLayer1->rgbMultiply.animId =
        keyed.Key(Keyed::kSequence, {0.0f, 1.0f, 2.0f}, {{0.5f}, {3.0f}, {0.0f}});
    const Sc2MaterialPlan plan = keyed.Plan(m, images);
    REQUIRE(plan.made.size() == 1);
    CHECK(plan.made[0].timeline == 0xFFFFFFFFu);
    CHECK(plan.gains.alpha.empty());
    CHECK_FALSE(plan.sheets.split());
    const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, plan.sheets, images.Fetch());
    const Rgba peak = Middle(bake.pixels, bake.sheet.gain);
    Is(peak, 2.4f, 1.2f, 0.6f);
    for (const auto& [t, multiply] : {std::pair{0.0f, 0.5f}, {0.5f, 1.75f}, {1.0f, 3.0f}, {1.5f, 1.5f}})
        CHECK_THAT(peak[0] * GainAt(plan, plan.gains.colour, t), WithinAbs(0.8 * multiply, 0.02));
    // What it holds with no lane left: its average, not its peak.
    CHECK_THAT(plan.made[0].held[0], WithinAbs((1.75 + 1.5) / 2.0 / 3.0, 0.01));
}

TEST_CASE("SC2 gains: two masks make one curve", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Flat("mask", {255, 255, 255, 255});
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("paint");
    m.alphaLayer1 = LayerOf("mask");
    m.alphaLayer2 = LayerOf("mask");
    Keyed keyed;
    m.alphaLayer1->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{1.0f}, {0.0f}});
    m.alphaLayer2->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f}, {1.0f}});
    const Sc2MaterialPlan plan = keyed.Plan(m, images);
    REQUIRE(plan.made.size() == 1);
    CHECK(plan.gains.alpha.size() == 1);
    CHECK(plan.gains.colour.empty());
    CHECK(plan.sheets.alphaMoves);
    for (const f32 t : {0.0f, 0.5f, 1.0f, 1.6f})
        CHECK_THAT(GainAt(plan, plan.gains.alpha, t), WithinAbs((1.0 - t / 2.0) * (t / 2.0), 0.02));

    // One on the world's clock has a lane of its own.
    m.alphaLayer2->rgbMultiply.animId = keyed.Key(Keyed::kLoop, {0.0f, 1.0f}, {{0.0f}, {1.0f}});
    const Sc2MaterialPlan apart = keyed.Plan(m, images);
    REQUIRE(apart.made.size() == 2);
    CHECK(apart.gains.alpha.size() == 2);
    CHECK(std::count_if(apart.made.begin(), apart.made.end(),
                        [](const Sc2CornMadeSource& s) { return s.timeline == Keyed::kLoop; }) == 1);
}

// Two layers added together and moving apart are no sheet times a curve: the
// second renderer adds one, and a third shares its curve.
TEST_CASE("SC2 gains: layers that brighten apart take a second sheet", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("red", {204, 0, 0, 255});
    images.Flat("green", {0, 204, 0, 255});
    images.Flat("blue", {0, 0, 204, 255});
    nat::M3Standard m = Material(2);
    m.diffuseLayer = LayerOf("red");
    m.emissiveLayer1 = LayerOf("green");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::AddNoAlpha;
    Keyed keyed;
    const u32 rise = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f}, {1.0f}});
    const u32 fall = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{1.0f}, {0.0f}});
    m.diffuseLayer->rgbMultiply.animId = rise;

    const auto drawn = [&](const Sc2MaterialPlan& plan, f32 t) {
        const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, plan.sheets, images.Fetch());
        const Rgba first = Middle(bake.pixels, bake.sheet.gain);
        const f32 g0 = GainAt(plan, plan.gains.colour, t);
        std::array<f32, 3> out{first[0] * g0, first[1] * g0, first[2] * g0};
        if (bake.add) {
            const Rgba second = Middle(bake.addPixels, bake.add->gain);
            const f32 g1 = GainAt(plan, plan.gains.add, t);
            for (int k = 0; k < 3; ++k)
                out[k] += second[k] * g1;
        }
        return out;
    };

    // Together: one sheet.
    m.emissiveLayer1->rgbMultiply.animId = rise;
    const Sc2MaterialPlan same = keyed.Plan(m, images);
    CHECK(same.made.size() == 1);
    CHECK_FALSE(same.sheets.split());

    m.emissiveLayer1->rgbMultiply.animId = fall;
    const Sc2MaterialPlan two = keyed.Plan(m, images);
    CHECK(two.made.size() == 2);
    REQUIRE(two.sheets.split());
    for (const f32 t : {0.0f, 0.5f, 1.5f}) {
        const std::array<f32, 3> c = drawn(two, t);
        CHECK_THAT(c[0], WithinAbs(0.8 * t / 2.0, 0.02));
        CHECK_THAT(c[1], WithinAbs(0.8 * (1.0 - t / 2.0), 0.02));
    }

    // Three ways apart: the first keeps its own, the others their sum's.
    m.emissiveLayer2 = LayerOf("blue");
    m.emissiveBlendMode2 = nat::M3LayerBlendOp::AddNoAlpha;
    m.emissiveLayer2->rgbMultiply.animId =
        keyed.Key(Keyed::kSequence, {0.0f, 1.0f, 2.0f}, {{0.0f}, {0.5f}, {0.0f}});
    const Sc2MaterialPlan three = keyed.Plan(m, images);
    CHECK(three.made.size() == 2);
    REQUIRE(three.sheets.split());
    CHECK_THAT(drawn(three, 0.5f)[0], WithinAbs(0.2, 0.02));
    CHECK_THAT(drawn(three, 0.0f)[1], WithinAbs(0.8, 0.02));
    CHECK(std::any_of(three.notes.begin(), three.notes.end(),
                      [](const std::string& n) { return n.find("curve of their sum") != std::string::npos; }));
}

// SC2 lights the colour and adds the glow after the light.
TEST_CASE("SC2 gains: a lit sheet's glow is drawn unlit over it", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Flat("glow", {0, 60, 0, 255});
    images.Flat("tint", {128, 128, 128, 255});
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("paint");
    m.emissiveLayer1 = LayerOf("glow");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::AddNoAlpha;
    Keyed keyed;
    const Sc2MaterialPlan plan = keyed.Plan(m, images, true);
    CHECK(plan.made.empty());
    REQUIRE(plan.sheets.split());
    const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, plan.sheets, images.Fetch());
    CHECK(bake.sheet.lit);
    REQUIRE(bake.add);
    CHECK_FALSE(bake.add->lit);
    CHECK(bake.add->transparentType.empty()); // Additive, by its alpha
    Is(Middle(bake.pixels, bake.sheet.gain), 200.0f / 255.0f, 100.0f / 255.0f, 50.0f / 255.0f);
    Is(Middle(bake.addPixels, bake.add->gain), 0.0f, 60.0f / 255.0f, 0.0f);
    // One that multiplies is under the light with the colour, and an unlit
    // emitter's stay in one sheet.
    CHECK_FALSE(keyed.Plan(m, images, false).sheets.split());
    m.emissiveLayer1 = LayerOf("tint");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::Mod;
    CHECK_FALSE(keyed.Plan(m, images, true).sheets.split());
}

// A looping clip plays each track round its own last key, not the clip's end.
TEST_CASE("SC2 gains: a short track goes round in a long clip", "[corn][sc2corn][sheet]") {
    Keyed keyed;
    const u32 id = keyed.Key(Keyed::kSequence, {0.0f, 0.5f}, {{0.0f}, {1.0f}});
    const wem::Clip& clip = keyed.doc.clips[Keyed::kSequence];
    const wem::AnimChannel& channel = *keyed.doc.models[0].animChannels.find(id);
    for (const f32 t : {0.25f, 0.75f, 1.25f, 1.75f})
        CHECK_THAT(Sc2ChannelAt(clip, channel, t)[0], WithinAbs(0.5, 0.01));
    CHECK_THAT(Sc2ChannelAt(clip, channel, 0.6f)[0], WithinAbs(0.2, 0.01));
    std::vector<f32> times;
    Sc2ChannelTimes(clip, channel, times);
    CHECK(std::count_if(times.begin(), times.end(), [](f32 t) { return std::fabs(t - 1.5f) < 0.01f; }) >= 2);
}

// Where the lanes run out a gain holds its average and the log says so; the
// emitter is never refused for one.
TEST_CASE("SC2 gains: a gain with no lane left holds its average", "[corn][sc2corn][sheet]") {
    Keyed keyed;
    wem::Node node;
    node.kind = wem::NodeKind::Sc2ParticleEmitter;
    node.name = "fx";
    node.parent = 0;
    node.payload = wem::Sc2ParticleEmitterPayload{};
    keyed.doc.models[0].nodes.add(node);
    const auto made = [](u32 n, u32 timeline, bool spare) {
        Sc2CornMadeSource s;
        s.property = Sc2CornMadeProperty(n);
        s.timeline = timeline;
        s.rest = {1.0f};
        s.at = [n](u32, f32 t) { return std::vector<f32>{std::sin(t * (3.0f + static_cast<f32>(n)))}; };
        s.times = [](u32, std::vector<f32>& times) {
            for (int k = 0; k <= 10; ++k)
                times.push_back(0.1f * static_cast<f32>(k));
        };
        if (spare) {
            s.held = {0.25f};
            s.dropped = "held";
        }
        return s;
    };
    // The sequences ride the clock; the loop has a value more than the lanes left.
    Sc2CornLaneInputs inputs;
    for (u32 n = 0; n < 9; ++n)
        inputs.made.push_back(made(n, 0xFFFFFFFFu, false));
    for (u32 n = 20; n < 27; ++n)
        inputs.made.push_back(made(n, Keyed::kLoop, n >= 25));
    const Sc2CornLanePlan plan = PlanSc2CornLanes(keyed.doc, 0, 1, inputs);
    CHECK_FALSE(plan.overflow);
    const Sc2CornRead* last = plan.find(Sc2CornMadeProperty(26));
    REQUIRE(last != nullptr);
    CHECK_FALSE(last->animated);
    CHECK(last->value[0] == 0.25f);
    CHECK(plan.find(Sc2CornMadeProperty(20))->animated);
    CHECK(std::count(plan.notes.begin(), plan.notes.end(), std::string("held")) == 1);
}
