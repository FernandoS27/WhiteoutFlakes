#include "edit/effect_clock.h"

#include <algorithm>

namespace whiteout::flakes::edit {

i64 EffectTimeAfter(u32 rate, u64 count) {
    if (rate == 0)
        return 0;
    return static_cast<i64>(count * 1000u / rate);
}

i32 EffectStepMs(u32 rate, u64 index) {
    return static_cast<i32>(EffectTimeAfter(rate, index + 1) - EffectTimeAfter(rate, index));
}

u64 EffectStepsTo(u32 rate, i64 ms) {
    if (rate == 0 || ms <= 0)
        return 0;
    // The first count whose end time reaches ms: ceil(ms · rate / 1000).
    return (static_cast<u64>(ms) * rate + 999u) / 1000u;
}

void EffectClock::SetRate(u32 rate) {
    if (rate == 0 || rate == rate_)
        return;
    // The time held stays (as near as the new grid allows), so a paused frame
    // does not jump when the rate changes.
    const i64 now = TimeMs();
    rate_ = rate;
    steps_ = EffectStepsTo(rate_, now);
}

void EffectClock::SetPlaying(bool playing) {
    playing_ = playing;
    if (!playing)
        carryMs_ = 0.0;
}

void EffectClock::Owe(f32 realDt, std::vector<i32>& steps) {
    if (!playing_ || !(realDt > 0.0f))
        return;
    carryMs_ += static_cast<f64>(realDt) * static_cast<f64>(speed_) * 1000.0;
    for (u32 taken = 0; taken < kMaxStepsPerFrame; ++taken) {
        const i32 next = EffectStepMs(rate_, steps_);
        if (carryMs_ < static_cast<f64>(next))
            return;
        carryMs_ -= next;
        steps.push_back(next);
        ++steps_;
    }
    // Over the cap: what is left would only grow.
    carryMs_ = std::min(carryMs_, static_cast<f64>(EffectStepMs(rate_, steps_)));
}

i32 EffectClock::Step() {
    const i32 ms = EffectStepMs(rate_, steps_);
    ++steps_;
    return ms;
}

void EffectClock::Restart() {
    steps_ = 0;
    carryMs_ = 0.0;
}

std::vector<i32> EffectClock::ReplayTo(u64 count) {
    std::vector<i32> steps;
    steps.reserve(static_cast<usize>(count));
    for (u64 i = 0; i < count; ++i)
        steps.push_back(EffectStepMs(rate_, i));
    steps_ = count;
    carryMs_ = 0.0;
    return steps;
}

} // namespace whiteout::flakes::edit
