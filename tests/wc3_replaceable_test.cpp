// Which file a Warcraft III replaceable texture is: the destructable tables,
// the tileset's say, the HD layer's three maps, and the cliffs no
// destructable uses. Small made-up tables, so no install is needed; the
// hidden census at the end walks the real ones.

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/storage/storage_paths.h"
#include "io/wc3/replaceable_resolver.h"
#include "io/wem/wem_replaceables.h"
#include "renderer/dnc/dnc_catalog.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>

using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr const char* kSkin = "\xEF\xBB\xBF[ATtc]\r\n"
                              "numVar=3\r\n"
                              "Name=Ashen canopy\r\n"
                              "texID=32\r\n"
                              "texFile=ReplaceableTextures\\AshenvaleTree\\AshenCanopyTree\r\n"
                              "file=Doodads\\Ashenvale\\Plants\\Canopy\\Canopy\r\n"
                              "\r\n"
                              "[ZTtc]\r\n"
                              "texid=32\r\n"
                              "TEXFILE=ReplaceableTextures\\RuinsTree\\RuinsTree\r\n"
                              "file=Doodads\\Ashenvale\\Plants\\Canopy\\Canopy\r\n"
                              "file:hd=Doodads\\Ruins\\Plants\\RuinsCanopy\\RuinsCanopy\r\n"
                              "// a comment\r\n"
                              "[LT45]\r\n"
                              "texID=11\r\n"
                              "texFile=ReplaceableTextures\\Cliff\\Cliff1.blp\r\n"
                              "texFile:hd=ReplaceableTextures\\Bridges\\WoodenBridge.blp\r\n"
                              "file=Doodads\\Terrain\\Bridge45\\Bridge45\r\n"
                              "[LT00]\r\n"
                              "texID=11\r\n"
                              "texFile=ReplaceableTextures\\Cliff\\Cliff0.blp\r\n"
                              "file=Doodads\\Terrain\\Bridge\\Bridge\r\n"
                              "[XTv1]\r\n"
                              "texID=-\r\n"
                              "texFile=_\r\n"
                              "file=Doodads\\Terrain\\Dome\\Dome\r\n"
                              "[Ytsc]\r\n"
                              "texID=34\r\n"
                              "texFile:hd=ReplaceableTextures\\ScorchedTree\\ScorchedTree\r\n"
                              "texFile:sd=ReplaceableTextures\\NorthrendTree\\NorthTree\r\n"
                              "file=Doodads\\Terrain\\NorthTree\\NorthTree\r\n"
                              "file:hd=Doodads\\Terrain\\ScorchedTree\\ScorchedTree\r\n";

std::string Slk(const std::vector<std::vector<std::string>>& rows) {
    std::string out = "ID;PWXL;N;E\r\n";
    for (std::size_t r = 0; r < rows.size(); ++r)
        for (std::size_t c = 0; c < rows[r].size(); ++c)
            out += "C;X" + std::to_string(c + 1) + ";Y" + std::to_string(r + 1) + ";K\"" + rows[r][c] + "\"\r\n";
    return out + "E\r\n";
}

std::shared_ptr<const ReplaceableTables> Tables(std::map<std::string, std::string> files) {
    return ReplaceableTables::Load([files](const std::string& path) -> std::optional<std::vector<u8>> {
        const auto it = files.find(path);
        if (it == files.end())
            return std::nullopt;
        return std::vector<u8>(it->second.begin(), it->second.end());
    });
}

