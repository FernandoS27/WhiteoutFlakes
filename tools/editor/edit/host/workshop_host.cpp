// EditService's Workshop: the donor, the equivalence and the transfer
// (anim_transfer.h), the preview a rebuild stages from them, and the scene
// tools (scene_edits.h).

#include "edit/edit_document.h"

#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_clips.h"
#include "edit/anim_entries.h"
#include "edit/anim_layers.h"
#include "edit/bone_reduce_tool.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/fracture_draft.h"
#include "edit/host/curve_fit_host.h"
#include "edit/key_reduce_tool.h"
#include "edit/profile_edits.h"
#include "edit/scene_edits.h"
#include "edit/skin_pose.h"
#include "edit/tool_history.h"
#include "edit/workshop_donor.h"
#include "io/wem/wem_import.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <whiteout/models/wem/anim/m3_math.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// The rig a donor is restated as: the edited model's (S3.3).
wem::RigConvention DonorRig(const edit::EditSession* session) {
    return session && session->ModelIndex() < session->Document().models.size()
               ? session->Document().models[session->ModelIndex()].nodes.rig
               : wem::RigConvention::PivotRelative;
}

/// @p ws's equivalence for @p session as it stands: remade, with the hand's
/// changes laid over it by name, whenever the session or its numbering moved.
const edit::NodeEquivalence& EnsureMap(WorkshopState& ws, const edit::EditSession& session) {
    if (!ws.donor || ws.donorModel >= ws.donor->models.size() ||
        session.ModelIndex() >= session.Document().models.size()) {
        ws.map = {};
        ws.mapSession = 0;
        return ws.map;
    }
    if (ws.mapSession == session.Serial() && ws.mapNumbering == session.Numbering())
        return ws.map;
    const wem::Model& ours = session.Document().models[session.ModelIndex()];
    const wem::Model& donor = ws.donor->models[ws.donorModel];
    ws.map = edit::EquivalenceWithManual(ours, donor, ws.manual);
    ws.mapSession = session.Serial();
    ws.mapNumbering = session.Numbering();
    return ws.map;
}

/// Why @p donor could not be read, with what its reader said.
std::string DonorRefused(const edit::DonorModel& donor) {
    const char* why = i18n::tr(donor.refusal ? donor.refusal : "merge.refused.failed");
    return donor.detail.empty() ? std::string(why) : i18n::Formatted("app.label_value", why, donor.detail.c_str());
}

/// The donor animation a fresh donor previews: its Stand when it has one, its
/// first animation otherwise.
u32 FirstPreview(const wem::Document& donor, u32 model) {
    const std::vector<u32> clips = edit::TransferableClips(donor, model);
    for (const u32 c : clips) {
        std::string name = donor.clips[c].name;
        for (char& ch : name)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (name.rfind("stand", 0) == 0)
            return c;
    }
    return clips.empty() ? ~0u : clips.front();
}

} // namespace

edit::BoneReduceState& EditService::BoneReduce() {
    return Workshop().bones;
}

WorkshopState& EditService::Workshop() {
    if (Document* doc = documents_.Active())
        return *doc->state.workshop;
    return *noWorkshop_;
}

const WorkshopState& EditService::Workshop() const {
    if (const Document* doc = documents_.Active())
        return *doc->state.workshop;
    return *noWorkshop_;
}

// ---- Undo and redo (EDIT_MODE_REFINEMENT_PLAN.md §4.3) ------------------------------

namespace {

/// The document the Workshop's tool is up on, or null.
DocumentState* WorkshopUp(DocumentManager& documents) {
    Document* doc = documents.Active();
    return doc && doc->state.edit && doc->state.mode == ViewerMode::Edit && doc->state.workspace == Workspace::Workshop
               ? &doc->state
               : nullptr;
}

/// @p state's tool's own history, asked whose the next step is.
edit::StepOwner OwnerOf(const DocumentState& state, bool undo) {
    const edit::JournalClock clock = state.edit->Clock();
    const auto next = [&](const auto& history) { return undo ? history.NextUndo(clock) : history.NextRedo(clock); };
    switch (state.workshop->tool) {
    case WorkshopState::Tool::Fracture:
        return next(state.workshop->fracture.history);
    case WorkshopState::Tool::AnimTransfer:
        return next(state.workshop->transferSteps);
    case WorkshopState::Tool::AnimLayers:
        return next(state.workshop->layersSteps);
    default:
        return next(edit::ToolHistory<int>{});
    }
}

edit::TransferStep TransferOf(const WorkshopState& ws) {
    return {ws.donor,    ws.donorModel, ws.donorName, ws.donorPath,  ws.manual,
            ws.allClips, ws.picked,     ws.options,   ws.previewClip};
}

void PutTransfer(WorkshopState& ws, edit::TransferStep step) {
    ws.donor = std::move(step.donor);
    ws.donorModel = step.donorModel;
    ws.donorName = std::move(step.donorName);
    ws.donorPath = std::move(step.donorPath);
    ws.manual = std::move(step.manual);
    ws.allClips = step.allClips;
    ws.picked = std::move(step.picked);
    ws.options = std::move(step.options);
    ws.previewClip = step.previewClip;
    ws.mapSession = 0;
    ws.status.Clear();
}

edit::LayersStep LayersOf(const WorkshopState& ws) {
    return {ws.layering, ws.layersFollow, ws.layersSelected, ws.layersName};
}

void PutLayers(WorkshopState& ws, edit::LayersStep step) {
    ws.layering = std::move(step.layering);
    ws.layersFollow = std::move(step.follow);
    ws.layersSelected = step.selected;
    ws.layersName = std::move(step.name);
}

/// Anim Layers' animations brought to the model as it stands, with what was
/// done to the layers before that a step, and the renumbering none.
void FollowLayers(WorkshopState& ws, const edit::EditSession& session, u64 press) {
    ws.layersSteps.Look(LayersOf(ws), session.Clock(), press);
    edit::FollowLayering(ws.layersFollow, session, ws.layering);
    ws.layersSteps.Moved(LayersOf(ws));
}

/// A tool's name in the catalog: what its settings' step is called.
const char* StepToolKey(WorkshopState::Tool tool) {
    switch (tool) {
    case WorkshopState::Tool::Fracture:
        return "workshop.tool.fracture";
    case WorkshopState::Tool::AnimTransfer:
        return "workshop.tool.anim_transfer";
    default:
        return "workshop.tool.anim_layers";
    }
}

} // namespace

