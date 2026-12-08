// The Curve Editor's glyphs and the timeline's transport. Drawn for DrawIcon
// (draw_icon.cpp) on the grid in glyphs.h.

#include "glyphs.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::ui::glyphs {

// The Curve Editor's. A key is the graph's dot rather than the timeline's
// diamond, so the toolbar reads as being about what is under it.

namespace {

f32 KeyDot(f32 s) {
    return std::max(1.6f, s * 0.07f);
}

/// A filled head at @p tip pointing along the unit @p d.
void FillHead(ImDrawList* dl, ImVec2 tip, ImVec2 d, f32 s, ImU32 col) {
    const ImVec2 n(-d.y, d.x);
    const f32 hl = s * 0.13f;
    const f32 hw = s * 0.09f;
    dl->AddTriangleFilled(tip, ImVec2(tip.x - d.x * hl + n.x * hw, tip.y - d.y * hl + n.y * hw),
                          ImVec2(tip.x - d.x * hl - n.x * hw, tip.y - d.y * hl - n.y * hw), col);
}

/// A key and an arrow pointing away from it along each of @p dirs.
void DrawMoveKeys(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, std::initializer_list<ImVec2> dirs) {
    const f32 th = Stroke(s);
    dl->AddCircleFilled(c, s * 0.08f, col);
    for (const ImVec2& d : dirs) {
        const ImVec2 tip(c.x + d.x * s * kUnit, c.y + d.y * s * kUnit);
        dl->AddLine(ImVec2(c.x + d.x * s * 0.08f, c.y + d.y * s * 0.08f),
                    ImVec2(tip.x - d.x * s * 0.1f, tip.y - d.y * s * 0.1f), col, th);
        FillHead(dl, tip, d, s, col);
    }
}

/// A double arrow between two bars across @p d: a span stretched along it.
void DrawScaleSpan(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, ImVec2 d) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 bar = s * 0.20f;
    const ImVec2 n(-d.y, d.x);
    for (const f32 side : {-1.0f, 1.0f}) {
        const ImVec2 at(c.x + d.x * r * side, c.y + d.y * r * side);
        dl->AddLine(ImVec2(at.x - n.x * bar, at.y - n.y * bar), ImVec2(at.x + n.x * bar, at.y + n.y * bar), col, th);
        const ImVec2 tip(c.x + d.x * (r - th * 1.6f) * side, c.y + d.y * (r - th * 1.6f) * side);
        FillHead(dl, tip, ImVec2(d.x * side, d.y * side), s, col);
    }
    const f32 shaft = r - th * 1.6f - s * 0.1f;
    dl->AddLine(ImVec2(c.x - d.x * shaft, c.y - d.y * shaft), ImVec2(c.x + d.x * shaft, c.y + d.y * shaft), col, th);
}

/// A handle through @p key along the unit @p d: a thin line, a square at each end.
void DrawHandle(ImDrawList* dl, ImVec2 key, ImVec2 d, f32 arm, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const ImVec2 lo(key.x - d.x * arm, key.y - d.y * arm);
    const ImVec2 hi(key.x + d.x * arm, key.y + d.y * arm);
    dl->AddLine(lo, hi, col, th * 0.75f);
    const f32 h = std::max(1.2f, s * 0.045f);
    dl->AddRectFilled(ImVec2(lo.x - h, lo.y - h), ImVec2(lo.x + h, lo.y + h), col);
    dl->AddRectFilled(ImVec2(hi.x - h, hi.y - h), ImVec2(hi.x + h, hi.y + h), col);
}