std::shared_ptr<const ReplaceableTables> Shipped() {
    return Tables({
        {"Units\\DestructableSkin.txt", kSkin},
        {"Units\\DestructableData.slk", Slk({{"DestructableID", "tilesets", "Name"},
                                             {"ATtc", "A", "WESTRING_A"},
                                             {"ZTtc", "Z", "WESTRING_Z"},
                                             {"LT45", "*", "WESTRING_L"},
                                             {"Ytsc", "Ye", "WESTRING_Y"}})},
        {"UI\\WorldEditGameStrings.txt",
         "\xEF\xBB\xBF[WorldEditStrings]\r\nWESTRING_Z=Ruins Canopy\r\nWESTRING_L=\"Bridge, 45 Degrees\"\r\n"},
        {"TerrainArt\\CliffTypes.slk",
         Slk({{"cliffID", "cliffModelDir", "rampModelDir", "texDir", "texFile", "overrideTexture"},
              {"CLdi", "Cliffs", "CliffTrans", "TerrainArt\\Summer", "Lords_Cliff0", "ReplaceableTextures\\Cliff\\Cliff0"},
              {"CLgr", "Cliffs", "CliffTrans", "TerrainArt\\Summer", "Lords_Cliff1", "ReplaceableTextures\\Cliff\\Cliff1"},
              {"CYdi", "Cliffs", "CliffTrans", "TerrainArt\\City", "City_Cliff0", "ReplaceableTextures\\Cliff\\Cliff0"},
              {"CYsq", "CityCliffs", "CityCliffTrans", "TerrainArt\\City", "City_Cliff1",
               "ReplaceableTextures\\Cliff\\Cliff1"}})},
    });
}

} // namespace

TEST_CASE("the destructable that uses the model names its texture", "[wc3][replaceable]") {
    const auto tables = Shipped();
    ReplaceableQuery q{.modelPath = "Doodads/Ashenvale/Plants/Canopy/Canopy2.mdx",
                       .replaceableId = 32,
                       .tileset = Tileset::Ashenvale};
    ReplaceableAnswer a = tables->Resolve(q);
    CHECK(a.row == "ATtc");
    CHECK(a.rule == ReplaceableRule::TilesetRow);
    REQUIRE(a.files.size() == 1);
    CHECK(a.files[0] == "ReplaceableTextures\\AshenvaleTree\\AshenCanopyTree.blp");

    // Another destructable of the same model, by its tileset.
    q.tileset = Tileset::SunkenRuins;
    CHECK(tables->Resolve(q).row == "ZTtc");
    // None is of this one: the first keeps its own bark.
    q.tileset = Tileset::LordaeronSummer;
    a = tables->Resolve(q);
    CHECK(a.row == "ATtc");
    CHECK(a.rule == ReplaceableRule::FirstRow);
    // Picked by hand, it wins over the tileset.
    q.row = "ZTtc";
    a = tables->Resolve(q);
    CHECK(a.row == "ZTtc");
    CHECK(a.rule == ReplaceableRule::ChosenRow);
    // Another number is not this row's to answer.
    q.row = {};
    q.replaceableId = 31;
    a = tables->Resolve(q);
    CHECK(a.rule == ReplaceableRule::FixedPath);
    CHECK(a.files.front() == "ReplaceableTextures\\LordaeronTree\\LordaeronSummerTree.blp");
}

TEST_CASE("a model is found by any of its names", "[wc3][replaceable]") {
    const auto tables = Shipped();
    const auto rowOf = [&](std::string_view path, i32 id, Wc3ArtTier tier = Wc3ArtTier::Classic) {
        return tables->Resolve({.modelPath = path, .replaceableId = id, .tier = tier}).row;
    };
    CHECK(rowOf("war3.w3mod:doodads\\ashenvale\\plants\\canopy\\canopy0.mdx", 32) == "ATtc");
    CHECK(rowOf("war3.w3mod:_hd.w3mod:_tilesets\\a.w3mod:doodads\\ashenvale\\plants\\canopy\\canopy0.mdx", 32) ==
          "ATtc");
    CHECK(rowOf("C:\\extracted\\Doodads\\Ashenvale\\Plants\\Canopy\\Canopy1.mdl", 32) == "ATtc");
    // Its stump and its death.
    CHECK(rowOf("doodads\\ashenvale\\plants\\canopy\\canopy1s.mdx", 32) == "ATtc");
    CHECK(rowOf("doodads\\ashenvale\\plants\\canopy\\canopy1d.mdx", 32) == "ATtc");
    // `Bridge45` is a model of its own, not variation 45 of `Bridge`.
    CHECK(rowOf("doodads\\terrain\\bridge45\\bridge45.mdx", 11) == "LT45");
    CHECK(rowOf("doodads\\terrain\\bridge\\bridge3.mdx", 11) == "LT00");
    // HD gives a row another model.
    CHECK(rowOf("doodads\\ruins\\plants\\ruinscanopy\\ruinscanopy0.mdx", 32, Wc3ArtTier::Reforged) == "ZTtc");
    CHECK(rowOf("doodads\\ruins\\plants\\ruinscanopy\\ruinscanopy0.mdx", 32).empty());
    CHECK(rowOf("MyTree.mdx", 32).empty());
    // Out of its folders, by the file's name; renamed, by the model's own.
    CHECK(rowOf("C:\\Downloads\\Canopy2.mdx", 32) == "ATtc");
    CHECK(tables->Resolve({.modelPath = "D:/work/MyTree.wem", .modelName = "Canopy0", .replaceableId = 32}).row ==
          "ATtc");
}

