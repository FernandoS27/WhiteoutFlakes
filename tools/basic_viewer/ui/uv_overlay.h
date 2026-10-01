#pragma once

// The UV workspace's 3D view (EDIT_MODE_UV_DESIGN.md §10.2,
// EDIT_MODE_UV_REDESIGN.md §6.4): the element overlay's cage and views, the
// Select tool's click, marquee, lasso and double-click as the Mesh levels have
// them, Auto's choice of level (§14.4), the `J` path, and the Cut brush's hover
// and gestures (§7); at the Mesh level the Mesh overlay has the click. Also
// where every other piece of the workspace -- the
// window, the panel, the ribbon, the wheel, the keys -- runs its commands, so a
// notice is said, and its next step offered, in one place (§14.5).

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/uv_edits.h"
#include "ui/drag_select.h"
#include "ui/uv_projector_tool.h"

#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ElementOverlay;
class MeshOverlay;

class UvOverlay {
public:
    UvOverlay(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes);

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
    /// The meshes the window's mesh list offers, selected or not.
    std::vector<u8> Pickable(edit::EditSession& session) const;
    using Command = std::function<edit::UvRefusal(const edit::ElementScope&)>;
    /// Runs @p command over the scope and keeps what it says, and its next
    /// step, as the notice. True when it ran with nothing to say.
    bool Run(const Command& command);
    /// The same, remembered as what the wheel's centre repeats (R§14.8): a
    /// command with a name, @p label as it reads. Toggles, second rings and
    /// Undo are never passed here.
    bool Run(const Command& command, std::string label, bool needsSelection);
    struct Repeat {
        Command command;
        std::string label;
        bool needsSelection = true;
    };
    const Repeat& LastRepeat() const {
        return repeat_;
    }
    /// The camera, for Project From view.
    edit::UvProjectView ProjectView(edit::EditSession& session) const;
    /// The commands Adjust last can run again (EDIT_MODE_UV_AUDIT.md §4.3).
    enum class Adjust : u8 { None, Unwrap, ReSolve, Pack, Project, Density };
    /// Runs @p kind with the workspace's amounts as they stand, remembered, so
    /// the box at the view's foot can run it again with others in its place.
    void RunAdjustable(Adjust kind);
    /// Set density at @p texels per unit on a @p resolution map, adjustable.
    void RunSetDensity(f32 texels, u32 resolution);
    /// Project (EDIT_MODE_UV_AUDIT.md §4.1): @p arg a `ProjectShape`, or
    /// `kProjectView`, opened as the projector over the selection at the
    /// workspace's axis, and said as a command is when refused.
    void OpenProjector(u32 arg);
    bool ProjectorOpen() const;
    void ApplyProjector();
    void CancelProjector();
    /// `W`, `E`, `R` over the 3D view while the projector is up.
    void SetProjectorMode(tools::GizmoMode mode) {
        projector_.SetMode(mode);
    }
    /// The Mesh level on, or back to the UV level it was over. On puts the
    /// Cut brush down: its edges are not the level's.
    void SetMeshLevel(bool on);
    /// Z (EDIT_MODE_UV_AUDIT.md S1): the 3D camera to the UV selection, which
    /// is this workspace's and not the Mesh workspace's. False with none.
    bool FrameSelection();
    /// All, None and Invert over the meshes at the Mesh level, else the UV
    /// selection command.
    void Select(edit::ElementCommand command);
    /// The Mesh level's hover, shared as `SharedHover` is: the window's mesh,
    /// lit in the view this frame, and the view's, as of its last frame.
    void HoverMesh(u32 mesh);
    u32 ViewMeshHover() const;
    /// An edge of the model under @p pointer: what Path to here aims at.
    bool EdgeUnder(ImVec2 pointer);
    /// Path to here (R§14.8): the path from the primary edge to the edge under
    /// @p pointer, added to the selection. False when there is none.
    bool SelectPathTo(ImVec2 pointer);
    /// The last command's sentence, or empty. It stays until the next command,
    /// an undo, a click on empty space or Esc.
    const std::string& Notice() const {
        return notice_;
    }
    /// The notice's button, when it has one: what it does and its label.
    const edit::UvNext& NextStep() const {
        return next_;
    }
    std::string NextLabel() const;
    /// The button: selects what the notice names and runs its command on it,
    /// through `Run`, so the undo step holds the selection before.
    void RunNext();
    void ClearNotice() {
        notice_.clear();
        next_ = {};
    }
    /// The notice and its button, drawn inline (the panel's header row).
    void DrawNoticeRow();
    /// The status line's content -- the kind, what the pointer does, the notice
    /// and its button (§6.3, §14.5) -- inline, for the 3D view's and the window's.
    /// @p wrap, when set, is the width it wraps at.
    /// @p gizmoKind and @p gizmoHint, when given, stand for the level's: the
    /// window's gizmo says what the handle under the pointer does.
    void StatusRow(edit::EditSession& session, f32 wrap = 0.0f, const char* gizmoKind = nullptr,
                   const char* gizmoHint = nullptr);

    /// The hover each view repaints for the other (R§6.3): an island, named by
    /// a face of it, and with @ref stack every island of its stack -- what a
    /// window click takes (EDIT_MODE_UV_AUDIT.md S2).
    struct SharedHover {
        u32 mesh = ~0u;
        u32 face = ~0u;
        bool stack = false;
    };
    /// The window's, this frame: it builds before the 3D view publishes.
    void SetWindowHover(SharedHover hover) {
        windowHover_ = hover;
    }
    /// The 3D view's, as of its last frame.
    SharedHover ViewHover(edit::EditSession& session);
    /// Where the UV window is this frame, which the 3D view's status line,
    /// Adjust last and the projector's caddy keep clear of. Unset, it is not up.
    void SetWindowFrame(const UvWindowFrame& frame) {
        window_ = frame;
    }

