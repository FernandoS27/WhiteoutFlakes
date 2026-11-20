#pragma once

// How the fit reads a renderer's streams and a layer's motion.

#include "fit_common.h"

#include <string_view>

namespace whiteout::flakes::corn_fit {

/// The input @p r binds at @p semantic (0 position, 1 size, 6 rotation), or
/// the extra one it names (`Color`, `TextureID`).
std::string InputField(const corn_read::Renderer& r, u32 semantic,
                       std::string_view additional = {});

/// The field @p r draws its size from: its size input, or with
/// `EnableSize2D` its two extents, whose first is the width.
std::string SizeField(const corn_read::Renderer& r);

const corn_dag::StreamReading* StreamOf(const corn_dag::LayerReading& reading,
                                        const std::string& field);

/// The sRGB curve, carried on above 1 (an HDR colour).
f64 EncodeSrgb(f64 c);

u8 Byte(f64 v);

/// How much wider a layer's births spread one way than another: the widths
/// along the sampled births' principal axes, each the full width of a uniform
/// spread of that variance, the widest less the narrowest (F2).
f64 BirthSpread(const corn_dag::MotionReading& mo);

/// How far a particle travels over @p life at its mean birth speed and its
/// acceleration, drag left out (F2).
f64 WorldTravel(const corn_dag::MotionReading& mo, f64 life);

/// A billboard renderer's axis @p which (0 or 1).
const corn_dag::StreamReading* AxisStream(const corn_read::Renderer& r,
                                          const corn_dag::LayerReading& reading, u32 which);

/// The size key over life, its random set's too: a full width.
f64 MeanSizeKey(const m3::ParticleEmitter& p);

} // namespace whiteout::flakes::corn_fit
