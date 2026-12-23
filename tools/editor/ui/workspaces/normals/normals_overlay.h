#pragma once

// The Normals workspace's 3D view (EDIT_MODE_NORMALS_DESIGN.md §6.3, §6.4): the
// element overlay's cage with its hard edges bold and its smooth groups
// tinted, the Mesh levels' click, marquee, lasso and double-click with Auto's
// choice of level, the Aim handle and the Rotate rings, and the lines along
// the normals. At the Mesh level the Mesh overlay has the click. Also where
// every other piece of the workspace -- the panel, the ribbon, the keys --
// runs its commands, so a notice is said in one place.

#include "edit/normal_edits.h"
#include "edit/normals_state.h"
#include "edit/shift_path.h"
#include "ui/drag_select.h"

#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ElementOverlay;
class MeshOverlay;

class NormalsOverlay {
public:
    NormalsOverlay(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes);

    void Build();
    /// Every frame it is not up: what it published goes, and the gizmo is
    /// given back.
    void StandDown();

    /// The workspace is up on the active document.
    bool Active() const;
    /// The left button is this view's: over the 3D view, not a panel, not Alt.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// The scope the commands run in, the views made first. Only meaningful
    /// while `Active()`.
    edit::ElementScope Scope(edit::EditSession& session);
    /// The workspace's options, held by the session.
    edit::NormalsViewOptions& Options(edit::EditSession& session) const;

    using Command = std::function<edit::NormalsSaid(const edit::ElementScope&, edit::MeshLevel)>;
    /// Runs @p command over the scope at the level and keeps what it says as
    /// the notice. True when it changed something. The last one is what
    /// @ref RunLast runs again.
    bool Run(const Command& command);
    /// The last command, on what is selected now.
    void RunLast();
    /// The panel's, while Auto smooth's angle is held: the edges it would leave
    /// hard are drawn in place of the ones that are.
    void PreviewAngle();

    // ---- The verbs, as the ribbon, the panel and the keys press them ----
    void Hard(bool hard);
    void Group();
    void AutoSmooth();
    void ReshadeAll();
    void Weighting(::whiteout::models::wem::geom::shading::Weighting weighting);
    void Favor();
    void Keep();
    void Reset();
    /// The normal under the pointer, or of the selection's first corner.
    void Copy();
    void Paste();
    void Flip();
    /// Built where a mesh has none, and rebuilt once every mesh has them.
    void Tangents();

    /// Select, Aim or Rotate. Aim and Rotate need something selected.
    void SetTool(edit::NormalsTool tool);
    /// A level by its key: the Mesh levels' own, with Auto cleared.
    void SetLevel(edit::MeshLevel level);
    void SetAuto();
    /// All, None, Invert, Grow, Shrink, Linked and Loop, at the level.
    void Select(edit::ElementCommand command);
    void SelectHardEdges();
    void SelectGroups();
    void SelectProblem(edit::NormalsRow row);
    void FixProblem(edit::NormalsRow row);
    /// Z: the camera to the selection. False with none.
    bool FrameSelection();
    /// The meshes a selected element is on, else the ones picked whole: what
    /// Hide and Isolate take.
    std::vector<u32> MeshesInHand();

    /// The numbers the panel and the ribbon show, as of this generation.
    const edit::NormalsStatus& Status(edit::EditSession& session);

    /// The last command's sentence, or empty.
    const std::string& Notice() const {
        return notice_;
    }
    bool NoticeRefused() const {
        return noticeRefused_;
    }
    void ClearNotice() {
        notice_.clear();
    }
    /// The lines are more than can be drawn: the panel says to select.
    /// A marquee, a lasso or a handle is held: the wheel waits for it.
    bool Dragging() const {
        return dragging_ || drag_.Pressing();
    }
    /// The next frame's clicks are not this view's: the wheel was up, or its
    /// click closed it.
    void BlockForFrame() {
        blockFrame_ = true;
    }
    bool LinesCapped() const {
        return linesCapped_;
    }

private:
    void Interact(edit::EditSession& session, const edit::ElementScope& scope, bool blocked);
    /// What a Shift-click takes on its way to @p clicked, the hover's elements,
    /// from what is selected (EDIT_MODE_REFINEMENT_PLAN.md §7.1): Mesh's rule.
    /// Empty without Shift, or with Ctrl, which adds one alone.
    std::vector<u32> WayTo(edit::EditSession& session, const std::vector<u32>& clicked) const;
    /// What a click at @p pointer would take: the level, and the pick.
    edit::MeshLevel LevelAt(edit::EditSession& session, ImVec2 pointer, edit::ElementPick& pick) const;
    void Hover(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer);
    void SelectAt(edit::EditSession& session, const edit::ElementScope& scope, bool doubleClick);
    void SelectIn(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer);
    bool RunGizmo(edit::EditSession& session, const edit::ElementScope& scope, bool blocked);
    /// The options as the view draws them this frame: the session's, less
    /// what the viewport bar's eye hides while it is off.
    edit::NormalsViewOptions Shown(edit::EditSession& session) const;
    void Publish(edit::EditSession& session, const edit::ElementScope& scope);
    void DrawLines(edit::EditSession& session, const edit::ElementScope& scope);
    void DrawStatus(edit::EditSession& session);
    void Say(const edit::NormalsSaid& said);

    UiContext& ctx_;
    ElementOverlay& elements_;
    MeshOverlay& meshes_;

    bool active_ = false;
    bool wantsMouse_ = false;
    ui::DragSelect drag_;
    // The hover: what a click would take, at the level Auto gives it.
    edit::ElementPick hovered_;
    edit::MeshLevel hoverLevel_ = edit::MeshLevel::Polygon;
    std::vector<u32> hoverElements_;
    ImVec2 hoverAt_{-1.0f, -1.0f};
    u32 hoverSerial_ = ~0u;
    i32 hoverKeys_ = 0; ///< Shift and Ctrl, as the hover was made with them.
    edit::ShiftPath shiftPath_;

    // The gizmos. Aim's handle stays where it was dragged to, until the
    // selection it was aiming changes.
    bool dragging_ = false;
    bool aimPlaced_ = false;
    Vector3f aimPoint_{0.0f, 0.0f, 0.0f};
    Vector3f aimStart_{0.0f, 0.0f, 0.0f};
    u32 aimSerial_ = ~0u;
    std::vector<edit::NormalLine> preview_;

    // What is published and drawn, made again when what it is made from moves.
    u32 statusGeneration_ = ~0u;
    std::vector<u8> statusOffered_;
    edit::NormalsStatus status_;
    u32 hardGeneration_ = ~0u;
    std::vector<std::vector<u32>> hard_;
    // The angle's preview: the frame its slider was last held, the hard edges
    // it was made for, and what they were made from.
    i32 angleFrame_ = -2;
    u32 previewKey_ = 0;
    bool previewMade_ = false;
    std::vector<std::vector<u32>> previewHard_;
    Command last_;
    u32 groupsSent_ = ~0u;
    u32 linesGeneration_ = ~0u;
    u32 linesSerial_ = ~0u;
    u32 linesKey_ = ~0u;
    std::vector<edit::NormalLine> lines_;
    f32 linesSize_ = 0.0f; ///< The offered meshes' span, which a line's length is a share of.
    bool linesCapped_ = false;
    bool blockFrame_ = false; ///< `BlockForFrame`'s request, taken by the next Build.

    std::string notice_;
    bool noticeRefused_ = false;
    u32 noticeGeneration_ = 0;
};

} // namespace whiteout::flakes
