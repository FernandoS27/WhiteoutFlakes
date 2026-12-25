#pragma once

// ============================================================================
// Diablo III's saved outfits, `d3_outfits.ini` (features/outfit_presets.h). Class
// is `native::playerClassName`'s; Outfit is D3Words: an item by its record's
// name, or its Actor's where it has no record, so an outfit survives a re-parse
// of the item tables.
//
// A section of before has Slot<n>, Dye<n> and Sheathed instead, n a visual
// slot's number, and no class: it reads as the same words.
// ============================================================================

#include "features/outfit_presets.h"

namespace whiteout::flakes {

OutfitFile D3Outfits(std::filesystem::path file);

} // namespace whiteout::flakes