u64 EditService::ToolPress() {
    if (ImGui::GetCurrentContext() == nullptr)
        return 0;
    const ImGuiIO& io = ImGui::GetIO();
    for (int b = 0; b < ImGuiMouseButton_COUNT; ++b)
        if (io.MouseDown[b] || io.MouseReleased[b])
            return std::bit_cast<u64>(io.MouseClickedTime[b]);
    return 0;
}

edit::StepOwner EditService::NextStep(bool undo) const {
    if (const DocumentState* up = WorkshopUp(documents_))
        return OwnerOf(*up, undo);
    const Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return edit::StepOwner::None;
    const edit::EditSession& session = *doc->state.edit;
    return (undo ? session.CanUndo() : session.CanRedo()) ? edit::StepOwner::Model : edit::StepOwner::None;
}

std::string EditService::StepLabel(bool undo) const {
    const Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return {};
    if (NextStep(undo) == edit::StepOwner::Tool)
        return i18n::Formatted("edit.step.settings", i18n::tr(StepToolKey(doc->state.workshop->tool)));
    return undo ? doc->state.edit->UndoLabel() : doc->state.edit->RedoLabel();
}

bool EditService::UndoStep() {
    return TakeStep(true);
}

bool EditService::RedoStep() {
    return TakeStep(false);
}

bool EditService::TakeStep(bool undo) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    FollowWorkshop();
    if (NextStep(undo) == edit::StepOwner::Tool) {
        switch (doc->state.workshop->tool) {
        case WorkshopState::Tool::Fracture:
            return StepFracture(doc->state, undo);
        case WorkshopState::Tool::AnimTransfer: {
            WorkshopState& ws = *doc->state.workshop;
            edit::TransferStep step = TransferOf(ws);
            if (!ws.transferSteps.Step(step, doc->state.edit->Clock(), undo))
                return false;
            PutTransfer(ws, std::move(step));
            TouchWorkshop();
            return true;
        }
        case WorkshopState::Tool::AnimLayers: {
            WorkshopState& ws = *doc->state.workshop;
            edit::LayersStep step = LayersOf(ws);
            if (!ws.layersSteps.Step(step, doc->state.edit->Clock(), undo))
                return false;
            PutLayers(ws, std::move(step));
            FollowLayers(ws, *doc->state.edit, 0);
            TouchWorkshop();
            return true;
        }
        default:
            return false;
        }
    }
    const bool stepped = undo ? doc->state.edit->Undo() : doc->state.edit->Redo();
    // What the step's own edit did to the tool's settings goes with it.
    FollowWorkshop();
    return stepped;
}

void EditService::FollowWorkshop() {
    DocumentState* up = WorkshopUp(documents_);
    if (!up)
        return;
    WorkshopState& ws = *up->workshop;
    const edit::EditSession& session = *up->edit;
    FollowFracture(*up);
    edit::FollowScope(ws.reduce, session);
    edit::FollowScope(ws.fit, session);
    FollowLayers(ws, session, ToolPress());
    const edit::IndexRef baked[] = {{edit::HandleKind::Clip, &ws.layersBaked}};
    ws.layersBakedFollow.Follow(session, baked);
    if (ws.tool == WorkshopState::Tool::AnimTransfer)
        ws.transferSteps.Look(TransferOf(ws), session.Clock(), ToolPress());
}

void EditService::WatchWorkshop() {
    DocumentState* up = WorkshopUp(documents_);
    if (!up)
        return;
    WorkshopState& ws = *up->workshop;
    const edit::JournalClock clock = up->edit->Clock();
    if (ws.tool == WorkshopState::Tool::AnimTransfer)
        ws.transferSteps.Look(TransferOf(ws), clock, ToolPress());
    else if (ws.tool == WorkshopState::Tool::AnimLayers)
        ws.layersSteps.Look(LayersOf(ws), clock, ToolPress());
}

bool EditService::PickWorkshopDonor(const std::filesystem::path& file) {
    return AdoptWorkshopDonor(
        edit::LoadDonorModel(file, service_.Scene().ActiveContentProvider(), true, DonorRig(Session())),
        io::PathToUtf8(file));
}

