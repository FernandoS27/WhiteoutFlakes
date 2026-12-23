// EditService's Fracture (EDIT_MODE_FRACTURE_DESIGN.md): the draft, its recording and its bake.

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/fracture_draft.h"
#include "edit/host/fracture_host.h"
#include "edit/host/edit_document_impl.h"
#include "edit/mesh_pose.h"
#include "edit/profile_edits.h"
#include "edit/sc2_entry.h"
#include "edit/scene_edits.h"
#include "edit/skin_pose.h"
#include "imgui_gizmo.h"
#include "io/wem/wem_import.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"

#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/ik.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

} // namespace

// ---- Fracture (EDIT_MODE_FRACTURE_DESIGN.md §3) -------------------------------------

namespace {

/// @p fr's settings as its history steps them, and one of its steps back.
edit::FractureStep StepOf(const WorkshopState::Fracture& fr) {
    return {fr.settings, fr.madeRig, fr.follow};
}

void PutStep(WorkshopState::Fracture& fr, edit::FractureStep step) {
    fr.settings = std::move(step.settings);
    fr.madeRig = step.madeRig;
    fr.follow = std::move(step.follow);
}

/// A refusal's catalog key's tail.
const char* FractureRefusalKey(wem::geom::fracture::Refusal refusal) {
    using wem::geom::fracture::Refusal;
    switch (refusal) {
    case Refusal::Missing:
        return "missing";
    case Refusal::Empty:
        return "empty";
    case Refusal::Cloth:
        return "cloth";
    case Refusal::Billboard:
        return "billboard";
    case Refusal::Repeated:
        return "repeated";
    case Refusal::NoPieces:
        return "no_pieces";
    case Refusal::TooMany:
        return "too_many";
    default:
        return "missing";
    }
}

} // namespace

void EditService::SetFractureSettings(const edit::FractureSettings& settings) {
    WorkshopState::Fracture& fr = Workshop().fracture;
    if (settings == fr.settings)
        return;
    if (const edit::EditSession* session = Session())
        fr.history.Push(StepOf(fr), session->Clock(), ToolPress());
    fr.settings = settings;
    fr.notice.clear();
    ++fr.generation;
}

void EditService::NewFracture() {
    WorkshopState::Fracture& fr = Workshop().fracture;
    const edit::EditSession* session = Session();
    if (!session)
        return;
    fr.history.Push(StepOf(fr), session->Clock());
    edit::FractureSettings& settings = fr.settings;
    settings.name.clear();
    settings.targets.clear();
    settings.planes.clear();
    settings.staticPlaces.clear();
    settings.freePlaces.clear();
    settings.blastSet = false;
    // The opened one's own material goes with it, not with the next.
    if (settings.insideMade) {
        settings.insideMade = false;
        settings.inside = wem::kInvalidIndex;
        settings.filling = 1;
    }
    fr.madeRig = ~0u;
    fr.pieces.clear();
    fr.outcome.Clear();
    fr.notice.clear();
    ++fr.generation;
    TouchWorkshop();
}

bool EditService::StepFracture(DocumentState& state, bool undo) {
    WorkshopState::Fracture& fr = state.workshop->fracture;
    edit::FractureStep step = StepOf(fr);
    const edit::JournalClock clock = state.edit->Clock();
    if (!(undo ? fr.history.Undo(step, clock) : fr.history.Redo(step, clock)))
        return false;
    PutStep(fr, std::move(step));
    fr.notice.clear();
    ++fr.generation;
    TouchWorkshop();
    return true;
}

void EditService::FollowFracture(DocumentState& state) {
    WorkshopState::Fracture& fr = state.workshop->fracture;
    const edit::EditSession& session = *state.edit;
    // Another session's settings are dropped by the tick.
    if (fr.session != session.Serial())
        return;
    edit::FractureStep step = StepOf(fr);
    // A Create, an Update or a Remove undone or redone, here or elsewhere.
    const bool stepped = fr.history.Follow(step, session.Clock());
    const std::vector<std::string> gone = edit::FollowFracture(session, step);
    const bool moved = !(step.settings == fr.settings);
    // What an edit took out of the settings comes back when it is undone.
    if (const edit::JournalClock clock = session.Clock(); !gone.empty() && !stepped && clock.redo == 0)
        fr.history.PushWith(StepOf(fr), clock);
    PutStep(fr, std::move(step));
    if (stepped) {
        fr.outcome.Clear();
        fr.notice.clear();
    }
    if (stepped || moved)
        ++fr.generation;
    if (gone.empty())
        return;
    std::string names;
    for (const std::string& name : gone)
        names += (names.empty() ? "" : ", ") + name;
    char line[320];
    std::snprintf(line, sizeof(line), i18n::tr("fracture.gone"), names.c_str());
    fr.notice = line;
}

