// ============================================================================
// M3SurfaceTable + the adapter's canonical texture set (device-free).
//
// Synthetic models throughout, m3_anim_builders' argument: the behaviours
// worth pinning — the trailing-NUL path trap, case-insensitive dedupe, the
// per-layer emissive slots carrying their own blend modes, the composite
// dominant-section pick, the unauthored-tint sentinels, the team-mask gate,
// the energy-conserving spec dim — need materials keyed against each other in
// ways no single shipped model exercises in isolation.
// ============================================================================

#include "io/m3/m3_model_adapter.h"
#include "renderer/core/draw_list.h"
#include "renderer/profiles/sc2_heroes/m3_surface_table.h"
#include "renderer/sc2/sc2_lens_flare.h"
#include "renderer/sc2/sc2_mirror.h"
#include "renderer/sc2/sc2_projector_life.h"
#include "renderer/sc2/sc2_splat.h"
#include "renderer/sc2/sc2_unproject.h"

#include <cmath>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::profiles::sc2_heroes;
namespace wio = whiteout::flakes::io;

namespace {

m3::TextureLayer TexLayer(std::string path, m3::UVMappingMode uv = m3::UVMappingMode::ExplicitUV0,
                          m3::ColorChannelSelect ch = m3::ColorChannelSelect::RGB) {
    m3::TextureLayer l;
    l.texturePath = std::move(path);
    l.uvMapping = uv;
    l.colorType = ch;
    l.color.initValue = {255, 255, 255, 255}; // BGRA white
    l.rgbMultiply.initValue = 1.0f;
    l.mapAlpha.initValue = 1.0f;
    return l;
}

/// A one-region, one-batch division whose batch names MATM entry @p matm.
m3::MeshDivision Division(u16 matm) {
    m3::MeshDivision div;
    m3::Region region;
    region.firstVertex = 0;
    region.vertexCount = 3;
    region.firstIndex = 0;
    region.indexCount = 3;
    div.regions.push_back(region);
    m3::Batch batch;
    batch.regionIndex = 0;
    batch.materialIndex = matm;
    div.batches.push_back(batch);
    return div;
}

m3::MaterialMap Matm(m3::MaterialType type, u32 index) {
    m3::MaterialMap m;
    m.materialType = type;
    m.materialIndex = index;
    return m;
}

constexpr std::size_t kOneRegion[] = {0};
/// The MATM index `Division(0)` names, as the adapter would report it.
constexpr u32 kMatm0[] = {0};

// crc32 of the fragment and property names a MADD record keys on. Only the
// handful these tests need — the full table lives in WhiteoutLib.
constexpr u32 kFragDiffuse = 0x611cefedu;
constexpr u32 kFragEnvio = 0xb48618d1u;
constexpr u32 kFragLightingDeferred = 0x28828f0cu;
constexpr u32 kFragFog = 0xbae5abf3u;
constexpr u32 kFragRailTex = 0x22bd4618u;
constexpr u32 kPropTexDiffuse = 0xc6443019u;
constexpr u32 kPropTexEnvironmentMap = 0x3b7d7ea1u;
constexpr u32 kPropEnvioControl = 0x6ce1012fu;
constexpr u32 kPropTex = 0xd2a03992u;

struct MaddProperty {
    u32 hash;
    std::vector<u8> value;
};
struct MaddGroup {
    u32 hash;
    std::vector<MaddProperty> properties;
};

/// A `MADD` property blob: the two-level dictionary `decodeProperties` reads,
/// built here because there is no writer for it and a data-driven material is
/// nothing without one. Both levels store parallel arrays behind absolute
/// offsets, and the decoder rejects the record outright if any of them is off
/// by a byte, so the offsets are computed rather than assumed.
std::vector<u8> MaddBlob(const std::vector<MaddGroup>& groups) {
    std::vector<u8> blob;
    auto put = [&blob](const void* bytes, std::size_t n) {
        const auto* p = static_cast<const u8*>(bytes);
        blob.insert(blob.end(), p, p + n);
    };
    auto put32 = [&put](u32 v) { put(&v, sizeof v); };
    auto put16 = [&put](u16 v) { put(&v, sizeof v); };
    auto put64 = [&put](u64 v) { put(&v, sizeof v); };
    auto patch64 = [&blob](std::size_t at, u64 v) { std::memcpy(blob.data() + at, &v, sizeof v); };

    const u32 n = static_cast<u32>(groups.size());
    put32(n);
    put64(20);                    // the key array follows the 20-byte header
    put64(20ull + 4ull * n);      // then the group offsets
    for (const auto& g : groups)
        put32(g.hash);
    const std::size_t groupOffsets = blob.size();
    for (u32 i = 0; i < n; ++i)
        put64(0);

    for (u32 i = 0; i < n; ++i) {
        const auto& g = groups[i];
        patch64(groupOffsets + 8ull * i, blob.size());
        const u32 count = static_cast<u32>(g.properties.size());
        if (count == 0) {
            // A fragment with no properties — the decoder demands all four
            // arrays be null rather than empty.
            put32(0);
            for (int j = 0; j < 4; ++j)
                put64(0);
            continue;
        }
        const u64 at = blob.size();
        const u64 hashes = at + 36, sizes = hashes + 4ull * count;
        const u64 types = sizes + 2ull * count, values = types + count;
        put32(count);
        put64(hashes);
        put64(sizes);
        put64(types);
        put64(values);
        for (const auto& prop : g.properties)
            put32(prop.hash);
        for (const auto& prop : g.properties)
            put16(static_cast<u16>(prop.value.size()));
        for (u32 j = 0; j < count; ++j)
            blob.push_back(1); // live slot
        const std::size_t valueOffsets = blob.size();
        for (u32 j = 0; j < count; ++j)
            put64(0);
        for (u32 j = 0; j < count; ++j) {
            patch64(valueOffsets + 8ull * j, blob.size());
            put(g.properties[j].value.data(), g.properties[j].value.size());
        }
    }
    return blob;
}

/// `{u32 index into texturePaths, u32 source}` — how a Tex* property points.
std::vector<u8> MaddTex(u32 index) {
    std::vector<u8> v(8, 0);
    std::memcpy(v.data(), &index, sizeof index);
    return v;
}

std::vector<u8> MaddU32(u32 value) {
    std::vector<u8> v(4);
    std::memcpy(v.data(), &value, sizeof value);
    return v;
}

/// The hash both the blob's keys and the engine's track names use.
constexpr u32 Crc(std::string_view s) {
    u32 c = 0xFFFFFFFFu;
    for (const char ch : s) {
        c ^= static_cast<u8>(ch);
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

/// `{u32 channel, f32 multiply, f32 add, f32 alpha, bool invert, bool clamp}`,
/// the channel in MADD's own numbering.
std::vector<u8> MaddChannel(u32 channel, f32 alpha = 1.0f) {
    std::vector<u8> v(20, 0);
    const f32 multiply = 1.0f;
    std::memcpy(v.data(), &channel, 4);
    std::memcpy(v.data() + 4, &multiply, 4);
    std::memcpy(v.data() + 12, &alpha, 4);
    return v;
}

std::vector<u8> MaddF32(f32 value) {
    std::vector<u8> v(4);
    std::memcpy(v.data(), &value, sizeof value);
    return v;
}

} // namespace

TEST_CASE("m3_surface_table: canonical texture set dedupes case-insensitively") {
    m3::Model model;
    m3::StandardMaterial a;
    a.diffuseLayer = TexLayer("Assets/Textures/Marine_Diff.dds");
    a.normalLayer = TexLayer("Assets/Textures/Marine_Norm.dds");
    m3::StandardMaterial b;
    // Same diffuse, different case — one entry, first-seen spelling.
    b.diffuseLayer = TexLayer("assets/textures/MARINE_diff.dds");
    b.specularLayer = TexLayer("Assets/Textures/Marine_Spec.dds");
    model.standardMaterials = {a, b};

    const auto refs = wio::CollectM3Textures(model);
    REQUIRE(refs.size() == 3);
    CHECK(refs[0].path == "Assets/Textures/Marine_Diff.dds");
    CHECK(refs[1].path == "Assets/Textures/Marine_Norm.dds");
    CHECK(refs[2].path == "Assets/Textures/Marine_Spec.dds");
}

TEST_CASE("m3_surface_table: the Ref<CHAR> trailing NUL never reaches a key") {
    // The parser keeps the terminator: size() is one past the text. A raw
    // copy would make the asset key silently miss CASC forever.
    std::string withNul = "Assets/Textures/Zergling_Diff.dds";
    withNul.push_back('\0');

    CHECK(wio::M3CleanPath(withNul) == "Assets/Textures/Zergling_Diff.dds");

    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer(withNul);
    model.standardMaterials = {mat};
    const auto refs = wio::CollectM3Textures(model);
    REQUIRE(refs.size() == 1);
    CHECK(refs[0].path == "Assets/Textures/Zergling_Diff.dds");
    CHECK(refs[0].path.find('\0') == std::string::npos);
}

TEST_CASE("m3_surface_table: wrap flags come from the layer") {
    m3::Model model;
    m3::StandardMaterial mat;
    auto layer = TexLayer("a.dds");
    layer.flags = static_cast<m3::TextureLayerFlag>(
        static_cast<u32>(m3::TextureLayerFlag::UVWrapX) |
        static_cast<u32>(m3::TextureLayerFlag::UVWrapY));
    mat.diffuseLayer = layer;
    model.standardMaterials = {mat};
    const auto refs = wio::CollectM3Textures(model);
    REQUIRE(refs.size() == 1);
    CHECK(refs[0].wrapFlags == 0x3u);
}

TEST_CASE("m3_surface_table: layer slots resolve, including the fallbacks") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.blendMode = m3::BlendMode::Opaque;
    mat.specularExponent = 64.0f;
    mat.hdrEmissiveMultiplier = 2.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    mat.specularMode = m3::SpecularMode::AlphaOnly;
    mat.emissiveBlendMode2 = m3::LayerBlendOp::Add;

    // RGBA diffuse: the alpha is the team mask, so the slot carries
    // TEAMCOLOR_DIFFUSE.
    mat.diffuseLayer =
        TexLayer("d.dds", m3::UVMappingMode::ExplicitUV0, m3::ColorChannelSelect::RGBA);
    mat.specularLayer = TexLayer("s.dds");
    // Emissive layer 1 exists but is INACTIVE (no path, no solid flag) — its
    // slot stays off; layer 2 lands in ITS OWN slot with emissiveBlendMode2.
    mat.emissiveLayer1 = m3::TextureLayer{};
    mat.emissiveLayer2 = TexLayer("e2.dds");
    mat.normalLayer = TexLayer("n.dds", m3::UVMappingMode::ExplicitUV1);
    // Alpha mask authored with the default RGB channel select — the table
    // rewrites it to Alpha, because a mask samples its alpha.
    mat.alphaLayer1 = TexLayer("m.dds");

    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    REQUIRE(table->Count() == 1);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->specularExponent == 64.0f);
    // hdrEmissiveMultiplier is a surface field now — the shader scales the
    // additive emissive SUM with it (team adds included), not the layer tint.
    CHECK_THAT(s->emissiveMultiplier, Catch::Matchers::WithinAbs(2.0f, 1e-5f));

    const auto& diffuse = s->layers[0];
    CHECK(diffuse.mode == 1);
    CHECK(diffuse.textureId == 0);
    CHECK(diffuse.uvSource == 0);
    CHECK(diffuse.teamColorMode == 1);

    const auto& spec = s->layers[2];
    CHECK(spec.mode == 1);
    // SpecularMode::AlphaOnly folds into the channel select.
    CHECK(spec.channels == static_cast<u8>(m3::ColorChannelSelect::Alpha));
    // No SimulateRoughness: the specular is as bright as authored.
    CHECK_THAT(spec.tint.x, Catch::Matchers::WithinAbs(1.0f, 1e-6f));
    CHECK_THAT(spec.postScale, Catch::Matchers::WithinAbs(1.0f, 1e-6f));

    const auto& emissive1 = s->layers[3];
    CHECK(emissive1.mode == 0);

    const auto& emissive2 = s->layers[4];
    CHECK(emissive2.mode == 1);
    CHECK(emissive2.blendOp == static_cast<u8>(m3::LayerBlendOp::Add));
    CHECK_THAT(emissive2.tint.x, Catch::Matchers::WithinAbs(1.0f, 1e-5f));

    const auto& normal = s->layers[5];
    CHECK(normal.mode == 1);
    CHECK(normal.uvSource == 1);

    const auto& mask = s->layers[6];
    CHECK(mask.mode == 1);
    CHECK(mask.channels == static_cast<u8>(m3::ColorChannelSelect::Alpha));

    const auto& decal = s->layers[1];
    CHECK(decal.mode == 0);
}

TEST_CASE("m3_surface_table: the decal op and the team colour follow the permutation") {
    // 0x102B362F0: b_iDecalOp is always Lerp, and TEAMCOLOR_DIFFUSE needs an
    // RGBA select on anything but a doodad.
    const auto build = [](m3::ColorChannelSelect diffuseSelect, m3::MaterialClass cls) {
        m3::Model model;
        m3::StandardMaterial mat;
        mat.materialClass = cls;
        mat.layerBlendMode = m3::LayerBlendOp::Mod;
        mat.diffuseLayer = TexLayer("d.dds", m3::UVMappingMode::ExplicitUV0, diffuseSelect);
        mat.decalLayer = TexLayer("decal.dds", m3::UVMappingMode::ExplicitUV1,
                                  m3::ColorChannelSelect::RGBA);
        model.standardMaterials = {mat};
        model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
        model.divisions = {Division(0)};
        return BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    };

    const auto unit = build(m3::ColorChannelSelect::RGBA, m3::MaterialClass::Unit);
    REQUIRE(unit->Surface(0) != nullptr);
    CHECK(unit->Surface(0)->layers[1].blendOp == static_cast<u8>(m3::LayerBlendOp::Lerp));
    CHECK(unit->Surface(0)->layers[0].teamColorMode == 1);

    const auto doodad = build(m3::ColorChannelSelect::RGBA, m3::MaterialClass::Doodad);
    REQUIRE(doodad->Surface(0) != nullptr);
    CHECK(doodad->Surface(0)->layers[0].teamColorMode == 0);

    const auto alpha = build(m3::ColorChannelSelect::Alpha, m3::MaterialClass::Unit);
    REQUIRE(alpha->Surface(0) != nullptr);
    CHECK(alpha->Surface(0)->layers[0].teamColorMode == 0);
}

TEST_CASE("m3_surface_table: a layer's zeros are zeros, under the flags that read them") {
    m3::Model model;
    m3::StandardMaterial mat;
    // The parser always fills these from the file; a synthetic material has
    // to say so or the tint checks below multiply by stack garbage.
    mat.hdrEmissiveMultiplier = 1.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    // A solid-colour emissive: Color flag, no texture.
    m3::TextureLayer solid;
    solid.flags = m3::TextureLayerFlag::Color;
    solid.color.initValue = {0, 128, 255, 255}; // BGRA: red 255, green 128, blue 0
    solid.rgbMultiply.initValue = 1.0f;
    mat.emissiveLayer1 = solid;
    // Neither flag 0x40 nor 0x80: the multiply and the add are not read.
    m3::TextureLayer unread;
    unread.texturePath = "d.dds";
    unread.rgbAdd.initValue = 0.5f;
    unread.mapAlpha.initValue = 1.0f;
    mat.diffuseLayer = unread;
    // Both flags, and a multiply of zero: the layer is off.
    m3::TextureLayer off = unread;
    off.flags = static_cast<m3::TextureLayerFlag>(0xC0u);
    mat.specularLayer = off;
    mat.specularExponent = 0.0f;
    // A solid colour at its null is never uploaded, and the parameter is black.
    m3::TextureLayer none;
    none.flags = m3::TextureLayerFlag::Color;
    mat.emissiveLayer2 = none;

    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);

    const auto& emissive = s->layers[3];
    CHECK(emissive.mode == 2);
    CHECK(emissive.textureId == -1);
    CHECK_THAT(emissive.color.x, Catch::Matchers::WithinAbs(1.0f, 1e-5f));         // r
    CHECK_THAT(emissive.color.y, Catch::Matchers::WithinAbs(128.0f / 255.0f, 1e-5f)); // g
    CHECK_THAT(emissive.color.z, Catch::Matchers::WithinAbs(0.0f, 1e-5f));         // b
    CHECK_THAT(emissive.tint.y, Catch::Matchers::WithinAbs(1.0f, 1e-5f));

    const auto& diffuse = s->layers[0];
    CHECK(diffuse.mode == 1);
    CHECK_THAT(diffuse.tint.x, Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(diffuse.tint.w, Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    CHECK(diffuse.add == 0.0f);

    const auto& zero = s->layers[static_cast<u32>(wio::M3LayerSlot::Specular)];
    CHECK(zero.tint.x == 0.0f);
    CHECK(zero.add == 0.5f);
    CHECK(s->specularExponent == 0.0f);
    const auto& black = s->layers[static_cast<u32>(wio::M3LayerSlot::Emissive2)];
    CHECK(black.mode == 2);
    CHECK(black.color.x == 0.0f);
    CHECK(black.color.w == 0.0f);
}

TEST_CASE("m3_surface_table: a layer keeps its map alpha rest out of the tint") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.hdrEmissiveMultiplier = 1.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    mat.diffuseLayer = TexLayer("d.dds");
    // The fade carrier: its rest is the map alpha a frame with no sample
    // draws with, and it reaches the shader beside the tint, not inside it.
    m3::TextureLayer carrier;
    carrier.flags = m3::TextureLayerFlag::Color;
    carrier.color.initValue = {255, 255, 255, 255};
    carrier.rgbMultiply.initValue = 1.0f;
    carrier.mapAlpha.initValue = 0.25f;
    mat.alphaLayer1 = carrier;
    // A textured layer's is read as well, and no clamp holds it to one.
    mat.alphaLayer2 = TexLayer("mask.dds");
    mat.alphaLayer2->mapAlpha.initValue = 1.5f;
    // At its null it is not: the parameter's own one stands.
    mat.diffuseLayer->mapAlpha.initValue = mat.diffuseLayer->mapAlpha.nullValue = 0.0f;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    const auto& mask = s->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask)];
    CHECK(mask.mode == 2);
    CHECK_THAT(mask.tint.w, Catch::Matchers::WithinAbs(1.0f, 1e-6f));
    CHECK_THAT(mask.mapAlpha, Catch::Matchers::WithinAbs(0.25f, 1e-6f));
    const auto& textured = s->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask2)];
    CHECK(textured.mode == 1);
    CHECK(textured.mapAlpha == 1.5f);
    CHECK(s->layers[0].mapAlpha == 1.0f);
}

