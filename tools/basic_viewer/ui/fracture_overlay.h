#pragma once

// ============================================================================
// The Workshop's Fracture view (EDIT_MODE_FRACTURE_DESIGN.md §3.3): with no
// draft, or *Pick in view* on, a click picks a mesh to break and a marquee
// several, Shift adding and Ctrl taking away as in Mesh. With a draft, the
// same picks the draft's pieces, cast against its own copy, and the cracks
// are drawn along every cut on the outside. With the blast shown: its sphere,
// the push arrows, W's gizmo on its centre and a handle on its rim for the
// radius. With *Below a height…* armed: the plane, dragged by its handle.
// Z frames the targets; Esc steps back.
// ============================================================================

#include "camera_project.h"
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
}

class FractureOverlay {
public:
    explicit FractureOverlay(UiContext& ctx);

    void Build();

    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// Z: the camera to the targets' rest bounds.
    static void FrameTargets(ViewerApp& app);
    /// Esc (§3.3): a Create's bake cancelled, else the picked pieces let go,
    /// else the height plane disarmed, else the blast hidden.
    static void StepBack(ViewerApp& app);
    /// The camera to the blast's sphere.
    static void FrameBlast(ViewerApp& app);

private:
    void Publish(bool shown);
    void DrawCracks(const edit::FractureDraft& draft, f32 exploded, std::span<const Matrix44f> posed,
                    const Matrix44f& toRender);
    /// The blast's sphere, arrows, gizmo and radius handle; true while one of
    /// them has the mouse.
    bool BuildBlast(const edit::EditSession& session, const Matrix44f& toRender, bool blocked);
    /// The armed height plane and its handle; true while it has the mouse.
    bool BuildHeight(const Matrix44f& toRender, bool blocked);
    void DrawArrows(const edit::FractureDraft& draft, const Vector3f& centre, f32 radius, f32 accel, f32 seconds,
                    f32 exploded, const Matrix44f& toRender);
    void EndDrag();

    UiContext& ctx_;
    tools::CameraProjection camera_;
    /// The mesh under the pointer: the session's while picking meshes, the
    /// draft's display copy's otherwise.
    u32 hovered_ = ~0u;
    bool pressing_ = false;
    bool marquee_ = false;
    bool wantsMouse_ = false;
    ImVec2 pressAt_{0.0f, 0.0f};
    u32 markedActor_ = 0;
    /// What a held button moves; the live values stand in for the settings'
    /// until it is let go, which is when the draft is asked again.
    enum class Drag : u8 { None, Centre, Radius, Height };
    Drag drag_ = Drag::None;
    Vector3f dragFrom_{0, 0, 0}; ///< The gizmo's origin at the press, render space.
    Vector3f liveCentre_{0, 0, 0};
    f32 liveRadius_ = 0.0f;
    f32 liveHeight_ = 0.0f;
};

} // namespace whiteout::flakes
