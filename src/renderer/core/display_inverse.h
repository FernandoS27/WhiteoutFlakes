#pragma once

// The scene (or the graded) colour a display transform maps onto a given one:
// Newton's method on the three channels together, for the transforms that have
// no closed inverse because a table bends them (core/d4_display.h,
// core/sc2_display.h).

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::core {

/// @brief Moves @p out, a first guess, until `forward(out, got)` hands back
///        @p target; where nothing does, as near as it comes. No channel goes
///        past @p ceiling. A step is a doubling at most and one that ends
///        further off is halved, for a curve next to flat near its end.
template <class Forward>
void InvertDisplay(const Forward& forward, const f32 target[3], f32 ceiling, f32 out[3]) {
    const auto offBy = [&](const f32 x[3], f32 err[3]) {
        f32 got[3];
        forward(x, got);
        f32 most = 0.0f;
        for (i32 k = 0; k < 3; ++k) {
            err[k] = target[k] - got[k];
            most = std::max(most, std::abs(err[k]));
        }
        return most;
    };
    f32 err[3];
    f32 off = offBy(out, err);
    for (i32 it = 0; it < 32 && off > 1e-5f; ++it) {
        f32 slope[3][3];
        for (i32 c = 0; c < 3; ++c) {
            f32 nudged[3] = {out[0], out[1], out[2]}, moved[3];
            const f32 h = std::max(out[c] * 1e-2f, 1e-5f);
            nudged[c] += h;
            offBy(nudged, moved);
            for (i32 k = 0; k < 3; ++k)
                slope[k][c] = (err[k] - moved[k]) / h + (k == c ? 1e-3f : 0.0f);
        }
        const auto minor = [&](i32 r, i32 c) {
            const i32 r1 = (r + 1) % 3, r2 = (r + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
            return slope[r1][c1] * slope[r2][c2] - slope[r1][c2] * slope[r2][c1];
        };
        const f32 det = slope[0][0] * minor(0, 0) + slope[0][1] * minor(0, 1) + slope[0][2] * minor(0, 2);
        if (std::abs(det) < 1e-12f)
            break;
        f32 step[3];
        for (i32 c = 0; c < 3; ++c)
            step[c] = (minor(0, c) * err[0] + minor(1, c) * err[1] + minor(2, c) * err[2]) / det;
        bool better = false;
        for (f32 part = 1.0f; part > 0.01f && !better; part *= 0.5f) {
            f32 next[3], nextErr[3];
            for (i32 k = 0; k < 3; ++k)
                next[k] = std::clamp(out[k] + part * step[k], out[k] * 0.5f, std::min(out[k] * 2.0f + 0.01f, ceiling));
            const f32 nextOff = offBy(next, nextErr);
            if (nextOff >= off)
                continue;
            better = true;
            off = nextOff;
            std::copy(next, next + 3, out);
            std::copy(nextErr, nextErr + 3, err);
        }
        if (!better)
            break;
    }
}

} // namespace whiteout::flakes::renderer::core
