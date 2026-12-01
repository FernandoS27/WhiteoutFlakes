#pragma once

// What the ribbon's groups are drawn with beside tools/common/imgui_ribbon.h: a
// tooltip with the keys that run its command, a command's glyph in a row of
// them, and the widths of a column of row labels and of small buttons. The
// shell's groups (ui/ribbon.cpp), a service's and a workspace's take the ones
// they use by name (`using ribbon_kit::Live;`), as a panel takes form_kit's.

#include "edit/hotkey.h"
#include "imgui_ribbon.h"
#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes::ribbon_kit {

/// @p text with its `{command}` tokens spelled out, and the keys that run
/// @p hotkey on a line under it.
std::string TipText(const char* text, hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count);

/// A ribbon button says what it does in two words; the tooltip is where the
/// sentence goes, and the keys that run it.
void Tip(const char* key, hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count);

/// The widest caption of the rows in one group, so its controls line up.
f32 RowLabelWidth(const char* const* keys, i32 count);

/// The width a column of small buttons needs for @p keys, so a stack of them
/// is one block rather than a ragged edge.
f32 ColumnWidth(const char* const* keys, i32 count);

/// One command of a level, as its row lists it.
struct LevelCommand {
    const char* id;
    ui::Icon icon;
    const char* nameKey;
    const char* tipKey; ///< Null for a command whose name says it all.
    bool menu = false;  ///< It opens its variants (a ▾).
    hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count; ///< The command whose keys the tooltip names.
};

/// One glyph of a level's row, beside the one before it unless it starts it.
ui::RibbonPress Pressed(bool first, const char* id, ui::Icon icon, bool enabled, bool active = false,
                        bool menu = false);

/// A built command of a level's row: live, lit while @p active, its tooltip
/// its name and tip (EDIT_MODE_MODELLING_DESIGN.md §5.6: a refusal's sentence
/// is the panel's).
ui::RibbonPress Live(bool first, const LevelCommand& c, bool enabled, bool active = false);

} // namespace whiteout::flakes::ribbon_kit
