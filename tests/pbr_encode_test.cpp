// ============================================================================
// Metallic-roughness materials written as another game's (export/pbr_encode.h),
// on a card with maps made here: no install, no files.
//
// Each target's maps are read back and put through what that target's shader
// does with them; the light they give has to be the source's.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "export/color_math.h"
#include "export/pbr_encode.h"
#include "export/pbr_surface.h"
#include "export/texture_bakes.h"
#include "io/ow/ow_wem_maps.h"

#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <set>
#include <string>

using namespace ::whiteout;
using namespace ::whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace tx = ::whiteout::textures;
using Slot = wem::PbrSlot;
using Channel = wem::SurfaceChannel;

namespace {

using Rgba = std::array<u8, 4>;

/// A card over UV 0..1, whose second UV set is its first turned upside down.
wem::Mesh Card() {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    const geom::VertexId v[4] = {builder.addVertex(Vector3f{0, 0, 0}), builder.addVertex(Vector3f{1, 0, 0}),
                                 builder.addVertex(Vector3f{1, 1, 0}), builder.addVertex(Vector3f{0, 1, 0})};
    const Vector2f uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (const std::array<u32, 3>& t : {std::array<u32, 3>{0, 1, 2}, std::array<u32, 3>{0, 2, 3}}) {
        const geom::FaceId face = builder.addTriangle(v[t[0]], v[t[1]], v[t[2]], 0);
        for (u32 c = 0; c < 3; ++c) {
            builder.setCornerAttr(face, c, geom::names::kNormal, Vector3f{0, 0, 1});
            builder.setCornerAttr(face, c, geom::names::uv(0), uvs[t[c]]);
            builder.setCornerAttr(face, c, geom::names::uv(1), Vector2f{uvs[t[c]].x, 1.0f - uvs[t[c]].y});
        }
    }
    return builder.build().mesh;
}

struct Card3 {
    wem::Document document;
    std::map<u32, BakedTexture> baked;
    wem::Diagnostics diagnostics;

    Card3() {
        document.declare(wem::ProfileId::Generic);
        document.defaultProfile = wem::ProfileId::Generic;
        wem::Model model;
        model.meshes.push_back(Card());
        model.addSlot("card");
        wem::ProfileMaterialSet set;
        set.profile = wem::ProfileId::Generic;
        set.looks.looks.push_back(wem::Look{});
        set.resizeBindings(1);
        set.slotBindings[0].byLook[0] = 0;
        wem::Material material;
        material.name = "card";
        material.InitCommon().body = wem::PbrDeferredBody{};
        set.materials.push_back(std::move(material));
        model.profileSets.push_back(std::move(set));
        document.models.push_back(std::move(model));
    }

    wem::CommonMaterial& Common() {
        return document.models[0].setFor(wem::ProfileId::Generic)->materials[0].InitCommon();
    }
    wem::PbrDeferredBody& Body() {
        return *Common().pbr();
    }
    const wem::CommonMaterial& Written(wem::ProfileId target) {
        const wem::ProfileMaterialSet* set = document.models[0].setFor(target);
        REQUIRE(set);
        return set->materials.at(set->slotBindings.at(0).byLook.at(0)).Common();
    }

    u32 Map(const std::string& name, u32 size, const std::function<Rgba(u32, u32)>& texel,
            tx::TextureKind alpha = tx::TextureKind::Unused) {
        tx::Texture pixels = tx::Texture::create2D(tx::PixelFormat::RGBA8, size, size, 1);
        const auto px = pixels.mipData(0);
        for (u32 y = 0; y < size; ++y)
            for (u32 x = 0; x < size; ++x) {
                const Rgba c = texel(x, y);
                std::copy(c.begin(), c.end(), px.begin() + (y * size + x) * 4);
            }
        return AddBakedTexture(document, baked, name, std::move(pixels), {tx::TextureKind::Other, alpha, false});
    }
    void Bind(Slot slot, u32 texture, u32 uvSet = 0, f32 scale = 1.0f) {
        wem::TextureInput input;
        input.texture = texture;
        input.uvSet = uvSet;
        input.uvTransform.m[0][0] = input.uvTransform.m[1][1] = scale;
        Body().set(slot, input);
    }

