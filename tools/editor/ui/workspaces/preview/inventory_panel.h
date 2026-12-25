#pragma once

// ============================================================================
// The wardrobe's right panel, for any game's player and Diablo IV's mounts: who
// they are where no other panel says so, the saved outfits, the slots, the
// looks the install has for the one picked, and what goes with the look worn:
// its set, its versions, its colour, how the character stands. A game with
// whole sets to list has them behind a tab of their own (sets_panel.h).
// ============================================================================

#include "features/wardrobe.h"
#include "ui/workspaces/preview/sets_panel.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
struct WardrobeView;
namespace ui {
class IconCache;
}

class InventoryPanel {
public:
    explicit InventoryPanel(UiContext& ctx) : ctx_(ctx), sets_(ctx) {}
    /// @p icons are the pictures of @p wardrobe's game.
    void Build(Wardrobe& wardrobe, ui::IconCache& icons);

private:
    void BuildTools(Wardrobe& wardrobe, const WardrobeView& view);
    void BuildGameText(Wardrobe& wardrobe);
    void BuildOutfits(Wardrobe& wardrobe);
    void BuildOutfitMenus(Wardrobe& wardrobe);
    void BuildTabs(const Wardrobe& wardrobe, WardrobeView& view, const std::vector<Wardrobe::Slot>& slots);
    void BuildSlots(Wardrobe& wardrobe, WardrobeView& view, const std::vector<Wardrobe::Slot>& slots);
    void BuildLooks(Wardrobe& wardrobe, WardrobeView& view, const Wardrobe::Slot& slot);
    void BuildKinds(const Wardrobe& wardrobe, WardrobeView& view);
    void BuildWorn(Wardrobe& wardrobe, const Wardrobe::Slot& slot);
    void BuildSet(Wardrobe& wardrobe, const Wardrobe::Slot& slot);
    /// What is known of the look worn, and its versions (@ref Wardrobe::Traits::told).
    void BuildTold(Wardrobe& wardrobe, const Wardrobe::Slot& slot);
    void BuildColours(Wardrobe& wardrobe, const Wardrobe::Slot& slot);
    /// The game's own choices for @p slot, or with @p more those of the folded
    /// section; @p beside the item before them where they fit.
    void BuildOptions(Wardrobe& wardrobe, const Wardrobe::Slot& slot, bool more, bool beside);

    UiContext& ctx_;
    SetsPanel sets_;
    ui::IconCache* icons_ = nullptr; ///< While it is built
    /// Why the last text pasted was no outfit; a catalog key, or null.
    const char* refused_ = nullptr;
    /// The outfit its menu is of, and what its name is being changed to.
    std::string outfit_;
    std::string name_;
    /// The list last shown: another one starts at the look worn.
    std::string shown_;
    /// What stands under the list, as tall as it last was.
    f32 worn_ = 0.0f;
};

} // namespace whiteout::flakes
