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
#include "export/sc2_corn_reads.h"
#include "export/sc2_corn_sheet.h"
#include "export/texture_bakes.h"
#include "export/texture_codec.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/textures/dds/parser.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace whiteout::flakes;
using sc2corn_test::Shade;
using sc2corn_test::Shown;
using Catch::Matchers::WithinAbs;
namespace wem = ::whiteout::models::wem;
namespace nat = wem::native;
namespace tx = ::whiteout::textures;
using Rgba = std::array<f32, 4>;

constexpr u32 kWrap = 0x4 | 0x8;
constexpr u32 kClamp = 0x20;
constexpr u32 kMultiplyFlag = 0x40;
constexpr u32 kAddFlag = 0x80;
constexpr u32 kSolid = 0x400;
constexpr u32 kVertexColour = 0x4;
constexpr u32 kVertexAlpha = 0x8;
/// A byte's step, and the gain it may be read back through.
constexpr f64 kByte = 0.012;

/// A generated lookup as the game has it: out of the file the export writes.
tx::Texture Lookup(CornGeneratedTexture which) {
    const EncodedTexture file = EncodeCornLookup(which);
    REQUIRE(file);
    auto read = tx::dds::Parser().parse(file.bytes);
    REQUIRE(read);
    return read->copyAsFormat(tx::PixelFormat::RGBA8);
}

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

/// With the flags its multiply and add are read under.
nat::M3TextureLayer LayerOf(const std::string& path, u32 channels = 0, u32 flags = kWrap) {
    nat::M3TextureLayer L;
    L.texturePath = path;
    L.colorType = static_cast<nat::M3ColorChannelSelect>(channels);
    L.flags = static_cast<nat::M3TextureLayerFlag>(flags | kMultiplyFlag | kAddFlag);
    L.rgbMultiply.initValue = 1.0f;
    return L;
}

nat::M3Standard Material(u32 blend) {
    nat::M3Standard m;
    m.hdrEmissiveMultiplier = 1.0f; // zero draws no emissive, as in the game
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

    u32 Key(u32 clip, const std::vector<f32>& times, const std::vector<std::vector<f32>>& values, bool step = false) {
        wem::AnimChannel c;
        // An `animId` of 0 is none.
        c.id = std::max(doc.models[0].animChannels.nextFreeId(), 1u);
        c.target.kind = wem::TrackTarget::Kind::Node;
        c.target.node = 0;
        const std::size_t size = values.front().size();
        c.valueType = size == 4   ? wem::geom::AttrType::F32x4
                      : size == 3 ? wem::geom::AttrType::F32x3
                      : size == 2 ? wem::geom::AttrType::F32x2
                                  : wem::geom::AttrType::F32;
        // An offset or an angle rests at none, a value at one.
        const std::vector<f32> one(size, size == 2 || size == 3 ? 0.0f : 1.0f);
        c.initValue.resize(one.size() * sizeof(f32));
        std::memcpy(c.initValue.data(), one.data(), c.initValue.size());
        doc.clips[clip].containers[0].subTracks.push_back(
            CornSubTrack(c.id, step ? wem::Interpolation::Step : wem::Interpolation::Linear, times, values));
        doc.models[0].animChannels.add(c);
        return c.id;
    }

    /// A flip-book's frames, which hold until the next.
    u32 Frames(u32 clip, const std::vector<f32>& times, const std::vector<u32>& frames) {
        std::vector<std::vector<f32>> bits;
        for (const u32 frame : frames)
            bits.push_back({std::bit_cast<f32>(frame)});
        const u32 id = Key(clip, times, bits, true);
        for (wem::AnimChannel& c : doc.models[0].animChannels.channels)
            if (c.id == id) {
                c.valueType = wem::geom::AttrType::U32;
                std::fill(c.initValue.begin(), c.initValue.end(), decltype(c.initValue)::value_type{});
            }
        return id;
    }

    Sc2MaterialPlan Plan(const nat::M3Standard& m, const Images& images, bool lit = false,
                         const Sc2CornFlipbook* quad = nullptr) const {
        const Sc2MaterialTimelines timelines{doc, doc, 0, sourceOf, quad};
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
        // The diffuse adds by its alpha, which is that channel too.
        Is(Baked(m, images), g * g, g * g, g * g);
        m.diffuseLayer = LayerOf("paint", 2);
        Is(Baked(m, images), a * a, a * a, a * a);
        // Luminance is not red.
        m.diffuseLayer = LayerOf("paint", 6);
        const f32 y = 0.3f * r + 0.59f * g + 0.11f * b;
        Is(Baked(m, images), y * y, y * y, y * y);
    }
    SECTION("multiply, add, invert") {
        m.diffuseLayer = LayerOf("paint");
        m.diffuseLayer->rgbMultiply.initValue = 2.0f;
        m.diffuseLayer->rgbAdd.initValue = 0.1f;
        // On the alpha as on the colour, which it weighs.
        const auto through = [](f32 v, f32 alpha) { return (2.0f * v + 0.1f) * (2.0f * alpha + 0.1f); };
        Is(Baked(m, images), through(r, 1.0f), through(g, 1.0f), through(b, 1.0f));
        // Inverted ahead of the multiply, the alpha with it.
        m.diffuseLayer->flags |= static_cast<nat::M3TextureLayerFlag>(0x10);
        Is(Baked(m, images), through(1.0f - r, 0.0f), through(1.0f - g, 0.0f), through(1.0f - b, 0.0f));
        // Neither is read without its flag.
        m.diffuseLayer->flags = static_cast<nat::M3TextureLayerFlag>(kWrap);
        Is(Baked(m, images), r, g, b);
    }
    SECTION("the clamp takes both flags") {
        m.diffuseLayer = LayerOf("paint");
        m.diffuseLayer->rgbMultiply.initValue = 2.0f;
        Is(Baked(m, images), 4.0f * r, 4.0f * g, 4.0f * b);
        m.diffuseLayer->flags |= static_cast<nat::M3TextureLayerFlag>(kClamp);
        Is(Baked(m, images), 1.0f, 2.0f * g, 2.0f * b);
    }
    SECTION("a solid layer is its colour, multiplied like a texel") {
        m.diffuseLayer = LayerOf("", 0, kSolid);
        m.diffuseLayer->color.initValue = nat::M3ColorBGRA{51, 102, 204, 255};
        m.diffuseLayer->rgbMultiply.initValue = 0.5f;
        Is(Baked(m, images), 0.2f, 0.1f, 0.05f); // halved in its alpha too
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
        Is(Middle(doodad.pixels, doodad.sheet.gain), r * a, g * a, b * a);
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

// The environment is one colour through its mask, on what the emissives left
// (`ApplyEnv`, psmaterial.fx:79-88).
TEST_CASE("SC2 sheet: the environment shades it through its mask", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("base", {51, 102, 51, 255});
    images.Flat("glow", {26, 26, 26, 255});
    images.Flat("mask", {255, 128, 64, 128}); // 1, 0.5, 0.25 and half
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("base");
    m.emissiveLayer1 = LayerOf("glow");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
    m.environmentLayer = LayerOf("", 0, kSolid);
    m.environmentLayer->color.initValue = {51, 102, 204, 255}; // blue, green, red: 0.2, 0.4, 0.8
    m.environmentMaskLayer = LayerOf("mask", 4);
    m.layerBlendMode = nat::M3LayerBlendOp::Add;
    SECTION("added, and no emissive of it") {
        m.hdrEmissiveMultiplier = 2.0f;
        Is(Baked(m, images), 0.4f + 0.4f, 0.6f + 0.2f, 0.4f + 0.1f);
        // The constant alone is not read; beside a lit part it is.
        m.hdrEnvironmentConstant = 0.25f;
        Is(Baked(m, images), 0.4f + 0.4f, 0.6f + 0.2f, 0.4f + 0.1f);
        m.hdrEnvironmentDiffuse = 0.25f;
        Is(Baked(m, images), 0.4f + 0.2f, 0.6f + 0.1f, 0.4f + 0.05f);
    }
    SECTION("a mask of all four channels weighs its colour by its alpha") {
        m.environmentMaskLayer = LayerOf("mask", 1);
        Is(Baked(m, images), 0.3f + 0.4f, 0.5f + 0.1f, 0.3f + 0.025f);
    }
    SECTION("no mask lets it all through, by its own alpha") {
        m.environmentMaskLayer.reset();
        Is(Baked(m, images), 0.3f + 0.8f, 0.5f + 0.4f, 0.3f + 0.2f);
        // Its multiplier is in both.
        m.environmentLayer->rgbMultiply.initValue = 0.5f;
        Is(Baked(m, images), 0.3f + 0.2f, 0.5f + 0.1f, 0.3f + 0.05f);
    }
    SECTION("multiplied into all of it, or laid over it") {
        m.layerBlendMode = nat::M3LayerBlendOp::Mod;
        Is(Baked(m, images), 0.3f * 0.4f, 0.5f * 0.2f, 0.3f * 0.1f);
        m.layerBlendMode = nat::M3LayerBlendOp::Lerp;
        Is(Baked(m, images), 0.55f, 0.45f, 0.25f);
    }
    SECTION("the other ops leave it out") {
        m.layerBlendMode = nat::M3LayerBlendOp::Mod2x;
        Is(Baked(m, images), 0.3f, 0.5f, 0.3f);
    }
    SECTION("a picture is what faces the camera from the south and above") {
        // Its top is the sky, and the middle of it neither east nor west.
        images.Paint("sky", 32, 32, [](u32 x, u32 y) {
            return y < 9 && x > 10 && x < 21 ? std::array<u8, 4>{204, 102, 51, 255} : std::array<u8, 4>{0, 0, 0, 255};
        });
        m.environmentLayer = LayerOf("sky", 0, 0);
        m.environmentLayer->uvMapping = static_cast<nat::M3UVMappingMode>(3);
        const Rgba flat = Baked(m, images);
        Is(flat, 0.3f + 0.4f, 0.5f + 0.2f, 0.3f + 0.1f);
        tx::Texture cube = tx::Texture::createCube(tx::PixelFormat::RGBA8, 32, 1);
        for (std::size_t i = 0; i < 32 * 32; ++i)
            for (u32 face = 0; face < 6; ++face) {
                const std::array<u8, 4> c =
                    face == 4 && i >= 16 * 32 ? std::array<u8, 4>{204, 102, 51, 255} : std::array<u8, 4>{0, 0, 0, 255};
                std::memcpy(cube.mipData(0, face).data() + i * 4, c.data(), 4);
            }
        images.all.insert_or_assign("cube", std::move(cube));
        m.environmentLayer->texturePath = "cube";
        Is(Baked(m, images), 0.3f + 0.4f, 0.5f + 0.2f, 0.3f + 0.1f);
        // One that is not there says nothing.
        m.environmentLayer->texturePath = "lost";
        Is(Baked(m, images), 0.3f, 0.5f, 0.3f);
    }
}

// Its mask moves as any layer does.
TEST_CASE("SC2 gains: the environment's mask scrolls, pulses and parts", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("base", {51, 51, 51, 255});
    images.Flat("glow", {128, 0, 0, 255});
    images.Paint("mask", 32, 32, [](u32 x, u32) { return std::array<u8, 4>{0, static_cast<u8>(x < 16 ? 255 : 0), 0, 255}; });
    Keyed keyed;
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("base");
    m.environmentLayer = LayerOf("", 0, kSolid);
    m.environmentLayer->color.initValue = {0, 0, 204, 255};
    m.environmentMaskLayer = LayerOf("mask", 4);
    m.layerBlendMode = nat::M3LayerBlendOp::Add;
    SECTION("a pulse takes a second sheet, over a colour that holds") {
        m.environmentMaskLayer->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f}, {1.0f}});
        const Sc2MaterialPlan plan = keyed.Plan(m, images);
        REQUIRE(plan.sheets.split());
        CHECK(plan.gains.colour.empty());
        CHECK_THAT(GainAt(plan, plan.gains.add, 0.5f), WithinAbs(0.25, 0.01));
        m.layerBlendMode = nat::M3LayerBlendOp::Lerp;
        const Sc2MaterialPlan over = keyed.Plan(m, images);
        CHECK_FALSE(over.sheets.split());
    }
    SECTION("one that is not added takes the glow in with it") {
        m.emissiveLayer1 = LayerOf("glow");
        m.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
        m.layerBlendMode = nat::M3LayerBlendOp::Mod;
        m.emissiveLayer1->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f}, {1.0f}});
        const Sc2MaterialPlan plan = keyed.Plan(m, images);
        CHECK_FALSE(plan.sheets.split());
        CHECK_FALSE(plan.dark);
    }
    SECTION("a scroll is phases on a quad, and a rate on a strip") {
        m.environmentMaskLayer->uvOffset.animId =
            keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {1.0f, 0.0f}});
        const Sc2CornFlipbook quad{};
        CHECK(keyed.Plan(m, images, false, &quad).sheets.phases.size() > 4);
        const auto scrolls = Sc2RibbonLayerScrolls(m);
        CHECK(scrolls[static_cast<std::size_t>(Sc2SheetLayer::Emissive2)].animId ==
              m.environmentMaskLayer->uvOffset.animId);
        const Sc2RibbonSheetBake strip = BakeSc2RibbonSheet(m, {}, {0, 0, 0, 1, 0, 0}, 0, images.Fetch());
        REQUIRE(strip.add);
        CHECK(strip.sheet.scroll == 0);
        CHECK(strip.add->scroll == 1);
    }
}

