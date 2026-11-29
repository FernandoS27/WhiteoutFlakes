// The general glyphs: the documents, the editor's, the Materials and Animations
// workspaces'. Drawn for DrawIcon (draw_icon.cpp) on the grid in glyphs.h.

#include "glyphs.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::ui::glyphs {

f32 Stroke(f32 s) {
    return std::max(1.2f, s * kStroke);
}

/// @p col at @p alpha of its own: what a glyph's secondary ink is drawn in, so
/// a shade reads as part of the same mark rather than as a second colour.
ImU32 Fade(ImU32 col, f32 alpha) {
    const u32 a = static_cast<u32>(static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) *
                                   std::clamp(alpha, 0.0f, 1.0f));
    return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

void DrawPage(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 w = s * 0.23f;
    const f32 h = s * kUnit;
    const f32 fold = s * 0.12f;
    const f32 th = Stroke(s);
    const ImVec2 p0(c.x - w, c.y - h);
    const ImVec2 p1(c.x + w, c.y + h);
    dl->PathLineTo(p0);
    dl->PathLineTo(ImVec2(p1.x - fold, p0.y));
    dl->PathLineTo(ImVec2(p1.x, p0.y + fold));
    dl->PathLineTo(p1);
    dl->PathLineTo(ImVec2(p0.x, p1.y));
    dl->PathStroke(col, ImDrawFlags_Closed, th);
    // The fold itself, and two rules standing in for the page's text.
    dl->AddLine(ImVec2(p1.x - fold, p0.y), ImVec2(p1.x, p0.y + fold), col, th);
    for (i32 i = 0; i < 2; ++i) {
        const f32 y = c.y + s * (0.02f + 0.11f * static_cast<f32>(i));
        dl->AddLine(ImVec2(p0.x + s * 0.07f, y), ImVec2(p1.x - s * 0.07f, y), col, th * 0.8f);
    }
}

/// The application's own mark: the snowflake off the window icon. Drawn rather
/// than sampled from resources/WhiteoutFlakes.png so it takes the theme's
/// colour, stays crisp at every DPI, and costs a host no texture.
void DrawSnowflake(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * kUnit;
    const f32 th = Stroke(s) * 0.7f;
    // Where the branches fork along an arm, and how long they are: six bare
    // spokes read as an asterisk, and it is the forks that make it ice.
    constexpr f32 kAt[2] = {0.46f, 0.78f};
    constexpr f32 kLen[2] = {0.36f, 0.22f};
    constexpr f32 kDiag = 0.70710678f; // 45 degrees off the arm, the way a dendrite grows
    for (i32 i = 0; i < 6; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi / 3.0f) + kPi * 0.5f;
        const ImVec2 d(std::cos(a), std::sin(a));
        const ImVec2 n(-d.y, d.x);
        dl->AddLine(c, ImVec2(c.x + d.x * r, c.y + d.y * r), col, th);
        for (i32 j = 0; j < 2; ++j) {
            const ImVec2 root(c.x + d.x * r * kAt[j], c.y + d.y * r * kAt[j]);
            const f32 len = r * kLen[j];
            const ImVec2 out(d.x * kDiag * len, d.y * kDiag * len);
            const ImVec2 side(n.x * kDiag * len, n.y * kDiag * len);
            dl->AddLine(root, ImVec2(root.x + out.x + side.x, root.y + out.y + side.y), col, th);
            dl->AddLine(root, ImVec2(root.x + out.x - side.x, root.y + out.y - side.y), col, th);
        }
    }
}

void DrawFolder(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Outlined rather than filled: solid, at this size, it carried half again
    // the weight of the strokes either side of it, which is most of what made
    // the row look uneven.
    const f32 w = s * kWide;
    const f32 th = Stroke(s);
    const f32 top = c.y - s * 0.25f; // the raised tab
    const f32 lip = c.y - s * 0.12f; // where the body's top edge runs
    const f32 bot = c.y + s * 0.25f;
    dl->PathLineTo(ImVec2(c.x - w, bot));
    dl->PathLineTo(ImVec2(c.x - w, top));
    dl->PathLineTo(ImVec2(c.x - w * 0.34f, top));
    dl->PathLineTo(ImVec2(c.x - w * 0.08f, lip));
    dl->PathLineTo(ImVec2(c.x + w, lip));
    dl->PathLineTo(ImVec2(c.x + w, bot));
    dl->PathStroke(col, ImDrawFlags_Closed, th);
}

