// The Workshop workspace's half of EditService: the donor, the equivalence and
// the transfer (anim_transfer.h), and the preview a rebuild stages from them.

#include "edit/edit_document.h"

#include "documents/document_manager.h"
#include "edit/anim_edits.h"
#include "edit/workshop_donor.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/converters.h>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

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
    ws.map = edit::MatchNodes(ours, donor);
    for (const auto& [name, source] : ws.manual) {
        for (u32 n = 0; n < ours.nodes.size(); ++n) {
            if (ours.nodes.nodes[n].name != name)
                continue;
            const bool valid = source < donor.nodes.size();
            ws.map.source[n] = valid ? source : wem::kInvalidNode;
            ws.map.how[n] = valid ? edit::NodeMatch::Manual : edit::NodeMatch::None;
            break;
        }
    }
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

WorkshopState& EditService::Workshop() {
    if (Document* doc = documents_.Active())
        return doc->state.workshop;
    return noWorkshop_;
}

const WorkshopState& EditService::Workshop() const {
    if (const Document* doc = documents_.Active())
        return doc->state.workshop;
    return noWorkshop_;
}

bool EditService::PickWorkshopDonor(const std::filesystem::path& file) {
    return AdoptWorkshopDonor(edit::LoadDonorModel(file, service_.Scene().ActiveContentProvider()),
                              io::PathToUtf8(file));
}

bool EditService::PickWorkshopDonorFromStorage(const std::string& archivePath,
                                               const std::shared_ptr<io::IContentProvider>& provider) {
    if (!provider)
        return false;
    return AdoptWorkshopDonor(edit::LoadStorageDonor(archivePath, *provider), archivePath);
}

bool EditService::AdoptWorkshopDonor(edit::DonorModel donor, const std::string& from) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    WorkshopState& ws = doc->state.workshop;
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
    WorkshopState& ws = doc->state.workshop;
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
    WorkshopState& ws = doc->state.workshop;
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
    WorkshopState& ws = doc->state.workshop;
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
    session.Commit(edit::EditStep{std::move(step)});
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

u32 EditService::WantedWorkshopPreview(const DocumentState& state) const {
    const WorkshopState& ws = state.workshop;
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Workshop || !state.edit || !ws.preview ||
        ws.tool != WorkshopState::Tool::AnimTransfer || !ws.donor || ws.previewClip >= ws.donor->clips.size())
        return 0;
    return ws.serial;
}

void EditService::StageWorkshopPreview(DocumentState& state, wem::Document& staged) {
    WorkshopState& ws = state.workshop;
    ws.previewSequence = -1;
    ws.builtPreview = WantedWorkshopPreview(state);
    if (ws.builtPreview == 0)
        return;
    const edit::EditSession& session = *state.edit;
    const edit::NodeEquivalence& map = EnsureMap(ws, session);
    edit::AnimTransferOptions options = ws.options;
    options.clips = {ws.previewClip};
    options.mode = edit::TransferMode::Add;
    const edit::AnimTransferReport report =
        edit::TransferAnimations(staged, session.ModelIndex(), *ws.donor, ws.donorModel, map, options);
    if (!report.ok() || report.landed.empty())
        return;
    const wem::MdxExportMap exported =
        wem::MdxExportMapOf(staged, session.ModelIndex(), session.DrawnProfile());
    const u32 landed = report.landed.front();
    if (landed < exported.clipSequence.size() && exported.clipSequence[landed] != wem::kInvalidIndex)
        ws.previewSequence = static_cast<i32>(exported.clipSequence[landed]);
}

} // namespace whiteout::flakes
