// What the effect's stop does to a layer's drawn colour (D§14.4).

#include "../corn_dag.h"

#include "births.h"
#include "dag_values.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_dag {

FadeReading ReadFade(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                     const std::string& field, u32 probes, u64 seed) {
    FadeReading out;
    bool reads = false;
    if (layer.evolve)
        for (const DagNode& node : layer.evolve->nodes)
            reads = reads || (node.op == NodeOp::Call && node.name == "effect.isRunning");
    if (!reads || field.empty())
        return out;
    std::optional<Evaluator> init;
    if (layer.init)
        init.emplace(model, layer, *layer.init);
    Evaluator evolve(model, layer, *layer.evolve);
    const HandedPlaces handed = HandedDown(model, layer);
    const bool writesLife = layer.evolve->StoreOf("self.lifeRatio") >= 0;
    const f64 dt = out.step;
    // A lane under this running has nothing to divide; a factor this far from
    // 1 on any step is a fade.
    constexpr f64 kNoValue = 1e-6;
    constexpr f64 kFades = 1e-3;
    // A probe is stopped at one of this many ages: of its life, from the
    // first by the step; one that never dies, in seconds, a second apart.
    constexpr u32 kStops = 3;
    constexpr f64 kFirstStop = 0.05, kStopStep = 0.3;
    constexpr f64 kFirstStopSeconds = 0.5;
    constexpr std::size_t kSteps = 300; // ten seconds past the stop
    struct Sum {
        f64 sum = 0.0, lo = kHuge, hi = -kHuge;
        u32 n = 0;
    };
    std::vector<std::array<Sum, 4>> sums(kSteps);
    std::size_t last = 0;
    bool killed = false;
    for (u32 i = 0; i < probes; ++i) {
        Scene scene;
        scene.calm = true;
        Particle particle;
        Birth(model, layer, init ? &*init : nullptr, Rng(seed + i * kSeedStride), particle, scene,
              handed, i);
        Rng rng(seed ^ (kStepSalt + i));
        // In f32, as the runtime sums it (`HandedDown`); alive while the life
        // runs and nothing kills it.
        const f32 lifeStep = std::isfinite(particle.life)
                                 ? static_cast<f32>(dt) / static_cast<f32>(particle.life)
                                 : 0.0f;
        u64 frame = 0;
        const auto step = [&](Particle& stepped, Rng& draws, f32& lifeRatio, bool running) {
            Scene tick = scene;
            tick.dt = dt;
            tick.time = tick.effectAge = static_cast<f64>(frame + 1) * dt;
            tick.running = running;
            lifeRatio = std::min(1.0f, lifeRatio + lifeStep);
            stepped.fields["self.lifeRatio"] = Scalar(lifeRatio);
            evolve.Run(stepped.fields, tick, draws);
            if (writesLife)
                lifeRatio = static_cast<f32>(std::min(stepped.fields["self.lifeRatio"].v[0], 1.0));
            return !evolve.Killed() && lifeRatio < 1.0f;
        };
        // Stopped early, mid and late in its life; one that never dies at
        // half a second, a second and a half and two and a half.
        const f64 stopSeconds = std::isfinite(particle.life)
                                    ? particle.life * (kFirstStop + kStopStep * (i % kStops))
                                    : kFirstStopSeconds + (i % kStops);
        const u64 stopAt = std::max<u64>(1, static_cast<u64>(std::llround(stopSeconds / dt)));
        f32 lifeRatio = 0.0f;
        bool alive = true;
        for (; frame < stopAt && alive; ++frame)
            alive = step(particle, rng, lifeRatio, true);
        if (!alive)
            continue;
        Particle ranOn = particle, halted = particle;
        Rng ranOnRng = rng, haltedRng = rng;
        f32 ranOnLife = lifeRatio, haltedLife = lifeRatio;
        bool stopped = true;
        for (std::size_t k = 0; k < kSteps; ++k, ++frame) {
            if (!step(ranOn, ranOnRng, ranOnLife, true))
                break;
            if (stopped) {
                stopped = step(halted, haltedRng, haltedLife, false);
                killed = killed || !stopped;
            }
            const auto ran = ranOn.fields.find(field);
            const auto stop = halted.fields.find(field);
            if (ran == ranOn.fields.end() || stop == halted.fields.end())
                break;
            out.width = std::max<u8>(1, ran->second.width);
            for (std::size_t lane = 0; lane < out.width && lane < 4; ++lane) {
                const f64 running = ran->second.v[lane];
                if (std::abs(running) < kNoValue)
                    continue;
                const f64 ratio = stopped ? stop->second.v[lane] / running : 0.0;
                Sum& tally = sums[k][lane];
                tally.sum += ratio;
                tally.lo = std::min(tally.lo, ratio);
                tally.hi = std::max(tally.hi, ratio);
                ++tally.n;
                last = std::max(last, k + 1);
            }
        }
    }
    // A lane with nothing to divide on a step takes its others' mean, else
    // the step before's.
    bool fades = killed;
    Lanes previous{1.0, 1.0, 1.0, 1.0};
    for (std::size_t k = 0; k < last; ++k) {
        Lanes factor{};
        f64 known = 0.0;
        u32 count = 0;
        for (std::size_t lane = 0; lane < out.width && lane < 4; ++lane)
            if (sums[k][lane].n > 0) {
                factor[lane] = sums[k][lane].sum / sums[k][lane].n;
                known += factor[lane];
                ++count;
                out.spread = std::max(out.spread, sums[k][lane].hi - sums[k][lane].lo);
            }
        for (std::size_t lane = 0; lane < out.width && lane < 4; ++lane)
            if (sums[k][lane].n == 0)
                factor[lane] = count > 0 ? known / count : previous[lane];
        for (std::size_t lane = 0; lane < out.width && lane < 4; ++lane)
            fades = fades || std::abs(factor[lane] - 1.0) > kFades;
        out.factor.push_back(factor);
        previous = factor;
    }
    if (!fades)
        out.factor.clear();
    return out;
}

} // namespace whiteout::flakes::corn_dag
