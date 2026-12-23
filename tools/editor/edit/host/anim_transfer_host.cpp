// EditService's Anim Transfer (anim_transfer.h): the donor, the equivalence,
// the transfer as a task, and the preview a rebuild stages.

#include "edit/host/anim_transfer_host.h"

#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/anim_entries.h"
#include "edit/anim_transfer.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "edit/workshop_donor.h"
#include "io/load_task.h"
#include "localization.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

/// One press of *Transfer*, on a copy of the model.
struct EditService::TransferJob {
    wem::Document document;
    u32 model = 0;
    std::shared_ptr<const wem::Document> donor;
    u32 donorModel = 0;
    edit::NodeEquivalence map;
    edit::AnimTransferOptions options;
    u64 session = 0;
    u32 revision = 0;
    edit::AnimTransferEdit step;
    edit::AnimTransferReport report;
};

wem::RigConvention DonorRig(const edit::EditSession* session) {
    return session && session->ModelIndex() < session->Document().models.size()
               ? session->Document().models[session->ModelIndex()].nodes.rig
               : wem::RigConvention::PivotRelative;
}

namespace {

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

const edit::NodeEquivalence& EquivalenceNow(WorkshopState& ws, const edit::EditSession& session) {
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

std::string DonorRefused(const edit::DonorModel& donor) {
    const char* why = i18n::tr(donor.refusal ? donor.refusal : "merge.refused.failed");
    return donor.detail.empty() ? std::string(why) : i18n::Formatted("app.label_value", why, donor.detail.c_str());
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
    const edit::NodeEquivalence& map = EquivalenceNow(ws, session);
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
    return EquivalenceNow(ws, *doc->state.edit);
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

bool EditService::PickWorkshopDonorFromTab(i32 tab) {
    const Document* from = documents_.At(tab);
    if (!from)
        return false;
    return AdoptWorkshopDonor(DonorFromTab(tab, /*needNodes=*/true), from->title);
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
    auto job = std::make_shared<TransferJob>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->donor = ws.donor;
    job->donorModel = ws.donorModel;
    job->map = EquivalenceNow(ws, session);
    job->options = ws.options;
    job->options.clips = ws.allClips ? std::vector<u32>{} : ws.picked;
    job->session = session.Serial();
    job->revision = session.Revision();
    ws.status.Clear();
    const std::string title = i18n::tr("workshop.transfer.running");
    tasks_.Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title);
            edit::AnimTransferWatch watch;
            watch.cancelled = [&monitor] { return monitor.Cancelled(); };
            watch.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            // The window goes on drawing beside it.
            watch.threads = std::max(3u, std::thread::hardware_concurrency()) - 2;
            job->step = edit::TransferAnimationsEdit(job->document, job->model, *job->donor, job->donorModel, job->map,
                                                     job->options, &job->report, watch);
            return io::TaskResult::Ok();
        },
        [this, job](const io::TaskOutcome& outcome) {
            if (outcome.ok && !outcome.cancelled && !job->report.cancelled)
                LandTransfer(*job);
        });
    return true;
}

void EditService::LandTransfer(TransferJob& job) {
    Document* owner = nullptr;
    for (i32 i = 0; i < documents_.Count() && !owner; ++i) {
        Document* at = documents_.At(i);
        if (at && at->state.edit && at->state.edit->Serial() == job.session)
            owner = at;
    }
    if (!owner)
        return;
    edit::EditSession& session = *owner->state.edit;
    WorkshopState& ws = *owner->state.workshop;
    session.Settle();
    const edit::AnimTransferReport& report = job.report;
    if (!report.ok() || session.Revision() != job.revision) {
        ws.status.Refuse(i18n::tr(report.refusal ? report.refusal : "workshop.transfer.stale"));
        return;
    }
    edit::Redo(session.Document(), job.step, job.model);
    session.Commit(std::move(job.step));
    char line[256];
    i18n::Format(line, sizeof(line), "workshop.transferred", report.added, report.replaced, report.removed,
                 report.keys);
    ws.status.Done(line);
    if (std::abs(report.facingDegrees) > 0.5f || std::abs(report.heightRatio - 1.0f) > 0.005f) {
        const f32 facing = std::abs(report.facingDegrees) < 0.5f ? 0.0f : report.facingDegrees;
        i18n::Format(line, sizeof(line), "workshop.fitted", facing, report.heightRatio);
        ws.status.Add(line);
    }
    std::printf("[viewer] Workshop: %s\n", ws.status.text().c_str());
    TouchWorkshop();
}

void StageAnimTransferPreview(DocumentState& state, wem::Document& staged) {
    WorkshopState& ws = *state.workshop;
    const edit::EditSession& session = *state.edit;
    const edit::NodeEquivalence& map = EquivalenceNow(ws, session);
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

} // namespace whiteout::flakes
