#pragma once

// Where a thing of Diablo II Resurrected's world stands and what kind it is, by the
// folders it is in and the words of its name.

#include "io/smart/d2r/d2r_part.h"
#include "io/smart/world_words.h"

#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::io::d2r::smart {

/// `Act I`, `Tristram`; either may be empty.
struct Area {
    std::string_view act, name;
};
/// @brief The area of the folder @p folder of @p act, both as the game calls them:
///        `act1`, `court`. @p more is the rest of the path.
Area AreaOf(std::string_view act, std::string_view folder, std::string_view more = {});
/// @brief The act a folder is called for; empty for another folder.
std::string_view ActOfFolder(std::string_view folder);

/// The words of all games, and what some of them say in this one.
class WorldWords : public world_words::Words {
public:
    static const WorldWords& Get();

    /// The kind of thing some words name, and how surely.
    struct Kind {
        world_words::Path path;
        double strength = 0;
    };
    /// @brief The strongest one, the last among equals; none for words that say nothing.
    Kind KindOf(std::span<const std::string> words) const;
    bool Names(std::string_view word) const {
        return static_cast<bool>(Words::KindOf(word));
    }
    /// @brief @p words, cut where several are glued together.
    Strings Cut(std::span<const std::string> words) const;
    /// @brief Take out of @p words what says nothing of a thing: the makers' own order
    ///        (`variant`, `props`) and the names of areas.
    static void DropNoise(Strings& words);

private:
    WorldWords();
};

} // namespace whiteout::flakes::io::d2r::smart
