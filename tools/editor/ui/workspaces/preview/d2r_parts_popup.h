#pragma once

// ============================================================================
// The toolbar's Parts popup for a Diablo II Resurrected unit: a variant per
// part slot, "nothing" where the slot attaches an item; then what it plays: the
// weapon class, the playing state's clip, and whether it travels. A player has
// its wardrobe instead (features/d2r_wardrobe.h).
// ============================================================================

#include "features/d2r_parts.h"

#include <optional>
#include <vector>

namespace whiteout::flakes {

class D2rPartsPopup {
public:
    /// Inside the popup's Begin/End. @p slots and @p animation are read once
    /// by the toolbar to decide whether the button shows at all.
    void Build(D2rParts& parts, const std::vector<D2rParts::SlotRow>& slots,
               const std::optional<D2rParts::AnimationRow>& animation);

private:
    void BuildAnimation(D2rParts& parts, const D2rParts::AnimationRow& row);
};

} // namespace whiteout::flakes
