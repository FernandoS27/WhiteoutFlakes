// A layer's births (D§7): its spawner's, its baked parents' kicks, or a trail's
// link; what the effect's stop births; what the node's multiplier reaches.

#include "birth_source.h"

#include "spawn_read.h"

#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::corn_fit {

namespace {

/// Where a trail's speed comes from, for the ledger.
std::string SpeedSource(const TrailSpeed& trail) {
    char line[200];
    if (trail.played)
        std::snprintf(line, sizeof line,
                      "%.1f units a second, as its node moves in the clips that play it",
                      trail.nominal);
    else if (trail.named.empty())
        std::snprintf(line, sizeof line, "the nominal %.0f units a second", trail.nominal);
    else
        std::snprintf(line, sizeof line,
                      "%.0f units a second, as the game's missile data flies it (%s)",
                      trail.nominal, trail.named.c_str());
    return line;
}

/// Its spawner's, read by stepping it (`ReadSpawn`): standing, and flying where
/// the host flies; and what the effect's stop births (`ReadStop`).
class SpawnerBirths final : public BirthSource {
public:
    void Read(LayerDraft& d) const override {
        const corn_read::EffectModel& model = d.fx.model;
        const f64 nominal = d.fx.nominal;
        const bool flies = d.fx.flies;
        const corn_read::Layer& layer = d.layer;
        const Ledger& ledger = d.ledger;
        SpawnReading& spawn = d.births.spawn;
        f64& perUnit = d.births.perUnit;
        f64& besides = d.births.besides;
        Births::Stopped& stopped = d.births.stopped;
        spawn = ReadSpawn(model, layer);
        // On a host that flies, its births as it flies at the nominal
        // speed, and how they grow with it (D§7.4).
        if (flies && BirthsFollowEmitter(model, layer)) {
            // Births a second more at twice the speed, past which they grow with it.
            constexpr f64 kGrowthTolerance = 1e-6;
            SpawnReading flown = ReadSpawn(model, layer, nominal);
            const SpawnReading faster = ReadSpawn(model, layer, 2.0 * nominal);
            if (flown.steady && faster.steady && faster.rate > flown.rate + kGrowthTolerance) {
                perUnit = (faster.rate - flown.rate) / nominal;
                besides = std::max(0.0, 2.0 * flown.rate - faster.rate);
                spawn = std::move(flown);
            } else if (spawn.why == kSpawnsNothingStill && flown.why == kSpawnsNothingFlying) {
                spawn.why = kSpawnsNothingEither;
            }
        }
        std::string stopWhy;
        stopped = ReadStop(model, layer, stopWhy);
        if (!stopWhy.empty())
            ledger("spawn timing: its births once the effect stops are not read (" + stopWhy + ")");
        const bool atStop = !stopped.squirts.empty() || stopped.rate > 0.0f;
        // A spawner born only as the effect stops, or one that kicks only
        // as it stops or dies (B1): nothing while it runs.
        const bool idle =
            spawn.unborn || spawn.why == kSpawnsNothingStill || spawn.why == kSpawnsNothingEither;
        const bool only = idle && atStop;
        if (only) {
            spawn = SpawnReading{};
            spawn.steady = true;
        }
        if (atStop) {
            u64 burst = 0;
            for (const auto& [at, n] : stopped.squirts)
                burst += n;
            char line[200];
            if (!stopped.squirts.empty())
                std::snprintf(line, sizeof(line), "in bursts: %llu in %zu over %.2f s",
                              static_cast<unsigned long long>(burst), stopped.squirts.size(),
                              stopped.squirts.back().first);
            else if (stopped.lasts > 0.0)
                std::snprintf(line, sizeof(line), "at a rate for a while: %.2f a second for %.2f s",
                              stopped.rate, stopped.lasts);
            else
                std::snprintf(line, sizeof(line), "at a rate to the clip's end: %.2f a second",
                              stopped.rate);
            ledger(std::string("spawn timing: born ") +
                   (only ? "only once the effect stops, " : "once the effect stops too, ") + line +
                   ", keyed from the start of each clip that stops it (D§7.3)");
        }
    }

