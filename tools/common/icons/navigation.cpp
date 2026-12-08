// The navigation strip's glyphs, under the view cube. Drawn for DrawIcon
// (draw_icon.cpp) on the grid in glyphs.h.

#include "glyphs.h"

#include <cmath>

namespace whiteout::flakes::ui::glyphs {

namespace {

/// A ring flattened to @p squash of its width and tipped by @p tilt radians,
/// open where an arrowhead finishes it: the orbit's path round @p c.
void OrbitRing(ImDrawList* dl, ImVec2 c, f32 r, f32 squash, f32 tilt, f32 th, ImU32 col) {
    const f32 ct = std::cos(tilt), st = std::sin(tilt);
    const auto at = [&](f32 a) {
        const f32 x = std::cos(a) * r, y = std::sin(a) * r * squash;
        return ImVec2(c.x + x * ct - y * st, c.y + x * st + y * ct);
    };
    constexpr i32 kSteps = 28;
    // Short of a full turn: the gap is where the head sits.
    const f32 from = 0.35f, to = 2.0f * kPi - 0.25f;
    for (i32 i = 0; i <= kSteps; ++i)
        dl->PathLineTo(at(from + (to - from) * static_cast<f32>(i) / kSteps));
    dl->PathStroke(col, ImDrawFlags_None, th);
    const ImVec2 tip = at(to + 0.2f);
    const ImVec2 back = at(to - 0.15f);
    Arrow(dl, back, tip, th, th * 2.6f, col);
}

/// Corner brackets at @p r round @p c: what a frame takes in.
void Brackets(ImDrawList* dl, ImVec2 c, f32 r, f32 arm, f32 th, ImU32 col) {
    for (const f32 sx : {-1.0f, 1.0f}) {
        for (const f32 sy : {-1.0f, 1.0f}) {
            dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * (r - arm)));
            dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * r));
            dl->PathLineTo(ImVec2(c.x + sx * (r - arm), c.y + sy * r));
            dl->PathStroke(col, ImDrawFlags_None, th);
        }
    }
}

void Diamond(ImDrawList* dl, ImVec2 c, f32 h, ImU32 col) {
    dl->AddQuadFilled(ImVec2(c.x, c.y - h), ImVec2(c.x + h, c.y), ImVec2(c.x, c.y + h), ImVec2(c.x - h, c.y), col);
}

} // namespace

