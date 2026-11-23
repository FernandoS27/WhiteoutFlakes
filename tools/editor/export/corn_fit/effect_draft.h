#pragma once

// What the stages of `FitEffect` share (CORN_FIT_REDESIGN.md §4.2): the effect
// as it is played and what is planned of it before any layer is fitted, then
// each layer's fit as the stages leave it.

#include "bake.h"
#include "fit_common.h"
#include "head_read.h"

#include <atomic>
#include <thread>

namespace whiteout::flakes::corn_fit {

struct EffectDraft {
    /// The effect as the game plays it (its attributes as the game writes
    /// them), its drawn layers, and what each vector below holds per layer or
    /// event slot, empty.
    EffectDraft(const corn_read::EffectModel& source, const FitOptions& played);

    const FitOptions& options;
    corn_read::EffectModel model;
    /// With the node's multiplier keyed, the effect with it at 0, where the
    /// effect reads it.
    std::optional<corn_read::EffectModel> unrated;
    /// The drawn layers, by index.
    std::vector<std::size_t> drawn;
    std::size_t threads = 1;

    // ---- The plan: read-only once layers are fitted ------------------------
    /// The relays drawn layers are spawned through (P3.3), by event slot.
    std::vector<std::optional<Relayed>> relayed;
    /// The layers the bake takes (D§12.4), by layer. `BakeLives` adds those
    /// it bakes life by life, for what they spawn (`RideLives`).
    std::vector<std::optional<BakePlan>> bakes;
    /// Why it takes no head offered it.
    std::vector<std::string> bakeWhy;
    /// Per layer: why a head that lays a trail is no slots (`PlanSlots`).
    std::vector<std::string> slotWhy;
    /// The speed its trails are read at, in sim units a second, and whether
    /// the host flies (`PlanFlight`).
    f64 nominal = 0.0;
    bool flies = false;
    /// What a carrier's records draw with: a renderer that reads nothing.
    corn_read::Renderer carrierLook;

    // ---- The fit: a slot a layer, each stage's to change -------------------
    /// Each layer's fit and ledger, gathered in the effect's order.
    std::vector<EffectFit> each;
    /// The heads that live and die, as keyed bones, and their ledger lines.
    std::vector<std::optional<LayerFit>> lived;
    std::vector<std::vector<LedgerLine>> livedLedger;

    /// @p layer in `unrated`: a reading orders a layer and its spawner by
    /// where they stand in one model (`ReadSpawn`).
    const corn_read::Layer& UnratedLayer(const corn_read::Layer& layer) const {
        return unrated->layers[static_cast<std::size_t>(&layer - model.layers.data())];
    }

    /// @p one on each index of @p list, on the fit's threads.
    template <class One>
    void OnEach(const std::vector<std::size_t>& list, const One& one) const {
        std::atomic<std::size_t> next{0};
        const auto work = [&] {
            for (std::size_t k = next++; k < list.size(); k = next++)
                one(list[k]);
        };
        std::vector<std::thread> pool;
        for (std::size_t t = 1; t < std::min(threads, list.size()); ++t)
            pool.emplace_back(work);
        work();
        for (std::thread& t : pool)
            t.join();
    }
};

/// What a layer is fitted as: drawn; a head that draws nothing, fitted on a
/// renderer that reads nothing to carry a drawn layer's trail (P3.1); or that
/// trail, born at its head's place and nothing of its own (D§7.4).
enum class Role { Drawn, Carrier, Trail };

/// @p layer's fit and ledger into @p own. @p ride: a layer baked ones spawn
/// rides them; otherwise it is read as its spawners were before the bake,
/// where its heads are.
void FitLayer(const EffectDraft& fx, const corn_read::Layer& layer, EffectFit& own,
              Role role = Role::Drawn, bool ride = true);

// The stages, in the order `FitEffect` runs them.

/// The relays drawn layers are spawned through (P3.3).
void PlanRelays(EffectDraft& fx);
/// The layers the bake takes (D§12.4), and the heads that draw nothing of a
/// drawn layer or of its relay (D§12.3).
void PlanBakes(EffectDraft& fx);
/// Whether the host flies, and so how its trails are read (D§7.4).
void PlanFlight(EffectDraft& fx);
/// Each drawn layer on its own (its fit reads the plan alone), on threads.
void FitLayers(EffectDraft& fx);
/// A layer riding heads that draw nothing whose riding reading does not
/// cross, read as before their bake (D§12.3): where its heads are.
void RefitUnridden(EffectDraft& fx);
/// A drawn layer no record carries, of few particles born at set times that
/// live and die, baked life by life (D§12.4): quads keyed per clip.
void BakeLives(EffectDraft& fx);
/// What a layer baked life by life spawns (D§7.4): on its quads' place
/// bones, laid from each quad's birth to its death.
void RideLives(EffectDraft& fx);
/// A drawn layer no record carries, born at a steady rate, baked as quads
/// that each live one sampled life again and again on a loop they share
/// (D§12.4).
void BakeRates(EffectDraft& fx);
/// Followers of heads that live and die (D§12.3, P3.3) on those heads' keyed
/// bones.
void FollowHeads(EffectDraft& fx);
/// Heads born once together that lay a trail (D§12.3): bones keyed per clip
/// over their life, their riders laid from their birth to their death.
void LiveHeads(EffectDraft& fx);
/// Trail children (D§7.4, P2.5) behind the heads that lay them.
void LayTrails(EffectDraft& fx);
/// Every record StarCraft II steps by Euler, set for that step (D§9.1, H6).
void MeetEulerStep(EffectDraft& fx);
/// The effect's fit: its layers in order, then the heads they ride.
EffectFit Gather(EffectDraft& fx);

} // namespace whiteout::flakes::corn_fit
