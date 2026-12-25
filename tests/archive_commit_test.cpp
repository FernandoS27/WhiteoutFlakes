// Commit (archive_commit.h): what an export wrote, published into a map, a
// campaign, a mod or an MPQ — the archive kinds, the World Editor's import list,
// the staging folder's paths, and the commit itself against real archives.

#include <catch2/catch_test_macros.hpp>

#include "export/archive_commit.h"
#include "export/mdx_export.h"
#include "io/mdx_model_adapter.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/storages/mpq/storage.h>
#include <whiteout/textures/png/writer.h>
#include <whiteout/textures/texture.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace mpq = whiteout::storages::mpq;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const char* name) : path(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::vector<u8> Bytes(const std::string& text) {
    return {text.begin(), text.end()};
}

std::vector<u8> ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void WriteAll(const fs::path& path, const std::vector<u8>& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// A map as the World Editor leaves one: a 512-byte HM3W block, then an MPQ
/// holding the script, an imported texture and the list that names it.
fs::path MakeMap(const fs::path& dir, const char* name, const std::vector<u8>& importList) {
    const fs::path bare = dir / "bare.mpq";
    mpq::Storage storage = mpq::Storage::create();
    storage.writeFile("war3map.j", Bytes("function main takes nothing returns nothing\nendfunction\n"));
    storage.writeFile("war3mapImported\\old.blp", Bytes("old texture"));
    if (!importList.empty())
        storage.writeFile("war3map.imp", importList);
    REQUIRE(storage.save(bare.string()));

    std::vector<u8> map(512, 0);
    std::memcpy(map.data(), "HM3W", 4);
    std::memcpy(map.data() + 8, "Commit Test", 11);
    const std::vector<u8> archive = ReadAll(bare);
    map.insert(map.end(), archive.begin(), archive.end());
    const fs::path path = dir / name;
    WriteAll(path, map);
    return path;
}

/// The same map as the World Editor saves it as a folder: the files loose, the
/// import folder in a spelling of its own.
fs::path MakeFolderMap(const fs::path& dir, const char* name, const std::vector<u8>& importList) {
    const fs::path map = dir / name;
    WriteAll(map / "war3map.j", Bytes("function main takes nothing returns nothing\nendfunction\n"));
    WriteAll(map / "War3MapImported" / "OLD.blp", Bytes("old texture"));
    if (!importList.empty())
        WriteAll(map / "war3map.imp", importList);
    return map;
}

/// Every file under @p root by its path from it, lower-cased: what a disk
/// calls a file an archive already named differs by case from one to the next.
std::map<std::string, std::vector<u8>> Snapshot(const fs::path& root) {
    std::map<std::string, std::vector<u8>> out;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file())
            continue;
        std::string key = entry.path().lexically_relative(root).generic_string();
        for (char& c : key)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        out[key] = ReadAll(entry.path());
    }
    return out;
}

ImportList OneImport(u8 flag, const std::string& path) {
    ImportList list;
    list.entries.push_back({flag, path});
    return list;
}

/// Serves named files from memory as PNGs; anything else is missing.
class MemoryProvider final : public io::IContentProvider {
public:
    std::map<std::string, std::vector<u8>> files;
    /// The ones Warcraft III ships.
    std::set<std::string> gameFiles;

    bool IsGameFile(ProductId game, const std::string& path) const override {
        return game == ProductId::Wc3 && gameFiles.contains(path);
    }

    io::RequestId Request(const io::ContentRef& ref, io::CompletionCallback done) override {
        io::RequestResult result;
        if (const auto it = files.find(ref.path); it != files.end()) {
            result.data = it->second;
            result.ok = true;
            result.actualExt = ".png";
        }
        done(std::move(result));
        return ++next_;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}

private:
    io::RequestId next_ = 0;
};

