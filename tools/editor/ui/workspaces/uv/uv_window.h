#pragma once

// The UV window (EDIT_MODE_UV_DESIGN.md §10.1): the active set's layout over
// its texture, docked against the 3D view's left or floating over it
// (ui/workspace_layout.h). Islands, cuts, marks, free islands dashed, pins,
// stretch; the pick, the marquee and the gizmo; navigation; the toolbar, the
// tool strip and the status line (EDIT_MODE_UV_REDESIGN.md §6.3).

#include "edit/uv_edits.h"
#include "ui/drag_select.h"
#include "ui/uv_canvas.h"
#include "ui/uv_gizmo.h"
#include "ui/workspaces/uv/uv_layout_view.h"

#include <imgui.h>

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class UvOverlay;
namespace shots {
struct UvShots;
}

class UvWindow {
public:
    UvWindow(UiContext& ctx, UvOverlay& overlay);
    ~UvWindow();

    void Build();
    /// The backdrop's decodes, after the frame asked for them.
    void EndFrame();

    /// A quick right click over the canvas this frame: the wheel's to open.
    bool WheelRequested() const {
        return wheelRequested_;
    }
    /// `F`: the selection's bounds, or the tile.
    void Frame();
    /// No gizmo (`Q`), all of it on the one box, or `W`, `E`, `R`'s alone:
    /// Move's arrows, Rotate's ring, Scale's corners and sides.
    enum class Gizmo : u8 { None, All, Move, Rotate, Scale };
    void SetGizmo(Gizmo gizmo) {
        gizmo_ = gizmo;
    }
    Gizmo ActiveGizmo() const {
        return gizmo_;
    }
    /// The pointer is over the canvas, so the window's keys are its.
    bool Hovered() const {
        return hovered_;
    }

private:
    friend struct shots::UvShots;

