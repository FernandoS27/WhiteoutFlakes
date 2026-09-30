#pragma once

// ============================================================================
// The Physics workspace's Select from List (EDIT_MODE_PHYSICS_REDESIGN.md §6):
// the Nodes list's sibling -- the same frame, placement, click rule, Select,
// Cancel and Esc -- with the search, filters and columns the Behavior Editor
// had: every ragdoll's links nested by their joints, the bones, or two flat
// tables.
//
// Picks are staged until Select, as in Nodes; with *Live* every click selects
// at once and the window stays open. A row hovered paints its record in the
// view. The rows are `edit/physics_list`'s, so the gate reads them without a
// window.
// ============================================================================

#include "edit/physics_list.h"
#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class PhysicsOverlay;

namespace edit {
class EditSession;
}

class PhysicsListWindow {
public:
    PhysicsListWindow(UiContext& ctx, PhysicsOverlay& overlay);

    bool IsOpen() const {
        return open_;
    }
    /// Open on the active buffer's selection, the search taking the keyboard.
    void Open();
    void Close() {
        open_ = false;
    }
    /// One frame. Closes itself outside the Physics workspace, and when the
    /// buffer it was opened on is no longer the active one.
    void Build();

private:
    /// Where a click landed: the row's own target or its joint column's.
    struct Click {
        edit::PhysicsPick pick;
        bool joint = false;
    };

    void BuildRows(edit::EditSession& session, const std::vector<edit::PhysicsListRow>& rows);
    /// The row menu (§6.6) over @p targets.
    void BuildMenu(edit::EditSession& session);
    /// The picks a click works on: the session's when *Live*, else staged.
    edit::PhysicsSelection& Picks(edit::EditSession& session);

    UiContext& ctx_;
    PhysicsOverlay& overlay_;
    bool open_ = false;
    bool focusSearch_ = false;
    const edit::EditSession* session_ = nullptr;
    u32 numbering_ = 0;
    edit::PhysicsSelection staged_;
    edit::PhysicsPick anchor_{};
    std::string search_;
    bool selectedOnly_ = false;
    bool problemsOnly_ = false;
    std::vector<edit::PhysicsPick> problemPicks_;
    /// This frame's rows, top to bottom, per column: what a Shift run spans.
    std::vector<edit::PhysicsPick> rowPicks_;
    std::vector<edit::PhysicsPick> jointPicks_;
    std::optional<Click> clicked_;
    bool doubleClicked_ = false;
    /// What the row menu acts on, taken when it opened.
    std::vector<edit::PhysicsPick> menuTargets_;
    bool openMenu_ = false;
};

} // namespace whiteout::flakes
