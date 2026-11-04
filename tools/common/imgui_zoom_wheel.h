#pragma once

// ============================================================================
// The mouse wheel as a view on a panel zooms with it (the UV Editor, the
// curves, a preview): forward zooms in, unless the host has reversed it (the
// viewer's Preferences ▸ Mouse). A panel's scrolling is Dear ImGui's own and
// never reversed.
// ============================================================================

#include <imgui.h>

namespace whiteout::flakes::ui {

inline bool& ZoomWheelReversed() {
    static bool reversed = false;
    return reversed;
}

/// This frame's wheel notches, positive toward zooming in.
inline float ZoomWheel() {
    const float notches = ImGui::GetIO().MouseWheel;
    return ZoomWheelReversed() ? -notches : notches;
}

} // namespace whiteout::flakes::ui