bool EditService::PickWorkshopDonorFromStorage(const std::string& archivePath,
                                               const std::shared_ptr<io::IContentProvider>& provider) {
    if (!provider)
        return false;
    return AdoptWorkshopDonor(
        edit::LoadStorageDonor(archivePath, *provider, true, DonorRig(Session()), &service_.Loader().Sc2Catalog()),
        archivePath);
}

bool EditService::AdoptWorkshopDonor(edit::DonorModel donor, const std::string& from) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    WorkshopState& ws = *doc->state.workshop;
    if (!donor.ok()) {
        ws.status.Refuse(DonorRefused(donor));
        SetStatus(ws.status.text());
        std::fprintf(stderr, "[viewer] Workshop: %s refused: %s\n", from.c_str(), ws.status.text().c_str());
        return false;
    }
    // The pairs made by hand stay where the new one has the nodes they name.
    const edit::EditSession& session = *doc->state.edit;
    if (ws.donor && ws.donorModel < ws.donor->models.size() && donor.model < donor.document->models.size())
        ws.manual = edit::CarryManual(session.Document().models[session.ModelIndex()],
                                      ws.donor->models[ws.donorModel], donor.document->models[donor.model], ws.manual);
    else
        ws.manual.clear();
    ws.donor = std::move(donor.document);
    ws.donorModel = donor.model;
    ws.donorName = std::move(donor.name);
    ws.donorPath = from;
    ws.picked.clear();
    ws.mapSession = 0;
    ws.previewClip = FirstPreview(*ws.donor, ws.donorModel);
    ws.status.Clear();
    if (!ws.manual.empty()) {
        char line[160];
        std::snprintf(line, sizeof(line), i18n::tr("workshop.donor.kept"), static_cast<unsigned>(ws.manual.size()));
        ws.status.Done(line);
    }
    const edit::NodeEquivalence& map = EnsureMap(ws, session);
    std::printf("[viewer] Workshop: donor %s, %u of %zu nodes matched\n", ws.donorName.c_str(), map.matched(),
                map.source.size());
    TouchWorkshop();
    return true;
}

void EditService::ClearWorkshopDonor() {
    WorkshopState& ws = Workshop();
    ws.donor.reset();
    ws.donorName.clear();
    ws.donorPath.clear();
    ws.manual.clear();
    ws.picked.clear();
    ws.map = {};
    ws.mapSession = 0;
    ws.previewClip = ~0u;
    ws.status.Clear();
    TouchWorkshop();
}

const edit::NodeEquivalence& EditService::WorkshopMap() {
    Document* doc = documents_.Active();
    WorkshopState& ws = Workshop();
    if (!doc || !doc->state.edit) {
        ws.map = {};
        return ws.map;
    }
    return EnsureMap(ws, *doc->state.edit);
}

void EditService::SetWorkshopSource(u32 node, u32 source) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    const edit::EditSession& session = *doc->state.edit;
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    if (node >= tree.size())
        return;
    WorkshopState& ws = *doc->state.workshop;
    const std::string& name = tree.nodes[node].name;
    bool found = false;
    for (auto& [manualName, manualSource] : ws.manual)
        if (manualName == name) {
            manualSource = source;
            found = true;
        }
    if (!found)
        ws.manual.emplace_back(name, source);
    ws.mapSession = 0;
    TouchWorkshop();
}

void EditService::RematchWorkshop() {
    WorkshopState& ws = Workshop();
    ws.manual.clear();
    ws.mapSession = 0;
    TouchWorkshop();
}

void EditService::ClearWorkshopMatch() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    const edit::EditSession& session = *doc->state.edit;
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    WorkshopState& ws = *doc->state.workshop;
    ws.manual.clear();
    for (u32 n = 0; n < tree.size(); ++n)
        if (edit::TransfersNode(tree.nodes[n]))
            ws.manual.emplace_back(tree.nodes[n].name, wem::kInvalidNode);
    ws.mapSession = 0;
    TouchWorkshop();
}

void EditService::TouchWorkshop() {
    WorkshopState& ws = Workshop();
    // 0 means "no preview", so the serial never lands on it.
    if (++ws.serial == 0)
        ws.serial = 1;
}

bool EditService::RunWorkshopTransfer() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    if (!ws.donor) {
        ws.status.Refuse(i18n::tr("workshop.refused.no_donor"));
        return false;
    }
    if (!ws.allClips && ws.picked.empty()) {
        ws.status.Refuse(i18n::tr("workshop.refused.no_clips"));
        return false;
    }
    session.Settle();
    const edit::NodeEquivalence& map = EnsureMap(ws, session);
    edit::AnimTransferOptions options = ws.options;
    options.clips = ws.allClips ? std::vector<u32>{} : ws.picked;
    edit::AnimTransferReport report;
    edit::AnimTransferEdit step = edit::TransferAnimationsEdit(session.Document(), session.ModelIndex(), *ws.donor,
                                                               ws.donorModel, map, options, &report);
    if (!report.ok()) {
        ws.status.Refuse(i18n::tr(report.refusal));
        return false;
    }
    session.Commit(std::move(step));
    char line[256];
    i18n::Format(line, sizeof(line), "workshop.transferred", report.added, report.replaced,
                 report.removed, report.keys);
    ws.status.Done(line);
    if (std::abs(report.facingDegrees) > 0.5f || std::abs(report.heightRatio - 1.0f) > 0.005f) {
        const f32 facing = std::abs(report.facingDegrees) < 0.5f ? 0.0f : report.facingDegrees;
        i18n::Format(line, sizeof(line), "workshop.fitted", facing, report.heightRatio);
        ws.status.Add(line);
    }
    std::printf("[viewer] Workshop: %s\n", ws.status.text().c_str());
    TouchWorkshop();
    return true;
}

