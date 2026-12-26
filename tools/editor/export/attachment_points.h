#pragma once

// ============================================================================
// The points a Warcraft III or StarCraft II model is expected to have, on one
// from a game that names its own otherwise: Diablo IV's and Overwatch's. Their
// hardpoints go under the target's words, and what every unit has and they do
// not is placed by the model's bounds.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

namespace whiteout::models::wem {
class Diagnostics;
}

namespace whiteout::flakes {

struct Wc3ToSc2Result;

/// @brief `HP_leftHand` -> `Hand Left Ref`, with `Origin Ref`, `Overhead Ref`
///        and `Chest Ref` where @p document's first model has none. Nothing for
///        a document of another game.
void RestatePointsForWc3(::whiteout::models::wem::Document& document, ::whiteout::models::wem::Diagnostics& diagnostics);

/// @brief The same as StarCraft II names them (`Ref_Hand Left`), and, when
///        @p standardRefs asks, its own references and the targeting volume
///        around the model's bounds, which @p result has the node of.
void RestatePointsForSc2(::whiteout::models::wem::Document& document, bool standardRefs, Wc3ToSc2Result& result,
                         ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
