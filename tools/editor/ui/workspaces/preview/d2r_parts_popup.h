#pragma once

// ============================================================================
// The toolbar's Parts popup for a Diablo II Resurrected unit: a variant per
// part slot, "nothing" where the slot attaches an item, and for a player an
// item per attach location out of `data/hd/items/`; then what it plays: the
// weapon class, the playing state's clip, and whether it travels.
// ============================================================================

#include "features/d2r_parts.h"

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

class D2rPartsPopup {
public:
    /// Inside the popup's Begin/End. @p slots and @p animation are read once
    /// by the toolbar to decide whether the button shows at all.
    void Build(D2rParts& parts, const std::vector<D2rParts::SlotRow>& slots,
               const std::optional<D2rParts::AnimationRow>& animation);

private:
    void BuildItems(D2rParts& parts);
    void BuildAnimation(D2rParts& parts, const D2rParts::AnimationRow& row);

    /// One filter shared by every item combo: one popup is ever open.
    std::string itemFilter_;
    /// Offer every item rather than what the location usually carries.
    bool allItems_ = false;
};

} // namespace whiteout::flakes
