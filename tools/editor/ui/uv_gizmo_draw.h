#pragma once

// The 2D gizmo's drawing (EDIT_MODE_UV_DESIGN.md §7.1), for the UV window and
// the TVAnim Editor. `uv_gizmo.h` places the handles round a box and says which
// one a point is on, in the box's own frame; this draws them through the frame
// that box stands in on screen.

#include "ui/uv_gizmo.h"

#include <imgui.h>

#include <string>

namespace whiteout::flakes::uv_gizmo {

/// Where a layout's coordinates land on screen: `origin + x * p.x + y * p.y`,
/// @p x and @p y unit and square to each other. The identity for a box that
/// lies along the screen, as the UV window's does; turned for a box that turns
/// with what it holds.
struct Frame {
    Vector2f origin{0, 0};
    Vector2f x{1, 0};
    Vector2f y{0, 1};

    bool Straight() const {
        return origin.x == 0.0f && origin.y == 0.0f && x.x == 1.0f && x.y == 0.0f && y.x == 0.0f && y.y == 1.0f;
    }
    Vector2f At(const Vector2f& p) const {
        return Vector2f{origin.x + x.x * p.x + y.x * p.y, origin.y + x.y * p.x + y.y * p.y};
    }
    /// A screen point in the frame, which is what the layout's hit test reads.
    Vector2f From(const Vector2f& screen) const {
        const Vector2f d{screen.x - origin.x, screen.y - origin.y};
        return Vector2f{d.x * x.x + d.y * x.y, d.x * y.x + d.y * y.y};
    }
};

/// The mode a handle is Move's, Rotate's or Scale's: a drag keeps it whatever
/// the tool becomes meanwhile.
Mode ModeOf(Handle handle);
/// What a press there does, said by the cursor as well as the colour.
ImGuiMouseCursor CursorOf(const Hit& hit);

struct Paint {
    /// The handle under the pointer, or in the drag.
    Hit hot;
    /// The tool's mode: which handles stand, and how long Move's arrows are.
    Mode tool = Mode::All;
    /// A drag draws its own handles alone: those of @ref drag's mode.
    bool dragging = false;
    Hit drag;
    Frame frame;
    /// Handles that do not grab now, drawn dimmed: a bit per mode
    /// (`DimBit`). The caller keeps a press off them.
    u8 dim = 0;
};
constexpr u8 DimBit(Mode mode) {
    return static_cast<u8>(1u << static_cast<u8>(mode));
}
void Draw(ImDrawList* dl, const Layout& layout, const Paint& paint);

/// While a drag is held: where it began, its axis or its arc, and a plate of
/// what it has done.
struct DragPaint {
    Hit drag;
    /// The box where the drag began and its middle, in the layout's frame.
    Vector2f pressLow{0, 0};
    Vector2f pressHigh{0, 0};
    Vector2f pressCentre{0, 0};
    /// The canvas on screen: an axis runs across it, and the plate stays in it.
    Vector2f canvasMin{0, 0};
    Vector2f canvasMax{0, 0};
    /// On screen: the angle the ring was grabbed at, and the turn since.
    f32 grabbed = 0.0f;
    f32 turn = 0.0f;
    const char* text = "";
    Frame frame;
};
void DrawDragFeedback(ImDrawList* dl, const Layout& layout, const DragPaint& paint);

/// The plate's words for a drag of @p hit: numbers and axis letters only.
std::string DragText(const Hit& hit, const Vector2f& delta, f32 turn, const Vector2f& scale);

/// The 2D cursor's mark: a ring in two colours round a cross, readable on any
/// texture.
void DrawCursor(ImDrawList* dl, ImVec2 at, f32 dpi);

} // namespace whiteout::flakes::uv_gizmo
