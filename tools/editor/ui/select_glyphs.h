#pragma once

// The selection's commands as every workspace shows them
// (EDIT_MODE_MODELLING_DESIGN.md §4.5). A verb wears one glyph, one name and
// the same keys wherever it is offered — a ribbon's Selection group, a panel,
// a wheel — so All is the same dashed frame in Nodes as in Skin, and a drag's
// Box and Lasso are the same pair everywhere a drag selects.
//
// A Selection group reads the same in every workspace: what a click picks
// first where the workspace keeps it there, then All, None and Invert (with
// Grow and Shrink where a selection has neighbours), the workspace's own
// select-by commands, and last how a drag picks: Box, Lasso, Select Through,
// with the tools that select by clicks of their own (Shortest Path) after them,
// and Mesh's soft selection, which is how far a selection reaches.

#include "imgui_ribbon.h"
#include "ui/hotkeys.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <string>

namespace whiteout::flakes::ui {

enum class SelectVerb : u8 {
    All,
    None,
    Invert,
    Grow,
    Shrink,
    Linked,
    Loop,
    Ring,
    Subtree,
    ByMaterial,
    Box,
    Lasso,
    Through,
    Path,
    PartialLoop,
    Soft,
    Count,
};

struct SelectLook {
    Icon icon;
    const char* wordKey; ///< On a button with words.
    const char* nameKey; ///< The tooltip's first line.
    const char* tipKey;  ///< Its second, or null when the name says it all.
    hotkeys::Hotkey hotkey; ///< `Count` when no key runs it.
};
const SelectLook& LookOf(SelectVerb verb);

/// @p verb's tooltip: its name, @p tipKey (its own tip when null), @p note,
/// and the keys of @p keys (its own when unset; `Count` names none).
std::string SelectTip(SelectVerb verb, const char* tipKey = nullptr, const char* note = nullptr,
                      std::optional<hotkeys::Hotkey> keys = std::nullopt);

/// @p verb as a glyph in a row, beside the one before it unless @p first
/// starts the row, its tooltip `SelectTip(verb)`.
RibbonPress SelectGlyph(bool first, SelectVerb verb, bool enabled = true, bool active = false, bool menu = false);
/// The same with @p tip for its tooltip, or none when it is empty.
RibbonPress SelectGlyphWith(bool first, SelectVerb verb, const std::string& tip, bool enabled = true,
                            bool active = false, bool menu = false);

/// How a drag picks, the last row of a Selection group: Box and Lasso, lit
/// as @p lasso says, then Select Through when @p through is given.
void DragGlyphs(bool first, bool& lasso, bool* through, bool enabled = true);

struct SelectButtonOptions {
    const char* label = nullptr;         ///< The verb's word when null.
    const char* tipKey = nullptr;        ///< As SelectTip's.
    std::optional<hotkeys::Hotkey> keys; ///< As SelectTip's: `Count` where no key runs it.
    ImVec2 size{0.0f, 0.0f};
    bool enabled = true;
    bool active = false; ///< Lit, for a toggle that is on.
    bool compact = false; ///< As ImGui::SmallButton, in a row of them.
};
/// @p verb in a panel: its glyph before its word, or before the tool's own
/// word for it, the tooltip then only its tip.
bool SelectButton(SelectVerb verb, const SelectButtonOptions& options = {});

} // namespace whiteout::flakes::ui
