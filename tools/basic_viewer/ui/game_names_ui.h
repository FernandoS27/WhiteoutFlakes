#pragma once

// ============================================================================
// The game's own names offered beside a name field (EDIT_MODE_SC2_PROFILE_PLAN.md
// S6.0): an arrow on the same line opens them, filtered as typed. A pick fills
// the field; a name typed is kept as typed. When the installed game's
// `gamedata/hashes` files differ from the ones the lists were read with, the
// list says it comes from an older build.
// ============================================================================

#include "edit/game_names.h"

#include <string>

namespace whiteout::flakes {

class ViewerApp;

namespace ui {

/// The arrow and its list, for @p profile's @p list, after the field drawn
/// last. True when @p value took a name: it became the name, or with @p word
/// gained it as a word of its own.
bool GameNamePicker(ViewerApp& app, const char* id, std::string& value, edit::wem::ProfileId profile,
                    edit::GameNameList list, bool word = false);

} // namespace ui

} // namespace whiteout::flakes
