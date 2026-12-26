#pragma once

// What Heroes of the Storm's file names say. Nearly all are built one way,
// `storm_hero_jaina_lunar_deathragdoll`: the kind, whose it is, the skin, and which
// part of that it is. A hero has pets, effects and portraits under other kinds, and
// some of those call them by an older name.

#include "whiteout/flakes/types.h"

#include <set>
#include <string>
#include <string_view>

namespace whiteout::flakes::io {

/// A file's name without its extension, in small letters, taken apart.
struct StormName {
    std::string_view kind;    ///< `hero`; empty when the name is not built so.
    std::string_view subject; ///< `jaina`
    std::string_view look;    ///< `storm_hero_jaina_lunar`, without the number of one of several.
    std::string_view part;    ///< `deathragdoll`; empty for the look's own model.
    std::string_view whole;   ///< All of it but the artist's version, the `_v05` a few still have.
};

StormName SplitStormName(std::string_view stem);

/// The heroes there are, by what their own models are called. A new one needs no
/// entry here; the few that go by several names do.
class StormHeroes {
public:
    /// @brief A `storm_hero_` model's subject.
    void Learn(std::string_view subject);
    /// @brief The hero @p subject is or belongs to (`jainawaterelemental` is Jaina's),
    ///        or empty.
    std::string HeroOf(std::string_view subject) const;
    bool IsHero(std::string_view subject) const {
        return heroes_.find(subject) != heroes_.end();
    }

private:
    std::set<std::string, std::less<>> heroes_;
};

} // namespace whiteout::flakes::io
