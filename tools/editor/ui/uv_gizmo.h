#pragma once

// The UV window's gizmo, the half that needs no ImGui (EDIT_MODE_UV_DESIGN.md
// §7.1): where each handle stands round the selection's box on screen, which
// one a point is on, and what a drag from it means. All of it on the one box --
// Move's two arrows and centre, Scale's corners and sides, Rotate's knob on its
// stem over it -- or one mode alone, as the 3D view's gizmo has it: Rotate is
// then a ring, and Move and Scale keep the knob, so a turn is never a mode
// away. Screen pixels, y down, as the window draws; the drag's answers hold in
// UV units too, since the window's view is a uniform scale.

#include <whiteout/vector_types.h>

namespace whiteout::flakes::uv_gizmo {

enum class Mode : u8 { All, Move, Rotate, Scale };

enum class Handle : u8 {
    None,
    /// Move, free: the centre square, or anywhere inside the box -- where a
    /// click still picks.
    Centre,
    Inside,
    /// Move along one axis: U to the right, V down, the image's way.
    AxisU,
    AxisV,
    Ring,
    /// Rotate where there is no ring: the knob over the box, turning as the ring does.
    Knob,
    /// Scale keeping the shape; `Hit::index` 0-3 from the top left, clockwise.
    Corner,
    /// Scale along one axis; `Hit::index` 0 top, 1 right, 2 bottom, 3 left, so
    /// the odd sides stretch U and the even ones V.
    Side,
};

struct Hit {
    Handle handle = Handle::None;
    u8 index = 0;
    bool operator==(const Hit&) const = default;
};

struct Layout {
    /// The box, grown about its centre to where its handles do not touch.
    Vector2f low{0, 0};
    Vector2f high{0, 0};
    Vector2f centre{0, 0};
    /// What Rotate's ring and the pivot's cross stand on: the centre, unless
    /// the caller moves it (the 2D cursor, W3).
    Vector2f pivot{0, 0};
    f32 ring = 0.0f;
    f32 arrow = 0.0f;
    /// Half a handle's side.
    f32 grip = 0.0f;
    /// Rotate's knob over the top side, and its radius.
    Vector2f knob{0, 0};
    f32 knobRadius = 0.0f;
    f32 dpi = 1.0f;
};

/// The handles round @p low - @p high, the selection's box on screen, ring and
/// knob kept inside the canvas -- @p canvas its size, @p origin its top left --
/// where the box is bigger than it.
Layout LayoutOf(const Vector2f& low, const Vector2f& high, const Vector2f& canvas, f32 dpi,
                const Vector2f& origin = Vector2f{0, 0});
Vector2f CornerOf(const Layout& layout, u8 index);
Vector2f SideOf(const Layout& layout, u8 index);
/// The side's axis: 0 U, 1 V.
inline u8 SideAxis(u8 index) {
    return (index & 1u) ? 0u : 1u;
}
/// Move's arrow along @p axis (0 U, 1 V), from the centre to its tip. All's
/// stops short of that side's handle where the box has the room, and is never
/// shorter than an arrow reads.
f32 ArrowOf(const Layout& layout, Mode mode, u8 axis);
/// Scale's two sides along @p axis stand. All leaves them out where the box is
/// too narrow for the arrow to stay clear of them; the corners still scale.
bool SidesStand(const Layout& layout, Mode mode, u8 axis);
/// What a press at @p p would grab.
Hit HandleAt(const Layout& layout, Mode mode, const Vector2f& p);

/// Move: the drag from @p press to @p now held to the handle's axis, or with
/// @p dominant to the larger of its two.
Vector2f MoveDelta(Handle handle, const Vector2f& press, const Vector2f& now, bool dominant);
/// Rotate: @p total advanced by the turn from @p before to @p now round
/// @p pivot, the short way, so a drag can go round more than once.
f32 Turn(f32 total, const Vector2f& pivot, const Vector2f& before, const Vector2f& now);
/// @p radians in steps of @p step; zero is off.
f32 SnapTurn(f32 radians, f32 step);
/// Scale: the factors along U and V about @p pivot. A corner keeps the shape,
/// or with @p free follows the pointer on each axis; a side stretches its own.
/// Snapped to @p snap (0.1 is 10 %; zero is off), and never below 1 %: a drag
/// through the pivot would mirror, which Flip is for.
Vector2f ScaleFactors(const Hit& hit, const Vector2f& pivot, const Vector2f& press, const Vector2f& now, bool free,
                      f32 snap);

/// A transform typed in the status line (EDIT_MODE_UV_AUDIT.md W3): `m du [dv]`,
/// `r degrees` -- anticlockwise on screen, as the drag's plate reads -- or
/// `s k` / `s ku kv`, the letter's word spelled out too.
struct Typed {
    enum class Kind : u8 { None, Move, Rotate, Scale };
    Kind kind = Kind::None;
    Vector2f delta{0, 0};
    /// The transform's: v runs down, so anticlockwise on screen is negative.
    f32 radians = 0.0f;
    Vector2f scale{1, 1};
};
/// None for anything it cannot read, a scale of zero among it: that would
/// crush the selection to a point.
Typed ParseTyped(const char* text);

} // namespace whiteout::flakes::uv_gizmo