TEST_CASE("m3_surface_table: every composite section gets its own surface") {
    m3::Model model;
    m3::StandardMaterial glow;
    glow.diffuseLayer = TexLayer("glow.dds");
    m3::StandardMaterial skin;
    skin.diffuseLayer = TexLayer("skin.dds");
    model.standardMaterials = {glow, skin};

    m3::CompositeMaterial comp;
    m3::CompositeSection s0;
    s0.materialIndex = 0; // MATM index of `glow`
    m3::CompositeSection s1;
    s1.materialIndex = 1; // MATM index of `skin`
    comp.sections = {s0, s1};
    model.compositeMaterials = {comp};

    model.materialMaps = {Matm(m3::MaterialType::Standard, 0),
                          Matm(m3::MaterialType::Standard, 1),
                          Matm(m3::MaterialType::Composite, 0)};
    model.divisions = {Division(2)}; // the batch names the composite

    // What BuildEmittedRegions hands over for that batch: the one region twice,
    // once per section, in section order.
    constexpr std::size_t kRegions[] = {0, 0};
    constexpr u32 kMaterials[] = {0, 1};
    const auto table = BuildM3SurfaceTable(model, kRegions, kMaterials);
    REQUIRE(table->Count() == 2);
    REQUIRE(table->Surface(0) != nullptr);
    REQUIRE(table->Surface(1) != nullptr);
    CHECK(table->Surface(0)->valid);
    CHECK(table->Surface(1)->valid);
    // Canonical texture order is first-seen: glow.dds 0, skin.dds 1.
    CHECK(table->Surface(0)->layers[0].textureId == 0);
    CHECK(table->Surface(1)->layers[0].textureId == 1);
}

TEST_CASE("m3_surface_table: a composite stacks as the game enlists it") {
    // CCompositeMaterial's enlist (0x1028B5E30): every section at the
    // composite's priority, in order; behind an opaque first section the later
    // ones ride its opaque bucket until a CREP section hands them back theirs.
    m3::Model model;
    m3::StandardMaterial base;
    base.diffuseLayer = TexLayer("base.dds");
    base.priority = 5;
    m3::StandardMaterial glow;
    glow.diffuseLayer = TexLayer("glow.dds");
    glow.blendMode = m3::BlendMode::Add;
    m3::StandardMaterial after = glow;
    model.standardMaterials = {base, glow, after};
    model.displacementMaterials.resize(1);
    model.creepMaterials.resize(1);
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0),     Matm(m3::MaterialType::Standard, 1),
                          Matm(m3::MaterialType::Displacement, 0), Matm(m3::MaterialType::Creep, 0),
                          Matm(m3::MaterialType::Standard, 2),     Matm(m3::MaterialType::Composite, 0)};
    m3::CompositeMaterial comp;
    comp.priority = 3;
    for (u32 m : {0u, 1u, 2u, 3u, 4u}) {
        m3::CompositeSection s;
        s.materialIndex = m;
        comp.sections.push_back(s);
    }
    model.compositeMaterials = {comp};
    model.divisions = {Division(5)};

    CHECK(wio::M3MaterialDraws(model, 2));
    CHECK(wio::M3MaterialDraws(model, 3));
    constexpr std::size_t kRegions[] = {0, 0, 0, 0};
    constexpr u32 kMaterials[] = {0, 1, 2, 4};
    const auto table = BuildM3SurfaceTable(model, kRegions, kMaterials);
    REQUIRE(table->Count() == 4);
    for (u32 g = 0; g < 4; ++g)
        CHECK(table->Surface(g)->priority == 3);
    CHECK_FALSE(table->Surface(0)->opaqueBucket);
    CHECK(table->Surface(1)->opaqueBucket);
    CHECK(table->Surface(1)->compositeLead == 0);
    CHECK(table->Surface(2)->kind == M3SurfaceKind::Displacement);
    CHECK_FALSE(table->Surface(3)->opaqueBucket);
}

TEST_CASE("m3_surface_table: an emitter's composite rows carry their section's weight slot") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("spark.dds");
    mat.blendMode = m3::BlendMode::Add;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0), Matm(m3::MaterialType::Composite, 0),
                          Matm(m3::MaterialType::Composite, 1)};
    m3::CompositeSection s;
    s.materialIndex = 0;
    m3::CompositeMaterial unused;
    unused.sections = {s, s, s};
    m3::CompositeMaterial used;
    used.priority = 2;
    used.sections = {s, s};
    model.compositeMaterials = {unused, used};
    model.particleEmitters.resize(1);
    model.particleEmitters[0].materialIndex = 2;
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const auto range = table->ParticleSurfaces(0);
    REQUIRE(range.count == 2);
    // The first composite's three sections take slots 0-2.
    CHECK(wio::M3CompositeWeightBase(model, 1) == 3);
    CHECK(table->Surface(static_cast<u32>(range.first))->weightSlot == 3);
    CHECK(table->Surface(static_cast<u32>(range.first + 1))->weightSlot == 4);
    CHECK(table->Surface(static_cast<u32>(range.first))->priority == 2);
}

TEST_CASE("m3_surface_table: an AcceptSplatsOnly material draws nothing") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("ice.dds");
    mat.flags = mat.flags | m3::MaterialFlag::AcceptSplatsOnly;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    REQUIRE(table->Count() == 1);
    CHECK_FALSE(table->Surface(0)->valid);
}

TEST_CASE("m3_surface_table: a VOL_ resolves as fog with its colour layer") {
    const auto build = [](u32 blend) {
        m3::Model model;
        m3::VolumeMaterial vol;
        vol.blendMode = blend;
        vol.falloffType = m3::VolumeFalloffType::Exponential;
        vol.density.initValue = 0.5f;
        m3::TextureLayer color;
        color.flags = static_cast<m3::TextureLayerFlag>(0x440u);
        color.color.initValue = {0, 0, 255, 255}; // BGRA red
        color.rgbMultiply.initValue = 2.0f;
        vol.colorMap = color;
        model.volumeMaterials = {vol};
        model.materialMaps = {Matm(m3::MaterialType::Volume, 0)};
        model.divisions = {Division(0)};
        return model;
    };
    const auto table = BuildM3SurfaceTable(build(1), kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s->valid);
    CHECK(s->kind == M3SurfaceKind::Volume);
    CHECK(s->blendMode == m3::BlendMode::AlphaAdd);
    CHECK(s->volumeExponential);
    CHECK(s->volumeDensity == 0.5f);
    CHECK(s->layers[0].mode == 2);
    CHECK(s->layers[0].tint.y == 2.0f);
    CHECK(s->layers[0].color.x == 1.0f);
    CHECK(s->layers[0].color.y == 0.0f);
    CHECK(table->AnyVolume());
    // Blend 2 needs b_iVolumeMod, which nothing sets.
    CHECK_FALSE(BuildM3SurfaceTable(build(2), kOneRegion, kMatm0)->Surface(0)->valid);
}

TEST_CASE("sc2_lens_flare: sprites lie along the light's line and fade by its distance from the centre") {
    using namespace whiteout::flakes::renderer::sc2;
    Sc2LensFlareDesc desc;
    desc.columns = 2;
    desc.rows = 2;
    Sc2LensFlareSprite onLight;
    onLight.cell = 3;
    onLight.position = 1.0f;
    onLight.size = {1920.0f, 1920.0f};
    onLight.color = {1.0f, 0.5f, 1.0f, 1.0f};
    Sc2LensFlareSprite ghost = onLight;
    ghost.position = -1.0f;
    // Gone once the light is half way out.
    ghost.fadeOut = {0.25f, 4.0f};
    desc.sprites = {onLight, ghost};

    Sc2LensFlareFrame frame;
    frame.ndcX = 0.5f;
    frame.aspect = 2.0f;
    frame.intensity = 2.0f;
    frame.hdr = 1.5f;
    std::vector<Sc2FlareVertex> out;
    REQUIRE(BuildSc2LensFlare(desc, frame, out) == 6);
    // A 1920-unit sprite spans the viewport's half width each way; y is
    // stretched by the aspect so the sprite is square in pixels.
    CHECK_THAT(out[0].x, Catch::Matchers::WithinAbs(-0.5f, 1e-5f));
    CHECK_THAT(out[0].y, Catch::Matchers::WithinAbs(-2.0f, 1e-5f));
    CHECK_THAT(out[5].x, Catch::Matchers::WithinAbs(1.5f, 1e-5f));
    // Cell 3 of a 2x2 grid is the bottom-right quarter.
    CHECK(out[0].u == 0.5f);
    CHECK(out[0].v == 0.5f);
    CHECK(out[5].u == 1.0f);
    // Colour and alpha carry intensity x hdr.
    CHECK_THAT(out[0].g, Catch::Matchers::WithinAbs(1.5f, 1e-5f));
    CHECK_THAT(out[0].a, Catch::Matchers::WithinAbs(3.0f, 1e-5f));

    frame.ndcX = 0.25f;
    out.clear();
    CHECK(BuildSc2LensFlare(desc, frame, out) == 12);
    CHECK_THAT(out[6].x + out[11].x, Catch::Matchers::WithinAbs(-0.5f, 1e-5f));
}

TEST_CASE("m3_surface_table: a data-driven material is restored as a standard one") {
    m3::Model model;
    m3::DataDrivenMaterial madd;
    madd.materialName = "hero";
    madd.texturePaths = {"body_diff.dds", "reflect.dds"};
    madd.unknown124 = static_cast<u32>(m3::BlendMode::Opaque);
    madd.propertyBlob = MaddBlob({
        {kFragDiffuse, {{kPropTexDiffuse, MaddTex(0)}}},
        {kFragEnvio,
         {{kPropTexEnvironmentMap, MaddTex(1)},
          {kPropEnvioControl, MaddU32(static_cast<u32>(m3::LayerBlendOp::Add))}}},
        {kFragLightingDeferred, {}},
        {kFragFog, {}},
    });
    model.dataDrivenMaterials = {madd};
    model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0)};
    model.divisions = {Division(0)};

    const wio::M3DataDrivenResult report = wio::M3RestoreDataDrivenMaterials(model);
    CHECK(report.restored == 1);
    CHECK(report.approximated == 0);
    CHECK(report.refused == 0);

    // The map is repointed, so nothing downstream needs a MADD path.
    REQUIRE(model.standardMaterials.size() == 1);
    CHECK(model.materialMaps[0].materialType == m3::MaterialType::Standard);
    CHECK(model.materialMaps[0].materialIndex == 0);
    CHECK(model.standardMaterials[0].name == "hero");
    // Mod is the field's default, and the op the record names is what keeps an
    // unmasked reflection from multiplying the surface to black.
    CHECK(model.standardMaterials[0].layerBlendMode == m3::LayerBlendOp::Add);
    // The record names no address mode for either layer, and clamp is not what
    // that means: a clamped layer whose UVs leave [0,1] samples one edge column
    // for the whole surface.
    REQUIRE(model.standardMaterials[0].diffuseLayer.has_value());
    CHECK(hasFlag(model.standardMaterials[0].diffuseLayer->flags, m3::TextureLayerFlag::UVWrapX));
    CHECK(hasFlag(model.standardMaterials[0].diffuseLayer->flags, m3::TextureLayerFlag::UVWrapY));

    const auto refs = wio::CollectM3Textures(model);
    REQUIRE(refs.size() == 2);
    CHECK(refs[0].path == "body_diff.dds");
    CHECK(refs[0].wrapFlags == 0x3u);
    CHECK(refs[1].cube);

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->blendMode == m3::BlendMode::Opaque);
    CHECK(s->layers[0].textureId == 0);
    CHECK(s->layers[kM3LayerEnvironment].textureId == 1);
    CHECK(s->layers[kM3LayerEnvironment].blendOp == static_cast<u8>(m3::LayerBlendOp::Add));
}

TEST_CASE("m3_surface_table: a restored material keeps the record's blend mode") {
    // MAT_.blendMode survives the engine's forward conversion in the record
    // field WhiteoutLib still calls `unknown124`. 6 and 7 are rows of the
    // blend table; nothing ships past them, and such a value blends rather
    // than paint an FX quad opaque.
    const std::pair<u32, m3::BlendMode> cases[] = {
        {0, m3::BlendMode::Opaque},           {1, m3::BlendMode::AlphaBlend},
        {2, m3::BlendMode::Add},              {3, m3::BlendMode::AlphaAdd},
        {5, m3::BlendMode::Mod2x},            {6, static_cast<m3::BlendMode>(6)},
        {7, static_cast<m3::BlendMode>(7)},   {9, m3::BlendMode::AlphaBlend},
    };
    for (const auto& [stored, expected] : cases) {
        m3::Model model;
        m3::DataDrivenMaterial madd;
        madd.texturePaths = {"body_diff.dds"};
        madd.unknown124 = stored;
        madd.propertyBlob = MaddBlob({{kFragDiffuse, {{kPropTexDiffuse, MaddTex(0)}}}});
        model.dataDrivenMaterials = {madd};
        model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0)};

        CHECK(wio::M3RestoreDataDrivenMaterials(model).restored == 1);
        REQUIRE(model.standardMaterials.size() == 1);
        CHECK(model.standardMaterials[0].blendMode == expected);
    }
}

TEST_CASE("m3_surface_table: a shader-graph material is approximated, not refused") {
    m3::Model model;
    m3::DataDrivenMaterial madd;
    madd.materialName = "graph";
    madd.texturePaths = {"hero_diff.dds", "hero_spec.dds", "hero_reflection.dds", "hero_emis.dds"};
    // A Rail* node is the graph vocabulary, which never had a StandardMaterial
    // form; the blob stores the nodes but not the edges, so the filename is the
    // only signal left for what each texture is.
    madd.propertyBlob = MaddBlob({{kFragRailTex,
                                   {{kPropTex, MaddTex(0)},
                                    {kPropTex, MaddTex(1)},
                                    {kPropTex, MaddTex(2)},
                                    {kPropTex, MaddTex(3)}}}});
    model.dataDrivenMaterials = {madd};
    model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0)};
    model.divisions = {Division(0)};

    const wio::M3DataDrivenResult report = wio::M3RestoreDataDrivenMaterials(model);
    CHECK(report.restored == 0);
    CHECK(report.approximated == 1);
    REQUIRE(model.standardMaterials.size() == 1);
    CHECK(model.materialMaps[0].materialType == m3::MaterialType::Standard);

    // The ops a graph never names. Mod is the field default for both, and it is
    // the wrong one twice over: it darkens the emissive layer instead of
    // lighting with it, and washes the surface out with an unmasked cubemap.
    const m3::StandardMaterial& mat = model.standardMaterials[0];
    CHECK(mat.emissiveBlendMode1 == m3::LayerBlendOp::Add);
    REQUIRE(mat.environmentMaskLayer.has_value());
    CHECK(mat.environmentMaskLayer->texturePath == "hero_spec.dds");

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->layers[0].textureId == 0);
    // The mask reads the specular FILE, through its own linear view.
    const auto texs = wio::CollectM3Textures(model);
    const i32 mask = s->layers[kM3LayerEnvironment + 1].textureId;
    const i32 spec = s->layers[2].textureId;
    REQUIRE(mask >= 0);
    REQUIRE(spec >= 0);
    CHECK(texs[static_cast<usize>(mask)].path == texs[static_cast<usize>(spec)].path);
    CHECK(texs[static_cast<usize>(mask)].linear);
}

TEST_CASE("m3_surface_table: a record with no standard form keeps its data-driven map") {
    m3::Model model;
    m3::DataDrivenMaterial madd;
    madd.materialName = "graph";
    // A graph with nothing to sample: no role to infer, so there is no likeness
    // to build and inventing one would be worse than drawing nothing.
    madd.propertyBlob = MaddBlob({{kFragRailTex, {}}});
    model.dataDrivenMaterials = {madd};
    model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0)};
    model.divisions = {Division(0)};

    const wio::M3DataDrivenResult report = wio::M3RestoreDataDrivenMaterials(model);
    CHECK(report.refused == 1);
    CHECK(model.standardMaterials.empty());
    CHECK(model.materialMaps[0].materialType == m3::MaterialType::DataDriven);

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK_FALSE(s->valid);
}

