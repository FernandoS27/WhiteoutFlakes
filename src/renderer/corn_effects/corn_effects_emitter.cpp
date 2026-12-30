#include "renderer/corn_effects/corn_effects_emitter.h"
#include "renderer/corn_effects/corn_render_inputs.h"
#include "renderer/physics/ground_plane.h"

#include "renderer/assets/asset_manager.h"

#include <cornflakes/interface/asset/effect_asset_model.hpp>
#include <cornflakes/interface/binding/effect_execution_plan.hpp>
#include <cornflakes/interface/binding/external_binding.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>
#include <cornflakes/interface/render/pool_extractor.hpp>
#include <cornflakes/interface/render/render_packet.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>
#include <cornflakes/interface/sim/scene_query.hpp>
#include <cornflakes/interface/sim/state_digest.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::corn_effects {

namespace {

std::atomic<u64> g_nextEffectId{1};

::whiteout::cornflakes::EffectId NextEffectId() {
    return ::whiteout::cornflakes::EffectId{g_nextEffectId.fetch_add(1, std::memory_order_relaxed)};
}

} // namespace

CornEffectsEmitter::CornEffectsEmitter(assets::AssetManager& assets, std::string pkbPath,
                                       std::string animVisibilityGuide, i32 replaceableId,
                                       bool cornEffectsScaling)
    : assets_(assets), pkbPath_(std::move(pkbPath)),
      animVisibilityGuide_(std::move(animVisibilityGuide)), cornEffectsScaling_(cornEffectsScaling),
      replaceableId_(replaceableId) {
    ParseAnimVisibilityGuide();
    // Acquire a Particle slot for this .pkb path. The slot starts
    // empty; the host's pump fetches + parses the bytes and the
    // model pointer swaps in via CommitPrepared. TrySpawn polls
    // ParticleAssetOf each tick until it's non-null.
    if (!pkbPath_.empty())
        asset_ = assets_.Acquire(assets::AssetKind::Effect, assets::kSoleSubKind, pkbPath_);
}

CornEffectsEmitter::~CornEffectsEmitter() = default;

void CornEffectsEmitter::SetSimFrame(const Matrix44f& simAxesToWorld, f32 worldUnitsPerSimUnit) {
    simFrame_ = SimFrame{simAxesToWorld, simAxesToWorld.transpose(), worldUnitsPerSimUnit};
    gameToCornEffectsScale_ = worldUnitsPerSimUnit > 0.0f ? 1.0f / worldUnitsPerSimUnit : 1.0f;
}

Vector3f CornEffectsEmitter::SimToWorldPoint(const Vector3f& sim) const {
    if (!simFrame_) {
        const f32 k = gameToCornEffectsScale_ > 0.0f ? 1.0f / gameToCornEffectsScale_ : 1.0f;
        return {sim.x * k, sim.y * k, sim.z * k};
    }
    const Vector3f w = ::whiteout::transform_point(sim, simFrame_->axes);
    const f32 k = simFrame_->worldPerSim;
    return {w.x * k, w.y * k, w.z * k};
}

Vector4f CornEffectsEmitter::LivePivot() const {
    const f32 s = gameToCornEffectsScale_;
    const Vector3f p = simFrame_ ? ::whiteout::transform_point(position_, simFrame_->axesInv) : position_;
    return {p.x * s, p.y * s, p.z * s, GetQuadScale()};
}

void CornEffectsEmitter::SimBoxToWorld(const Vector3f& lo, const Vector3f& hi, Vector3f& outMin,
                                       Vector3f& outMax) const {
    outMin = {1e30f, 1e30f, 1e30f};
    outMax = {-1e30f, -1e30f, -1e30f};
    for (i32 corner = 0; corner < 8; ++corner) {
        const Vector3f at = SimToWorldPoint({(corner & 1) ? hi.x : lo.x, (corner & 2) ? hi.y : lo.y,
                                             (corner & 4) ? hi.z : lo.z});
        outMin = {std::min(outMin.x, at.x), std::min(outMin.y, at.y), std::min(outMin.z, at.z)};
        outMax = {std::max(outMax.x, at.x), std::max(outMax.y, at.y), std::max(outMax.z, at.z)};
    }
}

void CornEffectsEmitter::SetWeatherParams(const Vector3f& position, const Vector2f& size,
                                          f32 emissionRate) {
    weatherPosition_ = position;
    weatherSize_ = size;
    weatherEmissionRate_ = emissionRate;
}

void CornEffectsEmitter::SetOwningAgentVisibility(bool visible) {
    const bool wasVisible = (simFlags_ & SimFlag_OwningAgentIsVisible) != 0;
    if (visible && !wasVisible) {
        simFlags_ |= SimFlag_OwningAgentBecameVisible;
    }
    if (visible)
        simFlags_ |= SimFlag_OwningAgentIsVisible;
    else
        simFlags_ &= ~SimFlag_OwningAgentIsVisible;
}

// `ParseAnimationStates` (0x14031C610), in corn_guide.h.
void CornEffectsEmitter::ParseAnimVisibilityGuide() {
    guide_ = CornGuide::Parse(animVisibilityGuide_);
    if (!guide_.defaultOn)
        simFlags_ |= SimFlag_SystemDead;
}

