#pragma once

// A layer's turbulence as StarCraft II's noise (P2.7, D§9.5).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// The turbulence's drift (`MotionReading::Drift`) as StarCraft II's noise
/// (P2.7, D§9.5): an offset of `amplitude`, ramped in to `edge` of life, times
/// the game's Perlin table at (age in seconds × `frequency`, life ×
/// `coherence` + a phase drawn in [0, `coherence`)), as `CpuVertexBody` adds
/// it. The amplitude by least squares on the drift's RMS over life, the rest
/// by a search: of the settings within Rule A of that RMS, the one whose
/// errors on it, on its rate and on its births' correlation sum least; else
/// the nearest RMS.
struct NoisePlan {
    f32 amplitude = 0.0f, frequency = 0.0f, coherence = 0.0f, edge = 0.0f;
    LayerFit::Noise fit;
};

NoisePlan FitNoise(const corn_dag::MotionReading::Drift& drift, const std::vector<f64>& lives);

} // namespace whiteout::flakes::corn_fit
