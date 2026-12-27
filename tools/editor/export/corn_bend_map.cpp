#include "corn_bend_map.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

f32 HeldBend(f32 length) {
    return length <= 0.5f ? length : 1.0f - 0.5f * std::exp(1.0f - 2.0f * length);
}

u8 BendByte(f32 bend, f32 peak) {
    // The game takes 128 for none.
    return static_cast<u8>(std::lround(std::clamp(128.0f + 127.5f * bend / peak, 0.0f, 255.0f)));
}

} // namespace whiteout::flakes
