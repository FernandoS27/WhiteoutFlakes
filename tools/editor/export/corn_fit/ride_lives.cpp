// What a layer baked life by life spawns (D§12.4, D§7.4): on its quads' place
// bones, laid from each quad's birth to its death. Resurrection's runes shed
// their sparkles as they circle up.

#include "effect_draft.h"

#include "bake.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// The bake of lives @p layerIndex is, born once: its riders are laid over
/// that one life. None for any other layer.
const BakePlan* LivesOnce(const EffectDraft& fx, i32 layerIndex) {
    if (layerIndex < 0 || static_cast<std::size_t>(layerIndex) >= fx.bakes.size() ||
        !fx.bakes[static_cast<std::size_t>(layerIndex)])
        return nullptr;
    const BakePlan& plan = *fx.bakes[static_cast<std::size_t>(layerIndex)];
    return plan.lives > 0.0 && plan.births.squirts.size() == 1 && plan.births.period <= 0.0
               ? &plan
               : nullptr;
}

} // namespace

void RideLives(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    // The drawn layers such bakes spawn, and nothing else does.
    std::vector<std::size_t> spawned;
    for (const std::size_t layerIndex : fx.drawn) {
        const std::vector<i32>& slots = model.layers[layerIndex].parentEvents;
        if (!slots.empty() && std::all_of(slots.begin(), slots.end(), [&](i32 slot) {
                return slot >= 0 && static_cast<std::size_t>(slot) < model.eventSlots.size() &&
                       LivesOnce(fx,
                                 model.eventSlots[static_cast<std::size_t>(slot)].parentLayer) !=
                           nullptr;
            }))
            spawned.push_back(layerIndex);
    }
    fx.OnEach(spawned, [&](std::size_t layerIndex) {
        const corn_read::Layer& layer = model.layers[layerIndex];
        // Riding does not cross: it stays where its heads were read to be.
        EffectFit ridden;
        FitLayer(fx, layer, ridden);
        if (ridden.layers.empty() || ridden.layers.front().riding.empty())
            return;
        f64 lives = 0.0;
        for (LayerFit::Ride& ride : ridden.layers.front().riding)
            for (const i32 slot : layer.parentEvents) {
                const i32 parent = model.eventSlots[static_cast<std::size_t>(slot)].parentLayer;
                const BakePlan* plan = LivesOnce(fx, parent);
                if (model.layers[static_cast<std::size_t>(parent)].name != ride.layer)
                    continue;
                lives = plan->lives;
                for (std::vector<Births>* list : {&ride.births, &ride.strips})
                    for (Births& births : *list) {
                        births.delay = plan->births.squirts.front().first;
                        births.lasts = plan->lives;
                        births.squirts.clear();
                        births.first = false;
                    }
            }
        char line[160];
        std::snprintf(line, sizeof line,
                      "spawn timing: the quads it rides live and die: laid from their birth to "
                      "their death, %.2f s, in each clip they are born in",
                      lives);
        ridden.ledger.push_back({layer.name, line});
        fx.each[layerIndex] = std::move(ridden);
    });
}

} // namespace whiteout::flakes::corn_fit