TEST_CASE("m3_surface_table: two maps naming one record restore it once") {
    m3::Model model;
    m3::DataDrivenMaterial madd;
    madd.texturePaths = {"body_diff.dds"};
    madd.propertyBlob = MaddBlob({{kFragDiffuse, {{kPropTexDiffuse, MaddTex(0)}}}});
    model.dataDrivenMaterials = {madd};
    model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0),
                          Matm(m3::MaterialType::DataDriven, 0)};

    CHECK(wio::M3RestoreDataDrivenMaterials(model).restored == 1);
    CHECK(model.standardMaterials.size() == 1);
    CHECK(model.materialMaps[0].materialIndex == 0);
    CHECK(model.materialMaps[1].materialIndex == 0);
}

namespace {

/// Imperius' wing beam, as the record ships (storm_hero_imperius_base.m3): the
/// name keeps its NUL, +139 bit 2 asks for track binding, +137 for vertex
/// colour and alpha.
m3::Model ImperiusBeam() {
    m3::Model model;
    m3::DataDrivenMaterial madd;
    madd.materialName = std::string("Mat_Imperius_WingFX_Beam") + '\0';
    madd.texturePaths = {"wing.dds", "energy.dds"};
    madd.unknown124 = static_cast<u32>(m3::BlendMode::AlphaAdd);
    madd.unknown108 = 0.4f;
    madd.unknown136 = 0x04000300u;
    // Slot 1 holds the particle flipbook code, slot 2 its own explicit set.
    madd.unknown144 = 0x00000900u;
    madd.propertyBlob = MaddBlob({
        {Crc("Diffuse"),
         {{Crc("TexDiffuse"), MaddTex(0)},
          {Crc("DiffuseChannelSelection"), MaddChannel(3)},
          {Crc("DiffuseUVSelection"), MaddU32(1)}}},
        {Crc("AlphaMask"),
         {{Crc("TexAlpha"), MaddTex(1)},
          {Crc("AlphaChannelSelection"), MaddChannel(2, 0.5f)},
          {Crc("AlphaUVSelection"), MaddU32(2)}}},
        {Crc("AlphaMask2"), {{Crc("TexAlpha2"), MaddTex(1)}}},
        {Crc("Emissive"), {{Crc("TexEmissive"), MaddTex(1)}, {Crc("EmissiveChannelSelection"), MaddChannel(1)}}},
        {Crc("EnvioConstant"), {{Crc("EnvioConstant"), MaddU32(0xffffb636u)}}},
        {Crc("EnvioMask"), {{Crc("TexEnvioMask"), MaddTex(0)}}},
    });
    model.dataDrivenMaterials = {madd};
    model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0)};
    model.divisions = {Division(0)};
    return model;
}

} // namespace

TEST_CASE("m3_surface_table: a restored record reads its channels, UV slots and constants as Heroes does") {
    m3::Model model = ImperiusBeam();
    REQUIRE(wio::M3RestoreDataDrivenMaterials(model).restored == 1);
    const m3::StandardMaterial& mat = model.standardMaterials[0];
    REQUIRE(mat.diffuseLayer.has_value());
    REQUIRE(mat.alphaLayer1.has_value());
    REQUIRE(mat.emissiveLayer1.has_value());
    REQUIRE(mat.environmentLayer.has_value());

    // MADD numbers channels RGBA 0, RGB 1, R 2, G 3, B 4, A 5.
    CHECK(mat.diffuseLayer->colorType == m3::ColorChannelSelect::Green);
    CHECK(mat.alphaLayer1->colorType == m3::ColorChannelSelect::Red);
    CHECK(mat.emissiveLayer1->colorType == m3::ColorChannelSelect::RGB);
    CHECK(mat.alphaLayer1->mapAlpha.initValue == 0.5f);

    // UVSelection names a slot; +144 says what the slot holds.
    CHECK(mat.diffuseLayer->uvMapping == m3::UVMappingMode::ParticleFlipbook);
    CHECK(mat.alphaLayer1->uvMapping == m3::UVMappingMode::ExplicitUV2);

    // The env layer's constant is filed under its fragment's name.
    const auto c = mat.environmentLayer->color.initValue;
    CHECK((c.r == 0xff && c.g == 0xb6 && c.b == 0x36));

    // What the record keeps beside the blob.
    CHECK(mat.hdrEmissiveMultiplier == 0.4f);
    CHECK(mat.hdrSpecularMultiplier == 1.0f);
    CHECK(hasFlag(mat.additionalFlags, m3::MaterialAdditionalFlag::VertexColor));
    CHECK(hasFlag(mat.additionalFlags, m3::MaterialAdditionalFlag::VertexAlpha));
    CHECK(mat.blendMode == m3::BlendMode::AlphaAdd);
}

TEST_CASE("m3_surface_table: a restored record's tracks bind by the engine's names") {
    m3::Model model = ImperiusBeam();
    REQUIRE(wio::M3RestoreDataDrivenMaterials(model).restored == 1);
    const m3::StandardMaterial& mat = model.standardMaterials[0];
    // The ids the shipped model's GLstand tracks carry.
    CHECK(mat.diffuseLayer->uvOffset.animId == 0x510b54c8u);
    CHECK(mat.alphaLayer1->uvOffset.animId == 0x4e608c19u);
    CHECK(mat.alphaLayer2->uvOffset.animId == 0x7ef07641u);
    CHECK(mat.emissiveLayer1->uvOffset.animId == 0x4eb28dceu);
    CHECK(mat.environmentMaskLayer->uvOffset.animId == 0x46158296u);
    CHECK(mat.diffuseLayer->uvOffset.interpType == 1);

    // The same record drawn by a particle emitter is named after that kind.
    m3::Model particle = ImperiusBeam();
    particle.particleEmitters.resize(1);
    particle.particleEmitters[0].materialIndex = 0;
    REQUIRE(wio::M3RestoreDataDrivenMaterials(particle).restored == 1);
    CHECK(particle.standardMaterials[0].diffuseLayer->uvOffset.animId ==
          (Crc("SMaterialLayerData_Mat_Imperius_WingFX_Beam_656384_uvTransform.translationTrack_Diffuse") &
           0x7FFFFFFFu));

    // Without +139 bit 2 the record binds nothing.
    m3::Model unbound = ImperiusBeam();
    unbound.dataDrivenMaterials[0].unknown136 &= ~0x04000000u;
    REQUIRE(wio::M3RestoreDataDrivenMaterials(unbound).restored == 1);
    CHECK(unbound.standardMaterials[0].diffuseLayer->uvOffset.animId == 0u);
}

TEST_CASE("m3_surface_table: a restored env layer projects as its fragment says") {
    m3::Model model;
    m3::DataDrivenMaterial madd;
    madd.texturePaths = {"body.dds", "reflect.dds"};
    madd.propertyBlob = MaddBlob({
        {kFragDiffuse, {{kPropTexDiffuse, MaddTex(0)}}},
        {Crc("SphereEnvioBlurred"), {{kPropTexEnvironmentMap, MaddTex(1)}}},
    });
    model.dataDrivenMaterials = {madd};
    model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0)};
    REQUIRE(wio::M3RestoreDataDrivenMaterials(model).restored == 1);
    const m3::StandardMaterial& mat = model.standardMaterials[0];
    REQUIRE(mat.environmentLayer.has_value());
    CHECK(mat.environmentLayer->uvMapping == m3::UVMappingMode::ReflectSphericalEnvio);
    // Blurred is the converter's word for SimulateRoughness.
    CHECK(hasFlag(mat.flags, m3::MaterialFlag::SimulateRoughness));
}

TEST_CASE("m3_surface_table: SimulateRoughness dims the specular by its exponent") {
    // Retail's FakeEnergyConservingSpec at p = 64:
    // -4.444e-6 p^2 + 4.333e-3 p + 2.0834e-3.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.flags = m3::MaterialFlag::SimulateRoughness;
    mat.specularExponent = 64.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    mat.diffuseLayer = TexLayer("d.dds");
    mat.specularLayer = TexLayer("s.dds");
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    const auto specular = [&]() {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        REQUIRE(table->Count() == 1);
        return *table->Surface(0);
    };
    const M3Surface plain = specular();
    CHECK_THAT(plain.layers[2].postScale, Catch::Matchers::WithinAbs(0.26120f, 1e-4f));
    CHECK_FALSE(plain.dimPerPixel);
    CHECK_FALSE(plain.envBlur);
    // A gloss layer varies the exponent, so the shader dims, and blurs the
    // reflection by it.
    model.standardMaterials[0].glossLayer = TexLayer("g.dds");
    const M3Surface glossy = specular();
    CHECK_THAT(glossy.layers[2].postScale, Catch::Matchers::WithinAbs(1.0f, 1e-6f));
    CHECK(glossy.dimPerPixel);
    CHECK(glossy.envBlur);
    model.standardMaterials[0].flags = {};
    const M3Surface without = specular();
    CHECK_FALSE(without.dimPerPixel);
    CHECK_FALSE(without.envBlur);
}

TEST_CASE("m3_surface_table: a converted DIS_ comes back as a displacement") {
    m3::Model model;
    m3::DataDrivenMaterial madd;
    madd.materialName = "haze";
    madd.texturePaths = {"haze_n.dds", "haze_s.dds"};
    madd.unknown132 = 2;
    madd.unknown136 = 0x8500402Cu; // what sub_10279D220 starts every record with
    madd.propertyBlob = MaddBlob({
        {Crc("Normal"), {{Crc("TexNormal"), MaddTex(0)}}},
        {Crc("DisplacementStrength"),
         {{Crc("TexStrength"), MaddTex(1)}, {Crc("StrengthChannelSelection"), MaddChannel(5)}}},
        {Crc("Displacement"), {{Crc("DisplacementStrengthMultiplier"), MaddF32(0.25f)}}},
    });
    model.dataDrivenMaterials = {madd};
    model.materialMaps = {Matm(m3::MaterialType::DataDriven, 0)};
    model.divisions = {Division(0)};

    const wio::M3DataDrivenResult report = wio::M3RestoreDataDrivenMaterials(model);
    CHECK(report.displacements == 1);
    CHECK(report.refused == 0);
    REQUIRE(model.displacementMaterials.size() == 1);
    CHECK(model.materialMaps[0].materialType == m3::MaterialType::Displacement);
    const m3::DisplacementMaterial& dis = model.displacementMaterials[0];
    CHECK(dis.strength.initValue == 0.25f);
    CHECK(dis.priority == 2u);
    REQUIRE(dis.normalMap.has_value());
    REQUIRE(dis.strengthMap.has_value());
    CHECK(dis.strengthMap->colorType == m3::ColorChannelSelect::Alpha);
    CHECK(dis.strength.animId ==
          (Crc("SDisplacementMaterialData_haze_386_strength") & 0x7FFFFFFFu));

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->kind == M3SurfaceKind::Displacement);
    CHECK(s->displaceStrength == 0.25f);
}

TEST_CASE("m3_surface_table: a DIS_ draws only into the distortion buffer") {
    // U4: heat haze is drawn, through D3's distortion buffer; never the scene.
    m3::Model model;
    m3::DisplacementMaterial dis;
    dis.strength.initValue = 0.25f;
    dis.normalMap = TexLayer("haze_n.dds");
    dis.strengthMap = TexLayer("haze_s.dds");
    dis.priority = 3;
    model.displacementMaterials.push_back(dis);
    model.materialMaps = {Matm(m3::MaterialType::Displacement, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->kind == M3SurfaceKind::Displacement);
    CHECK(s->displaceStrength == 0.25f);
    CHECK(s->displaceIndex == 0);
    CHECK(s->priority == 3);
    const auto& n = s->layers[kM3LayerNormal];
    const auto& mask = s->layers[static_cast<u32>(io::M3LayerSlot::AlphaMask)];
    CHECK(n.mode == 1);
    CHECK(n.textureId >= 0);
    CHECK(mask.channels == static_cast<u8>(m3::ColorChannelSelect::Alpha));
    const auto c = M3ClassifySurface(*s);
    CHECK_FALSE(c.visible);
    CHECK(c.needsDistortion);
    // It asks the frame for the depth copy its depth fix reads.
    CHECK(table->AnySoft());
}

TEST_CASE("m3_surface_table: classification") {
    M3Surface s;
    s.valid = true;

    s.blendMode = m3::BlendMode::Opaque;
    CHECK(M3ClassifySurface(s).blend == renderer::core::BlendClass::Opaque);
    CHECK(M3ClassifySurface(s).visible);

    s.alphaTestThreshold = 0.25f;
    CHECK(M3ClassifySurface(s).blend == renderer::core::BlendClass::AlphaKey);

    s.alphaTestThreshold = 0.0f;
    s.blendMode = m3::BlendMode::AlphaBlend;
    CHECK(M3ClassifySurface(s).blend == renderer::core::BlendClass::Transparent);
    s.blendMode = m3::BlendMode::Add;
    CHECK(M3ClassifySurface(s).blend == renderer::core::BlendClass::Transparent);
    s.blendMode = m3::BlendMode::Mod;
    CHECK(M3ClassifySurface(s).blend == renderer::core::BlendClass::Transparent);
    // 6 and 7, past the enum's end, are blends too: they used to draw opaque.
    s.blendMode = static_cast<m3::BlendMode>(6);
    CHECK(M3ClassifySurface(s).blend == renderer::core::BlendClass::Transparent);
    s.blendMode = static_cast<m3::BlendMode>(7);
    CHECK(M3ClassifySurface(s).blend == renderer::core::BlendClass::Transparent);
}

TEST_CASE("m3_surface_table: each textured 2D layer takes a pool register, in slot order") {
    // D2: t0-t11 and t14. The environment cube keeps t13; a solid-colour layer
    // samples nothing.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.hdrEmissiveMultiplier = 1.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    mat.diffuseLayer = TexLayer("d.dds");
    m3::TextureLayer solid;
    solid.flags = m3::TextureLayerFlag::Color;
    solid.color.initValue = {255, 255, 255, 255};
    mat.specularLayer = solid;
    mat.normalLayer = TexLayer("n.dds");
    mat.environmentLayer = TexLayer("env.dds", m3::UVMappingMode::ReflectCubicEnvio);
    mat.environmentMaskLayer = TexLayer("em.dds");
    mat.ambientOcclusionLayer = TexLayer("ao.dds");
    mat.lightMapLayer = TexLayer("lm.dds");
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    const auto slot = [](io::M3LayerSlot x) { return static_cast<u32>(x); };
    CHECK(s->layers[slot(io::M3LayerSlot::Diffuse)].reg == 0);
    CHECK(s->layers[slot(io::M3LayerSlot::Specular)].reg == kM3NoRegister);
    CHECK(s->layers[slot(io::M3LayerSlot::Normal)].reg == 1);
    CHECK(s->layers[slot(io::M3LayerSlot::Environment)].reg == kM3NoRegister);
    CHECK(s->layers[slot(io::M3LayerSlot::EnvironmentMask)].reg == 2);
    CHECK(s->layers[slot(io::M3LayerSlot::AmbientOcclusion)].reg == 3);
    CHECK(s->layers[slot(io::M3LayerSlot::Lightmap)].reg == 4);
    // An AO layer on RGB darkens nothing in the game: the select makes its
    // alpha 1. It reads a linear view; the lightmap is a colour.
    CHECK(s->layers[slot(io::M3LayerSlot::AmbientOcclusion)].channels ==
          static_cast<u8>(m3::ColorChannelSelect::RGB));
    CHECK(io::M3SlotIsLinear(io::M3LayerSlot::AmbientOcclusion));
    CHECK_FALSE(io::M3SlotIsLinear(io::M3LayerSlot::Lightmap));
    CHECK(io::M3SlotIsLinear(io::M3LayerSlot::NormalBlendNormal2));
}

TEST_CASE("m3_surface_table: a layer past the register pool is off") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.hdrEmissiveMultiplier = 1.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    for (auto* l : {&mat.diffuseLayer, &mat.decalLayer, &mat.specularLayer, &mat.emissiveLayer1,
                    &mat.emissiveLayer2, &mat.normalLayer, &mat.alphaLayer1, &mat.glossLayer,
                    &mat.alphaLayer2, &mat.environmentMaskLayer, &mat.ambientOcclusionLayer,
                    &mat.lightMapLayer, &mat.normalBlend1MaskLayer, &mat.normalBlend2MaskLayer})
        *l = TexLayer("t.dds");
    // The normal-blend masks read only under their flags.
    mat.setVersion(20);
    mat.flags = static_cast<m3::MaterialFlag>(static_cast<u32>(m3::MaterialFlag::NormalBlend) |
                                              static_cast<u32>(m3::MaterialFlag::NormalBlend2));
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    const auto& last = s->layers[static_cast<u32>(io::M3LayerSlot::NormalBlendMask2)];
    CHECK(last.mode == 0);
    CHECK(s->layers[static_cast<u32>(io::M3LayerSlot::NormalBlendMask)].reg == 12);
}

TEST_CASE("m3_surface_table: the normal-blend factors are read from MAT_ v19") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.hdrEmissiveMultiplier = 1.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    mat.diffuseLayer = TexLayer("d.dds");
    for (int i = 0; i < 8; ++i) {
        m3::AnimRef<f32> f;
        f.initValue = 0.125f * static_cast<f32>(i + 1);
        mat.normalBlendFactors.push_back(f);
    }
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        CHECK(table->Surface(0)->normalBlendFactors[1].w == 0.0f);
    }
    model.standardMaterials[0].setVersion(19);
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    CHECK(s->normalBlendFactors[0].x == 0.125f);
    CHECK(s->normalBlendFactors[1].w == 1.0f);
}

