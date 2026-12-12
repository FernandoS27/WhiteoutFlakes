#include "ui/services/curve_editor.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_stage_doc.h"
#include "edit/timeline_state.h"
#include "ui/services/curve_tree.h"
#include "ui/services/curve_window.h"
#include "ui/ui_context.h"
#include "ui/viewer_ui.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <algorithm>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

CurveEditor::CurveEditor(UiContext& ctx, KeyProperties& keyProperties) : ctx_(ctx), keyProperties_(keyProperties) {}

CurveEditor::~CurveEditor() = default;

CurveWindow* CurveEditor::KeyFocus() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!keyFocus_ || !session)
        return nullptr;
    for (const std::unique_ptr<CurveWindow>& window : windows_)
        if (window.get() == keyFocus_)
            return window->Session() == session ? keyFocus_ : nullptr;
    return nullptr;
}

CurveWindow* CurveEditor::TrackWindow(const wem::TrackTarget& target) const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    for (const std::unique_ptr<CurveWindow>& window : windows_)
        if (window->Session() == session && window->Shows(target))
            return window.get();
    return nullptr;
}

CurveWindow* CurveEditor::ToolWindow() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    for (const std::unique_ptr<CurveWindow>& window : windows_)
        if (window->Session() == session && window->IsTool())
            return window.get();
    return nullptr;
}

void CurveEditor::OpenTrack(const edit::TrackRow& row) {
    OpenTrack(std::span<const edit::TrackRow>(&row, 1));
}

void CurveEditor::OpenTrack(std::span<const edit::TrackRow> rows) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || rows.empty())
        return;
    // One window per track: opening it again brings it to the front (§3.1).
    for (const std::unique_ptr<CurveWindow>& open : windows_)
        if (open->Session() == session && open->Shows(rows)) {
            Raise(*session, *open);
            return;
        }
    windows_.push_back(std::make_unique<CurveWindow>(ctx_, keyProperties_, *this, *session, rows, serial_++));
    Raise(*session, *windows_.back());
}

void CurveEditor::Raise(edit::EditSession& session, CurveWindow& window) {
    window.Raise();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (state.workspace != Workspace::Materials)
        return;
    window.ShowInMaterials();
    // The model plays on there: the curves are of the animation it plays.
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = edit::ClipOfSequence(state.drawn->Sequences(document, model, session.DrawnProfile()),
                                          ctx_.app.Playback().ActiveSequence());
    if (edit::IsModelClip(document, model, clip) && clip != session.Timeline().clip)
        ctx_.app.Edit().SetTimelineClip(clip);
}

void CurveEditor::OpenTool(std::span<const edit::TrackRow> rows, bool followSelection) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // In Effects it edits the animation the stage plays, else the first, as
    // Animations would have chosen on entry.
    if (ctx_.app.Documents().ActiveState().workspace == Workspace::Effects) {
        const wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        u32 clip = edit::ClipOfSequence(document, model, ctx_.app.Ui().Effects().Sequence());
        if (!edit::IsModelClip(document, model, clip))
            clip = session->Timeline().clip;
        for (u32 c = 0; c < document.clips.size() && !edit::IsModelClip(document, model, clip); ++c)
            clip = c;
        if (edit::IsModelClip(document, model, clip) && clip != session->Timeline().clip)
            ctx_.app.Edit().SetTimelineClip(clip);
    }
    CurveWindow* tool = ToolWindow();
    if (!tool) {
        windows_.push_back(std::make_unique<CurveWindow>(ctx_, keyProperties_, *this, *session));
        tool = windows_.back().get();
    }
    Raise(*session, *tool);
    if (followSelection)
        tool->Tree()->SetFollowSelection(true);
    if (!rows.empty()) {
        // Show in Curve Editor: the row itself, which Follow selection would
        // otherwise replace when it is not a selected node's.
        if (!followSelection)
            tool->Tree()->SetFollowSelection(false);
        tool->Tree()->Select(rows);
    }
}

void CurveEditor::RequestTvAnim(u32 slot, u32 ordinal, bool remove) {
    ctx_.OpenTvAnim(slot, ordinal, remove);
}

void CurveEditor::Build() {
    ViewerApp& app = ctx_.app;
    DocumentManager& documents = app.Documents();
    // A document's windows go with it (§3.3).
    std::vector<edit::EditSession*> live;
    for (i32 d = 0; d < documents.Count(); ++d)
        if (const Document* document = documents.At(d); document && document->state.edit)
            live.push_back(document->state.edit.get());
    std::erase_if(windows_, [&](const std::unique_ptr<CurveWindow>& window) {
        return std::find(live.begin(), live.end(), window->Session()) == live.end();
    });

    keyFocus_ = nullptr;
    const DocumentState& state = documents.ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const bool editing = state.mode == ViewerMode::Edit && session;
    const bool shown = editing && (state.workspace == Workspace::Animations || state.workspace == Workspace::Effects);
    const bool materials = editing && state.workspace == Workspace::Materials;
    std::vector<CurveWindow*> closed;
    // By index: a window can open another while it is drawn (Show in Curve
    // Editor), which moves the vector but not the windows.
    for (usize w = 0; w < windows_.size(); ++w) {
        CurveWindow* window = windows_[w].get();
        if (!(shown || (materials && window->InMaterials())) || window->Session() != session) {
            // Drawn only while its document is active and in Animations or
            // Effects, or Materials for one opened there; it keeps its state
            // while hidden.
            const auto it = std::find(live.begin(), live.end(), window->Session());
            window->Hide(it != live.end() ? *it : nullptr);
            continue;
        }
        if (!window->Build(*session)) {
            closed.push_back(window);
            continue;
        }
        if (window->HadFocus())
            keyFocus_ = window;
    }
    std::erase_if(windows_, [&](const std::unique_ptr<CurveWindow>& window) {
        return std::find(closed.begin(), closed.end(), window.get()) != closed.end();
    });
}

} // namespace whiteout::flakes
