// The Skin workspace's glyphs, and its ribbon's, panel's and wheel's. Drawn for
// DrawIcon (draw_icon.cpp) on the grid in glyphs.h.

#include "glyphs.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::ui::glyphs {

// ---- The Skin workspace's (EDIT_MODE_SKIN_DESIGN.md §2.3) ----

namespace {

/// A bone: two knuckles and the shaft between them, along `dir`.
void DrawBoneShape(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 knuckle, f32 th, ImU32 col) {
    dl->AddLine(a, b, col, th * 1.6f);
    dl->AddCircle(a, knuckle, col, 0, th);
    dl->AddCircle(b, knuckle, col, 0, th);
}

} // namespace

/// A bone inside the envelope of what it moves: the flesh round it, which is
/// what the workspace weights. Solid, as a cartoon bone is: the outlined
/// knuckles and the rungs it had ran together at rail size.
void DrawSkin(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * kUnit;
    const ImVec2 dir(0.70710678f, -0.70710678f);
    const ImVec2 n(-dir.y, dir.x);
    // One convex path: a line and two discs would darken where they overlap.
    const f32 a = std::atan2(dir.y, dir.x);
    const f32 half = r * 0.52f;
    dl->PathArcTo(ImVec2(c.x + dir.x * half, c.y + dir.y * half), r * 0.7f, a - kPi * 0.5f, a + kPi * 0.5f);
    dl->PathArcTo(ImVec2(c.x - dir.x * half, c.y - dir.y * half), r * 0.7f, a + kPi * 0.5f, a + kPi * 1.5f);
    dl->PathFillConvex(Fade(col, 0.2f));
    const f32 len = r * 0.66f;
    const f32 knob = r * 0.23f;
    dl->AddLine(ImVec2(c.x - dir.x * len, c.y - dir.y * len), ImVec2(c.x + dir.x * len, c.y + dir.y * len), col,
                r * 0.28f);
    for (const f32 end : {-1.0f, 1.0f})
        for (const f32 side : {-1.0f, 1.0f}) {
            const f32 out = len + knob * 0.15f;
            dl->AddCircleFilled(ImVec2(c.x + dir.x * end * out + n.x * side * knob * 0.95f,
                                       c.y + dir.y * end * out + n.y * side * knob * 0.95f),
                                knob, col);
        }
}

void DrawPaint(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // The brush: a handle and a flared head.
    dl->AddLine(ImVec2(c.x + r * 0.62f, c.y - r * 0.78f), ImVec2(c.x - r * 0.1f, c.y - r * 0.02f),
                col, th * 1.4f);
    const ImVec2 head[3] = {ImVec2(c.x - r * 0.12f, c.y - r * 0.18f),
                            ImVec2(c.x - r * 0.52f, c.y + r * 0.26f),
                            ImVec2(c.x + r * 0.06f, c.y + r * 0.14f)};
    dl->AddTriangle(head[0], head[1], head[2], col, th);
    // The gradient it lays down.
    for (i32 k = 0; k < 3; ++k) {
        const f32 t = static_cast<f32>(k) / 2.0f;
        dl->AddLine(ImVec2(c.x - r * 0.9f, c.y + r * (0.48f + 0.2f * t)),
                    ImVec2(c.x + r * 0.9f, c.y + r * (0.48f + 0.2f * t)), Fade(col, 1.0f - 0.3f * t),
                    th);
    }
}

void DrawEnvelope(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const auto capsule = [&](f32 half, f32 radius, ImU32 colour, bool dashed) {
        const ImVec2 a(c.x - half, c.y);
        const ImVec2 b(c.x + half, c.y);
        if (!dashed) {
            dl->AddLine(ImVec2(a.x, a.y - radius), ImVec2(b.x, b.y - radius), colour, th);
            dl->AddLine(ImVec2(a.x, a.y + radius), ImVec2(b.x, b.y + radius), colour, th);
        } else {
            for (i32 k = 0; k < 3; ++k) {
                const f32 t0 = static_cast<f32>(k) / 3.0f + 0.04f;
                const f32 t1 = static_cast<f32>(k + 1) / 3.0f - 0.04f;
                for (const f32 sy : {-1.0f, 1.0f}) {
                    dl->AddLine(ImVec2(a.x + (b.x - a.x) * t0, c.y + sy * radius),
                                ImVec2(a.x + (b.x - a.x) * t1, c.y + sy * radius), colour, th);
                }
            }
        }
        dl->PathArcTo(a, radius, 1.5708f, 4.7124f, 12);
        dl->PathStroke(colour, ImDrawFlags_None, th);
        dl->PathArcTo(b, radius, -1.5708f, 1.5708f, 12);
        dl->PathStroke(colour, ImDrawFlags_None, th);
    };
    capsule(r * 0.42f, r * 0.72f, col, false);
    capsule(r * 0.42f, r * 0.34f, Fade(col, 0.7f), true);
}

void DrawPose(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // A bent joint: two bones meeting at a knuckle, and the arc of the bend.
    const ImVec2 elbow(c.x + r * 0.2f, c.y + r * 0.28f);
    DrawBoneShape(dl, ImVec2(c.x - r * 0.8f, c.y + r * 0.62f), elbow, r * 0.18f, th, col);
    DrawBoneShape(dl, elbow, ImVec2(c.x + r * 0.62f, c.y - r * 0.68f), r * 0.18f, th, col);
    dl->PathArcTo(elbow, r * 0.52f, -1.9f, -0.35f, 12);
    dl->PathStroke(Fade(col, 0.75f), ImDrawFlags_None, th);
}