// A fresnel reads the shading normal, and so the normal map's tilt.
TEST_CASE("SC2 sheet: a normal map tilts a quad's fresnel", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("glow", {255, 255, 255, 255});
    // Flat on the left; on the right 0.8 to a side, which leaves it at 0.6.
    images.Paint("bumps", 32, 32, [](u32 x, u32) {
        return std::array<u8, 4>{0, 128, 0, static_cast<u8>(x < 16 ? 128 : 230)};
    });
    nat::M3Standard m = Material(3);
    m.diffuseLayer = LayerOf("glow");
    nat::M3TextureLayer& glow = *m.diffuseLayer;
    glow.fresnelMode = static_cast<nat::M3FresnelMode>(1);
    glow.fresnelExponent = 1.0f;
    glow.fresnelMax = 1.0f;
    const auto shades = [&](const Sc2SheetPlan& plan) {
        const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, plan, images.Fetch());
        REQUIRE(bake.pixels);
        CHECK_FALSE(bake.normalPixels);
        const std::span<const u8> px = bake.pixels->data();
        const std::size_t row = std::size_t{bake.pixels->height() / 2} * bake.pixels->width();
        return std::pair{Shade(px[(row + bake.pixels->width() / 4) * 4]) * bake.sheet.gain,
                         Shade(px[(row + bake.pixels->width() * 3 / 4) * 4]) * bake.sheet.gain};
    };
    SECTION("the rim is where the map tilts") {
        CHECK_THAT(shades({}).first, WithinAbs(0.0, 0.01));
        CHECK_THAT(shades({}).second, WithinAbs(0.0, 0.01));
        m.normalLayer = LayerOf("bumps");
        CHECK_THAT(shades({}).first, WithinAbs(0.0, 0.02));
        CHECK_THAT(shades({}).second, WithinAbs(0.4 * 0.4, 0.02)); // on the colour and on its alpha
        glow.fresnelMode = static_cast<nat::M3FresnelMode>(2);
        CHECK_THAT(shades({}).first, WithinAbs(1.0, 0.02));
        CHECK_THAT(shades({}).second, WithinAbs(0.6 * 0.6, 0.02));
    }
    SECTION("what shows at its rim alone is not dark") {
        CHECK(PlanSc2Material(m, false, images.Fetch()).dark);
        m.normalLayer = LayerOf("bumps");
        CHECK_FALSE(PlanSc2Material(m, false, images.Fetch()).dark);
    }
    SECTION("an eye that leans, over the ways the quad may turn") {
        m.normalLayer = LayerOf("bumps");
        glow.fresnelMode = static_cast<nat::M3FresnelMode>(2);
        glow.fresnelMask = {1.0f, 1.0f, 1.0f};
        glow.flags = static_cast<nat::M3TextureLayerFlag>(kWrap | 0x20000 | 0x4000);
        // Turned right round to look from behind, it sees nothing of the front.
        glow.fresnelRotation = {std::numbers::pi_v<f32>, 0.0f};
        CHECK_THAT(shades({}).first, WithinAbs(0.0, 0.02));
        // From the quad's side: nothing of the flat, and half of the turns of
        // what is tilted 0.8.
        glow.fresnelRotation = {0.5f * std::numbers::pi_v<f32>, 0.0f};
        CHECK_THAT(shades({}).first, WithinAbs(0.0, 0.02));
        CHECK_THAT(shades({}).second, WithinAbs(std::pow(0.8 / std::numbers::pi, 2.0), 0.02));
        // Moved south and up, as a light from there: past 1 on the flat.
        glow.fresnelRotation = {0.0f, 0.0f};
        glow.fresnelTranslation = {0.0f, -0.707f, -0.707f};
        CHECK_THAT(shades({}).first, WithinAbs(1.0, 0.02));
        CHECK_THAT(shades({}).second, WithinAbs(0.596 * 0.596, 0.02));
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

// A fresnel reads how far the surface turns from the camera: not at all on a
// quad, and across a tube as its faces do, on either wall.
TEST_CASE("SC2 sheet: a tube's fresnel follows its faces", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Flat("mask", {255, 255, 255, 255});
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("paint");
    m.alphaLayer1 = LayerOf("mask");
    m.alphaLayer1->fresnelMode = static_cast<nat::M3FresnelMode>(2);
    m.alphaLayer1->fresnelExponent = 1.0f;
    m.alphaLayer1->fresnelMin = 0.0f;
    m.alphaLayer1->fresnelMax = 1.0f;
    const auto notes = [](const Sc2RibbonSheetBake& b) {
        return std::count(b.sheet.look.notes.begin(), b.sheet.look.notes.end(),
                          std::string("its fresnel layer is baked at a facing view"));
    };
    const Sc2SheetPlan plan = PlanSc2Material(m, false, images.Fetch()).sheets;
    const Sc2RibbonSheetBake flat = BakeSc2RibbonSheet(m, plan, {}, 0, images.Fetch());
    CHECK(Texel(flat.pixels)[3] > 0.99f);
    CHECK(notes(flat) == 1);
    images.Flat("mask", {255, 255, 255, 255}, 64);
    const Sc2RibbonSheetBake tube = BakeSc2RibbonSheet(m, plan, {}, 16, images.Fetch());
    CHECK(notes(tube) == 0);
    REQUIRE(tube.far);
    for (const Sc2RibbonSheetBake* wall : std::initializer_list<const Sc2RibbonSheetBake*>{&tube, tube.far.get()}) {
        REQUIRE(wall->pixels);
        const tx::Texture& t = *wall->pixels;
        REQUIRE(t.height() >= 16);
        // Three faces to each side of the middle one: out to 78.75 degrees.
        const f64 reach = std::sin(3.5 * 2.0 * 3.14159265358979 / 16.0);
        for (u32 y = 0; y < t.height(); ++y) {
            INFO("row " << y << " of " << t.height());
            const f64 x = (2.0 * (y + 0.5) / t.height() - 1.0) * reach;
            CHECK_THAT(t.data()[static_cast<std::size_t>(y) * t.width() * 4 + 3] / 255.0,
                       WithinAbs(std::sqrt(1.0 - x * x), 0.05));
        }
    }
}

// The holographic reaver's arms: a lit tube whose only light is a plain colour
// at its rim, which a surface that faces the camera has none of.
TEST_CASE("SC2 sheet: a tube glows at its rim alone", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {120, 90, 110, 255}, 64);
    nat::M3Standard m = Material(0);
    m.diffuseLayer = LayerOf("paint");
    nat::M3TextureLayer glow;
    glow.flags = static_cast<nat::M3TextureLayerFlag>(0x400); // a plain colour
    glow.color.initValue = {0, 54, 255, 255};          // blue first
    glow.fresnelMode = static_cast<nat::M3FresnelMode>(1);
    glow.fresnelExponent = 1.0f;
    glow.fresnelMin = 0.0f;
    glow.fresnelMax = 1.0f;
    m.emissiveLayer1 = glow;
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
    CHECK(!PlanSc2Material(m, true, images.Fetch()).sheets.split());
    const Sc2SheetPlan plan = PlanSc2Material(m, true, images.Fetch(), nullptr, true).sheets;
    CHECK(plan.lit);
    REQUIRE(plan.split());
    const Sc2RibbonSheetBake tube = BakeSc2RibbonSheet(m, plan, {}, 16, images.Fetch());
    REQUIRE(tube.addPixels);
    const tx::Texture& t = *tube.addPixels;
    const auto red = [&](u32 y) { return t.data()[static_cast<std::size_t>(y) * t.width() * 4]; };
    // The term scales the layer's alpha too, by which Add weighs it: squared.
    // The outermost row looks at a wall 74 degrees off the camera.
    const f64 rim = std::pow(1.0 - std::cos(74.0 * std::numbers::pi / 180.0), 2.0);
    CHECK_THAT(red(0) / 255.0, WithinAbs(std::pow(rim, 1.4 / 2.2), 0.05));
    CHECK(red(t.height() / 2) == 0);
    CHECK_THAT(red(t.height() - 1) / 255.0, WithinAbs(std::pow(rim, 1.4 / 2.2), 0.05));
}

