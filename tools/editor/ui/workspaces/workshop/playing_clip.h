#pragma once

// The animation the view plays, for the tools' lists of them: which row wears
// the accent, and what a click on a name does.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

class ViewerApp;

/// The document's clip the active sequence is, or `kInvalidIndex` for a model
/// with no animation.
u32 PlayingClip(ViewerApp& app);
/// Plays @p clip, one of the document's.
void PlayClip(ViewerApp& app, u32 clip);

} // namespace whiteout::flakes
