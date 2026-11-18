// A trail by distance thinned to its sprite's gap (D§7.4, I10, H5).

#include "look_draft.h"

#include "ribbon.h"
#include "spawn_read.h"

#include <cstdio>
#include <set>

namespace whiteout::flakes::corn_fit {

void ThinTrail(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    const f64 narrowest = d.size.narrowest;
    f64& trailRate = d.trail.rate;
    f64& thick = d.trail.thick;
    const corn_read::EffectModel& model = d.l.fx.model;
    const FitOptions& options = d.l.fx.options;
    const f64 nominal = d.l.fx.nominal;
    const bool flies = d.l.fx.flies;
    const corn_read::Layer& layer = d.l.layer;
    const Ledger& ledger = d.l.ledger;
    const std::set<const corn_read::Renderer*>& strips = d.l.strips;
    const SpawnReading& spawn = d.l.births.spawn;
    const f64 perUnit = d.l.births.perUnit;
    const f64 besides = d.l.births.besides;
    // A trail by distance at the fewest births a second that leave no
    // gap at the fastest speed, each particle showing what the density
    // it lacks or has over the source's at the nominal speed showed
    // (I10, H5): its rate, and how much more each particle shows.
    trailRate = spawn.rate, thick = 1.0;
    // A trail by distance births no more than this share of its rate besides.
    constexpr f64 kBesidesShare = 0.05;
    // A strip is as dense as its points at the fastest; no sprite's
    // gap thins it.
    const bool strip = strips.count(renderer) > 0;
    if (strip && perUnit > 0.0 && besides <= kBesidesShare * spawn.rate) {
        trailRate = perUnit * options.trail.fastest / kWc3Units;
    } else if (strip && flies && BirthsFollowEmitter(model, layer)) {
        // Riding a baked head: its points as the head flies.
        if (const SpawnReading fast = ReadSpawn(model, layer, options.trail.fastest / kWc3Units);
            fast.steady && fast.rate > 0.0)
            trailRate = fast.rate;
    }
    if (!strip && perUnit > 0.0 && narrowest > 0.0 && besides <= kBesidesShare * spawn.rate) {
        std::optional<std::vector<f64>> profile;
        if (options.sprite && !renderer->atlas && !renderer->diffuse.empty())
            profile = options.sprite(renderer->diffuse, renderer->blend);
        const std::optional<f64> apart = profile ? RippleSpacing(*profile) : std::nullopt;
        const f64 gap = apart.value_or(SoftSpacing()) * narrowest;
        const f64 fastest = options.trail.fastest / kWc3Units;
        const f64 slowest = options.trail.slowest / kWc3Units;
        char line[260];
        // At the fastest, no further apart than the sprite allows, nor
        // than the source's own births stand where they stand further.
        const f64 spacing = 1.0 / perUnit;
        trailRate = fastest / std::max(gap, spacing);
        thick = perUnit * nominal / trailRate;
        if (spacing < gap)
            std::snprintf(line, sizeof(line),
                          "spawn timing: the trail at %.1f a second, as few as leave no "
                          "gap at %.0f units a second (%.1f units apart, %.2f of its "
                          "narrowest%s), each particle showing %.2f times as much (I10)",
                          trailRate, options.trail.fastest, kWc3Units * gap,
                          apart.value_or(SoftSpacing()), apart ? "" : ", as a soft round sprite",
                          thick);
        else
            std::snprintf(line, sizeof(line),
                          "spawn timing: the trail at %.1f a second, its births as far "
                          "apart at %.0f units a second as the source's (%.1f units; its "
                          "sprite %.1f wide where narrowest), each particle showing %.2f "
                          "times as much (I10)",
                          trailRate, options.trail.fastest, kWc3Units * spacing,
                          kWc3Units * narrowest, thick);
        ledger(line);
        if (fastest > slowest) {
            std::snprintf(line, sizeof(line),
                          "spawn timing: the trail's density is the source's at %.0f "
                          "units a second, %.2f of it at %.0f and %.2f at %.0f (D§7.4)",
                          options.trail.nominal, nominal / slowest, options.trail.slowest,
                          nominal / fastest, options.trail.fastest);
            ledger(line);
        }
    }
}

} // namespace whiteout::flakes::corn_fit
