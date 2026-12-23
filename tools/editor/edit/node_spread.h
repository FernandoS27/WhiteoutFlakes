#pragma once

// ============================================================================
// Several nodes of one kind edited through one's form (EDIT_MODE_REFINEMENT_
// PLAN.md §11.2, 8.3): which values of the shown node the others do not share,
// and what the form changes on it written to every one of them.
//
// The form stays the one node's: it draws that node and writes it, and what it
// wrote is taken here as a difference (edit/field_spread.h). What has a verb of
// its own -- a collider's kind, a force field's shape, what an event plays --
// goes through that verb on each node, since what it does there is the node's.
// ============================================================================

#include "edit/field_spread.h"
#include "edit/node_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

/// The nodes picked beside @p node that its form edits with it: of its kind
/// and drawn by the same form, and not those the drawn profile writes as a
/// helper.
std::vector<u32> NodesLike(const EditSession& session, u32 node);

class NodeSpread {
public:
    /// @p node's form, over @p others too: none leaves it the one node's. Each
    /// frame before the form, whose fields it reads where they are now.
    void Open(wem::NodeTree& tree, u32 node, std::vector<u32> others);

    bool Several() const {
        return !others_.empty();
    }
    const std::vector<u32>& Others() const {
        return others_;
    }

    /// Whether the nodes do not all hold what is in the @p size bytes at @p at
    /// of the shown one.
    bool Mixed(const void* at, usize size) const;
    /// The bits of the word at @p at they do not share.
    u32 MixedBits(const void* at, usize size) const;
    /// The numbers, a bit each, of the point of the model at @p point that do
    /// not stand as far from each node.
    u32 MixedOffset(const wem::NodeTree& tree, const Vector3f* point) const;

    /// The form set this, though it may hold what it did: typed over a mark, it
    /// goes to every node. With @p bits, those of the word alone.
    void Touch(const void* at, usize size, u32 bits = 0);

    /// What the shown node's form changed since `Open`, or the last of these,
    /// written on the others: an entry each, for the ones it changed. The
    /// caller journals them with the shown node's own, or, while a value is
    /// dragged, what each held when the drag began.
    std::vector<NodePropsEdit> Write(wem::NodeTree& tree);

private:
    void Read(wem::NodeTree& tree);

    u32 node_ = wem::kInvalidNode;
    std::vector<u32> others_;
    /// The shown node as it was, and where each one's fields are.
    NodeProps was_;
    ValueFields shown_;
    std::vector<ValueFields> theirs_;
    std::vector<FieldTouch> touched_;
};

} // namespace whiteout::flakes::edit
