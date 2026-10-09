// The Storage Picker's selection of several files (EDIT_MODE_MATERIALS_DESIGN.md
// §5.5): what a plain, a Ctrl and a Shift click make of it, apart from the panel.

#include "explorer_selection.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout::flakes::tools;

namespace {

using Keys = std::vector<std::string>;

struct List {
    Keys listed{"a", "b", "c", "d", "e", "f"};
    Keys selection;
    std::string anchor;

    void Click(const char* key, ClickModifiers mods = {}) {
        ClickSelect(selection, anchor, key, listed, mods);
    }
};

constexpr ClickModifiers kCtrl{true, false};
constexpr ClickModifiers kShift{false, true};
constexpr ClickModifiers kBoth{true, true};

} // namespace

TEST_CASE("a plain click selects the one file", "[explorer]") {
    List list;
    list.Click("c");
    CHECK(list.selection == Keys{"c"});
    list.Click("e");
    CHECK(list.selection == Keys{"e"});
    CHECK(list.anchor == "e");
}

TEST_CASE("Ctrl adds a file, and removes one that was selected", "[explorer]") {
    List list;
    list.Click("b");
    list.Click("e", kCtrl);
    list.Click("c", kCtrl);
    CHECK(list.selection == Keys{"b", "e", "c"}); // in the order selected
    list.Click("e", kCtrl);
    CHECK(list.selection == Keys{"b", "c"});
    list.Click("b", kCtrl);
    list.Click("c", kCtrl);
    CHECK(list.selection.empty());
}

TEST_CASE("Shift takes the run from the last file clicked, either way", "[explorer]") {
    List list;
    list.Click("b");
    list.Click("e", kShift);
    CHECK(list.selection == Keys{"b", "c", "d", "e"});
    // The anchor stays: a second Shift+click re-takes the run from the same end.
    list.Click("c", kShift);
    CHECK(list.selection == Keys{"b", "c"});
    list.Click("a", kShift);
    CHECK(list.selection == Keys{"a", "b"});
    CHECK(list.anchor == "b");

    // Up the list, the run is still in listing order: a numbered sequence
    // comes out first frame first whichever end was clicked first.
    list.Click("f");
    list.Click("d", kShift);
    CHECK(list.selection == Keys{"d", "e", "f"});
}

TEST_CASE("Ctrl+Shift adds the run to what was selected", "[explorer]") {
    List list;
    list.Click("a");
    list.Click("d", kCtrl);
    list.Click("f", kBoth);
    CHECK(list.selection == Keys{"a", "d", "e", "f"});
}

TEST_CASE("a Shift+click with nowhere to run from is a plain click", "[explorer]") {
    List list;
    list.Click("c", kShift);
    CHECK(list.selection == Keys{"c"});
    // The anchor left the list (another folder, a narrower filter).
    list.anchor = "gone";
    list.Click("e", kShift);
    CHECK(list.selection == Keys{"e"});
    CHECK(list.anchor == "e");
}
