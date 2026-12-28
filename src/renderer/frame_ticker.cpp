// ============================================================================
// FrameTicker — per-frame scene-update orchestration.
//
// Drives one frame's worth of scene updates: attachment loading, animation
// evaluation, particle / ribbon simulation, bone-palette CB writes.
// Uses only the public RenderService accessors.
// ============================================================================

#include "frame_ticker.h"
#include "perf_zone.h"

#include "../io/mdx_model_adapter.h"
#include "animation/actor_eval_context.h"
#include "assets/asset_manager.h"
#include "assets/replaceable_texture_manager.h"
#include "bls/bls_cb_layout.h"
#include "bls/bls_draw_helpers.h"
#include "bls/scoped_cb.h"
#include "core/render_profile.h"
#include "model/model_instance.h"
#include "model/model_template.h"
#include "profiles/sc2_heroes/sc2_native_stage.h"
#include "render_service.h"
#include "render_service_impl.h"
#if WDX_ENABLE_M3
#include "model/model_loader.h"
#include "profiles/sc2_heroes/sc2_light_rig.h"
#include "profiles/sc2_heroes/sc2_model_catalog.h"
#endif
#if WDX_ENABLE_M2
#include "model/model_loader.h"
#include "../io/m2/m2_model_adapter.h"
#include "profiles/wow/m2_lod.h"
#include "profiles/wow/wmo_cull.h"
#include "profiles/wow/wmo_lights.h"
#include "profiles/wow/wow_ground_align.h"
#include "profiles/wow/wow_wind.h"
#if WDX_HAS_PHYSICS
#include "profiles/wow/wow_physics.h"
#endif
#endif
#include "renderer/particle/base/child_model_emitter.h"
#include "renderer/particle/base/model_particle_emitter.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/base/rnd_seed.h"
#include "renderer/particle/d3/d3_emitter.h"
#if WDX_ENABLE_D4
#include "../io/d4/d4_model_adapter.h"
#include "effects/d4_actor_effects.h"
#endif

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace whiteout::flakes::renderer {

using namespace ::whiteout::flakes::renderer::model;
using namespace ::whiteout::flakes::renderer::animation;
using namespace ::whiteout::flakes::renderer::effects;
using namespace ::whiteout::flakes::renderer::debug;
using namespace ::whiteout::flakes::renderer::bls;
using namespace ::whiteout::flakes::renderer::shadow;

#if WDX_ENABLE_M2
namespace {

// The cloud layers' textures, held as asset slots.
class CloudTextures final : public profiles::wow::WowCloudTextures {
public:
    explicit CloudTextures(assets::AssetManager& assets) : assets_(assets) {}
    profiles::wow::WowCloudTexture Acquire(u32 fileId) override {
        if (fileId == 0)
            return {};
        const auto claim = std::make_shared<assets::AssetClaim>(
            assets_.Acquire(assets::AssetKind::Texture, assets::kSoleSubKind, ContentRef::FromFileId(fileId)));
        return {claim->Slot(), claim};
    }
    bool Loaded(u32 texture) const override {
        return assets_.Loaded(texture);
    }

private:
    assets::AssetManager& assets_;
};

} // namespace

void UpdateWowLod(Actor& actor, const Vector3f& eye, f32 cameraFactor,
                  const std::function<const Actor*(u32)>& find) {
    actor.autoLod = -1;
    actor.requestedLod = 0;
    const auto* m2 = dynamic_cast<const io::M2ModelAdapter*>(actor.animation.Source().get());
    if (!m2 || m2->Lod().levels <= 1)
        return;
    const io::M2ModelAdapter::LodInfo& info = m2->Lod();
    const u32 maxLod = info.levels - 1;
    // LDV1 flag 1: an attached model takes the model it rides.
    const bool attached = actor.role == ActorRole::Attachment || actor.role == ActorRole::Skinned;
    if ((info.flags & 1) && attached) {
        if (const Actor* parent = find(actor.parent)) {
            actor.requestedLod = parent->requestedLod;
            actor.autoLod = static_cast<i32>(
                profiles::wow::M2CurrentLod(static_cast<u32>(parent->requestedLod), 0, maxLod));
            return;
        }
    }
    // In yards: the renderer's unit scale divided back out.
    const Matrix44f& w = actor.ScaledWorldTransform();
    const f32 unit = actor.worldScale > 0.0f ? actor.worldScale : 1.0f;
    const Vector3f c = whiteout::transform_point(info.center, w);
    const Vector3f d{(c.x - eye.x) / unit, (c.y - eye.y) / unit, (c.z - eye.z) / unit};
    profiles::wow::M2LodInputs in;
    in.flags = info.flags;
    in.lodDistance = info.lodDistance;
    in.lambda = info.lambda;
    in.radius = info.radius;
    in.distance = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    in.scale = std::sqrt(w.data[0][0] * w.data[0][0] + w.data[0][1] * w.data[0][1] +
                         w.data[0][2] * w.data[0][2]) /
               unit;
    in.cameraFactor = cameraFactor;
    const u32 requested = profiles::wow::M2RequestedLod(in);
    actor.requestedLod = static_cast<i32>(requested);
    // The unit floor (CreatureDisplayInfo field 23) has no viewer source: 0.
    actor.autoLod = static_cast<i32>(profiles::wow::M2CurrentLod(requested, 0, maxLod));
}

void UpdateWowRenderState(Actor& actor, const std::function<const Actor*(u32)>& find) {
    const bool attached = actor.role == ActorRole::Attachment || actor.role == ActorRole::Skinned;
    const Actor* parent = attached ? find(actor.parent) : nullptr;
    const auto& source = actor.animation.Source();
    actor.renderState = FoldModelRenderState(actor.modelState,
                                             parent ? &parent->renderState : nullptr,
                                             source && source->KeepsOwnRenderState());
}

void ApplyWowRenderStateToEffects(FrameState& fs, const ModelRenderState& state) {
    const f32 k = state.alpha * state.fade;
    if (k == 1.0f)
        return;
    for (auto& p : fs.particleStates)
        p.modelAlpha *= k;
    for (auto& r : fs.ribbonStates)
        r.alpha *= k;
    // `0x1418CD865`: both of a light's colours, diffuse and ambient.
    for (auto& l : fs.lights) {
        l.diffuse = {l.diffuse.x * k, l.diffuse.y * k, l.diffuse.z * k};
        l.dirIntensity *= k;
        l.ambIntensity *= k;
    }
}

// The scene's ground stands in for terrain, and a unit standing on it is
// grounded. In the model's own units, as the ground snap queries it.
void UpdateWowGroundTilt(Actor& actor, const ClipRef& clip, const ActorEvalContext& ctx,
                         const io::wow::AnimationDataTable& animationData) {
    actor.groundTilted = false;
    const auto& source = actor.animation.Source();
    GroundAlignInfo info;
    if (!source || actor.restPose || !source->GroundAlignment(clip, info))
        return;
    const Matrix44f& w = actor.worldTransform;
    const f32 unit = actor.worldScale > 0.0f ? actor.worldScale : 1.0f;
    const Vector3f pos{w.data[3][0] / unit, w.data[3][1] / unit, w.data[3][2] / unit};

    // The movement ground normal: the query answers heights, so two tangents a
    // yard apart stand in for the collision facets under the unit.
    Vector3f target{0.0f, 0.0f, 1.0f};
    constexpr f32 kReach = 1000.0f;
    f32 z0 = 0.0f, zx = 0.0f, zy = 0.0f;
    if (ctx.queryGround && ctx.queryGround(pos, kReach, kReach, z0) &&
        ctx.queryGround({pos.x + 1.0f, pos.y, pos.z}, kReach, kReach, zx) &&
        ctx.queryGround({pos.x, pos.y + 1.0f, pos.z}, kReach, kReach, zy)) {
        const Vector3f n{z0 - zx, z0 - zy, 1.0f};
        const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        target = {n.x / len, n.y / len, n.z / len};
    }
    actor.groundNormal = profiles::wow::WowBlendGroundNormal(
        actor.groundNormal, target, static_cast<f32>(ctx.frameDtMs) * 0.001f);

    const u32 v = animationData.Loaded() && animationData.ForcesGroundAlignment(info.animationId)
                      ? 3u
                      : info.globalBits;
    const f32 ramp = profiles::wow::WowGroundRampWeight(
        info.sequenceBits, static_cast<f32>(clip.timeMs), clip.speed, info.durationMs);
    // On level ground, or with nothing asking for alignment, the frame is the
    // identity; skipping it keeps the transform's bits.
    const Vector3f& n = actor.groundNormal;
    const bool level = n.x == 0.0f && n.y == 0.0f && n.z == 1.0f;
    if (level || ((v & 1u) == 0 && !(ramp > 0.0f)))
        return;
    const f32 facing = std::atan2(w.data[0][1], w.data[0][0]);
    actor.groundTilt = profiles::wow::WowGroundTilt(facing, n, v, ramp);
    actor.groundTilted = true;
}
#endif

void FrameTicker::Tick(f32 dt) {
    Tick(rs_.DefaultScene(), dt);
}

void FrameTicker::Tick(SceneManager& scene, f32 dt) {
    Tick(scene, dt, TickOptions{});
}

void FrameTicker::Tick(SceneManager& scene, f32 dt, const TickOptions& options) {
    WDX_CPU_ZONE("FrameTicker::Tick");
    options_ = options;
    struct ResetOptions {
        TickOptions* options;
        ~ResetOptions() { *options = TickOptions{}; }
    } resetOptions{&options_};
    // Publish the scene being ticked so Scene()/Particles()/CornEffects()/Spn()
    // and MakeActorEvalContext() resolve to it, then restore the default scene.
    rs_.SetActiveScene(scene);
    struct Restore {
        RenderService* rs;
        ~Restore() { rs->SetActiveScene(rs->DefaultSceneId()); }
    } restore{&rs_};

    // The scene owns the transport, and this is the half of the frame that
    // drives the effect simulations. Scaling dt here is what makes a pause
    // reach particles, PE1, ribbons and corn-fx — SceneManager::Update only
    // covers the animation clocks. Reading it from the scene rather than
    // taking a parameter keeps the two halves from disagreeing when a host
    // drives them separately, which is the normal arrangement.
    const f32 sdt = scene.EffectiveDt(dt);
    {
        // Pump the AssetManager's render-thread half: drains the
        // prepared queue (CPU-decoded texture / particle / child-MDX
        // bytes), creates GPU textures, and swaps slot payloads. Runs
        // at the top of Tick so freshly-applied assets land before the
        // per-frame replaceables / attachment / PE1 work reads them.
        WDX_CPU_ZONE("Assets.Commit");
        rs_.Assets().CommitPrepared();
    }
    {
        WDX_CPU_ZONE("RebakeDirtyActors");
        rs_.Replaceables().RebakeDirtyActors();
    }
    {
        WDX_CPU_ZONE("UpdateAttachments");
        UpdateAttachments();
    }
#if WDX_ENABLE_M2
    {
        // The zone's wind for bone-wind models: the host's `WindSettings` row,
        // walked as 12.1's MapWind walks it, on the scene's (pausable) clock.
        auto& wind = scene.WowWind();
        const u32 row = rs_.Settings().WowWindSettingsId();
        if (wind.RowId() != row) {
            const io::wow::WindSettingsRow* found = rs_.Loader().WowWindSettings().Find(row);
            wind.SetRow(found ? std::optional<io::wow::WindSettingsRow>(*found) : std::nullopt);
        }
        wind.Advance(sdt);
        windDtMs_ = static_cast<i32>(sdt * 1000.0f);
        // The detail doodads' sway: speed 1, 12.1's floor without a wind target.
        auto& phase = scene.WowZoneState().detailWindPhase;
        phase = std::fmod(static_cast<f32>(windDtMs_) * 1.0f * 0.001f + phase, 31.415928f);
        scene.WowZoneState().viewCullClock += dt;

        // The WMO the eye stands in: its fog joins the zone's below.
        scene.SetWowCameraWmo(profiles::wow::LocateWowCamera(
            scene.Actors().All(), rs_.Pipeline().FrameCamera().GetSource(),
            rs_.Pipeline().ActiveProfile().WorldScale()));
        // Each WMO group's level for the eye.
        profiles::wow::StepWmoLod(scene.Actors().All(), rs_.Pipeline().FrameCamera().GetSource(),
                                  scene.WowCameraWmo());
        // The WMOs' lights the eye keeps this frame.
        profiles::wow::StepWmoLights(scene.Actors().All(), rs_.Pipeline().FrameCamera().GetSource(),
                                     rs_.Pipeline().ActiveProfile().WorldScale(), sdt,
                                     static_cast<u32>(std::max(scene.GetAnimationTime(), 0)));
        // What the eye sees of each WMO, before anything animates: 12.1 animates
        // only the doodads its cull links (RE_M2_OFFSCREEN_ANIMATE.md). Each
        // viewport culls again for what it draws.
        {
            const f32 height = static_cast<f32>(rs_.Pipeline().Height());
            const f32 aspect = height > 0.0f ? static_cast<f32>(rs_.Pipeline().Width()) / height : 1.0f;
            profiles::wow::CullWmoViews(scene.Actors().All(), rs_.Pipeline().FrameCamera(), aspect,
                                        rs_.Pipeline().ActiveProfile().WorldScale(), scene.WowCameraWmo(),
                                        static_cast<u32>(scene.WowZoneState().viewCullClock * 1000.0));
        }

        // The zone's light where the host places the models, at its time of day.
        const auto& tables = rs_.Loader().WowLightTables();
        const f32 tod = static_cast<f32>(rs_.Settings().WowTimeOfDayMinutes()) / 1440.0f;
        const RenderSettings::WowZonePlace& place = rs_.Settings().GetWowZonePlace();
        const RenderSettings::WowPlayerState& player = rs_.Settings().GetWowPlayerState();
        const profiles::wow::WowZoneConditions conditions{
            player.ghost,      player.weather,     player.weatherIntensity, player.underwater,
            player.liquidType, player.liquidDepth, player.areaId};
        // Its chases run on the scene's clock, as the client's run on its own.
        auto& state = scene.WowZoneState();
        profiles::wow::WowZoneLight light =
            tables.Loaded() ? profiles::wow::EvaluateWowZoneLightAt(tables, place.mapId, {place.x, place.y, place.z},
                                                                    conditions, tod, &state, sdt)
                            : profiles::wow::WowZoneLightWithoutData(tod);
        // The sun's in-scatter, by its visibility from the pipeline's query, which
        // a light without a sun holds at 0. Under water the record has none.
        state.sunVisibility = profiles::wow::WowStepSunVisibility(
            state.sunVisibility, light.sunVisible ? state.sunVisibilityRaw : 0.0f, sdt);
        light.sunInScatter =
            player.underwater ? 0.0f : profiles::wow::WowSunInScatter(light, state.sunVisibility);
        // The camera WMO's fog, into the interior record and the zone's.
        profiles::wow::MergeWmoFog(light, profiles::wow::WmoFogViewOf(scene.WowCameraWmo()),
                                   profiles::wow::kWowFarClip, player.underwater, player.liquidType,
                                   tables.FindLiquidType(player.liquidType),
                                   tables.KeepsUnderwaterFogDensity(place.mapId), place.mapId, state);
        if (!rs_.Settings().WowZoneFog()) {
            light.hasFog = false;
            light.fogLayerCount = 0;
        }
        scene.SetWowZoneLight(light);
        // Its cloud layers, made where the camera stands in the game's yards.
        const f32 k = rs_.Pipeline().ActiveProfile().WorldScale();
        const Vector3f eye = rs_.Pipeline().FrameCamera().GetSource();
        CloudTextures clouds(rs_.Assets());
        profiles::wow::WowStepCloudLayers(scene.WowZoneState(), scene.WowZoneLight().worldShadows,
                                          {place.x + eye.x / k, place.y + eye.y / k}, sdt, &clouds);
    }
#endif
    {
        WDX_CPU_ZONE("EvaluateActorTree");
        EvaluateActorTree(dt);
    }
    GatherSceneEvents(scene);
#if WDX_ENABLE_M2
    {
        WDX_CPU_ZONE("WowPhysics");
        StepWowPhysics(dt);
    }
#endif
#if WDX_ENABLE_D3
    {
        WDX_CPU_ZONE("DriveD3Attachments");
        DriveD3Attachments();
    }
#endif
#if WDX_ENABLE_D4
    {
        WDX_CPU_ZONE("DriveD4EffectActors");
        DriveD4EffectActors();
    }
#endif
    {
        WDX_CPU_ZONE("UpdateAnimation");
        UpdateAnimation();
    }
    {
        WDX_CPU_ZONE("UpdateParticles");
        UpdateParticles(sdt);
    }
    {
        // Billboards and child models are simulated together in
        // UpdateParticles; this turns the child-model half's output into
        // actors. Separate only because actor lifetime is not the particle
        // service's business.
        WDX_CPU_ZONE("DriveChildModels");
        DriveChildModels();
    }
    {
        WDX_CPU_ZONE("UpdateRibbons");
        UpdateRibbons(sdt);
    }
    // Deliberately NOT SetPaused(): the emitter's paused flag feeds
    // ShouldBeSpawning, and an effect going inactive triggers cornflakes'
    // own reset-and-reinitialise, which respawns the effect from frame
    // zero — the opposite of holding it still. A zero dt freezes the sim
    // while leaving the emitter active, so the particles stay exactly
    // where they were and keep drawing.
}

void FrameTicker::UpdateAttachments() {
    // Sorted, not just snapshotted. SpawnChild takes its handle from
    // AllocActorId(), so walking in map order made *which child gets which
    // handle* a function of container iteration order. Sorting inside
    // BuildDrawLists cannot repair that — the sort key would itself be
    // unstable. With this, a child's handle is a function of the parent handle
    // and the slot index.
    std::vector<u32> handles;
    handles.reserve(rs_.Scene().Actors().All().size());
    for (auto& [h, mi] : rs_.Scene().Actors().All())
        handles.push_back(h);
    std::sort(handles.begin(), handles.end());

    for (u32 h : handles) {
        auto* mi = rs_.Scene().Actors().Find(h);
        if (!mi)
            continue;

        for (i32 si = 0; si < (i32)mi->attachmentSlots.size(); ++si) {
            auto& slot = mi->attachmentSlots[si];
            if (slot.loaded || slot.config.modelPath.empty())
                continue;

            // Acquire the AssetManager slot on first visit (later
            // frames reuse it). The slot's payload is null until the host
            // pump finishes the fetch + parse; skip this frame in that case.
            if (!slot.asset)
                slot.asset = rs_.Assets().Acquire(assets::AssetKind::Model, assets::kSoleSubKind,
                                                  slot.config.modelPath);
            auto tmpl = rs_.Assets().ChildModelOf(slot.asset.Slot());
            if (!tmpl)
                continue;

            auto* child = rs_.Loader().SpawnChild(*mi, ActorRole::Attachment, tmpl);
            if (!child)
                continue;
            child->spawnSlotIndex = si;
            auto seqs = tmpl->adapter->GetSequences();
            if (!seqs.empty()) {
                // See ApplyAttachmentStates: same unseeded-rand() bug, and this
                // one fires for *any* model with attachments, on the very first
                // frame. Keyed on (parent, slot) so it is a function of the
                // scene rather than of global RNG state.
                const u32 pick = particle::MixSeed(mi->handle, (u32)si);
                child->animation.SetActiveSequenceIndex((i32)(pick % (u32)seqs.size()));
            }

            slot.loaded = true;
            slot.childModelHandle = child->handle;
        }
    }
}

#if WDX_ENABLE_D3
void FrameTicker::DriveD3Attachments() {
    // Sorted for the reason UpdateAttachments is: SpawnChildFromSource takes
    // its handle from AllocActorId, so walking in map order would make which
    // child gets which handle a function of container iteration.
    std::vector<u32> handles;
    handles.reserve(rs_.Scene().Actors().All().size());
    for (auto& [h, mi] : rs_.Scene().Actors().All())
        if (!mi->d3Attachments.Empty())
            handles.push_back(h);
    if (handles.empty())
        return;
    std::sort(handles.begin(), handles.end());

    const i32 clock = rs_.Scene().GetAnimationTime();
    for (u32 h : handles) {
        auto* mi = rs_.Scene().Actors().Find(h);
        if (!mi)
            continue;
        // The sequence the actor just left takes its effects with it. Drained
        // ahead of the new sequence's spawns so a clip that re-enters and
        // re-fires the same attachment gets a fresh actor rather than racing
        // its own corpse.
        // Load-time stops come due on the scene clock, and so do the type-25
        // actors' lifetimes.
        mi->d3Attachments.TickClock(*mi, clock, &rs_.Particles());
        for (u32 dead : mi->d3Attachments.TakeExpired())
            rs_.Loader().DestroyActor(dead);

        for (const auto& p : mi->d3Attachments.TakePending()) {
            Actor* parent = p.parent ? rs_.Scene().Actors().Find(p.parent) : mi;
            if (!parent)
                continue;
            if (p.existing != 0) {
                // Already spawned once by this attachment. The engine would
                // make a second ACD; a looping viewer would then grow one per
                // lap, so the standing child is replayed from its own frame
                // zero instead — ApplyAttachmentStates' rule, for the reason
                // it gives.
                if (auto* child = rs_.Scene().Actors().Find(p.existing)) {
                    // A child's clock is its top-level ancestor's, as at its
                    // first spawn — not the scene's, which an in-tab reload
                    // leaves running ahead of the new actor's.
                    child->animation.SetBirthTimeMs(
                        model::AncestorActorTimeMs(*parent, rs_.Scene().Actors()));
                    child->d3Attachments.Rewind();
                    child->parentVisibility = 1.0f;
                    // A detached child fires again where the hardpoint is now.
                    if (p.detached)
                        child->worldTransform = model::BoneRidingTransform(
                            *parent, parent->render.skinning.NodeMatrices(), *child);
                    mi->d3Attachments.NoteTimedChild(
                        p.existing, clock, p.lifeSeconds,
                        p.lifeSeconds > 0.0f ? rs_.Loader().D3ActorFadeSeconds(p.snoActor) : 0.0f);
                }
                continue;
            }
            Actor* child = rs_.Loader().SpawnD3ChildActor(*parent, p.snoActor, p.bone, p.offset,
                                                          p.detached, p.scale, p.animTag);
            mi->d3Attachments.NoteChildSpawned(p.sequence, p.entry, child ? child->handle : 0);
            if (child && p.lifeSeconds > 0.0f)
                mi->d3Attachments.NoteTimedChild(child->handle, clock, p.lifeSeconds,
                                                 rs_.Loader().D3ActorFadeSeconds(p.snoActor));
        }
    }
}
#endif

#if WDX_ENABLE_D4
void FrameTicker::DriveD4EffectActors() {
    rs_.Loader().SpawnPendingD4Attachments();
    // Sorted, as DriveD3Attachments is: a child's handle is AllocActorId's.
    std::vector<u32> handles;
    for (auto& [h, mi] : rs_.Scene().Actors().All())
        if (mi->d4Effects)
            handles.push_back(h);
    std::sort(handles.begin(), handles.end());
    using Kind = effects::D4ActorEffects::ActorRequest::Kind;
    for (u32 h : handles) {
        Actor* owner = rs_.Scene().Actors().Find(h);
        if (!owner || !owner->d4Effects)
            continue;
        const std::shared_ptr<effects::D4ActorEffects> fx = owner->d4Effects;
        for (const effects::D4ActorEffects::ActorRequest& r : fx->TakeActorRequests()) {
            if (r.kind == Kind::Spawn) {
                owner = rs_.Scene().Actors().Find(h);
                Actor* child = owner ? rs_.Loader().SpawnD4EffectActor(*owner, r.snoId, r.lookHash, r.shaderMapState,
                                                                       r.node, r.offset, r.detached)
                                     : nullptr;
                const auto adapter = child ? rs_.Loader().D4AdapterOf(child->handle) : nullptr;
                fx->NoteActorSpawned(r.object, child ? child->handle : 0, adapter ? adapter->OutroSeconds() : 0.0f);
            } else if (r.kind == Kind::Detach) {
                if (Actor* child = rs_.Scene().Actors().Find(r.handle))
                    child->ridesParentBone = false;
            } else if (rs_.Scene().Actors().Find(r.handle)) {
                rs_.Loader().DestroyActor(r.handle);
            }
        }
    }
}
#endif

void FrameTicker::GatherSceneEvents(SceneManager& scene) {
    // The lowest handle that keys one decides, so the answer does not hang on
    // the actor map's order; the game has one light and one fade, the last set.
    const Actor* lit = nullptr;
    const Actor* faded = nullptr;
    const Actor* portrait = nullptr;
    for (const auto& [h, a] : scene.Actors().All()) {
        if (!a->sc2PortraitLight.empty() && !a->IsChild() && (!portrait || h < portrait->handle))
            portrait = a.get();
        if (!a->sc2LightTo.empty() && (!lit || h < lit->handle))
            lit = a.get();
        if (a->screenFade.w > 0.0f && (!faded || h < faded->handle))
            faded = a.get();
    }
    scene.SetScreenFade(faded ? faded->screenFade : Vector4f{0.0f, 0.0f, 0.0f, 0.0f});
#if WDX_ENABLE_M3
    std::shared_ptr<const profiles::sc2_heroes::Sc2LightRig> light;
    scene.SetSc2PortraitLight(portrait ? portrait->sc2PortraitLight : std::string{});
    // A light by id under the events' own: the host's pick of a portrait light
    // or of one that follows the time of day, or with none picked the portrait's.
    auto& rigs = rs_.Loader().Sc2LightRigs();
    std::string named;
    if (rs_.Settings().GetLightingMode() != LightingMode::Glue) {
        const std::string& pick = rs_.Settings().Sc2TilesetLight(rigs.Heroes());
        const auto& tilesets = rigs.Tilesets(rigs.Heroes());
        if (pick.empty())
            named = scene.Sc2PortraitLight();
        else if (rigs.Daily(pick) || (std::find(tilesets.begin(), tilesets.end(), pick) == tilesets.end() && !tilesets.empty()))
            named = pick;
    }
    if (const auto* terrain = rigs.Terrain(rs_.Settings().GetLightingMode() == LightingMode::Glue
                                               ? std::string_view{}
                                               : std::string_view(rs_.Settings().Sc2TilesetLight(rigs.Heroes()))))
        rs_.Replaceables().SetMapTextures(terrain->textures);
    if (lit || !named.empty()) {
        const profiles::sc2_heroes::Sc2EventData* data = rs_.Loader().Sc2Catalog().Events();
        const u32 minutes = rs_.Settings().Sc2TimeOfDayMinutes();
        const auto* own = rigs.EventRig(named, data, minutes);
        if (const auto* to = lit ? rigs.EventRig(lit->sc2LightTo, data, minutes) : nullptr) {
            const auto* from = rigs.EventRig(lit->sc2LightFrom, data, minutes);
            light = std::make_shared<const profiles::sc2_heroes::Sc2LightRig>(profiles::sc2_heroes::BlendSc2LightRigs(
                from ? *from : own ? *own : rigs.Rig(rs_.Settings()), *to, lit->sc2LightBlend));
        } else if (own) {
            light = std::make_shared<const profiles::sc2_heroes::Sc2LightRig>(*own);
        }
    }
    scene.SetSc2EventLight(std::move(light));
#endif
}

void FrameTicker::EvaluateActorTree(f32 dt) {
    ActorEvalContext ctx = rs_.MakeActorEvalContext();
    if (options_.silent)
        ctx.sound = nullptr;
    // The *unscaled* delta on purpose: a rate-limited IK goal and a turret's
    // slew are real-world motion, so a paused actor's feet still settle onto
    // the ground instead of freezing mid-step.
    ctx.frameDtMs = (dt > 0.0f) ? static_cast<i32>(dt * 1000.0f + 0.5f) : 0;

    // Walk every top-level actor (Unit + External). External actors are
    // evaluated by the host (Max plugin) directly, so we only RECURSE into
    // their children — we don't re-evaluate the External itself here. Unit
    // actors are evaluated normally. The top-level actor's actorTimeMs is
    // threaded down so Attachment/PE1 children pause when their ancestor
    // pauses (playbackSpeed=0).
    std::vector<u32> tops;
    tops.reserve(rs_.Scene().Actors().All().size());
    for (auto& [h, mi] : rs_.Scene().Actors().All()) {
        if (!mi->IsChild())
            tops.push_back(h);
    }
    // Same reason as UpdateAttachments: this walk reaches SpawnChild through
    // the PE1/SPN paths, so handle assignment must not follow map order.
    std::sort(tops.begin(), tops.end());

    // WoW vegetation's pushers: 12.1's unit character phantoms, which exist for
    // every unit at `physicsLevel` 2 and for the local player alone at 1. The
    // viewer has no player, so only at 2, every top-level `.m2` standing in for
    // a unit, with its velocity from the last frame.
    pushers_.clear();
    const bool units = rs_.Settings().WowPhysicsLevel() >= 2;
    for (u32 h : tops) {
        Actor* a = rs_.Scene().Actors().Find(h);
        if (!a || a->shadingModel != core::ShadingModelId::M2Combiners)
            continue;
        const Matrix44f& w = a->ScaledWorldTransform();
        const Vector3f at{w.data[3][0], w.data[3][1], w.data[3][2]};
        animation::VegetationPusher p{h, at, {0.0f, 0.0f, 0.0f}};
        if (a->hasLastOrigin && dt > 0.0f)
            p.velocity = {(at.x - a->lastOrigin.x) / dt, (at.y - a->lastOrigin.y) / dt,
                          (at.z - a->lastOrigin.z) / dt};
        a->lastOrigin = at;
        a->hasLastOrigin = true;
        if (units)
            pushers_.push_back(p);
    }
    ctx.pushers = pushers_;

    for (u32 h : tops) {
        if (auto* a = rs_.Scene().Actors().Find(h))
            EvaluateActorTreeRec(*a, ctx, a->cursor.actorTimeMs);
    }
}

#if WDX_ENABLE_M2
void FrameTicker::StepWowPhysics(f32 dt) {
#if WDX_HAS_PHYSICS
    auto* found = rs_.Scene().WowPhysics();
    if (!found)
        return;
    auto& world = *found;
    // The whole milliseconds the stages pre-stepped with.
    const f32 seconds =
        static_cast<f32>(dt > 0.0f ? static_cast<i32>(dt * 1000.0f + 0.5f) : 0) * 0.001f;

    // `physicsLevel` 2: a character capsule for every unit, the top-level `.m2`s standing in.
    std::vector<u32> ids;
    std::vector<Vector3f> origins;
    if (rs_.Settings().WowPhysicsLevel() >= 2) {
        for (auto& [h, a] : rs_.Scene().Actors().All()) {
            if (!a->IsChild() && a->shadingModel == core::ShadingModelId::M2Combiners)
                ids.push_back(h);
        }
        std::sort(ids.begin(), ids.end());
        for (u32 h : ids) {
            const Actor* a = rs_.Scene().Actors().Find(h);
            const Matrix44f& w = a->worldTransform;
            const f32 unit = a->worldScale > 0.0f ? a->worldScale : 1.0f;
            origins.push_back({w.data[3][0] / unit, w.data[3][1] / unit, w.data[3][2] / unit});
        }
    }
    world.SetUnits(ids, origins, seconds);
    world.Step(seconds);

    // `Physics_PostStepAll`: into the palette UpdateAnimation uploads next, and into the claims
    // the next evaluation keeps the bones on.
    for (auto& [h, a] : rs_.Scene().Actors().All()) {
        for (auto& stage : a->animation.PoseStages()) {
            auto* rig = dynamic_cast<profiles::wow::IWowRagdollStage*>(stage.get());
            if (!rig || !rig->WriteBack(a->render.skinning.MutableNodeMatrices()))
                continue;
            for (const auto& claim : rig->Claims()) {
                for (auto& o : a->stageOverrides) {
                    if (o.node == claim.node)
                        o.m = claim.transform;
                }
            }
        }
    }
#else
    (void)dt;
#endif
}
#endif

void FrameTicker::HideSubtreeRec(Actor& actor) {
    rs_.CornEffects().SetOwningAgentVisibilityForModel(actor.handle, false);
    for (u32 ch : actor.children) {
        auto* c = rs_.Scene().Actors().Find(ch);
        if (!c)
            continue;
        // Every driver that writes a child's parentVisibility lives in the
        // evaluation this subtree just skipped, so the hide has to be pushed
        // down by hand: a descendant would otherwise keep whatever it last
        // read — 1.0 for one spawned under an already-hidden parent — and draw
        // straight through its hidden owner. Only mattered once attachments
        // began nesting (ModelLoader::SpawnChild), because before that no
        // actor had a grandchild to leave behind.
        c->parentVisibility = 0.0f;
        HideSubtreeRec(*c);
    }
}

void FrameTicker::EvaluateActorTreeRec(Actor& actor, const ActorEvalContext& ctx,
                                       i32 ancestorClock,
                                       std::span<const Matrix44f> parentBones) {
    if (actor.IsChild() && actor.parentVisibility <= 0.02f) {
        // Hidden subtree: push the hide down to every descendant and tell
        // their corn fx emitters they're invisible so nothing keeps playing on
        // stale state. Other per-frame work (animation eval, particle sim,
        // ribbon sim) is already gated elsewhere on parentVisibility.
        HideSubtreeRec(actor);
        return;
    }
    // Neither seen nor casting (a profile's cull, such as a WMO's doodads):
    // `CM2Scene_Animate` 0x1418F43C0 runs only the models a cull linked this
    // frame, and the lights of the rest go out. Its clock is its ancestor's,
    // so it comes back posed where it would have been. Once posed: until then
    // no cull can find it drawable.
    if (actor.viewCulled && actor.shadowCulled &&
        (!actor.render.skinning.HasSkeleton() || actor.render.skinning.IsReady())) {
        actor.render.activeLights.clear();
        return;
    }

    // Hoisted out of the block below so the recursion can hand it down: a
    // Skinned child is posed from these, and they are the only copy.
    FrameState fs;
    if (actor.role != ActorRole::External && actor.animation.HasSource()) {
        ActorPose pose = PoseRequestAt(actor, 0, ctx, ancestorClock);
        const ClipRef& clip = pose.primary;
        PoseRequest& req = pose.request;
#if WDX_ENABLE_M2
        // Before the world is read: the client sets the display transform
        // before it animates.
        UpdateWowGroundTilt(actor, clip, ctx, rs_.Loader().WowAnimationData());
        // The animation a child's `.phys` PHAO list reads off its owner.
        {
            GroundAlignInfo played;
            const auto& source = actor.animation.Source();
            actor.wowAnimationId.reset();
            if (source && !actor.restPose && source->GroundAlignment(clip, played))
                actor.wowAnimationId = played.animationId;
        }
        // The render state and the LOD, parent first: the parent was evaluated
        // before us. The viewer is a world scene, the only kind that picks LODs.
        const auto findActor = [this](u32 h) -> const Actor* { return rs_.Scene().Actors().Find(h); };
        UpdateWowRenderState(actor, findActor);
        {
            const f32 height = static_cast<f32>(rs_.Pipeline().Height());
            const f32 aspect = height > 0.0f ? static_cast<f32>(rs_.Pipeline().Width()) / height : 1.0f;
            UpdateWowLod(actor, ctx.camPos,
                         profiles::wow::M2LodCameraFactor(
                             rs_.Pipeline().FrameCamera().VerticalFovAt(aspect), height),
                         findActor);
        }
        // The tilt moved the world and the LOD may have changed: as they are now.
        req.world = actor.ScaledWorldTransform();
        req.lod = (std::max)(actor.autoLod, 0);
        req.requestedLod = actor.requestedLod;
#endif
#if WDX_ENABLE_M2
        // Bone wind. The viewer's scene stands in for 12.1's world, the one scene
        // with a wind hook; distances and scale are in the model's own units.
        {
            const Matrix44f& w = actor.worldTransform;
            const f32 unit = actor.worldScale > 0.0f ? actor.worldScale : 1.0f;
            const Vector3f toCamera{ctx.camPos.x - w.data[3][0], ctx.camPos.y - w.data[3][1],
                                    ctx.camPos.z - w.data[3][2]};
            const f32 xAxis = std::sqrt(w.data[0][0] * w.data[0][0] + w.data[0][1] * w.data[0][1] +
                                        w.data[0][2] * w.data[0][2]);
            req.wind.active = true;
            req.wind.falloff = profiles::wow::WowWindFalloff(toCamera.length() / unit);
            req.wind.scale = profiles::wow::WowWindScale(xAxis);
            req.wind.speed = rs_.Scene().WowWind().Speed();
            req.wind.dtMs = windDtMs_;
            req.wind.phase = actor.windPhase;
        }
        // Ground snap: 12.1's collision trace, with the scene's ground (the grid)
        // standing in for terrain.
        req.groundSnap.ground = ctx.queryGround ? &ctx.queryGround : nullptr;
        req.groundSnap.worldScale = actor.worldScale > 0.0f ? actor.worldScale : 1.0f;
        req.groundSnap.offsets = &actor.groundSnap;
        req.groundSnap.latched = &actor.groundSnapLatched;
        req.groundSnap.pad = &actor.projectionPad;
#endif

        // A Skinned child does not pose itself: it rides the parent's rig, so
        // every bone the pairing names arrives already in the parent's model
        // space and the sampler is told to leave it alone. Bones the pairing
        // left at -1 still sample and compose normally.
        // Last frame's stage claims, if any. Merged with the Skinned-child
        // overrides rather than replacing them: a claimed bone and a ridden
        // bone are different sources of the same instruction, and a model can
        // in principle have both.
        std::vector<NodeOverride> ridden = actor.stageOverrides;
        ridden.insert(ridden.end(), actor.hostOverrides.begin(), actor.hostOverrides.end());
        if (actor.role == ActorRole::Skinned && !parentBones.empty()) {
            ridden.reserve(actor.skinnedParentBone.size());
            for (usize i = 0; i < actor.skinnedParentBone.size(); ++i) {
                const i32 from = actor.skinnedParentBone[i];
                if (from < 0 || static_cast<usize>(from) >= parentBones.size())
                    continue;
                ridden.push_back({static_cast<i32>(i), parentBones[static_cast<usize>(from)],
                                  /*replace=*/true});
            }
        }
        if (!ridden.empty())
            req.overrides = std::span<const NodeOverride>(ridden);

        fs = actor.animation.Source()->Evaluate(req);
#if WDX_ENABLE_M2
        if (actor.shadingModel == core::ShadingModelId::M2Combiners)
            ApplyWowRenderStateToEffects(fs, actor.renderState);
#endif
        // A host's face, before the stages: IK, turrets and physics see it.
        if (actor.facePose && actor.render.skeleton) {
            const SkeletonData& skeleton = *actor.render.skeleton;
            animation::ApplyFacePose(*actor.facePose, skeleton.nodeParents, skeleton.nodeBinds, skeleton.nodePivots,
                                     fs.boneWorldMatrices, actor.faceScratch);
        }

        // Post-sampling corrections, between Evaluate and ApplyFrameState so
        // the single palette build downstream already sees them (design
        // §7.4.2 — SC2 builds twice because its stage order forces it; we do
        // not replicate that).
        //
        // In creator order, never sorted: solvers correct the animated pose,
        // and a future physics stage consumes the corrected one.
        //
        // `poseStagesEnabled` gates only the stages that need something from
        // the host — the ground IK stands on, the point a turret aims at — and
        // is on by default: on the grid IK is a no-op and with no target a
        // turret rests in its animation. A `.phys` ragdoll, fully described by
        // the model file, is never gated; one flag over both is what left WoW
        // cloth inert behind a checkbox labelled "M3 pose solvers" (see
        // `IPoseStage::NeedsHostInputs`).
        if (!actor.animation.PoseStages().empty()) {
            animation::PoseStageContext sctx;
            sctx.nodeParents = actor.render.nodeParents;
            sctx.frameDtMs = ctx.frameDtMs;
            sctx.substepPhysics = ctx.substepPhysics;
            sctx.world = actor.ScaledWorldTransform();
            sctx.queryGround = ctx.queryGround;
            sctx.aimTarget = actor.aimTarget;
            sctx.cameraPos = ctx.camPos;
            sctx.billboardEye = ctx.billboardEye;
            sctx.view = ctx.view;
            sctx.worldScale = actor.worldScale;
            std::vector<animation::VegetationPusher> others;
            others.reserve(ctx.pushers.size());
            for (const auto& p : ctx.pushers)
                if (p.actor != actor.handle)
                    others.push_back(p);
            sctx.pushers = others;
            actor.stageOverrides.clear();
            // A host's pause: a paused stage is skipped, and one whose pause
            // ends starts again from the bones.
            const u8 resumed = static_cast<u8>(actor.nativeStagesHeld & ~actor.pausedNativeStages);
            actor.nativeStagesHeld = actor.pausedNativeStages;
            for (auto& stage : actor.animation.PoseStages()) {
                if (stage->NeedsHostInputs() && !ctx.poseStagesEnabled)
                    continue;
                if (auto* native = dynamic_cast<profiles::sc2_heroes::INativeStage*>(stage.get())) {
                    const u8 bit = static_cast<u8>(native->Kind());
                    if ((actor.pausedNativeStages & bit) != 0)
                        continue;
                    if ((resumed & bit) != 0)
                        native->Reseed();
                    native->SetHostWorld(&actor.hostClothWorld);
                }
#if WDX_ENABLE_M2 && WDX_HAS_PHYSICS
                if (auto* rig = dynamic_cast<profiles::wow::IWowRagdollStage*>(stage.get())) {
                    // What 12.1 reads off `CM2Model+24`: the model this one hangs off, the
                    // root of the chain for the cull's distance, and the owner's animation.
                    profiles::wow::WowRagdollFrame frame;
                    frame.world = rs_.Scene().WowPhysics();
                    const auto hangs = [](const Actor& a) {
                        return a.role == ActorRole::Attachment || a.role == ActorRole::Skinned;
                    };
                    frame.attached = hangs(actor);
                    const Actor* root = &actor;
                    while (root->parent != 0 && hangs(*root)) {
                        const Actor* up = rs_.Scene().Actors().Find(root->parent);
                        if (!up)
                            break;
                        root = up;
                    }
                    const Matrix44f& rw = root->worldTransform;
                    frame.cullFrom = {rw.data[3][0], rw.data[3][1], rw.data[3][2]};
                    if (frame.attached) {
                        if (const Actor* owner = rs_.Scene().Actors().Find(actor.parent))
                            frame.ownerAnimation = owner->wowAnimationId;
                    }
                    rig->SetFrame(frame);
                }
#endif
                stage->Run(fs, sctx);
                // Collected after each stage rather than after all of them, so
                // the order a later stage sees is the order they ran in.
                for (const auto& claim : stage->Claims())
                    actor.stageOverrides.push_back(
                        {claim.node, claim.transform, /*replace=*/!claim.offset,
                         claim.offset ? NodeOverride::Space::Offset : NodeOverride::Space::Local});
            }
            actor.hostClothWorld.blasts.clear();
        } else if (!actor.stageOverrides.empty()) {
            // Stages turned off mid-run: drop the claims with them, or the
            // sampler keeps skipping bones nothing is driving any more.
            actor.stageOverrides.clear();
        }

        actor.ApplyFrameState(fs, pose.localTimeMs, ctx);
    }

    // Recurse — copy the list because ApplyFrameState may have mutated
    // children's state (worldTransform, parentVisibility) but cannot add or
    // remove children mid-walk in the current model. The copy guards against
    // any future change to that contract.
    auto childList = actor.children;
    for (u32 ch : childList) {
        if (auto* c = rs_.Scene().Actors().Find(ch)) {
            // A Skinned child shares its parent's placement exactly; its own
            // transform is never written by anything else.
            if (c->role == ActorRole::Skinned)
                c->worldTransform = actor.worldTransform;
            EvaluateActorTreeRec(*c, ctx, ancestorClock, fs.boneWorldMatrices);
        }
    }
}

ActorPose PoseRequestAt(const Actor& actor, i32 backMs, const ActorEvalContext& ctx, i32 ancestorClock) {
    ActorPose pose;
    i32 localTimeMs;
    i32 globalTimeMs;
    i32 childElapsedMs = 0;
    const i32 seqIdx = actor.animation.ActiveSequenceIndex();
    const auto seqs = actor.animation.Sequences();

    if (actor.role == ActorRole::Unit) {
        // Top-level: trust the actor's own clock (set by Actor::Advance).
        localTimeMs = actor.animation.TimeMs();
        globalTimeMs = actor.globalClockMs
                           ? *actor.globalClockMs
                           : ctx.sceneAnimationTimeMs - actor.animation.BirthTimeMs();
        // Earlier, the global clock goes back with the rest; never below its start.
        if (backMs != 0)
            globalTimeMs = (std::max)(globalTimeMs - backMs, 0);
    } else {
        // Child: derive local time from a clock chosen by role.
        //   - Attachment / PE1: use ancestor's actorTimeMs so paused
        //     parents pause their visual children's animation cursors.
        //   - SPN: keep using the wall clock — SPN children have a
        //     wall-clock expiry that the spawner manages, and decoupling
        //     the cursor from that expiry would let visuals run past the
        //     scheduled despawn time.
        const i32 clock = (actor.role == ActorRole::SPN) ? ctx.sceneAnimationTimeMs : ancestorClock;
        i32 localTime = clock - backMs - actor.animation.BirthTimeMs();
        if (localTime < 0)
            localTime = 0;
        const i32 unwrappedTime = localTime;
        if (!seqs.empty()) {
            const i32 boundedSeq = seqIdx % (i32)seqs.size();
            const auto& seq = seqs[boundedSeq];
            // Shares the playlist's windowing rather than repeating it.
            // The zero-duration case stays outside on purpose: a child
            // holds its derived clock there, where a top-level actor
            // snaps to the sequence start.
            if (seq.endMs - seq.startMs > 0)
                localTime = animation::WindowSequence(seq, localTime, actor.ignoreNonLooping).frameMs;
        }
        localTimeMs = localTime;
        // Before the window folded it: an M3 track loops on its own
        // duration, so a child handed only the windowed time aliases every
        // track shorter or longer than its sequence. The global clock too: a
        // global sequence or a D3 UV scroll restarted with each loop of the
        // child's clip (D3's wing actors, a 0.67 s idle).
        globalTimeMs = unwrappedTime;
        childElapsedMs = unwrappedTime;
    }

    // A clip @p backMs earlier: its elapsed time back by the time it ran in
    // that span, and its frame windowed from there.
    const auto earlier = [&](ClipRef& clip) {
        if (backMs == 0)
            return;
        clip.elapsedMs -= static_cast<i32>(std::lround(static_cast<f32>(backMs) * clip.speed));
        if (clip.sequence >= 0 && static_cast<usize>(clip.sequence) < seqs.size())
            clip.timeMs =
                animation::WindowSequence(seqs[static_cast<usize>(clip.sequence)], clip.elapsedMs, actor.ignoreNonLooping)
                    .frameMs;
    };

    // The playlist is the authority on everything a clip carries beyond
    // sequence-and-time, and this is the path every renderer-driven actor
    // takes — `Actor::EvaluateAndApply` only runs for host-driven ones.
    // Synthesising the clip here and leaving `elapsedMs` at its default
    // pinned every M3 layer to t=0: the model rendered, posed, and never
    // moved, with a healthy draw count and a stable trace the whole time.
    //
    // `sequence` and `timeMs` are still the ticker's own values in the
    // single-play case rather than the playlist's, so Warcraft III and WoW
    // stay byte-identical across this: the two agree by construction
    // (`TimeMs()` *is* the primary play's frame time), and taking the
    // playlist's copy would swap a raw host index for a bounded one.
    const auto playlistClips = actor.animation.Playlist().Clips();
    ClipRef clip{.sequence = seqIdx, .timeMs = localTimeMs};
    if (!playlistClips.empty()) {
        const ClipRef& p = playlistClips.front();
        clip.elapsedMs = p.elapsedMs;
        clip.weight = p.weight;
        clip.speed = p.speed;
        clip.loop = p.loop;
        clip.mask = p.mask;
        clip.rootNode = p.rootNode;
        clip.subtrack = p.subtrack;
        if (actor.role == ActorRole::Unit) {
            earlier(clip);
            localTimeMs = clip.timeMs;
        }
    } else {
        // Children derive their cursor from an ancestor clock and never
        // run a playlist, so the unwrapped elapsed is the pre-window time.
        clip.elapsedMs = childElapsedMs;
    }
    // A rest-posed actor is evaluated at the bind and nowhere else: the
    // windowing above had a real sequence index to work with, and this
    // replaces its answer rather than feeding -1 into it (model_instance.h).
    if (actor.restPose) {
        clip = ClipRef{.sequence = -1, .timeMs = 0};
        localTimeMs = 0;
        globalTimeMs = 0;
    }
    // More than one play exists while a sequence switch blends, or once a
    // host asks for a layer through `ActorView::Play`; a settled actor
    // stays on the single-clip path above.
    if (!actor.restPose && playlistClips.size() > 1) {
        pose.clips.assign(playlistClips.begin(), playlistClips.end());
        for (ClipRef& each : pose.clips)
            earlier(each);
    } else {
        pose.clips.push_back(clip);
    }
    pose.primary = clip;
    pose.localTimeMs = localTimeMs;

    PoseRequest& req = pose.request;
    req.clips = pose.clips;
    req.globalTimeMs = globalTimeMs;
    req.holdGlobalEnd = actor.role == ActorRole::Unit && actor.globalClockMs && actor.globalClockHoldsEnd &&
                        !actor.restPose;
    req.forceLoop = actor.ignoreNonLooping;
    if (ctx.scene)
        req.instanceSeed = model::ActorInstanceSeed(actor, ctx.scene->Actors());
    req.world = actor.ScaledWorldTransform();
    req.cameraPos = ctx.billboardEye;
    req.view = ctx.view;
    req.nodeWeights = actor.nodeWeights;
    req.nodeAbsoluteWeights = actor.nodeAbsoluteWeights;
    req.lod = (std::max)(actor.autoLod, 0);
    req.requestedLod = actor.requestedLod;
    return pose;
}

// Fill a single per-actor bone palette CB on Path A. Writes the
// actor's direct-node offset matrices into slots [0..nodeCount), then
// fills the SD-only group-average pseudo-slots in
// [nodeCount..actorPaletteSize). Skips slots past actorPaletteSize —
// the shader never indexes them because the load-time rewrite kept
// every vertex's boneIdx inside the populated range.
static void WriteActorBonePalette(bls::BonePaletteCb& out, const animation::SkinningSystem& sk) {
    const i32 nodeCount = sk.NodeCount();
    const Matrix44f* offsets = sk.OffsetMatrices();
    for (i32 i = 0; i < nodeCount; ++i) {
        bls::PackBone(out.bones[i], offsets[i]);
    }
    for (const auto& group : sk.GlobalGroupAverages()) {
        if (group.globalPseudoSlot < 0 || group.globalPseudoSlot >= bls::kMaxBones)
            continue;

        // Arithmetic mean of the contributing nodes' offset matrices,
        // identical to SkinningSystem::AverageOffsetMatrices but
        // inlined here so we don't need a public accessor for it.
        Matrix44f avg = Matrix44f::zero();
        i32 contributors = 0;
        for (i32 nodeIdx : group.nodeIndices) {
            if (nodeIdx < 0 || nodeIdx >= nodeCount)
                continue;
            avg += offsets[nodeIdx];
            ++contributors;
        }
        if (contributors > 0)
            avg *= 1.0f / static_cast<f32>(contributors);
        else
            avg = Matrix44f::identity();
        bls::PackBone(out.bones[group.globalPseudoSlot], avg);
    }
}

void FrameTicker::UpdateAnimation() {
    // Plots: surface live actor + skinned-actor counts on Tracy's plot
    // panel so the user can correlate spikes with population size.
#if defined(TRACY_ENABLE)
    const i64 totalActors = static_cast<i64>(rs_.Scene().Actors().All().size());
    TracyPlot("Actors.total", totalActors);
#endif
    i64 skinnedActors = 0;
    i64 paletteWrites = 0;

    for (auto& [h, miPtr] : rs_.Scene().Actors().All()) {
        auto* mi = miPtr.get();
        mi->paletteFresh = false;
        if (mi->render.skinning.HasSkeleton() && mi->render.skinning.IsReady())
            ++skinnedActors;
        // Not animated this frame (EvaluateActorTreeRec): only a viewport whose
        // cull draws it uploads its palette.
        if ((mi->viewCulled && mi->shadowCulled) || !options_.palettes)
            continue;
        UploadPalette(*mi);
        if (mi->paletteFresh)
            ++paletteWrites;
    }

#if defined(TRACY_ENABLE)
    TracyPlot("Actors.skinned", skinnedActors);
    TracyPlot("BonePalette.writes", paletteWrites);
#endif
}

void FrameTicker::UploadPalette(Actor& actor) {
    Actor* mi = &actor;
    if (mi->paletteFresh || !mi->render.skinning.HasSkeleton() || !mi->render.skinning.IsReady())
        return;
    if (mi->parentVisibility <= 0.02f)
        return;
    mi->paletteFresh = true;

    {
        WDX_CPU_ZONE("ComputeOffsetMatrices");
        mi->render.skinning.ComputeOffsetMatrices();
    }

    gfx::IGFXDevice* gfx = rs_.Pipeline().Gfx();

    if (mi->render.skinning.UsesPerActorPalette()) {
        // Path A: one CB write per actor.
        const gfx::BufferHandle cb = mi->render.skinning.ActorPaletteCb();
        if (cb == gfx::BufferHandle::Invalid)
            return;
        WDX_CPU_ZONE("Actor.BonePalette");
        void* mapped = nullptr;
        {
            WDX_CPU_ZONE("MapBuffer");
            mapped = gfx->MapBuffer(cb);
        }
        if (mapped) {
            auto* bp = static_cast<bls::BonePaletteCb*>(mapped);
            {
                WDX_CPU_ZONE("WriteActorBonePalette");
                WriteActorBonePalette(*bp, mi->render.skinning);
            }
            {
                WDX_CPU_ZONE("UnmapBuffer");
                gfx->UnmapBuffer(cb);
            }
        }
        return;
    }

    // Path B fallback: one CB per geoset, original code path, plus the
    // same palettes back to back in the HD programs' bone buffer.
    const gfx::BufferHandle boneBuffer = mi->render.skinning.BoneBuffer();
    auto* bufferBones = boneBuffer != gfx::BufferHandle::Invalid
                            ? static_cast<bls::ShaderBone*>(gfx->MapBuffer(boneBuffer))
                            : nullptr;
    for (auto& geo : mi->render.gpuGeosets) {
        if (geo.bonePaletteCb == gfx::BufferHandle::Invalid)
            continue;
        WDX_CPU_ZONE("Geoset.BonePalette");
        void* mapped = nullptr;
        {
            WDX_CPU_ZONE("MapBuffer");
            mapped = gfx->MapBuffer(geo.bonePaletteCb);
        }
        if (mapped) {
            auto* bp = static_cast<bls::BonePaletteCb*>(mapped);
            constexpr i32 kSlots = bls::kMaxBones;
            static thread_local Matrix44f staging[kSlots];
            i32 realBones = 0;
            {
                WDX_CPU_ZONE("ComputeGeosetPalette");
                realBones = mi->render.skinning.ComputeGeosetPalette(geo.geosetId, staging, kSlots);
            }
            {
                WDX_CPU_ZONE("BuildBonePalette");
                bls::BuildBonePalette(*bp, staging, realBones);
            }
            {
                WDX_CPU_ZONE("UnmapBuffer");
                gfx->UnmapBuffer(geo.bonePaletteCb);
            }
            const i32 base = mi->render.skinning.BoneBufferBase(geo.geosetId);
            // A mapped buffer's previous contents are undefined, so every
            // geoset's range is rewritten each frame, identity included.
            if (bufferBones && base >= 0) {
                const i32 slots =
                    std::min({realBones, mi->render.skinning.GeosetPaletteSize(geo.geosetId), kSlots});
                for (i32 i = 0; i < slots; ++i)
                    bls::PackBone(bufferBones[base + i], staging[i]);
                if (slots <= 0)
                    bls::PackBone(bufferBones[base], Matrix44f::identity());
            }
        }
    }
    if (bufferBones)
        gfx->UnmapBuffer(boneBuffer);
}

void FrameTicker::UpdateParticles(f32 dt) {
    // A model the view does not see simulates nothing, shadow caster or not
    // (`CM2Model_PostAnimate` 0x1418CC730); it takes the time it missed whole
    // when it is next seen.
    rs_.Particles().Simulate(dt, [this](particle::ModelId model) {
        const Actor* a = rs_.Scene().Actors().Find(model);
        return a && a->viewCulled;
    });
    rs_.Splats().Tick(dt);
    // CornFx deliberately is NOT ticked here — the corn-fx service ticks
    // every emitter (CPU sim) and emits one consolidated batch of GPU
    // draws from inside its SimulateAndRender pass, which must run
    // inside an active render pass. RenderPipeline calls
    // CornEffects().SimulateAndRender(dt); we just stash dt for it.
    rs_.CornEffects().AddPendingDt(dt);
}

void FrameTicker::DriveChildModels() {
    // The sim already ran inside ParticleService::Simulate (UpdateParticles).
    // What is left here is purely the actor-tree half: resolve the child
    // template, enforce the depth / instance caps, and spawn, drive or destroy.
    // All of that has to stay at this layer — the particle service has no
    // business knowing about actors, and calling DestroyActor from inside it
    // would re-enter its own mutex through RemoveModel.
    std::vector<particle::ChildModelEvent> events;
    rs_.Particles().DrainChildModelEvents(events);
    // A corn effect's Mesh renderer makes a model of each particle.
    rs_.CornEffects().DrainChildModelEvents(events);

    std::vector<u32> toRemove;
    for (const auto& ev : events) {
#if WDX_ENABLE_D3
        // A Diablo III system's own events spawn systems, not models.
        if (ev.route == particle::ChildModelEvent::Route::D3System) {
            switch (ev.kind) {
            case particle::ChildModelEvent::Kind::Birth:
                if (auto* owner = rs_.Scene().Actors().Find(ev.owner))
                    rs_.Loader().SpawnD3SubSystem(*owner, ev.snoParticle, ev.childHandle,
                                                  ev.transform, ev.driverT);
                break;
            case particle::ChildModelEvent::Kind::Transform:
                rs_.Loader().PlaceD3SubSystem(ev.childHandle, ev.transform);
                break;
            case particle::ChildModelEvent::Kind::Death:
                rs_.Loader().StopD3SubSystem(ev.childHandle, ev.stopType);
                break;
            }
            continue;
        }
#endif
        switch (ev.kind) {
        case particle::ChildModelEvent::Kind::Birth: {
            auto* owner = rs_.Scene().Actors().Find(ev.owner);
            if (!owner || owner->treeDepth >= model::kMaxChildModelDepth)
                break;
            if (rs_.Scene().PE1InstanceCount() >= model::kMaxChildModelInstances)
                break;

            using Route = particle::ChildModelEvent::Route;
            if (ev.route == Route::D3Actor) {
#if WDX_ENABLE_D3
                // A Diablo III system whose particles ARE models names an `.acr`
                // by SNO id, which the child-template cache cannot build: that
                // cache is keyed on a path and always produces an
                // MdxModelAdapter.
                if (ev.snoActor < 0)
                    break;
                if (auto* child = rs_.Loader().SpawnD3ParticleActor(*owner, ev.snoActor,
                                                                    ev.transform, ev.childHandle))
                    child->spawnEmitterId = ev.emitterId;
#endif
                break;
            }
            if (ev.route == Route::D4Actor) {
#if WDX_ENABLE_D4
                if (ev.snoActor < 0)
                    break;
                if (auto* child = rs_.Loader().SpawnD4ParticleActor(*owner, ev.snoActor, ev.transform,
                                                                    ev.childHandle, ev.d4Values, ev.d4Fade))
                    child->spawnEmitterId = ev.emitterId;
#endif
                break;
            }

            const std::string& path = ev.path;
            if (path.empty())
                break;

            // An M2 model particle names an `.m2` (by fileDataID, in practice)
            // and a StarCraft II one the `.m3` its `PAR_` table row names (the
            // pending walk drew the row, RE §16.16). The child-TEMPLATE cache
            // cannot build either — it is keyed on a path and always produces
            // an MdxModelAdapter — so the loader owns that route and its own
            // per-model cache.
            if (ev.route == Route::ModelParticle) {
                if (auto* child = rs_.Loader().SpawnModelParticle(*owner, path, ev.transform,
                                                                  ev.childHandle))
                    child->spawnEmitterId = ev.emitterId;
                break;
            }

            // PreloadChildTemplates already Acquired a slot per unique child
            // path at stage time and holds it for the actor's lifetime; this
            // just resolves it. A birth that lands before the host pump has
            // parsed the MDX is dropped and retried on the next emit.
            auto tmpl = rs_.Assets().ChildModelOf(
                rs_.Assets().Acquire(assets::AssetKind::Model, assets::kSoleSubKind, path).Slot());
            if (!tmpl)
                break;

            if (auto* child = rs_.Loader().SpawnChild(*owner, ActorRole::PE1, tmpl, ev.transform,
                                                      ev.childHandle))
                child->spawnEmitterId = ev.emitterId;
            break;
        }
        case particle::ChildModelEvent::Kind::Transform:
#if WDX_ENABLE_D4
            if (ev.route == particle::ChildModelEvent::Route::D4Actor) {
                rs_.Loader().PlaceD4ParticleActor(ev.childHandle, ev.transform, ev.d4Values, ev.d4Fade);
                break;
            }
#endif
            if (auto* c = rs_.Scene().Actors().Find(ev.childHandle)) {
                c->worldTransform = ev.transform;
                c->parentVisibility = ev.visibility;
                c->materialTint = ev.tint;
            }
            break;
        case particle::ChildModelEvent::Kind::Death:
            toRemove.push_back(ev.childHandle);
            break;
        }
    }

    // Tolerates handles already reaped by DestroyActor's recursion when the
    // owning actor went away mid-frame.
    for (u32 rh : toRemove)
        rs_.Loader().DestroyActor(rh);
#if WDX_ENABLE_D3
    rs_.Loader().ReapD3SubSystems();
#endif

    rs_.Spn().Tick(rs_.Scene().GetAnimationTime());
    rs_.Sc2Events().Tick(rs_.Scene().GetAnimationTime());
}

void FrameTicker::UpdateRibbons(f32 dt) {
    // Each ribbon emitter owns its own RNG-free edge history, so the sim is
    // order-independent here; the ordering that matters is BuildGeometry's,
    // fixed by making RibbonService's emitter map ordered.
    //
    // Driven per actor rather than with one RibbonService::Simulate call
    // because the visibility gate reads actor state, which the service has no
    // business knowing about.
    //
    // The SC2 force fields are the ones UpdateParticles just gathered.
    rs_.Ribbons().SetForceFieldsSc2(&rs_.Particles().ForceFieldsSc2());
    for (auto& [h, mi] : rs_.Scene().Actors().All()) {
        if (mi->parentVisibility <= 0.02f)
            continue;
        rs_.Ribbons().SimulateModel(h, dt, mi->viewCulled);
    }
}

} // namespace whiteout::flakes::renderer
