#include <cornflakes/interface/binding/effect_binder.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace whiteout::cornflakes {

namespace {

inline constexpr u32 kFibonacciHashStride = 0x9E3779B1U;
inline constexpr u32 kRandStateSpawnAddend = 111U;

inline u32 layerSeedFor(u32 baseRngSeed, std::size_t layerIdx) noexcept {
    return baseRngSeed + static_cast<u32>(layerIdx) * kFibonacciHashStride;
}

bool usesSimLod(const LayerProgram& layer) noexcept {
    for (const auto* program : layerScopePrograms(layer)) {
        for (const auto& fn : program->functions) {
            if (fn.symbolName.starts_with("sim.lod")) {
                return true;
            }
        }
    }
    return false;
}

u16 positionSlotFor(const LayerProgram& layer) noexcept {
    const ExternalBinding* pos = nullptr;
    for (const auto* scope :
         {&layer.initProgram.externals, &layer.physicsProgram.externals,
          &layer.timeFixedProgram.externals, &layer.timeVaryingProgram.externals}) {
        for (const auto& b : *scope) {
            const bool suffix =
                b.name.size() >= 10U && b.name.substr(b.name.size() - 10U) == "__Position";
            const bool prefix = b.name.size() >= 9U && b.name.substr(0U, 9U) == "Position_";
            if (suffix || prefix) {
                pos = &b;
                break;
            }
        }
        if (pos != nullptr) {
            break;
        }
    }
    // A shipped effect whose names are hashed (Diablo II Resurrected's): the
    // field its renderers draw at.
    for (const auto& r : layer.renderers) {
        if (pos != nullptr) {
            break;
        }
        for (const auto& in : r.particleInputs) {
            if (in.semantic == 0U && in.additionalFieldName.empty() &&
                in.indexInStorage < layer.renderFieldNames.size()) {
                pos = findBindingAcrossScopes(layer, layer.renderFieldNames[in.indexInStorage]);
                break;
            }
        }
    }
    return pos != nullptr ? resolveExternalSlot(*pos) : LayerScripts::kNoSlot;
}

}

EffectRuntime::EffectRuntime(const EffectAssetModel& model, EffectId effectId, IArena& bindArena,
                             IArena& frameArena, IssueBag& issues,
                             IMeshResourceProvider* meshProvider,
                             ITextureResourceProvider* textureProvider,
                             IVectorFieldProvider* vectorFieldProvider, bool yUp)
    : bindArena_(bindArena), frameArena_(frameArena), yUp_(yUp) {
    EffectBinder binder;
    binder.setYUp(yUp);
    binder.setMeshProvider(meshProvider);
    binder.setTextureProvider(textureProvider);
    binder.setVectorFieldProvider(vectorFieldProvider);
    ownedPlan_ = binder.bind(model, effectId, bindArena_, issues);
    if (!ownedPlan_) {
        return;
    }
    plan_ = &*ownedPlan_;
    layers_.reserve(plan_->layers.size());
    for (const auto& program : plan_->layers) {
        Layer& layer = layers_.emplace_back(program);
        layer.pool.setSize(1U);
        layer.spawner = program.renderers.empty();
        layer.kicked = isKickTarget(program.id);
        layer.usesSimLod = usesSimLod(program);
        layer.positionSlot = positionSlotFor(program);
        layer.simLod = lodConfig_.defaultLod;
        setupSpatialHashes(layer);
        resolveRenderInputs(layer);
    }
}

void EffectRuntime::setupSpatialHashes(Layer& layer) {
    for (const auto& sl : layer.program->spatialLayers) {
        const std::string_view identity = sl.fullName.empty() ? sl.name : sl.fullName;
        const auto known = std::find(spatialHashNames_.begin(), spatialHashNames_.end(), identity);
        const auto slot = static_cast<std::size_t>(known - spatialHashNames_.begin());
        if (known == spatialHashNames_.end()) {
            spatialHashNames_.emplace_back(identity);
            spatialHashesOwned_.push_back(std::make_unique<ProximityHash>(sl.cellSize));
            spatialHashesOwnedAlt_.push_back(std::make_unique<ProximityHash>(sl.cellSize));
        } else {
            spatialHashesOwned_[slot]->setCellSize(sl.cellSize);
            spatialHashesOwnedAlt_[slot]->setCellSize(sl.cellSize);
        }
        layer.spatialHashes.push_back(spatialHashesOwned_[slot].get());
        layer.spatialHashesAlt.push_back(spatialHashesOwnedAlt_[slot].get());
    }
}

