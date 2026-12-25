// ============================================================================
// The conversion library's shared plumbing, and each exporter end to end.
//
// Device-free and corpus-free: the textures are made in memory, the model is
// a hand-built quad, and every file lands in a temporary folder.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "export/baked_texture.h"
#include "export/export_common.h"
#include "export/fbx_export.h"
#include "export/gltf_export.h"
#include "export/m3_export.h"
#include "export/mdx_export.h"
#include "export/mdx_save.h"
#include "export/obj_export.h"
#include "export/texture_codec.h"
#include "export/texture_io.h"

#include "io/mdx_model_adapter.h"
#include "io/wem/interchange_import.h"
#include "renderer/model/model_source_utils.h"
#include "io/wem/wem_export.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/textures/bmp/writer.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <variant>

using namespace whiteout;
using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

namespace {

/// A folder of its own under the system temp directory, removed afterwards.
struct TempDir {
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("viewer_convert_test_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path path;
};

/// One quad over one bone, one classic layer.
mdx::Model QuadModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "convert_fixture";
    model.modelExtent.minimum = Vector3f{-1, -1, 0};
    model.modelExtent.maximum = Vector3f{1, 1, 0};
    model.modelExtent.boundsRadius = 1.5f;

    mdx::Texture texture;
    texture.fileName = "textures\\white.blp";
    model.textures.push_back(texture);

    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.alpha = 1.0f;
    mdx::Material material;
    material.layers.push_back(layer);
    model.materials.push_back(material);

    mdx::Geoset geoset;
    geoset.vertexPositions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    geoset.vertexNormals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    geoset.textureCoordinateSets.push_back({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.faceTypeGroups = {4};
    geoset.faceGroups = {6};
    geoset.vertexGroups = {0, 0, 0, 0};
    geoset.matrixGroups = {1};
    geoset.matrixIndices = {0};
    geoset.materialId = 0;
    geoset.extent = model.modelExtent;
    model.geosets.push_back(std::move(geoset));

    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.node.type = mdx::Node::NodeType::Bone;
    root.geosetId = 0;
    model.bones.push_back(root);
    model.pivotPoints.push_back(Vector3f{0, 0, 0});
    return model;
}

/// A checker of fully clear and fully solid 2x2 cells in alpha, over a red
/// ramp — the alpha a keyed bake must keep binary.
tx::Texture KeyedChecker(u32 size) {
    tx::Texture texture = tx::Texture::create2D(tx::PixelFormat::RGBA8, size, size, 1);
    const std::span<u8> px = texture.mipData(0);
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const std::size_t at = (static_cast<std::size_t>(y) * size + x) * 4;
            px[at] = static_cast<u8>(x * 255 / (size - 1));
            px[at + 1] = 128;
            px[at + 2] = 64;
            px[at + 3] = ((x / 2 + y / 2) % 2 == 0) ? 255 : 0;
        }
    }
    return texture;
}

/// The distinct alpha values of level @p mip of a written `.dds`.
std::set<u8> AlphaValues(const std::vector<u8>& dds, u32 mip) {
    TextureDecode decoded = DecodeTexture(dds, ".DDS");
    REQUIRE(decoded.texture.has_value());
    const tx::Texture rgba = decoded.texture->copyAsFormat(tx::PixelFormat::RGBA8);
    REQUIRE(rgba.mipCount() > mip);
    std::set<u8> values;
    const std::span<const u8> px = rgba.mipData(mip);
    for (std::size_t i = 3; i < px.size(); i += 4)
        values.insert(px[i]);
    return values;
}

} // namespace

TEST_CASE("an id-addressed texture's key round-trips to its file id", "[convert]") {
    wem::TextureRef byFileId;
    byFileId.key = wem::TextureFileDataId{158949};
    CHECK(TextureIdKey(byFileId) == "#158949");
    const ContentRef ref = ContentRefForKey(TextureIdKey(byFileId));
    CHECK(ref.IsFileId());
    CHECK(ref.fileId == 158949u);

    wem::TextureRef bySno;
    bySno.key = wem::TextureSnoId{/*group=*/44, /*id=*/4242};
    CHECK(TextureIdKey(bySno) == "#4242");
    CHECK(ContentRefOf(bySno).fileId == 4242u);

    wem::TextureRef byPath;
    byPath.path = "Textures\\Footman.blp";
    byPath.key = wem::TexturePath{byPath.path};
    CHECK(TextureIdKey(byPath).empty());
    CHECK(ContentRefForKey(byPath.path).IsPath());
    CHECK(ContentRefForKey("#").IsPath()); // a lone '#' names no id
}

TEST_CASE("texture counters sum every field", "[convert]") {
    TextureExportCounters total{1, 2, 3, 4, 5};
    total += TextureExportCounters{10, 20, 30, 40, 50};
    CHECK(total.exported == 11);
    CHECK(total.skipped == 22);
    CHECK(total.failed == 33);
    CHECK(total.unused == 44);
    CHECK(total.inWar3Mod == 55);
}

// What an FBX ripped from a game names its maps as.
TEST_CASE("a BMP decodes by its name and by its magic", "[convert]") {
    const tx::Texture source = KeyedChecker(8);
    tx::bmp::Writer writer;
    const std::vector<u8> bmp = writer.write(source);
    REQUIRE_FALSE(bmp.empty());
    CHECK(renderer::model::SniffTextureExtension(bmp) == ".bmp");
    const TextureDecode decoded = DecodeTexture(bmp, ".BMP");
    INFO(decoded.problem);
    REQUIRE(decoded.texture.has_value());
    const tx::Texture rgba = decoded.texture->copyAsFormat(tx::PixelFormat::RGBA8);
    REQUIRE(rgba.width() == 8);
    REQUIRE(rgba.height() == 8);
    const std::span<const u8> a = source.mipData(0);
    const std::span<const u8> b = rgba.mipData(0);
    CHECK(std::equal(a.begin(), a.end(), b.begin(), b.end()));
}

