#pragma once

// The names of World of Warcraft's folders and headings that are ours: each has
// either a key in the host's catalogs, or the place where the game has the same
// words in the language it is installed in.

#include "io/smart/smart_words.h"

#include <span>
#include <string_view>

namespace whiteout::flakes::io::wow::smart {

/// The client's tables with names we have a use for.
enum class NameSource : u32 {
    Instance,     ///< JournalInstance
    Map,          ///< Map
    Area,         ///< AreaTable
    Race,         ///< ChrRaces
    Class,        ///< ChrClasses
    CreatureType, ///< CreatureType
    Subclass,     ///< ItemSubClass, `Cloth`
    Subclasses,   ///< ItemSubClass, `Staves`
    Decor,        ///< DecorCategory
    DecorPart,    ///< DecorSubcategory
    Faction,      ///< Faction
    Holiday,      ///< HolidayNames
    Skill,        ///< SkillLine
    Count,
};

struct GameNameRow {
    const char* english;
    NameSource source;
    u32 id;
};
/// Those the game has.
std::span<const GameNameRow> GameNameRows();
/// Those it has not, for the catalogs.
std::span<const SmartNameRow> OwnNameRows();

} // namespace whiteout::flakes::io::wow::smart