void EditService::WaitFracture() {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    TickFracture(doc->state, 0.0f);
    // A landed job starts the one wished for meanwhile.
    WorkshopState::Fracture& fr = doc->state.workshop->fracture;
    while (fr.worker && fr.worker->Running()) {
        fr.worker->Wait();
        TickFracture(doc->state, 0.0f);
    }
}

void EditService::WaitFractureRecording() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    RunFracture(doc->state, 0.0f);
    impl_->fracture->fractureRecorder.Wait();
    RunFracture(doc->state, 0.0f);
}

void EditService::RunFracture(DocumentState& state, f32 dt) {
    WorkshopState::Fracture& fr = state.workshop->fracture;
    const bool ready = fr.simulate && fr.draft && fr.draft->result.ok() &&
                       fr.draft->made.clip < fr.draft->document.clips.size();
    if (!ready) {
        fr.recording.reset();
        return;
    }
    const edit::FractureDraft& draft = *fr.draft;
    // Asked once a draft, and again for another document's: the recorder
    // hashes the document to tell, and is every document's.
    if (fr.recordedFor != draft.generation || impl_->fracture->fractureRecordedSession != state.edit->Serial()) {
        fr.recordedFor = draft.generation;
        impl_->fracture->fractureRecordedSession = state.edit->Serial();
        impl_->fracture->fractureRecorder.Want(draft.document, draft.model, draft.made.clip, state.edit->Serial());
    }
    impl_->fracture->fractureRecorder.Poll();
    // Another draft's recording numbers other pieces.
    std::shared_ptr<const wem::BakeRun> run = impl_->fracture->fractureRecorder.OutOfDate() ? nullptr : impl_->fracture->fractureRecorder.Shared();
    if (run && run->recorded() == 0)
        run.reset();
    if (run != fr.recording) {
        fr.recording = run;
        fr.readout = run ? edit::ReadFractureRun(draft, *run, draft.physics.centre, draft.physics.radius)
                         : edit::FractureReadout{};
    }
    // It loops over the blast clip.
    const f32 end = std::max(draft.document.clips[draft.made.clip].duration, 0.0f);
    if (fr.playing && end > 0.0f) {
        fr.playhead += dt;
        if (fr.playhead > end)
            fr.playhead = std::fmod(fr.playhead, end);
    }
    fr.playhead = std::clamp(fr.playhead, 0.0f, end);
}

void EditService::SetFractureStatics(const std::vector<u8>& statics) {
    WorkshopState::Fracture& fr = Workshop().fracture;
    if (!fr.draft || !fr.draft->result.ok())
        return;
    edit::FractureSettings settings = fr.settings;
    edit::KeepStaticPlaces(*fr.draft, statics, settings);
    SetFractureSettings(settings);
}

void EditService::SetFracturePicksStatic(bool fixed) {
    WorkshopState::Fracture& fr = Workshop().fracture;
    if (!fr.draft || fr.pieces.empty())
        return;
    std::vector<u8> statics = fr.draft->statics;
    for (const u32 p : fr.pieces)
        if (p < statics.size())
            statics[p] = fixed ? 1 : 0;
    SetFractureStatics(statics);
}

void EditService::ApplyFractureRule(edit::StayRule rule) {
    WorkshopState::Fracture& fr = Workshop().fracture;
    if (!fr.draft || !fr.draft->result.ok())
        return;
    const edit::FractureDraft& draft = *fr.draft;
    if (rule == edit::StayRule::Below) {
        fr.heightArmed = !fr.heightArmed;
        if (!fr.heightArmed)
            return;
        fr.heightBase = draft.statics;
        fr.height = draft.low.z + 0.15f * (draft.high.z - draft.low.z);
        SetFractureStatics(edit::ApplyStayRule(draft, fr.heightBase, rule, fr.height, {}, 0.0f));
        return;
    }
    // The blast the rule reads is the one shown, set or not.
    const edit::EditSession* session = Session();
    Vector3f centre{0, 0, 0};
    f32 radius = 0.0f;
    if (!session || !edit::BlastOf(session->Document(), session->ModelIndex(), fr.settings, &draft, centre, radius))
        return;
    SetFractureStatics(edit::ApplyStayRule(draft, draft.statics, rule, fr.height, centre, radius));
}

