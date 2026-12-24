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
    const D4OutfitPreset heavy{"Heavy", "Barbarian", true,
                               "face:African,hair:H09_Barbarian Mohawk,skin:12,chest:Chest_Cosmetic_Barbarian_150_stor,"
                               "chest_dye:Dark Red,slashing:Sword2H_stor039,draw:slashing,sheathed"};
    REQUIRE(WriteD4OutfitPreset(file.path, heavy));
    const auto read = ReadD4OutfitPreset(file.path, "Heavy");
    REQUIRE(read);
    CHECK(read->name == "Heavy");
    CHECK(read->playerClass == "Barbarian");
    CHECK(read->female);
    CHECK(read->words == heavy.words);
    CHECK(ListD4OutfitPresets(file.path).size() == 1);
}

TEST_CASE("Saving a Diablo IV outfit replaces its own section only", "[viewer][d4]") {
    TempFile file("replace.ini");
    REQUIRE(WriteD4OutfitPreset(file.path, {"Set", "Druid", false, "helm:Helm_A,legs:Pants_A"}));
    REQUIRE(WriteD4OutfitPreset(file.path, {"Other", "Rogue", false, "boots:Boots_B"}));
    REQUIRE(WriteD4OutfitPreset(file.path, {"Set", "Druid", false, "helm:Helm_B"}));
    CHECK(ReadD4OutfitPreset(file.path, "Set")->words == "helm:Helm_B");
    CHECK(ReadD4OutfitPreset(file.path, "Other")->words == "boots:Boots_B");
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
    const std::vector<D4OutfitPreset> all = ListD4OutfitPresets(file.path);
    REQUIRE(all.size() == 2);
    CHECK(all[0].name == "Heavy");
    CHECK(all[0].playerClass.empty());
    CHECK(all[0].words == "face:African,hair:H09_Barbarian Mohawk,chest:Chest_A,chest_dye:Dark Red,helm:Helm_A,"
                          "Sword_stor039,Axe_B,sheathed");
    CHECK(all[1].playerClass == D4OutfitPreset::kMount);
    CHECK(all[1].words == "barding:HorseArmor_1");
    // Renamed, it is a section of today's.
    REQUIRE(RenameD4OutfitPreset(file.path, "Heavy", "Heavier"));
    CHECK(ReadAll(file.path).find("Slot0") == std::string::npos);
    CHECK(ReadD4OutfitPreset(file.path, "Heavier")->words == all[0].words);
}

TEST_CASE("A Diablo IV outfit is renamed and removed", "[viewer][d4]") {
    TempFile file("rename.ini");
    REQUIRE(WriteD4OutfitPreset(file.path, {"One", "Druid", false, "helm:Helm_A"}));
    REQUIRE(WriteD4OutfitPreset(file.path, {"Two", "Druid", false, "helm:Helm_B"}));
    CHECK_FALSE(RenameD4OutfitPreset(file.path, "One", "Two")); // taken
    CHECK_FALSE(RenameD4OutfitPreset(file.path, "Three", "Four"));
    CHECK_FALSE(RenameD4OutfitPreset(file.path, "One", "  "));
    CHECK(RenameD4OutfitPreset(file.path, "One", "Three"));
    CHECK_FALSE(ReadD4OutfitPreset(file.path, "One"));
    CHECK(ReadD4OutfitPreset(file.path, "Three")->words == "helm:Helm_A");
    CHECK(RemoveD4OutfitPreset(file.path, "Three"));
    CHECK_FALSE(RemoveD4OutfitPreset(file.path, "Three"));
    CHECK(ListD4OutfitPresets(file.path).size() == 1);
}

TEST_CASE("A Diablo IV outfit's name cannot break the file", "[viewer][d4]") {
    TempFile file("names.ini");
    REQUIRE(WriteD4OutfitPreset(file.path, {" v1.2 [test]=x", "Druid", false, "gloves:Gloves_C"}));
    REQUIRE(ListD4OutfitPresets(file.path).size() == 1);
    CHECK(ListD4OutfitPresets(file.path)[0].name == "v1_2 _test__x");
    CHECK(ReadD4OutfitPreset(file.path, "v1.2 [test]=x")->words == "gloves:Gloves_C");
    CHECK_FALSE(ReadD4OutfitPreset(file.path, "Nothing"));
    CHECK_FALSE(WriteD4OutfitPreset(file.path, {"  ", "Druid", false, "gloves:Gloves_C"}));
}