void DrawFloppy(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * 0.27f;
    const f32 th = Stroke(s);
    dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, s * 0.05f, 0, th);
    // The shutter above, the label below: filled, so the disk reads on any
    // background without needing to know it.
    dl->AddRectFilled(ImVec2(c.x - r * 0.42f, c.y - r * 0.74f), ImVec2(c.x + r * 0.42f, c.y - r * 0.16f), col);
    dl->AddRectFilled(ImVec2(c.x - r * 0.58f, c.y + r * 0.12f), ImVec2(c.x + r * 0.58f, c.y + r * 0.72f), col);
}

/// An arrow leaving an open tray.
void DrawTray(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 w = s * 0.28f;
    const f32 th = Stroke(s);
    const f32 lip = c.y + s * 0.04f;
    const f32 base = c.y + s * 0.28f;
    dl->PathLineTo(ImVec2(c.x - w, lip));
    dl->PathLineTo(ImVec2(c.x - w, base));
    dl->PathLineTo(ImVec2(c.x + w, base));
    dl->PathLineTo(ImVec2(c.x + w, lip));
    dl->PathStroke(col, ImDrawFlags_None, th);

    const f32 tip = c.y - s * 0.28f;
    dl->AddLine(ImVec2(c.x, lip), ImVec2(c.x, tip), col, th);
    const f32 head = s * 0.11f;
    dl->AddTriangleFilled(ImVec2(c.x, tip), ImVec2(c.x - head, tip + head), ImVec2(c.x + head, tip + head), col);
}

void DrawFrames(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Two offset cards: a sequence of images, which is what an animation export
    // writes. It was a sprocketed film strip, and at a ribbon button's size the
    // sprockets closed up into a solid band — a glyph has to hold at the size it
    // is actually drawn, not at the size it is designed at.
    const f32 w = s * 0.23f;
    const f32 h = s * 0.20f;
    const f32 off = s * 0.09f;
    const f32 th = Stroke(s);
    // The card behind, as the two edges of it the front card leaves showing:
    // stroked shapes cannot occlude one another without knowing the background.
    dl->PathLineTo(ImVec2(c.x - w + off * 0.6f, c.y - h - off));
    dl->PathLineTo(ImVec2(c.x + w + off, c.y - h - off));
    dl->PathLineTo(ImVec2(c.x + w + off, c.y + h - off * 0.6f));
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->AddRect(ImVec2(c.x - w - off, c.y - h + off), ImVec2(c.x + w - off, c.y + h + off), col, s * 0.04f, 0, th);
}

void DrawGear(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * 0.20f;
    const f32 tooth = s * 0.10f;
    const f32 th = Stroke(s) * 1.15f;
    dl->AddCircle(c, r, col, 0, th);
    for (i32 i = 0; i < 8; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi * 0.25f);
        const ImVec2 d(std::cos(a), std::sin(a));
        dl->AddLine(ImVec2(c.x + d.x * r, c.y + d.y * r), ImVec2(c.x + d.x * (r + tooth), c.y + d.y * (r + tooth)),
                    col, th);
    }
}

void DrawStack(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // The cylinder every archive is drawn as. It was three platters seen
    // edge-on, which struck the same problem the film strip did: an outline a
    // third as thick as the platter it outlines fills the platter in.
    const f32 w = s * 0.24f;
    const f32 h = s * kUnit;
    const f32 lid = s * 0.09f; // half the height the end caps are seen at
    const f32 th = Stroke(s);
    const ImVec2 cap(w, lid);
    dl->AddEllipse(ImVec2(c.x, c.y - h + lid), cap, col, 0.0f, 0, th);
    dl->AddLine(ImVec2(c.x - w, c.y - h + lid), ImVec2(c.x - w, c.y + h - lid), col, th);
    dl->AddLine(ImVec2(c.x + w, c.y - h + lid), ImVec2(c.x + w, c.y + h - lid), col, th);
    // Only the near half of the lower cap is on a solid, and one band across the
    // middle is what makes it a stack of volumes rather than a tin.
    dl->PathEllipticalArcTo(ImVec2(c.x, c.y + h - lid), cap, 0.0f, 0.0f, kPi);
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->PathEllipticalArcTo(ImVec2(c.x, c.y), cap, 0.0f, 0.0f, kPi);
    dl->PathStroke(col, ImDrawFlags_None, th * 0.85f);
}