void EditService::SetFractureHeight(f32 height) {
    WorkshopState::Fracture& fr = Workshop().fracture;
    fr.height = height;
    if (!fr.heightArmed || !fr.draft || !fr.draft->result.ok())
        return;
    SetFractureStatics(edit::ApplyStayRule(*fr.draft, fr.heightBase, edit::StayRule::Below, height, {}, 0.0f));
}

void EditService::SetFractureBlast(const Vector3f& centre, f32 radius) {
    edit::FractureSettings settings = Workshop().fracture.settings;
    settings.blastSet = true;
    settings.blastCentre = centre;
    settings.blastRadius = std::max(radius, 1e-3f);
    SetFractureSettings(settings);
}

namespace {

/// What the entry @p session just committed did to @p fr's settings, which
/// were @p was: undone and redone with it.
void StepWithCommit(WorkshopState::Fracture& fr, const edit::FractureStep& was, const edit::EditSession& session) {
    fr.history.PushWith(was, session.Clock());
    edit::FractureStep now = StepOf(fr);
    edit::AnchorFracture(session, now);
    PutStep(fr, std::move(now));
    fr.notice.clear();
}

/// The index of the rig whose id is @p id, or `kInvalidIndex`.
u32 RigIndexOf(const wem::Model& model, u32 id) {
    for (u32 r = 0; r < model.physics.rigs.size(); ++r)
        if (model.physics.rigs[r].id == id)
            return r;
    return wem::kInvalidIndex;
}

} // namespace

void EditService::CommitFracture() {
    Document* doc = documents_.Active();
    edit::EditSession* session = Session();
    if (!doc || !session || impl_->fracture->fractureBaker.Running())
        return;
    WorkshopState::Fracture& fr = doc->state.workshop->fracture;
    // The draft shown, of the document as it stands.
    if (!fr.draft || !fr.draft->result.ok() || fr.draft->generation != fr.generation ||
        fr.draft->revision != session->Revision())
        return;
    session->Settle();
    if (fr.bake && fr.draft->made.clip < fr.draft->document.clips.size()) {
        fr.baking = fr.draft;
        const edit::FractureDraft& draft = *fr.draft;
        impl_->fracture->fractureBaker.Start(draft.document, draft.model,
                             edit::FractureBakeClips(draft.document, draft.model, draft.made.clip), session->Serial(),
                             fr.recording);
        fr.outcome.Note(i18n::tr("fracture.baking"));
        return;
    }
    FinishFracture(doc->state, *fr.draft, fr.draft->document);
}

void EditService::PollFractureBake(DocumentState& state) {
    WorkshopState::Fracture& fr = state.workshop->fracture;
    if (!fr.baking || !impl_->fracture->fractureBaker.Done())
        return;
    const std::shared_ptr<const edit::FractureDraft> draft = std::move(fr.baking);
    fr.baking.reset();
    wem::Document after = draft->document;
    const edit::BakeWorker::Outcome outcome = impl_->fracture->fractureBaker.Poll(after);
    if (outcome.refused != nullptr) {
        fr.outcome.Refuse(i18n::tr(outcome.refused));
        return;
    }
    // The model moved while it baked: the draft is of what it was.
    if (outcome.session != state.edit->Serial() || draft->revision != state.edit->Revision()) {
        fr.outcome.Refuse(i18n::tr("fracture.refused.moved"));
        return;
    }
    FinishFracture(state, *draft, std::move(after));
}

