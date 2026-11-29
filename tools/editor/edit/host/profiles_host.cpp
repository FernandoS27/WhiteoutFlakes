// EditService's Profiles workspace (profile_edits.h) and the Extents (extent_edits.h).

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/extent_edits.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/host/host_shared.h"
#include "edit/mesh_pose.h"
#include "edit/profile_edits.h"
#include "io/wem/wem_import.h"
#include "localization.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

} // namespace

// ---- The Profiles workspace ------------------------------------------------------

bool EditService::WritesBeside() const {
    const Document* doc = documents_.Active();
    return doc && doc->state.edit && !BesideFile(*doc->state.edit, doc->state).empty();
}

bool EditService::AddProfile(wem::ProfileId profile, wem::ProfileId from, const edit::CrossingChoices* choices) {
    edit::EditSession* session = Session();
    if (!session)
        return false;
    const edit::ProfileRefusal refusal = edit::CanAddProfile(session->Document(), profile, from);
    char line[256];
    if (refusal != edit::ProfileRefusal::None) {
        SetStatus(i18n::tr(edit::ProfileRefusalKey(refusal)));
        return false;
    }
    wem::Diagnostics report;
    edit::ProfileEdit add = edit::AddProfile(session->Document(), profile, from, session->Profile(), &report,
                                             &session->State<edit::ProfileHooks>().crossing,
                                             choices ? *choices : edit::CrossingChoices{});
    if (add.empty()) {
        std::snprintf(line, sizeof(line), i18n::tr("profiles.status.add_failed"),
                      i18n::tr(edit::ProfileNameKey(profile)), i18n::tr(edit::ProfileNameKey(from)));
        SetStatus(line);
        std::fprintf(stderr, "[viewer] %s\n%s", status_.c_str(),
                     io::DescribeWemDiagnostics(report).c_str());
        return false;
    }
    session->Commit(std::move(add));
    // A derive is always lossy, and what it cost is worth saying where it can
    // be read in full: the count here, the rows in the log.
    std::snprintf(line, sizeof(line), i18n::tr("profiles.status.added"),
                  i18n::tr(edit::ProfileNameKey(profile)), i18n::tr(edit::ProfileNameKey(from)),
                  static_cast<int>(report.bySeverity(wem::Severity::Warning).size()));
    SetStatus(line);
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::RemoveProfile(wem::ProfileId profile) {
    edit::EditSession* session = Session();
    if (!session)
        return false;
    const edit::ProfileRefusal refusal =
        edit::CanRemoveProfile(session->Document(), profile, session->Profile());
    if (refusal != edit::ProfileRefusal::None) {
        SetStatus(i18n::tr(edit::ProfileRefusalKey(refusal)));
        return false;
    }
    wem::Diagnostics report;
    session->Commit(edit::RemoveProfile(session->Document(), profile, session->Profile(), &report));
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("profiles.status.removed"),
                  i18n::tr(edit::ProfileNameKey(profile)));
    SetStatus(line);
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::ActivateProfile(wem::ProfileId profile) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session)
        return false;
    const edit::ProfileRefusal refusal =
        edit::CanActivateProfile(session->Document(), profile, session->Profile());
    if (refusal != edit::ProfileRefusal::None) {
        SetStatus(i18n::tr(edit::ProfileRefusalKey(refusal)));
        return false;
    }
    session->Settle();
    wem::Diagnostics report;
    // Straight back across games is the undo of the move, exact where a
    // conversion back is not (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7).
    if (const usize back = edit::CursorBeforeMove(*session, profile); back != edit::kNoMove) {
        while (session->JournalCursor() > back && session->Undo()) {
        }
    } else {
        // A move to another game converts the clips and the units, and says
        // what it did.
        session->Commit(edit::ActivateProfile(session->Document(), profile, session->Profile(), &report));
    }
    // Another profile is another file in another render mode: rebuilt now,
    // rather than a quarter-second behind the button.
    RebuildActor(*doc);
    SetStatus(EnteredLine(profile));
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::ConvertProfile(wem::ProfileId profile) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session)
        return false;
    const edit::ProfileRefusal refusal = edit::CanConvertProfile(session->Document(), profile);
    if (refusal != edit::ProfileRefusal::None) {
        SetStatus(i18n::tr(edit::ProfileRefusalKey(refusal)));
        return false;
    }
    session->Settle();
    const wem::ProfileId from = edit::ConvertSource(session->Document(), profile);
    wem::Diagnostics report;
    session->Commit(edit::ConvertProfile(session->Document(), profile, session->Profile(), &report));
    // The edited profile renamed is the same file read from another art tier,
    // or written for the other StarCraft game.
    if (session->Profile() == profile)
        RebuildActor(*doc);
    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("profiles.status.converted"),
                  i18n::tr(edit::ProfileNameKey(from)), i18n::tr(edit::ProfileNameKey(profile)));
    SetStatus(line);
    std::printf("[viewer] %s\n", status_.c_str());
    if (!report.empty())
        std::fprintf(stderr, "%s", io::DescribeWemDiagnostics(report).c_str());
    return true;
}

bool EditService::RecomputeExtents() {
    edit::EditSession* session = Session();
    if (!session)
        return false;
    // Its builder measures the meshes: an open gesture is applied first, so
    // what is measured is what is journalled (plan C45).
    session->Settle();
    const auto started = std::chrono::steady_clock::now();
    const u32 model = session->ModelIndex();
    const bool changed = session->Commit(
        edit::RecomputeExtents(session->Document(), model, edit::SessionExtentOptions(*session)));
    const f32 ms = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                       std::chrono::steady_clock::now() - started)
                       .count();
    char line[256];
    if (changed)
        std::snprintf(line, sizeof(line), i18n::tr("edit.extents.done"),
                      static_cast<int>(edit::ListTimelineClips(session->Document(), model).animations.size()));
    else
        std::snprintf(line, sizeof(line), "%s", i18n::tr("edit.extents.current"));
    SetStatus(line);
    std::printf("[viewer] %s (%.1f ms)\n", status_.c_str(), static_cast<double>(ms));
    return changed;
}

void EditService::PrepareExport() {
    edit::EditSession* session = Session();
    if (!session)
        return;
    // A saved file is what the screen shows (§5.4).
    session->Settle();
    RecomputeExtents();
    SyncIfStale();
}

} // namespace whiteout::flakes