bool EditService::BakeWorkshopLayers(bool replace) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    session.Settle();
    const u32 model = session.ModelIndex();
    FollowLayers(ws, session, ToolPress());
    if (const char* refusal = edit::LayerBakeRefusal(session.Document(), model, ws.layering, ws.layersName)) {
        ws.layersStatus.Refuse(i18n::tr(refusal));
        return false;
    }
    if (replace && edit::LayersUse(ws.layering, ws.layersBaked)) {
        ws.layersStatus.Refuse(i18n::tr("layers.rebake.source"));
        return false;
    }
    edit::ClipAddEdit made = edit::BakeLayers(session.Document(), model, ws.layering, ws.layersName);
    if (made.empty())
        return false;
    usize keys = 0;
    for (const wem::SubTrack& track : made.clip.containers.front().subTracks)
        keys += track.times.size();
    char line[256];
    i18n::Format(line, sizeof(line), "layers.baked", made.clip.name.c_str(),
                 static_cast<unsigned>(made.clip.containers.front().subTracks.size()), static_cast<unsigned>(keys));
    replace = replace && ws.layersBaked < session.Document().clips.size();
    if (replace) {
        session.BeginGroup(i18n::tr("layers.rebake"));
        session.Commit(edit::RemoveClip(session.Document(), model, ws.layersBaked));
    }
    session.Commit(std::move(made));
    if (replace)
        session.EndGroup();
    ws.layersBaked = static_cast<u32>(session.Document().clips.size()) - 1;
    FollowLayers(ws, session, 0);
    ws.layersStatus.Done(line);
    std::printf("[viewer] Workshop: %s\n", ws.layersStatus.text().c_str());
    return true;
}

bool EditService::ApplyKeyReduce() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    edit::KeyReduceState& reduce = doc->state.workshop->reduce;
    session.Settle();
    if (!edit::CurrentRun(reduce.result, session.Serial(), session.Revision(), reduce.serial)) {
        reduce.status.Refuse(i18n::tr("keyreduce.refused.stale"));
        return false;
    }
    const wem::KeyReduceReport& report = reduce.result.report;
    if (report.keysAfter >= report.keysBefore) {
        reduce.status.Refuse(i18n::tr("keyreduce.refused.nothing"));
        return false;
    }
    edit::AnimEdit step = edit::ApplyKeyReduction(session.Document(), session.ModelIndex(), reduce.result);
    session.Commit(std::move(step));
    char line[256];
    i18n::Format(line, sizeof(line), "keyreduce.applied",
                 static_cast<unsigned long long>(report.keysBefore),
                 static_cast<unsigned long long>(report.keysAfter), report.maxError);
    reduce.status.Done(line);
    reduce.rest = {session.Serial(), session.Revision(), reduce.serial};
    std::printf("[viewer] Workshop: %s\n", reduce.status.text().c_str());
    TouchWorkshop();
    return true;
}

void EditService::SeekWorkshopLayers(u32 ms) {
    WorkshopState& ws = Workshop();
    ws.layersMs = ms;
    ws.layersCarryMs = 0.0f;
    ws.layersPinnedMs = ~0u;
}

void EditService::TickWorkshopLayers(DocumentState& state, renderer::model::Actor& actor, f32 dt) {
    WorkshopState& ws = *state.workshop;
    const edit::EditSession& session = *state.edit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    FollowLayers(ws, session, ToolPress());
    const u32 length = edit::LayeringMs(document, ws.layering);
    const bool playing = !playback_.IsPaused();
    if (playing && length > 0) {
        ws.layersCarryMs += dt * 1000.0f;
        const u32 step = static_cast<u32>(ws.layersCarryMs);
        ws.layersCarryMs -= static_cast<f32>(step);
        const u32 next = ws.layersMs + step;
        ws.layersMs = next > length ? next % length : next;
    }
    ws.layersMs = std::min(ws.layersMs, length);

    // The actor's own sequence is the main's, for the tracks the pose feed does
    // not write. Pinned where the two part — another actor or sequence, a
    // scrub, a wrap — and played on by the scene's clock in between; every
    // frame while the main's bar plays it at another speed or backwards,
    // which the scene's clock cannot.
    const i32 sequence = state.drawn->Sequence(document, model, session.DrawnProfile(), ws.layering.main.clip);
    // The pose feed's map onto the actor's nodes, which only the workspaces
    // that pose the model keep: made here once the tool is up.
    if (state.drawn->NodeHandles().empty() || state.drawn->NodeNumbering() != session.Numbering()) {
        state.drawn->MapNodes(document, model, session.DrawnProfile());
        state.drawn->SetNodeNumbering(session.Numbering());
    }
    const std::optional<f64> at = edit::MainClipMsAt(document, ws.layering, ws.layersMs);
    const u32 mainMs = at ? static_cast<u32>(std::llround(*at)) : 0;
    const edit::LayerBar& bar = ws.layering.main.bar;
    const bool clocked = std::abs(bar.scale - 1.0f) < 1e-4f && !bar.reversed;
    const bool parted = !ws.layersPinned || ws.layersActor != actor.handle || ws.layersSequence != sequence ||
                        ws.layersPinnedMs == ~0u ||
                        (playing && clocked ? mainMs < ws.layersPinnedMs : mainMs != ws.layersPinnedMs);
    if (parted && at) {
        edit::PoseRequest request;
        request.sequence = sequence;
        request.ms = mainMs;
        edit::PoseActorAt(actor, request);
    }
    ws.layersPinned = true;
    ws.layersActor = actor.handle;
    ws.layersSequence = sequence;
    ws.layersPinnedMs = mainMs;
    // The global loops on the output's clock while it stands, as the pose feed
    // reads them; the scene's while it plays.
    if (playing)
        actor.globalClockMs.reset();
    else
        actor.globalClockMs = static_cast<i32>(ws.layersMs);
    actor.globalClockHoldsEnd = false;
}

