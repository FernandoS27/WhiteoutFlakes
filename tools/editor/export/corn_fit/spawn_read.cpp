// A layer's births, read by stepping its spawners (D§7).

#include "spawn_read.h"

#include <cstdio>
#include <cstdlib>
#include <utility>

namespace whiteout::flakes::corn_fit {

namespace {

/// A second of a reading, in its frames (`kFramesPerSecond` as a count).
constexpr u32 kSecond = 30;
/// The seeds a stepped instance's kicks are the mean of.
constexpr u32 kSeeds = 8;
/// Rounding's slack where the births owed are floored to whole ones.
constexpr f64 kOwedSlack = 1e-9;
/// Rounding's slack where a count is held to within one of its rate.
constexpr f64 kCountSlack = 1e-9;

} // namespace

bool ReadsSpawnIndex(const corn_read::Layer& layer) {
    for (const auto* program : {&layer.init, &layer.evolve})
        if (*program)
            for (const corn_read::DagNode& n : (*program)->nodes)
                if (n.op == corn_read::NodeOp::Call &&
                    n.name.rfind("extractPayloadElementI", 0) == 0)
                    return true;
    return false;
}

void LeaveUnstarted(corn_read::EffectModel& model) {
    const auto root = std::find_if(model.layers.begin(), model.layers.end(), [](const auto& layer) {
        return layer.live && layer.depth == 0 && layer.evolve;
    });
    if (root == model.layers.end())
        return;
    corn_dag::Fields fields;
    corn_dag::Rng rng(kProbeSeed);
    corn_dag::Scene scene;
    scene.time = scene.effectAge = scene.dt = kFrame;
    scene.calm = true;
    corn_dag::Evaluator evolve(model, *root, *root->evolve);
    if (!evolve.Run(fields, scene, rng) || evolve.KickedAway().empty())
        return;
    const std::vector<std::string> away = evolve.KickedAway();
    std::vector<u8> started(model.layers.size(), 0);
    std::vector<std::size_t> walk{static_cast<std::size_t>(root - model.layers.begin())};
    while (!walk.empty()) {
        const std::size_t at = walk.back();
        walk.pop_back();
        if (std::exchange(started[at], u8{1}) != 0)
            continue;
        for (const i32 slot : model.layers[at].events) {
            const corn_read::EventSlot& event = model.eventSlots[static_cast<std::size_t>(slot)];
            if (std::none_of(away.begin(), away.end(), [&](const std::string& name) {
                    return name == event.name || name == "__e_" + event.name;
                }))
                walk.insert(walk.end(), event.targets.begin(), event.targets.end());
        }
    }
    for (std::size_t i = 0; i < model.layers.size(); ++i)
        model.layers[i].live = model.layers[i].live && started[i] != 0;
}

SpawnerKicks StepSpawner(const corn_read::EffectModel& model, const corn_read::Layer& spawner,
                         const corn_read::EventSlot& slot, u32 born, u32 last, u64 seed, f64 share,
                         u32 stop, f64 speed, std::optional<f64> index, std::optional<f64> ground) {
    SpawnerKicks out;
    // The evaluator names a kicked event as the program does (`__e_` first).
    const auto named = [](const std::string& event, const std::string& name) {
        return event == name || event == "__e_" + name;
    };
    const f64 dt = kFrame;
    bool kicked = false;
    std::array<f64, 3> lo{}, hi{};
    bool placed = false;
    const auto kicksOfSlot = [&](const corn_dag::Evaluator& evaluator) {
        u32 total = 0;
        // A name no slot holds: a lone one is taken as this slot's.
        const auto mine = [&](const std::string& event) {
            bool known = false;
            for (const corn_read::EventSlot& s : model.eventSlots)
                known = known || named(event, s.name);
            return named(event, slot.name) || (!known && evaluator.Kicked().size() == 1);
        };
        for (const auto& [event, count] : evaluator.Kicked()) {
            if (mine(event)) {
                total += count;
                if (const auto it = evaluator.KickTimes().find(event);
                    !kicked && count > 0 && it != evaluator.KickTimes().end()) {
                    out.share = it->second / dt;
                    kicked = true;
                }
            }
        }
        for (const corn_dag::Evaluator::Handing& handing : evaluator.Handed()) {
            const auto at = handing.elements.find("Position");
            if (handing.count == 0 || at == handing.elements.end() || !mine(handing.event))
                continue;
            for (std::size_t k = 0; k < 3; ++k) {
                lo[k] = placed ? std::min(lo[k], at->second.v[k]) : at->second.v[k];
                hi[k] = placed ? std::max(hi[k], at->second.v[k]) : at->second.v[k];
            }
            placed = true;
            out.spread =
                std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) +
                          (hi[2] - lo[2]) * (hi[2] - lo[2]));
        }
        return total;
    };
    corn_dag::Fields fields;
    fields["self.lifeRatio"] = corn_dag::Value{};
    corn_dag::Rng rng(seed);
    corn_dag::Scene scene;
    // At its birth, the frame's end less what its kick left of it: the game's
    // `scene.time` and `effect.age` less the window's end (B2).
    scene.time = (born + 1.0 - share) * dt;
    scene.effectAge = std::max(0.0, (std::min(born, stop) + 1.0 - share) * dt);
    scene.running = born < stop;
    scene.emitter.t = {speed * scene.time, 0.0, 0.0};
    scene.spawnIndex = index;
    scene.ground = ground;
    // Born with the time its kick left it: what a kick at its birth hands on.
    scene.dt = dt * share;
    // Without its collision and turbulence, as its particles' motion is read
    // (`corn_dag::Calmed`, ledgered).
    scene.calm = true;
    if (spawner.init) {
        corn_dag::Evaluator init(model, spawner, *spawner.init);
        if (!init.Run(fields, scene, rng)) {
            out.why = "its spawner runs an operation the evaluator does not";
            for (const std::string& u : init.Unsupported())
                out.why += ": " + u;
            return out;
        }
        out.atBirth = kicksOfSlot(init);
    }
    if (!spawner.evolve)
        return out;
    corn_dag::Evaluator evolve(model, spawner, *spawner.evolve);
    const auto invLifeIt = fields.find("self.invLife");
    const f64 invLife = invLifeIt != fields.end() ? invLifeIt->second.v[0] : 0.0;
    const bool writesLife = spawner.evolve->StoreOf("self.lifeRatio") >= 0;
    // Summed in f32, as the runtime sums it: fifteen steps of 2/30 reach 1
    // there, and fall short of it in f64 (a step more, and its kicks).
    f32 lifeRatio = 0.0f;
    for (u32 frame = born; frame < last && !out.dies; ++frame) {
        const f32 step = static_cast<f32>(dt) * (frame == born ? static_cast<f32>(share) : 1.0f);
        scene.dt = step;
        scene.time = (frame + 1) * dt;
        scene.effectAge = (std::min(frame, stop) + 1) * dt;
        scene.running = frame < stop;
        scene.emitter.t = {speed * scene.time, 0.0, 0.0};
        lifeRatio += step * static_cast<f32>(invLife);
        if (!(lifeRatio < 1.0f))
            lifeRatio = 1.0f;
        const bool living = lifeRatio < 1.0f;
        fields["self.lifeRatio"] = corn_dag::Value{{lifeRatio, 0.0, 0.0, 0.0}};
        const auto runEvolve = [&] {
            if (evolve.Run(fields, scene, rng))
                return true;
            out.why = "its spawner runs an operation the evaluator does not";
            for (const std::string& u : evolve.Unsupported())
                out.why += ": " + u;
            return false;
        };
        if (!runEvolve())
            return out;
        out.frames.push_back(kicksOfSlot(evolve));
        if (writesLife)
            lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
        const bool killed = evolve.Killed();
        // Killed before its clock ran out, on a layer that evolves on its
        // death: the game steps it once more in that frame, at life ratio 1
        // in an empty window, and its OnDeath fires (B1).
        if (killed && living && spawner.needsEvolveOnDeath) {
            scene.dt = 0.0;
            fields["self.lifeRatio"] = corn_dag::Value{{1.0, 0.0, 0.0, 0.0}};
            if (!runEvolve())
                return out;
            out.frames.back() += kicksOfSlot(evolve);
        }
        if (killed || !(lifeRatio < 1.0f))
            out.dies = true;
    }
    return out;
}

