#pragma once

// The UV projector in the 3D view (EDIT_MODE_UV_AUDIT.md §4.1): the shape drawn
// over the selected faces -- a plane, a box, a cylinder, a sphere -- with the
// editor's gizmo on its frame, its caddy, and the live re-projection every
// change of the gizmo makes. Held open as the session's host gesture, so every
// UV command applies it first and Undo cancels it. The projection itself is
// `edit::UvProjector`'s.

#include "edit/uv_projector.h"
#include "imgui_gizmo.h"

#include <imgui.h>

#include <functional>
#include <memory>
#include <span>
#include <utility>

namespace whiteout::flakes {

struct UiContext;

/// The UV window this frame, which builds before the 3D view: where it is and
/// its ImGui id, `id` 0 when it is not up. What the boxes floating over the 3D
/// view -- the status line, Adjust last, the projector's caddy -- keep clear of.
struct UvWindowFrame {
    ImVec2 min{0, 0};
    ImVec2 max{0, 0};
    ImGuiID id = 0;
    /// The widest stretch of the view's bottom @p height it leaves free, as x
    /// from and to: the whole width when it is not over the bottom.
    std::pair<f32, f32> FreeBottom(ImVec2 viewMin, ImVec2 viewMax, f32 height) const;
    /// Called inside a window's Begin: the UV window goes just under it in the
    /// draw order, so a popup opened later still covers both.
    void DrawUnderCurrent() const;
};

class UvProjectorTool {
public:
    /// How the tool reaches the workspace: its scope, and the live write of
    /// the meshes a change moved.
    using ScopeOf = std::function<edit::ElementScope(edit::EditSession&)>;
    using LiveWrite = std::function<void(edit::EditSession&, std::span<const edit::MeshGeometryEdit::Change>)>;
    /// The mesh and face under a pointer on the model, or `~0u` for none.
    using FaceAt = std::function<std::pair<u32, u32>(ImVec2)>;

    UvProjectorTool(UiContext& ctx, ScopeOf scope, LiveWrite live, FaceAt faceAt);

    /// Opens the projector over the selection, settling whatever was open.
    edit::UvRefusal Open(edit::EditSession& session, ::whiteout::models::wem::geom::uv::ProjectShape shape,
                         edit::UvProjectAxis axis, const edit::UvProjectView& view);
    /// The session's host gesture is this tool's.
    bool IsOpen(const edit::EditSession& session) const;
    /// The open projector, to read; null when none is.
    const edit::UvProjector* State(const edit::EditSession& session) const {
        return IsOpen(session) ? state_.lock().get() : nullptr;
    }
    void Apply(edit::EditSession& session);
    void Cancel(edit::EditSession& session);
    /// `W`, `E`, `R` over the 3D view while it is open.
    void SetMode(tools::GizmoMode mode) {
        mode_ = mode;
    }

    /// One frame: the shape, the gizmo and the caddy, which stays clear of and
    /// over @p window. True when the mouse is the tool's this frame -- a handle
    /// hovered or held, the caddy, a Normal Align click -- and so not the
    /// selection's.
    bool Build(edit::EditSession& session, const edit::UvProjectView& view, bool blocked, const UvWindowFrame& window);
    /// The workspace went away: the gizmo's drag is dropped, and an open
    /// projector applied, as leaving any gesture settles it.
    void StandDown(edit::EditSession* session);
    /// The caddy's Apply was pressed this frame: the host applies, by the path
    /// its commands take, so what the projection made is said as theirs is.
    bool TakeApply() {
        return std::exchange(applyAsked_, false);
    }

private:
    void DrawShape(ImDrawList* dl, const tools::CameraProjection& camera, const Matrix44f& toRender,
                   const edit::UvProjector& projector) const;
    /// The caddy's rows (§4.1): Align, Turn, Size, Cap, Apply and Cancel.
    bool BuildCaddy(edit::EditSession& session, edit::UvProjector& projector, const edit::UvProjectView& view,
                    const UvWindowFrame& window);
    void Changed(edit::EditSession& session, edit::UvProjector& projector);
    /// A caddy change: projected again, and the actor rebuilt, since the
    /// drawn vertices split where the projection cuts.
    void Reprojected(edit::EditSession& session, edit::UvProjector& projector);

    UiContext& ctx_;
    ScopeOf scope_;
    LiveWrite live_;
    FaceAt faceAt_;
    /// Held by the session's host gesture; the tool only looks.
    std::weak_ptr<edit::UvProjector> state_;
    tools::GizmoMode mode_ = tools::GizmoMode::Rotate;
    /// The frame and scale the gizmo's drag began from: the total delta is
    /// applied to these, every frame.
    bool dragging_ = false;
    ::whiteout::models::wem::geom::uv::ProjectFrame dragFrame_;
    Vector3f dragScale_{1.0f, 1.0f, 1.0f};
    /// Normal Align waits for a click on a face.
    bool pickingFace_ = false;
    /// The caddy is placed and focused the frame it appears, then it is the
    /// user's.
    bool placeCaddy_ = false;
    bool applyAsked_ = false;
};

} // namespace whiteout::flakes
