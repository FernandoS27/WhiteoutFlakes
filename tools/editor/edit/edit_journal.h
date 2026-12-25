#pragma once

// ============================================================================
// The undo journal: what one entry is, and the list that steps them.
//
// An entry is an edit (`EditStep`, edit_step.h) or a selection change, so this
// header knows every kind of edit there is. `EditSession` holds one behind its
// own header (edit_session.h) and steps it; include this only to read entries
// back, as the history tools do.
// ============================================================================

#include "edit/anim_keys.h"
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/element_selection.h"
#include "edit/journal_clock.h"
#include "edit/physics_select.h"
#include "edit/skin_pose.h"
#include "edit/skin_state.h"
#include "edit/uv_edit.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <deque>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes::edit {

/// What the view hides and freezes: Nodes' and Physics' own sets, and the
/// nodes and geosets Nodes, Mesh, Skin and the viewport's Geosets ▸ hide,
/// freeze or show see-through. No more the document than a selection is, and
/// undone as one, so Undo takes a Hide back.
struct ViewHiding {
    IndexSelection nodes;
    IndexSelection frozenNodes;
    IndexSelection seeThroughNodes;
    std::vector<u32> physics;
    /// By geoset id of the actor on screen: the session's copy of the tab's
    /// own sets (`EditSession::KeepGeosetView`).
    std::vector<i32> geosets;
    std::vector<i32> frozenGeosets;
    std::vector<i32> seeThroughGeosets;
};

/// Every selection the session holds, as one value: what a selection entry of
/// the journal puts back.
struct SelectionState {
    NodeSelection nodes;
    MeshSelection meshes;
    ElementSelections elements;
    UvSelections uv;
    /// The UV set `uv`'s corners and edges are numbered in.
    u32 uvSet = 0;
    SkinSelection skin;
    u32 primaryBone = ::whiteout::models::wem::kInvalidNode;
    std::vector<KeyRef> keys;
    PhysicsSelection physics;
    /// Skin's test pose: no more the document than a selection is, and undone
    /// as one, so a bone turned by hand goes back where a painted weight does.
    TestPoseState pose;
    ViewHiding hiding;
};

/// A click, a marquee, Select All: the selection before and after, journalled
/// so Undo steps back through it as through an edit. Never counted as one: the
/// document does not change, so it neither goes stale nor unsaved.
struct SelectionStep {
    SelectionState before;
    SelectionState after;
};

using JournalEntry = std::variant<EditStep, SelectionStep>;

/// What one entry keeps in memory (`MemoryOf`, held_memory.h).
struct HeldMemory {
    /// An array or a mesh other entries, or the document, may hold as well.
    struct Piece {
        const void* of = nullptr;
        u64 bytes = 0;
    };
    u64 own = 0;               ///< Bytes no other entry has.
    std::vector<Piece> shared; ///< Each once.
};

/// How much the journal keeps: the oldest entries go once it holds more than
/// `bytes`, but never one of the last `edits`. A selection is no edit here,
/// and a group is one.
struct JournalLimit {
    u64 bytes = u64{1} << 30;
    u32 edits = 20;
};

/// Inverse-pair commands, not snapshots. Snapshotting the whole document per
/// drag would be simpler, and would stop being viable at the first format
/// heavier than a `.mdx`.
///
/// An entry is an `EditStep`, so every writer — the gizmo, the inspector's
/// forms, the Create button, Delete and Link — lands in one ordered list and
/// one pair of keys. The selection's changes land in the same list, beside
/// them, so Undo walks back through both in the order they were made.
///
/// Places are counted from the first entry ever pushed and never shift: what
/// was dropped for room (`JournalLimit`) keeps its place and answers "gone".
class EditJournal {
public:
    bool CanUndo() const {
        return cursor_ != oldest_;
    }
    bool CanRedo() const {
        return cursor_ < Size();
    }
    usize Size() const {
        return oldest_ + entries_.size();
    }
    /// How many entries are applied: the position a new entry is pushed at.
    usize Cursor() const {
        return cursor_;
    }
    /// The first place Undo still reaches: how many entries were dropped.
    usize Oldest() const {
        return oldest_;
    }
    /// What the entries keep in memory, each shared piece counted once.
    u64 Bytes() const {
        return bytes_;
    }
    void SetLimit(const JournalLimit& limit) {
        limit_ = limit;
    }
    void Clear();
    /// Push one entry. Anything that had been undone is dropped, as in every
    /// editor: the redo branch the user walked away from is gone.
    void Push(JournalEntry entry);
    /// The entry stepped over, or null when there was nothing to step over. A
    /// selection entry leaves the document alone; the session steps it.
    const JournalEntry* Undo(wem::Document& document, u32 model);
    const JournalEntry* Redo(wem::Document& document, u32 model);

