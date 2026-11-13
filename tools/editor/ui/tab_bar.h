#pragma once

// ============================================================================
// The strip of document tabs under the ribbon: one per open model or effect,
// each with a close button and a menu on a right click. Nothing when no
// document is open.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes {

class ViewerApp;

/// What the strip asks for this frame: the tabs to close, by index, in the
/// order to ask about them -- a close button, a middle click or the tab menu.
/// The caller closes them, asking first about any with unsaved edits.
struct TabBarRequest {
    std::vector<i32> close;
};

/// @p holdMenu: the `--ui-shot` harness's, the active tab's menu held open.
TabBarRequest BuildTabBar(ViewerApp& app, bool holdMenu = false);

} // namespace whiteout::flakes