TEST_CASE("m3_surface_table: the soft rule is the binary's") {
    // b_useDepthBlend (0x102B362F0): additionalFlags & 3 == 1, not DisableSoft
    // (0x40000), not Opaque; a falloff of 0 is off.
    const auto softOf = [](u32 additional, u32 flags, m3::BlendMode blend, f32 falloff) {
        m3::Model model;
        m3::StandardMaterial mat;
        mat.hdrEmissiveMultiplier = 1.0f;
        mat.hdrSpecularMultiplier = 1.0f;
        mat.diffuseLayer = TexLayer("d.dds");
        mat.additionalFlags = static_cast<decltype(mat.additionalFlags)>(additional);
        mat.flags = static_cast<m3::MaterialFlag>(flags);
        mat.blendMode = blend;
        mat.depthBlendFalloff = falloff;
        model.standardMaterials = {mat};
        model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
        model.divisions = {Division(0)};
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        return std::pair{table->Surface(0)->depthBlend, table->Surface(0)->depthBlendFalloff};
    };
    CHECK(softOf(1, 0, m3::BlendMode::AlphaBlend, 0.3f) == std::pair{true, 0.3f});
    CHECK(softOf(1 | 0x8, 0, m3::BlendMode::Add, 0.3f).first);
    CHECK_FALSE(softOf(0, 0, m3::BlendMode::AlphaBlend, 0.3f).first);
    CHECK_FALSE(softOf(2, 0, m3::BlendMode::AlphaBlend, 0.3f).first);
    CHECK_FALSE(softOf(3, 0, m3::BlendMode::AlphaBlend, 0.3f).first);
    CHECK_FALSE(softOf(1, 0x40000, m3::BlendMode::AlphaBlend, 0.3f).first);
    CHECK_FALSE(softOf(1, 0, m3::BlendMode::Opaque, 0.3f).first);
    CHECK(softOf(1, 0, m3::BlendMode::AlphaBlend, 0.0f) == std::pair{false, 0.0f});
}

TEST_CASE("m3_surface_table: a geoset's textured height layer marches by parallaxHeight") {
    // psparallax.fx ApplyParallax: off at a zero scale (:91), and off on a
    // particle, whose VS emits no parallax vector (particle.fx:618).
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("rock.dds");
    mat.heightLayer = TexLayer("rock.dds");
    mat.parallaxHeight.initValue = 0.055f;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    model.particleEmitters = {m3::ParticleEmitter{}};
    {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        CHECK(table->Surface(0)->parallaxHeight == 0.055f);
        CHECK(table->Surface(static_cast<u32>(table->ParticleSurfaces(0).first))->parallaxHeight == 0.0f);
    }
    model.standardMaterials[0].parallaxHeight.initValue = 0.0f;
    CHECK(BuildM3SurfaceTable(model, kOneRegion, kMatm0)->Surface(0)->parallaxHeight == 0.0f);
    model.standardMaterials[0].parallaxHeight.initValue = 0.1f;
    model.standardMaterials[0].heightLayer.reset();
    CHECK(BuildM3SurfaceTable(model, kOneRegion, kMatm0)->Surface(0)->parallaxHeight == 0.0f);
}

TEST_CASE("m3_surface_table: a transparent DepthPrepass surface asks for a depth twin") {
    M3Surface s;
    s.valid = true;
    s.materialFlags = static_cast<u32>(m3::MaterialFlag::DepthPrepass);
    s.blendMode = m3::BlendMode::AlphaBlend;
    CHECK(M3ClassifySurface(s).needsDepthTwin);
    // An opaque one lays its depth anyway.
    s.blendMode = m3::BlendMode::Opaque;
    CHECK_FALSE(M3ClassifySurface(s).needsDepthTwin);
    // A fade promotes it, and then it needs one.
    CHECK(M3ClassifySurface(s, 0.5f).needsDepthTwin);
    s.blendMode = m3::BlendMode::AlphaBlend;
    s.materialFlags = 0;
    CHECK_FALSE(M3ClassifySurface(s).needsDepthTwin);
}

TEST_CASE("m3_surface_table: hair, decal lighting and depth effects place a transparent") {
    const auto of = [](m3::MaterialFlag flags, m3::BlendMode blend) {
        M3Surface s;
        s.valid = true;
        s.materialFlags = static_cast<u32>(flags);
        s.blendMode = blend;
        return M3ClassifySurface(s);
    };
    using F = m3::MaterialFlag;
    const auto hair = of(F::HairLayerSorting | F::DepthPrepass, m3::BlendMode::AlphaBlend);
    CHECK(hair.hairLayers);
    CHECK(hair.laysLateDepth);
    CHECK_FALSE(hair.needsDepthTwin); // its core is what lays depth
    CHECK_FALSE(of(F::HairLayerSorting, m3::BlendMode::Opaque).hairLayers);
    const auto decal = of(F::DecalLighting, m3::BlendMode::Mod);
    CHECK(decal.drawsFirst);
    CHECK_FALSE(decal.laysLateDepth);
    CHECK_FALSE(of(F::DecalLighting, m3::BlendMode::Opaque).drawsFirst);
    CHECK(of(F::TransparentDepthEffects, m3::BlendMode::AlphaBlend).laysLateDepth);
}

TEST_CASE("sc2 transparents: the game's lists, then model, priority, element, kind and file order") {
    using namespace renderer::render_detail;
    using K = Sc2SortKey;
    struct E {
        K key;
        i32 priority;
    };
    const auto key = [](K::Stage stage, f32 modelDepth, u32 model, f32 elementDepth, K::Kind kind, u32 index) {
        K k;
        k.stage = stage;
        k.modelDepth = modelDepth;
        k.model = model;
        k.elementDepth = elementDepth;
        k.kind = kind;
        k.index = index;
        return k;
    };
    // In the order the game draws them.
    std::vector<E> want = {
        {key(K::HairCore, 1.0f, 9, 1.0f, K::Geoset, 0), 50},
        {key(K::DepthLay, 1.0f, 9, 1.0f, K::Geoset, 1), 50},
        {key(K::DecalLit, 1.0f, 9, 9.0f, K::Geoset, 2), -1}, // by priority, whatever its depth
        {key(K::DecalLit, 99.0f, 1, 99.0f, K::Geoset, 0), 3},
        {key(K::Sorted, 3.0e38f, 5, 3.0e38f, K::Effect, 0), 100}, // laid on the ground
        {key(K::Sorted, 20.0f, 3, 1.0f, K::Geoset, 7), 100},      // the farther model whole, first
        {key(K::Sorted, 10.0f, 2, 5.0f, K::Geoset, 4), 0},
        {key(K::Sorted, 10.0f, 2, 8.0f, K::Geoset, 1), 1}, // its priority ahead of its depth
        {key(K::Sorted, 10.0f, 2, 6.0f, K::Geoset, 9), 1},
        {key(K::Sorted, 10.0f, 2, 6.0f, K::Effect, 0), 1}, // a mesh ahead of an effect
        {key(K::Sorted, 10.0f, 2, 6.0f, K::Effect, 3), 1},
        {key(K::Sorted, 10.0f, 4, 9.0f, K::Geoset, 0), 0},
    };
    for (std::size_t i = 0; i < want.size(); ++i)
        for (std::size_t j = 0; j < want.size(); ++j) {
            INFO(i << " before " << j);
            CHECK(Sc2Before(want[i].key, want[i].priority, want[j].key, want[j].priority) == (i < j));
        }
    K back = key(K::Sorted, 1.0f, 1, 1.0f, K::Geoset, 0), front = back;
    front.part = 1;
    CHECK(Sc2Before(back, 0, front, 0));
    CHECK_FALSE(Sc2Before(front, 0, back, 0));
}

TEST_CASE("m3_surface_table: the LAYR colour reaches only a solid layer, as its sample") {
    // 0x1028AD120: the colour is ConstantColor, which psmateriallayercolor.fx
    // returns as the layer's sample; the tint is the multiply on all four
    // channels, solid or textured.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.hdrEmissiveMultiplier = 1.0f;
    mat.hdrSpecularMultiplier = 1.0f;
    mat.diffuseLayer = TexLayer("d.dds");
    mat.diffuseLayer->color.initValue = {0, 0, 255, 255}; // BGRA red
    mat.diffuseLayer->rgbMultiply.initValue = 0.75f;
    mat.diffuseLayer->flags = static_cast<m3::TextureLayerFlag>(0x40u);
    m3::TextureLayer solid;
    solid.flags = static_cast<m3::TextureLayerFlag>(0x440u);
    solid.color.initValue = {0, 128, 255, 204}; // BGRA: r 1, g 0.5, b 0, a 0.8
    solid.rgbMultiply.initValue = 2.0f;
    mat.emissiveLayer1 = solid;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const auto& diffuse = table->Surface(0)->layers[0];
    CHECK(diffuse.tint.x == 0.75f);
    CHECK(diffuse.tint.y == 0.75f);
    CHECK(diffuse.tint.z == 0.75f);
    CHECK(diffuse.tint.w == 0.75f);
    const auto& emissive = table->Surface(0)->layers[3];
    CHECK(emissive.mode == 2);
    CHECK(emissive.tint.x == 2.0f);
    CHECK(emissive.tint.w == 2.0f);
    CHECK(emissive.color.x == 1.0f);
    CHECK_THAT(emissive.color.y, Catch::Matchers::WithinAbs(128.0f / 255.0f, 1e-6f));
    CHECK(emissive.color.z == 0.0f);
    CHECK_THAT(emissive.color.w, Catch::Matchers::WithinAbs(0.8f, 1e-6f));
}

TEST_CASE("m3_surface_table: a video layer is off") {
    // The path names a movie the game decodes into a dynamic texture; there is
    // no image to load.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("Assets/Textures/screen.ogv");
    mat.diffuseLayer->flags = m3::TextureLayerFlag::Video;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    CHECK(table->Surface(0)->layers[0].mode == 0);
    CHECK(wio::CollectM3Textures(model).empty());
}

TEST_CASE("m3_surface_table: normal blending follows the material flags") {
    // b_iNormalBlending = MAT_ 0x4 from v19, its second mask 0x08000000.
    const auto build = [](u32 flags, u32 version) {
        m3::Model model;
        m3::StandardMaterial mat;
        mat.setVersion(version);
        mat.flags = static_cast<m3::MaterialFlag>(flags);
        mat.normalBlend1MaskLayer = TexLayer("m1.dds");
        mat.normalBlend2MaskLayer = TexLayer("m2.dds");
        mat.normalBlend1Layer = TexLayer("n1.dds");
        mat.normalBlend2Layer = TexLayer("n2.dds");
        model.standardMaterials = {mat};
        model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
        model.divisions = {Division(0)};
        return BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    };
    const auto mode = [](const auto& table, wio::M3LayerSlot slot) {
        return table->Surface(0)->layers[static_cast<u32>(slot)].mode;
    };
    using Slot = wio::M3LayerSlot;
    const auto off = build(0, 20);
    CHECK(mode(off, Slot::NormalBlendMask) == 0);
    CHECK(mode(off, Slot::NormalBlendNormal2) == 0);
    const auto one = build(0x4, 20);
    CHECK(mode(one, Slot::NormalBlendMask) == 1);
    CHECK(mode(one, Slot::NormalBlendMask2) == 0);
    CHECK(mode(one, Slot::NormalBlendNormal) == 1);
    CHECK(mode(one, Slot::NormalBlendNormal2) == 1);
    const auto two = build(0x4 | 0x08000000, 20);
    CHECK(mode(two, Slot::NormalBlendMask2) == 1);
    // Below v19 the bit meant something else.
    CHECK(mode(build(0x4, 18), Slot::NormalBlendMask) == 0);
}

TEST_CASE("m3_surface_table: a fading or vertex-alpha surface promotes its blend") {
    // 0x1028BB670: Opaque -> AlphaBlend and Add -> AlphaAdd when the model
    // alpha is below one or the material takes vertex alpha (0x8); every other
    // mode keeps its own.
    M3Surface s;
    s.valid = true;
    const auto eff = [&](m3::BlendMode b, f32 alpha, bool vertexAlpha) {
        s.blendMode = b;
        s.vertexAlpha = vertexAlpha;
        return M3EffectiveBlend(s, alpha);
    };
    using B = m3::BlendMode;
    CHECK(eff(B::Opaque, 1.0f, false) == static_cast<u8>(B::Opaque));
    CHECK(eff(B::Opaque, 0.5f, false) == static_cast<u8>(B::AlphaBlend));
    CHECK(eff(B::Opaque, 1.0f, true) == static_cast<u8>(B::AlphaBlend));
    CHECK(eff(B::Add, 1.0f, false) == static_cast<u8>(B::Add));
    CHECK(eff(B::Add, 0.25f, false) == static_cast<u8>(B::AlphaAdd));
    CHECK(eff(B::Add, 1.0f, true) == static_cast<u8>(B::AlphaAdd));
    CHECK(eff(B::AlphaBlend, 0.5f, true) == static_cast<u8>(B::AlphaBlend));
    CHECK(eff(B::Mod, 0.5f, true) == static_cast<u8>(B::Mod));
    CHECK(eff(static_cast<B>(7), 0.5f, true) == 7);

    // A fading opaque surface sorts with the transparents it now draws as.
    s.blendMode = B::Opaque;
    s.vertexAlpha = false;
    CHECK(M3ClassifySurface(s, 0.5f).blend == renderer::core::BlendClass::Transparent);
    CHECK(M3ClassifySurface(s, 1.0f).blend == renderer::core::BlendClass::Opaque);
}

TEST_CASE("m3_surface_table: the alpha test reference scales with the fade") {
    // max(threshold x fade, 1) / 255, and no test without a threshold.
    M3Surface s;
    s.valid = true;
    CHECK(M3AlphaRef(s, 0.5f) == 0.0f);
    s.alphaTestThreshold = 128.0f / 255.0f;
    CHECK_THAT(M3AlphaRef(s, 1.0f), Catch::Matchers::WithinAbs(128.0f / 255.0f, 1e-6f));
    CHECK_THAT(M3AlphaRef(s, 0.5f), Catch::Matchers::WithinAbs(64.0f / 255.0f, 1e-6f));
    CHECK_THAT(M3AlphaRef(s, 0.0f), Catch::Matchers::WithinAbs(1.0f / 255.0f, 1e-6f));
}

TEST_CASE("m3_surface_table: vertex colour and alpha come from additionalFlags") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("d.dds");
    mat.additionalFlags = static_cast<m3::MaterialAdditionalFlag>(0x4u);
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        CHECK(table->Surface(0)->vertexColor);
        CHECK_FALSE(table->Surface(0)->vertexAlpha);
    }
    model.standardMaterials[0].additionalFlags = static_cast<m3::MaterialAdditionalFlag>(0x8u);
    {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        CHECK_FALSE(table->Surface(0)->vertexColor);
        CHECK(table->Surface(0)->vertexAlpha);
    }
}

TEST_CASE("m3_surface_table: REGN v5 carries the UV transform, older implies 1/2048") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("d.dds");
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};

    m3::MeshDivision div = Division(0);
    // The stored v5 scale is SNORM-space: retail regions carry 16.0, which is
    // the same 1/2048-per-raw-unit older regions imply. The table converts.
    div.regions[0].uvScale = 16.0f;
    div.regions[0].uvOffset = 0.5f;
    // Version unset (-1): the parser never read uvScale, so the defaults win.
    model.divisions = {div};
    {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        const M3Surface* s = table->Surface(0);
        REQUIRE(s != nullptr);
        CHECK_THAT(s->uvMultiply, Catch::Matchers::WithinAbs(1.0f / 2048.0f, 1e-9f));
        CHECK(s->uvOffset == 0.0f);
    }
    model.divisions[0].regions[0].setVersion(5);
    {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        const M3Surface* s = table->Surface(0);
        REQUIRE(s != nullptr);
        CHECK_THAT(s->uvMultiply, Catch::Matchers::WithinAbs(16.0f / 32767.0f, 1e-9f));
        CHECK_THAT(s->uvOffset, Catch::Matchers::WithinAbs(0.5f, 1e-9f));
    }
    // A DIS_ keeps it too, though its resolver starts the surface afresh
    // (Alarak's DestructionWaveBlue packs its haze plane at 0.49 / 0.50).
    m3::DisplacementMaterial dis;
    dis.normalMap = TexLayer("haze_n.dds");
    model.displacementMaterials = {dis};
    model.materialMaps = {Matm(m3::MaterialType::Displacement, 0)};
    {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        const M3Surface* s = table->Surface(0);
        REQUIRE(s != nullptr);
        CHECK(s->kind == M3SurfaceKind::Displacement);
        CHECK_THAT(s->uvMultiply, Catch::Matchers::WithinAbs(16.0f / 32767.0f, 1e-9f));
        CHECK_THAT(s->uvOffset, Catch::Matchers::WithinAbs(0.5f, 1e-9f));
    }
}

TEST_CASE("m3_surface_table: the environment layer and its mask are separate slots") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("d.dds");
    mat.environmentLayer = TexLayer("reflect.dds", m3::UVMappingMode::ReflectCubicEnvio);
    mat.environmentMaskLayer = TexLayer("mask.dds");
    // ApplyEnv reads the material's layer blend, the same field the decal does.
    mat.layerBlendMode = m3::LayerBlendOp::Add;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);

    const M3Layer& env = s->layers[static_cast<u32>(wio::M3LayerSlot::Environment)];
    const M3Layer& envMask = s->layers[static_cast<u32>(wio::M3LayerSlot::EnvironmentMask)];
    CHECK(env.mode == 1);
    CHECK(envMask.mode == 1);
    // Distinct textures: retail multiplies the mask into the env layer's own
    // alpha rather than choosing between them, so one slot cannot serve both.
    CHECK(env.textureId != envMask.textureId);
    CHECK(env.blendOp == static_cast<u8>(m3::LayerBlendOp::Add));
    CHECK(s->envReflect);

    // The cube goes to the renderer marked as one — a cube view cannot answer
    // a 2D binding, so the request has to travel with the reference.
    const auto texs = wio::CollectM3Textures(model);
    bool sawCube = false, sawFlat = false;
    for (const auto& t : texs) {
        if (t.path == "reflect.dds") { sawCube = t.cube; }
        if (t.path == "mask.dds") { sawFlat = !t.cube; }
    }
    CHECK(sawCube);
    CHECK(sawFlat);
}