u32 EditService::WantedWorkshopPreview(const DocumentState& state) const {
    const WorkshopState& ws = *state.workshop;
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Workshop || !state.edit)
        return 0;
    if (ws.tool == WorkshopState::Tool::Fracture) {
        // The draft's pieces in the meshes' place, once there is one; drawn
        // again as *Show* changes.
        const WorkshopState::Fracture& fr = ws.fracture;
        if (!fr.draft || !fr.draft->result.ok())
            return 0;
        return static_cast<u32>((fr.draft->generation * 2 + fr.show) % 0x7FFFFFFEu) + 1;
    }
    if (ws.tool == WorkshopState::Tool::SceneRescale)
        return ws.rescalePreview && ws.rescaleFactor > 0.0f && ws.rescaleFactor != 1.0f ? ws.serial : 0;
    if (ws.tool == WorkshopState::Tool::ReduceKeys) {
        const edit::KeyReduceState& reduce = ws.reduce;
        const edit::EditSession& session = *state.edit;
        return reduce.showReduced && edit::ShownRun(reduce.result, session.Serial(), session.Revision())
                   ? ws.serial
                   : 0;
    }
    if (ws.tool == WorkshopState::Tool::FitCurves)
        return WantedCurveFitPreview(ws, *state.edit);
    if (!ws.preview || ws.tool != WorkshopState::Tool::AnimTransfer || !ws.donor ||
        ws.previewClip >= ws.donor->clips.size())
        return 0;
    return ws.serial;
}

void EditService::StageWorkshopPreview(DocumentState& state, wem::Document& staged) {
    WorkshopState& ws = *state.workshop;
    ws.previewSequence = -1;
    ws.builtPreview = WantedWorkshopPreview(state);
    if (ws.builtPreview == 0)
        return;
    if (ws.tool == WorkshopState::Tool::SceneRescale) {
        wem::RescaleScene(staged, ws.rescaleFactor);
        return;
    }
    if (ws.tool == WorkshopState::Tool::Fracture) {
        const edit::FractureDraft& draft = *ws.fracture.draft;
        staged = draft.display;
        edit::StageDrawnSet(staged, state.edit->Profile());
        // *Colours*: the pieces drawn plain, so the tint is their colour. An
        // `.m3` batch draws nothing without a material: there they wear one
        // plain material of the copy's own.
        if (ws.fracture.show == 0 && draft.model < staged.models.size()) {
            const wem::ProfileId drawn = state.edit->DrawnProfile();
            const u32 plain = wem::IsStarCraft(drawn) ? edit::AddPlainPieceMaterial(staged, draft.model, drawn)
                                                      : wem::kInvalidIndex;
            for (u32 m = 0; m < draft.pieceOfMesh.size() && m < staged.models[draft.model].meshes.size(); ++m)
                if (draft.pieceOfMesh[m] != ~0u)
                    for (wem::MeshSection& section : staged.models[draft.model].meshes[m].sections)
                        section.materialSlot = plain;
        }
        return;
    }
    if (ws.tool == WorkshopState::Tool::ReduceKeys) {
        // The run's clips over the copy: the same revision, so the same clips.
        const edit::KeyReduceRun& run = ws.reduce.result;
        for (const u32 c : run.clips) {
            if (c < staged.clips.size() && c < run.reduced->clips.size())
                staged.clips[c].containers = run.reduced->clips[c].containers;
        }
        return;
    }
    if (ws.tool == WorkshopState::Tool::FitCurves) {
        StageCurveFitPreview(ws, staged);
        return;
    }
    const edit::EditSession& session = *state.edit;
    const edit::NodeEquivalence& map = EnsureMap(ws, session);
    edit::AnimTransferOptions options = ws.options;
    options.clips = {ws.previewClip};
    options.mode = edit::TransferMode::Add;
    // A reduction within the tolerance is nothing to see, and costs a rebuild.
    options.reduceDegrees = 0.0f;
    const edit::AnimTransferReport report =
        edit::TransferAnimations(staged, session.ModelIndex(), *ws.donor, ws.donorModel, map, options);
    if (!report.ok() || report.landed.empty())
        return;
    const i32 landed = state.drawn->Sequence(staged, session.ModelIndex(), session.DrawnProfile(),
                                             report.landed.front());
    if (landed >= 0)
        ws.previewSequence = landed;
}

// ---- The scene tools (scene_edits.h) ------------------------------------------------

