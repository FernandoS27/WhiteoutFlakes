#pragma once

// What animation_timeline.cpp and animation_dope_sheet.cpp share.

#include "whiteout/flakes/types.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace whiteout::flakes::timeline_ui {

/// @p ms as a frame at @p fps: whole when it is the millisecond that frame
/// lands on, as 33 is 1/30 s.
inline f64 FrameOf(u32 ms, u32 fps) {
    const f64 exact = static_cast<f64>(ms) * fps / 1000.0;
    const f64 whole = std::round(exact);
    return std::llround(whole * 1000.0 / fps) == static_cast<i64>(ms) ? whole : exact;
}

/// @p ms as the timeline shows it: seconds, or a frame in a frame scale.
inline std::string TimeText(u32 ms, u32 fps) {
    char text[32];
    if (fps == 0) {
        std::snprintf(text, sizeof(text), "%.3f", static_cast<double>(ms) / 1000.0);
    } else {
        const f64 frame = FrameOf(ms, fps);
        std::snprintf(text, sizeof(text), frame == std::round(frame) ? "%.0f" : "%.2f", frame);
    }
    return text;
}

} // namespace whiteout::flakes::timeline_ui
