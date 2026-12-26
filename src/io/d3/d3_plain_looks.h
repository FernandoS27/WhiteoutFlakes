#pragma once

// ============================================================================
// Diablo III's plain items (white, blue and yellow ones). The client has no
// table of them, only their Actors, `chestArmor_nightmare_base_03.acr`, and
// their names, `ChestArmor_103` in Items.stl. The two go together by the tier
// and the number: normal is 001 on, nightmare 101 on, hell 201 on, and what an
// expansion added to a family goes on from there.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <string_view>

namespace whiteout::flakes::io {

struct D3PlainLook {
    std::string_view type; ///< Its ItemType's name, "ChestArmor"
    std::string nameKey;   ///< Its key in Items.stl, which may lack it
    i32 number = 0;        ///< 103 for the third of nightmare
};

/// What the Actor named @p stem is as a plain item; nothing for any other one:
/// a class's own cut of a helm, the login screen's, a follower's.
std::optional<D3PlainLook> D3PlainLookOf(std::string_view stem);

/// The ItemType's name of the Actors called @p family, in small letters: "ChestArmor"
/// of `chestarmor`. Empty for what is not worn or wielded.
std::string_view D3TypeOfFamily(std::string_view family);

} // namespace whiteout::flakes::io
