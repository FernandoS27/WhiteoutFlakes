// A layer baked layers spawn: the particles it rides (D§7.4, D§7.3), and the
// relays it is spawned through (P3.3).

#include "layer_draft.h"

#include "bake.h"
#include "head_read.h"

#include <unordered_map>

namespace whiteout::flakes::corn_fit {

bool FindParents(LayerDraft& d) {
    const corn_read::EffectModel& model = d.fx.model;
    const std::vector<std::optional<Relayed>>& relayed = d.fx.relayed;
    const std::vector<std::optional<BakePlan>>& bakes = d.fx.bakes;
    const corn_read::Layer& layer = d.layer;
    const bool ride = d.ride;
    const Ledger& ledger = d.ledger;
    using Ride = LayerDraft::Ride;
    using Rider = LayerDraft::Rider;
    std::vector<LayerDraft::Rider>& riders = d.parents.riders;
    std::unordered_map<std::string, corn_dag::Value>& handed = d.parents.handed;
    u32& baked = d.parents.baked;
    u32& unbaked = d.parents.unbaked;
    bool& turning = d.parents.turning;
    bool& hostMoves = d.parents.hostMoves;
    std::vector<std::string>& relays = d.parents.relays;
    f64& relayShare = d.parents.relayShare;
    bool& follows = d.parents.follows;
    // Spawned by baked layers: it rides their sprites, each kick's on the
    // sprite whose place it hands (a renderer's), born there as that
    // particle kicks it as it lives, as it moves (a trail by distance)
    // or as it dies (D§7.4, D§7.3).
    const auto isBaked = [&](i32 layerIndex) {
        return layerIndex >= 0 && static_cast<std::size_t>(layerIndex) < bakes.size() &&
               bakes[static_cast<std::size_t>(layerIndex)].has_value();
    };
    for (const i32 slotIndex : layer.parentEvents) {
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size())
            continue;
        const corn_read::EventSlot* at = &model.eventSlots[static_cast<std::size_t>(slotIndex)];
        // Spawned through a relay a baked head spawns: on the head, at
        // the share the relay passes on.
        f64 share = 1.0;
        bool through = false;
        if (const std::optional<Relayed>& relay = relayed[static_cast<std::size_t>(slotIndex)];
            ride && !isBaked(at->parentLayer) && relay && isBaked(static_cast<i32>(relay->head))) {
            relays.push_back(model.layers[static_cast<std::size_t>(at->parentLayer)].name);
            relayShare = share = relay->share;
            through = true;
            follows = follows || relay->follows;
            at = &model.eventSlots[relay->headSlot];
        }
        const corn_read::EventSlot& slot = *at;
        if (!ride || !isBaked(slot.parentLayer)) {
            ++unbaked;
            continue;
        }
        ++baked;
        const BakePlan& bake = *bakes[static_cast<std::size_t>(slot.parentLayer)];
        const corn_read::Layer& parent = model.layers[static_cast<std::size_t>(slot.parentLayer)];
        // The length of the `__e_` a slot may name its event by.
        constexpr std::size_t kEventPrefixLength = 4;
        const std::string kick =
            slot.name.rfind("__e_", 0) == 0 ? slot.name.substr(kEventPrefixLength) : slot.name;
        // Its sprites renderer by renderer, as `BakeSprites` makes them; a
        // head's place by place (`HeadSprites`).
        std::vector<std::string> places = bake.places;
        if (!bake.carrier)
            for (const corn_read::Renderer& renderer : parent.renderers)
                if (renderer.enabled)
                    places.push_back(DrawnBy(renderer).position);
        const std::size_t particleCount = bake.reading.particles.size();
        // A slot turns about the z as it lives: what it lays stays in the world.
        turning = turning || bake.slots;
        for (std::size_t i = 0; i < particleCount; ++i) {
            const corn_dag::BakeReading::Particle& particle = bake.reading.particles[i];
            turning = turning || std::any_of(particle.orbit.begin(), particle.orbit.end(),
                                             [](f64 w) { return w != 0.0; });
            const auto rate = [&](const auto& kicks) {
                const auto it = kicks.find(kick);
                return it != kicks.end() ? static_cast<f64>(it->second) : 0.0;
            };
            Rider rider;
            rider.layer = parent.name;
            // Its kicks with the emitter moving past this many times its kicks
            // settled: its host's motion adds to them.
            constexpr f64 kMovingKicksMore = 1.1;
            if (const f64 lives = rate(particle.kicks); lives > 0.0) {
                rider.rate = lives * share;
                hostMoves = hostMoves || rate(particle.movingKicks) > kMovingKicksMore * lives;
            } else if (const f64 moves = rate(particle.movingKicks); moves > 0.0) {
                rider.ride = Ride::Moves;
                rider.rate = moves * share;
            } else if (const f64 dies = rate(particle.deathKicks); dies > 0.0) {
                rider.ride = Ride::Dies;
                rider.rate = dies * share;
            } else {
                continue;
            }
            // Kicked at several of its places (one particle drawn in each): a
            // rider at each, at that place's kicks.
            const auto several = particle.kicksAt.find(kick);
            if (several != particle.kicksAt.end() && rider.ride == Ride::Lives) {
                for (std::size_t k = 0; k < places.size(); ++k)
                    if (const auto here = several->second.find(places[k]);
                        here != several->second.end()) {
                        rider.sprite = k * particleCount + i;
                        rider.rate = here->second * share;
                        riders.push_back(rider);
                    }
            } else {
                std::size_t renderer = 0;
                if (const auto at = particle.handsAt.find(kick); at != particle.handsAt.end())
                    for (std::size_t k = 0; k < places.size(); ++k)
                        if (places[k] == at->second)
                            renderer = k;
                rider.sprite = renderer * particleCount + i;
                riders.push_back(std::move(rider));
            }
            // What the head hands the relay is not what the relay hands.
            if (!through)
                if (const auto hands = particle.hands.find(kick); hands != particle.hands.end())
                    for (const auto& [element, value] : hands->second)
                        handed[element] = value;
        }
    }
    // What a relay hands, at its mean over its kicks.
    if (!relays.empty())
        for (const auto& [element, value] : corn_dag::HandedDown(model, layer).means)
            handed.emplace(element, value);
    if (baked > 0 && riders.empty()) {
        ledger("spawn timing: its baked spawners kick it neither as they live nor as they die: "
               "not carried");
        return false;
    }
    if (!riders.empty() && unbaked > 0)
        ledger("spawn timing: spawned by layers not baked too: only the baked spawners' births");
    return true;
}

