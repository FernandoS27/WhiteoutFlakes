// A burst's colour three keys miss, on its material in clip time (P4.5,
// D§20.3 I9): every particle born in one frame at one life is at one life
// fraction with every other, so factors on the material's colour and
// coverage, keyed per clip from the burst on, carry what the record's keys
// miss.

#include "look_draft.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// The most a factor reaches, where the keys show next to nothing of what the
/// source does.
constexpr f64 kMostFactor = 8.0;
/// A row whose keys show under this takes a factor of 1: there is nothing of
/// them to scale.
constexpr f64 kNothingShown = 1e-9;

/// Whether every particle of @p d's layer is born in one frame at one life:
/// its spawner's one burst a clip, no rate, nothing born as it stops, a life
/// not drawn; not a rider's or a trail's, born as others kick.
bool OneBurst(const LookDraft& d) {
    const SpawnReading& spawn = d.l.births.spawn;
    const Births::Stopped& stopped = d.l.births.stopped;
    bool once = spawn.burst > 0 && spawn.rate == 0.0 && spawn.period == 0.0;
    for (const auto& [at, count] : spawn.squirts)
        once = once && at == spawn.squirts.front().first;
    const LayerDraft::LifePlan& lives = d.l.lives;
    return once && stopped.rate == 0.0f && stopped.squirts.empty() && !lives.persist &&
           lives.lifeLo == lives.lifeHi && std::isfinite(lives.lifeHi) && lives.lifeHi > 0.0 &&
           d.l.parents.riders.empty() && !d.l.as.LaidByItsHeads();
}

/// The factor that brings @p shown nearest @p wanted over the lanes it
/// scales, by least squares.
f64 FactorOf(const f64* shown, const f64* wanted, std::size_t lanes) {
    f64 ff = 0.0, fw = 0.0;
    for (std::size_t k = 0; k < lanes; ++k) {
        ff += shown[k] * shown[k];
        fw += shown[k] * wanted[k];
    }
    return ff > kNothingShown ? std::clamp(fw / ff, 0.0, kMostFactor) : 1.0;
}

} // namespace

void ClipResidual(LookDraft& d) {
    ColourKeys& keys = d.keys;
    const std::vector<f64>& at = d.colour.at;
    if (!d.l.fx.options.residual || !d.shares.empty() || !d.fade.colour.empty() ||
        !d.fade.coverage.empty() || at.size() < 2 || keys.mean.size() != at.size() || !OneBurst(d))
        return;
    const bool added = keys.added;
    const f64 rgbLevel = std::max({keys.level[0], keys.level[1], keys.level[2]});
    const f64 alphaLevel = keys.level[3];
    if (added ? !(keys.peak > 0.0) || keys.under.size() != at.size()
              : keys.byAlpha.size() != at.size())
        return;
    // An added layer's light as it shows (the colour keys times the fitted
    // alpha and area, against what the source draws); a blended layer's
    // colour where its alpha shows it, and its alpha.
    const f64 before =
        added ? keys.error
              : std::max(keys.colour.error, alphaLevel > 0.0 ? keys.alpha.error / alphaLevel : 0.0);
    if (!(before > kTau))
        return;
    // The factors under @p colour, and how far off they leave it.
    const auto residualOf = [&](const Keys3& colour, f64& off) {
        Residual r;
        r.at = at;
        r.life = d.l.lives.lifeHi;
        off = 0.0;
        for (std::size_t i = 0; i < at.size(); ++i) {
            const Lanes key = colour.At(at[i]);
            f64 shown[3], wanted[3];
            for (std::size_t k = 0; k < 3; ++k) {
                shown[k] = added ? key[k] * keys.under[i] : key[k];
                wanted[k] = added ? keys.drawn[i][k] : keys.mean[i][k];
            }
            const f64 m = FactorOf(shown, wanted, 3);
            r.colour.push_back(static_cast<f32>(m));
            for (std::size_t k = 0; k < 3; ++k)
                off = std::max(off,
                               added ? std::abs(m * shown[k] - wanted[k]) / keys.peak
                               : rgbLevel > 0.0
                                   ? keys.byAlpha[i] * std::abs(m * shown[k] - wanted[k]) / rgbLevel
                                   : 0.0);
            if (added)
                continue;
            const f64 alpha = keys.alpha.At(at[i])[0];
            const f64 a = FactorOf(&alpha, &keys.mean[i][3], 1);
            r.coverage.push_back(static_cast<f32>(a));
            if (alphaLevel > 0.0)
                off = std::max(off, std::abs(a * alpha - keys.mean[i][3]) / alphaLevel);
        }
        return r;
    };
    // The keys refitted to what the factors leave them, in turn.
    constexpr int kRounds = 3;
    Keys3 colour = keys.colour;
    f64 after = 0.0;
    Residual residual = residualOf(colour, after);
    for (int round = 0; round < kRounds; ++round) {
        std::vector<Lanes> left(at.size(), Lanes{});
        std::vector<f64> weights(at.size(), 0.0);
        Lanes cost{};
        f64 top = 0.0;
        for (std::size_t i = 0; i < at.size(); ++i) {
            const f64 under = residual.colour[i] * (added ? keys.under[i] : 1.0);
            weights[i] = added ? under : keys.byAlpha[i] * residual.colour[i];
            top = std::max(top, weights[i]);
            for (std::size_t k = 0; k < 3; ++k)
                left[i][k] =
                    under > kNothingShown
                        ? std::clamp((added ? keys.drawn[i][k] : keys.mean[i][k]) / under, 0.0, 1.0)
                        : colour.At(at[i])[k];
        }
        if (!(top > 0.0))
            break;
        for (f64& w : weights)
            w /= top;
        for (std::size_t k = 0; k < 3; ++k)
            cost[k] = added ? top / keys.peak : rgbLevel > 0.0 ? top / rgbLevel : 0.0;
        const Keys3 refit = FitKeys3(at, left, 3, false, &weights, cost);
        f64 off = 0.0;
        Residual next = residualOf(refit, off);
        if (!(off < after))
            break;
        colour = refit;
        residual = std::move(next);
        after = off;
    }
    if (!(after < before))
        return;
    keys.colour = colour;
    WriteColour(d.spec.record, keys, colour);
    d.residual = std::move(residual);
    char line[240];
    std::snprintf(line, sizeof(line),
                  "colour: one burst at one life, so its life is clip time: what three keys miss "
                  "goes on its material, keyed per clip from the burst on, off by %.2f (three keys "
                  "alone: %.2f)",
                  after, before);
    d.l.ledger.Restate(Note::ColourMissed, line, after > kTau ? Note::ColourMissed : Note::Other);
}

} // namespace whiteout::flakes::corn_fit