// What adds to a strip slides at its own rate as a second one; in one sheet the
// leading layer's rate moves it, and a mask at another holds at rest.
TEST_CASE("SC2 sheet: the terms of a strip slide each at its own rate", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("red", {200, 0, 0, 255});
    images.Flat("blue", {0, 0, 200, 255});
    images.Paint("mask", 4, 8, [](u32, u32 y) { return std::array<u8, 4>{255, 255, 255, static_cast<u8>(y < 4 ? 255 : 51)}; });
    const auto noted = [](const Sc2RibbonSheetBake& b, const char* what) {
        const auto& notes = b.sheet.look.notes;
        return std::any_of(notes.begin(), notes.end(),
                           [&](const std::string& n) { return n.find(what) != std::string::npos; });
    };
    nat::M3Standard m = Material(2);
    m.emissiveLayer1 = LayerOf("red");
    m.emissiveLayer2 = LayerOf("blue");
    m.emissiveBlendMode1 = m.emissiveBlendMode2 = nat::M3LayerBlendOp::Add;
    // By layer: diffuse, decal, the two emissives, the two masks.
    const Sc2RibbonSheetBake two = BakeSc2RibbonSheet(m, {}, {0, 0, 1, 2, 0, 0}, 0, images.Fetch());
    REQUIRE(two.add);
    CHECK(two.sheet.scroll == 1);
    CHECK(two.add->scroll == 2);
    CHECK(Texel(two.pixels)[0] > 0.0f);
    CHECK(Texel(two.pixels)[2] == 0.0f);
    CHECK(Texel(two.addPixels)[0] == 0.0f);
    CHECK(Texel(two.addPixels)[2] > 0.0f);
    CHECK(noted(two, "second, additive strip"));
    CHECK(!noted(two, "several rates"));
    // Alike, they stay one; one times the other cannot part.
    const Sc2RibbonSheetBake one = BakeSc2RibbonSheet(m, {}, {0, 0, 1, 1, 0, 0}, 0, images.Fetch());
    CHECK(!one.add);
    CHECK(one.sheet.scroll == 1);
    m.emissiveBlendMode2 = nat::M3LayerBlendOp::Mod;
    const Sc2RibbonSheetBake product = BakeSc2RibbonSheet(m, {}, {0, 0, 1, 2, 0, 0}, 0, images.Fetch());
    CHECK(!product.add);
    CHECK(product.sheet.scroll == 1);
    CHECK(noted(product, "several rates"));
    // The colour's rate and the emissive's; a mask of either follows it.
    m.diffuseLayer = LayerOf("blue");
    m.emissiveLayer2.reset();
    m.alphaLayer1 = LayerOf("mask");
    const Sc2RibbonSheetBake masked = BakeSc2RibbonSheet(m, {}, {3, 0, 1, 0, 1, 0}, 0, images.Fetch());
    REQUIRE(masked.add);
    CHECK(masked.sheet.scroll == 3);
    CHECK(masked.add->scroll == 1);
    // Beside the colour it slides at its own rate, out of the sheet.
    REQUIRE(masked.sheet.wipes.size() == 1);
    CHECK(masked.sheet.wipes[0].rate == 1);
    CHECK(masked.add->wipes.empty());
    CHECK(!noted(masked, "several rates"));
    // So does one that slides alone, over a sheet that holds.
    const Sc2RibbonSheetBake still = BakeSc2RibbonSheet(m, {}, {0, 0, 0, 0, 2, 0}, 0, images.Fetch());
    CHECK(!still.add);
    CHECK(still.sheet.scroll == 0);
    CHECK(still.sheet.wipes.size() == 1);
}

// A gradient slid along a beam uncovers it. Baked where it starts, before the
// beam's end, it left Diablo's and Thrall's beams unseen for good.
TEST_CASE("SC2 sheet: a mask that uncovers a beam slides by itself", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("beam", {200, 100, 50, 255}, 16);
    images.Paint("noise", 64, 64, [](u32 x, u32 y) {
        return std::array<u8, 4>{255, 255, 255, static_cast<u8>(128 + 100 * (((x / 8) ^ (y / 8)) & 1))};
    });
    // Down it from nothing to all, and thinner to its sides.
    const auto grade = [](f32 at) { return std::clamp(2.0f * at - 0.5f, 0.0f, 1.0f); };
    images.Paint("grade", 64, 64, [&](u32 x, u32 y) {
        const f32 side = x < 16 || x >= 48 ? 0.5f : 1.0f;
        const f32 a = grade((static_cast<f32>(y) + 0.5f) / 64.0f) * side;
        return std::array<u8, 4>{255, 255, 255, static_cast<u8>(std::lround(a * 255.0f))};
    });
    nat::M3Standard m = Material(1);
    m.emissiveLayer1 = LayerOf("beam");
    m.alphaLayer1 = LayerOf("noise", 2);
    m.alphaLayer2 = LayerOf("grade", 2, 0x4); // it wraps across alone
    // At rest a strip and a half before it: the beam starts unseen.
    m.alphaLayer2->uvOffset.initValue = {0.0f, 1.5f};
    for (const u32 rate : {1u, 3u}) { // with the beam's, and by itself
        INFO("rate " << rate);
        const Sc2RibbonSheetBake bake = BakeSc2RibbonSheet(m, {}, {0, 0, 1, 0, 2, rate}, 0, images.Fetch());
        REQUIRE(bake.sheet.wipes.size() == 1);
        const Sc2RibbonWipe& wipe = bake.sheet.wipes[0];
        CHECK(wipe.rate == rate);
        CHECK_FALSE(wipe.repeat);
        CHECK(bake.sheet.scroll == 1);
        // Its across half is in the sheet, over the noise.
        const u32 w = bake.pixels->width();
        const u32 h = bake.pixels->height();
        f32 middle = 0.0f;
        f32 edge = 0.0f;
        for (u32 x = 0; x < w; ++x) {
            middle += bake.pixels->data()[(static_cast<std::size_t>(h / 2) * w + x) * 4 + 3];
            edge += bake.pixels->data()[(static_cast<std::size_t>(h / 16) * w + x) * 4 + 3];
        }
        CHECK_THAT(edge / middle, WithinAbs(0.5, 0.06));
        // The rest is where it has slid to: nothing at rest, all of it past it.
        const f32 whole = wipe.At(4.0f);
        CHECK(whole > 0.5f);
        for (int i = 0; i <= 10; ++i) {
            const f32 along = static_cast<f32>(i) / 10.0f;
            INFO("along " << along);
            CHECK_THAT(wipe.At(along), WithinAbs(0.0, 0.01));
            for (const f32 shift : {-0.8f, -1.2f, -1.5f})
                CHECK_THAT(wipe.At(along - shift) / whole, WithinAbs(grade(along - shift - 1.5f), 0.04));
        }
    }
}

