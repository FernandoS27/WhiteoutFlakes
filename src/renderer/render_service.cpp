#include "core/weight_slots.h"
#include "bls/bls_frame.h"
#include "animation/live_skin.h"
#include "debug/debug_renderer.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/bls/bls_permuter.h"
#include "renderer/bls/bls_shader_cache.h"
#include "renderer/core/surface_table.h"
#include "renderer/profiles/wc3/wc3_surface_table.h"
#include "renderer/core/render_profile.h"
#include "renderer/corn_effects/corn_effects_emitter.h"
#include "renderer/corn_effects/corn_effects_service.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/output/particle_geometry.h"
#include "renderer/particle/sc2/sc2_runtime.h"
#include "renderer/particle/sc2/sc2_tick.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_forecast.h"
#include "renderer/ribbon/ribbon_frame_state.h"
#include "renderer/frame_ticker.h"
#include "renderer/animation/actor_eval_context.h"
#include "renderer/sc2/sc2_element_math.h"

#include <cornflakes/interface/sim/effect_runtime.hpp>
#include "renderer/dnc/dnc_service.h"
#include "renderer/physics/ground_plane.h"
#include "renderer/imgui/imgui_renderer.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/model_source_utils.h"
#include "renderer/model/model_template_manager.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_service_impl.h"
#include "renderer/scene_manager.h"
#include "renderer/shadow/shadow_service.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/util/replaceable_paths.h"
#include "whiteout/flakes/util/texture_image_usage.h"

#include <whiteout/models/m3/vertex_encoding.h>

#if WDX_ENABLE_D4
#include "io/d4/d4_paths.h"
#include "io/d4/d4_texture.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_texture.h"
#endif

#include <algorithm>
#include <bit>
#include <cstdio>
#include <filesystem>