bool EffectRuntime::isKickTarget(LayerId id) const noexcept {
    for (const auto& route : plan_->eventRouting.routes) {
        if (route.target.value == id.value && !route.channel.empty()) {
            return true;
        }
    }
    return false;
}

std::size_t EffectRuntime::layerCount() const noexcept {
    return layers_.size();
}

std::size_t EffectRuntime::aliveCount(std::size_t layerIdx) const noexcept {
    return layerIdx < layers_.size() ? layers_[layerIdx].pool.livingCount() : 0U;
}

u64 EffectRuntime::spawnedTotal(std::size_t layerIdx) const noexcept {
    return layerIdx < layers_.size() ? layers_[layerIdx].spawnedTotal : 0U;
}

std::size_t EffectRuntime::poolSize(std::size_t layerIdx) const noexcept {
    return layerIdx < layers_.size() ? layers_[layerIdx].pool.size() : 0U;
}

std::span<const SpawnEvent> EffectRuntime::spawnQueueEvents(std::size_t layerIdx) const noexcept {
    if (layerIdx >= layers_.size()) {
        return {};
    }
    return layers_[layerIdx].spawnQueue.events;
}

std::size_t EffectRuntime::spatialHashCount() const noexcept {
    return spatialHashesOwned_.size();
}

std::string_view EffectRuntime::spatialHashName(std::size_t idx) const noexcept {
    return idx < spatialHashNames_.size() ? std::string_view{spatialHashNames_[idx]}
                                          : std::string_view{};
}

std::vector<ProximityEntry> EffectRuntime::spatialHashEntries(std::size_t idx) const {
    const auto& side = spatialReadIsAlt_ ? spatialHashesOwnedAlt_ : spatialHashesOwned_;
    if (idx >= side.size() || side[idx] == nullptr) {
        return {};
    }
    return side[idx]->entriesInInsertionOrder();
}

ParticleInspection EffectRuntime::inspectParticle(std::size_t layerIdx,
                                                  std::size_t slotIdx) const noexcept {
    ParticleInspection out;
    if (layerIdx >= layers_.size() || slotIdx >= layers_[layerIdx].pool.size()) {
        return out;
    }
    const Layer& layer = layers_[layerIdx];
    out.valid = true;
    out.layerIndex = layerIdx;
    out.slotIndex = slotIdx;
    out.simLod = layer.simLod;
    const ParticlePage* page = layer.pool.livingPage(slotIdx);
    if (page == nullptr) {
        return out;
    }
    const std::size_t lane = slotIdx % kPageSlots;
    const ParticleState& state = page->state(lane);
    out.dead = false;
    out.externals = {page->cells(lane), layer.scripts.fieldCount()};
    out.rngState = state.rng.state();
    out.lifeRatio = state.lifeRatio;
    out.selfId = state.selfId;
    out.parentSelfId = state.birth.parentSelfId;
    return out;
}

u32 EffectRuntime::positionSpread(std::size_t layerIdx, f32 outMin[3],
                                  f32 outMax[3]) const noexcept {
    if (layerIdx >= layers_.size() ||
        layers_[layerIdx].positionSlot >= layers_[layerIdx].scripts.fieldCount()) {
        return 0U;
    }
    const Layer& layer = layers_[layerIdx];
    u32 count = 0U;
    f32 lo[3] = {1e30F, 1e30F, 1e30F};
    f32 hi[3] = {-1e30F, -1e30F, -1e30F};
    layer.pool.forEachLiving([&](const ParticlePage& page, u32 lane) {
        const f32* at = page.cells(lane)[layer.positionSlot * kPageSlots].lanes;
        for (int c = 0; c < 3; ++c) {
            lo[c] = std::min(lo[c], at[c]);
            hi[c] = std::max(hi[c], at[c]);
        }
        ++count;
    });
    if (count > 0U) {
        for (int c = 0; c < 3; ++c) {
            outMin[c] = lo[c];
            outMax[c] = hi[c];
        }
    }
    return count;
}

void EffectRuntime::setLayerModel(std::size_t layerIdx, LayerModel model) {
    if (layerIdx < layers_.size()) {
        layers_[layerIdx].model = model;
    }
}

EffectRuntime::LayerModel EffectRuntime::layerModel(std::size_t layerIdx) const noexcept {
    return layerIdx < layers_.size() ? layers_[layerIdx].model : LayerModel::ModelA;
}

