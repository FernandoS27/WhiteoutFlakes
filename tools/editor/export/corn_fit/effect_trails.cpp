// Trail children (D§7.4, P2.5): a crossed layer that each particle of one other
// kicks as it lives is laid behind each of them, as StarCraft II's trail link
// lays it, where those heads move. A head that crosses lays it itself; one that
// draws nothing, or lays another's already, has twins that draw nothing.

#include "effect_draft.h"

#include "bake.h"
#include "head_read.h"
#include "spawn_read.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// @p spec drawing nothing: a head that only lays its trail (P3.1).
void Hide(cross::Sc2ParticleSpec& spec) {
    m3::ParticleEmitter& record = spec.record;
    for (auto* size : {&record.sizeAnimation, &record.sizeRandomAnimation}) {
        size->initValue = {0.0f, 0.0f, 0.0f};
        size->animId = 0;
    }
    record.sizeRandomEnable = 0;
    for (auto* colour : {&record.colorStart, &record.colorMid, &record.colorEnd,
                         &record.colorStartRandom, &record.colorMidRandom, &record.colorEndRandom})
        colour->initValue.a = 0;
    spec.look = cross::Sc2Look{};
    spec.look.blend = m3::BlendMode::AlphaAdd;
    record.flags &= ~m3::ParticleFlag::Sort;
    spec.colourKeys.clear();
    spec.coverageKeys.clear();
}

/// A trail as it was laid behind its heads, for what its ledger says of it.
struct TrailLaid {
    const std::string& head;  ///< Its head's name.
    f64 rate;                 ///< Its births a second, a head.
    const std::string& relay; ///< The relay it is spawned through, where one is;
    f64 share;                ///< the share of the head's kicks that passes on;
    bool first;               ///< and whether the head's first kick is among them.
    u32 twins;                ///< Records that draw nothing, twins of the head's.
    bool ownHeads;            ///< Its heads cross, and lay it themselves.
    f64 off;                  ///< How far off its head's place it is born.
    bool spaces;              ///< Its heads' space is not its own in the source.
    const std::string& slots; ///< Why its heads are no slots (`PlanSlots`).
    bool turned;              ///< Its launch has a direction.
    f64 asked;                ///< What its heads ask for, a second.
};

/// An offset from its head's place under this is not said.
constexpr f64 kOffsetTolerance = 1e-3;
/// StarCraft II queues at most 128 for a child between its updates.
constexpr f64 kTrailQueue = 128.0;

/// What the ledger says of @p laid, each line through @p note.
template <class Note>
void NoteTrail(const TrailLaid& laid, const Note& note) {
    char line[260];
    std::snprintf(line, sizeof line,
                  "spawn timing: laid behind each of its heads as they move, StarCraft II's "
                  "trail children: %.1f a second a head, their mean over its life (%s); "
                  "what one step births stands together (D§7.4)",
                  laid.rate, laid.head.c_str());
    note(line);
    if (!laid.relay.empty()) {
        std::snprintf(line, sizeof line,
                      "spawn timing: spawned through %s, which draws nothing and passes on "
                      "%.3f of %s's kicks where they are (P3.3)",
                      laid.relay.c_str(), laid.share, laid.head.c_str());
        note(line);
        // StarCraft II's trail count starts at 0 and lays one past 1.
        if (laid.first) {
            std::snprintf(line, sizeof line,
                          "spawn timing: the head's first kick, as it is born, is passed on: "
                          "StarCraft II's trail lays its first %.2f s after its head's birth",
                          1.0 / laid.rate);
            note(line);
        }
    }
    if (laid.twins > 0) {
        std::snprintf(line, sizeof line, "%u record(s) that draw nothing, twins of %s's",
                      laid.twins, laid.head.c_str());
        note(std::string(laid.ownHeads ? "spawn timing: its heads lay another trail too: they are "
                                       : "spawn timing: its heads draw nothing: they are ") +
             line + (laid.ownHeads ? ", on draws of their own" : " (P3.1)"));
    }
    if (laid.off > kOffsetTolerance) {
        std::snprintf(line, sizeof line,
                      "shape: born %.3f off its head's place: at it, the head's records' "
                      "place",
                      laid.off);
        note(line);
    }
    if (laid.spaces)
        note("frame: laid in its heads' space, which is not its own in the source" +
             (laid.slots.empty() ? std::string() : "; its heads are no slots: " + laid.slots));
    if (laid.turned)
        note("velocity: StarCraft II scales a trail child's launch axis by axis by a random "
             "direction");
    if (laid.asked / kFramesPerSecond > kTrailQueue) {
        std::snprintf(line, sizeof line,
                      "spawn timing: its heads ask for up to %.0f a frame at 30 a second, "
                      "past the 128 StarCraft II queues: the rest are dropped",
                      laid.asked / kFramesPerSecond);
        note(line);
    }
}

} // namespace