f64 TrailRate(const corn_read::EffectModel& model, const corn_read::Layer& head,
              const corn_read::EventSlot& slot) {
    constexpr u32 kFrames = 180;
    constexpr f64 kStands = 0.02;
    f64 spread = 0.0;
    const auto rate = [&](std::optional<f64> ground) {
        f64 kicks = 0.0, frames = 0.0;
        for (u32 seed = 0; seed < kSeeds; ++seed) {
            const SpawnerKicks stepped =
                StepSpawner(model, head, slot, 0, kFrames, kProbeSeed + seed, 1.0, kNeverStops, 0.0,
                            std::nullopt, ground);
            if (!stepped.why.empty())
                return 0.0;
            const std::size_t lived =
                stepped.frames.size() - (stepped.dies && !stepped.frames.empty() ? 1 : 0);
            for (std::size_t f = 0; f < lived; ++f)
                kicks += stepped.frames[f];
            frames += static_cast<f64>(lived);
            spread = std::max(spread, stepped.spread);
        }
        return frames > 0.0 ? kicks * kFramesPerSecond / frames : 0.0;
    };
    const f64 calm = rate(std::nullopt);
    if (!(calm > 0.0) || spread <= kStands)
        return 0.0;
    // Over the ground its life ends as it hits, so its rate is that life's.
    const f64 grounded = rate(0.0);
    return grounded < 0.5 * calm ? 0.0 : grounded;
}

