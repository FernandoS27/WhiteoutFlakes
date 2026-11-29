#pragma once

// ============================================================================
// The Curve Editor (EDIT_MODE_CURVE_EDITOR_DESIGN.md §3, §10): the tool window
// and the track windows of every open document. It opens them, finds the
// track window a channel already has, closes a document's windows with the
// document, draws the active document's in the Animations workspace, and
// tells ViewerUI::HandleShortcuts which of them has the keyboard.
// ============================================================================

#include "whiteout/flakes/types.h"

#include "edit/anim_channels.h"

#include <memory>
#include <span>
#include <vector>
#include <whiteout/models/wem/anim/clip.h>

namespace whiteout::flakes {

struct UiContext;
class KeyProperties;
class CurveWindow;

class CurveEditor {
public:
    CurveEditor(UiContext& ctx, KeyProperties& keyProperties);
    ~CurveEditor();

    /// @p row's track window on the active document, brought to the front if
    /// it has one already (§3.1).
    void OpenTrack(const edit::TrackRow& row);
    /// The tool window on the active document. With @p rows, those rows are
    /// selected in its tree and scrolled to; with @p followSelection, its tree
    /// follows the view's selection (§3.1, §9.2).
    void OpenTool(std::span<const edit::TrackRow> rows = {}, bool followSelection = false);
    /// The TVAnim Editor asked for on a layer, from the tree's menu: opened,
    /// or with @p remove opened on its question (EDIT_MODE_TVANIM_DESIGN.md §3.2).
    void RequestTvAnim(u32 slot, u32 ordinal, bool remove = false);

    /// Once a frame, after the panels: the active document's windows in the
    /// Animations workspace, and every closed document's windows dropped.
    void Build();

    /// The window that had the keyboard when the windows were last drawn, or
    /// null: Del, Ctrl+A, F and Esc go there rather than to the timeline (§10).
    /// Shortcuts run before the windows are drawn, so this is last frame's
    /// answer, and it is checked against the document that is active now: a
    /// document closed or a tab changed since must not take this frame's Del.
    CurveWindow* KeyFocus() const;

    /// The active document's track window on @p target, or null.
    CurveWindow* TrackWindow(const ::whiteout::models::wem::TrackTarget& target) const;
    /// The active document's tool window, or null.
    CurveWindow* ToolWindow() const;

private:
    UiContext& ctx_;
    KeyProperties& keyProperties_;
    std::vector<std::unique_ptr<CurveWindow>> windows_;
    CurveWindow* keyFocus_ = nullptr;
    u32 serial_ = 0;
};

} // namespace whiteout::flakes