/// A figure standing in the pose the tool recovers: head, spine, arms level to
/// the sides, legs straight down. It is the shape of the word.
void DrawTPose(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddCircle(ImVec2(c.x, c.y - r * 0.66f), r * 0.24f, col, 0, th);
    dl->AddLine(ImVec2(c.x, c.y - r * 0.42f), ImVec2(c.x, c.y + r * 0.18f), col, th);
    // The arms: level, which is the whole point of a T.
    dl->AddLine(ImVec2(c.x - r * 0.84f, c.y - r * 0.18f), ImVec2(c.x + r * 0.84f, c.y - r * 0.18f),
                col, th);
    dl->AddLine(ImVec2(c.x, c.y + r * 0.18f), ImVec2(c.x - r * 0.42f, c.y + r * 0.88f), col, th);
    dl->AddLine(ImVec2(c.x, c.y + r * 0.18f), ImVec2(c.x + r * 0.42f, c.y + r * 0.88f), col, th);
}

/// Rigging: a joint lifted off its place, the bone above following it, the
/// bone below left where it was, faint, and an arrow from the old place.
void DrawRigging(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 parent(c.x - r * 0.82f, c.y + r * 0.62f);
    const ImVec2 was(c.x - r * 0.02f, c.y + r * 0.2f);
    const ImVec2 now(c.x + r * 0.04f, c.y - r * 0.62f);
    const ImVec2 child(c.x + r * 0.82f, c.y + r * 0.56f);
    DrawBoneShape(dl, was, child, r * 0.16f, th, Fade(col, 0.5f));
    DrawBoneShape(dl, parent, now, r * 0.18f, th, col);
    // The step the joint took, its head at the new place.
    const ImVec2 tip(now.x, now.y + r * 0.3f);
    dl->AddLine(ImVec2(was.x, was.y - r * 0.2f), tip, col, th);
    dl->AddTriangleFilled(ImVec2(tip.x - r * 0.14f, tip.y + r * 0.04f), ImVec2(tip.x + r * 0.14f, tip.y + r * 0.04f),
                          ImVec2(tip.x, tip.y - r * 0.12f), col);
}

void DrawRigid(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    DrawBoneShape(dl, ImVec2(c.x - r * 0.78f, c.y + r * 0.5f), ImVec2(c.x + r * 0.78f, c.y + r * 0.5f),
                  r * 0.18f, th, col);
    // The block the bone carries whole.
    dl->AddRectFilled(ImVec2(c.x - r * 0.5f, c.y - r * 0.72f), ImVec2(c.x + r * 0.5f, c.y - r * 0.02f),
                      col, r * 0.12f);
}

/// An eye: two arcs meeting at the corners, with a pupil — and, when @p shut,
/// the slash that every viewer draws over one it has turned off.
void DrawEye(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool shut) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 w = r * 0.78f;
    const f32 h = r * 0.46f;
    // Each lid is a quadratic arc from corner to corner; two of them make the
    // almond an eye reads as at any size.
    for (const f32 sign : {-1.0f, 1.0f}) {
        dl->PathLineTo(ImVec2(c.x - w, c.y));
        dl->PathBezierQuadraticCurveTo(ImVec2(c.x, c.y + sign * h * 2.0f), ImVec2(c.x + w, c.y),
                                       12);
        dl->PathStroke(col, ImDrawFlags_None, th);
    }
    dl->AddCircle(c, h * 0.62f, col, 12, th);
    if (shut)
        dl->AddLine(ImVec2(c.x - w * 0.9f, c.y + h * 1.1f), ImVec2(c.x + w * 0.9f, c.y - h * 1.1f),
                    col, th * 1.1f);
}

/// A padlock: a body and a closed shackle.
void DrawPadlock(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 w = r * 0.52f;
    const ImVec2 lo(c.x - w, c.y - r * 0.02f);
    const ImVec2 hi(c.x + w, c.y + r * 0.62f);
    dl->AddRect(lo, hi, col, r * 0.12f, ImDrawFlags_None, th);
    dl->AddCircleFilled(ImVec2(c.x, (lo.y + hi.y) * 0.5f), th * 1.1f, col, 8);
    dl->PathArcTo(ImVec2(c.x, lo.y), w * 0.62f, 3.1416f, 6.2832f, 14);
    dl->PathStroke(col, ImDrawFlags_None, th);
}

// ---- The Skin workspace's ribbon, panel and wheel (EDIT_MODE_SKIN_UX_DESIGN.md §3.6) ----
//
// Most of these sit on a frame-height square with no word beside them, so each
// is one idea drawn on the grid above: what a click picks, what a drag draws,
// what a command does to the weights. Dashed lines are "a selection", a bone is
// a bone, and a filled shape is the thing the command acts on.