TEST_CASE("a decode reports why it failed instead of throwing", "[convert]") {
    const std::vector<u8> junk = {1, 2, 3, 4};
    const TextureDecode unknown = DecodeTexture(junk, ".xyz");
    CHECK_FALSE(unknown.texture.has_value());
    CHECK_FALSE(unknown.problem.empty());
    CHECK_FALSE(static_cast<bool>(EncodeTextureAs(KeyedChecker(8), ".nope")));
}

TEST_CASE("a keyed bake keeps a binary alpha down its whole chain", "[convert][mips]") {
    const BakedTexture keyed(KeyedChecker(64), tx::PixelFormat::BC3,
                             {tx::TextureKind::Diffuse, tx::TextureKind::BinaryMask, true});
    const EncodedTexture encoded = EncodeBaked(keyed);
    INFO(encoded.problem);
    REQUIRE(static_cast<bool>(encoded));
    CHECK(encoded.note.empty());
    for (u32 mip = 0; mip < 4; ++mip) {
        INFO("mip " << mip);
        for (const u8 alpha : AlphaValues(encoded.bytes, mip))
            CHECK((alpha == 0 || alpha == 255));
    }

    // The same pixels box-filtered, as every bake was before it declared a
    // kind: the smaller levels go soft.
    const EncodedTexture boxed =
        EncodeBaked(BakedTexture::BoxFiltered(KeyedChecker(64), tx::PixelFormat::BC3));
    REQUIRE(static_cast<bool>(boxed));
    // Level 2 averages four checker cells; level 1 stays inside one.
    const std::set<u8> soft = AlphaValues(boxed.bytes, 2);
    CHECK(std::any_of(soft.begin(), soft.end(), [](u8 a) { return a != 0 && a != 255; }));
}

TEST_CASE("an authored chain is written as it was made", "[convert][mips]") {
    tx::Texture probe = tx::Texture::create2D(tx::PixelFormat::RGBA8, 16, 16, 3);
    for (u32 mip = 0; mip < probe.mipCount(); ++mip) {
        const std::span<u8> px = probe.mipData(mip);
        std::fill(px.begin(), px.end(), static_cast<u8>(mip == 1 ? 0 : 255));
    }
    const EncodedTexture encoded =
        EncodeBaked(BakedTexture::WithAuthoredChain(std::move(probe), tx::PixelFormat::BC3));
    REQUIRE(static_cast<bool>(encoded));
    // Level 1 is the black the bake authored, not the white a rebuild from
    // level 0 would give.
    CHECK(AlphaValues(encoded.bytes, 1) == std::set<u8>{0});
    CHECK(AlphaValues(encoded.bytes, 0) == std::set<u8>{255});
}

TEST_CASE("a game's own .dds is written block for block", "[convert]") {
    // A block decoded and fitted again is a little further from the picture,
    // so a file that is already what the game reads keeps its bytes.
    const EncodedTexture first = EncodeGameDds(KeyedChecker(64));
    REQUIRE(static_cast<bool>(first));
    TextureDecode read = DecodeTexture(first.bytes, ".dds");
    REQUIRE(read.texture.has_value());
    REQUIRE(read.texture->format() == tx::PixelFormat::BC3);
    // A level only its artist could have made: a rebuilt chain would not hold it.
    const std::span<u8> authored = read.texture->mipData(2);
    std::fill(authored.begin(), authored.end(), u8{0});

    const EncodedTexture again = EncodeGameDds(*read.texture);
    REQUIRE(static_cast<bool>(again));
    const TextureDecode back = DecodeTexture(again.bytes, ".dds");
    REQUIRE(back.texture.has_value());
    REQUIRE(back.texture->format() == tx::PixelFormat::BC3);
    REQUIRE(back.texture->mipCount() == read.texture->mipCount());
    for (u32 mip = 0; mip < back.texture->mipCount(); ++mip) {
        INFO("mip " << mip);
        const std::span<const u8> a = read.texture->mipData(mip);
        const std::span<const u8> b = back.texture->mipData(mip);
        CHECK(std::equal(a.begin(), a.end(), b.begin(), b.end()));
    }
}

namespace {

/// A BC3 alpha block, or one channel of BC5: every texel at entry 1, which is
/// @p value, under a first endpoint no encoder would pick for a flat block.
void FlatChannelBlock(std::span<u8> out, u8 value) {
    const u8 bytes[8] = {static_cast<u8>(value + 100), value, 0x49, 0x92, 0x24, 0x49, 0x92, 0x24};
    std::copy(std::begin(bytes), std::end(bytes), out.begin());
}

} // namespace

