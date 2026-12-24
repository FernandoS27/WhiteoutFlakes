// ============================================================================
// FBX and OBJ, from the renderer's side (FBX_OBJ_DESIGN §11, the
// gltf_integration_test mould).
//
// A model goes out through its own converter, through WEM, out as `.fbx` or
// `.obj`, back in as a Generic document, and opens through the existing `.wem`
// machinery into the MDX adapter the renderer draws. Beside that, the host's
// half of §6 the library cannot do: embedded images land in the cache, a
// texture is looked for where the SDK looks, a Reforged derive gets the packed
// map its renderer reads, and a height map bound as a bump is unbound.
//
// Device-free; the fixture is built in memory and the files it needs are
// written under the temp directory. The `[corpus]` arm opens every `.fbx`
// under WDX_FBX_CORPUS_DIR and skips without it.
// ============================================================================

#include "io/wem/interchange_import.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"

#include "io/mdx_model_adapter.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/fbx/fbx.h>
#include <whiteout/models/obj/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/fbx_converter.h>
#include <whiteout/models/wem/obj_converter.h>
#include <whiteout/textures/png/parser.h>
#include <whiteout/textures/png/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

/// One quad over one bone, classic layers (gltf_integration_test's fixture).
mdx::Model QuadModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "interchange_fixture";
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

wem::Document FixtureDocument() {
    MdxModelAdapter adapter(QuadModel());
    const WemExportResult exported = ExportModelToWem(adapter);
    REQUIRE(exported.ok());
    return *exported.document;
}

/// A fresh folder of this test's own under the temp directory.
fs::path Scratch(const char* name) {
    const fs::path dir = fs::temp_directory_path() / "WhiteoutFlakes-tests" / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    return dir;
}

void WriteBytes(const fs::path& path, std::span<const u8> bytes) {
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

std::vector<u8> ReadBytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

/// A @p size square PNG of one colour.
std::vector<u8> SolidPng(u8 r, u8 g, u8 b, u32 size = 4) {
    textures::Texture texture = textures::Texture::create2D(textures::PixelFormat::RGBA8, size, size, 1);
    const std::span<u8> texels = texture.mipData(0);
    for (std::size_t i = 0; i < texels.size(); i += 4) {
        texels[i] = r;
        texels[i + 1] = g;
        texels[i + 2] = b;
        texels[i + 3] = 255;
    }
    textures::png::Writer writer;
    return writer.write(texture);
}

/// Answers every path with a file under @p folder, for the post-derive passes.
class FolderProvider final : public IContentProvider {
public:
    explicit FolderProvider(fs::path folder) : folder_(std::move(folder)) {}
    RequestId Request(const ContentRef& ref, CompletionCallback cb) override {
        RequestResult result;
        if (std::optional<std::vector<u8>> bytes = read(ref)) {
            result.data = std::move(*bytes);
            result.ok = true;
        }
        cb(std::move(result));
        return 1;
    }
    void Wait(RequestId) override {}
    void Cancel(RequestId) override {}
    void Pump() override {}

private:
    std::optional<std::vector<u8>> read(const ContentRef& ref) const {
        if (!ref.IsPath())
            return std::nullopt;
        const fs::path path = fs::path(FsPathFromUtf8(ref.path)).is_absolute() ? FsPathFromUtf8(ref.path)
                                                                                : folder_ / FsPathFromUtf8(ref.path);
        if (!fs::is_regular_file(path))
            return std::nullopt;
        return ReadBytes(path);
    }
    fs::path folder_;
};

} // namespace