namespace {

ImVec2 Lerp2(ImVec2 a, ImVec2 b, f32 t) {
    return ImVec2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
}

/// @p n dashes from @p a to @p b: how a selection's edge is drawn.
void DashLine(ImDrawList* dl, ImVec2 a, ImVec2 b, i32 n, ImU32 col, f32 th) {
    for (i32 k = 0; k < n; ++k) {
        const f32 t0 = (static_cast<f32>(k) + 0.18f) / static_cast<f32>(n);
        const f32 t1 = (static_cast<f32>(k) + 0.82f) / static_cast<f32>(n);
        dl->AddLine(Lerp2(a, b, t0), Lerp2(a, b, t1), col, th);
    }
}

void DashRect(ImDrawList* dl, ImVec2 lo, ImVec2 hi, ImU32 col, f32 th) {
    DashLine(dl, lo, ImVec2(hi.x, lo.y), 3, col, th);
    DashLine(dl, ImVec2(hi.x, lo.y), hi, 3, col, th);
    DashLine(dl, hi, ImVec2(lo.x, hi.y), 3, col, th);
    DashLine(dl, ImVec2(lo.x, hi.y), lo, 3, col, th);
}

/// A filled arrowhead with its tip at @p tip, pointing along the unit @p d.
void Head(ImDrawList* dl, ImVec2 tip, ImVec2 d, f32 len, f32 half, ImU32 col) {
    const ImVec2 n(-d.y, d.x);
    const ImVec2 back(tip.x - d.x * len, tip.y - d.y * len);
    dl->AddTriangleFilled(tip, ImVec2(back.x + n.x * half, back.y + n.y * half),
                          ImVec2(back.x - n.x * half, back.y - n.y * half), col);
}

/// A padlock whose shackle has swung open: the body, and the arc lifted clear
/// of it on one leg.
void DrawOpenPadlock(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 w = r * 0.52f;
    const ImVec2 lo(c.x - w, c.y - r * 0.02f);
    const ImVec2 hi(c.x + w, c.y + r * 0.62f);
    dl->AddRect(lo, hi, col, r * 0.12f, ImDrawFlags_None, th);
    dl->AddCircleFilled(ImVec2(c.x, (lo.y + hi.y) * 0.5f), th * 1.1f, col, 8);
    const ImVec2 hinge(c.x - w * 0.62f, lo.y);
    const ImVec2 centre(hinge.x + w * 0.62f, lo.y - r * 0.32f);
    dl->AddLine(hinge, ImVec2(hinge.x, centre.y), col, th);
    dl->PathArcTo(centre, w * 0.62f, 3.1416f, 6.2832f, 14);
    dl->PathStroke(col, ImDrawFlags_None, th);
}

/// A clipboard: the board, its clip, and two lines of what is on it.
void DrawClipboard(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddRect(ImVec2(c.x - r * 0.75f, c.y - r * 0.8f), ImVec2(c.x + r * 0.75f, c.y + r), col,
                r * 0.1f, ImDrawFlags_None, th);
    dl->AddRectFilled(ImVec2(c.x - r * 0.38f, c.y - r * 1.02f), ImVec2(c.x + r * 0.38f, c.y - r * 0.58f),
                      col, r * 0.08f);
    for (const f32 y : {-0.05f, 0.42f})
        dl->AddLine(ImVec2(c.x - r * 0.4f, c.y + r * y), ImVec2(c.x + r * 0.4f, c.y + r * y), col, th * 0.9f);
}

/// A bone lying across the glyph's lower left, leaving the upper right for the
/// sign that says what happens to it.
void DrawSignedBone(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool plus) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    DrawBoneShape(dl, ImVec2(c.x - r * 0.85f, c.y + r * 0.7f), ImVec2(c.x + r * 0.15f, c.y - r * 0.2f),
                  r * 0.2f, th, col);
    const ImVec2 sign(c.x + r * 0.62f, c.y - r * 0.62f);
    const f32 arm = r * 0.4f;
    dl->AddLine(ImVec2(sign.x - arm, sign.y), ImVec2(sign.x + arm, sign.y), col, th * 1.3f);
    if (plus)
        dl->AddLine(ImVec2(sign.x, sign.y - arm), ImVec2(sign.x, sign.y + arm), col, th * 1.3f);
}

/// The brush ring every brush mode wears, and what goes inside it.
void DrawBrushMode(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddCircle(c, r, col, 20, th);
    const f32 k = r * 0.5f;
    switch (icon) {
    case Icon::BrushAdd:
        dl->AddLine(ImVec2(c.x - k, c.y), ImVec2(c.x + k, c.y), col, th * 1.2f);
        dl->AddLine(ImVec2(c.x, c.y - k), ImVec2(c.x, c.y + k), col, th * 1.2f);
        break;
    case Icon::BrushSubtract:
        dl->AddLine(ImVec2(c.x - k, c.y), ImVec2(c.x + k, c.y), col, th * 1.2f);
        break;
    case Icon::BrushSet:
        for (const f32 y : {-0.36f, 0.36f})
            dl->AddLine(ImVec2(c.x - k, c.y + k * y), ImVec2(c.x + k, c.y + k * y), col, th * 1.1f);
        break;
    case Icon::BrushSmooth: {
        constexpr i32 kSteps = 12;
        for (i32 i = 0; i <= kSteps; ++i) {
            const f32 u = static_cast<f32>(i) / kSteps;
            dl->PathLineTo(ImVec2(c.x - k + u * 2.0f * k, c.y - k * 0.45f * std::sin(u * 2.0f * kPi)));
        }
        dl->PathStroke(col, ImDrawFlags_None, th * 1.1f);
        break;
    }
    case Icon::BrushSharpen: {
        const ImVec2 peak[3] = {ImVec2(c.x - k, c.y + k * 0.45f), ImVec2(c.x, c.y - k * 0.55f),
                                ImVec2(c.x + k, c.y + k * 0.45f)};
        dl->AddPolyline(peak, 3, col, ImDrawFlags_None, th * 1.1f);
        break;
    }
    default:
        break;
    }
}