TEST_CASE("a bake keeps the source's blocks where it left the picture alone", "[convert]") {
    // Four blocks of one colour each, spelled as an entry between a red and a
    // blue endpoint: the encoder spells the same picture another way.
    const auto source = std::make_shared<tx::Texture>(tx::Texture::create2D(tx::PixelFormat::BC3, 8, 8, 1));
    const std::span<u8> blocks = source->mipData(0);
    REQUIRE(blocks.size() == 64);
    for (u32 block = 0; block < 4; ++block) {
        FlatChannelBlock(blocks.subspan(block * 16, 8), static_cast<u8>(40 + block));
        const u8 index = static_cast<u8>(0x55 * block);
        const u8 colour[8] = {0x00, 0xF8, 0x1F, 0x00, index, index, index, index};
        std::copy(std::begin(colour), std::end(colour), blocks.begin() + block * 16 + 8);
    }

    // The last block repainted, its alpha left as it was.
    tx::Texture picture = source->copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<u8> px = picture.mipData(0);
    for (u32 y = 4; y < 8; ++y)
        for (u32 x = 4; x < 8; ++x)
            px[(y * 8 + x) * 4 + 1] = 255;

    BakedTexture bake = BakedTexture::BoxFiltered(std::move(picture), tx::PixelFormat::BC3);
    const EncodedTexture fitted = EncodeBaked(bake);
    bake.blocksFrom = source;
    const EncodedTexture kept = EncodeBaked(bake);
    REQUIRE(static_cast<bool>(fitted));
    REQUIRE(static_cast<bool>(kept));
    CHECK(fitted.bytes != kept.bytes);

    const TextureDecode out = DecodeTexture(kept.bytes, ".dds");
    REQUIRE(out.texture.has_value());
    REQUIRE(out.texture->format() == tx::PixelFormat::BC3);
    const std::span<const u8> written = out.texture->mipData(0);
    REQUIRE(written.size() == 64);
    const auto same = [&](u32 block, u32 from, u32 count) {
        const auto at = static_cast<std::ptrdiff_t>(block * 16 + from);
        return std::equal(written.begin() + at, written.begin() + at + count, blocks.begin() + at);
    };
    for (u32 block = 0; block < 3; ++block) {
        INFO("block " << block);
        CHECK(same(block, 0, 16));
    }
    CHECK(same(3, 0, 8));
    CHECK_FALSE(same(3, 8, 8));
}

TEST_CASE("an X-in-alpha normal keeps the source's X blocks", "[convert]") {
    // Each of BC5's two channels is stored as BC3 stores its alpha, so the X a
    // StarCraft II normal reads from alpha is the source's block, not a fit.
    const auto source = std::make_shared<tx::Texture>(tx::Texture::create2D(tx::PixelFormat::BC5, 8, 8, 1));
    const std::span<u8> blocks = source->mipData(0);
    REQUIRE(blocks.size() == 64);
    for (u32 block = 0; block < 4; ++block) {
        FlatChannelBlock(blocks.subspan(block * 16, 8), static_cast<u8>(90 + block * 10));
        FlatChannelBlock(blocks.subspan(block * 16 + 8, 8), static_cast<u8>(20 + block * 10));
    }

    const tx::Texture decoded = source->copyAsFormat(tx::PixelFormat::RGBA8);
    tx::Texture picture = tx::Texture::create2D(tx::PixelFormat::RGBA8, 8, 8, 1);
    const std::span<const u8> xy = decoded.mipData(0);
    const std::span<u8> px = picture.mipData(0);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = 255;
        px[i + 1] = xy[i + 1];
        px[i + 2] = 0;
        px[i + 3] = xy[i];
    }

    BakedTexture bake = BakedTexture::BoxFiltered(std::move(picture), tx::PixelFormat::BC3);
    bake.blocksFrom = source;
    const EncodedTexture kept = EncodeBaked(bake);
    REQUIRE(static_cast<bool>(kept));
    const TextureDecode out = DecodeTexture(kept.bytes, ".dds");
    REQUIRE(out.texture.has_value());
    const std::span<const u8> written = out.texture->mipData(0);
    REQUIRE(written.size() == 64);
    for (u32 block = 0; block < 4; ++block) {
        INFO("block " << block);
        const auto at = static_cast<std::ptrdiff_t>(block * 16);
        CHECK(std::equal(written.begin() + at, written.begin() + at + 8, blocks.begin() + at));
    }
}

TEST_CASE("a classic BLP keeps the colour a map stores", "[convert]") {
    // A bake is flagged sRGB so its mips filter in linear light. The BLP
    // writer reads the flag as a request to store linear light, so 128 went
    // out as 55 and a baked body came out a quarter darker in Warcraft III.
    tx::Texture grey = tx::Texture::create2D(tx::PixelFormat::RGBA8, 8, 8, 1);
    const std::span<u8> px = grey.mipData(0);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = px[i + 1] = px[i + 2] = 128;
        px[i + 3] = 255;
    }
    grey.setSrgb(true);
    const EncodedTexture encoded = EncodeClassicBlp(grey);
    INFO(encoded.problem);
    REQUIRE(static_cast<bool>(encoded));
    const TextureDecode decoded = DecodeTexture(encoded.bytes, ".blp");
    REQUIRE(decoded.texture.has_value());
    const tx::Texture rgba = decoded.texture->copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<const u8> out = rgba.mipData(0);
    for (std::size_t c = 0; c < 3; ++c)
        CHECK(std::abs(static_cast<int>(out[c]) - 128) <= 1);
}

