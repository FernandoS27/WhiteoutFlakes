// The Normals wheel's rings (EDIT_MODE_NORMALS_DESIGN.md §12): one first ring
// whatever is selected, a refused entry dim with its sentence, and the three
// second rings. That the dimming matches what the commands really refuse is
// `normal_edits_test`'s, which has the commands.

#include "edit/normals_wheel_commands.h"
#include "edit/viewport_profile.h"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

using C = edit::NormalsWheelCommand;
using L = edit::MeshLevel;
using S = edit::NormalsSubmenu;
using tools::WheelCheck;

constexpr L kLevels[] = {L::Vertex, L::Edge, L::Polygon, L::Mesh};

edit::NormalsWheelState StateOf(L level, bool selection, bool autoLevel = false) {
    edit::NormalsWheelState state;
    state.level = level;
    state.selection = selection;
    state.autoLevel = autoLevel;
    return state;
}

const edit::NormalsWheelItem* Find(const edit::NormalsWheelRing& ring, C command, u32 arg = 0) {
    for (const edit::NormalsWheelItem& item : ring.items)
        if (item.id == edit::PackNormalsWheel(command, arg) && item.opens == S::None)
            return &item;
    return nullptr;
}

C CommandAt(const edit::NormalsWheelRing& ring, usize index) {
    return edit::NormalsWheelCommandOf(ring.items[index].id);
}

} // namespace

TEST_CASE("normals wheel: one ring, whatever is selected", "[edit][normals][wheel]") {
    for (const L level : kLevels)
        for (const bool selection : {false, true})
            for (const bool autoLevel : {false, true}) {
                INFO("level " << static_cast<int>(level) << " selection " << selection << " auto " << autoLevel);
                const edit::NormalsWheelRing ring = edit::BuildNormalsRing(StateOf(level, selection, autoLevel));
                REQUIRE(ring.sectors == 8);
                REQUIRE(ring.items.size() == 11);
                CHECK(CommandAt(ring, 0) == C::AutoSmooth);  // N
                CHECK(CommandAt(ring, 1) == C::Hard);        // NE
                CHECK(CommandAt(ring, 2) == C::Soft);        // E
                CHECK(CommandAt(ring, 3) == C::Group);       // SE
                CHECK(ring.items[4].opens == S::Level);      // S
                CHECK(CommandAt(ring, 5) == C::Reset);       // SW
                CHECK(ring.items[6].opens == S::Select);     // W
                CHECK(ring.items[7].opens == S::View);       // NW
                // The list, in the ribbon's order.
                CHECK(CommandAt(ring, 8) == C::Favor);
                CHECK(CommandAt(ring, 9) == C::Keep);
                CHECK(CommandAt(ring, 10) == C::Flip);
                // Nothing in the first ring stays up, and a ring opener is never dim.
                for (const edit::NormalsWheelItem& item : ring.items) {
                    CHECK_FALSE(item.sticky);
                    if (item.opens != S::None)
                        CHECK(item.enabled);
                }
            }
}

TEST_CASE("normals wheel: a refused entry is dim with its sentence", "[edit][normals][wheel]") {
    const std::string empty = "edit.normals.refused.empty";
    const std::string polygons = "edit.normals.refused.polygons";
    const auto note = [](const edit::NormalsWheelRing& ring, C command) {
        const edit::NormalsWheelItem* item = Find(ring, command);
        REQUIRE(item != nullptr);
        // Dim and a sentence go together: never one without the other.
        CHECK(item->enabled == item->note.empty());
        return item->note;
    };

    // Polygons, nothing selected: everything that needs a selection says so.
    {
        const edit::NormalsWheelRing ring = edit::BuildNormalsRing(StateOf(L::Polygon, false));
        CHECK(note(ring, C::AutoSmooth).empty()); // with nothing selected, every mesh
        for (const C command : {C::Hard, C::Soft, C::Reset, C::Keep})
            CHECK(note(ring, command) == empty);
        for (const C command : {C::Group, C::Favor, C::Flip})
            CHECK(note(ring, command) == polygons);
    }
    // Polygons selected: everything runs.
    {
        const edit::NormalsWheelRing ring = edit::BuildNormalsRing(StateOf(L::Polygon, true));
        for (const C command : {C::AutoSmooth, C::Hard, C::Soft, C::Group, C::Reset, C::Favor, C::Keep, C::Flip})
            CHECK(note(ring, command).empty());
    }
    // Edges or vertices selected: the three that are a polygon's ask for polygons.
    for (const L level : {L::Edge, L::Vertex}) {
        const edit::NormalsWheelRing ring = edit::BuildNormalsRing(StateOf(level, true));
        for (const C command : {C::AutoSmooth, C::Hard, C::Soft, C::Reset, C::Keep})
            CHECK(note(ring, command).empty());
        for (const C command : {C::Group, C::Favor, C::Flip})
            CHECK(note(ring, command) == polygons);
    }
    // The Mesh level: nothing picked is every mesh, so only a polygon's verbs are dim.
    for (const bool selection : {false, true}) {
        const edit::NormalsWheelRing ring = edit::BuildNormalsRing(StateOf(L::Mesh, selection));
        for (const C command : {C::AutoSmooth, C::Hard, C::Soft, C::Group, C::Reset, C::Keep})
            CHECK(note(ring, command).empty());
        for (const C command : {C::Favor, C::Flip})
            CHECK(note(ring, command) == polygons);
    }
}

