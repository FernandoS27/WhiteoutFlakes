// EditService's Reposing, and its T-Pose tool (EDIT_MODE_REPOSING_DESIGN.md).

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/repose_state.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_units.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/mesh_pose.h"
#include "edit/profile_edits.h"
#include "edit/rig_repose.h"
#include "edit/sc2_entry.h"
#include "edit/skin_setup_edit.h"
#include "edit/tpose_edits.h"
#include "edit/wheel_commands.h"
#include "edit/workshop_donor.h"
#include "export/sc2_corn_build.h"
#include "export/wc3_to_sc2_export.h"
#include "io/load_task.h"
#include "io/mdx_model_adapter.h"
#include "io/storage/storage_paths.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

} // namespace

// ---- Reposing, and its T-Pose tool (EDIT_MODE_REPOSING_DESIGN.md) ------------------

ReposeState& EditService::Repose() {
    if (Document* doc = documents_.Active())
        return *doc->state.repose;
    return *noDocument_;
}

const ReposeState& EditService::Repose() const {
    if (const Document* doc = documents_.Active())
        return *doc->state.repose;
    return *noDocument_;
}

void EditService::SetReposeOpen(bool open) {
    Document* doc = documents_.Active();
    ReposeState& repose = doc ? *doc->state.repose : *noDocument_;
    if (repose.open == open)
        return;
    if (open && doc && doc->state.edit && doc->state.edit->ModelIndex() < doc->state.edit->Document().models.size())
        if (const char* refused =
                edit::PivotRigRefusal(doc->state.edit->Document().models[doc->state.edit->ModelIndex()])) {
            SetStatus(i18n::tr(refused));
            return;
        }
    repose.open = open;
    if (open) {
        // Opening arms the mode (§3): the pending repose is worn and every
        // gesture writes into it. Arming writes nothing: the first gesture
        // makes the slot, inside its own entry.
        // The preview writes `Actor::hostOverrides`, which name RENDERER nodes:
        // the map across is the export map's node half, and it is built at a
        // rebuild rather than per frame (EDIT_MODE_SKIN_DESIGN.md §12.4). The
        // Skin workspace fills it on the way in; so does this, because opening
        // the section does not cause a rebuild.
        if (doc && doc->state.edit) {
            edit::EditSession& session = *doc->state.edit;
            doc->state.drawn->MapNodes(session.Document(), session.ModelIndex(), session.DrawnProfile());
            doc->state.drawn->SetNodeNumbering(session.Numbering());
            if (doc->state.lodPreview == 0)
                doc->state.unseenAtStand = edit::GeosetsUnseenAtStand(session.Document(), session.ModelIndex(),
                                                                      doc->state.drawn->Parts());
        }
    }
    if (!open) {
        // Closing takes the report with it: it describes a re-bind that was
        // never run, against a pose that may be edited before it opens again.
        repose.report.reset();
        repose.reportKey = {};
    }
}

bool EditService::SolveTPose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::SkinSetupEdit step = StoreSolvedTPose();
    const bool changed = !step.empty();
    if (changed)
        doc->state.edit->Commit(std::move(step));
    // The rows are this solve's either way.
    ScoreTPose();
    return changed;
}

edit::SkinSetupEdit EditService::StoreSolvedTPose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return {};
    edit::EditSession& session = *doc->state.edit;
    if (session.ModelIndex() >= session.Document().models.size() ||
        edit::PivotRigRefusal(session.Document().models[session.ModelIndex()]))
        return {};
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return {};
    TPoseTool& tpose = doc->state.repose->tpose;
    // R§3.0: the twin's directions outrank the canon, role by role.
    FindTPoseTwin();
    edit::SkinSetupEdit step = edit::SolveAndStoreTPose(session.Document(), model, tpose.rules,
                                                        tpose.twin ? &*tpose.twin : nullptr, tpose.solved);
    tpose.solvedAt = {session.Serial(), session.StepSerial(), session.Numbering()};
    if (tpose.solved.joints.empty() && tpose.solved.limbs.empty())
        ScoreTPose();
    return step;
}

void EditService::ScoreTPose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    TPoseTool& tpose = doc->state.repose->tpose;
    if (model >= session.Document().models.size()) {
        tpose.score.reset();
        return;
    }
    // The rest the press would make, so the panel, the preview and the re-bind
    // read one pose (§5.2).
    const wem::Model& owner = session.Document().models[model];
    tpose.score = wem::MeasureTPose(owner, edit::RestOfPose(session.Document(), model), tpose.rules.canon,
                                    tpose.twin ? &*tpose.twin : nullptr);
    tpose.scoredAt = {session.Serial(), session.Revision(), session.StepSerial(), tpose.rules, tpose.twinSerial};
}

