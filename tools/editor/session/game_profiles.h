#pragma once

// ============================================================================
// The games the viewer has a settings profile for, in the Settings window's
// order: the name shown for each (a game name, so not localised — the same rule
// the backend list follows) and whether its storage is CASC alone.
//
// StarCraft II and Heroes of the Storm are one entry because they are one
// ProductId: they share a render profile, and the provider opens both.
// ============================================================================

#include "whiteout/flakes/enums.h"

#include <array>

namespace whiteout::flakes {

struct GameProfile {
    ProductId product;
    const char* displayName;
    /// Never shipped an MPQ, so its IO page offers CASC roots and nothing else.
    bool cascOnly;
    /// The `.build.info` product code of its PTR, which installs into the same
    /// directory as retail. Null where the IO page offers no such choice.
    const char* ptrProductCode;
};

inline constexpr std::array<GameProfile, 7> kGameProfiles = {{
    {ProductId::Wc3, "Warcraft III", false, "w3t"},
    {ProductId::Sc2, "StarCraft II / Storm", true, nullptr},
    {ProductId::Wow, "World of Warcraft", false, nullptr},
    {ProductId::D3, "Diablo III", true, nullptr},
    {ProductId::D2r, "Diablo II Resurrected", true, nullptr},
    {ProductId::D4, "Diablo IV", true, nullptr},
    {ProductId::Overwatch, "Overwatch", true, nullptr},
}};

/// @p game's row; Warcraft III's for a product with none.
constexpr const GameProfile& GameProfileOf(ProductId game) {
    for (const GameProfile& p : kGameProfiles)
        if (p.product == game)
            return p;
    return kGameProfiles[0];
}

/// What FileContentProvider::SetCascProductCode takes for @p game's profile:
/// its PTR's code when that is asked for and the game has one, else none.
constexpr const char* CascProductCodeOf(ProductId game, bool ptrBuild) {
    const char* code = GameProfileOf(game).ptrProductCode;
    return ptrBuild && code ? code : "";
}

} // namespace whiteout::flakes
