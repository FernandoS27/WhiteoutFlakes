// Layers fitted one by one, then those that ride heads which draw nothing
// (D§12.3, P3.3): read again where riding does not cross, and followers on
// their heads' keyed bones.

#include "effect_draft.h"

#include "bake.h"
#include "head_read.h"
#include "spawn_read.h"

#include <cstdio>
#include <set>
#include <string_view>

namespace whiteout::flakes::corn_fit {

void FitLayers(EffectDraft& fx) {
    fx.OnEach(fx.drawn, [&](std::size_t layerIndex) {
        FitLayer(fx, fx.model.layers[layerIndex], fx.each[layerIndex]);
    });
}

void RefitUnridden(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    const std::vector<std::size_t>& drawn = fx.drawn;
    const std::vector<std::optional<Relayed>>& relayed = fx.relayed;
    const std::vector<std::optional<BakePlan>>& bakes = fx.bakes;
    std::vector<EffectFit>& each = fx.each;
    std::vector<std::size_t> again;
    for (const std::size_t layerIndex : drawn) {
        if (!each[layerIndex].layers.empty())
            continue;
        bool onHeads = false;
        const auto carries = [&](i32 head) {
            return head >= 0 && static_cast<std::size_t>(head) < bakes.size() &&
                   bakes[static_cast<std::size_t>(head)] &&
                   bakes[static_cast<std::size_t>(head)]->carrier;
        };
        for (const i32 slot : model.layers[layerIndex].parentEvents)
            if (slot >= 0 && static_cast<std::size_t>(slot) < model.eventSlots.size()) {
                const std::optional<Relayed>& relay = relayed[static_cast<std::size_t>(slot)];
                onHeads = onHeads ||
                          carries(model.eventSlots[static_cast<std::size_t>(slot)].parentLayer) ||
                          (relay && carries(static_cast<i32>(relay->head)));
            }
        if (onHeads)
            again.push_back(layerIndex);
    }
    fx.OnEach(again, [&](std::size_t layerIndex) {
        EffectFit unridden;
        FitLayer(fx, model.layers[layerIndex], unridden, Role::Drawn, false);
        if (unridden.layers.empty())
            return;
        std::string why = "its fit is empty";
        for (const LedgerLine& line : each[layerIndex].ledger)
            if (const std::size_t at = line.what.find(": not carried"); at != std::string::npos) {
                why = line.what.substr(0, at);
                break;
            }
        unridden.ledger.push_back(
            {model.layers[layerIndex].name,
             "spawn timing: its heads are baked, but riding them does not cross (" + why +
                 "): born where they are read to be",
             Note::HeadsBakedUnridden});
        each[layerIndex] = std::move(unridden);
    });
}

void FollowHeads(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    const FitOptions& options = fx.options;
    const std::vector<std::size_t>& drawn = fx.drawn;
    const std::vector<std::optional<BakePlan>>& bakes = fx.bakes;
    const std::vector<std::string>& bakeWhy = fx.bakeWhy;
    std::vector<EffectFit>& each = fx.each;
    std::vector<std::optional<LayerFit>>& lived = fx.lived;
    std::vector<std::vector<LedgerLine>>& livedLedger = fx.livedLedger;
    // The heads ridden already: their followers ride the same loop.
    std::set<std::string> riddenLoops;
    for (const EffectFit& fitted : each)
        for (const LayerFit& layerFit : fitted.layers)
            for (const LayerFit::Ride& ride : layerFit.riding)
                riddenLoops.insert(ride.layer);
    // The layers @p layerIndex descends from, through every spawner on its way.
    const auto ancestors = [&](std::size_t layerIndex) {
        // The most of them the walk gathers.
        constexpr std::size_t kMostAncestors = 32;
        std::vector<std::size_t> out, todo{layerIndex};
        while (!todo.empty() && out.size() < kMostAncestors) {
            const std::size_t at = todo.back();
            todo.pop_back();
            for (const i32 slot : model.layers[at].parentEvents) {
                if (slot < 0 || static_cast<std::size_t>(slot) >= model.eventSlots.size())
                    continue;
                const i32 parent = model.eventSlots[static_cast<std::size_t>(slot)].parentLayer;
                if (parent >= 0 && static_cast<std::size_t>(parent) < model.layers.size() &&
                    std::find(out.begin(), out.end(), static_cast<std::size_t>(parent)) ==
                        out.end()) {
                    out.push_back(static_cast<std::size_t>(parent));
                    todo.push_back(static_cast<std::size_t>(parent));
                }
            }
        }
        return out;
    };
    struct Follower {
        std::size_t layer = 0, head = 0;
        std::string spatial;
    };
    std::vector<Follower> followers;
    for (const std::size_t layerIndex : drawn) {
        const corn_read::Layer& layer = model.layers[layerIndex];
        if (each[layerIndex].layers.size() != 1 ||
            !each[layerIndex].layers.front().sprites.empty() ||
            !each[layerIndex].layers.front().riding.empty() ||
            each[layerIndex].layers.front().particles.empty())
            continue;
        const std::vector<std::string> reads = SpatialLayers(layer, "closestF3");
        if (reads.size() != 1 ||
            std::none_of(
                each[layerIndex].ledger.begin(), each[layerIndex].ledger.end(),
                [&](const LedgerLine& line) { return line.note == Note::SpatialQueryDropped; }))
            continue;
        std::vector<std::size_t> heads;
        for (const std::size_t ancestor : ancestors(layerIndex)) {
            const std::vector<std::string> files = SpatialLayers(model.layers[ancestor], "insert");
            if (!model.layers[ancestor].Drawn() &&
                std::find(files.begin(), files.end(), reads[0]) != files.end())
                heads.push_back(ancestor);
        }
        if (heads.size() == 1)
            followers.push_back({layerIndex, heads[0], reads[0]});
    }
    // Each head's bone, read once: where the head is born, and its path.
    std::vector<std::size_t> heads;
    for (const Follower& follower : followers)
        if (std::find(heads.begin(), heads.end(), follower.head) == heads.end())
            heads.push_back(follower.head);
    std::vector<std::string> whyNot(model.layers.size());
    std::vector<u8> follows(model.layers.size(), 0), settles(model.layers.size(), 0);
    fx.OnEach(heads, [&](std::size_t headIndex) {
        const corn_read::Layer& head = model.layers[headIndex];
        if (bakes[headIndex] && riddenLoops.count(head.name) != 0)
            return;
        const SpawnReading spawn = ReadSpawn(model, head);
        if (!spawn.steady || spawn.rate > 0.0 || spawn.burst == 0) {
            whyNot[headIndex] = "it is not born at set times";
            return;
        }
        LayerFit::Life life;
        life.births.squirts = spawn.squirts;
        if (life.births.squirts.empty())
            life.births.squirts = {{spawn.delay, spawn.burst}};
        life.births.period = spawn.period;
        // Heads born together share a bone where each takes one path.
        if (ReadsSpawnIndex(head) &&
            std::any_of(life.births.squirts.begin(), life.births.squirts.end(),
                        [](const auto& q) { return q.second > 1; })) {
            whyNot[headIndex] = "heads born together read their index";
            return;
        }
        std::string spatial;
        for (const Follower& follower : followers)
            if (follower.head == headIndex)
                spatial = follower.spatial;
        const HeadPath path = ReadHeadPath(model, head, spatial, life.births.squirts.front().first);
        if (!path.why.empty()) {
            whyNot[headIndex] = path.why;
            if (path.why == "it never dies")
                whyNot[headIndex] += bakeWhy[headIndex].empty()
                                         ? ", and the bake is offered it by nothing it spawns"
                                         : ", and the bake refuses it: " + bakeWhy[headIndex];
            return;
        }
        // Seconds two lives may overlap by and still be apart.
        constexpr f64 kApartTolerance = 1e-6;
        const f64 lives = static_cast<f64>(path.places.size()) * life.step;
        bool apart = life.births.period <= 0.0 || life.births.period >= lives - kApartTolerance;
        for (std::size_t q = 1; q < life.births.squirts.size(); ++q)
            apart = apart && life.births.squirts[q].first - life.births.squirts[q - 1].first >=
                                 lives - kApartTolerance;
        if (!apart) {
            whyNot[headIndex] = "its lives overlap";
            return;
        }
        // As a head baked on a loop is framed (`HeadSprites`).
        for (const std::array<f64, 3>& place : path.places)
            life.places.push_back(path.worldAxes ? BakeFramed(place[1], -place[0], place[2])
                                                 : BakeFramed(place[0], place[1], place[2]));
        cross::Sc2BakedSprite sprite;
        sprite.draws = false;
        sprite.worldAxes = path.worldAxes;
        sprite.position.keys = {life.places.front()};
        KeyLife(sprite, life, options.clips);
        LayerFit fit;
        fit.layer = head.name;
        fit.sprites.push_back(std::move(sprite));
        fit.lives.push_back(std::move(life));
        lived[headIndex] = std::move(fit);
        follows[headIndex] = path.follows ? 1 : 0;
        settles[headIndex] = path.settles ? 1 : 0;
        char line[200];
        std::snprintf(line, sizeof line,
                      path.settles
                          ? "lifetime: lives until killed and comes to rest, drawing nothing: a "
                            "bone keyed per clip over its way of %.2f s from each birth, still "
                            "after, its followers' (D§12.3)"
                          : "lifetime: lives and dies, drawing nothing: a bone keyed per clip over "
                            "its life of %.2f s from each birth, its followers' (D§12.3)",
                      lives);
        livedLedger[headIndex].push_back({head.name, line});
        if (path.worldAxes)
            livedLedger[headIndex].push_back({head.name,
                                              "frame: its place keeps the world's axes: on a "
                                              "child keyed per clip to undo the host's turn, "
                                              "right while the host itself does not turn"});
        if (path.spread > 0.0) {
            std::snprintf(
                line, sizeof line,
                "position: its place is a draw per instance, and its bone keys one: their "
                "mean over seeds, the draws %.2f from it (RMS)",
                path.spread);
            livedLedger[headIndex].push_back({head.name, line});
        }
    });
    for (const Follower& follower : followers) {
        const corn_read::Layer& layer = model.layers[follower.layer];
        const corn_read::Layer& head = model.layers[follower.head];
        std::vector<LedgerLine>& ledger = each[follower.layer].ledger;
        const auto dropped =
            std::find_if(ledger.begin(), ledger.end(), [&](const LedgerLine& line) {
                return line.note == Note::SpatialQueryDropped;
            });
        // Baked on its loop: the sprite of the place it files there.
        std::size_t sprite = 0;
        if (!lived[follower.head] && bakes[follower.head] && bakes[follower.head]->carrier) {
            const corn_dag::BakeReading& reading = bakes[follower.head]->reading;
            const auto place =
                std::find(reading.fields.begin(), reading.fields.end(), follower.spatial);
            if (place == reading.fields.end()) {
                whyNot[follower.head] = "its bake keys no place it files there";
            } else if (reading.particles.size() != 1) {
                whyNot[follower.head] = std::to_string(reading.particles.size()) +
                                        " are baked, and which it finds is not read";
            } else {
                sprite = static_cast<std::size_t>(place - reading.fields.begin());
                whyNot[follower.head].clear();
            }
        }
        const bool looped = !lived[follower.head] && bakes[follower.head] &&
                            bakes[follower.head]->carrier && whyNot[follower.head].empty();
        if (!lived[follower.head] && !looped) {
            ledger.push_back(
                {layer.name, "position: the head that files it there is no keyed bone: " +
                                 whyNot[follower.head] + " (" + head.name + ")"});
            continue;
        }
        if (looped) {
            dropped->what = "position: finds a head that never dies in a spatial layer as it goes: "
                            "on " +
                            head.name + "'s place bone, on its loop (P3.3)";
            follows[follower.head] = bakes[follower.head]->reading.followsEmitter ? 1 : 0;
        } else if (settles[follower.head]) {
            dropped->what =
                "position: finds a head that comes to rest in a spatial layer as it goes: "
                "on " +
                head.name + "'s place bone, keyed per clip over its way (P3.3)";
        } else {
            dropped->what =
                "position: finds a head that lives and dies in a spatial layer as it goes: "
                "on " +
                head.name + "'s place bone, keyed per clip over its life (P3.3)";
        }
        // No longer dropped: it rides the head it finds.
        dropped->note = Note::Other;
        std::erase_if(ledger, [](const LedgerLine& line) {
            return line.note == Note::FrameOfNeither || line.note == Note::HeadsBakedUnridden;
        });
        // A place that stays where its head files it, the follower not
        // reading the emitter either: the bone follows the host.
        bool reads = false;
        for (const corn_read::Renderer& renderer : layer.renderers)
            for (const auto* program : {&layer.init, &layer.evolve})
                if (renderer.enabled && *program && !DrawnBy(renderer).position.empty())
                    reads = reads || (corn_dag::Evaluator(model, layer, **program)
                                          .StoreDepends(DrawnBy(renderer).position) &
                                      corn_dag::kEmitter) != 0;
        if (!follows[follower.head] && !reads)
            ledger.push_back({layer.name, "position: the source's stay where their head files "
                                          "them; its bone follows its host"});
        LayerFit& fit = each[follower.layer].layers.front();
        LayerFit::Ride ride{head.name, sprite, std::move(fit.births), {}};
        for (const LayerFit::Strip& strip : fit.strips)
            ride.strips.push_back(strip.births);
        // Finding it each step, it finds nothing once its head is gone.
        if (!looped && !settles[follower.head] && layer.evolve) {
            const corn_dag::Evaluator evolve(model, layer, *layer.evolve);
            for (const corn_read::Renderer& renderer : layer.renderers)
                if (renderer.enabled && !DrawnBy(renderer).position.empty())
                    ride.vanishes =
                        ride.vanishes ||
                        (evolve.StoreDepends(DrawnBy(renderer).position) & corn_dag::kSpatial) != 0;
            if (ride.vanishes)
                ledger.push_back({layer.name,
                                  "lifetime: once its head is gone it finds nothing there "
                                  "and draws nowhere: shown while the head lives, its "
                                  "material keyed per clip"});
        }
        fit.births.clear();
        fit.riding.push_back(std::move(ride));
        // In its head's bone's space, as it goes.
        for (cross::Sc2ParticleSpec& record : fit.particles)
            record.record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
        for (LayerFit::Strip& strip : fit.strips)
            strip.record.record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
    }
}

} // namespace whiteout::flakes::corn_fit