bool RideParents(LayerDraft& d) {
    const Ledger& ledger = d.ledger;
    using Ride = LayerDraft::Ride;
    using Rider = LayerDraft::Rider;
    const std::vector<LayerDraft::Rider>& riders = d.parents.riders;
    const bool turning = d.parents.turning;
    const bool follows = d.parents.follows;
    const f64 rideMean = d.births.rideMean;
    const f64 rideMost = d.births.rideMost;
    const f64 dieMean = d.births.dieMean;
    const f64 dieMost = d.births.dieMost;
    LayerFit& fit = d.fit;
    const std::vector<f64>& weights = d.weights;
    if (!riders.empty()) {
        // Each rider's births: the rate scaled to its particle's kicks,
        // or the burst at the stop as many as its particle kicks, each
        // record its share. The pool holds the most any of them asks.
        const f64 most = std::max(rideMean > 0.0 ? rideMost / rideMean : 1.0,
                                  dieMean > 0.0 ? dieMost / dieMean : 1.0);
        for (cross::Sc2ParticleSpec& record : fit.particles)
            record.record.maxParticles =
                static_cast<u32>(std::ceil(record.record.maxParticles * most));
        bool kept = false;
        // What follows its head stays in the bone's space, as it goes.
        for (cross::Sc2ParticleSpec& record : fit.particles)
            if (follows)
                record.record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
            else if (turning &&
                     (record.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                         m3::ParticleAdditionalFlag::WorldSpace) {
                record.record.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
                kept = true;
            }
        for (LayerFit::Strip& strip : fit.strips)
            if (turning &&
                (strip.record.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                    m3::ParticleAdditionalFlag::WorldSpace) {
                strip.record.record.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
                kept = true;
            }
        bool dying = false;
        if (kept)
            ledger(
                "frame: rides a baked quad that turns on an orbit: left in the world where it is "
                "born, right while the host does not move (F8)");
        for (const Rider& rider : riders) {
            LayerFit::Ride ride{rider.layer, rider.sprite, {}};
            for (std::size_t recordIndex = 0; recordIndex < fit.births.size(); ++recordIndex) {
                Births births = fit.births[recordIndex];
                if (!births.first)
                    births.squirts.clear();
                if (rider.ride == Ride::Dies) {
                    births.squirts.clear();
                    births.first = false;
                    births.rate = 0.0f;
                    births.stopped.squirts = {
                        {0.0, static_cast<u32>(std::lround(
                                  rider.rate *
                                  (recordIndex < weights.size() ? weights[recordIndex] : 1.0)))}};
                } else {
                    births.rate = static_cast<f32>(
                        rideMean > 0.0 ? births.rate * rider.rate / rideMean : 0.0);
                }
                ride.births.push_back(std::move(births));
            }
            // A strip is laid as its head lives or moves.
            dying = dying || (rider.ride == Ride::Dies && !fit.strips.empty());
            if (rider.ride != Ride::Dies)
                for (const LayerFit::Strip& strip : fit.strips) {
                    Births births = strip.births;
                    if (!births.first)
                        births.squirts.clear();
                    births.rate = static_cast<f32>(
                        rideMean > 0.0 ? births.rate * rider.rate / rideMean : 0.0);
                    ride.strips.push_back(std::move(births));
                }
            fit.riding.push_back(std::move(ride));
        }
        if (dying)
            ledger("ribbon: laid as its head dies: not carried");
        fit.births.clear();
    }
    return true;
}

} // namespace whiteout::flakes::corn_fit
