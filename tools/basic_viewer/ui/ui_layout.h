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

/// What the right-edge panel takes off the view — the Nodes inspector, the
/// Materials panel or the Animations panel, which share one frame — and zero
/// while none is up.
f32 InspectorWidth(const ViewerApp& app);

/// The strip under the 3D view: the Animations workspace's timeline, and zero
/// in every other workspace (EDIT_MODE_ANIMATIONS_DESIGN.md §6.1).
f32 ChromeBottom(const ViewerApp& app);

/// The timeline's three rows, each derived from the frame height so they follow
/// the DPI scale the way the ribbon does.
struct TimelineRows {
    f32 slider = 0.0f;
    f32 ruler = 0.0f;
    f32 keys = 0.0f;
    f32 controls = 0.0f;
    f32 total() const {
        return slider + ruler + keys + controls;
    }
};
TimelineRows TimelineRowHeights();

/// The 3D view's screen rectangle: the main viewport, less the strips above and
/// below it, the rail beside it and the inspector opposite.
Rect ViewportRect(const ViewerApp& app);

} // namespace whiteout::flakes::ui
