#pragma once

// The wardrobe mode as the user left it in a tab, whichever game's it is
// (features/wardrobe.h). `DocumentState::wardrobe` points at one; a file
// includes this to read it. What is worn is each game's own.

#include "whiteout/flakes/types.h"

#include <optional>
#include <string>

namespace whiteout::flakes {

struct WardrobeView {
    bool open = false;
    /// The slot whose looks show; 0 before one was chosen.
    i32 slot = 0;
    std::string search;
    /// The kinds of look shown; the game's own first pick until one is made.
    std::optional<u32> kinds;
    /// The camera goes to what is being chosen.
    bool follow = false;
    /// The sets are up in place of the slots, one of them open in a version,
    /// and whether one leaves the weapons as they are.
    bool sets = false;
    i32 set = -1;
    i32 setVersion = -1;
    bool setLeaves = true;
};

} // namespace whiteout::flakes
