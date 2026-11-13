// The Workshop workspace's half of EditService: the donor, the equivalence and
// the transfer (anim_transfer.h), and the preview a rebuild stages from them.

#include "edit/edit_document.h"

#include "documents/workshop_state.h"
#include "edit/edit_document_impl.h"
#include "edit/drawn_file.h"

#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_edits.h"
#include "edit/anim_layers.h"
#include "edit/edit_session.h"
#include "edit/fracture_draft.h"
#include "edit/bone_reduce_tool.h"
#include "edit/key_reduce_tool.h"
#include "edit/pose_feed.h"
#include "imgui_gizmo.h"
#include "edit/profile_edits.h"
#include "edit/scene_edits.h"
#include "edit/skin_pose.h"
#include "edit/soft_state.h"
#include "edit/workshop_donor.h"
#include "io/wem/wem_import.h"
#include "io/file_resolver.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/anim/m3_math.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/soft_bake.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/ik.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>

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
        ws.status = i18n::tr(donor.refusal);
        if (!donor.detail.empty())
            ws.status += ": " + donor.detail;
        status_ = ws.status;
        std::fprintf(stderr, "[viewer] Workshop: %s refused: %s\n", from.c_str(), ws.status.c_str());
        return false;
    }
    ws.donor = std::move(donor.document);
    ws.donorModel = donor.model;
    ws.donorName = std::move(donor.name);
    ws.donorPath = from;
    ws.manual.clear();
    ws.picked.clear();
    ws.mapSession = 0;
    ws.previewClip = FirstPreview(*ws.donor, ws.donorModel);
    ws.status.clear();
    const edit::NodeEquivalence& map = EnsureMap(ws, *doc->state.edit);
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
    ws.status.clear();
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
        ws.status = i18n::tr("workshop.refused.no_donor");
        return false;
    }
    if (!ws.allClips && ws.picked.empty()) {
        ws.status = i18n::tr("workshop.refused.no_clips");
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
        ws.status = i18n::tr(report.refusal);
        return false;
    }
    session.Commit(std::move(step));
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("workshop.transferred"), report.added, report.replaced,
                  report.removed, report.keys);
    ws.status = line;
    if (std::abs(report.facingDegrees) > 0.5f || std::abs(report.heightRatio - 1.0f) > 0.005f) {
        const f32 facing = std::abs(report.facingDegrees) < 0.5f ? 0.0f : report.facingDegrees;
        std::snprintf(line, sizeof(line), i18n::tr("workshop.fitted"), facing, report.heightRatio);
        ws.status += ' ';
        ws.status += line;
    }
    std::printf("[viewer] Workshop: %s\n", ws.status.c_str());
    TouchWorkshop();
    return true;
}

bool EditService::BakeWorkshopLayers() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    session.Settle();
    const u32 model = session.ModelIndex();
    edit::ResolveLayering(session.Document(), model, ws.layering);
    if (const char* refusal = edit::LayerBakeRefusal(session.Document(), model, ws.layering, ws.layersName)) {
        ws.layersStatus = i18n::tr(refusal);
        return false;
    }
    edit::ClipAddEdit made = edit::BakeLayers(session.Document(), model, ws.layering, ws.layersName);
    if (made.empty())
        return false;
    usize keys = 0;
    for (const wem::SubTrack& track : made.clip.containers.front().subTracks)
        keys += track.times.size();
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("layers.baked"), made.clip.name.c_str(),
                  static_cast<unsigned>(made.clip.containers.front().subTracks.size()), static_cast<unsigned>(keys));
    ws.layersStatus = line;
    std::printf("[viewer] Workshop: %s\n", ws.layersStatus.c_str());
    session.Commit(std::move(made));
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
        reduce.status = i18n::tr("keyreduce.refused.stale");
        return false;
    }
    const wem::KeyReduceReport& report = reduce.result.report;
    if (report.keysAfter >= report.keysBefore) {
        reduce.status = i18n::tr("keyreduce.refused.nothing");
        return false;
    }
    edit::AnimEdit step = edit::ApplyKeyReduction(session.Document(), session.ModelIndex(), reduce.result);
    session.Commit(std::move(step));
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("keyreduce.applied"),
                  static_cast<unsigned long long>(report.keysBefore),
                  static_cast<unsigned long long>(report.keysAfter), report.maxError);
    reduce.status = line;
    std::printf("[viewer] Workshop: %s\n", reduce.status.c_str());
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
    edit::ResolveLayering(document, model, ws.layering);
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
        return reduce.showReduced &&
                       edit::CurrentRun(reduce.result, session.Serial(), session.Revision(), reduce.serial)
                   ? ws.serial
                   : 0;
    }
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

