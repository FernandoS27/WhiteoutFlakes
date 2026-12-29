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
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/file_content_provider.h"
#include "io/ow/ow_animation.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_catalog.h"
#include "io/ow/ow_clip_roles.h"
#include "io/ow/ow_environment.h"
#include "io/ow/ow_graphs.h"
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

#include <whiteout/models/ow/parser.h>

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
#include <memory>
#include <optional>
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
constexpr owm::Guid kLucio = 0x02E0000000000079ull;
constexpr owm::Guid kJunkerQueen = 0x02E0000000000236ull;
constexpr owm::Guid kReinhardt = 0x02E0000000000007ull;
constexpr owm::Guid kTracerModel = 0x0D000000000002B1ull;
constexpr owm::Guid kAna = 0x02E000000000013Bull;
constexpr owm::Guid kAnaModel = 0x0D00000000003686ull;
constexpr owm::Guid kCaptainAmari = 0x0A50000000001950ull;
constexpr owm::Guid kCaptainAmariModel = 0x0D00000000003768ull;
constexpr owm::Guid kDVa = 0x02E000000000007Aull;
constexpr owm::Guid kMech = 0x0D000000000011CEull;
constexpr owm::Guid kSkinnedMech = 0x0D00000000011317ull;
constexpr owm::Guid kBlackCat = 0x0A50000000001C3Dull; // a skin of hers
constexpr owm::Guid kAnaTeamMaterial = 0x0E0000000000BD41ull;
constexpr owm::Guid kAnaInSeoul = 0x0A50000000005111ull;
constexpr owm::Guid kAnaInHouston = 0x0A50000000004F62ull;
constexpr owm::Guid kBastion = 0x02E0000000000015ull;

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
    std::array<u8, 4> color;
};
static_assert(sizeof(BakedVertex) == 68);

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

/// What a while of simulating a pose that stands still made of it.
struct Hung {
    rm::FrameState pose;
    f32 moved = 0.0f; ///< The furthest any node is from the clip,
    f32 last = 0.0f;  ///< and that one went in the last frame, along an axis.
    f32 turned = 0.0f; ///< The most that one of a node's axes is off the clip's.
};

Hung Hang(std::span<const std::unique_ptr<::whiteout::flakes::renderer::animation::IPoseStage>> stages,
          std::span<const i32> parents, const rm::FrameState& posed, int frames) {
    ::whiteout::flakes::renderer::animation::PoseStageContext context;
    context.nodeParents = parents;
    context.frameDtMs = 16;
    Hung out;
    rm::FrameState before;
    for (int frame = 0; frame < frames; ++frame) {
        out.pose = posed;
        for (const auto& stage : stages)
            stage->Run(out.pose, context);
        out.moved = out.last = out.turned = 0.0f;
        for (usize n = 0; n < out.pose.boneWorldMatrices.size(); ++n) {
            for (int e = 0; e < 9; ++e)
                out.turned = std::max(
                    out.turned, std::fabs(out.pose.boneWorldMatrices[n].data[e / 3][e % 3] -
                                          posed.boneWorldMatrices[n].data[e / 3][e % 3]));
            for (int c = 0; c < 3; ++c) {
                const f32 at = out.pose.boneWorldMatrices[n].data[3][c];
                REQUIRE(std::isfinite(at));
                out.moved = std::max(out.moved,
                                     std::fabs(at - posed.boneWorldMatrices[n].data[3][c]));
                if (frame > 0)
                    out.last = std::max(out.last,
                                        std::fabs(at - before.boneWorldMatrices[n].data[3][c]));
            }
        }
        before = out.pose;
    }
    return out;
}

owm::MaterialData With(std::initializer_list<u32> slots) {
    owm::MaterialData data;
    owm::Guid texture = 0x0C00000000000001ull;
    for (const u32 slot : slots)
        data.textures.push_back({texture++, slot, 0});
    return data;
}

/// A material of @p source. Without a program all that it sets counts.
OwMaterial Made(u32 source, owm::MaterialData data) {
    OwMaterial out;
    out.material.shaderSource = source;
    out.data = std::move(data);
    return out;
}