void CornEffectsEmitter::SyncSequenceCycle(i32 cycle, bool forcedLoop) {
    if (lastSeenCycle_ < 0) {
        lastSeenCycle_ = cycle;
        return;
    }
    if (cycle != lastSeenCycle_) {
        lastSeenCycle_ = cycle;
        if (forcedLoop && sequenceScoped_) {
            RetireLive((simFlags_ & SimFlag_OwningAgentIsVisible) != 0);
            simFlags_ &= ~SimFlag_KilledByEffect;
        }
    }
}

// `SetCurrentAnimationName` (0x14031CAC0): a case-insensitive substring match
// against the list opposite the default flips it. Disabling also clears the
// natural-death bit, so an effect that died out spawns again once re-enabled.
void CornEffectsEmitter::SetCurrentAnimationName(const char* name) {
    const std::string newName = name ? std::string(name) : std::string();
    if (newName == currentAnimName_)
        return;
    currentAnimName_ = newName;

    const bool enabled = guide_.Allows(currentAnimName_);
    sequenceScoped_ = enabled && !guide_.defaultOn;
    if (enabled) {
        simFlags_ &= ~SimFlag_SystemDead;
    } else {
        simFlags_ =
            (simFlags_ & ~(SimFlag_SystemDead | SimFlag_KilledByEffect)) | SimFlag_SystemDead;
    }
}

::whiteout::cornflakes::Mat4x3 CornEffectsEmitter::ToCornflakesL2W(const Matrix44f& m) {
    ::whiteout::cornflakes::Mat4x3 out{};
    for (i32 i = 0; i < 3; ++i) {
        for (i32 j = 0; j < 3; ++j) {
            out.m[i][j] = m.data[j][i];
        }
        out.m[i][3] = m.data[3][i];
    }
    return out;
}

namespace {

// Our view matrix and cornflakes' agree on storage — a flat row-major copy is
// read back as the same basis vectors and the same eye position — but not on
// handedness: ours is the left-handed one with +forward in column 2, while
// cornflakes (like the GL reference it was derived from) expects OpenGL's
// -forward there. Negating that column flips both the basis and the translation
// lane that pairs with it, which is exactly the conversion.
::whiteout::cornflakes::Mat4 ToCornflakesViewMat4(const Matrix44f& m) {
    ::whiteout::cornflakes::Mat4 out{};
    for (i32 r = 0; r < 4; ++r) {
        for (i32 c = 0; c < 4; ++c)
            out.m[static_cast<size_t>(r) * 4 + static_cast<size_t>(c)] =
                (c == 2) ? -m.data[r][c] : m.data[r][c];
    }
    return out;
}

// The projection that pairs with that view. Two changes, both forced by the
// view's flip: row 2 negates so the matrix consumes -z, and clip z is remapped
// from Direct3D's [0,1] to OpenGL's [-1,1] (z' = 2z - w) so the near/far planes
// cornflakes extracts from proj*view bound the frustum it actually renders.
::whiteout::cornflakes::Mat4 ToCornflakesProjMat4(const Matrix44f& m) {
    ::whiteout::cornflakes::Mat4 out{};
    for (i32 r = 0; r < 4; ++r) {
        const f32 s = (r == 2) ? -1.0f : 1.0f;
        const f32 row[4] = {s * m.data[r][0], s * m.data[r][1], s * m.data[r][2],
                            s * m.data[r][3]};
        const size_t b = static_cast<size_t>(r) * 4;
        out.m[b + 0] = row[0];
        out.m[b + 1] = row[1];
        out.m[b + 2] = 2.0f * row[2] - row[3];
        out.m[b + 3] = row[3];
    }
    return out;
}

} // namespace

// Pull the latest parsed model from the slot. Null until the host's pump
// fetches + parses + commits the .pkb bytes, at which point the slot's
// generation bumps and we see the model. No retry storm — Acquire was a
// one-time op in the constructor; here we just observe the slot.
const ::whiteout::cornflakes::EffectAssetModel* CornEffectsEmitter::PollAssetModel() {
    if (asset_) {
        const u32 g = assets_.GenerationOf(asset_.Slot());
        if (g != lastAssetGen_) {
            assetModel_ = assets_.ParticleAssetOf(asset_.Slot());
            lastAssetGen_ = g;
        }
    }
    return assetModel_;
}

