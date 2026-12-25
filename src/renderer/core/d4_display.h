#pragma once

// Diablo IV's SDR display transform, device-free (design §3.8, read from
// `PostFX ToneMap DisplayMap` and `PostFX Build CLUT BT709`).
//
// The display map multiplies the scene by the exposure, caps the brightest
// channel at the white level, goes BT.709 -> BT.2020 and looks up a 64^3
// table at sat((log2(x + 2^-10) + 10) / 20). The game builds the table per
// texel i from its identity table read at i / 63: BT.2020 -> BT.709, the
// shoulder per channel and on luma mixed by 0.66, saturate. Both reads land
// between texel centres, which darkens a mid grey by up to 3/255 against the
// curve itself, so the table is built and read as the game does.
// d4_tonemap.slang reads the same table on the GPU.

#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::core {

/// weather_default's manual exposure: EV 1, which the game makes 2^EV / 8.
inline constexpr f32 kD4WeatherExposure = 0.25f;
/// weather_default's tone map white level; each weather has its own of both.
inline constexpr f32 kD4WhiteLevel = 20.0f;
/// The bloom-preserve colour: weather_default sets none, and the code's
/// value before its path is 0 [inferred].
inline constexpr f32 kD4BloomPreserve = 0.0f;
inline constexpr i32 kD4ClutSize = 64;

/// The table as RGBA half floats, x fastest, then y, then z: one 64 x 64
/// layer per blue step. Built once.
const std::vector<u16>& D4Clut();

/// The display colour (linear) for exposed scene colour @p x (scene times
/// exposure), as the display map writes it before the sRGB encode.
void D4Display(const f32 x[3], f32 out[3]);

/// The table as the game builds it from @p grading, a weather's grading table
/// or `postfx_identity_lut` (64³ RGBA half floats, x fastest), which D4Clut's
/// curve approximates within 0.5%; empty when @p grading is short.
std::vector<u16> D4BuildClut(std::span<const u16> grading);

/// D4Display through @p table at @p whiteLevel.
void D4Display(std::span<const u16> table, const f32 x[3], f32 out[3], f32 whiteLevel = kD4WhiteLevel);

/// The exposed scene colour D4Display maps onto display colour @p d. Past
/// the shoulder's ceiling nothing maps, and the colour is held under it.
void D4DisplayInverse(const f32 d[3], f32 out[3]);
/// The same through @p table at @p whiteLevel.
void D4DisplayInverse(std::span<const u16> table, const f32 d[3], f32 out[3], f32 whiteLevel);

} // namespace whiteout::flakes::renderer::core
