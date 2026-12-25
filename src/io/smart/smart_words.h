#pragma once

// What Smart Explore calls its own folders. The games name the rest: heroes,
// maps, monster families and items are read from the install, in its language.
//
// A view is made on a background thread and holds its folders' names, so a host
// that translates hands the words over with the request (SmartWords::Set), and
// the kept view is made again when they change (Hash).

#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::io {

enum class SmartWord : u32 {
    Other,
    Textures,
    Placeholders,
    // Warcraft III's art.
    Classic,
    Reforged,
    Definitive,
    Deprecated,
    // Diablo.
    Classes,
    Monsters,
    WorldBosses,
    Bosses,
    OtherMonsters,
    Characters,
    Mounts,
    Items,
    OtherItems,
    Objects,
    Breakables,
    Signs,
    Chests,
    Switches,
    Containers,
    Doors,
    Shrines,
    Portals,
    Headstones,
    Carried,
    Traps,
    Stash,
    Waypoints,
    Seats,
    OtherObjects,
    Scenery,
    Environment,
    Plants,
    Props,
    SkillsAndEffects,
    Effects,
    Projectiles,
    Particles,
    Unplaced,
    Fallen,
    Goatmen,
    Skeletons,
    Zombies,
    Spiders,
    Triune,
    WoodWraiths,
    Humans,
    Animals,
    TreasureGoblins,
    Angels,
    OtherUndead,
    OtherDemons,
    OtherBeasts,
    Allies,
    Helpers,
    // Overwatch.
    Heroes,
    OtherHeroes,
    InTheMatch,
    SkinModels,
    Maps,
    Souvenirs,
    Charms,
    NotNamed,
    Count,
};

struct SmartWordRow {
    SmartWord word;
    const char* key;     ///< In a host's catalog.
    const char* english; ///< The same there in English.
};
/// @brief Every word, in the order of the enum.
std::span<const SmartWordRow> SmartWordRows();

class SmartWords {
public:
    SmartWords(); ///< In English.

    void Set(SmartWord word, std::string text) {
        if (!text.empty())
            words_[static_cast<usize>(word)] = std::move(text);
    }
    const std::string& operator[](SmartWord word) const {
        return words_[static_cast<usize>(word)];
    }
    /// The language to read a game's own names in (`deDE`); an install that has
    /// it not is read in English.
    std::string locale = "enUS";

    u64 Hash() const;

private:
    std::array<std::string, static_cast<usize>(SmartWord::Count)> words_;
};

} // namespace whiteout::flakes::io
