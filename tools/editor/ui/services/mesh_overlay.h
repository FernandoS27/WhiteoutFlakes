#pragma once

// ============================================================================
// The Mesh workspace's view half (EDIT_MODE_MESH_DESIGN.md §3, §4): the pick
// under the pointer, click and marquee, the geoset marks and ghosts it hands
// the renderer every frame, and the view commands the keys, the viewport menu
// and the wheel share — hide, isolate, show all, freeze, see-through and
// frame. The UV workspace's Mesh level picks with it too.
//
// It draws nothing of its own into the scene: a mark is renderer state
// (`RenderService::SetGeosetMarks`), so it shows in every geometry mode and
// costs a constant, not a line list. Built last in the frame, after the node
// overlay, so every panel has claimed the mouse before it hit-tests.
// ============================================================================

#include "camera_project.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_pose.h"
#include "ui/drag_select.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class MeshOverlay {
public:
    explicit MeshOverlay(UiContext& ctx);

    /// @p grabbed: the element overlay has the button at this level -- a shape
    /// being stepped out, or the transform gizmo under the pointer (UX §7.5,
    /// §7.6). This one then keeps its ghosts and its marks and lets the button
    /// alone: a mesh picked from under a shape being placed, or from under a
    /// gizmo handle, is a selection nobody asked for.
    void Build(bool grabbed);

    /// §3.5: the left button is the workspace's while the pointer is over the
    /// view and not taken by a panel or Alt.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// Why a mesh is not in the view, for the list's dimming (§5.2).
    using Absent = edit::MeshAbsence;
    /// As of this frame's Build; None for a mesh it has not seen.
    Absent WhyAbsent(u32 mesh) const {
        return mesh < absent_.size() ? absent_[mesh] : Absent::None;
    }
    /// Whether the model itself hides the mesh at rest (drawn as a ghost with
    /// Hidden Meshes on).
    bool ModelHides(u32 mesh) const {
        return mesh < modelHidden_.size() && modelHidden_[mesh] != 0;
    }

    /// A list row under the pointer this frame: its mesh is marked Hovered.
    void SetListHover(u32 mesh) {
        listHover_ = mesh;
    }
    /// The mesh under the view's pointer as of the last Build, or ~0u.
    u32 Hovered() const {
        return hovered_;
    }

    // ---- The view commands (§2.4, §2.5) ----
    /// H: the selection's geosets join the view's hidden set.
    void HideSelected();
    /// Shift+H: every other mesh's geosets do.
    void IsolateSelected();
    /// The same two over @p meshes: what the element views hide, whose
    /// selection is elements and not meshes. One hidden is let go of.
    void HideMeshes(std::span<const u32> meshes);
    void IsolateMeshes(std::span<const u32> meshes);
    /// Ctrl+H: the hidden set empties.
    void ShowAll();
    /// The selection frozen: drawn dim and never picked in the view, and so
    /// let go of, as 3ds Max's Freeze does.
    void FreezeSelected();
    void UnfreezeAll();
    /// The selection see-through, drawn as ghosts it can still be picked and
    /// edited through; or back to solid when every one of them already is.
    void ToggleSeeThrough();
    void ClearSeeThrough();
    /// What the wheel's rows say about those three.
    bool AnyFrozen() const;
    bool AnySeeThrough() const;
    /// Every selected mesh is see-through, and one is selected.
    bool SelectionSeeThrough() const;
    /// Z: the orbit target to the selection's rest bounds, the distance to fit
    /// their sphere; everything with nothing selected. A model camera preset
    /// is dropped first, since the free camera is what moves.
    void FrameSelection();
    /// The picked meshes alone: false with none picked.
    bool FramePicked();
    /// The same, for one mesh (a list row's double-click).
    void FrameMesh(u32 mesh);

    // ---- The Selection group's set commands, and their keys ----
    /// Every mesh a click could pick, as Nodes' All takes what it could.
    void SelectAll();
    void SelectNone();
    /// What a click could pick and is not picked.
    void SelectInvert();

    /// The harness has no pointer: hold @p mesh as hovered.
    void HoverForShot(u32 mesh) {
        shotHover_ = mesh;
    }
    /// The harness: @p seeThrough shown see-through and @p frozen frozen, once
    /// the actor's map names their geosets.
    void LookForShot(u32 seeThrough, u32 frozen) {
        shotSeeThrough_ = seeThrough;
        shotFrozen_ = frozen;
    }

private:
    void Publish(bool shown, bool atMeshLevel);
    void Interact(edit::EditSession& session, bool blocked);
    void FrameMeshes(const std::vector<u32>& meshes);
    /// Where the workspace's pose (mesh_pose.h) puts each pickable mesh, made
    /// again when the pose or a mesh moved; empty at rest.
    void SyncPosed(edit::EditSession& session, bool inMesh);

    UiContext& ctx_;
    tools::CameraProjection camera_;
    std::vector<Absent> absent_;
    std::vector<u8> modelHidden_;
    std::vector<u8> pickable_;
    u32 hovered_ = ~0u;
    u32 listHover_ = ~0u;
    u32 shotHover_ = ~0u;
    u32 shotSeeThrough_ = ~0u;
    u32 shotFrozen_ = ~0u;
    edit::ViewPose pose_;
    std::vector<std::vector<Vector3f>> posed_;
    u64 posedKey_ = 0;
    // The cast is repeated only when the pointer, the document, the pose or
    // the view moved.
    ImVec2 castAt_{-1.0f, -1.0f};
    u32 castGeneration_ = ~0u;
    u32 castNumbering_ = ~0u;
    u64 castPose_ = 0;
    u64 castView_ = 0; ///< The camera's projection and the actor's place, hashed.
    ui::DragSelect region_;
    bool wantsMouse_ = false;
    /// The actor last given marks, so leaving the workspace, or switching to a
    /// tab with another actor, clears them where they were set.
    u32 markedActor_ = 0;
};

} // namespace whiteout::flakes
