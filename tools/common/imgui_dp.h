#pragma once

// ============================================================================
// A length in pixels at 100 % display scale, which the scale is applied to
// where it is read: `ImGui::SetNextItemWidth(ui::Dp(120.0f))`. A type rather
// than a function, so a size named in a constant cannot be used unscaled --
// ApplyImGuiDpiScale scales fonts and style spacing, and nothing else.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <cmath>

namespace whiteout::flakes {

float ImGuiDpiScale(); // imgui_theme.h

namespace ui {

struct Dp {
    f32 at100;

    constexpr explicit Dp(f32 pixels) : at100(pixels) {}
    /// Whole pixels, so a panel ends where the view beside it starts.
    operator f32() const {
        return std::floor(at100 * ImGuiDpiScale() + 0.5f);
    }
};

} // namespace ui
} // namespace whiteout::flakes