TEST_CASE("a model crosses to fbx and back into the adapter that draws it", "[fbx][interchange]") {
    const wem::Document document = FixtureDocument();
    const wem::FbxConverter converter;
    wem::Result<std::vector<u8>> fbx = converter.exportToBytes(document, wem::ProfileId::Wc3Classic);
    REQUIRE(fbx.ok());
    CHECK(LooksLikeFbx(*fbx));

    std::shared_ptr<WemDocument> reimported = ParseFbxDocument(*fbx, "fixture.fbx", {});
    REQUIRE(reimported != nullptr);
    REQUIRE(reimported->document.profiles.size() == 1);
    CHECK(reimported->document.profiles[0] == wem::ProfileId::Generic);
    CHECK(DefaultWemProfile(reimported->document) == wem::ProfileId::Wc3Reforged);

    const WemSourceResult built = BuildWemSource(*reimported, wem::ProfileId::Count);
    INFO(built.error);
    REQUIRE(built.ok());
    CHECK(built.profile == wem::ProfileId::Wc3Reforged);
    CHECK(built.hd);
    CHECK(built.derived);
    const auto meshes = built.source->GetMeshes();
    REQUIRE(meshes.size() == 1);
    CHECK(meshes[0].indices.size() == 6);
}

TEST_CASE("an fbx given up on part way opens nothing", "[fbx][interchange]") {
    const wem::Document document = FixtureDocument();
    wem::Result<std::vector<u8>> fbx = wem::FbxConverter{}.exportToBytes(document, wem::ProfileId::Wc3Classic);
    REQUIRE(fbx.ok());
    std::atomic<i32> asked = 0;
    CHECK(ParseFbxDocument(*fbx, "kept.fbx", {}, [&] { return ++asked < 0; }) != nullptr);
    const i32 whole = asked;
    REQUIRE(whole > 0);
    // Whenever the answer turns: at the first question, and at the last.
    for (const i32 from : {1, whole}) {
        asked = 0;
        CHECK(ParseFbxDocument(*fbx, "dropped.fbx", {}, [&] { return ++asked >= from; }) == nullptr);
    }
}

TEST_CASE("a model crosses to obj and back into the adapter that draws it", "[obj][interchange]") {
    const wem::Document document = FixtureDocument();
    const wem::ObjConverter converter;
    wem::ObjWriteOptions options;
    options.materialLibrary = "fixture.mtl";
    wem::Result<wem::ObjExport> obj = converter.toObj(document, wem::ProfileId::Wc3Classic, options);
    REQUIRE(obj.ok());
    const std::string text = models::obj::Writer::ToText(obj->asset);
    const std::string mtl = models::obj::Writer::MaterialsToText(obj->materials);

    bool readLibrary = false;
    const SiblingReader reader = [&](const std::string& relative) -> std::optional<std::vector<u8>> {
        if (relative != "fixture.mtl")
            return std::nullopt;
        readLibrary = true;
        return std::vector<u8>(mtl.begin(), mtl.end());
    };
    std::shared_ptr<WemDocument> reimported = ParseObjDocument(
        std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()), "fixture.obj", reader);
    REQUIRE(reimported != nullptr);
    CHECK(readLibrary);
    const WemSourceResult built = BuildWemSource(*reimported, wem::ProfileId::Count);
    INFO(built.error);
    REQUIRE(built.ok());
    CHECK(built.profile == wem::ProfileId::Wc3Reforged);
    const auto meshes = built.source->GetMeshes();
    REQUIRE(meshes.size() == 1);
    CHECK(meshes[0].indices.size() == 6);
}