void EditService::RefreshTPoseTool() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    edit::EditSession& session = *doc->state.edit;
    ReposeState& repose = *doc->state.repose;
    TPoseTool& tpose = repose.tpose;
    if (repose.clipNumbering != session.ClipNumbering()) {
        repose.clip = wem::kInvalidIndex;
        repose.clipMs = 0;
        repose.clipNumbering = session.ClipNumbering();
    }
    const TPoseTool::SolvedAt now{session.Serial(), session.StepSerial(), session.Numbering()};
    if (tpose.solvedAt != now)
        tpose.solved = {};
    // Never mid-gesture: the pose is half-way, and its end measures it.
    const TPoseTool::ScoredAt scored{session.Serial(), session.Revision(), session.StepSerial(), tpose.rules,
                                     tpose.twinSerial};
    if (tpose.score && !repose.gesturing && tpose.scoredAt != scored)
        ScoreTPose();
}

// ---- The twin (EDIT_MODE_TPOSE_REDESIGN.md §3.0; the PLAN's R2) -------------------

namespace {

/// A rig read for its directions alone: detected on a copy of @p nodes and
/// measured at the bind. Null when it names no limb.
std::optional<wem::RigDirections> TwinDirections(const wem::NodeTree& nodes) {
    wem::Model model;
    model.nodes = nodes;
    wem::EnsureRig(model);
    wem::RigDirections directions = wem::DirectionsAtBind(model);
    if (directions.limbs.empty())
        return std::nullopt;
    return directions;
}

} // namespace

bool EditService::FindTPoseTwin() {
    Document* doc = documents_.Active();
    if (!doc)
        return false;
    TPoseTool& tpose = doc->state.repose->tpose;
    if (tpose.twinFrom == TPoseTool::TwinFrom::Picked)
        return true;
    const std::string key = io::PathToUtf8(doc->state.modelPath);
    if (tpose.twinLookedUpFor == key)
        return tpose.twin.has_value();
    // An HD unit is correct as it stands (the user's rule): its own bind is the
    // pose, so it is its own twin and the solve turns nothing. HD by the tier
    // rule the loader reads a model's art by — where it lives and whether it
    // wears an HD material, which the session's profile says — so one opened
    // from disk is HD too.
    if (!doc->state.edit)
        return false;
    const Wc3ArtTier tier = io::Wc3TierForModel(key, io::WemProfileIsHd(doc->state.edit->DrawnProfile()));
    // A DE unit's twin is read from the install: no storage to read from yet
    // is not "no twin", and it is looked up again.
    io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
    if (tier == Wc3ArtTier::Definitive && provider == nullptr)
        return false;
    tpose.twinLookedUpFor = key;
    tpose.twin.reset();
    tpose.twinName.clear();
    tpose.twinFrom = TPoseTool::TwinFrom::None;
    ++tpose.twinSerial;
    if (tier == Wc3ArtTier::Reforged) {
        edit::EditSession& session = *doc->state.edit;
        const u32 model = session.ModelIndex();
        if (model < session.Document().models.size()) {
            wem::RigDirections own = wem::DirectionsAtBind(session.Document().models[model]);
            if (!own.limbs.empty()) {
                tpose.twin = std::move(own);
                tpose.twinName = io::PathToUtf8(doc->state.modelPath.stem());
                tpose.twinFrom = TPoseTool::TwinFrom::Itself;
                return true;
            }
        }
    }
    // Only a DE unit out of the install has a twin by key: the same path one
    // layer down, under `_hd.w3mod:`, spelled however the key spells it — the
    // tier is read without regard to case, so the layer is too.
    if (tier != Wc3ArtTier::Definitive)
        return false;
    std::string folded = key;
    for (char& c : folded)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string::size_type layer = folded.find("_de.w3mod:");
    if (layer == std::string::npos)
        return false;
    std::string twinKey = key;
    twinKey.replace(layer, 10, "_hd.w3mod:");
    const edit::DonorModel donor = edit::LoadStorageDonor(twinKey, *provider);
    if (!donor.ok())
        return false;
    tpose.twin = TwinDirections(donor.document->models[donor.model].nodes);
    if (!tpose.twin.has_value())
        return false;
    tpose.twinName = io::PathToUtf8(doc->state.modelPath.stem());
    tpose.twinFrom = TPoseTool::TwinFrom::Install;
    return true;
}

bool EditService::PickTPoseTwin(const std::filesystem::path& file) {
    Document* doc = documents_.Active();
    if (!doc)
        return false;
    // Any model the viewer opens, the way the Workshop reads a donor.
    const edit::DonorModel donor = edit::LoadDonorModel(file, service_.Scene().ActiveContentProvider());
    std::optional<wem::RigDirections> directions =
        donor.ok() ? TwinDirections(donor.document->models[donor.model].nodes) : std::nullopt;
    if (!directions.has_value()) {
        SetStatus(i18n::tr("edit.tpose.twin.refused"));
        return false;
    }
    TPoseTool& tpose = doc->state.repose->tpose;
    tpose.twin = std::move(directions);
    tpose.twinName = io::PathToUtf8(file.stem());
    tpose.twinFrom = TPoseTool::TwinFrom::Picked;
    ++tpose.twinSerial;
    return true;
}

