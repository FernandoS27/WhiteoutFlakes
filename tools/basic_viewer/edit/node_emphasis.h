#pragma once

// ============================================================================
// How loudly each node is drawn (EDIT_MODE_READABILITY_DESIGN.md §4).
//
// Three tiers and ONE place that decides them. Every reader downstream —
// colour, depth, detail, the hit areas, the motion trail — asks this and
// nothing else, so "what counts as near the selection" is a question with a
// single answer and a single test. A rig whose ink, whose ghost and whose
// pick radius each worked it out separately would disagree the first time one
// of them gained a rule.
//
// Device-free, and deliberately unaware of the camera: emphasis is a fact
// about the RIG and the selection, not about where the eye is. A node does not
// grow quieter by being far away — that is the depth tier's job (§2).
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_view.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {

/// What the user is acting on, what is beside it, and the rest of the rig.
///
/// `Rest` is not "unimportant": it is the model's own shape, which a rigger
/// still needs to see to know where they are. It loses detail and ink, never
/// its outline (§3).
enum class NodeEmphasis : u8 { Rest, Near, Focus };

/// How far `NodeViewOptions::hierarchyRadius` may reach. Two hops already
/// pulls in grandparents and cousins; past that "near" stops meaning anything
/// on a limb, and the whole rig is Near by another name.
inline constexpr u8 kMaxHierarchyRadius = 2;

/// Fills @p out with one tier per node of @p tree.
///
/// Focus is @p selection plus @p hovered (`kInvalidNode` for none); Near is
/// everything within `view.hierarchyRadius` hops of a Focus node, counting a
/// parent and a child each as one hop, so a sibling is two; the rest is Rest.
///
/// **With nothing focused, every node is Near** — a user who has not chosen
/// yet is shown the rig at one weight, which is the picture that existed
/// before any of this. Dimming a whole rig against nothing would be a viewport
/// that punishes not having clicked.
void ComputeEmphasis(const wem::NodeTree& tree, const NodeSelection& selection, u32 hovered,
                     const NodeViewOptions& view, std::vector<NodeEmphasis>* out);

/// Whether focus mode takes a node out of the view entirely (§4) — out of the
/// draw and out of the picking, which are the same one line in the overlay.
///
/// Hand it the tier from the PICK pass, never the drawn one: isolate answers
/// to the selection, so a pointer sweeping the viewport cannot pull the rig
/// back a node at a time. The rule that keeps the mode from locking itself on
/// is the one above rather than a check here — with nothing focused there is
/// no Rest tier for this to remove.
inline bool IsolatedAway(const NodeViewOptions& view, NodeEmphasis pickTier) {
    return view.isolateFocus && pickTier == NodeEmphasis::Rest;
}

} // namespace whiteout::flakes::edit