/// One quad over one bone, one layer naming `textures\white.blp`.
whiteout::mdx::Model QuadModel() {
    whiteout::mdx::Model model;
    model.version = 800;
    model.modelName = "commit_fixture";
    model.modelExtent.minimum = Vector3f{-1, -1, 0};
    model.modelExtent.maximum = Vector3f{1, 1, 0};
    model.modelExtent.boundsRadius = 1.5f;
    whiteout::mdx::Texture texture;
    texture.fileName = "textures\\white.blp";
    model.textures.push_back(texture);
    whiteout::mdx::Layer layer;
    layer.filterMode = whiteout::mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.alpha = 1.0f;
    whiteout::mdx::Material material;
    material.layers.push_back(layer);
    model.materials.push_back(material);
    whiteout::mdx::Geoset geoset;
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
    whiteout::mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = whiteout::mdx::Node::NO_PARENT;
    root.node.type = whiteout::mdx::Node::NodeType::Bone;
    root.geosetId = 0;
    model.bones.push_back(root);
    model.pivotPoints.push_back(Vector3f{0, 0, 0});
    return model;
}

/// A staging folder: the model at its root, beside what it names.
std::vector<StagedFile> Stage(const fs::path& root, const std::string& modelPath) {
    WriteAll(root / "Footman.mdx", Bytes("MDLX model"));
    WriteAll(root / "war3mapImported" / "old.blp", Bytes("new texture"));
    WriteAll(root / "war3mapImported" / "Footman_fx" / "dust.pkb", Bytes("popcorn"));
    return CollectStagedFiles(root, root / "Footman.mdx", modelPath);
}

} // namespace

TEST_CASE("An archive's kind is its extension, per game", "[commit]") {
    CHECK(ArchiveKindOf("a/Map.w3x", CommitGame::Warcraft3) == ArchiveKind::Wc3Map);
    CHECK(ArchiveKindOf("Map.W3M", CommitGame::Warcraft3) == ArchiveKind::Wc3Map);
    CHECK(ArchiveKindOf("Story.w3n", CommitGame::Warcraft3) == ArchiveKind::Wc3Campaign);
    CHECK(ArchiveKindOf("War3Mod.mpq", CommitGame::Warcraft3) == ArchiveKind::Mpq);
    CHECK(ArchiveKindOf("Map.SC2Map", CommitGame::Warcraft3) == std::nullopt);
    CHECK(ArchiveKindOf("Map.sc2map", CommitGame::StarCraft2) == ArchiveKind::Sc2Map);
    CHECK(ArchiveKindOf("Core.SC2Mod", CommitGame::StarCraft2) == ArchiveKind::Sc2Mod);
    CHECK(ArchiveKindOf("Patch.MPQ", CommitGame::StarCraft2) == ArchiveKind::Mpq);
    CHECK(ArchiveKindOf("Map.w3x", CommitGame::StarCraft2) == std::nullopt);

    CHECK(std::string(ImportListName(ArchiveKind::Wc3Map)) == "war3map.imp");
    CHECK(std::string(ImportListName(ArchiveKind::Wc3Campaign)) == "war3campaign.imp");
    CHECK(ImportListName(ArchiveKind::Sc2Map) == nullptr);
    CHECK(ImportListName(ArchiveKind::Mpq) == nullptr);
    CHECK(std::string(ImportFolder(ArchiveKind::Wc3Campaign)) == "war3campaignImported\\");
}

TEST_CASE("An archive path takes backslashes and never climbs out", "[commit]") {
    CHECK(ArchivePath("war3mapImported/Footman.mdx") == "war3mapImported\\Footman.mdx");
    CHECK(ArchivePath("\\Assets\\\\Models/ Marine.m3") == "Assets\\Models\\Marine.m3");
    CHECK(ArchivePath("./a/./b.blp") == "a\\b.blp");
    CHECK(ArchivePath("../outside.mdx").empty());
    CHECK(ArchivePath("a/../../b").empty());
    CHECK(ArchivePath("C:/maps/a.mdx").empty());
    CHECK(ArchivePath("  ").empty());
}

TEST_CASE("A model goes where the World Editor imports, or where it is told", "[commit]") {
    CHECK(DefaultModelPath(ArchiveKind::Wc3Map, CommitGame::Warcraft3, "Footman", "ignored\\") ==
          "war3mapImported\\Footman.mdx");
    CHECK(DefaultModelPath(ArchiveKind::Wc3Campaign, CommitGame::Warcraft3, "Footman", {}) ==
          "war3campaignImported\\Footman.mdx");
    CHECK(DefaultModelPath(ArchiveKind::Mpq, CommitGame::Warcraft3, "Footman", "Units/Human/") ==
          "Units\\Human\\Footman.mdx");
    CHECK(DefaultModelPath(ArchiveKind::Mpq, CommitGame::Warcraft3, "Footman", {}) == "Footman.mdx");
    CHECK(DefaultModelPath(ArchiveKind::Sc2Map, CommitGame::StarCraft2, "Marine", {}) == "Assets\\Models\\Marine.m3");
    CHECK(DefaultModelPath(ArchiveKind::Mpq, CommitGame::StarCraft2, "", {}) == "Assets\\Models\\model.m3");

    CHECK(ArchiveFolder("war3mapImported\\Units\\Footman.mdx") == "war3mapImported\\Units\\");
    CHECK(ArchiveFolder("Footman.mdx").empty());
    CHECK(ArchiveFolder("a/b.mdx") == "a\\");
}