void EditService::FinishFracture(DocumentState& state, const edit::FractureDraft& draft, wem::Document after) {
    edit::EditSession& session = *state.edit;
    WorkshopState::Fracture& fr = state.workshop->fracture;
    const bool update = fr.madeRig != ~0u;
    session.Settle();
    const edit::FractureStep before = StepOf(fr);
    // An Update that no longer wears the material the fracture made lets it go.
    if (update) {
        const wem::Model& was = session.Document().models[session.ModelIndex()];
        const u32 rig = RigIndexOf(was, fr.madeRig);
        if (rig != wem::kInvalidIndex && was.physics.rigs[rig].fracture->fillingMade)
            edit::DropFillingMaterial(after, session.ModelIndex(), was.physics.rigs[rig].fracture->inside);
    }
    edit::SceneImageEdit step;
    step.before = std::make_shared<const wem::Document>(session.Document());
    step.model = session.ModelIndex();
    step.addsNodes = true;
    step.addsMeshes = true;
    step.addsMaterials = after.models[step.model].materialSlots.size() !=
                         session.Document().models[step.model].materialSlots.size();
    step.addsClips = after.clips.size() != session.Document().clips.size();
    // Update removes the nodes it made before, so every node may move.
    step.renumbersNodes = true;
    step.after = std::make_shared<const wem::Document>(std::move(after));
    session.Document() = *step.after;
    // A scene image remaps no pick: what was picked is renumbered.
    session.Selection().Clear();
    session.MeshPicks().Clear();
    session.Commit(std::move(step));
    fr.madeRig = draft.made.rig;
    // A material it made is the model's from here: the settings name it, so the
    // next draft breaks into it rather than making another.
    {
        const wem::Model& now = session.Document().models[session.ModelIndex()];
        const u32 rig = RigIndexOf(now, fr.madeRig);
        if (rig != wem::kInvalidIndex && now.physics.rigs[rig].fracture->fillingMade) {
            fr.settings.filling = 0;
            fr.settings.inside = now.physics.rigs[rig].fracture->inside;
            fr.settings.insideMade = true;
        }
    }
    StepWithCommit(fr, before, session);
    fr.pieces.clear();
    char line[200];
    std::snprintf(line, sizeof(line), i18n::tr(update ? "fracture.status.updated" : "fracture.status.created"),
                  draft.result.pieces.size());
    fr.outcome.Done(line);
    // Said where the game has no physics of its own: StarCraft runs the clip.
    if (!fr.bake && draft.made.clip < draft.document.clips.size() &&
        wem::GameOf(draft.document.defaultProfile) != wem::Game::StarCraft) {
        std::snprintf(line, sizeof(line), i18n::tr("fracture.status.unbaked"),
                      draft.document.clips[draft.made.clip].name.c_str());
        fr.outcome.Add(line);
    }
    TouchWorkshop();
}

void EditService::RemoveFracture() {
    Document* doc = documents_.Active();
    edit::EditSession* session = Session();
    if (!doc || !session || impl_->fracture->fractureBaker.Running())
        return;
    WorkshopState::Fracture& fr = doc->state.workshop->fracture;
    const u32 model = session->ModelIndex();
    const u32 rig = RigIndexOf(session->Document().models[model], fr.madeRig);
    if (rig == wem::kInvalidIndex)
        return;
    session->Settle();
    const edit::FractureStep was = StepOf(fr);
    wem::Document after = session->Document();
    if (!edit::Unfracture(after, model, rig))
        return;
    edit::SceneImageEdit step;
    step.before = std::make_shared<const wem::Document>(session->Document());
    step.model = model;
    step.addsMeshes = true;
    step.addsMaterials = after.models[model].materialSlots.size() != session->Document().models[model].materialSlots.size();
    step.renumbersNodes = true;
    step.after = std::make_shared<const wem::Document>(std::move(after));
    // The material it made went with it: the settings make one again.
    const bool madeFilling = fr.settings.insideMade && step.addsMaterials;
    session->Document() = *step.after;
    session->Selection().Clear();
    session->MeshPicks().Clear();
    session->Commit(std::move(step));
    // The settings stay, a draft of a new fracture of what came back.
    if (fr.settings.insideMade) {
        fr.settings.insideMade = false;
        if (madeFilling) {
            fr.settings.inside = wem::kInvalidIndex;
            fr.settings.filling = 1;
        }
        ++fr.generation;
    }
    fr.madeRig = ~0u;
    StepWithCommit(fr, was, *session);
    fr.pieces.clear();
    fr.outcome.Done(i18n::tr("fracture.status.removed"));
    TouchWorkshop();
}

void EditService::OpenFracture(u32 rig) {
    Document* doc = documents_.Active();
    edit::EditSession* session = Session();
    if (!doc || !session)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    if (rig >= model.physics.rigs.size() || !model.physics.rigs[rig].fracture)
        return;
    WorkshopState::Fracture& fr = doc->state.workshop->fracture;
    // A draft in hand is a step back, not lost.
    fr.history.Push(StepOf(fr), session->Clock());
    edit::FractureStep opened{edit::SettingsOfFracture(session->Document(), session->ModelIndex(), rig),
                              model.physics.rigs[rig].id, {}};
    edit::AnchorFracture(*session, opened);
    PutStep(fr, std::move(opened));
    fr.pieces.clear();
    fr.outcome.Clear();
    fr.notice.clear();
    ++fr.generation;
    TouchWorkshop();
}

