#pragma once

// ============================================================================
// The Nodes workspace's right-edge inspector (EDIT_MODE_DESIGN.md §11).
//
// Its body is deliberately EMPTY in this phase: the frame, the title and the
// seam exist so the per-kind forms land later without moving furniture. The
// seam is `NodeInspector::Build(EditSession&)`, called with the session so the
// eventual forms read and write the document directly and the journal records
// them as ordinary edits, indistinguishable from a gizmo drag.
//
// It overlays the 3D view rather than reflowing it — the scene fills the render
// target and `Viewport` has no sub-rect — which is what the ribbon and the tab
// strip already do.
// ============================================================================

namespace whiteout::flakes::edit {
class EditSession;
}

namespace whiteout::flakes {

struct UiContext;

class NodeInspector {
public:
    explicit NodeInspector(UiContext& ctx);

    /// One frame. Draws nothing outside the Nodes workspace.
    ///
    /// Built right after the ribbon so its `WantCaptureMouse` claim is already
    /// established when the node overlay hit-tests.
    void Build();

private:
    /// The seam. Empty in this phase.
    void BuildBody(edit::EditSession& session);

    UiContext& ctx_;
};

} // namespace whiteout::flakes
