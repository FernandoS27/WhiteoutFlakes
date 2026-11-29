#pragma once

// ============================================================================
// `--workspace-tour <out.txt>` (MAINTAINABILITY_REDESIGN_PLAN.md §3.3): what a
// workspace switch tells the actor. From the state a `--ui-shot` panel leaves
// (an edit session), with the transport at a fixed time in a fixed clip:
//
//   - every ordered pair of the twelve workspaces: the first entered and a
//     frame ticked, the second entered and a frame ticked, then ticked until
//     the work it started has landed, a line after each;
//   - each Workshop tool put up in turn inside the Workshop;
//   - the states that change the answer: Skin's pose strip off Rest, the Mesh
//     bar posed, Reposing open, and Physics left with its Test playing and
//     with Simulate on.
//
// A line holds what the actor was told -- rest pose, held cloth, held bodies,
// the three drawn maps, the transport, the clock, the preview level, whether
// a rebuild is asked, whether the physics preview plays -- and a hash of the
// pose and of the deforms it was fed. Exit 0, or 2 with no edit session.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <functional>

namespace whiteout::flakes {

class ViewerApp;
struct UiShotOptions;

/// @p place posts the shot's pointer before a frame, as every frame of the
/// shot harness does.
i32 RunWorkspaceTour(ViewerApp& app, const UiShotOptions& options, const std::function<void()>& place);

} // namespace whiteout::flakes
