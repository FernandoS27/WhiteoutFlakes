#pragma once

// ============================================================================
// The names StarCraft II and Heroes of the Storm know (EDIT_MODE_SC2_PROFILE_PLAN.md
// S6.0): attachment points, events, animation-name tokens, bone names and
// attachment keywords. The games compile them into their executables; no data
// file ships them. `tests/game_names_test.cpp` `[.game-names]` reads them out
// of the installed executables into `edit/names/*.inc`, which this serves.
//
// Offered by the name pickers, never enforced.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <span>
#include <string>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

enum class GameNameList : u8 { Attachments, Events, AnimTokens, Bones, Keywords, Count };

/// @p profile's game's @p list, in the engine's order; empty outside
/// StarCraft II and Heroes.
std::span<const char* const> GameNames(wem::ProfileId profile, GameNameList list);

/// The game build the lists were read from (`Versions/Base<n>`); 0 for none.
u32 GameNamesBuild(wem::ProfileId profile);

/// The SHA-512 the game's `gamedata/hashes` file for @p list held when the
/// lists were read, in hex; empty for none. The installed file differing
/// means the lists come from an older build.
const char* GameNamesHash(wem::ProfileId profile, GameNameList list);

/// Where that file lives in the game's storage.
std::string GameNamesHashPath(wem::ProfileId profile, GameNameList list);

/// The SHA-512 a `.hash` file's text states, in upper-case hex; empty when
/// it states none.
std::string ParseGameHash(std::string_view text);

} // namespace whiteout::flakes::edit