/// @p material with a program that reads @p slots and, of the constants, @p pixel
/// and @p vertex.
OwMaterial Read(OwMaterial material, u32 flags, std::initializer_list<u32> slots, std::initializer_list<u32> pixel = {},
                std::initializer_list<u32> vertex = {}) {
    const auto program = std::make_shared<OwProgram>();
    program->flags = flags;
    for (const u32 slot : slots)
        program->pixel.textures.push_back({slot, 0, std::nullopt});
    for (const u32 id : pixel)
        program->pixel.buffers.resize(1), program->pixel.buffers[0].constants.push_back({id, 0, 4, 0});
    for (const u32 id : vertex)
        program->vertex.buffers.resize(1), program->vertex.buffers[0].constants.push_back({id, 0, 4, 0});
    material.program = program;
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

TEST_CASE("Several Overwatch textures make one stack", "[ow]") {
    const std::vector<owm::Guid> layers{0x0C00000000000001ull, 0x0C0000200000ABCDull};
    const std::string path = OwStackPath(layers);
    CHECK(path == "overwatch-stack/c00000000000001+c0000200000abcd.txtrs");
    CHECK(OwIsStackPath(path));
    CHECK(OwIsTexturePath(path));
    CHECK_FALSE(OwIsStackPath(OwAssetPath(layers[0])));
    CHECK_FALSE(OwIsStackPath("overwatch-stack/.txtrs"));
    CHECK_FALSE(OwIsCascPath(path));
    // A stack in a stack is none.
    const std::vector<u8> nested{'W', 'D', 'X', 'O', 'W', 'S', 'T', 'K', 1, 0, 0, 0, 12, 0, 0, 0,
                                 'W', 'D', 'X', 'O', 'W', 'S', 'T', 'K', 0, 0, 0, 0};
    CHECK(OwIsTextureBundle(nested));
    CHECK(OwIsStackBundle(nested));
    CHECK_FALSE(OwDecodeTexture(nested));
}

TEST_CASE("One Overwatch texture makes a pile or numbers", "[ow]") {
    constexpr owm::Guid kTexture = 0x0C00000000000001ull;
    const std::string pile = OwPilePath(kTexture), numbers = OwNumbersPath(kTexture);
    CHECK(pile == "overwatch-pile/c00000000000001.txtrs");
    for (const std::string& path : {pile, numbers}) {
        CHECK(OwIsMadePath(path));
        CHECK(OwIsTexturePath(path));
        CHECK_FALSE(OwIsStackPath(path));
    }
    CHECK_FALSE(OwIsMadePath(OwAssetPath(kTexture)));
    // Of one texture, and of nothing that is itself made.
    const std::vector<u8> nested{'W', 'D', 'X', 'O', 'W', 'N', 'U', 'M', 1, 0, 0, 0, 12, 0, 0, 0,
                                 'W', 'D', 'X', 'O', 'W', 'P', 'I', 'L', 0, 0, 0, 0};
    CHECK(OwIsNumbersBundle(nested));
    CHECK_FALSE(OwIsStackBundle(nested));
    CHECK_FALSE(OwDecodeTexture(nested));
}

TEST_CASE("The catalog picks the look a model is drawn with", "[ow]") {
    using Use = OwCatalog::Use;
    std::vector<Use> uses{
        {7, 30, 0, 5, 0}, {7, 20, 200, 6, 0}, {7, 25, 300, 0, 9}, {8, 40, 0, 0, 0}};
    const std::vector<OwCatalog::LookKeys> looks{
        {500, {1, 2, 3}}, {400, {1, 2}}, {300, {1, 2}}, {600, {4}}, {900, {1, 2}}};
    // A map has the model 9 with two looks, one of them mostly; and the entity 25
    // with its own and with another.
    const OwPlacedLooks placed{{{9, 700}, {3, 0}},  {{9, 800}, {40, 0}}, {{9, 600}, {0, 5}},
                               {{25, 0}, {6, 0}},   {{25, 900}, {2, 0}}, {{12, 800}, {1, 0}},
                               {{99, 0}, {500, 0}}};
    const OwCatalog catalog(uses, looks,
                            {{1, 40, "Bot", false, 20}, {kTracer, 40, "Tracer", true, 25}}, placed);

    REQUIRE(catalog.UsesOf(7).size() == 3);
    CHECK(catalog.UsesOf(7)[0].entity == 20);
    CHECK(catalog.UsesOf(9).empty());
    // What stands on the maps, the commonest first, then what only an entity or
    // an effect has.
    const auto looksOf = [&](owm::Guid model) {
        std::vector<owm::Guid> out;
        for (const OwCatalog::KnownLook& look : catalog.LooksOf(model))
            out.push_back(look.look);
        return out;
    };
    CHECK(looksOf(9) == std::vector<owm::Guid>{800, 700, 600});
    CHECK(catalog.LooksOf(9)[0].onMaps == 40);
    CHECK(looksOf(7) == std::vector<owm::Guid>{300, 900, 200});
    CHECK(looksOf(8).empty());
    // A guess has the keys, is nobody else's and lies near the looks of the
    // models around it.
    const std::vector<u64> keys{1, 2};
    CHECK(catalog.GuessLook(8, keys) == 400); // 300 and 900 are taken, 500 has a key more
    CHECK(catalog.GuessLook(8, std::vector<u64>{1, 2, 3}) == 500);
    CHECK(catalog.GuessLook(8, std::vector<u64>{1, 4, 99}) != 0); // the most of them
    CHECK(catalog.GuessLook(8, std::vector<u64>{99}) == 0);
    REQUIRE(catalog.HeroName(kTracer));
    CHECK(*catalog.HeroName(kTracer) == "Tracer");
    CHECK(catalog.HeroName(2) == nullptr);
    CHECK(catalog.HeroOf(8) == kTracer);
    CHECK(catalog.HeroOf(7) == 0);
    CHECK(catalog.EmoterOf(7) == kTracer);
    CHECK(catalog.EmoterOf(8) == 0);
}

TEST_CASE("A kept catalog answers as the one that was read", "[ow]") {
    const TempFile file("ow_catalog_test.bin");
    const std::vector<OwCatalog::LookKeys> looks{{500, {1, 2, 3}}, {400, {1, 2}}};
    const OwCatalog catalog({{7, 30, 0, 5, 0}, {7, 20, 200, 6, 9}}, looks,
                            {{kTracer, 30, "Tracer", true, 20}}, {{{9, 400}, {3, 1}}});
    CHECK_FALSE(OwCatalog::Load(file.path, "build 1"));
    REQUIRE(catalog.Save(file.path, "build 1"));

    const auto kept = OwCatalog::Load(file.path, "build 1");
    REQUIRE(kept);
    REQUIRE(kept->UsesOf(7).size() == 2);
    CHECK(kept->UsesOf(7)[0].entity == 20);
    CHECK(kept->UsesOf(7)[0].animation == 9);
    REQUIRE(kept->LooksOf(9).size() == 1);
    CHECK(kept->LooksOf(9)[0].look == 400);
    CHECK(kept->LooksOf(9)[0].onMaps == 3);
    CHECK(kept->LooksOf(9)[0].byEffects == 1);
    CHECK(kept->GuessLook(1, std::vector<u64>{1, 2}) == catalog.GuessLook(1, std::vector<u64>{1, 2}));
    REQUIRE(kept->HeroName(kTracer));
    CHECK(*kept->HeroName(kTracer) == "Tracer");
    CHECK(kept->HeroOf(7) == kTracer);
    CHECK(kept->EmoterOf(7) == kTracer);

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

    // In the skin that is asked for, or in the first where that one does not bring it.
    REQUIRE(skins.PlaceOf(kLook + 8, 20));
    CHECK(skins.PlaceOf(kLook + 8, 20)->skin->guid == 20);
    REQUIRE(skins.PlaceOf(kData + 8, 20));
    CHECK(skins.PlaceOf(kData + 8, 20)->skin->guid == 10);
    CHECK(skins.Bringing(kLook + 8) == std::vector<owm::Guid>{10, 20});
    CHECK(skins.Bringing(kLook).empty());
}

TEST_CASE("An Overwatch material is read as its shader's source reads it", "[ow]") {
    namespace slots = owm::slots;
    namespace constants = owm::constants;
    namespace sources = owm::sources;
    using Group = owm::ShaderGroup;
    const auto number = [](u32 v) { return std::bit_cast<f32>(v); };
    SECTION("A hero's surface") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kBaseNormal, slots::kPacked, slots::kBaseEmissive});
        data.constants.push_back({constants::kEmissiveScale, {12.0f}});
        const Desc d = OwDescribeMaterial(Made(sources::kHero, data));
        CHECK(d.kind == Desc::Kind::Standard);
        CHECK(d.alpha == Desc::Alpha::Opaque);
        CHECK(d.baseAlphaIsOcclusion);
        CHECK(d.texture(Desc::kBaseColor) != 0);
        CHECK(d.texture(Desc::kNormal) != 0);
        CHECK(d.texture(Desc::kPacked) != 0);
        CHECK(d.emissionIsMask);
        CHECK(d.emissionScale == 12.0f);
        CHECK(d.maps[Desc::kOcclusion].uvSet == 0);
        CHECK(d.maps[Desc::kEmission].uvSet == 0);
        data.constants.push_back({constants::kEmissiveScaleAlt, {3.0f}});
        data.constants.push_back({constants::kEmissiveUvSet, {number(2)}});
        data.constants.push_back({constants::kOcclusionUvSet, {number(3)}});
        const Desc sets = OwDescribeMaterial(Made(sources::kHero, data));
        CHECK(sets.emissionScale == 3.0f);
        CHECK(sets.maps[Desc::kEmission].uvSet == 1);
        CHECK(sets.maps[Desc::kOcclusion].uvSet == 2);
    }
    SECTION("An object's is scaled and moved, and occluded on the second set") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kBaseNormal, slots::kBaseAo, slots::kBaseMask});
        data.constants.push_back({constants::kUvScale, {2.0f, 4.0f}});
        data.constants.push_back({constants::kUvOffset, {0.25f, 0.5f}});
        OwMaterial m = Made(sources::kSurface, data);
        const Desc d = OwDescribeMaterial(m);
        CHECK(d.maps[Desc::kNormal].scale.x == 2.0f);
        CHECK(d.maps[Desc::kBaseColor].scale.y == 4.0f);
        CHECK(d.maps[Desc::kBaseColor].offset.y == 0.5f);
        CHECK(d.texture(Desc::kOcclusion) != 0);
        CHECK(d.maps[Desc::kOcclusion].uvSet == 1);
        CHECK(d.maps[Desc::kOcclusion].scale.x == 1.0f);
        CHECK_FALSE(d.baseAlphaIsOcclusion);
        CHECK(d.alpha == Desc::Alpha::Cutout);
        CHECK(d.opacityFrom == Desc::Opacity::Map);
        CHECK_FALSE(d.twoSided);
        // It is with the rest where only one set is read, or the program has it so.
        m.material.uvSets = 1;
        CHECK(OwDescribeMaterial(m).maps[Desc::kOcclusion].uvSet == 0);
        CHECK(OwDescribeMaterial(m).maps[Desc::kOcclusion].scale.x == 2.0f);
        m.material.uvSets = 2;
        m.material.shaderGroup = 0x021083ADD7CAF24Bull;
        CHECK(OwDescribeMaterial(m).maps[Desc::kOcclusion].uvSet == 0);
        // These start a tile lower, before the scale.
        const Desc tiled = OwDescribeMaterial(
            Read(m, 0, {slots::kBaseColor}, {constants::kUvScale}, {constants::kTiling}));
        CHECK(tiled.maps[Desc::kBaseColor].offset.y == -4.0f);
    }
    SECTION("What the program leaves unread does nothing") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kBaseMask, slots::kBaseEmissive, slots::kPacked});
        data.constants.push_back({constants::kUvScale, {2.0f, 4.0f}});
        const Desc d =
            OwDescribeMaterial(Read(Made(sources::kSurface, data), 0, {slots::kBaseColor, slots::kPacked}));
        CHECK(d.alpha == Desc::Alpha::Opaque);
        CHECK(d.texture(Desc::kOpacity) == 0);
        CHECK(d.texture(Desc::kEmission) == 0);
        CHECK(d.emissionScale == 0.0f);
        CHECK(d.maps[Desc::kBaseColor].scale.x == 1.0f);
        CHECK(d.texture(Desc::kPacked) == data.texture(slots::kPacked));
    }
    SECTION("The group says how it is blended") {
        const OwMaterial glow = Made(sources::kUnlit, With({slots::kUnlitColor}));
        const auto over = [&](u32 flags) { return OwDescribeMaterial(Read(glow, flags, {slots::kUnlitColor})); };
        CHECK(over(0).kind == Desc::Kind::Unlit);
        CHECK(over(0).alpha == Desc::Alpha::Opaque);
        CHECK(over(Group::kSolidLast).alpha == Desc::Alpha::Opaque);
        CHECK(over(Group::kAlpha).alpha == Desc::Alpha::Blend);
        CHECK(over(Group::kAlpha).over == Desc::Over::Alpha);
        CHECK(over(Group::kAdditive).over == Desc::Over::Add);
        CHECK(over(Group::kPremultiplied).over == Desc::Over::Premultiplied);
        CHECK(over(Group::kTwoColors).over == Desc::Over::Tint);
        CHECK(over(0).texture(Desc::kEmission) == glow.data.texture(slots::kUnlitColor));
        CHECK_FALSE(over(0).emissionIsMask);
        // A hero's fades by what only the running game knows, and is mostly there.
        const OwMaterial hero = Made(sources::kHero, With({slots::kBaseColor}));
        CHECK(OwDescribeMaterial(Read(hero, Group::kAlpha, {slots::kBaseColor})).alpha == Desc::Alpha::Opaque);
        // So does an artist's graph, of which nothing is known.
        const OwMaterial graph = Made(sources::kGraph, With({slots::kBaseColor}));
        CHECK(OwDescribeMaterial(Read(graph, Group::kAlpha, {slots::kBaseColor})).kind == Desc::Kind::Effect);
        CHECK(OwDescribeMaterial(Read(graph, 0, {slots::kBaseColor})).kind == Desc::Kind::Standard);
    }
    SECTION("A decal changes what its group says, and looks at nothing else") {
        const std::initializer_list<u32> all{slots::kColor, slots::kOpacity, slots::kNormal, slots::kAo,
                                             slots::kPackedDecal, slots::kEmissiveColor};
        const OwMaterial m = Made(sources::kDecal, With(all));
        const auto changes = [&](u32 bits) { return OwDescribeMaterial(Read(m, Group::kDecal | bits, all)); };
        const Desc color = changes(Group::kDecalColor | Group::kDecalRoughness);
        CHECK(color.kind == Desc::Kind::Decal);
        CHECK(color.alpha == Desc::Alpha::Blend);
        CHECK(color.over == Desc::Over::Alpha);
        CHECK(color.opacityFrom == Desc::Opacity::Map);
        CHECK_FALSE(color.twoSided);
        CHECK(color.maps[Desc::kBaseColor].color);
        CHECK(color.maps[Desc::kPacked]);
        CHECK_FALSE(color.maps[Desc::kNormal]);
        CHECK_FALSE(color.maps[Desc::kOcclusion]);
        CHECK_FALSE(color.emits());
        // As a sheet over what is lit it can only darken.
        const Desc dirt = changes(Group::kDecalOcclusion);
        CHECK(dirt.decal.changes == Group::kDecalOcclusion);
        CHECK(dirt.over == Desc::Over::Tint);
        CHECK_FALSE(dirt.maps[Desc::kBaseColor]);
        const Desc times = changes(Group::kDecalMultiplies);
        CHECK(times.decal.multiplies());
        CHECK_FALSE(times.decal.covers());
        CHECK(times.maps[Desc::kBaseColor]);
        CHECK(changes(Group::kDecalEmission).emissionIsMask);
        // Those that change nothing have a program that draws over the scene.
        CHECK(changes(0).kind == Desc::Kind::Effect);
        CHECK(OwDescribeMaterial(m).decal.changes ==
              (Group::kDecalColor | Group::kDecalNormal | Group::kDecalReflectance | Group::kDecalRoughness |
               Group::kDecalEmission | Group::kDecalOcclusion));
    }
    SECTION("Leaves, a window, a backdrop") {
        const Desc leaf = OwDescribeMaterial(
            Made(sources::kLeaves, With({slots::kLeafColor, slots::kOpacity, slots::kAo, slots::kPackedLeaf})));
        CHECK(leaf.alpha == Desc::Alpha::Cutout);
        CHECK(leaf.texture(Desc::kBaseColor) != 0);
        CHECK(leaf.texture(Desc::kPacked) != 0);
        CHECK(leaf.maps[Desc::kOcclusion].uvSet == 1);
        CHECK_FALSE(leaf.twoSided); // its mesh has both sides
        const Desc window = OwDescribeMaterial(
            Made(sources::kWindow, With({slots::kBaseColor, slots::kPackedWindow, slots::kWindowEmissive})));
        CHECK(window.texture(Desc::kPacked) != 0);
        CHECK(window.emissionIsMask);
        CHECK(window.emissionIsLinear);
        const Desc backdrop =
            OwDescribeMaterial(Made(sources::kBackdrop, With({slots::kBaseColor, slots::kBaseEmissive})));
        CHECK(backdrop.texture(Desc::kEmission) != 0);
        CHECK_FALSE(backdrop.emissionIsMask);
        CHECK(OwDescribeMaterial(Made(sources::kCloth, With({slots::kBaseColor, slots::kPackedCloth})))
                  .texture(Desc::kPacked) != 0);
    }
    SECTION("Leaves, cloth and backdrops have light of their own") {
        using Of = OwOwnLightDesc::Of;
        CHECK(OwDescribeMaterial(Made(sources::kSurface, With({slots::kBaseColor}))).ownLight.of == Of::Nothing);

        owm::MaterialData data = With({slots::kLeafColor, slots::kOpacity});
        data.constants = {{constants::kLeafThrough, {0.5f, 0.25f, 0.125f}}};
        const Desc leaf = OwDescribeMaterial(Made(sources::kLeaves, data));
        CHECK(leaf.ownLight.of == Of::Leaves);
        CHECK(leaf.ownLight.color.y == 0.25f);

        data = With({slots::kBaseColor, slots::kPackedCloth});
        data.constants = {{constants::kTintHow, {0.0f, 0.0f, 0.75f, number(0)}},
                          {constants::kTintCloth, {0.5f, 0.25f, 0.125f, 1.0f}}};
        CHECK(OwDescribeMaterial(Made(sources::kCloth, data)).ownLight.of == Of::Nothing);
        data.constants[0].value[3] = number(0x3000000);
        const Desc cloth = OwDescribeMaterial(Made(sources::kCloth, data));
        CHECK(cloth.ownLight.of == Of::Cloth);
        CHECK(cloth.ownLight.color.x == 0.5f);
        CHECK(cloth.ownLight.gloss == 0.75f);
        CHECK(cloth.ownLight.wraps);
        data.constants[1].value[3] = 0.0f;
        CHECK_FALSE(OwDescribeMaterial(Made(sources::kCloth, data)).ownLight.wraps);

        data = With({slots::kBaseColor, slots::kOwnShadow, slots::kOwnCube});
        const Desc backdrop = OwDescribeMaterial(Made(sources::kBackdrop, data));
        CHECK(backdrop.ownLight.of == Of::Backdrop);
        CHECK(backdrop.ownLight.cube == data.texture(slots::kOwnCube));
        CHECK(backdrop.texture(Desc::kOwnShadow) == data.texture(slots::kOwnShadow));
        CHECK(OwDescribeMaterial(Made(sources::kBackdrop, With({slots::kBaseColor}))).ownLight.of == Of::Nothing);
    }
    SECTION("Snow glints, in one of two layers or in both") {
        using Of = OwOwnLightDesc::Of;
        owm::MaterialData data =
            With({slots::kBaseColor, slots::kLayerColor, slots::kLayerPacked, slots::kLowerGlints, slots::kGlintCube});
        data.constants = {{constants::kGlintRepeats[1], {6.0f, 6.0f}},
                          {constants::kGlintAmbient[1], {0.5f}},
                          {constants::kGlintMirrors[1], {3.0f}},
                          {constants::kGlintGloss[1], {0.875f}}};
        const Desc lower = OwDescribeMaterial(Made(sources::kLayered, data));
        CHECK(lower.ownLight.of == Of::Glints);
        CHECK(lower.ownLight.cube == data.texture(slots::kGlintCube));
        CHECK_FALSE(lower.ownLight.glints[0].on);
        CHECK(lower.ownLight.glints[1].on);
        CHECK(lower.ownLight.glints[1].ambient == 0.5f);
        CHECK(lower.ownLight.glints[1].mirrors == 3.0f);
        CHECK(lower.ownLight.glintGloss == 0.875f);
        CHECK(lower.texture(Desc::kGlints) == data.texture(slots::kLowerGlints));
        CHECK(lower.maps[Desc::kGlints].scale.x == 6.0f);
        CHECK_FALSE(lower.emits()); // though its place is the emission's
        data.textures.push_back({0x0C000000000000FFull, slots::kGlints, 0});
        const Desc both = OwDescribeMaterial(Made(sources::kLayered, data));
        CHECK(both.ownLight.glints[0].on);
        CHECK(both.ownLight.glints[1].on);
        CHECK(both.texture(Desc::kGlints) == data.texture(slots::kGlints));
        CHECK(OwDescribeMaterial(Made(sources::kLayered, With({slots::kBaseColor, slots::kLayerColor})))
                  .ownLight.of == Of::Nothing);
    }
    SECTION("Behind a window is a room, by its own two maps") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kRoom, slots::kCurtain});
        data.constants = {{constants::kRoomUvScale, {2.0f, 4.0f}},   {constants::kRoomDepth, {0.5f, 0.25f}},
                          {constants::kCurtainUvScale, {1.0f, 1.0f}}, {constants::kCurtainDepth, {0.125f, 0.125f}},
                          {constants::kWindowRefraction, {0.5f}}};
        const Desc d = OwDescribeMaterial(Made(sources::kWindow, data));
        CHECK(d.window.pane);
        CHECK(d.maps[Desc::kRoom].texture == data.texture(slots::kRoom));
        CHECK(d.maps[Desc::kRoom].scale.y == 4.0f);
        CHECK(d.maps[Desc::kRoom].color);
        // Down the picture is up the bitangent.
        CHECK(d.window.room.depth.x == 1.0f);
        CHECK(d.window.room.depth.y == -1.0f);
        CHECK(d.window.room.refraction.x == 0.5f);
        CHECK(d.window.curtain.depth.x == 0.125f);
        CHECK_FALSE(d.window.lightByRoom);
        CHECK_FALSE(OwDescribeMaterial(Made(sources::kWindow, With({slots::kBaseColor}))).window.pane);
    }
    SECTION("Two windows are artists' graphs, known by their group") {
        constexpr u32 kFar = 0x4B0D6469, kNear = 0x3C0A54FF, kFrame = 0xA5030545, kLight = 0x96A4AC3F;
        const std::pair<u32, f32> numbers[] = {{0xB966F422, 2.0f}, {0x5768950E, 0.5f}, {0x7696E3C6, 1.0f},
                                               {0x206FA598, 0.5f}, {0x0191D350, 4.0f}, {0x96430AD8, 3.0f},
                                               {0x784D6BF4, 1.0f}, {0xCE61C4B4, 6.0f}};
        OwMaterial m = Made(sources::kGraph, With({kFar, kNear, kFrame, kLight}));
        owm::ConstantBlock block;
        block.kind = owm::ConstantBlock::kGraph;
        block.reg = 5;
        const auto program = std::make_shared<OwProgram>();
        for (const auto& texture : m.data.textures)
            program->pixel.textures.push_back({texture.slot, 0, std::nullopt});
        program->pixel.buffers.resize(1);
        program->pixel.buffers[0].reg = 5;
        for (const auto& [id, value] : numbers) {
            program->pixel.buffers[0].constants.push_back({id, static_cast<u16>(block.bytes.size()), 16, 0});
            const f32 row[4] = {value, value, value, value};
            const auto* bytes = reinterpret_cast<const u8*>(row);
            block.bytes.insert(block.bytes.end(), bytes, bytes + sizeof(row));
        }
        m.data.blocks.push_back(block);
        m.program = program;
        CHECK_FALSE(OwDescribeMaterial(m).window.pane);
        m.material.shaderGroup = 0x0210E357F3AB973Eull;
        const Desc d = OwDescribeMaterial(m);
        CHECK(d.window.pane);
        CHECK(d.texture(Desc::kBaseColor) == m.data.texture(kFrame));
        CHECK(d.texture(Desc::kRoom) == m.data.texture(kFar));
        CHECK(d.maps[Desc::kRoom].scale.x == 2.0f);
        CHECK(d.window.room.depth.x == 0.25f);
        CHECK(d.window.room.refraction.x == 1.0f);
        CHECK(d.window.facing == 3.0f);
        CHECK(d.emissionScale == 6.0f);
    }
    SECTION("Water has a glossiness and no colour to reflect") {
        owm::MaterialData data = With({slots::kColor, slots::kNormal, slots::kWaterGloss, slots::kAo});
        data.constants = {{constants::kWaterUvScale, {8.0f}}, {constants::kWaterOcclusionUvSet, {number(2)}}};
        const Desc d = OwDescribeMaterial(Made(sources::kWater, data));
        CHECK(d.packing == Desc::Packing::Water);
        CHECK(d.maps[Desc::kNormal].scale.y == 8.0f);
        CHECK(d.maps[Desc::kBaseColor].scale.y == 1.0f);
        CHECK(d.maps[Desc::kOcclusion].uvSet == 1);
        CHECK(OwDescribeMaterial(Read(Made(sources::kWater, data), Group::kTwoColors, {slots::kNormal})).kind ==
              Desc::Kind::Effect);
    }
    SECTION("Glass tints what is behind it and mirrors what its program reads") {
        owm::MaterialData data = With({slots::kTintMap, slots::kGlassPaint, slots::kGlassRamp, slots::kGlassBump});
        data.constants = {{constants::kGlassReflectance, {0.5f, 0.25f, 0.125f}},
                          {constants::kGlassMirrorsFacing, {0.75f, 0.25f}},
                          {constants::kGlassThickness, {0.5f}},
                          {constants::kGlassEdgeLight, {1.0f, 0.5f, 0.0f}},
                          {constants::kGlassEdgeLightScale, {4.0f}},
                          {constants::kGlassUvScale, {2.0f, 2.0f}}};
        const Desc d = OwDescribeMaterial(Made(sources::kGlass, data));
        CHECK(d.kind == Desc::Kind::Glass);
        CHECK(d.over == Desc::Over::Tint);
        CHECK(d.glass.mirrors);
        CHECK(d.glass.reflectance.y == 0.25f);
        CHECK(d.glass.mirrorsFacing.x == 0.75f);
        CHECK(d.glass.thickness == 0.5f);
        CHECK(d.glass.edgeLight.y == 2.0f);
        CHECK(d.maps[Desc::kGlassPaint].scale.x == 2.0f);
        // It has a switch.
        CHECK(d.texture(Desc::kGlassBump) == 0);
        data.constants.push_back({constants::kGlassBumpOn, {number(1)}});
        CHECK(OwDescribeMaterial(Made(sources::kGlass, data)).texture(Desc::kGlassBump) != 0);
        // The shadow under an eyelid.
        const OwMaterial m = Made(sources::kGlass, data);
        CHECK_FALSE(OwDescribeMaterial(Read(m, Group::kTwoColors, {slots::kTintMap})).glass.mirrors);
        CHECK(OwDescribeMaterial(Read(m, Group::kTwoColors, {slots::kTintMap, slots::kProbes})).glass.mirrors);
        CHECK(OwDescribeMaterial(Read(m, Group::kAlpha, {slots::kTintMap})).kind == Desc::Kind::Effect);
        CHECK(OwDescribeMaterial(Made(sources::kTeamGlass, data)).kind == Desc::Kind::Glass);
    }
    SECTION("A sky is a picture, clouds, or what is computed of air and stars") {
        owm::MaterialData data = With({slots::kClouds, slots::kCloudGlow, slots::kStrandDirection});
        data.constants = {{constants::kSkyBrightness, {1.5f}},  {constants::kCloudTint, {0.5f, 0.25f, 1.0f}},
                          {constants::kCloudDrift, {0.01f, 0.0f}}, {constants::kCloudFlow, {0.25f}},
                          {constants::kCloudSunlight, {5.0f}},  {constants::kCloudSunFocus, {30.0f}}};
        const OwMaterial clouds = Made(sources::kSky, data);
        const Desc grey =
            OwDescribeMaterial(Read(clouds, Group::kAlpha, {slots::kClouds, slots::kCloudGlow},
                                    {constants::kSkyBrightness, constants::kCloudTint, constants::kCloudDrift,
                                     constants::kCloudSunlight, constants::kCloudSunFocus}));
        CHECK(grey.kind == Desc::Kind::Unlit);
        CHECK(grey.alpha == Desc::Alpha::Blend);
        CHECK(grey.opacityFrom == Desc::Opacity::Emission);
        CHECK(grey.sky.clouds.grey);
        CHECK_FALSE(grey.maps[Desc::kEmission].color);
        CHECK(grey.emissionScale == 1.5f);
        CHECK(grey.emissionTint.y == 0.25f);
        CHECK(grey.sky.clouds.drift.x == 0.01f);
        CHECK(grey.sky.clouds.sunlight == 5.0f);
        CHECK(grey.sky.clouds.flow == 0.0f);
        CHECK_FALSE(grey.maps[Desc::kCloudFlow]);
        CHECK_FALSE(grey.castsShadow);
        const Desc flowing = OwDescribeMaterial(clouds);
        CHECK_FALSE(flowing.sky.clouds.grey);
        CHECK(flowing.maps[Desc::kEmission].color);
        CHECK(flowing.sky.clouds.flow == 0.25f);

        data = With({slots::kSkyMap, slots::kSkyPicture, slots::kStars, slots::kStarMask, slots::kStarColors});
        data.constants = {{constants::kAir[3], {6.4e6f, 4.2e13f, 1e5f, 1.3e12f}}, {constants::kStarScale, {8.0f}}};
        const OwMaterial sky = Made(sources::kSky, data);
        const Desc picture = OwDescribeMaterial(Read(sky, Group::kAlpha, {slots::kSkyPicture}));
        CHECK(picture.texture(Desc::kEmission) == data.texture(slots::kSkyPicture));
        CHECK(picture.opacityFrom == Desc::Opacity::Emission);
        const Desc night = OwDescribeMaterial(Read(
            sky, 0, {slots::kSkyMap, slots::kStars, slots::kStarMask, slots::kStarColors}, {constants::kStarScale}));
        CHECK(night.alpha == Desc::Alpha::Opaque);
        CHECK(night.emissionIsSmoothed);
        CHECK(night.sky.starScale == 8.0f);
        CHECK(night.texture(Desc::kStarMask) == data.texture(slots::kStarMask));
        CHECK_FALSE(night.sky.hasAir());
        const Desc air = OwDescribeMaterial(Read(sky, 0, {}, {constants::kAir[3]}));
        CHECK(air.kind == Desc::Kind::Unlit);
        CHECK(air.sky.hasAir());
        CHECK_FALSE(air.maps[Desc::kEmission]);
        CHECK(OwDescribeMaterial(Read(sky, 0, {})).kind == Desc::Kind::Effect);
    }
    SECTION("An eye's wet layer brings its own numbers") {
        owm::MaterialData data = With({slots::kNormal, slots::kStrandMask});
        data.constants = {{constants::kShellGloss, {0.75f}}, {constants::kShellReflectance, {0.5f}},
                          {constants::kShellSurroundings, {2.0f}}, {constants::kShellOpacity, {0.25f}}};
        const Desc masked = OwDescribeMaterial(Made(sources::kShell, data));
        CHECK(masked.kind == Desc::Kind::Shell);
        CHECK(masked.over == Desc::Over::Add);
        CHECK(masked.shell.gloss == 0.75f);
        CHECK(masked.shell.reflectance == 0.5f);
        CHECK(masked.shell.surroundings == 2.0f);
        CHECK(masked.opacityFrom == Desc::Opacity::Map);
        CHECK(masked.shell.opacity == 1.0f);
        const Desc plain = OwDescribeMaterial(
            Read(Made(sources::kShell, data), Group::kAlpha, {slots::kNormal}, {constants::kShellOpacity}));
        CHECK(plain.opacityFrom == Desc::Opacity::None);
        CHECK(plain.shell.opacity == 0.25f);
    }
    SECTION("A second colour over all has a place and a normal of its own") {
        using Overlay = Desc::Layers::Overlay;
        owm::MaterialData data = With({slots::kBaseColor, slots::kBaseOverlay, slots::kBaseOverlayNormal});
        data.constants = {{constants::kOverlayUvSet, {std::bit_cast<f32>(3u)}},
                          {constants::kOverlayUvScale, {0.5f, 0.25f}},
                          {constants::kOverlayUvOffset, {0.125f, 0.0f}},
                          {constants::kOverlayNormalScale, {0.75f}}};
        const OwMaterial m = Made(sources::kDetailed, data);
        const Desc d = OwDescribeMaterial(m);
        CHECK(d.kind == Desc::Kind::Standard);
        CHECK(d.layers.overlay == Overlay::Both);
        CHECK_FALSE(d.layers.upper);
        CHECK(d.layers.overlayNormal == 0.75f);
        CHECK(d.maps[Desc::kOverlayColor].texture == data.texture(slots::kBaseOverlay));
        CHECK(d.maps[Desc::kOverlayColor].color);
        CHECK(d.maps[Desc::kOverlayColor].uvSet == 2);
        CHECK(d.maps[Desc::kOverlayColor].scale.y == 0.25f);
        CHECK(d.maps[Desc::kOverlayColor].offset.x == 0.125f);
        CHECK_FALSE(d.maps[Desc::kOverlayNormal].color);
        CHECK(OwDescribeMaterial(Made(sources::kSurface, data)).layers.overlay == Overlay::None);
        // Without an occlusion map the vertices' red is it, if the program reads that.
        const OwMaterial bare = Read(m, 0, {slots::kBaseColor, slots::kBaseOverlay});
        CHECK_FALSE(OwDescribeMaterial(bare).vertexOcclusion);
        auto red = std::make_shared<OwProgram>(*bare.program);
        red->vertexColor = 1;
        OwMaterial occluded = m;
        occluded.program = red;
        CHECK(OwDescribeMaterial(occluded).vertexOcclusion);
        red->pixel.textures.push_back({slots::kBaseAo, 0, std::nullopt});
        CHECK_FALSE(OwDescribeMaterial(occluded).vertexOcclusion);
    }
    SECTION("Two layers, each with its own place") {
        using Overlay = Desc::Layers::Overlay;
        owm::MaterialData data =
            With({slots::kBaseColor, slots::kLayerColor, slots::kLayerNormal, slots::kLayerPacked, slots::kLayerHeight,
                  slots::kOverlay, slots::kBaseEmissive, slots::kDetailMask, slots::kDetail[0], slots::kDetail[1]});
        data.constants = {{constants::kUvScale, {2.0f, 2.0f}},
                          {constants::kFirstUvSet, {std::bit_cast<f32>(2u)}},
                          {constants::kLayerUvScale, {3.0f, 3.0f}},
                          {constants::kLayerBrightness, {0.5f}},
                          {constants::kLayerLies, {-2.0f, 0.25f}},
                          {constants::kLayerLiesToward, {0.0f, 1.0f, 0.0f}},
                          {constants::kDetailWeights, {1.0f, 0.5f, -0.25f, 7.0f, 0.75f, 0.0f, 0.0f, 9.0f}},
                          {constants::kDetailTurn, {4.0f, 0.0f, 0.0f, 4.0f, 0.0f, 8.0f, -8.0f, 0.0f}},
                          {constants::kDetailEnds, {10.0f}}};
        OwMaterial m = Made(sources::kLayered, data);
        const Desc d = OwDescribeMaterial(m);
        CHECK(d.layers.upper);
        CHECK(d.layers.overlay == Overlay::Both);
        CHECK(d.maps[Desc::kBaseColor].uvSet == 1);
        CHECK(d.maps[Desc::kBaseColor].scale.x == 2.0f);
        CHECK(d.maps[Desc::kLayerColor].texture == data.texture(slots::kLayerColor));
        CHECK(d.maps[Desc::kLayerColor].uvSet == 0);
        CHECK(d.maps[Desc::kLayerColor].scale.x == 3.0f);
        CHECK(d.maps[Desc::kLayerHeight].scale.x == 3.0f);
        CHECK(d.layers.brightness == 0.5f);
        CHECK(d.layers.lies.x == -2.0f);
        CHECK(d.layers.liesToward.y == 1.0f);
        CHECK(d.vertexOcclusion);
        // The places of what it has not are the height's and the second pattern's.
        CHECK(d.alpha == Desc::Alpha::Opaque);
        CHECK(d.opacityFrom == Desc::Opacity::None);
        CHECK_FALSE(d.emits());
        CHECK(d.detailStack == std::vector{data.texture(slots::kDetail[0]), data.texture(slots::kDetail[1])});
        CHECK_FALSE(d.detailByNumber);
        CHECK(d.details[1].layer == 1);
        CHECK(d.maps[Desc::kDetail].offset.x == -0.5f);
        CHECK(d.details[0].weights.z == -0.25f);
        CHECK(d.details[1].turn.y == 8.0f);
        // Its height has a scale of its own where the program asks for one.
        m.data.constants.push_back({constants::kHeightUvScale, {5.0f, 5.0f}});
        CHECK(OwDescribeMaterial(m).maps[Desc::kLayerHeight].scale.x == 5.0f);
        // Which layer the overlay is on only its program knows.
        m.material.shaderGroup = 0x02108118A9457261ull;
        CHECK(OwDescribeMaterial(m).layers.overlay == Overlay::First);
        m.material.shaderGroup = 0x021087A41A6612B1ull;
        CHECK(OwDescribeMaterial(m).layers.overlay == Overlay::Second);
    }
    SECTION("Small patterns by their number") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kDetailMask, slots::kDetail[1], slots::kDetail[6]});
        // The same picture under another number is in the stack once.
        data.textures.push_back({data.texture(slots::kDetail[1]), slots::kDetail[7], 0});
        std::vector<f32> weights(32, 0.0f), centers(32, 0.0f), turns(32, 0.0f);
        weights[1 * 4] = weights[3 * 4] = weights[6 * 4 + 2] = weights[7 * 4 + 1] = 0.5f; // The fourth has no picture.
        centers[6 * 4 + 1] = 0.25f;
        turns[7 * 4 + 1] = 3.0f;
        data.constants = {{constants::kDetailWeights, weights}, {constants::kDetailCenter, centers},
                          {constants::kDetailTurn, turns}, {constants::kDetailEnds, {2.0f}},
                          {constants::kDetailUvSet, {std::bit_cast<f32>(2u)}}};
        const Desc d = OwDescribeMaterial(Made(sources::kHero, data));
        CHECK(d.gear.dressed);
        CHECK(d.detailByNumber);
        CHECK(d.detailStack.size() == 2);
        CHECK(d.maps[Desc::kDetail].uvSet == 1);
        CHECK(d.details[1].layer == 0);
        CHECK(d.details[3].weights.x == 0.0f);
        CHECK(d.details[6].layer == 1);
        CHECK(d.details[6].offset.y == 0.25f);
        CHECK(d.details[7].layer == 0);
        CHECK(d.details[7].turn.y == 3.0f);
        // The game's program and our copy of it are told the same places in the stack.
        owm::ShaderReflection reads;
        reads.buffers.emplace_back().constants.push_back({constants::kDetailWeights, 0, 8 * 16});
        const std::vector<f32> told = OwConstantFor(data, reads, constants::kDetailWeights);
        REQUIRE(told.size() == 32);
        CHECK(std::bit_cast<u32>(told[6 * 4 + 3]) == 1);
        CHECK(told[6 * 4 + 2] == 0.5f);
        CHECK(told[3 * 4] == 0.0f); // Nothing where there is no picture.
        // A program with three of them reads no further.
        reads.buffers[0].constants[0].size = 3 * 16;
        CHECK(OwPatternStackOf(data, &reads).pictures.size() == 1);
        CHECK(OwConstantFor(data, reads, constants::kDetailCenter) == centers);
        CHECK(OwConstantFor(data, reads, constants::kUvScale).empty());
        // None of them counts: no mask either.
        data.constants[0].value.assign(32, 0.0f);
        const Desc none = OwDescribeMaterial(Made(sources::kHero, data));
        CHECK_FALSE(none.maps[Desc::kDetailMask]);
        CHECK_FALSE(none.gear.dressed);
    }
    SECTION("What heroes wear") {
        const f32 yes = std::bit_cast<f32>(1u);
        owm::MaterialData data =
            With({slots::kBaseColor, slots::kTintMask, slots::kShimmerColors, slots::kShimmerCurve, slots::kShimmerNoise,
                  slots::kShimmerMask, slots::kGlitter, slots::kCoatGloss, slots::kCoatNormal});
        data.constants = {{constants::kTintColors, {1.0f, 0.5f, 0.25f, -2.0f, 0.0f, 0.0f, 1.0f, 3.0f}},
                          {constants::kTintHow, {0.0f, 1.0f, 0.0f, 0.0f, 0.5f, 0.75f, 0.25f, yes}},
                          {constants::kTintCloth, {0.0f, 0.0f, 0.0f, 0.0f, 0.1f, 0.2f, 0.3f, 1.0f}},
                          {constants::kShimmer, {0.5f, 2.0f, 4.0f, 8.0f}},
                          {constants::kGlitterStrength, {500.0f, 0.1f}},
                          {constants::kCoatNormalShare, {-0.5f}},
                          {constants::kCoatNormalOn, {1.0f}},
                          {constants::kOcclusionUvSet, {std::bit_cast<f32>(2u)}}};
        const Desc d = OwDescribeMaterial(Made(sources::kHero, data));
        CHECK(d.maps[Desc::kOcclusion].uvSet == 1);
        CHECK(d.kind == Desc::Kind::Standard);
        CHECK(d.gear.dressed);
        CHECK(d.texture(Desc::kTintMask) == data.texture(slots::kTintMask));
        CHECK(d.gear.tints[0].power == -2.0f);
        CHECK_FALSE(d.gear.tints[0].cloth);
        CHECK(d.gear.tints[1].cloth);
        CHECK(d.gear.tints[1].glow == 0.5f);
        CHECK(d.gear.tints[1].sheen.y == 0.2f);
        CHECK_FALSE(d.gear.tintByMap);
        CHECK(d.gear.shimmerShift == 2.0f);
        CHECK(d.maps[Desc::kShimmerNoise].scale.y == 8.0f);
        CHECK(d.gear.glitter == 500.0f);
        CHECK(d.texture(Desc::kGearExtra) == data.texture(slots::kGlitter));
        CHECK(d.gear.coat.on);
        CHECK(d.gear.coat.ownNormal == 0.5f);
        CHECK(d.texture(Desc::kCoatGloss) == data.texture(slots::kCoatGloss));
        CHECK(d.opacityFrom == Desc::Opacity::None);
        // A map of its cloth's colour leaves the occlusion in the base colour where it was.
        owm::MaterialData mapped = data;
        mapped.textures.push_back({0x0C000000000000F2ull, slots::kClothColor, 0});
        const Desc cloth = OwDescribeMaterial(Made(sources::kHero, mapped));
        CHECK(cloth.gear.sheenByMap);
        CHECK(cloth.texture(Desc::kClothColor) == 0x0C000000000000F2ull);
        CHECK(cloth.maps[Desc::kOcclusion].uvSet == 1);
        // A relief has the glitter's place, and what is cut out has the coat's.
        data.textures.push_back({0x0C000000000000F0ull, slots::kRelief, 0});
        data.textures.push_back({0x0C000000000000F1ull, slots::kBaseMask, 0});
        data.constants.push_back({constants::kReliefDepth, {0.05f}});
        data.constants.push_back({constants::kReliefFlags, {std::bit_cast<f32>(3u)}});
        const Desc deep = OwDescribeMaterial(Made(sources::kHero, data));
        CHECK(deep.gear.relief.on);
        CHECK(deep.gear.relief.highTimesBase);
        CHECK(deep.gear.relief.depth == 0.05f);
        CHECK(deep.texture(Desc::kGearExtra) == 0x0C000000000000F0ull);
        CHECK(deep.gear.shimmer == 0.5f);
        CHECK(deep.gear.glitter == 0.0f);
        CHECK_FALSE(deep.gear.coat.on);
        CHECK(deep.texture(Desc::kOpacity) == 0x0C000000000000F1ull);
        CHECK_FALSE(OwDescribeMaterial(Made(sources::kHero, With({slots::kBaseColor}))).gear.dressed);
    }
    SECTION("Dyed cloth, and an older team's palette") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kDyeMask, slots::kDyeShades});
        data.constants = {{constants::kDyeKinks, {0.1f, 0.2f, 0.3f, 1.0f}},
                          {constants::kDyeGloss, {0.4f, 0.5f, 0.6f, 1.0f}},
                          {constants::kDyeTint[0], {0.7f, 0.8f, 0.9f, 1.0f}}};
        const Desc dyed = OwDescribeMaterial(Made(sources::kDyed, data));
        CHECK(dyed.gear.dyed);
        REQUIRE(dyed.gear.dyes.size() == 36);
        CHECK(dyed.gear.dyes[12 + 6].x == 0.2f);
        CHECK(dyed.gear.dyes[24 + 6].y == 0.6f);
        CHECK(dyed.gear.dyes[6].w == 0.7f);
        CHECK(dyed.gear.dyes[7].w == 0.9f);

        data = With({slots::kAlbedoSpecular, slots::kPackedLeague, slots::kBaseEmissive, slots::kPaletteIndex,
                     slots::kPalette, slots::kPaletteTiles, slots::kPaletteShade, slots::kRimMask, slots::kTintColor});
        data.constants = {{constants::kPaletteColors, std::vector<f32>(16, 0.5f)},
                          {constants::kLeagueGlow, {0.0f, 1.0f, 0.0f, 2.0f}},
                          {constants::kLeagueRim, {3.0f}}};
        const Desc league = OwDescribeMaterial(Made(sources::kLeagueHero, data));
        CHECK(league.packing == Desc::Packing::League);
        CHECK(league.gear.palette);
        CHECK(league.gear.dyes.size() == 4);
        CHECK(league.gear.oneRim == 3.0f);
        CHECK(league.gear.tintByMap);
        CHECK(league.texture(Desc::kTintColor) == data.texture(slots::kTintColor));
        CHECK(league.texture(Desc::kTintMask) == data.texture(slots::kRimMask));
        CHECK(league.emissionScale == 2.0f);
        REQUIRE(league.glowColor);
        CHECK(league.glowColor->y == 1.0f);
        CHECK_FALSE(league.occludes());
    }
    SECTION("What a team's file fills") {
        owm::MaterialData data = With({slots::kTeamColor, slots::kBaseEmissive, slots::kTeamDyeIndex,
                                       slots::kTeamDyeShares, slots::kPaletteShade});
        data.constants = {{constants::kOwnDyeReflectance, std::vector<f32>(8, 0.25f)}};
        // Nobody's.
        const Desc plain = OwDescribeMaterial(Made(sources::kTeamHero, data));
        CHECK_FALSE(plain.team.on);
        CHECK_FALSE(plain.glowColor);
        CHECK(plain.emissionScale == 0.0f);
        CHECK(plain.texture(Desc::kTeamShares) == 0);

        std::vector<f32> rows(32, 0.0f), reflectance(8, -1.0f);
        rows[4] = 0.75f;
        reflectance[2] = 0.125f;
        data.constants.push_back({constants::kTeamDyeSlope[1], rows});
        data.constants.push_back({constants::kTeamDyeSlope[0], rows});
        data.constants.push_back({constants::kTeamDyeKink, rows});
        data.constants.push_back({constants::kPaletteColors, rows});
        data.constants.push_back({constants::kTeamDyeReflectance, reflectance});
        data.constants.push_back({constants::kTeamDyeTint, rows});
        rows[4] = 0.5f;
        data.constants.push_back({constants::kTeamDyeCloth, rows});
        data.constants.push_back({constants::kTeamGlow, {0.0f, 1.0f, 0.0f, 1.5f}});
        for (const u32 source : {sources::kTeamHero, sources::kTeamSkin}) {
            const Desc d = OwDescribeMaterial(Made(source, data));
            REQUIRE(d.team.on);
            CHECK(d.gear.dressed == (source == sources::kTeamHero));
            CHECK(d.team.dyes[1].kink == 0.75f);
            CHECK(d.team.dyes[1].shade.x == 0.75f);
            CHECK(d.team.dyes[1].ramps[1].slope.x == 0.75f);
            CHECK(d.team.dyes[1].reflectance == 0.25f);
            CHECK(d.team.dyes[2].reflectance == 0.125f);
            CHECK(d.team.dyes[1].tint.x == 0.75f);
            CHECK(d.team.dyes[1].sheen.x == 0.5f);
            CHECK(d.team.dyes[2].tint.x == 0.0f);
            CHECK(d.texture(Desc::kTeamIndex) == data.texture(slots::kTeamDyeIndex));
            CHECK(d.texture(Desc::kTeamShade) == data.texture(slots::kPaletteShade));
            // Which is where a gear's relief would be.
            CHECK(d.texture(Desc::kTeamShares) == data.texture(slots::kTeamDyeShares));
        }
        const Desc worn = OwDescribeMaterial(Made(sources::kTeamHero, data));
        CHECK(worn.emissionScale == 1.5f);
        REQUIRE(worn.glowColor);
        CHECK(worn.glowColor->y == 1.0f);

        // The last dye is the second, for a team that has the dyes moved.
        std::vector<f32> moves(8, 0.0f);
        moves[7] = std::bit_cast<f32>(2u);
        data.constants.push_back({constants::kTeamDyeMoves, moves});
        CHECK(OwDescribeMaterial(Made(sources::kTeamHero, data)).team.dyes[7].kink == 0.0f);
        data.constants.push_back({constants::kTeamMovesDyes, {std::bit_cast<f32>(1u), 0.0f, 0.0f, 0.0f}});
        const Desc moved = OwDescribeMaterial(Made(sources::kTeamHero, data));
        CHECK(moved.team.dyes[7].kink == 0.75f);
        CHECK(moved.team.dyes[7].tint.x == 0.75f);
        CHECK(moved.team.dyes[1].kink == 0.75f);
        CHECK(moved.team.dyes[2].kink == 0.0f);

        data = With({slots::kPaletteShade, slots::kNormalMap});
        CHECK(OwDescribeMaterial(Made(sources::kLeagueGlass, data)).glass.team == OwGlassDesc::Team::None);
        data.constants = {{constants::kTeamGlassSlope[0], {1.0f, 0.0f, 0.0f, 1.0f}},
                          {constants::kTeamGlassPaint, {0.0f, 0.5f, 0.0f}}};
        const Desc glass = OwDescribeMaterial(Made(sources::kLeagueGlass, data));
        CHECK(glass.glass.team == OwGlassDesc::Team::ByBoth);
        CHECK(glass.glass.paint.y == 0.5f);
        CHECK(glass.texture(Desc::kGlassPaint) == data.texture(slots::kPaletteShade));

        CHECK(OwDescribeMaterial(Made(sources::kLogo, With({}))).kind == Desc::Kind::Effect);
        const Desc logo = OwDescribeMaterial(Made(sources::kLogo, With({slots::kLogoColor, slots::kLogoOpacity})));
        CHECK(logo.kind == Desc::Kind::Decal);
        CHECK(logo.opacityFrom == Desc::Opacity::Map);
    }
    SECTION("An eye has the two frames of a pair, and is seen around its middle") {
        owm::MaterialData data = With({slots::kIrisColor, slots::kCorneaNormal, slots::kIrisNormal});
        data.constants = {{constants::kEyeScale, {0.5f}},
                          {constants::kEyeGloss[1], {0.25f}},
                          {constants::kEyeFrame[1], {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}},
                          {constants::kEyeEmissiveScale, {2.0f, 3.0f}}};
        const Desc d = OwDescribeMaterial(Made(sources::kEye, data));
        CHECK(d.maps[Desc::kBaseColor].scale.x == 0.5f);
        CHECK(d.maps[Desc::kBaseColor].offset.y == 0.25f);
        CHECK(d.eye.gloss[1] == 0.25f);
        CHECK(d.eye.frames[0].right.x == 1.0f);
        CHECK(d.eye.frames[1].right.z == 1.0f);
        CHECK(d.eye.irisGlow == 3.0f);
    }
    SECTION("A set may be the place in the world, which does not start a tile lower") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kBaseOverlay});
        data.constants = {{constants::kPlaceAsUvSet, {std::bit_cast<f32>(1u)}},
                          {constants::kOverlayUvSet, {std::bit_cast<f32>(2u)}}};
        const Desc d = OwDescribeMaterial(Read(Made(sources::kDetailed, data), 0, {slots::kBaseColor, slots::kBaseOverlay},
                                               {constants::kOverlayUvSet},
                                               {constants::kTiling, constants::kPlaceAsUvSet}));
        CHECK(d.placeUvSet == 1);
        CHECK(d.maps[Desc::kBaseColor].offset.y == 0.0f);
        CHECK(d.maps[Desc::kOverlayColor].offset.y == -1.0f);
    }
    SECTION("The league's skins pack their maps otherwise") {
        const Desc d = OwDescribeMaterial(
            Made(sources::kLeagueHero, With({slots::kAlbedoSpecular, slots::kPackedLeague, slots::kBaseNormal})));
        CHECK(d.packing == Desc::Packing::League);
        CHECK(d.texture(Desc::kBaseColor) != 0);
        CHECK(d.texture(Desc::kPacked) != 0);
        CHECK_FALSE(d.baseAlphaIsOcclusion);
    }
    SECTION("Hair, eyes, glass and the layer over an eye") {
        const auto strands = {slots::kDiffuseColor, slots::kStrandNoise};
        OwMaterial m = Made(sources::kHair, With(strands));
        const Desc hair = OwDescribeMaterial(m);
        CHECK(hair.kind == Desc::Kind::Hair);
        CHECK(hair.alpha == Desc::Alpha::Strands);
        CHECK(hair.opacityFrom == Desc::Opacity::BaseAlpha);
        CHECK(hair.maps[Desc::kOpacity].uvSet == 0);
        CHECK(hair.twoSided);
        const auto reads = std::make_shared<OwProgram>();
        reads->opacityUvSets = 0b11;
        m.program = reads;
        CHECK(OwDescribeMaterial(m).maps[Desc::kOpacity].uvSet == 1);
        // The game keeps light on a hero with its hair. It has a shader of its own and no
        // strands: the net on Reaper of eight bits.
        const auto net = std::make_shared<OwProgram>();
        net->flags = owm::ShaderGroup::kAlpha;
        net->graph = OwGraphOf(0x06108BE59CED9206ull);
        REQUIRE(net->graph);
        m.program = net;
        CHECK(OwDescribeMaterial(m).alpha == Desc::Alpha::Blend);
        const Desc fur = OwDescribeMaterial(
            Made(sources::kFur, With({slots::kFurColor, slots::kStrandMask, slots::kBaseNormal})));
        CHECK(fur.kind == Desc::Kind::Hair);
        CHECK(fur.alpha == Desc::Alpha::Strands);
        CHECK(fur.texture(Desc::kBaseColor) != 0);
        CHECK(fur.baseAlphaIsOcclusion);
        CHECK(fur.texture(Desc::kOpacity) != 0);
        CHECK(fur.opacityFrom == Desc::Opacity::Map);
        CHECK(fur.maps[Desc::kOpacity].uvSet == 1);
        CHECK(OwDescribeMaterial(Made(sources::kEye, With({slots::kIrisColor, slots::kCorneaNormal}))).kind ==
              Desc::Kind::Eye);
        const Desc glass = OwDescribeMaterial(Made(sources::kGlass, With({slots::kTintMap})));
        CHECK(glass.kind == Desc::Kind::Glass);
        CHECK(glass.alpha == Desc::Alpha::Blend);
        CHECK(OwDescribeMaterial(Made(sources::kShell, With({slots::kNormal}))).kind == Desc::Kind::Shell);
    }
    SECTION("Where the maps of a graph stand") {
        // Of 55 to 74, but for 57: a program leaves places empty.
        constexpr u32 kFirst = 0x1000, kLeftOut = 2;
        owm::MaterialData data;
        const auto program = std::make_shared<OwProgram>();
        for (u32 at = 0; at < 20; ++at)
            if (at != kLeftOut) {
                data.textures.push_back({0x0C00000000000001ull + at, kFirst + at, 0});
                program->pixel.textures.push_back({kFirst + at, 0, 55 + at});
            }
        const auto mapsOf = [&](owm::Guid pixels) {
            program->graph = OwGraphOf(pixels);
            REQUIRE(program->graph);
            OwMaterial m = Made(sources::kHeroNew, data);
            m.program = program;
            return OwDescribeMaterial(m).graph.maps;
        };
        const auto map = [&](u32 at) { return data.texture(kFirst + at); };
        // Each at its own place, and the first past the last one where none is.
        const auto own = mapsOf(0x0610B5AF63E62558ull);
        CHECK(OwGraphMaps(*program->graph).empty());
        CHECK(own[0] == map(0));
        CHECK(own[12] == map(12));
        CHECK(own[kLeftOut] == map(13));
        // Or those its shader asks for.
        const auto chosen = mapsOf(0x06109DCC3DB8E3ABull);
        const std::span<const u8> asked = OwGraphMaps(*program->graph);
        REQUIRE_FALSE(asked.empty());
        for (usize at = 0; at < asked.size(); ++at)
            CHECK(chosen[at] == (asked[at] == kLeftOut ? 0 : map(asked[at])));
    }
    SECTION("What of a hero is seen through") {
        constexpr u32 kPetals = 0x35BC18D4, kFilm = 0x88D25967, kCurves = 0x5118206D;
        owm::MaterialData data = With({slots::kBaseColor, slots::kBaseNormal, kPetals, kFilm, kCurves});
        const auto graph = [&](owm::Guid group, u32 flags) {
            OwMaterial m = Made(sources::kHeroNew, data);
            m.material.shaderGroup = group;
            const std::array<f32, 8> numbers{0.0f, 1.0f, 0.0f, -0.5f, 1.0f, 0.0f, -0.25f, 0.0f};
            owm::ConstantBlock block{owm::ConstantBlock::kGraph, 9, 0, {}};
            block.bytes.resize(sizeof(numbers));
            std::memcpy(block.bytes.data(), numbers.data(), sizeof(numbers));
            const auto program = std::make_shared<OwProgram>();
            program->flags = flags;
            for (const u32 slot : {slots::kBaseColor, slots::kBaseNormal, kPetals, kFilm, kCurves})
                program->pixel.textures.push_back({slot, 0, std::nullopt});
            program->pixel.buffers.resize(1);
            program->pixel.buffers[0].reg = 9;
            program->pixel.buffers[0].constants = {{0x784D6BF4, 0, 16, 0}, {0x0F4A5B62, 16, 16, 0}};
            m.data.blocks.push_back(block);
            m.program = program;
            return OwDescribeMaterial(m);
        };
        const Desc film = graph(0x02108F7C40E3A81Eull, owm::ShaderGroup::kAlpha);
        CHECK(film.alpha == Desc::Alpha::Blend);
        CHECK(film.gear.dressed);
        CHECK(film.opacityFrom == Desc::Opacity::Map);
        CHECK(film.texture(Desc::kOpacity) == data.texture(kFilm));
        CHECK(film.seenThrough.times.least == 0.0f);
        CHECK(film.seenThrough.times.facing == 1.0f);
        CHECK(film.seenThrough.plus.least == 1.0f);
        CHECK(film.seenThrough.plus.facing == -0.25f);
        CHECK_FALSE(film.seenThrough.curved());
        const Desc petals = graph(0x021083F603DBC786ull, owm::ShaderGroup::kAlpha);
        CHECK(petals.texture(Desc::kOpacity) == data.texture(kPetals));
        CHECK(petals.texture(Desc::kFacingCurves) == data.texture(kCurves));
        CHECK(petals.seenThrough.times.curves.x == 1.0f);
        CHECK(petals.seenThrough.plus.curves.y == 1.0f);
        // Which are no occlusion.
        CHECK_FALSE(petals.occludes());
        // What nobody has read stays solid.
        const Desc other = graph(0x0210000000000001ull, owm::ShaderGroup::kAlpha);
        CHECK(other.alpha == Desc::Alpha::Opaque);
        CHECK_FALSE(other.seenThrough.on);
    }
    SECTION("What hair and fur have besides") {
        constexpr u32 kGlow = 0xD20435D3, kNoise = 0xA5030545, kMask = 0x4B0D6469;
        owm::MaterialData data = With({slots::kDiffuseColor, slots::kAo, slots::kStrandDetail, slots::kStrandTile,
                                       kGlow, kNoise, kMask});
        data.constants = {{constants::kStrandDetail[0], {7.0f, 0.1f, 0.2f, 50.0f}},
                          {constants::kStrandDetail[1], {100.0f, 0.6f, 0.0f, 0.0f}},
                          {constants::kHairShape, {0.5f, 1.0f, 2.0f, 0.7f}}};
        const Desc plain = OwDescribeMaterial(Made(sources::kHair, data));
        CHECK(plain.hair.occluded);
        CHECK(plain.hair.surroundingsGloss == 0.5f);
        CHECK(plain.hair.detail.repeats == 7.0f);
        CHECK(plain.hair.detail.shift == 0.2f);
        CHECK(plain.hair.detail.highlights == 0.6f);
        CHECK(plain.hair.detail.range[1] == 100.0f);
        CHECK(plain.texture(Desc::kStrandTile) == data.texture(slots::kStrandTile));
        // Only its own shader says what a map of a graph's is for.
        CHECK(plain.texture(Desc::kEmission) == 0);

        // A graph's constants are one after another.
        const auto graph = [&](owm::Guid group, std::vector<std::pair<u32, f32>> values) {
            OwMaterial m = Made(sources::kHair, data);
            m.material.shaderGroup = group;
            owm::ConstantBlock block{owm::ConstantBlock::kGraph, 9, 0, {}};
            const auto program = std::make_shared<OwProgram>();
            for (const u32 slot : {slots::kDiffuseColor, slots::kAo, kGlow, kNoise, kMask})
                program->pixel.textures.push_back({slot, 0, std::nullopt});
            program->pixel.buffers.resize(1);
            program->pixel.buffers[0].reg = 9;
            for (const auto& [id, value] : values) {
                program->pixel.buffers[0].constants.push_back({id, static_cast<u16>(block.bytes.size()), 4, 0});
                const auto bytes = std::bit_cast<std::array<u8, 4>>(value);
                block.bytes.insert(block.bytes.end(), bytes.begin(), bytes.end());
            }
            m.data.blocks.push_back(block);
            m.program = program;
            return OwDescribeMaterial(m);
        };
        const Desc glows = graph(0x0210F9B411C129C6ull, {{0xE1443A4E, 6.0f}, {0x7F20AFED, 2.0f}, {0x96430AD8, 0.5f}});
        CHECK(glows.texture(Desc::kEmission) == data.texture(kGlow));
        CHECK_FALSE(glows.emissionIsMask);
        CHECK(glows.emissionScale == 8.0f);
        CHECK(glows.hair.flicker == 0.75f);
        CHECK(glows.maps[Desc::kGlowNoise].scale.x == 0.5f);
        CHECK(glows.texture(Desc::kHighlightMask) == data.texture(kMask));
        CHECK_FALSE(glows.hair.occluded);
        const Desc trim = graph(0x0210E1C4B156EA11ull, {{0xE1443A4E, 0.25f}, {0x27026181, 1.5f}});
        CHECK(trim.hair.roots == OwHairDesc::Roots::Overlay);
        CHECK(trim.hair.rim.x == 0.25f);
        CHECK(trim.hair.rimPower == 1.5f);
        CHECK(trim.texture(Desc::kEmission) == 0);
        CHECK(graph(0x0210A7846F360520ull, {}).hair.roots == OwHairDesc::Roots::Darken);

        data = With({slots::kFurColor, slots::kFurNoise, slots::kStrandMask});
        data.constants = {{constants::kFurEdge[1], {0.2f}}, {constants::kFurHighlight, {1.0f, 0.5f, 1.0f, 3.0f}}};
        const Desc fur = OwDescribeMaterial(Made(sources::kFur, data));
        CHECK(fur.hair.fur.on);
        CHECK(fur.hair.fur.through == 0.2f);
        CHECK(fur.hair.fur.highlight.w == 3.0f);
        CHECK(fur.texture(Desc::kStrandNoise) == data.texture(slots::kFurNoise));
    }
    SECTION("Skin has a second colour, a bend and a lookup") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kPacked, slots::kSkinColor,
                                       slots::kSkinCurvature, slots::kSkinDiffusion});
        const Desc map = OwDescribeMaterial(Made(sources::kSkin, data));
        CHECK(map.kind == Desc::Kind::Skin);
        CHECK(map.alpha == Desc::Alpha::Opaque);
        CHECK(map.texture(Desc::kSkinColor) == data.texture(slots::kSkinColor));
        CHECK(map.texture(Desc::kSkinCurvature) == data.texture(slots::kSkinCurvature));
        CHECK(map.texture(Desc::kSkinTable) == data.texture(slots::kSkinDiffusion));
        CHECK_FALSE(map.curvatureFromColor);
        data.constants.push_back(
            {owm::constants::kSkinCurvatureFromColor, {std::bit_cast<f32>(1u)}});
        CHECK(OwDescribeMaterial(Made(sources::kSkin, data)).curvatureFromColor);
    }
    SECTION("A graph without a colour shows the first map that may be one") {
        constexpr u32 kOwn = 0x12345678u, kOther = 0x23456789u;
        OwMaterial m = Read(Made(sources::kGraph, With({kOwn, slots::kBaseNormal, kOther})), 0,
                            {slots::kBaseNormal, kOther, kOwn});
        const std::vector<owm::Guid> found = OwPictureCandidates(m);
        REQUIRE(found.size() == 2);
        CHECK(found[0] == m.data.texture(kOther));
        CHECK(OwDescribeMaterial(m).texture(Desc::kBaseColor) == 0);
        m.picture = found[0];
        CHECK(OwDescribeMaterial(m).texture(Desc::kBaseColor) == found[0]);
        CHECK(OwDescribeMaterial(m).maps[Desc::kBaseColor].color);
        CHECK(OwPictureCandidates(Read(Made(sources::kHero, With({slots::kBaseColor, kOwn})), 0,
                                       {slots::kBaseColor, kOwn}))
                  .empty());
    }
    SECTION("A rim tint needs its flag as well as its map") {
        owm::MaterialData data = With({slots::kBaseColor, slots::kRimMask});
        CHECK(OwDescribeMaterial(Made(sources::kHero, data)).texture(Desc::kRimMask) == 0);
        data.constants.push_back({owm::constants::kRimTints, {1.0f, 0.0f}});
        data.constants.push_back({owm::constants::kRimColor[0], {0.5f, 0.25f, 0.0f}});
        data.constants.push_back({owm::constants::kRimExponent[0], {3.0f}});
        const Desc d = OwDescribeMaterial(Made(sources::kHero, data));
        CHECK(d.texture(Desc::kRimMask) == data.texture(slots::kRimMask));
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
        owm::MaterialData data =
            With({slots::kDiffuseColor, slots::kStrandNoise, slots::kStrandDirection});
        // The first dye goes from black to red up to a half and on to yellow;
        // the second is blue throughout.
        const auto rows = [&](u32 id, std::vector<f32> v) {
            data.constants.push_back({id, std::move(v)});
        };
        rows(constants::kDyeOffset[0], {0, 0, 0, 0, 0, 0, 1, 0});
        rows(constants::kDyeSlope[0], {1, 0, 0, 2, 0, 0, 0, 1});
        rows(constants::kDyeOffset[1], {1, 0, 0, -1, 0, 0, 1, 0});
        rows(constants::kDyeSlope[1], {0, 1, 0, 2, 0, 0, 0, 1});
        data.constants.push_back({constants::kDyeKinks, {0.5f, 0.5f, 0.5f, 0.51f}});
        const Vector3f grey{0.25f, 0.25f, 0.25f};
        const auto hairOf = [&] { return OwDescribeMaterial(Made(sources::kHair, data)).hair; };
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
    hidden.left = OwSurface::Left::ByLook;
    CHECK(OwModelAdapter(model, {shown, hidden}).Geosets().size() == 1);
    CHECK(OwModelAdapter(model, {shown, shown}).Geosets().size() == 2);
    // A model of nothing but such parts is still a model to see.
    CHECK(OwModelAdapter(model, {hidden, hidden}).Geosets().size() == 2);
    // What is there to be bumped into can be shown, and is not to begin with.
    OwModelAdapter::Surface unseen;
    unseen.left = OwSurface::Left::Unseen;
    OwModelAdapter bumped(model, {unseen, hidden});
    REQUIRE(bumped.Geosets().size() == 1);
    CHECK_FALSE(bumped.Shown(0));
    CHECK(bumped.GetBounds().valid);
    REQUIRE(bumped.Parts().size() == 2);
    CHECK(bumped.Parts()[1].left == OwSurface::Left::Unseen);
    bumped.SetPartShown(1, true);
    CHECK(bumped.Shown(0));
}