namespace whiteout::flakes::renderer {

RenderService::Impl::~Impl() {
    // `scenes_` holds every SceneManager the service knows about — the
    // borrowed default plus anything from CreateScene — so one pass covers
    // them all. The scenes themselves are not touched; only the actors,
    // whose destructors reach back into the asset managers.
    for (auto& [id, scene] : scenes_) {
        if (scene)
            scene->Actors().Clear();
    }
}


using namespace ::whiteout::flakes::renderer::model;
using namespace ::whiteout::flakes::renderer::animation;
using namespace ::whiteout::flakes::renderer::effects;
using namespace ::whiteout::flakes::renderer::assets;
using namespace ::whiteout::flakes::renderer::debug;
using namespace ::whiteout::flakes::renderer::particle;
using namespace ::whiteout::flakes::renderer::shadow;
using namespace ::whiteout::flakes::renderer::dnc;

RenderService::RenderService(SceneManager& scene) : impl_(std::make_unique<Impl>()) {
    // Register the passed scene as the default scene (id 0). The host owns it
    // (borrowed); scenes created later via CreateScene() are owned by us.
    impl_->scenes_[impl_->defaultSceneId_] = &scene;
    impl_->sceneServices_[impl_->defaultSceneId_] = std::make_unique<SceneServices>(*this);
    impl_->activeSceneId_ = impl_->defaultSceneId_;
    impl_->activeScene_ = &scene;
    impl_->activeServices_ = impl_->sceneServices_[impl_->defaultSceneId_].get();

    impl_->debug_ = std::make_unique<DebugRenderer>(*this);
    impl_->pipeline_ = std::make_unique<RenderPipeline>(*this);
    impl_->ticker_ = std::make_unique<FrameTicker>(*this);
    // ModelLoader must be constructed BEFORE the texture-cache lambda below
    // is installed, since the lambda dispatches into impl_->loader_.
    impl_->loader_ = std::make_unique<ModelLoader>(*this);
    impl_->soundEmitter_ = MakeNullSoundEmitter();
    // Default sound volume for a fresh run (no INI yet). SwapSoundEmitter
    // carries this onto the real backend, and LoadSettingsIni overrides it
    // when a persisted SoundVolume exists.
    impl_->soundEmitter_->SetVolume(0.5f);
}

RenderService::~RenderService() = default;

// ---- Scene registry ----
SceneId RenderService::CreateScene() {
    const SceneId id = impl_->nextSceneId_++;
    auto scene = std::make_unique<SceneManager>();
    impl_->scenes_[id] = scene.get();
    impl_->ownedScenes_.push_back(std::move(scene));
    impl_->sceneServices_[id] = std::make_unique<SceneServices>(*this);
    // Apply whatever device-dependent wiring is already available (corn-fx
    // backend, splat→AssetManager hook) to the new scene's bundle.
    InitSceneServices(*impl_->sceneServices_[id]);
    return id;
}

void RenderService::DestroyScene(SceneId id) {
    if (id == impl_->defaultSceneId_)
        return; // the default scene lives for the RenderService's lifetime
    auto sit = impl_->scenes_.find(id);
    if (sit == impl_->scenes_.end())
        return;
    SceneManager* scene = sit->second;

    // Release this scene's GPU state before its objects go away: corn-fx
    // buffers/emitters and each actor's GPU resources. The device is still
    // alive here (DestroyScene is a runtime call, not teardown).
    if (auto svcIt = impl_->sceneServices_.find(id); svcIt != impl_->sceneServices_.end()) {
        svcIt->second->corn.Clear();
        svcIt->second->corn.ReleaseGpuResources();
        svcIt->second->spn->ReleaseSlots();
    }
    if (scene) {
        // Unregister every actor from the GLOBAL replaceable-texture manager
        // (keyed by scene and handle) before the scene's actors are freed — otherwise its
        // dirty-actor list keeps dangling pointers and the next RebakeDirtyActors
        // dereferences freed memory. Per-scene services (particle/corn/splat/spn)
        // are destroyed with the scene, so they need no explicit unregister.
        if (impl_->replaceables_) {
            for (auto& [h, miPtr] : scene->Actors().All())
                impl_->replaceables_->UnregisterModel(*miPtr);
        }
        if (impl_->pipeline_ && impl_->pipeline_->IsDeviceReady()) {
            if (auto* gfx = impl_->pipeline_->Gfx()) {
                for (auto& [h, miPtr] : scene->Actors().All())
                    miPtr->ReleaseGPU(*gfx);
                scene->Templates().ReleaseAllGPU(*gfx);
            }
            scene->Templates().Clear();
        }
    }

    // If this was the active scene, fall back to the default before erasing.
    if (impl_->activeSceneId_ == id)
        SetActiveScene(impl_->defaultSceneId_);

    impl_->sceneServices_.erase(id);
    impl_->scenes_.erase(id);
    impl_->ownedScenes_.erase(
        std::remove_if(impl_->ownedScenes_.begin(), impl_->ownedScenes_.end(),
                       [scene](const std::unique_ptr<SceneManager>& p) { return p.get() == scene; }),
        impl_->ownedScenes_.end());
}

SceneManager& RenderService::SceneAt(SceneId id) {
    auto it = impl_->scenes_.find(id);
    if (it != impl_->scenes_.end())
        return *it->second;
    return *impl_->scenes_[impl_->defaultSceneId_];
}

SceneManager& RenderService::DefaultScene() {
    return *impl_->scenes_[impl_->defaultSceneId_];
}

SceneId RenderService::DefaultSceneId() const {
    return impl_->defaultSceneId_;
}

SceneId RenderService::ActiveSceneId() const {
    return impl_->activeSceneId_;
}

void RenderService::AdvanceScene(SceneId id, std::span<const i32> stepsMs, const AdvanceOptions& options) {
    auto it = impl_->scenes_.find(id);
    if (it == impl_->scenes_.end() || stepsMs.empty())
        return;
    SceneManager& scene = *it->second;
    const SceneId caller = impl_->activeSceneId_;
    // What the render hands corn before it simulates: the provider, and the
    // eye a camera-facing layer is built for. A scene never rendered has
    // neither, and corn's default view puts the eye at the origin (NaN).
    const Camera& camera = scene.Camera();
    const f32 width = static_cast<f32>(std::max(impl_->pipeline_ ? impl_->pipeline_->Width() : 0, 1));
    const f32 height = static_cast<f32>(std::max(impl_->pipeline_ ? impl_->pipeline_->Height() : 0, 1));
    corn_effects::CornEffectsFrameInputs inputs;
    inputs.view = camera.ViewLH();
    inputs.projection = camera.ProjectionLH(width / height);
    inputs.viewportRect = {width, height, 0.0f, 0.0f};
    for (usize i = 0; i < stepsMs.size(); ++i) {
        const f32 dt = static_cast<f32>(stepsMs[i]) * 0.001f;
        FrameTicker::TickOptions tick;
        tick.silent = options.silent;
        tick.palettes = !options.silent || i + 1 == stepsMs.size();
        if (options.beforeStep)
            options.beforeStep(i);
        scene.Update(dt);
        Ticker().Tick(scene, dt, tick);
        SetActiveScene(id);
        corn_effects::CornEffectsService& corn = CornEffects();
        corn.SetContentProvider(scene.ActiveContentProvider());
        inputs.effectTime = static_cast<f32>(scene.GetAnimationTime()) * 0.001f;
        corn.SetFrameInputs(inputs);
        corn.Simulate(corn.TakePendingDt());
    }
    SetActiveScene(caller);
}

bool RenderService::ForecastRibbon(SceneId scene, u32 actorHandle, i32 ribbonId, ribbon::ForecastRequest request,
                                   ribbon::RibbonForecast& out) {
    out = {};
    const auto services = impl_->sceneServices_.find(scene);
    const auto found = impl_->scenes_.find(scene);
    if (services == impl_->sceneServices_.end() || found == impl_->scenes_.end())
        return false;
    SceneManager& sceneManager = *found->second;
    const ribbon::RibbonEmitter* live = services->second->ribbons.GetEmitter(actorHandle, ribbonId);
    const model::Actor* actor = sceneManager.Actors().Find(actorHandle);
    if (!live || !live->Sc2State() || !actor || !actor->animation.HasSource())
        return false;
    // Read once, before the replay: the service ticks the live emitter.
    const ribbon::Sc2Runtime& now = *live->Sc2State();
    // An emitter that has never ticked (a copy posed for one moment) keeps the
    // caller's clock.
    if (now.frameIndex > 0) {
        request.endWallMs = now.wallMs;
        request.timeOffset = now.timeOffset;
    }
    if (!live->Edges().empty())
        request.liveOldestU = live->Edges().front().birthU;
    request.splineAge = now.splineAge;
    request.seeded = !request.steps.empty() &&
                     live->ReplaySeedAt(static_cast<u32>(request.steps.size() - 1), request.seed);
    const ribbon::RibbonDesc desc = live->Desc();
    const ribbon::RibbonState fallback = live->State();

    // What the pose request reads of the frame: the camera and the scene clock.
    ActorEvalContext ctx;
    ctx.camPos = sceneManager.Camera().GetSource();
    ctx.view = sceneManager.Camera().GetViewMatrix();
    ctx.sceneAnimationTimeMs = sceneManager.GetAnimationTime();
    const ribbon::GroundQuery ground = impl_->settings_.GetGroundQuery()
                                           ? impl_->settings_.GetGroundQuery()
                                           : RenderSettings::GroundQuery(&physics::FlatGroundQuery);
    const auto poseAt = [&](usize, i32 back) {
        const ActorPose pose = PoseRequestAt(*actor, back, ctx, ctx.sceneAnimationTimeMs);
        const model::FrameState fs = actor->animation.Source()->Evaluate(pose.request);
        for (const auto& rs : fs.ribbonStates)
            if (rs.emitterId == ribbonId)
                return ribbon::ToRibbonState(rs, ground);
        return fallback;
    };
    const renderer::sc2::ForceFieldScene& forces = services->second->particles.ForceFieldsSc2();
    const ribbon::ForecastFields fields{forces.Owned(actorHandle), forces.World()};
    return ribbon::ForecastSc2(desc, poseAt, request, fields, out);
}

void RenderService::KeepRibbonHistory(SceneId scene, u32 ticks) {
    if (const auto services = impl_->sceneServices_.find(scene); services != impl_->sceneServices_.end())
        services->second->ribbons.KeepReplayHistory(ticks);
}

void RenderService::SetSceneWorldSc2(SceneId scene, f32 gravityScale, i32 quality) {
    if (const auto services = impl_->sceneServices_.find(scene); services != impl_->sceneServices_.end()) {
        services->second->particles.SetWorldSc2(gravityScale, quality);
        services->second->ribbons.SetQualitySc2(quality);
    }
}

bool RenderService::InspectEmitter(SceneId scene, u32 actor, EffectKind kind, i32 id,
                                   const Matrix44f& worldToView, u32 what, EffectInspect& out) {
    out = EffectInspect{};
    const auto it = impl_->sceneServices_.find(scene);
    if (it == impl_->sceneServices_.end())
        return false;
    SceneServices& services = *it->second;
    const bool bounds = (what & kInspectBounds) != 0;
    const auto grow = [&](const Vector3f& p) {
        if (!out.hasBounds) {
            out.boundsMin = out.boundsMax = p;
            out.hasBounds = true;
            return;
        }
        out.boundsMin = {std::min(out.boundsMin.x, p.x), std::min(out.boundsMin.y, p.y), std::min(out.boundsMin.z, p.z)};
        out.boundsMax = {std::max(out.boundsMax.x, p.x), std::max(out.boundsMax.y, p.y), std::max(out.boundsMax.z, p.z)};
    };
    switch (kind) {
    case EffectKind::Particle:
    case EffectKind::ModelParticle: {
        const bool models = kind == EffectKind::ModelParticle;
        particle::ParticleEmitter* emitter = services.particles.GetEmitter(
            actor, models ? particle::ParticleOutput::ChildModel : particle::ParticleOutput::Billboard, id);
        const particle::Emitter2* e2 = emitter ? emitter->AsEmitter2() : nullptr;
        if (!e2)
            return false;
        const particle::EmitterDesc& desc = e2->Desc();
        out.lifespan = desc.lifeSpan;
        out.emitterWorld = e2->ModelToWorld();
        // A StarCraft II system: each particle where the build draws it now,
        // through the build's own steps.
        if (const particle::sc2::Runtime* sc2 = e2->InspectSc2()) {
            out.alive = static_cast<i32>(sc2->store.AliveCount());
            out.waveClock = sc2->clock.variationTime;
            out.hostScale = particle::sc2::HostScale(sc2->actorWorldScale);
            const bool quads = (what & kInspectQuads) && !models;
            if (what & (kInspectParticles | kInspectBounds | kInspectPaths) || quads) {
                std::vector<particle::sc2::InspectedParticle> live;
                e2->InspectBuildSc2(worldToView, live, quads ? &out.quads : nullptr,
                                    (what & kInspectPaths) ? &out.paths : nullptr);
                if (!out.paths.empty())
                    out.pathSamples = particle::sc2::kInspectPathSamples;
                for (const particle::sc2::InspectedParticle& p : live) {
                    EffectInspect::Particle q;
                    q.position = p.position;
                    q.velocity = p.velocity;
                    q.age = p.age;
                    q.lifetime = p.lifetime;
                    q.size = p.size;
                    q.colour = {p.color[0], p.color[1], p.color[2], p.color[3]};
                    q.rotation = p.angle;
                    q.spawnOrigin = p.spawnOrigin;
                    q.headCell = q.tailCell = p.cell;
                    q.key = (static_cast<u64>(p.slot) << 32) | std::bit_cast<u32>(p.birthTime);
                    q.instance = p.instance;
                    q.element = p.element;
                    q.orientVec = p.orientVec;
                    q.spinAxis = p.spinAxis;
                    q.force = p.force;
                    if (bounds)
                        grow(q.position);
                    if (what & kInspectParticles)
                        out.particles.push_back(q);
                }
            }
            // The contacts, out of the runtime's units as the particles are.
            if (what & kInspectImpacts) {
                const f32 host = out.hostScale;
                const particle::sc2::ImpactRing& ring = sc2->impacts;
                for (u32 k = 0; k < ring.count; ++k) {
                    const usize at = (ring.next + particle::sc2::ImpactRing::kCapacity - 1 - k) %
                                     particle::sc2::ImpactRing::kCapacity;
                    const particle::sc2::Impact& i = ring.at[at];
                    out.impacts.push_back(
                        {i.position * host, i.normal, sc2->clock.emitterTime - i.time, i.spawned});
                }
            }
            return true;
        }
        const f32 perSecond = desc.lifeSpan > 0.0f ? 1.0f / desc.lifeSpan : 0.0f;
        const particle::ParticlePool& pool = e2->Pool();
        out.alive = static_cast<i32>(pool.AliveCount());
        if (what & (kInspectParticles | kInspectBounds)) {
            for (usize i = 0; i < pool.AliveCount(); ++i) {
                const particle::Particle2& p = pool[pool.AliveAt(i)];
                EffectInspect::Particle q;
                particle::ResolveParticleWorld(*e2, p, q.position, q.velocity);
                q.age = p.age;
                // The cell the build evaluates, by the build's own curves.
                q.headCell = desc.curves.headCells.Evaluate(perSecond * p.age, p.Cursor());
                q.tailCell = desc.curves.tailCells.Evaluate(perSecond * p.age, p.Cursor());
                if (bounds)
                    grow(q.position);
                if (what & kInspectParticles)
                    out.particles.push_back(q);
            }
        }
        if ((what & kInspectQuads) && !models) {
            particle::BuildGeometryInput input;
            input.worldToView = &worldToView;
            particle::BuildEmitterGeometry(*e2, input, out.quads);
        }
        return true;
    }
    case EffectKind::Ribbon: {
        const ribbon::RibbonEmitter* emitter = services.ribbons.GetEmitter(actor, id);
        if (!emitter)
            return false;
        out.emitterWorld = emitter->State().transform;
        if (emitter->Sc2State()) {
            // A StarCraft II trail keeps no edges of its own: its nodes as the
            // build makes them, each edge across the frame the build gives it
            // for this camera.
            out.trailLife = emitter->State().sc2.lifetime;
            out.splineEndWorld = emitter->State().sc2.splineNodeTransform;
            if (emitter->Desc().sc2.hasSpline) {
                out.waveClock = emitter->Sc2State()->splineAge;
                ribbon::Sc2SplineCurve curve;
                if (emitter->SplineCurveSc2(curve)) {
                    for (int i = 0; i < 4; ++i)
                        out.splineControl[i] = curve.p[i];
                    out.hasSplineControl = true;
                }
            }
            std::vector<ribbon::Sc2Node> nodes;
            if (what & (kInspectEdges | kInspectBounds))
                emitter->Sc2Nodes(nodes);
            const ribbon::RibbonDesc::Sc2& s = emitter->Desc().sc2;
            const ribbon::Sc2Section section =
                ribbon::Sc2SectionFor(s, ribbon::UsesSmoothFrame(s.simTechnique, false));
            const Vector3f cameraDir = particle::sc2::CameraFromView(worldToView).direction;
            for (const ribbon::Sc2Node& n : nodes) {
                EffectInspect::RibbonNode r;
                r.position = n.pos;
                r.tangent = n.tangent;
                r.up = n.up;
                r.halfWidth = n.size;
                r.twist = n.twist;
                r.age = n.fAge;
                r.birthU = n.birthU;
                r.colour = n.color;
                if (!emitter->Desc().sc2.hasSpline)
                    out.waveClock = std::max(out.waveClock, n.birthU);
                if (what & kInspectEdges) {
                    out.ribbonNodes.push_back(r);
                    const renderer::sc2::vs::Frame f = renderer::sc2::vs::BuildFrame(static_cast<int>(section.xsec), n.tangent, n.up,
                                                                 cameraDir, 1.0f, 1.0f, n.twist, section.smoothPath);
                    const Vector3f half = renderer::sc2::vs::Scale(f.offset, n.size);
                    out.edges.push_back(
                        {renderer::sc2::vs::Add(n.pos, half), renderer::sc2::vs::Sub(n.pos, half), n.fAge, false});
                }
                if (bounds)
                    grow(n.pos);
            }
            return true;
        }
        out.trailLife = emitter->SimLifespan();
        for (const ribbon::RibbonElement& e : emitter->Edges()) {
            if (what & kInspectEdges)
                out.edges.push_back({e.top, e.bot, e.age, e.byTick});
            if (bounds) {
                grow(e.top);
                grow(e.bot);
            }
        }
        return true;
    }
    case EffectKind::Corn: {
        corn_effects::CornEffectsEmitter* emitter = services.corn.GetEmitter(actor, id);
        if (!emitter)
            return false;
        out.alive = emitter->TotalAlive();
        if (const auto* runtime = emitter->LiveRuntime()) {
            out.instance = reinterpret_cast<std::uintptr_t>(runtime);
            for (std::size_t l = 0; l < runtime->layerCount(); ++l)
                out.spawned += runtime->spawnedTotal(l);
            if (const auto* plan = runtime->plan()) {
                // The lanes the layer programs bind, by the name the emitter sets.
                constexpr std::pair<std::string_view, u32> kLanes[] = {
                    {"Game.LifespanMultiplier", kCornLaneLifespan},
                    {"Game.EmissionRateMultiplier", kCornLaneRate},
                    {"Game.SpeedMultiplier", kCornLaneSpeed},
                    {"Game.ColorMultiplier", kCornLaneColour},
                };
                for (const auto& layer : plan->layers)
                    for (const auto& scope : ::whiteout::cornflakes::layerScopeExternals(layer))
                        for (const auto& binding : scope)
                            for (const auto& [name, bit] : kLanes)
                                if (binding.name.find(name) != std::string_view::npos)
                                    out.cornReads |= bit;
                if (what & (kInspectLayers | kInspectParticles)) {
                    out.layers.resize(plan->layers.size());
                    for (std::size_t l = 0; l < plan->layers.size(); ++l) {
                        const auto& layer = plan->layers[l];
                        EffectInspect::CornLayer& into = out.layers[l];
                        into.name = std::string(layer.name);
                        for (const auto& renderer : layer.renderers)
                            into.renderers |= 1u << static_cast<u32>(renderer.cls);
                        for (const auto& sampler : layer.samplers)
                            if (!sampler.texture.textureResource.empty())
                                into.textures.emplace_back(sampler.texture.textureResource);
                        into.alive = l < runtime->layerCount() ? static_cast<i32>(runtime->aliveCount(l)) : 0;
                        into.spawned = l < runtime->layerCount() ? runtime->spawnedTotal(l) : 0;
                    }
                    if (what & kInspectParticles) {
                        std::vector<std::pair<u32, Vector3f>> points;
                        services.corn.CollectWorldPoints(actor, id, points);
                        for (const auto& [layerId, at] : points)
                            for (std::size_t l = 0; l < plan->layers.size(); ++l)
                                if (plan->layers[l].id.value == layerId) {
                                    out.layers[l].points.push_back(at);
                                    break;
                                }
                    }
                }
            }
        }
        Vector3f lo, hi;
        if (bounds && services.corn.ComputeWorldParticleBounds(actor, id, lo, hi)) {
            grow(lo);
            grow(hi);
        }
        return true;
    }
    }
    return false;
}

void RenderService::SetActiveScene(SceneId id) {
    auto it = impl_->scenes_.find(id);
    if (it == impl_->scenes_.end())
        id = impl_->defaultSceneId_;
    impl_->activeSceneId_ = id;
    impl_->activeScene_ = impl_->scenes_[id];
    impl_->activeServices_ = impl_->sceneServices_[id].get();
    // Impose this scene's effective art tier on the provider it reads through.
    // Scenes legitimately share one provider (explorer cells, viewer
    // documents), so the tier is whatever the last writer left it — this is
    // the one place that re-arms it, replacing the save/restore dances the
    // hosts used to carry. Cheap (an atomic store) and non-creating: a scene
    // without a provider skips it entirely.
    if (auto* p = impl_->activeScene_->ActiveContentProviderIfAny())
        p->SetArtTier(EffectiveArtTier());
}

void RenderService::SetActiveScene(SceneManager& scene) {
    for (auto& [id, s] : impl_->scenes_) {
        if (s == &scene) {
            SetActiveScene(id);
            return;
        }
    }
    SetActiveScene(impl_->defaultSceneId_);
}

SceneManager& RenderService::ActiveScene() {
    return *impl_->activeScene_;
}

RenderMode RenderService::EffectiveRenderMode() {
    return EffectiveRenderMode(*impl_->activeScene_);
}

RenderMode RenderService::EffectiveRenderMode(const SceneManager& scene) {
    return scene.RenderModeOverride().value_or(impl_->settings_.GetRenderMode());
}

Wc3ArtTier RenderService::EffectiveArtTier() {
    return EffectiveArtTier(*impl_->activeScene_);
}

// A scene's own tier wins; failing that the global setting; failing that the
// tier the effective render mode implies. That last step is what keeps a host
// which only ever set a render mode reading the same art it always did — see
// SceneManager::ImpliedArtTier.
Wc3ArtTier RenderService::EffectiveArtTier(const SceneManager& scene) {
    if (auto own = scene.ArtTierOverride())
        return *own;
    if (auto global = impl_->settings_.GetArtTier())
        return *global;
    return SceneManager::ImpliedArtTier(EffectiveRenderMode(scene));
}

bool RenderService::EffectiveSceneHdrInSd() {
    return EffectiveSceneHdrInSd(*impl_->activeScene_);
}

bool RenderService::EffectiveSceneHdrInSd(const SceneManager& scene) {
    return scene.SceneHdrInSdOverride().value_or(impl_->settings_.SceneHdrInSd());
}

void RenderService::TickScenes(f32 dt) {
    // Advance each scene's wall clock + actors, then run the per-scene frame
    // update against it. Snapshot ids first so the loop is stable if a tick
    // mutates the registry.
    std::vector<SceneId> ids;
    ids.reserve(impl_->scenes_.size());
    for (auto& [id, s] : impl_->scenes_)
        ids.push_back(id);
    for (SceneId id : ids) {
        auto it = impl_->scenes_.find(id);
        if (it == impl_->scenes_.end())
            continue;
        it->second->Update(dt);
        impl_->ticker_->Tick(*it->second, dt);
    }
}

// Splats and SPN instances are spawned by playback and mean nothing once the
// clock has moved elsewhere, so they go outright. Particles, ribbons and corn-fx
// are held by emitters the model owns, so those are restarted in place.
void RenderService::DropTransientEffects() {
    // Reset, not Clear, for the two that hold emitters: those are registered
    // when the actor spawns, so clearing the maps would leave the model with no
    // particles and no ribbons until it was reloaded.
    Particles().ResetEmitters();
    Ribbons().ResetTrails();
    Splats().Clear();
    Spn().Clear();
    Sc2Events().Clear();
    CornEffects().ResetRuntimes();
}

// Rewind to the first frame. Two things have to happen and both matter: the
// clocks go back to zero, and whatever the effect systems have spawned since is
// thrown away. Skipping the second leaves particles frozen in mid-air from the
// previous run, which reads as a bug the moment you press play again.
void RenderService::RewindScene() {
    SceneManager& scene = ActiveScene();
    scene.SetAnimationTime(0);

    for (auto& [h, mi] : scene.Actors().All()) {
        mi->cursor = model::Actor::Cursor{};
        // A play remembers the clock value it started at, so a rewind that
        // skipped this would leave every play — the model's own global loops
        // included — stamped in the future, and the actor would sit on its
        // first frame for as long as the rewind was long.
        mi->animation.Playlist().Restart(0);
        mi->animation.SetTimeMs(0);
        // Children (PE1 / SPN / attachment) derive their cursor from
        // wall-clock minus birth, so a birth time left in the future would
        // make them evaluate at a negative age until the clock caught up.
        mi->animation.SetBirthTimeMs(0);
    }

    DropTransientEffects();
}

void RenderService::SetCornBackendInitApplier(
    std::function<void(corn_effects::CornEffectsService&)> fn) {
    impl_->cornInitApplier_ = std::move(fn);
    InitAllSceneServices();
}

void RenderService::InitSceneServices(SceneServices& svc) {
    // Each step is idempotent and self-guards on its input being ready, so this
    // can run any number of times as inputs (assets, corn backend) come online.
    //
    // Deliberately does NOT wire the corn-fx content provider here: this runs
    // from CreateScene, before the host installs the scene's provider, and
    // SceneManager::ActiveContentProvider() force-creates the internal
    // FileContentProvider (opening a CASC and spawning IO threads) when none is
    // set yet. That would give every tab — and every explorer thumbnail cell —
    // a throwaway CASC. The pipeline pushes it per frame instead.
    if (impl_->assets_)
        svc.splats.Configure(impl_->assets_.get());
    if (impl_->cornInitApplier_)
        impl_->cornInitApplier_(svc.corn);
}

void RenderService::InitAllSceneServices() {
    for (auto& [id, svc] : impl_->sceneServices_)
        InitSceneServices(*svc);
}

void RenderService::ForEachCornService(
    const std::function<void(corn_effects::CornEffectsService&)>& fn) {
    for (auto& [id, svc] : impl_->sceneServices_)
        fn(svc->corn);
}

void RenderService::ForEachScene(const std::function<void(SceneManager&)>& fn) {
    for (auto& [id, scene] : impl_->scenes_)
        fn(*scene);
}

// ---- Out-of-line accessors (bodies live here so Impl is complete) ----
SceneManager& RenderService::Scene() {
    return *impl_->activeScene_;
}
const SceneManager& RenderService::Scene() const {
    return *impl_->activeScene_;
}
TextureAssetManager& RenderService::Textures() {
    return *impl_->textures_;
}
SamplerAssetManager& RenderService::Samplers() {
    return *impl_->samplers_;
}
ReplaceableTextureManager& RenderService::Replaceables() {
    return *impl_->replaceables_;
}
AssetManager& RenderService::Assets() {
    return *impl_->assets_;
}
const AssetManager& RenderService::Assets() const {
    return *impl_->assets_;
}
RenderService::TextureFetch RenderService::TextureFetchState(std::string_view path) const {
    switch (impl_->assets_->FetchStateOf(assets::AssetKind::Texture, path)) {
    case assets::AssetManager::FetchState::Loaded:
        return TextureFetch::Loaded;
    case assets::AssetManager::FetchState::Missing:
        return TextureFetch::Missing;
    case assets::AssetManager::FetchState::Pending:
        return TextureFetch::Pending;
    default:
        return TextureFetch::Unrequested;
    }
}

void RenderService::RetryUnloadedAssets() {
    impl_->assets_->RetryUnloaded();
#if WDX_ENABLE_D3
    // The one host-agnostic funnel every provider reconfiguration already goes
    // through, which is exactly what the Diablo III SNO cache needs: a sno id
    // means something different in another install, so a cache that survives a
    // re-point serves one install's geometry against another's textures.
    // Handed-out shared_ptrs stay valid; only the cache's own references go.
    Loader().D3Cache().Clear();
#endif
}

void RenderService::EnsureWc3GameData() {
    auto* cp = Scene().ActiveContentProvider();
    if (!cp)
        return;
    // The day/night rig and the IBL probes are Warcraft III content too, and
    // unlike the tables below the rig is per scene — so it runs every time
    // rather than behind the once-per-session gate, and is cheap once
    // satisfied because it is already in hand.
    EnsureDncService().RealiseAsset();
    // The probes are per device, and applying the mode is a destroy and reload
    // of both cube maps — not the free flag-flip this used to assume. This
    // runs on every model load, and a grid of thumbnails is one model load per
    // cell, so ask first. Still marked while they are missing, which is what
    // lets a session that had no install reachable pick them up later.
    if (!Pipeline().HasIblProbes())
        impl_->settings_.MarkIblModeDirty();
    // The splat table standing in for all of them: the loaders below fill the
    // tables together, and each one early-returns after a successful pass, so
    // this is what "already loaded" looks like from outside. It also makes a
    // session with no Warcraft III install retry on the next model rather than
    // give up for good, which is what should happen when the user is still
    // pointing the settings panel at one.
    if (!impl_->assets_ || io::IsSplCachePopulated())
        return;
    io::LoadGameDataFiles(cp);
    io::LoadEventDataFiles(cp);
    // Acquire every SPL/UBR texture and SPN child-model slot the tables name,
    // so they are resident before the first splat is born rather than being
    // fetched during it.
    //
    // Desktop only, for the same reason InitBlsShaders skips it there: on web
    // every Acquire is a Hive round trip, and the tables name the whole game's
    // spawn/splat catalog — ~300 fetches, of which a model uses a handful. The
    // flood saturates the connection pool, and the model's OWN textures, .pkb
    // effects and child models lose the race and time out. wf_spawn_unit calls
    // PrefetchEventAssetsForActor instead, which Acquires only the SPL/UBR/SPN/
    // FPT entries the spawned model's event objects actually reference.
#ifndef __EMSCRIPTEN__
    if (io::IsSplCachePopulated())
        io::PrefetchEventAssetSlots(*impl_->assets_);
#endif
}

u64 RenderService::AssetActivityCounter() const {
    const auto st = impl_->assets_->GetStats();
    return static_cast<u64>(st.totalAcquires) + AssetArrivalCounter();
}

u64 RenderService::AssetArrivalCounter() const {
    const auto st = impl_->assets_->GetStats();
    return static_cast<u64>(st.totalApplies) +
           static_cast<u64>(impl_->assets_->PendingNeedsCount());
}

namespace {

// Extensions each asset kind can decode — used to filter a directory
// listing down to the files the requested kind actually understands.
// Matches the texture/model synonym sets FileContentProvider resolves.
bool ExtensionSuitsKind(std::string_view path, assets::AssetKind kind) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos) return false;
    const std::string_view ext = path.substr(dot);
    switch (kind) {
    case assets::AssetKind::Texture:
        return ext == ".blp" || ext == ".dds" || ext == ".tga" || ext == ".png" || ext == ".tif";
    case assets::AssetKind::Effect:
        return ext == ".pkb" || ext == ".pkfx" || ext == ".particles";
    case assets::AssetKind::Model:
        return ext == ".mdx" || ext == ".mdl";
    case assets::AssetKind::Data:
        // No WC3 use, and no extension set that would mean anything across
        // products — an M2's `.skin` and an M3's blob share nothing.
        return false;
    }
    return false;
}

} // namespace

