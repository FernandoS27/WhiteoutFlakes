#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/model_template.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <chrono>
#include <cstdio>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

/// §10.5: the picture may lag the buffer by this long before it is rebuilt,
/// and only while a rebuild stays inside the budget below.
constexpr f32 kRebuildDelaySeconds = 0.25f;
constexpr f32 kRebuildBudgetMs = 50.0f;

/// §2's tie-break. `Document::defaultProfile` is `profiles.front()`, which is
/// `Wc3Classic` for any file with a single classic layer — so taking the
/// default would flip a model that was being drawn in HD to SD at the moment
/// the user asked to edit it. Entering Edit Mode changes what the model *is*,
/// not what it looks like.
wem::ProfileId PickProfile(const wem::Document& document, bool hd) {
    const wem::ProfileId wanted = hd ? wem::ProfileId::Wc3Reforged : wem::ProfileId::Wc3Classic;
    if (document.carries(wanted))
        return wanted;
    return document.defaultProfile;
}

} // namespace

EditService::EditService(renderer::RenderService& service, DocumentManager& documents,
                         PlaybackController& playback, DocumentLoader& loader)
    : service_(service), documents_(documents), playback_(playback), loader_(loader) {}

bool EditService::IsHd() const {
    return service_.EffectiveRenderMode(service_.SceneAt(documents_.ActiveScene())) == RenderMode::HD;
}

edit::EditRefusal EditService::Refusal(wem::ProfileId* profile) const {
    const DocumentState& state = documents_.ActiveState();
    // Already open: the gate has been passed and the button says so.
    if (state.edit) {
        if (profile)
            *profile = state.edit->Profile();
        return edit::EditRefusal::None;
    }
    return edit::EditRefusalForLoaded(state, playback_.FocusActor(), IsHd(), profile);
}

edit::EditSession* EditService::Session() {
    Document* doc = documents_.Active();
    return doc ? doc->state.edit.get() : nullptr;
}

const edit::EditSession* EditService::Session() const {
    const Document* doc = documents_.Active();
    return doc ? doc->state.edit.get() : nullptr;
}

Workspace EditService::ActiveWorkspace() const {
    // A Preview document has one workspace whatever the field says, so a tab
    // switched away from mid-edit cannot report a workspace it is not showing.
    const DocumentState& state = documents_.ActiveState();
    return state.mode == ViewerMode::Edit ? state.workspace : Workspace::Preview;
}

bool EditService::Enter() {
    status_.clear();
    Document* doc = documents_.Active();
    if (!doc)
        return false;
    DocumentState& state = doc->state;
    if (state.edit)
        return true;

    model::Actor* actor = playback_.FocusActor();
    const edit::EditRefusal refusal = edit::EditRefusalForLoaded(state, actor, IsHd());
    if (refusal != edit::EditRefusal::None) {
        status_ = i18n::tr(edit::EditRefusalKey(refusal));
        std::fprintf(stderr, "[viewer] Edit Mode refused: %s\n", status_.c_str());
        return false;
    }

    auto* source = dynamic_cast<model::IModelSource*>(actor->animation.Source().get());
    if (!source)
        return false;

    // Synchronous, unlike a file open: a Warcraft III conversion is
    // milliseconds, and running it on the task thread would have the converter
    // reading the very adapter the render thread is drawing.
    io::WemExportOptions options;
    options.documentName = io::PathToUtf8(state.modelPath.stem());
    io::WemExportResult exported =
        io::ExportModelToWem(*source, service_.Scene().ActiveContentProvider(), options);
    if (!exported.ok()) {
        status_ = exported.error;
        std::fprintf(stderr, "[viewer] Edit Mode: conversion FAILED: %s\n", exported.error.c_str());
        return false;
    }
    // A lossy conversion that succeeded and one that failed are different
    // states, and this is the one the user can act on. Said at the moment the
    // conversion was asked for, which is the only moment it can be explained.
    if (!exported.diagnostics.empty())
        std::fprintf(stderr, "[viewer] Edit Mode: %zu conversion diagnostic(s)\n%s",
                     exported.diagnostics.size(),
                     io::DescribeWemDiagnostics(exported.diagnostics).c_str());

    const wem::ProfileId profile = PickProfile(*exported.document, IsHd());
    // The predicate again, now against what the converter actually produced.
    // It can only fail if `fromMdx` stopped declaring what it drew, which is
    // worth reporting rather than drawing a model from a document nobody holds.
    const edit::EditRefusal after = edit::EditRefusalFor(*exported.document, profile);
    if (after != edit::EditRefusal::None) {
        status_ = i18n::tr(edit::EditRefusalKey(after));
        std::fprintf(stderr, "[viewer] Edit Mode refused after conversion: %s\n", status_.c_str());
        return false;
    }

    state.edit = std::make_unique<edit::EditSession>(std::move(*exported.document), profile);
    state.mode = ViewerMode::Edit;
    state.workspace = Workspace::Preview;
    state.autoRebuild = true;
    state.sinceLastEdit = 0.0f;
    if (!RebuildActor(*doc)) {
        state.edit.reset();
        state.mode = ViewerMode::Preview;
        return false;
    }

    char line[256];
    std::snprintf(line, sizeof(line), i18n::tr("edit.entered"), wem::Profile(profile).displayName);
    status_ = line;
    std::printf("[viewer] %s\n", status_.c_str());
    return true;
}

void EditService::CloseEditor() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return;
    // FIRST, while the workspace field still says where we are: leaving Nodes is
    // what restarts the transport, and clearing the field by hand would make
    // that a no-op and leave the model paused.
    SetWorkspace(Workspace::Preview);
    doc->state.edit.reset();
    doc->state.mode = ViewerMode::Preview;
    status_.clear();
    loader_.ReloadActiveModel();
}