TEST_CASE("A submesh is drawn with one of its parts and all that it needs", "[ow]") {
    // A hat, the hair for under it and the hair without one.
    constexpr u32 kHat = 0x1000019D, kUnder = 0xBA, kFull = 0xA0, kUnused = 7;
    OwPiece body;
    body.model = Strip(3);
    owm::Submesh& mesh = body.model.submeshes[0];
    body.model.partIds = {kFull, kUnused, kUnder, kHat};
    body.partNames = {"hair", "nothing", "", "hat"};
    body.model.submeshes.resize(4, mesh);
    body.model.submeshes[1].parts = 0b1000;
    body.model.submeshes[2].parts = 0b0100;
    body.model.submeshes[2].neededParts = 0b1000;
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
    CHECK(hidden(adapter) == std::vector<u8>{0, 0, 0, 0});
    // The whole of it, then what the mesh uses in the model's order.
    REQUIRE(adapter.Parts().size() == 4);
    CHECK_FALSE(adapter.Parts()[0].id.has_value());
    CHECK(adapter.Parts()[1].id == kFull);
    CHECK_FALSE(adapter.Parts()[1].shown);
    CHECK(adapter.Parts()[2].id == kUnder);
    CHECK(adapter.Parts()[1].name == "hair");
    CHECK(adapter.Parts()[2].name.empty());
    CHECK(adapter.Parts()[3].name == "hat");
    adapter.SetPartShown(1, true);
    CHECK(hidden(adapter).empty());
    adapter.SetPartShown(3, false);
    CHECK(hidden(adapter) == std::vector<u8>{0, 1, 1, 0});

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

TEST_CASE("What a model's rig lets go of hangs from what its clip moves", "[ow]") {
    // A rod out to the side, on a hinge at its near end.
    OwAssembly assembly;
    OwPiece& piece = assembly.pieces.emplace_back();
    piece.model = Strip(2);
    owm::RagdollShape held, rod;
    held.form = owm::RagdollShape::Form::Sphere;
    held.partial = owm::BodyMotion::Kinematic;
    held.radius = 0.1f;
    rod.bone = 1;
    rod.partial = owm::BodyMotion::Dynamic;
    rod.a = {0.2f, 0.0f, 0.0f};
    rod.b = {0.8f, 0.0f, 0.0f};
    rod.radius = 0.05f;
    piece.model.ragdoll.shapes = {held, rod};
    owm::RagdollJoint joint;
    joint.kind = owm::RagdollJoint::Kind::Revolute;
    joint.child = 1;
    joint.lower = -3.0f;
    joint.upper = 3.0f;
    joint.friction = 0.1f;
    piece.model.ragdoll.joints = {joint};
    OwModelAdapter adapter(std::move(assembly));
    const auto stagesOf = [&] {
        ::whiteout::flakes::renderer::animation::PoseStageList stages;
        adapter.CreatePoseStages(stages);
        return stages;
    };
    if (stagesOf().empty())
        SKIP("a build without physics");
    const auto parents = adapter.GetSkeleton().nodeParents;
    rm::FrameState posed = adapter.Evaluate(PoseRequest{});
    REQUIRE(posed.boneWorldMatrices.size() == 3); // the basis and two bones
    CHECK(posed.heldNodes.empty());
    const Vector3f tip{1.0f, 0.0f, 0.0f};
    const f32 level = Transformed(posed.boneWorldMatrices[2], tip).z;
    const Hung hung = Hang(stagesOf(), parents, posed, 600);
    CHECK(Transformed(hung.pose.boneWorldMatrices[2], tip).z < level - 0.9f);
    CHECK(hung.moved < 0.02f); // The near end stays where it hangs.
    // One the clip poses itself does not.
    posed.heldNodes = {0, 0, 1};
    const Hung kept = Hang(stagesOf(), parents, posed, 60);
    CHECK_THAT(Transformed(kept.pose.boneWorldMatrices[2], tip).z, WithinAbs(level, 1e-3));
}

TEST_CASE("Blend trees say what a clip is layered on, and what a body idles by", "[ow]") {
    using Kind = owm::BlendNode::Kind;
    using Test = owm::TreeTest;
    constexpr owm::Guid kIdle = 0x0A00000000000001ull, kRun = 0x0A00000000000002ull,
                        kAim = 0x0A00000000000003ull, kRunAim = 0x0A00000000000004ull,
                        kReload = 0x0A00000000000005ull, kWave = 0x0A00000000000006ull;
    constexpr owm::Guid kTree = 0x0400000000000001ull, kSkeleton = 0x0E00000000000001ull;
    constexpr u32 kMovement = 0x18, kStanding = 9;
    const auto clip = [](owm::Guid guid, bool loops = true) {
        owm::BlendNode node;
        node.kind = Kind::Clip;
        node.clip.value = guid;
        node.loops = loops;
        return node;
    };
    const auto child = [](u32 node, std::optional<i32> condition = {}) {
        owm::BlendNode::Child out;
        out.node = node;
        out.condition = condition;
        return out;
    };
    // Standing or running, each with its own aim over it, and over both whatever is
    // called 7, which nothing asks for.
    owm::BlendTree body;
    body.nodes.resize(1);
    body.nodes[0].kind = Kind::StateMachine;
    body.nodes[0].children = {child(1, 1), child(2)};
    body.nodes[0].layers = {child(5)};
    body.nodes.push_back(clip(kIdle));
    body.nodes.push_back(clip(kRun));
    body.nodes[1].layers = {child(3)};
    body.nodes[2].layers = {child(4)};
    body.nodes.push_back(clip(kAim));
    body.nodes.push_back(clip(kRunAim));
    body.nodes.push_back({});
    body.nodes[5].kind = Kind::Alias;
    body.nodes[5].alias.value = 7;
    Test stands;
    stands.kind = Test::Kind::Category;
    stands.operands[0].value.value = kMovement;
    stands.operands[1].value.value = kStanding;
    body.tests = {stands};
    // An item's own clip in a tree that others share.
    owm::BlendTree once;
    once.nodes.push_back(clip(0, false));
    once.nodes[0].clip.own = 1;

    owm::BlendTreeSet set;
    set.root = 5;
    set.skeleton = kSkeleton;
    set.items.resize(3);
    set.items[0].alias = 5;
    set.items[0].tree = kTree;
    set.items[1].alias = 7;
    set.items[1].tree = kTree + 1;
    set.items[1].clips = {kReload};
    set.items[1].skeleton = kSkeleton + 1;
    set.items[2].alias = 8; // for a script to play
    set.items[2].tree = kTree + 1;
    set.items[2].clips = {kWave};
    const auto fullBody = [&](owm::Guid guid) { return guid == kIdle || guid == kRun; };
    OwClipRoles roles = OwRolesIn(set, {{kTree, body}, {kTree + 1, once}}, fullBody);
    CHECK(roles.idle == kIdle);
    CHECK(roles.clips[kIdle].over == 0);
    CHECK(roles.clips[kAim].over == kIdle);
    CHECK(roles.clips[kRunAim].over == kRun);
    CHECK(roles.clips[kReload].over == kIdle);
    CHECK(roles.clips[kWave].over == kIdle);
    CHECK_FALSE(roles.clips[kRun].once);
    CHECK(roles.clips[kReload].once);
    CHECK(roles.clips[kIdle].skeleton == kSkeleton);
    CHECK(roles.clips[kReload].skeleton == kSkeleton + 1);
    // In a skin with an idle of its own.
    const OwSkins skins({{20, {{kIdle, kIdle + 8}}}});
    roles = OwRolesIn(set, {{kTree, body}, {kTree + 1, once}},
                      [&](owm::Guid guid) { return guid == kIdle + 8 || guid == kRun; },
                      OwWorn(skins.Find(20)));
    CHECK(roles.idle == kIdle + 8);
    CHECK(roles.clips[kAim].over == kIdle + 8);

    // As the gallery has a hero come on, turn round and then stand.
    owm::BlendTree arrives;
    arrives.nodes.resize(1);
    arrives.nodes[0].kind = Kind::Sequence;
    arrives.nodes[0].children = {child(1), child(2), child(3), child(4)};
    arrives.nodes.push_back(clip(kWave, false));
    arrives.nodes.push_back(clip(0, false)); // a step that an item leaves out
    arrives.nodes.push_back(clip(kIdle));
    arrives.nodes.push_back(clip(kRun));
    owm::BlendTreeSet looked;
    looked.root = 5;
    looked.items.resize(1);
    looked.items[0].alias = 5;
    looked.items[0].tree = kTree;
    const auto any = [](owm::Guid) { return true; };
    CHECK(OwRolesIn(looked, {{kTree, arrives}}, any).idle == kIdle);
    arrives.nodes[0].children = {child(1), child(2)};
    CHECK(OwRolesIn(looked, {{kTree, arrives}}, any).idle == kWave);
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

TEST_CASE("An installed Overwatch stack has a layer for each of its textures", "[ow][install]") {
    Install install;
    // What Tracer wears, with a small pattern for each number in its mask.
    const std::vector<owm::Guid> guids{0x0E00000000004023ull};
    const auto materials = install.cache.Materials(guids);
    REQUIRE(materials[0]);
    const OwSurfaceDesc desc = OwDescribeMaterial(*materials[0]);
    CHECK(desc.detailByNumber);
    REQUIRE(desc.detailStack.size() == 8);
    const auto bundle = OwReadTexture(install.reader, OwStackPath(desc.detailStack));
    REQUIRE(bundle);
    const auto stack = OwDecodeTexture(*bundle);
    REQUIRE(stack);
    CHECK(stack->layerCount() == 8);
    CHECK(stack->mipCount() > 1);
    CHECK_FALSE(stack->isSrgb());
}

TEST_CASE("A League skin is dyed as its team is", "[ow][install]") {
    Install install;
    constexpr owm::Guid kGray = 0x0A500000000049A7ull, kTeams = 0x0A508019000049A7ull;
    const auto dyed = [&](owm::Guid skin) {
        const auto adapter = install.Open(skin);
        REQUIRE(adapter);
        std::vector<OwTeamDyes> out;
        for (usize g = 0; g < adapter->Geosets().size(); ++g)
            if (const OwSurfaceDesc& desc = adapter->SurfaceOf(g).desc; desc.team.on)
                out.push_back(desc.team);
        return out;
    };
    CHECK(dyed(kGray).empty());
    const auto worn = dyed(kTeams);
    REQUIRE_FALSE(worn.empty());
    CHECK(std::ranges::any_of(worn[0].dyes, [](const OwTeamDyes::Dye& dye) { return dye.ramps[0].slope.x != 0.0f; }));
    // And the skin without a team stays as it was.
    CHECK(dyed(kGray).empty());

    const auto adapter = install.Open(kTeams);
    const auto decode = [&](const std::string& path) {
        const auto bundle = OwReadTexture(install.reader, path);
        REQUIRE(bundle);
        auto texture = OwDecodeTexture(*bundle);
        REQUIRE(texture);
        return std::move(*texture);
    };
    for (usize g = 0; g < adapter->Geosets().size(); ++g) {
        const OwSurfaceDesc& desc = adapter->SurfaceOf(g).desc;
        if (!desc.team.on)
            continue;
        const auto shares = decode(OwAssetPath(desc.texture(OwSurfaceDesc::kTeamShares)));
        const auto pile = decode(OwPilePath(desc.texture(OwSurfaceDesc::kTeamShares)));
        CHECK(pile.layerCount() == 1);
        CHECK(pile.width() == 500);
        CHECK(pile.height() == 10 * shares.layerCount());
        const auto index = decode(OwAssetPath(desc.texture(OwSurfaceDesc::kTeamIndex)));
        const auto numbers = decode(OwNumbersPath(desc.texture(OwSurfaceDesc::kTeamIndex)));
        CHECK(static_cast<int>(index.format()) == static_cast<int>(numbers.format()));
        CHECK(std::ranges::equal(index.mipData(0), numbers.mipData(0)));
        CHECK(std::ranges::any_of(index.mipData(0), [](u8 texel) { return texel != 0; }));
        break;
    }
}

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
    REQUIRE_FALSE(kept->LooksOf(kTracerModel).empty());
    CHECK(kept->LooksOf(kTracerModel)[0].look == read->LooksOf(kTracerModel)[0].look);
    // A low table, a bench and a railing, whose keys thousands of objects share.
    const std::pair<owm::Guid, owm::Guid> known[] = {{0x0D00000000002E8E, 0x0980000000003980},
                                                     {0x0D0000000000EB9A, 0x09800000000108D8},
                                                     {0x0D000000000011C2, 0x0980000000003E39}};
    for (const auto& [model, look] : known) {
        INFO("model " << std::hex << model);
        REQUIRE_FALSE(read->LooksOf(model).empty());
        CHECK(read->LooksOf(model)[0].look == look);
        CHECK(read->LooksOf(model)[0].onMaps > 0);
    }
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
            CHECK(soft->maps == solid.maps);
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
            adapter->MapsOf(g)[Desc::kNormal] >= 0)
            normals.insert(adapter->MapsOf(g)[Desc::kNormal]);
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
                if (sequences[s].sets == 0)
                    continue; // An intro may well have Reinhardt's hammer unfold.
                const auto& commands = sequences[s].effect.children;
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
    std::vector<std::vector<f32>> colors;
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

TEST_CASE("An Overwatch hero idles as in the gallery, with its weapon in hand", "[ow][install]") {
    Install install;
    struct Idle {
        owm::Guid hero;
        u64 clip;
    };
    for (const Idle& idle : {Idle{kTracer, 0xC088}, Idle{kReinhardt, 0xBCE8}, Idle{kAna, 0xBC6E}}) {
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

// A test each for a third of the heroes, to be run beside each other.
TEMPLATE_TEST_CASE_SIG("Every Overwatch hero idles on and on and has what it can unlock",
                       "[ow][install][heroes]", ((usize Third), Third), 0, 1, 2) {
    Install install;
    install.reader.SetListfilePath(std::string(WDX_LISTFILE_DIR) + "/overwatch.csv");
    std::vector<owm::Guid> heroes;
    install.reader.ForEachStoredFile([&](std::string_view path) {
        if (const owm::Guid guid = OwGuidOfPath(path); owm::assetType(guid) == owm::AssetType::Hero)
            heroes.push_back(guid);
    });
    std::ranges::sort(heroes);
    heroes.erase(std::unique(heroes.begin(), heroes.end()), heroes.end());
    owm::Parser parser;
    usize playable = 0;
    for (const owm::Guid guid : heroes) {
        const auto hero = parser.parseHero(*install.reader.ReadFile(OwAssetPath(guid)));
        if (!hero || !hero->playable)
            continue;
        if (playable++ % 3 != Third)
            continue;
        CAPTURE(guid);
        const auto adapter = install.Open(guid);
        REQUIRE(adapter);
        REQUIRE(adapter->Animation());
        const OwAnimation& animation = *adapter->Animation();
        REQUIRE(animation.Rest() >= 0);
        const auto& rest = animation.Sequences()[static_cast<usize>(animation.Rest())];
        const auto unlocked = std::ranges::count(animation.Sequences(), 0u, &OwAnimation::Sequence::sets);
        std::printf("[ow] idle %llX.075 %llX.006 %.1f s, %zu clips, %zu of unlocks\n",
                    static_cast<unsigned long long>(owm::assetIndex(guid)),
                    static_cast<unsigned long long>(owm::assetIndex(rest.guid)), rest.info.duration,
                    animation.Sequences().size(), static_cast<usize>(unlocked));
        for (const OwPiece& piece : adapter->Pieces())
            if (piece.beside)
                std::printf("[ow]     beside it %s, %llX.003 as %llX.01C, in %zu clips\n", piece.name.c_str(),
                            static_cast<unsigned long long>(owm::assetIndex(piece.entity)),
                            static_cast<unsigned long long>(owm::assetIndex(piece.identifier)),
                            static_cast<usize>(std::ranges::count_if(
                                animation.Sequences(), [&](const OwAnimation::Sequence& sequence) {
                                    return std::ranges::find(sequence.effect.children, piece.identifier,
                                                             &owm::ChildCommand::child) !=
                                           sequence.effect.children.end();
                                })));
        CHECK(rest.idle);
        CHECK(rest.group == OwAnimation::Group::FullBody);
        CHECK_FALSE(rest.once);
        CHECK(rest.info.duration >= 1.9f);
        CHECK(unlocked > 0);
    }
    CHECK(playable > 0);
}

TEST_CASE("An Overwatch hero has the clips of its unlocks, on the body they are for", "[ow][install]") {
    Install install;
    const auto of = [&](owm::Guid guid, u64 clip) -> const OwAnimation::Sequence* {
        static std::map<owm::Guid, std::shared_ptr<OwModelAdapter>> open;
        auto& adapter = open[guid];
        if (!adapter)
            adapter = install.Open(guid);
        REQUIRE(adapter);
        REQUIRE(adapter->Animation());
        const auto clips = adapter->Animation()->Sequences();
        const auto it = std::ranges::find_if(clips, [&](const auto& sequence) {
            return owm::assetIndex(sequence.guid) == clip;
        });
        return it == clips.end() ? nullptr : &*it;
    };
    // Dance, At Ease and the pose of that name; a skin has them too.
    constexpr u64 kDance = 0x4309, kIntro = 0xDFA1;
    for (const owm::Guid guid : {kAna, kCaptainAmari}) {
        CAPTURE(guid);
        const auto* dance = of(guid, kDance);
        REQUIRE(dance);
        CHECK(dance->sets == 0);
        CHECK(dance->madeFor);
        const auto* intro = of(guid, kIntro);
        REQUIRE(intro);
        CHECK(intro->once);
        CHECK(intro->madeFor);
    }
    // D.Va's mech does her emotes; the poses and intros are her own.
    constexpr u64 kBow = 0x40AD, kSelfie = 0x437A, kPeace = 0x39AE;
    CHECK(of(kMech, kBow));
    CHECK_FALSE(of(kDVa, kBow));
    for (const u64 clip : {kSelfie, kPeace}) {
        CAPTURE(clip);
        CHECK(of(kDVa, clip));
        CHECK_FALSE(of(kMech, clip));
    }
}

TEST_CASE("An Overwatch hero's clips and pieces go by the listfile's names", "[ow][install]") {
    Install install;
    install.reader.SetListfilePath(std::string(WDX_LISTFILE_DIR) + "/overwatch.csv");
    const auto adapter = install.Open(kTracer);
    REQUIRE(adapter);
    REQUIRE(adapter->Animation());
    const auto clips = adapter->Animation()->SequenceTable();
    std::set<std::string> names;
    for (usize s = 0; s < clips.size(); ++s) {
        INFO(clips[s].name);
        CHECK_FALSE(adapter->Animation()->Sequences()[s].name.empty());
        CHECK(names.insert(clips[s].name).second);
    }
    CHECK(names.contains("melee"));
    usize pistols = 0;
    for (const OwPiece& piece : adapter->Pieces())
        pistols += piece.name == "pulse_pistol" ? 1 : 0;
    CHECK(pistols == 2);
    CHECK(adapter->Pieces()[0].name == "body");

    // The mech holds its pilot and its guns; a skin's own is named as the hero's.
    for (const owm::Guid mech : {kMech, kSkinnedMech}) {
        CAPTURE(mech);
        const auto meka = install.Open(mech);
        REQUIRE(meka);
        const auto pilot =
            std::ranges::find(meka->Parts(), std::optional<u32>(0x65), &OwModelAdapter::Part::id);
        REQUIRE(pilot != meka->Parts().end());
        CHECK(pilot->name == "pilot");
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
    // That of the gallery, not of the menus' usual set, which is the mech's with her inside it.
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

TEST_CASE("Bastion's bird is only in the clips that place it", "[ow][install]") {
    Install install;
    const auto adapter = install.Open(kBastion);
    REQUIRE(adapter);
    REQUIRE(adapter->Animation());
    // That of the gallery; the one he has in a match is placed by emotes and intros alone.
    const auto birdCalled = [&](u64 identifier) {
        return std::ranges::find_if(adapter->Pieces(), [&](const OwPiece& piece) {
            return piece.beside && piece.animation &&
                   owm::assetIndex(piece.identifier) == identifier;
        });
    };
    const auto bird = birdCalled(0xA74D), other = birdCalled(0x948);
    REQUIRE(bird != adapter->Pieces().end());
    REQUIRE(other != adapter->Pieces().end());
    CHECK(bird->shown);
    for (const OwAnimation::Sequence& sequence : adapter->Animation()->Sequences()) {
        const auto places = [&](const OwPiece& piece) {
            return std::ranges::find(sequence.effect.children, piece.identifier,
                                     &owm::ChildCommand::child) != sequence.effect.children.end();
        };
        CAPTURE(sequence.guid);
        CHECK_FALSE((places(*bird) && places(*other)));
        if (places(*other))
            CHECK(sequence.sets == 0);
    }
    usize with = 0;
    const usize clips = adapter->Animation()->Sequences().size();
    for (usize s = 0; s < clips; ++s)
        with += adapter->Animation()
                    ->PlayOf(bird->identifier, *bird->animation,
                             {.sequence = static_cast<i32>(s), .timeMs = 500})
                    .sequence >= 0;
    std::printf("[ow] Bastion's bird is in %zu of %zu clips\n", with, clips);
    CHECK(with > 0);
    CHECK(with < clips / 2);
}

TEST_CASE("Overwatch heroes' straps and tails swing, and come to rest", "[ow][install]") {
    Install install;
    // Tracer's one tuft has no weight, so nothing but her moves it.
    for (const owm::Guid hero : {kMercy, kLucio, kJunkerQueen}) {
        CAPTURE(hero);
        const auto adapter = install.Open(hero);
        REQUIRE(adapter);
        REQUIRE(adapter->Pieces()[0].model.ragdoll.hasPartial());
        ::whiteout::flakes::renderer::animation::PoseStageList stages;
        adapter->CreatePoseStages(stages);
        if (stages.empty())
            SKIP("a build without physics");
        const ClipRef play{.sequence = adapter->RestSequence(), .timeMs = 0};
        PoseRequest req;
        req.clips = std::span<const ClipRef>(&play, 1);
        // The rigs alone: the cloth is after them.
        const Hung hung = Hang(std::span(stages).first(1), adapter->GetSkeleton().nodeParents,
                               adapter->Evaluate(req), 300);
        std::printf("[ow] %llx: its rig hangs %.3f m and %.3f of an axis from the clip, %.5f m in "
                    "the last frame\n",
                    static_cast<unsigned long long>(hero), hung.moved, hung.turned, hung.last);
        CHECK(hung.turned > 0.001f);
        CHECK(hung.moved < 0.5f);
        CHECK(hung.last < 0.002f);
    }
}

TEST_CASE("Overwatch clips are played as they were made", "[ow][install]") {
    // What a clip leaves a bone's length at is how it is at rest, once the skeleton that
    // the clip was made for has been taken out of it.
    Install install;
    for (const owm::Guid guid : {kDVa, kAna, kCaptainAmari, kJunkerQueen}) {
        CAPTURE(guid);
        const auto adapter = install.Open(guid);
        REQUIRE(adapter);
        REQUIRE(adapter->Animation());
        const OwAnimation& animation = *adapter->Animation();
        const auto& bones = adapter->Pieces()[0].model.skeleton.bones;
        usize layered = 0, elsewhere = 0, once = 0, other = 0;
        for (const OwAnimation::Sequence& sequence : animation.Sequences()) {
            layered += sequence.group != OwAnimation::Group::FullBody;
            elsewhere += sequence.over >= 0 && sequence.over != animation.Rest();
            once += sequence.once;
            other += sequence.madeFor != nullptr;
        }
        const ClipRef play{.sequence = animation.Rest(), .timeMs = 0};
        std::vector<owm::BoneTransform> pose;
        REQUIRE(animation.Pose(std::span<const ClipRef>(&play, 1), pose));
        usize still = 0, limbs = 0;
        for (usize b = 0; b < bones.size(); ++b) {
            if (bones[b].parent <= 0 || bones[b].cloth)
                continue;
            const Vector3f off = Minus(pose[b].translation, bones[b].local.translation);
            ++limbs;
            still += std::sqrt(Dot(off, off)) < 0.02f;
        }
        const usize clips = animation.Sequences().size();
        std::printf("[ow] %llx idles by %llX; of %zu clips %zu are played once and %zu say what "
                    "they were made for; %zu of %zu layered ones lie over another clip; %zu of %zu "
                    "bones at their length\n",
                    static_cast<unsigned long long>(guid),
                    static_cast<unsigned long long>(owm::assetIndex(
                        animation.Sequences()[static_cast<usize>(animation.Rest())].guid)),
                    clips, once, other, elsewhere, layered, still, limbs);
        CHECK(elsewhere > 0);
        CHECK(once > 0);
        CHECK(once < clips);
        CHECK(other > clips / 2);
        CHECK(still * 10 > limbs * 7);
    }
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
    const auto [now, moved, last, turned] = Hang(stages, parents, adapter->Evaluate(req), 300);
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
