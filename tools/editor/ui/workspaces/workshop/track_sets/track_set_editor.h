#pragma once

// ============================================================================
// The Workshop's Track Sets tool (track_set_edits.h), drawn in the Workshop
// panel: the model's sets, the node tree with a box per track of the set being
// edited, and the animations that play it and at what priority — the
// StarCraft II Art Tools' Track Sets Editor and the Anim Props' track set list
// in one place.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class TrackSetEditor {
public:
    explicit TrackSetEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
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
    bool membersOnly_ = false;
    /// Made each frame by `BuildTracks` for the rows under it: per node, its
    /// channels, how many the set holds, and whether its row is listed.
    std::vector<u32> declared_;
    std::vector<u32> inSet_;
    std::vector<u8> shown_;
};

} // namespace whiteout::flakes