/// A key and the curve through it as @p icon's tangents leave it: a corner
/// (linear); a bend along a slanted handle (smooth); or a rounded top along a
/// level one (flat), a peak so that the level handle is what the eye finds.
void DrawTangents(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    if (icon == Icon::TangentFlat) {
        const ImVec2 key(c.x, c.y - r * 0.35f);
        for (const f32 side : {-1.0f, 1.0f}) {
            const ImVec2 foot(c.x + side * r, c.y + r * 0.8f);
            dl->PathLineTo(foot);
            dl->PathBezierCubicCurveTo(ImVec2(foot.x - side * r * 0.25f, key.y), ImVec2(key.x + side * r * 0.35f, key.y),
                                       key);
            dl->PathStroke(col, ImDrawFlags_None, th);
        }
        DrawHandle(dl, key, ImVec2(1.0f, 0.0f), r * 0.75f, s, col);
        dl->AddCircleFilled(key, s * 0.08f, col);
        return;
    }
    const ImVec2 k[3] = {ImVec2(c.x - r, c.y + r * 0.8f), ImVec2(c.x - r * 0.2f, c.y - r * 0.2f),
                         ImVec2(c.x + r, c.y - r * 0.55f)};
    if (icon == Icon::TangentLinear) {
        dl->PathLineTo(k[0]);
        dl->PathLineTo(k[1]);
        dl->PathLineTo(k[2]);
        dl->PathStroke(col, ImDrawFlags_None, th);
    } else {
        // Catmull-Rom through the three, as Smooth sets them: one-sided at the ends.
        const ImVec2 m[3] = {ImVec2(k[1].x - k[0].x, k[1].y - k[0].y),
                             ImVec2((k[2].x - k[0].x) * 0.5f, (k[2].y - k[0].y) * 0.5f),
                             ImVec2(k[2].x - k[1].x, k[2].y - k[1].y)};
        dl->PathLineTo(k[0]);
        for (i32 i = 0; i < 2; ++i)
            dl->PathBezierCubicCurveTo(ImVec2(k[i].x + m[i].x / 3.0f, k[i].y + m[i].y / 3.0f),
                                       ImVec2(k[i + 1].x - m[i + 1].x / 3.0f, k[i + 1].y - m[i + 1].y / 3.0f), k[i + 1]);
        dl->PathStroke(col, ImDrawFlags_None, th);
        const f32 len = std::sqrt(m[1].x * m[1].x + m[1].y * m[1].y);
        DrawHandle(dl, k[1], ImVec2(m[1].x / len, m[1].y / len), r * 0.75f, s, col);
    }
    dl->AddCircleFilled(k[1], s * 0.08f, col);
}

} // namespace