// Diablo's own has an edge that waves around the tube: no two halves make it, and
// a straight edge shows the beam where a still one hid it.
TEST_CASE("SC2 sheet: a mask with an uneven edge uncovers its beam", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("beam", {200, 100, 50, 255}, 16);
    const auto paint = [&](const char* name, f32 swing) {
        images.Paint(name, 64, 64, [=](u32 x, u32 y) {
            const f32 turn = 2.0f * std::numbers::pi_v<f32> * (static_cast<f32>(x) + 0.5f) / 64.0f;
            const f32 at = (static_cast<f32>(y) + 0.5f) / 64.0f - swing * std::sin(turn);
            const f32 a = std::clamp(4.0f * at - 1.5f, 0.0f, 1.0f);
            return std::array<u8, 4>{255, 255, 255, static_cast<u8>(std::lround(a * 255.0f))};
        });
    };
    paint("wavy", 0.08f);
    paint("torn", 0.45f);
    nat::M3Standard m = Material(1);
    m.emissiveLayer1 = LayerOf("beam");
    m.alphaLayer1 = LayerOf("wavy", 2, 0x4);
    m.alphaLayer1->uvOffset.initValue = {0.0f, 1.5f};
    const Sc2RibbonSheetBake wavy = BakeSc2RibbonSheet(m, {}, {0, 0, 0, 0, 1, 0}, 0, images.Fetch());
    REQUIRE(wavy.sheet.wipes.size() == 1);
    CHECK(wavy.sheet.wipes[0].At(0.5f) < 0.02f);
    CHECK(wavy.sheet.wipes[0].At(2.4f) > 0.5f);
    const auto& notes = wavy.sheet.look.notes;
    CHECK(std::count(notes.begin(), notes.end(), "a sliding mask's uneven edge is straightened") == 1);
    // One whose edge is half its length is a shape, and stays in the sheet.
    m.alphaLayer1 = LayerOf("torn", 2, 0x4);
    CHECK(BakeSc2RibbonSheet(m, {}, {0, 0, 0, 0, 1, 0}, 0, images.Fetch()).sheet.wipes.empty());
}

// Art tiles by 0.33 for a third. Beside a mask that tiles once that repeats after
// a hundred, a sheet of which the strip shows twenty texels: Sylvanas's tube.
TEST_CASE("SC2 sheet: tilings that all but agree share a short sheet", "[corn][sc2corn][sheet]") {
    constexpr f32 kTurn = 2.0f * std::numbers::pi_v<f32>;
    const auto wave = [](f32 at) { return 0.5f + 0.4f * std::sin(kTurn * at); };
    Images images;
    images.Flat("glow", {200, 200, 200, 255}, 64);
    // No fold parts a wave that leans.
    images.Paint("mask", 64, 64, [&](u32 x, u32 y) {
        const f32 a = wave((static_cast<f32>(x) + static_cast<f32>(y) + 1.0f) / 64.0f);
        return std::array<u8, 4>{255, 255, 255, static_cast<u8>(std::lround(a * 255.0f))};
    });
    nat::M3Standard m = Material(1);
    m.emissiveLayer1 = LayerOf("glow");
    m.emissiveLayer1->uvTiling.initValue = {2.0f, 0.33f};
    m.alphaLayer1 = LayerOf("mask");
    const Sc2RibbonSheetBake near = BakeSc2RibbonSheet(m, {}, {0, 0, 1, 0, 2, 0}, 0, images.Fetch());
    CHECK_THAT(near.sheet.period, WithinAbs(1.0f / 0.33f, 1e-4));
    REQUIRE(near.pixels);
    // The mask goes round three times to its end, which meets its start.
    const u32 w = near.pixels->width();
    const u32 h = near.pixels->height();
    f32 off = 0.0f;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const f32 a = near.pixels->data()[(static_cast<std::size_t>(y) * w + x) * 4 + 3] / 255.0f;
            const f32 along = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w) * 3.0f;
            const f32 across = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
            off = std::max(off, std::fabs(a - wave(along + across)));
        }
    CHECK(off < 0.03f);
    // What comes round soon enough is left alone.
    m.emissiveLayer1->uvTiling.initValue = {2.0f, 0.3f};
    const Sc2RibbonSheetBake exact = BakeSc2RibbonSheet(m, {}, {0, 0, 1, 0, 2, 0}, 0, images.Fetch());
    CHECK_THAT(exact.sheet.period, WithinAbs(10.0f, 1e-3));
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
        const tx::Texture plain = Lookup(Sc2AlphaLutFor(steps, false));
        const tx::Texture tested = Lookup(Sc2AlphaLutFor(steps, true));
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
            // A block fits its texels to a level.
            CHECK_THAT(read(tested, u, 0.0f), WithinAbs(g * u, 0.007));
        }
        CHECK(read(tested, 0.45f / g, 0.5f) == 0.0f);
        CHECK_THAT(read(tested, 0.55f / g, 0.5f), WithinAbs(0.55, 0.007));
    }
}

