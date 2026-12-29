#include "app/frame_pace.h"

#include <algorithm>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bit>
#else
#include <ctime>
#include <thread>
#endif

namespace whiteout::flakes {

namespace {

// Intervals, in seconds.
constexpr f64 kMost60 = 0.016; ///< Under a 60 Hz screen's own, so its frames are not put off.
constexpr f64 kMost30 = 1.0 / 30.0;
constexpr f64 kSlowest = 1.0 / 12.0; ///< The animation clock drops what passes 100 ms a frame.
/// The solvers take 1/30 s a frame at most (sc2_physics.cpp, wow_physics.cpp and
/// the others), so a longer one plays in slow motion.
constexpr f64 kSimulating = 0.032;
constexpr f64 kUnseen = 1.0 / 20.0;
/// While work that this loop carries on is under way and no frame is presented,
/// which is what holds the loop otherwise.
constexpr f64 kUnseenBusy = 0.001;

/// How long after the last input the user still counts as working. Longer when
/// nothing plays: that rate is low enough to see a panel's easing step.
constexpr f64 kWorkingPlaying = 0.5;
constexpr f64 kWorkingStill = 1.0;

/// The share of the processor a software frame may keep busy.
constexpr f64 kShare = 0.5;

constexpr f64 kWindow = 1.0;    ///< Seconds of frames a measurement is made over.
constexpr f64 kOddFrame = 0.25; ///< A frame this long loaded something: not what one costs.

f64 AutomaticInterval(const FrameSituation& now, f64 frameCost, u32 cores) {
    if (now.sinceInput < (now.playing ? kWorkingPlaying : kWorkingStill))
        return now.software ? kMost60 : 0.0;
    if (!now.playing || !now.focused)
        return now.software ? kSlowest : kMost30;
    if (!now.software)
        return 0.0;
    return std::clamp(frameCost / (kShare * cores), kMost30, kSlowest);
}

} // namespace

const char* FrameRateKey(FrameRate rate) {
    switch (rate) {
    case FrameRate::Screen:
        return "screen";
    case FrameRate::Most60:
        return "60";
    case FrameRate::Most30:
        return "30";
    case FrameRate::Automatic:
        break;
    }
    return "auto";
}

std::optional<FrameRate> FrameRateFromKey(std::string_view key) {
    for (const FrameRate rate : kFrameRates)
        if (key == FrameRateKey(rate))
            return rate;
    return std::nullopt;
}

f64 FrameInterval(const FrameSituation& now, FrameRate rate, f64 frameCost, u32 cores) {
    if (now.busy)
        return now.shown ? 0.0 : kUnseenBusy;
    if (!now.shown)
        return kUnseen;
    if (rate == FrameRate::Screen)
        return 0.0;
    f64 interval = AutomaticInterval(now, frameCost, std::max(cores, 1u));
    if (rate == FrameRate::Most60)
        interval = std::max(interval, kMost60);
    if (rate == FrameRate::Most30)
        interval = std::max(interval, kMost30);
    return now.playing && now.simulating ? std::min(interval, kSimulating) : interval;
}

FramePacer::FramePacer(u32 cores) : cores_(std::max(cores, 1u)) {}

f64 FramePacer::Left(f64 now, const FrameSituation& situation) const {
    return begun_ + FrameInterval(situation, rate_, cost_, cores_) - now;
}

void FramePacer::Begin(f64 now, f64 cpu, const FrameSituation& situation) {
    Measure(now, cpu);
    ordinary_ = situation.shown && !situation.busy;

    // From when it was due, so that waking a little late each time does not add
    // up to a lower rate; from now when it is early or later than that.
    const f64 interval = FrameInterval(situation, rate_, cost_, cores_);
    const f64 late = now - (begun_ + interval);
    begun_ = late >= 0.0 && late < interval * 0.25 ? now - late : now;
}

void FramePacer::Measure(f64 now, f64 cpu) {
    const bool counts = ordinary_ && now - last_ < kOddFrame;
    last_ = now;
    if (counts) {
        ++windowFrames_;
        if (now - windowStart_ < kWindow)
            return;
        const f64 cost = (cpu - windowCpu_) / windowFrames_;
        // Lower at once: the first seconds after a load cost more than the rest.
        cost_ = cost_ > 0.0 ? std::min(cost, (cost_ + cost) * 0.5) : cost;
    }
    windowStart_ = now;
    windowCpu_ = cpu;
    windowFrames_ = 0;
}

#if defined(_WIN32)

f64 ProcessCpuSeconds() {
    FILETIME created, exited, kernel, user;
    if (!::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user))
        return 0.0;
    const auto seconds = [](const FILETIME& t) {
        return static_cast<f64>((static_cast<u64>(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 1.0e-7;
    };
    return seconds(kernel) + seconds(user);
}

u32 ProcessCores() {
    DWORD_PTR process = 0;
    DWORD_PTR system = 0;
    ::GetProcessAffinityMask(::GetCurrentProcess(), &process, &system);
    return std::max(static_cast<u32>(std::popcount(static_cast<u64>(process))), 1u);
}

#else

f64 ProcessCpuSeconds() {
    return static_cast<f64>(std::clock()) / CLOCKS_PER_SEC;
}

u32 ProcessCores() {
    return std::max(std::thread::hardware_concurrency(), 1u);
}

#endif

} // namespace whiteout::flakes