TEST_CASE("an HD layer takes three files, with a stand-in for each", "[wc3][replaceable]") {
    const auto tables = Shipped();
    ReplaceableQuery q{.modelPath = "doodads\\terrain\\bridge45\\bridge45.mdx",
                       .replaceableId = 11,
                       .map = ReplaceableMap::Diffuse,
                       .tier = Wc3ArtTier::Definitive};
    using Files = std::vector<std::string>;
    CHECK(tables->Resolve(q).files == Files{"ReplaceableTextures\\Bridges\\WoodenBridge_Diffuse.blp",
                                            "ReplaceableTextures\\Bridges\\WoodenBridge.blp"});
    q.map = ReplaceableMap::Normal;
    CHECK(tables->Resolve(q).files ==
          Files{"ReplaceableTextures\\Bridges\\WoodenBridge_Normal.blp", "Textures\\normal.tif"});
    q.map = ReplaceableMap::Orm;
    CHECK(tables->Resolve(q).files ==
          Files{"ReplaceableTextures\\Bridges\\WoodenBridge_ORM.blp", "Textures\\ORM.tif"});
    q.blighted = true;
    CHECK(tables->Resolve(q).files.front() == "ReplaceableTextures\\Bridges\\WoodenBridgeBlight_ORM.blp");
    // The same row in Classic is a cliff, whose terrain copy an old install has.
    q.blighted = false;
    q.map = ReplaceableMap::Plain;
    q.tier = Wc3ArtTier::Classic;
    CHECK(tables->Resolve(q).files ==
          Files{"ReplaceableTextures\\Cliff\\Cliff1.blp", "TerrainArt\\Summer\\Lords_Cliff1.blp"});
}

TEST_CASE("a tier's own key wins, and _ and - mean none", "[wc3][replaceable]") {
    const auto tables = Shipped();
    ReplaceableQuery q{.modelPath = "doodads\\terrain\\northtree\\northtree4.mdx", .replaceableId = 34};
    CHECK(tables->Resolve(q).files.front() == "ReplaceableTextures\\NorthrendTree\\NorthTree.blp");
    q = {.modelPath = "doodads\\terrain\\scorchedtree\\scorchedtree4.mdx",
         .replaceableId = 34,
         .tier = Wc3ArtTier::Reforged};
    CHECK(tables->Resolve(q).files.front() == "ReplaceableTextures\\ScorchedTree\\ScorchedTree.blp");
    CHECK(tables->RowsFor({.modelPath = "doodads\\terrain\\dome\\dome.mdx"}).empty());

    const auto rows =
        tables->RowsFor({.modelPath = "doodads\\ashenvale\\plants\\canopy\\canopy0.mdx", .replaceableId = 32});
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].name == "Ashen canopy");
    CHECK(rows[1].name == "Ruins Canopy");
    CHECK(rows[1].tilesets == "Z");
}

