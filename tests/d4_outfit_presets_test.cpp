// ============================================================================
// Diablo IV outfit presets (tools/editor/features/d4_outfit_presets.h): the
// `d4_outfits.ini` round trip, a save replacing its own section only, and
// names that would break the section.
// ============================================================================

#include "features/d4_outfit_presets.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace whiteout::flakes;

namespace {

struct TempFile {
    std::filesystem::path path;
    explicit TempFile(const char* name)
        : path(std::filesystem::temp_directory_path() / "wdx_d4_outfit_presets_test" / name) {
        std::filesystem::create_directories(path.parent_path());
        std::filesystem::remove(path);
    }
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

std::string ReadAll(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

TEST_CASE("A Diablo IV outfit round-trips by name", "[viewer][d4]") {
    TempFile file("roundtrip.ini");
    const OutfitPreset heavy{"Heavy", "Barbarian", true,
                               "face:African,hair:H09_Barbarian Mohawk,skin:12,chest:Chest_Cosmetic_Barbarian_150_stor,"
                               "chest_dye:Dark Red,slashing:Sword2H_stor039,draw:slashing,sheathed"};
    REQUIRE(D4Outfits(file.path).Write(heavy));
    const auto read = D4Outfits(file.path).Read("Heavy");
    REQUIRE(read);
    CHECK(read->name == "Heavy");
    CHECK(read->playerClass == "Barbarian");
    CHECK(read->female);
    CHECK(read->words == heavy.words);
    CHECK(D4Outfits(file.path).List().size() == 1);
}

TEST_CASE("Saving a Diablo IV outfit replaces its own section only", "[viewer][d4]") {
    TempFile file("replace.ini");
    REQUIRE(D4Outfits(file.path).Write({"Set", "Druid", false, "helm:Helm_A,legs:Pants_A"}));
    REQUIRE(D4Outfits(file.path).Write({"Other", "Rogue", false, "boots:Boots_B"}));
    REQUIRE(D4Outfits(file.path).Write({"Set", "Druid", false, "helm:Helm_B"}));
    CHECK(D4Outfits(file.path).Read("Set")->words == "helm:Helm_B");
    CHECK(D4Outfits(file.path).Read("Other")->words == "boots:Boots_B");
}

TEST_CASE("A Diablo IV outfit of before reads as words", "[viewer][d4]") {
    TempFile file("old.ini");
    {
        std::ofstream out(file.path, std::ios::binary);
        out << "[Heavy]\nSlot0=Chest_A\nDye0=Dark Red\nSlot4=Helm_A\nSlot6=Sword_stor039\nSlot7=Axe_B\n"
               "Face=African\nHair=H09_Barbarian Mohawk\nSheathed=1\n"
               "[Horse]\nSlot5=HorseArmor_1\nSheathed=0\n"
               "[Nothing]\nSheathed=0\n";
    }
    const std::vector<OutfitPreset> all = D4Outfits(file.path).List();
    REQUIRE(all.size() == 2);
    CHECK(all[0].name == "Heavy");
    CHECK(all[0].playerClass.empty());
    CHECK(all[0].words == "face:African,hair:H09_Barbarian Mohawk,chest:Chest_A,chest_dye:Dark Red,helm:Helm_A,"
                          "Sword_stor039,Axe_B,sheathed");
    CHECK(all[1].playerClass == kD4MountOutfit);
    CHECK(all[1].words == "barding:HorseArmor_1");
    // Renamed, it is a section of today's.
    REQUIRE(D4Outfits(file.path).Rename("Heavy", "Heavier"));
    CHECK(ReadAll(file.path).find("Slot0") == std::string::npos);
    CHECK(D4Outfits(file.path).Read("Heavier")->words == all[0].words);
}

TEST_CASE("A Diablo IV outfit is renamed and removed", "[viewer][d4]") {
    TempFile file("rename.ini");
    REQUIRE(D4Outfits(file.path).Write({"One", "Druid", false, "helm:Helm_A"}));
    REQUIRE(D4Outfits(file.path).Write({"Two", "Druid", false, "helm:Helm_B"}));
    CHECK_FALSE(D4Outfits(file.path).Rename("One", "Two")); // taken
    CHECK_FALSE(D4Outfits(file.path).Rename("Three", "Four"));
    CHECK_FALSE(D4Outfits(file.path).Rename("One", "  "));
    CHECK(D4Outfits(file.path).Rename("One", "Three"));
    CHECK_FALSE(D4Outfits(file.path).Read("One"));
    CHECK(D4Outfits(file.path).Read("Three")->words == "helm:Helm_A");
    CHECK(D4Outfits(file.path).Remove("Three"));
    CHECK_FALSE(D4Outfits(file.path).Remove("Three"));
    CHECK(D4Outfits(file.path).List().size() == 1);
}

TEST_CASE("A Diablo IV outfit's name cannot break the file", "[viewer][d4]") {
    TempFile file("names.ini");
    REQUIRE(D4Outfits(file.path).Write({" v1.2 [test]=x", "Druid", false, "gloves:Gloves_C"}));
    REQUIRE(D4Outfits(file.path).List().size() == 1);
    CHECK(D4Outfits(file.path).List()[0].name == "v1_2 _test__x");
    CHECK(D4Outfits(file.path).Read("v1.2 [test]=x")->words == "gloves:Gloves_C");
    CHECK_FALSE(D4Outfits(file.path).Read("Nothing"));
    CHECK_FALSE(D4Outfits(file.path).Write({"  ", "Druid", false, "gloves:Gloves_C"}));
}
