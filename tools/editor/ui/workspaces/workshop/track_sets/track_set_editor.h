#pragma once

// ============================================================================
// The Workshop's Track Sets tool (track_set_edits.h), drawn in the Workshop
// panel: the model's sets, the node tree with a box per track of the set being
// edited, and the animations that play it and at what priority — the
// StarCraft II Art Tools' Track Sets Editor and the Anim Props' track set list
// in one place.
// ============================================================================

#include "edit/tool_message.h"
#include "ui/node_rows.h"
#include "ui/pick_lists.h"
#include "ui/row_names.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

class TrackSetEditor {
public:
    explicit TrackSetEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);
    /// Delete, while the list of sets was the last thing clicked: the picked
    /// set. False when it is not the list's.
    bool Erase(edit::EditSession& session);
    void BeginRename(edit::EditSession& session);

private:
    void Remove(edit::EditSession& session, u32 set);
    void Rename(edit::EditSession& session, u32 set, const std::string& name);
    void BuildSets(edit::EditSession& session);
    void BuildUses(edit::EditSession& session, u32 set);
    void BuildTracks(edit::EditSession& session, u32 set);
    void BuildNode(edit::EditSession& session, u32 set, u32 node);
    /// The node's row and, open, its tracks' rows; returns whether it is open.
    bool BuildNodeRow(edit::EditSession& session, u32 set, u32 node);

    UiContext& ctx_;
    std::string nameBuffer_;
    bool nameEditing_ = false;
    char filter_[64] = {};
    ui::NodeRows nodeRows_;
    ui::RowNames names_;
    char useFilter_[64] = {};
    ui::TickList useTicks_;
    bool membersOnly_ = false;
    /// What *SC2 priorities* changed.
    edit::ToolMessage said_;
    /// Made each frame by `BuildTracks` for the rows under it: per node, its
    /// channels, how many the set holds, the same with every node below it,
    /// and whether its row is listed.
    std::vector<u32> declared_;
    std::vector<u32> inSet_;
    std::vector<u32> declaredUnder_;
    std::vector<u32> inSetUnder_;
    std::vector<u8> shown_;
    /// The rows that hold a listed one below them: kept open while a filter is
    /// up, so what it found is never folded away.
    std::vector<u8> holds_;
    /// The priority being typed or stepped: written once, as it is let go.
    struct HeldNumber {
        u32 field = 0; ///< Its ImGui id.
        int value = 0;
    } held_;
};

} // namespace whiteout::flakes
