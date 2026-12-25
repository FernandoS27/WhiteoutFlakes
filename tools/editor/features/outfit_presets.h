#pragma once

// ============================================================================
// A game's saved outfits: whole ones by name in an ini beside the viewer
// settings, each a character's class, gender and what it wears, as the words
// that game's wardrobe reads (features/wardrobe.h). Device-free.
//
//   [<name>]
//   Class=Barbarian
//   Gender=male|female
//   Outfit=helm:Helm_A,helm_dye:Dark Red,sheathed
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::ini {
struct IniMap; // ini_file.h
}

namespace whiteout::flakes {

struct OutfitPreset {
    std::string name;
    /// What the game's files call the class; empty in one saved before presets
    /// said so.
    std::string playerClass;
    bool female = false;
    std::string words;
};

class OutfitFile {
public:
    /// Reads a section @p prefix ("Heavy.") of before there were words;
    /// nothing for one that is none.
    using OldFn = std::optional<OutfitPreset> (*)(const ini::IniMap& map, const std::string& prefix);
    /// @p genderless is a class that has no gender to write; `*` when none has.
    explicit OutfitFile(std::filesystem::path file, OldFn old = nullptr, std::string_view genderless = {})
        : file_(std::move(file)), old_(old), genderless_(genderless) {}

    /// By name.
    std::vector<OutfitPreset> List() const;
    std::optional<OutfitPreset> Read(std::string_view name) const;
    /// Take the place of the one of its name, keeping every other.
    bool Write(const OutfitPreset& preset) const;
    bool Remove(std::string_view name) const;
    /// False when @p to is taken.
    bool Rename(std::string_view from, std::string_view to) const;
    /// When it was last written.
    std::filesystem::file_time_type Written() const;

private:
    std::optional<OutfitPreset> In(const ini::IniMap& map, const std::string& section) const;

    std::filesystem::path file_;
    OldFn old_ = nullptr;
    std::string genderless_;
};

} // namespace whiteout::flakes
