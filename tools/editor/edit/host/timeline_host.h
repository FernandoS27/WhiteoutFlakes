#pragma once

// The timeline's side of EditService (timeline_host.cpp).

#include "whiteout/flakes/types.h"
#include "edit/session_key.h"

#include <vector>

namespace whiteout::flakes {

struct TimelineHost {
    /// Each clip's sequence in the actor, for the edit its key names: asked a
    /// frame where the actor plays by itself.
    edit::Keyed<std::vector<u32>> clipSequence;
};

} // namespace whiteout::flakes