void DrawNavigation(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    switch (icon) {
    case Icon::FrameSelected:
        // Extents' brackets round the selection's diamond in place of a model.
        Brackets(dl, c, r, s * 0.12f, th, col);
        Diamond(dl, c, r * 0.42f, col);
        break;
    case Icon::Home: {
        // A roof over a box with a door cut in it.
        const f32 eave = r * 0.05f;
        const ImVec2 peak(c.x, c.y - r);
        dl->PathLineTo(ImVec2(c.x - r, c.y - eave));
        dl->PathLineTo(peak);
        dl->PathLineTo(ImVec2(c.x + r, c.y - eave));
        dl->PathStroke(col, ImDrawFlags_None, th);
        const f32 w = r * 0.68f;
        dl->PathLineTo(ImVec2(c.x - w, c.y - r * 0.3f));
        dl->PathLineTo(ImVec2(c.x - w, c.y + r));
        dl->PathLineTo(ImVec2(c.x + w, c.y + r));
        dl->PathLineTo(ImVec2(c.x + w, c.y - r * 0.3f));
        dl->PathStroke(col, ImDrawFlags_None, th);
        dl->AddRectFilled(ImVec2(c.x - r * 0.2f, c.y + r * 0.3f), ImVec2(c.x + r * 0.2f, c.y + r), col);
        break;
    }
    case Icon::Orbit:
        // The path round a point it turns about, a head on the path.
        OrbitRing(dl, c, r * 1.05f, 0.45f, -0.35f, th, col);
        dl->AddCircle(c, r * 0.24f, col, 0, th);
        break;
    case Icon::OrbitSelected:
        // The same path round the selection's diamond.
        OrbitRing(dl, c, r * 1.05f, 0.45f, -0.35f, th, col);
        Diamond(dl, c, r * 0.36f, col);
        break;
    case Icon::Pan: {
        // An open hand: four fingers over the palm, the thumb out to the side,
        // each a rounded bar so the gaps between them draw the fingers apart.
        const f32 finger = r * 0.27f;
        const f32 gap = r * 0.08f;
        const f32 palmTop = c.y - r * 0.05f;
        const f32 left = c.x - 2.0f * finger - 1.5f * gap + r * 0.12f;
        const f32 tips[4] = {0.62f, 0.98f, 0.9f, 0.62f};
        for (i32 i = 0; i < 4; ++i) {
            const f32 x = left + static_cast<f32>(i) * (finger + gap);
            dl->AddRectFilled(ImVec2(x, c.y - r * tips[i]), ImVec2(x + finger, palmTop + r * 0.2f), col,
                              finger * 0.5f);
        }
        const f32 right = left + 4.0f * finger + 3.0f * gap;
        dl->AddRectFilled(ImVec2(left, palmTop), ImVec2(right, c.y + r), col, r * 0.28f);
        // The thumb, angled off the palm's left side.
        dl->AddLine(ImVec2(left + finger * 0.6f, c.y + r * 0.45f), ImVec2(left - r * 0.36f, c.y - r * 0.02f), col,
                    finger);
        dl->AddCircleFilled(ImVec2(left - r * 0.36f, c.y - r * 0.02f), finger * 0.5f, col);
        break;
    }
    case Icon::Zoom: {
        // A magnifier: its lens up and to the left, the handle down and right.
        const ImVec2 lens(c.x - r * 0.22f, c.y - r * 0.22f);
        const f32 lr = r * 0.6f;
        dl->AddCircle(lens, lr, col, 0, th);
        const f32 d = 0.7071f;
        dl->AddLine(ImVec2(lens.x + lr * d, lens.y + lr * d), ImVec2(c.x + r, c.y + r), col, th * 1.9f);
        break;
    }
    case Icon::Perspective: {
        // A floor running away from the eye: its sides and the line down its
        // middle meet beyond it.
        const f32 farW = r * 0.45f, nearW = r * 1.0f;
        const f32 farY = c.y - r * 0.75f, nearY = c.y + r * 0.75f;
        dl->AddQuad(ImVec2(c.x - farW, farY), ImVec2(c.x + farW, farY), ImVec2(c.x + nearW, nearY),
                    ImVec2(c.x - nearW, nearY), col, th);
        dl->AddLine(ImVec2(c.x, farY), ImVec2(c.x, nearY), Fade(col, 0.7f), th * 0.85f);
        const f32 midY = c.y - r * 0.05f;
        const f32 midW = farW + (nearW - farW) * (midY - farY) / (nearY - farY);
        dl->AddLine(ImVec2(c.x - midW, midY), ImVec2(c.x + midW, midY), Fade(col, 0.7f), th * 0.85f);
        break;
    }
    case Icon::Orthographic: {
        // The same floor seen without depth: every line stays parallel.
        const f32 w = r * 0.8f, h = r * 0.75f, lean = r * 0.25f;
        dl->AddQuad(ImVec2(c.x - w + lean, c.y - h), ImVec2(c.x + w + lean, c.y - h),
                    ImVec2(c.x + w - lean, c.y + h), ImVec2(c.x - w - lean, c.y + h), col, th);
        dl->AddLine(ImVec2(c.x + lean, c.y - h), ImVec2(c.x - lean, c.y + h), Fade(col, 0.7f), th * 0.85f);
        dl->AddLine(ImVec2(c.x - w, c.y), ImVec2(c.x + w, c.y), Fade(col, 0.7f), th * 0.85f);
        break;
    }
    default:
        break;
    }
}

} // namespace whiteout::flakes::ui::glyphs