void DrawPerson(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Head and shoulders: the wardrobe controls act on who is wearing it, not
    // on a garment, and a bust is the one silhouette that reads at this size.
    dl->AddCircleFilled(ImVec2(c.x, c.y - s * 0.17f), s * 0.12f, col, 0);
    dl->PathArcTo(ImVec2(c.x, c.y + s * 0.29f), s * 0.28f, kPi, kPi * 2.0f);
    dl->PathFillConvex(col);
}

void DrawCube(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // An isometric box: the hexagon silhouette plus the three edges meeting at
    // the near corner, which is what makes it read as a solid rather than a tile.
    const f32 r = s * kUnit;
    const f32 th = Stroke(s);
    ImVec2 p[6];
    for (i32 i = 0; i < 6; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi / 3.0f) - kPi / 6.0f;
        p[i] = ImVec2(c.x + r * std::cos(a), c.y + r * std::sin(a));
    }
    for (i32 i = 0; i < 6; ++i)
        dl->PathLineTo(p[i]);
    dl->PathStroke(col, ImDrawFlags_Closed, th);
    for (i32 i = 0; i < 3; ++i)
        dl->AddLine(c, p[i * 2 + 1], col, th);
}

// The editor's. Same grid as the rest: ink inside kUnit along the long axis,
// kWide across it, one stroke weight.

/// A hierarchy: a parent over two children, joined by the org chart's bracket.
/// It was three joints on a diagonal, which read as a graph rather than a tree.
void DrawNodes(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * 0.10f;             // half a box's side
    const f32 kid = s * (kWide - 0.10f); // the children's centres, either side
    const f32 top = c.y - s * kUnit + r;
    const f32 bot = c.y + s * kUnit - r;
    const f32 corner = s * 0.03f;
    dl->AddRectFilled(ImVec2(c.x - r, top - r), ImVec2(c.x + r, top + r), col, corner);
    for (const f32 side : {-1.0f, 1.0f}) {
        const f32 x = c.x + side * kid;
        dl->AddRectFilled(ImVec2(x - r, bot - r), ImVec2(x + r, bot + r), col, corner);
    }
    dl->AddLine(ImVec2(c.x, top + r), ImVec2(c.x, c.y), col, th);
    dl->PathLineTo(ImVec2(c.x - kid, bot - r));
    dl->PathLineTo(ImVec2(c.x - kid, c.y));
    dl->PathLineTo(ImVec2(c.x + kid, c.y));
    dl->PathLineTo(ImVec2(c.x + kid, bot - r));
    dl->PathStroke(col, ImDrawFlags_None, th);
}

/// A hammer raised over an anvil: Edit Model, the forge the model goes into,
/// so the button that enters the editor stops wearing one workspace's glyph.
void DrawAnvil(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // The anvil in silhouette across the lower half: the horn tapering left off
    // the face, the waist, and the foot it stands on.
    const auto at = [&](f32 x, f32 y) { return ImVec2(c.x + s * x, c.y + s * y); };
    const ImVec2 anvil[] = {
        at(-kWide, 0.03f), at(0.30f, 0.03f), at(0.30f, 0.12f), at(0.17f, 0.12f), at(0.12f, 0.20f),
        at(0.24f, 0.30f),  at(-0.08f, 0.30f), at(0.03f, 0.20f), at(-0.02f, 0.12f), at(-0.12f, 0.12f),
        at(-0.22f, 0.09f),
    };
    dl->AddConcavePolyFilled(anvil, IM_ARRAYSIZE(anvil), col);

    // The hammer above it, mid-swing: the handle rising to the upper right, the
    // head square across it with its face turned down towards the anvil's.
    const f32 th = Stroke(s);
    const ImVec2 head = at(-0.08f, -0.15f);
    const ImVec2 grip = at(0.29f, -0.29f);
    ImVec2 d(grip.x - head.x, grip.y - head.y);
    const f32 len = std::sqrt(d.x * d.x + d.y * d.y);
    d = ImVec2(d.x / len, d.y / len);
    const ImVec2 n(-d.y, d.x);
    dl->AddLine(head, grip, col, th * 1.1f);
    const f32 hl = s * 0.13f; // along the head
    const f32 hw = s * 0.06f; // across it
    const ImVec2 quad[] = {
        ImVec2(head.x + n.x * hl + d.x * hw, head.y + n.y * hl + d.y * hw),
        ImVec2(head.x + n.x * hl - d.x * hw, head.y + n.y * hl - d.y * hw),
        ImVec2(head.x - n.x * hl - d.x * hw, head.y - n.y * hl - d.y * hw),
        ImVec2(head.x - n.x * hl + d.x * hw, head.y - n.y * hl + d.y * hw),
    };
    dl->AddQuadFilled(quad[0], quad[1], quad[2], quad[3], col);
}

