// An immortal layer's few particles as geometry (D§12.4): each field over the
// loop it repeats on.

#include "../corn_dag.h"

#include "births.h"
#include "dag_values.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>

namespace whiteout::flakes::corn_dag {

namespace {

/// A tone's frequency is cut down to by the golden section this many times;
/// a tone weaker than `kNoTone`, squared, is none.
constexpr int kToneCuts = 80;
constexpr f64 kNoTone = 1e-12;
/// A field that settles has an intro where a frame before the settle is
/// off its settled value by this of it.
constexpr f64 kIntroTolerance = 1e-3;
/// A handed Position stands on a drawn field within this of the field's
/// swing, or this of a unit.
constexpr f64 kOnFieldSwing = 1e-3, kOnFieldUnits = 1e-6;
/// The frames stepped past the effect's stop, for the one that kills; and
/// moving, of which the first second is not counted.
constexpr std::size_t kStopFrames = 60;
constexpr std::size_t kMovingFrames = 60, kMovingSettle = 30;

} // namespace

BakeReading ReadBake(const corn_read::EffectModel& model, const corn_read::Layer& layer, u32 count,
                     const std::vector<std::string>& fields, const std::vector<std::string>& angles,
                     f64 born, f64 share, f64 speed, u64 seed, bool lenient) {
    BakeReading out;
    out.fields = fields;
    out.widths.assign(fields.size(), 1);
    out.unbaked.assign(fields.size(), 0);
    std::optional<Evaluator> init, evolve;
    if (layer.init)
        init.emplace(model, layer, *layer.init);
    if (layer.evolve)
        evolve.emplace(model, layer, *layer.evolve);
    const HandedPlaces handed = HandedDown(model, layer);
    // A payload of the running index alone (F8: a star's phase, its index
    // times a turn's share): the i-th particle is handed the i-th index its
    // spawner's instances hand.
    const bool indexOnly = [&] {
        bool any = false;
        for (const auto* program : {&layer.init, &layer.evolve})
            if (*program)
                for (const DagNode& n : (*program)->nodes)
                    if (n.op == NodeOp::Call && n.name.rfind("extractPayloadElement", 0) == 0) {
                        if (n.name.rfind("extractPayloadElementI", 0) != 0)
                            return false;
                        any = true;
                    }
        return any;
    }();
    const std::vector<u32> indices = indexOnly ? IndicesHanded(model, layer) : std::vector<u32>{};
    Scene scene;
    scene.calm = true;
    scene.turbulence = true;
    {
        std::string drawn;
        for (const corn_read::Renderer& r : layer.renderers)
            for (const corn_read::RendererInput& in : r.inputs)
                if (drawn.empty() && in.semantic == corn_read::kInputPosition &&
                    in.additional.empty())
                    drawn = in.field;
        const u32 reads =
            (init ? init->StoreDepends(drawn) : 0u) | (evolve ? evolve->StoreDepends(drawn) : 0u);
        if (!drawn.empty() && (reads & kCamera) != 0)
            scene.unnudged = drawn;
        out.followsEmitter =
            evolve && !drawn.empty() && (evolve->StoreDepends(drawn) & kEmitter) != 0;
    }
    // The kicked event's name as its slot holds it.
    const auto bare = [](const std::string& event) {
        return event.rfind("__e_", 0) == 0 ? event.substr(4) : event;
    };
    // Ten seconds to settle, then twice the longest loop a field may take:
    // first ten seconds of loop (the persist reading's window, `Classify`),
    // then, for a field none of those repeat, two minutes.
    constexpr std::size_t kSettle = 300, kShort = 300, kLong = 3600;
    const std::size_t width = fields.size();
    std::vector<u8> isAngle(width, 0);
    for (std::size_t f = 0; f < width; ++f)
        isAngle[f] = std::find(angles.begin(), angles.end(), fields[f]) != angles.end() ? 1 : 0;
    bool ran = true;
    // Born on the frame its spawner hands it, its clock from then.
    const std::size_t bornAt = static_cast<std::size_t>(std::max(0.0, std::round(born / out.step)));
    for (u32 i = 0; i < count; ++i) {
        if (indexOnly)
            scene.spawnIndex = static_cast<f64>(indices.empty() ? i : indices[i % indices.size()]);
        Particle p;
        {
            // At its birth, its share of its first step before it (B2).
            Scene at = scene;
            at.time = (static_cast<f64>(bornAt) - share) * out.step;
            at.effectAge = std::max(0.0, at.time);
            ran = Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * kSeedStride), p, at,
                        handed, i) &&
                  ran;
        }
        Rng rng(seed ^ (kStepSalt + i));
        std::vector<std::vector<Lanes>> series(width);
        BakeReading::Particle baked;
        // Where each event's handed Position stands from each drawn field,
        // summed over the settled steps, and each handed element's sum.
        std::unordered_map<std::string, std::vector<f64>> apart;
        std::unordered_map<std::string, std::unordered_map<std::string, std::pair<Value, u32>>>
            sums;
        // A field named for a spatial layer it files in reads as the place
        // filed there as its readers find it, a frame later (the runtime
        // reads the last frame's filings).
        std::unordered_map<std::string, Value> filed;
        std::size_t steps = 0;
        const auto stepTo = [&](std::size_t last) {
            for (; steps < last; ++steps) {
                const std::size_t k = steps;
                if (k < bornAt) {
                    for (std::size_t f = 0; f < width; ++f)
                        series[f].emplace_back();
                    continue;
                }
                Scene step = scene;
                step.dt = k == bornAt ? share * out.step : out.step;
                step.time = step.effectAge = static_cast<f64>(k) * out.step;
                std::vector<Lanes> before(width);
                for (std::size_t f = 0; f < width; ++f)
                    if (const auto it = p.fields.find(fields[f]); it != p.fields.end())
                        before[f] = it->second.v;
                p.fields["self.lifeRatio"] = Scalar(0.0);
                if (evolve) {
                    ran = evolve->Run(p.fields, step, rng) && ran;
                    for (const Evaluator::Filing& f : evolve->Filed()) {
                        if (std::find(fields.begin(), fields.end(), f.layer) == fields.end())
                            continue;
                        const auto last = filed.find(f.layer);
                        p.fields[f.layer] = last != filed.end() ? last->second : f.place;
                        filed[f.layer] = f.place;
                    }
                    if (k >= kSettle && k < kSettle + kShort) {
                        for (const auto& [event, n] : evolve->Kicked())
                            baked.kicks[bare(event)] += n / (static_cast<f64>(kShort) * out.step);
                        for (const Evaluator::Handing& h : evolve->Handed()) {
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
                            // Off the step the field took: a trail hands a
                            // place along it.
                            for (std::size_t f = 0; f < width; ++f) {
                                Lanes after = before[f];
                                if (const auto it = p.fields.find(fields[f]); it != p.fields.end())
                                    after = it->second.v;
                                f64 along = 0.0, length = 0.0;
                                for (std::size_t l = 0; l < 3; ++l) {
                                    along += (at->second.v[l] - before[f][l]) *
                                             (after[l] - before[f][l]);
                                    length += std::pow(after[l] - before[f][l], 2.0);
                                }
                                const f64 s =
                                    length > 0.0 ? std::clamp(along / length, 0.0, 1.0) : 0.0;
                                f64 gap = 0.0;
                                for (std::size_t l = 0; l < 3; ++l)
                                    gap +=
                                        std::pow(at->second.v[l] -
                                                     (before[f][l] + s * (after[l] - before[f][l])),
                                                 2.0);
                                d[f] += std::sqrt(gap);
                            }
                        }
                    }
                }
                for (std::size_t f = 0; f < width; ++f) {
                    series[f].emplace_back();
                    if (const auto it = p.fields.find(fields[f]); it != p.fields.end()) {
                        series[f].back() = it->second.v;
                        out.widths[f] = std::max(out.widths[f], it->second.width);
                    }
                }
            }
        };
        // A field's swing past the settle: one under 0.1% of its peak is still.
        const auto rangeOf = [&](std::size_t f) {
            f64 peak = kPeakFloor, range = 0.0;
            for (std::size_t l = 0; l < out.widths[f]; ++l) {
                f64 lo = kHuge, hi = -kHuge;
                for (std::size_t k = kSettle; k < series[f].size(); ++k) {
                    peak = std::max(peak, std::abs(series[f][k][l]));
                    lo = std::min(lo, series[f][k][l]);
                    hi = std::max(hi, series[f][k][l]);
                }
                range = std::max(range, hi - lo);
            }
            if (isAngle[f])
                range = std::min(range, kTwoPi);
            return range <= kStillSwing * peak ? 0.0 : range;
        };
        // Every frame against the same frame of the loop that starts at
        // @p from, so a slow drift does not pass at a short lag by changing
        // little over it.
        const auto repeats = [&](std::size_t f, f64 range, std::size_t lag, std::size_t from) {
            for (std::size_t k = from + lag; k < series[f].size(); ++k)
                for (std::size_t l = 0; l < out.widths[f]; ++l) {
                    f64 d = series[f][k][l] - series[f][from + (k - from) % lag][l];
                    if (isAngle[f])
                        d = std::remainder(d, kTwoPi);
                    if (std::abs(d) > kRepeatTolerance * range)
                        return false;
                }
            return true;
        };
        baked.loops.assign(width, 0);
        baked.values.assign(width, {});
        std::vector<f64> ranges(width, 0.0);
        std::vector<u8> found(width, 0);
        for (const std::size_t longest : {kShort, kLong}) {
            stepTo(kSettle + 2 * longest + 1);
            for (std::size_t f = 0; f < width; ++f) {
                if (found[f])
                    continue;
                ranges[f] = rangeOf(f);
                if (ranges[f] == 0.0) {
                    found[f] = 1;
                    continue;
                }
                for (std::size_t lag = 2; lag <= longest && !found[f]; ++lag)
                    if (repeats(f, ranges[f], lag, kSettle)) {
                        baked.loops[f] = static_cast<u32>(lag);
                        found[f] = 1;
                    }
            }
            if (std::all_of(found.begin(), found.end(), [](u8 x) { return x != 0; }))
                break;
        }
        // A place that turns about the effect's z at one angular speed around
        // a centre that repeats (F8: the Tree of Life's stars, an orbit and a
        // bob of incommensurate periods): its arm is the strongest turning
        // tone of its xy, found at the peak of their windowed transform near
        // the angle's mean slope; less that arm, the place loops.
        baked.orbit.assign(width, 0.0);
        baked.arm.assign(width, {0.0, 0.0});
        for (std::size_t f = 0; f < width; ++f) {
            if (found[f] || isAngle[f] || out.widths[f] < 3)
                continue;
            const std::vector<Lanes>& s = series[f];
            const std::size_t from = kSettle, n = s.size() - kSettle;
            f64 cx = 0.0, cy = 0.0;
            for (std::size_t k = from; k < s.size(); ++k) {
                cx += s[k][0] / static_cast<f64>(n);
                cy += s[k][1] / static_cast<f64>(n);
            }
            f64 turned = 0.0, last = std::atan2(s[from][1] - cy, s[from][0] - cx);
            for (std::size_t k = from + 1; k < s.size(); ++k) {
                const f64 a = std::atan2(s[k][1] - cy, s[k][0] - cx);
                turned += std::remainder(a - last, kTwoPi);
                last = a;
            }
            const f64 span = static_cast<f64>(n - 1) * out.step;
            // Two turns at least over the window, or it is no orbit.
            if (std::abs(turned) < 2.0 * kTwoPi)
                continue;
            const auto tone = [&](f64 w, f64& ux, f64& uy) {
                f64 re = 0.0, im = 0.0, weight = 0.0;
                for (std::size_t k = from; k < s.size(); ++k) {
                    const f64 t = static_cast<f64>(k) * out.step;
                    const f64 hann = 0.5 - 0.5 * std::cos(kTwoPi * static_cast<f64>(k - from) /
                                                          static_cast<f64>(n - 1));
                    const f64 c = std::cos(w * t), sn = std::sin(w * t);
                    const f64 x = s[k][0] - cx, y = s[k][1] - cy;
                    // (x + iy)·e^(−iwt)
                    re += hann * (x * c + y * sn);
                    im += hann * (y * c - x * sn);
                    weight += hann;
                }
                ux = re / weight;
                uy = im / weight;
                return ux * ux + uy * uy;
            };
            // Golden section over a bin either side of the slope.
            const f64 bin = kTwoPi / span;
            f64 lo = turned / span - 2.0 * bin, hi = turned / span + 2.0 * bin;
            constexpr f64 kGold = 0.6180339887498949;
            f64 ux = 0.0, uy = 0.0;
            for (int it = 0; it < kToneCuts; ++it) {
                const f64 a = hi - kGold * (hi - lo), b = lo + kGold * (hi - lo);
                if (tone(a, ux, uy) > tone(b, ux, uy))
                    hi = b;
                else
                    lo = a;
            }
            const f64 w = 0.5 * (lo + hi);
            tone(w, ux, uy);
            if (ux * ux + uy * uy < kNoTone)
                continue;
            std::vector<Lanes> rest = s;
            for (std::size_t k = 0; k < rest.size(); ++k) {
                const f64 t = static_cast<f64>(k) * out.step;
                const f64 c = std::cos(w * t), sn = std::sin(w * t);
                rest[k][0] -= ux * c - uy * sn;
                rest[k][1] -= ux * sn + uy * c;
            }
            std::swap(series[f], rest);
            ranges[f] = rangeOf(f);
            for (std::size_t lag = 2; lag <= kLong && !found[f]; ++lag)
                if (ranges[f] == 0.0 || repeats(f, ranges[f], lag, kSettle)) {
                    baked.loops[f] = ranges[f] == 0.0 ? 0u : static_cast<u32>(lag);
                    found[f] = 1;
                }
            if (found[f]) {
                baked.orbit[f] = w;
                baked.arm[f] = {ux, uy};
            } else {
                std::swap(series[f], rest);
            }
        }
        for (std::size_t f = 0; f < width; ++f) {
            if (found[f])
                continue;
            if (lenient) {
                out.unbaked[f] = 1;
                continue;
            }
            out.why = "its " + fields[f] + " does not repeat within two minutes";
            out.particles.clear();
            return out;
        }
        for (std::size_t f = 0; f < width; ++f) {
            const std::size_t lag = baked.loops[f];
            // On a whole number of loops from the effect's start, so the
            // loop's time is the particle's age (a global loop starts with
            // the model).
            const std::size_t first = lag > 0 ? (kSettle + lag - 1) / lag * lag : kSettle;
            baked.values[f].assign(series[f].begin() + static_cast<std::ptrdiff_t>(first),
                                   series[f].begin() + static_cast<std::ptrdiff_t>(
                                                           first + std::max<std::size_t>(lag, 1)));
            if (lag > 0) {
                baked.intro = baked.intro || !repeats(f, ranges[f], lag, 0);
            } else {
                for (std::size_t k = 0; k < kSettle && !baked.intro; ++k)
                    for (std::size_t l = 0; l < out.widths[f]; ++l)
                        baked.intro = baked.intro ||
                                      std::abs(series[f][k][l] - series[f][kSettle][l]) >
                                          kIntroTolerance *
                                              std::max(kPeakFloor, std::abs(series[f][kSettle][l]));
            }
        }
        // Each event's handed Position: the drawn field it stands on (within
        // a thousandth of the field's swing or a millionth of a unit).
        for (const auto& [event, d] : apart) {
            std::size_t best = width;
            for (std::size_t f = 0; f < width; ++f)
                if (out.widths[f] >= 3 && (best == width || d[f] < d[best]))
                    best = f;
            const f64 n = std::max<f64>(1.0, static_cast<f64>(sums[event]["Position"].second));
            if (best < width &&
                d[best] / n <= std::max(kOnFieldUnits, kOnFieldSwing * ranges[best]))
                baked.handsAt[event] = fields[best];
        }
        for (const auto& [event, elements] : sums)
            for (const auto& [element, sum] : elements) {
                Value mean = sum.first;
                for (f64& x : mean.v)
                    x /= std::max<f64>(1.0, sum.second);
                baked.hands[event][element] = mean;
            }
        // The effect stopped past the loop: a step that reads it may kill,
        // often after a fade, and a layer that evolves on its death steps once
        // more in that frame, at life ratio 1 in an empty window (the game's,
        // cornflakes' B1), its kicks the death's.
        for (std::size_t s = 0; evolve && s < kStopFrames && !baked.killedOnStop; ++s) {
            Scene stop = scene;
            stop.dt = out.step;
            stop.time = stop.effectAge = static_cast<f64>(steps + s) * out.step;
            stop.running = false;
            p.fields["self.lifeRatio"] = Scalar(0.0);
            evolve->Run(p.fields, stop, rng);
            baked.killedOnStop = evolve->Killed();
            if (baked.killedOnStop && layer.needsEvolveOnDeath) {
                stop.dt = 0.0;
                p.fields["self.lifeRatio"] = Scalar(1.0);
                evolve->Run(p.fields, stop, rng);
                for (const auto& [event, n] : evolve->Kicked())
                    baked.deathKicks[bare(event)] += n;
            }
        }
        // Moving at @p speed along x from its birth: what it kicks a second
        // once past its first second (a trail by distance, D§7.4).
        if (evolve && speed > 0.0) {
            Scene moving = scene;
            Particle m;
            Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * kSeedStride), m, moving,
                  handed, i);
            Rng mrng(seed ^ (kStepSalt + i));
            for (std::size_t k = 0; k < kMovingFrames; ++k) {
                moving.dt = k == 0 ? 0.0 : out.step;
                moving.time = moving.effectAge = static_cast<f64>(k) * out.step;
                moving.emitter.t = {speed * moving.time, 0.0, 0.0};
                m.fields["self.lifeRatio"] = Scalar(0.0);
                evolve->Run(m.fields, moving, mrng);
                if (k >= kMovingSettle)
                    for (const auto& [event, n] : evolve->Kicked())
                        baked.movingKicks[bare(event)] +=
                            n / (static_cast<f64>(kMovingFrames - kMovingSettle) * out.step);
            }
        }
        out.particles.push_back(std::move(baked));
    }
    // A drawn field that reads an operation the evaluator does not run, or
    // the world, through any state it reads.
    std::unordered_map<std::string, u32> memo;
    std::function<u32(const std::string&)> deep = [&](const std::string& f) -> u32 {
        if (const auto it = memo.find(f); it != memo.end())
            return it->second;
        memo[f] = 0;
        u32 d = (init ? init->StoreDepends(f) : 0u) | (evolve ? evolve->StoreDepends(f) : 0u);
        for (Evaluator* e : {init ? &*init : nullptr, evolve ? &*evolve : nullptr})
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
        else if ((d & kPayload) != 0 && handed.at.empty() && !indexOnly)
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
