// A particle as its layer's init leaves it, and what its spawners hand it.

#include "births.h"

#include "dag_values.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <string_view>

namespace whiteout::flakes::corn_dag {

bool Birth(const corn_read::EffectModel& model, const corn_read::Layer& layer, Evaluator* init,
           Rng rng, Particle& particle, const Scene& scene, const HandedPlaces& handed,
           std::size_t index) {
    particle.fields.clear();
    particle.fields["self.lifeRatio"] = Scalar(0.0);
    bool ok = true;
    if (init != nullptr && (!handed.at.empty() || !handed.spawns.empty())) {
        Scene handedScene = scene;
        if (!handed.at.empty()) {
            handedScene.handedAt = handed.at[index % handed.at.size()];
            handedScene.handedTurns = handed.turns;
        }
        if (!handed.spawns.empty()) {
            const auto& own = handed.spawns[index % handed.spawns.size()];
            handedScene.payload =
                [&own, outer = scene.payload](std::string_view name) -> std::optional<Value> {
                if (const auto it = own.find(std::string(name)); it != own.end())
                    return it->second;
                return outer ? outer(name) : std::nullopt;
            };
        }
        ok = init->Run(particle.fields, handedScene, rng);
    } else if (init != nullptr) {
        ok = init->Run(particle.fields, scene, rng);
    }
    const auto it = particle.fields.find("self.invLife");
    const f64 inv = it != particle.fields.end() ? it->second.v[0] : 0.0;
    // No ageing is no death. An infinite one is a life of no length, which its
    // first step ends: a spawner's one burst, not a head that lives on. Read
    // off a payload it is no lifetime at all: an element this reading was not
    // handed is 0, and its `rcp` says nothing.
    const bool unhanded = std::isinf(inv) && init != nullptr &&
                          (init->StoreDepends("self.invLife") & kPayload) != 0;
    particle.life = inv > 0.0 && !unhanded ? 1.0 / inv : std::numeric_limits<f64>::infinity();
    (void)model;
    (void)layer;
    return ok;
}

std::vector<u32> IndicesHanded(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                               u32 window) {
    constexpr f64 dt = kFrame;
    constexpr u32 kSeeds = 8;
    constexpr std::size_t kMost = 240;
    // Past a few an instance, a count running on over them stands in: an
    // every-Nth pattern reads the same, and the times it fires stay spread.
    constexpr std::size_t kFew = 8;
    std::vector<u32> out;
    std::size_t instances = 0;
    for (const i32 slotIndex : layer.parentEvents) {
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size())
            continue;
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(slotIndex)];
        if (slot.parentLayer < 0 ||
            static_cast<std::size_t>(slot.parentLayer) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(slot.parentLayer)];
        for (u32 seed = 0; seed < kSeeds; ++seed) {
            u32 kicks = 0;
            const auto countKicks = [&](const Evaluator& program) {
                for (const auto& [event, spawned] : program.Kicked())
                    if (event == slot.name || event == "__e_" + slot.name ||
                        program.Kicked().size() == 1)
                        kicks += spawned;
            };
            Scene scene;
            scene.calm = true;
            Fields fields;
            fields["self.lifeRatio"] = Scalar(0.0);
            Rng rng(kProbeSeed + seed);
            if (spawner.init) {
                Evaluator init(model, spawner, *spawner.init);
                init.Run(fields, scene, rng);
                countKicks(init);
            }
            bool dies = !spawner.evolve;
            if (spawner.evolve) {
                Evaluator evolve(model, spawner, *spawner.evolve);
                const auto inv = fields.find("self.invLife");
                const f32 lifeStep = static_cast<f32>(dt) *
                                     static_cast<f32>(inv != fields.end() ? inv->second.v[0] : 0.0);
                const bool writesLife = spawner.evolve->StoreOf("self.lifeRatio") >= 0;
                f32 lifeRatio = 0.0f;
                for (u32 frame = 0; frame < window && !dies; ++frame) {
                    scene.dt = dt;
                    scene.time = scene.effectAge = (frame + 1) * dt;
                    lifeRatio = std::min(1.0f, lifeRatio + lifeStep);
                    fields["self.lifeRatio"] = Scalar(lifeRatio);
                    evolve.Run(fields, scene, rng);
                    countKicks(evolve);
                    if (writesLife)
                        lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
                    dies = evolve.Killed() || !(lifeRatio < 1.0f);
                }
            }
            if (!dies)
                return {};
            ++instances;
            for (u32 i = 0; i < kicks; ++i)
                out.push_back(i);
        }
    }
    if (instances == 0 || out.size() > kFew * instances)
        return {};
    // Evenly thinned, each index keeping its share.
    if (out.size() > kMost) {
        std::vector<u32> thinned;
        for (std::size_t i = 0; i < kMost; ++i)
            thinned.push_back(out[i * out.size() / kMost]);
        out = std::move(thinned);
    }
    return out;
}