TEST_CASE("m3_surface_table: only the Reflect envio mappings reflect") {
    // psuvmapping.fx GenCubicEnvio takes a `reflect` flag: the plain
    // Cubic/Spherical mappings look the cube up along the normal instead. 34
    // of the 744 shipped env layers do that.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.environmentLayer = TexLayer("reflect.dds", m3::UVMappingMode::CubicEnvio);
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    CHECK_FALSE(BuildM3SurfaceTable(model, kOneRegion, kMatm0)->Surface(0)->envReflect);

    model.standardMaterials[0].environmentLayer->uvMapping =
        m3::UVMappingMode::ReflectSphericalEnvio;
    CHECK(BuildM3SurfaceTable(model, kOneRegion, kMatm0)->Surface(0)->envReflect);
}

TEST_CASE("m3_surface_table: the environment multipliers count only beside a lit part") {
    // b_iEnvioMultipliers (0x102B36F9C): without a diffuse or specular
    // multiplier above zero the reflection is added as it is, and the constant,
    // whatever it says, is not read. With one, all three count, a zero too.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.environmentLayer = TexLayer("reflect.dds", m3::UVMappingMode::ReflectCubicEnvio);
    mat.hdrEnvironmentConstant = 0.0f;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto multipliers = [&] {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        CHECK(table->Surface(0)->layers[static_cast<u32>(wio::M3LayerSlot::Environment)].postScale == 1.0f);
        return table->Surface(0)->envMultipliers;
    };
    CHECK(multipliers().w == 0.0f);
    model.standardMaterials[0].setVersion(20);
    model.standardMaterials[0].hdrEnvironmentConstant = 2.0f;
    CHECK(multipliers().w == 0.0f);
    model.standardMaterials[0].hdrEnvironmentConstant = 0.0f;
    model.standardMaterials[0].hdrEnvironmentDiffuse = 3.0f;
    const Vector4f lit = multipliers();
    CHECK(lit.x == 0.0f);
    CHECK(lit.y == 3.0f);
    CHECK(lit.z == 0.0f);
    CHECK(lit.w == 1.0f);
}

TEST_CASE("m3_surface_table: a reflection layer on plain UVs is a flat picture") {
    // Only an Envio mapping surrounds the model. Any other reads the picture
    // through the layer's own UV, so it takes a 2D view and a pool register.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("diff.dds");
    mat.environmentLayer = TexLayer("sheen.dds", m3::UVMappingMode::ExplicitUV1);
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    for (const wio::M3TextureRef& t : wio::CollectM3Textures(model))
        CHECK_FALSE(t.cube);
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Layer& env = table->Surface(0)->layers[static_cast<u32>(wio::M3LayerSlot::Environment)];
    CHECK_FALSE(env.cube);
    CHECK(env.mode == 1);
    CHECK(env.textureId >= 0);
    CHECK(env.reg == 1);
}

TEST_CASE("m3_surface_table: a mesh the game shows nobody is marked, from v17 on") {
    // 0x1028B91C0 and 0x102A4A6F0.
    m3::Model model;
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    const auto hidden = [&](i32 version, m3::MaterialFlag flags) {
        // A record's version is set once.
        m3::StandardMaterial mat;
        REQUIRE(mat.setVersion(version));
        mat.diffuseLayer = TexLayer("diff.dds");
        mat.flags = flags;
        model.standardMaterials = {mat};
        const M3Surface& s = *BuildM3SurfaceTable(model, kOneRegion, kMatm0)->Surface(0);
        CHECK(s.valid);
        return s.hidden;
    };
    CHECK(hidden(20, m3::MaterialFlag::TwoSided));
    CHECK_FALSE(hidden(16, m3::MaterialFlag::TwoSided));
    CHECK_FALSE(hidden(20, m3::MaterialFlag::GeometryVisible));
}

TEST_CASE("m3_surface_table: the loader's fix-ups") {
    // 0x102A6C1C0: what the game rewrites in every model it reads.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("sheet.dds");
    mat.diffuseLayer->flags = static_cast<m3::TextureLayerFlag>(0x100u);
    mat.emissiveLayer1 = TexLayer("glow.dds", m3::UVMappingMode::ExplicitUV1);
    mat.emissiveLayer1->uvSourceRelated = 0; // the diffuse
    mat.alphaLayer1 = TexLayer("mask.dds", m3::UVMappingMode::ExplicitUV1);
    mat.specularLayer = TexLayer("spec.dds", m3::UVMappingMode::PlanarWorldZ);
    mat.depthBlendFalloff = 0.0f;
    m3::StandardMaterial still;
    still.diffuseLayer = TexLayer("chrome.dds", m3::UVMappingMode::ReflectSphericalEnvio);
    still.environmentLayer = TexLayer("sky.dds", m3::UVMappingMode::ReflectCubicEnvio);
    model.standardMaterials = {mat, still};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0), Matm(m3::MaterialType::Standard, 1)};
    m3::ParticleEmitter par;
    par.materialIndex = 0;
    par.flipbookColumns = 4;
    par.flipbookRows = 4;
    par.flags = static_cast<m3::ParticleFlag>(0x200000u);
    model.particleEmitters = {par};

    CHECK(wio::M3ApplyLoaderFixups(model));
    const m3::StandardMaterial& lit = model.standardMaterials[0];
    // Colour, alpha, and softness over 0.2.
    CHECK((static_cast<u32>(lit.additionalFlags) & 0xFu) == 0xDu);
    CHECK(lit.depthBlendFalloff == 0.2f);
    using U = m3::UVMappingMode;
    CHECK(lit.diffuseLayer->uvMapping == U::ParticleFlipbook);
    CHECK(lit.emissiveLayer1->uvMapping == U::ParticleFlipbook); // by its related layer
    CHECK(lit.alphaLayer1->uvMapping == U::ExplicitUV0);         // the whole picture
    CHECK(lit.specularLayer->uvMapping == U::PlanarWorldZ);      // past the plain UVs, left alone
    // Only a reflection surrounds the model.
    CHECK(model.standardMaterials[1].diffuseLayer->uvMapping == U::ExplicitUV0);
    CHECK(model.standardMaterials[1].environmentLayer->uvMapping == U::ReflectCubicEnvio);
    CHECK((static_cast<u32>(model.standardMaterials[1].additionalFlags) & 0xFu) == 0u);
    CHECK_FALSE(wio::M3ApplyLoaderFixups(model));
}

TEST_CASE("m3_surface_table: an old material is drawn as the loader upgrades it") {
    // 0x102A4A6F0. A v15 record's 0x400 is a shadow-only mesh, and its 0x800
    // is not Simulate Roughness.
    const auto drawn = [](u32 flags) {
        m3::Model model;
        m3::StandardMaterial mat;
        REQUIRE(mat.setVersion(15));
        mat.diffuseLayer = TexLayer("diff.dds");
        mat.flags = static_cast<m3::MaterialFlag>(flags);
        model.standardMaterials = {mat};
        model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
        model.divisions = {Division(0)};
        CHECK(wio::M3ApplyLoaderFixups(model));
        CHECK_FALSE(wio::M3ApplyLoaderFixups(model));
        return *BuildM3SurfaceTable(model, kOneRegion, kMatm0)->Surface(0);
    };
    CHECK_FALSE(drawn(0x808u).hidden);
    CHECK((drawn(0x808u).materialFlags & 0x800u) == 0u);
    CHECK(drawn(0x400u).hidden);
}

TEST_CASE("m3_surface_table: a reflection's transform turns the vectors about the origin") {
    Vector4f rows[3];
    const auto apply = [&](const Vector3f& v) {
        const auto dot = [&](const Vector4f& r) { return r.x * v.x + r.y * v.y + r.z * v.z + r.w; };
        return Vector3f{dot(rows[0]), dot(rows[1]), dot(rows[2])};
    };
    wio::M3ComposeEnvTransform({0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f}, rows);
    CHECK(apply({0.25f, 0.5f, -0.75f}).z == -0.75f);
    // The offset is taken off ahead of the tiling, on X and Y alone.
    wio::M3ComposeEnvTransform({0.25f, 0.5f}, {0.0f, 0.0f, 0.0f}, {2.0f, 1.0f}, rows);
    const Vector3f moved = apply({1.0f, 1.0f, 1.0f});
    CHECK(moved.x == 1.5f);
    CHECK(moved.y == 0.5f);
    CHECK(moved.z == 1.0f);
    // A quarter turn about Z takes X to Y.
    wio::M3ComposeEnvTransform({0.0f, 0.0f}, {0.0f, 0.0f, 1.57079633f}, {1.0f, 1.0f}, rows);
    const Vector3f turned = apply({1.0f, 0.0f, 0.0f});
    CHECK_THAT(turned.x, Catch::Matchers::WithinAbs(0.0, 1e-6));
    CHECK_THAT(turned.y, Catch::Matchers::WithinAbs(1.0, 1e-6));
}

TEST_CASE("m3_surface_table: the material's multiplier waits for the layer's clamp") {
    // psmateriallayer.fx: `cResult.rgba = cResult.rgba * multiply + add`, then
    // ColorClamp, then the fresnel term; the material multiplies the FINISHED
    // layer (hdrSpecular x the dim). The add half is not
    // cosmetic — the golden Adept's environment layer is authored (x1.5, +0.4)
    // under a Mod op, so dropping the +0.4 multiplied the whole model down to
    // bronze. So the tint and the add stay the layer's own, and the material's
    // multiplier rides beside them for the shader to apply after the clamp.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.environmentLayer = TexLayer("reflect.dds", m3::UVMappingMode::ReflectCubicEnvio);
    mat.environmentLayer->rgbMultiply.initValue = 1.5f;
    mat.environmentLayer->rgbAdd.initValue = 0.4f;
    // b_iClamp is ColorClamp beside ColorAdd or ColorMultiply (0x102B5B8E0).
    mat.environmentLayer->flags = static_cast<m3::TextureLayerFlag>(
        static_cast<u32>(m3::TextureLayerFlag::ColorClamp) |
        static_cast<u32>(m3::TextureLayerFlag::ColorAdd) |
        static_cast<u32>(m3::TextureLayerFlag::ColorMultiply) |
        static_cast<u32>(m3::TextureLayerFlag::ColorInvert));
    mat.specularLayer = TexLayer("spec.dds");
    mat.specularLayer->flags = m3::TextureLayerFlag::ColorClamp;
    mat.setVersion(20);
    mat.hdrSpecularMultiplier = 2.0f;
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Layer& env =
        table->Surface(0)->layers[static_cast<u32>(wio::M3LayerSlot::Environment)];
    CHECK_THAT(env.tint.x, Catch::Matchers::WithinAbs(1.5f, 1e-6f));
    CHECK_THAT(env.add, Catch::Matchers::WithinAbs(0.4f, 1e-6f));
    CHECK_THAT(table->Surface(0)->layers[static_cast<u32>(wio::M3LayerSlot::Specular)].postScale,
               Catch::Matchers::WithinAbs(2.0f, 1e-6f));
    CHECK(env.invert == 1);
    CHECK(env.clampColor == 1);
    CHECK(table->Surface(0)->layers[static_cast<u32>(wio::M3LayerSlot::Specular)].clampColor == 0);
}

TEST_CASE("m3_surface_table: the data slots sample linear views") {
    // The masks, the gloss and the env mask are numbers, not colours: an sRGB
    // view bends every mid value (a 0.5 mask reads 0.21). A spec map that is
    // also the env mask is the common SimulateRoughness shape, and it has to
    // come back as two textures, each slot bound to its own view.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("d.dds");
    mat.specularLayer = TexLayer("spec.dds");
    mat.environmentLayer = TexLayer("reflect.dds", m3::UVMappingMode::ReflectCubicEnvio);
    mat.environmentMaskLayer = TexLayer("spec.dds");
    mat.glossLayer = TexLayer("gloss.dds");
    mat.alphaLayer1 = TexLayer("mask1.dds");
    mat.alphaLayer2 = TexLayer("mask2.dds");
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto texs = wio::CollectM3Textures(model);
    for (const auto& t : texs) {
        const bool data = t.path == "gloss.dds" || t.path == "mask1.dds" || t.path == "mask2.dds";
        if (data)
            CHECK(t.linear);
        if (t.path == "d.dds" || t.path == "reflect.dds")
            CHECK_FALSE(t.linear);
    }
    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    const i32 spec = s->layers[static_cast<u32>(wio::M3LayerSlot::Specular)].textureId;
    const i32 envMask = s->layers[static_cast<u32>(wio::M3LayerSlot::EnvironmentMask)].textureId;
    REQUIRE(spec >= 0);
    REQUIRE(envMask >= 0);
    CHECK(spec != envMask);
    CHECK_FALSE(texs[static_cast<usize>(spec)].linear);
    CHECK(texs[static_cast<usize>(envMask)].linear);
    CHECK(texs[static_cast<usize>(spec)].path == texs[static_cast<usize>(envMask)].path);
}

TEST_CASE("m3_surface_table: the normal slot declares itself linear") {
    // The layer slot is the authority on colour space, not the filename. Over
    // the 51469-model SC2 + Heroes corpus 16299 of 71792 normal-map references
    // (22.7%) carry a name `DetermineImageUsage` reads as colour, and an sRGB
    // view on a DXT5nm map gamma-decodes green (y) while leaving alpha (x)
    // alone — every normal tilts along the bitangent, whose sign flips at a
    // mirrored-UV seam, so half the model lights and half goes dark.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("Assets/Textures/Marine_Diffuse_Blood.dds");
    // A shipped spelling the suffix list does NOT match, which is the point.
    mat.normalLayer = TexLayer("Assets/Textures/Marine_Normal_Blood.dds");
    mat.specularLayer = TexLayer("Assets/Textures/Marine_Specular_Blood.dds");
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto texs = wio::CollectM3Textures(model);
    REQUIRE(texs.size() == 3);
    for (const auto& t : texs) {
        const bool isNormal = t.path.find("_Normal_") != std::string::npos;
        CHECK(t.linear == isNormal);
    }
}

TEST_CASE("m3_surface_table: one file bound both ways is two textures") {
    // Same reasoning as the cube flag above: linearity belongs to the binding,
    // so a path wanted as colour on one material and as a normal map on
    // another cannot collapse to one slot — one view cannot answer both.
    m3::Model model;
    m3::StandardMaterial colour;
    colour.diffuseLayer = TexLayer("shared.dds");
    m3::StandardMaterial data;
    data.normalLayer = TexLayer("shared.dds");
    model.standardMaterials = {colour, data};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0),
                          Matm(m3::MaterialType::Standard, 1)};
    model.divisions = {Division(0)};

    const auto texs = wio::CollectM3Textures(model);
    REQUIRE(texs.size() == 2);
    CHECK(texs[0].linear != texs[1].linear);
}

TEST_CASE("m3_surface_table: the layer UV transform is a TRS about the UV centre") {
    // SC2 (sub_102ABBDE0) rotates and scales about the texture centre (0.5,0.5)
    // with the offset applied in source space: M = T(+0.5)·S·R·T(-(0.5+offset)).
    // psmateriallayer.fx feeds the 2x4 (u, v, 0, 1) and keeps .xy, so only these
    // two rows exist.
    f32 r0[4], r1[4];

    wio::M3ComposeUvTransform({0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f}, r0, r1);
    CHECK(r0[0] == 1.0f);
    CHECK(r0[1] == 0.0f);
    CHECK(r0[3] == 0.0f);
    CHECK(r1[0] == 0.0f);
    CHECK(r1[1] == 1.0f);
    CHECK(r1[3] == 0.0f);

    // Tiling repeats about the centre: uv 0.5 is the fixed point, so uv 1 lands
    // on 2 (translation column = -1), not 3.
    wio::M3ComposeUvTransform({0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {3.0f, 1.0f}, r0, r1);
    CHECK(r0[0] == 3.0f);
    CHECK(r0[3] == -1.0f);
    CHECK(r1[1] == 1.0f);

    // Offset lives in source space, ahead of the linear half, so it reaches the
    // translation column negated.
    wio::M3ComposeUvTransform({0.25f, -0.5f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f}, r0, r1);
    CHECK(r0[3] == -0.25f);
    CHECK(r1[3] == 0.5f);

    // A quarter turn in the UV plane, radians — the value shipped content
    // clusters on. About the centre, (u, v) = (1, 0) comes out (0, 0) and the
    // centre is fixed.
    constexpr f32 kHalfPi = 1.57079633f;
    wio::M3ComposeUvTransform({0.0f, 0.0f}, {0.0f, 0.0f, -kHalfPi}, {1.0f, 1.0f}, r0, r1);
    const f32 u = r0[0] * 1.0f + r0[1] * 0.0f + r0[3];
    const f32 v = r1[0] * 1.0f + r1[1] * 0.0f + r1[3];
    CHECK_THAT(u, Catch::Matchers::WithinAbs(0.0, 1e-6));
    CHECK_THAT(v, Catch::Matchers::WithinAbs(0.0, 1e-6));
    const f32 cu = r0[0] * 0.5f + r0[1] * 0.5f + r0[3];
    const f32 cv = r1[0] * 0.5f + r1[1] * 0.5f + r1[3];
    CHECK_THAT(cu, Catch::Matchers::WithinAbs(0.5, 1e-6));
    CHECK_THAT(cv, Catch::Matchers::WithinAbs(0.5, 1e-6));

    // A turn about X or Y foreshortens the picture and slides it: the plane it
    // lies in is half a unit from the centre it turns about (0x1028ABF50).
    f32 x0[4], x1[4];
    wio::M3ComposeUvTransform({0.0f, 0.0f}, {kHalfPi * 2.0f / 3.0f, 0.0f, 0.0f}, {1.0f, 1.0f}, x0, x1);
    CHECK_THAT(x0[0], Catch::Matchers::WithinAbs(1.0, 1e-6));
    CHECK_THAT(x0[3], Catch::Matchers::WithinAbs(0.0, 1e-6));
    CHECK_THAT(x1[1], Catch::Matchers::WithinAbs(0.5, 1e-6)); // cos 60
    CHECK_THAT(x1[3], Catch::Matchers::WithinAbs(0.25 + 0.4330127, 1e-6));
}

TEST_CASE("m3_surface_table: every resolved layer names its UV-transform slot") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("diff.dds");
    mat.emissiveLayer1 = TexLayer("glow.dds");
    m3::StandardMaterial unused;
    unused.diffuseLayer = TexLayer("other.dds");
    // Two materials so the id is measurably keyed on the material index and
    // not just on the slot.
    model.standardMaterials = {unused, mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 1)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    REQUIRE(s->valid);
    // Material 1, and the ordinals M3LayerSlot gives Diffuse and Emissive.
    CHECK(s->layers[0].uvTransformId == static_cast<i32>(kM3LayerCount) + 0);
    CHECK(s->layers[3].uvTransformId == static_cast<i32>(kM3LayerCount) + 3);
    // A slot with no layer names nothing, so the shader keeps the identity.
    CHECK(s->layers[1].uvTransformId == -1);
    CHECK(s->layers[kM3LayerEnvironment].uvTransformId == -1);
}

