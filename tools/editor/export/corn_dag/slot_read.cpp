// A layer that lives and dies as a few slots (D§12.3): each a birth born
// again where it dies, on the same draws, so a bone keyed over one life
// carries it on a loop.

#include "../corn_dag.h"

#include "births.h"
#include "dag_values.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace whiteout::flakes::corn_dag {

namespace {

/// The most frames one life is stepped: two minutes, a bake's longest loop.
constexpr std::size_t kLongestLife = 3600;
/// A handed Position stands on a field within this of the field's swing, or
/// this of a unit (as `ReadBake` reads it).
constexpr f64 kOnFieldSwing = 1e-3, kOnFieldUnits = 1e-6;

/// How far @p place stands off the step a field took from @p before to
/// @p after: a trail hands a place along it.
f64 OffStep(const Lanes& place, const Lanes& before, const Lanes& after) {
    f64 along = 0.0, length = 0.0;
    for (std::size_t l = 0; l < 3; ++l) {
        along += (place[l] - before[l]) * (after[l] - before[l]);
        length += std::pow(after[l] - before[l], 2.0);
    }
    const f64 s = length > 0.0 ? std::clamp(along / length, 0.0, 1.0) : 0.0;
    f64 miss = 0.0;
    for (std::size_t l = 0; l < 3; ++l)
        miss += std::pow(place[l] - (before[l] + s * (after[l] - before[l])), 2.0);
    return std::sqrt(miss);
}

/// The kicks of one event nearest one field's step: how far off it they
/// stand in all, how many they are, and what they spawn.
struct KicksNear {
    f64 off = 0.0;
    u32 kicks = 0;
    u64 spawns = 0;
};

} // namespace

