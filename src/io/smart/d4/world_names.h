#pragma once

// What the name of a world model says by itself: the thing it is, the set or
// the town it is from, and the words a row shows.

#include "io/smart/d4/world_words.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io::d4::smart::world {

struct Thing {
    std::string_view hidden; ///< Why there is nothing to look at: a folder's name. Empty for a real thing.
    bool effect = false;     ///< A card or shell that effects draw.
    Path kit;                ///< The set it is a piece of; empty for none.
    Path place;              ///< The town or stronghold named inside the name.
    Path kind;               ///< Empty when no word names one.
    double strength = 0;     ///< Of the word that said the kind, as Word::strength.
    std::vector<std::string> words;
    u32 states = 0; ///< How many words only tell the state it is in.
};
Thing ThingOf(std::string_view name);

/// @brief The words, letters and numbers of @p name: `Wall_CN01_BigDoor` has Wall, CN, 01, Big, Door.
std::vector<std::string_view> PartsOf(std::string_view name);

/// @brief The title @p words make. What follows the word that names @p head comes
///        behind a comma: `Wall, large fracture`.
std::string TitleOf(std::span<const std::string> words, const Path& head = {});

/// One of the pieces of floor and walls a scene is made of.
struct GroundPiece {
    Path kit;
    std::string set;   ///< `Ice cave`, `Dry Steppes canyon`
    std::string piece; ///< `corridors and corners`; empty for a square of a grid.
};
/// The set of the pieces that lead from one set to another.
inline constexpr std::string_view kTransitions = "Transitions";
GroundPiece GroundPieceOf(std::string_view name);

} // namespace whiteout::flakes::io::d4::smart::world