// Warcraft III's reader (`CDdsFile::ValidateHeaders`) takes DXT1, DXT3, DXT5 and
// ATI2, and a file of exactly its levels' size. A lookup it refuses is not bound,
// and the renderer draws its whole quad; a level the file lacks reads as noise.
TEST_CASE("SC2 sheet: the game's reader takes every generated lookup", "[corn][sc2corn][sheet]") {
    for (u32 i = 0; i <= static_cast<u32>(CornGeneratedTexture::Sc2MultiplyLut2x); ++i) {
        const auto which = static_cast<CornGeneratedTexture>(i);
        INFO(CornGeneratedName(which));
        const tx::Texture made = CornGeneratedPixels(which);
        const EncodedTexture file = EncodeCornLookup(which);
        REQUIRE(file);
        std::size_t size = 128;
        for (u32 at = std::max(made.width(), made.height()), level = 0; at > 0; at /= 2, ++level)
            size += static_cast<std::size_t>(std::max(made.width() >> level, 1u) + 3) / 4 *
                    ((std::max(made.height() >> level, 1u) + 3) / 4) * 16;
        CHECK(file.bytes.size() == size);
        CHECK(std::memcmp(file.bytes.data() + 84, "ATI2", 4) == 0);
        const tx::Texture read = Lookup(which);
        CHECK(read.mipCount() == tx::computeMaxMipCount(made.width(), made.height()));
        REQUIRE(read.data().size() == made.data().size());
        // Diablo III's tail bends inside a block, 13 off at the nearest a BC4 one
        // comes: alphas under 4 of 255 with next to no tail. A block of a smaller
        // level spans more of any map, half of one of its eight steps at worst.
        const bool tail = D3AlphaLutGain(which) > 0.0f;
        for (u32 level = 0; level < made.mipCount(); ++level) {
            INFO("level " << level);
            const std::span<const u8> want = made.mipData(level);
            const std::span<const u8> have = read.mipData(level);
            i32 worst = 0;
            for (std::size_t at = 0; at < want.size(); at += 4)
                worst = std::max(worst, std::abs(want[at] - have[at]));
            CHECK(worst <= (level > 0 ? 19 : tail ? 17 : 4));
        }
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

    // The team colour over that one is only added.
    images.Flat("team", {200, 100, 50, 153});
    m.diffuseLayer = LayerOf("team", 1);
    const Sc2CornSheetBake unit = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    REQUIRE(unit.sheet.team == Sc2CornTeam::Added);
    CHECK_FALSE(unit.sheet.alphaInColour);
    CHECK_THAT(Texel(unit.pixels)[3], WithinAbs(0.4, kByte));
    CHECK(unit.sheet.teamAlphaInColour);
    const Rgba t = Middle(unit.teamPixels, unit.sheet.teamGain);
    Is(t, 0.16f, 0.16f, 0.16f);
    CHECK(t[3] == 1.0f);
}

// What multiplies the scene is black over it, at the coverage that leaves as
// much of it on the display: read through the alpha map its renderer names.
TEST_CASE("SC2 sheet: what multiplies the scene is black over it", "[corn][sc2corn][sheet]") {
    const auto covers = [](const Sc2CornSheetBake& bake) {
        const tx::Texture map = Lookup(cfx::Sc2AlphaMap(bake.sheet));
        return SampleBilinear(map, {bake.sheet.gain * Texel(bake.pixels)[3], 0.5f}, false, false)[0];
    };
    for (const u32 blend : {4u, 5u, 6u}) {
        INFO("blend " << blend);
        for (const u8 grey : {40, 90, 120, 200, 255}) {
            Images images;
            images.Flat("paint", {grey, grey, grey, 255});
            images.Flat("mask", {0, 0, 0, 204});
            nat::M3Standard m = Material(blend);
            m.diffuseLayer = LayerOf("paint");
            m.alphaLayer1 = LayerOf("mask");
            const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, {}, images.Fetch());
            REQUIRE(bake.sheet.refusal.empty());
            CHECK(bake.sheet.multiplies());
            CHECK(bake.sheet.transparentType == "AlphaBlend");
            CHECK(cfx::Sc2Remaps(bake.sheet));
            Is(Texel(bake.pixels), 0.0f, 0.0f, 0.0f);
            // `dst · c`, `2 · dst · c`, and `dst · c · alpha`.
            const f32 x = grey / 255.0f * (blend == 5 ? 2.0f : blend == 6 ? 0.8f : 1.0f);
            const f32 left = 1.0f - covers(bake);
            CHECK_THAT(left, WithinAbs(std::pow(std::min(x, 1.0f), 1.4), 0.01));
            for (const f32 scene : {0.1f, 0.2f, 0.4f}) {
                const f32 want = Shown({scene * std::min(x, 1.0f), scene * std::min(x, 1.0f), scene * std::min(x, 1.0f)})[0];
                CHECK_THAT(Shown({scene, scene, scene})[0] * left, WithinAbs(want, 0.22 * want + 0.002));
            }
            // What leaves it whole is not there at all.
            if (x >= 1.0f)
                CHECK(left == 1.0f);
        }
    }
    // The test leaves the scene whole, and a colour darkens as its brightness.
    Images images;
    images.Flat("paint", {0, 255, 0, 255});
    images.Flat("mask", {0, 0, 0, 60});
    nat::M3Standard m = Material(4);
    m.diffuseLayer = LayerOf("paint");
    const Sc2CornSheetBake green = BakeSc2CornSheet(m, {}, {}, images.Fetch());
    CHECK_THAT(Texel(green.pixels)[3], WithinAbs(0.59, kByte));
    CHECK(green.sheet.notes.size() == 1);
    m.alphaLayer1 = LayerOf("mask");
    m.alphaTestThreshold = 128;
    CHECK(covers(BakeSc2CornSheet(m, {}, {}, images.Fetch())) == 0.0f);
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

    // Together, each weighed by its own alpha: one sheet.
    m.emissiveLayer1->rgbMultiply.animId = rise;
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
    const Sc2MaterialPlan same = keyed.Plan(m, images);
    CHECK(same.made.size() == 1);
    CHECK_FALSE(same.sheets.split());

    m.emissiveBlendMode1 = nat::M3LayerBlendOp::AddNoAlpha;
    m.emissiveLayer1->rgbMultiply.animId = fall;
    const Sc2MaterialPlan two = keyed.Plan(m, images);
    CHECK(two.made.size() == 2);
    REQUIRE(two.sheets.split());
    for (const f32 t : {0.0f, 0.5f, 1.5f}) {
        const std::array<f32, 3> c = drawn(two, t);
        CHECK_THAT(c[0], WithinAbs(0.8 * t * t / 4.0, 0.02)); // the diffuse's counts twice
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
    CHECK_THAT(drawn(three, 0.5f)[0], WithinAbs(0.05, 0.02));
    CHECK_THAT(drawn(three, 0.0f)[1], WithinAbs(0.8, 0.02));
    CHECK(std::any_of(three.notes.begin(), three.notes.end(),
                      [](const std::string& n) { return n.find("curve of their sum") != std::string::npos; }));
}

// A looping clip holds a track shorter than it at its last key to the clip's end.
TEST_CASE("SC2 gains: a short track holds its end", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("glow", {255, 255, 255, 255});
    Keyed keyed;
    nat::M3Standard m = Material(3);
    m.diffuseLayer = LayerOf("glow");
    m.diffuseLayer->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 0.8f}, {{0.0f}, {1.0f}});
    const Sc2MaterialPlan plan = keyed.Plan(m, images);
    REQUIRE(plan.gains.colour.size() == 1);
    for (const f32 t : {0.1f, 0.5f, 0.79f, 0.82f, 1.2f, 1.59f, 1.65f, 1.9f})
        CHECK_THAT(GainAt(plan, plan.gains.colour, t), WithinAbs(std::pow(std::min(t, 0.8f) / 0.8f, 2.0f), 0.02));
}

// The file's rest may be what no clip shows.
TEST_CASE("SC2 gains: a strip's layer rests where its clips hold it", "[corn][sc2corn][sheet]") {
    const auto held = [](Keyed& keyed, nat::M3Standard& m, bool moves) {
        CHECK(HoldSc2RibbonLayers(keyed.doc, 0, m) == moves);
        return *m.diffuseLayer;
    };
    nat::M3Standard m = Material(2);
    m.diffuseLayer = LayerOf("paint");
    nat::M3TextureLayer& layer = *m.diffuseLayer;
    layer.uvTiling.initValue = {1.0f, 0.12f};
    Keyed keyed;
    SECTION("nothing keys it") {
        CHECK(held(keyed, m, false).uvTiling.initValue.y == 0.12f);
    }
    SECTION("a tiling every clip holds") {
        layer.uvTiling.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{1.0f, 1.65f}, {1.0f, 1.65f}});
        keyed.doc.clips[Keyed::kLoop].containers[0].subTracks.push_back(
            CornSubTrack(layer.uvTiling.animId, wem::Interpolation::Linear, {0.0f}, {{1.0f, 1.65f}}));
        CHECK(held(keyed, m, false).uvTiling.initValue.y == 1.65f);
    }
    SECTION("the longest of two turns") {
        layer.uvAngle.animId = keyed.Key(Keyed::kSequence, {0.0f, 1.8f}, {{0.0f, 0.0f, 3.0f}, {0.0f, 0.0f, 1.0f}}, true);
        CHECK(held(keyed, m, true).uvAngle.initValue.z == 3.0f);
    }
    SECTION("a tiling that never stands keeps its rest") {
        keyed.doc.clips.pop_back();
        layer.uvTiling.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{1.0f, 1.0f}, {1.0f, 3.0f}});
        CHECK(held(keyed, m, true).uvTiling.initValue.y == 0.12f);
    }
    SECTION("a slide keeps the way along, and where it lies across") {
        layer.uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.5f, 0.0f}, {0.5f, -1.0f}});
        const nat::M3TextureLayer got = held(keyed, m, false);
        CHECK(got.uvOffset.initValue.x == 0.5f);
        CHECK(got.uvOffset.initValue.y == 0.0f);
    }
}

