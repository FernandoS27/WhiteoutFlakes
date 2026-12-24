#pragma once

// ============================================================================
// The wardrobe's right panel, for a Diablo IV player or mount: the saved
// outfits, the slots, the looks the install has for the one picked, and what
// goes with the look worn: its set, its pigment, how the weapons are carried.
// ============================================================================

#include "features/d4_wardrobe.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

struct D4WardrobeState;
struct UiContext;
namespace ui {
class IconCache;
}

class D4InventoryPanel {
public:
    D4InventoryPanel(UiContext& ctx, ui::IconCache& icons) : ctx_(ctx), icons_(icons) {}
    void Build(D4Wardrobe& wardrobe);

private:
    void BuildTools(D4Wardrobe& wardrobe, const D4WardrobeState& state);
    void BuildOutfits(D4Wardrobe& wardrobe);
    void BuildOutfitMenus(D4Wardrobe& wardrobe);
    void BuildSlots(D4Wardrobe& wardrobe, D4WardrobeState& state, const std::vector<D4Wardrobe::Slot>& slots);
    void BuildLooks(D4Wardrobe& wardrobe, D4WardrobeState& state, const D4Wardrobe::Slot& slot);
    void BuildSources(D4WardrobeState& state);
    void BuildWorn(D4Wardrobe& wardrobe, const D4Wardrobe::Slot& slot);
    void BuildPigments(D4Wardrobe& wardrobe, const D4Wardrobe::Slot& slot);

    UiContext& ctx_;
    ui::IconCache& icons_;
    /// The outfit its menu is of, and what its name is being changed to.
    std::string outfit_;
    std::string name_;
    /// The list last shown: another one starts at the look worn.
    std::string shown_;
    /// What stands under the list, as tall as it last was.
    f32 worn_ = 0.0f;
};

} // namespace whiteout::flakes
