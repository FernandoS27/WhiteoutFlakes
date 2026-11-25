#pragma once

// ============================================================================
// Sequences (EDIT_MODE_ANIMATIONS_DESIGN.md §7): the model's clips in a table —
// animations, then global loops — opened from Tools ▸ Sequences... and from the
// ribbon's Tools group, in the Animations workspace, where they are edited.
// Non-modal, like Select from List. Rows are picked as any list's are (Ctrl,
// Shift), and the commands and the shared fields act on every picked row (§7.9).
// The rows are put in order, each among its kind, by dragging them or with the
// arrows, which is the order every export writes them in (§7.10).
//
// It is not the StarCraft II Animation window of the Playback group
// (ui/animation_window.h), which layers plays and is unchanged.
// ============================================================================

#include "edit/anim_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
struct EditStep;
} // namespace edit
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

    // ---- The keys the window takes while it has the keyboard ----
    /// Whether it had the keyboard's focus when last drawn, in Animations.
    bool HadFocus() const;
    /// Select All: every row picked.
    void PickAll();
    /// Delete: the picked rows, asked first when they hold keys (§7.6).
    void RequestDelete();

    /// The `--ui-shot` harness: open with @p clip's row selected.
    void OpenForShot(u32 clip);
    /// The `--ui-shot` harness: @p clips picked, the last the row whose fields
    /// show, the duration in @p mode.
    void PickForShot(std::vector<u32> clips, edit::DurationMode mode);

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
    /// New, Duplicate, Reverse, Mirror and Delete, under the table (§7.3, §7.4,
    /// §7.6, §7.8, §7.9), and the arrows that move the picked rows (§7.10).
    void BuildCommands(edit::EditSession& session);
    void BuildNewPopup(edit::EditSession& session);
    void BuildMirrorPopup(edit::EditSession& session);
    /// The cycle tools (EDIT_MODE_ANIMATION_NEXT_PLAN.md P2): Make Seamless and
    /// Offset Half Cycle, each over the picked animations, one undo step.
    void BuildSeamlessPopup(edit::EditSession& session);
    void BuildOffsetPopup(edit::EditSession& session);
    void BuildDeletePopup(edit::EditSession& session);
    /// The picked rows' fields, each one journal entry per gesture (§7.5).
    void BuildFields(edit::EditSession& session);
    /// A click on @p clip's row: alone, Ctrl toggles it, Shift takes the range
    /// from the anchor in @p order, the rows as drawn.
    void Click(u32 clip, const std::vector<u32>& order);
    /// The picked rows that are still the model's, in index order.
    std::vector<u32> Picked(const edit::EditSession& session) const;
    /// Commit @p step and, when it did something, keep the picture in step.
    void CommitClipEdit(edit::EditSession& session, edit::EditStep step);
    /// One step per clip of @p clips, from @p make, undone as one when there
    /// are several: the Undo tooltip names it @p labelKey's command and the count.
    void CommitEach(edit::EditSession& session, const char* labelKey, const std::vector<u32>& clips,
                    const std::function<edit::EditStep(u32)>& make);
    /// The model's clips put in @p order as one entry (§7.10); the picked
    /// rows follow their clips.
    void Reorder(edit::EditSession& session, const std::vector<u32>& order);
    /// After a commit that added or removed a clip: the rows read again.
    void Renumbered(edit::EditSession& session);
    /// @p picked removed as one entry, the row in the first one's place picked.
    void DeletePicked(edit::EditSession& session, const std::vector<u32>& picked);

    UiContext& ctx_;
    bool open_ = false;
    bool focused_ = false;
    /// The row whose fields show, a `Document::clips` index. Not the timeline's
    /// clip: clicking a row selects it here, and only a double-click puts it on
    /// the timeline.
    u32 selected_ = ::whiteout::models::wem::kInvalidIndex;
    /// Every picked row, in index order; @ref selected_ among them.
    std::vector<u32> picked_;
    /// Where a Shift+click's range starts.
    u32 anchor_ = ::whiteout::models::wem::kInvalidIndex;
    /// The buffer the selection belongs to; another one closes the window.
    const edit::EditSession* session_ = nullptr;
    /// The session's clip numbering the selection was last read against.
    u32 clipNumbering_ = 0;
    /// The rows a drag carries: the picked ones of its kind when it started
    /// on one of them, else its own row.
    std::vector<u32> dragRows_;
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

    /// Mirror's plane: `skinning::MirrorAxis`, Y the Warcraft III left and right.
    i32 mirrorAxis_ = 1;
    /// Make Seamless's blend before the end, and the side Offset Half Cycle
    /// moves (0 left, 1 right).
    i32 seamBlendMs_ = 100;
    i32 offsetSide_ = 1;
    /// The seam under Looping, kept per clip and edit generation: two poses
    /// read is too much for every frame the window is up.
    u32 seamClip_ = ::whiteout::models::wem::kInvalidIndex;
    u32 seamGeneration_ = 0;
    f32 seamDegrees_ = 0.0f;
    f32 seamDistance_ = 0.0f;
    u32 seamNode_ = ::whiteout::models::wem::kInvalidNode;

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
    edit::DurationMode durationMode_ = edit::DurationMode::Extend;
    f32 moveSpeed_ = 0.0f;
    f32 rarity_ = 0.0f;
};

} // namespace whiteout::flakes