assets::AssetPreload RenderService::PreloadAssets(assets::AssetKind kind,
                                                  assets::AssetSubKind subKind,
                                                  std::span<const ContentRef> refs) {
    if (!impl_->assets_) return {};
    return impl_->assets_->Preload(kind, subKind, refs);
}

assets::AssetPreload RenderService::PreloadAssetDirectory(assets::AssetKind kind,
                                                          assets::AssetSubKind subKind,
                                                          std::string_view directory,
                                                          bool recursive) {
    if (!impl_->assets_ || !impl_->activeScene_) return {};
    auto* provider = Scene().ActiveContentProvider();
    if (!provider) return {};

    std::vector<std::string> listing = provider->ListFiles(std::string(directory), recursive);
    std::vector<ContentRef> refs;
    refs.reserve(listing.size());
    for (const std::string& p : listing) {
        if (ExtensionSuitsKind(p, kind))
            refs.push_back(ContentRef::FromPath(p));
    }
    return impl_->assets_->Preload(kind, subKind, refs);
}

DebugRenderer& RenderService::Debug() {
    return *impl_->debug_;
}

particle::ParticleService& RenderService::Particles() {
    return impl_->activeServices_->particles;
}
effects::SplatService& RenderService::Splats() {
    return impl_->activeServices_->splats;
}
ribbon::RibbonService& RenderService::Ribbons() {
    return impl_->activeServices_->ribbons;
}
corn_effects::CornEffectsService& RenderService::CornEffects() {
    return impl_->activeServices_->corn;
}
bool RenderService::ComputeEffectWorldBounds(u32 actor, i32 emitterId, Vector3f& outMin,
                                             Vector3f& outMax) {
    return impl_->activeServices_->corn.ComputeWorldParticleBounds(actor, emitterId, outMin,
                                                                   outMax);
}
DebugViewFamily RenderService::DebugFamilyOf(u32 actor) const {
    const model::Actor* a = Scene().Actors().Find(actor);
    if (a && a->render.surfaceTable && a->render.surfaceTable->Product() == core::ProductId::Overwatch)
        return DebugViewFamily::Pbr;
    // An actor naming its own model is M2, M3, D3 or unlit; the WC3 ones leave
    // it to the profile, and only the HD profile runs the PBR programs.
    // Diablo IV's route B and module show their G-buffer's roughness, metal and AO.
    if (a && a->render.surfaceTable && a->render.surfaceTable->Product() == core::ProductId::D4 &&
        (Settings().D4RouteB() || Settings().D4Module()))
        return DebugViewFamily::Pbr;
    if (!a || a->shadingModel != core::ShadingModelId::None ||
        Settings().GetRenderMode() != RenderMode::HD)
        return DebugViewFamily::Legacy;
    if (a->render.surfaceTable && a->render.surfaceTable->Product() == core::ProductId::Wc3) {
        const auto* table =
            static_cast<const profiles::wc3::Wc3SurfaceTable*>(a->render.surfaceTable.get());
        for (const auto& mat : table->Materials())
            for (const auto& layer : mat.cpu.layers)
                if (bls::ProgramForLayer(layer.shaderId) != bls::GxShaderID::SD_on_HD)
                    return DebugViewFamily::Pbr;
    }
    return DebugViewFamily::Legacy;
}

bool RenderService::SetMeshElementFlags(u32 actor, i32 geosetId, core::MeshElementKind kind,
                                        std::span<const u32> ids, u8 mask, u8 flags) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return false;
    for (const auto& geo : a->render.gpuGeosets) {
        if (geo.geosetId != geosetId || !geo.overlaySource)
            continue;
        const auto& src = *geo.overlaySource;
        const u32 count = static_cast<u32>(kind == core::MeshElementKind::Vertex ? src.positions.size()
                                           : kind == core::MeshElementKind::Face ? src.indices.size() / 3
                                                                                 : src.Edges().size());
        auto& overlay = a->render.overlay;
        if (core::SetMeshElementFlags(overlay.states[geosetId], kind, count, ids, mask, flags))
            overlay.Touch(geosetId);
        // A geoset whose states all cleared carries no entry, so a cleared
        // selection stops asking for the marks style at all.
        overlay.Forget(geosetId);
        return true;
    }
    return false;
}

