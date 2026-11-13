#pragma once

// ============================================================================
// The Effects stage's clock (EDIT_MODE_EFFECTS_DESIGN.md §3.9; PLAN §1.1 item
// 4): fixed steps of whole milliseconds, because `SceneManager::Update` and
// `Actor::Advance` round to them and particles take an f32 — a step of 1/60 s
// would let animation time drift from particle time. Step n of a second lasts
// `floor((n + 1) · 1000 / rate) − floor(n · 1000 / rate)` ms, so 60 steps at
// 60 Hz are exactly 1000 ms (16, 17, 17, …) and the same time is always the
// same picture: a replay to t is a restart plus the steps that reach t.
//
// Device-free: it answers how many steps of which lengths; the stage runs them.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {

/// The Tick ▾ rates, in steps a second.
inline constexpr u32 kEffectTickRates[] = {30, 60, 120};
/// Steps one frame may take, so a stall does not spiral.
inline constexpr u32 kMaxStepsPerFrame = 8;

/// The length in milliseconds of step @p index (from the restart) at @p rate.
i32 EffectStepMs(u32 rate, u64 index);

/// The time step @p count ends at, from the restart.
i64 EffectTimeAfter(u32 rate, u64 count);

/// How many steps from the restart it takes to reach @p ms (the first step
/// whose end is at or past it).
u64 EffectStepsTo(u32 rate, i64 ms);

class EffectClock {
public:
    void SetRate(u32 rate);
    u32 Rate() const {
        return rate_;
    }
    /// ¼×, ½×, 1×, 2×: wall time is scaled before it is cut into steps.
    void SetSpeed(f32 speed) {
        speed_ = speed;
    }
    f32 Speed() const {
        return speed_;
    }
    void SetPlaying(bool playing);
    bool Playing() const {
        return playing_;
    }

    /// The steps @p realDt seconds of wall time owe while playing, appended to
    /// @p steps as their lengths and taken: at most kMaxStepsPerFrame, and a
    /// frame that owed more drops the rest.
    void Owe(f32 realDt, std::vector<i32>& steps);
    /// One step, taken (Step while paused). Its length.
    i32 Step();
    /// Back to time 0 (a restart or a replay's start).
    void Restart();
    /// The lengths of the first @p count steps, the clock left after them: what
    /// a replay to step @p count advances.
    std::vector<i32> ReplayTo(u64 count);

    u64 Steps() const {
        return steps_;
    }
    i64 TimeMs() const {
        return EffectTimeAfter(rate_, steps_);
    }

private:
    u32 rate_ = 60;
    f32 speed_ = 1.0f;
    bool playing_ = true;
    u64 steps_ = 0;
    /// Wall time owed and not yet a whole step, in milliseconds.
    f64 carryMs_ = 0.0;
};

} // namespace whiteout::flakes::edit
