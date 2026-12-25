// EditService's Soft Body (EDIT_MODE_SOFTBODY_DESIGN.md): the tool's strip and step, and
// the soft geosets fed to the actor.

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/element_selection.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/fracture_draft.h"
#include "edit/host/soft_host.h"
#include "edit/host/physics_host.h"
#include "edit/host/edit_document_impl.h"
#include "edit/host/host_shared.h"
#include "edit/mesh_pose.h"
#include "edit/profile_edits.h"
#include "edit/sc2_entry.h"
#include "edit/skin_pose.h"
#include "edit/soft_state.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/physics/soft_bake.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

} // namespace

void EditService::OpenSoftBody(u32 body, u32 clip, u32 ms) {
    WorkshopState& workshop = Workshop();
    workshop.tool = WorkshopState::Tool::SoftBody;
    workshop.soft.body = body;
    workshop.soft.choosing = workshop.soft.painting = workshop.soft.placing = false;
    workshop.soft.lump = ~0u;
    workshop.soft.effect = 0;
    workshop.soft.playing = false;
    if (clip != ~0u) {
        workshop.soft.clip = clip;
        workshop.soft.ms = ms;
    }
    SetWorkspace(Workspace::Workshop);
    TouchWorkshop();
}

bool EditService::ChoosingSoft() const {
    const DocumentState& state = documents_.ActiveState();
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
           state.workshop->tool == WorkshopState::Tool::SoftBody && state.workshop->soft.choosing;
}

void EditService::TickSoftTool(DocumentState& state, renderer::model::Actor& actor, f32 dt) {
    WorkshopState::Soft& soft = state.workshop->soft;
    const edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    // A clip deleted or moved numbers them again, and the strip's is a
    // number: it follows its clip by name, or goes to rest where it is gone.
    if (soft.clipNumbering != session.ClipNumbering()) {
        soft.clipNumbering = session.ClipNumbering();
        if (soft.clip != ~0u && !soft.clipName.empty()) {
            u32 found = ~0u;
            for (u32 c = 0; c < document.clips.size() && found == ~0u; ++c)
                if (edit::IsModelClip(document, model, c) && document.clips[c].name == soft.clipName)
                    found = c;
            soft.clip = found;
        }
    }
    if (edit::IsModelClip(document, model, soft.clip))
        soft.clipName = document.clips[soft.clip].name;
    if (!edit::IsModelClip(document, model, soft.clip)) {
        // No clip, or one deleted since: the model at rest.
        soft.clip = ~0u;
        soft.ms = 0;
        soft.playing = false;
        actor.globalClockMs = 0;
        return;
    }
    const wem::Clip& clip = document.clips[soft.clip];
    const u32 length = edit::ClipMs(clip);
    // Play is the body's strip's and the ribbon's with a body picked: with
    // none there is nothing to stop a clip by, so it holds where it is.
    if (soft.body == 0)
        soft.playing = false;
    if (soft.playing && length > 0) {
        soft.carryMs += dt * 1000.0f;
        const u32 step = static_cast<u32>(soft.carryMs);
        soft.carryMs -= static_cast<f32>(step);
        const u32 next = soft.ms + step;
        if (next > length && !clip.looping) {
            // A clip played once stops on its last frame.
            soft.ms = length;
            soft.playing = false;
        } else {
            soft.ms = next > length ? next % length : next;
        }
    }
    soft.ms = std::min(soft.ms, length);
    // The actor's own sequence is the clip's, for the tracks the pose feed
    // does not write; and the feed's map onto its nodes, made once the tool is up.
    if (state.drawn->NodeHandles().empty() || state.drawn->NodeNumbering() != session.Numbering()) {
        state.drawn->MapNodes(document, model, session.DrawnProfile());
        state.drawn->SetNodeNumbering(session.Numbering());
    }
    edit::PoseRequest request;
    request.sequence = state.drawn->Sequence(document, model, session.DrawnProfile(), soft.clip);
    request.ms = soft.ms;
    request.clock = edit::PoseRequest::Clock::Pin;
    edit::PoseActorAt(actor, request);
}

