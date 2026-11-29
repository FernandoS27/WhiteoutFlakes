#pragma once

// ============================================================================
// `--settings-round-trip <out.ini>` (MAINTAINABILITY_REDESIGN_PLAN.md §3.3):
// the settings file beside the viewer read as startup reads it, and written
// again into @p out -- the frame's own save (what a change to a setting runs),
// the hotkeys and the mouse from what was loaded, and every other section
// through its own reader and writer. `scripts/settings-round-trip.py` hands
// it a file with every key off its default and compares the two key by key.
// Exit 0.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>

namespace whiteout::flakes {

class ViewerApp;

i32 RunSettingsRoundTrip(ViewerApp& app, const std::filesystem::path& out);

} // namespace whiteout::flakes
