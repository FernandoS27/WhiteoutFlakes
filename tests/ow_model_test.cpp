// ============================================================================
// Overwatch from its storage names to a posed model (OVERWATCH_PLAN.md P2, P3,
// P5): the paths, the catalog that says which files go together, what a material
// asks for, the split of a submesh with too many bones, and the adapter on
// models built here.
//
// `[install]` cases read the install through CASC (detected, or named by
// WHITEOUT_CASC_OW) and hold what the shading and the playback rest on: that a
// model stands up and faces +X, that its bitangents run the way its normal maps
// expect, and that its clips pose it without tearing it. Without an install they
// skip, and skipped is not passed.
// ============================================================================

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/file_content_provider.h"
#include "io/ow/ow_animation.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_catalog.h"
#include "io/ow/ow_environment.h"
#include "io/ow/ow_heroes.h"
#include "io/ow/ow_material.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_paths.h"
#include "io/ow/ow_texture.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/profiles/overwatch/ow_surface_table.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/pose_stage.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

using namespace ::whiteout;
using namespace ::whiteout::flakes::io;
using ::whiteout::flakes::ClipRef;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::ModelBounds;
using ::whiteout::flakes::PoseRequest;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
namespace rc = ::whiteout::flakes::renderer::core;
namespace rm = ::whiteout::flakes::renderer::model;
namespace owm = ::whiteout::models::ow;
using Catch::Matchers::WithinAbs;
using Desc = OwSurfaceDesc;

namespace {

constexpr owm::Guid kTracer = 0x02E0000000000003ull;
constexpr owm::Guid kReaper = 0x02E0000000000002ull;
constexpr owm::Guid kMercy = 0x02E0000000000004ull;
constexpr owm::Guid kReinhardt = 0x02E0000000000007ull;
constexpr owm::Guid kTracerModel = 0x0D000000000002B1ull;
constexpr owm::Guid kAna = 0x02E000000000013Bull;
constexpr owm::Guid kAnaModel = 0x0D00000000003686ull;
constexpr owm::Guid kCaptainAmari = 0x0A50000000001950ull;
constexpr owm::Guid kCaptainAmariModel = 0x0D00000000003768ull;
constexpr owm::Guid kDVa = 0x02E000000000007Aull;
constexpr owm::Guid kBlackCat = 0x0A50000000001C3Dull; // a skin of hers
constexpr owm::Guid kAnaTeamMaterial = 0x0E0000000000BD41ull;
constexpr owm::Guid kAnaInSeoul = 0x0A50000000005111ull;
constexpr owm::Guid kAnaInHouston = 0x0A50000000004F62ull;

/// A file of the system's temporary folder, gone with it.
struct TempFile {
    std::filesystem::path path;
    explicit TempFile(const char* name) : path(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove(path);
    }
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

struct BakedVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;
    Vector4f moreUvs;
};
static_assert(sizeof(BakedVertex) == 64);

std::vector<BakedVertex> VerticesOf(const rm::MeshData& mesh) {
    REQUIRE(mesh.baked.stride == sizeof(BakedVertex));
    std::vector<BakedVertex> out(mesh.baked.VertexCount());
    std::memcpy(out.data(), mesh.baked.data.data(), out.size() * sizeof(BakedVertex));
    return out;
}

Vector3f Minus(const Vector3f& a, const Vector3f& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vector3f Transformed(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2]};
}

owm::MaterialData With(std::initializer_list<u32> slots) {
    owm::MaterialData data;
    owm::Guid texture = 0x0800000000000001ull;
    for (const u32 slot : slots)
        data.textures.push_back({texture++, slot, 0});
    return data;
}

owm::Material State(u32 state) {
    owm::Material material;
    material.state = state;
    return material;
}

// A strip of quads along +X in the model's space, each hung on a bone of its
// own that stands under it.
owm::Model Strip(u32 bones) {
    owm::Model model;
    model.materialKeys = {0xA, 0xB};
    for (u32 b = 0; b < bones; ++b) {
        owm::Bone bone;
        bone.id = 1000 + b;
        bone.parent = b == 0 ? -1 : 0;
        bone.local.translation = {static_cast<f32>(b), 0, 0};
        bone.world.translation = {static_cast<f32>(b), 0, 0};
        model.skeleton.bones.push_back(bone);
    }
    owm::Submesh& mesh = model.submeshes.emplace_back();
    mesh.lods = 1;
    for (u32 b = 0; b < bones; ++b) {
        const u32 first = static_cast<u32>(mesh.positions.size());
        const f32 x = static_cast<f32>(b);
        for (const Vector2f at : {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}}) {
            mesh.positions.push_back({x + at.x, at.y, 0});
            mesh.normals.push_back({0, 0, 1});
            mesh.uvs[0].push_back({at.x, 1.0f - at.y});
            owm::Influence influence;
            influence.bones[0] = static_cast<u16>(b);
            influence.weights[0] = 1.0f;
            mesh.influences.push_back(influence);
        }
        for (const u32 i : {0u, 1u, 2u, 0u, 2u, 3u})
            mesh.indices.push_back(first + i);
    }
    return model;
}

} // namespace

TEST_CASE("An Overwatch file is told by its folder and its GUID", "[ow]") {
    const std::string tracer = OwAssetPath(kTracer);
    CHECK(tracer == "contentmanifestfiles\\windows-rdev\\02e0000000000003.stu");
    CHECK(OwAssetPath(kTracerModel) ==
          "contentmanifestfiles\\windows-rdev\\0d000000000002b1.model");
    CHECK(OwGuidOfPath(tracer) == kTracer);
    // Any separator, any case, any extension or none.
    CHECK(OwGuidOfPath("ContentManifestFiles/Windows-RDEV/0D000000000002B1.stu") == kTracerModel);
    CHECK(OwGuidOfPath("contentmanifestfiles/windows-rdev/0d000000000002b1") == kTracerModel);
    // Another game's `.model`, and a GUID outside the storage's folder.
    CHECK_FALSE(OwIsCascPath("data:data/hd/character/enemy/fallen1/torso.model"));
    CHECK(OwGuidOfPath("C:/dump/0d000000000002b1.model") == 0);

    CHECK(OwLookupPath(tracer) == "contentmanifestfiles\\windows-rdev\\02e0000000000003");
    CHECK(OwLookupPath("contentmanifestfiles/windows-rdev/0d000000000002b1") ==
          "contentmanifestfiles/windows-rdev/0d000000000002b1");

    const std::string text = OwTextPath(0x0DE0000000000001ull, "enus");
    CHECK(OwLocaleOfPath(text) == "enus");
    CHECK(OwLocaleOfPath(tracer).empty());

    CHECK(OwDisplayPath(kTracerModel) == "Models\\000\\0d000000000002b1.model");
    CHECK(OwDisplayPath(kTracer).empty()); // heroes are browsed by name
    CHECK(OwDisplayPath(kCaptainAmari) == "Skins\\001\\0a50000000001950.stu");
}

