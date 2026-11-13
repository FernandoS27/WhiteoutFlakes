#pragma once

// The retopology's exact quantizer (EDIT_MODE_RETOPOLOGY_DESIGN.md §1.7): the
// one step of `Retopologize` that calls libSatsuma. The problem is stated in
// WhiteoutLib, which stays dependency-free; this makes the solver it is handed.

#include <whiteout/models/wem/geometry/retopo/quantize.h>

namespace whiteout::flakes {

/// libSatsuma's Bi-MDF solve. Empty when this build has no libSatsuma
/// (`WDX_ENABLE_SATSUMA` off), and the library then uses its own double-cover
/// solve, which is coarser but always answers.
models::wem::geom::retopo::QuantizeSolver MakeRetopoQuantizer();

/// Whether `MakeRetopoQuantizer` makes one: what the UI asks, since the macro
/// is private to the library that links libSatsuma.
bool RetopoQuantizerAvailable();

} // namespace whiteout::flakes
