// The one click rule every list picks by, and the one every list of boxes ticks
// by (edit/list_click.h).

#include "edit/index_selection.h"
#include "edit/list_click.h"
#include "edit/list_picks.h"

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <vector>

using namespace whiteout::flakes;

namespace {
/// As a sorted and filtered list shows them.
const std::vector<u32> kRows{4, 2, 9, 7, 1};
using Items = std::vector<u32>;
} // namespace

TEST_CASE("a click picks one, Ctrl toggles, Shift takes the run between", "[list]") {
    edit::IndexSelection picks;
    u32 anchor = edit::ListClick(picks, 0u, 2u, false, false, kRows);
    CHECK(picks.Items() == Items{2});
    CHECK(anchor == 2);
    anchor = edit::ListClick(picks, anchor, 7u, false, true, kRows);
    CHECK(picks.Items() == Items{2, 7, 9});
    CHECK(picks.Primary() == 7);
    CHECK(anchor == 2);
    // The next run is from the same row, upward now.
    anchor = edit::ListClick(picks, anchor, 4u, false, true, kRows);
    CHECK(picks.Items() == Items{2, 4});
    anchor = edit::ListClick(picks, anchor, 1u, true, false, kRows);
    CHECK(picks.Items() == Items{1, 2, 4});
    CHECK(anchor == 1);
    anchor = edit::ListClick(picks, anchor, 1u, true, false, kRows);
    CHECK(picks.Items() == Items{2, 4});
    // With both, the run joins what is picked.
    anchor = edit::ListClick(picks, anchor, 7u, true, true, kRows);
    CHECK(picks.Items() == Items{1, 2, 4, 7});
}

TEST_CASE("Shift from a row the filter hides is a plain click", "[list]") {
    edit::IndexSelection picks;
    picks.Set(5);
    CHECK(edit::ListClick(picks, 5u, 9u, false, true, kRows) == 9);
    CHECK(picks.Items() == Items{9});
}

TEST_CASE("a tick sets its row, and with Shift the run from the last one", "[list]") {
    std::optional<u32> last;
    CHECK(edit::ListTick(last, 2u, true, kRows) == Items{2});
    CHECK(last == 2u);
    CHECK(edit::ListTick(last, 7u, true, kRows) == Items{2, 9, 7});
    CHECK(last == 7u);
    CHECK(edit::ListTick(last, 4u, false, kRows) == Items{4});
    // The last one ticked is out of the list as it is filtered now.
    last = 5u;
    CHECK(edit::ListTick(last, 1u, true, kRows) == Items{1});
}

TEST_CASE("the rows picked beside the one a form is on", "[list]") {
    edit::ListPicks picks;
    picks.Follow(1, 6);
    CHECK(picks.Rows() == Items{1});
    picks.Click(4, false, true);
    CHECK(picks.Rows() == Items{1, 2, 3, 4});
    CHECK(picks.Primary() == 4);
    // The form follows the primary, and the picks stay as they are.
    picks.Follow(4, 6);
    CHECK(picks.Count() == 4);
    picks.Click(2, true, false);
    CHECK(picks.Rows() == Items{1, 3, 4});
    // The last one picked is not let go: the form is always on one of them.
    picks.Click(3, false, false);
    picks.Click(3, true, false);
    CHECK(picks.Rows() == Items{3});

    // A right click keeps the picks it is on, and takes the row it is not.
    picks.Click(5, true, false);
    picks.Menu(3);
    CHECK(picks.Rows() == Items{3, 5});
    CHECK(picks.Primary() == 3);
    picks.Menu(0);
    CHECK(picks.Rows() == Items{0});
}

TEST_CASE("the picks go to the row a form was moved to elsewhere", "[list]") {
    edit::ListPicks picks;
    picks.Follow(0, 4, 7);
    picks.Click(2, false, true);
    picks.Follow(2, 4, 7);
    CHECK(picks.Count() == 3);
    // Picked in the view.
    picks.Follow(3, 4, 7);
    CHECK(picks.Rows() == Items{3});
    picks.Click(2, false, true);
    // A row more, or another model's list: the numbers name other things.
    picks.Follow(2, 5, 7);
    CHECK(picks.Rows() == Items{2});
    picks.Click(3, true, false);
    picks.Follow(3, 5, 8);
    CHECK(picks.Rows() == Items{3});
    // Nothing is the form's.
    picks.Follow(~0u, 5, 8);
    CHECK(picks.Count() == 0);
    // Copies made of several stay picked.
    picks.Made({5, 6}, 7);
    picks.Follow(picks.Primary(), 7, 8);
    CHECK(picks.Rows() == Items{5, 6});
}