void LayTrails(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    const std::vector<std::size_t>& drawn = fx.drawn;
    const std::vector<std::optional<Relayed>>& relayed = fx.relayed;
    const std::vector<std::optional<BakePlan>>& bakes = fx.bakes;
    std::vector<EffectFit>& each = fx.each;
    struct Trailing {
        std::size_t child = 0, head = 0;
        f64 rate = 0.0;
        EffectFit heads, trail;
        /// The relay it is spawned through (`RelayShare`), where one is, and
        /// the share of the head's kicks it passes on.
        std::string relay;
        f64 share = 0.0;
        bool first = false;
    };
    std::vector<Trailing> trailing;
    const auto crossedFit = [&](std::size_t layerIndex) -> LayerFit* {
        if (each[layerIndex].layers.empty())
            return nullptr;
        LayerFit& fit = each[layerIndex].layers.front();
        return fit.sprites.empty() && fit.riding.empty() && !fit.particles.empty() ? &fit : nullptr;
    };
    for (const std::size_t layerIndex : drawn) {
        const corn_read::Layer& layer = model.layers[layerIndex];
        if (crossedFit(layerIndex) == nullptr || layer.parentEvents.size() != 1)
            continue;
        const i32 slotIndex = layer.parentEvents[0];
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size())
            continue;
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(slotIndex)];
        const i32 spawnerIndex = slot.parentLayer;
        if (spawnerIndex < 0 || static_cast<std::size_t>(spawnerIndex) >= model.layers.size() ||
            bakes[static_cast<std::size_t>(spawnerIndex)])
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(spawnerIndex)];
        if (const f64 rate = TrailRate(model, spawner, slot); rate > 0.0) {
            trailing.push_back({layerIndex, static_cast<std::size_t>(spawnerIndex), rate, {}, {}});
            continue;
        }
        // Or through a relay its head's kicks spawn (P3.3).
        const std::optional<Relayed>& relay = relayed[static_cast<std::size_t>(slotIndex)];
        if (!relay || relay->follows || bakes[relay->head])
            continue;
        if (const f64 rate =
                TrailRate(model, model.layers[relay->head], model.eventSlots[relay->headSlot]);
            rate > 0.0)
            trailing.push_back({layerIndex,
                                relay->head,
                                rate * relay->share,
                                {},
                                {},
                                spawner.name,
                                relay->share,
                                relay->first});
    }
    // A head laid as a trail itself keeps its children where they cross: its
    // records are replaced as it is laid.
    {
        std::vector<bool> laid(model.layers.size(), false);
        for (const Trailing& pairing : trailing)
            laid[pairing.child] = true;
        std::erase_if(trailing, [&](const Trailing& pairing) { return laid[pairing.head]; });
    }
    {
        std::vector<std::size_t> which(trailing.size());
        for (std::size_t t = 0; t < which.size(); ++t)
            which[t] = t;
        fx.OnEach(which, [&](std::size_t t) {
            Trailing& pairing = trailing[t];
            if (crossedFit(pairing.head) == nullptr)
                FitLayer(fx, model.layers[pairing.head], pairing.heads, Role::Carrier);
            FitLayer(fx, model.layers[pairing.child], pairing.trail, Role::Trail);
        });
    }
    for (const Trailing& pairing : trailing) {
        each[pairing.child].framed =
            each[pairing.child].framed || pairing.trail.framed || pairing.heads.framed;
        each[pairing.child].bySpeed =
            each[pairing.child].bySpeed || pairing.trail.bySpeed || pairing.heads.bySpeed;
    }
    std::vector<bool> laying(model.layers.size(), false);
    for (Trailing& pairing : trailing) {
        const corn_read::Layer& layer = model.layers[pairing.child];
        const std::string& headName = model.layers[pairing.head].name;
        std::vector<LedgerLine>& lines = each[pairing.child].ledger;
        const auto note = [&](std::string what) { lines.push_back({layer.name, std::move(what)}); };
        LayerFit* own = crossedFit(pairing.head);
        const LayerFit* head = own != nullptr                 ? own
                               : pairing.heads.layers.empty() ? nullptr
                                                              : &pairing.heads.layers.front();
        // Why a fit did not cross, without its "not carried": the child still
        // crosses, as it did.
        const auto whyNot = [](const std::vector<LedgerLine>& from) {
            for (const LedgerLine& ledgerLine : from)
                if (const std::size_t at = ledgerLine.what.find(": not carried");
                    at != std::string::npos)
                    return ledgerLine.what.substr(0, at);
            return std::string("its fit is empty");
        };
        if (head == nullptr) {
            note("spawn timing: born where its heads are read to be, as they do not cross "
                 "(D§7.4): " +
                 headName + ", " + whyNot(pairing.heads.ledger));
            continue;
        }
        // Heads that stand lay it where they stand: as it crosses already.
        bool moves = false;
        f64 lives = 0.0;
        for (const cross::Sc2ParticleSpec& spec : head->particles) {
            moves = moves || spec.record.initialSpeed.initValue > 0.0f ||
                    spec.record.initialSpeedRandom.initValue > 0.0f || spec.record.gravity != 0.0f;
            lives = std::max<f64>({lives, spec.record.lifetime.initValue,
                                   spec.record.lifetimeRandom.initValue});
        }
        if (!moves)
            continue;
        // Heads gone in a few steps would lay it in as many clumps: it
        // crosses as read, born where their kicks hand its places.
        if (lives * kFramesPerSecond < kFewestTrailSteps) {
            char line[220];
            std::snprintf(line, sizeof line,
                          "spawn timing: its heads (%s) live %.2f s, under %.0f steps at 30 a "
                          "second: laid behind them it would stand in as many clumps; born where "
                          "their kicks hand its places (D§7.4)",
                          headName.c_str(), lives, kFewestTrailSteps);
            note(line);
            continue;
        }
        std::size_t billboards = 0;
        for (const corn_read::Renderer& renderer : layer.renderers)
            billboards +=
                renderer.enabled && renderer.cls == corn_read::RendererClass::Billboard ? 1 : 0;
        const LayerFit* kid =
            pairing.trail.layers.empty() ? nullptr : &pairing.trail.layers.front();
        if (kid == nullptr || kid->particles.size() != billboards) {
            note("spawn timing: born where its heads are read to be, as laid behind them it does "
                 "not cross (D§7.4): " +
                 (kid == nullptr ? whyNot(pairing.trail.ledger)
                                 : std::string("its shape takes more than a record a billboard")));
            continue;
        }
        // A record per billboard and head record, where the head record is:
        // the trail takes each head's place in its record's space.
        const std::size_t headRecords = head->particles.size();
        LayerFit out{kid->layer, {}};
        f64 off = 0.0;
        bool spaces = false, turned = false;
        f64 asked = 0.0;
        for (std::size_t billboard = 0; billboard < kid->particles.size(); ++billboard)
            for (std::size_t headRecord = 0; headRecord < headRecords; ++headRecord) {
                const cross::Sc2ParticleSpec& headSpec = head->particles[headRecord];
                cross::Sc2ParticleSpec copy = kid->particles[billboard];
                off = std::max<f64>(off, std::sqrt(copy.offset.x * copy.offset.x +
                                                   copy.offset.y * copy.offset.y +
                                                   copy.offset.z * copy.offset.z));
                copy.offset = headSpec.offset;
                copy.worldAxes = headSpec.worldAxes;
                copy.coneTurns = copy.coneTurns && headSpec.worldAxes;
                m3::ParticleEmitter& record = copy.record;
                const auto world = [](const m3::ParticleEmitter& emitter) {
                    return (emitter.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                           m3::ParticleAdditionalFlag::None;
                };
                spaces = spaces || world(record) != world(headSpec.record);
                if (world(headSpec.record))
                    record.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
                else
                    record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
                turned = turned || record.initialSpeed.initValue > 0.0f ||
                         record.initialSpeedRandom.initValue > 0.0f;
                record.emissionRate.initValue = 0.0f;
                record.emissionRate.animId = 0;
                const f64 life =
                    std::max(record.lifetime.initValue, record.lifetimeRandom.initValue);
                record.maxParticles =
                    static_cast<u32>(std::ceil(pairing.rate * headSpec.record.maxParticles *
                                               (life + kPoolSlack))) +
                    kPoolSpare;
                if (billboard == 0)
                    asked += pairing.rate * headSpec.record.maxParticles;
                out.particles.push_back(std::move(copy));
                out.births.emplace_back();
                out.fades.push_back(billboard < kid->fades.size() ? kid->fades[billboard] : Fade{});
                out.trails.emplace_back();
            }
        const auto lay = [&](cross::Sc2ParticleSpec& spec) {
            spec.record.flags |= m3::ParticleFlag::SpawnTrailingParticles;
            spec.record.trailEmissionRate.initValue = static_cast<f32>(pairing.rate);
            spec.record.trailChance = 1.0f;
        };
        // The heads that cross lay the first billboard's; twins the rest.
        u32 twins = 0;
        const bool itself = own != nullptr && !laying[pairing.head];
        for (std::size_t billboard = 0; billboard < kid->particles.size(); ++billboard)
            for (std::size_t headRecord = 0; headRecord < headRecords; ++headRecord) {
                const LayerFit::Trail link{kid->layer, billboard * headRecords + headRecord};
                if (billboard == 0 && itself) {
                    own->trails.resize(own->particles.size());
                    lay(own->particles[headRecord]);
                    own->trails[headRecord] = link;
                    continue;
                }
                cross::Sc2ParticleSpec twin = head->particles[headRecord];
                Hide(twin);
                lay(twin);
                out.particles.push_back(std::move(twin));
                out.births.push_back(headRecord < head->births.size() ? head->births[headRecord]
                                                                      : Births{});
                out.fades.emplace_back();
                out.trails.push_back(link);
                ++twins;
            }
        laying[pairing.head] = laying[pairing.head] || itself;
        // Its own reading's lines, and the trail's.
        lines = std::move(pairing.trail.ledger);
        NoteTrail({headName, pairing.rate, pairing.relay, pairing.share, pairing.first, twins,
                   own != nullptr, off, spaces, fx.slotWhy[pairing.head], turned, asked},
                  note);
        each[pairing.child].layers.front() = std::move(out);
    }
}

} // namespace whiteout::flakes::corn_fit