void EditService::ClearTPoseTwin(bool forGood) {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    TPoseTool& tpose = doc->state.repose->tpose;
    tpose.twin.reset();
    tpose.twinName.clear();
    tpose.twinFrom = TPoseTool::TwinFrom::None;
    ++tpose.twinSerial;
    // The install's twin, if there is one, is found again on the next look —
    // unless a T was asked for, which no twin answers.
    if (forGood)
        tpose.twinLookedUpFor = io::PathToUtf8(doc->state.modelPath);
    else
        tpose.twinLookedUpFor.clear();
}

namespace {

/// The rest the press makes, and the dry run reports: one reading of the pose
/// (§5.2), with the grid lift on top when asked for.
std::vector<wem::Transform> ReposeRestFor(const wem::Document& document, u32 model, bool grid) {
    std::vector<wem::Transform> rest = edit::RestOfPose(document, model);
    if (grid && !rest.empty()) {
        // Q3, and it is one translation on every rest transform the pose
        // holds (a camera is not one): the figure where the re-bind is about to
        // leave it, dropped so its lowest point stands on z = 0. The clips are
        // not touched by it — a rest pose is where the model is WORKED on, not
        // where it plays.
        const wem::Extent stands = wem::RestExtent(document.models[model], rest);
        if (stands.valid()) {
            for (u32 n = 0; n < rest.size(); ++n)
                if (edit::ReposeHolds(document.models[model], n))
                    rest[n].translation.z -= stands.minimum.z;
        }
    }
    return rest;
}

} // namespace

bool EditService::MakeReposeRest() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return false;
    ReposeState& repose = *doc->state.repose;
    const std::vector<wem::Transform> rest = ReposeRestFor(session.Document(), model, repose.snapToGrid);
    // Take the change carries the pose's own deltas; the grid lift is on the
    // rest alone, so it plays as before either way.
    const std::vector<wem::PoseDelta> carry = repose.takeTheChange
                                                  ? edit::ReposeDeltas(session.Document().models[model])
                                                  : std::vector<wem::PoseDelta>{};
    wem::RebindOptions options;
    options.favourAnimations = repose.favourAnimations;
    options.carry = carry;
    edit::RebindOutcome bound = edit::MakeRestPose(session.Document(), model, rest, options,
                                                   edit::ReposeSlotOf(session.Document().models[model]));
    repose.report = bound.result;
    if (!bound.result.ok || bound.edit.empty())
        return false;
    session.Commit(std::move(bound.edit));
    // The pose is the rest now and the slot is empty: the mode stays armed
    // over it, ready for the next one.
    repose.tpose.solved = {};
    repose.tpose.score.reset();
    return true;
}

bool EditService::DiscardRepose() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return false;
    wem::Model& owner = session.Document().models[model];
    std::vector<u32> every(owner.nodes.size());
    for (u32 n = 0; n < every.size(); ++n)
        every[n] = n;
    edit::SkinSetupEdit step = edit::ZeroReposeJoints(owner, every);
    if (step.empty())
        return false;
    session.Commit(std::move(step));
    doc->state.repose->tpose.solved = {};
    ScoreTPose();
    return true;
}

bool EditService::TakeReposeClipFrame() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    ReposeState& repose = *doc->state.repose;
    if (!edit::IsModelClip(session.Document(), model, repose.clip))
        return false;
    // The frame the slider shows: a clip shortened since keeps its old pick.
    const u32 ms = std::min(repose.clipMs, edit::ClipMs(session.Document().clips[repose.clip]));
    edit::ClipFrameTaken taken = edit::TakeClipFrame(session.Document(), model, repose.clip, ms);
    repose.clipScaled = std::move(taken.scaled);
    if (taken.edit.empty())
        return false;
    session.Commit(std::move(taken.edit));
    repose.tpose.solved = {};
    ScoreTPose();
    return true;
}