// ---- Fracture (EDIT_MODE_FRACTURE_DESIGN.md §3) -------------------------------------

namespace {

/// The draft's history holds this many settings (§7.2).
constexpr std::size_t kFractureHistory = 64;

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
    fr.history.push_back(fr.settings);
    if (fr.history.size() > kFractureHistory)
        fr.history.erase(fr.history.begin());
    fr.settings = settings;
    ++fr.generation;
}

bool EditService::UndoFractureSettings() {
    WorkshopState::Fracture& fr = Workshop().fracture;
    if (fr.history.empty())
        return false;
    fr.settings = std::move(fr.history.back());
    fr.history.pop_back();
    ++fr.generation;
    return true;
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
    impl_->fractureRecorder.Wait();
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
    if (fr.recordedFor != draft.generation || impl_->fractureRecordedSession != state.edit->Serial()) {
        fr.recordedFor = draft.generation;
        impl_->fractureRecordedSession = state.edit->Serial();
        impl_->fractureRecorder.Want(draft.document, draft.model, draft.made.clip, state.edit->Serial());
    }
    impl_->fractureRecorder.Poll();
    // Another draft's recording numbers other pieces.
    std::shared_ptr<const wem::BakeRun> run = impl_->fractureRecorder.OutOfDate() ? nullptr : impl_->fractureRecorder.Shared();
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
    if (!doc || !session || impl_->fractureBaker.Running())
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
        impl_->fractureBaker.Start(draft.document, draft.model,
                             edit::FractureBakeClips(draft.document, draft.model, draft.made.clip), session->Serial(),
                             fr.recording);
        fr.outcome = i18n::tr("fracture.baking");
        return;
    }
    FinishFracture(doc->state, *fr.draft, fr.draft->document);
}

void EditService::PollFractureBake(DocumentState& state) {
    WorkshopState::Fracture& fr = state.workshop->fracture;
    if (!fr.baking || !impl_->fractureBaker.Done())
        return;
    const std::shared_ptr<const edit::FractureDraft> draft = std::move(fr.baking);
    fr.baking.reset();
    wem::Document after = draft->document;
    const edit::BakeWorker::Outcome outcome = impl_->fractureBaker.Poll(after);
    if (outcome.refused != nullptr) {
        fr.outcome = i18n::tr(outcome.refused);
        return;
    }
    // The model moved while it baked: the draft is of what it was.
    if (outcome.session != state.edit->Serial() || draft->revision != state.edit->Revision()) {
        fr.outcome = i18n::tr("fracture.refused.moved");
        return;
    }
    FinishFracture(state, *draft, std::move(after));
}

void EditService::FinishFracture(DocumentState& state, const edit::FractureDraft& draft, wem::Document after) {
    edit::EditSession& session = *state.edit;
    WorkshopState::Fracture& fr = state.workshop->fracture;
    const bool update = fr.madeRig != ~0u;
    session.Settle();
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
    fr.pieces.clear();
    char line[200];
    std::snprintf(line, sizeof(line), i18n::tr(update ? "fracture.status.updated" : "fracture.status.created"),
                  draft.result.pieces.size());
    fr.outcome = line;
    // Said where the game has no physics of its own: StarCraft runs the clip.
    if (!fr.bake && draft.made.clip < draft.document.clips.size() &&
        wem::GameOf(draft.document.defaultProfile) != wem::Game::StarCraft) {
        std::snprintf(line, sizeof(line), i18n::tr("fracture.status.unbaked"),
                      draft.document.clips[draft.made.clip].name.c_str());
        fr.outcome += "\n";
        fr.outcome += line;
    }
    TouchWorkshop();
}