    /// Whether the document is where it was at the last save point: undoing
    /// back to it counts, since the document is then what the file holds, and
    /// so does a selection made since, which the file does not hold.
    bool AtSavePoint() const;
    void MarkSavePoint() {
        savePoint_ = cursor_;
    }

    // ---- Groups (MCP_SERVER_PLAN.md M1.1) ----
    /// Entries pushed while a group is open carry its id; Undo and Redo then
    /// step the whole run. 0 closes it. A group never spans a frame.
    void OpenGroup(u32 group, std::string label);
    void CloseGroup() {
        openGroup_ = 0;
        DropOldest();
    }
    u32 OpenGroupId() const {
        return openGroup_;
    }
    /// The group the entry Undo or Redo would step next belongs to; 0 for none.
    u32 UndoGroup() const {
        return cursor_ != 0 ? GroupAt(cursor_ - 1) : 0u;
    }
    u32 RedoGroup() const {
        return GroupAt(cursor_);
    }
    /// The label a group was opened with; empty for 0 or one that left no entry.
    const std::string& LabelOf(u32 group) const;
    /// Entry @p index's group (0 for none), and whether it is a selection.
    u32 GroupAt(usize index) const {
        return Holds(index) ? groups_[index - oldest_] : 0u;
    }
    bool SelectionAt(usize index) const {
        return Holds(index) && std::holds_alternative<SelectionStep>(entries_[index - oldest_]);
    }
    /// Entry @p index, or null past the end (MCP_NEXT_PLAN.md 7.1) and for one
    /// dropped for room.
    const JournalEntry* At(usize index) const {
        return Holds(index) ? &entries_[index - oldest_] : nullptr;
    }
    /// Entries pushed with no group open -- the user's -- and of those the
    /// selections, ever: what tells an agent the user worked since it looked.
    u64 UserPushes() const {
        return userPushes_;
    }
    u64 UserSelections() const {
        return userSelections_;
    }
    /// Where it stands, in serials that never repeat (journal_clock.h).
    JournalClock Clock() const;
    /// Drop every entry from @p size on: what an aborted group leaves behind,
    /// with no redo branch.
    void Truncate(usize size);

private:
    /// No cursor reaches it: the save point was on a redo branch a push dropped,
    /// or before the oldest entry kept.
    static constexpr usize kLostSavePoint = ~usize{0};

    bool Holds(usize index) const {
        return index >= oldest_ && index < Size();
    }
    /// Whether entries [@p from, @p to) are selection entries alone.
    bool OnlySelections(usize from, usize to) const;
    /// Counts @p held in, or out again.
    void Hold(const HeldMemory& held);
    void Release(const HeldMemory& held);
    /// Drops every entry from @p size on.
    void Cut(usize size);
    /// Drops the oldest entries past the limit; none while a group is open.
    void DropOldest();

    /// Places [`oldest_`, `Size()`).
    std::deque<JournalEntry> entries_;
    /// Parallel to `entries_`: each one's group, 0 for none.
    std::vector<u32> groups_;
    /// Parallel to `entries_`: each one's serial, rising.
    std::vector<u64> serials_;
    /// Parallel to `entries_`: what each one keeps.
    std::deque<HeldMemory> held_;
    /// How many entries keep each shared piece.
    std::unordered_map<const void*, u32> holders_;
    u64 bytes_ = 0;
    JournalLimit limit_;
    usize oldest_ = 0;
    /// The last serial dropped for room.
    u64 droppedSerial_ = 0;
    u64 issued_ = 0;
    std::vector<std::pair<u32, std::string>> labels_;
    u32 openGroup_ = 0;
    usize cursor_ = 0;
    usize savePoint_ = 0;
    u64 userPushes_ = 0;
    u64 userSelections_ = 0;
};

} // namespace whiteout::flakes::edit