TEST_CASE("m3_surface_table: fresnel constants come off the layer") {
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("diff.dds");
    // The shipped Golden Adept's reflection: standard mode, and the pair the
    // engine uploads verbatim as the term's (bias, scale).
    mat.diffuseLayer->fresnelMode = m3::FresnelMode::Standard;
    mat.diffuseLayer->fresnelExponent = 1.5f;
    mat.diffuseLayer->fresnelMin = 0.6f;
    mat.diffuseLayer->fresnelMax = 3.4f;
    mat.emissiveLayer1 = TexLayer("glow.dds");
    mat.emissiveLayer1->fresnelMode = m3::FresnelMode::Inverted;
    mat.emissiveLayer1->fresnelExponent = 2.0f;
    mat.emissiveLayer1->fresnelMin = 0.0f;
    mat.emissiveLayer1->fresnelMax = 1.0f;
    // The transform half, which only 1662 of 26463 shipped fresnel layers ask
    // for and which is inert without its flag.
    mat.emissiveLayer1->fresnelMask = {1.0f, 1.0f, 0.0f};
    mat.emissiveLayer1->fresnelTranslation = {0.0f, 0.0f, 0.25f};
    mat.specularLayer = TexLayer("spec.dds");
    mat.specularLayer->fresnelMode = m3::FresnelMode::Standard;
    mat.specularLayer->fresnelMask = {0.5f, 0.5f, 0.5f};
    mat.specularLayer->flags = m3::TextureLayerFlag::FresnelTransform |
                               m3::TextureLayerFlag::FresnelNormalize;
    // The rotation (radians, about the camera's axes, composed per draw) and
    // LAYR 0x10000, the model's frame.
    mat.emissiveLayer2 = TexLayer("rim.dds");
    mat.emissiveLayer2->fresnelMode = m3::FresnelMode::Standard;
    mat.emissiveLayer2->fresnelRotation = {0.5f, -0.25f};
    mat.emissiveLayer2->flags =
        static_cast<m3::TextureLayerFlag>(static_cast<u32>(m3::TextureLayerFlag::FresnelTransform) | 0x10000u);

    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);

    const M3Layer& diffuse = s->layers[0];
    CHECK(diffuse.fresnelMode == 1);
    CHECK(diffuse.fresnelExponentBiasScale.x == 1.5f);
    CHECK(diffuse.fresnelExponentBiasScale.y == 0.6f);
    CHECK(diffuse.fresnelExponentBiasScale.z == 3.4f);
    // No transform flag: the mask and translation stay inert whatever the
    // record put in them.
    CHECK(diffuse.fresnelFlags == 0);

    const M3Layer& emissive = s->layers[3];
    CHECK(emissive.fresnelMode == 2);
    CHECK(emissive.fresnelFlags == 0);
    CHECK(emissive.fresnelMask.z == 1.0f);
    CHECK(emissive.fresnelTranslation.z == 0.0f);

    const M3Layer& specular = s->layers[2];
    CHECK(specular.fresnelFlags == 0x3);
    CHECK(specular.fresnelMask.x == 0.5f);

    const M3Layer& rim = s->layers[4];
    CHECK(rim.fresnelFlags == 0x5);
    CHECK(rim.fresnelRotation.x == 0.5f);
    CHECK(rim.fresnelRotation.y == -0.25f);

    // A layer with no fresnel leaves the neutral term, so the shader's one
    // compare per layer is all a non-fresnel material ever costs.
    m3::Model plain;
    m3::StandardMaterial pm;
    pm.diffuseLayer = TexLayer("diff.dds");
    plain.standardMaterials = {pm};
    plain.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    plain.divisions = {Division(0)};
    const auto plainTable = BuildM3SurfaceTable(plain, kOneRegion, kMatm0);
    CHECK(plainTable->Surface(0)->layers[0].fresnelMode == 0);
}

TEST_CASE("m3_surface_table: LAYR 0x20000 is the fresnel term's saturate arm") {
    // b_i<Layer>FresnelSaturate (the layer key builder, 0x102B5B8E0). Only a
    // layer that has a fresnel term reads it.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("diff.dds");
    mat.diffuseLayer->fresnelMode = m3::FresnelMode::Standard;
    mat.diffuseLayer->flags = static_cast<m3::TextureLayerFlag>(0x20000u);
    mat.emissiveLayer1 = TexLayer("emis.dds");
    mat.emissiveLayer1->fresnelMode = m3::FresnelMode::Standard;
    mat.specularLayer = TexLayer("spec.dds");
    mat.specularLayer->flags = static_cast<m3::TextureLayerFlag>(0x20000u);
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->layers[0].fresnelSaturate);
    CHECK_FALSE(s->layers[3].fresnelSaturate);
    CHECK_FALSE(s->layers[2].fresnelSaturate);
}

TEST_CASE("m3_surface_table: the evaluator emits a palette entry only for a layer that moves") {
    // The other half of the UV transform: the surface table names a slot and
    // the source fills it, keyed by io::M3UvTransformId so the two never have
    // to agree on anything but the model.
    m3::Model model;
    m3::Bone bone;
    bone.parentIndex = 0xFFFFu;
    bone.scale.initValue = {1.0f, 1.0f, 1.0f};
    bone.rotation.initValue = {0.0f, 0.0f, 0.0f, 1.0f};
    model.bones = {bone};

    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("diff.dds");
    mat.diffuseLayer->uvTiling.initValue = {3.0f, 1.0f};
    mat.diffuseLayer->uvOffset.initValue = {0.25f, 0.0f};
    // Left at its null: no track drives it and it states nothing, so it must
    // NOT reach the palette.
    mat.specularLayer = TexLayer("spec.dds");
    mat.specularLayer->uvTiling.initValue = {1.0f, 1.0f};
    mat.specularLayer->uvTiling.nullValue = {1.0f, 1.0f};
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};

    wio::M3ModelAdapter adapter(std::move(model));
    const auto fs = adapter.Evaluate(::whiteout::flakes::PoseRequest{});

    REQUIRE(fs.texAnimMatrices.size() == 1);
    const auto& e = fs.texAnimMatrices[0];
    CHECK(e.textureAnimId == wio::M3UvTransformId(0, wio::M3LayerSlot::Diffuse));
    CHECK(e.row0[0] == 3.0f);
    // Centre-pivot TRS: 3x tiling puts uv 1 at 2, and the source-space +0.25
    // offset reaches the translation column as 3·(-(0.5+0.25)) + 0.5 = -1.75.
    CHECK(e.row0[3] == -1.75f);
    CHECK(e.row1[1] == 1.0f);
    CHECK(e.row1[3] == 0.0f);
}

TEST_CASE("a PAR_'s flipbook comes from the first slot the material fills",
          "[m3_surface][sc2_particle]") {
    // `b_iUVMapping[slot]` is per texture SLOT and retail builds one UV per
    // slot in the vertex shader; a `renderer::Vertex` has ONE UV set, so a
    // single slot has to answer. It cannot be slot 0 unconditionally — 1223 of
    // 5037 corpus emitters have no active diffuse layer and draw out of the
    // emissive one, and reading the empty slot called every one of them
    // "no flipbook".
    const auto build = [](std::optional<m3::TextureLayer> diffuse,
                          std::optional<m3::TextureLayer> emissive) {
        m3::Model model;
        m3::StandardMaterial mat;
        mat.diffuseLayer = std::move(diffuse);
        mat.emissiveLayer1 = std::move(emissive);
        model.standardMaterials = {mat};
        model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
        model.divisions = {Division(0)};

        m3::ParticleEmitter par;
        par.materialIndex = 0;
        model.particleEmitters = {par};
        return model;
    };
    const auto flipbookOf = [](const m3::Model& model) {
        const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
        REQUIRE(table->ParticleSurfaces(0).count == 1);
        const M3Surface* s = table->Surface(static_cast<u32>(table->ParticleSurfaces(0).first));
        REQUIRE(s != nullptr);
        REQUIRE(s->valid);
        return M3ParticleFlipbookUv(*s);
    };

    const auto flip = [](const char* p) {
        return TexLayer(p, m3::UVMappingMode::ParticleFlipbook);
    };
    const auto plain = [](const char* p) {
        return TexLayer(p, m3::UVMappingMode::ExplicitUV0);
    };

    // The ordinary case, and the one slot 0 already answered.
    CHECK(flipbookOf(build(flip("sheet.dds"), std::nullopt)));
    CHECK_FALSE(flipbookOf(build(plain("one.dds"), std::nullopt)));

    // The 1223: no diffuse at all, the look drawn out of the emissive slot.
    // Reading slot 0 here reports the default of a layer nothing wrote.
    CHECK(flipbookOf(build(std::nullopt, flip("sheet.dds"))));
    CHECK_FALSE(flipbookOf(build(std::nullopt, plain("one.dds"))));

    // A diffuse that is PRESENT but unused is the same blindness — an
    // `M3LayerActive` layer is one with a texture or an authored colour, and
    // this has neither, so the emissive still answers.
    m3::TextureLayer empty;
    CHECK(flipbookOf(build(empty, flip("sheet.dds"))));

    // And where the two disagree (1057 corpus emitters), the cell is walked for
    // the layer that maps 6 and the other reads the plain corner UV beside it.
    CHECK(flipbookOf(build(plain("base.dds"), flip("sheet.dds"))));
    CHECK(flipbookOf(build(flip("sheet.dds"), plain("glow.dds"))));

    // Nothing filled: false, not the uninitialised read of slot 0.
    m3::Model bare = build(std::nullopt, std::nullopt);
    const auto table = BuildM3SurfaceTable(bare, kOneRegion, kMatm0);
    const M3Surface* s = table->Surface(static_cast<u32>(table->ParticleSurfaces(0).first));
    CHECK_FALSE(M3ParticleFlipbookUv(*s));
}

TEST_CASE("m3_surface_table: each layer's UV source follows its mapping and its producer") {
    // SC2_RENDER_PLAN.md Phase 5: the game builds a UV per slot (vsuvmapping.fx
    // GenUV); the shader reads each layer's from what its producer's vertex
    // carries.
    using U = m3::UVMappingMode;
    using S = M3UvSource;
    const auto geo = [](U m) { return M3UvSourceFor(m, false, M3Producer::Geoset); };
    CHECK(geo(U::ExplicitUV0) == S::Uv01Xy);
    CHECK(geo(U::ExplicitUV1) == S::Uv01Zw);
    CHECK(geo(U::ExplicitUV2) == S::Uv23Xy);
    CHECK(geo(U::ExplicitUV3) == S::Uv23Zw);
    CHECK(geo(U::PlanarLocalX) == S::PlanarLocalX);
    CHECK(static_cast<u8>(geo(U::PlanarLocalY)) == 7);
    CHECK(static_cast<u8>(geo(U::PlanarLocalZ)) == 8);
    // The world position, as a particle's; the shader applies p_vTerrainTiling.
    CHECK(geo(U::PlanarWorldX) == S::PlanarWorldX);
    CHECK(static_cast<u8>(geo(U::PlanarWorldZ)) == 11);
    CHECK(geo(U::ScreenSpace) == S::Screen);
    CHECK(geo(U::TriPlanarLocal) == S::TriPlanarLocal);
    CHECK(geo(U::TriPlanarWorld) == S::TriPlanarWorld);
    CHECK(geo(U::TriPlanarWorldLocalZ) == S::TriPlanarWorldLocalZ);

    const auto par = [](U m, bool rnd) { return M3UvSourceFor(m, rnd, M3Producer::Particle); };
    CHECK(par(U::ParticleFlipbook, false) == S::Uv01Xy);
    CHECK(par(U::ParticleFlipbook, true) == S::Uv01Xy); // the flipbook arm outranks
    CHECK(par(U::ExplicitUV0, false) == S::Uv01Zw);
    CHECK(par(U::ExplicitUV2, true) == S::RandomOffset);
    // Its world position, at the LOCAL rate.
    CHECK(par(U::PlanarLocalZ, false) == static_cast<S>(8));
    CHECK(par(U::PlanarWorldX, false) == S::PlanarWorldX);
    CHECK(par(U::ScreenSpace, false) == S::Screen);
    CHECK(par(U::CubicEnvio, false) == S::Zero);
    CHECK(par(U::TriPlanarWorld, false) == S::Zero);

    const auto rib = [](U m) { return M3UvSourceFor(m, false, M3Producer::Ribbon); };
    CHECK(rib(U::ExplicitUV0) == S::Uv01Xy);
    CHECK(rib(U::ExplicitUV1) == S::Uv01Xy);
    CHECK(rib(U::ExplicitUV2) == S::Uv01Zw);
    CHECK(rib(U::ExplicitUV3) == S::Uv01Zw);
    CHECK(rib(U::PlanarLocalX) == S::PlanarLocalX);

    // Heroes' UV 2 and UV 3 are coordinates of their own.
    const auto storm = [](U m) { return M3UvSourceFor(m, false, M3Producer::HeroesRibbon); };
    CHECK(storm(U::ExplicitUV0) == S::Uv01Xy);
    CHECK(storm(U::ExplicitUV2) == S::Uv23Xy);
    CHECK(storm(U::ExplicitUV3) == S::Uv23Zw);
    CHECK(storm(U::PlanarLocalX) == S::PlanarLocalX);
}

TEST_CASE("m3_surface_table: a particle row maps its layers by the particle's vertex") {
    // LAYR 0x2000 is the random UV offset, and the same material drawn by a
    // geoset and by a PAR_ maps the same layer two ways.
    m3::Model model;
    m3::StandardMaterial mat;
    mat.diffuseLayer = TexLayer("sheet.dds", m3::UVMappingMode::ParticleFlipbook);
    mat.emissiveLayer1 = TexLayer("glow.dds", m3::UVMappingMode::ExplicitUV0);
    mat.emissiveLayer1->flags = static_cast<m3::TextureLayerFlag>(0x2000u);
    mat.alphaLayer1 = TexLayer("mask.dds", m3::UVMappingMode::PlanarLocalZ);
    mat.normalLayer = TexLayer("n.dds", m3::UVMappingMode::ScreenSpace);
    model.standardMaterials = {mat};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0)};
    model.divisions = {Division(0)};
    m3::ParticleEmitter par;
    model.particleEmitters = {par};

    const auto table = BuildM3SurfaceTable(model, kOneRegion, kMatm0);
    const M3Surface* g = table->Surface(0);
    const M3Surface* p = table->Surface(static_cast<u32>(table->ParticleSurfaces(0).first));
    REQUIRE(g != nullptr);
    REQUIRE(p != nullptr);
    const auto src = [](const M3Surface* s, wio::M3LayerSlot slot) {
        return static_cast<M3UvSource>(s->layers[static_cast<u32>(slot)].uvSource);
    };
    CHECK(p->layers[static_cast<u32>(wio::M3LayerSlot::Emissive)].uvRandomOffset);
    CHECK(src(p, wio::M3LayerSlot::Diffuse) == M3UvSource::Uv01Xy);
    CHECK(src(p, wio::M3LayerSlot::Emissive) == M3UvSource::RandomOffset);
    CHECK(src(p, wio::M3LayerSlot::AlphaMask) == static_cast<M3UvSource>(8));
    CHECK(src(p, wio::M3LayerSlot::Normal) == M3UvSource::Screen);
    CHECK(src(g, wio::M3LayerSlot::Emissive) == M3UvSource::Uv01Xy);
    CHECK(src(g, wio::M3LayerSlot::AlphaMask) == static_cast<M3UvSource>(8));
    CHECK(M3ParticleFlipbookUv(*p));
}