/// A falloff's profile from the brush's centre (left, full strength) to its
/// edge (right, none), over the axis it falls to. Half a profile rather than
/// the whole bell: at button size a whole smooth bell and a whole tent are the
/// same triangle, while the half is an S, a slope and a step.
void DrawFalloff(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 base = c.y + r * 0.78f;
    const f32 top = c.y - r * 0.78f;
    dl->AddLine(ImVec2(c.x - r, base), ImVec2(c.x + r, base), Fade(col, 0.5f), th * 0.8f);
    dl->AddLine(ImVec2(c.x - r, top), ImVec2(c.x - r, base), Fade(col, 0.5f), th * 0.8f);
    if (icon == Icon::FalloffSmooth) {
        dl->PathLineTo(ImVec2(c.x - r, top));
        dl->PathBezierCubicCurveTo(ImVec2(c.x + r * 0.1f, top), ImVec2(c.x - r * 0.1f, base), ImVec2(c.x + r, base),
                                   16);
        dl->PathStroke(col, ImDrawFlags_None, th * 1.2f);
    } else if (icon == Icon::FalloffLinear) {
        dl->AddLine(ImVec2(c.x - r, top), ImVec2(c.x + r, base), col, th * 1.2f);
    } else {
        const ImVec2 step[3] = {ImVec2(c.x - r, top), ImVec2(c.x + r * 0.55f, top), ImVec2(c.x + r * 0.55f, base)};
        dl->AddPolyline(step, 3, col, ImDrawFlags_None, th * 1.2f);
    }
}

} // namespace

void DrawSkinGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 dot = th * 1.15f;
    switch (icon) {
    // ---- What a click picks ----
    case Icon::PickPoint: {
        const ImVec2 a(c.x - r, c.y + r * 0.72f), b(c.x + r, c.y + r * 0.72f), t(c.x, c.y - r * 0.55f);
        dl->AddTriangle(a, b, t, Fade(col, 0.7f), th);
        dl->AddCircleFilled(a, dot, col);
        dl->AddCircleFilled(b, dot, col);
        dl->AddCircleFilled(t, th * 2.3f, col);
        break;
    }
    case Icon::PickFace: {
        const f32 y0 = c.y + r * 0.62f;
        const f32 y1 = c.y - r * 0.62f;
        dl->AddTriangle(ImVec2(c.x - r * 1.05f, y0), ImVec2(c.x - r * 0.05f, y0), ImVec2(c.x - r * 0.55f, y1),
                        Fade(col, 0.7f), th);
        dl->AddTriangle(ImVec2(c.x + r * 0.05f, y0), ImVec2(c.x + r * 1.05f, y0), ImVec2(c.x + r * 0.55f, y1),
                        Fade(col, 0.7f), th);
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.5f, y1), ImVec2(c.x + r * 0.5f, y1), ImVec2(c.x, y0), col);
        break;
    }
    case Icon::PickIsland: {
        const ImVec2 solid[4] = {ImVec2(c.x - r, c.y - r * 0.45f), ImVec2(c.x - r * 0.2f, c.y - r * 0.8f),
                                 ImVec2(c.x - r * 0.1f, c.y + r * 0.35f), ImVec2(c.x - r * 0.85f, c.y + r * 0.72f)};
        dl->AddConvexPolyFilled(solid, 4, col);
        const ImVec2 other[4] = {ImVec2(c.x + r * 0.28f, c.y - r * 0.3f), ImVec2(c.x + r, c.y - r * 0.58f),
                                 ImVec2(c.x + r * 0.9f, c.y + r * 0.66f), ImVec2(c.x + r * 0.32f, c.y + r * 0.5f)};
        dl->AddPolyline(other, 4, Fade(col, 0.7f), ImDrawFlags_Closed, th);
        break;
    }
    case Icon::PickMesh:
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), Fade(col, 0.45f));
        DrawMeshQuad(dl, c, s, col);
        break;
    // ---- What a drag draws ----
    case Icon::RegionBox:
        DashRect(dl, ImVec2(c.x - r, c.y - r * 0.78f), ImVec2(c.x + r, c.y + r * 0.78f), col, th);
        break;
    case Icon::RegionLasso: {
        const ImVec2 o(c.x + r * 0.08f, c.y - r * 0.18f);
        constexpr i32 kSegments = 14;
        for (i32 k = 0; k < kSegments; k += 2) {
            const f32 a0 = 2.0f * kPi * static_cast<f32>(k) / kSegments;
            const f32 a1 = 2.0f * kPi * static_cast<f32>(k + 1) / kSegments;
            dl->AddLine(ImVec2(o.x + r * 0.95f * std::cos(a0), o.y + r * 0.6f * std::sin(a0)),
                        ImVec2(o.x + r * 0.95f * std::cos(a1), o.y + r * 0.6f * std::sin(a1)), col, th);
        }
        // The tail, where the drag began and ended.
        const ImVec2 from(o.x - r * 0.55f, o.y + r * 0.5f);
        dl->PathLineTo(from);
        dl->PathBezierQuadraticCurveTo(ImVec2(from.x - r * 0.1f, c.y + r * 0.95f),
                                       ImVec2(c.x - r * 0.95f, c.y + r * 0.9f), 8);
        dl->PathStroke(col, ImDrawFlags_None, th);
        break;
    }
    case Icon::RegionBrush:
        dl->AddCircle(c, r * 0.95f, col, 20, th);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.35f, c.y + r * 0.25f), dot, col);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.35f, c.y + r * 0.25f), dot, col);
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.35f), dot, col);
        break;
    case Icon::Visible:
        DrawEye(dl, c, s, col, /*shut=*/false);
        break;
    // ---- The selection's commands ----
    case Icon::SelectAll:
    case Icon::SelectNone:
    case Icon::SelectInvert: {
        const ImVec2 lo(c.x - r, c.y - r);
        const ImVec2 hi(c.x + r, c.y + r);
        DashRect(dl, lo, hi, col, th);
        if (icon == Icon::SelectAll) {
            for (const f32 x : {-0.45f, 0.0f, 0.45f})
                for (const f32 y : {-0.45f, 0.0f, 0.45f})
                    dl->AddCircleFilled(ImVec2(c.x + r * x, c.y + r * y), dot, col);
        } else if (icon == Icon::SelectInvert) {
            const f32 in = th * 1.8f;
            dl->AddTriangleFilled(ImVec2(hi.x - in, lo.y + in), ImVec2(hi.x - in, hi.y - in),
                                  ImVec2(lo.x + in, hi.y - in), col);
        }
        break;
    }
    case Icon::Grow:
    case Icon::Shrink: {
        dl->AddCircleFilled(c, r * 0.22f, col);
        const ImVec2 dirs[4] = {ImVec2(0, -1), ImVec2(1, 0), ImVec2(0, 1), ImVec2(-1, 0)};
        for (const ImVec2& d : dirs) {
            if (icon == Icon::Grow)
                Head(dl, ImVec2(c.x + d.x * r * 1.02f, c.y + d.y * r * 1.02f), d, r * 0.42f, r * 0.34f, col);
            else
                Head(dl, ImVec2(c.x + d.x * r * 0.5f, c.y + d.y * r * 0.5f), ImVec2(-d.x, -d.y), r * 0.42f,
                     r * 0.34f, col);
        }
        break;
    }
    case Icon::Islands:
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r * 0.75f), ImVec2(c.x - r * 0.12f, c.y + r * 0.2f), col,
                          r * 0.3f);
        dl->AddRectFilled(ImVec2(c.x + r * 0.08f, c.y - r * 0.12f), ImVec2(c.x + r, c.y + r * 0.82f), col,
                          r * 0.3f);
        break;
    case Icon::ByBone: {
        DrawBoneShape(dl, ImVec2(c.x - r * 0.8f, c.y + r * 0.42f), ImVec2(c.x + r * 0.8f, c.y - r * 0.42f),
                      r * 0.2f, th, col);
        const ImVec2 dots[4] = {ImVec2(c.x - r * 0.62f, c.y - r * 0.55f), ImVec2(c.x - r * 0.05f, c.y - r * 0.85f),
                                ImVec2(c.x + r * 0.05f, c.y + r * 0.85f), ImVec2(c.x + r * 0.62f, c.y + r * 0.55f)};
        for (const ImVec2& p : dots)
            dl->AddCircleFilled(p, dot, col);
        break;
    }
    case Icon::MirrorSelect: {
        DashLine(dl, ImVec2(c.x, c.y - r * 1.05f), ImVec2(c.x, c.y + r * 1.05f), 3, Fade(col, 0.7f), th * 0.9f);
        const ImVec2 dots[3] = {ImVec2(r * 0.55f, -r * 0.6f), ImVec2(r * 0.95f, r * 0.05f), ImVec2(r * 0.5f, r * 0.68f)};
        for (const ImVec2& d : dots) {
            dl->AddCircleFilled(ImVec2(c.x - d.x, c.y + d.y), dot, col);
            dl->AddCircle(ImVec2(c.x + d.x, c.y + d.y), dot, col, 10, th * 0.7f);
        }
        break;
    }
    case Icon::Sets: {
        dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r), ImVec2(c.x + r * 0.8f, c.y + r), col, r * 0.1f,
                    ImDrawFlags_None, th);
        // The bookmark hangs from the top edge, notched at its foot.
        const f32 x0 = c.x + r * 0.05f;
        const f32 x1 = c.x + r * 0.55f;
        const f32 mid = (x0 + x1) * 0.5f;
        const f32 top = c.y - r;
        dl->AddQuadFilled(ImVec2(x0, top), ImVec2(mid, top), ImVec2(mid, c.y - r * 0.05f),
                          ImVec2(x0, c.y + r * 0.22f), col);
        dl->AddQuadFilled(ImVec2(mid, top), ImVec2(x1, top), ImVec2(x1, c.y + r * 0.22f),
                          ImVec2(mid, c.y - r * 0.05f), col);
        for (const f32 y : {0.45f, 0.72f})
            dl->AddLine(ImVec2(c.x - r * 0.5f, c.y + r * y), ImVec2(c.x + r * 0.5f, c.y + r * y), col, th * 0.8f);
        break;
    }
    // ---- The weight commands ----
    case Icon::Smooth: {
        const f32 lo = c.y + r * 0.62f;
        const f32 hi = c.y - r * 0.62f;
        const ImVec2 step[4] = {ImVec2(c.x - r, lo), ImVec2(c.x, lo), ImVec2(c.x, hi), ImVec2(c.x + r, hi)};
        dl->AddPolyline(step, 4, Fade(col, 0.35f), ImDrawFlags_None, th);
        dl->PathLineTo(ImVec2(c.x - r, lo));
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.05f, lo), ImVec2(c.x + r * 0.05f, hi), ImVec2(c.x + r, hi), 16);
        dl->PathStroke(col, ImDrawFlags_None, th * 1.2f);
        break;
    }
    case Icon::RemoveBone:
        DrawSignedBone(dl, c, s, col, /*plus=*/false);
        break;
    case Icon::NewPart:
        DrawSignedBone(dl, c, s, col, /*plus=*/true);
        break;
    case Icon::ReplaceBone: {
        // The bone that gives its weight up, faint, over the one that takes
        // it, and the arrow round the right-hand side from one to the other.
        DrawBoneShape(dl, ImVec2(c.x - r, c.y - r * 0.62f), ImVec2(c.x + r * 0.2f, c.y - r * 0.62f), r * 0.17f, th,
                      Fade(col, 0.55f));
        DrawBoneShape(dl, ImVec2(c.x - r, c.y + r * 0.62f), ImVec2(c.x + r * 0.2f, c.y + r * 0.62f), r * 0.17f, th,
                      col);
        dl->PathArcTo(ImVec2(c.x + r * 0.55f, c.y), r * 0.5f, -0.5f * kPi, 0.35f * kPi, 10);
        dl->PathStroke(col, ImDrawFlags_None, th);
        const ImVec2 end(c.x + r * 0.55f + r * 0.5f * std::cos(0.35f * kPi),
                         c.y + r * 0.5f * std::sin(0.35f * kPi));
        Head(dl, ImVec2(end.x - r * 0.2f, end.y + r * 0.18f), ImVec2(-0.75f, 0.66f), r * 0.4f, r * 0.28f, col);
        break;
    }
    case Icon::MirrorWeights:
    case Icon::Symmetry: {
        DashLine(dl, ImVec2(c.x, c.y - r * 1.05f), ImVec2(c.x, c.y + r * 1.05f), 3, Fade(col, 0.7f), th * 0.9f);
        const f32 in = r * 0.22f;
        if (icon == Icon::MirrorWeights) {
            dl->AddTriangleFilled(ImVec2(c.x - in, c.y - r), ImVec2(c.x - in, c.y + r), ImVec2(c.x - r, c.y + r), col);
            const ImVec2 copy[3] = {ImVec2(c.x + in, c.y - r), ImVec2(c.x + in, c.y + r), ImVec2(c.x + r, c.y + r)};
            dl->AddPolyline(copy, 3, col, ImDrawFlags_Closed, th);
        } else {
            for (const f32 side : {-1.0f, 1.0f}) {
                const ImVec2 leaf[3] = {ImVec2(c.x + side * in, c.y), ImVec2(c.x + side * r, c.y - r * 0.75f),
                                        ImVec2(c.x + side * r, c.y + r * 0.75f)};
                dl->AddPolyline(leaf, 3, col, ImDrawFlags_Closed, th);
            }
        }
        break;
    }
    case Icon::Soften: {
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x - r * 0.58f, c.y + r * 0.6f), col, r * 0.08f);
        dl->AddRectFilled(ImVec2(c.x + r * 0.58f, c.y - r * 0.6f), ImVec2(c.x + r, c.y + r * 0.6f),
                          Fade(col, 0.45f), r * 0.08f);
        for (i32 k = 0; k < 3; ++k) {
            const f32 x = c.x + r * (-0.3f + 0.3f * static_cast<f32>(k));
            dl->AddLine(ImVec2(x, c.y - r * 0.42f), ImVec2(x, c.y + r * 0.42f),
                        Fade(col, 0.9f - 0.22f * static_cast<f32>(k)), th);
        }
        break;
    }
    case Icon::Prune: {
        const f32 base = c.y + r;
        const f32 half = r * 0.19f;
        const f32 xs[3] = {-0.62f, 0.0f, 0.62f};
        const f32 hs[3] = {1.85f, 1.15f, 0.45f};
        for (i32 k = 0; k < 3; ++k)
            dl->AddRectFilled(ImVec2(c.x + r * xs[k] - half, base - r * hs[k]), ImVec2(c.x + r * xs[k] + half, base),
                              k == 2 ? Fade(col, 0.5f) : col);
        dl->AddLine(ImVec2(c.x + r * 0.2f, c.y + r * 1.02f), ImVec2(c.x + r * 1.02f, c.y + r * 0.15f), col, th);
        break;
    }
    case Icon::Limit: {
        const f32 base = c.y + r;
        const f32 half = r * 0.13f;
        const f32 hs[5] = {1.85f, 1.5f, 1.15f, 0.85f, 0.55f};
        for (i32 k = 0; k < 5; ++k) {
            const f32 x = c.x - r * 0.9f + r * 0.45f * static_cast<f32>(k);
            dl->AddRectFilled(ImVec2(x - half, base - r * hs[k]), ImVec2(x + half, base),
                              k == 4 ? Fade(col, 0.28f) : col);
        }
        break;
    }
    case Icon::Unify: {
        const ImVec2 into(c.x + r * 0.5f, c.y);
        for (const f32 sy : {-1.0f, 1.0f}) {
            const ImVec2 from(c.x - r * 0.78f, c.y + sy * r * 0.62f);
            dl->AddLine(from, into, Fade(col, 0.8f), th);
            dl->AddCircleFilled(from, dot * 1.3f, col);
        }
        dl->AddCircleFilled(into, r * 0.36f, col);
        break;
    }
    case Icon::LockPoints:
    case Icon::UnlockPoints: {
        const ImVec2 at(c.x + r * 0.32f, c.y - r * 0.28f);
        if (icon == Icon::LockPoints)
            DrawPadlock(dl, at, s * 0.72f, col);
        else
            DrawOpenPadlock(dl, at, s * 0.72f, col);
        for (const f32 x : {-0.85f, -0.35f, 0.15f})
            dl->AddCircleFilled(ImVec2(c.x + r * x, c.y + r * 0.82f), dot, col);
        break;
    }
    case Icon::Unlocked:
        DrawOpenPadlock(dl, c, s, col);
        break;
    // ---- Generate's ----
    case Icon::Paste:
        DrawClipboard(dl, c, s, col);
        break;
    case Icon::PasteNearest: {
        DrawClipboard(dl, ImVec2(c.x - r * 0.3f, c.y - r * 0.15f), s * 0.8f, col);
        const ImVec2 target(c.x + r * 0.6f, c.y + r * 0.58f);
        dl->AddCircle(target, r * 0.4f, col, 14, th);
        dl->AddCircleFilled(target, dot, col);
        break;
    }
    case Icon::Transfer: {
        dl->AddRect(ImVec2(c.x - r, c.y - r * 0.35f), ImVec2(c.x - r * 0.42f, c.y + r * 0.35f), col, r * 0.1f,
                    ImDrawFlags_None, th);
        dl->AddRect(ImVec2(c.x + r * 0.2f, c.y - r * 0.7f), ImVec2(c.x + r, c.y + r * 0.7f), col, r * 0.12f,
                    ImDrawFlags_None, th);
        dl->AddLine(ImVec2(c.x - r * 0.36f, c.y), ImVec2(c.x - r * 0.05f, c.y), col, th);
        Head(dl, ImVec2(c.x + r * 0.14f, c.y), ImVec2(1, 0), r * 0.3f, r * 0.26f, col);
        break;
    }
    case Icon::Lods: {
        const f32 base = c.y + r * 0.72f;
        const f32 xs[3] = {-0.6f, 0.22f, 0.82f};
        const f32 half[3] = {0.42f, 0.29f, 0.17f};
        for (i32 k = 0; k < 3; ++k) {
            const f32 x = c.x + r * xs[k];
            const f32 h = r * half[k] * 3.4f;
            dl->AddTriangle(ImVec2(x - r * half[k], base), ImVec2(x + r * half[k], base), ImVec2(x, base - h), col, th);
        }
        break;
    }
    case Icon::Heat: {
        const ImVec2 foot(c.x, c.y + r);
        const ImVec2 tip(c.x + r * 0.08f, c.y - r * 1.02f);
        dl->PathLineTo(foot);
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 1.0f, c.y + r * 0.95f), ImVec2(c.x - r * 0.25f, c.y - r * 0.25f),
                                   tip, 12);
        dl->PathBezierCubicCurveTo(ImVec2(c.x + r * 0.3f, c.y - r * 0.3f), ImVec2(c.x + r * 1.0f, c.y + r * 0.9f),
                                   foot, 12);
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        dl->PathLineTo(ImVec2(c.x, c.y + r * 0.82f));
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.45f, c.y + r * 0.78f), ImVec2(c.x - r * 0.1f, c.y + r * 0.1f),
                                   ImVec2(c.x + r * 0.05f, c.y - r * 0.15f), 8);
        dl->PathBezierCubicCurveTo(ImVec2(c.x + r * 0.15f, c.y + r * 0.2f), ImVec2(c.x + r * 0.45f, c.y + r * 0.78f),
                                   ImVec2(c.x, c.y + r * 0.82f), 8);
        dl->PathFillConvex(col);
        break;
    }
    case Icon::Geodesic: {
        const f32 cell = r * 0.6f;
        const f32 gap = std::max(1.0f, th * 0.55f);
        for (i32 i = 0; i < 3; ++i) {
            for (i32 j = 0; j < 3; ++j) {
                const ImVec2 lo(c.x - r + static_cast<f32>(i) * (cell + gap),
                                c.y - r + static_cast<f32>(j) * (cell + gap));
                const ImVec2 hi(lo.x + cell, lo.y + cell);
                if (i + j == 2)
                    dl->AddRectFilled(lo, hi, col);
                else
                    dl->AddRect(lo, hi, Fade(col, 0.6f), 0.0f, ImDrawFlags_None, th * 0.7f);
            }
        }
        break;
    }
    // ---- The brush ----
    case Icon::BrushAdd:
    case Icon::BrushSubtract:
    case Icon::BrushSet:
    case Icon::BrushSmooth:
    case Icon::BrushSharpen:
        DrawBrushMode(dl, icon, c, s, col);
        break;
    case Icon::FrontFaces: {
        const ImVec2 face[4] = {ImVec2(c.x - r, c.y + r * 0.78f), ImVec2(c.x + r * 0.45f, c.y + r * 0.78f),
                                ImVec2(c.x + r, c.y + r * 0.28f), ImVec2(c.x - r * 0.45f, c.y + r * 0.28f)};
        dl->AddPolyline(face, 4, col, ImDrawFlags_Closed, th);
        dl->AddLine(ImVec2(c.x, c.y + r * 0.53f), ImVec2(c.x, c.y - r * 0.6f), col, th);
        Head(dl, ImVec2(c.x, c.y - r * 1.02f), ImVec2(0, -1), r * 0.45f, r * 0.3f, col);
        break;
    }
    case Icon::Through:
        for (const f32 y : {-0.38f, 0.38f})
            dl->AddLine(ImVec2(c.x - r * 1.05f, c.y + r * y), ImVec2(c.x + r * 1.05f, c.y + r * y), Fade(col, 0.6f),
                        th);
        dl->AddCircle(c, r * 0.72f, col, 18, th);
        break;
    case Icon::FalloffSmooth:
    case Icon::FalloffLinear:
    case Icon::FalloffConstant:
        DrawFalloff(dl, icon, c, s, col);
        break;
    // ---- The weight views ----
    case Icon::ViewBone: {
        const ImVec2 lo(c.x - r, c.y - r * 0.5f);
        const ImVec2 hi(c.x + r, c.y + r * 0.5f);
        const f32 step = (hi.x - lo.x) / 5.0f;
        for (i32 k = 0; k < 5; ++k)
            dl->AddRectFilled(ImVec2(lo.x + step * static_cast<f32>(k), lo.y),
                              ImVec2(lo.x + step * static_cast<f32>(k + 1), hi.y),
                              Fade(col, 0.15f + 0.21f * static_cast<f32>(k)));
        dl->AddRect(lo, hi, col, 0.0f, ImDrawFlags_None, th * 0.8f);
        break;
    }
    case Icon::ViewInfluences: {
        const ImVec2 at[3] = {ImVec2(c.x - r * 0.4f, c.y - r * 0.28f), ImVec2(c.x + r * 0.4f, c.y - r * 0.28f),
                              ImVec2(c.x, c.y + r * 0.42f)};
        const f32 alpha[3] = {0.9f, 0.55f, 0.3f};
        for (i32 k = 0; k < 3; ++k) {
            dl->AddCircleFilled(at[k], r * 0.55f, Fade(col, alpha[k]), 16);
            dl->AddCircle(at[k], r * 0.55f, col, 16, th * 0.7f);
        }
        break;
    }
    case Icon::ViewCount:
        for (i32 column = 0; column < 4; ++column)
            for (i32 k = 0; k <= column; ++k)
                dl->AddCircleFilled(ImVec2(c.x + r * (-0.78f + 0.52f * static_cast<f32>(column)),
                                           c.y + r * (0.82f - 0.52f * static_cast<f32>(k))),
                                    r * 0.18f, col);
        break;
    case Icon::ViewProblems:
        dl->AddTriangle(ImVec2(c.x, c.y - r * 1.02f), ImVec2(c.x + r * 1.05f, c.y + r * 0.82f),
                        ImVec2(c.x - r * 1.05f, c.y + r * 0.82f), col, th);
        dl->AddLine(ImVec2(c.x, c.y - r * 0.38f), ImVec2(c.x, c.y + r * 0.18f), col, th * 1.2f);
        dl->AddCircleFilled(ImVec2(c.x, c.y + r * 0.5f), th * 0.9f, col);
        break;
    case Icon::ViewStretch:
        for (const f32 side : {-1.0f, 1.0f}) {
            dl->AddLine(ImVec2(c.x + side * r, c.y - r * 0.65f), ImVec2(c.x + side * r, c.y + r * 0.65f), col, th);
            Head(dl, ImVec2(c.x + side * r * 0.78f, c.y), ImVec2(side, 0), r * 0.4f, r * 0.34f, col);
        }
        dl->AddLine(ImVec2(c.x - r * 0.45f, c.y), ImVec2(c.x + r * 0.45f, c.y), col, th);
        break;
    // ---- The strip's and the wheel's ----
    case Icon::Stress:
        dl->AddTriangleFilled(ImVec2(c.x + r * 0.28f, c.y - r * 1.02f), ImVec2(c.x - r * 0.55f, c.y + r * 0.12f),
                              ImVec2(c.x + r * 0.12f, c.y + r * 0.12f), col);
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.12f, c.y - r * 0.15f), ImVec2(c.x + r * 0.55f, c.y - r * 0.15f),
                              ImVec2(c.x - r * 0.3f, c.y + r * 1.02f), col);
        break;
    case Icon::BonesHere: {
        DrawBoneShape(dl, ImVec2(c.x - r * 0.9f, c.y - r * 0.5f), ImVec2(c.x + r * 0.55f, c.y - r * 0.5f), r * 0.2f,
                      th, col);
        const ImVec2 tip(c.x - r * 0.05f, c.y - r * 0.02f);
        dl->AddTriangleFilled(tip, ImVec2(tip.x, tip.y + r * 1.02f), ImVec2(tip.x + r * 0.72f, tip.y + r * 0.72f),
                              col);
        break;
    }
    case Icon::SetWeight: {
        const ImVec2 lo(c.x - r, c.y - r * 0.05f);
        const ImVec2 hi(c.x + r, c.y + r * 0.6f);
        dl->AddRectFilled(lo, ImVec2(lo.x + (hi.x - lo.x) * 0.6f, hi.y), col);
        dl->AddRect(lo, hi, col, 0.0f, ImDrawFlags_None, th);
        const f32 x = lo.x + (hi.x - lo.x) * 0.6f;
        dl->AddTriangleFilled(ImVec2(x - r * 0.28f, c.y - r * 0.85f), ImVec2(x + r * 0.28f, c.y - r * 0.85f),
                              ImVec2(x, c.y - r * 0.3f), col);
        break;
    }
    case Icon::Cross:
        dl->AddLine(ImVec2(c.x - r * 0.7f, c.y - r * 0.7f), ImVec2(c.x + r * 0.7f, c.y + r * 0.7f), col, th * 1.2f);
        dl->AddLine(ImVec2(c.x + r * 0.7f, c.y - r * 0.7f), ImVec2(c.x - r * 0.7f, c.y + r * 0.7f), col, th * 1.2f);
        break;
    default:
        break;
    }
}

} // namespace whiteout::flakes::ui::glyphs