    void BuildToolbar(edit::EditSession& session);
    /// Which meshes the window shows and the commands work on: the Mesh
    /// level's selection, which already narrows what every level offers.
    void BuildMeshPicker(edit::EditSession& session);
    /// The arrow beside the Texture backdrop: the material's image, or any of
    /// the document's textures.
    void BuildBackdropPicker(edit::EditSession& session);
    /// Select, Transform, Move, Rotate, Scale, the Cut brush, down the left
    /// (R§6.3), and under them what Rotate and Scale work about (W3).
    void BuildToolStrip(edit::EditSession& session);
    /// The status line's field for a typed transform (W3): "r 90", "s 0.5".
    void BuildTyped();
    /// The 2D cursor while it is the pivot: drawn, and Shift+right-click
    /// places it.
    void CursorAt(ImDrawList* dl, edit::EditSession& session);
    void BuildCanvas(edit::EditSession& session, const edit::ElementScope& scope);
    void DrawBackdrop(ImDrawList* dl, edit::EditSession& session, const ui::UvBackdropImage& image);
    void DrawIslands(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope);
    /// Isolate's islands of @p target (§4.2), or empty for all of them.
    std::vector<u8> ShownIslands(const edit::UvPickTarget& target) const;
    /// Every target's, in the order `CachedUvTargets` gives them.
    std::vector<std::vector<u8>> ShownIslands(std::span<const edit::UvPickTarget* const> targets) const;
    /// On: a snapshot of the islands the selection is in, the only ones drawn
    /// and picked until it is toggled off or Esc. Off: everything again.
    void ToggleIsolate(edit::EditSession& session, const edit::ElementScope& scope);
    void Interact(edit::EditSession& session, const edit::ElementScope& scope);
    /// The Cut brush over island edges: a drag cuts, Ctrl+drag sews, a
    /// double-click takes the UV loop.
    void CutAt(edit::EditSession& session, const edit::ElementScope& scope);
    /// Show overlaps: the texels two islands cover, tinted.
    void DrawOverlaps(ImDrawList* dl, const edit::ElementScope& scope);
    /// A click's pick at @p at: the element under it, or with @p doubleClick
    /// its island.
    void ClickAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 at, bool doubleClick);
    /// The Mesh level's click or marquee: @p meshes, the ones it caught, into
    /// the Mesh level's selection by the editor's one rule.
    void PickMeshes(edit::EditSession& session, const std::vector<u32>& meshes, bool drag);
    /// The box of what moves, in UV: the selected corners' wedges, or at the
    /// Face level their whole islands (W1). Measured again once a target or
    /// the selection has moved.
    bool SelectionBox(edit::EditSession& session, const edit::ElementScope& scope, Vector2f& low, Vector2f& high);
    bool MeasureSelection(edit::EditSession& session, const edit::ElementScope& scope, Vector2f& low,
                          Vector2f& high) const;
    /// Where the gizmo stands this frame and the handle under the pointer,
    /// before anything draws: a hovered handle takes the pick's hover away.
    void PlaceGizmo(edit::EditSession& session, const edit::ElementScope& scope, bool offered);
    /// The press box, moved, turned or scaled as the drag has it.
    uv_gizmo::Layout DragLayout() const;
    bool RunGizmo(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope);
    void DrawGizmo(ImDrawList* dl);
    /// While a drag is held: where it began, its axis or its arc, and a plate
    /// of what it has done.
    void DrawDragFeedback(ImDrawList* dl);
    /// The pointer is on a handle, which a press grabs rather than picks under.
    bool OnHandle() const {
        return gizmoHot_.handle != uv_gizmo::Handle::None && gizmoHot_.handle != uv_gizmo::Handle::Inside;
    }
    /// The drag, while the session's host slot still holds it: Undo cancels
    /// it and a command settles it without the window (§4.1).
    bool Dragging(const edit::EditSession& session) const {
        return gesture_ && gesture_->open && session.HostToken() == gesture_.get();
    }
    /// The window ends its own drag: journalled with @p keep, else put back.
    void EndDrag(edit::EditSession& session, bool keep);
    ui::UvBackdropImage BackdropOf(edit::EditSession& session, const edit::ElementScope& scope) const;

    ImVec2 ToScreen(const Vector2f& uv) const;
    Vector2f ToUv(ImVec2 screen) const;

    UiContext& ctx_;
    UvOverlay& overlay_;
    ui::UvImageBackdrop backdrop_;
    /// The canvas: its corner, its size, where UV (0, 0) sits and pixels per
    /// UV unit.
    ui::UvCanvas canvas_;
    UvLayoutView layout_;
    bool frameNext_ = true;
    bool hovered_ = false;
    bool wheelRequested_ = false;
    /// A shot's (harness/shots/shots_uv.cpp), until the next frame takes
    /// them: the window floated full height over the 3D view's left, its inset
    /// from the edge and its share of the width, as an artist might drag it;
    /// the backdrop's list of images opened, as a click would.
    Vector2f shotPlace_{0, 0};
    bool shotPicker_ = false;
    /// A left drag: a marquee, unless it began on the gizmo.
    ui::DragSelect drag_;
    /// The press was a double-click's second: ImGui says so on the press, and
    /// the pick happens on the release.
    bool doubleClick_ = false;
    Gizmo gizmo_ = Gizmo::All;
    /// The drag, shared with the session's host gesture; null between drags.
    std::shared_ptr<edit::UvTransformGesture> gesture_;
    char typed_[48] = {};
    /// The gizmo this frame: shown, its handles on screen, the one under the
    /// pointer or in the drag, and the box it stands round, in UV.
    bool gizmoShown_ = false;
    uv_gizmo::Layout gizmoLayout_;
    uv_gizmo::Hit gizmoHot_;
    Vector2f boxLow_{0, 0};
    Vector2f boxHigh_{0, 0};
    /// The selection's box as last measured, and what it was measured from.
    struct SelectionMeasured {
        std::vector<u64> from;
        bool any = false;
        Vector2f low{0, 0};
        Vector2f high{0, 0};
    } measured_;
    /// A press on the gizmo, waiting to be a drag or a click: the transform
    /// opens only once the pointer leaves the press, so a click welds nothing,
    /// and inside Move's box picks what is under it.
    uv_gizmo::Hit armed_;
    /// The drag: its handle, the press on screen and in UV, the box then, the
    /// pointer last frame and the turn so far, and what was last applied.
    uv_gizmo::Hit dragHit_;
    ImVec2 pressAt_{0, 0};
    Vector2f pressUv_{0, 0};
    Vector2f pressLow_{0, 0};
    Vector2f pressHigh_{0, 0};
    Vector2f lastUv_{0, 0};
    f32 turn_ = 0.0f;
    Vector2f dragDelta_{0, 0};
    f32 dragTurn_ = 0.0f;
    Vector2f dragScale_{1, 1};
    /// The Cut brush's drag: its mesh and the UV edges crossed, marked on
    /// release as one entry.
    bool cutting_ = false;
    u32 cutMesh_ = ~0u;
    std::vector<u32> cutSides_;
    /// The backdrop texture's size, for Snap to texels and the texel grid.
    u32 textureSize_ = 1024;
    /// Isolate's snapshot, per mesh as faces: faces outlive the edits that
    /// renumber islands.
    bool isolate_ = false;
    std::vector<std::vector<u32>> isolateFaces_;
    /// What the pointer was last over: what names it, and its elements, gathered
    /// again only when that is something else. A dense island is all its faces.
    struct HoverName {
        u32 mesh = ~0u;
        u64 made = 0;
        edit::UvLevel level = edit::UvLevel::Face;
        u32 element = ~0u;
        bool one = false;
        bool operator==(const HoverName&) const = default;
    };
    HoverName lastHover_;
    std::vector<u32> hoverElements_;
    u64 hoverSerial_ = 0;
    /// Alt+click's last twin, so another Alt+click on the same place takes
    /// the next one round the stack (S2).
    u32 altMesh_ = ~0u;
    u32 altElement_ = ~0u;
    edit::UvLevel altLevel_ = edit::UvLevel::Face;
};

} // namespace whiteout::flakes