TEST_CASE("a texture re-encoded for Warcraft III is one it reads", "[convert]") {
    // Save As wrote a `.blp` through the any-format writer, whose default is
    // World of Warcraft's BLP2: the World Editor takes that header for a
    // BLP1's and reads past the file (CBLPFile::DecompPal).
    const tx::Texture source = KeyedChecker(8);
    const auto magic = [](const EncodedTexture& encoded) {
        REQUIRE(static_cast<bool>(encoded));
        REQUIRE(encoded.bytes.size() > 88);
        return std::string(encoded.bytes.begin(), encoded.bytes.begin() + 4);
    };
    CHECK(magic(EncodeWarcraftTextureAs(source, ".blp")) == "BLP1");
    CHECK(magic(EncodeTextureAs(source, ".blp")) == "BLP2");
    // Block-compressed under the legacy FourCC, the only `.dds` it has a name for.
    const EncodedTexture dds = EncodeWarcraftTextureAs(source, ".dds");
    CHECK(magic(dds) == "DDS ");
    CHECK(std::string(dds.bytes.begin() + 84, dds.bytes.begin() + 88) == "DXT5");
    CHECK(EncodeWarcraftTextureAs(source, ".png").bytes == EncodeTextureAs(source, ".png").bytes);
}

TEST_CASE("a bake that declares no kind is named", "[convert][mips]") {
    const EncodedTexture encoded = EncodeBaked(BakedTexture::Declared(
        tx::Texture::create2D(tx::PixelFormat::RGBA8, 8, 8, 1), tx::PixelFormat::BC3));
    REQUIRE(static_cast<bool>(encoded));
    CHECK_FALSE(encoded.note.empty());
}

TEST_CASE("the WEM hop appends to the report it is given", "[convert]") {
    io::MdxModelAdapter adapter(QuadModel());
    ConversionReport report;
    report.diagnostics.info(wem::DiagCode::Unspecified, "said before the hop");
    std::optional<wem::Document> document =
        ConvertThroughWem(ExportSubject{&adapter, nullptr, {}, "fixture"}, io::WemExportOptions{}, report);
    REQUIRE(document.has_value());
    CHECK(report.formatId == "mdx");
    REQUIRE_FALSE(report.diagnostics.empty());
    CHECK(report.diagnostics.all().front().message == "said before the hop");
}

TEST_CASE("a model is written by each exporter", "[convert][export]") {
    TempDir temp;
    io::MdxModelAdapter adapter(QuadModel());

    SECTION("mdx") {
        MdxExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "quad.mdx", "quad"};
        const MdxExportReport report = ExportModelAsMdx(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(fs::file_size(temp.path / "quad.mdx") > 0);
        // No provider: the one texture is named and counted, not written.
        CHECK(report.textures.failed == 1);
    }
    SECTION("mdx, classic") {
        MdxExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "quad.mdx", "quad"};
        request.options.profile = wem::ProfileId::Wc3Classic;
        const MdxExportReport report = ExportModelAsMdx(request);
        INFO(report.error);
        REQUIRE(report.ok);
        mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
        const mdx::Model back = parser.parse(io::PathToUtf8(temp.path / "quad.mdx"));
        CHECK(back.version == 800);
        REQUIRE(back.geosets.size() == 1);
        // The groups are the whole skin: v800 has no `SKIN`.
        CHECK(back.geosets[0].matrixGroups == std::vector<u32>{1});
        CHECK(back.geosets[0].skinData.empty());
        REQUIRE(back.textures.size() == 1);
        CHECK(back.textures[0].fileName.ends_with(".blp"));
    }
    SECTION("m3") {
        M3ExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "quad.m3", "quad"};
        request.options.textures = false;
        const M3ExportReport report = ExportModelAsM3(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(fs::file_size(temp.path / "quad.m3") > 0);
        CHECK(report.scale != 1.0f); // Warcraft III to StarCraft II units
    }
    SECTION("glb") {
        GltfExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "quad.glb", "quad"};
        const GltfExportReport report = ExportModelAsGltf(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(fs::file_size(temp.path / "quad.glb") > 0);
    }
    SECTION("a folder that does not exist yet") {
        GltfExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "a" / "b" / "quad.gltf", "quad"};
        request.options.binary = false;
        const GltfExportReport report = ExportModelAsGltf(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(fs::exists(temp.path / "a" / "b" / "quad.gltf"));
    }
}

// StarCraft II skips a key named as Warcraft III names its sound: it crosses as
// `Evt_Sound`, the option the sound's name in the game's table, or its code
// where no table is read, from a bone of its own.
TEST_CASE("a Warcraft III sound event is written as Evt_Sound", "[convert][export][events]") {
    TempDir temp;
    mdx::Model model = QuadModel();
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    mdx::EventObject sound;
    // A code no table has, so a table another test read changes nothing.
    sound.node.name = "SNDxZZZZ";
    sound.node.objectId = 1;
    sound.node.parentId = mdx::Node::NO_PARENT;
    sound.node.type = mdx::Node::NodeType::EventObject;
    sound.eventTrackTimes = {500};
    model.eventObjects.push_back(sound);
    model.pivotPoints.push_back(Vector3f{10, 0, 0});
    io::MdxModelAdapter adapter(std::move(model));

    M3ExportRequest request;
    request.subject = {&adapter, nullptr, temp.path / "sound.m3", "sound"};
    request.options.textures = false;
    const M3ExportReport report = ExportModelAsM3(request);
    INFO(report.error);
    REQUIRE(report.ok);

    std::ifstream in(temp.path / "sound.m3", std::ios::binary);
    const std::vector<u8> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const ::whiteout::m3::Model written = ::whiteout::m3::Parser().parse(std::span<const u8>(bytes));
    std::vector<::whiteout::m3::Event> fired;
    for (const auto& stc : written.subTrackCollections)
        for (const auto& block : stc.sdev)
            for (const ::whiteout::m3::Event& key : block.keys)
                if (std::string(key.name.c_str()) != "Evt_SeqEnd")
                    fired.push_back(key);
    REQUIRE(fired.size() == 1);
    CHECK(std::string(fired[0].name.c_str()) == "Evt_Sound");
    CHECK(std::string(fired[0].optionString.c_str()) == "ZZZZ");
    REQUIRE(fired[0].boneIndex < written.bones.size());
    CHECK(std::string(written.bones[fired[0].boneIndex].name.c_str()) == "Evt_Sound SNDxZZZZ");
}