bool RenderService::SetHiddenTriangles(u32 actor, i32 geosetId, std::span<const u32> hidden) {
    auto* a = Scene().Actors().Find(actor);
    auto* gfx = Pipeline().Gfx();
    if (!a || a->SharesGeometry() || !gfx)
        return false;
    for (auto& geo : a->render.gpuGeosets) {
        if (geo.geosetId != geosetId || !geo.overlaySource)
            continue;
        const auto& src = *geo.overlaySource;
        if (src.indices.empty() || src.indices.size() != static_cast<usize>(geo.indexCount))
            return false;
        // Degenerate triangles retain draw ranges and the overlay's triangle numbering.
        auto indices = src.indices;
        for (u32 t : hidden) {
            if (t >= indices.size() / 3)
                return false;
            indices[3*t+1] = indices[3*t+2] = indices[3*t];
        }
        const auto ib = gfx->CreateBuffer({.size = sizeof(u32) * indices.size(), .usage = gfx::BufferUsage::Index},
                                          indices.data());
        if (ib == gfx::BufferHandle::Invalid)
            return false;
        gfx->Destroy(geo.ib);
        geo.ib = ib;
        auto& overlay = a->render.overlay;
        auto& state = overlay.states[geosetId];
        for (auto* flags : {&state.faces, &state.vertices})
            for (u8& value : *flags)
                value &= ~core::kMeshElementHidden;
        if (!hidden.empty()) {
            std::vector<u8> visible(src.positions.size());
            for (usize i = 0; i + 2 < indices.size(); i += 3)
                if (indices[i] != indices[i+1])
                    for (usize j = i; j < i + 3; ++j)
                        visible[indices[j]] = 1;
            std::vector<u32> vertices;
            for (u32 v = 0; v < visible.size(); ++v)
                if (!visible[v])
                    vertices.push_back(v);
            core::SetMeshElementFlags(state, core::MeshElementKind::Face, static_cast<u32>(indices.size()/3),
                                      hidden, core::kMeshElementHidden, core::kMeshElementHidden);
            core::SetMeshElementFlags(state, core::MeshElementKind::Vertex, static_cast<u32>(visible.size()),
                                      vertices, core::kMeshElementHidden, core::kMeshElementHidden);
        }
        overlay.Touch(geosetId);
        overlay.Forget(geosetId);
        return true;
    }
    return false;
}

void RenderService::ClearMeshElementFlags(u32 actor, u8 mask) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return;
    a->render.overlay.Clear(mask);
}

void RenderService::SetGeosetElementDisplay(u32 actor,
                                            std::span<const core::GeosetElementDisplay> display) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return;
    a->render.overlay.SetDisplay(display);
}

void RenderService::SetGeosetFaceIds(u32 actor, i32 geosetId, std::span<const u32> triangleFaces) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return;
    a->render.overlay.SetFaceIds(geosetId, triangleFaces);
}

void RenderService::SetGeosetFaceGroups(u32 actor, i32 geosetId, std::span<const u32> triangleGroups) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return;
    a->render.overlay.SetFaceGroups(geosetId, triangleGroups);
}

void RenderService::SetGeosetSoftWeights(u32 actor, i32 geosetId, std::span<const f32> weights) {
    if (model::Actor* a = Scene().Actors().Find(actor))
        a->render.overlay.SetSoftWeights(geosetId, weights);
}

void RenderService::SetMeshHover(u32 actor, i32 geosetId, core::MeshElementKind kind,
                                 std::span<const u32> ids, std::span<const u32> outline) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return;
    a->render.overlay.SetHover(geosetId, kind, ids, outline);
}

std::vector<core::MeshEdge> RenderService::GeosetOverlayEdges(u32 actor, i32 geosetId) const {
    const model::Actor* a = const_cast<RenderService*>(this)->Scene().Actors().Find(actor);
    if (!a)
        return {};
    for (const auto& geo : a->render.gpuGeosets) {
        if (geo.geosetId == geosetId && geo.overlaySource)
            return geo.overlaySource->Edges();
    }
    return {};
}

void RenderService::SetWeightView(u32 actor, const core::WeightView& view) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return;
    auto& overlay = a->render.overlay;
    if (overlay.weightView == view)
        return;
    const bool sameBone = overlay.weightView.node == view.node;
    overlay.weightView = view;
    if (!overlay.slotsBuilt) {
        BuildWeightSlots(a->render);
    } else if (!sameBone) {
        // A change of bone rewrites one bit over 256 entries and leaves every
        // colour where it was (EDIT_MODE_SKIN_DESIGN.md §4.1).
        MarkWeightSlots(a->render);
    }
}

core::WeightView RenderService::GetWeightView(u32 actor) const {
    const model::Actor* a = const_cast<RenderService*>(this)->Scene().Actors().Find(actor);
    return a ? a->render.overlay.weightView : core::WeightView{};
}

namespace {

/// The palette one geoset draws through, as the CPU knows it: the actor's on
/// Path A, the geoset's own subset on Path B (`animation.h`).
struct PaletteView {
    std::vector<i32> slotNode;
    std::vector<core::WeightPalette::Pseudo> pseudo;
    std::vector<std::vector<i32>> pseudoNodes;

    core::WeightPalette View() const {
        return core::WeightPalette{std::span<const i32>(slotNode),
                                   std::span<const core::WeightPalette::Pseudo>(pseudo)};
    }
};

PaletteView ActorPalette(const animation::SkinningData& data) {
    PaletteView out;
    out.slotNode.resize(static_cast<usize>(data.nodeCount));
    for (i32 n = 0; n < data.nodeCount; ++n)
        out.slotNode[static_cast<usize>(n)] = n; // Path A: a slot IS its node.
    out.pseudoNodes.reserve(data.globalGroupAverages.size());
    for (const auto& record : data.globalGroupAverages) {
        out.pseudoNodes.push_back(record.nodeIndices);
        out.pseudo.push_back({record.globalPseudoSlot,
                              std::span<const i32>(out.pseudoNodes.back())});
    }
    return out;
}

PaletteView GeosetPalette(const animation::GeosetPaletteLayout& layout) {
    PaletteView out;
    out.slotNode = layout.subsetNodeIndices;
    out.pseudoNodes.reserve(layout.groupAverages.size());
    for (const auto& record : layout.groupAverages) {
        out.pseudoNodes.push_back(record.nodeIndices);
        out.pseudo.push_back({record.pseudoSlot, std::span<const i32>(out.pseudoNodes.back())});
    }
    return out;
}

} // namespace

void RenderService::BuildWeightSlots(model::RenderModel& model) {
    auto& overlay = model.overlay;
    overlay.actorSlots = core::WeightSlotTable{};
    overlay.geosetSlots.clear();
    overlay.slotsBuilt = true;
    const std::shared_ptr<animation::SkinningData> data = model.skinning.SharedData();
    if (!data)
        return;
    const i32 node = overlay.weightView.node;
    if (data->usesPerActorPalette) {
        overlay.actorSlots = core::BuildWeightSlotTable(ActorPalette(*data).View(), node);
        return;
    }
    // Path B: one table per geoset, because a slot means something different
    // in each. A geoset whose subset does not hold the view's bone then reads
    // zero everywhere, which is the truth.
    for (const auto& [geosetId, layout] : data->geosetLayouts)
        overlay.geosetSlots[geosetId] =
            core::BuildWeightSlotTable(GeosetPalette(layout).View(), node);
}

bool RenderService::HasLiveSkin(u32 actor) const {
    const model::Actor* a = const_cast<RenderService*>(this)->Scene().Actors().Find(actor);
    return a != nullptr && a->render.liveSkin;
}

bool RenderService::EnableLiveSkin(u32 actor) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a)
        return false;
    model::RenderModel& rm = a->render;
    const std::shared_ptr<animation::SkinningData> shared = rm.skinning.SharedData();
    if (!shared || shared->nodeCount <= 0)
        return false;
    auto* gfx = Pipeline().Gfx();
    if (!gfx)
        return false;

    // Every actor of a template shares one `SkinningData` and one bone stream,
    // and the stream is created `Vertex` only — immutable on D3D11. So an
    // editable actor takes a copy of both, and nothing else on screen moves.
    // The copy is taken once, on the call that turns this actor editable.
    if (!rm.liveSkin)
        rm.skinning.SetSharedData(std::make_shared<animation::SkinningData>(*shared));
    // The STREAMS are converted whenever this is asked, not only that first
    // time. A geoset the loader has not uploaded yet has no stream to copy,
    // and an actor is turned editable at the spawn that PRECEDES every upload
    // — so latching here would leave a freshly rebuilt model immutable for
    // good, and every live write silently refused (§11.6). Asking again is
    // cheap: a geoset that already owns its stream is skipped, so what is
    // written into it is never thrown away.
    const std::shared_ptr<animation::SkinningData> own = rm.skinning.SharedData();
    if (!own)
        return false;
    u32 converted = 0;
    for (model::GPUGeoset& geo : rm.gpuGeosets) {
        if (geo.boneVb == gfx::BufferHandle::Invalid || geo.vertexCount <= 0 || geo.ownsBoneVb)
            continue;
        const auto weights = own->geosetWeights.find(geo.geosetId);
        if (weights == own->geosetWeights.end() ||
            static_cast<i32>(weights->second.vertices.size()) != geo.vertexCount)
            continue;
        std::vector<BoneVertex> stream(static_cast<usize>(geo.vertexCount));
        for (i32 v = 0; v < geo.vertexCount; ++v) {
            const model::VertexInfluence& inf = weights->second.vertices[static_cast<usize>(v)];
            const i32 indices[4] = {inf.boneIdx[0], inf.boneIdx[1], inf.boneIdx[2],
                                    inf.boneIdx[3]};
            const f32 lanes[4] = {inf.weight[0], inf.weight[1], inf.weight[2], inf.weight[3]};
            bls::PackBoneVertex(stream[static_cast<usize>(v)], indices, lanes);
        }
        const gfx::BufferHandle made = gfx->CreateBuffer(
            {
                .size = static_cast<u64>(sizeof(BoneVertex)) * static_cast<u64>(geo.vertexCount),
                .usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable,
                .ringSlotsHint = 2,
            },
            stream.data());
        if (made == gfx::BufferHandle::Invalid)
            continue;
        // A template's (or a shared source's) actors share the stream it
        // replaces, and the owner frees it. An actor with no template -- Edit
        // Mode's -- made its own at upload, and `Release` frees only the copy it
        // owns from here on.
        if (!a->SharesGeometry())
            gfx->Destroy(geo.boneVb);
        geo.boneVb = made;
        geo.ownsBoneVb = true;
        ++converted;
    }
    const bool first = !rm.liveSkin;
    rm.liveSkin = true;
    // The tables are the copy's now, and a weight view may already be up.
    if (first || converted != 0) {
        rm.overlay.slotsBuilt = false;
        if (rm.overlay.weightView.On())
            BuildWeightSlots(rm);
    }
    return true;
}

bool RenderService::SetGeosetSkin(u32 actor, i32 geosetId,
                                  std::span<const model::VertexInfluence> influences) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a || !a->render.liveSkin)
        return false;
    model::RenderModel& rm = a->render;
    const std::shared_ptr<animation::SkinningData> data = rm.skinning.SharedData();
    if (!data)
        return false;
    model::GPUGeoset* geo = nullptr;
    for (model::GPUGeoset& candidate : rm.gpuGeosets) {
        if (candidate.geosetId == geosetId)
            geo = &candidate;
    }
    if (!geo || !geo->ownsBoneVb || geo->vertexCount != static_cast<i32>(influences.size()))
        return false;

    const std::optional<animation::LiveSkinPlan> plan =
        animation::PlanGeosetSkin(*data, geosetId, influences);
    if (!plan)
        return false;

    auto* gfx = Pipeline().Gfx();
    if (!gfx)
        return false;
    void* mapped = gfx->MapBuffer(geo->boneVb);
    if (!mapped)
        return false;
    std::memcpy(mapped, plan->stream.data(), plan->stream.size() * sizeof(BoneVertex));
    gfx->UnmapBuffer(geo->boneVb);

    // The CPU copy too: the overlay packs its records from it, and so does
    // anything that asks what this actor is skinned with.
    data->geosetWeights[geosetId].vertices = plan->vertices;
    // The overlay's record holds the weights, so this geoset repacks — and
    // only this one (§4.5).
    rm.overlay.Touch(geosetId);
    return true;
}

