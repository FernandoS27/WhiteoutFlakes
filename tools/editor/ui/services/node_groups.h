#pragma once

// The Selection and Transform ribbon groups Nodes and Animations both draw,
// over the node selection and the gizmo (EDIT_MODE_DESIGN.md §4).

#include "documents/workspace.h"

namespace whiteout::flakes {

class NodeListWindow;
struct UiContext;

namespace node_groups {

/// All, None, Invert, Subtree, the drag's Box and Lasso, and List; and Delete,
/// in Nodes only -- in Animations, Del erases keys
/// (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
void BuildSelectionGroup(UiContext& ctx, NodeListWindow& nodeList, bool withDelete);
/// Move, Rotate, and Scale where @p shown has it; Reposing in Nodes, Auto IK,
/// the gizmo's space and snap, and Blend in Animations.
void BuildTransformGroup(UiContext& ctx, Workspace shown);

} // namespace node_groups

} // namespace whiteout::flakes