bool EditService::RescaleScene(f32 factor) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    if (!std::isfinite(factor) || factor <= 0.0f || factor == 1.0f) {
        ws.rescaleStatus.Refuse(i18n::tr("rescale.refused.factor"));
        return false;
    }
    session.Settle();
    wem::SceneRescaleResult result;
    edit::SceneImageEdit step = edit::RescaleSceneEdit(session.Document(), session.ModelIndex(), factor, &result);
    if (step.empty()) {
        ws.rescaleStatus.Refuse(i18n::tr("rescale.refused.factor"));
        return false;
    }
    session.Commit(std::move(step));
    char line[256];
    if (wem::IsStarCraft(session.DrawnProfile()))
        i18n::Format(line, sizeof(line), "rescale.done.sc2", static_cast<double>(factor),
                     result.rescale.verticesScaled, result.rescale.nodesScaled);
    else
        i18n::Format(line, sizeof(line), "rescale.done", static_cast<double>(factor),
                     result.rescale.verticesScaled, result.rescale.nodesScaled, result.framesScaled);
    ws.rescaleStatus.Done(line);
    // The next press starts from the model as it now is.
    ws.rescaleFactor = 1.0f;
    std::printf("[viewer] Workshop: %s\n", ws.rescaleStatus.text().c_str());
    TouchWorkshop();
    return true;
}

bool EditService::ApplyBoneReduce() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    edit::BoneReduceState& bones = doc->state.workshop->bones;
    session.Settle();
    if (!edit::CurrentRun(bones.result, session.Serial(), session.Revision(), bones.serial)) {
        bones.status.Refuse(i18n::tr("bonereduce.refused.stale"));
        return false;
    }
    const wem::skinning::BoneReducePlan& plan = *bones.result.plan;
    edit::SceneImageEdit step = edit::ReduceBonesEdit(session.Document(), session.ModelIndex(), plan);
    if (step.empty()) {
        bones.status.Refuse(i18n::tr("bonereduce.none"));
        return false;
    }
    // Every node past the first dropped one moved down.
    session.Selection().Clear();
    session.MeshPicks().Clear();
    session.Commit(std::move(step));
    char line[256];
    i18n::Format(line, sizeof(line), "bonereduce.applied", static_cast<unsigned>(plan.dropped.size()),
                 static_cast<unsigned>(plan.bonesAfter));
    bones.status.Done(line);
    bones.rest = {session.Serial(), session.Revision(), bones.serial};
    std::printf("[viewer] Workshop: %s\n", bones.status.text().c_str());
    TouchWorkshop();
    return true;
}

bool EditService::MergeSceneModel(const std::filesystem::path& file, bool quick) {
    edit::DonorModel donor = edit::LoadDonorModel(file, service_.Scene().ActiveContentProvider(), /*needNodes=*/false,
                                                  DonorRig(Session()));
    // Its loose textures, where the edited model's folder finds them.
    if (const Document* doc = documents_.Active(); doc && donor.ok()) {
        auto rebased = std::make_shared<wem::Document>(*donor.document);
        edit::RebaseDonorTextures(*rebased, file, doc->state.modelPath);
        donor.document = std::move(rebased);
    }
    return MergeSceneDonor(std::move(donor), io::PathToUtf8(file), quick);
}

bool EditService::MergeSceneModelFromStorage(const std::string& archivePath,
                                             const std::shared_ptr<io::IContentProvider>& provider, bool quick) {
    if (!provider)
        return false;
    return MergeSceneDonor(edit::LoadStorageDonor(archivePath, *provider, /*needNodes=*/false, DonorRig(Session()),
                                                  &service_.Loader().Sc2Catalog()),
                           archivePath, quick);
}

edit::DonorModel EditService::DonorFromTab(i32 tab, bool needNodes) const {
    const Document* doc = documents_.At(tab);
    if (!doc)
        return {};
    // The buffer as it stands, edits unsaved or not; then what the tab was
    // opened from.
    const wem::RigConvention rig = DonorRig(Session());
    if (doc->state.edit)
        return edit::DonorFromDocument(doc->state.edit->Document(), doc->title, needNodes, rig);
    if (doc->state.interchangeDocument)
        return edit::DonorFromDocument(doc->state.interchangeDocument->document, doc->title, needNodes, rig);
    std::error_code error;
    if (!std::filesystem::exists(doc->state.modelPath, error) && doc->provider)
        return edit::LoadStorageDonor(io::PathToUtf8(doc->state.modelPath), *doc->provider, needNodes, rig);
    return edit::LoadDonorModel(doc->state.modelPath, doc->provider.get(), needNodes, rig);
}

bool EditService::MergeSceneTab(i32 tab, bool quick) {
    const Document* from = documents_.At(tab);
    if (!from)
        return false;
    edit::DonorModel donor = DonorFromTab(tab, /*needNodes=*/false);
    const Document* doc = documents_.Active();
    std::error_code error;
    if (doc && donor.ok() && std::filesystem::exists(from->state.modelPath, error)) {
        auto rebased = std::make_shared<wem::Document>(*donor.document);
        edit::RebaseDonorTextures(*rebased, from->state.modelPath, doc->state.modelPath);
        donor.document = std::move(rebased);
    }
    return MergeSceneDonor(std::move(donor), from->title, quick);
}

bool EditService::PickWorkshopDonorFromTab(i32 tab) {
    const Document* from = documents_.At(tab);
    if (!from)
        return false;
    return AdoptWorkshopDonor(DonorFromTab(tab, /*needNodes=*/true), from->title);
}

