#pragma once

// ============================================================================
// The Extents tool's viewport (edit/extents_tool.h): the boxes the model
// states, drawn in the scene around the model as it plays -- its own, the
// playing animation's and each geoset's -- and, beside a stated box the last
// measure differs from, the measured one. It only draws: the view's mouse
// stays the camera's.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;
class ViewerApp;

/// The boxes' inks (ImGui's packing), which the panel's legend wears too.
/// Saturated: a linear profile's tonemap lifts a scene line toward white.
inline constexpr u32 kExtentsModelRgba = 0xFFFF7828u;     ///< Blue.
inline constexpr u32 kExtentsAnimationRgba = 0xFF50D232u; ///< Green.
inline constexpr u32 kExtentsGeosetRgba = 0xFF827878u;    ///< Grey.
inline constexpr u32 kExtentsMeasuredRgba = 0xFF1482FFu;  ///< Orange.

class ExtentsOverlay {
public:
    explicit ExtentsOverlay(UiContext& ctx);

    void Build();

    /// The clip the viewport plays: the active sequence's, or `kInvalidIndex`
    /// for a model with no animation. The panel's list marks it.
    static u32 PlayingClip(ViewerApp& app);

private:
    UiContext& ctx_;
};

} // namespace whiteout::flakes
