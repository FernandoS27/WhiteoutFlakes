#pragma once

// What Smart Explore calls its own folders. The games name the rest: heroes,
// maps, monster families and items are read from the install, in its language.
//
// A view is made on a background thread and holds its folders' names, so a host
// that translates hands the words over with the request (SmartWords::Set), and
// the kept view is made again when they change (Hash).

#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <map>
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
    Summons,
    RevivedMonsters,
    Monsters,
    WorldBosses,
    Bosses,
    OtherMonsters,
    Characters,
    Guards,
    Townspeople,
    Mounts,
    Items,
    OtherItems,
    Cosmetics,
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
    Corpses,
    Spawners,
    Workshops,
    OtherObjects,
    Scenery,
    Environment,
    Plants,
    Props,
    MapPieces,
    SkillsAndEffects,
    Effects,
    Projectiles,
    Interface,
    Particles,
    Unplaced,
    Fallen,
    Goatmen,
    Skeletons,
    Zombies,
    Ghosts,
    Reapers,
    Spiders,
    Cultists,
    WoodWraiths,
    Humans,
    Animals,
    TreasureGoblins,
    Angels,
    OtherUndead,
    OtherDemons,
    OtherBeasts,
    Allies,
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

/// The names of folders a game has hundreds of, told by their English rather than
/// by a SmartWord: World of Warcraft's (wow/wow_names.cpp).
struct SmartNameRow {
    const char* key;     ///< In a host's catalog.
    const char* english; ///< The same there in English, and the name's identity.
};
std::span<const SmartNameRow> SmartNameRows();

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
    /// @brief One of SmartNameRows.
    void SetName(std::string_view english, std::string text) {
        if (!text.empty() && text != english)
            names_[std::string(english)] = std::move(text);
    }
    /// @brief @p english in the user's language, or itself.
    std::string_view Name(std::string_view english) const {
        const auto it = names_.find(english);
        return it == names_.end() ? english : std::string_view(it->second);
    }
    /// The language to read a game's own names in (`deDE`); an install that has
    /// it not is read in English.
    std::string locale = "enUS";

    u64 Hash() const;

private:
    std::array<std::string, static_cast<usize>(SmartWord::Count)> words_;
    std::map<std::string, std::string, std::less<>> names_; ///< Those that differ from their English.
};

} // namespace whiteout::flakes::io
