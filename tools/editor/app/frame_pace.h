#pragma once

// ============================================================================
// When the viewer's own loop draws its next frame: at the screen's rate while
// the user works or watches a model, and slower when nothing asks for more
// (specs/LOW_CORE_PERFORMANCE_PLAN.md §2.1). No window and no device here, so
// frame_pace_test drives it with times of its own.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <optional>
#include <string_view>

namespace whiteout::flakes {

/// Settings ▸ General ▸ Frame rate.
enum class FrameRate : u8 {
    Automatic, ///< The rates of FrameInterval.
    Screen,    ///< The screen's, whenever the window can be seen.
    Most60,    ///< Automatic, never over 60.
    Most30,    ///< Automatic, never over 30.
};
inline constexpr FrameRate kFrameRates[] = {FrameRate::Automatic, FrameRate::Screen, FrameRate::Most60,
                                            FrameRate::Most30};
/// The settings file's word for @p rate, and back.
const char* FrameRateKey(FrameRate rate);
std::optional<FrameRate> FrameRateFromKey(std::string_view key);

/// What the next frame's time depends on.
struct FrameSituation {
    bool software = false;   ///< The processor draws: no graphics card is in use.
    bool shown = true;       ///< A frame drawn now could be seen.
    bool focused = true;     ///< The window in front.
    bool busy = false;       ///< Something loads, exports or calls, and the loop carries it on.
    bool playing = false;    ///< Something on screen moves by itself.
    bool simulating = false; ///< It has physics or cloth, which lag behind under 30 frames a second.
    f64 sinceInput = 0.0;    ///< Seconds since the user did anything; 0 while a key or a button is held.
};

/// Seconds from the start of one frame to the start of the next, 0 to leave it
/// to the screen. @p frameCost is the processor time of a frame over every
/// core, in seconds, and 0 before one was measured.
f64 FrameInterval(const FrameSituation& now, FrameRate rate, f64 frameCost, u32 cores);

class FramePacer {
public:
    /// @p cores is how many this process may run on.
    explicit FramePacer(u32 cores);

    FrameRate Rate() const {
        return rate_;
    }
    void SetRate(FrameRate rate) {
        rate_ = rate;
    }

    /// Seconds until the next frame is due; 0 or less when it is.
    f64 Left(f64 now, const FrameSituation& situation) const;
    /// A frame starts at @p now, when the process has used @p cpu seconds of
    /// processor time.
    void Begin(f64 now, f64 cpu, const FrameSituation& situation);

    /// A frame's processor time, smoothed; 0 before one was measured.
    f64 FrameCost() const {
        return cost_;
    }

private:
    void Measure(f64 now, f64 cpu);

    u32 cores_;
    FrameRate rate_ = FrameRate::Automatic;
    /// The last frame's start, as it was due.
    f64 begun_ = -1.0e9;

    // The window of frames being measured.
    f64 cost_ = 0.0;
    f64 last_ = -1.0e9;
    f64 windowStart_ = 0.0;
    f64 windowCpu_ = 0.0;
    u32 windowFrames_ = 0;
    /// The last frame was one like any other: not busy, and seen.
    bool ordinary_ = false;
};

/// Processor time this process has used, over every core, in seconds.
f64 ProcessCpuSeconds();
/// The cores this process may run on.
u32 ProcessCores();

} // namespace whiteout::flakes
