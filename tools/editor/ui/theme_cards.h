#pragma once

// ============================================================================
// The cards Preferences ▸ Themes is made of, apart from the window, so the
// welcome wizard's Look page shows the same ones (WELCOME_WIZARD_DESIGN.md
// §4.2): an interface card with a window in its colours, a colour theme's card
// with pictures of what it colours, and the plate every card stands on. A card
// says whether it was clicked; what a click does is the caller's
// (`ThemesWindow::Pick`).
// ============================================================================

#include "ui/color_theme.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes {

enum class InterfaceTheme : unsigned char; // imgui_theme.h

namespace ui {

/// @p theme's card, @p width wide, with its words beside its pictures: true
/// when it was clicked while another theme was worn.
bool ColorThemeCard(ColorTheme theme, f32 width);
/// The same for two to a row: the pictures under the name, and the words in a
/// tooltip.
bool ColorThemeTile(ColorTheme theme, f32 width);
/// @p theme's card, @p width wide, its words in a tooltip: true when it was
/// clicked while another interface was worn.
bool InterfaceThemeCard(InterfaceTheme theme, f32 width);

/// A card's plate and the mark that says whether it is the one chosen: a ring,
/// filled for the one that is. @p mark is the ring's box, @p pad the plate's
/// margin; both in pixels. A @p mark of 0 draws the plate alone.
void DrawCardPlate(ImDrawList* dl, ImVec2 lo, ImVec2 hi, bool active, bool hovered, f32 pad, f32 mark);

} // namespace ui

} // namespace whiteout::flakes
