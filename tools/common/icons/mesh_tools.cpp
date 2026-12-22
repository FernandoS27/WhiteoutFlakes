// The mesh tools' own glyphs, for the tools that borrowed a neighbour's until
// the panel drew every tool's glyph beside its name. Drawn for DrawIcon
// (draw_icon.cpp) on the grid in glyphs.h.

#include "glyphs.h"

#include <initializer_list>

namespace whiteout::flakes::ui::glyphs {

namespace {

/// A glyph's box: a point at (x, y) of it, in units of kUnit from the centre,
/// and the weights every one of them draws with.
struct Pen {
    ImDrawList* dl;
    ImVec2 c;
    f32 r;
    f32 th;
    ImU32 col;

    f32 Dot() const {
        return th * 1.5f;
    }
    ImVec2 At(f32 x, f32 y) const {
        return ImVec2(c.x + r * x, c.y + r * y);
    }
    ImU32 Faint(f32 alpha = 0.5f) const {
        return Fade(col, alpha);
    }
    void Line(ImVec2 a, ImVec2 b, f32 weight = 1.0f, f32 alpha = 1.0f) const {
        dl->AddLine(a, b, Fade(col, alpha), th * weight);
    }
    void Point(ImVec2 p, f32 weight = 1.0f, f32 alpha = 1.0f) const {
        dl->AddCircleFilled(p, Dot() * weight, Fade(col, alpha));
    }
    /// An arrow along the glyph's own weight.
    void Arrow(ImVec2 a, ImVec2 b, f32 weight = 1.0f, f32 alpha = 1.0f) const {
        glyphs::Arrow(dl, a, b, th * weight, th * 2.5f, Fade(col, alpha));
    }
    /// Three quads side by side: what a loop runs across.
    void Strip() const {
        dl->AddRect(At(-1.0f, -0.6f), At(1.0f, 0.6f), Faint(0.6f), 0.0f, ImDrawFlags_None, th);
    }
};

// ---- Selection ----

void ShortestPath(const Pen& p) {
    // The surface's edges faint, the way along them solid between its two ends.
    p.dl->AddRect(p.At(-0.8f, -0.8f), p.At(0.8f, 0.8f), p.Faint(0.35f), 0.0f, ImDrawFlags_None, p.th * 0.8f);
    const ImVec2 way[4] = {p.At(-0.8f, 0.8f), p.At(0.0f, 0.8f), p.At(0.0f, -0.8f), p.At(0.8f, -0.8f)};
    p.dl->AddPolyline(way, 4, p.col, ImDrawFlags_None, p.th * 1.1f);
    p.Point(way[0], 1.05f);
    p.Point(way[3], 1.05f);
}

void PartialLoop(const Pen& p) {
    // A loop faint all round, the part between its two ends solid.
    p.dl->AddCircle(p.c, p.r * 0.85f, p.Faint(0.35f), 24, p.th * 0.8f);
    p.dl->PathArcTo(p.c, p.r * 0.85f, 0.75f * kPi, 1.75f * kPi, 16);
    p.dl->PathStroke(p.col, ImDrawFlags_None, p.th * 1.1f);
    p.Point(p.At(-0.6f, 0.6f), 1.05f);
    p.Point(p.At(0.6f, -0.6f), 1.05f);
}

// ---- Loops ----

void SwiftLoop(const Pen& p) {
    // The loop that follows the pointer, and the way it slides.
    p.dl->AddRect(p.At(-1.0f, -0.95f), p.At(1.0f, 0.15f), p.Faint(0.6f), 0.0f, ImDrawFlags_None, p.th * 0.8f);
    p.Line(p.At(0.0f, -0.95f), p.At(0.0f, 0.15f), 1.6f);
    p.Arrow(p.At(-0.8f, 0.7f), p.At(0.8f, 0.7f));
}

void DissolveLoop(const Pen& p) {
    // The loop dashed away, and a minus.
    p.dl->AddRect(p.At(-1.0f, -0.2f), p.At(1.0f, 0.95f), p.Faint(0.6f), 0.0f, ImDrawFlags_None, p.th * 0.8f);
    for (const f32 y : {-0.2f, 0.25f, 0.7f})
        p.Line(p.At(0.0f, y), p.At(0.0f, y + 0.25f), 1.3f);
    p.Line(p.At(-0.45f, -0.75f), p.At(0.45f, -0.75f), 1.3f);
}

void LoopSegment(const Pen& p) {
    // The segment a loop is cut into, solid between its two cuts.
    p.Strip();
    p.dl->AddRectFilled(p.At(-0.4f, -0.6f), p.At(0.4f, 0.6f), p.Faint(0.4f));
    p.Line(p.At(-0.4f, -0.9f), p.At(-0.4f, 0.9f), 1.6f);
    p.Line(p.At(0.4f, -0.9f), p.At(0.4f, 0.9f), 1.6f);
}

void Divide(const Pen& p) {
    // An edge, measured off into even parts.
    p.Line(p.At(-0.95f, 0.0f), p.At(0.95f, 0.0f), 0.9f, 0.6f);
    for (const f32 x : {-0.95f, 0.95f})
        p.Line(p.At(x, -0.4f), p.At(x, 0.4f), 0.9f, 0.6f);
    for (const f32 x : {-0.32f, 0.32f})
        p.Line(p.At(x, -0.8f), p.At(x, 0.8f), 1.2f);
}

// ---- Building ----

void Bevel(const Pen& p) {
    // From the side: a face raised and drawn in, its walls sloping down.
    const ImVec2 side[4] = {p.At(-1.0f, 0.75f), p.At(-0.45f, -0.55f), p.At(0.45f, -0.55f), p.At(1.0f, 0.75f)};
    p.dl->AddConvexPolyFilled(side, 4, p.Faint(0.3f));
    p.Line(side[0], side[1], 0.9f, 0.7f);
    p.Line(side[3], side[2], 0.9f, 0.7f);
    p.Line(side[0], side[3], 0.9f, 0.7f);
    p.Line(p.At(-0.55f, -0.6f), p.At(0.55f, -0.6f), 1.9f);
}

void ArrayCopies(const Pen& p) {
    // One piece, and the copies it steps off into.
    f32 alpha = 1.0f;
    for (const f32 x : {-1.0f, -0.28f, 0.44f}) {
        p.dl->AddRectFilled(p.At(x, -0.8f), p.At(x + 0.56f, -0.1f), p.Faint(alpha));
        alpha -= 0.32f;
    }
    p.Arrow(p.At(-0.95f, 0.6f), p.At(0.95f, 0.6f));
}

void Poke(const Pen& p) {
    // A face fanned from a point set in its middle.
    p.dl->AddRect(p.At(-0.85f, -0.85f), p.At(0.85f, 0.85f), p.col, 0.0f, ImDrawFlags_None, p.th);
    p.Line(p.At(-0.85f, -0.85f), p.At(0.85f, 0.85f), 0.9f, 0.6f);
    p.Line(p.At(0.85f, -0.85f), p.At(-0.85f, 0.85f), 0.9f, 0.6f);
    p.Point(p.c, 1.05f);
}

void GridFill(const Pen& p) {
    // The rim, and the quads it is filled with.
    p.dl->AddRectFilled(p.At(-0.9f, -0.9f), p.At(0.9f, 0.9f), p.Faint(0.3f));
    for (const f32 k : {-0.3f, 0.3f}) {
        p.Line(p.At(-0.9f, k), p.At(0.9f, k), 0.9f, 0.75f);
        p.Line(p.At(k, -0.9f), p.At(k, 0.9f), 0.9f, 0.75f);
    }
    p.dl->AddRect(p.At(-0.9f, -0.9f), p.At(0.9f, 0.9f), p.col, 0.0f, ImDrawFlags_None, p.th * 1.7f);
}

void Stitch(const Pen& p) {
    // Two edges, and the thread that draws them together.
    p.Line(p.At(-0.8f, -0.95f), p.At(-0.8f, 0.95f), 0.9f, 0.55f);
    p.Line(p.At(0.8f, -0.95f), p.At(0.8f, 0.95f), 0.9f, 0.55f);
    const ImVec2 thread[4] = {p.At(-0.8f, -0.75f), p.At(0.8f, -0.25f), p.At(-0.8f, 0.25f), p.At(0.8f, 0.75f)};
    p.dl->AddPolyline(thread, 4, p.col, ImDrawFlags_None, p.th * 1.1f);
}

void Solidify(const Pen& p) {
    // A surface bent once, and the thickness given to it.
    const ImVec2 outer[3] = {p.At(-1.0f, 0.3f), p.At(0.0f, -0.8f), p.At(1.0f, 0.3f)};
    const ImVec2 inner[3] = {p.At(-1.0f, 0.95f), p.At(0.0f, -0.15f), p.At(1.0f, 0.95f)};
    p.dl->AddQuadFilled(outer[0], outer[1], inner[1], inner[0], p.Faint(0.4f));
    p.dl->AddQuadFilled(outer[1], outer[2], inner[2], inner[1], p.Faint(0.4f));
    p.dl->AddPolyline(outer, 3, p.col, ImDrawFlags_None, p.th * 1.6f);
    p.dl->AddPolyline(inner, 3, p.Faint(0.8f), ImDrawFlags_None, p.th);
    p.Line(outer[0], inner[0], 1.0f, 0.8f);
    p.Line(outer[2], inner[2], 1.0f, 0.8f);
}

// ---- Merging ----

/// One end takes the other: @p to is the end that stays, -1 or 1 across.
void CollapseTo(const Pen& p, f32 to) {
    p.Point(p.At(to * 0.65f, 0.0f), 1.3f);
    p.dl->AddCircle(p.At(-to * 0.85f, 0.0f), p.r * 0.2f, p.Faint(0.7f), 0, p.th * 0.7f);
    p.Arrow(p.At(-to * 0.6f, 0.0f), p.At(to * 0.15f, 0.0f), 0.9f);
}

// ---- Triangulation ----

void EditTriangulation(const Pen& p) {
    // A polygon, and the diagonal drawn between two of its corners.
    const ImVec2 poly[5] = {p.At(0.0f, -1.0f), p.At(1.0f, -0.25f), p.At(0.62f, 0.95f), p.At(-0.62f, 0.95f),
                            p.At(-1.0f, -0.25f)};
    p.dl->AddPolyline(poly, 5, p.Faint(0.65f), ImDrawFlags_Closed, p.th);
    p.Line(poly[4], poly[2], 1.1f);
    p.Point(poly[4], 1.05f);
    p.Point(poly[2], 1.05f);
}

void Retriangulate(const Pen& p) {
    // A quad's diagonal, worked out again: the arrow runs round it.
    p.dl->AddRect(p.At(-0.45f, -0.45f), p.At(0.45f, 0.45f), p.col, 0.0f, ImDrawFlags_None, p.th);
    p.Line(p.At(-0.45f, 0.45f), p.At(0.45f, -0.45f), 1.1f);
    p.dl->PathArcTo(p.c, p.r * 0.98f, -0.35f * kPi, 1.2f * kPi, 24);
    p.dl->PathStroke(p.Faint(0.8f), ImDrawFlags_None, p.th);
    p.Arrow(p.At(0.72f, -0.67f), p.At(0.3f, -1.0f), 1.0f, 0.9f);
}

// ---- Shape tools ----

void Straighten(const Pen& p) {
    // A crooked run faint, and the line it is laid along.
    const ImVec2 crooked[4] = {p.At(-0.85f, 0.5f), p.At(-0.4f, -0.8f), p.At(0.25f, -0.15f), p.At(0.85f, 0.5f)};
    p.dl->AddPolyline(crooked, 4, p.Faint(0.45f), ImDrawFlags_None, p.th * 0.8f);
    p.Line(p.At(-0.85f, 0.5f), p.At(0.85f, 0.5f), 1.1f);
    p.Point(p.At(-0.85f, 0.5f), 0.95f);
    p.Point(p.At(0.85f, 0.5f), 0.95f);
}

void SpaceEvenly(const Pen& p) {
    // Points at even steps, and the span they share.
    for (const f32 x : {-0.8f, 0.0f, 0.8f})
        p.Point(p.At(x, -0.4f), 0.75f);
    p.Line(p.At(-0.95f, 0.5f), p.At(0.95f, 0.5f), 0.9f, 0.7f);
    p.Arrow(p.At(0.0f, 0.5f), p.At(-1.0f, 0.5f), 0.9f);
    p.Arrow(p.At(0.0f, 0.5f), p.At(1.0f, 0.5f), 0.9f);
}

void Circularize(const Pen& p) {
    // A square run faint, and the circle it is drawn out to.
    p.dl->AddRect(p.At(-0.55f, -0.55f), p.At(0.55f, 0.55f), p.Faint(0.5f), 0.0f, ImDrawFlags_None, p.th * 0.8f);
    p.dl->AddCircle(p.c, p.r * 0.98f, p.col, 28, p.th * 1.1f);
}

void Flow(const Pen& p) {
    // An edge loop bent to run with its neighbours.
    for (const f32 y : {-0.65f, 0.65f})
        p.dl->AddBezierCubic(p.At(-1.0f, y + 0.2f), p.At(-0.35f, y - 0.6f), p.At(0.35f, y + 0.6f),
                             p.At(1.0f, y - 0.2f), p.Faint(0.45f), p.th * 0.8f);
    p.dl->AddBezierCubic(p.At(-1.0f, 0.2f), p.At(-0.35f, -0.6f), p.At(0.35f, 0.6f), p.At(1.0f, -0.2f), p.col,
                         p.th * 1.3f);
}

void Conform(const Pen& p) {
    // A flat piece dropped onto another surface's curve.
    p.dl->AddBezierCubic(p.At(-1.0f, 1.0f), p.At(-0.5f, 0.3f), p.At(0.5f, 0.3f), p.At(1.0f, 1.0f), p.col,
                         p.th * 1.2f);
    p.Line(p.At(-0.85f, -0.9f), p.At(0.85f, -0.9f), 0.9f, 0.6f);
    for (const f32 x : {-0.45f, 0.45f})
        p.Arrow(p.At(x, -0.7f), p.At(x, 0.2f), 0.9f);
}

struct ToolGlyph {
    Icon icon;
    void (*draw)(const Pen& p);
};

constexpr ToolGlyph kToolGlyphs[] = {
    {Icon::ShortestPath, ShortestPath},
    {Icon::PartialLoop, PartialLoop},
    {Icon::SwiftLoop, SwiftLoop},
    {Icon::DissolveLoop, DissolveLoop},
    {Icon::LoopSegment, LoopSegment},
    {Icon::Divide, Divide},
    {Icon::Bevel, Bevel},
    {Icon::Array, ArrayCopies},
    {Icon::Poke, Poke},
    {Icon::GridFill, GridFill},
    {Icon::Stitch, Stitch},
    {Icon::CollapseFirst, [](const Pen& p) { CollapseTo(p, -1.0f); }},
    {Icon::CollapseLast, [](const Pen& p) { CollapseTo(p, 1.0f); }},
    {Icon::EditTriangulation, EditTriangulation},
    {Icon::Retriangulate, Retriangulate},
    {Icon::Straighten, Straighten},
    {Icon::SpaceEvenly, SpaceEvenly},
    {Icon::Circularize, Circularize},
    {Icon::Flow, Flow},
    {Icon::Conform, Conform},
    {Icon::Solidify, Solidify},
};

} // namespace

void DrawMeshToolGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    for (const ToolGlyph& glyph : kToolGlyphs)
        if (glyph.icon == icon)
            return glyph.draw(Pen{dl, c, s * kUnit, Stroke(s), col});
}

} // namespace whiteout::flakes::ui::glyphs
