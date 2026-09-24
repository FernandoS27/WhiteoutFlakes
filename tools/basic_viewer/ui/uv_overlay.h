#pragma once

// The UV workspace's 3D view (EDIT_MODE_UV_DESIGN.md §10.2): the element
// overlay's cage and views, the Select tool's pick through the face under the
// pointer, and the Seam tool's hover and gestures (§5.1). Also where every
// other piece of the workspace -- the window, the panel, the ribbon, the wheel,
// the keys -- runs its commands, so a refusal is said in one place.

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/uv_edits.h"

#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ElementOverlay;

class UvOverlay {
public:
    UvOverlay(UiContext& ctx, ElementOverlay& elements);

    void Build();

    /// The workspace is up on the active document.
    bool Active() const;
    /// The left button is this view's: over the 3D view, not a panel, not Alt.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// The scope the workspace's commands run in, the views made first. Only
    /// meaningful while `Active()`.
    edit::ElementScope Scope(edit::EditSession& session);
    /// Runs @p command over the scope and keeps its refusal's sentence for the
    /// panel. True when it ran.
    bool Run(const std::function<edit::UvRefusal(const edit::ElementScope&)>& command);
    /// The last refusal's sentence, or empty.
    const std::string& Notice() const {
        return notice_;
    }
    void ClearNotice() {
        notice_.clear();
    }

    /// The wheel is up: this frame's clicks are its.
    void BlockForFrame() {
        blockFrame_ = true;
    }
    /// A left drag is in flight here, which the wheel stays out of.
    bool Dragging() const {
        return dragging_;
    }

    /// The window's drag, on screen as it happens (§11.2): each moved mesh's
    /// streams rewritten in place. A mesh the drag welded is left to the
    /// rebuild its release asks for, since the actor's maps are of the mesh
    /// before the weld.
    void LiveWrite(edit::EditSession& session, const edit::UvTransformGesture& gesture);

private:
    struct Hover {
        u32 mesh = ~0u;
        std::vector<u32> edges; ///< What a click would mark: the edge, its loop or the path.
        u32 edge = ~0u;
    };

    void Interact(edit::EditSession& session, const edit::ElementScope& scope, bool blocked);
    void SelectAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, bool doubleClick);
    void SeamAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, bool pressed,
                bool released, bool doubleClick);
    void Publish(edit::EditSession& session, const edit::ElementScope& scope);
    /// The 3D view's checker follows the window's Checker backdrop, through
    /// whichever stream carries the active set (§10.3).
    void SyncChecker(edit::EditSession& session);
    void StandDown();

    UiContext& ctx_;
    ElementOverlay& elements_;
    std::string notice_;
    bool wantsMouse_ = false;
    bool blockFrame_ = false;
    bool dragging_ = false;
    ImVec2 pressAt_{0, 0};
    bool active_ = false;
    Hover hover_;
    /// The Seam tool's drag: every edge the pointer crossed, marked on release
    /// as one entry.
    u32 dragMesh_ = ~0u;
    std::vector<u32> dragEdges_;
    /// The free end Shift+click's path starts from (§5.1): the last marked
    /// edge.
    u32 lastMesh_ = ~0u;
    u32 lastEdge_ = ~0u;
    /// The hover in the view's numbering, at the level's kind, for publishing.
    u32 hoverMesh_ = ~0u;
    std::vector<u32> hoverElements_;
    /// The cuts, marks and stretched faces, and what they were made from.
    std::vector<u64> marksKey_;
    std::vector<std::vector<u32>> cuts_;
    std::vector<std::vector<u32>> marks_;
    std::vector<std::vector<u32>> flagged_;
    u32 marksSerial_ = 0;
    /// This overlay set the render setting's checker, and takes it back.
    bool checkerSet_ = false;
};

} // namespace whiteout::flakes