void EditService::CancelFractureBake() {
    impl_->fracture->fractureBaker.Cancel();
}

void EditService::WaitFractureBake() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    while (doc->state.workshop->fracture.baking && !impl_->fracture->fractureBaker.Done())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    PollFractureBake(doc->state);
}

void EditService::TickFracture(DocumentState& state, f32 dt) {
    WorkshopState& ws = *state.workshop;
    WorkshopState::Fracture& fr = ws.fracture;
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Workshop ||
        ws.tool != WorkshopState::Tool::Fracture || !state.edit)
        return;
    edit::EditSession& session = *state.edit;
    // Another session's settings name its meshes, not these.
    if (fr.session != session.Serial()) {
        // A gizmo mid-drag lets go with them.
        tools::ResetGizmo(tools::GizmoOwner::Workshop);
        if (fr.worker)
            fr.worker->Clear();
        if (fr.baking)
            impl_->fracture->fractureBaker.Cancel();
        const u64 generation = fr.generation + 1;
        fr = WorkshopState::Fracture{};
        fr.generation = generation;
        fr.session = session.Serial();
        fr.bake = wem::GameOf(session.Document().defaultProfile) == wem::Game::Warcraft;
    }
    PollFractureBake(state);
    if (!fr.worker)
        fr.worker = std::make_shared<edit::FractureWorker>();
    if (fr.worker->Poll()) {
        // The same break under other physics is the same pieces: what is
        // picked of them stays picked.
        const std::shared_ptr<const edit::FractureDraft> before = std::move(fr.draft);
        fr.draft = fr.worker->Draft();
        const bool same = before && fr.draft && before->result.ok() && fr.draft->result.ok() &&
                          before->revision == fr.draft->revision && before->settings.SameBreak(fr.draft->settings);
        if (!same) {
            fr.pieces.clear();
            fr.hovered = ~0u;
        }
        if (fr.draft && fr.draft->result.ok()) {
            char line[200];
            i18n::Format(line, sizeof(line), "fracture.status.draft", fr.draft->result.pieces.size(),
                         fr.draft->result.trianglesAfter,
                         static_cast<int>(fr.draft->result.trianglesAfter) -
                             static_cast<int>(fr.draft->result.trianglesBefore),
                         static_cast<double>(fr.draft->seconds));
            fr.status = line;
            // What was asked and what was made, and why they differ (NEXT §2.2).
            const wem::geom::fracture::FractureResult& made = fr.draft->result;
            // *Slices*: pieces a plane did not part, where it did not reach.
            if (fr.draft->settings.method != 0)
                i18n::Format(line, sizeof(line), "fracture.status.planes", made.planes.size(),
                             made.pieces.size(), made.split, made.joined);
            else
                i18n::Format(line, sizeof(line), "fracture.status.count", made.asked, made.pieces.size(),
                             made.split, made.merged, made.empty);
            fr.status += "\n";
            fr.status += line;
        } else if (fr.draft) {
            const std::string key = std::string("fracture.refused.") +
                                    FractureRefusalKey(fr.draft->result.refusal);
            fr.status = i18n::tr(key.c_str());
        }
        TouchWorkshop();
    }
    RunFracture(state, dt);
    if (fr.revision != session.Revision()) {
        fr.revision = session.Revision();
        ++fr.generation;
    }
    if (fr.asked == fr.generation)
        return;
    fr.asked = fr.generation;
    if (fr.settings.targets.empty()) {
        fr.worker->Clear();
        fr.draft.reset();
        fr.status.clear();
        TouchWorkshop();
        return;
    }
    // An opened fracture is drafted from the model with it taken out (§11.2):
    // its whole meshes shown again, or its pieces rejoined.
    const u32 model = session.ModelIndex();
    const u32 rig = fr.madeRig != ~0u ? RigIndexOf(session.Document().models[model], fr.madeRig) : wem::kInvalidIndex;
    if (fr.madeRig != ~0u && rig == wem::kInvalidIndex)
        fr.madeRig = ~0u;
    if (rig == wem::kInvalidIndex) {
        fr.worker->Want(session.Document(), model, fr.settings, fr.generation, session.Revision());
        return;
    }
    // The material it made stays: the draft breaks into it again.
    wem::Document base = session.Document();
    edit::Unfracture(base, model, rig, true);
    fr.worker->Want(base, model, fr.settings, fr.generation, session.Revision());
}