namespace {

/// How many instances of @p layer are born on each frame (30 Hz from the
/// effect's start, @p frames of them), expected: a root layer once at the
/// start, any other as its spawner's instances kick its event, each spawner
/// instance's kicks the mean of eight seeds (a count or a time can be drawn).
/// A spawn kicked to a layer the runtime steps before its spawner's is born
/// the frame after. Empty, with @p why, when a spawner on the way cannot be
/// read. @p share, where given, is the share of its first frame the first
/// instance lives (`StepSpawner`). The effect stops on frame @p stop. With
/// @p running, a spawner that reads a running index is handed each
/// instance's own, not their mean (`RunningBirths`).
std::vector<f64> ExpectedBirths(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                u32 frames, std::string& why, u32 depth = 0, f64* share = nullptr,
                                u32 stop = kNeverStops, bool running = false) {
    std::vector<f64> out(frames, 0.0);
    bool wasHanded = false;
    const auto handed = [&](f64 s) {
        if (share != nullptr && !wasHanded)
            *share = s;
        wasHanded = true;
    };
    if (layer.parentEvents.empty()) {
        out[0] = 1.0;
        handed(1.0);
        return out;
    }
    if (depth > corn_dag::kMostSpawners) {
        why = "spawned through more than " + std::to_string(corn_dag::kMostSpawners) + " spawners";
        return {};
    }
    // Each event that spawns it, summed.
    for (const i32 slotIndex : layer.parentEvents) {
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size()) {
            why = "its event is not in the graph";
            return {};
        }
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(slotIndex)];
        if (slot.parentLayer < 0 ||
            static_cast<std::size_t>(slot.parentLayer) >= model.layers.size()) {
            ++out[0];
            handed(1.0);
            continue;
        }
        const corn_read::Layer& parent = model.layers[static_cast<std::size_t>(slot.parentLayer)];
        f64 parentShare = 1.0;
        const std::vector<f64> parents =
            ExpectedBirths(model, parent, frames, why, depth + 1, &parentShare, stop, running);
        if (parents.empty())
            return {};
        const u32 late = &layer < &parent ? 1u : 0u;
        u32 held = 0;
        for (const f64 n : parents)
            held += n > 0.0 ? 1 : 0;
        // A spawner that reads the running index its own spawner's kick
        // hands it (every Nth birth, D§7.1) is read over the first 120,
        // which every N the corpus uses divides; one stepped per birth frame,
        // over those born on it. The index counts from 0 in each instance of
        // that spawner: one that dies hands its few alone (F4: a blade's two
        // sides, 0 and 1). @p running steps each with its own.
        constexpr u32 kIndices = 120;
        const bool indexed = ReadsSpawnIndex(parent);
        const bool counts = running && indexed;
        // Past a few birth frames, each instance kicks as the first one does,
        // shifted to its own birth; with a stop, each meets it at its own age,
        // so each is stepped, on a seed of its own.
        constexpr u32 kFewBirthFrames = 8;
        const bool shares = held > kFewBirthFrames && stop >= frames && !counts;
        const u32 seeds = (held > kFewBirthFrames && !shares) || counts ? 1u : kSeeds;
        const std::vector<u32> indices =
            indexed ? corn_dag::IndicesHanded(model, parent) : std::vector<u32>{};
        const u32 span = indices.empty() ? kIndices : static_cast<u32>(indices.size());
        f64 before = 0.0; // the instances born on earlier frames
        // An instance's kicks over the seeds, per step from its birth.
        struct Mean {
            f64 atBirth = 0.0;
            std::vector<f64> frames;
        };
        const auto meanKicks = [&](u32 birthFrame, u32 last, Mean& mean) {
            // Of the instances born on one frame, the most that are stepped.
            constexpr u32 kMostBornStepped = 8;
            u32 runs = seeds;
            if (indexed)
                runs = seeds == 1
                           ? std::clamp<u32>(static_cast<u32>(std::ceil(parents[birthFrame])), 1,
                                             kMostBornStepped)
                           : span;
            for (u32 run = 0; run < runs; ++run) {
                std::optional<f64> index;
                if (indexed)
                    index =
                        indices.empty()
                            ? (seeds == 1 ? std::floor(before) + run : static_cast<f64>(run))
                            : static_cast<f64>(indices[seeds == 1 ? static_cast<std::size_t>(
                                                                        std::floor(before) + run) %
                                                                        indices.size()
                                                                  : run]);
                const SpawnerKicks kicks =
                    StepSpawner(model, parent, slot, birthFrame, last,
                                kProbeSeed + run + (seeds == 1 ? birthFrame : 0u), parentShare,
                                stop, 0.0, index);
                if (!kicks.why.empty()) {
                    why = kicks.why;
                    return false;
                }
                if (kicks.atBirth > 0 || std::any_of(kicks.frames.begin(), kicks.frames.end(),
                                                     [](u32 n) { return n > 0; }))
                    handed(kicks.share);
                mean.atBirth += kicks.atBirth / static_cast<f64>(runs);
                mean.frames.resize(std::max(mean.frames.size(), kicks.frames.size()), 0.0);
                for (std::size_t f = 0; f < kicks.frames.size(); ++f)
                    mean.frames[f] += kicks.frames[f] / static_cast<f64>(runs);
            }
            return true;
        };
        Mean shared;
        bool haveShared = false;
        for (u32 birthFrame = 0; birthFrame < frames; before += parents[birthFrame], ++birthFrame) {
            if (!(parents[birthFrame] > 0.0))
                continue;
            Mean own;
            if (shares && !haveShared) {
                if (!meanKicks(birthFrame, frames + birthFrame, shared))
                    return {};
                haveShared = true;
            } else if (!shares && !meanKicks(birthFrame, frames, own)) {
                return {};
            }
            const Mean& kicks = shares ? shared : own;
            if (birthFrame + late < frames)
                out[birthFrame + late] += parents[birthFrame] * kicks.atBirth;
            for (std::size_t f = 0; f < kicks.frames.size() && birthFrame + f + late < frames; ++f)
                out[birthFrame + f + late] += parents[birthFrame] * kicks.frames[f];
        }
    }
    return out;
}

