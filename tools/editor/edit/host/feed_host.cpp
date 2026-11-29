// EditService's pose feed (WEM_ANIMATION_RUNTIME_DESIGN.md §7.2): the pose the workspace
// shows written onto the actor, its cloths with it, and the stages stepped for it.

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/repose_state.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_layers.h"
#include "edit/anim_layers_cache.h"
#include "edit/anim_mix.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/element_selection.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/game_stage_preview.h"
#include "edit/host/feed_host.h"
#include "edit/host/edit_document_impl.h"
#include "edit/host/host_shared.h"
#include "edit/host/physics_host.h"
#include "edit/host/soft_host.h"
#include "edit/mesh_pose.h"
#include "edit/physics_edits.h"
#include "edit/physics_modes.h"
#include "edit/profile_edits.h"
#include "edit/repose_edits.h"
#include "edit/sc2_entry.h"
#include "edit/skin_edits.h"
#include "edit/skin_pose.h"
#include "edit/timeline_state.h"
#include "export/pose_stage_physics.h"
#include "io/wem/wem_profiles.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "settings_ini.h"

#include <whiteout/models/wem/anim/m3_math.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/physics/cloth_bake.h>

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

/// @p v of the document's space in an `.m3` actor's own, as the feed's frames.
Vector3f M3Point(const Vector3f& v) {
    const Matrix44f m = wem::M3FrameOf(Matrix44f::translation(v));
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

} // namespace

void EditService::ApplyStagePreview(DocumentState& state, model::Actor& actor) {
    edit::EditSession* session = state.mode == ViewerMode::Edit ? state.edit.get() : nullptr;
    const edit::StagePreview* preview = session && wem::IsStarCraft(session->DrawnProfile())
                                            ? &session->State<edit::StagePreview>()
                                            : nullptr;
    const bool ground = preview && preview->ground;
    renderer::RenderSettings& settings = service_.Settings();
    if (ground && (!impl_->feed->groundInstalled || impl_->feed->groundHeight != preview->groundHeight ||
                   impl_->feed->groundTilt != preview->groundTilt)) {
        const edit::StagePreview held = *preview;
        settings.SetGroundQuery([held](const Vector3f& pos, f32 up, f32 down, f32& outZ) {
            return edit::QueryPreviewGround(held, pos, up, down, outZ);
        });
        impl_->feed->groundInstalled = true;
        impl_->feed->groundHeight = held.groundHeight;
        impl_->feed->groundTilt = held.groundTilt;
    } else if (!ground && impl_->feed->groundInstalled) {
        settings.SetGroundQuery({});
        impl_->feed->groundInstalled = false;
    }
    actor.aimTarget = preview && preview->aim && preview->aimPlaced ? std::optional<Vector3f>(preview->aimPoint)
                                                                    : std::nullopt;
}