bool CornEffectsEmitter::TrySpawn() {
    if (!PollAssetModel())
        return false;
    if (live_.runtime)
        return true;

    auto bindArena =
        std::make_unique<::whiteout::cornflakes::ExpandingArena>(std::size_t{1U} << 16);
    // It grows to what the effect draws: most draw little, and a scene has hundreds.
    auto frameArena =
        std::make_unique<::whiteout::cornflakes::ExpandingArena>(std::size_t{1U} << 12);

    ::whiteout::cornflakes::IssueBag issues;
    const auto effectId = NextEffectId();
    // Distinct per instance (so two copies of the same effect don't move in
    // lockstep) but reproducible across runs, unlike an address-derived seed.
    const u32 rngSeed =
        fixedSeed_ ? *fixedSeed_ : static_cast<u32>(effectId.value * 2654435761ull) ^ 0xC0FFEE00u;
    // Another game's effect plays in its own frame (D2R's Y-up one).
    auto rt = std::make_unique<::whiteout::cornflakes::EffectRuntime>(
        *assetModel_, effectId, *bindArena, *frameArena, issues, meshProvider_,
        textureProvider_, vectorFieldProvider_, simFrame_.has_value());
    if (!rt->isValid()) {
        std::fprintf(stderr, "[corn_fx] ERR: TrySpawn '%s' produced invalid runtime:\n",
                     pkbPath_.c_str());
        for (const auto& iss : issues.view()) {
            std::fprintf(stderr, "[corn_fx]   bind issue cat=%u code=%u sev=%u: %.*s\n",
                         (unsigned)iss.category, iss.code, (unsigned)iss.severity,
                         (int)iss.message.size(), iss.message.data());
        }
        RecordIssues(issues, 0.0f);
        return false;
    }
    // `scene.intersect` hits the grid, the ground every viewer consumer shares
    // (CORN_SC2_BUGS_HANDOFF.md B3). The plane is z = 0 in model and sim units alike.
    static const ::whiteout::cornflakes::PlaneSceneQuery kGround{physics::kGroundZ};
    rt->setSceneQuery(&kGround);

    // Input maps, then pool sizes, then the execution model — the order the
    // engine-verified reference uses. setLayerModel switches a pool over to
    // planar registers and seeds them from the particles that exist at that
    // moment, so it belongs after the resize that decides how many there are.
    ApplyRenderInputMaps(*rt, kDefaultRenderPoolSize);

    // Run every layer through the 32-lane SIMT interpreter. Selection is
    // per-layer and must land before the first tick, since it also switches the
    // pool over to planar registers. Layers whose evolve program has side
    // effects the packet model can't order (spatial inserts) detect that and
    // fall back to the scalar interpreter on their own.
    // WF_CORN_MODEL=a falls back to the scalar reference interpreter, which is
    // how a SIMT-specific divergence gets bisected (cornflakes_gl exposes the
    // same switch as CORNFLAKES_GL_MODEL).
    static const bool kUseModelA = [] {
        const char* e = std::getenv("WF_CORN_MODEL");
        return e != nullptr && (*e == 'a' || *e == 'A');
    }();
    for (size_t i = 0; i < rt->layerCount(); ++i) {
        rt->setLayerModel(i, kUseModelA
                                 ? ::whiteout::cornflakes::EffectRuntime::LayerModel::ModelA
                                 : ::whiteout::cornflakes::EffectRuntime::LayerModel::ModelB);
    }

    // Another game's materials are drawn by name, which the packets then carry.
    if (simFrame_)
        rt->setNamedStreams(true);

    std::unique_ptr<CornEffectsGfxBackend> backend;
    if (backendInit_) {
        backend = std::make_unique<CornEffectsGfxBackend>(*backendInit_);
        if (simFrame_) {
            Matrix44f simToWorld = simFrame_->axes;
            for (i32 r = 0; r < 3; ++r)
                for (i32 col = 0; col < 3; ++col)
                    simToWorld.data[r][col] *= simFrame_->worldPerSim;
            backend->SetD2r(simToWorld, simFrame_->worldPerSim);
        }
        const bool prep = rt->setBackend(backend.get(), issues);
        if (!prep) {
            std::fprintf(stderr, "[corn_fx] WARN: TrySpawn '%s' backend prepare failed:\n",
                         pkbPath_.c_str());
            for (const auto& iss : issues.view()) {
                std::fprintf(stderr, "[corn_fx]   prepare issue cat=%u code=%u sev=%u: %.*s\n",
                             (unsigned)iss.category, iss.code, (unsigned)iss.severity,
                             (int)iss.message.size(), iss.message.data());
            }
        }
    }

    // The bind's issues and the backend prepare's, together.
    RecordIssues(issues, 0.0f);

    live_.bindArena = std::move(bindArena);
    live_.frameArena = std::move(frameArena);
    live_.runtime = std::move(rt);
    live_.backend = std::move(backend);
    live_.rngSeed = rngSeed;
    live_.effectAge = 0.0f;
    live_.forceVisible = false;
    spawned_ = true;
    return true;
}

namespace {

// Ticks an instance has to stand empty before it counts as finished: a spawn
// queued in one tick is drained in the next, so one empty tick can still be
// followed by particles.
constexpr u8 kEmptyTicksToFinish = 2;

// Any particle left in a layer that draws. A stopped instance's spawner layers
// are frozen (`setSpawnerEnabled(false)` skips them), so they never die and
// cannot be what keeps it on the dying list.
bool HasDrawnParticles(const ::whiteout::cornflakes::EffectRuntime& rt) {
    const auto* plan = rt.plan();
    for (std::size_t i = 0; i < rt.layerCount(); ++i) {
        if (plan != nullptr && i < plan->layers.size() && plan->layers[i].renderers.empty())
            continue;
        if (rt.aliveCount(i) != 0)
            return true;
    }
    return false;
}

// What an instance reads before its node has sent it anything: a replayed one
// still holds what it was sent last.
void SendDefaults(::whiteout::cornflakes::EffectRuntime& rt) {
    if (const auto* plan = rt.plan())
        for (const auto& layer : plan->layers)
            for (const auto& attr : layer.attributeDefaults)
                rt.setAttribute(attr.name, attr.defaultValue);
}

// Any particle in any layer, spawners included: an instance with none has
// finished on its own.
bool HasAnyParticles(const ::whiteout::cornflakes::EffectRuntime& rt) {
    for (std::size_t i = 0; i < rt.layerCount(); ++i)
        if (rt.aliveCount(i) != 0)
            return true;
    return false;
}

} // namespace

