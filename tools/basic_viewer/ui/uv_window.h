#pragma once

// The UV window (EDIT_MODE_UV_DESIGN.md §10.1): the active set's layout over
// its texture, in a window that floats over the 3D view as the Curve Editor's
// does. Islands, cuts, marks, free islands dashed, pins, stretch; the pick,
// the marquee and the gizmo; navigation; the toolbar, the tool strip and the
// status line (EDIT_MODE_UV_REDESIGN.md §6.3).

#include "edit/uv_edits.h"
#include "ui/drag_select.h"

#include <imgui.h>

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class UvOverlay;

namespace tools {
class TextureThumbnailCache;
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
    /// `Q`, `W`, `E`, `R`: no gizmo, or which handle it leads with.
    enum class Gizmo : u8 { None, Move, Rotate, Scale };
    void SetGizmo(Gizmo gizmo) {
        gizmo_ = gizmo;
    }
    /// The pointer is over the canvas, so the window's keys are its.
    bool Hovered() const {
        return hovered_;
    }

private:
    struct Backdrop {
        std::string path;
        bool wrapU = false;
        bool wrapV = false;
        bool replaceable = false;
    };

    void BuildToolbar(edit::EditSession& session);
    /// Which meshes the window shows and the commands work on: the Mesh
    /// level's selection, which already narrows what every level offers.
    void BuildMeshPicker(edit::EditSession& session);
    /// Select, Move, Rotate, Scale, the Cut brush, down the left (R§6.3).
    void BuildToolStrip(edit::EditSession& session);
    void BuildCanvas(edit::EditSession& session, const edit::ElementScope& scope);
    void DrawBackdrop(ImDrawList* dl, edit::EditSession& session, const Backdrop& backdrop);
    void DrawIslands(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope);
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
    bool RunGizmo(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope);
    Backdrop BackdropOf(edit::EditSession& session, const edit::ElementScope& scope) const;

    ImVec2 ToScreen(const Vector2f& uv) const;
    Vector2f ToUv(ImVec2 screen) const;

    UiContext& ctx_;
    UvOverlay& overlay_;
    std::unique_ptr<tools::TextureThumbnailCache> cache_;
    const void* cacheProvider_ = nullptr;
    /// The canvas: its corner, its size, where UV (0, 0) sits and pixels per
    /// UV unit.
    ImVec2 origin_{0, 0};
    ImVec2 size_{0, 0};
    Vector2f pan_{-0.1f, -0.1f};
    f32 zoom_ = 0.0f;
    bool frameNext_ = true;
    bool hovered_ = false;
    bool wheelRequested_ = false;
    /// A left drag: a marquee, unless it began on the gizmo.
    ui::DragSelect drag_;
    /// Where the gizmo's drag began.
    ImVec2 pressAt_{0, 0};
    /// The press was a double-click's second: ImGui says so on the press, and
    /// the pick happens on the release.
    bool doubleClick_ = false;
    /// The move began inside the selection's bounds rather than on a handle:
    /// released where it started, it was a click, and picks.
    bool gestureInside_ = false;
    Gizmo gizmo_ = Gizmo::Move;
    edit::UvTransformGesture gesture_;
    /// The Cut brush's drag: its mesh and the UV edges crossed, marked on
    /// release as one entry.
    bool cutting_ = false;
    u32 cutMesh_ = ~0u;
    std::vector<u32> cutSides_;
    u8 gestureHandle_ = 0; ///< 1 move, 2 rotate, 3 scale.
    Vector2f gestureStart_{0, 0};
    /// The backdrop texture's size, for Snap to texels and the texel grid.
    u32 textureSize_ = 1024;
};

} // namespace whiteout::flakes