bool EditService::FeedFracture(DocumentState& state, renderer::model::Actor& actor) {
    const WorkshopState& ws = *state.workshop;
    WorkshopState::Fracture& fr = state.workshop->fracture;
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Workshop ||
        ws.tool != WorkshopState::Tool::Fracture || ws.builtPreview == 0 || !fr.draft ||
        ws.previewDrawn.NodeHandles().empty())
        return false;
    const edit::FractureDraft& draft = *fr.draft;
    const wem::Document& display = draft.display;
    const wem::Model& model = display.models[draft.model];
    // The exploded view (§3.2): each piece out from the targets' middle.
    std::vector<edit::NodeDelta> deltas;
    if (fr.exploded > 0.0f) {
        const Vector3f middle = (draft.low + draft.high) * 0.5f;
        for (const wem::geom::fracture::FracturePiece& piece : draft.result.pieces) {
            if (piece.node >= model.nodes.size())
                continue;
            Vector3f out = (piece.centroid - middle) * fr.exploded;
            const u32 parent = model.nodes.nodes[piece.node].parent;
            // The delta is in the parent's space.
            if (parent < model.nodes.size()) {
                const Quaternion turn = model.nodes.worldBind(parent).rotation;
                out = wem::Rotate(Quaternion{-turn.x, -turn.y, -turn.z, turn.w}, out);
            }
            edit::NodeDelta delta;
            delta.node = piece.node;
            delta.translation = out;
            deltas.push_back(delta);
        }
    }
    edit::NodePose pose;
    fr.posed.clear();
    if (fr.simulate && fr.recording) {
        // Simulate (§10): the recording at the playhead, which poses the
        // display copy as it poses the draft, their nodes being the same.
        wem::Pose played;
        edit::PoseFractureRun(draft, *fr.recording, fr.playhead, played);
        fr.posed = played.skinning;
        pose.skin = std::move(played.skinning);
        pose.frame = std::move(played.frame);
    } else {
        edit::PoseTime rest;
        rest.globals = false;
        rest.bind = true;
        pose = edit::PoseNodes(display, draft.model, rest, deltas);
    }
    // An `.m3` actor's rigid stage waits here, so the pieces' bones are fed too.
    const bool held = (actor.pausedNativeStages & static_cast<u8>(renderer::model::NativeStage::Rigid)) != 0;
    actor.hostOverrides =
        ws.previewDrawn.PoseOverrides(display, draft.model, pose, ws.previewDrawn.Targets(actor), held);
    actor.hostDeforms.clear();
    // The tints (§7.2): a piece's shade, brighter while hovered. With *Start*
    // open and a staggered release, a dynamic piece's says when it lets go.
    actor.geosetColorScales.clear();
    const std::vector<f32>& releases = draft.made.releases;
    const bool byRelease = fr.blastShown && fr.posed.empty() &&
                           draft.physics.release != edit::FractureRelease::AllAtOnce && draft.physics.over > 0.0f;
    if (fr.show == 0)
        for (u32 m = 0; m < draft.pieceOfMesh.size() && m < ws.previewDrawn.Parts().size(); ++m) {
            const u32 p = draft.pieceOfMesh[m];
            if (p == ~0u)
                continue;
            Vector3f colour = edit::PieceColour(draft.shade[p], draft.statics[p] != 0);
            if (byRelease && draft.statics[p] == 0 && p < releases.size())
                colour = edit::ReleaseColour(releases[p] / draft.physics.over, draft.shade[p]);
            if (p == fr.hovered)
                colour = Vector3f(std::min(1.0f, colour.x * 1.3f + 0.1f), std::min(1.0f, colour.y * 1.3f + 0.1f),
                                  std::min(1.0f, colour.z * 1.3f + 0.1f));
            for (const u32 g : ws.previewDrawn.Parts()[m])
                actor.geosetColorScales.push_back({static_cast<i32>(g), colour});
        }
    return true;
}

bool EditService::FractureBaking() const {
    return impl_->fracture->fractureBaker.Running();
}

f32 EditService::FractureBakeProgress() const {
    return impl_->fracture->fractureBaker.Progress();
}

bool EditService::FractureRecording() const {
    return impl_->fracture->fractureRecorder.Running();
}

} // namespace whiteout::flakes