// The lambda `ForEachInstance` runs on the live instance and every dying one
// (0x14031B890), with the fields as they stand.
void CornEffectsEmitter::PushAttributes(::whiteout::cornflakes::EffectRuntime& rt) {
    using ArrF4 = std::array<f32, 4>;

    rt.setAttribute("__a_Game.LifespanMultiplier", ArrF4{lifeSpanMultiplier_, 0, 0, 0});
    rt.setAttribute("__a_Game.EmissionRateMultiplier", ArrF4{emissionRateMultiplier_, 0, 0, 0});
    rt.setAttribute("__a_Game.SpeedMultiplier", ArrF4{speedMultiplier_, 0, 0, 0});
    rt.setAttribute("__a_Game.ColorMultiplier", ArrF4{color_.x, color_.y, color_.z, color_.w});

    // Only for replaceableId 0 or 1 (0 is read as 1); any other leaves the
    // effect's own default in place.
    if (replaceableId_ == 0 || replaceableId_ == 1) {
        rt.setAttribute("__a_Game.TeamColor", ArrF4{replaceableColor_.x, replaceableColor_.y,
                                                    replaceableColor_.z, replaceableColor_.w});
    }

    const f32 s = gameToCornEffectsScale_;
    // A lightning effect's far end; nothing else writes the field, so every
    // other emitter sends zero.
    rt.setAttribute("__a_Game.TargetPosition", ArrF4{0, 0, 0, 0});
    rt.setAttribute("__a_Game.Scale", ArrF4{GetCornFxScale(), 0, 0, 0});
    rt.setAttribute("__a_Weather.TileCenter", ArrF4{s * weatherPosition_.x, s * weatherPosition_.y,
                                                    s * weatherPosition_.z, 0});
    rt.setAttribute("__a_Weather.Size", ArrF4{s * weatherSize_.x, s * weatherSize_.y, 0, 0});
    rt.setAttribute("__a_Weather.EmissionRate", ArrF4{weatherEmissionRate_, 0, 0, 0});

    for (const auto& [name, value] : attributeOverrides_)
        rt.setAttribute(name, value);
}

// The host's restart (a rewind): the dying go, the live instance replays from
// its first frame with its own seed, and an effect that had finished may run
// again.
void CornEffectsEmitter::ResetRuntime() {
    dying_.clear();
    simFlags_ &= ~SimFlag_KilledByEffect;
    if (triggered_) {
        // Rewound, it waits for its events again.
        live_ = RuntimeBundle{};
        lastTrigger_ = 0;
        pendingFire_ = false;
        latched_ = false;
        return;
    }
    if (!live_.runtime)
        return;
    live_.runtime->reset();
    live_.effectAge = 0.0f;
    live_.started = false;
    live_.emptyTicks = 0;
}

void CornEffectsEmitter::SetTrigger(u32 count) {
    if (!triggered_ || count == lastTrigger_)
        return;
    lastTrigger_ = count;
    if (count == 0)
        return;
    // A fresh instance; the last one lives out what it emitted.
    if (live_.runtime)
        RetireLive((simFlags_ & SimFlag_OwningAgentIsVisible) != 0);
    simFlags_ &= ~SimFlag_KilledByEffect;
    pendingFire_ = true;
    latched_ = false;
}

void CornEffectsEmitter::Restart() {
    dying_.clear();
    live_ = RuntimeBundle{};
    simFlags_ &= ~(SimFlag_KilledByEffect | SimFlag_HostStopped);
    spawned_ = false;
    // A triggered one waits for its events again.
    lastTrigger_ = 0;
    pendingFire_ = false;
    latched_ = false;
}

void CornEffectsEmitter::RetireLive(bool drawn) {
    if (!live_.runtime)
        return;
    live_.runtime->setSpawnerEnabled(false);
    live_.forceVisible = drawn;
    live_.emptyTicks = 0;
    dying_.push_back(std::move(live_));
    live_ = RuntimeBundle{};
}

std::size_t CornEffectsEmitter::StepParticles(std::size_t i, std::size_t threads) const {
    return steps_[i].bundle->runtime->particlesInARow(threads);
}

