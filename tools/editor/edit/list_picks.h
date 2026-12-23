#pragma once

// ============================================================================
// Several rows picked in a list whose form edits one of them
// (EDIT_MODE_REFINEMENT_PLAN.md §4.5): materials, textures, layers, a soft
// body's effects, a fracture's planes. The row the form is on is kept by
// whoever keeps it already; this holds the rows picked beside it. Clicked as
// every list is (edit/list_click.h).
// ============================================================================

#include "edit/index_selection.h"
#include "edit/list_click.h"

#include <numeric>
#include <vector>

namespace whiteout::flakes::edit {

class ListPicks {
public:
    /// Each frame, before the rows: the row the form is on, @p none or past the
    /// end for none, and how many rows there are. Another row than the last
    /// frame's was picked elsewhere (a click in the view, New, a link), and a
    /// list of another length or of another @p owner is another list: either
    /// way that row is the one picked.
    void Follow(u32 primary, usize count, u64 owner = 0) {
        const bool same = count == count_ && owner == owner_ && primary == rows_.Primary();
        count_ = count;
        owner_ = owner;
        if (same)
            return;
        rows_.Clear();
        if (primary < count)
            rows_.Set(primary);
        anchor_ = primary;
    }
    /// A click on @p row of @p shown, top to bottom. One row stays picked: what
    /// the form edits is always one of them.
    void Click(u32 row, bool ctrl, bool shift, const std::vector<u32>& shown) {
        if (ctrl && !shift && rows_.Count() == 1 && rows_.Contains(row))
            return;
        anchor_ = ListClick(rows_, anchor_, row, ctrl, shift, shown);
    }
    /// The same in a list that shows every row in order.
    void Click(u32 row, bool ctrl, bool shift) {
        std::vector<u32> all(count_);
        std::iota(all.begin(), all.end(), 0u);
        Click(row, ctrl, shift, all);
    }
    /// A right click: the picks when @p row is among them, else it alone.
    void Menu(u32 row) {
        if (rows_.Contains(row)) {
            rows_.Add(row);
            return;
        }
        rows_.Set(row);
        anchor_ = row;
    }
    /// Rows just made, the last of them the one the form is on, in a list
    /// that now holds @p count.
    void Made(const std::vector<u32>& rows, usize count) {
        count_ = count;
        rows_.SetAll(rows);
        anchor_ = rows_.Primary();
    }

    bool Has(u32 row) const {
        return rows_.Contains(row);
    }
    usize Count() const {
        return rows_.Count();
    }
    u32 Primary() const {
        return rows_.Primary();
    }
    /// Ascending.
    const std::vector<u32>& Rows() const {
        return rows_.Items();
    }

private:
    IndexSelection rows_;
    u32 anchor_ = ::whiteout::models::wem::kInvalidIndex;
    usize count_ = 0;
    u64 owner_ = 0;
};

} // namespace whiteout::flakes::edit
