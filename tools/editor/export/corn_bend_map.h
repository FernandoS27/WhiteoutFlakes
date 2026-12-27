#pragma once

// ============================================================================
// The map a PopcornFX distortion renderer bends the scene by.
//
// Its red and green say how far a texel moves the picture across and down the
// screen, 128 for not at all, and a full one moves it by 1.375 % of the
// screen. That is always along the screen's axes, whichever way the quad
// lies, and only in HD. A map is made in floats, in that unit, and brought to
// bytes here (sc2_corn_sheet.cpp, refraction_particle_bake.cpp).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

/// How far a full texel moves the picture, as a share of the screen.
inline constexpr f32 kBendOfScreen = 0.01375f;
/// The same way is a smaller share of the screen across it than down it.
inline constexpr f32 kBendAcross = 9.0f / 16.0f;
/// Warcraft III's default camera: how far away it is, and the cosine of its 56
/// degrees down.
inline constexpr f32 kDefaultCameraFar = 1650.0f;
inline constexpr f32 kDefaultCameraTilt = 0.559f;
/// A map that bends by less than this shows nothing in eight bits.
inline constexpr f32 kLeastBend = 1.0f / 255.0f;

/// @p length brought under one, the most there is: as it is up to a half, then
/// ever closer to one.
f32 HeldBend(f32 length);

/// @p bend as a texel of a map whose furthest is @p peak.
u8 BendByte(f32 bend, f32 peak);

} // namespace whiteout::flakes