TEST_CASE("a file's numbers are re-read in another unit, and a .wem has none", "[fbx][interchange][units]") {
    const wem::Document document = FixtureDocument();
    const wem::FbxConverter converter;
    wem::FbxWriteOptions metres;
    metres.unitScaleFactor = 100.0;
    wem::Result<wem::FbxExport> exported = converter.toFbx(document, wem::ProfileId::Wc3Classic, metres);
    REQUIRE(exported.ok());
    const std::vector<u8> bytes = models::fbx::WriteBinary(exported->file);
    std::shared_ptr<WemDocument> back = ParseFbxDocument(bytes, "metres.fbx", {});
    REQUIRE(back != nullptr);
    const auto width = [&] {
        const wem::Extent& bounds = back->document.bounds;
        return bounds.maximum.x - bounds.minimum.x;
    };
    const auto widestVertex = [&] {
        f32 x = 0.0f;
        for (const Vector3f& p : back->document.models[0].meshes[0].attributes.get<Vector3f>(
                 wem::geom::names::kPosition, wem::geom::Domain::Vertex))
            x = std::max(x, p.x);
        return x;
    };
    // The two-unit quad, declared in metres, opens two hundred centimetres wide.
    CHECK(back->units.source == UnitSource::Declared);
    CHECK(back->units.readAs == 100.0);
    CHECK(std::fabs(width() - 200.0f) < 1e-3f);
    // Read as centimetres, as a file that declares the wrong unit needs, the
    // mesh moves with its bounds.
    REQUIRE(ReadUnitsAs(*back, 1.0));
    CHECK(back->units.readAs == 1.0);
    CHECK(std::fabs(width() - 2.0f) < 1e-5f);
    CHECK(std::fabs(widestVertex() - 1.0f) < 1e-5f);
    CHECK_FALSE(ReadUnitsAs(*back, 0.0));
    CHECK(back->units.readAs == 1.0);

    WemDocument native;
    native.document = document;
    CHECK_FALSE(ReadUnitsAs(native, 100.0));
}

TEST_CASE("an image an fbx embeds is opened from the cache, never beside the file", "[fbx][interchange]") {
    const wem::Document document = FixtureDocument();
    const wem::FbxConverter converter;
    wem::Result<wem::FbxExport> exported = converter.toFbx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    REQUIRE_FALSE(exported->images.empty());
    const std::vector<u8> png = SolidPng(10, 200, 30);
    REQUIRE(wem::EmbedFbxMedia(exported->file, exported->images[0].name, png));
    const std::vector<u8> bytes = models::fbx::WriteBinary(exported->file);

    const fs::path folder = Scratch("fbx-embed");
    std::shared_ptr<WemDocument> reimported = ParseFbxDocument(bytes, "embedded.fbx", FolderProbe(folder));
    REQUIRE(reimported != nullptr);
    REQUIRE(reimported->document.textures.size() == 1);
    const fs::path cached = FsPathFromUtf8(reimported->document.textures[0].path);
    INFO(reimported->document.textures[0].path);
    CHECK(cached.is_absolute());
    CHECK(cached.parent_path().parent_path().filename() == "embedded");
    CHECK(ReadBytes(cached) == png);
    CHECK(fs::is_empty(folder));
}

TEST_CASE("an fbx texture is looked for where the SDK looks", "[fbx][interchange]") {
    // The file names `maps/stone.png`; only the bare name sits beside it.
    const wem::Document document = FixtureDocument();
    const wem::FbxConverter converter;
    wem::Result<wem::FbxExport> exported = converter.toFbx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    for (models::fbx::Node& top : exported->file.nodes) {
        for (models::fbx::Node& object : top.children) {
            for (models::fbx::Node& field : object.children) {
                if ((field.name == "RelativeFilename" || field.name == "FileName" || field.name == "Filename") &&
                    !field.properties.empty())
                    field.properties[0].text = field.name == "RelativeFilename" ? "maps\\stone.png"
                                                                                : "D:\\gone\\maps\\stone.png";
            }
        }
    }
    const std::vector<u8> bytes = models::fbx::WriteBinary(exported->file);
    const fs::path folder = Scratch("fbx-search");
    const std::vector<u8> png = SolidPng(1, 2, 3);

    WriteBytes(folder / "stone.png", png);
    std::shared_ptr<WemDocument> bare = ParseFbxDocument(bytes, "model.fbx", FolderProbe(folder));
    REQUIRE(bare != nullptr);
    CHECK(bare->document.textures[0].path == "stone.png");

    // The SDK's media folder comes after the bare name.
    fs::remove(folder / "stone.png");
    fs::create_directories(folder / "model.fbm");
    WriteBytes(folder / "model.fbm" / "stone.png", png);
    std::shared_ptr<WemDocument> media = ParseFbxDocument(bytes, "model.fbx", FolderProbe(folder));
    REQUIRE(media != nullptr);
    CHECK(media->document.textures[0].path == "model.fbm/stone.png");

    // As spelled wins over both.
    fs::create_directories(folder / "maps");
    WriteBytes(folder / "maps" / "stone.png", png);
    std::shared_ptr<WemDocument> spelled = ParseFbxDocument(bytes, "model.fbx", FolderProbe(folder));
    REQUIRE(spelled != nullptr);
    CHECK(spelled->document.textures[0].path == "maps/stone.png");
}