void EffectRuntime::setPoolSize(std::size_t layerIdx, std::size_t count) {
    if (layerIdx < layers_.size()) {
        layers_[layerIdx].pool.setSize(count);
    }
}

void EffectRuntime::setRenderInputMap(std::size_t layerIdx, const LayerRenderInputMap& mapping) {
    if (layerIdx < layers_.size()) {
        layers_[layerIdx].inputMap = mapping;
        resolveRenderInputs(layers_[layerIdx]);
    }
}

void EffectRuntime::setRenderInputMap(std::size_t layerIdx, std::size_t rendererIdx,
                                      const LayerRenderInputMap& mapping) {
    if (layerIdx >= layers_.size()) {
        return;
    }
    auto& maps = layers_[layerIdx].rendererInputMaps;
    if (rendererIdx >= maps.size()) {
        maps.resize(rendererIdx + 1U);
    }
    maps[rendererIdx] = mapping;
    resolveRenderInputs(layers_[layerIdx]);
}

void EffectRuntime::resolveRenderInputs(Layer& layer) {
    layer.renderSources.clear();
    for (std::size_t r = 0; r < layer.program->renderers.size(); ++r) {
        const auto& mapping =
            r < layer.rendererInputMaps.size() ? layer.rendererInputMaps[r] : layer.inputMap;
        layer.renderSources.push_back(resolveRenderSources(
            *layer.program, layer.program->renderers[r], mapping, layer.scripts.fieldCount()));
    }
}

void EffectRuntime::setAttribute(std::string_view name, const std::array<f32, 4>& value) {
    const auto known = std::find(attributeNames_.begin(), attributeNames_.end(), name);
    const auto at = static_cast<std::size_t>(known - attributeNames_.begin());
    if (known == attributeNames_.end()) {
        attributeNames_.emplace_back(name);
        for (Layer& layer : layers_) {
            const auto* b = findBindingAcrossScopes(*layer.program, name);
            layer.attributes.push_back(
                {b != nullptr ? resolveExternalSlot(*b) : LayerScripts::kNoSlot, RegisterValue{}});
        }
    }
    for (Layer& layer : layers_) {
        RegisterValue& field = layer.attributes[at].value;
        std::copy(value.begin(), value.end(), field.lanes);
        field.componentCount = 4;
    }
}

bool EffectRuntime::setBackend(IRenderBackend* backend, IssueBag& issues) {
    backend_ = backend;
    backendPrepared_ = false;
    if (backend_ == nullptr) {
        return true;
    }
    return ensureBackendPrepared(issues);
}

void EffectRuntime::reset() noexcept {
    for (Layer& layer : layers_) {
        layer.pool.clear();
        layer.spawnQueue.clear();
        layer.spawnHead = 0U;
    }
    nextSelfId_ = 1U;
    sceneTime_ = 0.0F;
    initialized_ = false;
    hasLastL2W_ = false;
    motion_ = EffectMotion{};
}

bool EffectRuntime::ensureBackendPrepared(IssueBag& issues) {
    if (backendPrepared_ || backend_ == nullptr || plan_ == nullptr) {
        return backend_ == nullptr || backendPrepared_;
    }
    const bool ok = backend_->prepare(plan_->layers, issues);
    backendPrepared_ = ok;
    return ok;
}

void EffectRuntime::buildPackets() {
    lastPackets_.clear();
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        const Layer& layer = layers_[i];
        for (std::size_t r = 0; r < layer.renderSources.size(); ++r) {
            const auto& renderer = layer.program->renderers[r];
            if (!renderer.isRenderingEnabled) {
                continue;
            }
            auto& packet = lastPackets_.emplace_back(extractFromPool(
                layer.pool, renderer, layer.renderSources[r], namedStreams_, frameArena_));
            packet.emitter = EmitterId{static_cast<u32>(i)};
            packet.layer = layer.program->id;
            packet.rendererIndex = static_cast<u32>(r);
        }
    }
}