BakeReading ReadSlots(const corn_read::EffectModel& model, const corn_read::Layer& layer, u32 count,
                      const std::vector<std::string>& fields, f64 gap, f64 born, f64 share,
                      f64 speed, u64 seed, bool lenient) {
    BakeReading out;
    out.fields = fields;
    out.widths.assign(fields.size(), 1);
    out.unbaked.assign(fields.size(), 0);
    if (!layer.evolve) {
        out.why = "it has no step";
        return out;
    }
    std::optional<Evaluator> init;
    if (layer.init)
        init.emplace(model, layer, *layer.init);
    Evaluator evolve(model, layer, *layer.evolve);
    const HandedPlaces handed = HandedDown(model, layer);
    Scene scene;
    scene.calm = true;
    scene.turbulence = true;
    for (const std::string& f : fields)
        out.followsEmitter = out.followsEmitter || (evolve.StoreDepends(f) & kEmitter) != 0;
    const auto bare = [](const std::string& event) {
        return event.rfind("__e_", 0) == 0 ? event.substr(4) : event;
    };
    const std::size_t width = fields.size();
    bool ran = true;
    for (u32 i = 0; i < count; ++i) {
        const std::size_t bornAt = static_cast<std::size_t>(
            std::max(0.0, std::round((born + gap * static_cast<f64>(i)) / out.step)));
        Particle p;
        {
            Scene at = scene;
            at.time = (static_cast<f64>(bornAt) - share) * out.step;
            at.effectAge = std::max(0.0, at.time);
            ran = Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * kSeedStride), p, at,
                        handed, i) &&
                  ran;
        }
        if (!(p.life > 0.0) || !std::isfinite(p.life)) {
            out.why = p.life > 0.0 ? "it never dies" : "its first step ends it";
            out.particles.clear();
            return out;
        }
        Rng rng(seed ^ (kStepSalt + i));
        std::vector<std::vector<Lanes>> series(width);
        BakeReading::Particle slot;
        // Each event's handed Position off each field's step, summed, and each
        // handed element's sum (as `ReadBake`).
        std::unordered_map<std::string, std::vector<f64>> apart;
        std::unordered_map<std::string, std::unordered_map<std::string, std::pair<Value, u32>>>
            sums;
        std::unordered_map<std::string, f64> kicked;
        // Each kick's nearest field, by event: one kicked more than once a
        // step may hand each kick another field's place (`kicksAt`).
        std::unordered_map<std::string, std::unordered_map<std::size_t, KicksNear>> nearest;
        // Its clock advanced before each step; it steps once more on the frame
        // it reaches 1, then dies (`StepSpawner`'s).
        f64 ratio = 0.0;
        for (std::size_t k = 0; k < kLongestLife; ++k) {
            Scene step = scene;
            step.dt = k == 0 ? share * out.step : out.step;
            step.time = step.effectAge = static_cast<f64>(bornAt + k) * out.step;
            ratio = std::min(1.0, ratio + step.dt / p.life);
            std::vector<Lanes> before(width);
            for (std::size_t f = 0; f < width; ++f)
                if (const auto it = p.fields.find(fields[f]); it != p.fields.end())
                    before[f] = it->second.v;
            p.fields["self.lifeRatio"] = Scalar(ratio);
            ran = evolve.Run(p.fields, step, rng) && ran;
            for (const auto& [event, n] : evolve.Kicked())
                kicked[bare(event)] += n;
            for (const Evaluator::Handing& h : evolve.Handed()) {
                const std::string name = bare(h.event);
                for (const auto& [element, value] : h.elements) {
                    auto& [sum, n] = sums[name][element];
                    sum.width = value.width;
                    for (std::size_t l = 0; l < 4; ++l)
                        sum.v[l] += value.v[l];
                    ++n;
                }
                const auto at = h.elements.find("Position");
                if (at == h.elements.end())
                    continue;
                std::vector<f64>& d = apart[name];
                d.resize(width, 0.0);
                std::size_t near = width;
                f64 least = 0.0;
                for (std::size_t f = 0; f < width; ++f) {
                    const auto it = p.fields.find(fields[f]);
                    const bool held = it != p.fields.end();
                    const f64 off =
                        OffStep(at->second.v, before[f], held ? it->second.v : before[f]);
                    d[f] += off;
                    if (held && it->second.width >= 3 && (near == width || off < least)) {
                        near = f;
                        least = off;
                    }
                }
                if (near < width) {
                    KicksNear& kicks = nearest[name][near];
                    kicks.off += least;
                    ++kicks.kicks;
                    kicks.spawns += h.count;
                }
            }
            for (std::size_t f = 0; f < width; ++f) {
                series[f].emplace_back();
                if (const auto it = p.fields.find(fields[f]); it != p.fields.end()) {
                    series[f].back() = it->second.v;
                    out.widths[f] = std::max(out.widths[f], it->second.width);
                }
            }
            if (ratio >= 1.0 || evolve.Killed())
                break;
        }
        const std::size_t frames = series.empty() ? 0 : series.front().size();
        if (frames == 0 || frames >= kLongestLife) {
            out.why = "it lives past two minutes";
            out.particles.clear();
            return out;
        }
        const f64 lived = static_cast<f64>(frames) * out.step;
        for (const auto& [event, n] : kicked)
            slot.kicks[event] = n / lived;
        // Each field over its loop, the life: the loop's frame m is the
        // effect's frame m modulo it, the slot's age (m - bornAt) modulo it.
        slot.loops.assign(width, 0);
        slot.values.assign(width, {});
        slot.orbit.assign(width, 0.0);
        slot.arm.assign(width, {0.0, 0.0});
        slot.intro = true;
        slot.reborn = static_cast<i32>(bornAt % frames);
        std::vector<f64> ranges(width, 0.0);
        for (std::size_t f = 0; f < width; ++f) {
            f64 peak = kPeakFloor;
            for (std::size_t l = 0; l < out.widths[f]; ++l) {
                f64 lo = kHuge, hi = -kHuge;
                for (const Lanes& x : series[f]) {
                    peak = std::max(peak, std::abs(x[l]));
                    lo = std::min(lo, x[l]);
                    hi = std::max(hi, x[l]);
                }
                ranges[f] = std::max(ranges[f], hi - lo);
            }
            if (ranges[f] <= kStillSwing * peak) {
                ranges[f] = 0.0;
                slot.values[f] = {series[f].front()};
                continue;
            }
            slot.loops[f] = static_cast<u32>(frames);
            const std::size_t phase = bornAt % frames;
            for (std::size_t m = 0; m < frames; ++m)
                slot.values[f].push_back(series[f][(m + frames - phase) % frames]);
        }
        for (const auto& [event, d] : apart) {
            std::size_t best = width;
            for (std::size_t f = 0; f < width; ++f)
                if (out.widths[f] >= 3 && (best == width || d[f] < d[best]))
                    best = f;
            const f64 n = std::max<f64>(1.0, static_cast<f64>(sums[event]["Position"].second));
            if (best < width &&
                d[best] / n <= std::max(kOnFieldUnits, kOnFieldSwing * ranges[best]))
                slot.handsAt[event] = fields[best];
        }
        // An event no one field places, each of its kicks on one of several.
        for (const auto& [event, places] : nearest) {
            bool on = slot.handsAt.count(event) == 0 && places.size() > 1;
            for (const auto& [f, kicks] : places)
                on = on && kicks.off / kicks.kicks <=
                               std::max(kOnFieldUnits, kOnFieldSwing * ranges[f]);
            for (const auto& [f, kicks] : places)
                if (on)
                    slot.kicksAt[event][fields[f]] = static_cast<f64>(kicks.spawns) / lived;
        }
        for (const auto& [event, elements] : sums)
            for (const auto& [element, sum] : elements) {
                Value mean = sum.first;
                for (f64& x : mean.v)
                    x /= std::max<f64>(1.0, sum.second);
                slot.hands[event][element] = mean;
            }
        // The same life with the emitter moving at @p speed along x: what it
        // kicks a second (a trail by distance, D§7.4).
        if (speed > 0.0) {
            Particle m;
            Scene moving = scene;
            moving.time = (static_cast<f64>(bornAt) - share) * out.step;
            moving.effectAge = std::max(0.0, moving.time);
            moving.emitter.t = {speed * moving.time, 0.0, 0.0};
            Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * kSeedStride), m, moving,
                  handed, i);
            Rng mrng(seed ^ (kStepSalt + i));
            f64 movingRatio = 0.0;
            for (std::size_t k = 0; k < frames; ++k) {
                moving.dt = k == 0 ? share * out.step : out.step;
                moving.time = moving.effectAge = static_cast<f64>(bornAt + k) * out.step;
                moving.emitter.t = {speed * moving.time, 0.0, 0.0};
                movingRatio = std::min(1.0, movingRatio + moving.dt / m.life);
                m.fields["self.lifeRatio"] = Scalar(movingRatio);
                evolve.Run(m.fields, moving, mrng);
                for (const auto& [event, n] : evolve.Kicked())
                    slot.movingKicks[bare(event)] += n / lived;
            }
        }
        // The effect's stop ends its births; each slot dies with it.
        slot.killedOnStop = true;
        out.particles.push_back(std::move(slot));
    }
    // A field that reads an operation the evaluator does not run, or its
    // parent's payload, through any state it reads (as `ReadBake`).
    std::unordered_map<std::string, u32> memo;
    std::function<u32(const std::string&)> deep = [&](const std::string& f) -> u32 {
        if (const auto it = memo.find(f); it != memo.end())
            return it->second;
        memo[f] = 0;
        u32 d = (init ? init->StoreDepends(f) : 0u) | evolve.StoreDepends(f);
        for (Evaluator* e : {init ? &*init : nullptr, &evolve})
            if (e != nullptr)
                for (const std::string& g : e->StoreReads(f))
                    if (g != f && g.rfind("self.", 0) != 0)
                        d |= deep(g);
        memo[f] = d;
        return d;
    };
    for (std::size_t f = 0; f < width && out.why.empty(); ++f) {
        const u32 d = deep(fields[f]);
        std::string why;
        if (!ran && (d & kUnsupported) != 0)
            why = "its " + fields[f] + " reads an operation the evaluator does not run";
        else if ((d & kPayload) != 0 && handed.at.empty())
            why = "its " + fields[f] + " reads its parent's payload";
        if (!why.empty() && lenient)
            out.unbaked[f] = 1;
        else
            out.why = std::move(why);
    }
    if (!out.why.empty())
        out.particles.clear();
    return out;
}

} // namespace whiteout::flakes::corn_dag
