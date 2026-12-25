#pragma once

// ============================================================================
// What the wardrobe's panels share, whichever game's they show: whether they
// are up, how a choice looks as a cell and in its tooltip, who the character
// is, and the camera's move to what is being chosen.
// ============================================================================

#include "features/wardrobe.h"
#include "ui/icon_grid.h"

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
struct WardrobeView;
class ViewerApp;
namespace ui {
class IconCache;
}

/// The active tab's own view of the mode.
WardrobeView& WardrobeViewOf(const ViewerApp& app);
/// The wardrobe that is up: Preview shows a player or a mount and its tab has
/// the mode open; else null.
Wardrobe* WardrobeUp(const ViewerApp& app);

/// Whether the install's looks are there to list. Until they are, says so in
/// their place.
bool WardrobeRead(Wardrobe& wardrobe);

/// @p glyph, an icon's handle, stands in for a picture that is not there.
ui::GridCell WardrobeCell(ui::IconCache& icons, const Wardrobe::Cell& cell, u32 glyph = 0);
ui::GridCell WardrobeNone(ui::IconCache& icons, const Wardrobe& wardrobe);
/// The frame of a look of quality @p quality, after the games' colours; 0 for
/// the style's.
ImU32 WardrobeInk(i32 quality);
/// The game's name for it, else its file's.
const std::string& WardrobeName(const Wardrobe::Cell& cell);
/// A tooltip of @p title, then what else is known of @p cell.
void WardrobeTip(const Wardrobe& wardrobe, const Wardrobe::Cell& cell, const char* title);

/// A look's cell in a grid @p width wide: the games' own, two by three, five to
/// a row at least, or square and more of them (@ref Wardrobe::Traits).
ImVec2 WardrobeLookSize(const Wardrobe& wardrobe, f32 width);

/// A menu of names, each beside its picture, @p width wide. Returns the one
/// picked that is not @p now, or -1.
struct WardrobeMenuRow {
    i32 id = -1;
    const char* name = "";
    u32 picture = 0;
};
i32 WardrobeMenu(const char* id, ui::IconCache& icons, std::span<const WardrobeMenuRow> rows, i32 now, f32 width);

/// The buttons of one choice side by side, each its share of the width.
/// Returns the one pressed that is not @p on, or -1. @p keys are the catalog's,
/// or with @p translated the words themselves; one without its bit in
/// @p offered is greyed.
i32 WardrobeSegments(const char* id, const char* const* keys, i32 count, i32 on, f32 width, bool translated = false,
                     u32 offered = ~0u);

/// The menus that narrow what @p slot lists, side by side. Returns what they
/// stand at, to tell one list from another by.
std::string WardrobeFilters(Wardrobe& wardrobe, i32 slot);

/// The versions of a look or a set, a button each: its colours and its name.
/// Returns the id of the one pressed that is not @p now, or -1; nothing is
/// drawn where there is but one.
i32 WardrobeVersions(const Wardrobe& wardrobe, ui::IconCache& icons, const std::vector<Wardrobe::Cell>& versions, i32 now);

/// The class menu beside its crest, and the gender under it where there is one.
/// @p follow puts the camera's button beside the menu.
void WardrobeWho(UiContext& ctx, ui::IconCache& icons, Wardrobe& wardrobe, bool follow);

/// Move the camera to @p slot, -1 for the head, if the user has it follow what
/// is chosen; to all of the character for a slot that is not on the body.
void WardrobeFollow(UiContext& ctx, const Wardrobe& wardrobe, i32 slot);
/// The button that turns that on and off; @p slot is what is being chosen.
void WardrobeFollowButton(UiContext& ctx, const Wardrobe& wardrobe, i32 slot);

} // namespace whiteout::flakes