void EditService::RemoveFracture() {
    Document* doc = documents_.Active();
    edit::EditSession* session = Session();
    if (!doc || !session || impl_->fractureBaker.Running())
        return;
    WorkshopState::Fracture& fr = doc->state.workshop->fracture;
    const u32 model = session->ModelIndex();
    const u32 rig = RigIndexOf(session->Document().models[model], fr.madeRig);
    if (rig == wem::kInvalidIndex)
        return;
    session->Settle();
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
    fr.pieces.clear();
    fr.outcome = i18n::tr("fracture.status.removed");
    TouchWorkshop();
}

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

void EditService::OpenFracture(u32 rig) {
    Document* doc = documents_.Active();
    edit::EditSession* session = Session();
    if (!doc || !session)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    if (rig >= model.physics.rigs.size() || !model.physics.rigs[rig].fracture)
        return;
    WorkshopState::Fracture& fr = doc->state.workshop->fracture;
    fr.settings = edit::SettingsOfFracture(session->Document(), session->ModelIndex(), rig);
    fr.madeRig = model.physics.rigs[rig].id;
    // Another fracture's history is not this one's.
    fr.history.clear();
    fr.pieces.clear();
    fr.outcome.clear();
    ++fr.generation;
    TouchWorkshop();
}

void EditService::CancelFractureBake() {
    impl_->fractureBaker.Cancel();
}