// A texture that moves over a particle is baked at phases of its way, and the
// curve walks them: at any moment the two cells it stands between show, faded
// into one another as a billboard fades them, what StarCraft II shows then.
TEST_CASE("SC2 gains: a moving texture is baked at its phases", "[corn][sc2corn][sheet]") {
    constexpr f32 kTurn = 2.0f * 3.14159265f;
    const auto wave = [](f32 u, f32 v) { return 0.5f + 0.2f * std::sin(kTurn * u) + 0.2f * std::cos(kTurn * v); };
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    images.Paint("wave", 64, 64, [&](u32 x, u32 y) {
        const u8 a = static_cast<u8>(std::lround(wave((x + 0.5f) / 64.0f, (y + 0.5f) / 64.0f) * 255.0f));
        return std::array<u8, 4>{0, 0, 0, a};
    });
    Keyed keyed;
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("paint");
    m.alphaLayer1 = LayerOf("wave");
    const Sc2CornFlipbook still;
    using Pose = std::function<std::array<f32, 3>(f32 t)>; // the offset, the angle
    const auto follows = [&](const Pose& pose, u32 phases, u32 lap, f64 near, u32 clip = Keyed::kSequence) {
        const Sc2MaterialPlan plan = keyed.Plan(m, images, false, &still);
        CHECK(plan.sheets.phases.size() == phases);
        CHECK(plan.sheets.lap == lap);
        REQUIRE(plan.gains.phase.size() == 1);
        const Sc2CornSheetBake bake = BakeSc2CornSheet(m, still, plan.sheets, images.Fetch());
        REQUIRE(bake.pixels);
        REQUIRE(bake.sheet.phases == phases);
        REQUIRE(bake.sheet.columns * bake.sheet.rows >= phases);
        const tx::Texture& t = *bake.pixels;
        const auto texel = [&](u32 cell, f32 u, f32 v) {
            const u32 x = static_cast<u32>((static_cast<f32>(cell % bake.sheet.columns) + u) /
                                           static_cast<f32>(bake.sheet.columns) * static_cast<f32>(t.width()));
            const u32 y = static_cast<u32>((static_cast<f32>(cell / bake.sheet.columns) + v) /
                                           static_cast<f32>(bake.sheet.rows) * static_cast<f32>(t.height()));
            return t.data()[(static_cast<std::size_t>(y) * t.width() + x) * 4 + 3] / 255.0f;
        };
        for (f32 at = 0.0f; at < keyed.doc.clips[clip].duration - 0.01f; at += 0.0709f) {
            f32 cursor = GainAt(plan, plan.gains.phase, at, clip);
            if (lap != 0)
                cursor -= std::floor(cursor / static_cast<f32>(lap)) * static_cast<f32>(lap);
            INFO("at " << at << ", cursor " << cursor);
            REQUIRE(cursor >= 0.0f);
            REQUIRE(cursor <= static_cast<f32>(phases - 1) + 1e-3f);
            const u32 first = std::min(static_cast<u32>(cursor), phases - 1);
            const f32 f = cursor - static_cast<f32>(first);
            const std::array<f32, 3> p = pose(at);
            const f32 c = std::cos(p[2]), s = std::sin(p[2]);
            for (const f32 u : {0.2109375f, 0.5078125f, 0.8515625f})
                for (const f32 v : {0.1484375f, 0.4609375f, 0.7734375f}) {
                    const f32 x = u - 0.5f - p[0], y = v - 0.5f - p[1];
                    const f32 a = texel(first, u, v);
                    const f32 b = texel(std::min(first + 1, phases - 1), u, v);
                    CHECK_THAT(a + (b - a) * f, WithinAbs(wave(c * x - s * y + 0.5f, s * x + c * y + 0.5f), near));
                }
        }
        return plan;
    };

    SECTION("a scroll that comes round has one lap, however often it runs") {
        m.alphaLayer1->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {0.0f, -3.0f}});
        const Sc2MaterialPlan plan =
            follows([](f32 t) { return std::array<f32, 3>{0.0f, -1.5f * t, 0.0f}; }, 25, 24, 0.02);
        CHECK_THAT(std::fabs(GainAt(plan, plan.gains.phase, 1.999f) - GainAt(plan, plan.gains.phase, 0.0f)),
                   WithinAbs(72.0, 0.1));
        // A strip slides instead, and a plan without the flip-book is a strip's.
        CHECK(keyed.Plan(m, images).sheets.phases.empty());
    }
    SECTION("a slant comes round where both axes do") {
        m.alphaLayer1->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {1.0f, 0.5f}});
        follows([](f32 t) { return std::array<f32, 3>{0.5f * t, 0.25f * t, 0.0f}; }, 25, 0, 0.02);
        m.alphaLayer1->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {2.0f, 1.0f}});
        follows([](f32 t) { return std::array<f32, 3>{t, 0.5f * t, 0.0f}; }, 49, 48, 0.02);
    }
    SECTION("part of the way, there and back, on the world's clock") {
        m.alphaLayer1->uvOffset.animId =
            keyed.Key(Keyed::kLoop, {0.0f, 0.5f, 1.0f}, {{0.0f, 0.0f}, {0.5f, 0.0f}, {0.0f, 0.0f}});
        const Sc2MaterialPlan plan =
            follows([](f32 t) { return std::array<f32, 3>{0.5f - std::fabs(t - 0.5f), 0.0f, 0.0f}; }, 13, 0, 0.02,
                    Keyed::kLoop);
        CHECK(plan.made.back().timeline == Keyed::kLoop);
    }
    SECTION("a track shorter than its clip holds its end") {
        m.alphaLayer1->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 0.8f}, {{0.0f, 0.0f}, {0.5f, 0.0f}});
        follows([](f32 t) { return std::array<f32, 3>{std::min(t, 0.8f) * 0.625f, 0.0f, 0.0f}; }, 13, 0, 0.02);
    }
    SECTION("a clamped texture never comes round") {
        m.alphaLayer1->flags = static_cast<nat::M3TextureLayerFlag>(0);
        m.alphaLayer1->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {0.0f, 1.0f}});
        CHECK(keyed.Plan(m, images, false, &still).sheets.lap == 0);
    }
    SECTION("steps are cells of their own") {
        m.alphaLayer1->uvOffset.animId = keyed.Key(
            Keyed::kSequence, {0.0f, 0.5f, 1.0f, 1.5f}, {{0.0f, 0.0f}, {0.5f, 0.0f}, {0.0f, 0.5f}, {0.5f, 0.5f}}, true);
        follows([](f32 t) {
            const int k = static_cast<int>(t / 0.5f);
            return std::array<f32, 3>{k % 2 * 0.5f, k / 2 * 0.5f, 0.0f};
        }, 4, 0, 0.02);
    }
    SECTION("a turn") {
        m.alphaLayer1->uvAngle.animId =
            keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.5f}});
        const Sc2MaterialPlan plan = keyed.Plan(m, images, false, &still);
        follows([](f32 t) { return std::array<f32, 3>{0.0f, 0.0f, 0.75f * t}; },
                static_cast<u32>(plan.sheets.phases.size()), 0, 0.05);
        CHECK(plan.sheets.phases.size() > 16);
    }
    SECTION("layers that move apart move the sheet together") {
        m.alphaLayer1->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {0.0f, 1.0f}});
        m.alphaLayer2 = LayerOf("wave");
        m.alphaLayer2->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {0.0f, 2.0f}});
        const Sc2MaterialPlan plan = keyed.Plan(m, images, false, &still);
        CHECK(plan.sheets.phases.size() == 49);
        CHECK(plan.sheets.lap == 48);
        REQUIRE(plan.sheets.phases[24][4]);
        REQUIRE(plan.sheets.phases[24][5]);
        CHECK_THAT(std::fabs((*plan.sheets.phases[24][4])[1][2]), WithinAbs(0.5, 1e-3));
        CHECK_THAT(std::fabs((*plan.sheets.phases[24][5])[1][2]), WithinAbs(1.0, 1e-3));
    }
    SECTION("two clips, two ways") {
        keyed.doc.clips[1].flags = {};
        keyed.doc.clips[1].name = "Walk";
        const u32 id = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {0.0f, 0.5f}});
        keyed.doc.clips[1].containers[0].subTracks.push_back(
            CornSubTrack(id, wem::Interpolation::Linear, {0.0f, 1.0f}, {{0.0f, 0.0f}, {0.25f, 0.0f}}));
        m.alphaLayer1->uvOffset.animId = id;
        follows([](f32 t) { return std::array<f32, 3>{0.0f, 0.25f * t, 0.0f}; }, 20, 0, 0.02);
        follows([](f32 t) { return std::array<f32, 3>{0.25f * t, 0.0f, 0.0f}; }, 20, 0, 0.02, 1);
    }
    SECTION("beside a flip-book there may be no room") {
        m.alphaLayer1->uvOffset.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f, 0.0f}, {0.0f, 1.0f}});
        m.alphaLayer2 = LayerOf("wave");
        m.alphaLayer2->uvMapping = static_cast<nat::M3UVMappingMode>(6);
        Sc2CornFlipbook grid;
        grid.columns = grid.rows = 4;
        grid.columnFraction = grid.rowFraction = 0.25f;
        const Sc2MaterialPlan some = keyed.Plan(m, images, false, &grid);
        CHECK(some.sheets.phases.size() == 16);
        const Sc2CornSheetBake bake = BakeSc2CornSheet(m, grid, some.sheets, images.Fetch());
        CHECK(bake.sheet.frames == 16);
        CHECK(bake.sheet.columns * bake.sheet.rows >= 256);
        grid.columns = grid.rows = 16;
        grid.columnFraction = grid.rowFraction = 1.0f / 16.0f;
        const Sc2MaterialPlan none = keyed.Plan(m, images, false, &grid);
        CHECK(none.sheets.phases.empty());
        CHECK(none.gains.phase.empty());
        CHECK(none.notes.size() == 1);
    }
}

