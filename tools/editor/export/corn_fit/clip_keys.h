#pragma once

// What a record keys per clip of its host (D§14): births, a head's life, a
// fade, a vanish.

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// A stepped key of @p v, an f32 or a u32, at @p at.
template <class T>
void StepKey(wem::SubTrack& t, f64 at, T v) {
    t.interp = wem::Interpolation::Step;
    t.times.push_back(static_cast<f32>(at));
    const auto* raw = reinterpret_cast<const u8*>(&v);
    t.values.insert(t.values.end(), raw, raw + sizeof v);
}

} // namespace whiteout::flakes::corn_fit