/// `ExpectedBirths` in whole instances, the remainder carried to the next
/// frame.
std::vector<u32> BirthFrames(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                             u32 frames, std::string& why, f64* share = nullptr,
                             u32 stop = kNeverStops, bool running = false) {
    std::vector<u32> out;
    f64 owed = 0.0;
    for (const f64 x : ExpectedBirths(model, layer, frames, why, 0, share, stop, running)) {
        owed += x;
        const u32 n = static_cast<u32>(std::floor(owed + kOwedSlack));
        owed -= n;
        out.push_back(n);
    }
    return out;
}

/// @p births (30 Hz, frame 0 at @p from seconds) as squirts: each frame that
/// holds births, its time and count; none past 32 such frames (births over
/// time, not bursts).
std::vector<std::pair<f64, u32>> Bursts(const std::vector<u32>& births, f64 from = 0.0) {
    // The most frames that hold births for them to be bursts.
    constexpr std::size_t kMostBursts = 32;
    std::vector<std::pair<f64, u32>> out;
    for (std::size_t f = 0; f < births.size(); ++f)
        if (births[f] != 0)
            out.emplace_back(from + static_cast<f64>(f) / kFramesPerSecond, births[f]);
    if (out.size() > kMostBursts)
        out.clear();
    return out;
}