// A layer's own flip-book shows one cell of its grid, which takes the place of
// its offset, angle and tiling; keyed, each frame it passes is a phase.
TEST_CASE("SC2 sheet: a layer walks a flip-book of its own", "[corn][sc2corn][sheet]") {
    // Four by two, each cell a shade of its own.
    const auto shade = [](u32 frame) { return static_cast<u8>(20 + 30 * frame); };
    Images images;
    images.Flat("paint", {255, 255, 255, 255});
    images.Paint("book", 64, 32, [&](u32 x, u32 y) {
        return std::array<u8, 4>{0, 0, 0, shade(y / 16 * 4 + x / 16)};
    });
    nat::M3Standard m = Material(1);
    m.diffuseLayer = LayerOf("paint");
    m.alphaLayer1 = LayerOf("book");
    m.alphaLayer1->flipbookColumns = 4;
    m.alphaLayer1->flipbookRows = 2;
    m.alphaLayer1->currentFrame.initValue = 6;
    m.alphaLayer1->uvOffset.initValue = {0.3f, 0.2f};
    m.alphaLayer1->uvTiling.initValue = {3.0f, 3.0f};
    CHECK_THAT(Texel(BakeSc2CornSheet(m, {}, {}, images.Fetch()).pixels)[3], WithinAbs(shade(6) / 255.0, kByte));
    CHECK_THAT(Texel(BakeSc2RibbonSheet(m, {}, {}, 0, images.Fetch()).pixels)[3], WithinAbs(shade(6) / 255.0, kByte));
    CHECK(Sc2RibbonLayerScrolls(m)[4].animId == 0);

    Keyed keyed;
    const std::vector<u32> frames{1, 2, 5, 2, 7};
    m.alphaLayer1->currentFrame.animId =
        keyed.Frames(Keyed::kSequence, {0.0f, 0.4f, 0.8f, 1.2f, 1.6f}, frames);
    // At @p cell of a sheet's atlas.
    const auto cellAt = [](const tx::Texture& t, const Sc2CornSheet& s, u32 cell) {
        const u32 x = (2 * (cell % s.columns) + 1) * t.width() / (2 * s.columns);
        const u32 y = (2 * (cell / s.columns) + 1) * t.height() / (2 * s.rows);
        return t.data()[(static_cast<std::size_t>(y) * t.width() + x) * 4 + 3] / 255.0f;
    };
    const auto follows = [&](const Sc2MaterialPlan& plan, const tx::Texture& t, const Sc2CornSheet& s) {
        CHECK(s.phases == 4);
        REQUIRE(plan.gains.phase.size() == 1);
        for (std::size_t k = 0; k + 1 < frames.size(); ++k)
            for (const f32 at : {0.02f, 0.2f, 0.38f}) {
                const f32 cell = GainAt(plan, plan.gains.phase, 0.4f * static_cast<f32>(k) + at);
                INFO("frame " << frames[k] << ", cell " << cell);
                CHECK_THAT(cell, WithinAbs(std::round(cell), 1e-4));
                CHECK_THAT(cellAt(t, s, static_cast<u32>(std::lround(cell))), WithinAbs(shade(frames[k]) / 255.0, kByte));
            }
    };
    const Sc2CornFlipbook still;
    const Sc2MaterialPlan quad = keyed.Plan(m, images, false, &still);
    const Sc2CornSheetBake bake = BakeSc2CornSheet(m, still, quad.sheets, images.Fetch());
    REQUIRE(bake.pixels);
    follows(quad, *bake.pixels, bake.sheet);

    // A strip runs along the whole width, its frames one under the other.
    const Sc2MaterialPlan along = keyed.Plan(m, images);
    const Sc2RibbonSheetBake strip = BakeSc2RibbonSheet(m, along.sheets, {}, 0, images.Fetch());
    REQUIRE(strip.pixels);
    CHECK(strip.sheet.look.columns == 1);
    CHECK(strip.sheet.look.rows == 4);
    follows(along, *strip.pixels, strip.sheet.look);

    // Beside a layer that scrolls the strip has one place for all of it.
    const Sc2RibbonSheetBake held = BakeSc2RibbonSheet(m, along.sheets, {1, 0, 0, 0, 0, 0}, 0, images.Fetch());
    CHECK(held.sheet.look.rows == 1);
    CHECK(std::any_of(held.sheet.look.notes.begin(), held.sheet.look.notes.end(),
                      [](const std::string& n) { return n.find("flip-book") != std::string::npos; }));
}

// It is one factor of the scene, whatever adds up to it; black is the most it
// darkens, never nothing.
TEST_CASE("SC2 gains: what multiplies the scene is one sheet", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("dim", {102, 102, 102, 255});
    images.Flat("glow", {51, 51, 51, 255});
    images.Flat("mask", {0, 0, 0, 255});
    nat::M3Standard m = Material(4);
    m.diffuseLayer = LayerOf("dim");
    m.emissiveLayer1 = LayerOf("glow");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::AddNoAlpha;
    Keyed keyed;
    m.diffuseLayer->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f}, {1.0f}});
    m.emissiveLayer1->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{1.0f}, {0.0f}});
    m.alphaLayer1 = LayerOf("mask");
    m.alphaLayer1->rgbMultiply.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{1.0f}, {0.0f}});
    for (const u32 blend : {4u, 6u}) {
        INFO("blend " << blend);
        m.blendMode = static_cast<nat::M3BlendMode>(blend);
        const Sc2MaterialPlan plan = keyed.Plan(m, images, true);
        CHECK_FALSE(plan.dark);
        CHECK_FALSE(plan.sheets.split());
        CHECK_FALSE(plan.sheets.lit);
        CHECK(plan.gains.alpha.size() == (blend == 6 ? 1 : 0));
        const Sc2CornSheetBake bake = BakeSc2CornSheet(m, {}, plan.sheets, images.Fetch());
        for (const f32 t : {0.0f, 1.0f, 2.0f})
            CHECK_THAT(bake.sheet.gain * Texel(bake.pixels)[3] * GainAt(plan, plan.gains.colour, t),
                       WithinAbs(0.1 * t * t + 0.2 - 0.1 * t, 0.01));
    }
}

// A composite draws each section over the last at its own weight, which fades
// it as a vertex alpha would; sections that weigh alike share what carries it.
TEST_CASE("SC2 gains: a composite's sections and their weights", "[corn][sc2corn][sheet]") {
    Images images;
    images.Flat("paint", {200, 100, 50, 255});
    Keyed keyed;
    const u32 rise = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f}, {0.5f}});
    const auto weight = [](f32 at, u32 animId = 0) {
        nat::M3AnimRef<f32> w;
        w.initValue = at;
        w.animId = animId;
        return w;
    };
    std::vector<Sc2MaterialSection> sections(5);
    for (u32 k = 0; k < 5; ++k) {
        sections[k].material = Material(k == 1 ? 2 : 0);
        sections[k].material.diffuseLayer = LayerOf("paint");
    }
    sections[0].weight = weight(1.0f);
    sections[1].weight = weight(0.25f);
    sections[2].weight = weight(0.0f);
    sections[3].weight = weight(1.0f, rise);
    sections[4].weight = weight(1.0f, rise);
    const Sc2MaterialTimelines timelines{keyed.doc, keyed.doc, 0, keyed.sourceOf};
    const std::vector<Sc2MaterialPlan> plans = PlanSc2Materials(sections, false, images.Fetch(), &timelines);
    REQUIRE(plans.size() == 5);
    const auto blendOf = [&](u32 k) {
        return BakeSc2CornSheet(sections[k].material, {}, plans[k].sheets, images.Fetch()).sheet.blend;
    };
    CHECK_FALSE(plans[0].sheets.faded);
    CHECK(blendOf(0) == 0);
    // Under a weight an opaque section blends and an added one weighs its alpha.
    CHECK(plans[1].gains.fadeScale == 0.25f);
    CHECK(blendOf(1) == 3);
    CHECK(plans[2].dark);
    CHECK(blendOf(3) == 1);
    CHECK(plans[3].gains.fadeScale == 0.5f);
    REQUIRE(plans[3].made.size() == 1);
    CHECK(plans[4].made.empty());
    CHECK(plans[4].gains.fade == plans[3].gains.fade);
    CHECK_THAT(GainAt(plans[3], plans[3].gains.fade, 1.0f), WithinAbs(0.5, 0.01));
}

namespace {

/// A displacement of a normal map and a mask, at @p strength.
nat::M3Displacement Bending(f32 strength, const std::string& mask = "mask") {
    nat::M3Displacement d;
    d.normalMap = LayerOf("bump");
    d.strengthMap = LayerOf(mask);
    d.strength.initValue = strength;
    return d;
}

/// How a distortion's texel at (@p u, @p v) shifts the scene at Warcraft III's
/// default camera, in parts of the screen's height, across and down.
std::array<f32, 2> Shift(const tx::Texture& map, f32 gain, f32 u, f32 v) {
    const u32 x = static_cast<u32>(u * static_cast<f32>(map.width()));
    const u32 y = static_cast<u32>(v * static_cast<f32>(map.height()));
    const u8* p = map.data().data() + (static_cast<std::size_t>(y) * map.width() + x) * 4;
    // `m = (texel * 2 - 1.00392) * sqrt(1000 / z) * colour`, 0.01375 of the
    // screen at 1, which is as far as it goes.
    std::array<f32, 2> out{};
    for (int k = 0; k < 2; ++k) {
        const f32 m = (p[k] / 255.0f * 2.0f - 1.00392f) * std::sqrt(1000.0f / 1650.0f) * gain;
        CHECK(std::fabs(m) < 1.01f);
        out[k] = std::clamp(m, -1.0f, 1.0f) * 0.01375f * (k == 0 ? 16.0f / 9.0f : 1.0f);
    }
    return out;
}

/// The same of StarCraft II's, for a normal that leans @p n on the screen.
f32 BentBy(f32 n, f32 strength) {
    return n * strength * 0.1f * 0.5f * 2.38f / 16.5f;
}

} // namespace

