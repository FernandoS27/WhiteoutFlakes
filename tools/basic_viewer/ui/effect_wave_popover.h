#pragma once

// ============================================================================
// A StarCraft II wave as the pop-over shows it (EDIT_MODE_SC2_EFFECTS_DESIGN.md
// §9.2): the offset the runtime adds, `SampleWave(type, freq·t + phase, amp)`,
// over a few seconds of emitter time, and the period the frequency gives.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/emitters.h>

#include <span>

namespace whiteout::flakes::ui {

/// Seconds a cycle of @p wave takes: 2π ÷ frequency for sine and cosine,
/// 1 ÷ frequency for sawtooth and square, a feature's spacing for noise;
/// 0 for none, random, or no frequency.
f32 WavePeriod(const ::whiteout::models::wem::Sc2Variation& wave);

/// The plot, @p seconds wide, as wide as the window's content. Random noise,
/// which has no shape, is a band; continuous noise is the runtime's own table.
/// @p marks are moments to mark on it (the stage's playhead, births).
void DrawWavePlot(const ::whiteout::models::wem::Sc2Variation& wave, f32 phase, f32 seconds,
                  std::span<const f32> marks = {});

} // namespace whiteout::flakes::ui