/// A layer born of more than one spawner instance, or more than one event:
/// its births over the effect's first six seconds as bursts, a window of
/// births that ends, or a rate on to the end (P2.5).
SpawnReading BurstsOf(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      const std::string& what) {
    // The reading: the effect's first six seconds, in frames.
    constexpr u32 kFrames = 180;
    SpawnReading out;
    std::string why;
    const std::vector<u32> births = BirthFrames(model, layer, kFrames, why);
    if (births.empty()) {
        out.why = what + ": " + why;
        return out;
    }
    // The runtime's spawner first emits two frames in (B4's 2 dt).
    out.squirts = Bursts(births, 2.0 / kFramesPerSecond);
    // Bursts that last to the reading's end do not stop: past the first, at
    // one period and one count, they repeat to each clip's end; otherwise
    // they are births over time.
    if (out.squirts.size() >= 4) {
        // At one period: each gap within this many frames of it.
        constexpr f64 kPeriodSlackFrames = 1.5;
        // To the reading's end: the last within this many periods of it, or
        // this many seconds.
        constexpr f64 kLastPeriods = 1.5;
        constexpr f64 kLastSeconds = 1.0;
        const auto& squirts = out.squirts;
        const f64 period =
            (squirts.back().first - squirts[1].first) / static_cast<f64>(squirts.size() - 2);
        bool periodic = true;
        for (std::size_t i = 2; i < squirts.size(); ++i)
            periodic = periodic &&
                       std::abs(squirts[i].first - squirts[i - 1].first - period) <=
                           kPeriodSlackFrames / kFramesPerSecond &&
                       std::abs(static_cast<i64>(squirts[i].second) -
                                static_cast<i64>(squirts[1].second)) <= 1;
        const f64 end = 2.0 / kFramesPerSecond + static_cast<f64>(births.size()) / kFramesPerSecond;
        if (periodic && end - squirts.back().first < kLastPeriods * period)
            out.period = period;
        else if (end - squirts.back().first < kLastSeconds)
            out.squirts.clear();
    }
    if (out.squirts.empty()) {
        constexpr f64 dt = kFrame;
        std::size_t firstFrame = births.size(), lastFrame = 0;
        u64 all = 0;
        for (std::size_t f = 0; f < births.size(); ++f)
            if (births[f] != 0) {
                all += births[f];
                firstFrame = std::min(firstFrame, f);
                lastFrame = f;
            }
        if (all == 0) {
            // Born only as something stops or dies (D§7.3).
            out.unborn = true;
            out.why = what + ", and none of them kicks it while the effect runs";
            return out;
        }
        char line[220];
        if (births.size() - lastFrame > kSecond) {
            // Births that end a second before the reading does: their mean
            // rate over the span they bound, keyed to start and stop then, as
            // one spawner's that dies (P2.5). Their spawners first emit two
            // frames into their step (B4).
            const f64 span = static_cast<f64>(lastFrame + 1 - firstFrame) * dt;
            out.rate = static_cast<f64>(all) / span;
            out.lead = 2.0 * dt;
            out.delay = static_cast<f64>(firstFrame) * dt + out.lead;
            out.stops = span;
            out.started = static_cast<u32>(all);
            out.steady = true;
            std::snprintf(line, sizeof(line),
                          "%s: their births run %.2f s from %.2f s: their mean rate, %.2f a "
                          "second, keyed to start and stop then in each clip (P2.5)",
                          what.c_str(), span, out.delay, out.rate);
            out.approximate = line;
            return out;
        }
        // Births on to the reading's end: their rate past the first second,
        // or from the first that come later (then keyed from there), steady
        // within one a second (or a tenth), else their mean (P1.16).
        constexpr f64 kSteadyShare = 0.1;
        const std::size_t from = std::max<std::size_t>(kSecond, firstFrame);
        if (firstFrame >= kSecond) {
            out.lead = 2.0 * dt;
            out.delay = static_cast<f64>(firstFrame) * dt + out.lead;
        }
        u64 total = 0;
        for (std::size_t f = from; f < births.size(); ++f)
            total += births[f];
        out.rate = static_cast<f64>(total) / (static_cast<f64>(births.size() - from) * dt);
        bool steady = true;
        for (std::size_t start = from; start + kSecond <= births.size(); start += kSecond) {
            u64 n = 0;
            for (std::size_t f = start; f < start + kSecond; ++f)
                n += births[f];
            steady = steady && std::abs(static_cast<f64>(n) - out.rate) <=
                                   std::max(1.0, kSteadyShare * out.rate) + kCountSlack;
        }
        out.steady = true;
        std::snprintf(line, sizeof(line), "%s: %s, %.2f a second", what.c_str(),
                      steady ? "a steady rate" : "births not at a steady rate, their mean",
                      out.rate);
        out.approximate = line;
        if (out.delay > 0.0) {
            char at[48];
            std::snprintf(at, sizeof(at), ", from %.2f s", out.delay);
            out.approximate += at;
        }
        return out;
    }
    out.steady = true;
    // A squirt sooner than this is among the first frames' births (`started`).
    constexpr f64 kStartedSeconds = 0.1;
    std::string times;
    for (const auto& [at, count] : out.squirts) {
        out.burst += count;
        if (at < kStartedSeconds)
            out.started += count;
        char t[24];
        std::snprintf(t, sizeof(t), "%s%.2f s", times.empty() ? "" : ", ", at);
        times += t;
    }
    char then[64] = "";
    if (out.period > 0.0)
        std::snprintf(then, sizeof(then), ", then every %.2f s to its end", out.period);
    out.approximate = what + ": " + std::to_string(out.squirts.size()) + " burst(s), at " + times +
                      ", squirted then in each clip" + then + " (P2.5)";
    return out;
}

} // namespace