void EditService::FeedPose(DocumentState& state, model::Actor& actor) {
    // The Fracture's draft is posed through its own copy's numbering.
    if (FeedFracture(state, actor))
        return;
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    std::optional<edit::NodePose> pose;
    if (state.mode == ViewerMode::Edit && model < document.models.size() && !session.Timeline().gamePreview &&
        session.Numbering() == state.drawn->NodeNumbering()) {
        if (state.workspace == Workspace::Animations) {
            // The mix beside the timeline's clip, when there is one (§7.4).
            edit::PoseTime at = PlayheadTime();
            const wem::Mix mix = edit::TimelineMix(document, model, session.Timeline(), at.ms, at.globalMs);
            if (!session.Timeline().extra.empty())
                at.mix = &mix;
            const bool physics = std::any_of(document.models[model].poseStages.begin(),
                                             document.models[model].poseStages.end(), [](const wem::PoseStage& s) {
                                                 return s.enabled && wem::IsPhysicsStage(s.kind);
                                             });
            pose = physics ? PoseWithPhysics(session, mix, at) : edit::PoseNodes(document, model, at);
        } else if (state.workspace == Workspace::Skin) {
            const edit::PoseStripState& strip = session.PoseStrip();
            const edit::PoseTime at = strip.rest ? edit::PoseTime{}
                                                 : edit::PoseTime{strip.clip, strip.ms, static_cast<i32>(strip.ms)};
            if (!strip.rest || !strip.deltas.empty())
                pose = edit::PoseNodes(document, model, at, strip.deltas);
        } else if (MeshPosed(state)) {
            // The bar's animation, by the document's own sampler: the pose the
            // element levels pick and map edits back through (mesh_pose.h).
            const edit::MeshPose& chosen = session.State<edit::MeshPose>();
            pose = edit::PoseNodes(document, model,
                                   edit::PoseTime{chosen.clip, chosen.ms, static_cast<i32>(chosen.ms)});
        } else if (state.workspace == Workspace::Workshop &&
                   state.workshop->tool == WorkshopState::Tool::AnimLayers) {
            // Anim Layers' output at its playhead, before it is baked.
            if (edit::IsLayerSource(document, model, state.workshop->layering.main.clip)) {
                const WorkshopState& ws = *state.workshop;
                edit::LayerPoseCache& kept = session.State<edit::LayerPoseCache>();
                kept.Match((session.Serial() << 32) ^ session.Generation(), model, ws.layering);
                pose = edit::PoseLayers(document, model, ws.layering, ws.layersMs, &kept);
            }
        } else if (SoftToolUp(state)) {
            pose = edit::PoseNodes(document, model, SoftToolTime(state));
        } else if (state.workspace == Workspace::Physics && !impl_->physics->preview.pose.frame.empty()) {
            pose = impl_->physics->preview.pose;
        } else if (state.workspace == Workspace::Physics && !impl_->physics->preview.rest.frame.empty()) {
            pose = impl_->physics->preview.rest;
        } else if (state.workspace == Workspace::Nodes) {
            // Armed, the pending repose: a test pose, so the sampler that shows
            // the Skin workspace's shows this one. Otherwise, and held for a
            // look at the rest, the rest with its constraints on: a constrained
            // node stands where they put it, as the markers draw it.
            const std::vector<edit::NodeDelta> deltas =
                state.repose->open && !state.repose->comparing
                    ? edit::TestPoseDeltas(document.models[model], edit::ReposeSlotOf(document.models[model]))
                    : std::vector<edit::NodeDelta>{};
            if (!deltas.empty() || edit::Constrained(document, model)) {
                // At rest, as `PoseRepose` reads it: no global loop plays.
                edit::PoseTime rest;
                rest.globals = false;
                pose = edit::PoseNodes(document, model, rest, deltas);
            }
        }
    }
    impl_->soft->positions.clear();
    impl_->soft->normals.clear();
    if (!pose) {
        if (!FeedSceneDrag(state, actor))
            actor.hostOverrides.clear();
        actor.hostDeforms.clear();
        // The actor plays the copy's own keys, and a soft body's lumps are no
        // bones of that copy (soft design §12): the host moves its points,
        // from the document's pose where the actor is and the clip's lump
        // tracks. Wherever the model plays, Preview first, so a bake is seen
        // where the model is looked at. Game preview is on the timeline's clock.
        const bool timed = state.workspace == Workspace::Animations && session.Timeline().gamePreview;
        if (state.mode == ViewerMode::Edit && model < document.models.size() && (timed || !actor.restPose) &&
            session.Numbering() == state.drawn->NodeNumbering() && !document.models[model].physics.soft.empty()) {
            edit::PoseTime at = timed ? PlayheadTime() : ActorTime(state, actor);
            if (!edit::IsModelClip(document, model, at.clip) || !SoftKeysIn(session, at.clip))
                return;
            at.ms = std::min(at.ms, edit::ClipMs(document.clips[at.clip]));
            // The copy plays a Spring or a ragdoll stage as its export baked
            // it. The document's pose runs them as Animations does, so a body
            // that rides one rides it here: without them its geosets would
            // part from the rest by all the stage moves.
            const bool physics = std::any_of(document.models[model].poseStages.begin(),
                                             document.models[model].poseStages.end(), [](const wem::PoseStage& s) {
                                                 return s.enabled && wem::IsPhysicsStage(s.kind);
                                             });
            wem::Mix mix;
            mix.plays.push_back(wem::Play{at.clip, static_cast<f32>(at.ms) / 1000.0f, 1.0f, true});
            mix.worldSeconds = static_cast<f32>(at.globalMs >= 0 ? at.globalMs : static_cast<i32>(at.ms)) / 1000.0f;
            FeedSoftDeforms(state, actor,
                            physics ? PoseWithPhysics(session, mix, at) : edit::PoseNodes(document, model, at),
                            at.clip, static_cast<f32>(at.ms) / 1000.0f);
        }
        return;
    }
    actor.hostOverrides =
        state.drawn->PoseOverrides(document, model, *pose, state.drawn->Targets(actor), NativeBodiesHeld(actor));
    FeedClothDeforms(state, actor, *pose);
    // Soft deforms only while something soft can show (soft plan P7): the
    // tool; a clip that holds a lump's baked track, in Animations and in
    // Simulate's view of the keys; or Simulate's recording, where the soft
    // pass ran over it. Otherwise the geosets are skinned as ever.
    if (SoftToolUp(state)) {
        FeedSoftDeforms(state, actor, *pose, wem::kInvalidIndex, 0.0f);
    } else {
        const edit::PhysicsViewOptions& view = session.PhysicsView();
        const bool animations = state.workspace == Workspace::Animations;
        const bool simulate = state.workspace == Workspace::Physics && view.mode == edit::PhysicsMode::Simulate;
        const bool simulated = simulate && view.sim.showBaked;
        const u32 clip = session.Timeline().clip;
        if (simulate && !view.sim.showBaked && !impl_->physics->preview.softDepartures.empty()) {
            FeedSoftDeforms(state, actor, *pose, wem::kInvalidIndex, 0.0f, /*recorded=*/true);
        } else if ((animations || simulated) && edit::IsModelClip(document, model, clip) &&
                   !document.models[model].physics.soft.empty()) {
            const f32 seconds = simulated ? static_cast<f32>(view.sim.ms) / 1000.0f
                                          : static_cast<f32>(PlayheadTime().ms) / 1000.0f;
            FeedSoftDeforms(state, actor, *pose, clip, seconds);
        }
    }
}

