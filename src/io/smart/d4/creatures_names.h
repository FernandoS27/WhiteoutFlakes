#pragma once

// What the file name of a creature says: the family of a monster, the region or
// the person it belongs to, what it is no creature by, and words to call it by.

#include "io/smart/d4/d4_part.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

/// @brief The parts of @p name between `_` and blanks, in small letters.
std::vector<std::string> SmallWords(std::string_view name);
/// @brief `Skeleton melee` for `skeleton_melee_base01`: without the words that say
///        nothing to a reader. May be empty.
std::string ReadableName(std::string_view name);
/// @brief `Kurast Docks` for `KurastDocks`.
std::string SpacedName(std::string_view name);
/// @brief Whether a text of the game is a name to show, and no stand-in.
bool IsGoodTitle(std::string_view title);

/// A family of monsters. Both are empty for none.
struct Family {
    std::string_view folder;  ///< `Demons`
    std::string_view heading; ///< `Fallen`

    explicit operator bool() const {
        return !folder.empty();
    }
};
/// @brief The family one of @p words begins with.
Family FamilyOfWords(std::span<const std::string> words);

/// @brief `Scosglen` for a name with the word `scos`; empty for none.
std::string_view RegionInName(std::string_view name);

/// @brief The person of the story @p text names, by one spelling; empty for none.
std::string PersonIn(std::string_view text);
/// @brief Whether @p text is a person's name and nothing else.
bool IsPersonName(std::string_view text);
/// @brief `Blacksmith`: the trade in the name of a townsman; empty for none.
std::string_view TradeOf(std::string_view name);

// --- Of a name in small letters.

/// @brief @p low without what a season or an event lays over a monster.
std::string WithoutSkin(std::string_view low);
bool IsBossName(std::string_view low);
/// @brief A boss's smaller copy, or its ghost.
bool IsHalfBoss(std::string_view low);
/// @brief Whether a MonsterFamily is one of bosses.
bool IsBossFamily(std::string_view family);
/// @brief `World bosses`. @p families are the names of its families.
std::string_view BossHeading(std::string_view low, std::string_view families);

bool IsTestThing(std::string_view low);
/// @brief A marker of the makers', whatever draws it.
bool IsMarker(std::string_view low);
bool IsPropName(std::string_view low);
bool IsEffectName(std::string_view low);
/// @brief Whether a word says that an actor is a special one of its kind.
bool IsSpecialWord(std::string_view word);
/// @brief The order of the elements, the plain one first; -1 for no element.
int ElementOf(std::string_view word);

} // namespace whiteout::flakes::io::d4::smart
