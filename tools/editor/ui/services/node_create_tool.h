#pragma once

// ============================================================================
// Create's viewport half (EDIT_MODE_DESIGN.md §11.9), the way 3ds Max creates
// an object: the node in hand follows the pointer, each left click closes a
// step — place it, then size it — and a right click takes it back, or with
// nothing in hand ends a bone chain, or puts the tool down. A shape sized in
// steps puts the tool down itself once it is made, with the new node selected,
// as Mesh Create does; a node placed in one click keeps it for the next.
//
// The press that places a shape can also be dragged: release closes the step
// it opened, which is 3ds Max's own way of drawing a box's base.
//
// The node in hand is never in the document. The overlay appends it for the
// one frame it draws and takes it back out (`NodeOverlay::Build`), so the
// journal, a rebuild, an undo and every panel only ever see finished nodes;
// the last click makes it one, through `AddNode`, as one journal entry.
//
// The Create form's own state lives here too — the name and the parent the
// next node gets — because the click that reads them is here.
// ============================================================================

#include "camera_project.h"
#include "edit/node_create.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <string>

namespace whiteout::flakes::edit {
class EditSession;
}

namespace whiteout::flakes {

class NodeCreateTool {
public:
    /// Whether a type is picked, so a click in the view places one.
    bool Armed() const {
        return armed_;
    }
    edit::CreateTool Tool() const {
        return tool_;
    }

    /// Pick @p tool on @p session's tree. Picking another type drops the node
    /// in hand and ends a chain; a default name moves to the new type's.
    void Arm(edit::CreateTool tool, const edit::EditSession* session);
    /// Put the tool down, and the node in hand with it.
    void Disarm();

    // ---- The Create form ----

    /// Each frame the form is shown: seed an empty name with the tool's
    /// default, and point the parent at the selection whenever that moves —
    /// but not when it moved to a node this tool just made, so the next one
    /// hangs where that one did.
    void SyncForm(const edit::wem::NodeTree& tree, const edit::EditSession& session);
    std::string& Name() {
        return name_;
    }
    /// The Particle System's shape (D§16.3): its steps are the shape's.
    edit::wem::Sc2EmitterShape Sc2Shape() const {
        return sc2Shape_;
    }
    void SetSc2Shape(edit::wem::Sc2EmitterShape shape, const edit::wem::NodeTree& tree,
                     const edit::EditSession& session);
    /// The Hit Test's shape, the same way.
    edit::wem::native::M3HitTestShapeType HitShape() const {
        return hitShape_;
    }
    void SetHitShape(edit::wem::native::M3HitTestShapeType shape, const edit::wem::NodeTree& tree,
                     const edit::EditSession& session);
    u32& Parent() {
        return parent_;
    }

    // ---- The view ----

    /// One frame, before the view is drawn: aim the node in hand at the
    /// pointer and take the clicks. A click that finishes a node commits it
    /// and selects it. @p renderToDoc takes the camera's ray into the
    /// document's space. Nothing happens under a panel (@p blocked).
    void Frame(edit::wem::NodeTree& tree, edit::EditSession& session,
               const tools::CameraProjection& camera, const Matrix44f& renderToDoc, bool blocked);

    /// The node in hand, for this frame's drawing; null when there is none to
    /// show — not placed yet and the pointer is off the view, or on nothing.
    const edit::wem::Node* Shown() const {
        return shown_ ? &draft_.node : nullptr;
    }

    /// What the next left click does and what a right click does, as i18n
    /// keys: the words beside the pointer, and the panel's. While the press
    /// that placed a shape is dragged, what letting go does.
    const char* StepKey() const;
    const char* RightClickKey() const;
    /// Which step of how many the node in hand is on, from 1; a count under 2
    /// is a node placed in one click.
    u32 StepNumber() const;
    u32 StepCount() const;

    /// The size the open step is setting, for a plate by the pointer; empty
    /// when it sets none.
    std::string Readout() const;
    /// What the open step measures between, marked in the view: a placement
    /// as a ring lying in the plane it lands on, a base by its two corners, a
    /// radius out to its rim, a spline ribbon's run to its end. @p docToRender
    /// takes the document to the view.
    void DrawMarks(ImDrawList* dl, const tools::CameraProjection& camera, const Matrix44f& docToRender) const;

private:
    /// The parent the next node hangs off: the last joint of a chain, or the
    /// form's.
    u32 NextParent(const edit::wem::NodeTree& tree) const;
    /// A fresh node in hand, at its first step.
    void Restart(const edit::wem::NodeTree& tree, const edit::EditSession& session);
    void Finish(edit::wem::NodeTree& tree, edit::EditSession& session);
    /// The press that placed a shape is still held, and has moved off it.
    bool Dragging() const;

    bool armed_ = false;
    edit::CreateTool tool_ = edit::CreateTool::Bone;
    edit::wem::Sc2EmitterShape sc2Shape_ = edit::wem::Sc2EmitterShape::Point;
    edit::wem::native::M3HitTestShapeType hitShape_ = edit::wem::native::M3HitTestShapeType::Sphere;
    /// The buffer the tool was picked on: a node begun on one document tab
    /// cannot land on the next one's tree.
    const edit::EditSession* session_ = nullptr;
    edit::NodeDraft draft_;
    bool shown_ = false;
    /// The pointer gave the current step an answer this frame.
    bool aimed_ = false;
    /// The last joint a bone chain added, which the next one hangs off.
    u32 chain_ = edit::wem::kInvalidNode;
    /// The session's `Revision()` and `Numbering()` the node in hand and the
    /// chain were made against.
    u32 revision_ = 0;
    u32 numbering_ = 0;
    ImVec2 pressAt_{0, 0};
    /// The press that placed a shape is held: its release closes the next step.
    bool pressed_ = false;

    std::string name_;
    /// The last name the form was seeded with. Only that one moves with the
    /// type; a name the user typed is theirs.
    std::string autoName_;
    u32 parent_ = edit::wem::kInvalidNode;
    u32 seenPrimary_ = edit::wem::kInvalidNode;
    u32 formNumbering_ = 0;
};

} // namespace whiteout::flakes