void EditService::FeedNativeCloth(DocumentState& state, model::Actor& actor) {
    model::HostClothWorld& world = actor.hostClothWorld;
    std::vector<ClothWorld::Blast>& blasts = impl_->physics->preview.clothBlasts;
    if (!HoldsNativeBodies(state) || !impl_->physics->preview.playing ||
        state.edit->PhysicsView().mode == edit::PhysicsMode::Simulate) {
        world = {};
        blasts.clear();
        return;
    }
    world.set = true;
    world.wind = M3Point(impl_->physics->preview.clothWorld.wind);
    // Kept until the actor's cloth steps: the ticker drops them once applied.
    for (const ClothWorld::Blast& blast : blasts)
        world.blasts.push_back({M3Point(blast.centre), blast.radius, blast.strength});
    blasts.clear();
}

void EditService::FeedClothDeforms(DocumentState& state, model::Actor& actor, const edit::NodePose& pose) {
    actor.hostDeforms.clear();
    if (!state.drawn->Live(edit::LiveKind::Deforms))
        return;
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || document.models[model].physics.cloths.empty() || pose.frame.empty())
        return;
    const wem::Model& owner = document.models[model];
    // The cloths moving: the Test's or Simulate's host in Physics; in
    // Animations, a clip baked in full detail, through its drivers.
    std::vector<ClothHost::Skinned> skinned;
    // Simulate shows a baked clip as its keys as Animations plays it.
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const bool keys = state.workspace == Workspace::Animations ||
                      (state.workspace == Workspace::Physics && view.mode == edit::PhysicsMode::Simulate &&
                       view.sim.showBaked);
    if (state.workspace == Workspace::Physics && !keys) {
        if (!impl_->physics->preview.cloth || impl_->physics->preview.cloth->Empty() || impl_->physics->preview.pose.frame.empty())
            return;
        // Where *Active* is off the cloth keeps stepping and stops drawing (§9.4).
        skinned = impl_->physics->preview.cloth->Skin(document, model, impl_->physics->preview.clothActive);
    } else if (keys && edit::IsModelClip(document, model, session.Timeline().clip)) {
        wem::Pose posed;
        posed.frame = pose.frame;
        posed.skinning = pose.skin;
        const f32 seconds = state.workspace == Workspace::Physics ? static_cast<f32>(view.sim.ms) / 1000.0f
                                                                   : static_cast<f32>(PlayheadTime().ms) / 1000.0f;
        for (const wem::Cloth& cloth : owner.physics.cloths) {
            std::vector<u32> particles;
            std::vector<Matrix44f> frames;
            if (!wem::BakesFullDetail(cloth) ||
                !wem::DriverParticlesAt(document, model, cloth, session.Timeline().clip, seconds, posed, particles,
                                        frames))
                continue;
            wem::ClothDrawn drawn = wem::SkinClothDrawn(owner, cloth, particles, frames);
            skinned.push_back({drawn.mesh, std::move(drawn.vertices), std::move(drawn.positions),
                               std::move(drawn.rotations)});
        }
    }
    if (skinned.empty())
        return;
    // The geosets the cloths' faces draw as, mapped once per build of the
    // actor: what the export slices them as.
    const std::vector<std::vector<u32>>& parts = state.drawn->Parts();
    edit::Keyed<std::vector<FeedHost::ClothMap>>& maps = impl_->feed->clothMaps;
    if (const edit::SessionKey key = edit::AtGeneration(session, parts.size()); maps.mark.Stale(key)) {
        maps.mark.Mark(key);
        maps.value.clear();
        const std::vector<wem::DrawnElements> drawn = state.drawn->ElementsOf(document, model, session.DrawnProfile());
        for (u32 m = 0; m < owner.meshes.size() && m < parts.size(); ++m)
            for (u32 s = 0; s < owner.meshes[m].sections.size() && s < parts[m].size(); ++s) {
                const u32 geoset = parts[m][s];
                if (!wem::hasFlag(owner.meshes[m].sections[s].flags, wem::SectionFlags::ClothInfluenced) ||
                    geoset >= drawn.size())
                    continue;
                maps.value.push_back(
                    {m, static_cast<i32>(geoset), drawn[geoset].vertices, drawn[geoset].halfedges});
            }
    }
    impl_->feed->clothDraw.resize(maps.value.size());
    for (usize i = 0; i < maps.value.size(); ++i) {
        const FeedHost::ClothMap& map = maps.value[i];
        FeedHost::ClothGeoset& out = impl_->feed->clothDraw[i];
        out.geoset = map.geoset;
        out.positions.clear();
        out.normals.clear();
        const wem::Mesh& mesh = owner.meshes[map.mesh];
        const auto positions = mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const auto normals = mesh.attributes.get<Vector3f>(wem::geom::names::kNormal, wem::geom::Domain::Halfedge);
        // Each vertex the cloth moves, by its WEM vertex; the rest by its skin.
        std::unordered_map<u32, usize> moved;
        const ClothHost::Skinned* own = nullptr;
        for (const ClothHost::Skinned& s : skinned)
            if (s.mesh == map.mesh)
                own = &s;
        if (own == nullptr)
            continue;
        for (usize k = 0; k < own->vertices.size(); ++k)
            moved[own->vertices[k]] = k;
        for (usize v = 0; v < map.vertices.size(); ++v) {
            const u32 wv = map.vertices[v];
            const auto found = moved.find(wv);
            Vector3f normal{0, 0, 1};
            if (v < map.corners.size() && map.corners[v].valid() && map.corners[v].value() < normals.size())
                normal = normals[map.corners[v].value()];
            if (found != moved.end()) {
                const Matrix44f& turn = own->rotations[found->second];
                out.positions.push_back(own->positions[found->second]);
                out.normals.push_back(transform_normal(normal, turn).normalized());
                continue;
            }
            // A point the cloth does not reach: its own skin, as the actor
            // would have skinned it.
            const Vector3f at = wv < positions.size() ? positions[wv] : Vector3f{0, 0, 0};
            Vector3f sum{0, 0, 0}, turned{0, 0, 0};
            f32 weight = 0.0f;
            if (wv < mesh.skin.vertexCount())
                for (const wem::geom::Influence& influence : mesh.skin.forVertex(wv)) {
                    if (influence.bone >= pose.skin.size())
                        continue;
                    sum = sum + transform_point(at, pose.skin[influence.bone]) * influence.weight;
                    turned = turned + transform_normal(normal, pose.skin[influence.bone]) * influence.weight;
                    weight += influence.weight;
                }
            out.positions.push_back(weight > 0.0f ? sum / weight : at);
            out.normals.push_back(weight > 0.0f ? turned.normalized() : normal);
        }
        actor.hostDeforms.push_back({out.geoset, out.positions, out.normals});
    }
}