void DrawMove(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Two axes in the plane and a third running down-left, which is how an
    // isometric third axis reads at this size.
    const f32 th = Stroke(s);
    const f32 len = s * kUnit;
    const ImVec2 dirs[3] = {ImVec2(1.0f, 0.0f), ImVec2(0.0f, -1.0f), ImVec2(-0.72f, 0.69f)};
    for (const ImVec2& d : dirs) {
        const ImVec2 tip(c.x + d.x * len, c.y + d.y * len);
        dl->AddLine(c, tip, col, th);
        const ImVec2 n(-d.y, d.x);
        const f32 hl = s * 0.11f;
        const f32 hw = s * 0.055f;
        dl->AddTriangleFilled(ImVec2(tip.x + d.x * hl, tip.y + d.y * hl),
                              ImVec2(tip.x + n.x * hw, tip.y + n.y * hw),
                              ImVec2(tip.x - n.x * hw, tip.y - n.y * hw), col);
    }
}

void DrawRotate(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // A ring seen at an angle with the axis through it: the rotate gizmo's own
    // silhouette, which is what the button turns on.
    const f32 th = Stroke(s);
    const f32 rx = s * kWide;
    const f32 ry = s * 0.15f;
    constexpr i32 kSteps = 28;
    for (i32 i = 0; i < kSteps; ++i) {
        const f32 a = static_cast<f32>(i) * (2.0f * kPi / kSteps);
        dl->PathLineTo(ImVec2(c.x + rx * std::cos(a), c.y + s * 0.11f + ry * std::sin(a)));
    }
    dl->PathStroke(col, ImDrawFlags_Closed, th * 0.9f);
    dl->AddLine(ImVec2(c.x, c.y + s * 0.17f), ImVec2(c.x, c.y - s * kUnit), col, th);
    const f32 hl = s * 0.10f;
    const f32 hw = s * 0.055f;
    const ImVec2 tip(c.x, c.y - s * kUnit);
    dl->AddTriangleFilled(ImVec2(tip.x, tip.y - hl), ImVec2(tip.x + hw, tip.y),
                          ImVec2(tip.x - hw, tip.y), col);
}

/// An arrow that turns back the way it came. @p mirrored is redo, which is the
/// same glyph about the vertical: the pair only reads as a pair if it is.
void DrawUndoArrow(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool mirrored) {
    const f32 th = Stroke(s);
    const f32 dir = mirrored ? -1.0f : 1.0f;
    const f32 r = s * kWide * 0.78f;
    const ImVec2 pivot(c.x, c.y + s * 0.10f);
    // The upper half of a circle, walked from the far side back to the tip, so
    // the head lands on the end the arrow is travelling to.
    constexpr i32 kSteps = 16;
    for (i32 i = 0; i <= kSteps; ++i) {
        const f32 a = kPi * (static_cast<f32>(i) / kSteps);
        dl->PathLineTo(ImVec2(pivot.x - dir * r * std::cos(a), pivot.y - r * std::sin(a)));
    }
    dl->PathStroke(col, ImDrawFlags_None, th);
    // Down the near side and into the head: an arrow with no tail is a crescent.
    const ImVec2 tip(pivot.x - dir * r, pivot.y);
    dl->AddLine(tip, ImVec2(tip.x, tip.y + s * 0.13f), col, th);
    const ImVec2 head(tip.x, tip.y + s * 0.13f);
    const f32 hw = s * 0.10f;
    dl->AddTriangleFilled(ImVec2(head.x, head.y + s * 0.10f), ImVec2(head.x - hw, head.y),
                          ImVec2(head.x + hw, head.y), col);
}