TEST_CASE("An Overwatch texture bundle refuses what is not one", "[ow]") {
    CHECK_FALSE(OwIsTextureBundle({}));
    std::vector<u8> bytes{'W', 'D', 'X', 'O', 'W', 'T', 'E', 'X', 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(OwIsTextureBundle(bytes));
    CHECK_FALSE(OwDecodeTexture(bytes)); // a count its bytes cannot hold
    bytes = {'W', 'D', 'X', 'O', 'W', 'T', 'E', 'X', 1, 0, 0, 0, 9, 0, 0, 0, 1, 2};
    CHECK_FALSE(OwDecodeTexture(bytes)); // a part past the end
    CHECK(OwIsTexturePath("contentmanifestfiles/windows-rdev/0c00000000000001.txtr"));
    CHECK_FALSE(OwIsTexturePath(OwAssetPath(kTracerModel)));
}

TEST_CASE("The catalog picks the look a model is drawn with", "[ow]") {
    using Use = OwCatalog::Use;
    std::vector<Use> uses{
        {7, 30, 0, 5, 0}, {7, 20, 200, 6, 0}, {7, 25, 300, 0, 9}, {8, 40, 0, 0, 0}};
    const std::vector<OwCatalog::LookKeys> looks{
        {500, {1, 2, 3}}, {400, {1, 2}}, {300, {1, 2}}, {600, {4}}};
    const OwCatalog catalog(uses, looks, {{1, 40, "Bot", false}, {kTracer, 40, "Tracer", true}});

    REQUIRE(catalog.UsesOf(7).size() == 3);
    CHECK(catalog.UsesOf(7)[0].entity == 20);
    CHECK(catalog.UsesOf(9).empty());
    // An entity's own look comes before any that fits.
    const std::vector<u64> keys{1, 2};
    CHECK(catalog.LookFor(7, keys) == 200);
    // None of its entities has one: the exact look of the lowest GUID.
    CHECK(catalog.LookFor(8, keys) == 300);
    CHECK(catalog.LookFor(0, std::vector<u64>{1, 2, 3}) == 500);
    CHECK(catalog.LookFor(0, std::vector<u64>{1, 4, 99}) != 0); // the most of them
    CHECK(catalog.LookFor(0, std::vector<u64>{99}) == 0);
    REQUIRE(catalog.HeroName(kTracer));
    CHECK(*catalog.HeroName(kTracer) == "Tracer");
    CHECK(catalog.HeroName(2) == nullptr);
    CHECK(catalog.HeroOf(8) == kTracer);
    CHECK(catalog.HeroOf(7) == 0);
}

TEST_CASE("A kept catalog answers as the one that was read", "[ow]") {
    const TempFile file("ow_catalog_test.bin");
    const std::vector<OwCatalog::LookKeys> looks{{500, {1, 2, 3}}, {400, {1, 2}}};
    const OwCatalog catalog({{7, 30, 0, 5, 0}, {7, 20, 200, 6, 9}}, looks,
                            {{kTracer, 30, "Tracer", true}});
    CHECK_FALSE(OwCatalog::Load(file.path, "build 1"));
    REQUIRE(catalog.Save(file.path, "build 1"));

    const auto kept = OwCatalog::Load(file.path, "build 1");
    REQUIRE(kept);
    REQUIRE(kept->UsesOf(7).size() == 2);
    CHECK(kept->UsesOf(7)[0].entity == 20);
    CHECK(kept->UsesOf(7)[0].animation == 9);
    CHECK(kept->LookFor(0, std::vector<u64>{1, 2}) == 400);
    REQUIRE(kept->HeroName(kTracer));
    CHECK(*kept->HeroName(kTracer) == "Tracer");
    CHECK(kept->HeroOf(7) == kTracer);

    CHECK_FALSE(OwCatalog::Load(file.path, "build 2"));
    // A file cut short or with a bit turned is read again from the install.
    std::vector<char> bytes;
    {
        std::ifstream in(file.path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    const auto damaged = [&](std::vector<char> with) {
        std::ofstream(file.path, std::ios::binary | std::ios::trunc)
            .write(with.data(), static_cast<std::streamsize>(with.size()));
        return !OwCatalog::Load(file.path, "build 1");
    };
    CHECK_FALSE(damaged(bytes));
    CHECK(damaged({bytes.begin(), bytes.end() - 5}));
    CHECK(damaged({bytes.begin(), bytes.begin() + 20}));
    for (const usize at : {usize{4}, usize{16}, bytes.size() - 1}) {
        std::vector<char> turned = bytes;
        turned[at] ^= 0x40;
        CHECK(damaged(turned));
    }
}

TEST_CASE("A skin has references stand for other files", "[ow]") {
    constexpr owm::Guid kClip = 0x0A00000000000001ull, kLook = 0x0980000000000001ull,
                        kData = 0x04D0000000000001ull;
    REQUIRE(owm::assetType(kClip) == owm::AssetType::Animation);
    REQUIRE(owm::assetType(kLook) == owm::AssetType::Look);
    REQUIRE(owm::assetType(kData) == owm::AssetType::MaterialData);
    // One of a file for itself is no change.
    const OwSkins skins({{20, {{kLook, kLook + 8}, {kClip, kClip + 8}}},
                         {10, {{kLook, kLook + 8}, {kData, kData + 8}, {kClip + 8, kClip + 8}}}});
    REQUIRE(skins.Find(20));
    CHECK(skins.Find(15) == nullptr);

    const OwWorn worn(skins.Find(20));
    CHECK(worn(kClip) == kClip + 8);
    CHECK(worn(kClip + 8) == kClip + 8); // once, not on and on
    CHECK(worn(kData) == kData);
    CHECK(OwWorn()(kClip) == kClip);
    // Only the other one has materials of its own.
    CHECK(worn.Materials() == 0);
    CHECK(OwWorn(skins.Find(10)).Materials() == 10);

    const auto look = skins.PlaceOf(kLook + 8);
    REQUIRE(look);
    CHECK(look->skin->guid == 10);
    CHECK(look->source == kLook);
    REQUIRE(skins.PlaceOf(kClip + 8));
    CHECK(skins.PlaceOf(kClip + 8)->skin->guid == 20);
    CHECK_FALSE(skins.PlaceOf(kLook));
}

TEST_CASE("An Overwatch material is read from its slots", "[ow]") {
    namespace slots = owm::slots;
    SECTION("A plain surface") {
        const Desc d = OwDescribeMaterial(
            State(0x44000), With({slots::kBaseColor, slots::kBaseNormal, slots::kPacked}));
        CHECK(d.kind == Desc::Kind::Standard);
        CHECK(d.alpha == Desc::Alpha::Opaque);
        CHECK(d.baseAlphaIsOcclusion);
        CHECK(d.baseColor != 0);
        CHECK(d.normal != 0);
        CHECK(d.packed != 0);
        CHECK(d.emission == 0);
        CHECK(d.emissionScale == 0.0f);
    }
    SECTION("A marking is blended, a leaf is cut out") {
        const auto maps = {slots::kColor, slots::kOpacity};
        const Desc marking = OwDescribeMaterial(State(0x40000), With(maps));
        CHECK(marking.alpha == Desc::Alpha::Blend);
        CHECK_FALSE(marking.twoSided);
        const Desc leaf = OwDescribeMaterial(State(0x40000 | owm::Material::kFoliage), With(maps));
        CHECK(leaf.alpha == Desc::Alpha::Cutout);
        CHECK(leaf.opacityFrom == Desc::Opacity::Map);
        CHECK(leaf.twoSided);
        CHECK_FALSE(leaf.baseAlphaIsOcclusion);
    }
    SECTION("Hair, eyes, glass and the layer over an eye") {
        const Desc hair =
            OwDescribeMaterial(State(0x840000), With({slots::kDiffuseColor, slots::kStrandNoise}));
        CHECK(hair.kind == Desc::Kind::Hair);
        CHECK(hair.alpha == Desc::Alpha::Strands);
        CHECK(hair.opacityFrom == Desc::Opacity::BaseAlpha);
        CHECK(hair.opacityUvSet == 0);
        CHECK(hair.twoSided);
        CHECK(OwDescribeMaterial(State(0x840000), With({slots::kDiffuseColor, slots::kStrandNoise}), 1)
                  .opacityUvSet == 1);
        const Desc fur = OwDescribeMaterial(
            State(0x840400), With({slots::kFurColor, slots::kStrandMask, slots::kBaseNormal}));
        CHECK(fur.kind == Desc::Kind::Hair);
        CHECK(fur.alpha == Desc::Alpha::Strands);
        CHECK(fur.baseColor != 0);
        CHECK(fur.baseAlphaIsOcclusion);
        CHECK(fur.opacity != 0);
        CHECK(fur.opacityFrom == Desc::Opacity::Map);
        CHECK(fur.opacityUvSet == 1);
        CHECK(OwDescribeMaterial(State(0x840000), With({slots::kIrisColor, slots::kCorneaNormal}))
                  .kind == Desc::Kind::Eye);
        CHECK(OwDescribeMaterial(State(owm::Material::kBlended), With({slots::kTintMap})).kind ==
              Desc::Kind::Glass);
        CHECK(OwDescribeMaterial(State(owm::Material::kBlended), With({slots::kNormal})).kind ==
              Desc::Kind::Shell);
        CHECK(OwDescribeMaterial(State(owm::Material::kEffect), With({0x12345678u})).kind ==
              Desc::Kind::Effect);
    }
    SECTION("Constants") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kBaseEmissive});
        data.constants.push_back({owm::constants::kEmissiveScale, {12.0f}, 1});
        data.constants.push_back({owm::constants::kUvScale, {2.0f, 4.0f}, 2});
        const Desc d = OwDescribeMaterial(State(0x44000), data);
        CHECK(d.emissionIsMask);
        CHECK(d.emissionScale == 12.0f);
        CHECK(d.uvScale.x == 2.0f);
        CHECK(d.uvScale.y == 4.0f);
        CHECK(d.occlusionUvSet == 0);
        CHECK(d.emissionUvSet == 0);
        data.constants.push_back({owm::constants::kEmissiveUvSet, {std::bit_cast<f32>(2u)}, 1});
        data.constants.push_back({owm::constants::kOcclusionUvSet, {std::bit_cast<f32>(3u)}, 1});
        const Desc sets = OwDescribeMaterial(State(0x44000), data);
        CHECK(sets.emissionUvSet == 1);
        CHECK(sets.occlusionUvSet == 2);
    }
    SECTION("Skin has a second colour, a bend and a lookup") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kPacked, slots::kSkinColor,
                                       slots::kSkinCurvature, slots::kSkinDiffusion});
        const Desc map = OwDescribeMaterial(State(0x44000), data);
        CHECK(map.kind == Desc::Kind::Skin);
        CHECK(map.alpha == Desc::Alpha::Opaque);
        CHECK(map.extra[0] == data.texture(slots::kSkinColor));
        CHECK(map.extra[1] == data.texture(slots::kSkinCurvature));
        CHECK(map.extra[2] == data.texture(slots::kSkinDiffusion));
        CHECK_FALSE(map.curvatureFromColor);
        data.constants.push_back(
            {owm::constants::kSkinCurvatureFromColor, {std::bit_cast<f32>(1u)}, 1});
        CHECK(OwDescribeMaterial(State(0x44000), data).curvatureFromColor);
    }
    SECTION("A rim tint needs its flag as well as its map") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kRimMask});
        CHECK(OwDescribeMaterial(State(0x44000), data).extra[0] == 0);
        data.constants.push_back({owm::constants::kRimTints, {1.0f, 0.0f}, 2});
        data.constants.push_back({owm::constants::kRimColor[0], {0.5f, 0.25f, 0.0f}, 3});
        data.constants.push_back({owm::constants::kRimExponent[0], {3.0f}, 1});
        const Desc d = OwDescribeMaterial(State(0x44000), data);
        CHECK(d.extra[0] == data.texture(slots::kRimMask));
        CHECK(d.rim[0].color.y == 0.25f);
        CHECK(d.rim[0].exponent == 3.0f);
        CHECK(d.rim[1].exponent == 0.0f);
        const auto back = OwRimOfText(OwRimText(d.rim));
        CHECK(back[0].color.x == 0.5f);
        CHECK(back[0].color.y == 0.25f);
        CHECK(back[0].exponent == 3.0f);
        CHECK(back[1].exponent == 0.0f);
        CHECK(OwRimText({}).empty());
        CHECK(OwRimOfText("a rim")[0].exponent == 0.0f);
    }
    SECTION("Hair is dyed by a mask, each dye with a kink") {
        namespace constants = owm::constants;
        owm::MaterialData data =
            With({slots::kDiffuseColor, slots::kStrandNoise, slots::kStrandDirection});
        // The first dye goes from black to red up to a half and on to yellow;
        // the second is blue throughout.
        const auto rows = [&](u32 id, std::array<f32, 12> v) {
            data.constants.push_back({id, v, 12});
        };
        rows(constants::kDyeOffset[0], {0, 0, 0, 0, 0, 0, 1, 0});
        rows(constants::kDyeSlope[0], {1, 0, 0, 2, 0, 0, 0, 1});
        rows(constants::kDyeOffset[1], {1, 0, 0, -1, 0, 0, 1, 0});
        rows(constants::kDyeSlope[1], {0, 1, 0, 2, 0, 0, 0, 1});
        data.constants.push_back({constants::kDyeKinks, {0.5f, 0.5f, 0.5f, 0.51f}, 4});
        const Vector3f grey{0.25f, 0.25f, 0.25f};
        const auto hairOf = [&] { return OwDescribeMaterial(State(0x840000), data).hair; };
        using Dyeing = OwHairDesc::Dyeing;
        CHECK(hairOf().dyeing == Dyeing::None); // no mask
        data.textures.push_back({0x0C00000000000099ull, slots::kDyeMask, 0});
        CHECK(hairOf().dyeing == Dyeing::Mask);
        const Vector3f none = OwDyedColor(hairOf(), grey, {0, 0, 0});
        CHECK(none.x == 0.25f);
        const Vector3f red = OwDyedColor(hairOf(), grey, {1, 0, 0});
        CHECK(red.x == Catch::Approx(0.5f));
        CHECK(red.y == 0.0f);
        const Vector3f yellow = OwDyedColor(hairOf(), {0.75f, 0.75f, 0.75f}, {1, 0, 0});
        CHECK(yellow.x == 1.0f);
        CHECK(yellow.y == Catch::Approx(0.5f));
        const Vector3f both = OwDyedColor(hairOf(), grey, {1, 0.5f, 0});
        CHECK(both.x == Catch::Approx(0.25f));
        CHECK(both.z == Catch::Approx(0.5f));
        data.constants.back().value[3] = 0.4f; // the first all over
        CHECK(hairOf().dyeing == Dyeing::Whole);
        CHECK(OwDyedColor(hairOf(), grey, {0, 0, 0}).x == Catch::Approx(0.5f));
    }
    SECTION("Its own occlusion, and a mask that cuts it out") {
        const Desc d = OwDescribeMaterial(
            State(0x44000), With({slots::kBaseColor, slots::kBaseAo, slots::kBaseMask}));
        CHECK(d.occlusion != 0);
        CHECK(d.occlusionUvSet == 1);
        CHECK_FALSE(d.baseAlphaIsOcclusion);
        CHECK(d.alpha == Desc::Alpha::Cutout);
        CHECK(d.opacityFrom == Desc::Opacity::Map);
        CHECK_FALSE(d.twoSided);
    }
}

