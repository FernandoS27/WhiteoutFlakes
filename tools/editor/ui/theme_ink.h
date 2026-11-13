#pragma once

// The colour theme's colours as ImGui takes one (ui/color_theme.h is
// device-free: this is where a drawing file converts).

#include "ui/color_theme.h"

#include <imgui.h>

namespace whiteout::flakes::ui {

/// @p c at @p alpha of 255.
inline ImU32 Ink(const Rgba& c, i32 alpha = 255) {
    const auto byte = [](f32 v) { return static_cast<i32>((v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v) * 255.0f + 0.5f); };
    return IM_COL32(byte(c.r), byte(c.g), byte(c.b), alpha);
}

/// A marquee and a lasso, in every view: the selection's colour, as a line and
/// as the wash inside it.
inline ImU32 MarqueeLine() {
    return Ink(Colors().nodes.selected, 230);
}
inline ImU32 MarqueeFill() {
    return Ink(Colors().nodes.selected, 36);
}

} // namespace whiteout::flakes::ui