TEST_CASE("A model committed again goes back where the archive holds it", "[commit]") {
    const std::vector<std::string> listed = {"war3map.j", "Assets\\evilsylvanas.m3", "Assets/Textures/a.dds",
                                             "war3mapImported/Units/Footman.mdx"};
    CHECK(ExistingModelPath(listed, "EvilSylvanas.M3") == "Assets\\evilsylvanas.m3");
    CHECK(ExistingModelPath(listed, "footman.mdx") == "war3mapImported\\Units\\Footman.mdx");
    CHECK_FALSE(ExistingModelPath(listed, "Marine.m3").has_value());
    // Two of one name: only the path can say which, so neither is taken.
    const std::vector<std::string> twice = {"a\\Marine.m3", "b/marine.m3"};
    CHECK_FALSE(ExistingModelPath(twice, "Marine.m3").has_value());

    TempDir dir("whiteout_commit_discover");
    const fs::path map = MakeMap(dir.path, "test.w3x", {});
    CHECK(CommitModelPath(map, ArchiveKind::Wc3Map, CommitGame::Warcraft3, "Footman", {}) ==
          "war3mapImported\\Footman.mdx");
    CommitRequest request;
    request.archive = map;
    request.kind = ArchiveKind::Wc3Map;
    request.files = Stage(dir.path / "stage", "war3mapImported\\Units\\Footman.mdx");
    REQUIRE(CommitToArchive(request).ok);
    CHECK(CommitModelPath(map, ArchiveKind::Wc3Map, CommitGame::Warcraft3, "Footman", {}) ==
          "war3mapImported\\Units\\Footman.mdx");

    const fs::path sc2 = MakeMap(dir.path, "test.SC2Map", {});
    request.archive = sc2;
    request.kind = ArchiveKind::Sc2Map;
    request.files = Stage(dir.path / "stage2", "Assets\\Footman.m3");
    REQUIRE(CommitToArchive(request).ok);
    CHECK(CommitModelPath(sc2, ArchiveKind::Sc2Map, CommitGame::StarCraft2, "footman", {}) == "Assets\\Footman.m3");
    CHECK(CommitModelPath(sc2, ArchiveKind::Sc2Map, CommitGame::StarCraft2, "Marine", {}) == "Assets\\Models\\Marine.m3");
}

TEST_CASE("The import list reads back, and lists each file once", "[commit]") {
    ImportList list;
    list.entries.push_back({21, "war3mapImported\\a.mdx"});
    list.entries.push_back({24, "b.blp"}); // no bit 0: inside war3mapImported\, by its leaf
    const std::vector<u8> bytes = WriteImportList(list);
    const std::optional<ImportList> read = ParseImportList(bytes);
    REQUIRE(read.has_value());
    REQUIRE(read->entries.size() == 2);
    CHECK(read->version == 1);
    CHECK(read->entries[1].flag == 24);
    CHECK(read->entries[1].path == "b.blp");

    ImportList grown = *read;
    const std::vector<std::string> paths = {"WAR3MAPIMPORTED/A.MDX", "war3mapImported\\b.blp",
                                            "war3mapImported\\c.dds"};
    CHECK(AddImports(grown, paths, "war3mapImported\\", kImportFullPathClassic) == 1);
    REQUIRE(grown.entries.size() == 3);
    // The flag asked for, not the 21 beside it: 16 of that is the editor's
    // "imported this session".
    CHECK(grown.entries[2].flag == kImportFullPathClassic);
    CHECK(grown.entries[2].path == "war3mapImported\\c.dds");

    // The World Editor's rule is bit 0 (CImportData::GetImportedFilePath): 5
    // and 13 are complete paths, 8 a leaf in the folder however it is spelled.
    ImportList flags;
    flags.entries.push_back({5, "war3mapImported\\b.blp"});
    flags.entries.push_back({8, "Sounds\\c.dds"});
    flags.entries.push_back({13, "Units\\d.mdx"});
    const std::vector<std::string> named = {"war3mapImported\\b.blp", "war3mapImported\\c.dds", "Units\\d.mdx",
                                            "war3mapImported\\d.mdx"};
    CHECK(AddImports(flags, named, "war3mapImported\\", kImportFullPathReforged) == 1);
    CHECK(flags.entries.back().flag == kImportFullPathReforged);
    CHECK(flags.entries.back().path == "war3mapImported\\d.mdx");

    std::vector<u8> cut = bytes;
    cut.resize(cut.size() - 3);
    CHECK_FALSE(ParseImportList(cut).has_value());
    CHECK_FALSE(ParseImportList(std::vector<u8>{1, 0}).has_value());
}

