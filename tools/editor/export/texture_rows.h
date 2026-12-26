#pragma once

// A bake's per-texel pass spread over the texture workers, a band of rows each.

#include "texture_codec.h"

#include "whiteout/flakes/types.h"

#include <whiteout/interfaces.h>
#include <whiteout/utils/job_group.h>

#include <algorithm>

namespace whiteout::flakes {

/// @p rows in bands run on the texture workers, `band(index, y0, y1)`, one
/// index per band and @p bands of them, so a band gathers into its own slot.
template <typename BandFn>
void ForRowBands(u32 rows, u32 bands, BandFn&& band) {
    ::whiteout::interfaces::WorkerPool& pool = TextureWorkers();
    ::whiteout::utils::JobGroup group;
    for (u32 b = 0; b < bands; ++b) {
        const u32 y0 = static_cast<u32>(static_cast<u64>(rows) * b / bands);
        const u32 y1 = static_cast<u32>(static_cast<u64>(rows) * (b + 1) / bands);
        group.add(1);
        pool.submit({[&band, &group, b, y0, y1] {
            band(b, y0, y1);
            group.done();
        }});
    }
    group.wait();
}

/// Enough bands to keep every worker busy as they finish unevenly.
inline u32 RowBandsFor(u32 rows) {
    return std::max(1u, std::min(rows, static_cast<u32>(TextureWorkers().threadCount()) * 4));
}

} // namespace whiteout::flakes