LayerFrame EffectRuntime::frameFor(Layer& layer, const EffectFrameInputs& inputs) noexcept {
    LayerFrame frame;
    frame.dt = inputs.dt;
    frame.sceneTime = sceneTime_;
    frame.effectAge = inputs.effectAge;
    frame.effectIsRunning = inputs.effectIsRunning;
    frame.evolveOnDeath = evolveOnDeath_ && layer.program->needsEvolveOnDeath;
    frame.sceneL2W = inputs.emitterL2W;
    frame.cameras = cameras();
    frame.sceneQuery = sceneQuery_;
    frame.motion = &motion_;
    frame.simLod = layer.simLod;
    frame.simLodDistanceMin = lodConfig_.minDist;
    frame.simLodDistanceMax = lodConfig_.maxDist;
    frame.spatialRead = spatialReadIsAlt_ ? layer.spatialHashesAlt : layer.spatialHashes;
    frame.spatialWrite = spatialReadIsAlt_ ? layer.spatialHashes : layer.spatialHashesAlt;
    frame.attributes = layer.attributes;
    frame.spawnQueue = &layer.spawnQueue;
    return frame;
}

// The spawners nothing kicks begin with the effect, one particle each. They are
// born before its first frame, so of that frame their init sees nothing.
void EffectRuntime::initializeOnFirstTick(const EffectFrameInputs& inputs, IssueBag& issues) {
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        Layer& layer = layers_[i];
        if (!layer.spawner || layer.kicked) {
            layer.pool.clear();
            continue;
        }
        layer.pool.setSize(1U);
        const LayerFrame full = frameFor(layer, inputs);
        LayerFrame frame;
        frame.spatialRead = full.spatialRead;
        frame.spatialWrite = full.spatialWrite;
        frame.attributes = full.attributes;
        const ParticleRef born = layer.pool.birth(0U);
        born.state().rng =
            TFastRandU32{layerSeedFor(inputs.baseRngSeed, i) + kRandStateSpawnAddend};
        layer.scripts.init(born, frame, 0.0F, sceneTime_, frameArena_, issues);
    }
}

void EffectRuntime::drainPendingSpawns(std::size_t layerIdx, const LayerFrame& frame,
                                       u32 baseRngSeed, IssueBag& issues) {
    Layer& layer = layers_[layerIdx];
    if (layer.spawnQueue.events.empty()) {
        return;
    }
    // A birth's own script may kick into this queue again.
    std::vector<SpawnEvent> incoming;
    incoming.swap(layer.spawnQueue.events);
    if (layer.pool.size() == 0U) {
        layer.spawnQueue.dropped += incoming.size();
        return;
    }

    const u32 layerSeed = layerSeedFor(baseRngSeed, layerIdx) + kRandStateSpawnAddend;
    for (const auto& ev : incoming) {
        std::optional<std::size_t> slot = layer.pool.freeSlot(layer.spawnHead);
        if (!slot) {
            const std::size_t full = layer.pool.size();
            if (full >= ParticlePool::kMaxSlots) {
                if (!capReported_) {
                    capReported_ = true;
                    std::fprintf(
                        stderr,
                        "[cornflakes] layer %zu pool hit cap %zu; dropping further spawns\n",
                        layerIdx, ParticlePool::kMaxSlots);
                }
                ++layer.spawnQueue.dropped;
                continue;
            }
            layer.pool.setSize(std::min(ParticlePool::kMaxSlots, full * 2U));
            slot = full;
        }
        layer.spawnHead = static_cast<u32>((*slot + 1U) % layer.pool.size());

        // Local fix (B2): the time window is the game's, the time left to the
        // frame's end at its start and at its end (`effect.age` is the age less
        // the end). A spawn sits at one moment, the event's lerped time.
        const f32 left = ev.lerpedTime > 0.0F ? std::min(ev.lerpedTime, frame.dt) : 0.0F;
        const ParticleRef born = layer.pool.birth(*slot);
        ParticleState& state = born.state();
        state.birth = ev;
        state.selfId = nextSelfId_++;
        state.newbornStep = newbornFrameShare_ ? left : -1.0F;
        state.rng = TFastRandU32{ev.parentRngState + layerSeed + static_cast<u32>(*slot)};

        // Local fix (B2): the game's `scene.time` is the frame's end less the
        // window's (`CParticleEvaluator_CPU::Eval`), so an init reads the
        // moment of its birth.
        const f32 bornAt = newbornFrameShare_ ? frame.sceneTime - left : frame.sceneTime;
        layer.scripts.init(born, frame, left, bornAt, frameArena_, issues);
        ++layer.spawnedTotal;
    }
}