    /// The wheel is up: this frame's clicks are its.
    void BlockForFrame() {
        blockFrame_ = true;
    }
    /// A left drag is in flight here, which the wheel stays out of.
    bool Dragging() const {
        return dragging_ || drag_.Pressing();
    }

    /// The window's drag, on screen as it happens (§11.2): each moved mesh's
    /// streams rewritten in place, through the actor's maps -- which a mesh
    /// the drag welded has once the rebuild its weld asked for lands.
    void LiveWrite(edit::EditSession& session, const edit::UvTransformGesture& gesture);
    void LiveWrite(edit::EditSession& session, std::span<const edit::MeshGeometryEdit::Change> changes);

private:
    struct Hover {
        u32 mesh = ~0u;
        std::vector<u32> edges; ///< What a click would mark: the edge, its loop or the path.
        u32 edge = ~0u;
    };

    void Interact(edit::EditSession& session, const edit::ElementScope& scope, bool blocked);
    /// The meshes as the 3D pick reads them, by mesh index.
    std::vector<edit::UvViewMesh> ViewMeshes(edit::EditSession& session, const edit::ElementScope& scope);
    /// Auto's edge: one within the reach the face under the pointer allows (S3).
    static bool EdgeInReach(std::span<const edit::PickTarget> targets, const edit::PickView& view,
                            std::span<const edit::UvViewMesh> meshes);
    void SelectAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, bool doubleClick);
    void SelectIn(edit::EditSession& session, const edit::ElementScope& scope, std::span<const ImVec2> polygon,
                  ImVec2 pointer);
    /// What a click would take, drawn before it happens: Auto's edge or face.
    void HoverAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer);
    /// `J`: the path from the primary edge to the one under the pointer,
    /// previewed while held and added to the selection on release.
    bool PathAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer);
    /// That path's mesh and UV edges, or false.
    bool PathTo(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, u32& mesh,
                std::vector<u32>& sides);
    void SeamAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, bool pressed,
                bool released, bool doubleClick);
    void Publish(edit::EditSession& session, const edit::ElementScope& scope);
    /// The status line at the view's bottom left -- the kind, what the pointer
    /// does -- with the notice and its button after it (§6.3, §14.5).
    void DrawStatus(edit::EditSession& session);
    /// Adjust last: the last adjustable command's amounts, while it is still
    /// the last thing done; a change undoes it and runs it again.
    void DrawAdjust(edit::EditSession& session);
    Command AdjustCommand(Adjust kind, const edit::UvViewOptions& options) const;
    /// The 3D view's checker follows the window's Checker backdrop, through
    /// whichever stream carries the active set (§10.3).
    void SyncChecker(edit::EditSession& session);
    void StandDown();

    UiContext& ctx_;
    ElementOverlay& elements_;
    MeshOverlay& meshes_;
    std::string notice_;
    edit::UvNext next_;
    Repeat repeat_;
    /// The session's generation after the command that said the notice: any
    /// other change to the document, an undo among them, retires it.
    u32 noticeGeneration_ = ~0u;
    bool wantsMouse_ = false;
    bool blockFrame_ = false;
    /// The Select tool's press, marquee and lasso.
    ui::DragSelect drag_;
    /// The Cut brush's drag.
    bool dragging_ = false;
    bool active_ = false;
    Hover hover_;
    /// The Cut brush's drag: every edge the pointer crossed, marked on release
    /// as one entry.
    u32 dragMesh_ = ~0u;
    std::vector<u32> dragEdges_;
    /// The free end Shift+click's path starts from (§5.1): the last marked
    /// edge.
    u32 lastMesh_ = ~0u;
    u32 lastEdge_ = ~0u;
    /// `J`'s preview: the mesh and its UV edges, while the key is held.
    u32 pathMesh_ = ~0u;
    std::vector<u32> pathSides_;
    /// The hover in the view's numbering at @ref hoverLevel_'s kind, for
    /// publishing, and what it was made at.
    u32 hoverMesh_ = ~0u;
    std::vector<u32> hoverElements_;
    edit::UvLevel hoverLevel_ = edit::UvLevel::Face;
    ImVec2 hoverAt_{-1.0f, -1.0f};
    SharedHover windowHover_;
    UvWindowFrame window_;
    u32 hoverSerial_ = ~0u;
    bool hoverModifier_ = false;
    /// The cuts, marks and stretched faces, and what they were made from.
    std::vector<u64> marksKey_;
    std::vector<std::vector<u32>> cuts_;
    std::vector<std::vector<u32>> marks_;
    std::vector<std::vector<u32>> flagged_;
    u32 marksSerial_ = 0;
    /// This overlay set the render setting's checker, and takes it back.
    bool checkerSet_ = false;
    UvProjectorTool projector_;
    /// What Adjust last runs again, and the step it made: the box is up only
    /// while that step is still the last one.
    struct Adjustable {
        Adjust kind = Adjust::None;
        u32 generation = ~0u;
        usize cursor = 0;
    };
    Adjustable adjust_;
    /// Project's and Set density's amounts, which the options do not hold:
    /// the frame the projector closed with, and the density asked for.
    edit::UvProjectorRecipe adjustRecipe_;
    f32 adjustTexels_ = 0.0f;
    u32 adjustResolution_ = 0;
};

} // namespace whiteout::flakes