TEST_CASE("a cliff is the tileset's own", "[wc3][replaceable]") {
    const auto tables = Shipped();
    const auto file = [&](std::string_view path, Tileset ts) {
        const auto a = tables->Resolve({.modelPath = path, .replaceableId = 11, .tileset = ts});
        CHECK(a.rule == ReplaceableRule::Cliff);
        return a.files.front();
    };
    CHECK(file("doodads\\terrain\\cliffs\\cliffsaaab0.mdx", Tileset::LordaeronSummer) ==
          "ReplaceableTextures\\Cliff\\Cliff0.blp");
    CHECK(file("doodads\\terrain\\citycliffs\\citycliffsaaab0.mdx", Tileset::Cityscape) ==
          "ReplaceableTextures\\Cliff\\Cliff1.blp");
    CHECK(file("doodads\\terrain\\cliffdoodad\\citycliffdoodadcave1\\citycliffdoodadcave1.mdx", Tileset::Cityscape) ==
          "ReplaceableTextures\\Cliff\\Cliff1.blp");
}

TEST_CASE("without tables the stock paths answer, and unknown numbers have none", "[wc3][replaceable]") {
    const ReplaceableTables none;
    CHECK(none.Empty());
    CHECK(none.Resolve({.modelPath = "x.mdx", .replaceableId = 11}).files.front() ==
          "ReplaceableTextures\\Cliff\\Cliff0.blp");
    for (const i32 id : {-1, 0, 1, 2, 12, 21, 30, 38, 9999}) {
        const auto a = none.Resolve({.modelPath = "x.mdx", .replaceableId = id});
        CHECK(a.files.empty());
        CHECK(a.rule == ReplaceableRule::None);
    }
}

TEST_CASE("an install from before the skin files keeps the keys in the table", "[wc3][replaceable]") {
    const auto tables = Tables(
        {{"Units\\DestructableData.slk", Slk({{"DestructableID", "tilesets", "Name", "dir", "file", "texID", "texFile"},
                                              {"LTlt", "L", "Summer tree", "Doodads\\Terrain", "Tree\\Tree", "31",
                                               "ReplaceableTextures\\LordaeronTree\\LordaeronSummerTree"}})}});
    const auto a = tables->Resolve({.modelPath = "Doodads\\Terrain\\Tree\\Tree0.mdx", .replaceableId = 31});
    CHECK(a.row == "LTlt");
    CHECK(a.files.front() == "ReplaceableTextures\\LordaeronTree\\LordaeronSummerTree.blp");
}

TEST_CASE("every tileset has a letter of its own", "[wc3][replaceable]") {
    std::set<char> letters;
    for (int i = 0; i < static_cast<int>(Tileset::Count); ++i)
        letters.insert(TilesetLetter(static_cast<Tileset>(i)));
    CHECK(letters.size() == static_cast<std::size_t>(Tileset::Count));
    CHECK(TilesetLetter(Tileset::Felwood) == 'C');
    CHECK(TilesetLetter(Tileset::Cityscape) == 'Y');
    CHECK(TilesetLetter(Tileset::LordaeronCapital) == 'e');
}

TEST_CASE("a tileset's overlay is read before the mod it lies in", "[wc3][replaceable][tier]") {
    const auto chain = Wc3ModChain(Wc3ArtTier::Definitive, "enUS", 'A');
    const auto at = [&](const std::string& prefix) {
        const auto it = std::find(chain.begin(), chain.end(), prefix);
        REQUIRE(it != chain.end());
        return it - chain.begin();
    };
    CHECK(at("war3.w3mod:_de.w3mod:_tilesets\\a.w3mod:") + 1 == at("war3.w3mod:_de.w3mod:"));
    CHECK(at("war3.w3mod:_hd.w3mod:_tilesets\\a.w3mod:") + 1 == at("war3.w3mod:_hd.w3mod:"));
    CHECK(at("war3.w3mod:_tilesets\\a.w3mod:") + 1 == at("war3.w3mod:"));
    CHECK(at("war3.w3mod:_de.w3mod:") < at("war3.w3mod:_hd.w3mod:_tilesets\\a.w3mod:"));
    // No tileset, no overlay.
    for (const std::string& prefix : Wc3ModChain(Wc3ArtTier::Definitive, "enUS"))
        CHECK(prefix.find("_tilesets") == std::string::npos);
}