/// A bin: a lid and its handle over an open body that narrows to the floor,
/// with two ribs so it reads as a bin and not a cup.
void DrawBin(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 lid = c.y - s * 0.19f;
    const f32 top = c.y - s * 0.11f;
    const f32 bot = c.y + s * kUnit;
    const f32 grip = s * 0.08f;
    dl->AddLine(ImVec2(c.x - s * 0.27f, lid), ImVec2(c.x + s * 0.27f, lid), col, th);
    dl->PathLineTo(ImVec2(c.x - grip, lid));
    dl->PathLineTo(ImVec2(c.x - grip, c.y - s * kUnit));
    dl->PathLineTo(ImVec2(c.x + grip, c.y - s * kUnit));
    dl->PathLineTo(ImVec2(c.x + grip, lid));
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->PathLineTo(ImVec2(c.x - s * 0.21f, top));
    dl->PathLineTo(ImVec2(c.x - s * 0.16f, bot));
    dl->PathLineTo(ImVec2(c.x + s * 0.16f, bot));
    dl->PathLineTo(ImVec2(c.x + s * 0.21f, top));
    dl->PathStroke(col, ImDrawFlags_None, th);
    for (const f32 side : {-1.0f, 1.0f}) {
        const f32 x = c.x + side * s * 0.065f;
        dl->AddLine(ImVec2(x, top + s * 0.08f), ImVec2(x, bot - s * 0.07f), col, th * 0.8f);
    }
}

namespace {

/// One link of a chain: a stadium along @p dir (unit), @p half from its centre
/// to either end's centre, @p r round.
void StrokeLink(ImDrawList* dl, ImVec2 at, ImVec2 dir, f32 half, f32 r, ImU32 col, f32 th) {
    const f32 a = std::atan2(dir.y, dir.x);
    dl->PathArcTo(ImVec2(at.x + dir.x * half, at.y + dir.y * half), r, a - kPi * 0.5f, a + kPi * 0.5f);
    dl->PathArcTo(ImVec2(at.x - dir.x * half, at.y - dir.y * half), r, a + kPi * 0.5f, a + kPi * 1.5f);
    dl->PathStroke(col, ImDrawFlags_Closed, th);
}

} // namespace

/// Two links along the rising diagonal. Closed, they overlap and read as a
/// chain; @p broken pulls them apart over two sparks, which is what unlinking
/// looks like in every editor that has a chain for linking.
void DrawChain(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool broken) {
    const f32 th = Stroke(s);
    const ImVec2 dir(0.70710678f, -0.70710678f);
    const f32 apart = broken ? s * 0.20f : s * 0.12f;
    const f32 half = broken ? s * 0.06f : s * 0.09f;
    const f32 r = s * 0.085f;
    StrokeLink(dl, ImVec2(c.x - dir.x * apart, c.y - dir.y * apart), dir, half, r, col, th);
    StrokeLink(dl, ImVec2(c.x + dir.x * apart, c.y + dir.y * apart), dir, half, r, col, th);
    if (!broken)
        return;
    const ImVec2 n(-dir.y, dir.x);
    for (const f32 side : {-1.0f, 1.0f})
        dl->AddLine(ImVec2(c.x + n.x * side * s * 0.09f, c.y + n.y * side * s * 0.09f),
                    ImVec2(c.x + n.x * side * s * 0.20f, c.y + n.y * side * s * 0.20f), col, th * 0.8f);
}

