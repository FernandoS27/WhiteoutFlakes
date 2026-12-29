#pragma once

// What the parts of Diablo II Resurrected's Smart view share: the rows each makes
// of its files, and how a file's name is read. A row only says what it is, as a list
// of levels (`World objects`, `Containers`, `Barrels`), and smart_d2r.cpp makes the
// folders of all of them. Every name in a row is English; they are put into the
// user's language at the end.

#include "io/smart/d2r/d2r_records.h"

#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::d2r::smart {

// Names the rules ask for.
inline constexpr std::string_view kObjects = "World objects", kBuildings = "Buildings", kNature = "Nature",
                                  kEffects = "Effects", kSkills = "Skills", kTextures = "Textures",
                                  kHidden = "Placeholders", kAllies = "Allies and summons";
inline constexpr std::string_view kNoModel = "Units whose model is not in the game",
                                  kNoUnit = "Models no unit names";

using Strings = std::vector<std::string>;

/// One thing in one place.
struct Row {
    enum class Area { Units, Objects, Items, Effects, World, Ground, Textures };
    /// One of the files it stands for.
    struct Look {
        u32 file = kNoIndex;
        std::string label;
    };
    Area area = Area::Units;
    u32 file = kNoIndex;       ///< The one it opens.
    Strings levels;            ///< The top folder first; an empty one says nothing.
    std::string title, note;
    std::vector<Look> looks;   ///< The other files. May name @p file or one twice.
    Strings words;             ///< What else finds it.
    std::string tag;           ///< What tells it from others of the same title.
    std::string label;         ///< What the file it opens is among the others; made at the end.
    std::string act, place;    ///< Of a thing of the world.
    bool again = false;        ///< It stands elsewhere too, by what it is.
};

/// @brief `Act I` for `1`; empty for no act.
std::string_view ActName(char digit);
/// @brief `Amazon` for `ama`; empty for none.
std::string_view ClassOfCode(std::string_view code);

// --- Names of files.

/// @brief The words of a file's name, without its numbers and its extension.
Strings WordsOf(std::string_view fileName);
/// @brief @p words as a title: each written out, none twice in a row.
std::string Speak(std::span<const std::string> words);
inline std::string Speak(std::initializer_list<std::string> words) {
    return Speak(std::span(words.begin(), words.size()));
}
/// @brief @p word written out: `large` for `lrg`. Empty for one that says nothing.
std::string_view WrittenOut(std::string_view word);
/// A name in two: what the thing is, and what tells this one from its likes.
struct NameParts {
    Strings thing, which;
};
NameParts PartsOfName(std::string_view fileName);
/// @brief @p which as a label: `2 left`.
std::string Label(std::span<const std::string> which, std::string_view more = {});
inline std::string Label(std::initializer_list<std::string> which) {
    return Label(std::span(which.begin(), which.size()));
}
/// @brief The runs of letters of @p s; with @p numbers those of digits too.
Strings Runs(std::string_view s, bool numbers = false);
/// @brief The runs of digits of @p s.
Strings Numbers(std::string_view s);
/// @brief @p s without its digits, or without those at its end.
std::string NoDigits(std::string_view s);
std::string NoDigitsBehind(std::string_view s);
/// @brief @p s without @p end, if it ends so.
std::string_view Without(std::string_view s, std::string_view end);
/// @brief @p s with every @p from as @p to.
std::string Replaced(std::string_view s, std::string_view from, std::string_view to);
/// @brief The names of @p parts that say something, with commas between.
std::string InOneLine(std::initializer_list<std::string_view> parts);

inline bool Contains(std::span<const std::string> words, std::string_view word) {
    for (const std::string& each : words)
        if (each == word)
            return true;
    return false;
}
/// @brief Add @p word unless it is there or empty.
inline void AddNew(Strings& words, std::string_view word) {
    if (!word.empty() && !Contains(words, word))
        words.emplace_back(word);
}

// --- The parts.

/// A unit's row and what the effects have to know of it.
struct UnitRow {
    Row row;
    std::string unit; ///< `fallen1`; empty for loose models.
};
/// What the characters of the game are, and who the monsters of its tables are drawn as.
struct Units {
    std::vector<UnitRow> rows;
    /// The unit of each id of the table of monsters, and the ids of each unit.
    std::unordered_map<std::string, std::string> ofMonster;
    std::unordered_map<std::string, Strings> monstersOf;
    const Row* Find(std::string_view unit) const;
};
/// @brief Monsters, bosses, characters, classes, animals and summons.
Units SortUnits(const Records& records);
/// @brief Where a unit belongs by the family table; empty for one it lacks.
Strings KindOfUnit(std::string_view unit);

std::vector<Row> SortObjects(const Records& records);
std::vector<Row> SortItems(const Records& records);

/// What the skills of the classes are called.
struct Skill {
    std::string key; ///< In the game's table.
    std::string_view cls;
    std::string tab;
    std::string name;
    std::string summons; ///< The unit it calls.
};
std::vector<Skill> SkillsOf(const Records& records, const Units& units);
/// @brief Missiles, overlays and particle systems, by whose they are.
std::vector<Row> SortEffects(const Records& records, const Units& units, std::span<const Skill> skills,
                             std::span<const Row> objects);

/// @brief The title an effect's name makes without the words of @p owner, and what
///        tells it from its likes.
struct EffectName {
    std::string title, which;
    bool saidAll = false; ///< The owner says every word of it, so the title repeats it.
};
/// @brief Whether @p word is one that every other name of an effect has: `vfx`.
bool IsSilentInEffects(std::string_view word);
EffectName NameOfEffect(const Records& records, std::string_view fileName, std::span<const std::string> owner);

/// @brief What the variant is called that is a piece of a unit, `Left arm`, or one of
///        its effects, `Effect: sparks`.
std::string PartLabel(std::string_view fileName);
std::string EffectLabel(std::string_view fileName);
/// @brief The words of an effect's file but the silent ones.
std::string PlainName(std::string_view fileName);

/// @brief Props, buildings and nature. They stand a second time under Acts.
std::vector<Row> SortWorld(const Records& records);
/// @brief The squares the maps are laid of.
std::vector<Row> SortGround(const Records& records);

/// Where the unit of a folder of files went.
struct UnitPlaces {
    struct Place {
        Strings levels;
        std::string title;
    };
    std::unordered_map<std::string, Place> at; ///< `objects/chest_1`; `items/armor/helmet` for a kind.
    const Place* Find(std::string_view kind, std::string_view name) const;
};
/// @brief A row for each material, of all its maps.
std::vector<Row> SortTextures(const Records& records, const UnitPlaces& places);

} // namespace whiteout::flakes::io::d2r::smart