std::span<const wem::Transform> StepSoftTool(DocumentState& state, std::span<const Matrix44f>& skin,
                                             std::vector<Matrix44f>& source, bool swing, bool wait) {
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    // The bodies stepped where the strip's playhead is (§10). A stack with no
    // memory answers within the frame.
    edit::SoftState& tool = session.State<edit::SoftState>();
    const WorkshopState::Soft& strip = state.workshop->soft;
    const bool clipped = edit::IsModelClip(document, model, strip.clip);
    const wem::SoftClock clock{clipped ? strip.clip : wem::kInvalidIndex,
                               clipped ? static_cast<f32>(strip.ms) / 1000.0f : 0.0f};
    // A clip whose bake keyed a bone in place is stepped on what that bake
    // read, or the bone's lump would depart from its own departure.
    const wem::Clip* played = clipped ? &document.clips[strip.clip] : nullptr;
    const bool inPlace = played != nullptr && played->physics.has_value() && played->physics->baked.has_value() &&
                         !played->physics->baked->softChannels.empty();
    std::optional<wem::Animator> animator;
    if (inPlace) {
        animator.emplace(document, model);
        wem::Pose from;
        wem::SoftSourcePose(document, *animator, strip.clip, clock.seconds, from);
        source = std::move(from.skinning);
        skin = source;
    }
    // The pose at any other time of the clip, as the bake's pass reads it:
    // to the second, with the constraints on (soft design §11.1).
    const wem::SoftPoseAt poseAt = [&](f32 at, std::vector<Matrix44f>& out) {
        if (!animator)
            animator.emplace(document, model);
        wem::Pose from;
        wem::SoftSourcePose(document, *animator, clock.clip, at, from);
        out = std::move(from.skinning);
    };
    const u64 stamp = (static_cast<u64>(session.Generation()) << 32) ^ tool.hold.serial;
    tool.preview.Ensure(document, model, edit::SoftPreview::KeyOf(session.Serial(), session.Generation()));
    tool.preview.Step(skin, clock, clipped ? poseAt : wem::SoftPoseAt{}, stamp);
    std::span<const wem::Transform> departures = tool.preview.Departures();
    // What swings is solved over the whole clip, on the pose to the second
    // as a bake reads it, and on a worker: a frame draws the run there is. A
    // slider of another effect held in the hand is shown without it: the
    // swing comes back when the slider is let go.
    const bool holdsOther = tool.hold.held() && tool.hold.before.kind != wem::SoftEffectKind::Jiggle;
    if (swing && clipped && !holdsOther) {
        if (wait)
            tool.preview.WaitSwing(document, model, strip.clip, stamp, tool.hold.held());
        else
            tool.preview.SwingAside(document, model, strip.clip, stamp, tool.hold.held());
        departures = tool.preview.At(clock.seconds);
    }
    return departures;
}

