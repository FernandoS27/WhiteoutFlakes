#pragma once

// ============================================================================
// The Animations workspace's timeline (EDIT_MODE_ANIMATIONS_DESIGN.md §6): a
// strip across the bottom of the 3D view, from the rail to the right panel, in
// three rows — Max's time slider, the track bar under it, and the controls,
// which fold into a More button from the right when the strip is narrow.
//
// The drawing and hit-testing are tools/common/imgui_timeline's, which knows
// nothing about WEM. This builds the columns from the session and turns what
// the widget hands back into playhead moves and key edits: selecting columns,
// moving and copying them, the context menu (§6.4–6.7). The playhead itself,
// the pose and the transport belong to `EditService`, which runs outside the
// ImGui frame.
// ============================================================================

#include "edit/anim_edits.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
class AnimationManager;
class KeyProperties;
struct UiContext;

namespace tools {
struct TrackBarResult;
}

class AnimationTimeline {
public:
    AnimationTimeline(UiContext& ctx, AnimationManager& manager, KeyProperties& keyProperties);

    /// Pinned under the 3D view while the active document is in the Animations
    /// workspace, and nothing otherwise.
    void Build();

    // ---- The keys (§2.4), for ViewerUI::HandleShortcuts ----
    void TogglePlay();
    void GoToStart();
    void GoToEnd();
    /// One frame in a frame scale, else one snap step, or one millisecond with
    /// snap off.
    void Step(i32 direction);
    /// `<` and `>` (§10.1): the playhead to the previous or next key column of
    /// the SELECTION, which is where there is actually something to edit.
    /// Nothing when there is none that way.
    void SeekAdjacentKey(i32 direction);
    /// Set Key (§5.6): the selected nodes keyed where they are, on the channels
    /// the filter shows. One entry; the picture does not change.
    void SetKey();
    /// Whether Set Key has anything to do now.
    bool CanSetKey() const;
    /// Del (§6.6): the selected keys erased, as one entry.
    void EraseSelectedKeys();

    /// The `edit-anim-keys` shot (§14, A7): the first half's columns selected,
    /// and the context menu held open on the first of them.
    void OpenKeysForShot();
    /// The `edit-anim-fold` shot: the More button's list held open, in a window
    /// narrow enough (`--ui-shot-width`) that the controls row has folded.
    void HoldMoreForShot();

private:
    void BuildBody(edit::EditSession& session, f32 width);
    void BuildEmpty(f32 width, f32 height);
    void BuildControls(edit::EditSession& session);
    void BuildTransport(edit::EditSession& session, u32 durationMs);
    /// Where the next or previous key column is from the playhead, or the
    /// playhead itself when there is none that way. Reads @ref columns_, so it
    /// is for the transport buttons and anything else drawn inside `Build`.
    u32 AdjacentKey(u32 ms, i32 direction) const;
    /// The columns as the session stands. What a caller running OUTSIDE the
    /// strip's own draw has to use: @ref columns_ is filled during `Build`, so
    /// a shortcut would read an empty list on the first frame in this
    /// workspace and a stale one on every other.
    std::vector<edit::TrackColumn> ColumnsNow(const edit::EditSession& session) const;
    /// @p ms as the timeline takes a time it is asked for (§6.2): snapped to
    /// the step when snap is on — or off, with Ctrl held — and a whole
    /// millisecond either way.
    u32 Snapped(const edit::EditSession& session, f32 ms) const;

    // ---- The key selection and its edits (§6.4–6.7) ----
    /// Clicks, the marquee, a double-click and a right-click on the bar.
    void HandleTrackBar(edit::EditSession& session, const tools::TrackBarResult& bar, u32 durationMs);
    /// @p anchorMs is the grabbed column's time, which the snap lands on a step.
    void BeginKeyMove(edit::EditSession& session, bool copy, u32 anchorMs);
    void UpdateKeyMove(edit::EditSession& session, const tools::TrackBarResult& bar, u32 durationMs);
    /// Release commits the move as one entry; Esc, or a move that ends where
    /// it began, puts the document back as it was before the press.
    void EndKeyMove(edit::EditSession& session, bool keep);
    void BuildContextMenu(edit::EditSession& session);
    /// The keys at @p ms that the bar counts: its subject's, through the
    /// filter.
    std::vector<edit::KeyRef> KeysIn(const edit::EditSession& session, std::span<const u32> ms) const;
    /// The key selection was chosen on the node selection and the filter as they
    /// were: another node selection clears it, and another filter prunes it.
    /// Another node selection also gives the bar back to the nodes
    /// (EDIT_MODE_TVANIM_DESIGN.md §6.3).
    void FollowNodeSelection(edit::EditSession& session);

    UiContext& ctx_;
    AnimationManager& manager_;
    KeyProperties& keyProperties_;
    /// This frame's columns: what the track bar draws and the key buttons walk.
    std::vector<edit::TrackColumn> columns_;

    /// A move of the selected keys in flight (§6.5): the press's capture and
    /// detached base, the keys it carries, and where they are now.
    bool keyMoving_ = false;
    edit::KeyDrag keyMove_;
    std::vector<edit::KeyRef> keyMoveKeys_;
    i32 keyMoveOffset_ = 0;
    u32 keyMoveAnchor_ = 0;
    bool keyMoveCopy_ = false;
    /// Where the move lands on keys it does not carry: the red outlines.
    std::vector<u32> overwritten_;

    /// Shift+click's other end: the last column clicked.
    bool hasAnchor_ = false;
    u32 anchorMs_ = 0;

    const edit::EditSession* watchedSession_ = nullptr;
    std::vector<u32> watchedNodes_;
    u8 watchedFilter_ = edit::kTrsAll;

    /// The context menu: opened next frame, on the column at `menuMs_` or on
    /// an empty stretch.
    bool openMenu_ = false;
    bool menuOnColumn_ = false;
    u32 menuMs_ = 0;
    /// The `edit-anim-keys` shot's: held open every frame, over its column.
    bool shotHoldMenu_ = false;
    /// The `edit-anim-fold` shot's: the folded controls' list, held the same way.
    bool shotHoldMore_ = false;
    /// This frame's track bar, where a held menu is placed.
    ImVec2 barMin_{};
    ImVec2 barMax_{};
    u32 barDurationMs_ = 0;
};

} // namespace whiteout::flakes