    const tx::Texture& Picture(u32 texture) const {
        return baked.at(texture).texture;
    }
    u32 Encode(wem::ProfileId target, const PbrEncodeOptions& options = {}) {
        return EncodePbrSurfaces(document, nullptr, target, options, baked, diagnostics);
    }
};

Vector4f Texel(const tx::Texture& t, u32 x, u32 y) {
    const u8* p = t.mipData(0).data() + (usize{y} * t.width() + x) * 4;
    return {p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, p[3] / 255.0f};
}
Vector3f Linear(const Vector4f& c) {
    return {color::SrgbToLinear(c.x), color::SrgbToLinear(c.y), color::SrgbToLinear(c.z)};
}
f32 Light(const Vector3f& c) {
    return color::Rec709Luminance(c.x, c.y, c.z);
}

/// Four materials in one: painted, a dull metal, gold, and black rubber.
constexpr Rgba kColors[4] = {{200, 60, 40, 255}, {120, 120, 130, 128}, {255, 200, 90, 64}, {10, 10, 10, 0}};
constexpr Rgba kOrms[4] = {{255, 128, 0, 0}, {200, 80, 255, 0}, {128, 40, 255, 0}, {100, 250, 0, 0}};

u32 Quarter(u32 x, u32 y, u32 size) {
    return (x >= size / 2 ? 1u : 0u) + (y >= size / 2 ? 2u : 0u);
}

/// What the source means by quarter @p q.
struct Meant {
    Vector3f diffuse, f0;
    f32 roughness, occlusion;
};
Meant MeantBy(u32 q, f32 dielectric = 0.04f) {
    const Rgba c = kColors[q], o = kOrms[q];
    const Vector3f base{color::SrgbToLinear(c[0] / 255.0f), color::SrgbToLinear(c[1] / 255.0f),
                        color::SrgbToLinear(c[2] / 255.0f)};
    const f32 metal = o[2] / 255.0f;
    return {base * (1.0f - metal),
            base * metal + Vector3f{dielectric, dielectric, dielectric} * (1.0f - metal), o[1] / 255.0f, o[0] / 255.0f};
}

Card3 Quarters(u32 size = 64) {
    Card3 card;
    card.Bind(Slot::BaseColor, card.Map("card_basecolor", size, [&](u32 x, u32 y) { return kColors[Quarter(x, y, size)]; }));
    card.Bind(Slot::Orm, card.Map("card_orm", size, [&](u32 x, u32 y) { return kOrms[Quarter(x, y, size)]; }));
    return card;
}

/// The middle of quarter @p q of a map @p size on a side.
std::array<u32, 2> MiddleOf(u32 q, const tx::Texture& t) {
    return {t.width() / 4 + (q & 1) * t.width() / 2, t.height() / 4 + (q >> 1) * t.height() / 2};
}

const wem::CompositeLayer* LayerOf(const wem::CompositeBody& body, Channel channel, u32 nth = 0) {
    const std::vector<u32> layers = body.layersOf(channel);
    return nth < layers.size() ? &body.layers[layers[nth]] : nullptr;
}

} // namespace