TEST_CASE("m3_surface_table: a projector's splat is its box cut by the ground") {
    namespace s2 = renderer::sc2;
    s2::Sc2SplatBox box;
    box.transform = Matrix44f::translation({3.0f, 4.0f, 0.0f});
    box.boxMin = {-1.0f, -2.0f, -0.5f};
    box.boxMax = {1.0f, 2.0f, 0.5f};
    box.alpha = 0.8f;
    std::vector<s2::M3WorldVertex> verts;
    REQUIRE(s2::BuildSc2Splat(box, 0.0f, 0.01f, verts) == 6);
    for (const auto& v : verts) {
        CHECK(v.position.z == 0.01f);
        CHECK(v.position.x >= 2.0f - 1e-5f);
        CHECK(v.position.x <= 4.0f + 1e-5f);
        // splat.fx: u = x + 0.5, v = -y + 0.5 of the unit box.
        CHECK_THAT(v.uv.x, Catch::Matchers::WithinAbs((v.position.x - 2.0f) / 2.0f, 1e-5f));
        CHECK_THAT(v.uv.y, Catch::Matchers::WithinAbs((6.0f - v.position.y) / 4.0f, 1e-5f));
        CHECK(v.uv.z == v.uv.x);
        CHECK(v.color.w == 0.8f);
    }

    // A box the plane misses lays nothing.
    box.transform = Matrix44f::translation({0.0f, 0.0f, 5.0f});
    verts.clear();
    CHECK(s2::BuildSc2Splat(box, 0.0f, 0.0f, verts) == 0);

    // The depth fade: half depth 2, the ground 1 below the centre plane, and
    // attenuationDistance 1 fades linearly from that plane.
    box.transform = Matrix44f::translation({0.0f, 0.0f, 1.0f});
    box.boxMin.z = -2.0f;
    box.boxMax.z = 2.0f;
    box.attenuation = 1.0f;
    verts.clear();
    REQUIRE(s2::BuildSc2Splat(box, 0.0f, 0.0f, verts) == 6);
    CHECK_THAT(verts[0].color.w, Catch::Matchers::WithinAbs(0.4f, 1e-5f));
}

TEST_CASE("m3_surface_table: splat layers draw 11 first, then 0 to 10, then 12") {
    namespace s2 = renderer::sc2;
    // sub_10255E0A0: a later bucket lands on top.
    CHECK(s2::Sc2SplatLayerRank(11) < s2::Sc2SplatLayerRank(0));
    for (u32 layer = 0; layer < 10; ++layer)
        CHECK(s2::Sc2SplatLayerRank(layer) < s2::Sc2SplatLayerRank(layer + 1));
    CHECK(s2::Sc2SplatLayerRank(10) < s2::Sc2SplatLayerRank(12));
}

TEST_CASE("m3_surface_table: a mirrored splat box cuts the same polygon with its UV flipped") {
    // The game's ortho takes XLeft > XRight as a mirror, not as no box.
    namespace s2 = renderer::sc2;
    s2::Sc2SplatBox box;
    box.boxMin = {-1.0f, -2.0f, -0.5f};
    box.boxMax = {1.0f, 2.0f, 0.5f};
    std::vector<s2::M3WorldVertex> plain, mirrored;
    REQUIRE(s2::BuildSc2Splat(box, 0.0f, 0.0f, plain) == 6);
    std::swap(box.boxMin.x, box.boxMax.x);
    REQUIRE(s2::BuildSc2Splat(box, 0.0f, 0.0f, mirrored) == 6);
    for (const auto& v : mirrored) {
        CHECK_THAT(v.uv.x, Catch::Matchers::WithinAbs((1.0f - v.position.x) / 2.0f, 1e-5f));
        CHECK_THAT(v.uv.y, Catch::Matchers::WithinAbs((2.0f - v.position.y) / 4.0f, 1e-5f));
    }
    const Vector3f p = transform_point({0.5f, 0.0f, 0.0f}, s2::Sc2SplatToBox(box));
    CHECK_THAT(p.x, Catch::Matchers::WithinAbs(0.25f, 1e-5f));
    // Only a flat axis lays nothing.
    box.boxMax.y = box.boxMin.y;
    CHECK(s2::BuildSc2Splat(box, 0.0f, 0.0f, mirrored) == 0);
}

TEST_CASE("m3_surface_table: a terrain bake lays at full alpha with no depth fade") {
    // terrainblend.fx: clip planes and the mask's alpha, no lifecycle, no fade.
    namespace s2 = renderer::sc2;
    s2::Sc2SplatBox box;
    box.transform = Matrix44f::translation({0.0f, 0.0f, 1.0f});
    box.boxMin = {-1.0f, -1.0f, -2.0f};
    box.boxMax = {1.0f, 1.0f, 2.0f};
    box.alpha = 0.3f;
    box.attenuation = 1.0f;
    box.bake = true;
    std::vector<s2::M3WorldVertex> verts;
    REQUIRE(s2::BuildSc2Splat(box, 0.0f, 0.0f, verts) == 6);
    for (const auto& v : verts)
        CHECK(v.color.w == 1.0f);
    CHECK(s2::Sc2SplatFadeScale(box) == 0.0f);
}

TEST_CASE("m3_surface_table: the splat fade scale is the game's attenuation in world units") {
    namespace s2 = renderer::sc2;
    s2::Sc2SplatBox box;
    box.boxMin = {-1.0f, -1.0f, -2.0f};
    box.boxMax = {1.0f, 1.0f, 2.0f};
    // Off below 0.001.
    box.attenuation = 0.0005f;
    CHECK(s2::Sc2SplatFadeScale(box) == 0.0f);
    // h = 2, minH = (1 - 1/4) h = 1.5: (h - d) / 0.5 over a unit z of
    // (1 - |2z - 1|) h, so the scale is 4 = the attenuation.
    box.attenuation = 4.0f;
    CHECK_THAT(s2::Sc2SplatFadeScale(box), Catch::Matchers::WithinAbs(4.0f, 1e-5f));
    // The floor on h - minH is in world units: a box scaled to h = 0.002
    // with attenuation 4 would want 0.0005, and gets 0.001.
    box.transform = Matrix44f::scaling({1.0f, 1.0f, 0.001f});
    CHECK_THAT(s2::Sc2SplatFadeScale(box), Catch::Matchers::WithinAbs(2.0f, 1e-4f));
}

namespace {
using ProjectorState = renderer::model::FrameState::ProjectorState;

// explodingbarrellarge's projector: in from 0 over half a second, held at 1,
// out to 0 over three.
ProjectorState BarrelProjector(bool on) {
    ProjectorState p;
    p.on = on;
    p.alphaInit = 0.0f;
    p.alpha = 1.0f;
    p.alphaEnd = 0.0f;
    p.attack = 0.5f;
    p.decay = 3.0f;
    return p;
}

std::vector<ProjectorState> Step(renderer::sc2::Sc2ProjectorLife& life, const ProjectorState* p, f32 dt,
                                 const Matrix44f& world = Matrix44f::identity()) {
    std::vector<ProjectorState> out;
    renderer::sc2::StepSc2ProjectorLife(life, p, dt, world, 7, out);
    return out;
}
} // namespace

TEST_CASE("m3_surface_table: a projector's splat fades in, holds, and fades out") {
    namespace s2 = renderer::sc2;
    s2::Sc2ProjectorLife life;
    const ProjectorState off = BarrelProjector(false), on = BarrelProjector(true);
    CHECK(Step(life, &off, 0.0f).empty());
    // 0 -> 1 spawns at alphaInit and lerps to alphaMid over the attack.
    auto drawn = Step(life, &on, 0.1f);
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].alpha == 0.0f);
    drawn = Step(life, &on, 0.25f);
    REQUIRE(drawn.size() == 1);
    CHECK_THAT(drawn[0].alpha, Catch::Matchers::WithinAbs(0.5f, 1e-5f));
    // Then holds while `active` stays on (hold FLT_MAX).
    drawn = Step(life, &on, 100.0f);
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].alpha == 1.0f);
    // 1 -> 0 fades from alphaMid to alphaEnd over the decay, then it is gone.
    drawn = Step(life, &off, 0.5f);
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].alpha == 1.0f);
    drawn = Step(life, &off, 1.5f);
    REQUIRE(drawn.size() == 1);
    CHECK_THAT(drawn[0].alpha, Catch::Matchers::WithinAbs(0.5f, 1e-5f));
    CHECK(Step(life, &off, 1.6f).empty());

    // Under a decay of 0.01 it goes at once (sub_10255C0D0).
    ProjectorState quickOn = on, quickOff = off;
    quickOn.decay = quickOff.decay = 0.005f;
    s2::Sc2ProjectorLife quick;
    Step(quick, &quickOff, 0.0f);
    REQUIRE(Step(quick, &quickOn, 0.1f).size() == 1);
    CHECK(Step(quick, &quickOff, 0.0f).empty());
}

TEST_CASE("m3_surface_table: a projector re-triggered while fading out spawns a second splat") {
    namespace s2 = renderer::sc2;
    s2::Sc2ProjectorLife life;
    const ProjectorState off = BarrelProjector(false), on = BarrelProjector(true);
    Step(life, &off, 0.0f);
    Step(life, &on, 0.0f);
    Step(life, &on, 1.0f);
    Step(life, &off, 0.0f);
    auto drawn = Step(life, &on, 1.5f);
    // The old one halfway out, the new one at its start.
    REQUIRE(drawn.size() == 2);
    CHECK_THAT(drawn[0].alpha, Catch::Matchers::WithinAbs(0.5f, 1e-5f));
    CHECK(drawn[1].alpha == 0.0f);
    drawn = Step(life, &on, 2.0f);
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].alpha == 1.0f);
}

TEST_CASE("m3_surface_table: a projector on as the model opens starts whole") {
    // The viewer's choice (plan D2): an opened model shows its splats at once.
    namespace s2 = renderer::sc2;
    s2::Sc2ProjectorLife life;
    const ProjectorState on = BarrelProjector(true);
    auto drawn = Step(life, &on, 0.0f);
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].alpha == 1.0f);
    // A frame it is not evaluated (the projector gone, as after an edit)
    // drops it, and it comes back whole.
    CHECK(Step(life, nullptr, 0.0f).empty());
    drawn = Step(life, &on, 0.0f);
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0].alpha == 1.0f);
}

TEST_CASE("m3_surface_table: a Static projector's splat stays where it was laid on its actor") {
    namespace s2 = renderer::sc2;
    s2::Sc2ProjectorLife life;
    ProjectorState p = BarrelProjector(true);
    p.isStatic = true;
    const Matrix44f world = Matrix44f::translation({10.0f, 0.0f, 0.0f});
    p.transform = Matrix44f::translation({1.0f, 0.0f, 0.0f}) * world;
    Step(life, &p, 0.0f, world);
    // The bone swings away: the splat stays.
    p.transform = Matrix44f::translation({5.0f, 0.0f, 0.0f}) * world;
    auto drawn = Step(life, &p, 0.1f, world);
    REQUIRE(drawn.size() == 1);
    CHECK_THAT(drawn[0].transform.data[3][0], Catch::Matchers::WithinAbs(11.0f, 1e-4f));
    // The actor moves: the splat goes with it (plan D4).
    const Matrix44f moved = Matrix44f::translation({20.0f, 0.0f, 0.0f});
    p.transform = Matrix44f::translation({5.0f, 0.0f, 0.0f}) * moved;
    drawn = Step(life, &p, 0.1f, moved);
    REQUIRE(drawn.size() == 1);
    CHECK_THAT(drawn[0].transform.data[3][0], Catch::Matchers::WithinAbs(21.0f, 1e-4f));
    // Not Static: it follows its bone.
    p.isStatic = false;
    drawn = Step(life, &p, 0.1f, moved);
    REQUIRE(drawn.size() == 1);
    CHECK_THAT(drawn[0].transform.data[3][0], Catch::Matchers::WithinAbs(25.0f, 1e-4f));
}

TEST_CASE("m3_surface_table: a splat laid on a model maps through its unit box") {
    // The same UV the ground's cut carries, with z bottom to top, so a model's
    // surface inside the box reads [0, 1] on all three.
    namespace s2 = renderer::sc2;
    s2::Sc2SplatBox box;
    box.transform = Matrix44f::translation({3.0f, 4.0f, 0.0f});
    box.boxMin = {-1.0f, -2.0f, -0.5f};
    box.boxMax = {1.0f, 2.0f, 0.5f};
    const Matrix44f toBox = s2::Sc2SplatToBox(box);
    const Vector3f p = transform_point({2.5f, 5.0f, 0.25f}, toBox);
    CHECK_THAT(p.x, Catch::Matchers::WithinAbs(0.25f, 1e-5f));
    CHECK_THAT(p.y, Catch::Matchers::WithinAbs(0.25f, 1e-5f));
    CHECK_THAT(p.z, Catch::Matchers::WithinAbs(0.75f, 1e-5f));
    // A model's bounds touch it, or do not.
    const Matrix44f at = Matrix44f::translation({3.0f, 4.0f, 0.0f});
    CHECK(s2::Sc2SplatTouches(toBox, {-0.5f, -0.5f, 0.0f}, {0.5f, 0.5f, 1.0f}, at));
    CHECK_FALSE(s2::Sc2SplatTouches(toBox, {-0.5f, -0.5f, 2.0f}, {0.5f, 0.5f, 3.0f}, at));
}

TEST_CASE("m3_surface_table: a projector draws its terrain bake as a lit, blended surface") {
    m3::Model model;
    m3::STBMaterial stb;
    stb.diffuseMap = TexLayer("apron_diff.dds");
    stb.normalMap = TexLayer("apron_norm.dds");
    stb.specularMap = TexLayer("apron_spec.dds");
    model.stbMaterials = {stb};
    model.materialMaps = {Matm(m3::MaterialType::SplatTerrainBake, 0)};
    m3::Projector proj;
    proj.materialReferenceIndex = 0;
    model.projections = {proj};
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, {}, {});
    const auto range = table->ProjectorSurfaces(0);
    REQUIRE(range.count == 1);
    const M3Surface* s = table->Surface(static_cast<u32>(range.first));
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->blendMode == m3::BlendMode::AlphaBlend);
    // The splat's alpha rides the vertex.
    CHECK(s->vertexAlpha);
    const auto texs = wio::CollectM3Textures(model);
    const auto& diffuse = s->layers[static_cast<u32>(wio::M3LayerSlot::Diffuse)];
    const auto& mask = s->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask)];
    REQUIRE(diffuse.textureId >= 0);
    REQUIRE(mask.textureId >= 0);
    CHECK(texs[static_cast<usize>(diffuse.textureId)].path == "apron_diff.dds");
    // The bake's opacity is the diffuse's alpha (terrainblend.fx's mask).
    CHECK(texs[static_cast<usize>(mask.textureId)].path == "apron_diff.dds");
    CHECK(mask.channels == static_cast<u8>(m3::ColorChannelSelect::Alpha));
    CHECK(s->layers[static_cast<u32>(wio::M3LayerSlot::Normal)].textureId >= 0);
    CHECK(s->layers[static_cast<u32>(wio::M3LayerSlot::Specular)].textureId >= 0);
    // terrainblend.fx reads the bake's specular as its luminance.
    CHECK(s->layers[static_cast<u32>(wio::M3LayerSlot::Specular)].channels == kM3ChannelsLuminance);
}

TEST_CASE("m3_surface_table: a REF_ section adds its mirror after the opaques, its maps as it switches them") {
    // Every shipped SC2 REF_ is a later section of a floor's composite. Its
    // first layer is the normal map (0x1), its second the strength map (0x2),
    // its third the blur mask (0x10 under 0x8): `sub_102B39490`.
    m3::Model model;
    m3::StandardMaterial floor;
    floor.diffuseLayer = TexLayer("floor.dds");
    model.standardMaterials = {floor};
    m3::ReflectionMaterial ref;
    ref.normalMap = TexLayer("ripple_normal.dds");
    ref.strengthMap = TexLayer("ref_strength.dds");
    ref.blurMask = TexLayer("ref_blur.dds");
    ref.flags = static_cast<m3::ReflectionMaterialFlag>(0x2u | 0x8u);
    model.reflectionMaterials = {ref};
    model.materialMaps = {Matm(m3::MaterialType::Standard, 0), Matm(m3::MaterialType::Reflection, 0),
                          Matm(m3::MaterialType::Composite, 0)};
    m3::CompositeMaterial comp;
    comp.priority = 4;
    for (u32 m : {0u, 1u}) {
        m3::CompositeSection s;
        s.materialIndex = m;
        comp.sections.push_back(s);
    }
    model.compositeMaterials = {comp};
    model.divisions = {Division(2)};

    CHECK(wio::M3MaterialDraws(model, 1));
    constexpr std::size_t kRegions[] = {0, 0};
    constexpr u32 kMaterials[] = {0, 1};
    const auto table = BuildM3SurfaceTable(model, kRegions, kMaterials);
    REQUIRE(table->Count() == 2);
    CHECK(table->AnyReflection());
    const M3Surface* s = table->Surface(1);
    REQUIRE(s != nullptr);
    CHECK(s->kind == M3SurfaceKind::Reflection);
    CHECK(s->blendMode == m3::BlendMode::Add);
    CHECK(s->reflectionIndex == 0);
    // Its own list, after the opaques, whatever the composite says.
    CHECK(s->opaqueBucket);
    CHECK(s->compositeLead == -1);
    CHECK(s->priority == 0);
    const auto texs = wio::CollectM3Textures(model);
    const auto& strength = s->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask)];
    REQUIRE(strength.textureId >= 0);
    CHECK(texs[static_cast<usize>(strength.textureId)].path == "ref_strength.dds");
    CHECK(strength.channels == static_cast<u8>(m3::ColorChannelSelect::Alpha));
    // The normal map is off without 0x1, the mask without 0x10.
    CHECK(s->layers[static_cast<u32>(wio::M3LayerSlot::Normal)].mode == 0);
    CHECK(s->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask2)].mode == 0);
}