TEST_CASE("a reforged derive gets the packed map its renderer reads", "[obj][interchange]") {
    const std::string text = "mtllib m.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl metal\nf 1 2 3\n";
    const std::string mtl = "newmtl metal\nKd 1 1 1\nPr 0.25\nPm 0.5\nnorm bump.png\n";
    const fs::path folder = Scratch("orm");
    // A grey "normal" — a height map — and nothing that roughness reads.
    WriteBytes(folder / "bump.png", SolidPng(90, 90, 90));
    std::shared_ptr<WemDocument> parsed = ParseObjDocument(
        std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()), "m.obj",
        [&](const std::string& relative) -> std::optional<std::vector<u8>> {
            return relative == "m.mtl" ? std::optional<std::vector<u8>>(std::vector<u8>(mtl.begin(), mtl.end()))
                                       : std::nullopt;
        });
    REQUIRE(parsed != nullptr);

    wem::Document scratch;
    const WemStagingResult staged = StageWemDocument(parsed->document, wem::ProfileId::Wc3Reforged, scratch);
    REQUIRE(staged.ok());
    REQUIRE(staged.derived);
    FolderProvider provider(folder);
    wem::Diagnostics notes;
    CHECK(DropHeightNormals(scratch, wem::ProfileId::Wc3Reforged, &provider, notes) == 1);
    REQUIRE(SynthesizeOrm(scratch, wem::ProfileId::Wc3Reforged, &provider, notes) == 1);

    const wem::PbrDeferredBody* body =
        scratch.models[0].setFor(wem::ProfileId::Wc3Reforged)->materials[0].Common().pbr();
    REQUIRE(body != nullptr);
    CHECK(body->find(wem::PbrSlot::Normal) == nullptr);
    const wem::TextureInput* orm = body->find(wem::PbrSlot::Orm);
    REQUIRE(orm != nullptr);
    const std::vector<u8> written = ReadBytes(FsPathFromUtf8(scratch.textures[orm->texture].path));
    std::optional<textures::Texture> image = textures::png::Parser().parse(written);
    REQUIRE(image.has_value());
    image->format(textures::PixelFormat::RGBA8);
    const std::span<const u8> texel = image->mipData(0);
    CHECK(texel[0] == 255); // unoccluded
    CHECK(texel[1] == 64);  // roughness 0.25
    CHECK(texel[2] == 128); // metalness 0.5
    CHECK(texel[3] == 0);   // no team colour

    // Somebody else's packed map is opaque, as glTF leaves it. It says nothing
    // of team colour, and a mask that does is left alone.
    WriteBytes(folder / "packed.png", SolidPng(255, 64, 128));
    const u32 packed = orm->texture;
    scratch.textures[packed].path = "packed.png";
    REQUIRE(RestateOrms(scratch, wem::ProfileId::Wc3Reforged, &provider, notes) == 1);
    image = textures::png::Parser().parse(ReadBytes(FsPathFromUtf8(scratch.textures[packed].path)));
    REQUIRE(image.has_value());
    image->format(textures::PixelFormat::RGBA8);
    CHECK(image->mipData(0)[1] == 64);
    CHECK(image->mipData(0)[3] == 0);
    CHECK(RestateOrms(scratch, wem::ProfileId::Wc3Reforged, &provider, notes) == 0);

    // A file on disk is restated once, and again when it is written anew.
    const auto restate = [&] {
        scratch.textures[packed].path = PathToUtf8(folder / "packed.png");
        REQUIRE(RestateOrms(scratch, wem::ProfileId::Wc3Reforged, &provider, notes) == 1);
        return scratch.textures[packed].path;
    };
    const std::string once = restate();
    CHECK(restate() == once);
    WriteBytes(folder / "packed.png", SolidPng(200, 200, 10));
    fs::last_write_time(folder / "packed.png", fs::last_write_time(folder / "packed.png") + std::chrono::seconds(2));
    CHECK(restate() != once);
}