void CornEffectsEmitter::RunStep(std::size_t i, f32 dt, const ::whiteout::cornflakes::Spread& spread) {
    Step& step = steps_[i];
    RuntimeBundle& bundle = *step.bundle;
    bundle.frameArena->reset();
    const f32 s = gameToCornEffectsScale_;

    ::whiteout::cornflakes::EffectFrameInputs inputs;
    inputs.dt = dt;
    inputs.effectAge = bundle.effectAge;
    // The node's rotation, unscaled, and its translation in sim units: the
    // node's scale never reaches the simulation (`pkInstance::Update`).
    Vector3f simPosition{position_.x * s, position_.y * s, position_.z * s};
    Matrix44f simView = frameInputs_.view;
    if (simFrame_) {
        // Into the game's own axes: the node turned by the inverse of the frame,
        // its place in sim units, and the camera seen from those axes.
        Matrix44f l2s = modelToWorld_ * simFrame_->axesInv;
        const Vector3f p = ::whiteout::transform_point(position_, simFrame_->axesInv);
        simPosition = {p.x * s, p.y * s, p.z * s};
        l2s.data[3][0] = simPosition.x;
        l2s.data[3][1] = simPosition.y;
        l2s.data[3][2] = simPosition.z;
        inputs.emitterL2W = ToCornflakesL2W(l2s);
        simView = simFrame_->axes * frameInputs_.view;
    } else {
        inputs.emitterL2W = ToCornflakesL2W(modelToWorld_);
        inputs.emitterL2W.m[0][3] = simPosition.x;
        inputs.emitterL2W.m[1][3] = simPosition.y;
        inputs.emitterL2W.m[2][3] = simPosition.z;
    }
    inputs.baseRngSeed = bundle.rngSeed;
    inputs.effectIsRunning = step.running;

    if (bundle.backend) {
        CornEffectsFrameInputs fi = frameInputs_;
        fi.world = modelToWorld_;
        if (simFrame_) {
            // The billboarder builds in sim space: the camera's axes there, its
            // eye in sim units.
            fi.view = simView;
            for (i32 c = 0; c < 3; ++c)
                fi.view.data[3][c] *= s;
        }
        bundle.backend->SetFrameInputs(fi);
        bundle.backend->SetInstancePivot({simPosition.x, simPosition.y, simPosition.z, step.quadScale});
    }

    inputs.view.viewport = {frameInputs_.viewportRect.x, frameInputs_.viewportRect.y,
                            frameInputs_.viewportRect.z, frameInputs_.viewportRect.w};
    inputs.view.effectTime = frameInputs_.effectTime;
    // The camera, not just the viewport. `view.position` is a real bytecode
    // binding — plenty of shipped effects orient or fade against the eye — and
    // an unset view leaves it at the origin, where an effect that normalises
    // (particle - eye) for a particle sitting on the emitter divides by zero and
    // writes NaN into its own Position field. That reads downstream as a quad
    // with NaN corners, which the rasteriser drops: the whole effect renders
    // nothing at all.
    inputs.view.view = ToCornflakesViewMat4(simView);
    inputs.view.proj = ToCornflakesProjMat4(frameInputs_.projection);
    // Renderer units per sim unit, which is what the eye position is divided by
    // to land in the same space the particles live in.
    inputs.renderUnitsPerSimUnit = s > 0.0f ? (1.0f / s) : 1.0f;

    bundle.runtime->setSpawnerEnabled(step.running);
    // `ForEachInstance` passes over an instance that is not alive, and one is
    // only from `pkInstance::Update`'s Start on, after it in `InternalUpdate`:
    // Warcraft III's first update runs on the defaults the effect declares.
    if (bundle.started || simFrame_)
        PushAttributes(*bundle.runtime);
    else
        SendDefaults(*bundle.runtime);
    bundle.started = true;
    bundle.runtime->tick(inputs, step.issues, spread);
    if (step.running)
        bundle.effectAge += dt;

    // Hidden, it still simulates; the game draws it at scale 0.
    if (!step.drawn && bundle.backend)
        bundle.backend->Pending().Clear();
}

// `InternalUpdate` (0x14031C040), in its order: free the dying that have
// nothing left, the teleport kill, spawn, then tick the dying and the live
// instance. The live one that finishes on its own is gone for good — only the
// guide switching it off and on, a teleport or a restart brings it back — and
// one the guide or a pause stops retires to the dying list, so what it already
// emitted lives out.
void CornEffectsEmitter::Update(f32 dt, bool paused) {
    BeginUpdate(paused);
    for (std::size_t i = 0; i < steps_.size(); ++i)
        RunStep(i, dt);
    EndUpdate(dt);
}