TEST_CASE("A staging folder maps onto archive paths, the model first", "[commit]") {
    TempDir dir("whiteout_commit_stage");
    const std::vector<StagedFile> files = Stage(dir.path, "war3mapImported\\Footman.mdx");
    REQUIRE(files.size() == 3);
    CHECK(files[0].archivePath == "war3mapImported\\Footman.mdx");
    CHECK(files[0].source.filename() == "Footman.mdx");
    CHECK(files[1].archivePath == "war3mapImported\\Footman_fx\\dust.pkb");
    CHECK(files[2].archivePath == "war3mapImported\\old.blp");
}

TEST_CASE("A commit into a map replaces, adds and lists its files", "[commit]") {
    TempDir dir("whiteout_commit_map");
    const fs::path map = MakeMap(dir.path, "test.w3x", WriteImportList(OneImport(21, "war3mapImported\\old.blp")));
    const std::vector<u8> before = ReadAll(map);

    CommitRequest request;
    request.archive = map;
    request.kind = ArchiveKind::Wc3Map;
    request.files = Stage(dir.path / "stage", "war3mapImported\\Footman.mdx");
    request.importFlag = kImportFullPathClassic;
    const CommitReport report = CommitToArchive(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(report.added == std::vector<std::string>{"war3mapImported\\Footman.mdx", "war3mapImported\\Footman_fx\\dust.pkb"});
    CHECK(report.replaced == std::vector<std::string>{"war3mapImported\\old.blp"});
    CHECK(report.imported == 2);
    CHECK_FALSE(report.importListCreated);

    // The HM3W block the game lists the map by is untouched.
    const std::vector<u8> after = ReadAll(map);
    REQUIRE(after.size() > 512);
    CHECK(std::equal(before.begin(), before.begin() + 512, after.begin()));

    std::optional<mpq::Storage> storage = mpq::Storage::open(map.string());
    REQUIRE(storage.has_value());
    CHECK(storage->readFile("war3mapImported\\Footman.mdx") == Bytes("MDLX model"));
    CHECK(storage->readFile("war3mapImported\\old.blp") == Bytes("new texture"));
    CHECK(storage->readFile("war3mapImported\\Footman_fx\\dust.pkb") == Bytes("popcorn"));
    CHECK(storage->readFile("war3map.j").has_value());

    const std::optional<std::vector<u8>> imp = storage->readFile("war3map.imp");
    REQUIRE(imp.has_value());
    const std::optional<ImportList> list = ParseImportList(*imp);
    REQUIRE(list.has_value());
    REQUIRE(list->entries.size() == 3);
    CHECK(list->entries[1].path == "war3mapImported\\Footman.mdx");
    CHECK(list->entries[1].flag == kImportFullPathClassic);
    CHECK(list->entries[2].path == "war3mapImported\\Footman_fx\\dust.pkb");

    // Again: nothing new to list, the same files replaced in place.
    const CommitReport again = CommitToArchive(request);
    REQUIRE(again.ok);
    CHECK(again.added.empty());
    CHECK(again.replaced.size() == 3);
    CHECK(again.imported == 0);
}

TEST_CASE("A campaign without an import list gets one; a StarCraft II map has none", "[commit]") {
    TempDir dir("whiteout_commit_kinds");
    const fs::path campaign = MakeMap(dir.path, "story.w3n", {});
    CommitRequest request;
    request.archive = campaign;
    request.kind = ArchiveKind::Wc3Campaign;
    request.files = Stage(dir.path / "stage", "war3campaignImported\\Footman.mdx");
    request.importFlag = kImportFullPathClassic;
    const CommitReport report = CommitToArchive(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(report.importListCreated);
    CHECK(report.imported == 3);
    std::optional<mpq::Storage> storage = mpq::Storage::open(campaign.string());
    REQUIRE(storage.has_value());
    CHECK_FALSE(storage->fileExists("war3map.imp"));
    const std::optional<std::vector<u8>> imp = storage->readFile("war3campaign.imp");
    REQUIRE(imp.has_value());
    const std::optional<ImportList> list = ParseImportList(*imp);
    REQUIRE(list.has_value());
    REQUIRE(list->entries.size() == 3);
    CHECK(list->entries[0].flag == kImportFullPathClassic);

    const fs::path sc2 = MakeMap(dir.path, "test.SC2Map", {});
    request.archive = sc2;
    request.kind = ArchiveKind::Sc2Map;
    const CommitReport sc2Report = CommitToArchive(request);
    REQUIRE(sc2Report.ok);
    CHECK(sc2Report.imported == 0);
    storage = mpq::Storage::open(sc2.string());
    REQUIRE(storage.has_value());
    CHECK_FALSE(storage->fileExists("war3map.imp"));
    CHECK_FALSE(storage->fileExists("war3campaign.imp"));
    CHECK(storage->readFile("war3campaignImported\\Footman.mdx") == Bytes("MDLX model"));
}

TEST_CASE("A commit that cannot finish leaves the archive as it was", "[commit]") {
    TempDir dir("whiteout_commit_refused");
    // An import list cut short: rewriting it would lose what it listed.
    const fs::path map = MakeMap(dir.path, "broken.w3m", std::vector<u8>{1, 0, 0, 0, 9, 0, 0, 0, 21, 'a'});
    const std::vector<u8> before = ReadAll(map);
    CommitRequest request;
    request.archive = map;
    request.kind = ArchiveKind::Wc3Map;
    request.files = Stage(dir.path / "stage", "war3mapImported\\Footman.mdx");
    const CommitReport report = CommitToArchive(request);
    CHECK_FALSE(report.ok);
    CHECK(report.error.find("war3map.imp") != std::string::npos);
    CHECK(ReadAll(map) == before);

    request.archive = dir.path / "missing.w3x";
    const CommitReport missing = CommitToArchive(request);
    CHECK_FALSE(missing.ok);
    CHECK_FALSE(missing.error.empty());

    WriteAll(dir.path / "not-an-archive.w3x", Bytes("plain text"));
    request.archive = dir.path / "not-an-archive.w3x";
    CHECK_FALSE(CommitToArchive(request).ok);
}

TEST_CASE("A commit into a map saved as a folder replaces, adds and lists its files", "[commit][folder]") {
    TempDir dir("whiteout_commit_folder");
    const fs::path map =
        MakeFolderMap(dir.path, "test.w3x", WriteImportList(OneImport(21, "war3mapImported\\old.blp")));
    CHECK(CommitModelPath(map, ArchiveKind::Wc3Map, CommitGame::Warcraft3, "Footman", {}) ==
          "war3mapImported\\Footman.mdx");

    CommitRequest request;
    request.archive = map;
    request.kind = ArchiveKind::Wc3Map;
    request.files = Stage(dir.path / "stage", "war3mapImported\\Units\\Footman.mdx");
    const CommitReport report = CommitToArchive(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(report.added ==
          std::vector<std::string>{"war3mapImported\\Units\\Footman.mdx", "war3mapImported\\Footman_fx\\dust.pkb"});
    CHECK(report.replaced == std::vector<std::string>{"war3mapImported\\old.blp"});
    CHECK(report.imported == 2);
    CHECK_FALSE(report.importListCreated);

    // Loose, at the archive's paths, inside the import folder the map already
    // had and over the file it held: five files, none left beside its place.
    const std::map<std::string, std::vector<u8>> files = Snapshot(map);
    REQUIRE(files.size() == 5);
    CHECK(files.at("war3mapimported/units/footman.mdx") == Bytes("MDLX model"));
    CHECK(files.at("war3mapimported/old.blp") == Bytes("new texture"));
    CHECK(files.at("war3mapimported/footman_fx/dust.pkb") == Bytes("popcorn"));
    CHECK(files.contains("war3map.j"));

    const std::optional<ImportList> list = ParseImportList(files.at("war3map.imp"));
    REQUIRE(list.has_value());
    REQUIRE(list->entries.size() == 3);
    CHECK(list->entries[1].path == "war3mapImported\\Units\\Footman.mdx");
    CHECK(list->entries[1].flag == kImportFullPathReforged);
    CHECK(list->entries[2].path == "war3mapImported\\Footman_fx\\dust.pkb");

    // A second commit of that model defaults to where the folder holds it.
    CHECK(CommitModelPath(map, ArchiveKind::Wc3Map, CommitGame::Warcraft3, "footman", {}) ==
          "War3MapImported\\Units\\Footman.mdx");
    const CommitReport again = CommitToArchive(request);
    REQUIRE(again.ok);
    CHECK(again.added.empty());
    CHECK(again.replaced.size() == 3);
    CHECK(again.imported == 0);
    CHECK(Snapshot(map).size() == 5);
}

TEST_CASE("A folder without an import list gets one; a StarCraft II folder has none", "[commit][folder]") {
    TempDir dir("whiteout_commit_folder_kinds");
    const fs::path map = MakeFolderMap(dir.path, "plain.w3m", {});
    CommitRequest request;
    request.archive = map;
    request.kind = ArchiveKind::Wc3Map;
    request.files = Stage(dir.path / "stage", "war3mapImported\\Footman.mdx");
    const CommitReport report = CommitToArchive(request);
    INFO(report.error);
    REQUIRE(report.ok);
    CHECK(report.importListCreated);
    CHECK(report.imported == 3);
    const std::optional<ImportList> list = ParseImportList(ReadAll(map / "war3map.imp"));
    REQUIRE(list.has_value());
    CHECK(list->entries.size() == 3);

    const fs::path sc2 = dir.path / "test.SC2Map";
    WriteAll(sc2 / "MapInfo", Bytes("map info"));
    request.archive = sc2;
    request.kind = ArchiveKind::Sc2Map;
    request.files = Stage(dir.path / "stage2", "Assets\\Footman.m3");
    const CommitReport sc2Report = CommitToArchive(request);
    INFO(sc2Report.error);
    REQUIRE(sc2Report.ok);
    CHECK(sc2Report.imported == 0);
    CHECK_FALSE(fs::exists(sc2 / "war3map.imp"));
    CHECK(ReadAll(sc2 / "Assets" / "Footman.m3") == Bytes("MDLX model"));
    CHECK(CommitModelPath(sc2, ArchiveKind::Sc2Map, CommitGame::StarCraft2, "footman", {}) == "Assets\\Footman.m3");
}

TEST_CASE("A folder commit that cannot finish leaves the folder as it was", "[commit][folder]") {
    TempDir dir("whiteout_commit_folder_refused");
    // An import list cut short, as in an archive: nothing is written past it.
    const fs::path broken = MakeFolderMap(dir.path, "broken.w3m", std::vector<u8>{1, 0, 0, 0, 9, 0, 0, 0, 21, 'a'});
    CommitRequest request;
    request.archive = broken;
    request.kind = ArchiveKind::Wc3Map;
    request.files = Stage(dir.path / "stage", "war3mapImported\\Footman.mdx");
    std::map<std::string, std::vector<u8>> before = Snapshot(broken);
    CommitReport report = CommitToArchive(request);
    CHECK_FALSE(report.ok);
    CHECK_FALSE(report.partial);
    CHECK(report.error.find("war3map.imp") != std::string::npos);
    CHECK(Snapshot(broken) == before);

    // A file standing where the import folder has to be: the first write
    // fails, and what was written beside its place is taken away again.
    const fs::path blocked = dir.path / "blocked.w3x";
    WriteAll(blocked / "war3map.j", Bytes("script"));
    WriteAll(blocked / "Sounds" / "a.wav", Bytes("sound"));
    WriteAll(blocked / "war3mapImported", Bytes("not a folder"));
    request.archive = blocked;
    request.files = {{dir.path / "stage" / "Footman.mdx", "Sounds\\Footman.mdx"},
                     {dir.path / "stage" / "war3mapImported" / "old.blp", "war3mapImported\\old.blp"}};
    before = Snapshot(blocked);
    report = CommitToArchive(request);
    CHECK_FALSE(report.ok);
    CHECK_FALSE(report.partial);
    CHECK(report.error.find("could not write") != std::string::npos);
    CHECK(Snapshot(blocked) == before);
}

TEST_CASE("An exported model lands in the map beside the files it names", "[commit][export]") {
    TempDir dir("whiteout_commit_export");
    const fs::path map = MakeMap(dir.path, "export.w3x", WriteImportList(OneImport(21, "war3mapImported\\old.blp")));

    whiteout::textures::Texture white = whiteout::textures::Texture::create2D(whiteout::textures::PixelFormat::RGBA8, 4, 4, 1);
    std::fill(white.mipData(0).begin(), white.mipData(0).end(), u8{255});
    MemoryProvider provider;
    provider.files["textures\\white.blp"] = whiteout::textures::png::Writer().write(white);

    // The export as Commit runs it: into a staging folder that stands for the
    // archive's root, the model at its leaf name.
    const fs::path staging = dir.path / "stage";
    fs::create_directories(staging);
    io::MdxModelAdapter adapter(QuadModel());
    MdxExportRequest request;
    request.subject = {&adapter, &provider, staging / "Quad.mdx", "Quad"};
    request.options.texturePrefix = "war3mapImported\\";
    const MdxExportReport exported = ExportModelAsMdx(request);
    INFO(exported.error);
    REQUIRE(exported.ok);
    REQUIRE(exported.textures.exported == 1);

    CommitRequest commit;
    commit.archive = map;
    commit.kind = ArchiveKind::Wc3Map;
    commit.files = CollectStagedFiles(staging, staging / "Quad.mdx", "war3mapImported\\Units\\Quad.mdx");
    const CommitReport report = CommitToArchive(commit);
    INFO(report.error);
    REQUIRE(report.ok);

    // Read back out of the archive, the model names a texture the archive holds.
    std::optional<mpq::Storage> storage = mpq::Storage::open(map.string());
    REQUIRE(storage.has_value());
    const std::optional<std::vector<u8>> model = storage->readFile("war3mapImported\\Units\\Quad.mdx");
    REQUIRE(model.has_value());
    WriteAll(dir.path / "back.mdx", *model);
    whiteout::mdx::Parser parser(whiteout::mdx::Parser::UpgradeMode::PreserveOriginal);
    const whiteout::mdx::Model back = parser.parse(io::PathToUtf8(dir.path / "back.mdx"));
    REQUIRE(back.textures.size() == 1);
    const std::string named = back.textures[0].fileName;
    CHECK(named == "war3mapImported\\textures\\white.dds");
    const std::optional<std::vector<u8>> texture = storage->readFile(named);
    REQUIRE(texture.has_value());
    CHECK(texture->size() > 128);
    CHECK(std::memcmp(texture->data(), "DDS ", 4) == 0);

    const std::optional<ImportList> list = ParseImportList(*storage->readFile("war3map.imp"));
    REQUIRE(list.has_value());
    REQUIRE(list->entries.size() == 3);
    CHECK(list->entries[1].path == "war3mapImported\\Units\\Quad.mdx");
    CHECK(list->entries[2].path == named);
}

TEST_CASE("An export leaves the game's own textures in the game", "[commit][export]") {
    TempDir dir("whiteout_commit_game_textures");
    whiteout::textures::Texture white = whiteout::textures::Texture::create2D(whiteout::textures::PixelFormat::RGBA8, 4, 4, 1);
    std::fill(white.mipData(0).begin(), white.mipData(0).end(), u8{255});
    MemoryProvider provider;
    provider.files["textures\\white.blp"] = whiteout::textures::png::Writer().write(white);
    provider.files["Textures\\Footman.blp"] = provider.files["textures\\white.blp"];
    provider.gameFiles.insert("Textures\\Footman.blp");

    // The quad over two layers: the user's texture, then Warcraft III's.
    whiteout::mdx::Model quad = QuadModel();
    whiteout::mdx::Texture shipped;
    shipped.fileName = "Textures\\Footman.blp";
    quad.textures.push_back(shipped);
    whiteout::mdx::Layer over = quad.materials[0].layers[0];
    over.textureId = 1;
    quad.materials[0].layers.push_back(over);

    const fs::path staging = dir.path / "stage";
    fs::create_directories(staging);
    io::MdxModelAdapter adapter(std::move(quad));
    MdxExportRequest request;
    request.subject = {&adapter, &provider, staging / "Quad.mdx", "Quad"};
    request.options.texturePrefix = "war3mapImported\\";
    const MdxExportReport exported = ExportModelAsMdx(request);
    INFO(exported.error);
    REQUIRE(exported.ok);
    CHECK(exported.textures.exported == 1);
    CHECK(exported.textures.inGame == 1);

    // The prefix is on the user's texture alone, and so is the file: a commit
    // stages what the export wrote, so the game's texture never reaches the map.
    whiteout::mdx::Parser parser(whiteout::mdx::Parser::UpgradeMode::PreserveOriginal);
    const whiteout::mdx::Model back = parser.parse(io::PathToUtf8(staging / "Quad.mdx"));
    REQUIRE(back.textures.size() == 2);
    CHECK(back.textures[0].fileName == "war3mapImported\\textures\\white.dds");
    CHECK(back.textures[1].fileName == "Textures\\Footman.blp");
    const std::vector<StagedFile> staged = CollectStagedFiles(staging, staging / "Quad.mdx", "Units\\Quad.mdx");
    CHECK(staged.size() == 2);
}

TEST_CASE("A classic export writes and names .blp and .tga alone", "[commit][export][classic]") {
    TempDir dir("whiteout_export_classic_textures");
    whiteout::textures::Texture white = whiteout::textures::Texture::create2D(whiteout::textures::PixelFormat::RGBA8, 4, 4, 1);
    std::fill(white.mipData(0).begin(), white.mipData(0).end(), u8{255});
    MemoryProvider provider;
    const std::vector<u8> png = whiteout::textures::png::Writer().write(white);
    for (const char* name : {"textures/white.dds", "textures/cape.tga", "Textures/Footman.dds"})
        provider.files[name] = png;
    provider.gameFiles.insert("Textures/Footman.dds");

    whiteout::mdx::Model quad = QuadModel();
    quad.textures[0].fileName = "textures/white.dds";
    for (const char* name : {"textures/cape.tga", "Textures/Footman.dds"}) {
        whiteout::mdx::Layer over = quad.materials[0].layers[0];
        over.textureId = static_cast<u32>(quad.textures.size());
        quad.materials[0].layers.push_back(over);
        whiteout::mdx::Texture texture;
        texture.fileName = name;
        quad.textures.push_back(texture);
    }
    io::MdxModelAdapter adapter(std::move(quad));

    MdxExportRequest request;
    request.subject = {&adapter, &provider, dir.path / "Quad.mdx", "Quad"};
    request.options.profile = whiteout::models::wem::ProfileId::Wc3Classic;
    const auto names = [&] {
        const MdxExportReport exported = ExportModelAsMdx(request);
        INFO(exported.error);
        REQUIRE(exported.ok);
        whiteout::mdx::Parser parser(whiteout::mdx::Parser::UpgradeMode::PreserveOriginal);
        const whiteout::mdx::Model back = parser.parse(io::PathToUtf8(dir.path / "Quad.mdx"));
        CHECK(back.version == 800);
        std::vector<std::string> out;
        for (const whiteout::mdx::Texture& texture : back.textures)
            out.push_back(texture.fileName);
        return out;
    };
    const std::vector<std::string> classic = {"textures\\white.blp", "textures\\cape.tga", "Textures\\Footman.blp"};

    request.options.textures = false;
    CHECK(names() == classic);
    CHECK_FALSE(fs::exists(dir.path / "textures"));

    request.options.textures = true;
    CHECK(names() == classic);
    const std::vector<u8> blp = ReadAll(dir.path / "textures" / "white.blp");
    REQUIRE(blp.size() > 4);
    CHECK(std::memcmp(blp.data(), "BLP1", 4) == 0);
    // Uncompressed true colour, the kind of TGA classic reads.
    const std::vector<u8> tga = ReadAll(dir.path / "textures" / "cape.tga");
    REQUIRE(tga.size() > 18);
    CHECK(tga[2] == 2);
    // The game's own is named the classic way too, and still not written.
    CHECK_FALSE(fs::exists(dir.path / "Textures" / "Footman.blp"));
}