void DrawCurveTool(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    switch (icon) {
    case Icon::MoveKeys:
        DrawMoveKeys(dl, c, s, col, {ImVec2(1, 0), ImVec2(-1, 0), ImVec2(0, 1), ImVec2(0, -1)});
        break;
    case Icon::MoveKeysTime:
        DrawMoveKeys(dl, c, s, col, {ImVec2(1, 0), ImVec2(-1, 0)});
        break;
    case Icon::MoveKeysValue:
        DrawMoveKeys(dl, c, s, col, {ImVec2(0, 1), ImVec2(0, -1)});
        break;
    case Icon::AddKey: {
        // A key, as the timeline and the tree draw one, and a plus at its
        // shoulder: two solid marks, where a key on a curve under a plus was
        // three thin ones that ran together at a button's size.
        FillKey(dl, ImVec2(c.x - r * 0.32f, c.y + r * 0.24f), r * 0.56f, r * 0.74f, col);
        const ImVec2 plus(std::floor(c.x + r * 0.56f) + 0.5f, std::floor(c.y - r * 0.52f) + 0.5f);
        const f32 arm = r * 0.44f;
        dl->AddLine(ImVec2(plus.x - arm, plus.y), ImVec2(plus.x + arm, plus.y), col, th * 1.2f);
        dl->AddLine(ImVec2(plus.x, plus.y - arm), ImVec2(plus.x, plus.y + arm), col, th * 1.2f);
        break;
    }
    case Icon::ScaleTime:
        DrawScaleSpan(dl, c, s, col, ImVec2(1, 0));
        break;
    case Icon::ScaleValues:
        DrawScaleSpan(dl, c, s, col, ImVec2(0, 1));
        break;
    case Icon::TangentSmooth:
    case Icon::TangentFlat:
    case Icon::TangentLinear:
        DrawTangents(dl, icon, c, s, col);
        break;
    case Icon::Normalize: {
        // The band a normalised curve fills, and one wave touching both edges.
        const f32 w = s * kWide;
        dl->AddLine(ImVec2(c.x - w, c.y - r), ImVec2(c.x + w, c.y - r), col, th * 0.7f);
        dl->AddLine(ImVec2(c.x - w, c.y + r), ImVec2(c.x + w, c.y + r), col, th * 0.7f);
        const f32 amp = r - th * 1.1f;
        constexpr i32 kSteps = 20;
        for (i32 i = 0; i <= kSteps; ++i) {
            const f32 u = static_cast<f32>(i) / kSteps;
            dl->PathLineTo(ImVec2(c.x - w * 0.85f + u * w * 1.7f, c.y - amp * std::sin(u * 2.0f * kPi)));
        }
        dl->PathStroke(col, ImDrawFlags_None, th);
        break;
    }
    case Icon::FrameKeys: {
        const f32 arm = s * 0.12f;
        for (const f32 sx : {-1.0f, 1.0f}) {
            for (const f32 sy : {-1.0f, 1.0f}) {
                dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * (r - arm)));
                dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * r));
                dl->PathLineTo(ImVec2(c.x + sx * (r - arm), c.y + sy * r));
                dl->PathStroke(col, ImDrawFlags_None, th);
            }
        }
        const ImVec2 from(c.x - s * 0.15f, c.y + s * 0.11f);
        const ImVec2 to(c.x + s * 0.15f, c.y - s * 0.11f);
        dl->PathLineTo(from);
        dl->PathBezierCubicCurveTo(ImVec2(c.x, from.y), ImVec2(c.x, to.y), to);
        dl->PathStroke(col, ImDrawFlags_None, th);
        dl->AddCircleFilled(from, KeyDot(s), col);
        dl->AddCircleFilled(to, KeyDot(s), col);
        break;
    }
    case Icon::KeyedOnly:
        FillKey(dl, c, s * 0.21f, s * 0.28f, col);
        break;
    case Icon::CopyKey: {
        // The key it is taken from, an outline up and to the left, and the
        // copy solid in front of it: a copy glyph's two sheets, as keys.
        const ImVec2 from(c.x - s * 0.13f, c.y - s * 0.07f);
        const f32 w = s * 0.15f;
        const f32 h = s * 0.21f;
        dl->PathLineTo(ImVec2(from.x, from.y - h));
        dl->PathLineTo(ImVec2(from.x + w, from.y));
        dl->PathLineTo(ImVec2(from.x, from.y + h));
        dl->PathLineTo(ImVec2(from.x - w, from.y));
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        FillKey(dl, ImVec2(c.x + s * 0.12f, c.y + s * 0.07f), s * 0.16f, s * 0.22f, col);
        break;
    }
    case Icon::MulticopyKeys: {
        // Copy Key's outline, and two copies of it side by side: one key to
        // several places.
        const ImVec2 from(c.x - s * 0.22f, c.y - s * 0.07f);
        const f32 w = s * 0.11f;
        const f32 h = s * 0.19f;
        dl->PathLineTo(ImVec2(from.x, from.y - h));
        dl->PathLineTo(ImVec2(from.x + w, from.y));
        dl->PathLineTo(ImVec2(from.x, from.y + h));
        dl->PathLineTo(ImVec2(from.x - w, from.y));
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        for (const f32 x : {0.02f, 0.25f})
            FillKey(dl, ImVec2(c.x + s * x, c.y + s * 0.07f), s * 0.10f, s * 0.19f, col);
        break;
    }
    case Icon::Pointer: {
        // The arrow every desktop draws, on its own grid 11 wide and 19 tall: a
        // head and a tail apart, since at this size a filled outline closes the
        // notch between them.
        const f32 k = 2.0f * s * 0.33f / 19.0f;
        const auto at = [&](f32 x, f32 y) { return ImVec2(c.x + (x - 5.5f) * k, c.y + (y - 9.5f) * k); };
        dl->AddTriangleFilled(at(0, 0), at(0, 15), at(11, 11), col);
        dl->AddLine(at(5.0f, 12.0f), at(8.2f, 19.0f), col, 2.6f * k);
        break;
    }
    case Icon::KeyProperties: {
        FillKey(dl, ImVec2(c.x - s * 0.18f, c.y), s * 0.11f, s * 0.17f, col);
        for (const f32 y : {-0.17f, 0.0f, 0.17f})
            dl->AddLine(ImVec2(c.x + s * 0.0f, c.y + s * y), ImVec2(c.x + r, c.y + s * y), col, th);
        break;
    }
    default:
        break;
    }
}

namespace {

/// One transport triangle, pointing along @p dir (+1 right, -1 left), its point
/// at @p tipX.
void FillArrow(ImDrawList* dl, f32 tipX, f32 cy, f32 len, f32 half, f32 dir, ImU32 col) {
    const f32 back = tipX - dir * len;
    dl->AddTriangleFilled(ImVec2(back, cy - half), ImVec2(tipX, cy), ImVec2(back, cy + half), col);
}

} // namespace