void CornEffectsEmitter::BeginUpdate(bool paused) {
    const bool hadPrevPos = (simFlags_ & SimFlag_UpdatedByAnim) != 0;

    if (paused)
        simFlags_ |= SimFlag_Paused;
    else
        simFlags_ &= ~SimFlag_Paused;

    const Vector3f newPos = {
        modelToWorld_.data[3][0],
        modelToWorld_.data[3][1],
        modelToWorld_.data[3][2],
    };
    const Vector3f oldPos = hadPrevPos ? position_ : newPos;
    position_ = newPos;

    std::erase_if(dying_, [](const RuntimeBundle& b) {
        return !b.runtime || b.emptyTicks >= kEmptyTicksToFinish;
    });

    // A jump of more than 200 units as the owner reappears kills every
    // instance outright (`KillCurrentEffect`): nothing lives out, and one that
    // had finished may spawn again.
    if ((simFlags_ & SimFlag_OwningAgentBecameVisible) != 0) {
        simFlags_ &= ~SimFlag_OwningAgentBecameVisible;
        const f32 dx = oldPos.x - newPos.x;
        const f32 dy = oldPos.y - newPos.y;
        const f32 dz = oldPos.z - newPos.z;
        if (dx * dx + dy * dy + dz * dz > 200.0f * 200.0f) {
            dying_.clear();
            live_ = RuntimeBundle{};
            simFlags_ &= ~SimFlag_KilledByEffect;
        }
    }

    simFlags_ |= SimFlag_UpdatedByAnim;

    // One opened on its own plays again once all of it has died out.
    if (replayWhenDone_ && !live_.runtime && dying_.empty())
        simFlags_ &= ~SimFlag_KilledByEffect;
    const bool visible = (simFlags_ & SimFlag_OwningAgentIsVisible) != 0;
    const bool finished = (simFlags_ & SimFlag_KilledByEffect) != 0;
    // Drop the `assetModel_ &&` gate so the web build's lazy retry inside
    // TrySpawn can run when the .pkb arrives after the emitter was constructed.
    // TrySpawn returns false cleanly when assetModel_ is still null.
    if (triggered_) {
        // Only an event spawns it; one that stays put keeps where it fired.
        if (!live_.runtime && visible && ShouldBeSpawning() && pendingFire_ && TrySpawn()) {
            pendingFire_ = false;
            latched_ = true;
        }
    } else if (!live_.runtime && visible && ShouldBeSpawning() && !finished) {
        TrySpawn();
    }

    // A dying instance is scaled by the node whatever popcornScaling says, as
    // `InternalUpdate` passes it.
    steps_.clear();
    for (RuntimeBundle& b : dying_)
        steps_.push_back({&b, false, hostScale_, visible || b.forceVisible, b.effectAge, {}});
    if (live_.runtime)
        steps_.push_back({&live_, true, GetQuadScale(), visible, live_.effectAge, {}});
}

void CornEffectsEmitter::EndUpdate(f32 dt) {
    for (const Step& step : steps_)
        RecordIssues(step.issues, step.age);
    steps_.clear();

    const bool visible = (simFlags_ & SimFlag_OwningAgentIsVisible) != 0;
    // A zero step simulates nothing, so it is no evidence an instance is done:
    // a paused view renders any number of them.
    const bool stepped = dt > 0.0f;
    if (stepped)
        for (RuntimeBundle& b : dying_)
            b.emptyTicks = HasDrawnParticles(*b.runtime) ? 0 : static_cast<u8>(b.emptyTicks + 1);

    if (live_.runtime) {
        if (stepped)
            live_.emptyTicks = HasAnyParticles(*live_.runtime) ? 0 : static_cast<u8>(live_.emptyTicks + 1);
        if (live_.emptyTicks >= kEmptyTicksToFinish) {
            simFlags_ |= SimFlag_KilledByEffect;
            live_ = RuntimeBundle{};
        } else if (!ShouldBeSpawning()) {
            RetireLive(visible);
        } else if (replayWhenDone_ && stepped) {
            // A one-shot keeps its spawner alive: it is done once what it
            // drew has gone, and plays again a moment later.
            constexpr u8 kQuietTicksToReplay = 15;
            if (HasDrawnParticles(*live_.runtime)) {
                replayDrew_ = true;
                replayQuiet_ = 0;
            } else if (replayDrew_ && ++replayQuiet_ >= kQuietTicksToReplay) {
                live_ = RuntimeBundle{};
                replayDrew_ = false;
                replayQuiet_ = 0;
            }
        }
    }

    simFlags_ &= ~SimFlag_RenderAttempted;
}

bool CornEffectsEmitter::Alive() const {
    return TotalAlive() > 0;
}

// Particles alive in every instance, live and dying.
i32 CornEffectsEmitter::TotalAlive() const {
    i32 n = 0;
    const auto count = [&n](const RuntimeBundle& b) {
        if (!b.runtime)
            return;
        for (std::size_t i = 0; i < b.runtime->layerCount(); ++i)
            n += static_cast<i32>(b.runtime->aliveCount(i));
    };
    count(live_);
    for (const RuntimeBundle& b : dying_)
        count(b);
    return n;
}

// ---- The probe (EffectView) ----

namespace {

constexpr std::size_t kMaxIssues = 256;
constexpr std::string_view kAttributePrefix = "__a_";

std::string_view WithoutAttributePrefix(std::string_view name) {
    if (name.starts_with(kAttributePrefix))
        name.remove_prefix(kAttributePrefix.size());
    return name;
}

// The attribute some layer declares as @p name, in the runtime's own spelling.
const ::whiteout::cornflakes::AttributeDefault* FindDeclaredAttribute(
    const ::whiteout::cornflakes::EffectRuntime& rt, std::string_view name) {
    if (const auto* plan = rt.plan())
        for (const auto& layer : plan->layers)
            for (const auto& attr : layer.attributeDefaults)
                if (WithoutAttributePrefix(attr.name) == name)
                    return &attr;
    return nullptr;
}

void AppendJsonString(std::string& out, std::string_view s) {
    out += '"';
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char esc[8];
            std::snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(c));
            out += esc;
        } else {
            out += c;
        }
    }
    out += '"';
}