void EditService::WaitFractureBake() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    while (doc->state.workshop->fracture.baking && !impl_->fractureBaker.Done())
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
            impl_->fractureBaker.Cancel();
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
        fr.draft = fr.worker->Draft();
        fr.pieces.clear();
        fr.hovered = ~0u;
        if (fr.draft && fr.draft->result.ok()) {
            char line[200];
            std::snprintf(line, sizeof(line), i18n::tr("fracture.status.draft"), fr.draft->result.pieces.size(),
                          fr.draft->result.trianglesAfter,
                          static_cast<int>(fr.draft->result.trianglesAfter) -
                              static_cast<int>(fr.draft->result.trianglesBefore),
                          static_cast<double>(fr.draft->seconds));
            fr.status = line;
            // What was asked and what was made, and why they differ (NEXT §2.2).
            const wem::geom::fracture::FractureResult& made = fr.draft->result;
            // *Slices*: pieces a plane did not part, where it did not reach.
            if (fr.draft->settings.method != 0)
                std::snprintf(line, sizeof(line), i18n::tr("fracture.status.planes"), made.planes.size(),
                              made.pieces.size(), made.split, made.joined);
            else
                std::snprintf(line, sizeof(line), i18n::tr("fracture.status.count"), made.asked, made.pieces.size(),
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
    Impl::SoftPreview& soft = impl_->soft;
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
    const u64 edited = (session.Serial() << 32) ^ (tool ? session.Generation() : session.Revision()) ^
                       (tool ? 1ull << 63 : 0ull);
    // A clip that holds no lump's track has nothing soft to draw outside the
    // tool: its geosets stay the renderer's to skin.
    if (baked != wem::kInvalidIndex && !SoftKeysIn(session, baked))
        return;
    // The deformer and the geosets the soft points draw as, once per build of
    // the actor: the lanes as a file for the drawn profile holds them.
    const std::vector<std::vector<u32>>& parts = state.drawn->Parts();
    const std::vector<std::vector<u32>>& partSections = state.drawn->PartSections();
    const u64 key = edited ^ (static_cast<u64>(parts.size()) << 48) ^ (static_cast<u64>(actor.handle) << 20);
    if (soft.builtFor != key || !soft.deformer) {
        soft.builtFor = key;
        soft.deformer = std::make_unique<wem::SoftDeformer>(owner, wem::SoftWeightsFor(session.DrawnProfile()));
        soft.maps.clear();
        const std::vector<wem::DrawnElements> drawn = state.drawn->ElementsOf(document, model, session.DrawnProfile());
        const std::vector<std::vector<u8>> sections = wem::SoftSections(owner);
        // Every part of a soft section: an `.m3` region split at its bone
        // budget, or a composite's further pass, draws it too.
        for (u32 m = 0; m < owner.meshes.size() && m < parts.size(); ++m)
            for (u32 k = 0; k < parts[m].size(); ++k) {
                const u32 s = m < partSections.size() && k < partSections[m].size() ? partSections[m][k] : k;
                const u32 geoset = parts[m][k];
                // A cloth's faces are the cloth's to move; a point of them is never soft.
                if (s >= owner.meshes[m].sections.size() || sections[m][s] == 0 || geoset >= drawn.size() ||
                    wem::hasFlag(owner.meshes[m].sections[s].flags, wem::SectionFlags::ClothInfluenced))
                    continue;
                soft.maps.push_back({m, static_cast<i32>(geoset), drawn[geoset].vertices, drawn[geoset].halfedges});
            }
    }
    // An actor staged before the body was made has no geoset a host may move:
    // one rebuild, asked once for this edit. A committed one: a body is made
    // by a commit, and an actor that a rebuild leaves unstaged is not built
    // again for every write of a drag.
    const bool staged = std::all_of(soft.maps.begin(), soft.maps.end(), [&](const Impl::SoftPreview::Map& map) {
        return actor.render.deformStaging.count(map.geoset) != 0;
    });
    if (const u64 asked = (session.Serial() << 32) ^ session.Revision(); !staged && soft.askedFor != asked) {
        soft.askedFor = asked;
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
        departures = impl_->preview.softDepartures;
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
        const Impl::SoftPreview::Map& map = soft.maps[i];
        Impl::SoftPreview::Geoset& out = soft.draw[i];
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
    Impl::SoftPreview& soft = impl_->soft;
    const u64 key = (session.Serial() << 32) ^ session.Revision() ^ (static_cast<u64>(clip) << 48);
    if (soft.keysFor != key) {
        soft.keysFor = key;
        soft.keys = wem::ClipKeysSoftLumps(session.Document(), clip);
    }
    return soft.keys;
}

std::span<const Vector3f> EditService::SoftPositions(u32 mesh) const {
    const Impl::SoftPreview& soft = impl_->soft;
    return mesh < soft.positions.size() ? std::span<const Vector3f>(soft.positions[mesh])
                                        : std::span<const Vector3f>();
}

std::span<const Vector3f> EditService::SoftLumps(u32 body, bool posed) const {
    const Impl::SoftPreview& soft = impl_->soft;
    for (usize b = 0; b < soft.lumpBody.size() && b + 1 < soft.lumpStart.size(); ++b)
        if (soft.lumpBody[b] == body)
            return std::span<const Vector3f>(posed ? soft.lumpPosed : soft.lumpCarried)
                .subspan(soft.lumpStart[b], soft.lumpStart[b + 1] - soft.lumpStart[b]);
    return {};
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

// ---- The scene tools (scene_edits.h) ------------------------------------------------

bool EditService::RescaleScene(f32 factor) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    if (!std::isfinite(factor) || factor <= 0.0f || factor == 1.0f) {
        ws.rescaleStatus = i18n::tr("rescale.refused.factor");
        return false;
    }
    session.Settle();
    wem::SceneRescaleResult result;
    edit::SceneImageEdit step = edit::RescaleSceneEdit(session.Document(), session.ModelIndex(), factor, &result);
    if (step.empty()) {
        ws.rescaleStatus = i18n::tr("rescale.refused.factor");
        return false;
    }
    session.Commit(std::move(step));
    char line[256];
    if (wem::IsStarCraft(session.DrawnProfile()))
        std::snprintf(line, sizeof(line), i18n::tr("rescale.done.sc2"), static_cast<double>(factor),
                      result.rescale.verticesScaled, result.rescale.nodesScaled);
    else
        std::snprintf(line, sizeof(line), i18n::tr("rescale.done"), static_cast<double>(factor),
                      result.rescale.verticesScaled, result.rescale.nodesScaled, result.framesScaled);
    ws.rescaleStatus = line;
    // The next press starts from the model as it now is.
    ws.rescaleFactor = 1.0f;
    std::printf("[viewer] Workshop: %s\n", ws.rescaleStatus.c_str());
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
        bones.status = i18n::tr("bonereduce.refused.stale");
        return false;
    }
    const wem::skinning::BoneReducePlan& plan = *bones.result.plan;
    edit::SceneImageEdit step = edit::ReduceBonesEdit(session.Document(), session.ModelIndex(), plan);
    if (step.empty()) {
        bones.status = i18n::tr("bonereduce.none");
        return false;
    }
    // Every node past the first dropped one moved down.
    session.Selection().Clear();
    session.MeshPicks().Clear();
    session.Commit(std::move(step));
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("bonereduce.applied"), static_cast<unsigned>(plan.dropped.size()),
                  static_cast<unsigned>(plan.bonesAfter));
    bones.status = line;
    std::printf("[viewer] Workshop: %s\n", bones.status.c_str());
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

} // namespace

