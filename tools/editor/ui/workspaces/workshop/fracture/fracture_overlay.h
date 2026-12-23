#pragma once

// ============================================================================
// The Workshop's Fracture view (EDIT_MODE_FRACTURE_DESIGN.md §3.3, and
// EDIT_MODE_FRACTURE_NEXT_DESIGN.md §1.2, §3.2). The draft is drawn as soon as
// there is one, its cracks along every cut on the outside. What a click picks
// is the user's switch: *Meshes*, where a click picks a mesh to break and a
// marquee several, Shift adding and Ctrl taking away as in Mesh, a piece
// standing for its mesh; or *Pieces*, the draft's own. With the start shown:
// its sphere, the push arrows, W's gizmo on its centre and a handle on its
// rim for the radius. In *Slices*: the planes, each a rectangle of its own; a
// click on one's edge or its middle picks it, and the gizmo moves it (W),
// turns it (E) or sizes it (R). With *Below a height…* armed: the plane,
// dragged by its handle. Z frames the targets; Esc steps back.
// ============================================================================

#include "camera_project.h"
#include "edit/fracture_settings.h"
#include "ui/drag_select.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ViewerApp;

namespace edit {
class EditSession;
struct FractureDraft;
enum class ElementCommand : u8;
}

class FractureOverlay {
public:
    explicit FractureOverlay(UiContext& ctx);

    void Build();

    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// All, None or Invert, over the meshes or the pieces: whichever a click
    /// picks now.
    void Take(edit::ElementCommand command);

    /// Z: the camera to the targets' rest bounds.
    static void FrameTargets(ViewerApp& app);
    /// Esc (§3.3): a Create's bake cancelled, else the picked pieces let go,
    /// else the height plane disarmed, else the blast hidden.
    static void StepBack(ViewerApp& app);
    /// The camera to the blast's sphere.
    static void FrameBlast(ViewerApp& app);
    /// Delete: the picked planes taken out. False when none is picked.
    static bool DeletePlanes(ViewerApp& app);

private:
    void Publish(bool shown);
    /// The meshes to break; one already among them keeps its share.
    void SetTargets(const edit::EditSession& session, const std::vector<u32>& meshes);
    void DrawCracks(const edit::FractureDraft& draft, f32 exploded, std::span<const Matrix44f> posed,
                    const Matrix44f& toRender);
    /// The blast's sphere, arrows, gizmo and radius handle; true while one of
    /// them has the mouse.
    bool BuildBlast(const edit::EditSession& session, const Matrix44f& toRender, bool blocked);
    /// The armed height plane and its handle; true while it has the mouse.
    bool BuildHeight(const Matrix44f& toRender, bool blocked);
    /// *Slices*' planes, the pick of one by its outline or its middle, and
    /// the picked one's gizmo; true while one of them has the mouse.
    bool BuildPlanes(const edit::EditSession& session, const Matrix44f& toRender, bool blocked);
    /// @p inward draws them toward the centre: *Implode*.
    void DrawArrows(const edit::FractureDraft& draft, const Vector3f& centre, f32 radius, f32 accel, f32 seconds,
                    f32 exploded, bool inward, const Matrix44f& toRender);
    void EndDrag();

    UiContext& ctx_;
    tools::CameraProjection camera_;
    /// The mesh under the pointer: the session's while picking meshes, the
    /// draft's display copy's otherwise.
    u32 hovered_ = ~0u;
    /// What a click could pick as of the last Build, once each: the session's
    /// meshes, or the draft's pieces.
    std::vector<u32> offered_;
    /// A click, or a marquee or a lasso over the meshes.
    ui::DragSelect region_;
    bool wantsMouse_ = false;
    u32 markedActor_ = 0;
    /// What a held button moves; the live values stand in for the settings'
    /// until it is let go, which is when the draft is asked again.
    enum class Drag : u8 { None, Centre, Radius, Height, Plane };
    Drag drag_ = Drag::None;
    /// The plane a drag holds: as it was at the press, and as it goes.
    u32 livePlaneIndex_ = 0;
    edit::FracturePlane planeFrom_;
    edit::FracturePlane livePlane_;
    Vector3f dragFrom_{0, 0, 0}; ///< The gizmo's origin at the press, render space.
    Vector3f liveCentre_{0, 0, 0};
    f32 liveRadius_ = 0.0f;
    f32 liveHeight_ = 0.0f;
};

} // namespace whiteout::flakes
