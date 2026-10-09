// What a Warcraft III event object plays, as the Nodes form offers it: the
// table's rows found by what is typed, and a pick written to the node without
// taking a name the user gave it.

#include "edit/event_objects.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::edit;

namespace {

/// A slice of `SplatData.slk`, in its order: blood, then footprints.
std::vector<io::EventRow> Splats() {
    return {
        {"DBL0", "DemonBloodLarge0", "ReplaceableTextures\\Splats\\Splat01Mature.blp", false},
        {"HBL0", "HumanBloodLarge0", "ReplaceableTextures\\Splats\\Splat01Mature.blp", false},
        {"HBS0", "HumanBloodSmall0", "ReplaceableTextures\\Splats\\Splat01Mature.blp", false},
        {"FBL0", "FootprintBootLeft0", "ReplaceableTextures\\Splats\\Footprints.blp", true},
        {"FHBL", "FootprintHumanBareLeft", "ReplaceableTextures\\Splats\\Footprints.blp", true},
    };
}

std::vector<std::string> Codes(const std::vector<io::EventRow>& rows, const std::vector<u32>& found) {
    std::vector<std::string> out;
    for (const u32 r : found)
        out.push_back(rows[r].code);
    return out;
}

wem::NodeTree EventTree(const char* name, wem::EventCategory category, const char* code) {
    wem::NodeTree tree;
    wem::Node node;
    node.name = name;
    node.kind = wem::NodeKind::Event;
    node.resetPayloadForKind();
    auto& event = std::get<wem::EventPayload>(node.payload);
    event.category = category;
    event.code = code;
    tree.add(std::move(node));
    return tree;
}

const wem::EventPayload& EventOf(const NodeProps& props) {
    return std::get<wem::EventPayload>(props.payload);
}

} // namespace

TEST_CASE("a table's name for a row reads with its words apart", "[event_objects]") {
    CHECK(EventRowTitle({"HBL0", "HumanBloodLarge0", "", false}) == "Human Blood Large 0");
    CHECK(EventRowTitle({"NBAR", "NEBloodArcher", "", false}) == "NE Blood Archer");
    CHECK(EventRowTitle({"ARAR", "CineArthasArrives", "", false}) == "Cine Arthas Arrives");
    // A row the table does not name reads as its code, untouched.
    CHECK(EventRowTitle({"HBDH", "", "", false}) == "HBDH");
}

TEST_CASE("each category names the table its code is a row of", "[event_objects]") {
    CHECK(EventTableOf(wem::EventCategory::Sound) == io::EventTable::Sound);
    // A footprint is a row of the splat table, as the game reads it.
    CHECK(EventTableOf(wem::EventCategory::Splat) == io::EventTable::Splat);
    CHECK(EventTableOf(wem::EventCategory::Footprint) == io::EventTable::Splat);
    CHECK(EventTableOf(wem::EventCategory::UberSplat) == io::EventTable::UberSplat);
    CHECK(EventTableOf(wem::EventCategory::SpawnModel) == io::EventTable::Spawn);
    CHECK_FALSE(EventTableOf(wem::EventCategory::MorphShow).has_value());
    CHECK_FALSE(EventTableOf(wem::EventCategory::None).has_value());
}

TEST_CASE("an empty search lists every row, the category's own first", "[event_objects]") {
    const std::vector<io::EventRow> rows = Splats();
    CHECK(Codes(rows, SearchEventRows(rows, "", wem::EventCategory::Splat)) ==
          std::vector<std::string>{"DBL0", "HBL0", "HBS0", "FBL0", "FHBL"});
    // The same table for a footprint, with the footprints leading.
    CHECK(Codes(rows, SearchEventRows(rows, "  ", wem::EventCategory::Footprint)) ==
          std::vector<std::string>{"FBL0", "FHBL", "DBL0", "HBL0", "HBS0"});
}

TEST_CASE("a search finds rows by code, by name and by file, the nearest first", "[event_objects]") {
    const std::vector<io::EventRow> rows = Splats();
    const auto find = [&](const char* query) {
        return Codes(rows, SearchEventRows(rows, query, wem::EventCategory::Splat));
    };
    // The row whose code it is, then the codes that begin with it.
    CHECK(find("hbl0") == std::vector<std::string>{"HBL0"});
    CHECK(find("hb") == std::vector<std::string>{"HBL0", "HBS0", "FHBL"});
    // Words in any order and any case, against the name as written or spaced.
    CHECK(find("large blood") == std::vector<std::string>{"DBL0", "HBL0"});
    CHECK(find("Human Blood") == std::vector<std::string>{"HBL0", "HBS0"});
    // A name that begins with the query leads the ones that only hold it.
    CHECK(find("human") == std::vector<std::string>{"HBL0", "HBS0", "FHBL"});
    // By the file a row shows, behind any row found by name.
    CHECK(find("footprints.blp") == std::vector<std::string>{"FBL0", "FHBL"});
    CHECK(find("nothing here").empty());

    REQUIRE(FindEventRow(rows, "fbl0") != nullptr);
    CHECK(FindEventRow(rows, "fbl0")->label == "FootprintBootLeft0");
    CHECK(FindEventRow(rows, "FBL") == nullptr);
}

TEST_CASE("a pick writes the event and leaves the user's name alone", "[event_objects]") {
    const wem::NodeTree tree = EventTree("Left foot", wem::EventCategory::Footprint, "FBL0");
    const NodeProps props = WithEvent(tree, 0, wem::EventCategory::Footprint, "FHBL");
    CHECK(props.name == "Left foot");
    CHECK(EventOf(props).category == wem::EventCategory::Footprint);
    CHECK(EventOf(props).code == "FHBL");
}

TEST_CASE("a name that only spelled the old event follows to the new one", "[event_objects]") {
    // As imported: the file's own name, fourth letter and all.
    const wem::NodeTree tree = EventTree("SPLyHBL0", wem::EventCategory::Splat, "HBL0");
    const NodeProps picked = WithEvent(tree, 0, wem::EventCategory::Splat, "HBS0");
    CHECK(picked.name == "SPLyHBS0");
    const NodeProps moved = WithEvent(tree, 0, wem::EventCategory::SpawnModel, "HBL0");
    CHECK(moved.name == "SPNyHBL0");

    // By name: the name is the event again, so it stays and the code goes.
    const NodeProps named = WithEvent(tree, 0, wem::EventCategory::None, "HBL0");
    CHECK(named.name == "SPLyHBL0");
    CHECK(EventOf(named).category == wem::EventCategory::None);
    CHECK(EventOf(named).code.empty());

    // A name spelling another event than the payload's is the user's.
    const wem::NodeTree other = EventTree("SNDxAHEA", wem::EventCategory::Splat, "HBL0");
    CHECK(WithEvent(other, 0, wem::EventCategory::Splat, "HBS0").name == "SNDxAHEA");
}

TEST_CASE("an event says what it plays in a few words", "[event_objects]") {
    // No game data is mounted here, so there is no table name to add.
    CHECK(EventBrief(EventTree("Left foot", wem::EventCategory::Footprint, "FBL0").nodes[0]) == "FPT FBL0");
    CHECK(EventBrief(EventTree("New", wem::EventCategory::Sound, "").nodes[0]) == "SND");
    CHECK(EventBrief(EventTree("BuildingDeathPoint01", wem::EventCategory::None, "").nodes[0]).empty());
}
