// What every reading of a layer starts from: its programs, its scene, its
// births, its lifetime.

#include "classifier.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>

namespace whiteout::flakes::corn_dag {

namespace {

/// The corners every reading takes at the least: every draw low, every draw high.
constexpr u32 kEndCorners = 2;
/// A corner birth's mix of low and high draws is seeded with this.
constexpr u64 kCornerSalt = 0xC0C0ull;
/// The spawner instances whose kicks are read for what they hand.
constexpr u32 kHandingInstances = 32;

// What @p layer's spawners hand it: each spawn's own elements where its
// lifetime reads them (a trail's child living as long as its head says),
// else their means. A rider is born at its parent's place.
HandedPlaces HandedTo(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      const ClassifyOptions& options) {
    bool lifeHanded = false;
    if (layer.init)
        lifeHanded =
            (Evaluator(model, layer, *layer.init).StoreDepends("self.invLife") & kPayload) != 0;
    if (!options.riding)
        return HandedDown(model, layer, kHandingInstances, 0, lifeHanded);
    HandedPlaces rider{{{0.0, 0.0, 0.0}}, false};
    if (lifeHanded)
        rider.spawns = HandedDown(model, layer, kHandingInstances, 0, true).spawns;
    return rider;
}

} // namespace

LayerClassifier::LayerClassifier(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                 const ClassifyOptions& options)
    : model_(model), layer_(layer), options_(options), handed_(HandedTo(model, layer, options)),
      born_(options.seeds + std::max<u32>(kEndCorners, options.corners)) {
    reading_.motion.handedTurns = handed_.turns;
    if (layer_.init)
        init_.emplace(model_, layer_, *layer_.init);
    if (layer_.evolve)
        evolve_.emplace(model_, layer_, *layer_.evolve);
    scene_.calm = options_.calm;
    // A rider's parent's elements, else the means of what its spawners hand.
    const std::unordered_map<std::string, Value>* payload =
        !options_.payload.empty() ? &options_.payload : &handed_.means;
    if (!payload->empty())
        scene_.payload = [payload](std::string_view name) -> std::optional<Value> {
            const auto it = payload->find(std::string(name));
            return it != payload->end() ? std::optional<Value>(it->second) : std::nullopt;
        };
    // The drawn position, with any nudge toward the camera dropped (D§9.7).
    {
        std::string drawn = options_.position;
        for (const corn_read::Renderer& renderer : layer_.renderers)
            for (const corn_read::RendererInput& input : renderer.inputs)
                if (drawn.empty() && input.semantic == corn_read::kInputPosition &&
                    input.additional.empty())
                    drawn = input.field;
        const u32 reads = (init_ ? init_->StoreDepends(drawn) : 0u) |
                          (evolve_ ? evolve_->StoreDepends(drawn) : 0u);
        if (!drawn.empty() && (reads & kCamera) != 0) {
            scene_.unnudged = drawn;
            reading_.motion.nudged = true;
        }
    }

    // Births over seeds, then at corners of the draws (every draw low, every
    // draw high, and random mixes, which cover the corners of the few draws
    // one stream reads), so a range reads its ends rather than the sampled
    // extremes. Only the seeded births are a distribution.
    for (u32 i = 0; i < born_.size(); ++i)
        initOk_ = Birth(model_, layer_, init_ ? &*init_ : nullptr, BirthRng(i), born_[i], scene_,
                        handed_, i) &&
                  initOk_;

    // Streams: every renderer input's field.
    if (!options_.fields.empty())
        fields_ = options_.fields;
    else
        for (const corn_read::Renderer& renderer : layer_.renderers)
            for (const corn_read::RendererInput& input : renderer.inputs)
                if (!input.field.empty() &&
                    std::find(fields_.begin(), fields_.end(), input.field) == fields_.end())
                    fields_.push_back(input.field);
}

Rng LayerClassifier::BirthRng(std::size_t i) const {
    Rng mixer(options_.seed ^ (kCornerSalt + i));
    const u64 mask = i == options_.seeds ? 0ull : i == options_.seeds + 1 ? ~0ull : mixer.Bits();
    return i < options_.seeds ? Rng(options_.seed + i * kSeedStride) : Rng::Corner(mask);
}

// What a field depends on, through every field its stores read: a stream
// that reads a state field depends on what that field's step reads.
// Evaluated after the programs have run, so the unsupported bits are in.
u32 LayerClassifier::DeepDepends(const std::string& field) {
    if (const auto it = dependsMemo_.find(field); it != dependsMemo_.end())
        return it->second;
    dependsMemo_[field] = 0;
    u32 depends =
        (init_ ? init_->StoreDepends(field) : 0u) | (evolve_ ? evolve_->StoreDepends(field) : 0u);
    for (Evaluator* program : {init_ ? &*init_ : nullptr, evolve_ ? &*evolve_ : nullptr}) {
        if (program == nullptr)
            continue;
        for (const std::string& read : program->StoreReads(field))
            if (read != field && read.rfind("self.", 0) != 0)
                depends |= DeepDepends(read) & ~kField;
    }
    dependsMemo_[field] = depends;
    return depends;
}

void LayerClassifier::ReadLifetime() {
    // A lifetime its spawners hand is each birth's own spawn's (`HandedTo`),
    // where every one of them hands it.
    const u32 handed = handed_.spawns.empty() ? 0u : kPayload;
    bool handedLives = true;
    if (handed != 0)
        for (const Particle& birth : born_)
            handedLives = handedLives && std::isfinite(birth.life);
    if (init_ && ((init_->StoreDepends("self.invLife") &
                   (kUnsupported | (kPayload & ~handed) | kWorld | kField)) != 0 ||
                  !handedLives)) {
        lifetime_.why = "the lifetime reads the parent's payload, the world or another field";
    } else if (!initOk_ && init_ && init_->StoreDepends("self.invLife") != 0) {
        lifetime_.why = "the init program runs an operation this evaluator does not";
    } else {
        lifetime_.classified = true;
        lifetime_.handed = handed != 0;
        lifetime_.infinite = true;
        lifetime_.lo = std::numeric_limits<f64>::infinity();
        lifetime_.hi = 0.0;
        for (std::size_t i = 0; i < born_.size(); ++i) {
            const Particle& birth = born_[i];
            if (!std::isfinite(birth.life))
                continue;
            lifetime_.infinite = false;
            lifetime_.lo = std::min(lifetime_.lo, birth.life);
            lifetime_.hi = std::max(lifetime_.hi, birth.life);
            if (i < options_.seeds)
                lifetime_.draws.push_back(birth.life);
        }
        std::sort(lifetime_.draws.begin(), lifetime_.draws.end());
        if (lifetime_.infinite)
            lifetime_.lo = lifetime_.hi = std::numeric_limits<f64>::infinity();
    }
}

// An immortal particle read over its age keeps a few alive: fewer births
// stand for its draws, each stepped through the window (the export-time
// budget).
std::optional<ClassifyOptions> LayerClassifier::FewerBirths() const {
    constexpr u32 kPersistSeeds = 64, kPersistCorners = 16;
    if (!options_.persist || !reading_.lifetime.classified || !reading_.lifetime.infinite ||
        (options_.seeds <= kPersistSeeds && options_.corners <= kPersistCorners))
        return std::nullopt;
    ClassifyOptions fewer = options_;
    fewer.seeds = std::min(options_.seeds, kPersistSeeds);
    fewer.corners = std::min(options_.corners, kPersistCorners);
    return fewer;
}

} // namespace whiteout::flakes::corn_dag