TEST_CASE("Reforged lights a PBR surface as its source does", "[pbr]") {
    Card3 card = Quarters();
    // Plain and packed, Reforged could read it as it is; apart it could not.
    CHECK_FALSE(EncodesPbrSurfaces(card.document, wem::ProfileId::Wc3Reforged));
    card.Bind(Slot::AmbientOcclusion, card.Map("card_ao", 4, [](u32, u32) { return Rgba{255, 255, 255, 255}; }));
    REQUIRE(EncodesPbrSurfaces(card.document, wem::ProfileId::Wc3Reforged));
    const std::vector<std::pair<Slot, wem::TextureInput>> before = card.Body().slots;
    REQUIRE(card.Encode(wem::ProfileId::Wc3Reforged) == 1);

    const wem::PbrDeferredBody* body = card.Written(wem::ProfileId::Wc3Reforged).pbr();
    REQUIRE(body);
    const wem::TextureInput* base = body->find(Slot::BaseColor);
    const wem::TextureInput* orm = body->find(Slot::Orm);
    REQUIRE(base);
    REQUIRE(orm);
    CHECK(body->find(Slot::Emissive) == nullptr);
    CHECK(body->find(Slot::AmbientOcclusion) == nullptr);
    CHECK(card.document.textures[base->texture].path == "card_diffuse");
    CHECK(card.document.textures[orm->texture].path == "card_orm_2");
    CHECK(card.baked.at(base->texture).format == tx::PixelFormat::BC1);
    const tx::Texture& colours = card.Picture(base->texture);
    const tx::Texture& packed = card.Picture(orm->texture);
    REQUIRE(colours.width() == 64);
    for (u32 q = 0; q < 4; ++q) {
        INFO("quarter " << q);
        const auto [x, y] = MiddleOf(q, colours);
        const Vector3f a = Linear(Texel(colours, x, y));
        const Vector4f p = Texel(packed, x, y);
        const Meant meant = MeantBy(q);
        // ps_ibl.slang: F0 = m A, diffuse = (1 - m) A, roughness = 0.9 g + 0.05.
        CHECK(Light(a * (1.0f - p.z)) == Catch::Approx(Light(meant.diffuse)).margin(0.01));
        CHECK(Light(a * p.z) == Catch::Approx(Light(meant.f0)).margin(0.01));
        CHECK(0.9f * p.y + 0.05f == Catch::Approx(std::clamp(meant.roughness, 0.05f, 0.95f)).margin(0.005));
        CHECK(p.x == Catch::Approx(meant.occlusion).margin(0.005));
        CHECK(p.w == 0.0f); // no team colour
    }
    // Metal keeps its hue.
    const auto [x, y] = MiddleOf(2, colours);
    const Vector3f gold = Linear(Texel(colours, x, y));
    CHECK(gold.z / gold.x == Catch::Approx(color::SrgbToLinear(90 / 255.0f)).margin(0.03));
    // The source goes on naming its own maps, and what was read is let go.
    REQUIRE(card.Body().slots.size() == before.size());
    for (usize i = 0; i < before.size(); ++i) {
        CHECK(card.Body().slots[i].second.texture == before[i].second.texture);
        CHECK_FALSE(card.baked.contains(before[i].second.texture));
    }
}

TEST_CASE("StarCraft II gets a PBR surface's diffuse and reflectance apart", "[pbr]") {
    Card3 card = Quarters();
    card.Bind(Slot::Normal, card.Map("card_normal", 32, [](u32, u32) { return Rgba{160, 90, 240, 255}; }));
    card.Bind(Slot::Emissive, card.Map("card_glow", 16, [](u32 x, u32) { return x < 8 ? Rgba{0, 0, 0, 255} : Rgba{255, 128, 0, 255}; }));
    card.Body().emissiveFactor = {4.0f, 4.0f, 4.0f};
    REQUIRE(card.Encode(wem::ProfileId::Sc2) == 1);
    const wem::CommonMaterial& common = card.Written(wem::ProfileId::Sc2);
    const wem::CompositeBody* body = common.composite();
    REQUIRE(body);
    CHECK(body->simulateRoughness);
    CHECK(body->specularFactor.x == 2.0f);
    const wem::CompositeLayer* colour = LayerOf(*body, Channel::Color);
    const wem::CompositeLayer* specular = LayerOf(*body, Channel::Specular);
    const wem::CompositeLayer* normal = LayerOf(*body, Channel::Normal);
    const wem::CompositeLayer* occlusion = LayerOf(*body, Channel::AmbientOcclusion);
    const wem::CompositeLayer* glow = LayerOf(*body, Channel::Emissive);
    REQUIRE(colour);
    REQUIRE(specular);
    REQUIRE(normal);
    REQUIRE(occlusion);
    REQUIRE(glow);
    REQUIRE(LayerOf(*body, Channel::Gloss));
    CHECK(LayerOf(*body, Channel::Gloss)->input.texture == specular->input.texture);
    // An opaque material's diffuse alpha is where team colour would show.
    CHECK(LayerOf(*body, Channel::Coverage) == nullptr);
    CHECK(card.baked.at(colour->input.texture).format == tx::PixelFormat::BC1);
    // No game's cube for a card.
    CHECK(LayerOf(*body, Channel::Environment) == nullptr);
    for (u32 q = 0; q < 4; ++q) {
        INFO("quarter " << q);
        const auto [x, y] = MiddleOf(q, card.Picture(colour->input.texture));
        const Meant meant = MeantBy(q);
        const Vector3f d = Linear(Texel(card.Picture(colour->input.texture), x, y));
        const Vector4f s = Texel(card.Picture(specular->input.texture), x, y);
        // With no cube to reflect, a metal is painted its colour.
        CHECK(d.x == Catch::Approx(color::SrgbToLinear(kColors[q][0] / 255.0f)).margin(0.01));
        CHECK(d.z == Catch::Approx(color::SrgbToLinear(kColors[q][2] / 255.0f)).margin(0.01));
        CHECK(Linear(s).x == Catch::Approx(meant.f0.x).margin(0.01));
        CHECK(Linear(s).z == Catch::Approx(meant.f0.z).margin(0.01));
        CHECK(1.0f - s.w == Catch::Approx(meant.roughness).margin(0.005));
        CHECK(Texel(card.Picture(occlusion->input.texture), x, y).x == Catch::Approx(meant.occlusion).margin(0.005));
    }
    // x in the alpha, y as it was.
    const Vector4f n = Texel(card.Picture(normal->input.texture), 3, 3);
    CHECK(n.w == Catch::Approx(160 / 255.0f));
    CHECK(n.y == Catch::Approx(90 / 255.0f));
    CHECK(card.Picture(normal->input.texture).width() == 32);
    // Four times as bright as a map holds.
    CHECK(body->emissiveFactor.x == Catch::Approx(4.0f));
    CHECK(card.Picture(glow->input.texture).width() == 16);
    CHECK(Linear(Texel(card.Picture(glow->input.texture), 12, 3)).x == Catch::Approx(1.0f));
    CHECK(Linear(Texel(card.Picture(glow->input.texture), 2, 3)).x == 0.0f);
}

