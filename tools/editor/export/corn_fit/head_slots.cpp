// A head that lives and dies and turns about the effect's z, as a few slots
// its children ride (D§12.3): the HD Necropolis's spirits, the Book of
// Summoning's ghosts, the Shade's wisps.

#include "bake.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace whiteout::flakes::corn_fit {

namespace {

/// A whole turn, radians; a head turns where most of its sampled lives sweep
/// a twelfth of one or more about the effect's z (as `corn_dag` tells an
/// orbit).
constexpr f64 kTurn = 2.0 * std::numbers::pi;
constexpr f64 kSlotSweep = kTurn / 12.0;
/// The lives sampled for its count and its turn.
constexpr u32 kSlotSample = 16;
/// A place this near the effect's z, of a unit, turns about nothing.
constexpr f64 kNearAxis = 1e-3;
/// Past `kBakeMost` alive at once, the slots lay the rest's share, up to
/// this many times as many.
constexpr f64 kMostPerSlot = 2.0;

/// How far @p path turns about the effect's z, radians, over its steps off
/// the axis (a ring that grows from it turns once it has left).
f64 SweepOf(const std::vector<corn_dag::Lanes>& path) {
    f64 turned = 0.0;
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        if (std::hypot(path[k][0], path[k][1]) < kNearAxis ||
            std::hypot(path[k + 1][0], path[k + 1][1]) < kNearAxis)
            continue;
        turned += std::remainder(
            std::atan2(path[k + 1][1], path[k + 1][0]) - std::atan2(path[k][1], path[k][0]), kTurn);
    }
    return std::abs(turned);
}

} // namespace

std::optional<BakePlan> PlanSlots(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, f64 speed, std::string* why) {
    const auto refuse = [&](std::string reason) -> std::optional<BakePlan> {
        if (why != nullptr)
            *why = std::move(reason);
        return std::nullopt;
    };
    if (layer.Drawn() || corn_dag::Immortal(model, layer))
        return refuse("it draws, or never dies");
    const SpawnReading spawn = ReadSpawn(model, layer);
    if (!spawn.steady || !(spawn.rate > 0.0) || spawn.stops > 0.0)
        return refuse("it is not born at a steady rate");
    // Its lives read from their births on, each on its own fields, leniently:
    // what its kicks hand as places, how long it lives, how far it turns.
    std::vector<std::string> own;
    for (const corn_read::Field& f : layer.fields)
        if (f.name.rfind("self.", 0) != 0)
            own.push_back(f.name);
    const corn_dag::BakeReading wide =
        corn_dag::ReadSlots(model, layer, kSlotSample, own, 0.0, 0.0, 1.0, 0.0, kProbeSeed, true);
    if (!wide.why.empty())
        return refuse(wide.why);
    std::vector<std::string> places;
    for (const corn_dag::BakeReading::Particle& life : wide.particles)
        for (const auto& [event, field] : life.handsAt)
            if (std::find(places.begin(), places.end(), field) == places.end())
                places.push_back(field);
    if (places.size() != 1)
        return refuse("it hands no one place");
    const std::size_t at = static_cast<std::size_t>(
        std::find(wide.fields.begin(), wide.fields.end(), places.front()) - wide.fields.begin());
    if (at >= wide.fields.size() || wide.unbaked[at] != 0)
        return refuse("its place is not read");
    // Every event it kicks is kicked as it lives: a kick at its birth or its
    // death alone rides no slot.
    const std::size_t index = static_cast<std::size_t>(&layer - model.layers.data());
    for (const corn_read::EventSlot& slot : model.eventSlots) {
        if (slot.parentLayer != static_cast<i32>(index))
            continue;
        const std::string kick = slot.name.rfind("__e_", 0) == 0 ? slot.name.substr(4) : slot.name;
        for (const corn_dag::BakeReading::Particle& life : wide.particles)
            if (const auto it = life.kicks.find(kick); it == life.kicks.end() || !(it->second > 0))
                return refuse("it kicks " + kick + " other than as it lives");
    }
    // Most of its lives turn a twelfth of a turn or more about the z.
    f64 lived = 0.0;
    std::vector<f64> sweeps;
    for (const corn_dag::BakeReading::Particle& life : wide.particles) {
        lived += static_cast<f64>(std::max<u32>(life.loops[at], 1)) * wide.step;
        sweeps.push_back(life.loops[at] == 0 ? 0.0 : SweepOf(life.values[at]));
    }
    std::nth_element(sweeps.begin(), sweeps.begin() + sweeps.size() / 2, sweeps.end());
    if (sweeps.empty() || sweeps[sweeps.size() / 2] < kSlotSweep)
        return refuse("it does not turn about the effect's z");
    // As many as live at once, its rate times its mean life, to `kBakeMost`;
    // each lays its share of their kicks.
    const f64 alive = spawn.rate * lived / static_cast<f64>(wide.particles.size());
    if (alive > kMostPerSlot * kBakeMost)
        return refuse(std::to_string(static_cast<u32>(std::lround(alive))) + " live at once");
    const u32 count = std::clamp<u32>(static_cast<u32>(std::lround(alive)), 1, kBakeMost);
    BakePlan plan;
    plan.kept = count;
    plan.alive = alive;
    plan.late = spawn.squirts.empty() ? spawn.delay : spawn.squirts.front().first;
    plan.share = spawn.share;
    plan.places = places;
    plan.reading = corn_dag::ReadSlots(model, layer, count, places, 1.0 / spawn.rate, plan.late,
                                       plan.share, speed, kProbeSeed);
    if (!plan.reading.why.empty())
        return refuse(plan.reading.why);
    // What its kicks hand, the mean over the sampled lives: its riders take
    // one look, not a slot's draws.
    std::unordered_map<std::string, std::unordered_map<std::string, corn_dag::Value>> handed;
    for (const corn_dag::BakeReading::Particle& life : wide.particles)
        for (const auto& [event, elements] : life.hands)
            for (const auto& [element, value] : elements) {
                corn_dag::Value& sum = handed[event][element];
                sum.width = value.width;
                for (std::size_t l = 0; l < sum.v.size(); ++l)
                    sum.v[l] += value.v[l] / static_cast<f64>(wide.particles.size());
            }
    const f64 each = alive / static_cast<f64>(count);
    for (corn_dag::BakeReading::Particle& slot : plan.reading.particles) {
        for (auto* kicks : {&slot.kicks, &slot.movingKicks})
            for (auto& [event, rate] : *kicks)
                rate *= each;
        slot.hands = handed;
    }
    plan.worldAxes = plan.reading.followsEmitter && KeepsWorldAxes(model, layer, plan.places);
    plan.carrier = true;
    plan.slots = true;
    return plan;
}

} // namespace whiteout::flakes::corn_fit