TEST_CASE("normals wheel: Level has Auto and the four levels, one of them checked", "[edit][normals][wheel]") {
    const auto checked = [](const edit::NormalsWheelState& state) {
        const edit::NormalsWheelRing ring = edit::BuildNormalsSubmenu(S::Level, state);
        REQUIRE(ring.sectors == 5);
        REQUIRE(ring.items.size() == 5);
        CHECK(CommandAt(ring, 0) == C::SetAuto);
        const L order[] = {L::Vertex, L::Edge, L::Polygon, L::Mesh};
        std::vector<usize> on;
        for (usize i = 0; i < ring.items.size(); ++i) {
            if (i > 0) {
                CHECK(CommandAt(ring, i) == C::SetLevel);
                CHECK(edit::NormalsWheelArgOf(ring.items[i].id) == static_cast<u32>(order[i - 1]));
            }
            CHECK(ring.items[i].check != WheelCheck::None);
            if (ring.items[i].check == WheelCheck::On)
                on.push_back(i);
        }
        REQUIRE(on.size() == 1);
        return on.front();
    };
    // Under Auto the level is whatever the last click took: only Auto is checked.
    CHECK(checked(StateOf(L::Edge, false, true)) == 0);
    CHECK(checked(StateOf(L::Polygon, true, true)) == 0);
    // A level picked by hand.
    CHECK(checked(StateOf(L::Vertex, false)) == 1);
    CHECK(checked(StateOf(L::Edge, false)) == 2);
    CHECK(checked(StateOf(L::Polygon, false)) == 3);
    CHECK(checked(StateOf(L::Mesh, false)) == 4);
    // Auto works over edges and polygons: at the Mesh level it is not what is on.
    CHECK(checked(StateOf(L::Mesh, false, true)) == 4);
}

TEST_CASE("normals wheel: Select keeps four directions and lists what the level has", "[edit][normals][wheel]") {
    for (const L level : kLevels) {
        INFO("level " << static_cast<int>(level));
        const edit::NormalsWheelRing ring = edit::BuildNormalsSubmenu(S::Select, StateOf(level, true));
        REQUIRE(ring.sectors == 4);
        CHECK(CommandAt(ring, 0) == C::SelectAll);
        CHECK(CommandAt(ring, 1) == C::SelectInvert);
        CHECK(CommandAt(ring, 2) == C::SelectNone);
        CHECK(CommandAt(ring, 3) == C::SelectHard);
        for (i32 d = 0; d < ring.sectors; ++d)
            CHECK(ring.items[static_cast<usize>(d)].enabled);
        const bool elements = level != L::Mesh;
        CHECK((Find(ring, C::Grow) != nullptr) == elements);
        CHECK((Find(ring, C::Shrink) != nullptr) == elements);
        CHECK((Find(ring, C::Linked) != nullptr) == elements);
        CHECK((Find(ring, C::Loop) != nullptr) == (level == L::Edge || level == L::Polygon));
        CHECK((Find(ring, C::SelectGroup) != nullptr) == (level == L::Polygon));
    }
    // What grows from a selection is dim without one; All and Hard edges are not.
    const edit::NormalsWheelRing none = edit::BuildNormalsSubmenu(S::Select, StateOf(L::Polygon, false));
    for (const C command : {C::Grow, C::Shrink, C::Linked, C::Loop}) {
        REQUIRE(Find(none, command) != nullptr);
        CHECK_FALSE(Find(none, command)->enabled);
        CHECK(Find(none, command)->note == "edit.normals.refused.empty");
    }
    CHECK(Find(none, C::SelectGroup)->note == "edit.normals.refused.polygons");
    CHECK(Find(none, C::SelectAll)->enabled);
    CHECK(Find(none, C::SelectHard)->enabled);
}