TEST_CASE("Classic gets a PBR surface's colour times its occlusion, and its glow over it", "[pbr]") {
    Card3 card = Quarters();
    card.Common().blend = wem::BlendMode::AlphaKey;
    card.Common().alphaTestThreshold = 0.25f;
    card.Bind(Slot::Emissive, card.Map("card_glow", 64, [](u32, u32) { return Rgba{255, 128, 0, 255}; }));
    card.Body().emissiveFactor = {1.0f, 1.0f, 1.0f};
    REQUIRE(card.Encode(wem::ProfileId::Wc3Classic) == 1);
    const wem::CommonMaterial& common = card.Written(wem::ProfileId::Wc3Classic);
    const wem::CompositeBody* body = common.composite();
    REQUIRE(body);
    REQUIRE(body->layers.size() == 2);
    const wem::CompositeLayer* colour = LayerOf(*body, Channel::Color);
    const wem::CompositeLayer* glow = LayerOf(*body, Channel::Emissive);
    REQUIRE(colour);
    REQUIRE(glow);
    CHECK(glow->op == wem::CompositeOp::Add);
    CHECK(common.alphaTestThreshold == 0.75f);
    for (u32 q = 0; q < 4; ++q) {
        INFO("quarter " << q);
        const tx::Texture& t = card.Picture(colour->input.texture);
        const auto [x, y] = MiddleOf(q, t);
        const f32 occlusion = kOrms[q][0] / 255.0f;
        CHECK(Linear(Texel(t, x, y)).x ==
              Catch::Approx(color::SrgbToLinear(kColors[q][0] / 255.0f) * occlusion).margin(0.005));
        // Cut where it was cut, which Classic does at three quarters.
        const bool there = kColors[q][3] / 255.0f >= 0.25f;
        CHECK((Texel(t, x, y).w >= 0.75f) == there);
        CHECK((Linear(Texel(card.Picture(glow->input.texture), x, y)).x > 0.5f) == there);
    }
}

TEST_CASE("A cut-out keeps its edge at the value Reforged tests", "[pbr]") {
    Card3 card = Quarters();
    card.Common().blend = wem::BlendMode::AlphaKey;
    card.Common().alphaTestThreshold = 0.4f;
    card.Bind(Slot::AmbientOcclusion, card.Map("card_ao", 4, [](u32, u32) { return Rgba{255, 255, 255, 255}; }));
    REQUIRE(card.Encode(wem::ProfileId::Wc3Reforged) == 1);
    const wem::CommonMaterial& common = card.Written(wem::ProfileId::Wc3Reforged);
    CHECK(common.alphaTestThreshold == 0.75f);
    const u32 base = common.pbr()->find(Slot::BaseColor)->texture;
    CHECK(card.baked.at(base).format == tx::PixelFormat::BC3);
    for (u32 q = 0; q < 4; ++q) {
        const tx::Texture& t = card.Picture(base);
        const auto [x, y] = MiddleOf(q, t);
        CHECK((Texel(t, x, y).w >= 0.75f) == (kColors[q][3] / 255.0f >= 0.4f));
    }
}

