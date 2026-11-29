#pragma once

// ============================================================================
// `--key-map <out.txt>` (MAINTAINABILITY_REDESIGN_PLAN.md §3.3): what every
// hotkey does in one state. The state is a `--ui-shot` one -- its panel, and
// the pointer, drag, hold and key it was given -- and in place of the capture
// each command of the hotkey table is run from it in turn, as
// `hotkeys::Trigger` (or `Hold`, down then up, for a held one) runs it, and
// then Escape and Space as raw key events, for the places that ask Dear ImGui
// for a key themselves. One line a key:
//
//   <hotkey>  <what changed, `name: before -> after`, or `nothing`>
//
// Between keys the state is put back: the journal to its mark, the session's
// tools and views, the workspace, the transport, the camera. A key whose
// state does not come back ends the run with exit 4 and
// `[keymap] resume <n>`: a fresh viewer, given `--key-map-from <n>`, takes
// the state again and appends from the next key on. So every line is of a key
// pressed in the state itself, never in what an earlier key left.
//
// Exit 0 when every key ran, 4 to be resumed, 2 for no edit session, 3 when a
// resumed run's state is not the one the file was begun in.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <functional>

namespace whiteout::flakes {

class ViewerApp;
struct UiShotOptions;

/// @p place posts the shot's pointer before a frame, as every frame of the
/// shot harness does.
i32 RunKeyMap(ViewerApp& app, const UiShotOptions& options, const std::function<void()>& place);

} // namespace whiteout::flakes