TEST_CASE("A rim comes apart into a flat part and an edge", "[ow]") {
    for (const f32 power : {0.1f, 0.6f, 2.0f, 5.0f}) {
        INFO("power " << power);
        const OwRimParts parts = OwRimPartsOf(power);
        f64 weight = 0.0, mean = 0.0, apart = 0.0, tilt = 0.0;
        for (u32 i = 0; i < 4000; ++i) {
            const f64 c = (i + 0.5) / 4000.0, area = 2.0 * c;
            const f64 rim = 1.0 - std::pow(c, power), edge = (1.0 - c) * (1.0 - c);
            const f64 off = parts.flat + parts.edge * edge - rim;
            weight += area, mean += area * rim, apart += area * off, tilt += area * off * edge;
        }
        CHECK(parts.mean == Catch::Approx(mean / weight).margin(1e-3));
        // Nearest in least squares: what is off is off to neither side of either part.
        CHECK(std::fabs(apart / weight) < 1e-3);
        CHECK(std::fabs(tilt / weight) < 1e-3);
        CHECK(parts.flat >= 0.0f);
    }
    CHECK(OwRimPartsOf(0.0f).mean == 0.0f);
}

TEST_CASE("Light is gathered from a cube as the surface faces it", "[ow]") {
    // Red everywhere, green from above, blue from ahead: the game's Z, looked up
    // negated, is the renderer's X.
    auto cube = ::whiteout::textures::Texture::createCube(
        ::whiteout::textures::PixelFormat::RGBA32F, 16, 1);
    for (u32 face = 0; face < 6; ++face) {
        const auto texels = cube.mipData(0, face);
        auto* light = reinterpret_cast<f32*>(texels.data());
        for (usize i = 0; i < texels.size() / 16; ++i) {
            light[i * 4 + 0] = 0.5f;
            light[i * 4 + 1] = face == 2 ? 1.0f : 0.0f;
            light[i * 4 + 2] = face == 5 ? 1.0f : 0.0f;
            light[i * 4 + 3] = 1.0f;
        }
    }
    const auto gathered = OwEnvironment::Gather(cube);
    const Vector3f up = gathered.Toward({0, 0, 1}), down = gathered.Toward({0, 0, -1});
    const Vector3f ahead = gathered.Toward({1, 0, 0}), left = gathered.Toward({0, 1, 0});
    CHECK(up.x == Catch::Approx(0.5f).margin(1e-3));
    CHECK(left.x == Catch::Approx(0.5f).margin(1e-3));
    // A cube's face is 0.55 of what a surface that looks at it sees.
    CHECK(up.y == Catch::Approx(0.554f).margin(0.06f));
    CHECK(down.y >= 0.0f);
    CHECK(down.y < 0.05f);
    CHECK(ahead.z == Catch::Approx(up.y).margin(1e-3));
    CHECK(ahead.y == Catch::Approx(left.y).margin(1e-3));

    const auto plain = OwEnvironment::OverGround({1, 1, 1}, {0.2f, 0.2f, 0.2f});
    CHECK(plain.Toward({0, 0, 1}).x == Catch::Approx(1.0f).margin(0.11f));
    CHECK(plain.Toward({0, 0, -1}).x == Catch::Approx(0.2f).margin(0.11f));
    CHECK(plain.Toward({1, 0, 0}).x == Catch::Approx(0.6f).margin(0.06f));
    CHECK(plain.Luminance() == Catch::Approx(0.6f));

    // All of it from one direction: four times the mean, and nothing behind.
    const OwEnvironment::Irradiance sun{{Vector4f{0, 0, 2, 2}, {0, 0, 2, 2}, {0, 0, 2, 2}}};
    CHECK(sun.Toward({0, 0, 1}).y == Catch::Approx(8.0f));
    CHECK(sun.Toward({0, 0, -1}).y == Catch::Approx(0.0f).margin(1e-4));
}