std::vector<u32> RunningBirths(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                               u32 frames, std::string& why) {
    return BirthFrames(model, layer, frames, why, nullptr, kNeverStops, true);
}

bool BirthsFollowEmitter(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                         u32 depth) {
    if (depth > corn_dag::kMostSpawners)
        return false;
    for (const i32 slotIndex : layer.parentEvents) {
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size())
            continue;
        const i32 spawnerIndex = model.eventSlots[static_cast<std::size_t>(slotIndex)].parentLayer;
        if (spawnerIndex < 0 || static_cast<std::size_t>(spawnerIndex) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(spawnerIndex)];
        for (const bool init : {true, false}) {
            const auto& program = init ? spawner.init : spawner.evolve;
            if (program && (corn_dag::Evaluator(model, spawner, *program).GenerateDepends() &
                            corn_dag::kEmitter) != 0)
                return true;
        }
        if (BirthsFollowEmitter(model, spawner, depth + 1))
            return true;
    }
    return false;
}

std::string SpawnersCalmed(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                           u32 depth) {
    if (depth > corn_dag::kMostSpawners)
        return {};
    for (const i32 slotIndex : layer.parentEvents) {
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size())
            continue;
        const i32 spawnerIndex = model.eventSlots[static_cast<std::size_t>(slotIndex)].parentLayer;
        if (spawnerIndex < 0 || static_cast<std::size_t>(spawnerIndex) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(spawnerIndex)];
        if (std::string calmed = corn_dag::Calmed(spawner); !calmed.empty())
            return calmed;
        if (std::string calmed = SpawnersCalmed(model, spawner, depth + 1); !calmed.empty())
            return calmed;
    }
    return {};
}

