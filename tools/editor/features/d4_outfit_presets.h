#pragma once

// ============================================================================
// Diablo IV outfit presets: whole characters by name in `d4_outfits.ini`,
// beside the viewer settings. Device-free.
//
//   [<name>]
//   Class=<PlayerClass>   its SNO's name; "Mount" for a mount's
//   Gender=male|female
//   Outfit=<words>        io::D4PlayerDesc::Words: every entry by its SNO's
//                         name, which an update keeps where it may renumber
//
// A section of before has a key per slot instead (Slot<n>, Dye<n>, Face, Hair,
// Beard, Jewelry, Sheathed) and no class: it reads as the same words.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

struct D4OutfitPreset {
    static constexpr std::string_view kMount = "Mount";

    std::string name;
    std::string playerClass; ///< Empty when the section does not say
    bool female = false;
    std::string words;
};

/// The presets in @p file that name something, by name.
std::vector<D4OutfitPreset> ListD4OutfitPresets(const std::filesystem::path& file);
/// @p name's preset; nothing when the file does not hold it.
std::optional<D4OutfitPreset> ReadD4OutfitPreset(const std::filesystem::path& file, std::string_view name);
/// Replace the section of @p preset's name in @p file, keeping every other.
/// False when it could not be written.
bool WriteD4OutfitPreset(const std::filesystem::path& file, const D4OutfitPreset& preset);
bool RemoveD4OutfitPreset(const std::filesystem::path& file, std::string_view name);
/// False when there is no @p from, or a @p to already.
bool RenameD4OutfitPreset(const std::filesystem::path& file, std::string_view from, std::string_view to);

} // namespace whiteout::flakes