TEST_CASE("Overwatch's tone curve is undone where a colour has to come out as it is", "[ow]") {
    rc::DisplayCurve curve;
    curve.kind = rc::DisplayCurve::Kind::Ow;
    curve.exposure = 1.25f;
    for (const f32 white : {2.0f, 2.5f, 11.0f}) {
        curve.filmic.white = white;
        CHECK(curve.filmic.Display(0.0f) == Catch::Approx(0.0f).margin(1e-3));
        CHECK(curve.filmic.Display(white) == Catch::Approx(1.0f));
        for (const f32 shown : {0.0f, 0.05f, 0.18f, 0.5f, 0.9f, 1.0f}) {
            f32 rgb[3] = {shown, shown * 0.5f, shown * 0.25f};
            const f32 want[3] = {rgb[0], rgb[1], rgb[2]};
            rc::HdrClearColorFor(curve, rgb);
            for (int k = 0; k < 3; ++k)
                CHECK(curve.filmic.Display(rgb[k] * curve.exposure) ==
                      Catch::Approx(want[k]).margin(2e-3));
        }
    }
    f32 mark[3] = {1.0f, 0.5f, 0.0f};
    rc::HdrMarkColorFor(curve, mark);
    CHECK(mark[0] * curve.exposure <= 1.001f);
    CHECK(mark[0] > mark[1]);
    CHECK(mark[2] == Catch::Approx(0.0f).margin(1e-3));
}

TEST_CASE("A submesh with too many bones is drawn in parts that pose alike", "[ow]") {
    constexpr u32 kBones = 300;
    OwModelAdapter adapter(Strip(kBones), {});
    REQUIRE(adapter.Geosets().size() == 2);

    // Every triangle once, in order, and no part past what a draw takes.
    const auto weights = adapter.GetSkinWeights();
    const auto meshes = adapter.GetMeshes();
    usize triangles = 0;
    for (usize g = 0; g < meshes.size(); ++g) {
        std::set<i32> nodes;
        for (const rm::VertexInfluence& v : weights[g].influences) {
            f32 total = 0.0f;
            for (int lane = 0; lane < 4; ++lane) {
                nodes.insert(v.boneIdx[lane]);
                total += v.weight[lane];
            }
            CHECK_THAT(total, WithinAbs(1.0, 1e-5));
        }
        CHECK(nodes.size() <= 256);
        triangles += meshes[g].indices.size() / 3;
    }
    CHECK(triangles == kBones * 2);

    // At rest a vertex is drawn where it is stored, turned to face +X.
    const rm::SkeletonData skeleton = adapter.GetSkeleton();
    REQUIRE(skeleton.nodeCount == static_cast<i32>(kBones + 1));
    const rm::FrameState pose = adapter.Evaluate(PoseRequest{});
    const owm::Model source = Strip(kBones);
    for (usize g = 0; g < meshes.size(); ++g) {
        const auto vertices = VerticesOf(meshes[g]);
        const auto& geoset = adapter.Geosets()[g];
        for (usize v = 0; v < vertices.size(); ++v) {
            const usize node = static_cast<usize>(weights[g].influences[v].boneIdx[0]);
            const Matrix44f palette =
                skeleton.inverseBindMatrices[node] * pose.boneWorldMatrices[node];
            const Vector3f at = Transformed(palette, vertices[v].position);
            const Vector3f& stored = source.submeshes[0].positions[geoset.vertices[v]];
            if (std::fabs(at.x - stored.z) + std::fabs(at.y - stored.x) +
                    std::fabs(at.z - stored.y) >
                1e-3f)
                FAIL("geoset " << g << " vertex " << v << " is not at its bind");
        }
    }
}

TEST_CASE("A submesh its look leaves out is not drawn", "[ow]") {
    owm::Model model = Strip(2);
    model.submeshes.push_back(model.submeshes[0]);
    model.submeshes[1].material = 1;
    OwModelAdapter::Surface shown, hidden;
    hidden.drawn = false;
    CHECK(OwModelAdapter(model, {shown, hidden}).Geosets().size() == 1);
    CHECK(OwModelAdapter(model, {shown, shown}).Geosets().size() == 2);
    // A model of nothing but such parts is still a model to see.
    CHECK(OwModelAdapter(model, {hidden, hidden}).Geosets().size() == 2);
}

TEST_CASE("A submesh is drawn while every part it belongs to is shown", "[ow]") {
    // A hat, the hair for under it and the hair without one.
    constexpr u32 kHat = 0x1000019D, kUnder = 0xBA, kFull = 0xA0, kUnused = 7;
    OwPiece body;
    body.model = Strip(3);
    owm::Submesh& mesh = body.model.submeshes[0];
    body.model.partIds = {kFull, kUnused, kUnder, kHat};
    body.model.submeshes.resize(4, mesh);
    body.model.submeshes[1].parts = 0b1000;
    body.model.submeshes[2].parts = 0b1100;
    body.model.submeshes[3].parts = 0b1001;
    const auto hidden = [](const OwModelAdapter& adapter) {
        return adapter.Evaluate(PoseRequest{}).geosetHidden;
    };
    const auto open = [&](std::optional<std::vector<u32>> shown) {
        OwAssembly assembly;
        assembly.pieces.push_back(body);
        assembly.pieces[0].shownParts = std::move(shown);
        return OwModelAdapter(std::move(assembly));
    };
    OwModelAdapter adapter = open(std::vector<u32>{kUnder, kHat, 0x1234});
    CHECK(hidden(adapter) == std::vector<u8>{0, 0, 0, 1});
    // The whole of it, then what the mesh uses in the model's order.
    REQUIRE(adapter.Parts().size() == 4);
    CHECK_FALSE(adapter.Parts()[0].id.has_value());
    CHECK(adapter.Parts()[1].id == kFull);
    CHECK_FALSE(adapter.Parts()[1].shown);
    CHECK(adapter.Parts()[2].id == kUnder);
    adapter.SetPartShown(1, true);
    CHECK(hidden(adapter).empty());
    adapter.SetPartShown(3, false);
    CHECK(hidden(adapter) == std::vector<u8>{0, 1, 1, 1});

    OwModelAdapter bare = open(std::nullopt), none = open(std::vector<u32>{});
    CHECK(hidden(bare).empty());
    CHECK(hidden(none) == std::vector<u8>{0, 1, 1, 1});
}