TEST_CASE("m3_surface_table: a DIS_ reads its maps by their own mapping, transform and channel") {
    // `Assets/Textures/BlobbyDisplacement2.dds` has no alpha: read by it, a
    // fire's heat haze tore the flames at full strength.
    m3::Model model;
    model.standardMaterials.resize(2);
    m3::DisplacementMaterial haze;
    haze.normalMap = TexLayer("haze_normal.dds");
    haze.strengthMap = TexLayer("haze_mask.dds");
    haze.strengthMap->colorType = m3::ColorChannelSelect::Red;
    haze.strengthMap->uvMapping = m3::UVMappingMode::ParticleFlipbook;
    m3::DisplacementMaterial plain = haze;
    plain.strengthMap->colorType = m3::ColorChannelSelect::RGB;
    model.displacementMaterials = {haze, plain};
    model.materialMaps = {Matm(m3::MaterialType::Displacement, 0), Matm(m3::MaterialType::Displacement, 1)};
    m3::ParticleEmitter par;
    par.materialIndex = 0;
    model.particleEmitters = {par, par};
    model.particleEmitters[1].materialIndex = 1;
    model.divisions = {Division(0)};

    const auto table = BuildM3SurfaceTable(model, {}, {});
    REQUIRE(table->ParticleRanges().size() == 2);
    const auto mask = [&](std::size_t e) {
        const M3Surface* s = table->Surface(static_cast<u32>(table->ParticleRanges()[e].first));
        REQUIRE(s != nullptr);
        CHECK(s->kind == M3SurfaceKind::Displacement);
        return s->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask)];
    };
    CHECK(mask(0).channels == static_cast<u8>(m3::ColorChannelSelect::Red));
    CHECK(mask(1).channels == static_cast<u8>(m3::ColorChannelSelect::Alpha));
    CHECK(mask(0).particleFlipbookUv);
    // Its transforms come after the standard materials'.
    CHECK(mask(1).uvTransformId == wio::M3UvTransformId(3, wio::M3LayerSlot::AlphaMask));
}

TEST_CASE("m3_surface_table: a TER_ draws the map's ground over world XY under its mask") {
    m3::Model model;
    m3::TerrainMaterial ter;
    ter.terrainMap = TexLayer("patch_mask.dds");
    model.terrainMaterials = {ter};
    model.materialMaps = {Matm(m3::MaterialType::Terrain, 0)};
    model.divisions = {Division(1)};

    CHECK(wio::M3MaterialDraws(model, 0));
    // The model's own textures are the mask alone, which a save copies; the
    // renderer's list adds the ground and its normal map, the map's to name.
    const auto own = wio::CollectM3Textures(model);
    REQUIRE(own.size() == 1);
    CHECK(own[0].linear);
    const auto texs = wio::CollectM3RenderTextures(model);
    REQUIRE(texs.size() == 3);
    CHECK(texs[1].path == "Assets\\Textures\\Agria_Dirt.dds");
    CHECK(texs[1].mapTexture == wio::Sc2MapTextureId(wio::Sc2MapTexture::GroundDiffuse));
    CHECK_FALSE(texs[1].linear);
    CHECK(texs[2].mapTexture == wio::Sc2MapTextureId(wio::Sc2MapTexture::GroundNormal));
    CHECK(texs[2].linear);

    constexpr std::size_t kRegions[] = {0};
    constexpr u32 kMaterials[] = {0};
    const auto table = BuildM3SurfaceTable(model, kRegions, kMaterials);
    REQUIRE(table->Count() == 1);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->kind == M3SurfaceKind::Standard);
    CHECK(s->mapGround);
    CHECK(s->opaqueBucket);
    CHECK(s->blendMode == m3::BlendMode::AlphaBlend);
    const auto& diffuse = s->layers[static_cast<u32>(wio::M3LayerSlot::Diffuse)];
    CHECK(diffuse.textureId == 1);
    CHECK(diffuse.uvSource == static_cast<u8>(M3UvSource::PlanarWorldX) + 2);
    // Four game units a tile, past the shader's terrain tiling of 0.09375.
    CHECK_THAT(diffuse.uvScale * 0.09375f, Catch::Matchers::WithinAbs(0.25f, 1e-6f));
    CHECK(diffuse.channels == static_cast<u8>(m3::ColorChannelSelect::RGB));
    CHECK(s->layers[static_cast<u32>(wio::M3LayerSlot::Normal)].textureId == 2);
    const auto& mask = s->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask)];
    CHECK(mask.textureId == 0);
    CHECK(mask.channels == static_cast<u8>(m3::ColorChannelSelect::Alpha));
    CHECK(mask.uvScale == 1.0f);

    // No mask: the dirt covers the mesh, opaque.
    model.terrainMaterials[0].terrainMap.reset();
    const auto bare = BuildM3SurfaceTable(model, kRegions, kMaterials);
    CHECK(bare->Surface(0)->blendMode == m3::BlendMode::Opaque);
    CHECK(bare->Surface(0)->layers[static_cast<u32>(wio::M3LayerSlot::AlphaMask)].mode == 0);
}

TEST_CASE("m3_surface_table: a CREP draws the map's creep, thinned by its mask") {
    m3::Model model;
    m3::CreepMaterial creep;
    creep.maskMap = TexLayer("creep_mask.dds");
    model.creepMaterials = {creep};
    model.materialMaps = {Matm(m3::MaterialType::Creep, 0)};
    model.divisions = {Division(1)};

    CHECK(wio::M3MaterialDraws(model, 0));
    const auto texs = wio::CollectM3RenderTextures(model);
    REQUIRE(texs.size() == 6);
    CHECK(texs[0].mapTexture == 0);

    constexpr std::size_t kRegions[] = {0};
    constexpr u32 kMaterials[] = {0};
    const auto table = BuildM3SurfaceTable(model, kRegions, kMaterials);
    const M3Surface* s = table->Surface(0);
    REQUIRE(s != nullptr);
    CHECK(s->valid);
    CHECK(s->creep);
    CHECK(s->creepAlone);
    CHECK_FALSE(s->opaqueBucket);
    CHECK(s->blendMode == m3::BlendMode::AlphaBlend);
    CHECK(M3ClassifySurface(*s, 1.0f).solidCore);
    const auto layer = [&](wio::M3LayerSlot slot) { return s->layers[static_cast<u32>(slot)]; };
    const auto map = [&](wio::M3LayerSlot slot, wio::Sc2MapTexture texture) {
        const i32 id = layer(slot).textureId;
        return id >= 0 && texs[static_cast<std::size_t>(id)].mapTexture == wio::Sc2MapTextureId(texture);
    };
    CHECK(map(wio::M3LayerSlot::Diffuse, wio::Sc2MapTexture::CreepBase));
    CHECK(map(wio::M3LayerSlot::Specular, wio::Sc2MapTexture::CreepSpecular));
    CHECK(map(wio::M3LayerSlot::Normal, wio::Sc2MapTexture::CreepEdge));
    CHECK(map(wio::M3LayerSlot::Height, wio::Sc2MapTexture::CreepHeight));
    CHECK(map(wio::M3LayerSlot::NormalBlendNormal, wio::Sc2MapTexture::CreepNoise));
    CHECK(layer(wio::M3LayerSlot::AlphaMask).textureId == 0);
    // The five the shader reads without a register switch.
    CHECK(layer(wio::M3LayerSlot::Height).reg == 0);
    CHECK(layer(wio::M3LayerSlot::NormalBlendNormal).reg == 1);
    CHECK(layer(wio::M3LayerSlot::Diffuse).reg == 2);
    CHECK(layer(wio::M3LayerSlot::Specular).reg == 3);
    CHECK(layer(wio::M3LayerSlot::Normal).reg == 4);
}

TEST_CASE("m3_surface_table: a REF_ mirror sees the scene through the actor's plane") {
    namespace s2 = renderer::sc2;
    // The actor's local XY plane, slid up its local Z by the offset.
    const s2::Sc2MirrorPlane plane = s2::Sc2MirrorPlaneOf(Matrix44f::translation({0.0f, 0.0f, 2.0f}), 1.0f);
    CHECK_THAT(plane.normal.z, Catch::Matchers::WithinAbs(1.0f, 1e-6f));
    CHECK_THAT(plane.d, Catch::Matchers::WithinAbs(-3.0f, 1e-6f));

    renderer::Camera camera;
    camera.SetDirectPose({40.0f, -60.0f, 30.0f}, {0.0f, 0.0f, 5.0f});
    const f32 aspect = 16.0f / 9.0f;
    const renderer::Camera::Mirror mirror = s2::BuildSc2Mirror(camera, aspect, plane, 0.001f);
    CHECK_THAT(mirror.eye.z, Catch::Matchers::WithinAbs(-24.0f, 1e-4f));

    // A point above the plane lands, in the mirror's image, where its
    // reflection lands in the camera's, turned left to right; its depth is
    // its distance off the plane over its view depth.
    const Vector3f p{3.0f, 2.0f, 7.0f};
    const Vector3f q{3.0f, 2.0f, -1.0f};
    const auto clip = [](const Vector3f& v, const Matrix44f& view, const Matrix44f& proj) {
        const Matrix44f m = view * proj;
        Vector4f c;
        c.x = v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0];
        c.y = v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1];
        c.z = v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2];
        c.w = v.x * m.data[0][3] + v.y * m.data[1][3] + v.z * m.data[2][3] + m.data[3][3];
        return c;
    };
    for (const bool rh : {false, true}) {
        const Vector4f seen = rh ? clip(p, mirror.views.viewRH, mirror.views.projRH)
                                 : clip(p, mirror.views.viewLH, mirror.views.projLH);
        const Vector4f real = rh ? clip(q, camera.ViewRH(), camera.ProjectionRH(aspect))
                                 : clip(q, camera.ViewLH(), camera.ProjectionLH(aspect));
        CHECK_THAT(seen.x / seen.w, Catch::Matchers::WithinAbs(-real.x / real.w, 1e-4f));
        CHECK_THAT(seen.y / seen.w, Catch::Matchers::WithinAbs(real.y / real.w, 1e-4f));
        CHECK_THAT(seen.z, Catch::Matchers::WithinAbs(4.0f + 0.001f, 1e-3f));
        // Below the plane is clipped by the near plane.
        const Vector4f under = rh ? clip({3.0f, 2.0f, 1.0f}, mirror.views.viewRH, mirror.views.projRH)
                                  : clip({3.0f, 2.0f, 1.0f}, mirror.views.viewLH, mirror.views.projLH);
        CHECK(under.z < 0.0f);
    }

    // The blur's 17 taps sum to one, paired symmetrically.
    const s2::Sc2MirrorBlurKernel kernel = s2::Sc2MirrorBlur(2.0f);
    f32 sum = kernel.centre;
    for (f32 w : kernel.weights)
        sum += w;
    CHECK_THAT(sum, Catch::Matchers::WithinAbs(1.0f, 1e-5f));
    CHECK_THAT(kernel.offsets[0], Catch::Matchers::WithinAbs(-kernel.offsets[7], 1e-5f));
    CHECK(kernel.offsets[3] < 0.0f);
    CHECK(kernel.offsets[3] > -4.0f);
}

TEST_CASE("m3_surface_table: the full-screen passes and the sight line follow the view's projection") {
    namespace s2 = renderer::sc2;
    const auto mul = [](const Vector3f& v, const Matrix44f& m) {
        f32 c[4];
        for (int i = 0; i < 4; ++i)
            c[i] = v.x * m.data[0][i] + v.y * m.data[1][i] + v.z * m.data[2][i] + m.data[3][i];
        return Vector4f{c[0], c[1], c[2], c[3]};
    };
    const auto toward = [](const Vector4f& from, const Vector3f& p) {
        return Vector3f{from.x - p.x * from.w, from.y - p.y * from.w, from.z - p.z * from.w}.normalized();
    };
    renderer::Camera camera;
    camera.SetOrbitalMode();
    camera.SetTarget(1.0f, 2.0f, 5.0f);
    camera.SetPitch(0.6f);
    camera.SetYaw(0.8f);
    camera.SetDistance(120.0f);
    const f32 aspect = 16.0f / 9.0f;
    const Vector3f points[] = {{3.0f, 2.0f, 7.0f}, {-20.0f, 14.0f, 0.0f}, {8.0f, -25.0f, 11.0f}};

    for (const bool ortho : {false, true}) {
        INFO("orthographic " << ortho);
        camera.SetOrthographic(ortho);
        REQUIRE(camera.IsOrthographic() == ortho);

        // A pixel and its depth give back the view-space point they came from,
        // whatever depth an orthographic view is measured at.
        const Matrix44f proj = camera.ProjectionLH(aspect);
        for (const f32 at : {1.0f, camera.GetDistance()}) {
            const s2::Sc2Unproject u = s2::Sc2UnprojectOf(proj, at);
            CHECK(u.reach == (ortho ? at : 0.0f));
            for (const Vector3f& p : points) {
                const Vector4f v = mul(p, camera.ViewLH());
                const Vector4f c = mul({v.x, v.y, v.z}, proj);
                const f32 reach = u.reach > 0.0f ? u.reach : v.z;
                CHECK_THAT(c.x / c.w * u.x * reach, Catch::Matchers::WithinAbs(v.x, 1e-3f));
                CHECK_THAT(c.y / c.w * u.y * reach, Catch::Matchers::WithinAbs(v.y, 1e-3f));
            }
        }

        // The way to the eye: from each point its own in perspective, one for
        // them all without it, and a billboard turns the same way.
        const Vector3f eye = camera.GetSource();
        const Vector3f back = (eye - camera.GetTarget()).normalized();
        const Vector3f far = camera.BillboardEye();
        for (const Vector3f& p : points) {
            const Vector3f want = ortho ? back : (eye - p).normalized();
            CHECK_THAT(toward(camera.SightOrigin(), p).dot(want), Catch::Matchers::WithinAbs(1.0f, 1e-5f));
            CHECK_THAT((far - p).normalized().dot(want), Catch::Matchers::WithinAbs(1.0f, 1e-5f));
        }
    }

    // And a mirror under it: the reflection, turned left to right, with the
    // plane as its near plane and the distance off it spread over the depth
    // range. The camera is orthographic from the loop above.
    const s2::Sc2MirrorPlane plane = s2::Sc2MirrorPlaneOf(Matrix44f::translation({0.0f, 0.0f, 2.0f}), 1.0f);
    const renderer::Camera::Mirror mirror = s2::BuildSc2Mirror(camera, aspect, plane, 0.001f);
    const f32 range = camera.GetFarZ() - camera.GetNearZ();
    const Matrix44f through = mirror.views.viewLH * mirror.views.projLH;
    const Vector4f seen = mul({3.0f, 2.0f, 7.0f}, through);
    const Vector4f real = mul({3.0f, 2.0f, -1.0f}, camera.ViewLH() * camera.ProjectionLH(aspect));
    CHECK(seen.w == 1.0f);
    CHECK_THAT(seen.x, Catch::Matchers::WithinAbs(-real.x, 1e-4f));
    CHECK_THAT(seen.y, Catch::Matchers::WithinAbs(real.y, 1e-4f));
    CHECK_THAT(seen.z * range, Catch::Matchers::WithinAbs(4.001f, 1e-2f));
    CHECK(mul({3.0f, 2.0f, 1.0f}, through).z < 0.0f);
    // Its own sight line is the camera's, reflected.
    const Vector4f sight = camera.SightOrigin();
    camera.SetMirror(mirror);
    const Vector4f reflected = camera.SightOrigin();
    CHECK(reflected.w == 0.0f);
    CHECK_THAT(reflected.x, Catch::Matchers::WithinAbs(sight.x, 1e-5f));
    CHECK_THAT(reflected.y, Catch::Matchers::WithinAbs(sight.y, 1e-5f));
    CHECK_THAT(reflected.z, Catch::Matchers::WithinAbs(-sight.z, 1e-5f));
}

TEST_CASE("m3_surface_table: a VON_ marches from the eye only inside its box and behind every face") {
    // A unit cube's floor and roof: the game grows the box by 0.1 and lets the
    // eye stand up to 0.1 in front of a face.
    M3Surface s;
    s.kind = M3SurfaceKind::VolumeNoise;
    s.volumeBoxMin = {0.0f, 0.0f, 0.0f};
    s.volumeBoxMax = {1.0f, 1.0f, 1.0f};
    s.volumePlanes = {{0.0f, 0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}};
    CHECK(M3VolumeNoiseInside(s, {0.5f, 0.5f, 0.5f}));
    CHECK(M3VolumeNoiseInside(s, {0.5f, 0.5f, 1.05f}));
    CHECK_FALSE(M3VolumeNoiseInside(s, {0.5f, 0.5f, 1.15f}));
    CHECK_FALSE(M3VolumeNoiseInside(s, {1.15f, 0.5f, 0.5f}));
    // In the box but in front of a face lower than its top.
    s.volumePlanes[1].w = 0.5f;
    CHECK_FALSE(M3VolumeNoiseInside(s, {0.5f, 0.5f, 0.7f}));
    // No faces to test: the box alone, as the game's search finding none.
    s.volumePlanes.clear();
    CHECK(M3VolumeNoiseInside(s, {1.05f, 0.5f, 0.5f}));
}
