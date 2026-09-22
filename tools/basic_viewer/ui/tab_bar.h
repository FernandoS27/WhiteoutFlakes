#pragma once

// ============================================================================
// The strip of document tabs under the ribbon: one per open model or effect,
// each with a close button. Nothing when no document is open.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

class ViewerApp;

/// The tab whose close button was clicked this frame, or -1. The caller closes
/// it — after asking, when it holds unsaved edits.
i32 BuildTabBar(ViewerApp& app);

} // namespace whiteout::flakes