TEST_CASE("What a model carries hangs where it is put, and can be hidden", "[ow]") {
    OwAssembly assembly;
    assembly.pieces.resize(2);
    assembly.pieces[0].model = Strip(3);
    OwPiece& carried = assembly.pieces[1];
    carried.model = Strip(1);
    carried.bone = 2;
    carried.place.translation = {0.0f, 5.0f, 0.0f};
    OwModelAdapter adapter(std::move(assembly));

    REQUIRE(adapter.GetSkeleton().nodeCount == 6); // basis, 3 bones, the place, its bone
    REQUIRE(adapter.FirstNode(1) == 5);
    const auto posed = adapter.Evaluate(PoseRequest{}).boneWorldMatrices;
    CHECK(posed[5].data[3][1] == Catch::Approx(2.0f));
    CHECK(posed[5].data[3][2] == Catch::Approx(5.0f));
    // Its vertices are where that puts them.
    const auto meshes = adapter.GetMeshes();
    REQUIRE(meshes.size() == 2);
    CHECK(VerticesOf(meshes[1])[0].position.z == Catch::Approx(5.0f));

    REQUIRE(adapter.Parts().size() == 2);
    CHECK(adapter.Evaluate(PoseRequest{}).geosetHidden.empty());
    const f32 top = adapter.GetBounds().max.z;
    adapter.SetPartShown(1, false);
    CHECK(adapter.Evaluate(PoseRequest{}).geosetHidden == std::vector<u8>{0, 1});
    CHECK(top == Catch::Approx(6.0f));
    CHECK(adapter.GetBounds().max.z == Catch::Approx(1.0f));
}

TEST_CASE("A cloth bone goes where the bones that hold it go", "[ow]") {
    // Without a clip a model is posed by its bones' local places, so a local
    // place away from the bind moves the bone.
    owm::Model model = Strip(2);
    auto& bones = model.skeleton.bones;
    bones.clear();
    for (const f32 x : {0.0f, 1.0f, 2.0f, 1.5f}) {
        owm::Bone bone;
        bone.parent = bones.empty() ? -1 : 0;
        bone.world.translation = bone.local.translation = {x, 0.0f, 0.0f};
        bones.push_back(bone);
    }
    bones[1].local.translation.y = 4.0f;
    bones[3].cloth = true;
    bones[3].hold.bones = {1, 2, 0, 0};
    bones[3].hold.weights = {0.75f, 0.25f, 0.0f, 0.0f};

    const OwModelAdapter adapter(model, {});
    const auto posed = adapter.Evaluate(PoseRequest{}).boneWorldMatrices;
    REQUIRE(posed.size() == 5);
    // Y up in the file is Z up here.
    CHECK(posed[2].data[3][2] == Catch::Approx(4.0f));
    CHECK(posed[4].data[3][2] == Catch::Approx(3.0f));
    CHECK(std::fabs(posed[3].data[3][2]) < 1e-5f);
}

TEST_CASE("The cache starts again when its provider comes to another game", "[ow]") {
    // The viewer has one provider and changes its game in place.
    const std::string nowhere = "Z:/no-such-folder";
    FileContentProvider reader;
    reader.SetGame(ProductId::Overwatch);
    reader.SetInstallPath(nowhere + "/one");
    OwAssetCache cache{&reader};
    cache.AdoptCatalog(nullptr);
    cache.SetContentProvider(&reader);
    CHECK(cache.CatalogTried());

    reader.SetInstallPath(nowhere + "/two");
    cache.SetContentProvider(&reader);
    CHECK_FALSE(cache.CatalogTried());

    cache.AdoptCatalog(nullptr);
    reader.SetGame(ProductId::Wc3);
    cache.SetContentProvider(&reader);
    CHECK_FALSE(cache.CatalogTried());
}

namespace {

// An open install, or a skipped test.
struct Install {
    FileContentProvider reader;
    OwAssetCache cache{&reader};

    Install() {
        const char* named = std::getenv("WHITEOUT_CASC_OW");
        const std::string root = named && *named ? named : reader.GamePath(ProductId::Overwatch);
        if (root.empty())
            SKIP("no Overwatch install found");
        reader.SetGame(ProductId::Overwatch);
        reader.SetInstallPath(root);
    }

    std::shared_ptr<OwModelAdapter> Open(owm::Guid guid) {
        const std::string path = OwAssetPath(guid);
        const auto bytes = reader.ReadFile(path);
        REQUIRE(bytes);
        return OwModelAdapter::Load(ContentRef::FromPath(path), *bytes, cache);
    }
};

struct Facts {
    usize triangles = 0;
    usize outward = 0, inward = 0; ///< Triangles wound with their normals, and against.
    usize along = 0,
          against = 0; ///< Bitangents, tangent.w * cross(N, T), along dP/dv, and against.
};

Facts Measure(OwModelAdapter& adapter) {
    Facts facts;
    for (const rm::MeshData& mesh : adapter.GetMeshes()) {
        const auto v = VerticesOf(mesh);
        for (usize i = 0; i + 3 <= mesh.indices.size(); i += 3) {
            const BakedVertex &a = v[mesh.indices[i]], &b = v[mesh.indices[i + 1]],
                              &c = v[mesh.indices[i + 2]];
            ++facts.triangles;
            const Vector3f e1 = Minus(b.position, a.position), e2 = Minus(c.position, a.position);
            (Dot(Cross(e1, e2), a.normal) > 0.0f ? facts.outward : facts.inward)++;
            const f32 du1 = b.uv.x - a.uv.x, dv1 = b.uv.y - a.uv.y;
            const f32 du2 = c.uv.x - a.uv.x, dv2 = c.uv.y - a.uv.y;
            const f32 det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-12f)
                continue;
            const Vector3f dPdv{(e2.x * du1 - e1.x * du2) / det, (e2.y * du1 - e1.y * du2) / det,
                                (e2.z * du1 - e1.z * du2) / det};
            const Vector3f t{a.tangent.x, a.tangent.y, a.tangent.z};
            (Dot(Cross(a.normal, t), dPdv) * a.tangent.w > 0.0f ? facts.along : facts.against)++;
        }
    }
    return facts;
}

} // namespace

TEST_CASE("Overwatch's catalog is kept until the install changes", "[ow][install]") {
    Install install;
    const TempFile file("ow_catalog_install_test.bin");
    REQUIRE_FALSE(install.reader.InstallStamp().empty());
    REQUIRE(install.reader.OpenStorages()); // the times printed are the catalog's
    const auto read = OwCatalog::Read(install.reader, nullptr, file.path);
    REQUIRE(read);
    const auto kept = OwCatalog::Load(file.path, install.reader.InstallStamp());
    REQUIRE(kept);
    CHECK(kept->UseCount() == read->UseCount());
    CHECK(kept->LookCount() == read->LookCount());
    REQUIRE(kept->HeroName(kTracer));
    CHECK(*kept->HeroName(kTracer) == *read->HeroName(kTracer));
    REQUIRE_FALSE(kept->UsesOf(kTracerModel).empty());
    CHECK(kept->UsesOf(kTracerModel).size() == read->UsesOf(kTracerModel).size());
    CHECK(kept->LookFor(kTracerModel, {}) == read->LookFor(kTracerModel, {}));
}