namespace {

/// The centre of @p positions' box: a geoset's sort position, as the upload
/// takes it (`GeosetBoundsCenter`).
Vector3f BoxCentre(std::span<const Vector3f> positions) {
    if (positions.empty())
        return {0, 0, 0};
    Vector3f lo = positions.front();
    Vector3f hi = lo;
    for (const Vector3f& p : positions) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    return {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
}

/// The bytes a live write packs for @p a, or 0 where it has no encoding the
/// pack knows.
usize PackedSize(const model::VertexAttribute& a) {
    switch (a.encoding) {
    case model::VertexEncoding::Format:
        switch (a.format) {
        case gfx::Format::R32G32_FLOAT:
            return sizeof(Vector2f);
        case gfx::Format::R32G32B32_FLOAT:
            return sizeof(Vector3f);
        case gfx::Format::R32G32B32A32_FLOAT:
            return sizeof(Vector4f);
        default:
            return 0;
        }
    case model::VertexEncoding::M3Unit:
    case model::VertexEncoding::M3Uv:
        return 4;
    }
    return 0;
}

/// @p a in every record, from @p values (one element per record, of the span
/// type its semantic takes) by @p a's encoding. An `.m3` normal's fourth byte
/// is the handedness of @p tangents, or the record's own when there are none.
void PackAttribute(std::span<u8> records, u32 stride, const model::VertexAttribute& a, const void* values,
                   std::span<const Vector4f> tangents) {
    const usize count = records.size() / stride;
    u8* at = records.data() + a.offset;
    switch (a.encoding) {
    case model::VertexEncoding::Format: {
        const usize step = a.semantic == model::VertexSemantic::Tangent    ? sizeof(Vector4f)
                           : a.semantic == model::VertexSemantic::TexCoord ? sizeof(Vector2f)
                                                                           : sizeof(Vector3f);
        const usize size = std::min(PackedSize(a), step);
        const u8* from = static_cast<const u8*>(values);
        for (usize i = 0; i < count; ++i, at += stride)
            std::memcpy(at, from + i * step, size);
        break;
    }
    case model::VertexEncoding::M3Unit:
        if (a.semantic == model::VertexSemantic::Normal) {
            const auto* normals = static_cast<const Vector3f*>(values);
            for (usize i = 0; i < count; ++i, at += stride)
                ::whiteout::m3::EncodeNormal(at, normals[i],
                                             i < tangents.size() ? tangents[i].w : (at[3] == 0 ? -1.0f : 1.0f));
        } else {
            const auto* frames = static_cast<const Vector4f*>(values);
            for (usize i = 0; i < count; ++i, at += stride)
                ::whiteout::m3::EncodeTangent(at, Vector3f{frames[i].x, frames[i].y, frames[i].z});
        }
        break;
    case model::VertexEncoding::M3Uv: {
        const auto* uvs = static_cast<const Vector2f*>(values);
        for (usize i = 0; i < count; ++i, at += stride)
            ::whiteout::m3::EncodeStockUv(at, uvs[i]);
        break;
    }
    }
}

} // namespace

bool RenderService::SetGeosetGeometry(u32 actor, i32 geosetId, std::span<const Vector3f> positions,
                                      std::span<const Vector3f> normals,
                                      std::span<const Vector4f> tangents, std::span<const Vector2f> uvs,
                                      std::span<const Vector2f> uvs1) {
    return SetGeosetGeometry(actor, geosetId, GeosetVertices{positions, normals, tangents, {uvs, uvs1}});
}

bool RenderService::WriteBakedGeometry(model::RenderModel& rm, model::GPUGeoset& geo, const GeosetVertices& v) {
    const usize count = static_cast<usize>(geo.vertexCount);
    const u32 stride = geo.baseStride;
    const auto retained = rm.deformStaging.find(geo.geosetId);
    if (retained == rm.deformStaging.end() || retained->second.size() != count * stride ||
        v.positions.size() != count || (!v.normals.empty() && v.normals.size() != count) ||
        (!v.tangents.empty() && v.tangents.size() != count))
        return false;
    for (const std::span<const Vector2f> set : v.uvs)
        if (!set.empty() && set.size() != count)
            return false;
    // What the spans carry, by attribute; a span left empty keeps the upload's.
    const auto source = [&](const model::VertexAttribute& a) -> const void* {
        switch (a.semantic) {
        case model::VertexSemantic::Position:
            return a.semanticIndex == 0 ? v.positions.data() : nullptr;
        case model::VertexSemantic::Normal:
            return a.semanticIndex == 0 && !v.normals.empty() ? v.normals.data() : nullptr;
        case model::VertexSemantic::Tangent:
            return a.semanticIndex == 0 && !v.tangents.empty() ? v.tangents.data() : nullptr;
        case model::VertexSemantic::TexCoord:
            return a.semanticIndex < v.uvs.size() && !v.uvs[a.semanticIndex].empty() ? v.uvs[a.semanticIndex].data()
                                                                                       : nullptr;
        default:
            return nullptr;
        }
    };
    const auto attributes = Pipeline().VertexLayouts().Attributes(geo.layoutId);
    // Refused whole, before anything is written, where a carried attribute has
    // no encoding the pack knows: a half-written record is worse than none.
    bool positioned = false;
    for (const model::VertexAttribute& a : attributes) {
        if (!source(a))
            continue;
        const usize size = PackedSize(a);
        if (size == 0 || a.offset + size > stride)
            return false;
        positioned = positioned || a.semantic == model::VertexSemantic::Position;
    }
    auto* gfx = Pipeline().Gfx();
    if (!positioned || !gfx)
        return false;
    if (!geo.liveGeometry) {
        const gfx::BufferHandle base = gfx->CreateBuffer({
            .size = static_cast<u64>(stride) * count,
            .usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable,
            .ringSlotsHint = 4,
        });
        if (base == gfx::BufferHandle::Invalid)
            return false;
        gfx->Destroy(geo.unskinnedVb);
        geo.unskinnedVb = base;
        if (geo.overlaySource) {
            geo.liveOverlay = std::make_shared<model::MeshOverlaySource>(*geo.overlaySource);
            geo.overlaySource = geo.liveOverlay;
        }
        geo.liveGeometry = true;
    }
    std::vector<u8>& records = retained->second;
    for (const model::VertexAttribute& a : attributes)
        if (const void* values = source(a))
            PackAttribute(records, stride, a, values, v.tangents);
    void* mapped = gfx->MapBuffer(geo.unskinnedVb);
    if (!mapped)
        return false;
    std::memcpy(mapped, records.data(), records.size());
    gfx->UnmapBuffer(geo.unskinnedVb);
    // Where the transparent pass sorts it, as a rebuild would put it.
    geo.localCentroid = BoxCentre(v.positions);
    if (geo.liveOverlay) {
        geo.liveOverlay->positions.assign(v.positions.begin(), v.positions.end());
        if (v.normals.size() == v.positions.size())
            geo.liveOverlay->normals.assign(v.normals.begin(), v.normals.end());
        rm.overlay.Touch(geo.geosetId);
    }
    return true;
}

bool RenderService::SetGeosetGeometry(u32 actor, i32 geosetId, const GeosetVertices& vertices) {
    model::Actor* a = Scene().Actors().Find(actor);
    // A template's actors share every geoset buffer (C37), as a shared
    // source's do: only an actor with none of its own -- Edit Mode's -- is
    // rewritten.
    if (!a || a->SharesGeometry())
        return false;
    model::RenderModel& rm = a->render;
    model::GPUGeoset* geo = nullptr;
    for (model::GPUGeoset& candidate : rm.gpuGeosets) {
        if (candidate.geosetId == geosetId)
            geo = &candidate;
    }
    if (!geo || geo->unskinnedVb == gfx::BufferHandle::Invalid || geo->vertexCount <= 0 ||
        geo->deformActive)
        return false;
    // A baked geoset uploaded verbatim: its own records, packed by its layout.
    if (geo->baseStride != sizeof(Vertex) ||
        geo->layoutId != core::VertexLayoutCache::kWc3Interleaved)
        return WriteBakedGeometry(rm, *geo, vertices);
    const std::span<const Vector3f> positions = vertices.positions;
    const std::span<const Vector3f> normals = vertices.normals;
    const std::span<const Vector4f> tangents = vertices.tangents;
    const std::span<const Vector2f> uvs = vertices.uvs[0];
    const std::span<const Vector2f> uvs1 = vertices.uvs[1];
    const usize count = static_cast<usize>(geo->vertexCount);
    const bool tangentStream = geo->tangentVb != gfx::BufferHandle::Invalid;
    const bool uv1Stream = geo->uv1Vb != gfx::BufferHandle::Invalid;
    // The slot-0 copy with the second set baked into `uv`, which a layer
    // reading set 1 draws from: rewritten with the base, or it keeps both the
    // old positions and the old corners.
    const bool uv1Copy = geo->unskinnedVb1 != gfx::BufferHandle::Invalid;
    if (positions.size() != count || normals.size() != count || uvs.size() != count ||
        (tangentStream && tangents.size() != count) ||
        ((uv1Stream || uv1Copy) && uvs1.size() != count))
        return false;
    auto* gfx = Pipeline().Gfx();
    if (!gfx)
        return false;

    if (!geo->liveGeometry) {
        const auto make = [&](u64 size) {
            return gfx->CreateBuffer({
                .size = size,
                .usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable,
                .ringSlotsHint = 4,
            });
        };
        const gfx::BufferHandle base = make(sizeof(Vertex) * count);
        const gfx::BufferHandle tangent =
            tangentStream ? make(sizeof(Vector4f) * count) : gfx::BufferHandle::Invalid;
        const gfx::BufferHandle uv1 =
            uv1Stream ? make(sizeof(Vector2f) * count) : gfx::BufferHandle::Invalid;
        const gfx::BufferHandle base1 =
            uv1Copy ? make(sizeof(Vertex) * count) : gfx::BufferHandle::Invalid;
        if (base == gfx::BufferHandle::Invalid ||
            (tangentStream && tangent == gfx::BufferHandle::Invalid) ||
            (uv1Stream && uv1 == gfx::BufferHandle::Invalid) ||
            (uv1Copy && base1 == gfx::BufferHandle::Invalid)) {
            gfx->Destroy(base);
            gfx->Destroy(tangent);
            gfx->Destroy(uv1);
            gfx->Destroy(base1);
            return false;
        }
        gfx->Destroy(geo->unskinnedVb);
        geo->unskinnedVb = base;
        if (tangentStream) {
            gfx->Destroy(geo->tangentVb);
            geo->tangentVb = tangent;
        }
        if (uv1Stream) {
            gfx->Destroy(geo->uv1Vb);
            geo->uv1Vb = uv1;
        }
        if (uv1Copy) {
            gfx->Destroy(geo->unskinnedVb1);
            geo->unskinnedVb1 = base1;
        }
        // The overlay's source is shared const: this actor takes its own copy,
        // edges and all, and rewrites its positions from here on.
        if (geo->overlaySource) {
            geo->liveOverlay = std::make_shared<model::MeshOverlaySource>(*geo->overlaySource);
            geo->overlaySource = geo->liveOverlay;
        }
        geo->liveGeometry = true;
    }

    if (void* mapped = gfx->MapBuffer(geo->unskinnedVb)) {
        Vertex* records = static_cast<Vertex*>(mapped);
        for (usize i = 0; i < count; ++i) {
            records[i].position = positions[i];
            records[i].normal = normals[i];
            records[i].color = {1.0f, 1.0f, 1.0f, 1.0f};
            records[i].uv = uvs[i];
        }
        gfx->UnmapBuffer(geo->unskinnedVb);
    } else {
        return false;
    }
    if (tangentStream) {
        if (void* mapped = gfx->MapBuffer(geo->tangentVb)) {
            std::memcpy(mapped, tangents.data(), sizeof(Vector4f) * count);
            gfx->UnmapBuffer(geo->tangentVb);
        }
    }
    if (uv1Stream) {
        if (void* mapped = gfx->MapBuffer(geo->uv1Vb)) {
            std::memcpy(mapped, uvs1.data(), sizeof(Vector2f) * count);
            gfx->UnmapBuffer(geo->uv1Vb);
        }
    }
    if (uv1Copy) {
        if (void* mapped = gfx->MapBuffer(geo->unskinnedVb1)) {
            Vertex* records = static_cast<Vertex*>(mapped);
            for (usize i = 0; i < count; ++i) {
                records[i].position = positions[i];
                records[i].normal = normals[i];
                records[i].color = {1.0f, 1.0f, 1.0f, 1.0f};
                records[i].uv = uvs1[i];
            }
            gfx->UnmapBuffer(geo->unskinnedVb1);
        }
    }
    geo->localCentroid = BoxCentre(positions);
    if (geo->liveOverlay) {
        geo->liveOverlay->positions.assign(positions.begin(), positions.end());
        geo->liveOverlay->normals.assign(normals.begin(), normals.end());
        rm.overlay.Touch(geosetId);
    }
    return true;
}

gfx::BufferHandle RenderService::MakeLiveBuffer(std::span<const u8> bytes, u32 ringSlots) {
    auto* gfx = Pipeline().Gfx();
    if (!gfx || bytes.empty())
        return gfx::BufferHandle::Invalid;
    const gfx::BufferHandle buffer = gfx->CreateBuffer({
        .size = static_cast<u64>(bytes.size()),
        .usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = ringSlots,
    });
    if (buffer == gfx::BufferHandle::Invalid)
        return buffer;
    void* mapped = gfx->MapBuffer(buffer);
    if (!mapped) {
        gfx->Destroy(buffer);
        return gfx::BufferHandle::Invalid;
    }
    std::memcpy(mapped, bytes.data(), bytes.size());
    gfx->UnmapBuffer(buffer);
    return buffer;
}

bool RenderService::ReplaceGeoset(u32 actor, const model::MeshData& mesh, const model::SkinWeightData* skin) {
    model::Actor* a = Scene().Actors().Find(actor);
    auto* gfx = Pipeline().Gfx();
    if (!a || a->SharesGeometry() || !gfx)
        return false;
    model::RenderModel& rm = a->render;
    model::GPUGeoset* geo = nullptr;
    for (model::GPUGeoset& candidate : rm.gpuGeosets)
        if (candidate.geosetId == mesh.geosetId)
            geo = &candidate;
    if (!geo || geo->deformActive || geo->materialId != mesh.materialId || geo->lod != mesh.lod)
        return false;
    const usize count = mesh.positions.size();
    if (count == 0 || mesh.indices.empty() || mesh.instances.Valid())
        return false;
    for (const u32 index : mesh.indices)
        if (index >= count)
            return false;
    const bool baked = mesh.baked.Valid();
    const bool wasBaked = geo->layoutId != core::VertexLayoutCache::kWc3Interleaved;
    if (baked != wasBaked)
        return false;
    const std::shared_ptr<animation::SkinningData> data = rm.skinning.SharedData();

    // The new streams, built in full before anything of the old is let go.
    gfx::BufferHandle base = gfx::BufferHandle::Invalid;
    gfx::BufferHandle tangent = gfx::BufferHandle::Invalid;
    gfx::BufferHandle uv1 = gfx::BufferHandle::Invalid;
    gfx::BufferHandle base1 = gfx::BufferHandle::Invalid;
    gfx::BufferHandle bones = gfx::BufferHandle::Invalid;
    std::vector<model::VertexInfluence> influences;
    std::vector<u8> records;
    const auto abandon = [&] {
        gfx->Destroy(base);
        gfx->Destroy(tangent);
        gfx->Destroy(uv1);
        gfx->Destroy(base1);
        gfx->Destroy(bones);
        return false;
    };
    // A node's slot in this geoset's palette as the actor holds it.
    const auto layoutOf = [&]() -> const animation::GeosetPaletteLayout* {
        if (!data)
            return nullptr;
        const auto it = data->geosetLayouts.find(mesh.geosetId);
        return it != data->geosetLayouts.end() ? &it->second : nullptr;
    };
    const auto bytesOf = [](const auto& values) {
        return std::span<const u8>(reinterpret_cast<const u8*>(values.data()), values.size() * sizeof(values[0]));
    };
    const auto slotOf = [](const animation::GeosetPaletteLayout& layout, i32 node) {
        const auto& subset = layout.subsetNodeIndices;
        const auto found = std::find(subset.begin(), subset.end(), node);
        return found != subset.end() ? static_cast<i32>(found - subset.begin()) : -1;
    };
    if (baked) {
        if (mesh.baked.stride != geo->baseStride ||
            Pipeline().VertexLayouts().Intern(mesh.baked.attributes) != geo->layoutId ||
            mesh.baked.VertexCount() != count)
            return false;
        records = mesh.baked.data;
        // The record's bone bytes are slots in the conversion's window of the
        // region; the actor's palette is the window it was spawned with.
        if (skin && skin->paletteLocalVertexIndices) {
            const animation::GeosetPaletteLayout* layout = layoutOf();
            const model::VertexAttribute* lanes = nullptr;
            for (const model::VertexAttribute& attribute : mesh.baked.attributes)
                if (attribute.semantic == model::VertexSemantic::BoneIndices && attribute.semanticIndex == 0 &&
                    attribute.format == gfx::Format::R8G8B8A8_UINT && attribute.offset + 4u <= mesh.baked.stride)
                    lanes = &attribute;
            if (!layout || !lanes)
                return false;
            std::vector<i32> remap(skin->subsetNodeIndices.size(), -1);
            for (usize s = 0; s < remap.size(); ++s)
                remap[s] = slotOf(*layout, skin->subsetNodeIndices[s]);
            for (usize v = 0; v < count && !remap.empty(); ++v) {
                u8* slots = records.data() + v * mesh.baked.stride + lanes->offset;
                for (i32 k = 0; k < 4; ++k) {
                    if (slots[k] >= remap.size() || remap[slots[k]] < 0)
                        return false;
                    slots[k] = static_cast<u8>(remap[slots[k]]);
                }
            }
        }
        base = MakeLiveBuffer(bytesOf(records), 4);
        if (base == gfx::BufferHandle::Invalid)
            return abandon();
    } else {
        // The streams the geoset was drawn with, no more and no fewer: its
        // pipeline permutation stays the one it has.
        const bool tangentStream = geo->tangentVb != gfx::BufferHandle::Invalid;
        const bool uv1Stream = geo->uv1Vb != gfx::BufferHandle::Invalid;
        const bool uv1Copy = geo->unskinnedVb1 != gfx::BufferHandle::Invalid;
        const bool skinned = geo->boneVb != gfx::BufferHandle::Invalid;
        if (tangentStream != (mesh.tangents.size() == count) || (uv1Stream || uv1Copy) != (mesh.uvs1.size() == count))
            return false;
        if (skinned) {
            if (!data || !skin || skin->influences.size() != count || !skin->groupAverages.empty())
                return false;
            const animation::GeosetPaletteLayout* layout = layoutOf();
            influences.resize(count);
            std::vector<BoneVertex> stream(count);
            for (usize v = 0; v < count; ++v) {
                const model::VertexInfluence& in = skin->influences[v];
                model::VertexInfluence& out = influences[v];
                i32 indices[4] = {0, 0, 0, 0};
                f32 lanes[4] = {0, 0, 0, 0};
                for (i32 k = 0; k < 4; ++k) {
                    out.boneIdx[k] = 0;
                    out.weight[k] = 0.0f;
                    if (!(in.weight[k] > 0.0f))
                        continue;
                    // The conversion's slot names a node of its own subset.
                    const i32 local = in.boneIdx[k];
                    const i32 node = skin->globalVertexIndices                        ? local
                                     : local >= 0 && local < static_cast<i32>(skin->subsetNodeIndices.size())
                                         ? skin->subsetNodeIndices[static_cast<usize>(local)]
                                         : -1;
                    const i32 slot = data->usesPerActorPalette ? (node >= 0 && node < data->nodeCount ? node : -1)
                                     : layout                  ? slotOf(*layout, node)
                                                               : -1;
                    if (slot < 0)
                        return false;
                    out.boneIdx[k] = slot;
                    out.weight[k] = in.weight[k];
                    indices[k] = slot;
                    lanes[k] = in.weight[k];
                }
                bls::PackBoneVertex(stream[v], indices, lanes);
            }
            bones = MakeLiveBuffer(bytesOf(stream), 2);
            if (bones == gfx::BufferHandle::Invalid)
                return abandon();
        }
        std::vector<Vertex> vertices(count);
        for (usize i = 0; i < count; ++i) {
            vertices[i].position = mesh.positions[i];
            vertices[i].normal = i < mesh.normals.size() ? mesh.normals[i] : Vector3f{0, 0, 1};
            vertices[i].uv = i < mesh.uvs.size() ? mesh.uvs[i] : Vector2f{0, 0};
            vertices[i].color = {1.0f, 1.0f, 1.0f, 1.0f};
        }
        base = MakeLiveBuffer(bytesOf(vertices), 4);
        if (base == gfx::BufferHandle::Invalid)
            return abandon();
        if (tangentStream && (tangent = MakeLiveBuffer(bytesOf(mesh.tangents), 4)) == gfx::BufferHandle::Invalid)
            return abandon();
        if (uv1Stream && (uv1 = MakeLiveBuffer(bytesOf(mesh.uvs1), 4)) == gfx::BufferHandle::Invalid)
            return abandon();
        if (uv1Copy) {
            for (usize i = 0; i < count; ++i)
                vertices[i].uv = mesh.uvs1[i];
            if ((base1 = MakeLiveBuffer(bytesOf(vertices), 4)) == gfx::BufferHandle::Invalid)
                return abandon();
        }
    }
    const gfx::BufferHandle ib = gfx->CreateBuffer(
        {
            .size = static_cast<u64>(sizeof(u32) * mesh.indices.size()),
            .usage = gfx::BufferUsage::Index,
        },
        mesh.indices.data());
    if (ib == gfx::BufferHandle::Invalid)
        return abandon();

    // The geoset is the new one from here.
    gfx->Destroy(geo->unskinnedVb);
    geo->unskinnedVb = base;
    gfx->Destroy(geo->ib);
    geo->ib = ib;
    if (tangent != gfx::BufferHandle::Invalid) {
        gfx->Destroy(geo->tangentVb);
        geo->tangentVb = tangent;
    }
    if (uv1 != gfx::BufferHandle::Invalid) {
        gfx->Destroy(geo->uv1Vb);
        geo->uv1Vb = uv1;
    }
    if (base1 != gfx::BufferHandle::Invalid) {
        gfx->Destroy(geo->unskinnedVb1);
        geo->unskinnedVb1 = base1;
    }
    if (bones != gfx::BufferHandle::Invalid) {
        // An actor with no template made its own stream at upload, and frees it.
        gfx->Destroy(geo->boneVb);
        geo->boneVb = bones;
        geo->ownsBoneVb = true;
        data->geosetWeights[mesh.geosetId].vertices = std::move(influences);
    }
    geo->vertexCount = static_cast<i32>(count);
    geo->indexCount = static_cast<i32>(mesh.indices.size());
    geo->localCentroid = BoxCentre(mesh.positions);
    if (baked)
        rm.deformStaging[mesh.geosetId] = std::move(records);
    // The overlay's source from the record as it now stands, its bone bytes
    // in the actor's slots.
    model::MeshData drawn;
    drawn.positions = mesh.positions;
    drawn.indices = mesh.indices;
    if (baked) {
        drawn.baked.stride = mesh.baked.stride;
        drawn.baked.attributes = mesh.baked.attributes;
        drawn.baked.data = rm.deformStaging[mesh.geosetId];
    }
    geo->liveOverlay = std::make_shared<model::MeshOverlaySource>(*model::MakeMeshOverlaySource(drawn));
    geo->overlaySource = geo->liveOverlay;
    geo->liveGeometry = true;
    rm.overlay.Touch(mesh.geosetId);
    if (rm.overlay.weightView.On())
        BuildWeightSlots(rm);
    return true;
}

void RenderService::MarkWeightSlots(model::RenderModel& model) {
    auto& overlay = model.overlay;
    const std::shared_ptr<animation::SkinningData> data = model.skinning.SharedData();
    if (!data)
        return;
    const i32 node = overlay.weightView.node;
    if (data->usesPerActorPalette) {
        core::MarkWeightBone(overlay.actorSlots, ActorPalette(*data).View(), node);
        return;
    }
    for (auto& [geosetId, table] : overlay.geosetSlots) {
        const auto layout = data->geosetLayouts.find(geosetId);
        if (layout != data->geosetLayouts.end())
            core::MarkWeightBone(table, GeosetPalette(layout->second).View(), node);
    }
}

void RenderService::SetGeosetsViewHidden(u32 actor, std::span<const i32> geosetIds) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a || std::ranges::equal(geosetIds, a->render.viewHiddenGeosets))
        return;
    std::vector<i32> ids(geosetIds.begin(), geosetIds.end());
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    if (ids == a->render.viewHiddenGeosets)
        return;
    a->render.viewHiddenGeosets = std::move(ids);
    a->render.ApplyViewHidden();
}