void EffectRuntime::updateCameras(const EffectFrameInputs& inputs) noexcept {
    const auto& m = inputs.view.view.m;
    const f32 invScale =
        (inputs.renderUnitsPerSimUnit > 0.0F) ? (1.0F / inputs.renderUnitsPerSimUnit) : 1.0F;
    for (std::size_t j = 0; j < 3U; ++j) {
        camera_.position[j] = -((m[(j * 4U) + 0U] * m[12]) + (m[(j * 4U) + 1U] * m[13]) +
                                (m[(j * 4U) + 2U] * m[14])) *
                              invScale;
    }
    const f32 w = inputs.view.viewport[2];
    const f32 h = inputs.view.viewport[3];
    camera_.resolution[0] = (w >= 1.0F) ? static_cast<i32>(w) : 1;
    camera_.resolution[1] = (h >= 1.0F) ? static_cast<i32>(h) : 1;

    const auto row = [&m](std::size_t i) { return std::array<f32, 3>{m[i], m[4U + i], m[8U + i]}; };
    const auto negate = [](std::array<f32, 3> v) {
        return std::array<f32, 3>{-v[0], -v[1], -v[2]};
    };
    // Local fix: the frame's own X, forward and up, which every host reads off a
    // view whose rows are the camera's right, up and back. In Warcraft III's Z-up
    // frame (`pkSystem::UpdateView` 0x140307480, `CCoordinateFrame` frame 1) that
    // makes "forward" the camera's up and "up" its back; only in a Y-up one do
    // the names hold.
    camera_.basis[0] = row(0);
    camera_.basis[1] = yUp_ ? negate(row(2)) : row(1);
    camera_.basis[2] = yUp_ ? row(1) : row(2);

    const auto& pm = inputs.view.proj.m;
    std::array<f32, 16> clip{};
    for (std::size_t c = 0; c < 4U; ++c) {
        for (std::size_t r = 0; r < 4U; ++r) {
            f32 sum = 0.0F;
            for (std::size_t k = 0; k < 4U; ++k) {
                sum += pm[(k * 4U) + r] * m[(c * 4U) + k];
            }
            clip[(c * 4U) + r] = sum;
        }
    }
    const auto clipRow = [&clip](std::size_t r) {
        return std::array<f32, 4>{clip[r], clip[4U + r], clip[8U + r], clip[12U + r]};
    };
    const std::array<f32, 4> rw = clipRow(3);
    std::array<std::array<f32, 4>, 6> planes{};
    for (std::size_t axis = 0; axis < 3U; ++axis) {
        const std::array<f32, 4> ra = clipRow(axis);
        for (std::size_t lane = 0; lane < 4U; ++lane) {
            planes[axis * 2U][lane] = rw[lane] + ra[lane];
            planes[(axis * 2U) + 1U][lane] = rw[lane] - ra[lane];
        }
    }
    bool frustumOk = true;
    for (auto& p : planes) {
        const f32 len = std::sqrt((p[0] * p[0]) + (p[1] * p[1]) + (p[2] * p[2]));
        if (!(len > 0.0F)) {
            frustumOk = false;
            break;
        }
        const f32 inv = 1.0F / len;
        p = {p[0] * inv, p[1] * inv, p[2] * inv, p[3] * inv * invScale};
    }
    camera_.frustum = planes;
    camera_.hasFrustum = frustumOk;
}

// Local fix: the emitter's motion since the last frame (D2R.exe 0x140FFC560 and
// `effect.velocity`); none on the first.
void EffectRuntime::updateMotion(const EffectFrameInputs& inputs) noexcept {
    motion_.valid = hasLastL2W_ && inputs.dt > 0.0F;
    motion_.prevL2W = hasLastL2W_ ? lastL2W_ : inputs.emitterL2W;
    motion_.dt = inputs.dt;
    for (std::size_t c = 0; c < 3U; ++c) {
        motion_.velocity[c] = motion_.valid
                                  ? (inputs.emitterL2W.m[c][3] - motion_.prevL2W.m[c][3]) / inputs.dt
                                  : 0.0F;
    }
    lastL2W_ = inputs.emitterL2W;
    hasLastL2W_ = true;
}

