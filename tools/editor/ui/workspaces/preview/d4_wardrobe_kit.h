#pragma once

// ============================================================================
// What the Diablo IV wardrobe's two panels share: when they are up, how a
// choice looks as a cell and in its tooltip, and the camera's move to what is
// being chosen.
// ============================================================================

#include "features/d4_wardrobe.h"
#include "ui/icon_grid.h"

#include <string>

namespace whiteout::flakes {

struct UiContext;
class ViewerApp;
namespace ui {
class IconCache;
}

/// Whose wardrobe is up: a player's or a mount's while Preview shows one and
/// its tab has the wardrobe open, else None.
D4Wardrobe::Kind D4WardrobeUp(const ViewerApp& app);
/// Its two panels: a mount has no body to choose.
bool D4BodyPanelUp(const ViewerApp& app);
bool D4InventoryPanelUp(const ViewerApp& app);

/// Whether the install's looks are there to list. Until they are, says so in
/// their place.
bool D4LooksRead(D4Wardrobe& wardrobe);

/// @p glyph, an icon's handle, stands in for a picture that is not there.
ui::GridCell D4GridCell(ui::IconCache& icons, const D4Wardrobe::Cell& cell, u32 glyph = 0);
ui::GridCell D4NoneCell(ui::IconCache& icons);
/// The game's name for it, else its file's.
const std::string& D4CellName(const D4Wardrobe::Cell& cell);
/// A tooltip of @p title, then what else is known of @p cell.
void D4CellTip(const D4Wardrobe::Cell& cell, const char* title);
/// The catalog key of where a look comes from.
const char* D4OriginKey(D4Wardrobe::Origin origin);

/// A look's cell in a grid @p width wide: the game's own, two by three, five to
/// a row at least.
ImVec2 D4LookCell(f32 width);

/// Move the camera to @p slot, -1 for the head, if the user has it follow what
/// is chosen; to all of the character for a slot that is not on the body.
void D4FollowChoice(UiContext& ctx, const D4Wardrobe& wardrobe, i32 slot);
/// The button that turns that on and off; @p slot is what is being chosen.
void D4FollowButton(UiContext& ctx, const D4Wardrobe& wardrobe, i32 slot);

} // namespace whiteout::flakes
