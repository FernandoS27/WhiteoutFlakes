#pragma once

// The heroes of an Overwatch install, by name: the one kind of file of the game
// a person can find by what it is called.

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

struct OwHeroEntry {
    models::ow::Guid guid = 0;
    models::ow::Guid entity = 0; ///< The one played in a match.
    std::string name; ///< In the install's language, UTF-8; never empty.
    /// One a player picks. The rest are bosses, and heroes of events and tests.
    bool playable = false;
    models::ow::Guid emoteEntity = 0; ///< Does its emotes: of D.Va, her mech.
};

/// @brief Read @p heroes' names, sorted by them and each once: a second hero of
///        one name has its GUID's index after it.
/// @param read   A file by its storage path; empty when it is not to be had.
/// @param locale The install's text locale (`enus`).
std::vector<OwHeroEntry> OwListHeroes(
    std::span<const models::ow::Guid> heroes, std::string_view locale,
    const std::function<std::vector<u8>(const std::string&)>& read);

} // namespace whiteout::flakes::io
