#pragma once

// ============================================================================
// Select from List (EDIT_MODE_DESIGN.md §11.8): every node of the model as a
// tree, each row its kind's icon and its name. Pick rows the way any list takes
// them — click, Ctrl+click, Shift+click — then Select, and the scene's
// selection becomes the rows picked.
//
// The picks are the window's own until then: browsing the list moves nothing in
// the viewport, and Cancel leaves the selection as it was. They start as the
// scene's selection, so the window opens on what is already selected.
// ============================================================================

#include "edit/edit_session.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes {

struct UiContext;

class NodeListWindow {
public:
    explicit NodeListWindow(UiContext& ctx);

    bool IsOpen() const {
        return open_;
    }
    /// Open on the active buffer's selection. Nothing without one.
    void Open();
    void Close() {
        open_ = false;
    }
    /// One frame. Closes itself outside the Nodes workspace, and when the
    /// buffer it was opened on is no longer the active one.
    void Build();

private:
    void BuildRow(const edit::wem::NodeTree& tree, u32 node);
    /// The eye and the padlock at the end of a row, for a node the view hides
    /// or freezes (EDIT_MODE_WHEEL_PLAN.md §3). Clicking one clears that state
    /// for that node, which is the only per-node way back — the wheel's Unhide
    /// All and Unfreeze All take the lot.
    void BuildStateMarks(u32 node);

    UiContext& ctx_;
    bool open_ = false;
    const edit::EditSession* session_ = nullptr;
    /// The session's `Numbering()` the picks are in.
    u32 numbering_ = 0;
    edit::NodeSelection picks_;
    /// Where the next Shift+click runs from.
    u32 anchor_ = edit::wem::kInvalidNode;
    /// This frame's rows, top to bottom — what a Shift run spans. A click is
    /// held until the list is whole, since the run can end below the row.
    std::vector<u32> rows_;
    u32 clicked_ = edit::wem::kInvalidNode;
    /// Scroll the primary into view on the first frame, so a long list opens
    /// on the selection rather than on its root.
    bool revealPrimary_ = false;
};

} // namespace whiteout::flakes