edit::NodePose EditService::PoseWithPhysics(const edit::EditSession& session, const wem::Mix& mix,
                                           const edit::PoseTime& at) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    // A physics state is only good for the document, clip and session it was
    // run on: anything else starts it again, warmed.
    if (!impl_->feed->physics) {
        impl_->feed->physics = std::make_unique<StagePhysics>();
        impl_->feed->stageHooks = impl_->feed->physics->Hooks();
    }
    if (!impl_->feed->stages || impl_->feed->stagesSession != session.Serial() || impl_->feed->stagesGeneration != session.Generation() ||
        impl_->feed->stagesClip != timeline.clip) {
        if (impl_->feed->stages)
            impl_->feed->stages->reset(&impl_->feed->stageHooks);
        impl_->feed->stages = std::make_unique<wem::StageRunner>(document, model);
        impl_->feed->stagesSession = session.Serial();
        impl_->feed->stagesGeneration = session.Generation();
        impl_->feed->stagesClip = timeline.clip;
    }
    const wem::Animator animator(document, model);
    wem::Pose posed;
    animator.evaluate(mix, posed);
    const bool loops = edit::IsModelClip(document, model, timeline.clip) &&
                       (timeline.loop || document.clips[timeline.clip].looping);
    const f32 loop = loops ? document.clips[timeline.clip].duration : 0.0f;
    impl_->feed->stages->run(animator, mix, posed, static_cast<f32>(at.ms) / 1000.0f, loop, &impl_->feed->stageHooks);
    edit::NodePose out;
    out.skin = std::move(posed.skinning);
    out.frame = std::move(posed.frame);
    return out;
}

} // namespace whiteout::flakes
