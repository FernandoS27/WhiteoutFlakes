// A particle as its layer's init leaves it, and what its spawners hand it.

#include "births.h"

#include "dag_values.h"

#include <algorithm>
#include <limits>
#include <string_view>

namespace whiteout::flakes::corn_dag {

bool Birth(const corn_read::EffectModel& model, const corn_read::Layer& layer, Evaluator* init,
           Rng rng, Particle& particle, const Scene& scene, const HandedPlaces& handed,
           std::size_t index) {
    particle.fields.clear();
    particle.fields["self.lifeRatio"] = Scalar(0.0);
    bool ok = true;
    if (init != nullptr && !handed.at.empty()) {
        Scene handedScene = scene;
        handedScene.handedAt = handed.at[index % handed.at.size()];
        handedScene.handedTurns = handed.turns;
        ok = init->Run(particle.fields, handedScene, rng);
    } else if (init != nullptr) {
        ok = init->Run(particle.fields, scene, rng);
    }
    const auto it = particle.fields.find("self.invLife");
    const f64 inv = it != particle.fields.end() ? it->second.v[0] : 0.0;
    particle.life =
        inv > 0.0 && std::isfinite(inv) ? 1.0 / inv : std::numeric_limits<f64>::infinity();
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
                        u32 instances, u32 depth) {
    HandedPlaces out;
    if (depth > kMostSpawners)
        return out;
    constexpr f64 dt = kFrame;
    // The most places kept.
    constexpr std::size_t kMostPlaces = 4096;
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
        const auto collect = [&](const Evaluator& program) {
            for (const Evaluator::Handing& handing : program.Handed()) {
                if (handing.event != slot.name && handing.event != "__e_" + slot.name &&
                    program.Kicked().size() > 1)
                    continue;
                for (const auto& [name, value] : handing.elements) {
                    if (name == "Position" || name == "Orientation")
                        continue;
                    auto& [sum, count] = sums[name];
                    sum.width = value.width;
                    sum.integral = value.integral;
                    for (std::size_t lane = 0; lane < 4; ++lane)
                        sum.v[lane] += value.v[lane] * handing.count;
                    count += handing.count;
                }
                const auto place = handing.elements.find("Position");
                if (place == handing.elements.end())
                    continue;
                out.turns = out.turns || handing.elements.count("Orientation") != 0;
                for (u32 k = 0; k < handing.count && out.at.size() < kMostPlaces; ++k)
                    out.at.push_back({place->second.v[0], place->second.v[1], place->second.v[2]});
            }
        };
        // Each instance from its birth, stepped as `StepSpawner` steps one,
        // the i-th its spawner's kicks hand: counted from 0 in each instance
        // of that spawner, where one dies.
        const std::vector<u32> indices = IndicesHanded(model, spawner);
        for (u32 i = 0; i < instances; ++i) {
            Scene scene;
            scene.calm = true;
            scene.spawnIndex = static_cast<f64>(indices.empty() ? i : indices[i % indices.size()]);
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