    void ReadGated(LayerDraft& d) const override {
        const EffectDraft& fx = d.fx;
        const std::optional<corn_read::EffectModel>& unrated = d.fx.unrated;
        const f64 nominal = d.fx.nominal;
        const corn_read::Layer& layer = d.layer;
        SpawnReading& spawn = d.births.spawn;
        f64& perUnit = d.births.perUnit;
        bool& rateReads = d.births.rateReads;
        bool& squirtsRead = d.births.squirtsRead;
        if (!unrated)
            return;
        // A rate off by under this, of the rate, is the same rate.
        constexpr f64 kRateTolerance = 1e-6;
        const SpawnReading off =
            ReadSpawn(*unrated, fx.UnratedLayer(layer), perUnit > 0.0 ? nominal : 0.0);
        rateReads = !off.steady ||
                    std::abs(off.rate - spawn.rate) > kRateTolerance * std::max(1.0, spawn.rate);
        squirtsRead = !off.steady || off.burst != spawn.burst || off.squirts != spawn.squirts;
    }

    void Describe(LayerDraft& d) const override {
        const corn_read::EffectModel& model = d.fx.model;
        const FitOptions& options = d.fx.options;
        const corn_read::Layer& layer = d.layer;
        EffectFit& own = d.own;
        const Ledger& ledger = d.ledger;
        const SpawnReading& spawn = d.births.spawn;
        const f64 perUnit = d.births.perUnit;
        const f64 besides = d.births.besides;
        // The length of the "its " what `corn_dag::Calmed` names begins with.
        constexpr std::size_t kItsLength = 4;
        if (const std::string calmed = SpawnersCalmed(model, layer); !calmed.empty())
            ledger("spawn timing: a spawner on its way is read without " +
                   calmed.substr(kItsLength) + ", as in a calm scene");
        if (perUnit > 0.0) {
            own.bySpeed = true;
            char line[200];
            std::snprintf(line, sizeof(line),
                          "spawn timing: a trail by distance, a birth every %.1f units "
                          "flown: %.1f a second at ",
                          kWc3Units / perUnit, spawn.rate);
            ledger(line + SpeedSource(options.trail) + " (D§7.4, Q18)");
            // Births standing past this share of its rate are said.
            constexpr f64 kStandingShare = 0.05;
            if (besides > kStandingShare * spawn.rate) {
                std::snprintf(line, sizeof(line),
                              "spawn timing: %.1f a second of them are born standing too: "
                              "at that speed alone",
                              besides);
                ledger(line);
            }
        } else if (BirthsFollowEmitter(model, layer)) {
            ledger("spawn timing: a spawner births by the distance its emitter moves or turns, "
                   "and its host stands: the births of a still host (D§7.4)");
        }
    }
};

/// Its baked parents' kicks (D§7.4, D§7.3): a rate at their mean (each sprite's
/// own, `LayerFit::riding`), a burst at the stop at theirs.
class RiderBirths final : public BirthSource {
public:
    void Read(LayerDraft& d) const override {
        using Ride = LayerDraft::Ride;
        using Rider = LayerDraft::Rider;
        const std::vector<LayerDraft::Rider>& riders = d.parents.riders;
        f64& rideMean = d.births.rideMean;
        f64& rideMost = d.births.rideMost;
        f64& dieMean = d.births.dieMean;
        f64& dieMost = d.births.dieMost;
        u32& rates = d.births.rates;
        u32& deaths = d.births.deaths;
        SpawnReading& spawn = d.births.spawn;
        // A rider's births are its parents' kicks: a rate at their mean (each
        // sprite's own, `LayerFit::riding`), a burst at the stop at theirs.
        for (const Rider& rider : riders) {
            if (rider.ride == Ride::Dies) {
                dieMean += rider.rate;
                dieMost = std::max(dieMost, rider.rate);
                ++deaths;
            } else {
                rideMean += rider.rate;
                rideMost = std::max(rideMost, rider.rate);
                ++rates;
            }
        }
        rideMean = rates > 0 ? rideMean / rates : 0.0;
        dieMean = deaths > 0 ? dieMean / deaths : 0.0;
        spawn.steady = true;
        spawn.rate = rideMean;
        if (deaths > 0) {
            spawn.burst = std::max<u32>(1, static_cast<u32>(std::lround(dieMean)));
            spawn.started = spawn.burst;
        }
    }

