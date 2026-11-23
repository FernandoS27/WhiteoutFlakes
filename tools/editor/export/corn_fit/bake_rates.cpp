// A drawn layer no record carries, born at a steady rate, baked birth by
// birth (D§12.4): as many quads on bones as are born over one loop, each a
// sampled life from its own birth there and nothing until it comes round
// again. Rejuvenation's glows, which swing out from their target and back as
// they turn about it, a way no law of motion draws.

#include "effect_draft.h"

#include "bake.h"
#include "spawn_read.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// The most quads a layer born at a rate is baked as.
constexpr u32 kRatesMost = 32;
/// The steps a quad stands dead between two lives, at the least: one where it
/// died, as it fades, and one where it is born next.
constexpr std::size_t kDeadSteps = 2;
/// A count within this of a whole number is that number.
constexpr f64 kCountSlack = 1e-6;

/// The steps the life @p slot holds runs: its longest stream's (0: none
/// moves).
std::size_t LifeSteps(const corn_dag::BakeReading::Particle& slot) {
    u32 steps = 0;
    for (const u32 loop : slot.loops)
        steps = std::max(steps, loop);
    return steps;
}

/// @p life, one field's values a step from its birth over @p steps of them,
/// on a loop of @p loop steps from step @p born. Dead past its life: nothing
/// where @p gone (a size, a colour); else where it died for a step and then
/// where it is born next, so the quad moves there unseen.
std::vector<corn_dag::Lanes> OnLoop(const std::vector<corn_dag::Lanes>& life, std::size_t steps,
                                    std::size_t loop, std::size_t born, bool gone) {
    // A stream that holds still is one value.
    const auto alive = [&](std::size_t age) { return life[std::min(age, life.size() - 1)]; };
    std::vector<corn_dag::Lanes> out(loop);
    for (std::size_t m = 0; m < loop; ++m) {
        const std::size_t age = (m + loop - born) % loop;
        if (age < steps)
            out[m] = alive(age);
        else if (!gone)
            out[m] = alive(age == steps ? steps - 1 : 0);
    }
    return out;
}

/// A renderer of @p layer draws an atlas cell that changes over a life of
/// @p reading (its field among @p quads): a walk, where a quad draws one.
bool CellWalks(const corn_read::Layer& layer, const std::vector<std::string>& quads,
               const corn_dag::BakeReading& reading) {
    for (const corn_read::Renderer& renderer : layer.renderers) {
        if (!renderer.enabled || !renderer.atlas)
            continue;
        const auto field = std::find(quads.begin(), quads.end(), DrawnBy(renderer).cell);
        if (field == quads.end())
            continue;
        const std::size_t f = static_cast<std::size_t>(field - quads.begin());
        for (const corn_dag::BakeReading::Particle& slot : reading.particles)
            for (const corn_dag::Lanes& cell : slot.values[f])
                if (std::floor(std::abs(cell[0])) !=
                    std::floor(std::abs(slot.values[f].front()[0])))
                    return true;
    }
    return false;
}

} // namespace