void RenderService::SetGeosetsSeeThrough(u32 actor, std::span<const i32> geosetIds) {
    model::Actor* a = Scene().Actors().Find(actor);
    if (!a || std::ranges::equal(geosetIds, a->render.seeThroughGeosets))
        return;
    std::vector<i32> ids(geosetIds.begin(), geosetIds.end());
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    if (ids == a->render.seeThroughGeosets)
        return;
    a->render.seeThroughGeosets = std::move(ids);
    a->render.ApplyViewHidden();
}

void RenderService::SetGeosetMarks(u32 actor, std::span<const core::GeosetMark> marks) {
    if (model::Actor* a = Scene().Actors().Find(actor))
        a->render.SetGeosetMarks(marks);
}

void RenderService::SetGhostHiddenGeosets(u32 actor, bool ghost) {
    if (model::Actor* a = Scene().Actors().Find(actor))
        a->render.ghostHidden = ghost;
}

void RenderService::SeedEffects(u32 actor, u32 seed) {
    Particles().ForModelEmitters(actor, [&](const particle::EmitterKey& key, particle::ParticleEmitter& em) {
        if (auto* e2 = em.AsEmitter2()) {
            e2->SetSeed(seed * 7919u + static_cast<u32>(key.id));
            e2->ResetParticles();
        }
    });
    CornEffects().ForModelEmitters(actor, [&](i32 id, corn_effects::CornEffectsEmitter& em) {
        em.SetFixedSeed(seed * 7919u + static_cast<u32>(id));
        em.Restart();
    });
}