    void Describe(LayerDraft& d) const override {
        const FitOptions& options = d.fx.options;
        EffectFit& own = d.own;
        const Ledger& ledger = d.ledger;
        using Ride = LayerDraft::Ride;
        using Rider = LayerDraft::Rider;
        const std::vector<LayerDraft::Rider>& riders = d.parents.riders;
        const bool hostMoves = d.parents.hostMoves;
        const std::vector<std::string>& relays = d.parents.relays;
        const f64 relayShare = d.parents.relayShare;
        const f64 rideMean = d.births.rideMean;
        const u32 rates = d.births.rates;
        const u32 deaths = d.births.deaths;
        std::vector<std::string> parents;
        u32 moving = 0;
        for (const Rider& rider : riders) {
            if (std::find(parents.begin(), parents.end(), rider.layer) == parents.end())
                parents.push_back(rider.layer);
            moving += rider.ride == Ride::Moves ? 1 : 0;
        }
        std::string of;
        for (const std::string& name : parents)
            of += (of.empty() ? "" : ", ") + name;
        char line[256];
        if (rates > 0) {
            std::snprintf(
                line, sizeof(line),
                "spawn timing: rides %u baked particle(s) of %s where each kick hands its "
                "place, %.1f a second each (D§7.4)",
                rates, of.c_str(), rideMean);
            ledger(line);
        }
        if (!relays.empty()) {
            std::snprintf(line, sizeof(line),
                          "spawn timing: through %s, which draws nothing and passes on %.3f "
                          "of their kicks where they are (P3.3)",
                          relays.front().c_str(), relayShare);
            ledger(line);
        }
        if (hostMoves)
            ledger("spawn timing: laid by the distance its particle goes: read with the host "
                   "standing, the births its host's motion adds are lost");
        if (moving > 0) {
            own.bySpeed = true;
            ledger("spawn timing: a trail by distance: its rate at " + SpeedSource(options.trail) +
                   " (D§7.4, Q18)");
        }
        if (deaths > 0)
            ledger("spawn timing: born as baked particles of " + of +
                   " die at the stop: squirted where the guide has the effect off (D§7.3)");
    }
};

/// A trail child's (D§7.4): born of its heads alone, which lay it.
class TrailLink final : public BirthSource {
public:
    void Read(LayerDraft& d) const override {
        SpawnReading& spawn = d.births.spawn;
        // Born of its heads alone (the trail link).
        spawn.steady = true;
    }
};

} // namespace

const BirthSource& BirthSourceOf(const LayerDraft& d) {
    static const TrailLink trail;
    static const SpawnerBirths spawner;
    static const RiderBirths riders;
    // A trail child is never baked parents' too: `LayTrails` takes only
    // layers whose one spawner, and its relay's head, are not baked.
    if (d.as.LaidByItsHeads())
        return trail;
    return d.parents.riders.empty() ? static_cast<const BirthSource&>(spawner) : riders;
}

bool PlanBirths(LayerDraft& d) {
    const BirthSource& source = BirthSourceOf(d);
    source.Read(d);
    const Ledger& ledger = d.ledger;
    const SpawnReading& spawn = d.births.spawn;
    if (!spawn.steady) {
        ledger("spawn timing: " + spawn.why + ": not carried");
        return false;
    }
    // What the node's keyed multiplier reaches (D§14.3): the births read
    // again with it at 0.
    d.births.rateReads = !d.fx.options.gated, d.births.squirtsRead = !d.fx.options.gated;
    source.ReadGated(d);
    if (!spawn.unread.empty())
        ledger("spawn timing: " + spawn.unread + ": taken at the effect's start");
    if (!spawn.approximate.empty())
        ledger("spawn timing: " + spawn.approximate);
    source.Describe(d);
    // A spawner born under this past the effect's start, in seconds, is born at it.
    constexpr f64 kDelayTolerance = 1e-9;
    if (spawn.delay - spawn.lead > kDelayTolerance) {
        char line[120];
        std::snprintf(line, sizeof(line),
                      "spawn timing: its spawner is born at %.2f s: its births keyed from "
                      "then in each clip (P2.5)",
                      spawn.delay - spawn.lead);
        ledger(line);
    }
    return true;
}

} // namespace whiteout::flakes::corn_fit
