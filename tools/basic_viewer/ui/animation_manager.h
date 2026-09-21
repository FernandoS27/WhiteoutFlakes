#pragma once

// ============================================================================
// Manage Animations (EDIT_MODE_ANIMATIONS_DESIGN.md §7): the model's clips in a
// table — animations, then global loops — opened from Tools ▸ Animations... and
// from the ribbon's Tools group, in every Edit Mode workspace. Non-modal, like
// Select from List: an animation can be picked from anywhere, and it is edited
// in the Animations workspace.
//
// It is not the StarCraft II Animation window of the Playback group
// (ui/animation_window.h), which layers plays and is unchanged.
// ============================================================================

#include "edit/edit_step.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <string>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
struct UiContext;

class AnimationManager {
public:
    explicit AnimationManager(UiContext& ctx);

    bool IsOpen() const {
        return open_;
    }
    /// Opens on the timeline's row.
    void Open();
    void Close() {
        open_ = false;
    }

    void Build();

    /// The `--ui-shot` harness: open with @p clip's row selected.
    void OpenForShot(u32 clip);

    /// Open with New's popup up: the timeline's New Animation... (§6.1).
    void OpenNew();
    /// The `--ui-shot` harness: New held open on "Start from pose of", so the
    /// Based-on row and its fields are in the picture (READABILITY §10.8).
    void OpenNewForShot() {
        OpenNew();
        shotHoldNew_ = true;
        basedOn_ = 2;
    }

private:
    void BuildTable(edit::EditSession& session);
    /// New, Duplicate and Delete, under the table (§7.3, §7.4, §7.6).
    void BuildCommands(edit::EditSession& session);
    void BuildNewPopup(edit::EditSession& session);
    void BuildDeletePopup(edit::EditSession& session);
    /// The selected row's fields, each one journal entry per gesture (§7.5).
    void BuildFields(edit::EditSession& session);
    /// Commit @p step and, when it did something, keep the picture in step.
    void CommitClipEdit(edit::EditSession& session, edit::EditStep step);

    UiContext& ctx_;
    bool open_ = false;
    /// The selected row, a `Document::clips` index. Not the timeline's clip:
    /// clicking a row selects it here, and only a double-click puts it on the
    /// timeline.
    u32 selected_ = ::whiteout::models::wem::kInvalidIndex;
    /// The buffer the selection belongs to; another one closes the window.
    const edit::EditSession* session_ = nullptr;
    /// The session's clip numbering the selection was last read against.
    u32 clipNumbering_ = 0;
    bool openNew_ = false;
    bool shotHoldNew_ = false;
    bool confirmDelete_ = false;

    // ---- New's popup ----
    std::string newName_;
    f32 newDuration_ = 1.0f;
    i32 newKind_ = 0; ///< 0 animation, 1 global loop.
    bool newLooping_ = true;
    /// What New starts from (EDIT_MODE_READABILITY_DESIGN.md §10.8): 0 empty,
    /// 1 a copy of @ref basedSource_, 2 its pose at @ref basedMs_.
    i32 basedOn_ = 0;
    u32 basedSource_ = ::whiteout::models::wem::kInvalidIndex;
    i32 basedMs_ = 0;

    // ---- The fields: what the row showed when a gesture began ----
    u32 fieldsClip_ = ::whiteout::models::wem::kInvalidIndex;
    /// Whether each field was being typed in last frame: its buffer follows the
    /// document otherwise.
    bool nameEditing_ = false;
    bool durationEditing_ = false;
    bool speedEditing_ = false;
    bool rarityEditing_ = false;
    std::string nameBuffer_;
    f32 durationBuffer_ = 0.0f;
    bool stretch_ = false;
    f32 moveSpeed_ = 0.0f;
    f32 rarity_ = 0.0f;
};

} // namespace whiteout::flakes