TEST_CASE("Overwatch models stand in the light of one of its maps", "[ow][install]") {
    Install install;
    const OwEnvironment around = OwReadEnvironment(&install.reader);
    REQUIRE_FALSE(around.reflections.empty());
    CHECK(around.roughestMip == 6.0f);
    CHECK(around.sun.x > around.sun.z); // a warm one
    // Outdoors by day: brighter from above than from below, and bluer.
    const Vector3f up = around.irradiance.Toward({0, 0, 1});
    const Vector3f down = around.irradiance.Toward({0, 0, -1});
    std::printf("[ow] the sun %.2f %.2f %.2f, from above %.3f %.3f %.3f, from below %.3f %.3f %.3f\n",
                around.sun.x, around.sun.y, around.sun.z, up.x, up.y, up.z, down.x, down.y, down.z);
    CHECK(up.y > down.y);
    CHECK(up.z / up.x > down.z / down.x);

    // Nothing to read is the plain light, not the dark.
    const OwEnvironment plain = OwReadEnvironment(nullptr);
    CHECK(plain.reflections.empty());
    CHECK(plain.sun.x > 0.0f);
    CHECK(plain.irradiance.Toward({1, 0, 0}).x > 0.0f);
}

TEST_CASE("Overwatch heroes open in the renderer's space", "[ow][install]") {
    Install install;
    for (const owm::Guid hero : {kTracer, kReinhardt}) {
        const auto adapter = install.Open(hero);
        REQUIRE(adapter);
        // Reinhardt's hammer is longer than he is.
        for (usize part = 0; part < adapter->Parts().size(); ++part)
            if (adapter->Parts()[part].piece != 0)
                adapter->SetPartShown(part, false);
        const Facts facts = Measure(*adapter);
        const ModelBounds bounds = adapter->GetBounds();
        std::printf("[ow] %llx: %zu geosets, %zu triangles, wound outward %zu inward %zu, "
                    "bitangent along dP/dv %zu "
                    "against %zu, bounds (%.2f %.2f %.2f)-(%.2f %.2f %.2f), %zu clips, rest %d\n",
                    static_cast<unsigned long long>(hero), adapter->Geosets().size(),
                    facts.triangles, facts.outward, facts.inward, facts.along, facts.against,
                    bounds.min.x, bounds.min.y, bounds.min.z, bounds.max.x, bounds.max.y,
                    bounds.max.z, adapter->GetSequences().size(), adapter->RestSequence());
        CHECK(facts.outward > 20 * facts.inward);
        // Up is +Z: feet on the ground, and taller than it is deep.
        CHECK_THAT(bounds.min.z, WithinAbs(0.0, 0.1));
        CHECK(bounds.max.z > 1.5f);
        CHECK(bounds.max.z > bounds.max.x - bounds.min.x);

        // At rest the palette is the identity.
        const rm::SkeletonData skeleton = adapter->GetSkeleton();
        const rm::FrameState pose = adapter->Evaluate(PoseRequest{});
        f32 worst = 0.0f;
        for (usize n = 0; n < pose.boneWorldMatrices.size(); ++n) {
            const Matrix44f p = skeleton.inverseBindMatrices[n] * pose.boneWorldMatrices[n];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    worst = std::max(worst, std::fabs(p.data[r][c] - (r == c ? 1.0f : 0.0f)));
        }
        CHECK(worst < 1e-2f);

        // A surface a geoset, and one more for the soft edges of each with strands.
        namespace ows = ::whiteout::flakes::renderer::profiles::overwatch;
        const auto table = ows::BuildOwSurfaceTable(*adapter);
        const u32 geosets = static_cast<u32>(adapter->Geosets().size());
        u32 strands = 0;
        for (u32 g = 0; g < geosets; ++g) {
            const ows::OwSurface& solid = *table->Surface(g);
            CHECK_FALSE(solid.soft);
            const bool hair = solid.desc.alpha == OwSurfaceDesc::Alpha::Strands;
            CHECK((solid.softOver != 0) == hair);
            if (!hair)
                continue;
            ++strands;
            const ows::OwSurface* soft = table->Surface(solid.softOver);
            REQUIRE(soft);
            CHECK(solid.softOver >= geosets);
            CHECK(soft->soft);
            CHECK(soft->baseColor == solid.baseColor);
            CHECK(soft->blend == rc::BlendClass::Transparent);
        }
        CHECK(table->Count() == geosets + strands);
        CHECK((hero != kTracer || strands != 0));
    }
}

// Which way the green of a normal map points, from the maps alone. The slopes of
// a surface come from one height, so how the U slope changes along V is how the V
// slope changes along U; with the green turned round, it is the negative.
TEST_CASE("Overwatch bitangents run with the green of the normal maps", "[ow][install]") {
    Install install;
    const auto adapter = install.Open(kTracer);
    REQUIRE(adapter);
    const auto textures = adapter->GetTextures();
    std::set<i32> normals;
    for (usize g = 0; g < adapter->Geosets().size(); ++g)
        if (adapter->SurfaceOf(g).desc.kind == Desc::Kind::Standard &&
            adapter->MapsOf(g).normal >= 0)
            normals.insert(adapter->MapsOf(g).normal);
    REQUIRE_FALSE(normals.empty());

    f64 together = 0.0, apart = 0.0;
    for (const i32 index : normals) {
        const auto bundle =
            OwReadTexture(install.reader, textures[static_cast<usize>(index)].sharedKey);
        REQUIRE(bundle);
        const auto packed = OwDecodeTexture(*bundle);
        REQUIRE(packed);
        const auto texture = packed->copyAsFormat(::whiteout::textures::PixelFormat::RGBA8);
        const auto pixels = texture.mipData(0);
        const usize width = texture.width(), height = texture.height();
        const auto slope = [&](usize x, usize y, int channel) {
            const u8* p = pixels.data() + (y * width + x) * 4;
            const f64 nx = p[0] / 127.5 - 1.0, ny = p[1] / 127.5 - 1.0;
            const f64 nz = std::sqrt(std::max(0.05, 1.0 - nx * nx - ny * ny));
            return (channel == 0 ? nx : ny) / nz;
        };
        for (usize y = 1; y + 1 < height; y += 2)
            for (usize x = 1; x + 1 < width; x += 2) {
                const f64 product = (slope(x, y + 1, 0) - slope(x, y - 1, 0)) *
                                    (slope(x + 1, y, 1) - slope(x - 1, y, 1));
                (product > 0.0 ? together : apart) += std::fabs(product);
            }
    }
    const Facts facts = Measure(*adapter);
    std::printf("[ow] normal maps: green along +V %.1f, along -V %.1f; bitangent along +V %zu, "
                "along -V %zu\n",
                together, apart, facts.along, facts.against);
    CHECK(std::max(together, apart) > 1.3 * std::min(together, apart));
    CHECK((together > apart) == (facts.along > facts.against));
}

