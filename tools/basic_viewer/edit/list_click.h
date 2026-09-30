#pragma once

// ============================================================================
// One click rule for every list of picks (EDIT_MODE_DESIGN.md §11.8,
// EDIT_MODE_PHYSICS_REDESIGN.md §6.5): the Nodes list's and the Physics
// list's are this one template, so the two cannot disagree about a modifier.
// ============================================================================

#include <algorithm>
#include <vector>

namespace whiteout::flakes::edit {

/// One click on @p clicked in a list of them, the way every list takes one:
/// alone it picks it, with Ctrl it toggles it, and with Shift it picks the run
/// of @p rows (the list top to bottom, as shown) from @p anchor to it -- added
/// to the picks with Ctrl held too. The row clicked becomes the primary.
///
/// Returns the anchor the next Shift+click runs from: this row, unless this
/// click was the Shift one. A Shift+click with no anchor in @p rows is a plain
/// click. @p Picks needs `Set`, `Toggle`, `Add`, `AddAll` and `SetAll`.
template <class Picks, class Item>
Item ListClick(Picks& picks, const Item& anchor, const Item& clicked, bool ctrl, bool shift,
               const std::vector<Item>& rows) {
    const auto rowOf = [&](const Item& item) { return std::find(rows.begin(), rows.end(), item); };
    const auto from = rowOf(anchor);
    const auto to = rowOf(clicked);
    if (!shift || from == rows.end() || to == rows.end()) {
        if (ctrl)
            picks.Toggle(clicked);
        else
            picks.Set(clicked);
        return clicked;
    }
    const std::vector<Item> run(std::min(from, to), std::max(from, to) + 1);
    if (ctrl)
        picks.AddAll(run);
    else
        picks.SetAll(run);
    picks.Add(clicked); // the row clicked is the primary, whichever end it is
    return anchor;
}

} // namespace whiteout::flakes::edit
