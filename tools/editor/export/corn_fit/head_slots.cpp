// A head that lives and dies and turns about the effect's z, as a few slots
// its children ride (D§12.3): the HD Necropolis's spirits, the Book of
// Summoning's ghosts, the Shade's wisps. One that draws is its slots' quads
// (the Necropolis's falling stars), and one that goes one way every life
// needs no turn (Starfall's star).

#include "bake.h"

#include "team_colour.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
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
/// Lives go one way where each keeps within this share of the first's span
/// of it, step by step (as `ReadHeadPath` tells a head's).
constexpr f64 kSameWay = 0.01;
/// A place that ends its loop further from its start than this many of its
/// longest steps flies back there.
constexpr f64 kFlybackSteps = 2.0;
/// A slot's loop goes through lives until it is this many seconds long, and
/// through `kMostLoopLives` at most; `kMostSamples` lives are read for all.
constexpr f64 kSlotLoop = 4.0;
constexpr u32 kMostLoopLives = 8;
constexpr u32 kMostSamples = 32;
/// A way circles the z where its distance from it keeps within this share of
/// its mean (what is thrown about sweeps an angle too, and goes off).
constexpr f64 kSteadyArm = 0.25;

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

/// @p path keeps its distance from the effect's z: it circles it.
bool Circles(const std::vector<corn_dag::Lanes>& path) {
    f64 least = corn_dag::kHuge, most = 0.0, sum = 0.0;
    for (const corn_dag::Lanes& place : path) {
        const f64 arm = std::hypot(place[0], place[1]);
        least = std::min(least, arm);
        most = std::max(most, arm);
        sum += arm;
    }
    return !path.empty() && most - least <= kSteadyArm * sum / static_cast<f64>(path.size());
}

f64 Apart(const corn_dag::Lanes& a, const corn_dag::Lanes& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

/// Every life of @p lives goes the first's way: its place, field @p at, step
/// by step within `kSameWay` of that way's span, which is not nothing.
bool OneWay(const std::vector<corn_dag::BakeReading::Particle>& lives, std::size_t at) {
    const std::vector<corn_dag::Lanes>& first = lives.front().values[at];
    f64 span = 0.0;
    for (const corn_dag::Lanes& place : first)
        span = std::max(span, Apart(place, first.front()));
    if (lives.front().loops[at] == 0 || !(span > kNearAxis))
        return false;
    for (const corn_dag::BakeReading::Particle& life : lives) {
        if (life.values[at].size() != first.size())
            return false;
        for (std::size_t k = 0; k < first.size(); ++k)
            if (Apart(life.values[at][k], first[k]) > kSameWay * span)
                return false;
    }
    return true;
}

/// @p reading's lives, @p count times @p lives of them, as @p count slots that
/// go through @p lives each, one after another: the sample `i + j * count` is
/// slot i's j-th. Each field's loop is then as many lives long; a slot keeps
/// its own first birth's frame, and kicks their mean. False, and nothing
/// changed, where the lives are not all as long.
bool JoinLives(corn_dag::BakeReading& reading, u32 count, u32 lives) {
    using Particle = corn_dag::BakeReading::Particle;
    std::vector<Particle>& all = reading.particles;
    if (lives < 2 || all.size() != static_cast<std::size_t>(count) * lives)
        return false;
    const auto framesOf = [](const Particle& life) {
        return *std::max_element(life.loops.begin(), life.loops.end());
    };
    const u32 frames = framesOf(all.front());
    for (const Particle& life : all)
        if (frames == 0 || framesOf(life) != frames || life.reborn < 0)
            return false;
    std::vector<Particle> joined;
    for (u32 i = 0; i < count; ++i) {
        Particle slot = all[i];
        const u32 born = static_cast<u32>(slot.reborn) % frames;
        for (std::size_t f = 0; f < slot.loops.size(); ++f) {
            bool still = true;
            for (u32 j = 0; j < lives; ++j)
                still = still && all[i + j * count].loops[f] == 0;
            if (still)
                continue;
            slot.loops[f] = frames * lives;
            slot.values[f].clear();
            for (u32 m = 0; m < frames * lives; ++m) {
                const u32 since = (m + frames * lives - born) % (frames * lives);
                const Particle& life = all[i + (since / frames) * count];
                const u32 from = static_cast<u32>(life.reborn) % frames;
                slot.values[f].push_back(life.loops[f] == 0
                                             ? life.values[f].front()
                                             : life.values[f][(from + since % frames) % frames]);
            }
        }
        for (auto kicks : {&Particle::kicks, &Particle::movingKicks}) {
            for (auto& [event, rate] : slot.*kicks) {
                rate = 0.0;
                for (u32 j = 0; j < lives; ++j)
                    if (const auto it = (all[i + j * count].*kicks).find(event);
                        it != (all[i + j * count].*kicks).end())
                        rate += it->second / static_cast<f64>(lives);
            }
        }
        joined.push_back(std::move(slot));
    }
    all = std::move(joined);
    return true;
}

/// The team's colour reaches one of @p fields of @p layer: a life of it read
/// under two teams is not the same.
bool TeamReaches(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                 const std::vector<std::string>& fields) {
    // Two readings differ past this.
    constexpr f64 kTeamReaches = 1e-6;
    const std::size_t index = static_cast<std::size_t>(&layer - model.layers.data());
    const auto readAs = [&](const std::array<f32, 4>& team) {
        corn_read::EffectModel copy = model;
        for (corn_read::Attribute& attribute : copy.attributes)
            if (attribute.name == "Game.TeamColor")
                attribute.value = team;
        return corn_dag::ReadSlots(copy, copy.layers[index], 1, fields, 0.0);
    };
    const corn_dag::BakeReading white = readAs(kTeamWhite), blue = readAs(kPlayerTwo);
    if (white.particles.size() != 1 || blue.particles.size() != 1)
        return true;
    for (std::size_t f = 0; f < fields.size(); ++f) {
        const auto &w = white.particles[0].values[f], &b = blue.particles[0].values[f];
        if (w.size() != b.size())
            return true;
        for (std::size_t k = 0; k < w.size(); ++k)
            for (std::size_t l = 0; l < w[k].size(); ++l)
                if (std::abs(w[k][l] - b[k][l]) > kTeamReaches)
                    return true;
    }
    return false;
}

} // namespace