namespace {

/// The plan the window opens on: the defaults, in the tab's settings.
edit::MergePlan PlanFor(const edit::EditSession& session, const WorkshopState& ws, const edit::DonorModel& donor) {
    edit::MergePlan plan = edit::DefaultMergePlan(session.Document(), session.ModelIndex(), donor,
                                                  edit::MergeIntent::Everything);
    edit::ApplyClipPreset(session.Document(), session.ModelIndex(), donor, plan, ws.mergeOptions.clipPreset);
    plan.matchUnits = ws.mergeMatchUnits;
    plan.profile = session.DrawnProfile();
    // The bake's settings start as the Anim Transfer's, so both tools agree.
    plan.transfer = ws.options;
    plan.transfer.clips.clear();
    plan.transfer.into.clear();
    plan.transfer.carryInto.clear();
    return plan;
}

/// How many nodes, meshes and clips the model @p session edits is among.
std::array<usize, 3> CountsOf(const edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    return {model.nodes.size(), model.meshes.size(), session.Document().clips.size()};
}

} // namespace

bool EditService::MergeSceneDonor(edit::DonorModel donor, const std::string& from, bool quick) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    if (!donor.ok()) {
        ws.mergeStatus.Refuse(DonorRefused(donor));
        std::fprintf(stderr, "[viewer] Workshop: merging %s refused: %s\n", from.c_str(), ws.mergeStatus.text().c_str());
        return false;
    }
    edit::MergePlan plan = PlanFor(session, ws, donor);
    if (quick)
        return CommitMergePlan(donor, plan, from);
    WorkshopState::MergeOptions& options = ws.mergeOptions;
    if (options.open && options.touched) {
        options.nextDonor = std::move(donor);
        options.nextFrom = from;
        return true;
    }
    options.touched = false;
    options.donor = std::move(donor);
    options.from = from;
    options.plan = std::move(plan);
    options.open = true;
    ++options.revision;
    ws.mergeStatus.Clear();
    std::printf("[viewer] Workshop: Merge Options open on %s\n", from.c_str());
    return true;
}

bool EditService::CommitMergePlan(const edit::DonorModel& donor, const edit::MergePlan& plan, const std::string& from) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    session.Settle();
    edit::MergeOutcome outcome;
    edit::SceneImageEdit step = edit::ApplyMergePlan(session.Document(), session.ModelIndex(), donor, plan, &outcome);
    if (step.empty()) {
        ws.mergeStatus.Refuse(i18n::tr(outcome.refusal ? outcome.refusal : "merge.refused.failed"));
        std::fprintf(stderr, "[viewer] Workshop: merging %s failed\n", from.c_str());
        return false;
    }
    session.Commit(std::move(step));
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::MergeResult& result = outcome.parts;
    const std::string group = model.nodes.nodes[result.group].name;
    std::erase(ws.groups, group);
    ws.groups.push_back(group);
    ws.group = group;
    u32 added = 0;
    u32 into = 0;
    for (u32 u = 0; u < plan.clips.size() && u < outcome.landed.size(); ++u) {
        if (outcome.landed[u] == wem::kInvalidIndex)
            continue;
        added += plan.clips[u].becomes == edit::ClipBecomes::New;
        into += plan.clips[u].becomes == edit::ClipBecomes::Into;
    }
    char line[320];
    i18n::Format(line, sizeof(line), "merge.done", group.c_str(), result.nodes, result.meshes, added,
                 into, result.loops);
    ws.mergeStatus.Done(line);
    if (result.unitScale != 1.0f) {
        std::snprintf(line, sizeof(line), i18n::tr("merge.units"), static_cast<double>(result.unitScale));
        ws.mergeStatus.Add(line);
    }
    if (result.nodesDemoted != 0) {
        std::snprintf(line, sizeof(line), i18n::tr("merge.demoted"), result.nodesDemoted);
        ws.mergeStatus.Add(line);
    }
    // Reopen takes it back into the window while it is the newest step.
    WorkshopState::MergeOptions& options = ws.mergeOptions;
    options.lastDonor = donor;
    options.lastPlan = plan;
    options.lastFrom = from;
    options.lastSession = session.Serial();
    options.lastCursor = session.JournalCursor();
    options.lastGeneration = session.Generation();
    options.keptDonor = {};
    std::printf("[viewer] Workshop: merged %s: %s\n", from.c_str(), ws.mergeStatus.text().c_str());
    TouchWorkshop();
    return true;
}

bool EditService::ApplyMergeOptions() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    WorkshopState::MergeOptions& options = doc->state.workshop->mergeOptions;
    if (!options.open)
        return false;
    // Copied out: the commit writes the state the window reads.
    const edit::DonorModel donor = options.donor;
    const edit::MergePlan plan = options.plan;
    const std::string from = options.from;
    if (!CommitMergePlan(donor, plan, from))
        return false;
    options.open = false;
    options.donor = {};
    return true;
}

void EditService::CancelMergeOptions() {
    const Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    const edit::EditSession& session = *doc->state.edit;
    WorkshopState::MergeOptions& options = doc->state.workshop->mergeOptions;
    if (options.open && options.donor.ok()) {
        options.keptDonor = std::move(options.donor);
        options.keptFrom = std::move(options.from);
        options.keptPlan = std::move(options.plan);
        options.keptSession = session.Serial();
        options.keptOver = CountsOf(session);
    }
    options.open = false;
    options.donor = {};
    options.nextDonor = {};
}