bool EditService::MergeSceneDonor(edit::DonorModel donor, const std::string& from, bool quick) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    WorkshopState& ws = *doc->state.workshop;
    if (!donor.ok()) {
        ws.mergeStatus = i18n::tr(donor.refusal ? donor.refusal : "merge.refused.failed");
        if (!donor.detail.empty())
            ws.mergeStatus += ": " + donor.detail;
        std::fprintf(stderr, "[viewer] Workshop: merging %s refused: %s\n", from.c_str(), ws.mergeStatus.c_str());
        return false;
    }
    edit::MergePlan plan = PlanFor(session, ws, donor);
    if (quick)
        return CommitMergePlan(donor, plan, from);
    WorkshopState::MergeOptions& options = ws.mergeOptions;
    options.donor = std::move(donor);
    options.from = from;
    options.plan = std::move(plan);
    options.open = true;
    ++options.revision;
    ws.mergeStatus.clear();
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
        ws.mergeStatus = i18n::tr(outcome.refusal ? outcome.refusal : "merge.refused.failed");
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
    std::snprintf(line, sizeof(line), i18n::tr("merge.done"), group.c_str(), result.nodes, result.meshes, added,
                  into, result.loops);
    ws.mergeStatus = line;
    if (result.unitScale != 1.0f) {
        std::snprintf(line, sizeof(line), i18n::tr("merge.units"), static_cast<double>(result.unitScale));
        ws.mergeStatus += ' ';
        ws.mergeStatus += line;
    }
    if (result.nodesDemoted != 0) {
        std::snprintf(line, sizeof(line), i18n::tr("merge.demoted"), result.nodesDemoted);
        ws.mergeStatus += ' ';
        ws.mergeStatus += line;
    }
    // Reopen takes it back into the window while it is the newest step.
    WorkshopState::MergeOptions& options = ws.mergeOptions;
    options.lastDonor = donor;
    options.lastPlan = plan;
    options.lastFrom = from;
    options.lastSession = session.Serial();
    options.lastCursor = session.JournalCursor();
    options.lastGeneration = session.Generation();
    std::printf("[viewer] Workshop: merged %s: %s\n", from.c_str(), ws.mergeStatus.c_str());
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
    WorkshopState::MergeOptions& options = Workshop().mergeOptions;
    options.open = false;
    options.donor = {};
}

void EditService::TouchMergeOptions() {
    ++Workshop().mergeOptions.revision;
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
    ++options.revision;
    ws.mergeStatus.clear();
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
    if (result.approximated != 0) {
        char line[160];
        std::snprintf(line, sizeof(line), i18n::tr("merge.approximated"), result.approximated);
        ws.mergeStatus = line;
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
