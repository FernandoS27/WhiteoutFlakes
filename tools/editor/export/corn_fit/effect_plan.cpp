// The effect as it is played, and what is planned of it before any layer is
// fitted: its relays, its bakes, whether its host flies.

#include "effect_draft.h"

#include "bake.h"
#include "head_read.h"
#include "spawn_read.h"

#include <thread>

namespace whiteout::flakes::corn_fit {

EffectDraft::EffectDraft(const corn_read::EffectModel& source, const FitOptions& played)
    : options(played), model(source) {
    // The effect as the game plays it: its attributes as the game writes them.
    for (const auto& [name, value] : options.attributes)
        for (corn_read::Attribute& attribute : model.attributes)
            if (attribute.name == name)
                attribute.value = value;
    LeaveUnstarted(model);
    // With the node's multiplier keyed, the effect with it at 0, where the
    // effect reads it.
    if (options.gated)
        for (const corn_read::Attribute& attribute : model.attributes)
            if (attribute.name == "Game.EmissionRateMultiplier") {
                unrated = model;
                for (corn_read::Attribute& zeroed : unrated->attributes)
                    if (zeroed.name == attribute.name)
                        zeroed.value = {0.0f, 0.0f, 0.0f, 0.0f};
                break;
            }
    for (std::size_t layerIndex = 0; layerIndex < model.layers.size(); ++layerIndex)
        if (model.layers[layerIndex].Drawn())
            drawn.push_back(layerIndex);
    threads = std::min<std::size_t>(
        drawn.size(),
        options.threads != 0 ? options.threads : std::max(1u, std::thread::hardware_concurrency()));
    relayed.resize(model.eventSlots.size());
    bakes.resize(model.layers.size());
    bakeWhy.resize(model.layers.size());
    slotWhy.resize(model.layers.size());
    carrierLook.blend = corn_read::Blend::Add;
    each.resize(model.layers.size());
    lived.resize(model.layers.size());
    livedLedger.resize(model.layers.size());
}

void PlanRelays(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    const std::vector<std::size_t>& drawn = fx.drawn;
    std::vector<std::optional<Relayed>>& relayed = fx.relayed;
    // Each slot's first drawn child, which a relay may hand no place.
    std::vector<std::size_t> slots, child(model.eventSlots.size());
    for (const std::size_t layerIndex : drawn)
        for (const i32 slot : model.layers[layerIndex].parentEvents)
            if (slot >= 0 && static_cast<std::size_t>(slot) < model.eventSlots.size() &&
                std::find(slots.begin(), slots.end(), static_cast<std::size_t>(slot)) ==
                    slots.end()) {
                slots.push_back(static_cast<std::size_t>(slot));
                child[static_cast<std::size_t>(slot)] = layerIndex;
            }
    fx.OnEach(slots, [&](std::size_t slot) {
        relayed[slot] = RelayedBy(model, model.eventSlots[slot], model.layers[child[slot]]);
    });
}

void PlanBakes(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    const FitOptions& options = fx.options;
    const std::vector<std::size_t>& drawn = fx.drawn;
    const std::vector<std::optional<Relayed>>& relayed = fx.relayed;
    std::vector<std::optional<BakePlan>>& bakes = fx.bakes;
    std::vector<std::string>& bakeWhy = fx.bakeWhy;
    std::array<f32, 4> team{1.0f, 0.0118f, 0.0118f, 1.0f};
    for (const auto& [name, value] : options.attributes)
        if (name == "Game.TeamColor")
            team = value;
    fx.OnEach(drawn, [&](std::size_t layerIndex) {
        bakes[layerIndex] =
            PlanBake(model, model.layers[layerIndex], team, options.trail.nominal / kWc3Units);
    });
    // And the heads that draw nothing of a drawn layer (D§12.3), or of a
    // relay it is spawned through (P3.3).
    std::vector<std::size_t> heads;
    const auto addHead = [&](i32 layerIndex) {
        if (layerIndex >= 0 && static_cast<std::size_t>(layerIndex) < model.layers.size() &&
            !model.layers[static_cast<std::size_t>(layerIndex)].Drawn() &&
            std::find(heads.begin(), heads.end(), static_cast<std::size_t>(layerIndex)) ==
                heads.end())
            heads.push_back(static_cast<std::size_t>(layerIndex));
    };
    for (const std::size_t layerIndex : drawn)
        for (const i32 slot : model.layers[layerIndex].parentEvents) {
            if (slot < 0 || static_cast<std::size_t>(slot) >= model.eventSlots.size())
                continue;
            addHead(model.eventSlots[static_cast<std::size_t>(slot)].parentLayer);
            if (const std::optional<Relayed>& relay = relayed[static_cast<std::size_t>(slot)])
                addHead(static_cast<i32>(relay->head));
        }
    fx.OnEach(heads, [&](std::size_t head) {
        bakes[head] = PlanBake(model, model.layers[head], team, options.trail.nominal / kWc3Units,
                               &bakeWhy[head]);
        // Or one that lives and dies turning about the z, as slots.
        if (!bakes[head])
            bakes[head] = PlanSlots(model, model.layers[head], options.trail.nominal / kWc3Units,
                                    &fx.slotWhy[head]);
    });
    // A drawn layer's drawn spawner the bake left, as slots where it is one.
    std::vector<std::size_t> drawnHeads;
    for (const std::size_t layerIndex : drawn)
        for (const i32 slot : model.layers[layerIndex].parentEvents) {
            if (slot < 0 || static_cast<std::size_t>(slot) >= model.eventSlots.size())
                continue;
            const i32 head = model.eventSlots[static_cast<std::size_t>(slot)].parentLayer;
            if (head >= 0 && static_cast<std::size_t>(head) < model.layers.size() &&
                model.layers[static_cast<std::size_t>(head)].Drawn() &&
                !bakes[static_cast<std::size_t>(head)] &&
                std::find(drawnHeads.begin(), drawnHeads.end(), static_cast<std::size_t>(head)) ==
                    drawnHeads.end())
                drawnHeads.push_back(static_cast<std::size_t>(head));
        }
    fx.OnEach(drawnHeads, [&](std::size_t head) {
        bakes[head] = PlanSlots(model, model.layers[head], options.trail.nominal / kWc3Units,
                                &fx.slotWhy[head]);
    });
}

void PlanFlight(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    const FitOptions& options = fx.options;
    const std::vector<std::size_t>& drawn = fx.drawn;
    f64& nominal = fx.nominal;
    bool& flies = fx.flies;
    // The host flies where the game's missile data names it, or where a
    // spawner has no rate standing (at most its start's burst) and one flying
    // (a trail by distance): its trails are then read flying at the nominal
    // speed (D§7.4). Otherwise it stands, as what an effect hangs on mostly
    // does.
    nominal = options.trail.nominal / kWc3Units;
    flies = !options.trail.named.empty() || options.trail.played;
    for (const std::size_t layerIndex : drawn) {
        if (flies || !BirthsFollowEmitter(model, model.layers[layerIndex]))
            continue;
        if (const SpawnReading still = ReadSpawn(model, model.layers[layerIndex]);
            still.steady && still.rate > 0.0)
            continue;
        const SpawnReading flown = ReadSpawn(model, model.layers[layerIndex], nominal);
        flies = flown.steady && flown.rate > 0.0;
    }
}

} // namespace whiteout::flakes::corn_fit