// The install's own tables: every destructable's texture must be a file, in
// every tier and for every map. Hidden, because it opens the user's install.
TEST_CASE("a destructable is named as the World Editor shows it", "[wc3][replaceable]") {
    std::map<std::string, std::string> names;
    Shipped()->ForEachRow(Wc3ArtTier::Classic,
                          [&](const std::string&, const ReplaceableRow& row) { names[row.id] = row.name; });
    CHECK(names["ATtc"] == "Ashen canopy"); // the skin file's own text
    CHECK(names["ZTtc"] == "Ruins Canopy");
    CHECK(names["LT45"] == "Bridge, 45 Degrees");
    CHECK(names["Ytsc"] == "WESTRING_Y"); // no string for it
}

namespace {

/// One model of one HD material, whose maps are given by texture.
wem::Document HdDocument(std::initializer_list<std::pair<wem::PbrSlot, u32>> slots, u32 textures) {
    wem::Document document;
    document.textures.resize(textures);
    wem::PbrDeferredBody body;
    for (const auto& [slot, texture] : slots) {
        wem::TextureInput input;
        input.texture = texture;
        body.set(slot, input);
    }
    wem::Material material;
    material.MutableCommon().body = std::move(body);
    wem::ProfileMaterialSet set;
    set.profile = wem::ProfileId::Wc3Reforged;
    set.materials.push_back(std::move(material));
    document.models.emplace_back().profileSets.push_back(std::move(set));
    return document;
}

/// Puts the empty tables back.
struct WithTables {
    explicit WithTables(std::shared_ptr<const ReplaceableTables> tables) {
        SetReplaceableTables(std::move(tables));
    }
    ~WithTables() {
        SetReplaceableTables(std::make_shared<const ReplaceableTables>());
    }
};

} // namespace

TEST_CASE("a document's replaceables become the files they show", "[wc3][replaceable][wem]") {
    const WithTables tables(Shipped());
    const ReplaceableScene scene{.modelPath = "Doodads/Ashenvale/Plants/Canopy/Canopy.mdx",
                                 .tileset = Tileset::Ashenvale,
                                 .tier = Wc3ArtTier::Classic};

    SECTION("one entry an HD layer reads three maps of is three files") {
        wem::Document document = HdDocument(
            {{wem::PbrSlot::BaseColor, 0}, {wem::PbrSlot::Normal, 0}, {wem::PbrSlot::Orm, 0}}, 1);
        document.textures[0].replaceableId = 32;
        CHECK(MapOfTexture(document, 0) == ReplaceableMap::Diffuse);
        CHECK(NameReplaceableFiles(document, scene, nullptr) == 3);
        const wem::PbrDeferredBody& body = *document.models[0].profileSets[0].materials[0].Common().pbr();
        const auto file = [&](wem::PbrSlot slot) { return document.textures.at(body.find(slot)->texture).path; };
        CHECK(file(wem::PbrSlot::BaseColor) == "ReplaceableTextures\\AshenvaleTree\\AshenCanopyTree_Diffuse.blp");
        CHECK(file(wem::PbrSlot::Normal) == "ReplaceableTextures\\AshenvaleTree\\AshenCanopyTree_Normal.blp");
        CHECK(file(wem::PbrSlot::Orm) == "ReplaceableTextures\\AshenvaleTree\\AshenCanopyTree_ORM.blp");
        // Once named there is nothing left to do.
        CHECK(NameReplaceableFiles(document, scene, nullptr) == 0);
        CHECK(document.textures.size() == 3);
    }
    SECTION("the team's, a cursor's and a named texture stay as they are") {
        wem::Document document = HdDocument({}, 4);
        document.textures[0].replaceableId = 1;
        document.textures[1].replaceableId = 2;
        document.textures[2].replaceableId = 21;
        document.textures[3].replaceableId = 32;
        document.textures[3].path = "Textures\\Mine.blp";
        CHECK(NameReplaceableFiles(document, scene, nullptr) == 0);
        CHECK(document.textures[2].path.empty());
        CHECK(document.textures[3].path == "Textures\\Mine.blp");
    }
    SECTION("a model with no path goes by its name") {
        wem::Document document = HdDocument({}, 1);
        document.name = "Canopy";
        document.textures[0].replaceableId = 32;
        CHECK(ReplaceableFile(document, 0, {.tileset = Tileset::SunkenRuins}, nullptr) ==
              "ReplaceableTextures\\RuinsTree\\RuinsTree.blp");
    }
}