TEST_CASE("Overwatch clips pose a hero without tearing it", "[ow][install]") {
    Install install;
    for (const owm::Guid hero : {kTracer, kReinhardt}) {
        const auto adapter = install.Open(hero);
        REQUIRE(adapter);
        const OwAnimation* animation = adapter->Animation();
        REQUIRE(animation);
        const auto sequences = adapter->GetSequences();
        CHECK(sequences.size() == animation->Sequences().size());
        CHECK(sequences.size() > 50);
        REQUIRE(adapter->RestSequence() >= 0);
        CHECK(animation->Sequences()[static_cast<usize>(adapter->RestSequence())].group ==
              OwAnimation::Group::FullBody);

        const ModelBounds rest = adapter->GetBounds();
        const f32 size =
            std::max({rest.max.x - rest.min.x, rest.max.y - rest.min.y, rest.max.z - rest.min.z});
        std::map<OwAnimation::Group, usize> groups;
        usize steps = 0, jumps = 0, wide = 0;
        std::vector<owm::BoneTransform> before, now;
        for (usize s = 0; s < sequences.size(); ++s) {
            const OwAnimation::Sequence& sequence = animation->Sequences()[s];
            ++groups[sequence.group];
            const f32 frames = static_cast<f32>(sequence.info.frameCount);
            before.clear();
            // A long clip by a stretch of its frames, all of them neighbours.
            for (f32 frame = 0.0f; frame <= std::min(frames, 40.0f); frame += 1.0f) {
                const ClipRef play{
                    .sequence = static_cast<i32>(s),
                    .timeMs = static_cast<i32>(frame * 1000.0f / sequence.info.framesPerSecond)};
                REQUIRE(animation->Pose(std::span<const ClipRef>(&play, 1), now));
                bool finite = true;
                for (usize b = 0; b < now.size(); ++b) {
                    const Quaternion& q = now[b].rotation;
                    finite = finite && std::isfinite(q.x + q.y + q.z + q.w + now[b].translation.x +
                                                     now[b].translation.y + now[b].translation.z +
                                                     now[b].scale.x);
                    if (!before.empty()) {
                        const Quaternion& p = before[b].rotation;
                        ++steps;
                        // Past a third of a turn in one frame: a key read wrong
                        // lands anywhere.
                        jumps += std::fabs(q.x * p.x + q.y * p.y + q.z * p.z + q.w * p.w) < 0.5f;
                    }
                }
                if (!finite)
                    FAIL("clip " << sequences[s].name << " is not finite at frame " << frame);
                before = now;
            }
            if (sequence.group == OwAnimation::Group::FullBody) {
                const ModelBounds posed = adapter->GetFramingBounds(static_cast<i32>(s));
                const f32 span = std::max({posed.max.x - posed.min.x, posed.max.y - posed.min.y,
                                           posed.max.z - posed.min.z});
                if (span > 3.0f * size)
                    ++wide;
            }
        }
        std::printf("[ow] %llx: %zu full-body, %zu partial, %zu additive clips; %zu past three "
                    "times the model's "
                    "size; %zu jumps in %zu bone steps\n",
                    static_cast<unsigned long long>(hero), groups[OwAnimation::Group::FullBody],
                    groups[OwAnimation::Group::Partial], groups[OwAnimation::Group::Additive], wide,
                    jumps, steps);
        // Short clips, and joints of one axis that pass their end, do turn that far.
        CHECK(jumps * 1000 <= steps);
        CHECK(wide * 20 <= groups[OwAnimation::Group::FullBody]);
    }
}

TEST_CASE("Overwatch props are held or put away, never left at the origin", "[ow][install]") {
    // Kiriko and Lifeweaver, whose props are parts of their own models.
    Install install;
    for (const owm::Guid hero : {0x02E0000000000231ull, 0x02E0000000000291ull}) {
        const auto adapter = install.Open(hero);
        REQUIRE(adapter);
        REQUIRE(adapter->Parts().size() > 1);
        const auto weights = adapter->GetSkinWeights();
        const auto binds = adapter->GetSkeleton().inverseBindMatrices;
        std::set<i32> props, body;
        for (usize g = 0; g < weights.size(); ++g) {
            const auto& geoset = adapter->Geosets()[g];
            const bool prop = adapter->Pieces()[geoset.piece].model.submeshes[geoset.submesh].prop();
            for (const rm::VertexInfluence& v : weights[g].influences)
                for (int lane = 0; lane < 4; ++lane)
                    if (v.weight[lane] > 0.0f)
                        (prop ? props : body).insert(v.boneIdx[lane]);
        }
        const auto gone = [](const Matrix44f& m) {
            return m.data[0][0] == 0.0f && m.data[0][1] == 0.0f && m.data[0][2] == 0.0f;
        };
        const auto sequences = adapter->Animation()->Sequences();
        usize away = 0, held = 0, left = 0, inIdle = 0;
        for (usize s = 0; s < sequences.size(); ++s) {
            if (sequences[s].group != OwAnimation::Group::FullBody)
                continue;
            const ClipRef play{.sequence = static_cast<i32>(s),
                               .timeMs = static_cast<i32>(sequences[s].info.duration * 500.0f)};
            PoseRequest req;
            req.clips = std::span<const ClipRef>(&play, 1);
            const auto pose = adapter->Evaluate(req).boneWorldMatrices;
            for (const i32 node : props) {
                if (body.contains(node))
                    continue;
                const usize n = static_cast<usize>(node);
                if (gone(pose[n])) {
                    ++away;
                    continue;
                }
                ++held;
                inIdle += play.sequence == adapter->RestSequence();
                const Matrix44f moved = binds[n] * pose[n];
                f32 off = 0.0f;
                for (int r = 0; r < 4; ++r)
                    for (int c = 0; c < 3; ++c)
                        off = std::max(off, std::fabs(moved.data[r][c] - (r == c ? 1.0f : 0.0f)));
                left += off < 0.01f;
            }
            for (const i32 node : body)
                if (gone(pose[static_cast<usize>(node)]) && !props.contains(node))
                    ++left;
        }
        std::printf("[ow] %llx: prop bones held %zu, put away %zu, left at the origin %zu; %zu in "
                    "its idle\n",
                    static_cast<unsigned long long>(hero), held, away, left, inIdle);
        CHECK(inIdle > 0);
        CHECK(away > 0);
        CHECK(held > away / 10);
        CHECK(left * 100 < held);
    }
}

TEST_CASE("Overwatch heroes hold their weapons, whose clips go with theirs", "[ow][install]") {
    Install install;
    for (const owm::Guid hero : {kReaper, kReinhardt}) {
        const auto adapter = install.Open(hero);
        REQUIRE(adapter);
        const auto pieces = adapter->Pieces();
        REQUIRE(pieces.size() > 1);
        const auto rest = adapter->Evaluate(PoseRequest{}).boneWorldMatrices;
        const auto sequences = adapter->Animation()->Sequences();
        usize shown = 0, commanded = 0, moving = 0;
        for (usize p = 1; p < pieces.size(); ++p) {
            shown += pieces[p].shown;
            if (!pieces[p].animation)
                continue;
            const usize first = static_cast<usize>(adapter->FirstNode(p));
            const usize bones = pieces[p].model.skeleton.bones.size();
            for (usize s = 0; s < sequences.size(); ++s) {
                const auto& commands = sequences[s].commands;
                const auto command = std::find_if(commands.begin(), commands.end(), [&](auto& c) {
                    return c.child == pieces[p].identifier;
                });
                if (command == commands.end())
                    continue;
                ++commanded;
                // Its bones against the node it hangs on, which the body moves.
                const f32 late = (command->start + sequences[s].info.duration) * 500.0f;
                const ClipRef play{.sequence = static_cast<i32>(s),
                                   .timeMs = static_cast<i32>(late)};
                PoseRequest req;
                req.clips = std::span<const ClipRef>(&play, 1);
                const auto pose = adapter->Evaluate(req).boneWorldMatrices;
                const Matrix44f hangs = Matrix44f::inverse(pose[first - 1]);
                const Matrix44f hung = Matrix44f::inverse(rest[first - 1]);
                f32 most = 0.0f;
                for (usize n = first; n < first + bones; ++n) {
                    const Matrix44f is = pose[n] * hangs, was = rest[n] * hung;
                    for (int r = 0; r < 4; ++r)
                        for (int c = 0; c < 3; ++c)
                            most = std::max(most, std::fabs(is.data[r][c] - was.data[r][c]));
                }
                moving += most > 0.005f;
            }
        }
        std::printf("[ow] %llx: %zu pieces, %zu shown; its clips have them play %zu times, and "
                    "%zu of these move them\n",
                    static_cast<unsigned long long>(hero), pieces.size() - 1, shown, commanded,
                    moving);
        CHECK(shown > 0);
        CHECK((moving > 0) == (hero == kReaper));
    }
}

