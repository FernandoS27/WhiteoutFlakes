#pragma once

// ============================================================================
// A fresh unwrap for effect cards.
//
// A World of Warcraft effect plane samples two textures through two UV sets —
// a scrolling strip under a static window, a flame shape over scrolling wisps
// — and multiplies them. A Warcraft III layer samples one texture through one
// UV set, so the product only exists there as a texture of its own, and that
// texture needs an unwrap in which no two points of the mesh share a texel:
// neither source set is one (every card maps the same window, every flame the
// same silhouette).
//
// Each connected component (a card) gets a cell of its own, parameterised by
// whichever of its UV sets is fold-free on it, and every texel of a cell
// carries back the UVs of EVERY set at that point, so the caller can evaluate
// the material there — once for a still, once per frame for a flipbook.
//
// A card no set maps one-to-one — a strip whose window twists back over
// itself, a card sampling a single column of its first texture — is cut into
// charts that each are, and every chart takes a cell. The cut runs between
// triangles, so a vertex on it takes one atlas UV per chart: the layout is
// per triangle corner.
//
// Cells stand upright (a wide chart turns a quarter), so shelves of tall cells
// pack without gaps and a narrow atlas still takes a wide chart.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/vector_types.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::card_atlas {

using ::whiteout::Vector2f;

struct Cards {
    std::vector<std::vector<Vector2f>> uvSets; ///< [set][vertex]
    std::vector<u32> triangles;                ///< vertex triples
    /// Per triangle, the polygon it was cut from, so a cut keeps a polygon's
    /// triangles in one chart; empty when every triangle is its own polygon.
    std::vector<u32> faces;
};

struct Options {
    /// Size of the texture each set is sampled through; {0,0} for a set nothing
    /// samples. Each side of a cell is sized so the most detailed input
    /// along it keeps its texels.
    std::vector<std::pair<u32, u32>> texelsPerSet;
    /// Uniform resolution scale, for a caller fitting a budget.
    f32 scale = 1.0f;
    u32 minCellSide = 8;
    u32 maxCellSide = 512;
    u32 maxAtlasSide = 2048;
    /// Narrower than `maxAtlasSide` for a caller laying frames side by side.
    u32 maxWidth = 2048;
    /// Texels past a chart's rim, across and down, that carry the UVs its
    /// nearest triangle would go on with, for a caller that slides the cards
    /// over their cells between frames.
    u32 marginX = 0;
    u32 marginY = 0;
};

struct Layout {
    u32 width = 0;
    u32 height = 0;
    /// Per triangle corner (parallel to `Cards::triangles`): its UV into the atlas.
    std::vector<Vector2f> cornerUv;
    /// Per texel, row-major: whether a card, or its margin, covers its centre...
    std::vector<u8> covered;
    /// ...and, where one does, every set's UV there: [set][texel].
    std::vector<std::vector<Vector2f>> texelUv;
    u32 cards = 0;
    u32 charts = 0; ///< more than `cards` where a card had to be cut
    u32 cells = 0;  ///< fewer than `charts` where charts are identical in every set
};

/// The unwrap, or nothing with @p whyNot saying the atlas outgrew `maxAtlasSide`.
std::optional<Layout> Build(const Cards& cards, const Options& options, std::string& whyNot);

/// Grows each card's colour and alpha @p texels past its rim into uncovered
/// texels, so filtering and mips at the edge read the card, not black: a rim
/// that fades there draws a dark line where two cards meet on the model.
/// @p rgba is `width * height` RGBA values in [0, 1].
void Dilate(std::vector<f32>& rgba, const Layout& layout, u32 texels);

} // namespace whiteout::flakes::card_atlas
