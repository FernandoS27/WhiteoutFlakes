#pragma once

// ============================================================================
// A list's rows that are nodes and pick by the session's own selection, so the
// view and the list say the same (EDIT_MODE_REFINEMENT_PLAN.md §7.3, step
// 3.10): one click rule (edit/list_click.h), and a node picked in the view is
// scrolled to, its rows opened above it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <vector>

namespace whiteout::models::wem {
class NodeTree;
}

namespace whiteout::flakes {

namespace edit {
class EditSession;
}

namespace ui {

class NodeRows {
public:
    /// Before the rows. @p tree is given by a list whose rows fold: `Opens`
    /// then names the rows above the node picked in the view.
    void Begin(const edit::EditSession& session, const ::whiteout::models::wem::NodeTree* tree = nullptr);
    /// Whether @p node's row has to open this frame, to show the one picked.
    bool Opens(u32 node) const;
    /// @p node's row, wearing the accent while it is picked; @p width and
    /// @p height as ImGui::Selectable's. True as it is clicked.
    bool Row(const edit::EditSession& session, const char* name, u32 node, int selectableFlags = 0, f32 width = 0.0f,
             f32 height = 0.0f);
    /// A right click on @p node's row: the picks when it is among them, else it
    /// alone.
    static void Menu(edit::EditSession& session, u32 node);
    /// After the rows: what the click did.
    void End(edit::EditSession& session);

private:
    std::vector<u32> rows_; ///< As shown, top to bottom: what Shift runs over.
    std::vector<u32> above_;
    u32 anchor_ = ::whiteout::models::wem::kInvalidNode;
    u32 clicked_ = ::whiteout::models::wem::kInvalidNode;
    u32 seen_ = ::whiteout::models::wem::kInvalidNode;
    u32 reveal_ = ::whiteout::models::wem::kInvalidNode;
};

} // namespace ui
} // namespace whiteout::flakes
