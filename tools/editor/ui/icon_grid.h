#pragma once

// ============================================================================
// A grid of pictures to pick one from: cells of one size, as many to a row as
// fit, only those on screen drawn. A click picks at once. The arrow keys, in
// the grid last clicked, move the choice at once and pick it when it has
// rested, so a held key does not pick everything it passes. The chosen cell
// wears the accent in place of its own colours, and the pointer lights a cell
// without changing where it is hit. What a cell is of is the caller's.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <array>
#include <functional>

namespace whiteout::flakes::gfx {
enum class TextureHandle : u64;
}

namespace whiteout::flakes::ui {

enum class Icon;

struct GridPicture {
    gfx::TextureHandle texture{};
    i32 width = 0, height = 0; ///< 0 when there is none, or not yet
};

struct GridCell {
    GridPicture picture;
    ImU32 tint = IM_COL32_WHITE; ///< The picture's
    ImU32 ground = 0;            ///< Under the picture; 0 for the cell's own
    /// Drawn faint while @ref picture is not there.
    GridPicture glyph;
    /// Colours in place of a picture, side by side.
    std::array<ImU32, 4> swatch{};
    u32 swatches = 0;
    /// A glyph of the interface's own in place of either.
    Icon icon{};
    /// A name along the foot of a picture, cut where it is too long; the whole
    /// cell's where there is nothing else.
    const char* text = nullptr;
    /// Its frame's colour; 0 for the style's.
    ImU32 frame = 0;
    /// A number in its corner; 0 for none.
    u32 count = 0;
    /// Worn as the chosen one is, in a grid where several may be.
    bool on = false;
};

struct IconGridSpec {
    const char* id = "";
    i32 count = 0;
    i32 chosen = -1; ///< -1 when none of them is
    ImVec2 cell{0, 0};
    std::function<GridCell(i32)> at;
    /// Over the hovered cell, its tooltip.
    std::function<void(i32)> tip;
    /// Bring the chosen cell into view in the window the grid is in: the list is
    /// another one.
    bool reveal = false;
};

/// @p picture as large as it goes in @p lo to @p hi, in its own shape.
void DrawGridPicture(ImDrawList* dl, const GridPicture& picture, ImVec2 lo, ImVec2 hi, ImU32 tint = IM_COL32_WHITE);

/// The cell picked this frame, by a click or by the arrow keys, or -1. The last
/// item is the whole grid.
i32 IconGrid(const IconGridSpec& spec);

/// How wide a cell is for whole rows to fill @p width: about @p wish, less
/// where that puts fewer than @p least in a row.
f32 IconGridSide(f32 wish, i32 least, f32 width);
/// How tall @p rows rows of cells @p cell high are.
f32 IconGridHeight(f32 cell, f32 rows);
/// The rows @p count cells @p cell wide take in @p width.
i32 IconGridRows(i32 count, f32 cell, f32 width);

} // namespace whiteout::flakes::ui