SpnSpawner& RenderService::Spn() {
    return *impl_->activeServices_->spn;
}

Sc2EventPlayer& RenderService::Sc2Events() {
    return *impl_->activeServices_->sc2Events;
}

dnc::DncService* RenderService::GetDncService() {
    return impl_->activeServices_ ? impl_->activeServices_->dnc.get() : nullptr;
}
const dnc::DncService* RenderService::GetDncService() const {
    return impl_->activeServices_ ? impl_->activeServices_->dnc.get() : nullptr;
}
shadow::ShadowService* RenderService::GetShadowService() {
    return impl_->shadowService_.get();
}
const shadow::ShadowService* RenderService::GetShadowService() const {
    return impl_->shadowService_.get();
}
gtao::GtaoService* RenderService::GetGtaoService() {
    return impl_->gtaoService_.get();
}
const gtao::GtaoService* RenderService::GetGtaoService() const {
    return impl_->gtaoService_.get();
}
dof::DofService* RenderService::GetDofService() {
    return impl_->dofService_.get();
}
const dof::DofService* RenderService::GetDofService() const {
    return impl_->dofService_.get();
}
refraction::RefractionService* RenderService::GetRefractionService() {
    return impl_->refractionService_.get();
}
const refraction::RefractionService* RenderService::GetRefractionService() const {
    return impl_->refractionService_.get();
}
distortion::DistortionService* RenderService::GetDistortionService() {
    return impl_->distortionService_.get();
}
const distortion::DistortionService* RenderService::GetDistortionService() const {
    return impl_->distortionService_.get();
}
#if WDX_ENABLE_M3
renderer::sc2::M3DeferredLightService* RenderService::GetM3DeferredLightService() {
    return impl_->m3DeferredLightService_.get();
}
const renderer::sc2::M3DeferredLightService* RenderService::GetM3DeferredLightService() const {
    return impl_->m3DeferredLightService_.get();
}
#endif
post_process::PostProcessService* RenderService::GetPostProcessService() {
    return impl_->postProcessService_.get();
}
const post_process::PostProcessService* RenderService::GetPostProcessService() const {
    return impl_->postProcessService_.get();
}

RenderSettings& RenderService::Settings() {
    return impl_->settings_;
}
const RenderSettings& RenderService::Settings() const {
    return impl_->settings_;
}

FrameTicker& RenderService::Ticker() {
    return *impl_->ticker_;
}

ModelLoader& RenderService::Loader() {
    return *impl_->loader_;
}
const ModelLoader& RenderService::Loader() const {
    return *impl_->loader_;
}

RenderPipeline& RenderService::Pipeline() {
    return *impl_->pipeline_;
}
const RenderPipeline& RenderService::Pipeline() const {
    return *impl_->pipeline_;
}

ISoundEmitter& RenderService::Sound() {
    return *impl_->soundEmitter_;
}
const ISoundEmitter& RenderService::Sound() const {
    return *impl_->soundEmitter_;
}

ActorEvalContext RenderService::MakeActorEvalContext() {
    // Binds the ACTIVE scene + its effect services. The ticker publishes the
    // scene it is ticking, so each scene's actors evaluate against their own
    // services/camera.
    SceneManager* scene = impl_->activeScene_;
    SceneServices* svc = impl_->activeServices_;
    ActorEvalContext ctx;
    ctx.camPos = scene->Camera().GetSource();
    // The same accessor the geometry pass uses, so a screen-aligned bone
    // basis lands in the space the rasterizer actually draws in.
    ctx.view = scene->Camera().GetViewMatrix();
    ctx.camTarget = scene->Camera().GetTarget();
    {
        const i32 w = Pipeline().Width(), h = Pipeline().Height();
        ctx.viewProj = ctx.view * scene->Camera().ProjectionRH(
                                      h > 0 ? static_cast<f32>(w) / static_cast<f32>(h) : 1.0f);
    }
    ctx.sceneAnimationTimeMs = scene->GetAnimationTime();
    ctx.fireEvents = impl_->settings_.ShowEvents();
    ctx.poseStagesEnabled = impl_->settings_.PoseSolversEnabled();
    ctx.substepPhysics = impl_->settings_.PhysicsSubstepping();
    // The host's terrain if it registered one; otherwise the plane the physics
    // stages already stand on — the grid — so feet and ragdolls agree on where
    // the ground is without the host saying anything.
    ctx.queryGround = impl_->settings_.GetGroundQuery()
                          ? impl_->settings_.GetGroundQuery()
                          : RenderSettings::GroundQuery(&physics::FlatGroundQuery);
    // SC2 particles collide against the same ground. It is installed on the
    // scene's particle service, which forwards it to every emitter, once — and
    // again only when the host replaces it — rather than per frame, which would
    // copy a std::function into every emitter every frame (design §4.3, R9).
    // Nothing called the service's setter before this, so a CollideTerrain
    // emitter fell through the grid everywhere but in the tests.
    if (svc->particleGroundGeneration != impl_->settings_.GroundQueryGeneration()) {
        svc->particles.SetGroundQuery(ctx.queryGround);
        svc->particleGroundGeneration = impl_->settings_.GroundQueryGeneration();
    }
    ctx.scene = scene;
    ctx.particles = &svc->particles;
    ctx.splats = &svc->splats;
    ctx.ribbons = &svc->ribbons;
    ctx.cornEffects = &svc->corn;
    ctx.spnSpawner = svc->spn.get();
    ctx.sc2Events = svc->sc2Events.get();
    ctx.sound = impl_->soundEmitter_.get();
    return ctx;
}

bool RenderService::HasDeviceAssetManagers() const {
    return impl_->samplers_ && impl_->textures_ && impl_->replaceables_;
}

void RenderService::CreateDeviceAssetManagers(gfx::IGFXDevice& gfx) {
    impl_->samplers_ = std::make_unique<SamplerAssetManager>(gfx);
    impl_->textures_ = std::make_unique<TextureAssetManager>(gfx);
    impl_->replaceables_ = std::make_unique<ReplaceableTextureManager>(gfx, *impl_->textures_);
    // AssetManager rides on top of TextureAssetManager — it borrows the
    // shared "white" handle as the placeholder texture for every Texture
    // slot until real bytes arrive. The .pkb / .pkfx parser also lives
    // on AssetManager, so corn-fx no longer needs its own content-
    // provider wire-up.
    impl_->assets_ = std::make_unique<AssetManager>(*impl_->textures_);
    impl_->assets_->SetGfxDevice(&gfx);
    // A gamma-space pipeline samples colour textures raw and multiplies them
    // against gamma geoset/light colours into a UNORM target; a linear one
    // needs them sRGB so the hardware linearises on sample. "Does the scene
    // land in the HDR target" is exactly that question, and the profile is
    // where it is answered — Wc3SdProfile already folds SceneHdrInSd into
    // SceneColorFormat, so this is an exact substitution for reading the mode
    // and the flag directly.
    //
    // Asking the profile is what makes it right for a product whose frame is
    // not WC3's. WowProfile is gamma with a UNORM target and no tonemap at any
    // setting, but the thumbnail grid turns SceneHdrInSd on globally while it
    // renders cells — so the old mode+flag read handed every texture acquired
    // during a browse an sRGB decode that WoW shading then never re-encodes.
    // The policy is latched per slot at acquire time, so those textures stayed
    // dark in the shared cache and followed the model into the document opened
    // from the browser.
    //
    // For WC3 SD the profile read alone is NOT enough: Wc3SdProfile folds
    // SceneHdrInSd in, so the same file legitimately wants both answers at
    // once — sRGB for the SD-HDR thumbnail still on screen, raw UNORM for the
    // gamma document just opened. That is resolved in AssetManager itself: the
    // latch is part of a Texture slot's identity, and the two contexts get two
    // slots instead of the browse poisoning the document's (or vice versa).
    // A float scene can still shade in gamma space (StarCraft II), and then its
    // colour textures sample raw as well.
    impl_->assets_->SetGammaColorTexturesQuery([this]() {
        const core::IRenderProfile& profile = Pipeline().LoadTimeProfile();
        return profile.SceneColorFormat() != RenderPipeline::kHdrSceneFormat ||
               !profile.DecodesSrgbColors();
    });
    // The second acquire-time latch: which art tier the acquiring scene reads
    // through. Unlike gamma (a decode policy) this decides which BYTES the
    // fetch resolves, so the pump replays it per need — see
    // PumpAssetsViaProvider.
    impl_->assets_->SetArtTierQuery([this]() { return EffectiveArtTier(); });
    // And the third: the scene itself, which is whose provider the pump reads
    // the need through. One queue serves every scene, and the scene that
    // drains it is the next to render, not the one that asked.
    impl_->assets_->SetScopeQuery([this]() { return impl_->activeSceneId_; });
    // Child-model parsing lives on ModelTemplateManager (so we don't drag
    // the MDX parser into AssetManager's translation unit). Install a
    // builder that wraps BuildFromBytes — AssetManager.ApplyPrepared
    // (Model) calls it with the pre-fetched bytes.
    impl_->assets_->SetChildModelBuilder(
        [this](const ContentRef& ref, std::span<const u8> bytes,
               std::string_view foundExt) -> std::shared_ptr<model::ModelTemplate> {
            // ModelTemplateManager keys its cache on a path string and picks
            // MDX vs MDL by extension, so it cannot cache an id-addressed
            // model at all. WC3 never hands it one; P9 generalises the cache
            // when M2 does.
            if (!ref.IsPath())
                return nullptr;
            // Child MDX templates build into the active scene's cache (the
            // scene whose load triggered the asset apply).
            return Scene().Templates().BuildFromBytes(ref.path, bytes, foundExt);
        });
    // The AssetManager is now live — wire every existing scene's SplatService to
    // it (new scenes pick it up at CreateScene). Without this, splats/ubersplats
    // in any scene but the one active at device-init draw the white placeholder.
    InitAllSceneServices();
    // When a .pkb arrives, walk its layer programs once and Acquire the
    // diffuse texture for each. The texture slots are tied to the parent
    // Particle slot via AddDependency, so they release together when the
    // emitter stops referencing the .pkb. Result: corn-fx textures load
    // eagerly the moment the .pkb commits, instead of waiting until the
    // emitter's first spawn.
    // A Mesh renderer's model, its textures warmed as an SC2 model particle's
    // are (`PreloadSc2ModelParticle`), so its first particle is not their first
    // ask.
    const auto warmMeshModel = [this](AssetManager::SlotId model) {
        const auto tmpl = impl_->assets_->ChildModelOf(model);
        if (!tmpl)
            return false;
        for (const auto& tex : tmpl->textures) {
            if (tex.sharedKey.empty())
                continue;
            const ContentRef ref = (tex.sharedKey[0] == '#')
                                       ? ContentRef::FromFileId(static_cast<u32>(
                                             std::strtoul(tex.sharedKey.c_str() + 1, nullptr, 10)))
                                       : ContentRef::FromPath(tex.sharedKey);
            const assets::AssetSubKind subKind = tex.cubeMap      ? assets::kTextureCubeSubKind
                                                 : tex.linearData ? assets::kTextureLinearSubKind
                                                                  : assets::kSoleSubKind;
            impl_->assets_->AcquireDependency(model, AssetKind::Texture, subKind, ref);
        }
        return true;
    };
    impl_->assets_->SetOnApplied([this, warmMeshModel](AssetManager::SlotId slot, AssetKind kind) {
        if (kind == AssetKind::Model) {
            if (impl_->cornMeshModels_.erase(slot) != 0)
                warmMeshModel(slot);
            return;
        }
        if (kind != AssetKind::Effect)
            return;
        const auto* model = impl_->assets_->ParticleAssetOf(slot);
        if (!model) return;
        // Every texture its renderers name, and the models its Mesh renderers
        // make of their particles (spawned as PE1 children are). As the
        // effect's own acquirer would ask for them: this hook runs inside
        // whichever scene's pump committed the effect.
        const auto paths = corn_effects::CornEffectsService::ExtractAssetPaths(*model);
        for (const auto& p : paths.textures)
            impl_->assets_->AcquireDependency(slot, AssetKind::Texture, assets::kSoleSubKind,
                                              ContentRef::FromPath(p));
        for (const auto& p : paths.models) {
            const auto dep = impl_->assets_->AcquireDependency(slot, AssetKind::Model, assets::kSoleSubKind,
                                                               ContentRef::FromPath(p));
            if (!warmMeshModel(dep))
                impl_->cornMeshModels_.insert(dep);
        }
    });
}

