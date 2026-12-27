#pragma once

// ============================================================================
// Effects that differ only in numbers, written as one (step 2 of
// WOW_CORN_EFFECT_REUSE_DESIGN.md).
//
// Each effect becomes a row: the numbers that vary are the channels of a curve
// with a key a row, and the curves that vary are laid end to end in one. A node
// says which row it plays on the static of one of its lanes. Pure: the crossing
// writers' finished text in, text out, so no writer knows of it; an effect in a
// form it does not read stays as it is.
// ============================================================================

#include "corn_lanes.h"
#include "m2_corn_emitters.h"

#include <span>
#include <vector>

namespace whiteout::flakes {

/// Where a bundle's effect went: its file, and the row its nodes name on
/// @ref lane (`Count`: the file is its alone, and nothing need be named).
struct CornEffectRow {
    u32 bundle = 0;
    CornLane lane = CornLane::Count;
    f32 row = 0.0f;
};

struct CornTables {
    std::vector<CfxBundle> bundles;
    /// One an original bundle.
    std::vector<CornEffectRow> rows;
};

/// Whether @p bundle reads nothing off @p lane's attribute, so a row can go there.
bool CornLaneIsFree(const CfxBundle& bundle, CornLane lane);

/// The lane a model names its rows on: the one most of its effects leave free,
/// of KPPS, KPPE, KPPL and KPPC's first float; `Count` when none is. Never KPPA,
/// whose static the game does not send.
CornLane PickCornRowLane(std::span<const CfxBundle> bundles);

/// @p bundles with those alike but for numbers as one, in the order of their
/// first. Rows run on through all of them, so no two effects share one. A
/// bundle that @p alone marks, or whose @p lane is taken, stays by itself and
/// names no row; one with no twin keeps its text and still has a row.
CornTables TableCornEffects(std::span<const CfxBundle> bundles, CornLane lane,
                            const std::vector<bool>& alone = {});

} // namespace whiteout::flakes