/// A root row and two rows indented under it, joined by the tree's own elbow:
/// the node list, which is a tree drawn as rows.
void DrawTreeList(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 dot = s * 0.05f;
    const f32 rootX = c.x - s * 0.24f;
    const f32 childX = c.x - s * 0.06f;
    const f32 right = c.x + s * kWide;
    const f32 rows[3] = {c.y - s * 0.22f, c.y, c.y + s * 0.22f};
    dl->AddRectFilled(ImVec2(rootX - dot, rows[0] - dot), ImVec2(rootX + dot, rows[0] + dot), col);
    dl->AddLine(ImVec2(rootX + dot * 2.5f, rows[0]), ImVec2(right, rows[0]), col, th);
    dl->AddLine(ImVec2(rootX, rows[0] + dot), ImVec2(rootX, rows[2]), col, th * 0.8f);
    for (i32 i = 1; i < 3; ++i) {
        dl->AddLine(ImVec2(rootX, rows[i]), ImVec2(childX - dot * 1.5f, rows[i]), col, th * 0.8f);
        dl->AddRectFilled(ImVec2(childX - dot, rows[i] - dot), ImVec2(childX + dot, rows[i] + dot), col);
        dl->AddLine(ImVec2(childX + dot * 2.5f, rows[i]), ImVec2(right, rows[i]), col, th);
    }
}

// The Materials workspace's four.

/// A sample sphere: the outline and the highlight a light puts on its upper
/// left, which is what makes a disc read as a ball rather than a ring.
void DrawSampleSphere(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddCircle(c, r, col, 0, th);
    dl->PathArcTo(c, r * 0.62f, kPi * 1.08f, kPi * 1.42f);
    dl->PathStroke(col, ImDrawFlags_None, th * 1.4f);
}

/// A two-by-two checker: the frame and two of its four cells filled.
void DrawChecker(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 h = s * kUnit * 0.92f;
    dl->AddRect(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), col, 0.0f, 0, th);
    dl->AddRectFilled(ImVec2(c.x - h, c.y - h), c, col);
    dl->AddRectFilled(c, ImVec2(c.x + h, c.y + h), col);
}

/// Two pages, the second offset down and right: upright where Frames' cards
/// are landscape, so the two do not read as one glyph.
void DrawCopy(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 w = s * 0.15f;
    const f32 h = s * 0.21f;
    const f32 off = s * 0.085f;
    // The page behind, as the two edges the front one leaves showing.
    dl->PathLineTo(ImVec2(c.x - w - off, c.y + h - off));
    dl->PathLineTo(ImVec2(c.x - w - off, c.y - h - off));
    dl->PathLineTo(ImVec2(c.x + w - off, c.y - h - off));
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->AddRect(ImVec2(c.x - w + off, c.y - h + off), ImVec2(c.x + w + off, c.y + h + off), col,
                s * 0.03f, 0, th);
}

/// Delete's bin, smaller and to the left, with the sweep that empties
/// everything at once beside it.
void DrawPurge(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    DrawBin(dl, ImVec2(c.x - s * 0.07f, c.y + s * 0.02f), s * 0.86f, col);
    for (i32 i = 0; i < 3; ++i) {
        const f32 y = c.y - s * 0.06f + s * 0.11f * static_cast<f32>(i);
        const f32 x = c.x + s * (0.18f + 0.03f * static_cast<f32>(i));
        dl->AddLine(ImVec2(x, y), ImVec2(c.x + s * kWide, y), col, th * 0.85f);
    }
}

// The Animations workspace's.

/// A key: a filled diamond, half as wide as it is tall.
void FillKey(ImDrawList* dl, ImVec2 c, f32 halfW, f32 halfH, ImU32 col) {
    dl->AddQuadFilled(ImVec2(c.x, c.y - halfH), ImVec2(c.x + halfW, c.y), ImVec2(c.x, c.y + halfH),
                      ImVec2(c.x - halfW, c.y), col);
}

/// A figure in mid-stride: a model in motion, which is what the workspace makes.
/// It was a key on a timeline, which said how an animation is stored rather
/// than what one is.
void DrawRunner(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const auto at = [&](f32 x, f32 y) { return ImVec2(c.x + s * x, c.y + s * y); };
    // Limbs a little heavier than an outline, or the figure thins to wire; the
    // dots round its joints and ends, which a thick PathStroke leaves square.
    const f32 th = Stroke(s) * 1.25f;
    const auto limb = [&](std::initializer_list<ImVec2> joints) {
        for (const ImVec2& p : joints)
            dl->PathLineTo(p);
        dl->PathStroke(col, ImDrawFlags_None, th);
        for (const ImVec2& p : joints)
            dl->AddCircleFilled(p, th * 0.5f, col);
    };
    dl->AddCircleFilled(at(0.10f, -0.225f), s * 0.075f, col);
    const ImVec2 shoulder = at(0.035f, -0.09f);
    const ImVec2 hip = at(-0.035f, 0.05f);
    limb({at(0.045f, -0.11f), hip});
    limb({shoulder, at(0.13f, -0.03f), at(0.21f, -0.10f)});  // the arm swinging forward
    limb({shoulder, at(-0.07f, -0.06f), at(-0.15f, 0.01f)}); // and the one swinging back
    limb({hip, at(0.11f, 0.10f), at(0.09f, 0.26f)});         // the leg reaching forward
    limb({hip, at(-0.08f, 0.17f), at(-0.23f, 0.21f)});       // and the one pushing off
}

