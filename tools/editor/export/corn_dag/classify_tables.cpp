// A stream as a table: each birth's values at the life fractions of a grid.

#include "classifier.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_dag {

namespace {

/// A grid has its two ends at the least.
constexpr u32 kLeastRows = 2;
/// The rows close to either end of life: this far in from it.
constexpr std::array<f64, 3> kNearEnds{1e-5, 1e-4, 1e-3};
/// Two life fractions closer than this are one row.
constexpr f64 kSameRow = 1e-7;

} // namespace

// The life fractions a stream is read at: an even grid, every key of the
// layer's curves, so a linear curve's corners are rows, and rows close to
// either end, where a graded black key has no hue at exactly 0 but has one
// just after it.
void LayerClassifier::BuildLifeGrid() {
    const u32 steps = std::max<u32>(kLeastRows, options_.lifeSteps);
    for (u32 k = 0; k < steps; ++k)
        lifeGrid_.push_back(static_cast<f64>(k) / (steps - 1));
    for (const f64 nearEnd : kNearEnds) {
        lifeGrid_.push_back(nearEnd);
        lifeGrid_.push_back(1.0 - nearEnd);
    }
    for (const corn_read::Sampler& sampler : layer_.samplers)
        if (sampler.kind == corn_read::SamplerKind::Curve)
            for (const f32 t : sampler.curve.times)
                if (t > 0.0f && t < 1.0f)
                    lifeGrid_.push_back(t);
    std::sort(lifeGrid_.begin(), lifeGrid_.end());
    lifeGrid_.erase(std::unique(lifeGrid_.begin(), lifeGrid_.end(),
                                [](f64 a, f64 b) { return b - a < kSameRow; }),
                    lifeGrid_.end());
}

// Tabulate: per particle, each of @p fields at each life fraction of
// @p grid, stepping evolve (when @p steps) with the particle's own dt.
// Every row, even past an operation the evaluator does not run: it taints
// only what reads it, which the depends below catch. A windowed immortal
// particle: stepped from the effect's start to the window, then its age is
// the window's start plus the life fraction times the period; its own life
// ratio stays 0, as cornflakes has it.
// With `clockFrom_`, the births of `lateBorn_`, that far into the effect.
LayerClassifier::Tables LayerClassifier::TabulateFields(const std::vector<std::string>& fields,
                                                        const std::vector<f64>& grid, bool steps) {
    Tables tables{std::vector<std::vector<std::vector<Lanes>>>(
                      fields.size(), std::vector<std::vector<Lanes>>(
                                         born_.size(), std::vector<Lanes>(grid.size()))),
                  std::vector<u8>(fields.size(), 1),
                  {}};
    for (std::size_t i = 0; i < born_.size(); ++i) {
        const bool warms = lifetime_.windowed && steps;
        Particle particle = warms              ? WarmUp()[i].particle
                            : clockFrom_ > 0.0 ? lateBorn_[i]
                                               : born_[i];
        const f64 life = lifetime_.windowed
                             ? (lifetime_.period > 0.0 ? lifetime_.period : kAgelessLife)
                         : std::isfinite(particle.life) ? particle.life
                                                        : kAgelessLife;
        const f64 start = lifetime_.windowed ? lifetime_.windowStart : 0.0;
        Rng rng = warms ? WarmUp()[i].rng : Rng(options_.seed ^ (kStepSalt + i));
        const std::size_t warm = warms ? WarmUp()[i].steps : 0;
        for (std::size_t k = 0; k < grid.size(); ++k) {
            const f64 lifeRatio = grid[k];
            particle.fields["self.lifeRatio"] = Scalar(lifetime_.windowed ? 0.0 : lifeRatio);
            Scene step = scene_;
            step.dt = k == 0 ? (warm > 0 ? kPersistStep : 0.0) : life * (grid[k] - grid[k - 1]);
            step.time = clockFrom_ + start + life * lifeRatio;
            step.effectAge = clockFrom_ + start + life * lifeRatio;
            if (steps) // at life 0 with dt 0: a stream evolve alone writes
                if (!evolve_->Run(particle.fields, step, rng))
                    for (const std::string& name : evolve_->Unsupported())
                        if (std::find(tables.missing.begin(), tables.missing.end(), name) ==
                            tables.missing.end())
                            tables.missing.push_back(name);
            for (std::size_t f = 0; f < fields.size(); ++f)
                if (const auto it = particle.fields.find(fields[f]); it != particle.fields.end()) {
                    tables.values[f][i][k] = it->second.v;
                    tables.width[f] = std::max<u8>(tables.width[f], it->second.width);
                }
        }
    }
    return tables;
}

// A stream read off the clock, the camera, the emitter, the world or the
// payload, held at its mean (`StreamReading::held`): births at effect
// ages over a few seconds, which covers what cycles on the effect's age,
// each over its life.
std::optional<Lanes> LayerClassifier::HeldMean(const std::string& field, bool steps) {
    constexpr f64 kSpan = 4.0;
    constexpr u32 kAges = 16, kRows = 32;
    constexpr std::size_t kBirths = 16;
    const std::size_t births = std::min<std::size_t>(options_.seeds, kBirths);
    Lanes sum{};
    f64 count = 0.0;
    for (u32 age = 0; age < kAges; ++age) {
        Scene from = scene_;
        from.time = from.effectAge = kSpan * age / kAges;
        for (std::size_t i = 0; i < births; ++i) {
            Particle particle;
            Birth(model_, layer_, init_ ? &*init_ : nullptr, BirthRng(i), particle, from, handed_,
                  i);
            const f64 life = std::isfinite(particle.life) ? particle.life : kAgelessLife;
            Rng rng(options_.seed ^ (kStepSalt + i));
            for (u32 k = 0; k <= kRows; ++k) {
                const f64 lifeRatio = static_cast<f64>(k) / kRows;
                particle.fields["self.lifeRatio"] = Scalar(lifeRatio);
                Scene step = from;
                step.dt = k == 0 ? 0.0 : life / kRows;
                step.time = step.effectAge = from.time + life * lifeRatio;
                if (steps)
                    evolve_->Run(particle.fields, step, rng);
                if (const auto it = particle.fields.find(field); it != particle.fields.end()) {
                    for (std::size_t lane = 0; lane < 4; ++lane)
                        sum[lane] += it->second.v[lane];
                    count += 1.0;
                }
            }
        }
    }
    if (count == 0.0)
        return std::nullopt;
    for (f64& x : sum)
        x /= count;
    return sum;
}

// A stream that reads the clock alone, tabulated with births at
// @p from seconds into the effect.
std::vector<std::vector<Lanes>> LayerClassifier::TabulateFrom(const std::string& field, bool steps,
                                                              const std::vector<f64>& grid,
                                                              f64 from) {
    clockFrom_ = from;
    if (from > 0.0) {
        lateBorn_.assign(born_.size(), Particle{});
        Scene late = scene_;
        late.time = late.effectAge = from;
        for (u32 i = 0; i < lateBorn_.size(); ++i)
            Birth(model_, layer_, init_ ? &*init_ : nullptr, BirthRng(i), lateBorn_[i], late,
                  handed_, i);
    }
    Tables tables = TabulateFields({field}, grid, steps);
    return std::move(tables.values[0]);
}

} // namespace whiteout::flakes::corn_dag
