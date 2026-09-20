#pragma once

// ============================================================================
// The Skin workspace's view half (EDIT_MODE_SKIN_DESIGN.md §3, §4): the posed
// pick under the pointer, click, marquee and lasso, and the two things it hands
// the renderer every frame — the element states and the weight view.
//
// It draws almost nothing of its own: a weight picture is renderer state
// (`RenderService::SetWeightView`), so it shows in every geometry mode and
// costs a constant. Only the hover is the host's, as a screen-space dot, since
// pushing hover through the element states would repack a buffer on every
// pointer move (§4.3, §4.5).
//
// Built last in the frame, after the node overlay, so every panel has claimed
// the mouse before it hit-tests, and so the Pose tool's overrides land after
// the rig has been drawn (C23).
// ============================================================================

#include "camera_project.h"
#include "edit/skin_pick.h"
#include "edit/skin_view.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class SkinOverlay {
public:
    explicit SkinOverlay(UiContext& ctx);

    void Build();

    /// §2.6: the left button is the workspace's while the pointer is over the
    /// view and not taken by a panel or Alt.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// What the panel prints, computed once for both (§5).
    const edit::SkinFrameState& Frame() const {
        return frame_;
    }
    /// The shots choose their bone and their problem BEFORE the first frame, so
    /// they ask for the derived state rather than waiting for `Build` to make
    /// it. Does nothing outside the workspace.
    void RefreshForShot();

    // ---- The Selection group and its keys (§2.4, §3.3) ----
    void SelectAll();
    void SelectNone();
    void SelectInvert();
    /// Ctrl+PgUp and Ctrl+PgDn: one ring of the welded adjacency, across seams.
    void Grow();
    void Shrink();
    /// Every point whose primary-bone weight is above the view's threshold.
    void SelectByBone();
    /// I: the dominant bone of the point under the pointer becomes the primary.
    void Eyedropper();
    /// Select the points a Problems kind flags (§5.4), over every mesh.
    void SelectProblem(u8 kinds);
    /// Select one mesh's vertices outright — what the panel's list rows and the
    /// shot hook use.
    void SelectVertices(u32 mesh, const std::vector<u32>& vertices);

    // ---- The view commands (§2.4) ----
    /// H: the selection's meshes join the view's hidden set.
    void HideSelected();
    /// Shift+H: every other mesh's geosets do.
    void IsolateSelected();
    /// Ctrl+H: the hidden set empties.
    void ShowAll();
    /// Z: the orbit target to the selection's posed bounds; the whole model with
    /// nothing selected.
    void FrameSelection();

    /// Frame the model once the cast exists. The shots ask before the first
    /// frame, and `FrameSelection` reads posed positions that `Build` makes.
    void FrameOnNextBuild() {
        frameWanted_ = true;
    }

    /// The harness has no pointer: hold this point as hovered (§14's shots).
    void HoverForShot(u32 mesh, u32 point) {
        shotMesh_ = mesh;
        shotPoint_ = point;
    }

private:
    /// The frame's pickable set, the cast and the derived state.
    bool Prepare(edit::EditSession& session);
    void Interact(edit::EditSession& session, bool blocked);
    void Publish(bool shown);
    /// The weight view alone: a constant and a table, cheap enough to re-state
    /// every frame, unlike the element states above it.
    void PublishView(const edit::EditSession& session, u32 handle);
    void DrawHover();
    /// The camera's eye in document space, for the visibility test.
    Vector3f EyeInDocument() const;
    /// The renderer hierarchy node a DOCUMENT node is, through the on-screen
    /// map's `nodeObjectId` and the adapter's own table (§4.1). -1 for a node
    /// the file does not write, or an actor that is not an `.mdx` one — the
    /// weight view then shows no bone, which is the truth.
    i32 RendererNodeOf(u32 node) const;

    UiContext& ctx_;
    tools::CameraProjection camera_;
    Matrix44f toRender_ = Matrix44f::identity();
    edit::SkinCast cast_;
    edit::SkinFrameState frame_;
    edit::SkinPose pose_;
    std::vector<u8> pickable_;
    /// The hovered point, and the mesh it is in.
    u32 hoverMesh_ = ~0u;
    u32 hoverPoint_ = ~0u;
    u32 shotMesh_ = ~0u;
    u32 shotPoint_ = ~0u;
    bool frameWanted_ = false;
    // The cast is repeated only when the pointer or the document moved.
    ImVec2 castAt_{-1.0f, -1.0f};
    u32 castGeneration_ = ~0u;
    u32 castNumbering_ = ~0u;
    bool pressing_ = false;
    bool marquee_ = false;
    bool lasso_ = false;
    ImVec2 pressAt_{0.0f, 0.0f};
    std::vector<ImVec2> trail_; ///< The lasso's polygon, in pixels.
    bool wantsMouse_ = false;
    /// How many times the on-screen map has been refilled under us: the derived
    /// state is rebuilt with it.
    u32 mapRevision_ = 0;
    usize mapSize_ = 0;
    /// The actor last given states, so leaving the workspace, or switching to a
    /// tab with another actor, clears them where they were set.
    u32 markedActor_ = 0;
    /// What the element states were last written FOR. A flag change repacks the
    /// geoset's whole buffer, so the states are rewritten when the selection or
    /// the problems move and not once a frame (§4.5). `~0` means "not written".
    u64 statesKey_ = ~0ull;
};

} // namespace whiteout::flakes