void EffectRuntime::refreshLayerLods() noexcept {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    static const bool kLodTrace = std::getenv("CF_LOD_TRACE") != nullptr;
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

    for (std::size_t i = 0; i < layers_.size(); ++i) {
        if (!layers_[i].usesSimLod) {
            continue;
        }
        std::array<f32, 3> lo{};
        std::array<f32, 3> hi{};
        const bool boxValid = positionSpread(i, lo.data(), hi.data()) > 0U;
        layers_[i].simLod = computeLodLevel(lodConfig_, cameras(), lo, hi, boxValid);
        if (kLodTrace) {
            std::fprintf(stderr,
                         "[lod] L%zu valid=%d box=(%.2f,%.2f,%.2f)..(%.2f,%.2f,%.2f) eye=(%.2f,"
                         "%.2f,%.2f) lod=%.4f\n",
                         i, boxValid ? 1 : 0, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2],
                         camera_.position[0], camera_.position[1], camera_.position[2],
                         static_cast<double>(layers_[i].simLod));
        }
    }
}

void EffectRuntime::routeEvents(Layer& layer) {
    for (const auto& ev : layer.spawnQueue.events) {
        for (const auto& route : plan_->eventRouting.routes) {
            if (route.globalEventSlotId != ev.eventId || route.target.value >= layers_.size()) {
                continue;
            }
            auto& target = layers_[route.target.value].spawnQueue;
            if (&target == &layer.spawnQueue) {
                continue; // A layer gives no birth to itself.
            }
            SpawnEvent routed = ev;
            routed.sequenceIndex = static_cast<u32>(target.events.size());
            target.events.push_back(routed);
        }
    }
    layer.spawnQueue.events.clear();
}

void EffectRuntime::stepLayer(std::size_t layerIdx, const EffectFrameInputs& inputs,
                              const Spread& spread, IssueBag& issues) {
    Layer& layer = layers_[layerIdx];
    const std::size_t incoming = layer.spawnQueue.events.size();
    const LayerFrame frame = frameFor(layer, inputs);
    if (layer.kicked) {
        drainPendingSpawns(layerIdx, frame, inputs.baseRngSeed, issues);
    } else {
        layer.spawnQueue.clear();
    }

    layer.scripts.beginStep(layer.pool, frame, running_);
    if (!layer.spawner || spawnerEnabled_) {
        const bool packets = layer.model == LayerModel::ModelB;
        layer.scripts.evolve(running_, frame, packets, spread, outcomes_, frameArena_, issues);
        layer.scripts.beginDeaths(running_, dying_);
        layer.scripts.evolve(dying_, frame, packets, spread, outcomes_, frameArena_, issues);
        layer.scripts.takeWrittenLives(running_);
    }

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    static const bool kSpawnTrace = std::getenv("CF_SPAWN_TRACE") != nullptr;
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    if (kSpawnTrace) {
        std::fprintf(stderr,
                     "[spawn] L%zu id=%u pool=%zu alive=%zu kickTgt=%d incoming=%zu kicked=%zu\n",
                     layerIdx, layer.program->id.value, layer.pool.size(), layer.pool.livingCount(),
                     layer.kicked ? 1 : 0, incoming, layer.spawnQueue.events.size());
    }

    routeEvents(layer);
    layer.pool.sweep();
}

std::size_t EffectRuntime::particlesInARow(std::size_t threads) const noexcept {
    std::size_t n = 0;
    for (const Layer& layer : layers_) {
        const std::size_t living = layer.pool.livingCount();
        const bool spreads = layer.model == LayerModel::ModelB && layer.scripts.runsInPackets();
        n += spreads ? std::max(std::min(living, LayerScripts::kGroup), living / threads) : living;
    }
    return n;
}

bool EffectRuntime::tick(const EffectFrameInputs& inputs, IssueBag& issues, const Spread& spread) {
    if (plan_ == nullptr) {
        return false;
    }
    spatialReadIsAlt_ = !spatialReadIsAlt_;
    for (auto& h : (spatialReadIsAlt_ ? spatialHashesOwned_ : spatialHashesOwnedAlt_)) {
        h->clear();
    }

    updateCameras(inputs);
    refreshLayerLods();
    if (!initialized_) {
        initializeOnFirstTick(inputs, issues);
        initialized_ = true;
    }
    sceneTime_ += inputs.dt;
    updateMotion(inputs);

    for (std::size_t i = 0; i < layers_.size(); ++i) {
        stepLayer(i, inputs, spread, issues);
    }
    buildPackets();
    if (backend_ != nullptr) {
        if (!ensureBackendPrepared(issues)) {
            return false;
        }
        backend_->submit(std::span<const RenderPacket>{lastPackets_.data(), lastPackets_.size()},
                         inputs.view, issues);
    }
    return true;
}

}
