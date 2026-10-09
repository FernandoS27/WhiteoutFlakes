#pragma once

// ============================================================================
// The Extents tool's viewport (edit/extents_tool.h): the boxes the model
// states, drawn in the scene around the model as it plays -- its own, the
// playing animation's and each geoset's -- with the sphere each states about
// its centre, and, beside a stated box the last measure differs from, the
// measured one. The geoset the panel's list points at is marked. It only
// draws: the view's mouse stays the camera's.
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
    /// The marks on the actor: the geosets of the mesh the panel points at.
    void Mark(u32 mesh);

    UiContext& ctx_;
    /// The actor last given marks, cleared there once nothing is pointed at.
    u32 markedActor_ = 0;
};

} // namespace whiteout::flakes
