// Heads born together, and again every so often (D§12.3): the DE Necropolis
// Spirit's ghosts, born every 30 s to circle for 16. Each slot is one life a
// cycle on a loop that long, its riders laying nothing while it is dead,
// rather than one life keyed per clip (`LiveHeads`).

#include "bake.h"

#include "spawn_read.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_fit {

f64 RebornEvery(const corn_read::EffectModel& model, const corn_read::Layer& layer) {
    // Two minutes, a bake's longest loop, in frames.
    constexpr u32 kCycleRead = 3600;
    // Births this many times or more, each gap within so many frames of
    // their mean, the last within so many periods of the reading's end (as
    // `BurstsOf` reads a period).
    constexpr std::size_t kFewestBirths = 3;
    constexpr f64 kPeriodSlackFrames = 1.5;
    constexpr f64 kLastPeriods = 1.5;
    std::string why;
    const std::vector<u32> births = RunningBirths(model, layer, kCycleRead, why);
    std::vector<std::size_t> at;
    for (std::size_t f = 0; f < births.size(); ++f) {
        if (births[f] == 0)
            continue;
        if (!at.empty() && births[f] != births[at.front()])
            return 0.0;
        at.push_back(f);
    }
    if (at.size() < kFewestBirths)
        return 0.0;
    const f64 period =
        static_cast<f64>(at.back() - at.front()) / static_cast<f64>(at.size() - 1);
    for (std::size_t i = 1; i < at.size(); ++i)
        if (std::abs(static_cast<f64>(at[i] - at[i - 1]) - period) > kPeriodSlackFrames)
            return 0.0;
    if (static_cast<f64>(births.size() - at.back()) > kLastPeriods * period)
        return 0.0;
    return period * corn_dag::kFrame;
}

bool CycleSlots(BakePlan& plan, f64 cycle) {
    corn_dag::BakeReading& reading = plan.reading;
    const u32 loop = cycle > 0.0 ? static_cast<u32>(std::lround(cycle / reading.step)) : 0u;
    if (loop == 0 || reading.particles.empty())
        return false;
    // Born where `ReadSlots` bore them: all together, `late` in.
    const u32 born = static_cast<u32>(std::max(0.0, std::round(plan.late / reading.step)));
    std::vector<u32> lives;
    for (const corn_dag::BakeReading::Particle& slot : reading.particles) {
        const u32 life = *std::max_element(slot.loops.begin(), slot.loops.end());
        if (life == 0 || life >= loop)
            return false;
        lives.push_back(life);
    }
    for (corn_dag::BakeReading::Particle& slot : reading.particles) {
        for (std::size_t f = 0; f < slot.loops.size(); ++f) {
            const u32 frames = slot.loops[f];
            if (frames == 0)
                continue;
            // `ReadSlots` keeps the life's frame a from its birth at
            // (a + born) modulo it; the cycle's frame m is m - born from it.
            std::vector<corn_dag::Lanes> values(loop);
            for (u32 m = 0; m < loop; ++m) {
                const u32 age = (m + loop - born % loop) % loop;
                values[m] = slot.values[f][(std::min(age, frames - 1) + born) % frames];
            }
            slot.values[f] = std::move(values);
            slot.loops[f] = loop;
        }
        slot.reborn = static_cast<i32>(born % loop);
    }
    plan.cycle = static_cast<f64>(loop) * reading.step;
    plan.cycleLives = std::move(lives);
    return true;
}

cross::Sc2Loop<f32> CycleLays(const BakePlan& plan, std::size_t slot) {
    cross::Sc2Loop<f32> lays;
    const corn_dag::BakeReading& reading = plan.reading;
    if (slot >= plan.cycleLives.size() || slot >= reading.particles.size() ||
        reading.particles[slot].reborn < 0)
        return lays;
    const u32 loop = static_cast<u32>(std::lround(plan.cycle / reading.step));
    const u32 born = static_cast<u32>(reading.particles[slot].reborn);
    std::vector<f32> keys(loop, 0.0f);
    // Its birth's step is the one its bone flies in.
    for (u32 age = 1; age < plan.cycleLives[slot]; ++age)
        keys[(born + age) % loop] = 1.0f;
    lays.period = static_cast<f32>(plan.cycle);
    lays.keys = std::move(keys);
    return lays;
}

} // namespace whiteout::flakes::corn_fit