void RenderService::ResetDeviceAssetManagers() {
    if (impl_->replaceables_)
        impl_->replaceables_->Shutdown();
    impl_->replaceables_.reset();
    if (impl_->assets_)
        impl_->assets_->SetGfxDevice(nullptr);
    impl_->assets_.reset();
    impl_->samplers_.reset();
    impl_->textures_.reset();
}

dnc::DncService& RenderService::EnsureDncService() {
    // Per active scene, bound to that scene's provider. A scene later pointed
    // at a different provider re-binds below, which drops the cached rig so
    // `Auto` re-resolves against the new mod chain.
    SceneServices& svc = *impl_->activeServices_;
    if (!svc.dnc) {
        svc.dnc = std::make_unique<dnc::DncService>(Scene().ActiveContentProvider());
        // A new scene opens looking like the one the host has been configuring
        // rather than snapping back to the built-in Lordaeron default — the
        // settings ini seeds the default scene, and tabs inherit from it.
        if (auto* seed = DefaultSceneDnc(); seed && seed != svc.dnc.get()) {
            svc.dnc->SetUnitMdl(seed->UnitMdlPath());
            svc.dnc->SetHoursPerDay(seed->GetHoursPerDay());
            svc.dnc->SetDayLengthSeconds(seed->GetDayLengthSeconds());
            svc.dnc->SetDawnHours(seed->GetDawnHours());
            svc.dnc->SetDuskHours(seed->GetDuskHours());
            svc.dnc->SetTimeOfDay(seed->GetTimeOfDay());
            svc.dnc->SetTodScale(seed->GetTodScale());
        }
    } else {
        svc.dnc->SetContentProvider(Scene().ActiveContentProvider());
    }
    // Which layer an unpinned path resolves from — the ACTIVE scene's own
    // effective mode, now that scenes carry it themselves.
    svc.dnc->SetArtTierPreference(EffectiveArtTier());
    return *svc.dnc;
}

dnc::DncService* RenderService::DefaultSceneDnc() {
    auto it = impl_->sceneServices_.find(impl_->defaultSceneId_);
    return it != impl_->sceneServices_.end() ? it->second->dnc.get() : nullptr;
}

shadow::ShadowService& RenderService::EnsureShadowService(gfx::IGFXDevice& gfx) {
    if (!impl_->shadowService_)
        impl_->shadowService_ = std::make_unique<shadow::ShadowService>(&gfx);
    else
        impl_->shadowService_->SetDevice(&gfx);
    return *impl_->shadowService_;
}

gtao::GtaoService& RenderService::EnsureGtaoService(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
    if (!impl_->gtaoService_) {
        impl_->gtaoService_ = std::make_unique<gtao::GtaoService>();
        impl_->gtaoService_->Init(gfx, api);
    }
    return *impl_->gtaoService_;
}

#if WDX_ENABLE_M3
renderer::sc2::M3DeferredLightService& RenderService::EnsureM3DeferredLightService(gfx::IGFXDevice& gfx,
                                                                         gfx::GfxApi api) {
    if (!impl_->m3DeferredLightService_) {
        impl_->m3DeferredLightService_ = std::make_unique<renderer::sc2::M3DeferredLightService>();
        impl_->m3DeferredLightService_->Init(gfx, api);
    }
    return *impl_->m3DeferredLightService_;
}
#endif

dof::DofService& RenderService::EnsureDofService(gfx::IGFXDevice& gfx, gfx::GfxApi api,
                                                 bls::BlsShaderCache& cache,
                                                 gfx::BufferHandle spriteVb) {
    if (!impl_->dofService_) {
        impl_->dofService_ = std::make_unique<dof::DofService>();
        impl_->dofService_->Init(gfx, api, cache, spriteVb);
    }
    return *impl_->dofService_;
}

refraction::RefractionService& RenderService::EnsureRefractionService(gfx::IGFXDevice& gfx,
                                                                     gfx::GfxApi api) {
    if (!impl_->refractionService_) {
        impl_->refractionService_ = std::make_unique<refraction::RefractionService>();
        impl_->refractionService_->Init(gfx, api);
    }
    return *impl_->refractionService_;
}

distortion::DistortionService& RenderService::EnsureDistortionService(gfx::IGFXDevice& gfx,
                                                                     gfx::GfxApi api) {
    if (!impl_->distortionService_) {
        impl_->distortionService_ = std::make_unique<distortion::DistortionService>();
        impl_->distortionService_->Init(gfx, api);
    }
    return *impl_->distortionService_;
}

post_process::PostProcessService& RenderService::EnsurePostProcessService(
    gfx::IGFXDevice& gfx, gfx::GfxApi api, bls::BlsShaderCache& cache,
    gfx::BufferHandle spriteVb) {
    if (!impl_->postProcessService_) {
        impl_->postProcessService_ = std::make_unique<post_process::PostProcessService>();
        impl_->postProcessService_->Init(gfx, api, cache, spriteVb);
    }
    return *impl_->postProcessService_;
}

dear_imgui::ImGuiRenderer* RenderService::ImGui() {
#if WDX_ENABLE_IMGUI
    return impl_->imgui_.get();
#else
    return nullptr;
#endif
}

const dear_imgui::ImGuiRenderer* RenderService::ImGui() const {
#if WDX_ENABLE_IMGUI
    return impl_->imgui_.get();
#else
    return nullptr;
#endif
}

void RenderService::EnsureImGui(gfx::IGFXDevice& gfx, bls::BlsShaderCache& shaderCache,
                                gfx::Format rtvFormat, gfx::Format dsvFormat) {
#if WDX_ENABLE_IMGUI
    if (!impl_->imgui_) {
        impl_->imgui_ =
            std::make_unique<dear_imgui::ImGuiRenderer>(gfx, shaderCache, rtvFormat, dsvFormat);
    }
#else
    (void)gfx;
    (void)shaderCache;
    (void)rtvFormat;
    (void)dsvFormat;
#endif
}

void RenderService::ShutdownImGui() {
#if WDX_ENABLE_IMGUI
    impl_->imgui_.reset();
#endif
}

void RenderService::SwapSoundEmitter(std::unique_ptr<ISoundEmitter> emitter) {
    const f32 carry = impl_->soundEmitter_ ? impl_->soundEmitter_->GetVolume() : 1.0f;
    impl_->soundEmitter_ = emitter ? std::move(emitter) : MakeNullSoundEmitter();
    impl_->soundEmitter_->SetVolume(carry);
}

void RenderService::PumpAssetsViaProvider() {
#ifndef __EMSCRIPTEN__
    if (!impl_->assets_ || !impl_->activeScene_) return;
    // The need being served reads through its own scene's; set per need below.
    io::IContentProvider* provider = Scene().ActiveContentProvider();
    if (!provider) return;
    const SceneId pumping = impl_->activeSceneId_;

    // ReadFile via the provider, with a fallback for corn-fx-style
    // paths that bake a mod-name prefix into the path (e.g.
    // "_hd.w3mod/Textures/FX/Flare/HeroGlow_BW.tif"). The desktop
    // CASC path resolver doesn't flip those into TVFS-chain form, so
    // we strip the prefix and retry — same logic LoadCornEffectsTexture
    // used to carry. AssetManager normalises to lowercase + forward
    // slashes before storing, so we only need to check the lowercase
    // forms here.
    auto readWithModPrefixFallback =
        [&provider](std::string_view path,
                    std::vector<u8>& outBytes,
                    std::string& outExt) -> bool {
        std::string p(path);
        std::string ext;
        if (auto bytes = provider->ReadFile(p, &ext); bytes && !bytes->empty()) {
            outBytes = std::move(*bytes);
            outExt   = std::move(ext);
            return true;
        }
        // Try stripping a known mod-name prefix. Order matches the
        // CASC TVFS stack, newest overlay first. `_de.w3mod/` joined the list
        // in 3.0.0, where it carries 1,232 of the install's 2,165 .pkb files
        // — without it every Definitive effect resolved its textures by
        // accident or not at all.
        static constexpr std::string_view kModPrefixes[] = {
            "_de.w3mod/",
            "_hd.w3mod/",
            "_deprecated.w3mod/",
        };
        for (auto prefix : kModPrefixes) {
            if (p.size() > prefix.size() &&
                std::string_view(p).substr(0, prefix.size()) == prefix) {
                std::string stripped = p.substr(prefix.size());
                ext.clear();
                if (auto bytes = provider->ReadFile(stripped, &ext);
                    bytes && !bytes->empty()) {
                    outBytes = std::move(*bytes);
                    outExt   = std::move(ext);
                    return true;
                }
            }
        }
        return false;
    };

    // Particle assets often reference .pkb but ship as .pkfx (or vice
    // versa) — try both extensions before giving up.
    auto readParticleWithAltExt =
        [&](std::string_view origPath, std::vector<u8>& outBytes,
            std::string& outExt) -> bool {
        if (readWithModPrefixFallback(origPath, outBytes, outExt))
            return true;
        // Swap to the other extension (if any) and retry.
        std::string p(origPath);
        auto dot = p.find_last_of('.');
        if (dot == std::string::npos)
            return false;
        std::string altExt = (p.substr(dot) == ".pkb") ? ".pkfx" : ".pkb";
        std::string alt = p.substr(0, dot) + altExt;
        if (readWithModPrefixFallback(alt, outBytes, outExt)) {
            if (outExt.empty()) outExt = altExt;
            return true;
        }
        return false;
    };

    impl_->assets_->DrainNeedsEx([&](const assets::AssetManager::NeedInfo& need) {
        const assets::AssetKind kind = need.kind;
        const assets::AssetSubKind subKind = need.subKind;
        const ContentRef& ref = need.ref;
        // Serve it as the scene that acquired it, under the tier it read
        // through: the pump drains EVERY scene's needs from whichever scene is
        // active, and what a `.pkb` names is queued by the commit that ends
        // its own scene's pump, so the next scene always drains it (a
        // preview's effect textures, left white by the main view's pump).
        // Activating the owner hands the read its provider and a child-model
        // build its template cache; a scene since destroyed leaves its needs
        // to the pumping one.
        const SceneId owner = impl_->scenes_.count(need.scope) ? need.scope : pumping;
        if (owner != impl_->activeSceneId_)
            SetActiveScene(owner);
        provider = Scene().ActiveContentProvider();
        if (!provider)
            return;
        // Back to its scene's own tier when the read is done, whichever way
        // the read leaves: the next activation may be a frame away.
        struct OwnTier {
            RenderService& rs;
            io::IContentProvider* provider;
            ~OwnTier() { provider->SetArtTier(rs.EffectiveArtTier()); }
        } ownTier{*this, provider};
        if (provider->ArtTier() != need.tier)
            provider->SetArtTier(need.tier);
        std::vector<u8> bytes;
        std::string ext;
        bool read = false;
        if (ref.IsFileId()) {
            // A fileDataID resolves in the root manifest or not at all —
            // none of the fallbacks below mean anything for one. There is
            // no mod prefix to strip and no extension to swap, because
            // there is no name.
            auto data = provider->ReadFile(ref, &ext);
            read = data && !data->empty();
            if (read)
                bytes = std::move(*data);
        } else if (kind == assets::AssetKind::Texture) {
            read = readWithModPrefixFallback(ref.path, bytes, ext);
#if WDX_ENABLE_D4
            // A Diablo IV `.tex` only describes the texture: its mips are in
            // two more files, read here, where the provider may be asked.
            if (read && io::D4IsCascPath(ref.path) && io::D4IsMetaTexture(bytes)) {
                if (auto bundle = io::D4ReadTexture(*provider, ref.path, bytes))
                    bytes = std::move(*bundle);
            }
#endif
#if WDX_ENABLE_OVERWATCH
            // Overwatch's large mips are in files of their own as well.
            if (read && io::OwIsTexturePath(ref.path)) {
                if (auto bundle = io::OwReadTexture(*provider, ref.path, bytes))
                    bytes = std::move(*bundle);
            }
#endif
        } else if (kind == assets::AssetKind::Effect) {
            read = readParticleWithAltExt(ref.path, bytes, ext);
        } else if (kind == assets::AssetKind::Model) {
            // MDX child reads ride the same content-provider path the
            // top-level SpawnUnit uses — alt-extension synonyms (.mdx
            // ↔ .mdl) are already handled inside FileContentProvider.
            read = readWithModPrefixFallback(ref.path, bytes, ext);
        } else {
            return;
        }
        // A miss is remembered, so a host can tell "not found" from "not
        // asked for yet" (EffectView::AssetState).
        if (!read || !impl_->assets_->ApplyPreparedFor(kind, subKind, ref, need.tier,
                                                        std::span<const u8>(bytes.data(), bytes.size()), ext))
            impl_->assets_->MarkMissing(kind, subKind, ref, need.tier);
    });
    // Back to the scene this pump was called under; the activation re-imposes
    // its tier, so reads outside the pump see the state SetActiveScene armed.
    SetActiveScene(pumping);
    impl_->assets_->CommitPrepared();
#endif
}

} // namespace whiteout::flakes::renderer
