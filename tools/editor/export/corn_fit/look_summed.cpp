// An added colour three keys miss as two or three records summed (P4.4,
// D§20.3 I8): additive blending is linear, so records at the full rate whose
// colours add up to the curve draw its mean image.

#include "look_draft.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// The most records a colour is summed over.
constexpr u32 kMostShares = 3;

/// Whether any layer of @p model is spawned by @p layer's particles: a
/// head's records lay their children, so are drawn once.
bool Spawns(const corn_read::EffectModel& model, const corn_read::Layer& layer) {
    const i32 own = static_cast<i32>(&layer - model.layers.data());
    for (const corn_read::Layer& other : model.layers)
        for (const i32 e : other.parentEvents)
            if (e >= 0 && static_cast<std::size_t>(e) < model.eventSlots.size() &&
                model.eventSlots[e].parentLayer == own)
                return true;
    return false;
}

/// Two and three records summed, each fitted in turn to what the others
/// leave where the alpha and the size let a colour show; the fewest that
/// pass Rule A as it shows become `LookDraft::shares`.
void Sum(LookDraft& d) {
    const ColourKeys& keys = d.keys;
    const std::vector<f64>& at = d.colour.at;
    std::vector<std::vector<Keys3>> sums;
    std::array<f64, kMostShares> errors{keys.error, 0.0, 0.0};
    if (!keys.weights.empty())
        for (u32 count = 2; count <= kMostShares; ++count) {
            sums.push_back(FitSuperposed(at, keys.target, 3, count, keys.weights, keys.cost));
            errors[count - 1] = ShownError(keys, at, sums.back());
        }
    // M3: the census's measure of what summing would make of it.
    if (d.l.fx.options.measure && !sums.empty())
        d.l.fit.superposed.push_back(errors);
    const bool alone = d.l.fx.options.sum && d.l.as.Repeats() &&
                       d.l.strips.count(d.renderer) == 0 && !Spawns(d.l.fx.model, d.l.layer);
    for (std::size_t i = 0; alone && i < sums.size(); ++i)
        if (errors[i + 1] <= kTau) {
            d.shares = sums[i];
            break;
        }
    char line[240];
    if (d.shares.empty()) {
        std::snprintf(line, sizeof(line),
                      "colour: its curve in three keys, off by %.2f of its peak as it shows (times "
                      "alpha and area)",
                      keys.error);
    } else {
        const std::size_t count = d.shares.size();
        std::snprintf(line, sizeof(line),
                      "colour: as %zu records summed at the full rate, off by %.2f of its peak as "
                      "it shows (three keys alone: %.2f): each particle drawn %zu times, each in a "
                      "place of its own (the mean image)",
                      count, errors[count - 1], keys.error, count);
    }
    d.l.ledger(line, d.shares.empty() ? Note::ColourMissed : Note::Other);
}

} // namespace

void SumColour(LookDraft& d) {
    const ColourKeys& keys = d.keys;
    if (keys.added && keys.error > kTau)
        Sum(d);
    if (keys.spread) {
        // One axis that keeps this share of the spread leaves nothing out to say.
        constexpr f64 kNearAll = 0.99;
        // What one axis leaves out, and that each node draws apart.
        if (keys.kept < kNearAll || d.colour.at.size() > 2)
            d.l.ledger("colour: each particle its own: one random axis (" +
                       std::to_string(keys.kept) + " of the spread), a draw per key");
    }
}

} // namespace whiteout::flakes::corn_fit