std::vector<std::string> QuadFields(const corn_read::EffectModel& model,
                                    const corn_read::Layer& layer) {
    std::vector<std::string> fields;
    for (const corn_read::Renderer& renderer : layer.renderers) {
        if (!renderer.enabled)
            continue;
        const DrawnFields drawn = DrawnBy(renderer);
        const bool axial = renderer.billboardMode == corn_read::kBillboardAxisQuad ||
                           renderer.billboardMode == corn_read::kBillboardAxisSpheroid;
        const bool plane = renderer.billboardMode == corn_read::kBillboardPlaneAligned;
        if (renderer.cls != corn_read::RendererClass::Billboard ||
            renderer.billboardMode == corn_read::kBillboardAxisCapsule ||
            renderer.billboardMode > corn_read::kBillboardPlaneAligned ||
            ((axial || plane) && drawn.axis0.empty()) || (plane && drawn.axis1.empty()))
            return {};
        for (const std::string* field : {&drawn.position, &drawn.size, &drawn.color,
                                         &drawn.rotation, &drawn.cell, &drawn.axis0, &drawn.axis1})
            if (!field->empty() && std::find(fields.begin(), fields.end(), *field) == fields.end())
                fields.push_back(*field);
    }
    for (const corn_read::Attribute& attribute : model.attributes)
        if (attribute.name == "Game.TeamColor" && TeamReaches(model, layer, fields))
            return {};
    return fields;
}

