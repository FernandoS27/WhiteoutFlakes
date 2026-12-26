#pragma once

// ============================================================================
// World of Warcraft draws a projected material (`wem::native::ProjectionOf`) on
// whatever lies under its card, not on the card. Warcraft III has no such
// material for a model, so there the card itself is drawn: under the rest of
// the model, and clear of the ground it would flicker against.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

namespace whiteout::flakes {

/// How far over the ground a card has to lie, in Warcraft III's units.
inline constexpr f32 kGroundClearance = 3.0f;

/// Restate every flat projected card of @p document's World of Warcraft set for
/// @p target. A projected material on anything else, a creature's eyes say, is
/// left as it is.
void RestateGroundDecals(::whiteout::models::wem::Document& document, ::whiteout::models::wem::ProfileId target,
                         ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
