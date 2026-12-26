#pragma once

// ============================================================================
// The game a Generic document was made from. Diablo IV's and Overwatch's models
// have no profile of their own in WEM, so it is told by what they left in it:
// storage paths, marks and hardpoints.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

namespace whiteout::flakes {

enum class SourceGame : u8 {
    Other,
    DiabloIV,
    Overwatch,
};

SourceGame SourceGameOf(const ::whiteout::models::wem::Document& document);

} // namespace whiteout::flakes