cross::Sc2Loop<f32> SlotLays(const corn_dag::BakeReading& reading,
                             const corn_dag::BakeReading::Particle& slot, std::size_t column,
                             u32 lives) {
    cross::Sc2Loop<f32> lays;
    const u32 frames = column < slot.loops.size() ? slot.loops[column] : 0;
    if (slot.reborn < 0 || lives == 0 || frames < 2 * lives || frames % lives != 0)
        return lays;
    const std::vector<corn_dag::Lanes>& path = slot.values[column];
    // A life every so many frames, the first born at `reborn`.
    const u32 life = frames / lives, first = static_cast<u32>(slot.reborn) % life;
    const auto bornAt = [&](u32 frame) { return frame % life == first; };
    f64 longest = 0.0;
    for (u32 k = 0; k < frames; ++k)
        if (!bornAt((k + 1) % frames))
            longest = std::max(longest, Apart(path[(k + 1) % frames], path[k]));
    // The bone flies back over the step up to a birth, and a frame that ends
    // within the step after it sweeps from there still.
    std::vector<f32> keys(frames, 1.0f);
    bool flies = false;
    for (u32 k = 0; k < frames; ++k) {
        const u32 died = (k + frames - 1) % frames;
        if (bornAt(k) && Apart(path[k], path[died]) > kFlybackSteps * longest) {
            keys[died] = keys[k] = 0.0f;
            flies = true;
        }
    }
    if (!flies)
        return lays;
    lays.period = static_cast<f32>(static_cast<f64>(frames) * reading.step);
    lays.keys = std::move(keys);
    return lays;
}

void SaySlots(const BakePlan& plan, const std::string& loops, bool flies,
              const std::function<void(std::string)>& ledger) {
    char alive[96];
    std::snprintf(alive, sizeof alive,
                  " slot(s) for the %.1f the source keeps alive, each laying %.2f of a head's",
                  plan.alive, plan.alive / std::max(1u, plan.kept));
    char reborn[160] = "each a head born again where it dies, ";
    if (plan.cycle > 0.0)
        std::snprintf(reborn, sizeof reborn,
                      "all born again every %.2f s, each dead from its death to then and laying "
                      "nothing, ",
                      plan.cycle);
    ledger(std::string("lifetime: lives and dies") + (plan.carrier ? ", drawing nothing," : "") +
           (plan.turns ? " and turns about the effect's z: " : " and goes one way every life: ") +
           std::to_string(plan.kept) + alive + "; " + reborn +
           (plan.loopLives > 1
                ? "through " + std::to_string(plan.loopLives) + " lives of its own draws, "
                : std::string()) +
           "keyed as " +
           (plan.carrier ? "bones" : "quads on bones") +
           " its riders ride in the world, over global loops of " + loops + " (D§12.3)");
    ledger(plan.turns ? "frame: StarCraft II's trail link would lay its children in its spinning "
                        "bone's space, unturned: the slots' riders take its place"
                      : "spawn timing: StarCraft II's trail link would lay what a step births in "
                        "one place: the slots' riders are swept along its way");
    ledger("spawn timing: its heads' births and the effect's stop: each slot lives on its "
           "loop, the source's heads born one by one and living on past the stop are lost");
    if (flies)
        ledger("spawn timing: a slot's riders lay nothing over the two steps its bone flies "
               "back to its birth in");
}

