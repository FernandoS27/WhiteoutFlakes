// The Profiles workspace's glyphs. Drawn for DrawIcon (draw_icon.cpp) on the grid
// in glyphs.h.

#include "glyphs.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::ui::glyphs {

// ---- The Profiles workspace's ----

/// The layers glyph: a solid sheet over the edges of two more, which is one
/// geometry carrying several material sets and drawing one of them.
void DrawProfiles(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 hw = r;
    const f32 hh = r * 0.5f;
    for (i32 k = 2; k >= 1; --k) {
        const f32 y = c.y - r * 0.4f + r * 0.4f * static_cast<f32>(k);
        const ImVec2 edge[3] = {ImVec2(c.x - hw, y), ImVec2(c.x, y + hh), ImVec2(c.x + hw, y)};
        dl->AddPolyline(edge, 3, Fade(col, k == 2 ? 0.6f : 1.0f), ImDrawFlags_None, th);
    }
    const f32 y = c.y - r * 0.4f;
    dl->AddQuadFilled(ImVec2(c.x - hw, y), ImVec2(c.x, y - hh), ImVec2(c.x + hw, y), ImVec2(c.x, y + hh),
                      col);
}

void DrawAuto(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 a(c.x - r * 0.35f, c.y + r * 0.16f);
    const ImVec2 b(c.x + r * 0.25f, c.y + r * 0.16f);
    const f32 radius = r * 0.5f;
    dl->AddLine(ImVec2(a.x, a.y - radius), ImVec2(b.x, b.y - radius), col, th);
    dl->AddLine(ImVec2(a.x, a.y + radius), ImVec2(b.x, b.y + radius), col, th);
    dl->PathArcTo(a, radius, 1.5708f, 4.7124f, 12);
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->PathArcTo(b, radius, -1.5708f, 1.5708f, 12);
    dl->PathStroke(col, ImDrawFlags_None, th);
    // The spark: generated rather than painted.
    const ImVec2 spark(c.x + r * 0.62f, c.y - r * 0.6f);
    for (i32 k = 0; k < 4; ++k) {
        const f32 angle = 0.7854f * static_cast<f32>(k);
        const ImVec2 d(std::cos(angle) * r * 0.3f, std::sin(angle) * r * 0.3f);
        dl->AddLine(ImVec2(spark.x - d.x, spark.y - d.y), ImVec2(spark.x + d.x, spark.y + d.y), col,
                    th);
    }
}

void DrawMerge(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 small = r * 0.36f;
    const f32 big = r * 0.55f;
    const ImVec2 into(c.x + r - 2.0f * big, c.y);
    for (const f32 sy : {-1.0f, 1.0f}) {
        const ImVec2 mid(c.x - r + small, c.y + sy * (r - small));
        dl->AddRect(ImVec2(mid.x - small, mid.y - small), ImVec2(mid.x + small, mid.y + small), col,
                    0.0f, ImDrawFlags_None, th);
        dl->AddLine(ImVec2(mid.x + small, mid.y), into, col, th);
    }
    dl->AddRect(ImVec2(c.x + r - 2.0f * big, c.y - big), ImVec2(c.x + r, c.y + big), col, 0.0f,
                ImDrawFlags_None, th);
}

void DrawExtents(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 arm = s * 0.12f;
    for (const f32 sx : {-1.0f, 1.0f}) {
        for (const f32 sy : {-1.0f, 1.0f}) {
            dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * (r - arm)));
            dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * r));
            dl->PathLineTo(ImVec2(c.x + sx * (r - arm), c.y + sy * r));
            dl->PathStroke(col, ImDrawFlags_None, th);
        }
    }
    // The box's three faces, each pulled in toward its own middle: in one colour
    // the gaps between them are the only way to draw its edges.
    const f32 b = s * 0.21f;
    const f32 w = b * 0.866f;
    const ImVec2 top(c.x, c.y - b);
    const ImVec2 bottom(c.x, c.y + b);
    const ImVec2 upperLeft(c.x - w, c.y - b * 0.5f);
    const ImVec2 upperRight(c.x + w, c.y - b * 0.5f);
    const ImVec2 lowerLeft(c.x - w, c.y + b * 0.5f);
    const ImVec2 lowerRight(c.x + w, c.y + b * 0.5f);
    const auto face = [&](ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3) {
        const ImVec2 mid((p0.x + p1.x + p2.x + p3.x) * 0.25f, (p0.y + p1.y + p2.y + p3.y) * 0.25f);
        const auto in = [&](ImVec2 p) { return ImVec2(p.x + (mid.x - p.x) * 0.26f, p.y + (mid.y - p.y) * 0.26f); };
        dl->AddQuadFilled(in(p0), in(p1), in(p2), in(p3), col);
    };
    face(top, upperRight, c, upperLeft);
    face(c, upperRight, lowerRight, bottom);
    face(c, bottom, lowerLeft, upperLeft);
}

/// A frame with a handle on each corner and a knob on a stem over it: the box
/// a selection is moved, scaled and turned by.
void DrawTransformBox(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // Low in its square, so the knob has its room over the frame.
    const ImVec2 lo(c.x - r * 0.85f, c.y - r * 0.3f);
    const ImVec2 hi(c.x + r * 0.85f, c.y + r * 0.85f);
    dl->AddRect(lo, hi, col, 0.0f, ImDrawFlags_None, th);
    const f32 half = std::max(1.5f, s * 0.07f);
    for (const ImVec2 at : {lo, ImVec2(hi.x, lo.y), hi, ImVec2(lo.x, hi.y)})
        dl->AddRectFilled(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), col);
    const ImVec2 knob(c.x, c.y - r * 0.85f);
    dl->AddLine(ImVec2(c.x, lo.y), knob, col, th);
    dl->AddCircleFilled(knob, half * 1.25f, col, 12);
}

} // namespace whiteout::flakes::ui::glyphs