void EditService::FeedSoftDeforms(DocumentState& state, renderer::model::Actor& actor, const edit::NodePose& pose,
                                  u32 baked, f32 seconds, bool recorded) {
    if (!state.drawn->Live(edit::LiveKind::SoftDeforms))
        return;
    SoftHost& soft = *impl_->soft;
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || document.models[model].physics.soft.empty() || pose.skin.empty())
        return;
    const wem::Model& owner = document.models[model];
    // What is built below is the meshes', the nodes' and the bodies'. In the
    // tool those are written live (a stroke's softness, a slider in the hand),
    // so it follows every write. Outside it the live writes are a clip's keys,
    // which none of it reads: it follows the commits, and a key dragged in
    // Animations does not build a deformer a frame.
    const bool tool = baked == wem::kInvalidIndex && !recorded;
    // A clip that holds no lump's track has nothing soft to draw outside the
    // tool: its geosets stay the renderer's to skin.
    if (baked != wem::kInvalidIndex && !SoftKeysIn(session, baked))
        return;
    // The deformer and the geosets the soft points draw as, once per build of
    // the actor: the lanes as a file for the drawn profile holds them.
    const std::vector<std::vector<u32>>& parts = state.drawn->Parts();
    const std::vector<std::vector<u32>>& partSections = state.drawn->PartSections();
    const u64 drawnAs = (static_cast<u64>(actor.handle) << 32) | state.drawn->Serial();
    const edit::SessionKey key = tool ? edit::AtGeneration(session, parts.size(), drawnAs)
                                      : edit::AtRevision(session, parts.size(), drawnAs);
    if (soft.builtFor.Stale(key) || !soft.deformer) {
        soft.builtFor.Mark(key);
        soft.deformer = std::make_unique<wem::SoftDeformer>(owner, wem::SoftWeightsFor(session.DrawnProfile()));
        soft.maps.clear();
        const std::vector<std::vector<u8>> sections = wem::SoftSections(owner);
        // Every part of a soft section: an `.m3` region split at its bone
        // budget, or a composite's further pass, draws it too.
        for (u32 m = 0; m < owner.meshes.size() && m < parts.size(); ++m)
            for (u32 k = 0; k < parts[m].size(); ++k) {
                const u32 s = m < partSections.size() && k < partSections[m].size() ? partSections[m][k] : k;
                const u32 geoset = parts[m][k];
                // A cloth's faces are the cloth's to move; a point of them is never soft.
                if (s >= owner.meshes[m].sections.size() || sections[m][s] == 0 ||
                    wem::hasFlag(owner.meshes[m].sections[s].flags, wem::SectionFlags::ClothInfluenced))
                    continue;
                if (const auto drawn = state.drawn->Elements(m, geoset, owner.meshes[m]))
                    soft.maps.push_back({m, static_cast<i32>(geoset), drawn->vertices, drawn->halfedges});
            }
    }
    // An actor staged before the body was made has no geoset a host may move:
    // one rebuild, asked once for this edit. A committed one: a body is made
    // by a commit, and an actor that a rebuild leaves unstaged is not built
    // again for every write of a drag.
    const bool staged = std::all_of(soft.maps.begin(), soft.maps.end(), [&](const SoftHost::Map& map) {
        return actor.render.deformStaging.count(map.geoset) != 0;
    });
    if (const edit::SessionKey asked = edit::AtRevision(session); !staged && soft.askedFor.Stale(asked)) {
        soft.askedFor.Mark(asked);
        session.RequestRebuild();
    }
    // The pose the lumps depart from, and each one's departure. Outside the
    // tool, a baked clip's own tracks: the pose is the keys', a bone a body
    // keyed in place among them.
    std::vector<Matrix44f> source;
    std::vector<wem::Transform> tracked;
    std::span<const Matrix44f> skin = pose.skin;
    std::span<const wem::Transform> departures;
    if (baked != wem::kInvalidIndex) {
        tracked = wem::SoftDeparturesAt(document, model, baked, seconds);
        departures = tracked;
    } else if (recorded) {
        // Simulate's recording (§10): the pose is its step's, and the lumps
        // are where the soft pass over it left them there.
        departures = impl_->physics->preview.softDepartures;
    } else {
        departures = StepSoftTool(state, skin, source, /*swing=*/true);
    }
    const std::vector<Matrix44f> palette = soft.deformer->palette(skin, departures);
    // Where each lump is, for the view: a bone used as it is moves as its bone.
    soft.lumpBody.clear();
    soft.lumpStart.clear();
    soft.lumpCarried.clear();
    soft.lumpPosed.clear();
    for (u32 b = 0; b < owner.physics.soft.size(); ++b) {
        const wem::SoftBody& body = owner.physics.soft[b];
        soft.lumpBody.push_back(body.id);
        soft.lumpStart.push_back(static_cast<u32>(soft.lumpCarried.size()));
        for (u32 l = 0; l < body.lumps.size(); ++l) {
            const wem::SoftLump& lump = body.lumps[l];
            const u32 family = lump.family();
            const u32 slot = lump.kind == wem::SoftLumpKind::Bone ? lump.node : soft.deformer->slot(b, l);
            soft.lumpCarried.push_back(family < skin.size() ? transform_point(lump.anchor, skin[family]) : lump.anchor);
            soft.lumpPosed.push_back(slot < palette.size() ? transform_point(lump.anchor, palette[slot])
                                                           : soft.lumpCarried.back());
        }
    }
    soft.lumpStart.push_back(static_cast<u32>(soft.lumpCarried.size()));
    soft.positions.assign(owner.meshes.size(), {});
    soft.normals.assign(owner.meshes.size(), {});
    for (const u32 m : soft.deformer->meshes()) {
        soft.positions[m] = soft.deformer->positions(m, palette);
        soft.normals[m] = soft.deformer->normals(m, palette);
    }
    soft.draw.resize(soft.maps.size());
    for (usize i = 0; i < soft.maps.size(); ++i) {
        const SoftHost::Map& map = soft.maps[i];
        SoftHost::Geoset& out = soft.draw[i];
        out.positions.clear();
        out.normals.clear();
        const std::vector<Vector3f>& positions = soft.positions[map.mesh];
        const std::vector<Vector3f>& normals = soft.normals[map.mesh];
        if (positions.empty())
            continue;
        for (usize v = 0; v < map.vertices.size(); ++v) {
            const u32 wv = map.vertices[v];
            out.positions.push_back(wv < positions.size() ? positions[wv] : Vector3f{0, 0, 0});
            const bool cornered = v < map.corners.size() && map.corners[v].valid() &&
                                  map.corners[v].value() < normals.size();
            out.normals.push_back(cornered ? normals[map.corners[v].value()] : Vector3f{0, 0, 1});
        }
        state.drawn->ToDrawnBasis(out.positions);
        state.drawn->ToDrawnBasis(out.normals);
        actor.hostDeforms.push_back({map.geoset, out.positions, out.normals});
    }
}

