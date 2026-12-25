#pragma once

// ============================================================================
// What the wardrobe's left panels share, whichever game's body they show
// (d4_body_panel.h, wow_body_panel.h): whether one is up, and a row of it: a
// choice's name with what is chosen, and under it, folding, its grid.
// ============================================================================

#include "ui/icon_grid.h"
#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes {

class ViewerApp;

/// Whether one is: the wardrobe is up for a player whose game has a body to
/// choose, and a panel for it.
bool BodyPanelUp(const ViewerApp& app);

struct BodyRow {
    const char* key;     ///< Its name's catalog key, or what its fold is kept under
    std::string heading; ///< Its words
    bool open = true;    ///< Until the user folds it
    f32 side = 2.4f;     ///< A cell's, in font sizes
    /// Names in place of pictures: this many side by side, so many lines high
    /// each; 0 for square cells.
    i32 columns = 0;
    i32 lines = 1;
    /// Say how many there are at the header's end.
    bool counted = false;
};
/// @p grid without its cells' size under @p row's header. The cell picked, or
/// -1; never the one that is chosen.
i32 BuildBodyRow(const BodyRow& row, ui::IconGridSpec grid);

} // namespace whiteout::flakes
