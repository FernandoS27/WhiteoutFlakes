#pragma once

// The words the names of world models are made of. `Cave_Ice_Wall_Broken_01`
// begins with the set the piece is of, names a thing, a wall, and tells its
// state. The sets and the towns are Diablo IV's; the things are smart/world_words.h's.

#include "io/smart/world_words.h"

#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::d4::smart::world {

using world_words::kBuildings;
using world_words::kNature;
using world_words::kObjects;
using world_words::Path;
using world_words::Word;

inline bool IsCapital(char c) {
    return c >= 'A' && c <= 'Z';
}
inline bool IsSmall(char c) {
    return c >= 'a' && c <= 'z';
}
inline bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}

inline constexpr std::string_view kRegions = "Regions", kDungeons = "Dungeons", kPeoples = "Peoples and monsters",
                                  kSeasons = "Seasons and events";
inline constexpr std::string_view kFractured = "Fractured Peaks", kScosglen = "Scosglen", kSteppes = "Dry Steppes",
                                  kKehjistan = "Kehjistan", kHawezar = "Hawezar", kNahantu = "Nahantu",
                                  kSkovos = "Skovos", kHell = "Burning Hells", kCaves = "Caves";

class Words : public world_words::Words {
public:
    static const Words& Get();

    /// The set at the front of a name.
    struct Kit {
        Path path;             ///< Empty for none.
        std::string_view rest; ///< The name without it.
    };
    Kit KitOf(std::string_view name) const;

private:
    Words();

    struct Front {
        Path path;
        bool keeps = false; ///< The name keeps the word: it names a thing too.
    };
    std::unordered_map<std::string_view, Front> kits_;
    std::vector<usize> kitLengths_; ///< Of the prefixes, the longest first.
    std::vector<std::string_view> blankFronts_;
};

} // namespace whiteout::flakes::io::d4::smart::world
