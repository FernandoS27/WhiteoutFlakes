#pragma once

// A ribbon renderer's records as `RIB_` strips (D§13), and how far apart a
// trail's sprites may stand (D§7.4, I10).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// `RippleSpacing` of a soft round sprite: light falling off as a normal
/// curve a sixth of the width wide, near none at the quad's edge.
f64 SoftSpacing();

} // namespace whiteout::flakes::corn_fit
