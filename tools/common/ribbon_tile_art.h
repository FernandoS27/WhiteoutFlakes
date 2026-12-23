#pragma once

// The application tile's own drawing (imgui_ribbon.cpp).

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <algorithm>

namespace whiteout::flakes::ui {

/// @p col at @p alpha of its own opacity.
inline ImU32 Fade(ImU32 col, f32 alpha) {
    const u32 a = static_cast<u32>(static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) *
                                   std::clamp(alpha, 0.0f, 1.0f));
    return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

/// A fan from @p centre round the closed outline @p rim, a colour per corner.
void GradientFan(ImDrawList* dl, ImVec2 centre, ImU32 centreCol, const ImVec2* rim, const ImU32* rimCol,
                 i32 count);

/// The band between two closed outlines of @p count corners each, one colour
/// along the inner and one along the outer.
void GradientBand(ImDrawList* dl, const ImVec2* inner, ImU32 innerCol, const ImVec2* outer, ImU32 outerCol,
                  i32 count);

/// @p col at @p centre falling away to nothing at @p radius, faster near the
/// middle than a straight ramp: what stands in for a blur.
void DrawGlow(ImDrawList* dl, ImVec2 centre, f32 radius, ImU32 col);

/// What is left of the convex outline @p in on the side of a line where
/// dot(p, @p n) <= @p limit. Returns the corners written to @p out, which
/// needs room for one more than @p count.
i32 ClipConvex(const ImVec2* in, i32 count, ImVec2 n, f32 limit, ImVec2* out);

/// The mark as cut ice, for the application tile: every arm and blade split
/// down its length into a lit face and a shaded one, which is what tells ice
/// from an asterisk at this size. The inner blades stop just short of their
/// neighbours', so they close a ring round the core. Six-fold in shape and in
/// shading, so a sixth of a turn brings it back to itself. @p r is the reach
/// of an arm and @p turn is in radians.
void DrawCrystalFlake(ImDrawList* dl, ImVec2 c, f32 r, f32 turn, ImU32 lit, ImU32 shade);

} // namespace whiteout::flakes::ui
