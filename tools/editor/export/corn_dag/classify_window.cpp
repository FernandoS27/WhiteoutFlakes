// An immortal particle read over its age (persist, D§12.4): the window its
// streams repeat in.

#include "classifier.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::corn_dag {

namespace {

/// The shortest lag a stream is read as repeating at, in steps.
constexpr std::size_t kShortestLag = 2;
/// A step this close before the window's start is the window's.
constexpr f64 kStartSlack = 1e-9;

} // namespace

// An immortal particle (persist): each drawn stream over the age of a few
// births, stepped at 30 Hz from the effect's start, where the rung's
// births are, so the clock is the age. Past a settle, the smallest lag
// each repeats at; the stream that swings most sets the window, which
// starts at its low point so a pulse's peak falls mid-life. A stream that
// repeats on another period reads as its mean.
void LayerClassifier::ReadWindow() {
    if (options_.persist && lifetime_.classified && lifetime_.infinite) {
        constexpr std::size_t kSettle = 300, kSteps = 901, kProbes = 4;
        const std::size_t probes = std::min(born_.size(), kProbes);
        std::vector<std::vector<std::vector<Lanes>>> series(
            fields_.size(), std::vector<std::vector<Lanes>>(probes, std::vector<Lanes>(kSteps)));
        std::vector<u8> widths(fields_.size(), 1);
        bool ran = true;
        for (std::size_t i = 0; i < probes; ++i) {
            Particle particle = born_[i];
            Rng rng(options_.seed ^ (kStepSalt + i));
            for (std::size_t k = 0; k < kSteps; ++k) {
                Scene step = scene_;
                step.dt = k == 0 ? 0.0 : kPersistStep;
                step.time = step.effectAge = static_cast<f64>(k) * kPersistStep;
                particle.fields["self.lifeRatio"] = Scalar(0.0);
                if (evolve_)
                    ran = evolve_->Run(particle.fields, step, rng) && ran;
                for (std::size_t f = 0; f < fields_.size(); ++f)
                    if (const auto it = particle.fields.find(fields_[f]);
                        it != particle.fields.end()) {
                        series[f][i][k] = it->second.v;
                        widths[f] = std::max(widths[f], it->second.width);
                    }
            }
        }
        // The smallest lag every probe of field @p f repeats at, past the
        // settle, within 1% of its swing; 0 when its swing is under 0.1% of
        // its peak; -1 when none. Against the swing, so a slow stream does
        // not pass at a short lag by changing little over it.
        const auto periodOf = [&](std::size_t f, f64& swing) -> i64 {
            f64 peak = kPeakFloor, range = 0.0;
            for (std::size_t lane = 0; lane < widths[f]; ++lane) {
                f64 lo = kHuge, hi = -kHuge;
                for (const auto& probe : series[f])
                    for (std::size_t k = kSettle; k < kSteps; ++k) {
                        peak = std::max(peak, std::abs(probe[k][lane]));
                        lo = std::min(lo, probe[k][lane]);
                        hi = std::max(hi, probe[k][lane]);
                    }
                range = std::max(range, hi - lo);
            }
            swing = range / peak;
            if (range <= kStillSwing * peak)
                return 0;
            const auto repeats = [&](std::size_t lag) {
                for (const auto& probe : series[f])
                    for (std::size_t k = kSettle; k + lag < kSteps; ++k)
                        for (std::size_t lane = 0; lane < widths[f]; ++lane)
                            if (std::abs(probe[k][lane] - probe[k + lag][lane]) >
                                kRepeatTolerance * range)
                                return false;
                return true;
            };
            for (std::size_t lag = kShortestLag; kSettle + 2 * lag <= kSteps; ++lag)
                if (repeats(lag))
                    return static_cast<i64>(lag);
            return -1;
        };
        std::vector<i64> periods(fields_.size(), 0);
        std::vector<f64> swings(fields_.size(), 0.0);
        std::size_t lead = fields_.size();
        for (std::size_t f = 0; f < fields_.size(); ++f) {
            periods[f] = periodOf(f, swings[f]);
            if (periods[f] < 0 && lifetime_.periodWhy.empty())
                lifetime_.periodWhy = "its " + fields_[f] + " does not repeat within 10 s";
            if (periods[f] > 0 && (lead == fields_.size() || swings[f] > swings[lead]))
                lead = f;
        }
        if (!ran && lifetime_.periodWhy.empty())
            lifetime_.periodWhy = "its step runs an operation the evaluator does not";
        if (lifetime_.periodWhy.empty() && options_.window) {
            // The window a reading of every field found: no field leads here.
            lifetime_.windowed = true;
            lifetime_.period = options_.window->first;
            lifetime_.windowStart = options_.window->second;
            lead = fields_.size();
        }
        if (lifetime_.periodWhy.empty() && !options_.window) {
            lifetime_.windowed = true;
            lifetime_.windowStart = static_cast<f64>(kSettle) * kPersistStep;
            if (lead < fields_.size()) {
                const std::size_t lag = static_cast<std::size_t>(periods[lead]);
                lifetime_.period = static_cast<f64>(lag) * kPersistStep;
                // The lane that swings most, at its lowest over one period.
                const auto& probe = series[lead][0];
                std::size_t widestLane = 0;
                f64 widest = -1.0;
                for (std::size_t lane = 0; lane < widths[lead]; ++lane) {
                    f64 least = kHuge, most = -kHuge;
                    for (std::size_t k = kSettle; k < kSettle + lag; ++k) {
                        least = std::min(least, probe[k][lane]);
                        most = std::max(most, probe[k][lane]);
                    }
                    if (most - least > widest) {
                        widest = most - least;
                        widestLane = lane;
                    }
                }
                std::size_t low = kSettle;
                for (std::size_t k = kSettle; k < kSettle + lag; ++k)
                    if (probe[k][widestLane] < probe[low][widestLane])
                        low = k;
                lifetime_.windowStart = static_cast<f64>(low) * kPersistStep;
            }
        }
        // Another period than the window's: its mean over its own.
        const std::size_t lag =
            static_cast<std::size_t>(std::lround(lifetime_.period / kPersistStep));
        for (std::size_t f = 0; lifetime_.windowed && lag > 0 && f < fields_.size(); ++f) {
            if (periods[f] <= 0 || f == lead)
                continue;
            const std::size_t own = static_cast<std::size_t>(periods[f]);
            if (own == lag || (lag % own) == 0)
                continue;
            Lanes mean{};
            for (std::size_t k = kSettle; k < kSettle + own; ++k)
                for (std::size_t lane = 0; lane < 4; ++lane)
                    mean[lane] += series[f][0][k][lane] / static_cast<f64>(own);
            char note[160];
            std::snprintf(note, sizeof(note),
                          "repeats every %.2f s, the particle's life every %.2f s: its mean",
                          static_cast<f64>(own) * kPersistStep, lifetime_.period);
            persistMeans_[fields_[f]] = {mean, note, widths[f]};
        }
    }
}

// A windowed immortal particle stepped from the effect's start to the
// window, once: every field's table starts from there.
const std::vector<LayerClassifier::Warmed>& LayerClassifier::WarmUp() {
    if (!warmed_.empty() || !evolve_)
        return warmed_;
    for (std::size_t i = 0; i < born_.size(); ++i) {
        Warmed birth{born_[i], Rng(options_.seed ^ (kStepSalt + i)), 0};
        for (; static_cast<f64>(birth.steps) * kPersistStep < lifetime_.windowStart - kStartSlack;
             ++birth.steps) {
            Scene step = scene_;
            step.dt = birth.steps == 0 ? 0.0 : kPersistStep;
            step.time = step.effectAge = static_cast<f64>(birth.steps) * kPersistStep;
            birth.particle.fields["self.lifeRatio"] = Scalar(0.0);
            evolve_->Run(birth.particle.fields, step, birth.rng);
        }
        warmed_.push_back(std::move(birth));
    }
    return warmed_;
}

} // namespace whiteout::flakes::corn_dag