TEST_CASE("Maps laid out apart are read as one", "[pbr]") {
    const auto ramp = [](u32, u32 y) { return Rgba{static_cast<u8>(y * 4), 0, 0, 255}; };
    SECTION("an occlusion on the second UV set") {
        Card3 card = Quarters();
        card.Body().slots.clear();
        card.Bind(Slot::BaseColor, card.Map("card_basecolor", 64, [](u32, u32) { return Rgba{255, 255, 255, 255}; }));
        card.Bind(Slot::AmbientOcclusion, card.Map("card_ao", 64, ramp), 1);
        card.Body().metallicFactor = 0.0f;
        REQUIRE(card.Encode(wem::ProfileId::Sc2) == 1);
        const wem::CompositeBody* body = card.Written(wem::ProfileId::Sc2).composite();
        const wem::CompositeLayer* occlusion = LayerOf(*body, Channel::AmbientOcclusion);
        REQUIRE(occlusion);
        CHECK(occlusion->input.uvSet == 0);
        // The set is upside down, and so is what it lays out.
        const tx::Texture& t = card.Picture(occlusion->input.texture);
        for (const u32 y : {8u, 24u, 40u, 56u})
            CHECK(Texel(t, 20, y).x == Catch::Approx((63.0f - y) * 4.0f / 255.0f).margin(0.02));
    }
    SECTION("a map that repeats twice as often") {
        Card3 card = Quarters();
        card.Body().slots.clear();
        card.Bind(Slot::BaseColor, card.Map("card_basecolor", 32, [](u32, u32) { return Rgba{255, 255, 255, 255}; }));
        card.Bind(Slot::Roughness, card.Map("card_rough", 64, ramp), 0, 2.0f);
        card.Body().metallicFactor = 0.0f;
        REQUIRE(card.Encode(wem::ProfileId::Wc3Reforged) == 1);
        const wem::PbrDeferredBody* body = card.Written(wem::ProfileId::Wc3Reforged).pbr();
        const wem::TextureInput* orm = body->find(Slot::Orm);
        REQUIRE(orm);
        CHECK(orm->uvTransform.isIdentity());
        CHECK(body->find(Slot::BaseColor)->uvTransform.isIdentity());
        const tx::Texture& t = card.Picture(orm->texture);
        REQUIRE(t.width() == 128);
        for (const u32 y : {40u, 50u, 104u, 114u})
            CHECK(0.9f * Texel(t, 5, y).y + 0.05f == Catch::Approx((y % 64) * 4.0f / 255.0f).margin(0.01));
    }
    SECTION("every map repeating alike keeps the rate") {
        Card3 card = Quarters();
        card.Body().slots.clear();
        card.Bind(Slot::BaseColor, card.Map("card_basecolor", 32, [](u32, u32) { return Rgba{255, 255, 255, 255}; }), 0, 5.0f);
        card.Bind(Slot::Roughness, card.Map("card_rough", 32, ramp), 0, 5.0f);
        REQUIRE(card.Encode(wem::ProfileId::Wc3Reforged) == 1);
        const wem::TextureInput* base = card.Written(wem::ProfileId::Wc3Reforged).pbr()->find(Slot::BaseColor);
        REQUIRE(base);
        CHECK(base->uvTransform.m[0][0] == Catch::Approx(5.0f));
        CHECK(card.Picture(base->texture).width() == 32);
    }
}

TEST_CASE("No map is larger than asked, and one of nothing is small", "[pbr]") {
    Card3 card = Quarters(256);
    REQUIRE(card.Encode(wem::ProfileId::Sc2, {.maxTextureSize = 64}) == 1);
    const wem::CompositeBody* body = card.Written(wem::ProfileId::Sc2).composite();
    CHECK(card.Picture(LayerOf(*body, Channel::Color)->input.texture).width() == 64);

    Card3 plain;
    plain.Body().baseColorFactor = {0.5f, 0.25f, 0.125f, 1.0f};
    plain.Body().metallicFactor = 0.0f;
    REQUIRE(plain.Encode(wem::ProfileId::Sc2) == 1);
    const wem::CompositeBody* flat = plain.Written(wem::ProfileId::Sc2).composite();
    const tx::Texture& colour = plain.Picture(LayerOf(*flat, Channel::Color)->input.texture);
    CHECK(colour.width() == 4);
    CHECK(Linear(Texel(colour, 1, 1)).y == Catch::Approx(0.25f).margin(0.01));
}