void DrawTimelineTransport(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 half = s * 0.22f;
    const f32 len = s * 0.24f;
    const f32 bar = std::max(1.5f, s * 0.08f);
    switch (icon) {
    case Icon::Stop: {
        const f32 r = s * 0.22f;
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, r * 0.15f);
        break;
    }
    case Icon::GoStart:
    case Icon::GoEnd: {
        // |<<  and  >>|: the pair of triangles is centred with the bar outside it.
        const f32 dir = icon == Icon::GoEnd ? 1.0f : -1.0f;
        const f32 edge = c.x + dir * s * kUnit;
        dl->AddRectFilled(ImVec2(std::min(edge, edge - dir * bar), c.y - half),
                          ImVec2(std::max(edge, edge - dir * bar), c.y + half), col);
        const f32 tip = edge - dir * bar;
        FillArrow(dl, tip, c.y, len * 0.85f, half, dir, col);
        FillArrow(dl, tip - dir * len * 0.85f, c.y, len * 0.85f, half, dir, col);
        break;
    }
    case Icon::StepBack:
    case Icon::StepForward: {
        // <|  and  |>: one triangle and the bar it steps from.
        const f32 dir = icon == Icon::StepForward ? 1.0f : -1.0f;
        const f32 barX = c.x - dir * len * 0.5f;
        dl->AddRectFilled(ImVec2(std::min(barX, barX - dir * bar), c.y - half),
                          ImVec2(std::max(barX, barX - dir * bar), c.y + half), col);
        FillArrow(dl, c.x + dir * len * 0.75f, c.y, len, half, dir, col);
        break;
    }
    case Icon::PrevKey:
    case Icon::NextKey: {
        // <<>  and  <>>: which way the next key is, and the key.
        const f32 dir = icon == Icon::NextKey ? 1.0f : -1.0f;
        FillKey(dl, ImVec2(c.x - dir * s * 0.12f, c.y), s * 0.12f, s * 0.20f, col);
        FillArrow(dl, c.x + dir * s * kUnit, c.y, len * 0.8f, half * 0.8f, dir, col);
        break;
    }
    case Icon::Loop: {
        // A track in two halves, each bending round one end and running to a
        // head: the top one going on, the bottom one coming back.
        const f32 w = s * kUnit;
        const f32 h = s * 0.19f;
        const f32 th = Stroke(s);
        for (const f32 dir : {1.0f, -1.0f}) {
            dl->PathArcTo(ImVec2(c.x - dir * (w - h), c.y), h, dir > 0.0f ? kPi : 0.0f,
                          dir > 0.0f ? kPi * 1.5f : kPi * 0.5f);
            const ImVec2 end(c.x + dir * w * 0.36f, c.y - dir * h);
            dl->PathLineTo(end);
            dl->PathStroke(col, ImDrawFlags_None, th);
            dl->AddTriangleFilled(ImVec2(end.x + dir * th * 2.2f, end.y), ImVec2(end.x, end.y + dir * th * 1.6f),
                                  ImVec2(end.x, end.y - dir * th * 1.6f), col);
        }
        break;
    }
    case Icon::Magnet: {
        // A horseshoe, bow down. The poles are cut off from it by a gap: they
        // are what make a U a magnet.
        const f32 arm = s * 0.17f;
        const f32 th = s * 0.13f;
        const f32 top = c.y - s * kUnit;
        const f32 pole = s * 0.13f;
        const f32 gap = std::max(1.0f, s * 0.05f);
        const f32 bow = c.y + s * kUnit - arm - th * 0.5f;
        dl->PathLineTo(ImVec2(c.x - arm, top + pole + gap));
        dl->PathArcTo(ImVec2(c.x, bow), arm, kPi, 0.0f);
        dl->PathLineTo(ImVec2(c.x + arm, top + pole + gap));
        dl->PathStroke(col, ImDrawFlags_None, th);
        for (const f32 x : {c.x - arm, c.x + arm})
            dl->AddRectFilled(ImVec2(x - th * 0.5f, top), ImVec2(x + th * 0.5f, top + pole), col);
        break;
    }
    case Icon::Gamepad: {
        // The pad seen from above, its two grips hanging off the ends: it is
        // the grips that keep the outline from reading as a cassette. Wider
        // than the grid allows the rest, for the room the cross and the two
        // buttons need inside it.
        const f32 w = s * 0.37f;
        const f32 top = c.y - s * 0.20f;
        const f32 waist = c.y + s * 0.07f;
        const f32 foot = c.y + s * 0.24f;
        const f32 grip = s * 0.15f;
        const f32 th = Stroke(s);
        dl->PathLineTo(ImVec2(c.x - w + grip, foot));
        dl->PathLineTo(ImVec2(c.x - w, waist));
        dl->PathLineTo(ImVec2(c.x - w + grip * 0.45f, top));
        dl->PathLineTo(ImVec2(c.x + w - grip * 0.45f, top));
        dl->PathLineTo(ImVec2(c.x + w, waist));
        dl->PathLineTo(ImVec2(c.x + w - grip, foot));
        dl->PathLineTo(ImVec2(c.x + w - grip * 1.9f, waist));
        dl->PathLineTo(ImVec2(c.x - w + grip * 1.9f, waist));
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        const f32 reach = s * 0.07f;
        const ImVec2 cross(c.x - w * 0.47f, c.y - s * 0.065f);
        dl->AddLine(ImVec2(cross.x - reach, cross.y), ImVec2(cross.x + reach, cross.y), col, th);
        dl->AddLine(ImVec2(cross.x, cross.y - reach), ImVec2(cross.x, cross.y + reach), col, th);
        dl->AddCircleFilled(ImVec2(c.x + w * 0.47f, c.y - s * 0.065f), std::max(1.2f, s * 0.06f), col, 8);
        break;
    }
    case Icon::More: {
        const f32 dot = std::max(1.2f, s * 0.06f);
        for (const f32 x : {-0.2f, 0.0f, 0.2f})
            dl->AddCircleFilled(ImVec2(c.x + s * x, c.y), dot, col, 10);
        break;
    }
    case Icon::Switch: {
        // One arrow out along the top, the other back along the bottom.
        const f32 w = s * kUnit;
        const f32 th = Stroke(s);
        for (const f32 dir : {1.0f, -1.0f}) {
            const f32 y = c.y - dir * s * 0.12f;
            dl->AddLine(ImVec2(c.x - dir * w, y), ImVec2(c.x + dir * w * 0.7f, y), col, th);
            FillHead(dl, ImVec2(c.x + dir * w, y), ImVec2(dir, 0.0f), s, col);
        }
        break;
    }
    default:
        break;
    }
}