/// A small box in the corner of a larger one and the arrow that grows it: what
/// every editor's scale tool looks like.
void DrawScaleBoxes(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 lo(c.x - r, c.y - r);
    const ImVec2 hi(c.x + r, c.y + r);
    dl->AddRect(lo, hi, col, 0.0f, 0, th);
    const f32 small = s * 0.20f;
    dl->AddRectFilled(ImVec2(lo.x, hi.y - small), ImVec2(lo.x + small, hi.y), col);
    const ImVec2 from(lo.x + small + s * 0.05f, hi.y - small - s * 0.05f);
    const ImVec2 tip(hi.x - s * 0.07f, lo.y + s * 0.07f);
    dl->AddLine(from, tip, col, th);
    const f32 head = s * 0.11f;
    dl->AddTriangleFilled(tip, ImVec2(tip.x - head, tip.y), ImVec2(tip.x, tip.y + head), col);
}

/// A slow rise, a steep middle and a slow top, with a key and its handles on it.
void DrawCurve(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // A slow rise, a steep middle and a slow top: what a curve editor draws.
    const ImVec2 from(c.x - r, c.y + r * 0.8f);
    const ImVec2 to(c.x + r, c.y - r * 0.8f);
    dl->PathLineTo(from);
    dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.1f, from.y), ImVec2(c.x + r * 0.1f, to.y), to);
    dl->PathStroke(col, ImDrawFlags_None, th);
    // The key in the middle and its handles: a line through it, a dot at each end.
    const ImVec2 left(c.x - r * 0.55f, c.y + r * 0.55f);
    const ImVec2 right(c.x + r * 0.55f, c.y - r * 0.55f);
    dl->AddLine(left, right, col, th * 0.6f);
    dl->AddCircleFilled(left, th * 1.1f, col);
    dl->AddCircleFilled(right, th * 1.1f, col);
    dl->AddRectFilled(ImVec2(c.x - th * 1.4f, c.y - th * 1.4f), ImVec2(c.x + th * 1.4f, c.y + th * 1.4f), col);
}

/// Three clips one after another, each a row lower: the model's sequences,
/// which Warcraft III lays end to end on one timeline. Stepped, so it does not
/// read as Tracks' flush-left list.
void DrawSequences(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 w = s * kWide;
    const f32 half = s * 0.075f;
    // Where each clip ends, as a fraction of the width: unequal, as clips are,
    // or three equal blocks read as a staircase.
    constexpr f32 kEnds[4] = {0.0f, 0.42f, 0.74f, 1.0f};
    for (i32 i = 0; i < 3; ++i) {
        const f32 y = c.y + (static_cast<f32>(i) - 1.0f) * s * 0.215f;
        dl->AddRectFilled(ImVec2(c.x - w + 2.0f * w * kEnds[i], y - half),
                          ImVec2(c.x - w + 2.0f * w * kEnds[i + 1], y + half), col, half * 0.4f);
    }
}

/// Corner brackets round a solid box: a model and the bounds it is measured to,
/// framed the way a viewfinder frames what it measures.
void DrawMeshQuad(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 p[4] = {ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y - r),
                         ImVec2(c.x + r, c.y + r), ImVec2(c.x - r, c.y + r)};
    dl->AddQuad(p[0], p[1], p[2], p[3], col, th);
    dl->AddLine(p[0], p[2], col, th);
    dl->AddLine(p[1], p[3], col, th);
    for (const ImVec2& corner : p)
        dl->AddCircleFilled(corner, th * 1.7f, col);
}

} // namespace whiteout::flakes::ui::glyphs