// JSON has no NaN or infinity.
void AppendJsonNumber(std::string& out, f32 v) {
    if (!std::isfinite(v)) {
        out += "null";
        return;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(v));
    out += buf;
}

// An integer or bool register keeps its bits in the float lanes.
bool IsIntegerBank(u8 b) {
    namespace bank = ::whiteout::cornflakes::bank;
    return b == bank::kBool || b == bank::kBool3 || b == bank::kInt || b == bank::kInt2 ||
           b == bank::kInt2Alt || b == bank::kInt3 || b == bank::kInt4;
}

} // namespace

const ::whiteout::cornflakes::EffectRuntime* CornEffectsEmitter::NewestRuntime() const {
    if (live_.runtime)
        return live_.runtime.get();
    for (auto it = dying_.rbegin(); it != dying_.rend(); ++it)
        if (it->runtime)
            return it->runtime.get();
    return nullptr;
}

std::size_t CornEffectsEmitter::LayerCount() const {
    const auto* rt = NewestRuntime();
    return rt ? rt->layerCount() : 0;
}

std::string_view CornEffectsEmitter::LayerName(std::size_t layer) const {
    const auto* rt = NewestRuntime();
    const auto* plan = rt ? rt->plan() : nullptr;
    return plan && layer < plan->layers.size() ? plan->layers[layer].name : std::string_view{};
}

u32 CornEffectsEmitter::AliveCount(std::size_t layer) const {
    std::size_t n = 0;
    if (live_.runtime)
        n += live_.runtime->aliveCount(layer);
    for (const RuntimeBundle& b : dying_)
        if (b.runtime)
            n += b.runtime->aliveCount(layer);
    return static_cast<u32>(n);
}

u64 CornEffectsEmitter::SpawnedTotal(std::size_t layer) const {
    u64 n = 0;
    if (live_.runtime)
        n += live_.runtime->spawnedTotal(layer);
    for (const RuntimeBundle& b : dying_)
        if (b.runtime)
            n += b.runtime->spawnedTotal(layer);
    return n;
}

u32 CornEffectsEmitter::LivePoolSize(std::size_t layer) const {
    return live_.runtime ? static_cast<u32>(live_.runtime->poolSize(layer)) : 0;
}

// In sim units, both sources. As ComputeWorldParticleBounds: the draw-time
// scale about the emitter, then corn space to game units.
bool CornEffectsEmitter::LayerBounds(std::size_t layer, Vector3f& outMin, Vector3f& outMax) const {
    namespace cf = ::whiteout::cornflakes;
    const Vector4f livePivot = LivePivot();
    const f32 pivot[3] = {livePivot.x, livePivot.y, livePivot.z};
    f32 lo[3] = {1e30f, 1e30f, 1e30f};
    f32 hi[3] = {-1e30f, -1e30f, -1e30f};
    bool have = false;
    const auto add = [&](const RuntimeBundle& b, f32 quadScale) {
        if (!b.runtime)
            return;
        const cf::EffectRuntime& rt = *b.runtime;
        f32 mn[3] = {1e30f, 1e30f, 1e30f};
        f32 mx[3] = {-1e30f, -1e30f, -1e30f};
        bool found = rt.positionSpread(layer, mn, mx) != 0;
        // positionSpread finds the field by the baker's names (`__Position`,
        // `Position_`); cornsyrup keeps its source's. A layer that draws says
        // which field it draws at: its packets carry that field.
        if (!found && rt.aliveCount(layer) != 0 && layer < rt.layerCount()) {
            const u32 id = rt.plan()->layers[layer].id.value;
            for (const auto& pkt : rt.lastPackets()) {
                if (pkt.layer.value != id)
                    continue;
                const auto bytes = pkt.slots[static_cast<std::size_t>(cf::RenderSlot::Position)];
                const std::size_t n = std::min<std::size_t>(pkt.particleCount, bytes.size() / sizeof(cf::Float3));
                const auto* pos = reinterpret_cast<const cf::Float3*>(bytes.data());
                for (std::size_t p = 0; p < n; ++p) {
                    const f32 at[3] = {pos[p].x, pos[p].y, pos[p].z};
                    for (int c = 0; c < 3; ++c) {
                        mn[c] = std::min(mn[c], at[c]);
                        mx[c] = std::max(mx[c], at[c]);
                    }
                    found = true;
                }
            }
        }
        if (!found)
            return;
        const f32 w = std::max(quadScale, 0.0f);
        for (int c = 0; c < 3; ++c) {
            lo[c] = std::min(lo[c], pivot[c] + (mn[c] - pivot[c]) * w);
            hi[c] = std::max(hi[c], pivot[c] + (mx[c] - pivot[c]) * w);
        }
        have = true;
    };
    add(live_, GetQuadScale());
    for (const RuntimeBundle& b : dying_)
        add(b, hostScale_);
    if (!have)
        return false;
    SimBoxToWorld({lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}, outMin, outMax);
    return true;
}

