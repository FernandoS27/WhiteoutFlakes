#pragma once

// ============================================================================
// The texture delivery's picture (PRINT_EXPORT_DESIGN.md §7, "From evaluator to
// pixels"): the solid's faces laid out on one new UV set, each texel the mean
// of four print colours.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <functional>
#include <optional>
#include <span>

namespace whiteout::flakes::print {

/// The print colour of face @p face at a point whose source UV sets read @p uv
/// and whose vertex colour is @p tint: sRGB 0..1, coverage in a.
using FaceColour = std::function<Vector4f(u32 face, std::span<const Vector2f> uv, const Vector4f& tint)>;

struct PrintAtlas {
    ::whiteout::textures::Texture image; ///< RGBA8, opaque.
    f32 texelsPerMm = 0.0f;
    u32 islands = 0;
    /// Faces whose source UVs could not be laid out (no area, or stretched to a
    /// line), charted from their own shape instead.
    u32 charted = 0;
    /// What the pack had to scale every island by to fit.
    f32 packScale = 1.0f;
    /// The mean of the painted texels, sRGB: near the surface's mean colour,
    /// as every island has the same texels a millimetre.
    std::array<u8, 4> mean{128, 128, 128, 255};
};

/// Lays @p mesh out on a new `uv0`, @p resolution texels square, and paints
/// it through @p colour, which reads the source's UV sets as the mesh had
/// them. Faces of different `print.part` never share an island. @p mmPerUnit
/// is the mesh's scale, for the density the report shows. Nothing when the
/// mesh has no connectivity or no area.
std::optional<PrintAtlas> BakePrintAtlas(::whiteout::models::wem::Mesh& mesh, u32 resolution, f32 mmPerUnit,
                                         const FaceColour& colour);

} // namespace whiteout::flakes::print