// StarCraft II shifts the scene by the normal's lean on the screen, its x kept
// in the alpha and its y in the green; Warcraft III's map says it outright.
TEST_CASE("SC2 sheet: a distortion shifts the scene as far", "[corn][sc2corn][sheet][distortion]") {
    Images images;
    images.Flat("bump", {10, 90, 20, 180}, 32);
    images.Flat("mask", {0, 0, 0, 128});
    constexpr f32 nx = 180.0f / 255.0f * 2.0f - 1.0f, ny = 90.0f / 255.0f * 2.0f - 1.0f, half = 128.0f / 255.0f;
    const Sc2MaterialSection section = Sc2DistortionSection(Bending(2.0f));
    CHECK(section.distorts);
    Sc2SheetPlan plan = PlanSc2Materials({&section, 1}, true, images.Fetch()).front().sheets;
    CHECK(plan.distorts);
    CHECK_FALSE(plan.lit);
    CHECK(plan.strength == 2.0f);

    SECTION("a quad that faces the camera") {
        const Sc2CornSheetBake bake = BakeSc2CornSheet(section.material, {}, plan, images.Fetch());
        REQUIRE(bake.sheet.refusal.empty());
        CHECK(bake.sheet.distorts);
        CHECK(bake.sheet.alphaInColour);
        CHECK_FALSE(bake.normalPixels);
        const auto at = Shift(*bake.pixels, bake.sheet.gain, 0.5f, 0.5f);
        CHECK_THAT(at[0], WithinAbs(BentBy(nx * half, 2.0f), 1e-4));
        CHECK_THAT(at[1], WithinAbs(BentBy(ny * half, 2.0f), 1e-4));
    }
    SECTION("one that lies on the ground leans up the screen by itself") {
        images.Flat("bump", {128, 128, 128, 128}, 32);
        plan.sky = 1.0f;
        const Sc2CornSheetBake bake = BakeSc2CornSheet(section.material, {}, plan, images.Fetch());
        const auto at = Shift(*bake.pixels, bake.sheet.gain, 0.5f, 0.5f);
        CHECK_THAT(at[0], WithinAbs(0.0, 1e-4));
        CHECK_THAT(at[1], WithinAbs(BentBy(0.559f * half, 2.0f), 1e-4));
        CHECK(bake.sheet.upright);
    }
    SECTION("past the most Warcraft III can, it keeps its way") {
        plan.strength = 40.0f;
        const Sc2CornSheetBake bake = BakeSc2CornSheet(section.material, {}, plan, images.Fetch());
        const auto at = Shift(*bake.pixels, bake.sheet.gain, 0.5f, 0.5f);
        CHECK_THAT(at[1] / at[0], WithinAbs(ny / nx, 0.02));
        const f32 length = std::hypot(at[0] * 9.0f / 16.0f, at[1]);
        CHECK(length > 0.9f * 0.01375f);
        CHECK(length <= 0.01375f * 1.01f);
    }
    SECTION("a strip runs across the screen") {
        const Sc2RibbonSheetBake strip = BakeSc2RibbonSheet(section.material, plan, {}, 0, images.Fetch());
        REQUIRE(strip.pixels);
        CHECK(strip.sheet.look.distorts);
        const auto at = Shift(*strip.pixels, strip.sheet.look.gain, 0.5f, 0.5f);
        CHECK_THAT(at[0], WithinAbs(BentBy(-ny * half, 2.0f), 1e-4));
        CHECK_THAT(at[1], WithinAbs(BentBy(-nx * half, 2.0f), 1e-4));
    }
    SECTION("nothing to go by, or nothing to bend") {
        nat::M3Displacement lost = Bending(2.0f);
        lost.normalMap = LayerOf("gone");
        CHECK_FALSE(BakeSc2CornSheet(Sc2DistortionSection(lost).material, {}, plan, images.Fetch()).sheet.refusal.empty());
        images.Flat("bump", {128, 128, 128, 128}, 32);
        CHECK_FALSE(BakeSc2CornSheet(section.material, {}, plan, images.Fetch()).sheet.refusal.empty());
    }
}

// Warcraft III never turns a shift with its quad, so what pushes out from the
// middle must stand still, and what has no shape may turn.
TEST_CASE("SC2 sheet: a distortion with a shape stands upright", "[corn][sc2corn][sheet][distortion]") {
    Images images;
    images.Flat("mask", {0, 0, 0, 255});
    const auto upright = [&](const std::function<std::array<f32, 2>(f32, f32, u32, u32)>& lean) {
        images.Paint("bump", 64, 64, [&](u32 x, u32 y) {
            const std::array<f32, 2> n = lean((x + 0.5f) / 32.0f - 1.0f, (y + 0.5f) / 32.0f - 1.0f, x, y);
            const auto byte = [](f32 v) { return static_cast<u8>(std::lround((v + 1.0f) * 127.5f)); };
            return std::array<u8, 4>{0, byte(n[1]), 0, byte(n[0])};
        });
        const Sc2MaterialSection section = Sc2DistortionSection(Bending(1.0f));
        const Sc2SheetPlan plan = PlanSc2Materials({&section, 1}, true, images.Fetch()).front().sheets;
        return BakeSc2CornSheet(section.material, {}, plan, images.Fetch()).sheet.upright;
    };
    CHECK(upright([](f32 x, f32 y, u32, u32) { return std::array<f32, 2>{0.5f * x, 0.5f * y}; }));
    // The same wave with its green the other way.
    CHECK(upright([](f32 x, f32 y, u32, u32) { return std::array<f32, 2>{0.5f * x, -0.5f * y}; }));
    CHECK(upright([](f32 x, f32 y, u32, u32) { return std::array<f32, 2>{-0.5f * y, 0.5f * x}; }));
    CHECK(upright([](f32, f32, u32, u32) { return std::array<f32, 2>{0.3f, 0.0f}; }));
    CHECK_FALSE(upright([](f32, f32, u32 x, u32 y) {
        return std::array<f32, 2>{0.5f * std::sin(x * 1.3f + y * 0.7f), 0.5f * std::cos(x * 0.6f - y * 1.1f)};
    }));
}

// A strength a clip keys is baked at its peak, however far past one, and the
// rest is a curve.
TEST_CASE("SC2 gains: a distortion's strength", "[corn][sc2corn][sheet][distortion]") {
    Images images;
    images.Flat("bump", {10, 90, 20, 180});
    images.Flat("mask", {0, 0, 0, 255});
    Keyed keyed;
    nat::M3Displacement d = Bending(1.0f);
    d.strength.animId = keyed.Key(Keyed::kSequence, {0.0f, 2.0f}, {{0.0f}, {8.0f}});
    d.priority = 7;
    const Sc2MaterialTimelines timelines{keyed.doc, keyed.doc, 0, keyed.sourceOf};
    const Sc2MaterialSection sections[2] = {Sc2DistortionSection(d), Sc2DistortionSection(Bending(0.0f))};
    const std::vector<Sc2MaterialPlan> plans = PlanSc2Materials(sections, true, images.Fetch(), &timelines);
    CHECK(plans[0].sheets.strength == 8.0f);
    CHECK(plans[0].gains.fadeScale == 1.0f);
    CHECK_THAT(GainAt(plans[0], plans[0].gains.fade, 1.0f), WithinAbs(0.5, 0.01));
    CHECK(BakeSc2CornSheet(sections[0].material, {}, plans[0].sheets, images.Fetch()).sheet.priority == 7);
    CHECK(plans[1].dark);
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
    // Its masks are in its colour, the paint's in its alpha.
    images.Flat("mask", {0, 0, 0, 102});
    m.alphaLayer1 = LayerOf("mask");
    const Sc2CornSheetBake masked = BakeSc2CornSheet(m, {}, plan.sheets, images.Fetch());
    CHECK_FALSE(masked.sheet.alphaInColour);
    CHECK_THAT(Texel(masked.pixels)[3], WithinAbs(0.4, kByte));
    REQUIRE(masked.add);
    CHECK(masked.add->alphaInColour);
    Is(Middle(masked.addPixels, masked.add->gain), 0.0f, 24.0f / 255.0f, 0.0f);
    CHECK(Texel(masked.addPixels)[3] == 1.0f);
    m.alphaLayer1.reset();
    // One that multiplies is under the light with the colour, and an unlit
    // emitter's stay in one sheet.
    CHECK_FALSE(keyed.Plan(m, images, false).sheets.split());
    m.emissiveLayer1 = LayerOf("tint");
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::Mod;
    CHECK_FALSE(keyed.Plan(m, images, true).sheets.split());
}

// A looping clip plays each track once round the clip, not round its last key.
TEST_CASE("SC2 gains: a short track holds to the end of a long clip", "[corn][sc2corn][sheet]") {
    Keyed keyed;
    const u32 id = keyed.Key(Keyed::kSequence, {0.0f, 0.5f}, {{0.0f}, {1.0f}});
    const wem::Clip& clip = keyed.doc.clips[Keyed::kSequence];
    const wem::AnimChannel& channel = *keyed.doc.models[0].animChannels.find(id);
    CHECK_THAT(Sc2ChannelAt(clip, channel, 0.25f)[0], WithinAbs(0.5, 0.01));
    for (const f32 t : {0.5f, 0.75f, 1.25f, 1.75f})
        CHECK_THAT(Sc2ChannelAt(clip, channel, t)[0], WithinAbs(1.0, 0.01));
    std::vector<f32> times;
    Sc2ChannelTimes(clip, channel, times);
    CHECK(times == std::vector<f32>{0.0f, 0.5f});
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