bool EditService::ReposeVerb(edit::wheel::ReposeCommand verb) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    if (model >= session.Document().models.size())
        return false;
    wem::Model& owner = session.Document().models[model];
    const std::vector<u32> nodes = session.Selection().Nodes();
    edit::SkinSetupEdit step;
    switch (verb) {
    case edit::wheel::kReposeMatch: {
        // Give the limb back to the solve, then solve: the twin's, or the
        // canon's, directions again; every other joint set by hand stays.
        // One entry for both, and none when the solve finds nothing — which
        // is not a store that changed nothing after the zero: a limb the rule
        // leaves where it stands comes back to its bind that way.
        const std::vector<u32> joints = edit::TPoseLimbJoints(owner, nodes);
        if (joints.empty())
            return false;
        TPoseTool& tpose = doc->state.repose->tpose;
        const wem::TPoseResult was = tpose.solved;
        const TPoseTool::SolvedAt wasAt = tpose.solvedAt;
        edit::SkinSetupCapture capture;
        edit::CaptureSkinPoses(capture, owner);
        edit::CaptureSkinAllNodes(capture, owner);
        const edit::SkinSetupEdit zero = edit::ZeroReposeJoints(owner, joints);
        StoreSolvedTPose();
        if (tpose.solved.joints.empty() && tpose.solved.limbs.empty()) {
            if (!zero.empty())
                edit::Undo(session.Document(), zero, model);
            tpose.solved = was;
            tpose.solvedAt = wasAt;
            ScoreTPose();
            return false;
        }
        step = edit::MakeSkinSetupEdit(owner, std::move(capture));
        break;
    }
    case edit::wheel::kReposeMirror:
        step = edit::MirrorTPoseLimbs(session.Document(), model, nodes);
        break;
    case edit::wheel::kReposeStraighten:
        step = edit::StraightenTPoseLimbs(session.Document(), model, nodes);
        break;
    case edit::wheel::kReposeZero:
        step = edit::ZeroReposeJoints(owner, nodes);
        break;
    case edit::wheel::kReposeCommandCount:
        return false;
    }
    if (step.empty())
        return false;
    session.Commit(std::move(step));
    ScoreTPose();
    return true;
}

void EditService::RefreshReposeReport() {
    Document* doc = documents_.Active();
    // One at a time: a change while one runs is picked up when it lands.
    if (!doc || !doc->state.edit || reportRunning_)
        return;
    edit::EditSession& session = *doc->state.edit;
    const u32 model = session.ModelIndex();
    ReposeState& repose = *doc->state.repose;
    // Nothing is running, so a run this document still waits on landed while
    // another tab was up, and was dropped: it is measured again.
    if (repose.measuring) {
        repose.measuring = false;
        repose.reportKey = {};
    }
    if (repose.gesturing)
        return;
    const ReposeState::ReportKey key{session.Serial(), session.Revision(), session.StepSerial(),
                                    repose.snapToGrid, repose.favourAnimations, repose.takeTheChange};
    if (key == repose.reportKey || model >= session.Document().models.size())
        return;
    repose.reportKey = key;

    // The copy here, where the document is owned; the re-bind on the task
    // thread: 7.5 ms on the HD footman but 17.5 ms on the corpus model with
    // the most clips (340), past a frame's 16 ms (§0 row 14).
    struct Job {
        wem::Document scratch;
        std::vector<wem::Transform> rest;
        wem::RebindOptions options;
        std::vector<wem::PoseDelta> carry;
        wem::RebindResult result;
        ReposeState::ReportKey key;
    };
    auto job = std::make_shared<Job>();
    job->scratch = edit::ReposeScratch(session.Document(), model);
    job->rest = ReposeRestFor(session.Document(), model, repose.snapToGrid);
    job->options.favourAnimations = repose.favourAnimations;
    if (repose.takeTheChange) {
        job->carry = edit::ReposeDeltas(session.Document().models[model]);
        job->options.carry = job->carry;
    }
    job->key = key;
    reportRunning_ = true;
    repose.measuring = true;
    tasks_.Run(
        i18n::tr("edit.repose.report.measuring"),
        [job](io::ProgressMonitor&) {
            job->result = wem::Rebind(job->scratch, 0, job->rest, job->options);
            return io::TaskResult::Ok();
        },
        [this, job](const io::TaskOutcome& outcome) {
            reportRunning_ = false;
            // Another tab up: this document keeps `measuring`, and its next
            // refresh runs again.
            Document* doc = documents_.Active();
            if (!doc || !doc->state.edit || doc->state.edit->Serial() != job->key.session)
                return;
            ReposeState& repose = *doc->state.repose;
            repose.measuring = false;
            // Moved on while it ran: the next frame asks again.
            if (!outcome.ok || repose.reportKey != job->key)
                return;
            const edit::EditSession& session = *doc->state.edit;
            if (session.Revision() != job->key.revision || session.StepSerial() != job->key.steps) {
                repose.reportKey = {};
                return;
            }
            // A pose that moves nothing has nothing to report; a refusal does.
            if (!job->result.ok || job->result.nodesMoved > 0)
                repose.report = std::move(job->result);
            else
                repose.report.reset();
        },
        /*cancellable=*/false, /*modal=*/false);
}

bool EditService::ReposeOpen() const {
    return Repose().open;
}

} // namespace whiteout::flakes
