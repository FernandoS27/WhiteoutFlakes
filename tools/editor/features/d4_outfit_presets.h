#pragma once

// ============================================================================
// Diablo IV outfit presets: whole outfits by name in `d4_outfits.ini`, beside
// the viewer settings. Every choice is stored by its SNO's name, which an
// update keeps where it may renumber. Device-free.
//
//   [<name>]
//   Slot<n>=<item>     n: the wardrobe's row (D4Wardrobe), only when worn
//   Dye<n>=<dye>       only when dyed
//   Face=, Hair=, Beard=, Jewelry=   only when chosen
//   Sheathed=0|1
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

struct D4OutfitPreset {
    static constexpr usize kRows = 8;
    /// Empty: nothing there.
    std::array<std::string, kRows> items;
    std::array<std::string, kRows> dyes;
    /// Face, hair, beard and jewellery, in D4Wardrobe::Look's order.
    std::array<std::string, 4> looks;
    bool sheathed = false;

    bool Empty() const;
};

/// The names of the presets in @p file, sorted.
std::vector<std::string> ListD4OutfitPresets(const std::filesystem::path& file);
/// @p name's preset; empty when the file does not hold it.
D4OutfitPreset ReadD4OutfitPreset(const std::filesystem::path& file, std::string_view name);
/// Replace @p name's section in @p file, keeping every other preset.
void WriteD4OutfitPreset(const std::filesystem::path& file, std::string_view name, const D4OutfitPreset& preset);

} // namespace whiteout::flakes