HandedPlaces HandedDown(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                        u32 instances, u32 depth, bool perSpawn) {
    HandedPlaces out;
    if (depth > kMostSpawners)
        return out;
    constexpr f64 dt = kFrame;
    // The most places kept, and spawns' elements: those kept evenly over
    // every spawn of every instance, so each instance weighs as many as it
    // spawns (twice the most kept, every other is dropped and from then
    // every other spawn is kept), then the most a reading takes.
    constexpr std::size_t kMostPlaces = 4096;
    constexpr std::size_t kMostSpawns = 256;
    // Q4's 900 Warcraft III units a second, in simulation units, as `ReadBake`
    // reads kicks flying.
    constexpr f64 kFlyingSpeed = 9.0;
    u64 spawnsSeen = 0, spawnStride = 1;
    // Each element's sum over the kicks that hand it, and their count.
    std::unordered_map<std::string, std::pair<Value, f64>> sums;
    for (const i32 slotIndex : layer.parentEvents) {
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size())
            continue;
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(slotIndex)];
        if (slot.parentLayer < 0 ||
            static_cast<std::size_t>(slot.parentLayer) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(slot.parentLayer)];
        bool hands = false;
        for (const corn_read::EventDecl& decl : spawner.eventDecls)
            hands = hands || !decl.payload.empty();
        if (!hands)
            continue;
        // Where its own spawner put it, and what it handed, for what it hands
        // on.
        const HandedPlaces above = HandedDown(model, spawner, instances, depth + 1);
        std::optional<Evaluator> init, evolve;
        if (spawner.init)
            init.emplace(model, spawner, *spawner.init);
        if (spawner.evolve)
            evolve.emplace(model, spawner, *spawner.evolve);
        // Whether it hands anything at rest; flying, its places are left out
        // (the trail behind the emitter is the emitter's own place).
        bool handedHere = false, flying = false;
        const auto collect = [&](const Evaluator& program) {
            for (const Evaluator::Handing& handing : program.Handed()) {
                if (handing.event != slot.name && handing.event != "__e_" + slot.name &&
                    program.Kicked().size() > 1)
                    continue;
                handedHere = handedHere || handing.count > 0;
                out.flying = out.flying || (flying && handing.count > 0);
                // Each spawn's own, where an element lerps over the step.
                if (perSpawn) {
                    for (u32 k = 0; k < handing.count; ++k) {
                        if (spawnsSeen++ % spawnStride != 0)
                            continue;
                        std::unordered_map<std::string, Value> own;
                        for (const auto& [name, value] : handing.elements)
                            if (name != "Position" && name != "Orientation")
                                own[name] = *handing.At(name, k);
                        out.spawns.push_back(std::move(own));
                        if (out.spawns.size() < 2 * kMostSpawns)
                            continue;
                        for (std::size_t i = 1; 2 * i < out.spawns.size(); ++i)
                            out.spawns[i] = std::move(out.spawns[2 * i]);
                        out.spawns.resize(kMostSpawns);
                        spawnStride *= 2;
                    }
                }
                for (const auto& [name, value] : handing.elements) {
                    if (name == "Position" || name == "Orientation")
                        continue;
                    auto& [sum, count] = sums[name];
                    sum.width = value.width;
                    sum.integral = value.integral;
                    for (u32 k = 0; k < handing.count; ++k)
                        for (std::size_t lane = 0; lane < 4; ++lane)
                            sum.v[lane] += handing.At(name, k)->v[lane];
                    count += handing.count;
                }
                if (flying || handing.elements.count("Position") == 0)
                    continue;
                out.turns = out.turns || handing.elements.count("Orientation") != 0;
                for (u32 k = 0; k < handing.count && out.at.size() < kMostPlaces; ++k) {
                    const Value& place = *handing.At("Position", k);
                    out.at.push_back({place.v[0], place.v[1], place.v[2]});
                }
            }
        };
        // Each instance from its birth, stepped as `StepSpawner` steps one,
        // the i-th its spawner's kicks hand: counted from 0 in each instance
        // of that spawner, where one dies.
        const std::vector<u32> indices = IndicesHanded(model, spawner);
        // At rest; and where that hands nothing (a trail by distance), flying
        // as `ReadBake` reads kicks.
        for (const f64 speed : {0.0, kFlyingSpeed}) {
            if (speed > 0.0 && handedHere)
                break;
            flying = speed > 0.0;
            for (u32 i = 0; i < instances; ++i) {
                Scene scene;
                scene.calm = true;
                scene.spawnIndex =
                    static_cast<f64>(indices.empty() ? i : indices[i % indices.size()]);
                if (!above.at.empty()) {
                    scene.handedAt = above.at[i % above.at.size()];
                    scene.handedTurns = above.turns;
                }
                if (!above.means.empty())
                    scene.payload = [&above](std::string_view name) -> std::optional<Value> {
                        const auto it = above.means.find(std::string(name));
                        return it != above.means.end() ? std::optional<Value>(it->second)
                                                       : std::nullopt;
                    };
                Fields fields;
                fields["self.lifeRatio"] = Scalar(0.0);
                Rng rng(kProbeSeed + i * kSeedStride);
                if (init) {
                    init->Run(fields, scene, rng);
                    collect(*init);
                }
                if (!evolve)
                    continue;
                const auto inv = fields.find("self.invLife");
                const f64 invLife = inv != fields.end() ? inv->second.v[0] : 0.0;
                const bool writesLife = spawner.evolve->StoreOf("self.lifeRatio") >= 0;
                // In f32, as the runtime sums it (`StepSpawner`).
                f32 lifeRatio = 0.0f;
                const f32 lifeStep = static_cast<f32>(dt) * static_cast<f32>(invLife);
                for (u32 frame = 0; frame < kSpawnerFrames; ++frame) {
                    scene.dt = dt;
                    scene.time = scene.effectAge = (frame + 1) * dt;
                    scene.emitter.t = {speed * scene.time, 0.0, 0.0};
                    lifeRatio = std::min(1.0f, lifeRatio + lifeStep);
                    fields["self.lifeRatio"] = Scalar(lifeRatio);
                    evolve->Run(fields, scene, rng);
                    collect(*evolve);
                    if (writesLife)
                        lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
                    if (evolve->Killed() || !(lifeRatio < 1.0f))
                        break;
                }
            }
        }
    }
    if (out.spawns.size() > kMostSpawns) {
        std::vector<std::unordered_map<std::string, Value>> thinned;
        for (std::size_t i = 0; i < kMostSpawns; ++i)
            thinned.push_back(std::move(out.spawns[i * out.spawns.size() / kMostSpawns]));
        out.spawns = std::move(thinned);
    }
    // In an order whose every prefix spans them all: a reading of fewer
    // births than spawns takes the first (a golden step, coprime to their
    // count).
    if (const std::size_t n = out.spawns.size(); n > 2) {
        constexpr f64 kSpreadStep = 0.618;
        std::size_t step = std::max<std::size_t>(1, static_cast<std::size_t>(n * kSpreadStep));
        while (std::gcd(step, n) != 1)
            ++step;
        std::vector<std::unordered_map<std::string, Value>> spread(n);
        for (std::size_t j = 0; j < n; ++j)
            spread[j] = std::move(out.spawns[(j * step) % n]);
        out.spawns = std::move(spread);
    }
    for (auto& [name, sum] : sums)
        if (sum.second > 0.0) {
            Value mean = sum.first;
            for (f64& x : mean.v)
                x /= sum.second;
            out.means[name] = mean;
        }
    return out;
}

} // namespace whiteout::flakes::corn_dag