std::optional<BakePlan> PlanSlots(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, f64 speed, std::string* why) {
    const auto refuse = [&](std::string reason) -> std::optional<BakePlan> {
        if (why != nullptr)
            *why = std::move(reason);
        return std::nullopt;
    };
    if (corn_dag::Immortal(model, layer))
        return refuse("it never dies");
    // One that draws is its slots' quads, where the bake draws them.
    const std::vector<std::string> quads =
        layer.Drawn() ? QuadFields(model, layer) : std::vector<std::string>{};
    if (layer.Drawn() && quads.empty())
        return refuse("it draws other than as quads the bake draws");
    const SpawnReading spawn = ReadSpawn(model, layer);
    // Born at a steady rate, its slots on loops; or once, all together, each
    // slot one life keyed per clip from then (`LiveHeads`).
    const bool timed = spawn.steady && !(spawn.rate > 0.0) && spawn.burst > 0 &&
                       spawn.period <= 0.0 && spawn.squirts.size() <= 1;
    if (!timed && (!spawn.steady || !(spawn.rate > 0.0) || spawn.stops > 0.0))
        return refuse("it is born neither at a steady rate nor once");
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
    // What it draws with is read too, and its trail leaves where it draws.
    for (const std::string& quad : quads) {
        const auto read = std::find(wide.fields.begin(), wide.fields.end(), quad);
        if (read == wide.fields.end() || wide.unbaked[read - wide.fields.begin()] != 0)
            return refuse("its " + quad + " is not read");
    }
    if (!quads.empty() && std::find(quads.begin(), quads.end(), places.front()) == quads.end())
        return refuse("it hands a place it does not draw at");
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
    // Most of its lives turn a twelfth of a turn or more about the z, or
    // every one goes one way: slots then keep all but when each is born. A
    // head that draws, or is born once, must circle the z as it turns: what
    // is thrown about turns too, and each of those goes its own way.
    const bool circling = !quads.empty() || timed;
    f64 lived = 0.0;
    std::vector<f64> sweeps;
    for (const corn_dag::BakeReading::Particle& life : wide.particles) {
        lived += static_cast<f64>(std::max<u32>(life.loops[at], 1)) * wide.step;
        sweeps.push_back(life.loops[at] == 0 || (circling && !Circles(life.values[at]))
                             ? 0.0
                             : SweepOf(life.values[at]));
    }
    if (sweeps.empty())
        return refuse("no life of it is read");
    lived /= static_cast<f64>(wide.particles.size());
    if (lived * kFramesPerSecond < kFewestTrailSteps)
        return refuse("it lives under three steps");
    std::nth_element(sweeps.begin(), sweeps.begin() + sweeps.size() / 2, sweeps.end());
    const bool turns = sweeps[sweeps.size() / 2] >= kSlotSweep;
    if (!turns && !OneWay(wide.particles, at))
        return refuse(circling ? "it does not circle the effect's z, nor go one way every life"
                               : "it does not turn about the effect's z, nor go one way every "
                                 "life");
    // As many as live at once, its rate times its mean life, to `kBakeMost`;
    // each lays its share of their kicks. Lives that go one way are kept each.
    // Those born together that go one way share a bone.
    const f64 alive = timed ? static_cast<f64>(spawn.burst) : spawn.rate * lived;
    if (!timed && alive > (turns ? kMostPerSlot : 1.0) * kBakeMost)
        return refuse(std::to_string(static_cast<u32>(std::lround(alive))) + " live at once");
    const u32 count = timed && !turns
                          ? 1
                          : std::clamp<u32>(static_cast<u32>(std::lround(alive)), 1, kBakeMost);
    BakePlan plan;
    plan.kept = count;
    plan.alive = alive;
    plan.late = spawn.squirts.empty() ? spawn.delay : spawn.squirts.front().first;
    plan.share = spawn.share;
    // A head that draws hands its quads' places, as a bake does.
    if (quads.empty())
        plan.places = places;
    plan.turns = turns;
    plan.timed = timed;
    // Born a birth apart; fewer slots than live, evenly over a life.
    const f64 gap = timed ? 0.0 : alive > kBakeMost ? lived / count : 1.0 / spawn.rate;
    // A looping slot that turns goes through several lives, each on draws of
    // its own, where one is short: the source draws every head anew.
    const u32 lives = timed || !turns
                          ? 1
                          : std::clamp<u32>(static_cast<u32>(std::ceil(kSlotLoop / lived)), 1,
                                            std::min(kMostLoopLives, kMostSamples / count));
    plan.reading = corn_dag::ReadSlots(model, layer, count * lives,
                                       quads.empty() ? places : quads, gap, plan.late, plan.share,
                                       speed, kProbeSeed);
    if (!plan.reading.why.empty())
        return refuse(plan.reading.why);
    if (JoinLives(plan.reading, count, lives))
        plan.loopLives = lives;
    else
        plan.reading.particles.resize(
            std::min<std::size_t>(plan.reading.particles.size(), count));
    // Born together again every so often: each slot one life a cycle on its
    // loop, not one life keyed per clip.
    if (timed && quads.empty() && CycleSlots(plan, RebornEvery(model, layer)))
        plan.timed = false;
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
    plan.worldAxes = plan.reading.followsEmitter && KeepsWorldAxes(model, layer, places);
    plan.carrier = quads.empty();
    plan.slots = true;
    return plan;
}

} // namespace whiteout::flakes::corn_fit