std::optional<BakePlan> PlanRates(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, std::string* why) {
    const auto refuse = [&](std::string reason) -> std::optional<BakePlan> {
        if (why != nullptr)
            *why = std::move(reason);
        return std::nullopt;
    };
    if (!layer.Drawn() || corn_dag::Immortal(model, layer))
        return refuse("it draws nothing, or never dies");
    const std::vector<std::string> quads = QuadFields(model, layer);
    if (quads.empty())
        return refuse("it draws other than as quads the bake draws");
    const SpawnReading spawn = ReadSpawn(model, layer);
    if (!spawn.steady || !(spawn.rate > 0.0) || spawn.burst > 0 || spawn.stops > 0.0)
        return refuse("it is not born at a steady rate that goes on");
    // A quad keys its lives from one place, and carries no rider.
    if (!corn_dag::HandedDown(model, layer).at.empty())
        return refuse("its spawner hands each birth a place");
    const i32 index = static_cast<i32>(&layer - model.layers.data());
    for (const corn_read::EventSlot& slot : model.eventSlots)
        if (slot.parentLayer == index)
            return refuse("it spawns others");
    BakePlan plan;
    plan.late = spawn.delay;
    plan.share = spawn.share;
    plan.rated = spawn.rate;
    // The loop: the longest sampled life and its dead steps fit in it, and it
    // is as many births long as it has quads, so they are born at the rate.
    const corn_dag::BakeReading sampled = corn_dag::ReadSlots(
        model, layer, kRatesMost, quads, 0.0, plan.late, plan.share, 0.0, kProbeSeed);
    if (!sampled.why.empty())
        return refuse(sampled.why);
    if (CellWalks(layer, quads, sampled))
        return refuse("its atlas cell changes over its life");
    std::size_t longest = 0, lived = 0;
    for (const corn_dag::BakeReading::Particle& slot : sampled.particles) {
        if (LifeSteps(slot) == 0)
            return refuse("nothing of it changes over its life");
        longest = std::max(longest, LifeSteps(slot));
        lived += LifeSteps(slot);
    }
    const f64 bornAStep = spawn.rate * sampled.step;
    const f64 born = std::ceil(bornAStep * static_cast<f64>(longest + kDeadSteps) - kCountSlack);
    if (sampled.particles.empty() || born > static_cast<f64>(sampled.particles.size()))
        return refuse(std::to_string(std::llround(born)) + " are born over a loop of its lives");
    plan.alive = bornAStep * static_cast<f64>(lived) / static_cast<f64>(sampled.particles.size());
    plan.kept = std::max<u32>(1, static_cast<u32>(born));
    const std::size_t loop =
        std::max(longest + kDeadSteps, static_cast<std::size_t>(std::llround(plan.kept / bornAStep)));
    // Read again a birth apart, each from when its turn on the loop comes:
    // what reads the effect's clock is then in step from one quad to the next.
    const f64 gap = static_cast<f64>(loop) * sampled.step / static_cast<f64>(plan.kept);
    plan.reading = corn_dag::ReadSlots(model, layer, plan.kept, quads, gap, plan.late, plan.share,
                                       0.0, kProbeSeed);
    if (!plan.reading.why.empty())
        return refuse(plan.reading.why);
    std::vector<corn_dag::BakeReading::Particle>& slots = plan.reading.particles;
    for (const corn_dag::BakeReading::Particle& slot : slots)
        if (LifeSteps(slot) == 0 || LifeSteps(slot) + kDeadSteps > loop)
            return refuse("its lives change with when they are born");
    // The step each is born on, as `ReadSlots` counts it, from the first's.
    const auto bornOn = [&](u32 i) {
        return std::llround((plan.late + gap * static_cast<f64>(i)) / plan.reading.step);
    };
    // What a quad is sized and coloured by holds nothing while it is dead.
    std::vector<u8> gone(quads.size(), 0);
    for (const corn_read::Renderer& renderer : layer.renderers) {
        if (!renderer.enabled)
            continue;
        const DrawnFields drawn = DrawnBy(renderer);
        for (std::size_t f = 0; f < quads.size(); ++f)
            if (quads[f] == drawn.size || quads[f] == drawn.color)
                gone[f] = 1;
    }
    for (u32 i = 0; i < plan.kept; ++i) {
        corn_dag::BakeReading::Particle& slot = slots[i];
        const std::size_t steps = LifeSteps(slot);
        const std::size_t bornAt = static_cast<std::size_t>(bornOn(i) - bornOn(0)) % loop;
        for (std::size_t f = 0; f < slot.values.size(); ++f) {
            // A stream that holds still holds through its death too.
            if (slot.loops[f] == 0 && gone[f] == 0)
                continue;
            // A slot's loop starts on the effect's clock; a life at its birth.
            std::vector<corn_dag::Lanes>& values = slot.values[f];
            if (slot.reborn > 0 && values.size() > 1)
                std::rotate(values.begin(),
                            values.begin() + static_cast<std::ptrdiff_t>(
                                                 static_cast<std::size_t>(slot.reborn) %
                                                 values.size()),
                            values.end());
            values = OnLoop(values, steps, loop, bornAt, gone[f] != 0);
            slot.loops[f] = static_cast<u32>(loop);
        }
        slot.reborn = -1;
        slot.intro = false;
    }
    KeepAxes(model, layer, plan);
    return plan;
}

void SayRates(const BakePlan& plan, const std::string& loops,
              const std::function<void(std::string)>& ledger) {
    char line[320];
    std::snprintf(line, sizeof line,
                  "lifetime: lives and dies, born %.1f a second: %u baked as quads on bones for "
                  "the %.1f the source keeps alive, each a sampled life from a birth of its own "
                  "on a global loop of %s, a birth apart (D§12.4)",
                  plan.rated, plan.kept, plan.alive, loops.c_str());
    ledger(line);
    ledger("lifetime: every quad lives its one life again each loop: the source draws each "
           "birth's anew");
    ledger("spawn timing: its births and the effect's stop: the loop plays from the start, so "
           "it shows at its full count at once, and is hidden in the clips the guide has the "
           "effect off in, where the source's live out");
}

void BakeRates(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    std::vector<std::size_t> left;
    for (const std::size_t layerIndex : fx.drawn)
        if (fx.each[layerIndex].layers.empty())
            left.push_back(layerIndex);
    fx.OnEach(left, [&](std::size_t layerIndex) {
        const corn_read::Layer& layer = model.layers[layerIndex];
        const std::optional<BakePlan> plan = PlanRates(model, layer);
        if (!plan)
            return;
        std::vector<const corn_read::Renderer*> billboards;
        for (const corn_read::Renderer& renderer : layer.renderers)
            if (renderer.enabled)
                billboards.push_back(&renderer);
        EffectFit& own = fx.each[layerIndex];
        // What kept a record from carrying it stays said, as why it is baked.
        for (LedgerLine& line : own.ledger)
            if (const std::size_t at = line.what.find(": not carried"); at != std::string::npos)
                line.what =
                    line.what.substr(0, at) + ": no record carries it, baked birth by birth";
        own.layers.push_back(BakeSprites(layer, billboards, *plan, [&](std::string what) {
            own.ledger.push_back({layer.name, std::move(what)});
        }));
    });
}

} // namespace whiteout::flakes::corn_fit
