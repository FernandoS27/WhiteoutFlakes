#pragma once

// ============================================================================
// StarCraft II's units as its tools state them. Header-only.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// The Art Tools' unit: their objects are authored a hundred times the `.m3`'s
/// size, and the exporter scales every length, size and speed by this.
inline constexpr f32 kArtToolsUnit = 0.01f;

} // namespace whiteout::flakes::edit
