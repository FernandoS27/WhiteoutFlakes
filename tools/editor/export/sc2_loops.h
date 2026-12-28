#pragma once

// ============================================================================
// StarCraft II's loops as Warcraft III's global sequences.
//
// `GLstand`, `GLbirth` and `GLdeath` are no animations of their own: each plays
// beside whichever one runs, over the channels it keys. A few carry the SEQS
// `AlwaysGlobal` flag, which the document reads as a loop; the game's unit data
// starts the rest, and their name is all the file says. An MDX track runs on
// one clock, so a channel a loop shares with the animations is settled here.
// ============================================================================

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

namespace whiteout::flakes {

/// @brief Mark the `GL*` sequences of an `.m3`'s document as the loops they
///        are, by the rule the viewer plays them by
///        (`M3ModelAdapter::IsGlobalLoop`), and give every channel a loop keys
///        one clock.
///
/// StarCraft II shows the highest layer that keys a channel. Where that is the
/// loop over every animation, theirs of it go; where an animation is over it,
/// the loop's keys are laid under the animations that are not. A model with no
/// other sequence is left alone: one of them is what it plays.
void StateSc2Loops(::whiteout::models::wem::Document& document,
                   ::whiteout::models::wem::Diagnostics& out);

} // namespace whiteout::flakes