SpawnReading ReadSpawn(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                       f64 speed) {
    SpawnReading out;
    if (layer.parentEvents.size() != 1)
        return BurstsOf(model, layer,
                        "spawned by " + std::to_string(layer.parentEvents.size()) + " events");
    const i32 slotIndex = layer.parentEvents[0];
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size()) {
        out.why = "its event is not in the graph";
        return out;
    }
    const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(slotIndex)];
    if (slot.parentLayer < 0 || static_cast<std::size_t>(slot.parentLayer) >= model.layers.size()) {
        out.why = "spawned by the root";
        return out;
    }
    const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(slot.parentLayer)];
    constexpr u32 kFrames = 180;
    const f64 dt = kFrame;
    // When the spawner is born: once, at the start or when its own spawner
    // kicks it (a delayed squirt, P2.5); more often is P2.5's.
    std::string bornWhy;
    f64 share = 1.0;
    std::vector<u32> born = BirthFrames(model, spawner, kFrames, bornWhy, &share);
    u32 instances = 0, first = kFrames;
    for (u32 f = 0; f < born.size(); ++f) {
        instances += born[f];
        if (born[f] != 0 && first == kFrames)
            first = f;
    }
    // A birth this cannot read, or one six seconds on a still emitter do not
    // show (a death's or an impact's): taken at the start, the loss in the
    // ledger (P1.16).
    std::string unread;
    if (born.empty())
        unread = "its spawner's birth is not read (" + bornWhy + ")";
    else if (instances == 0)
        unread = "its spawner is not born in six seconds on a still emitter";
    out.unborn = !born.empty() && instances == 0;
    if (!unread.empty()) {
        instances = 1;
        first = 0;
    }
    if (instances > 1)
        return BurstsOf(model, layer,
                        "its spawner is born " + std::to_string(instances) + " times");
    // A layer the runtime steps before its spawner's takes its spawns the
    // frame after.
    out.delay = (first + (&layer < &spawner ? 1u : 0u)) * dt;
    out.unread = unread;
    // The spawner from its birth, frame by frame, a second past the window:
    // one that lives six seconds from a frame it is handed none of still
    // dies in it.
    const SpawnerKicks kicks = StepSpawner(model, spawner, slot, first, first + kFrames + kSecond,
                                           kProbeSeed, share, kNeverStops, speed);
    if (!kicks.why.empty()) {
        out.why = kicks.why;
        return out;
    }
    out.share = kicks.share;
    const u32 atBirth = kicks.atBirth;
    if (!spawner.evolve) {
        // Its births are its init's alone: a burst.
        out.steady = atBirth > 0;
        out.burst = atBirth;
        out.started = atBirth;
        if (!out.steady)
            out.why = "its spawner neither evolves nor kicks at its birth";
        return out;
    }
    const std::vector<u32>& births = kicks.frames;
    const bool dies = kicks.dies;
    u64 all = atBirth;
    for (const u32 b : births)
        all += b;
    if (all == 0) {
        out.why = speed == 0.0 ? kSpawnsNothingStill : kSpawnsNothingFlying;
        return out;
    }
    // Births that end (its first @p end steps): a burst when they come within
    // a tenth of a second, its count the mean of a few draws (a count can be
    // random; an immortal layer's count, D§12.4); else their mean rate over
    // the span they run, keyed to start and stop then (P2.5).
    const auto finite = [&](std::size_t end) {
        out.why.clear();
        out.steady = true;
        std::size_t firstFrame = atBirth > 0 ? 0 : births.size(), lastFrame = 0;
        u64 total = atBirth;
        for (std::size_t f = 0; f < end && f < births.size(); ++f)
            if (births[f] != 0) {
                total += births[f];
                firstFrame = std::min(firstFrame, f);
                lastFrame = std::max(lastFrame, f);
            }
        out.started = static_cast<u32>(total);
        // A tenth of a second, in frames: births within it are a burst.
        constexpr std::size_t kBurstFrames = 3;
        if (lastFrame <= firstFrame + kBurstFrames) {
            constexpr u32 kDraws = 8;
            u64 drawn = 0;
            for (u32 draw = 0; draw < kDraws; ++draw) {
                const SpawnerKicks sample =
                    StepSpawner(model, spawner, slot, first, first + static_cast<u32>(end),
                                kProbeSeed + 1 + draw, share, kNeverStops, speed);
                drawn += sample.atBirth;
                for (const u32 n : sample.frames)
                    drawn += n;
            }
            out.burst =
                std::max<u32>(1, static_cast<u32>(std::lround(static_cast<f64>(drawn) / kDraws)));
            out.started = out.burst;
            out.rate = 0.0;
            // Kicked by its steps, not its init: then, two frames in (B4).
            if (atBirth == 0)
                out.squirts = {{out.delay + (2.0 + static_cast<f64>(firstFrame)) * dt, out.burst}};
            return out;
        }
        // Few enough: a squirt on each frame that holds births, exactly when,
        // each frame's count the mean of a few draws (a rate can be drawn
        // each step), the remainder carried to the next.
        constexpr u32 kDraws = 8;
        std::vector<f64> mean(std::min(end, births.size()), 0.0);
        for (u32 draw = 0; draw < kDraws && !mean.empty(); ++draw) {
            const SpawnerKicks sample =
                StepSpawner(model, spawner, slot, first, first + static_cast<u32>(end),
                            kProbeSeed + 1 + draw, share, kNeverStops, speed);
            mean[0] += sample.atBirth / static_cast<f64>(kDraws);
            for (std::size_t f = 0; f < mean.size() && f < sample.frames.size(); ++f)
                mean[f] += sample.frames[f] / static_cast<f64>(kDraws);
        }
        std::vector<u32> series;
        u64 drawn = 0;
        f64 owed = 0.0;
        for (const f64 x : mean) {
            owed += x;
            series.push_back(static_cast<u32>(std::floor(owed + kOwedSlack)));
            owed -= series.back();
            drawn += series.back();
        }
        // The runtime's spawner first emits two frames in (B4's 2 dt). A
        // trail flown is a rate over its span however few its frames.
        if (std::vector<std::pair<f64, u32>> keys = speed > 0.0
                                                        ? std::vector<std::pair<f64, u32>>{}
                                                        : Bursts(series, out.delay + 2.0 * dt);
            !keys.empty()) {
            out.squirts = std::move(keys);
            out.burst = static_cast<u32>(drawn);
            out.rate = 0.0;
            out.delay = 0.0; // in the squirts' times
            return out;
        }
        const f64 span = static_cast<f64>(lastFrame + 1 - firstFrame) * dt;
        out.burst = atBirth;
        out.rate = static_cast<f64>(total - atBirth) / span;
        out.lead = (2.0 + static_cast<f64>(firstFrame)) * dt;
        out.delay += out.lead;
        out.stops = span;
        char line[140];
        std::snprintf(line, sizeof(line),
                      "its births run %.2f s: their mean rate, %.2f a second, keyed to start and "
                      "stop then in each clip",
                      span, out.rate);
        out.approximate = line;
        return out;
    };
    if (dies)
        return finite(births.size());
    // Steady: every second after the first holds the same births, within one.
    // The rate over the span its births bound, where they bound one: a kick
    // every two seconds is 0.5 a second, not two in five.
    u64 total = 0;
    std::vector<u64> perSecond;
    u32 firstBirth = kFrames, lastBirth = 0;
    for (u32 frame = kSecond; frame < kFrames; ++frame) {
        total += births[frame];
        if ((frame - kSecond) % kSecond == 0)
            perSecond.push_back(0);
        perSecond.back() += births[frame];
        if (births[frame] != 0) {
            firstBirth = std::min(firstBirth, frame);
            lastBirth = frame;
        }
    }
    const auto steadyAt = [&](f64 rate) {
        bool steady = true;
        for (const u64 s : perSecond)
            steady = steady && std::abs(static_cast<f64>(s) - rate) <= 1.0 + kCountSlack;
        return steady;
    };
    // Unsteady, the mean over the whole window.
    out.rate = static_cast<f64>(total) / ((kFrames - kSecond) * dt);
    if (const f64 span = lastBirth > firstBirth ? static_cast<f64>(total - births[lastBirth]) /
                                                      ((lastBirth - firstBirth) * dt)
                                                : out.rate;
        steadyAt(span))
        out.rate = span;
    out.steady = steadyAt(out.rate);
    // The first second: where it holds the rate after its first frames, what
    // those frames hold beyond it is a burst at the start. The carry's one
    // (M1) is in it.
    constexpr u32 kHead = 3;
    // The least those frames hold beyond the rate to be a burst.
    constexpr f64 kLeastExcess = 1.5;
    u64 head = atBirth, rest = 0;
    for (u32 f = 0; f < kSecond; ++f)
        (f < kHead ? head : rest) += births[f];
    out.started = static_cast<u32>(head);
    const f64 restWant = out.rate * (kSecond - kHead) * dt;
    const f64 excess = static_cast<f64>(head) - out.rate * kHead * dt;
    if (std::abs(static_cast<f64>(rest) - restWant) <= 1.0 + kCountSlack && excess >= kLeastExcess)
        out.burst = static_cast<u32>(std::lround(excess));
    if (!out.steady) {
        // Unsteady: births in the first second alone are a burst at the
        // start; any other pattern crosses at its mean rate (P1.16), the
        // ledger saying so (`approximate`).
        out.why = "its births are not a steady rate";
        out.steady = true;
        if (total == 0) {
            return finite(kSecond);
        } else {
            char line[120];
            std::snprintf(line, sizeof(line),
                          "its births are not a steady rate: the mean, %.2f a second", out.rate);
            out.approximate = line;
        }
    }
    // The rate, and the first birth M1 squirts, start where the source's
    // first births show: two frames into their step (B4).
    u32 firstStep = 0;
    while (atBirth == 0 && firstStep + 1 < births.size() && births[firstStep] == 0)
        ++firstStep;
    out.lead = (2.0 + static_cast<f64>(firstStep)) * dt;
    out.delay += out.lead;
    return out;
}

