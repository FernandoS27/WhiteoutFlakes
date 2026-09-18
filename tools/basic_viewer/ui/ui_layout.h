#pragma once

// ============================================================================
// Where the chrome is, and therefore where the 3D view is.
//
// The ribbon, the mode rail, the document tab strip and the Nodes inspector all
// OVERLAY the render target rather than reflowing it — the scene fills the
// target and `Viewport` has no sub-rect — so "the viewport" is a rectangle
// nobody stores. It is these four subtractions, and they live here because two
// callers have to agree on them: the inspector places itself against the right
// edge, and the view cube sits in the corner the inspector leaves.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes {
class ViewerApp;
}

namespace whiteout::flakes::ui {

struct Rect {
    ImVec2 min{0, 0};
    ImVec2 max{0, 0};
};

/// The strips above the 3D view: the ribbon, plus the document tab strip when
/// there is a document to tab between.
f32 ChromeTop(const ViewerApp& app);

/// What the right-edge panel takes off the view — the Nodes inspector or the
/// Materials panel, which share one frame — and zero while neither is up.
f32 InspectorWidth(const ViewerApp& app);

/// The 3D view's screen rectangle: the main viewport, less the strips above it,
/// the rail beside it and the inspector opposite.
Rect ViewportRect(const ViewerApp& app);

} // namespace whiteout::flakes::ui