void EditService::SetWorkspace(Workspace workspace) {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    DocumentState& state = doc->state;
    const Workspace previous = state.workspace;
    if (previous == workspace)
        return;
    state.workspace = workspace;

    if (workspace == Workspace::Nodes) {
        // The rest pose is the whole point of the workspace: the clock stops,
        // the actor is pinned at its bind, and `Tick` holds its cloth — a solver
        // keeps stepping while the clock is paused, and a cape drooping under a
        // skeleton meant to be at rest is not a rest pose. Held on the actor, not
        // through the global setting, which is the user's: saved to the ini,
        // shared by every tab, and never restored for a tab closed from here.
        state.restorePlaying = !playback_.IsPaused();
        playback_.SetPaused(true);
        service_.SetActiveScene(doc->scene);
        service_.RewindScene();
        service_.SceneAt(doc->scene).SetPlaybackState(PlaybackState::Paused);
    } else if (previous == Workspace::Nodes) {
        if (model::Actor* actor = playback_.FocusActor()) {
            actor->restPose = false;
            actor->holdClothDeform = false;
        }
        if (state.restorePlaying)
            playback_.SetPaused(false);
        // Leaving the workspace is one of §10's rebuild moments.
        SyncIfStale();
    }
    // Materials neither pauses nor rests the model: materials animate, and an
    // edit is judged in motion (EDIT_MODE_MATERIALS_DESIGN.md §2.2). Leaving it
    // is a rebuild moment all the same.
    if (previous == Workspace::Materials)
        SyncIfStale();
}

bool EditService::Apply() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    return RebuildActor(*doc);
}

void EditService::SyncIfStale() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || !doc->state.edit->Stale())
        return;
    RebuildActor(*doc);
}

void EditService::Tick(f32 dt) {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    DocumentState& state = doc->state;
    if (!state.edit)
        return;

    // Re-asserted per frame rather than stamped once: a rebuild hands back a
    // new actor, and a document switched away from and back keeps its workspace.
    if (model::Actor* actor = playback_.FocusActor()) {
        actor->restPose = state.workspace == Workspace::Nodes;
        actor->holdClothDeform = actor->restPose;
    }

    if (!state.edit->Stale()) {
        state.sinceLastEdit = 0.0f;
        return;
    }
    if (!state.autoRebuild)
        return;
    state.sinceLastEdit += dt;
    if (state.sinceLastEdit >= kRebuildDelaySeconds)
        RebuildActor(*doc);
}

bool EditService::RebuildActor(Document& doc) {
    DocumentState& state = doc.state;
    edit::EditSession* session = state.edit.get();
    if (!session)
        return false;

    service_.SetActiveScene(doc.scene);

    // What survives a rebuild, because a rebuild is not a reload (§10). The
    // free camera, the selection, the tracks and the workspace are not touched
    // at all (a model camera is the model's, re-read below); these two live on
    // the actor, which is about to be replaced.
    const model::Actor* previous = playback_.FocusActor();
    const u32 team = previous ? previous->teamColor : 0x000000FFu;
    const i32 sequence = previous ? previous->animation.ActiveSequenceIndex() : 0;
    // Only a rebuild that is CATCHING UP to an edit is measured against the
    // budget. The one on entry is the cold spawn — first mesh upload, empty
    // texture cache — and judging the incremental path by it would switch
    // auto-rebuild off for every document before a single edit was made.
    const bool catchingUp = session->Stale();

    const auto started = std::chrono::steady_clock::now();
    service_.Loader().RequestClearAll();

    // SpawnWemDocument takes the host's parsed document, which is what every
    // host with a profile dialog already has. The copy is the price of the
    // buffer staying the truth: the spawn converts it to a native model and
    // keeps nothing.
    io::WemDocument staged;
    staged.document = session->Document();
    staged.name = io::PathToUtf8(state.modelPath.filename());
    model::Actor* hero = service_.Loader().SpawnWemDocument(staged, session->Profile());
    if (!hero) {
        std::fprintf(stderr, "[viewer] Edit Mode: rebuild FAILED for %s\n",
                     io::PathToUtf8(state.modelPath).c_str());
        return false;
    }

    state.focusActor = hero->handle;
    hero->ignoreNonLooping = playback_.LoopNonLooping();
    hero->SetTeamColor(static_cast<u8>(team & 0xFFu), static_cast<u8>((team >> 8) & 0xFFu),
                       static_cast<u8>((team >> 16) & 0xFFu));
    playback_.RefreshSequences(state, hero, /*resetSelection=*/false);
    if (sequence >= 0 && sequence < static_cast<i32>(state.sequences.size()))
        hero->animation.SetActiveSequenceIndex(sequence);
    // After the sequence: an animated camera samples the one now playing.
    playback_.RefreshCameraPresets(hero);
    hero->restPose = state.workspace == Workspace::Nodes;
    hero->holdClothDeform = hero->restPose;

    const auto elapsed = std::chrono::steady_clock::now() - started;
    state.lastRebuildMs =
        std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(elapsed).count();
    state.sinceLastEdit = 0.0f;
    session->MarkBuilt();

    // The budget is measured, not assumed: above it the viewer stops rebuilding
    // this document on its own and the Apply button lights instead.
    if (catchingUp && state.lastRebuildMs > kRebuildBudgetMs && state.autoRebuild) {
        state.autoRebuild = false;
        std::fprintf(stderr, "[viewer] Edit Mode: rebuild took %.1f ms, past the %.0f ms budget — "
                             "auto-rebuild off for this document\n",
                     static_cast<double>(state.lastRebuildMs),
                     static_cast<double>(kRebuildBudgetMs));
    }
    return true;
}

} // namespace whiteout::flakes
