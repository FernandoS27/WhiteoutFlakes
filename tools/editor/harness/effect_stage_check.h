#pragma once

// ============================================================================
// `--effect-stage-check <model>` — the Effects workspace's device-level gates
// (EDIT_MODE_EFFECTS_PLAN.md): what needs a RenderService, which no ctest
// constructs. It runs hidden on the loaded model, one line per case:
//
//   [effcheck] <case>: PASS | FAIL | SKIP  <what was measured>
//
// A case the model cannot exercise (no team colour, no PopcornFX emitter)
// skips. `--effect-stage-case <text>` runs only the cases whose name holds it.
// Exit 0 when every case that ran passed, 1 when one failed, 2 when none ran.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes {

class ViewerApp;

i32 RunEffectStageCheck(ViewerApp& app, const std::string& only);

} // namespace whiteout::flakes