std::vector<std::string> CornEffectsEmitter::DeclaredAttributes() const {
    std::vector<std::string> out;
    const auto* rt = NewestRuntime();
    const auto* plan = rt ? rt->plan() : nullptr;
    if (!plan)
        return out;
    for (const auto& layer : plan->layers)
        for (const auto& attr : layer.attributeDefaults) {
            const std::string_view name = WithoutAttributePrefix(attr.name);
            if (std::find(out.begin(), out.end(), name) == out.end())
                out.emplace_back(name);
        }
    return out;
}

void CornEffectsEmitter::SetHostAttribute(std::string_view name, const std::array<f32, 4>& value) {
    const std::string key = "__a_" + std::string(name);
    for (auto& [held, v] : attributeOverrides_)
        if (held == key) {
            v = value;
            return;
        }
    attributeOverrides_.emplace_back(key, value);
}

bool CornEffectsEmitter::SetAttributeOverride(std::string_view name, const std::array<f32, 4>& value) {
    const auto* rt = NewestRuntime();
    const auto* attr = rt ? FindDeclaredAttribute(*rt, name) : nullptr;
    if (!attr)
        return false;
    for (auto& [key, held] : attributeOverrides_)
        if (key == attr->name) {
            held = value;
            return true;
        }
    attributeOverrides_.emplace_back(std::string(attr->name), value);
    return true;
}

// The runtime keeps the last value it was sent, and PushAttributes resends only
// the attributes the game sends; any other goes back to its default here.
void CornEffectsEmitter::ClearAttributeOverrides() {
    const auto restore = [&](RuntimeBundle& b) {
        if (!b.runtime)
            return;
        for (const auto& [key, held] : attributeOverrides_)
            if (const auto* attr = FindDeclaredAttribute(*b.runtime, WithoutAttributePrefix(key)))
                b.runtime->setAttribute(key, attr->defaultValue);
    };
    restore(live_);
    for (RuntimeBundle& b : dying_)
        restore(b);
    attributeOverrides_.clear();
}

// Deduplicated on what the issue says, not on when: an invalid effect retries
// its spawn every Update, and one bad layer reports on every tick.
void CornEffectsEmitter::RecordIssues(const ::whiteout::cornflakes::IssueBag& bag, f32 effectAge) {
    for (const auto& issue : bag.view()) {
        const auto same = std::find_if(issues_.begin(), issues_.end(), [&](const IssueRecord& r) {
            return r.category == issue.category && r.code == issue.code && r.message == issue.message;
        });
        if (same != issues_.end()) {
            ++same->repeats;
            continue;
        }
        if (issues_.size() >= kMaxIssues)
            continue;
        issues_.push_back(
            {issue.severity, issue.category, issue.code, std::string(issue.message), 1, effectAge});
    }
}

u64 CornEffectsEmitter::DigestCombined() const {
    const auto* rt = NewestRuntime();
    return rt ? ::whiteout::cornflakes::digestEffect(*rt).combined : 0;
}

u64 CornEffectsEmitter::DigestLayer(std::size_t layer) const {
    const auto* rt = NewestRuntime();
    if (!rt)
        return 0;
    const auto digest = ::whiteout::cornflakes::digestEffect(*rt);
    if (layer >= digest.layers.size())
        return 0;
    ::whiteout::cornflakes::DigestHasher h;
    h.mixU64(digest.layers[layer].particles);
    h.mixU64(digest.layers[layer].spawnQueue);
    return h.value();
}

std::string CornEffectsEmitter::InspectParticle(std::size_t layer, std::size_t slot) const {
    const auto* rt = NewestRuntime();
    const auto* plan = rt ? rt->plan() : nullptr;
    if (!plan || layer >= plan->layers.size())
        return "{}";
    const auto p = rt->inspectParticle(layer, slot);
    if (!p.valid)
        return "{}";

    std::string out = "{\"layer\":" + std::to_string(layer) + ",\"slot\":" + std::to_string(slot) +
                      ",\"dead\":" + (p.dead ? "true" : "false") + ",\"lifeRatio\":";
    AppendJsonNumber(out, p.lifeRatio);
    out += ",\"selfId\":" + std::to_string(p.selfId) + ",\"fields\":{";
    // Each external once, under the name the layer's programs bind it by.
    std::vector<u16> seen;
    for (const auto& scope : ::whiteout::cornflakes::layerScopeExternals(plan->layers[layer]))
        for (const auto& binding : scope) {
            const u16 at = ::whiteout::cornflakes::resolveExternalSlot(binding);
            if (at >= p.externals.size() || std::find(seen.begin(), seen.end(), at) != seen.end())
                continue;
            if (!seen.empty())
                out += ',';
            seen.push_back(at);
            AppendJsonString(out, binding.name);
            out += ":[";
            const auto v = p.externals[at];
            const u8 n = v.componentCount > 0 ? std::min<u8>(v.componentCount, 4) : 4;
            for (u8 c = 0; c < n; ++c) {
                if (c > 0)
                    out += ',';
                if (IsIntegerBank(v.typeBank)) {
                    i32 bits = 0;
                    std::memcpy(&bits, &v.lanes[c], sizeof(bits));
                    out += std::to_string(bits);
                } else {
                    AppendJsonNumber(out, v.lanes[c]);
                }
            }
            out += ']';
        }
    out += "}}";
    return out;
}

} // namespace whiteout::flakes::renderer::corn_effects