namespace {

::whiteout::m3::Model ReadM3(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<u8> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return ::whiteout::m3::Parser().parse(std::span<const u8>(bytes));
}

std::string BoneName(const ::whiteout::m3::Model& model, u32 bone) {
    return bone < model.bones.size() ? std::string(model.bones[bone].name.c_str()) : std::string("?");
}

} // namespace

// A collision shape that never moves is StarCraft II's tight hit test, and one
// that moves, itself or through a bone it hangs from, a fuzzy one. The model
// holds one tight shape, so of two still ones the larger is it. Each rides a
// bone named for its test, as the game's own do.
TEST_CASE("a Warcraft III collision shape is tight where it never moves", "[convert][export][hittest]") {
    TempDir temp;
    mdx::Model model = QuadModel();
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    mdx::Bone wing;
    wing.node.name = "wing";
    wing.node.objectId = 1;
    wing.node.parentId = 0;
    wing.node.type = mdx::Node::NodeType::Bone;
    wing.node.translationTracks.isUsed = true;
    wing.node.translationTracks.interpolationType = mdx::InterpolationType::Linear;
    wing.node.translationTracks.timestamps = {0, 1000};
    wing.node.translationTracks.keys_data = {{0, 0, 0}, {10, 0, 0}};
    wing.node.translationTracks.keyCount = 2;
    model.bones.push_back(wing);
    model.pivotPoints.push_back(Vector3f{0, 0, 50});
    const auto shape = [&model](const char* name, u32 id, u32 parent, mdx::CollisionShape::ShapeType type,
                                std::vector<Vector3f> vertices, f32 radius, Vector3f pivot) {
        mdx::CollisionShape clid;
        clid.node.name = name;
        clid.node.objectId = id;
        clid.node.parentId = parent;
        clid.node.type = mdx::Node::NodeType::CollisionShape;
        clid.type = type;
        clid.vertices = std::move(vertices);
        clid.radius = radius;
        model.collisionShapes.push_back(std::move(clid));
        model.pivotPoints.push_back(pivot);
    };
    using Shape = mdx::CollisionShape::ShapeType;
    shape("Body", 2, mdx::Node::NO_PARENT, Shape::Box, {{-50, -50, 0}, {50, 50, 100}}, 0.0f, {0, 0, 0});
    shape("Head", 3, mdx::Node::NO_PARENT, Shape::Sphere, {{0, 0, 120}}, 10.0f, {0, 0, 120});
    shape("Wing", 4, 1, Shape::Sphere, {{0, 0, 50}}, 30.0f, {0, 0, 50});
    io::MdxModelAdapter adapter(std::move(model));

    M3ExportRequest request;
    request.subject = {&adapter, nullptr, temp.path / "hits.m3", "hits"};
    request.options.textures = false;
    const M3ExportReport report = ExportModelAsM3(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(report.hitTests == 3);
    CHECK(report.tightHitTests == 1);

    const ::whiteout::m3::Model written = ReadM3(temp.path / "hits.m3");
    CHECK(written.tightHitTestObject.shapeType == ::whiteout::m3::HitTestShapeType::Box);
    CHECK(BoneName(written, written.tightHitTestObject.boneIndex) == "HitTestTight");
    REQUIRE(written.fuzzyHitTestObjects.size() == 2);
    std::vector<f32> radii;
    for (const ::whiteout::m3::HitTestShape& fuzzy : written.fuzzyHitTestObjects) {
        CHECK(BoneName(written, fuzzy.boneIndex) == "HitTestFuzzy");
        CHECK(fuzzy.shapeType == ::whiteout::m3::HitTestShapeType::Sphere);
        radii.push_back(fuzzy.sizeX);
    }
    std::sort(radii.begin(), radii.end());
    CHECK(std::fabs(radii[0] - 0.1f) < 1e-4f); // the still head, second to the body
    CHECK(std::fabs(radii[1] - 0.3f) < 1e-4f); // the moving wing
}

// Bone 0xFFFF is the game's "no tight shape", which sends its tight test to the
// drawn mesh; bone 0 at size 0 was a shape nothing hits.
TEST_CASE("a model with no tight hit test states none", "[convert][export][hittest]") {
    TempDir temp;
    io::MdxModelAdapter adapter(QuadModel());
    M3ExportRequest request;
    request.subject = {&adapter, nullptr, temp.path / "quad.m3", "quad"};
    request.options.textures = false;
    const M3ExportReport report = ExportModelAsM3(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(ReadM3(temp.path / "quad.m3").tightHitTestObject.boneIndex == 0xFFFFu);
}

// The effects option is the emitters'; a camera and a collision shape are no
// emitter, and cross whatever it says.
TEST_CASE("a camera is aimed with the emitters option off", "[convert][export][camera]") {
    TempDir temp;
    mdx::Model model = QuadModel();
    mdx::Camera camera;
    camera.name = "Portrait";
    camera.position = Vector3f{200, 0, 100};
    camera.targetPosition = Vector3f{0, 0, 100};
    camera.fieldOfView = 0.7854f;
    model.cameras.push_back(camera);
    io::MdxModelAdapter adapter(std::move(model));
    M3ExportRequest request;
    request.subject = {&adapter, nullptr, temp.path / "cam.m3", "cam"};
    request.options.textures = false;
    request.options.effects = false;
    const M3ExportReport report = ExportModelAsM3(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(report.cameraRecords == 1);
    const ::whiteout::m3::Model written = ReadM3(temp.path / "cam.m3");
    REQUIRE(written.cameras.size() == 1u);
    CHECK(written.cameras[0].useVerticalFOV == 1u);
}

// A Warcraft III camera is turned toward its target with Blizzard's lens; one
// given StarCraft II's own fields is drawn by its node there, and is written
// as drawn. They pair with their records by name, not order.
TEST_CASE("a camera with StarCraft II's own fields is written as authored", "[convert][export][camera]") {
    TempDir temp;
    mdx::Model model = QuadModel();
    mdx::Camera aimed;
    aimed.name = "Portrait";
    aimed.position = Vector3f{200, 0, 100};
    aimed.targetPosition = Vector3f{0, 0, 100};
    aimed.fieldOfView = 0.7854f;
    aimed.nearClippingPlane = 8.0f;
    aimed.farClippingPlane = 1000.0f;
    mdx::Camera authored = aimed;
    authored.name = "Authored";
    model.cameras = {authored, aimed};
    wem::Result<wem::Document> converted = wem::MdxConverter{}.fromMdx(model);
    REQUIRE(converted.ok());
    wem::Document document = converted.take();
    for (wem::Node& node : document.models.front().nodes.nodes)
        if (node.kind == wem::NodeKind::Camera && node.name == "Authored") {
            wem::native::M3Camera record;
            record.sourceVersion = 5;
            record.useVerticalFOV = 1;
            record.shadowClipDistance.initValue = 500.0f; // the document's unit
            std::get<wem::CameraPayload>(node.payload).sc2 = record;
        }
    io::MdxModelAdapter adapter(std::move(model));

    M3ExportRequest request;
    request.subject = {&adapter, nullptr, temp.path / "cams.m3", "cams"};
    request.subject.document = &document;
    request.options.textures = false;
    const M3ExportReport report = ExportModelAsM3(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(report.cameraRecords == 1);

    const ::whiteout::m3::Model written = ReadM3(temp.path / "cams.m3");
    const auto named = [&written](const char* name) -> const ::whiteout::m3::Camera* {
        for (const ::whiteout::m3::Camera& camera : written.cameras)
            if (std::string(camera.name.c_str()) == name)
                return &camera;
        return nullptr;
    };
    const ::whiteout::m3::Camera* portrait = named("Portrait");
    const ::whiteout::m3::Camera* kept = named("Authored");
    REQUIRE(portrait != nullptr);
    REQUIRE(kept != nullptr);
    // 45 degrees across a 4:3 frame is 34.5 vertically.
    CHECK(portrait->useVerticalFOV == 1u);
    CHECK(std::fabs(portrait->fieldOfView.initValue - 0.6025f) < 1e-3f);
    CHECK(portrait->shadowClipDistance.initValue == 20.0f);
    CHECK(std::fabs(kept->fieldOfView.initValue - 0.7854f) < 1e-4f);
    CHECK(std::fabs(kept->shadowClipDistance.initValue - 5.0f) < 1e-4f);
}

// The quad is two Warcraft III units wide, which is two centimetres (FBX_OBJ_DESIGN
// §3): each file holds it in its unit and opens it at two again (§16).
TEST_CASE("an interchange export writes the unit it is given", "[convert][export][units]") {
    TempDir temp;
    io::MdxModelAdapter adapter(QuadModel());
    const auto width = [](const io::WemDocument& document) {
        const wem::Extent& bounds = document.document.bounds;
        return bounds.maximum.x - bounds.minimum.x;
    };

    SECTION("glTF in metres") {
        GltfExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "quad.glb", "quad"};
        request.options.textures = false;
        const GltfExportReport report = ExportModelAsGltf(request);
        INFO(report.error);
        REQUIRE(report.ok);
        std::shared_ptr<io::WemDocument> back = io::ParseGltfFile(temp.path / "quad.glb");
        REQUIRE(back != nullptr);
        CHECK(back->units.source == io::UnitSource::Format);
        CHECK(std::fabs(width(*back) - 2.0f) < 1e-4f);
        // The file's own numbers.
        REQUIRE(io::ReadUnitsAs(*back, 1.0));
        CHECK(std::fabs(width(*back) - 0.02f) < 1e-6f);
    }
    SECTION("FBX declares the unit it writes") {
        for (const wem::LengthUnit unit : {wem::LengthUnit::Centimetre, wem::LengthUnit::Metre, wem::LengthUnit::Inch}) {
            FbxExportRequest request;
            request.subject = {&adapter, nullptr, temp.path / "quad.fbx", "quad"};
            request.options.textures = false;
            request.options.units = unit;
            const FbxExportReport report = ExportModelAsFbx(request);
            INFO(report.error);
            REQUIRE(report.ok);
            std::shared_ptr<io::WemDocument> back = io::ParseFbxFile(temp.path / "quad.fbx");
            REQUIRE(back != nullptr);
            INFO(wem::LengthUnitSymbol(unit));
            CHECK(back->units.source == io::UnitSource::Declared);
            CHECK(std::fabs(back->units.stated - wem::CentimetresPer(unit)) < 1e-9);
            CHECK(std::fabs(width(*back) - 2.0f) < 1e-4f);
        }
    }
    SECTION("OBJ in metres unless asked, and read as metres") {
        ObjExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "quad.obj", "quad"};
        request.options.textures = false;
        REQUIRE(ExportModelAsObj(request).ok);
        std::shared_ptr<io::WemDocument> back = io::ParseObjFile(temp.path / "quad.obj");
        REQUIRE(back != nullptr);
        CHECK(back->units.source == io::UnitSource::Assumed);
        CHECK(std::fabs(width(*back) - 2.0f) < 1e-4f);

        request.options.units = wem::LengthUnit::Centimetre;
        REQUIRE(ExportModelAsObj(request).ok);
        back = io::ParseObjFile(temp.path / "quad.obj");
        REQUIRE(back != nullptr);
        // Centimetres read as the metres an OBJ is assumed to be in: a hundred
        // times too large, until the reader says otherwise.
        CHECK(std::fabs(width(*back) - 200.0f) < 1e-2f);
        REQUIRE(io::ReadUnitsAs(*back, 1.0));
        CHECK(std::fabs(width(*back) - 2.0f) < 1e-4f);
    }
}

// ---------------------------------------------------------------------------
// Save As for a model the viewer HOLDS as a document: the Edit Mode buffer, and
// the interchange document a `.wem` / `.gltf` tab was opened from.
//
// The version is the whole gate: Warcraft III 3.0's, 1800, for Reforged and
// never older, since v1300 and v1600 are where a light's shadow range and
// falloff are written at all. Classic stays 800.
// ---------------------------------------------------------------------------

namespace {

u32 VersionOf(const fs::path& path) {
    mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
    return parser.parse(io::PathToUtf8(path)).version;
}

/// The document a Warcraft III tab holds, which is what entering Edit Mode
/// converts the model on screen into.
wem::Document HeldDocument() {
    io::MdxModelAdapter adapter(QuadModel());
    io::WemExportResult exported = io::ExportModelToWem(adapter, nullptr, io::WemExportOptions{});
    REQUIRE(exported.ok());
    return std::move(*exported.document);
}

} // namespace

TEST_CASE("Save As writes a held document at the version a FILE is written at",
          "[convert][export]") {
    TempDir temp;
    const wem::Document document = HeldDocument();

    SECTION("classic") {
        const fs::path out = temp.path / "held.mdx";
        REQUIRE(SaveDocumentAsMdx(nullptr, document, wem::ProfileId::Wc3Classic,
                                  io::PathToUtf8(out), mdx::MdlFormat::WarcraftIII,
                                  /*exportTextures*/ false, ""));
        CHECK(VersionOf(out) == 800);
    }
    SECTION("classic names a texture as classic reads it, written or not") {
        wem::Document named = document;
        REQUIRE(named.textures.size() == 1);
        named.textures[0].path = "Units/Custom/Body.png";
        const auto written = [&](wem::ProfileId profile, const char* file) {
            const fs::path out = temp.path / file;
            REQUIRE(SaveDocumentAsMdx(nullptr, named, profile, io::PathToUtf8(out),
                                      mdx::MdlFormat::WarcraftIII, /*exportTextures*/ false, ""));
            mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
            return parser.parse(io::PathToUtf8(out)).textures.at(0).fileName;
        };
        CHECK(written(wem::ProfileId::Wc3Classic, "named.mdx") == "Units\\Custom\\Body.blp");
        // Another version is none of the rule's business.
        CHECK(written(wem::ProfileId::Wc3Reforged, "named_hd.mdx") == "Units/Custom/Body.png");
    }
    SECTION("reforged") {
        const fs::path out = temp.path / "held_hd.mdx";
        REQUIRE(SaveDocumentAsMdx(nullptr, document, wem::ProfileId::Wc3Reforged,
                                  io::PathToUtf8(out), mdx::MdlFormat::WarcraftIII, false, ""));
        CHECK(VersionOf(out) == 1800);
    }
    SECTION("a Reforged file keeps a light's 3.0 terms") {
        wem::Document lit = document;
        wem::Node node;
        node.kind = wem::NodeKind::Light;
        node.name = "Omni";
        node.resetPayloadForKind();
        auto& light = std::get<wem::LightPayload>(node.payload);
        light.shadowCasting = true;
        light.shadowCastingStart = 12.0f;
        light.shadowCastingEnd = 340.0f;
        light.quadraticFalloff = 0.002f;
        light.linearFalloff = 0.01f;
        light.damping = 0.0002f;
        lit.models[0].nodes.add(std::move(node));

        const fs::path out = temp.path / "held_lit.mdx";
        REQUIRE(SaveDocumentAsMdx(nullptr, lit, wem::ProfileId::Wc3Reforged, io::PathToUtf8(out),
                                  mdx::MdlFormat::WarcraftIII, false, ""));
        mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
        const mdx::Model back = parser.parse(io::PathToUtf8(out));
        REQUIRE(back.lights.size() == 1);
        const mdx::Light& written = back.lights[0];
        CHECK(written.shadowCasting);
        CHECK(written.shadowCastingStart == 12.0f);
        CHECK(written.shadowCastingEnd == 340.0f);
        CHECK(written.quadraticFalloff == 0.002f);
        CHECK(written.linearFalloff == 0.01f);
        CHECK(written.damping == 0.0002f);
    }
    SECTION("the geometry is there, not just a header") {
        const fs::path out = temp.path / "held_geo.mdx";
        REQUIRE(SaveDocumentAsMdx(nullptr, document, wem::ProfileId::Wc3Classic,
                                  io::PathToUtf8(out), mdx::MdlFormat::WarcraftIII, false, ""));
        mdx::Parser parser;
        const mdx::Model back = parser.parse(io::PathToUtf8(out));
        REQUIRE(back.geosets.size() == 1);
        CHECK(back.geosets[0].vertexPositions.size() == 4);
        CHECK(back.materials.size() == 1);
        CHECK(back.bones.size() == 1);
    }
    SECTION("MDL is the writer's text dialect, picked by the extension") {
        const fs::path out = temp.path / "held.mdl";
        REQUIRE(SaveDocumentAsMdx(nullptr, document, wem::ProfileId::Wc3Classic,
                                  io::PathToUtf8(out), mdx::MdlFormat::WarcraftIII, false, ""));
        std::ifstream text(out);
        std::string first;
        std::getline(text, first);
        CHECK(first.find("Version") != std::string::npos);
    }
    SECTION("a profile that is not Warcraft III is refused, not written") {
        const fs::path out = temp.path / "held_sc2.mdx";
        CHECK_FALSE(SaveDocumentAsMdx(nullptr, document, wem::ProfileId::Sc2, io::PathToUtf8(out),
                                      mdx::MdlFormat::WarcraftIII, false, ""));
        CHECK_FALSE(fs::exists(out));
    }
}

// ---------------------------------------------------------------------------
// One set crosses (EDIT_MODE_MODELLING_DESIGN.md §8.1). A World of Warcraft
// skin profile is not a level of detail: the document keeps every one, and a
// file for another game gets the one asked for, as does a glTF. So does a
// Diablo III appearance's first geoset array.
// ---------------------------------------------------------------------------

namespace {

/// The held quad three times over, each copy moved 10 units along x and keyed
/// as skin profile 0, 1 and 2, so a written geoset says which copy it was.
wem::Document ThreeProfiles() {
    wem::Document document = HeldDocument();
    wem::Model& model = document.models[0];
    REQUIRE(model.meshes.size() == 1);
    const wem::Mesh quad = model.meshes[0];
    model.meshes.clear();
    for (u32 s = 0; s < 3; ++s) {
        wem::Mesh copy = quad;
        for (Vector3f& p :
             copy.attributes.edit<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex))
            p.x += 10.0f * static_cast<f32>(s);
        for (wem::MeshSection& section : copy.sections)
            section.native.set("m2SkinProfile", s);
        copy.recomputeBounds();
        model.meshes.push_back(std::move(copy));
    }
    return document;
}

f32 LowestX(const mdx::Geoset& geoset) {
    f32 lowest = 1e30f;
    for (const Vector3f& p : geoset.vertexPositions)
        lowest = std::min(lowest, p.x);
    return lowest;
}

} // namespace

TEST_CASE("one skin profile crosses into Warcraft III and glTF", "[convert][export][lod]") {
    TempDir temp;
    io::MdxModelAdapter adapter(QuadModel());
    const wem::Document document = ThreeProfiles();

    SECTION("the export writes the profile asked for, and says the rest stayed") {
        MdxExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "profiles.mdx", "profiles", &document};
        request.options.skinProfile = 1;
        request.options.textures = false;
        const MdxExportReport report = ExportModelAsMdx(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(report.diagnostics.countOf(wem::DiagCode::SkinProfileNotCarried) >= 1u);
        mdx::Parser parser;
        const mdx::Model back = parser.parse(io::PathToUtf8(temp.path / "profiles.mdx"));
        REQUIRE(back.geosets.size() == 1);
        CHECK(LowestX(back.geosets[0]) > 5.0f);
        CHECK(LowestX(back.geosets[0]) < 15.0f);
    }
    SECTION("Save As does the same") {
        const fs::path out = temp.path / "saved.mdx";
        REQUIRE(SaveDocumentAsMdx(nullptr, document, wem::ProfileId::Wc3Reforged,
                                  io::PathToUtf8(out), mdx::MdlFormat::WarcraftIII, false, "", 2));
        mdx::Parser parser;
        const mdx::Model back = parser.parse(io::PathToUtf8(out));
        REQUIRE(back.geosets.size() == 1);
        CHECK(LowestX(back.geosets[0]) > 15.0f);
    }
    SECTION("a glTF holds one profile") {
        GltfExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "profiles.glb", "profiles", &document};
        request.options.textures = false;
        const GltfExportReport report = ExportModelAsGltf(request);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK(report.diagnostics.countOf(wem::DiagCode::SkinProfileNotCarried) >= 1u);
        const wem::GltfConverter converter;
        std::ifstream in(temp.path / "profiles.glb", std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
        const wem::Result<wem::Document> reread =
            converter.importFromBytes(std::span<const u8>(bytes.data(), bytes.size()));
        REQUIRE(reread.ok());
        CHECK(reread->models[0].meshes.size() == 1);
    }
    SECTION("a Diablo III appearance's second array stays behind") {
        wem::Document appearance = HeldDocument();
        wem::Mesh second = appearance.models[0].meshes[0];
        for (wem::MeshSection& section : second.sections)
            section.native.set("d3GeoSet", 1);
        appearance.models[0].meshes.push_back(std::move(second));
        MdxExportRequest request;
        request.subject = {&adapter, nullptr, temp.path / "appearance.mdx", "appearance",
                           &appearance};
        request.options.textures = false;
        const MdxExportReport report = ExportModelAsMdx(request);
        INFO(report.error);
        REQUIRE(report.ok);
        mdx::Parser parser;
        CHECK(parser.parse(io::PathToUtf8(temp.path / "appearance.mdx")).geosets.size() == 1);
    }
}