void DrawTransport(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    switch (icon) {
    case Icon::Play: {
        // The box sits a shade right of centre: a triangle centred on its
        // bounding box reads as leaning left, because its mass is in the flat
        // edge rather than at the point.
        const f32 h = s * 0.28f;
        const f32 back = c.x - s * 0.20f;
        const f32 tip = c.x + s * 0.24f;
        dl->AddTriangleFilled(ImVec2(back, c.y - h), ImVec2(tip, c.y), ImVec2(back, c.y + h), col);
        break;
    }
    case Icon::Pause: {
        const f32 bar = s * 0.12f;
        const f32 gap = s * 0.08f; // half the space between the two bars
        const f32 h = s * 0.28f;
        dl->AddRectFilled(ImVec2(c.x - gap - bar, c.y - h), ImVec2(c.x - gap, c.y + h), col, bar * 0.3f);
        dl->AddRectFilled(ImVec2(c.x + gap, c.y - h), ImVec2(c.x + gap + bar, c.y + h), col, bar * 0.3f);
        break;
    }
    case Icon::Restart: {
        // The circle-arrow everything else uses for "play it again": most of a
        // circle with the gap across the top, and the head at the END of travel,
        // so the arrow points the way the stroke was going.
        const f32 r = s * 0.26f;
        const f32 th = Stroke(s) * 1.2f;
        constexpr f32 kFrom = -0.28f * kPi;
        constexpr f32 kTo = 1.28f * kPi;
        dl->PathArcTo(c, r, kFrom, kTo);
        dl->PathStroke(col, ImDrawFlags_None, th);

        // Tangent at kTo, in the direction the arc was drawn, and its normal.
        // The head's base sits ON the arc's last point so the two read as one
        // stroke; longer than it is wide, or it looks like a blob.
        const ImVec2 end(c.x + r * std::cos(kTo), c.y + r * std::sin(kTo));
        const ImVec2 dir(-std::sin(kTo), std::cos(kTo));
        const ImVec2 nrm(-dir.y, dir.x);
        const f32 len = th * 2.3f;
        const f32 wide = th * 1.15f;
        dl->AddTriangleFilled(ImVec2(end.x + dir.x * len, end.y + dir.y * len),
                              ImVec2(end.x + nrm.x * wide, end.y + nrm.y * wide),
                              ImVec2(end.x - nrm.x * wide, end.y - nrm.y * wide), col);
        break;
    }
    case Icon::Tracks: {
        // Three stacked bars of unequal length — the track list a timeline puts
        // beside its transport, which is what these open.
        const f32 th = Stroke(s) * 1.35f;
        const f32 x0 = c.x - s * kWide;
        const f32 w[3] = {s * kWide * 2.0f, s * kWide * 1.15f, s * kWide * 1.6f};
        for (i32 i = 0; i < 3; ++i) {
            const f32 y = c.y + (static_cast<f32>(i) - 1.0f) * s * 0.21f;
            dl->AddRectFilled(ImVec2(x0, y - th * 0.5f), ImVec2(x0 + w[i], y + th * 0.5f), col, th * 0.5f);
        }
        break;
    }
    default:
        break;
    }
}

} // namespace whiteout::flakes::ui::glyphs