bool EditService::SoftKeysIn(const edit::EditSession& session, u32 clip) {
    SoftHost& soft = *impl_->soft;
    if (const edit::SessionKey key = edit::AtRevision(session, clip); soft.keys.mark.Stale(key)) {
        soft.keys.mark.Mark(key);
        soft.keys.value = wem::ClipKeysSoftLumps(session.Document(), clip);
    }
    return soft.keys.value;
}

std::span<const Vector3f> EditService::SoftPositions(u32 mesh) const {
    const SoftHost& soft = *impl_->soft;
    return mesh < soft.positions.size() ? std::span<const Vector3f>(soft.positions[mesh])
                                        : std::span<const Vector3f>();
}

std::span<const Vector3f> EditService::SoftLumps(u32 body, bool posed) const {
    const SoftHost& soft = *impl_->soft;
    for (usize b = 0; b < soft.lumpBody.size() && b + 1 < soft.lumpStart.size(); ++b)
        if (soft.lumpBody[b] == body)
            return std::span<const Vector3f>(posed ? soft.lumpPosed : soft.lumpCarried)
                .subspan(soft.lumpStart[b], soft.lumpStart[b + 1] - soft.lumpStart[b]);
    return {};
}

/// The Workshop's Soft Body is the tool up.
bool SoftToolUp(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
           state.workshop->tool == WorkshopState::Tool::SoftBody;
}

/// It rests the model too, while its strip is on no clip: its lumps are
/// measured against the bind (EDIT_MODE_SOFTBODY_DESIGN.md §10).
bool SoftToolRests(const DocumentState& state) {
    return SoftToolUp(state) && state.edit &&
           !edit::IsModelClip(state.edit->Document(), state.edit->ModelIndex(), state.workshop->soft.clip);
}

/// When the Soft Body tool poses the model itself: at its strip's clip and
/// playhead, or at rest (`SoftToolRests`) with no global loop playing. Its
/// lumps are stepped from that pose, so a global loop stands at its first
/// frame, as the bake's soft pass has it (`SoftSourcePose`): at the playhead,
/// the step would read its motion against the poses round it as the body's own.
edit::PoseTime SoftToolTime(const DocumentState& state) {
    const WorkshopState::Soft& soft = state.workshop->soft;
    edit::PoseTime at;
    if (edit::IsModelClip(state.edit->Document(), state.edit->ModelIndex(), soft.clip))
        at = edit::PoseTime{soft.clip, soft.ms, 0};
    else
        at.globals = false;
    return at;
}

void EditService::RefreshSoftTool() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || !SoftToolUp(doc->state))
        return;
    DocumentState& state = doc->state;
    edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || document.models[model].physics.soft.empty() ||
        session.Numbering() != state.drawn->NodeNumbering() ||
        session.State<edit::SoftState>().preview.Current(
            edit::SoftPreview::KeyOf(session.Serial(), session.Generation())))
        return;
    // The step alone, on the pose the next tick will feed: that tick finds it
    // done, so a write costs one step as it did, a frame sooner.
    const edit::NodePose pose = edit::PoseNodes(document, model, SoftToolTime(state));
    if (pose.skin.empty())
        return;
    std::vector<Matrix44f> source;
    std::span<const Matrix44f> skin = pose.skin;
    StepSoftTool(state, skin, source, /*swing=*/false);
}

void EditService::WaitSoftToolForShot() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || !SoftToolUp(doc->state))
        return;
    DocumentState& state = doc->state;
    const edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || document.models[model].physics.soft.empty() ||
        session.Numbering() != state.drawn->NodeNumbering())
        return;
    const edit::NodePose pose = edit::PoseNodes(document, model, SoftToolTime(state));
    if (pose.skin.empty())
        return;
    std::vector<Matrix44f> source;
    std::span<const Matrix44f> skin = pose.skin;
    StepSoftTool(state, skin, source, /*swing=*/true, /*wait=*/true);
}

} // namespace whiteout::flakes
