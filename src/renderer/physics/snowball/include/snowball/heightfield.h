//===----------------------------------------------------------------------===//
// snowball/heightfield.h -- terrain as a regular grid of samples.
//
// A height field is a *source of triangles*, not a shape the narrowphase collides with: nothing
// tests against a height field directly. A query returns the cells an AABB overlaps, each cell
// yields two triangles, and those go through the ordinary triangle entry points. That is why
// this header produces `Triangle` and stops.
//
// **The grid lies in XY with height along Z**, while every body in the engine falls along -Y.
// That mismatch is deliberate, not a bug to align: it is the frame terrain data is authored
// in, and part of the asset contract. A host has to rotate its fields into the world, and one
// that forgets will get a wall instead of a floor.
//
// Samples are **eight bytes**: a float height, a material, a material index the host resolves,
// and a flags byte. Flag 4 marks the cell a hole; otherwise it chooses the cell's diagonal (0 the
// checkerboard, 1 and anything else a fixed split each). This is modern Domino's asset format;
// 2014's scaled int16 heights and hole bit are gone.
//===----------------------------------------------------------------------===//
#pragma once

#include <span>

#include "snowball/common_types.h"
#include "snowball/transform.h"
#include "snowball/triangle.h"
#include "snowball/alloc.h"

namespace snowball {

/// One grid sample as it is stored.
struct HeightSample {
    f32 height{0.0f};
    u16 material{0};
    u8 materialIndex{0};  ///< for the host's material callback; the engine only carries it
    u8 flags{0};

    static constexpr u8 kHole = 4;

    /// Exactly 4, not a bit: the other values choose the diagonal.
    bool IsHole() const { return flags == kHole; }
};

struct HeightField {
    i32 countX{0};              ///< rows; the x axis, and the SLOWER of the two
    i32 countY{0};              ///< columns; the y axis, and the sample array's row stride
    f32 gridScale{1.0f};        ///< spacing along both x and y
    std::span<const HeightSample> samples;

    /// Two triangles per cell, over a `(countX-1) x (countY-1)` grid of cells. The expression
    /// is only meaningful while both counts are at least two -- exactly what `IsValid` checks
    /// -- and below that it can come back negative, so validate before trusting it.
    i32 TriangleCount() const { return (2 * countX - 2) * (countY - 1); }

    /// At least two samples each way, all of them present, and a triangle count that fits.
    bool IsValid() const {
        return countX >= 2 && countY >= 2 &&
               (2 * static_cast<i64>(countX) - 2) * (countY - 1) <= 0x7FFFFFFF &&
               samples.size() >= static_cast<usize>(countX) * static_cast<usize>(countY);
    }

    const HeightSample& SampleAt(i32 row, i32 column) const {
        return samples[static_cast<usize>(row * countY + column)];
    }
    f32 HeightAt(i32 row, i32 column) const { return SampleAt(row, column).height; }
    u16 MaterialAt(i32 row, i32 column) const { return SampleAt(row, column).material; }
    bool IsHoleAt(i32 row, i32 column) const { return SampleAt(row, column).IsHole(); }

    /// Whether the cell anchored at (row, column) splits along its low-to-high diagonal. Its
    /// low corner's flags decide: 0 follows the checkerboard `(row ^ column) & 1 == 0`, 1 always
    /// splits low-to-high, anything else the other way.
    bool SplitsLowHigh(i32 row, i32 column) const {
        const u8 flags = SampleAt(row, column).flags;
        return flags == 0 ? ((row ^ column) & 1) == 0 : flags == 1;
    }
};

/// @brief Whether every sample's height is finite.
///
/// A field that fails this is refused where it is created (`sbHeightFieldCreate`,
/// `Scene::AddFixture`). The engine accepts it, and its queries then pick cells by the NaN's
/// place in each min and max -- a deliberate difference (DOMINO_SPEC 1.9, V10).
bool HeightFieldIsFinite(const HeightField& field);

/// @brief The `index`-th triangle, in the field's own frame.
///
/// Cells are numbered row-major and each contributes two triangles, so `index >> 1` selects the
/// cell and the low bit selects which half. Which diagonal splits a cell is its flags' choice
/// (`HeightField::SplitsLowHigh`), the checkerboard by default. **A hole cell yields an empty
/// triangle**: modern Domino returns before writing anything, where 2014 built the triangle and
/// left the hole to the query.
Triangle HeightFieldTriangle(const HeightField& field, i32 index);

/// @brief The same triangle, plus the neighbours the internal-edge fix needs.
///
/// Every edge of a height field has a neighbour, so all three `hasAdjacent` come back set even
/// at the border -- the field invents one by **clamping the height sample but not the position**.
/// The phantom vertex sits outside the grid at the edge's own height, which makes the boundary
/// behave as though the terrain continued flat rather than dropping away. The `adjacentId`s
/// stay unclamped, which is the only way to tell the two apart at a border.
Triangle HeightFieldTriangleFull(const HeightField& field, i32 index);

/// @brief The material of the cell `index` falls in. `-1` when the index is out of range or the
/// cell is a hole.
///
/// Widened to `int` only to carry that sentinel: materials are zero-extended `uint16` values,
/// so ones above 32767 are ordinary materials rather than negatives or errors.
i32 HeightFieldMaterial(const HeightField& field, i32 index);

/// @brief Append the indices of every triangle whose cell's box overlaps `bounds`.
///
/// **The cell's box includes its height range** -- the min and max of its four corners -- so a
/// body far above the terrain collects nothing (2014's query was two-dimensional). Both
/// triangles of a cell are emitted together, and hole cells are skipped entirely. Out-of-range
/// cells are dropped rather than clamped, so a query off the edge of the field is empty rather
/// than a wall of border triangles. Overlap is the engine's sign-bit test on the two gaps, so a
/// -0 or NaN bound picks the cells the engine picks.
void HeightFieldQuery(const HeightField& field, const Aabb& bounds, Vector<i32>& out);

/// @brief World bounds of the whole field under `xf`, padded by linearSlop and `radius`.
///
/// Every sample is transformed -- there is no cached bound and no shortcut through the eight
/// corners, because a rotated height field's extremes are interior samples. The fixed 0.005 pad
/// is modern Domino's. A field with no columns yields the inverted bounds this starts from --
/// deliberately unguarded, which is why `IsValid` exists for callers to check first.
Aabb HeightFieldAabb(const HeightField& field, const Transform& xf, f32 radius = 0.0f);

}  // namespace snowball
