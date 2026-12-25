// ============================================================================
// Diablo III outfit presets (tools/editor/features/d3_outfit_presets.h):
// the `d3_outfits.ini` round trip, the section-name sanitising, and what an
// absent preset reads as — the load path unequips every slot a preset leaves
// out, so "absent" has to stay distinguishable from "empty".
// ============================================================================

#include "features/d3_outfit_presets.h"
#include "features/d3_visual_slots.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace whiteout::flakes;

namespace {

struct TempFile {
    std::filesystem::path path;
    explicit TempFile(const char* name)
        : path(std::filesystem::temp_directory_path() / "wdx_d3_outfit_presets_test" / name) {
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

TEST_CASE("A Diablo III outfit round-trips by name", "[viewer][d3]") {
    TempFile file("roundtrip.ini");
    const OutfitPreset heavy{"Heavy", "Crusader", true, "head:Unique_Helm_001,head_dye:7,righthand:x1_flail1H_norm_base_01"};
    REQUIRE(D3Outfits(file.path).Write(heavy));
    const auto read = D3Outfits(file.path).Read("Heavy");
    REQUIRE(read);
    CHECK(read->playerClass == "Crusader");
    CHECK(read->female);
    CHECK(read->words == heavy.words);
}

TEST_CASE("A Diablo III outfit of before reads as words", "[viewer][d3]") {
    TempFile file("old.ini");
    {
        std::ofstream out(file.path, std::ios::binary);
        out << "[Heavy]\nSlot1=Barbarian_Torso_A\nSlot4=Sword_1H_101\nDye1=7\nSheathed=1\n"
               "[Naked]\nSheathed=0\n"
               "[v1_2 _test__x]\nSlot3=Gloves_C\nSheathed=0\n";
    }
    const std::vector<OutfitPreset> all = D3Outfits(file.path).List();
    REQUIRE(all.size() == 3);
    CHECK(all[0].name == "Heavy");
    CHECK(all[0].playerClass.empty());
    CHECK(all[0].words == "torso:Barbarian_Torso_A,torso_dye:7,righthand:Sword_1H_101,sheathed");
    CHECK(all[1].name == "Naked");
    CHECK(all[1].words.empty());
    // Read back under the name the user typed.
    CHECK(D3Outfits(file.path).Read("v1.2 [test]=x")->words == "hands:Gloves_C");
    // Saved again, it is a section of today's.
    REQUIRE(D3Outfits(file.path).Rename("Heavy", "Heavier"));
    CHECK(ReadAll(file.path).find("Slot4") == std::string::npos);
    CHECK(D3Outfits(file.path).Read("Heavier")->words == all[0].words);
    CHECK_FALSE(D3Outfits(file.path).Read("Nothing"));
}

TEST_CASE("Command-line slot names follow the visual slot table", "[viewer][d3]") {
    CHECK(D3VisualSlotFromCliName("legs") == std::optional<i32>(7));
    CHECK(D3VisualSlotFromCliName("righthand") == std::optional<i32>(4));
    CHECK(D3VisualSlotFromCliName("2") == std::optional<i32>(2));
    CHECK(D3VisualSlotFromCliName("007") == std::optional<i32>(7));
    CHECK(D3VisualSlotFromCliName("wings") == std::optional<i32>(8));
    CHECK_FALSE(D3VisualSlotFromCliName("10").has_value());
    CHECK_FALSE(D3VisualSlotFromCliName("Legs").has_value());
    CHECK_FALSE(D3VisualSlotFromCliName("").has_value());
    CHECK_FALSE(D3VisualSlotFromCliName("-1").has_value());
}