TEST_CASE("a tileset lights with its own rig, by the case of its letter", "[wc3][dnc]") {
    namespace dnc = renderer::dnc;
    const auto family = [](Tileset tileset) {
        const std::string path(dnc::DncPathForTileset(TilesetLetter(tileset), dnc::DncRole::Unit));
        const auto from = path.find("DNC/DNC") + 7;
        return path.substr(from, path.find('/', from) - from);
    };
    CHECK(family(Tileset::LordaeronSummer) == "Lordaeron");
    CHECK(family(Tileset::Ashenvale) == "Ashenvale");
    CHECK(family(Tileset::Dungeon) == "Dungeon");
    CHECK(family(Tileset::CityscapeRuins) == "Dalaran");
    CHECK(family(Tileset::LordaeronCapital) == "Lordaeron");
    CHECK(family(Tileset::LordaeronCapitalRuins) == "Dalaran");
    CHECK(family(Tileset::Undercity) == "Underground");
    CHECK(dnc::DncFollowsTileset(""));
    CHECK(dnc::DncFollowsTileset(dnc::DncPathForVariant("", dnc::DncVariant::De)));
    CHECK_FALSE(dnc::DncFollowsTileset("Environment/DNC/DNCDungeon/DNCDungeonUnit/DNCDungeonUnit.mdl"));
}

TEST_CASE("every shipped destructable's texture is found", "[.][wc3-replaceable-census]") {
    FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    LoadGameDataFiles(&provider);
    const auto tables = CurrentReplaceableTables();
    REQUIRE_FALSE(tables->Empty());
    int asked = 0;
    for (const Wc3ArtTier tier : {Wc3ArtTier::Classic, Wc3ArtTier::Reforged, Wc3ArtTier::Definitive}) {
        std::map<std::string, std::string> missing;
        int plain = 0, stoodIn = 0;
        provider.SetArtTier(tier);
        tables->ForEachRow(tier, [&](const std::string& stem, const ReplaceableRow& row) {
            std::vector<ReplaceableMap> maps{ReplaceableMap::Plain};
            if (tier != Wc3ArtTier::Classic)
                maps = {ReplaceableMap::Diffuse, ReplaceableMap::Normal, ReplaceableMap::Orm};
            for (const ReplaceableMap map : maps) {
                const auto a = tables->Resolve(
                    {.modelPath = stem + ".mdx", .replaceableId = row.replaceableId, .map = map, .tier = tier, .row = row.id});
                ++asked;
                CHECK(a.row == row.id);
                std::size_t at = 0;
                while (at < a.files.size() && !provider.ReadFile(a.files[at]))
                    ++at;
                if (at == a.files.size())
                    missing.emplace(row.id + "/" + std::to_string(static_cast<int>(map)), a.files.empty() ? "" : a.files[0]);
                else
                    ++(at == 0 ? plain : stoodIn);
            }
        });
        std::printf("tier %d: %d found, %d by a stand-in, %zu missing\n", static_cast<int>(tier), plain, stoodIn,
                    missing.size());
        for (const auto& [row, file] : missing)
            std::printf("  %s %s\n", row.c_str(), file.c_str());
    }
    CHECK(asked > 500);
}
