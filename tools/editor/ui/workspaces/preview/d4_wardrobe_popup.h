#pragma once

// ============================================================================
// The toolbar's Equip popup for a Diablo IV player or mount: a druid's form,
// the class's outfits and saved presets, an item and a dye per slot, the
// weapons and their sheathe, the face, hair, beard and jewellery, and what the
// game's data lacks for what is worn.
// ============================================================================

#include "features/d4_wardrobe.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

class D4WardrobePopup {
public:
    /// Inside the popup's Begin/End. @p slots is read once by the toolbar to
    /// decide whether the button shows at all.
    void Build(D4Wardrobe& wardrobe, const std::vector<D4Wardrobe::SlotRow>& slots);

private:
    void BuildNpcLooks(D4Wardrobe& wardrobe);
    void BuildForm(D4Wardrobe& wardrobe);
    void BuildOutfits(D4Wardrobe& wardrobe);
    void BuildSlot(D4Wardrobe& wardrobe, const D4Wardrobe::SlotRow& row);
    void BuildLooks(D4Wardrobe& wardrobe);

    /// One filter shared by every item combo: one popup is ever open.
    std::string itemFilter_;
    std::string presetName_;
};

} // namespace whiteout::flakes