bool EditService::CanResumeMergeOptions() const {
    const Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    const WorkshopState::MergeOptions& options = doc->state.workshop->mergeOptions;
    return !options.open && options.keptDonor.ok() && options.keptSession == doc->state.edit->Serial();
}

bool EditService::ResumeMergeOptions() {
    if (!CanResumeMergeOptions())
        return false;
    Document* doc = documents_.Active();
    WorkshopState::MergeOptions& options = doc->state.workshop->mergeOptions;
    options.donor = std::move(options.keptDonor);
    options.plan = std::move(options.keptPlan);
    options.from = std::move(options.keptFrom);
    options.keptDonor = {};
    // Everything of ours is named but the visibility cells, which are by index.
    if (options.keptOver != CountsOf(*doc->state.edit))
        std::erase_if(options.plan.overrides, [](const auto& cell) {
            const auto& [at, set] = cell;
            return !at.first.donor || !at.second.isNew ||
                   (set.state == edit::VisState::Follow && !set.follow.donor);
        });
    options.open = true;
    options.touched = true;
    ++options.revision;
    doc->state.workshop->mergeStatus.Clear();
    return true;
}

void EditService::AnswerNextMergeDonor(bool take) {
    WorkshopState::MergeOptions& options = Workshop().mergeOptions;
    const edit::DonorModel donor = std::move(options.nextDonor);
    options.nextDonor = {};
    if (!take || !donor.ok())
        return;
    options.touched = false;
    const std::string from = std::move(options.nextFrom);
    MergeSceneDonor(donor, from, /*quick=*/false);
}

void EditService::TouchMergeOptions() {
    ++Workshop().mergeOptions.revision;
    Workshop().mergeOptions.touched = true;
}

bool EditService::CanReopenMergeOptions() const {
    const Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    const edit::EditSession& session = *doc->state.edit;
    const WorkshopState::MergeOptions& options = doc->state.workshop->mergeOptions;
    return !options.open && options.lastDonor.ok() && options.lastSession == session.Serial() &&
           options.lastCursor != 0 && session.JournalCursor() >= options.lastCursor &&
           session.Generation() == options.lastGeneration;
}

bool EditService::ReopenMergeOptions() {
    if (!CanReopenMergeOptions())
        return false;
    Document* doc = documents_.Active();
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    WorkshopState::MergeOptions& options = ws.mergeOptions;
    // Back past the merge, and the selections made after it.
    while (session.JournalCursor() >= options.lastCursor)
        if (!session.Undo())
            break;
    options.donor = std::move(options.lastDonor);
    options.plan = std::move(options.lastPlan);
    options.from = std::move(options.lastFrom);
    options.lastDonor = {};
    options.lastSession = 0;
    options.open = true;
    options.touched = true;
    ++options.revision;
    ws.mergeStatus.Clear();
    TouchWorkshop();
    return true;
}

bool EditService::PlaceSceneGroup(const wem::Placement& placement) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    const edit::SceneGroup group = edit::FindGroup(session.Document().models[session.ModelIndex()], ws.group);
    if (group.root == wem::kInvalidNode)
        return false;
    session.Settle();
    wem::PlaceResult result;
    edit::ScenePlaceEdit step =
        edit::PlaceGroupEdit(session.Document(), session.ModelIndex(), group.root, placement, &result);
    if (step.empty())
        return false;
    session.Commit(std::move(step));
    // What the last merge said is over; a placement speaks for itself.
    ws.mergeStatus.Clear();
    if (result.approximated != 0) {
        char line[160];
        std::snprintf(line, sizeof(line), i18n::tr("merge.approximated"), result.approximated);
        ws.mergeStatus.Note(line);
    }
    return true;
}

bool EditService::FeedSceneDrag(DocumentState& state, renderer::model::Actor& actor) {
    WorkshopState& ws = *state.workshop;
    if (!ws.mergeDrag)
        return false;
    const edit::EditSession& session = *state.edit;
    // Held past the release until the actor is built from the committed group.
    const bool wanted = state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
                        ws.tool == WorkshopState::Tool::SceneMerge && (ws.mergeDragging || session.Stale());
    const edit::SceneGroup group =
        wanted ? edit::FindGroup(session.Document().models[session.ModelIndex()], ws.group) : edit::SceneGroup{};
    if (group.root == wem::kInvalidNode) {
        ws.mergeDrag.reset();
        ws.mergeDragging = false;
        return false;
    }
    if (state.drawn->NodeHandles().empty() || state.drawn->NodeNumbering() != session.Numbering()) {
        state.drawn->MapNodes(session.Document(), session.ModelIndex(), session.DrawnProfile());
        state.drawn->SetNodeNumbering(session.Numbering());
    }
    const i32 target = state.drawn->RendererNode(actor, group.root);
    if (target < 0)
        return false;
    // The helper's own matrix replaced: its whole subtree, and every vertex on
    // it, follows. An `.mdx` actor takes the drag as the helper's skin matrix;
    // an `.m3` one the bone's model-space frame in its own axes.
    NodeOverride held;
    held.node = target;
    held.m = *ws.mergeDrag;
    if (state.drawn->Arm() == edit::DrawnArm::M3) {
        const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
        held.m = wem::M3FrameOf(Matrix44f::inverse(tree.inverseBindMatrix(group.root)) * *ws.mergeDrag);
    }
    held.replace = true;
    actor.hostOverrides.assign(1, held);
    return true;
}

} // namespace whiteout::flakes
