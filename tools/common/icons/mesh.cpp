// The Mesh workspace's glyphs. Drawn for DrawIcon (draw_icon.cpp) on the grid in
// glyphs.h; its arrow is the Physics and space glyphs' too.

#include "glyphs.h"

#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::ui::glyphs {

// ---- The Mesh workspace's levels and tools (EDIT_MODE_MODELLING_DESIGN.md §5.1) ----

namespace {

/// A faint unit quad, its corners at @p p: the surface the level's glyph
/// picks out a part of.
void FaintQuad(ImDrawList* dl, const ImVec2 (&p)[4], ImU32 col, f32 th) {
    dl->AddQuad(p[0], p[1], p[2], p[3], Fade(col, 0.45f), th * 0.8f);
}

/// An arrowhead at @p tip, pointing along @p dir (not normalised).
void Head(ImDrawList* dl, ImVec2 tip, ImVec2 dir, f32 size, ImU32 col) {
    const f32 len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    if (len <= 0.0f)
        return;
    const ImVec2 d(dir.x / len, dir.y / len);
    const ImVec2 n(-d.y, d.x);
    dl->AddTriangleFilled(tip, ImVec2(tip.x - d.x * size + n.x * size * 0.6f, tip.y - d.y * size + n.y * size * 0.6f),
                          ImVec2(tip.x - d.x * size - n.x * size * 0.6f, tip.y - d.y * size - n.y * size * 0.6f), col);
}

} // namespace

/// A line from @p a to @p b with a head at @p b.
void Arrow(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 th, f32 head, ImU32 col) {
    dl->AddLine(a, b, col, th);
    Head(dl, b, ImVec2(b.x - a.x, b.y - a.y), head, col);
}

void DrawModellingGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 dot = th * 1.5f;
    const f32 head = th * 3.0f;
    const ImVec2 q[4] = {ImVec2(c.x - r * 0.8f, c.y - r * 0.8f), ImVec2(c.x + r * 0.8f, c.y - r * 0.8f),
                         ImVec2(c.x + r * 0.8f, c.y + r * 0.8f), ImVec2(c.x - r * 0.8f, c.y + r * 0.8f)};
    switch (icon) {
    // ---- The levels: the same quad, the part a level picks drawn solid ----
    case Icon::MeshLevel:
        dl->AddQuadFilled(q[0], q[1], q[2], q[3], Fade(col, 0.35f));
        dl->AddQuad(q[0], q[1], q[2], q[3], col, th);
        dl->AddLine(q[0], q[2], Fade(col, 0.6f), th * 0.8f);
        break;
    case Icon::Vertex:
        FaintQuad(dl, q, col, th);
        for (i32 k = 1; k < 4; ++k)
            dl->AddCircleFilled(q[k], dot * 0.8f, Fade(col, 0.6f));
        dl->AddCircleFilled(q[0], dot * 1.9f, col);
        break;
    case Icon::Edge:
        FaintQuad(dl, q, col, th);
        dl->AddLine(q[0], q[1], col, th * 2.2f);
        dl->AddCircleFilled(q[0], dot, col);
        dl->AddCircleFilled(q[1], dot, col);
        break;
    case Icon::Border: {
        // An open surface: its outer loop solid, an inner edge faint.
        dl->AddLine(ImVec2(c.x, q[0].y), ImVec2(c.x, q[3].y), Fade(col, 0.45f), th * 0.8f);
        dl->AddLine(q[0], q[1], col, th * 1.8f);
        dl->AddLine(q[1], q[2], col, th * 1.8f);
        dl->AddLine(q[3], q[0], col, th * 1.8f);
        // The open side, dashed.
        for (i32 k = 0; k < 4; ++k) {
            const f32 x0 = q[3].x + (q[2].x - q[3].x) * (k / 4.0f);
            dl->AddLine(ImVec2(x0, q[3].y), ImVec2(x0 + (q[2].x - q[3].x) * 0.14f, q[3].y), col, th * 1.8f);
        }
        break;
    }
    case Icon::Polygon: {
        const ImVec2 mid0(c.x, q[0].y), mid3(c.x, q[3].y);
        dl->AddQuadFilled(q[0], mid0, mid3, q[3], col);
        dl->AddQuad(mid0, q[1], q[2], mid3, Fade(col, 0.45f), th * 0.8f);
        break;
    }
    // ---- The polygon tools ----
    case Icon::Extrude: {
        // A face lifted off its footprint, walls between, an arrow up.
        const f32 lift = r * 0.7f;
        const ImVec2 f[4] = {ImVec2(c.x - r * 0.85f, c.y + r * 0.35f), ImVec2(c.x + r * 0.25f, c.y + r * 0.35f),
                             ImVec2(c.x + r * 0.85f, c.y + r * 0.85f), ImVec2(c.x - r * 0.25f, c.y + r * 0.85f)};
        const ImVec2 t[4] = {ImVec2(f[0].x, f[0].y - lift), ImVec2(f[1].x, f[1].y - lift),
                             ImVec2(f[2].x, f[2].y - lift), ImVec2(f[3].x, f[3].y - lift)};
        dl->AddQuad(f[0], f[1], f[2], f[3], Fade(col, 0.45f), th * 0.8f);
        for (i32 k = 0; k < 4; ++k)
            dl->AddLine(f[k], t[k], Fade(col, 0.7f), th * 0.8f);
        dl->AddQuadFilled(t[0], t[1], t[2], t[3], col);
        Arrow(dl, ImVec2(c.x + r * 0.9f, c.y - r * 0.1f), ImVec2(c.x + r * 0.9f, c.y - r * 1.0f), th, head, col);
        break;
    }
    case Icon::Inset: {
        const ImVec2 in[4] = {ImVec2(c.x - r * 0.38f, c.y - r * 0.38f), ImVec2(c.x + r * 0.38f, c.y - r * 0.38f),
                              ImVec2(c.x + r * 0.38f, c.y + r * 0.38f), ImVec2(c.x - r * 0.38f, c.y + r * 0.38f)};
        dl->AddQuad(q[0], q[1], q[2], q[3], col, th);
        dl->AddQuadFilled(in[0], in[1], in[2], in[3], col);
        for (i32 k = 0; k < 4; ++k)
            dl->AddLine(q[k], in[k], Fade(col, 0.6f), th * 0.8f);
        break;
    }
    case Icon::Hinge: {
        // A flap swung up from its hinge: the footprint faint, the hinge edge
        // solid, the flap standing off it.
        const ImVec2 hA(c.x - r * 0.85f, c.y + r * 0.55f), hB(c.x + r * 0.3f, c.y + r * 0.55f);
        const ImVec2 fB(c.x + r * 0.9f, c.y + r * 0.95f), fA(c.x - r * 0.25f, c.y + r * 0.95f);
        dl->AddQuad(hA, hB, fB, fA, Fade(col, 0.4f), th * 0.8f);
        const f32 lift = r * 1.15f;
        const ImVec2 tB(fB.x - r * 0.3f, fB.y - lift), tA(fA.x - r * 0.3f, fA.y - lift);
        dl->AddQuadFilled(hA, hB, tB, tA, Fade(col, 0.85f));
        dl->AddLine(hA, hB, col, th * 2.0f);
        break;
    }
    case Icon::Chamfer: {
        // A corner cut away, the cut solid.
        const ImVec2 cutA(c.x + r * 0.15f, q[0].y), cutB(q[1].x, c.y - r * 0.15f);
        const ImVec2 shape[5] = {q[0], cutA, cutB, q[2], q[3]};
        dl->AddPolyline(shape, 5, Fade(col, 0.6f), ImDrawFlags_Closed, th);
        dl->AddLine(cutA, cutB, col, th * 2.2f);
        break;
    }
    case Icon::Collapse: {
        const ImVec2 from[3] = {ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x + r, c.y - r * 0.6f),
                                ImVec2(c.x, c.y + r)};
        for (const ImVec2& p : from) {
            dl->AddCircleFilled(p, dot, Fade(col, 0.7f));
            const ImVec2 to(c.x + (p.x - c.x) * 0.35f, c.y + (p.y - c.y) * 0.35f);
            Arrow(dl, ImVec2(c.x + (p.x - c.x) * 0.8f, c.y + (p.y - c.y) * 0.8f), to, th * 0.9f, head * 0.8f, col);
        }
        dl->AddCircleFilled(c, dot * 1.6f, col);
        break;
    }
    case Icon::TargetWeld: {
        const ImVec2 from(c.x - r * 0.85f, c.y + r * 0.55f), to(c.x + r * 0.55f, c.y - r * 0.45f);
        dl->AddCircleFilled(from, dot * 1.3f, col);
        dl->AddCircle(to, r * 0.42f, col, 0, th);
        dl->AddCircleFilled(to, dot, col);
        Arrow(dl, ImVec2(from.x + r * 0.2f, from.y - r * 0.15f), ImVec2(to.x - r * 0.45f, to.y + r * 0.3f), th,
              head, col);
        break;
    }
    case Icon::Weld: {
        // Two points drawn into one, a threshold ring round them.
        dl->AddCircle(c, r * 0.9f, Fade(col, 0.5f), 0, th * 0.8f);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.45f, c.y), dot, Fade(col, 0.7f));
        dl->AddCircleFilled(ImVec2(c.x + r * 0.45f, c.y), dot, Fade(col, 0.7f));
        Head(dl, ImVec2(c.x - r * 0.12f, c.y), ImVec2(1.0f, 0.0f), head * 0.8f, col);
        Head(dl, ImVec2(c.x + r * 0.12f, c.y), ImVec2(-1.0f, 0.0f), head * 0.8f, col);
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.5f), dot * 1.3f, col);
        break;
    }
    case Icon::Remove: {
        // An edge dissolved: the quad's diagonal dashed away, and a minus.
        FaintQuad(dl, q, col, th);
        for (i32 k = 0; k < 4; ++k) {
            const f32 a = k / 4.0f, b = a + 0.14f;
            dl->AddLine(ImVec2(q[0].x + (q[2].x - q[0].x) * a, q[0].y + (q[2].y - q[0].y) * a),
                        ImVec2(q[0].x + (q[2].x - q[0].x) * b, q[0].y + (q[2].y - q[0].y) * b), col, th * 1.4f);
        }
        dl->AddLine(ImVec2(c.x + r * 0.25f, c.y - r * 0.45f), ImVec2(c.x + r * 0.85f, c.y - r * 0.45f), col,
                    th * 1.6f);
        break;
    }
    case Icon::Cap: {
        // A rim, and the lid across it.
        dl->AddEllipse(ImVec2(c.x, c.y + r * 0.35f), ImVec2(r * 0.9f, r * 0.4f), Fade(col, 0.6f), 0.0f, 0, th);
        dl->AddEllipseFilled(ImVec2(c.x, c.y - r * 0.35f), ImVec2(r * 0.9f, r * 0.4f), col);
        Arrow(dl, ImVec2(c.x, c.y - r * 0.05f), ImVec2(c.x, c.y + r * 0.35f), th, head * 0.8f, Fade(col, 0.8f));
        break;
    }
    case Icon::Flip: {
        // A face and its normal, turned round.
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.2f), ImVec2(c.x + r, c.y + r * 0.2f), col, th * 1.6f);
        Arrow(dl, ImVec2(c.x - r * 0.35f, c.y + r * 0.2f), ImVec2(c.x - r * 0.35f, c.y - r * 0.8f), th, head,
              Fade(col, 0.5f));
        Arrow(dl, ImVec2(c.x + r * 0.35f, c.y + r * 0.2f), ImVec2(c.x + r * 0.35f, c.y + r * 0.95f), th, head, col);
        break;
    }
    case Icon::Turn: {
        // A quad whose diagonal swings to the other one.
        FaintQuad(dl, q, col, th);
        dl->AddLine(q[1], q[3], Fade(col, 0.5f), th);
        dl->AddLine(q[0], q[2], col, th * 1.8f);
        dl->PathArcTo(c, r * 0.5f, -2.4f, -0.9f, 10);
        dl->PathStroke(col, ImDrawFlags_None, th);
        Head(dl, ImVec2(c.x + std::cos(-0.9f) * r * 0.5f, c.y + std::sin(-0.9f) * r * 0.5f), ImVec2(0.8f, 0.6f),
             head * 0.8f, col);
        break;
    }
    case Icon::ToQuads: {
        // Two triangles on the left, a quad on the right, an arrow between.
        const f32 y0 = c.y - r * 0.55f, y1 = c.y + r * 0.55f;
        dl->AddTriangle(ImVec2(c.x - r, y1), ImVec2(c.x - r * 0.3f, y1), ImVec2(c.x - r * 0.3f, y0), Fade(col, 0.7f), th);
        dl->AddTriangle(ImVec2(c.x - r, y1), ImVec2(c.x - r * 0.3f, y0), ImVec2(c.x - r, y0), Fade(col, 0.7f), th);
        Arrow(dl, ImVec2(c.x - r * 0.15f, c.y), ImVec2(c.x + r * 0.2f, c.y), th, head * 0.7f, col);
        dl->AddRect(ImVec2(c.x + r * 0.35f, y0), ImVec2(c.x + r, y1), col, 0.0f, 0, th * 1.4f);
        break;
    }
    case Icon::ToPolygons: {
        // A fan of triangles on the left, one polygon on the right.
        const f32 y0 = c.y - r * 0.6f, y1 = c.y + r * 0.6f;
        const ImVec2 hub(c.x - r * 0.65f, y1);
        dl->AddLine(hub, ImVec2(c.x - r, y0), Fade(col, 0.7f), th);
        dl->AddLine(hub, ImVec2(c.x - r * 0.5f, y0), Fade(col, 0.7f), th);
        dl->AddLine(hub, ImVec2(c.x - r * 0.3f, y1 - r * 0.4f), Fade(col, 0.7f), th);
        dl->AddLine(ImVec2(c.x - r, y0), ImVec2(c.x - r * 0.5f, y0), Fade(col, 0.7f), th);
        Arrow(dl, ImVec2(c.x - r * 0.2f, c.y), ImVec2(c.x + r * 0.15f, c.y), th, head * 0.7f, col);
        const ImVec2 poly[5] = {ImVec2(c.x + r * 0.62f, y0), ImVec2(c.x + r, c.y - r * 0.15f),
                                ImVec2(c.x + r * 0.85f, y1), ImVec2(c.x + r * 0.4f, y1),
                                ImVec2(c.x + r * 0.28f, c.y - r * 0.15f)};
        dl->AddPolyline(poly, 5, col, ImDrawFlags_Closed, th * 1.4f);
        break;
    }
    case Icon::Triangulate: {
        // A polygon cut into the triangles it is drawn as.
        const ImVec2 poly[5] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y - r * 0.25f), ImVec2(c.x + r * 0.62f, c.y + r),
                                ImVec2(c.x - r * 0.62f, c.y + r), ImVec2(c.x - r, c.y - r * 0.25f)};
        dl->AddPolyline(poly, 5, col, ImDrawFlags_Closed, th * 1.3f);
        dl->AddLine(poly[0], poly[2], Fade(col, 0.7f), th);
        dl->AddLine(poly[0], poly[3], Fade(col, 0.7f), th);
        break;
    }
    case Icon::Retopology: {
        // A round outline, and a grid of quads inside it bowed to its curve.
        dl->AddCircle(c, r, col, 24, th * 1.3f);
        for (const f32 side : {-1.0f, 1.0f}) {
            dl->PathArcTo(ImVec2(c.x - side * r * 1.6f, c.y), r * 1.25f, side > 0 ? -0.66f : 2.48f,
                          side > 0 ? 0.66f : 3.80f, 10);
            dl->PathStroke(Fade(col, 0.75f), ImDrawFlags_None, th);
            dl->PathArcTo(ImVec2(c.x, c.y - side * r * 1.6f), r * 1.25f, side > 0 ? 0.91f : 4.05f,
                          side > 0 ? 2.23f : 5.37f, 10);
            dl->PathStroke(Fade(col, 0.75f), ImDrawFlags_None, th);
        }
        break;
    }
    // ---- The edge tools ----
    case Icon::Hard: {
        // Two planes meeting at a crease, the crease solid and sharp.
        const ImVec2 ridge[3] = {ImVec2(c.x - r, c.y + r * 0.55f), ImVec2(c.x, c.y - r * 0.6f),
                                 ImVec2(c.x + r, c.y + r * 0.55f)};
        dl->AddPolyline(ridge, 3, col, ImDrawFlags_None, th * 1.4f);
        dl->AddCircleFilled(ridge[1], dot * 1.2f, col);
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.85f), ImVec2(c.x + r, c.y + r * 0.85f), Fade(col, 0.4f), th * 0.8f);
        break;
    }
    case Icon::Soft: {
        dl->PathLineTo(ImVec2(c.x - r, c.y + r * 0.55f));
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.35f, c.y - r * 0.9f), ImVec2(c.x + r * 0.35f, c.y - r * 0.9f),
                                   ImVec2(c.x + r, c.y + r * 0.55f), 16);
        dl->PathStroke(col, ImDrawFlags_None, th * 1.4f);
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.85f), ImVec2(c.x + r, c.y + r * 0.85f), Fade(col, 0.4f), th * 0.8f);
        break;
    }
    case Icon::Connect: {
        // Two edges, and the new one joining them.
        dl->AddLine(ImVec2(c.x - r * 0.75f, c.y - r), ImVec2(c.x - r * 0.75f, c.y + r), Fade(col, 0.7f), th * 1.3f);
        dl->AddLine(ImVec2(c.x + r * 0.75f, c.y - r), ImVec2(c.x + r * 0.75f, c.y + r), Fade(col, 0.7f), th * 1.3f);
        dl->AddLine(ImVec2(c.x - r * 0.75f, c.y), ImVec2(c.x + r * 0.75f, c.y), col, th * 1.8f);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.75f, c.y), dot, col);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.75f, c.y), dot, col);
        break;
    }
    case Icon::LoopCut: {
        // A strip of quads, a dashed loop across all of them.
        dl->AddRect(ImVec2(c.x - r, c.y - r * 0.55f), ImVec2(c.x + r, c.y + r * 0.55f), Fade(col, 0.6f), 0.0f, 0, th);
        dl->AddLine(ImVec2(c.x - r * 0.33f, c.y - r * 0.55f), ImVec2(c.x - r * 0.33f, c.y + r * 0.55f), Fade(col, 0.6f), th * 0.8f);
        dl->AddLine(ImVec2(c.x + r * 0.33f, c.y - r * 0.55f), ImVec2(c.x + r * 0.33f, c.y + r * 0.55f), Fade(col, 0.6f), th * 0.8f);
        for (i32 k = 0; k < 5; ++k) {
            const f32 x0 = c.x - r + (2.0f * r) * (k / 5.0f);
            dl->AddLine(ImVec2(x0, c.y), ImVec2(x0 + r * 0.24f, c.y), col, th * 1.6f);
        }
        break;
    }
    case Icon::InsertVertex: {
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.35f), ImVec2(c.x + r, c.y + r * 0.35f), Fade(col, 0.7f), th * 1.3f);
        dl->AddCircleFilled(ImVec2(c.x, c.y + r * 0.35f), dot * 1.7f, col);
        dl->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x, c.y - r * 0.3f), col, th * 1.3f);
        dl->AddLine(ImVec2(c.x - r * 0.35f, c.y - r * 0.65f), ImVec2(c.x + r * 0.35f, c.y - r * 0.65f), col, th * 1.3f);
        break;
    }
    case Icon::Cut: {
        // A zigzag stroke across a quad.
        FaintQuad(dl, q, col, th);
        const ImVec2 zig[4] = {ImVec2(q[0].x, c.y - r * 0.2f), ImVec2(c.x - r * 0.25f, c.y + r * 0.35f),
                               ImVec2(c.x + r * 0.25f, c.y - r * 0.35f), ImVec2(q[1].x, c.y + r * 0.2f)};
        dl->AddPolyline(zig, 4, col, ImDrawFlags_None, th * 1.6f);
        for (const ImVec2& p : zig)
            dl->AddCircleFilled(p, dot, col);
        break;
    }
    case Icon::Slice: {
        // A dashed plane across a box.
        dl->AddRect(ImVec2(c.x - r * 0.75f, c.y - r * 0.75f), ImVec2(c.x + r * 0.75f, c.y + r * 0.75f), Fade(col, 0.6f),
                    0.0f, 0, th);
        for (i32 k = 0; k < 5; ++k) {
            const f32 a = k / 5.0f;
            const ImVec2 p0(c.x - r + 2.0f * r * a, c.y + r * 0.6f - 1.2f * r * a);
            const ImVec2 p1(p0.x + r * 0.25f, p0.y - r * 0.15f);
            dl->AddLine(p0, p1, col, th * 1.6f);
        }
        break;
    }
    case Icon::EdgeSlide: {
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.45f), ImVec2(c.x + r, c.y + r * 0.45f), Fade(col, 0.5f), th);
        dl->AddLine(ImVec2(c.x - r * 0.35f, c.y - r * 0.45f), ImVec2(c.x - r * 0.35f, c.y + r * 0.45f), col, th * 1.8f);
        Arrow(dl, ImVec2(c.x - r * 0.2f, c.y - r * 0.6f), ImVec2(c.x + r * 0.85f, c.y - r * 0.6f), th, head, col);
        break;
    }
    // ---- The border tools ----
    case Icon::Bridge: {
        // Two separate pieces, and the walls joining them.
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x - r * 0.55f, c.y + r * 0.6f), col);
        dl->AddRectFilled(ImVec2(c.x + r * 0.55f, c.y - r * 0.6f), ImVec2(c.x + r, c.y + r * 0.6f), col);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y - r * 0.6f), ImVec2(c.x + r * 0.55f, c.y - r * 0.6f), Fade(col, 0.7f), th);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y + r * 0.6f), ImVec2(c.x + r * 0.55f, c.y + r * 0.6f), Fade(col, 0.7f), th);
        dl->AddLine(ImVec2(c.x, c.y - r * 0.6f), ImVec2(c.x, c.y + r * 0.6f), Fade(col, 0.5f), th * 0.8f);
        break;
    }
    case Icon::CreatePolygon: {
        const ImVec2 poly[4] = {ImVec2(c.x - r, c.y + r * 0.7f), ImVec2(c.x - r * 0.6f, c.y - r * 0.7f),
                                ImVec2(c.x + r * 0.35f, c.y - r * 0.4f), ImVec2(c.x + r * 0.15f, c.y + r * 0.8f)};
        dl->AddConvexPolyFilled(poly, 4, Fade(col, 0.35f));
        dl->AddPolyline(poly, 4, col, ImDrawFlags_Closed, th);
        for (const ImVec2& p : poly)
            dl->AddCircleFilled(p, dot, col);
        dl->AddLine(ImVec2(c.x + r * 0.7f, c.y - r), ImVec2(c.x + r * 0.7f, c.y - r * 0.3f), col, th * 1.3f);
        dl->AddLine(ImVec2(c.x + r * 0.35f, c.y - r * 0.65f), ImVec2(c.x + r * 1.05f, c.y - r * 0.65f), col, th * 1.3f);
        break;
    }
    // ---- Parts and the rest ----
    case Icon::Detach: {
        // A piece pulled off the surface.
        dl->AddQuad(ImVec2(c.x - r, c.y - r * 0.2f), ImVec2(c.x, c.y - r * 0.2f), ImVec2(c.x, c.y + r),
                    ImVec2(c.x - r, c.y + r), Fade(col, 0.5f), th);
        dl->AddRectFilled(ImVec2(c.x + r * 0.15f, c.y - r), ImVec2(c.x + r, c.y - r * 0.15f), col);
        Arrow(dl, ImVec2(c.x - r * 0.3f, c.y + r * 0.2f), ImVec2(c.x + r * 0.05f, c.y - r * 0.15f), th, head * 0.8f, col);
        break;
    }
    case Icon::Symmetrize: {
        // A solid half, its mirror drawn from it across the axis.
        for (i32 k = 0; k < 4; ++k) {
            const f32 y0 = c.y - r + (2.0f * r) * (k / 4.0f);
            dl->AddLine(ImVec2(c.x, y0), ImVec2(c.x, y0 + r * 0.28f), Fade(col, 0.7f), th);
        }
        const ImVec2 left[3] = {ImVec2(c.x - r * 0.15f, c.y - r * 0.7f), ImVec2(c.x - r, c.y + r * 0.1f),
                                ImVec2(c.x - r * 0.15f, c.y + r * 0.7f)};
        dl->AddConvexPolyFilled(left, 3, col);
        const ImVec2 right[3] = {ImVec2(c.x + r * 0.15f, c.y - r * 0.7f), ImVec2(c.x + r, c.y + r * 0.1f),
                                 ImVec2(c.x + r * 0.15f, c.y + r * 0.7f)};
        dl->AddPolyline(right, 3, col, ImDrawFlags_Closed, th * 1.2f);
        break;
    }
    case Icon::Primitive: {
        // A box and a ball: something new to add.
        dl->AddRect(ImVec2(c.x - r, c.y - r * 0.1f), ImVec2(c.x - r * 0.1f, c.y + r * 0.8f), col, 0.0f, 0, th * 1.2f);
        dl->AddCircle(ImVec2(c.x + r * 0.45f, c.y - r * 0.35f), r * 0.5f, col, 0, th * 1.2f);
        dl->AddEllipse(ImVec2(c.x + r * 0.45f, c.y - r * 0.35f), ImVec2(r * 0.5f, r * 0.17f), Fade(col, 0.5f), 0.0f, 0,
                       th * 0.8f);
        break;
    }
    case Icon::SnapVertex: {
        // A point, and the crosshair it snaps into.
        dl->AddCircle(ImVec2(c.x + r * 0.2f, c.y - r * 0.2f), r * 0.55f, col, 0, th);
        dl->AddLine(ImVec2(c.x + r * 0.2f, c.y - r * 0.95f), ImVec2(c.x + r * 0.2f, c.y + r * 0.55f), Fade(col, 0.6f), th * 0.8f);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y - r * 0.2f), ImVec2(c.x + r * 0.95f, c.y - r * 0.2f), Fade(col, 0.6f), th * 0.8f);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.2f, c.y - r * 0.2f), dot * 1.3f, col);
        Arrow(dl, ImVec2(c.x - r, c.y + r), ImVec2(c.x - r * 0.25f, c.y + r * 0.25f), th, head * 0.8f, col);
        break;
    }
    case Icon::PreserveUvs: {
        // The texture's checker, pinned under a moved point.
        const f32 h = r * 0.45f;
        for (i32 y = 0; y < 2; ++y)
            for (i32 x = 0; x < 2; ++x) {
                const ImVec2 lo(c.x - r * 0.9f + x * h * 2.0f, c.y - r * 0.9f + y * h * 2.0f);
                const ImVec2 hi(lo.x + h * 2.0f, lo.y + h * 2.0f);
                if ((x + y) % 2 == 0)
                    dl->AddRectFilled(lo, hi, Fade(col, 0.55f));
                else
                    dl->AddRect(lo, hi, Fade(col, 0.55f), 0.0f, 0, th * 0.8f);
            }
        dl->AddCircleFilled(c, dot * 1.6f, col);
        break;
    }
    case Icon::MakePlanar: {
        // Points pressed down onto one line.
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.55f), ImVec2(c.x + r, c.y + r * 0.55f), col, th * 1.4f);
        const f32 xs[3] = {c.x - r * 0.6f, c.x, c.x + r * 0.6f};
        const f32 ys[3] = {c.y - r * 0.55f, c.y - r * 0.9f, c.y - r * 0.35f};
        for (i32 k = 0; k < 3; ++k) {
            dl->AddCircleFilled(ImVec2(xs[k], ys[k]), dot, Fade(col, 0.7f));
            Arrow(dl, ImVec2(xs[k], ys[k] + r * 0.18f), ImVec2(xs[k], c.y + r * 0.4f), th * 0.9f, head * 0.7f, col);
        }
        break;
    }
    case Icon::Lattice: {
        // A 3x3 lattice of points, its top-right corner pulled out and the two
        // edges into it bent after it.
        const f32 step = r * 0.8f;
        ImVec2 p[3][3];
        for (i32 y = 0; y < 3; ++y)
            for (i32 x = 0; x < 3; ++x)
                p[y][x] = ImVec2(c.x - step + step * static_cast<f32>(x), c.y - step + step * static_cast<f32>(y));
        p[0][2] = ImVec2(c.x + r * 1.05f, c.y - r * 1.05f);
        p[0][1].y -= r * 0.12f;
        p[1][2].x += r * 0.12f;
        for (i32 y = 0; y < 3; ++y)
            for (i32 x = 0; x < 3; ++x) {
                if (x < 2)
                    dl->AddLine(p[y][x], p[y][x + 1], Fade(col, 0.6f), th * 0.9f);
                if (y < 2)
                    dl->AddLine(p[y][x], p[y + 1][x], Fade(col, 0.6f), th * 0.9f);
            }
        for (i32 y = 0; y < 3; ++y)
            for (i32 x = 0; x < 3; ++x)
                dl->AddRectFilled(ImVec2(p[y][x].x - dot, p[y][x].y - dot), ImVec2(p[y][x].x + dot, p[y][x].y + dot),
                                  (x == 2 && y == 0) ? col : Fade(col, 0.8f));
        dl->AddRect(ImVec2(p[0][2].x - dot * 1.8f, p[0][2].y - dot * 1.8f),
                    ImVec2(p[0][2].x + dot * 1.8f, p[0][2].y + dot * 1.8f), col, 0.0f, 0, th);
        break;
    }
    case Icon::Mirror: {
        // Two solid halves facing each other across the axis, and the arrow
        // that carries one onto the other over it.
        for (i32 k = 0; k < 4; ++k) {
            const f32 y0 = c.y - r * 0.55f + (1.55f * r) * (k / 4.0f);
            dl->AddLine(ImVec2(c.x, y0), ImVec2(c.x, y0 + r * 0.22f), Fade(col, 0.7f), th);
        }
        const ImVec2 left[3] = {ImVec2(c.x - r * 0.15f, c.y - r * 0.3f), ImVec2(c.x - r, c.y + r * 0.95f),
                                ImVec2(c.x - r * 0.15f, c.y + r * 0.95f)};
        dl->AddConvexPolyFilled(left, 3, col);
        const ImVec2 right[3] = {ImVec2(c.x + r * 0.15f, c.y - r * 0.3f), ImVec2(c.x + r * 0.15f, c.y + r * 0.95f),
                                 ImVec2(c.x + r, c.y + r * 0.95f)};
        dl->AddConvexPolyFilled(right, 3, Fade(col, 0.55f));
        dl->PathArcTo(ImVec2(c.x, c.y - r * 0.35f), r * 0.6f, 3.14159265f * 1.15f, 3.14159265f * 1.85f, 12);
        dl->PathStroke(col, 0, th);
        const ImVec2 tip(c.x + r * 0.6f * std::cos(3.14159265f * 1.85f),
                         c.y - r * 0.35f + r * 0.6f * std::sin(3.14159265f * 1.85f));
        Arrow(dl, ImVec2(tip.x - r * 0.12f, tip.y - r * 0.08f), tip, th, head * 0.7f, col);
        break;
    }
    // ---- Boolean: two rings, A on the left and B on the right ----
    case Icon::BooleanUnion:
    case Icon::BooleanIntersect:
    case Icon::BooleanSubtract: {
        const f32 R = r * 0.62f;
        const ImVec2 a(c.x - r * 0.32f, c.y);
        const ImVec2 b(c.x + r * 0.32f, c.y);
        // Where the rings cross, as an angle on each: cos = 0.32 / 0.62.
        const f32 t = std::acos(0.32f / 0.62f);
        constexpr f32 kPi = 3.14159265f;
        if (icon == Icon::BooleanUnion) {
            dl->AddCircleFilled(a, R, Fade(col, 0.85f), 24);
            dl->AddCircleFilled(b, R, Fade(col, 0.85f), 24);
        } else if (icon == Icon::BooleanIntersect) {
            dl->PathArcTo(a, R, -t, t, 12);
            dl->PathArcTo(b, R, kPi - t, kPi + t, 12);
            dl->PathFillConvex(col);
        } else {
            // A from the lower crossing round its far side to the upper, then
            // B's near side back down: A with B bitten out.
            dl->PathArcTo(a, R, t, 2.0f * kPi - t, 24);
            dl->PathArcTo(b, R, kPi + t, kPi - t, 12);
            dl->PathFillConcave(col);
        }
        dl->AddCircle(a, R, Fade(col, 0.7f), 24, th);
        dl->AddCircle(b, R, Fade(col, 0.7f), 24, th);
        break;
    }
    // ---- Physics ----
    case Icon::Capsule: {
        const ImVec2 a(c.x - r * 0.55f, c.y + r * 0.55f);
        const ImVec2 b(c.x + r * 0.55f, c.y - r * 0.55f);
        const ImU32 fill = Fade(col, 0.45f);
        dl->AddLine(a, b, fill, r * 0.76f);
        dl->AddCircleFilled(a, r * 0.38f, fill);
        dl->AddCircleFilled(b, r * 0.38f, fill);
        dl->AddLine(a, b, col, th);
        dl->AddCircleFilled(a, dot, col);
        dl->AddCircleFilled(b, dot, col);
        break;
    }
    case Icon::Cloth: {
        const f32 top = c.y - r * 0.8f;
        dl->AddLine(ImVec2(c.x - r, top), ImVec2(c.x + r, top), col, th * 1.4f);
        for (const f32 x : {-0.75f, 0.0f, 0.75f})
            dl->AddCircleFilled(ImVec2(c.x + r * x, top), dot, col);
        // The sides fall straight; the hem blows.
        dl->AddLine(ImVec2(c.x - r * 0.75f, top), ImVec2(c.x - r * 0.75f, c.y + r * 0.7f), col, th);
        dl->AddLine(ImVec2(c.x + r * 0.75f, top), ImVec2(c.x + r * 0.75f, c.y + r * 0.45f), col, th);
        dl->AddBezierCubic(ImVec2(c.x - r * 0.75f, c.y + r * 0.7f), ImVec2(c.x - r * 0.25f, c.y + r * 1.05f),
                           ImVec2(c.x + r * 0.25f, c.y + r * 0.2f), ImVec2(c.x + r * 0.75f, c.y + r * 0.45f), col, th);
        dl->AddLine(ImVec2(c.x, top), ImVec2(c.x, c.y + r * 0.6f), Fade(col, 0.5f), th * 0.8f);
        break;
    }
    case Icon::Pin: {
        dl->AddLine(ImVec2(c.x, c.y - r * 0.1f), ImVec2(c.x, c.y + r), col, th);
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.45f), r * 0.45f, col);
        dl->AddLine(ImVec2(c.x - r * 0.6f, c.y - r * 0.05f), ImVec2(c.x + r * 0.6f, c.y - r * 0.05f), col, th * 1.4f);
        break;
    }
    default:
        break;
    }
}

} // namespace whiteout::flakes::ui::glyphs