TEST_CASE("normals wheel: View is four toggles that stay up", "[edit][normals][wheel]") {
    edit::NormalsWheelState state;
    state.clay = true;
    state.hardEdges = false;
    state.groups = true;
    state.lines = false;
    const edit::NormalsWheelRing ring = edit::BuildNormalsSubmenu(S::View, state);
    REQUIRE(ring.sectors == 4);
    const std::pair<C, bool> toggles[] = {{C::Clay, true}, {C::HardEdges, false}, {C::Groups, true}, {C::Lines, false}};
    for (usize i = 0; i < 4; ++i) {
        CHECK(CommandAt(ring, i) == toggles[i].first);
        CHECK(ring.items[i].sticky);
        CHECK(ring.items[i].check == (toggles[i].second ? WheelCheck::On : WheelCheck::Off));
    }
    // Frame moves the camera: one press, and the ring goes.
    const edit::NormalsWheelItem* frame = Find(ring, C::Frame);
    REQUIRE(frame != nullptr);
    CHECK_FALSE(frame->sticky);
    CHECK(frame->check == WheelCheck::None);
}

TEST_CASE("normals wheel: every command is in a ring, once", "[edit][normals][wheel]") {
    // At the Polygon level, which lists everything an element level has.
    const edit::NormalsWheelState state = StateOf(L::Polygon, true);
    std::multiset<u32> seen;
    for (const edit::NormalsWheelRing& ring :
         {edit::BuildNormalsRing(state), edit::BuildNormalsSubmenu(S::Level, state),
          edit::BuildNormalsSubmenu(S::Select, state), edit::BuildNormalsSubmenu(S::View, state)})
        for (const edit::NormalsWheelItem& item : ring.items) {
            // A label and a picture each; an opener has no command and a command opens nothing.
            CHECK_FALSE(item.label.empty());
            CHECK(item.icon != ui::Icon::None);
            CHECK((item.opens == S::None) == (item.id != 0));
            if (item.id != 0)
                seen.insert(static_cast<u32>(edit::NormalsWheelCommandOf(item.id)));
        }
    for (u32 c = 1; c < static_cast<u32>(C::Count); ++c) {
        INFO("command " << c);
        // SetLevel is four entries, one a level; the tangent display three.
        const u32 entries = c == static_cast<u32>(C::SetLevel) ? 4u : c == static_cast<u32>(C::Tangents) ? 3u : 1u;
        CHECK(seen.count(c) == entries);
    }
    CHECK(edit::BuildNormalsSubmenu(S::None, state).items.empty());
}

TEST_CASE("normals wheel: it holds every row the viewport bar lists for it", "[edit][normals][wheel][viewport]") {
    edit::NormalsWheelState state;
    state.tangents = 2; // Mirrored halves
    const edit::NormalsWheelRing view = edit::BuildNormalsSubmenu(S::View, state);
    for (const edit::ViewRow row : edit::RowsOf(Workspace::Normals)) {
        if (!edit::InfoOf(row).wheel)
            continue;
        INFO(edit::InfoOf(row).key);
        switch (row) {
        case edit::ViewRow::HardEdges:
            CHECK(Find(view, C::HardEdges) != nullptr);
            break;
        case edit::ViewRow::Groups:
            CHECK(Find(view, C::Groups) != nullptr);
            break;
        case edit::ViewRow::Lines:
            CHECK(Find(view, C::Lines) != nullptr);
            break;
        case edit::ViewRow::Tangents:
            // One of three, the current one pipped, and they stay up.
            for (u32 show = 0; show < 3; ++show) {
                const edit::NormalsWheelItem* item = Find(view, C::Tangents, show);
                REQUIRE(item != nullptr);
                CHECK(item->sticky);
                CHECK(item->check == (show == 2 ? WheelCheck::On : WheelCheck::Off));
            }
            break;
        default:
            FAIL("no command on the Normals wheel for this row");
        }
    }
}