TEST_CASE("Sets added one after another have files of their own", "[pbr]") {
    Card3 card;
    card.Body().baseColorFactor = {0.5f, 0.25f, 0.125f, 1.0f};
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "wdx_pbr_cross";
    std::filesystem::remove_all(folder);
    const auto files = [&] {
        usize count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(folder))
            count += entry.is_regular_file();
        return count;
    };
    // What a game's set reads, each a file beside the model.
    const auto read = [&](wem::ProfileId profile) {
        usize count = 0;
        for (const wem::CompositeLayer& layer : card.Written(profile).composite()->layers) {
            const std::string& path = card.document.textures.at(layer.input.texture).path;
            INFO(path);
            CHECK(std::filesystem::is_regular_file(folder / path));
            ++count;
        }
        return count;
    };
    REQUIRE_FALSE(CrossPbrMaterials(card.document, wem::ProfileId::Wc3Classic, nullptr, folder, card.diagnostics));
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Sc2}) {
        const usize before = card.document.textures.size();
        card.document.declare(profile);
        REQUIRE(wem::DeriveProfile(card.document, wem::ProfileId::Generic, profile).ok);
        REQUIRE(CrossPbrMaterials(card.document, profile, nullptr, folder, card.diagnostics));
        CHECK(read(profile) > 0);
        CHECK(card.document.textures.size() > before);
    }
    CHECK(files() == card.document.textures.size());
    CHECK(card.Body().slots.empty()); // the set they came from is as it was
    std::filesystem::remove_all(folder);
}

TEST_CASE("A PBR surface's rim and scroll go with it", "[pbr]") {
    const auto dressed = [] {
        Card3 card = Quarters();
        card.Bind(Slot::AmbientOcclusion, card.Map("card_ao", 4, [](u32, u32) { return Rgba{128, 255, 255, 255}; }));
        wem::MaterialFeature rim, scroll;
        wem::FresnelFeature fresnel;
        fresnel.color = {0.5f, 0.25f, 0.0f};
        fresnel.exponent = 2.0f;
        fresnel.outMax = 0.5f;
        rim.id = 1;
        rim.payload = fresnel;
        wem::UvAnimationFeature motion;
        motion.scrollRate = {0.5f, 0.0f};
        scroll.id = 2;
        scroll.layer = 0;
        scroll.payload = motion;
        card.Common().features = {rim, scroll};
        return card;
    };
    const auto rimOf = [](const wem::CommonMaterial& common) {
        const wem::MaterialFeature* rim = common.feature(wem::FeatureKind::Fresnel);
        REQUIRE(rim);
        CHECK(rim->layer == wem::kWholeMaterial);
        return rim->fresnel()->color;
    };
    Card3 reforged = dressed();
    REQUIRE(reforged.Encode(wem::ProfileId::Wc3Reforged) == 1);
    CHECK(rimOf(reforged.Written(wem::ProfileId::Wc3Reforged)).x == 0.5f);

    Card3 starcraft = dressed();
    REQUIRE(starcraft.Encode(wem::ProfileId::Sc2) == 1);
    const wem::CommonMaterial& common = starcraft.Written(wem::ProfileId::Sc2);
    CHECK(rimOf(common).x == Catch::Approx(color::LinearToSrgb(0.5f)));
    // Every layer scrolls, each by a feature of its own.
    std::set<u32> layers, ids;
    for (const wem::MaterialFeature& f : common.features) {
        CHECK(ids.insert(f.id).second);
        if (f.uvAnimation())
            layers.insert(f.layer);
    }
    CHECK(layers.size() == common.ordinalCount());
}

TEST_CASE("What a dielectric reflects is the packed map's to say", "[pbr]") {
    Card3 card;
    card.Bind(Slot::BaseColor, card.Map("card_basecolor", 4, [](u32, u32) { return Rgba{128, 128, 128, 255}; }));
    card.Bind(Slot::Orm, card.Map("card_orm", 4, [](u32, u32) { return Rgba{255, 128, 0, 64}; }, tx::TextureKind::Specular));
    REQUIRE(card.Encode(wem::ProfileId::Sc2) == 1);
    const wem::CompositeBody* body = card.Written(wem::ProfileId::Sc2).composite();
    const Vector3f f0 = Linear(Texel(card.Picture(LayerOf(*body, Channel::Specular)->input.texture), 1, 1));
    CHECK(f0.x == Catch::Approx(64 / 255.0f * io::kOwReflectanceRange).margin(0.002));
}
