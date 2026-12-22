#pragma once

// The one pen every icon is drawn with (ICON_ART_DIRECTION.md). A drawing works
// on a grid of 16 by 16 units, 0,0 at its top left, and names a tone for each
// stroke, never a colour or an opacity. Ink is a line and a mark is a filled
// shape, or a line half as heavy again: that is what keeps an icon light and
// its colour easy to find.
//
// The pen puts what is straight on whole pixels: a line's outer edge, the one
// away from the icon's middle, always lies on one, whatever the line's weight,
// so an outline is crisp where it is looked at.
//
// Squares run from 1 to 15 and round things to the grid's edges, which is what
// makes them look the same size. A mark keeps a unit clear of the ink round it,
// and that gap is left open: it is never painted, since the ground differs from
// button to button.

#include "icon_paint.h"

#include <initializer_list>

namespace whiteout::flakes::ui::icons {

enum class Tone : u8 {
    Ink,   ///< The subject.
    Quiet, ///< What stands round it.
    Mark,  ///< The part the command acts on: at most one to an icon, and its heaviest.
};

struct Pt {
    f32 x;
    f32 y;
};

/// A shape's points, written out in braces or worked out into an array. It only
/// refers to them, so it is a call's argument and nothing else.
struct Points {
    const Pt* at;
    i32 count;
    Points(std::initializer_list<Pt> p) : at(p.begin()), count(static_cast<i32>(p.size())) {}
    template <usize N>
    Points(const Pt (&p)[N]) : at(p), count(static_cast<i32>(N)) {}
};

/// Widths, in units: an ink's line, and a mark's.
constexpr f32 kLine = 1.4f;
constexpr f32 kBold = 2.4f;
/// How far an outline's corners are rounded, and a filled shape's.
constexpr f32 kCorner = 1.3f;
constexpr f32 kSoft = 0.7f;

class Pen {
public:
    Pen(ImDrawList* dl, ImVec2 centre, f32 size, const IconPaint& paint, IconRole role);

    // ---- Lines ----
    /// A line through @p points, which are its middle, its turns rounded by
    /// @p corner. It stops at the first point and the last.
    void Path(Points points, Tone tone, f32 corner = kSoft, f32 width = kLine);
    /// The same, closed.
    void Loop(Points points, Tone tone, f32 corner = kSoft, f32 width = kLine);
    /// A rectangle's outline, by its outer edges.
    void Frame(f32 x0, f32 y0, f32 x1, f32 y1, Tone tone, f32 corner = kCorner, f32 width = kLine);
    void Ring(f32 x, f32 y, f32 radius, Tone tone, f32 width = kLine);
    /// From @p from to @p to, in degrees clockwise from the right, on an ellipse
    /// of two radii.
    void Arc(f32 x, f32 y, f32 rx, f32 ry, f32 from, f32 to, Tone tone, f32 width = kLine);
    /// A curve through @p points, off the pixel grid.
    void Curve(Points points, Tone tone, f32 width = kLine);

    // ---- Filled ----
    /// A shape of straight sides, convex or not, its corners rounded by @p corner.
    void Fill(Points points, Tone tone, f32 corner = kSoft);
    void Box(f32 x0, f32 y0, f32 x1, f32 y1, Tone tone, f32 corner = kSoft);
    void Dot(f32 x, f32 y, f32 radius, Tone tone);
    void Oval(f32 x, f32 y, f32 rx, f32 ry, Tone tone);
    /// A four-pointed star, its sides curving in.
    void Spark(f32 x, f32 y, f32 radius, Tone tone);

    // ---- The shared parts ----
    /// An open arrowhead with its point at @p tip, pointing along @p dx, @p dy.
    void Head(Pt tip, f32 dx, f32 dy, Tone tone, f32 reach = 3.0f, f32 width = kLine);
    /// A filled one, for a mark.
    void Wedge(Pt tip, f32 dx, f32 dy, Tone tone, f32 width = 6.4f, f32 length = 3.8f);
    /// A line from @p from with a head at @p to.
    void Arrow(Pt from, Pt to, Tone tone, f32 reach = 3.0f, f32 width = kLine);
    /// A bone from @p a to @p b, two knuckles at each end.
    void Bone(Pt a, Pt b, Tone tone, f32 knuckle = 1.4f);
    /// The outline of a rod with round ends, by its axis and its outer radius.
    void Capsule(Pt a, Pt b, f32 radius, Tone tone, f32 width = kLine);
    void Plus(f32 x, f32 y, Tone tone, f32 reach = 3.0f);
    /// The dashed square that stands for a selection.
    void Marquee(Tone tone);
    /// A small mouse pointer with its point at @p tip, for a corner of the icon.
    void Cursor(Pt tip);

private:
    f32 Weight(f32 units) const;
    ImVec2 Free(Pt p) const;
    ImVec2 OnLine(Pt p, f32 weight) const;
    ImVector<ImVec2> OnGrid(Points points, f32 weight, bool closed) const;
    void Stroke(ImVector<ImVec2>& points, Tone tone, f32 weight, bool closed);
    void FillShape(ImVector<ImVec2>& points, Tone tone);
    ImU32 Of(Tone tone) const {
        return colours_[static_cast<usize>(tone)];
    }

    ImDrawList* dl_;
    ImVec2 centre_;
    f32 unit_; ///< Pixels to a unit.
    ImU32 colours_[3];
};

} // namespace whiteout::flakes::ui::icons