Births::Stopped ReadStop(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                         std::string& why) {
    // The reader steps `effect.age` to its frame's end, and the runtime the
    // viewer plays is handed it at the frame's start: what the root's
    // timeline kicks comes a frame sooner here, so the runtime's stop on
    // frame S is the reader's on S − 1.
    constexpr u32 kStop = 59, kAfter = 150;
    Births::Stopped out;
    std::vector<u32> births = BirthFrames(model, layer, kStop + kAfter, why, nullptr, kStop);
    if (births.size() <= kStop)
        return out;
    births.erase(births.begin(), births.begin() + kStop);
    // A frame's births shown on that frame of the clip that stops it: keyed
    // half a frame into it, which the clip's first crossing takes (it starts
    // a frame behind its playhead).
    out.squirts = Bursts(births, 0.5 / kFramesPerSecond);
    if (!out.squirts.empty())
        return out;
    u64 total = 0;
    std::size_t first = births.size(), last = 0;
    for (std::size_t f = 0; f < births.size(); ++f)
        if (births[f] != 0) {
            total += births[f];
            first = std::min(first, f);
            last = f;
        }
    if (total == 0)
        return out;
    // Births to the reading's last second run on to the clip's end.
    const f64 span = static_cast<f64>(last + 1 - first) / kFramesPerSecond;
    out.rate = static_cast<f32>(static_cast<f64>(total) / span);
    out.delay = (0.5 + static_cast<f64>(first)) / kFramesPerSecond;
    out.lasts = births.size() - last <= kSecond ? 0.0 : span;
    return out;
}

} // namespace whiteout::flakes::corn_fit
