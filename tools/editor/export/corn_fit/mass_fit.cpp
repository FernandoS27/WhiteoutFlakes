// A drag and gravity that differ between particles, as a random mass (D§9.2).

#include "mass_fit.h"

#include "fit_stats.h"
#include "shape_fit.h"

#include <cstdlib>

namespace whiteout::flakes::corn_fit {

MassPlan FitMass(const corn_dag::MotionReading& motion, f64 seen, f64 life) {
    MassPlan out;
    const std::vector<f64>& drags = motion.drags;
    std::vector<f64> gravities;
    for (const auto& a : motion.accelerations)
        gravities.push_back(a[2]);
    const auto spread = [](const std::vector<f64>& v, f64& mean) {
        // Values within this share of their size are one value.
        constexpr f64 kSameShare = 1e-6;
        f64 lo = kHuge, hi = -kHuge;
        mean = 0.0;
        for (const f64 x : v) {
            lo = std::min(lo, x);
            hi = std::max(hi, x);
            mean += x / static_cast<f64>(v.size());
        }
        return hi - lo > kSameShare * std::max({1.0, std::abs(lo), std::abs(hi)});
    };
    f64 dragMean = 0.0, gravityMean = 0.0;
    const bool dragVaries = spread(drags, dragMean), gravityVaries = spread(gravities, gravityMean);
    std::vector<f64> mass;
    // What a random mass cannot draw crosses at the mean drag and
    // acceleration (D§9.2: about 22% of the speed).
    const auto atMean = [&](std::string what) {
        out.drag = dragMean;
        out.gravity = gravityMean;
        out.pieces = {{1.0, 1.0, 1.0}};
        out.miss = std::move(what) + ": the mean";
        return out;
    };
    if (dragVaries && gravityVaries)
        return atMean("the drag and the acceleration both differ between particles");
    if (dragVaries) {
        for (const f64 x : drags) {
            if (!(x > 0.0))
                return atMean("a drag that is 0 for some particles");
            mass.push_back(dragMean / x);
        }
        out.drag = dragMean;
        out.gravity = gravityMean;
    } else {
        if (!(dragMean > 0.0))
            return atMean("an acceleration per particle without drag (two records, D§9.2)");
        for (const f64 x : gravities) {
            if (!(x * gravityMean > 0.0))
                return atMean("an acceleration per particle that changes sign");
            mass.push_back(x / gravityMean);
        }
        out.drag = dragMean;
        out.gravity = gravityMean;
        // The decay is the mass's too. Each particle's mean velocity over the
        // mean life, the source's law against the record's, is a value per
        // particle, not a draw: Rule A, within τ of the fastest.
        const auto mean = [&](f64 v0, f64 vInf, f64 decay) {
            // A decay over the life this small or less is none.
            constexpr f64 kNoDecay = 1e-9;
            const f64 x = decay * life;
            return vInf + (v0 - vInf) * (x > kNoDecay ? (1.0 - std::exp(-x)) / x : 1.0);
        };
        f64 worst = 0.0, peak = 0.0;
        for (std::size_t i = 0; i < mass.size() && i < motion.birthVelocities.size(); ++i) {
            const auto& v0 = motion.birthVelocities[i];
            const f64 vInf = gravities[i] / dragMean;
            const f64 side = std::sqrt(v0[0] * v0[0] + v0[1] * v0[1]);
            const f64 z0 = mean(v0[2], vInf, dragMean), xy0 = mean(side, 0.0, dragMean);
            const f64 z1 = mean(v0[2], vInf, dragMean / mass[i]),
                      xy1 = mean(side, 0.0, dragMean / mass[i]);
            worst = std::max(worst, std::hypot(z1 - z0, xy1 - xy0));
            peak = std::max(peak, std::hypot(z0, xy0));
        }
        if (constexpr f64 kTau = 0.1; worst > kTau * peak)
            out.miss = "an acceleration per particle, its decay as a random mass off by " +
                       std::to_string(peak > 0.0 ? worst / peak : 1.0) + " of the speed";
    }
    // Masses within this share of the highest are one mass; else as many
    // pieces as `kMostPieces`.
    constexpr f64 kOneMass = 1e-9;
    constexpr u32 kMostPieces = 3;
    std::sort(mass.begin(), mass.end());
    const f64 lo = mass.front(), hi = mass.back();
    if (!(hi - lo > kOneMass * hi)) {
        out.pieces = {{lo, hi, 1.0}};
        return out;
    }
    const auto law = [&](f64 x) {
        return static_cast<f64>(std::upper_bound(mass.begin(), mass.end(), x) - mass.begin()) /
               static_cast<f64>(mass.size());
    };
    const f64 limit = Critical(seen, static_cast<f64>(mass.size()));
    auto split = SplitRadius(lo, hi, 1, law);
    for (u32 n = 2; n <= kMostPieces && split.second > limit; ++n)
        split = SplitRadius(lo, hi, n, law);
    out.ks = split.second;
    out.pieces = split.first;
    if (out.ks > limit && out.miss.empty())
        out.miss = "no random mass within Rule B (KS " + std::to_string(out.ks) + ")";
    return out;
}

} // namespace whiteout::flakes::corn_fit
