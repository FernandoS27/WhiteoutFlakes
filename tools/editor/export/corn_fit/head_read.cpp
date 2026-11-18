// Heads that draw nothing: relays, the places they file, their paths (D§12.3,
// P3.3).

#include "head_read.h"

#include "spawn_read.h"

#include <cstdlib>
#include <string_view>

namespace whiteout::flakes::corn_fit {

std::vector<std::string> SpatialLayers(const corn_read::Layer& layer, std::string_view call) {
    std::vector<std::string> out;
    for (const auto* program : {&layer.init, &layer.evolve})
        if (*program)
            for (const corn_read::DagNode& n : (*program)->nodes)
                if (n.op == corn_read::NodeOp::Call && n.name == call && !n.object.empty() &&
                    std::find(out.begin(), out.end(), n.object) == out.end())
                    out.push_back(n.object);
    return out;
}

namespace {

/// The seeds a head's reading is taken over.
constexpr u32 kSeeds = 8;

/// The share of @p head's kicks of @p headSlot that @p relay, which they
/// spawn, passes on to @p slot: a layer that draws nothing and kicks only as
/// it is born, handing on the place it was handed, so what it spawns is born
/// where @p head kicked (P3.3: Starfall's puffs, every fifth of a falling
/// star's). Each head instance hands its kicks their running index from 0
/// (`IndicesHanded`), which the relay may test; the share is over those of
/// eight seeds. 0 where @p relay is no such layer. @p first: it passes on
/// the first, which a head kicks as it is born. @p follows: it hands no
/// place, and @p child finds its place in a spatial layer @p head files
/// (Lightning Shield's sparks, on their orb as it goes).
f64 RelayShare(const corn_read::EffectModel& model, const corn_read::Layer& head,
               const corn_read::EventSlot& headSlot, const corn_read::Layer& relay,
               const corn_read::EventSlot& slot, const corn_read::Layer* child, bool& first,
               bool& follows) {
    first = follows = false;
    if (relay.Drawn() || relay.parentEvents.size() != 1 || !relay.init)
        return 0.0;
    constexpr u32 kMostKicks = 4096;
    constexpr u64 kSeed = kProbeSeed;
    // The frames the relay is stepped, and each head.
    constexpr u32 kRelayFrames = 8;
    constexpr u32 kHeadFrames = 180;
    // What the relay kicks for the i-th of a head's kicks; none as it lives.
    std::vector<u32> passes;
    const auto passed = [&](u32 i) -> std::optional<u32> {
        while (passes.size() <= i) {
            const SpawnerKicks relayKicks =
                StepSpawner(model, relay, slot, 0, kRelayFrames, kSeed, 1.0, kNeverStops, 0.0,
                            static_cast<f64>(passes.size()));
            if (!relayKicks.why.empty() ||
                std::any_of(relayKicks.frames.begin(), relayKicks.frames.end(),
                            [](u32 n) { return n > 0; }))
                return std::nullopt;
            passes.push_back(relayKicks.atBirth);
        }
        return passes[i];
    };
    if (!passed(0))
        return 0.0;
    u64 kicks = 0, passedOn = 0;
    for (u32 seed = 0; seed < kSeeds; ++seed) {
        const SpawnerKicks headKicks =
            StepSpawner(model, head, headSlot, 0, kHeadFrames, kSeed + seed);
        if (!headKicks.why.empty())
            return 0.0;
        u64 count = headKicks.atBirth;
        for (const u32 f : headKicks.frames)
            count += f;
        count = std::min<u64>(count, kMostKicks);
        for (u32 i = 0; i < count; ++i) {
            const std::optional<u32> p = passed(i);
            if (!p)
                return 0.0;
            passedOn += *p;
        }
        kicks += count;
    }
    if (kicks == 0 || passedOn == 0)
        return 0.0;
    // It hands on the place it was handed: a kick it passes, read handed a
    // place off the emitter, hands that place.
    u32 passing = 0;
    while (passing < passes.size() && passes[passing] == 0)
        ++passing;
    corn_dag::Evaluator init(model, relay, *relay.init);
    corn_dag::Fields fields;
    fields["self.lifeRatio"] = corn_dag::Value{};
    corn_dag::Rng rng(kSeed);
    corn_dag::Scene scene;
    scene.calm = true;
    scene.spawnIndex = static_cast<f64>(passing);
    constexpr std::array<f64, 3> kMark{1.25, -2.5, 3.75};
    scene.handedAt = kMark;
    if (!init.Run(fields, scene, rng))
        return 0.0;
    bool filed = false;
    if (child != nullptr) {
        const std::vector<std::string> files = SpatialLayers(head, "insert");
        for (const std::string& s : SpatialLayers(*child, "closestF3"))
            filed = filed || std::find(files.begin(), files.end(), s) != files.end();
    }
    bool hands = false;
    // How far from the mark a place handed on may lie and be it.
    constexpr f64 kMarkTolerance = 1e-6;
    for (const corn_dag::Evaluator::Handing& handing : init.Handed()) {
        if (handing.count == 0 ||
            (handing.event != slot.name && handing.event != "__e_" + slot.name))
            continue;
        const auto at = handing.elements.find("Position");
        if (at == handing.elements.end()) {
            if (!filed)
                return 0.0;
            follows = hands = true;
            continue;
        }
        for (std::size_t k = 0; k < 3; ++k)
            if (std::abs(at->second.v[k] - kMark[k]) > kMarkTolerance)
                return 0.0;
        hands = true;
    }
    first = hands && passing == 0;
    return hands ? static_cast<f64>(passedOn) / static_cast<f64>(kicks) : 0.0;
}

} // namespace

std::optional<Relayed> RelayedBy(const corn_read::EffectModel& model,
                                 const corn_read::EventSlot& slot, const corn_read::Layer& child) {
    const i32 relayIndex = slot.parentLayer;
    if (relayIndex < 0 || static_cast<std::size_t>(relayIndex) >= model.layers.size())
        return std::nullopt;
    const corn_read::Layer& relay = model.layers[static_cast<std::size_t>(relayIndex)];
    if (relay.Drawn() || relay.parentEvents.size() != 1)
        return std::nullopt;
    const i32 headSlotIndex = relay.parentEvents[0];
    if (headSlotIndex < 0 || static_cast<std::size_t>(headSlotIndex) >= model.eventSlots.size())
        return std::nullopt;
    const corn_read::EventSlot& headSlot =
        model.eventSlots[static_cast<std::size_t>(headSlotIndex)];
    const i32 headIndex = headSlot.parentLayer;
    if (headIndex < 0 || static_cast<std::size_t>(headIndex) >= model.layers.size())
        return std::nullopt;
    Relayed out{static_cast<std::size_t>(headIndex), static_cast<std::size_t>(headSlotIndex)};
    out.share = RelayShare(model, model.layers[out.head], headSlot, relay, slot, &child, out.first,
                           out.follows);
    if (!(out.share > 0.0))
        return std::nullopt;
    return out;
}

HeadPath ReadHeadPath(const corn_read::EffectModel& model, const corn_read::Layer& head,
                      const std::string& layer, f64 born) {
    HeadPath out;
    constexpr f64 dt = kFrame;
    constexpr u32 kLongest = 3600;
    constexpr std::array<f64, 3> kMoved{1.5, -2.5, 0.75};
    // The emitter's turn about z where a run turns it, in radians.
    constexpr f64 kTurnRadians = 0.7;
    const f64 cosTurn = std::cos(kTurnRadians), sinTurn = std::sin(kTurnRadians);
    std::string failed;
    bool died = false;
    const auto stepHead = [&](u64 seed, bool moved,
                              bool turned) -> std::optional<std::vector<std::array<f64, 3>>> {
        died = false;
        failed = "it files no place a step";
        if (!head.evolve)
            return std::nullopt;
        failed = "it runs an operation the evaluator does not";
        corn_dag::Fields fields;
        fields["self.lifeRatio"] = corn_dag::Value{};
        corn_dag::Rng rng(seed);
        corn_dag::Scene scene;
        scene.calm = true;
        if (moved)
            scene.emitter.t = kMoved;
        if (turned)
            scene.emitter.r = {
                {{cosTurn, -sinTurn, 0.0}, {sinTurn, cosTurn, 0.0}, {0.0, 0.0, 1.0}}};
        scene.time = scene.effectAge = born;
        if (head.init) {
            corn_dag::Evaluator init(model, head, *head.init);
            if (!init.Run(fields, scene, rng))
                return std::nullopt;
        }
        corn_dag::Evaluator evolve(model, head, *head.evolve);
        const auto it = fields.find("self.invLife");
        const f64 invLife = it != fields.end() ? it->second.v[0] : 0.0;
        const bool writesLife = head.evolve->StoreOf("self.lifeRatio") >= 0;
        std::vector<std::array<f64, 3>> places;
        // Summed in f32, as the runtime sums it (`StepSpawner`).
        f32 lifeRatio = 0.0f;
        for (u32 frame = 0; frame < kLongest; ++frame) {
            scene.dt = dt;
            scene.time = scene.effectAge = born + (frame + 1) * dt;
            lifeRatio = std::min(1.0f, lifeRatio + static_cast<f32>(dt * invLife));
            fields["self.lifeRatio"] = corn_dag::Value{{lifeRatio, 0.0, 0.0, 0.0}};
            if (!evolve.Run(fields, scene, rng))
                return std::nullopt;
            const auto filing = std::find_if(
                evolve.Filed().begin(), evolve.Filed().end(),
                [&](const corn_dag::Evaluator::Filing& g) { return g.layer == layer; });
            if (filing == evolve.Filed().end()) {
                failed = "it files no place a step";
                return std::nullopt;
            }
            places.push_back({filing->place.v[0], filing->place.v[1], filing->place.v[2]});
            if (writesLife)
                lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
            if (evolve.Killed() || !(lifeRatio < 1.0f)) {
                died = true;
                return places;
            }
        }
        return places;
    };
    std::optional<std::vector<std::array<f64, 3>>> rest = stepHead(kProbeSeed, false, false);
    if (!rest || rest->empty()) {
        out.why = failed;
        return out;
    }
    std::array<f64, 3> lo = rest->front(), hi = rest->front();
    for (const auto& place : *rest)
        for (std::size_t l = 0; l < 3; ++l) {
            lo[l] = std::min(lo[l], place[l]);
            hi[l] = std::max(hi[l], place[l]);
        }
    // Two paths are the same within this share of the path's span, and no
    // nearer than the least.
    constexpr f64 kSpanShare = 0.01;
    constexpr f64 kLeastTolerance = 1e-3;
    const f64 tolerance = std::max(
        kLeastTolerance, kSpanShare * std::hypot(hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]));
    // Never dead: its way up to where it stays, a second still at least.
    if (!died) {
        constexpr std::size_t kStillFrames = 30;
        const std::array<f64, 3> end = rest->back();
        std::size_t moving = 0;
        for (std::size_t k = 0; k < rest->size(); ++k)
            if (std::hypot((*rest)[k][0] - end[0], (*rest)[k][1] - end[1], (*rest)[k][2] - end[2]) >
                tolerance)
                moving = k + 1;
        if (moving + kStillFrames > rest->size()) {
            out.why = "it never dies";
            return out;
        }
        rest->resize(moving + 1);
        out.settles = true;
    }
    // @p a against @p b, each of @p a's places less @p by; @p a as long as
    // @p b at least, a head that never dies read as far.
    const auto same = [&](const std::vector<std::array<f64, 3>>& a,
                          const std::vector<std::array<f64, 3>>& b, std::array<f64, 3> by) {
        if (a.size() < b.size() || (a.size() != b.size() && !out.settles))
            return false;
        for (std::size_t k = 0; k < b.size(); ++k)
            if (std::hypot(a[k][0] - by[0] - b[k][0], a[k][1] - by[1] - b[k][1],
                           a[k][2] - by[2] - b[k][2]) > tolerance)
                return false;
        return true;
    };
    bool drawn = false;
    for (u64 seed = 1; seed < kSeeds && !drawn; ++seed) {
        const auto other = stepHead(kProbeSeed + seed, false, false);
        if (!other) {
            out.why = "its path is not the same over seeds";
            return out;
        }
        drawn = !same(*other, *rest, {});
    }
    std::vector<std::array<f64, 3>> mean;
    if (drawn) {
        if (out.settles) {
            out.why = "its path is not the same over seeds";
            return out;
        }
        constexpr u64 kDraws = 32;
        std::vector<std::vector<std::array<f64, 3>>> draws{*rest};
        for (u64 seed = 1; seed < kDraws; ++seed) {
            auto other = stepHead(kProbeSeed + seed, false, false);
            if (!other || !died || other->size() != rest->size()) {
                out.why = "its path is not the same over seeds, nor its life";
                return out;
            }
            draws.push_back(std::move(*other));
        }
        mean.assign(rest->size(), {});
        for (const auto& draw : draws)
            for (std::size_t k = 0; k < draw.size(); ++k)
                for (std::size_t l = 0; l < 3; ++l)
                    mean[k][l] += draw[k][l] / static_cast<f64>(kDraws);
        f64 sum = 0.0;
        for (const auto& draw : draws)
            for (std::size_t k = 0; k < draw.size(); ++k)
                sum += std::pow(draw[k][0] - mean[k][0], 2.0) +
                       std::pow(draw[k][1] - mean[k][1], 2.0) +
                       std::pow(draw[k][2] - mean[k][2], 2.0);
        out.spread = std::sqrt(sum / static_cast<f64>(kDraws * rest->size()));
    }
    const auto moved = stepHead(kProbeSeed, true, false);
    if (!moved) {
        out.why = failed;
        return out;
    }
    out.follows = same(*moved, *rest, kMoved);
    if (!out.follows && !same(*moved, *rest, {})) {
        out.why = "its place reads the emitter other than as its place";
        return out;
    }
    out.places = drawn ? std::move(mean) : *rest;
    // How far from the emitter's axis a place lies to be off it.
    constexpr f64 kOffAxis = 1e-3;
    bool off = false;
    for (const auto& place : out.places)
        off = off || std::hypot(place[0], place[1]) > kOffAxis;
    if (const auto turned = stepHead(kProbeSeed, false, true))
        out.worldAxes = off && same(*turned, *rest, {});
    return out;
}

} // namespace whiteout::flakes::corn_fit
