#pragma once

// What the stages of `FitLayer` share (CORN_FIT_REDESIGN.md §4.3). Each plan
// is written by the stage it is named under and only read by those after it.

#include "effect_draft.h"
#include "layer_role.h"
#include "ledger.h"
#include "noise_fit.h"
#include "shape_fit.h"

#include <set>
#include <unordered_map>

namespace whiteout::flakes::corn_fit {

/// A layer that persists (D§12.4) asks for a birth per frame at 60 Hz for
/// each slot of its pool, so one freed on any frame is filled on it.
constexpr f64 kRefill = 60.0;

struct LayerDraft {
    LayerDraft(const EffectDraft& effect, const corn_read::Layer& fitted, EffectFit& into,
               Role fittedAs, bool rides)
        : fx(effect), layer(fitted), own(into), as(RoleOf(fittedAs)), ride(rides),
          ledger(into.ledger, fitted.name) {}

    const EffectDraft& fx;
    const corn_read::Layer& layer;
    /// Where its fit and its ledger lines go.
    EffectFit& own;
    /// What the layer is fitted as.
    const LayerRole& as;
    /// A layer baked ones spawn rides them; otherwise it is read as its
    /// spawners were before the bake, where its heads are.
    bool ride;
    Ledger ledger;

    // ---- TakeRenderers ------------------------------------------------------
    /// Each enabled billboard renderer draws the layer's particles: its own
    /// records over the one motion, its own inputs and material (P1.15).
    /// Their draws are their own, where the source's renderers share each
    /// particle's.
    std::vector<const corn_read::Renderer*> billboards;
    /// Of them, the ribbon renderers: each fitted as one more billboard would
    /// be, and its records restated as the strip they lay (D§13).
    std::set<const corn_read::Renderer*> strips;

    // ---- FindParents --------------------------------------------------------
    /// How a baked particle kicks a layer that rides it: as it lives, as it
    /// moves (a trail by distance) or as it dies (D§7.4, D§7.3).
    enum class Ride { Lives, Moves, Dies };
    /// One baked particle the layer rides: its layer, its sprite among that
    /// layer's, and how often it kicks.
    struct Rider {
        std::string layer;
        std::size_t sprite = 0;
        Ride ride = Ride::Lives;
        f64 rate = 0.0; ///< A second; as it dies, a count.
    };
    struct Parents {
        std::vector<Rider> riders;
        /// What its spawners' kicks hand it, by element.
        std::unordered_map<std::string, corn_dag::Value> handed;
        /// Of its spawners, how many are baked and how many are not.
        u32 baked = 0, unbaked = 0;
        /// A sprite on an orbit turns its bone (F8): a rider that follows the
        /// effect's emitter would follow the bone's turn instead.
        bool turning = false;
        /// A rider laid by the distance its particle goes, which its host's
        /// motion adds to.
        bool hostMoves = false;
        /// Riding through relays (P3.3): their names, and the share they pass;
        /// what finds its head in a spatial layer follows it.
        std::vector<std::string> relays;
        f64 relayShare = 1.0;
        bool follows = false;
    } parents;

    // ---- ReadLayer ----------------------------------------------------------
    /// How the layer was read, for a second reading of the same (the team
    /// colour's), and what it read.
    corn_dag::ClassifyOptions classify;
    corn_dag::LayerReading reading;

    // ---- PlanBirths ---------------------------------------------------------
    struct BirthPlan {
        /// A rider's births are its parents' kicks: a rate at their mean (each
        /// sprite's own, `LayerFit::riding`), a burst at the stop at theirs.
        /// Their means and their most, and how many kick each way.
        f64 rideMean = 0.0, rideMost = 0.0, dieMean = 0.0, dieMost = 0.0;
        u32 rates = 0, deaths = 0;
        SpawnReading spawn;
        /// A trail by distance: births a sim unit flown, and a second besides.
        f64 perUnit = 0.0, besides = 0.0;
        /// What it births once the effect stops (D§7.3).
        Births::Stopped stopped;
        /// What the node's keyed multiplier reaches (D§14.3).
        bool rateReads = true, squirtsRead = true;
    } births;

    // ---- PlanLife -----------------------------------------------------------
    struct LifePlan {
        /// An immortal particle born at the start (D§12.4): the record keeps
        /// `kept` alive, each living one period of its streams.
        bool persist = false;
        u32 kept = 0;
        /// The record's life, a uniform range (D§8.1).
        f64 lifeLo = 0.0, lifeHi = 0.0;
    } lives;

    // ---- PlanFrame ----------------------------------------------------------
    struct FramePlan {
        /// The record keeps the world's axes on a child keyed to undo the
        /// host's turn (`Sc2ParticleSpec::worldAxes`).
        bool worldAxes = false;
        /// The motion in the record's axes (`TurnedBack`).
        corn_dag::MotionReading motion;
    } frame;

    // ---- PlanEmitter --------------------------------------------------------
    /// The record every renderer's look starts from: the layer's births, life
    /// and motion.
    cross::Sc2ParticleSpec base;
    struct EmitterPlan {
        /// An orbit's bones (F8, D§12.2); one that does not spin otherwise.
        std::vector<Spin> spins{Spin{}};
        ShapePlan shape;
        /// A random mass in pieces, each its low, its high and its weight.
        std::vector<std::array<f64, 3>> masses{{1.0, 1.0, 1.0}};
        NoisePlan noise;
    } emitter;

    // ---- FitLooks -----------------------------------------------------------
    LayerFit fit;
    /// Each record's share of the layer's births, record by record.
    std::vector<f64> weights;
};

// The stages, in the order `FitLayer` runs them. Each returns whether the
// layer goes on; one that stops it has said why in the ledger.

/// The renderers the role takes.
bool TakeRenderers(LayerDraft& d);
/// A weather effect, played under the patch its attributes were given (P2.8).
bool NoteWeather(LayerDraft& d);
/// A layer the bake takes (D§12.4) is its sprites, and done.
bool TakeBake(LayerDraft& d);
/// The baked particles it rides, and the relays it is spawned through.
bool FindParents(LayerDraft& d);
/// Its streams, its lifetime and its motion (`corn_dag::Classify`).
bool ReadLayer(LayerDraft& d);
/// Its births: its spawner's, its parents' kicks, or a trail's link.
bool PlanBirths(LayerDraft& d);
/// Its life, and the pool an immortal layer keeps (D§12.4).
bool PlanLife(LayerDraft& d);
/// What its motion loses, and the axes its record keeps.
bool PlanFrame(LayerDraft& d);
/// The base record: rate, life, shape, launch, forces, noise, mass.
bool PlanEmitter(LayerDraft& d);
/// Each renderer's records over the base (`look_draft.h`).
bool FitLooks(LayerDraft& d);
/// Each rider's births (`LayerFit::riding`).
bool RideParents(LayerDraft& d);
/// The layer's fit, into the effect's.
bool Commit(LayerDraft& d);

} // namespace whiteout::flakes::corn_fit
