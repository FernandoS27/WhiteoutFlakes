#pragma once

// What the names of items and their models say: the kind of a weapon, the heading
// of a small thing, the season, and a title where the game has none.

#include "io/smart/d4/d4_part.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

// --- Texts of the game.

/// @brief @p text without marks and quotes; empty for one that is no name to show:
///        a test, a stand-in, the name of a file.
std::string PlainText(std::string_view text);
/// @brief The words of @p text that are longer than two letters, in small letters.
std::vector<std::string> LongWords(std::string_view text);
/// @brief How many letters @p text has, whatever bytes they take.
usize LettersIn(std::string_view text);

// --- Names of files.

/// @brief `Chest`, `Unique`, `98` for `Chest_Unique98`: parted at `_`, before a
///        capital and before a number.
std::vector<std::string_view> NameWords(std::string_view name);
std::vector<std::string> SmallNameWords(std::string_view name);
/// @brief The digits of @p s as one number; 0 for none.
u32 NumberIn(std::string_view s);
/// @brief A title from the words of @p name that say something to a reader.
std::string TitleOfFile(std::string_view name);
/// @brief `13` for a name with `S13_`; empty for none.
std::string_view SeasonCode(std::string_view name);
/// @brief @p name without its season and expansion.
std::string WithoutAge(std::string_view name);
/// @brief @p name in small letters without what tells an item from its model.
std::string CoreName(std::string_view name);
/// @brief `bar`: the first word that names a class; empty for none.
std::string_view ClassInWords(std::span<const std::string_view> words);
/// @brief Words that only say a size, a grade or a colour.
bool IsGrade(std::string_view low);
/// @brief Words of the makers that say nothing to a reader.
bool IsJunkWord(std::string_view low);

// --- What a thing is.

/// @brief `Two-handed swords`, by the name of its model; empty for no weapon.
std::string_view WeaponOfName(std::string_view name);
/// @brief The same by the ItemType.
std::string_view WeaponOfType(std::string_view type);
/// @brief The heading of a small thing by its words; empty for none.
std::string_view HeadingOfWords(std::span<const std::string> words);
/// @brief The same by the ItemType.
std::string_view HeadingOfType(std::string_view type);
/// @brief Whether the things of a heading are for quests, not for use.
bool IsQuestHeading(std::string_view heading);
/// @brief Whether all gear of a type lies on the ground as one model.
bool IsGroundType(std::string_view type);
/// @brief Whether an ItemType is one of a season's own.
bool IsSeasonType(std::string_view type);

bool IsTestModel(std::string_view name);
/// @brief The mesh of a skill or an emote.
bool IsEffectModel(std::string_view name);
/// @brief A thing of the world an item borrowed.
bool IsPropModel(std::string_view name);
/// @brief Whether a character or a monster carries it.
bool IsSomebodys(std::string_view name);
/// @brief An item that must not name a model: a leftover, a vendor's, a test.
bool IsStandInItem(std::string_view name);

} // namespace whiteout::flakes::io::d4::smart
