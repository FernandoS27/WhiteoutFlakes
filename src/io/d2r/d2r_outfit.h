#pragma once

// D2rOutfit — what one Diablo II Resurrected player character wears.
//
// Kept by its adapter, so two tabs of one class dress apart; a unit without
// one shows its class's choices (D2rUnitAppearance). The items are models the
// unit is assembled with. The rest is told to the unit that is there: which
// variant of each slot shows, what colour each piece has, how it stands.

#include "whiteout/flakes/types.h"

#include <map>
#include <string>

namespace whiteout::flakes::io {

/// A player's items by attach location (0 head, 5 right hand, 6 left hand,
/// 7 shield): item unit files, by game path.
using D2rPlayerItems = std::map<i32, std::string>;

/// Where the body armour's colour is kept; its models are slots' variants.
inline constexpr i32 kD2rBodyLocation = 1;

/// An item's colour: which models::d2r::ItemTransforms row it takes.
struct D2rTint {
    i32 materialClass = 0; ///< Its base row's `Transform`.
    i32 colour = -1;       ///< Of the twenty-one; -1 for none.

    bool operator==(const D2rTint&) const = default;
};

struct D2rOutfit {
    D2rPlayerItems items;
    std::map<std::string, std::string> parts; ///< Slot to variant (`torso` to `hvy`).
    std::map<i32, D2rTint> tints;             ///< By attach location.
    std::string weaponClass;                  ///< Empty for the unit's own (`hth`).
    bool travels = false;                     ///< With its clips' root motion.

    bool operator==(const D2rOutfit&) const = default;
};

} // namespace whiteout::flakes::io
