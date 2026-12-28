#pragma once

/// @file replaceable_paths.h
/// @brief Tileset enumeration + replaceable-texture path resolver.
///
/// WC3 models reference textures by *replaceable ID* — a u32 that maps to
/// a path the destructable that uses the model decides, and the tileset where
/// several do. The answer for one model and one material slot is
/// `io/wc3/replaceable_resolver.h`'s; what is here is the tileset itself and
/// the plain path of an ID, for a host that has no model to ask about.

#include "../types.h"

#include <string>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::io {

/// @brief The 22 tilesets of `UI/WorldEditData.txt`. A saved setting holds
///        the number, so a new one goes last.
/// @bind
enum class Tileset : u8 {
    LordaeronSummer = 0,
    Ashenvale,
    Barrens,
    Northrend,
    Felwood,
    Dungeon,
    Cityscape,
    LordaeronFall,
    LordaeronWinter,
    Outland,
    SunkenRuins,
    IcecrownGlacier,
    DalaranRuins,
    BlackCitadel,
    Underground,
    Village,
    Dalaran,
    VillageFall,
    CityscapeRuins,
    LordaeronCapital,
    LordaeronCapitalRuins,
    Undercity,
    Count, ///< Sentinel: number of valid tilesets, not a value itself.
};

/// Which of a replaceable texture's files a material slot takes. An HD layer
/// has one of each of the last three; every other layer the plain file.
enum class ReplaceableMap : u8 { Plain, Diffuse, Normal, Orm };

/// What finds a replaceable texture's file besides its ID: the map, and the
/// model whose destructable names it.
struct ReplaceableUse {
    ReplaceableMap map = ReplaceableMap::Plain;
    std::string modelPath; ///< Empty for a model that was never a file.
    std::string modelName; ///< As the model names itself.
};

/// @brief Display name for a tileset (English, used by host UI dropdowns).
const char* TilesetName(Tileset ts);

/// @brief Set the active tileset that subsequent `ReplaceableCanonicalPath`
///        calls resolve against. Process-global state.
void SetCurrentTileset(Tileset ts);
/// @brief Read the active tileset previously set via `SetCurrentTileset`.
Tileset GetCurrentTileset();

/// @brief Resolve a replaceable-ID to its canonical path under a specific
///        tileset.
/// @return A string that lives as long as the process; `nullptr` for an ID
///         without a file (team colour and glow, unknown ones).
const char* ReplaceableCanonicalPath(i32 replaceableId, Tileset ts);

/// @brief Convenience overload that uses `GetCurrentTileset()`.
const char* ReplaceableCanonicalPath(i32 replaceableId);

/// @brief Read the game's destructable and cliff tables through @p cp.
/// @param cp     Content provider used for the read.
/// @param force  When `true`, re-load even if a previous successful load
///               cached the tables. Default `false`.
void LoadGameDataFiles(IContentProvider* cp, bool force = false);

} // namespace whiteout::flakes::io

namespace whiteout::flakes {
using ::whiteout::flakes::io::GetCurrentTileset;
using ::whiteout::flakes::io::LoadGameDataFiles;
using ::whiteout::flakes::io::ReplaceableCanonicalPath;
using ::whiteout::flakes::io::SetCurrentTileset;
using ::whiteout::flakes::io::Tileset;
using ::whiteout::flakes::io::TilesetName;
} // namespace whiteout::flakes