TEST_CASE("Overwatch skins play and carry what their hero does", "[ow][install]") {
    Install install;
    const auto held = [](const OwModelAdapter& adapter) {
        return std::ranges::count_if(adapter.Pieces().subspan(1), &OwPiece::shown);
    };
    const auto ana = install.Open(kAna);
    REQUIRE(ana);
    REQUIRE(ana->Animation());
    const usize clips = ana->Animation()->Sequences().size();
    REQUIRE(held(*ana) > 0);

    // Her body alone, the skin, and the body that skin alone has.
    for (const owm::Guid guid : {kAnaModel, kCaptainAmari, kCaptainAmariModel}) {
        CAPTURE(guid);
        const auto adapter = install.Open(guid);
        REQUIRE(adapter);
        REQUIRE(adapter->Animation());
        CHECK(adapter->Animation()->Sequences().size() == clips);
        CHECK(adapter->Animation()->Rest() >= 0);
        CHECK(held(*adapter) == held(*ana));
        CHECK(adapter->Pieces().size() == ana->Pieces().size());
    }
    // Two teams' skins share every model and look, and one material is another in each.
    std::vector<std::array<f32, 12>> colors;
    for (const owm::Guid guid : {kAnaInSeoul, kAnaInHouston}) {
        const OwWorn worn(install.cache.Skins().Find(guid));
        CHECK(worn.Materials() == guid);
        const auto read = install.cache.Materials(std::array{kAnaTeamMaterial}, worn);
        REQUIRE(read[0]);
        const auto* color = read[0]->data.constant(0x82A209EE);
        REQUIRE(color);
        colors.push_back(color->value);
    }
    CHECK(colors[0] != colors[1]);
}

TEST_CASE("An Overwatch hero idles as in the menus, with its weapon in hand", "[ow][install]") {
    Install install;
    struct Idle {
        owm::Guid hero;
        u64 clip;
    };
    for (const Idle& idle : {Idle{kTracer, 0x3A99}, Idle{kReinhardt, 0x3A73}, Idle{kAna, 0x3C3B}}) {
        CAPTURE(idle.hero);
        const auto adapter = install.Open(idle.hero);
        REQUIRE(adapter);
        REQUIRE(adapter->Animation());
        const i32 rest = adapter->Animation()->Rest();
        REQUIRE(rest >= 0);
        CHECK(owm::assetIndex(
                  adapter->Animation()->Sequences()[static_cast<usize>(rest)].guid) == idle.clip);
        const ClipRef play{.sequence = rest, .timeMs = 500};
        PoseRequest req;
        req.clips = std::span<const ClipRef>(&play, 1);
        const auto pose = adapter->Evaluate(req).boneWorldMatrices;
        f32 highest = 0.0f; // of what hangs at a hardpoint, in metres
        for (usize p = 1; p < adapter->Pieces().size(); ++p)
            if (adapter->Pieces()[p].shown)
                highest = std::max(highest,
                                   pose[static_cast<usize>(adapter->FirstNode(p)) - 1].data[3][2]);
        CHECK(highest > 0.5f);
    }
}

TEST_CASE("D.Va's mech stands behind her where a clip puts it", "[ow][install]") {
    Install install;
    const auto adapter = install.Open(kDVa);
    REQUIRE(adapter);
    REQUIRE(adapter->Animation());
    // In a match it is an entity of its own; only the menus have her carry it.
    const auto mechOf = [](const OwModelAdapter& from) {
        const auto pieces = from.Pieces();
        return static_cast<usize>(std::ranges::find_if(pieces, &OwPiece::beside) -
                                  pieces.begin());
    };
    REQUIRE(mechOf(*adapter) < adapter->Pieces().size());
    const OwPiece& mech = adapter->Pieces()[mechOf(*adapter)];
    CHECK(mech.shown);
    CHECK(mech.model.skeleton.bones.size() > 200);
    REQUIRE(mech.animation);
    const ClipRef idle{.sequence = adapter->Animation()->Rest(), .timeMs = 500};
    REQUIRE(idle.sequence >= 0);
    // Not the one of the menus' set, which is the mech's with her inside it.
    CHECK(owm::assetIndex(adapter->Animation()
                              ->Sequences()[static_cast<usize>(idle.sequence)]
                              .guid) == 0xBD93);
    const ClipRef its = adapter->Animation()->PlayOf(mech.identifier, *mech.animation, idle);
    CHECK(its.sequence >= 0);

    // A skin whose idle does not place it, and what she does on foot, are without it.
    const auto drawn = [&](const OwModelAdapter& from, i32 sequence) {
        const usize node = static_cast<usize>(from.FirstNode(mechOf(from)));
        const ClipRef play{.sequence = sequence, .timeMs = 500};
        PoseRequest req;
        req.clips = std::span<const ClipRef>(&play, 1);
        const auto pose = from.Evaluate(req).boneWorldMatrices;
        return std::fabs(pose[node].data[0][0]) + std::fabs(pose[node].data[0][1]) +
                   std::fabs(pose[node].data[0][2]) >
               0.5f;
    };
    CHECK(drawn(*adapter, idle.sequence));
    usize with = 0;
    const usize clips = adapter->Animation()->Sequences().size();
    for (usize s = 0; s < clips; ++s)
        with += drawn(*adapter, static_cast<i32>(s));
    CHECK(with > 0);
    CHECK(with < clips / 2);
    const auto cat = install.Open(kBlackCat);
    REQUIRE(cat);
    REQUIRE(mechOf(*cat) < cat->Pieces().size());
    CHECK_FALSE(drawn(*cat, cat->Animation()->Rest()));
}

TEST_CASE("Overwatch cloth hangs from its hero and settles", "[ow][install]") {
    Install install;
    const auto adapter = install.Open(kMercy);
    REQUIRE(adapter);
    ::whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter->CreatePoseStages(stages);
    const bool any = std::any_of(adapter->Pieces().begin(), adapter->Pieces().end(),
                                 [](const OwPiece& piece) { return !piece.model.cloths.empty(); });
    if (!any || stages.empty())
        SKIP("no cloth, or a build without physics");
    const auto parents = adapter->GetSkeleton().nodeParents;
    const ClipRef play{.sequence = adapter->RestSequence(), .timeMs = 0};
    PoseRequest req;
    req.clips = std::span<const ClipRef>(&play, 1);
    const rm::FrameState posed = adapter->Evaluate(req);
    ::whiteout::flakes::renderer::animation::PoseStageContext context;
    context.nodeParents = parents;
    context.frameDtMs = 16;
    rm::FrameState before, now;
    f32 moved = 0.0f, last = 0.0f;
    for (int frame = 0; frame < 300; ++frame) {
        now = posed;
        for (const auto& stage : stages)
            stage->Run(now, context);
        moved = last = 0.0f;
        for (usize n = 0; n < now.boneWorldMatrices.size(); ++n)
            for (int c = 0; c < 3; ++c) {
                const f32 at = now.boneWorldMatrices[n].data[3][c];
                REQUIRE(std::isfinite(at));
                moved = std::max(moved, std::fabs(at - posed.boneWorldMatrices[n].data[3][c]));
                if (frame > 0)
                    last = std::max(last,
                                    std::fabs(at - before.boneWorldMatrices[n].data[3][c]));
            }
        before = now;
    }
    // Threads that keep their length: no particle went its own way.
    f32 stretched = 0.0f;
    const auto cloths = std::span(adapter->Pieces()[0].model.cloths);
    for (const owm::Cloth& cloth : cloths)
        for (const owm::Cloth::Link& link : cloth.links) {
            if (link.a >= cloth.particleCount || link.b >= cloth.particleCount)
                continue;
            const u16 from = cloth.particles[link.a].drives, to = cloth.particles[link.b].drives;
            if (from == owm::Cloth::kNone || to == owm::Cloth::kNone)
                continue;
            const auto& p = now.boneWorldMatrices[1 + from].data[3];
            const auto& q = now.boneWorldMatrices[1 + to].data[3];
            const Vector3f along{p[0] - q[0], p[1] - q[1], p[2] - q[2]};
            stretched = std::max(stretched, std::sqrt(Dot(along, along)) / link.length);
        }
    std::printf("[ow] cloth: %.3f m from its hold, %.5f m in the last frame, a link stretched to "
                "%.2f\n",
                moved, last, stretched);
    CHECK(moved > 0.001f);
    CHECK(moved < 0.6f);
    CHECK(last < 0.005f);
    CHECK(stretched < 1.3f);
}
