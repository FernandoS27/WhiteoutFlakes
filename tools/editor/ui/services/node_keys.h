#pragma once

// The keys Nodes and Animations share, over the node selection: the gizmo's,
// then the view's and pick-walk. Each workspace's module runs them in its own
// keys, in its workspace alone; Isolate Hold is held before the shell's guard.

struct ImGuiIO;

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
class NodeListWindow;
class NodeOverlay;
struct DocumentState;
struct ShortcutFrame;
struct UiContext;

namespace node_keys {

/// Isolate Hold (§6), in Nodes and Animations: the selection isolated while
/// the key is down. @p byKey is whether the key is what turned focus mode on,
/// so releasing it turns off only what it turned on.
void HoldIsolateFocus(edit::EditSession& session, const DocumentState& state, const ImGuiIO& io, bool& byKey);
/// Move, Rotate and Scale, Auto IK, Rigging and the chain's length.
void ToolKeys(const ShortcutFrame& keys, UiContext& ctx);
/// Copy and Paste (Nodes), the view keys and pick-walk; true when one ran.
bool ViewKeys(const ShortcutFrame& keys, UiContext& ctx, NodeOverlay& overlay, NodeListWindow& list);

} // namespace node_keys

} // namespace whiteout::flakes
