#pragma once

// ============================================================================
// Diablo IV's saved outfits, `d4_outfits.ini` (features/outfit_presets.h). Class
// is the name of a PlayerClass's SNO, "Mount" for a mount's; Outfit is
// io::D4PlayerDesc::Words, every entry by its SNO's name, which an update keeps
// where it may renumber.
//
// A section of before has a key per slot instead (Slot<n>, Dye<n>, Face, Hair,
// Beard, Jewelry, Sheathed) and no class: it reads as the same words.
// ============================================================================

#include "features/outfit_presets.h"

namespace whiteout::flakes {

inline constexpr std::string_view kD4MountOutfit = "Mount";

OutfitFile D4Outfits(std::filesystem::path file);

} // namespace whiteout::flakes