TEST_CASE("an interchange file's maps are read by the slot they fill", "[obj][interchange]") {
    // Neither name says what the map holds, as few outside Warcraft III do.
    const std::string text = "mtllib m.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl stone\nf 1 2 3\n";
    const std::string mtl = "newmtl stone\nmap_Kd a.png\nnorm b.png\n";
    const fs::path folder = Scratch("slots");
    WriteBytes(folder / "a.png", SolidPng(200, 100, 50));
    WriteBytes(folder / "b.png", SolidPng(128, 128, 255));
    std::shared_ptr<WemDocument> parsed = ParseObjDocument(
        std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()), "m.obj",
        [&](const std::string& relative) -> std::optional<std::vector<u8>> {
            return relative == "m.mtl" ? std::optional<std::vector<u8>>(std::vector<u8>(mtl.begin(), mtl.end()))
                                       : std::nullopt;
        });
    REQUIRE(parsed != nullptr);
    FolderProvider provider(folder);
    const WemSourceResult built = BuildWemSource(*parsed, wem::ProfileId::Wc3Reforged, folder, &provider);
    REQUIRE(built.ok());
    int seen = 0;
    for (const auto& texture : built.source->GetTextures()) {
        const bool normal = texture.sharedKey.ends_with("b.png");
        if (!normal && !texture.sharedKey.ends_with("a.png"))
            continue;
        ++seen;
        CHECK(texture.linearData == normal);
    }
    CHECK(seen == 2);
}

TEST_CASE("the dcc predicates answer by magic and by name", "[interchange]") {
    CHECK(LooksLikeFbxPath("rig.FBX"));
    CHECK(LooksLikeObjPath("mesh.obj"));
    CHECK(LooksLikeInterchangePath("rig.fbx"));
    CHECK(LooksLikeInterchangePath("mesh.OBJ"));
    CHECK_FALSE(LooksLikeInterchangePath("model.mdx"));
    const std::string binary("Kaydara FBX Binary  \0\x1a\0", 23);
    CHECK(LooksLikeFbx(std::span<const u8>(reinterpret_cast<const u8*>(binary.data()), binary.size())));
    const std::string ascii = "; FBX 7.4.0 project file";
    CHECK_FALSE(LooksLikeFbx(std::span<const u8>(reinterpret_cast<const u8*>(ascii.data()), ascii.size())));
}

TEST_CASE("every corpus fbx opens into the adapter", "[fbx][interchange][corpus]") {
    const char* root = std::getenv("WDX_FBX_CORPUS_DIR");
    if (root == nullptr || !fs::is_directory(root))
        SKIP("set WDX_FBX_CORPUS_DIR to a folder of .fbx files");
    u32 opened = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file() || !LooksLikeFbxPath(entry.path()))
            continue;
        INFO(PathToUtf8(entry.path()));
        std::shared_ptr<WemDocument> parsed = ParseFbxFile(entry.path());
        REQUIRE(parsed != nullptr);
        const WemSourceResult built = BuildWemSource(*parsed, wem::ProfileId::Count);
        INFO(built.error);
        CHECK(built.ok());
        ++opened;
    }
    CHECK(opened > 0);
}
