// The gizmo's spaces. Drawn for DrawIcon (draw_icon.cpp) on the grid in glyphs.h.

#include "glyphs.h"

namespace whiteout::flakes::ui::glyphs {

// ---- The gizmo's four spaces, on the side button's bar ----

void DrawSpace(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 head = th * 2.2f;
    // Two arrows off @p o: @p along down @p x, and @p up a quarter turn round
    // from it.
    const auto axes = [&](ImVec2 o, ImVec2 x, f32 along, f32 up) {
        Arrow(dl, o, ImVec2(o.x + x.x * along, o.y + x.y * along), th, head, col);
        Arrow(dl, o, ImVec2(o.x + x.y * up, o.y - x.x * up), th, head, col);
    };
    switch (icon) {
    case Icon::SpaceLocal: {
        // A block turned off the screen's axes, arrows out of its middle
        // along its own: plainly not the screen's.
        const ImVec2 x(0.906f, -0.423f);
        const ImVec2 y(x.y, -x.x);
        const ImVec2 o(c.x - r * 0.25f, c.y + r * 0.25f);
        const f32 h = r * 0.5f;
        const ImVec2 q[4] = {
            ImVec2(o.x + (x.x + y.x) * h, o.y + (x.y + y.y) * h), ImVec2(o.x + (x.x - y.x) * h, o.y + (x.y - y.y) * h),
            ImVec2(o.x - (x.x + y.x) * h, o.y - (x.y + y.y) * h), ImVec2(o.x - (x.x - y.x) * h, o.y - (x.y - y.y) * h)};
        dl->AddQuadFilled(q[0], q[1], q[2], q[3], Fade(col, 0.25f));
        dl->AddQuad(q[0], q[1], q[2], q[3], Fade(col, 0.6f), th * 0.85f);
        axes(o, x, r * 1.15f, r * 1.15f);
        break;
    }
    case Icon::SpaceParent: {
        // The node the selection hangs from, upright arrows off it; the
        // selection under it, faint.
        const ImVec2 parent(c.x - r * 0.35f, c.y);
        const ImVec2 child(c.x + r * 0.45f, c.y + r * 0.78f);
        const f32 box = r * 0.26f;
        dl->AddLine(parent, child, Fade(col, 0.55f), th);
        dl->AddRectFilled(ImVec2(child.x - box, child.y - box), ImVec2(child.x + box, child.y + box),
                          Fade(col, 0.55f), s * 0.03f);
        axes(parent, ImVec2(1.0f, 0.0f), r * 1.2f, r * 1.0f);
        dl->AddRectFilled(ImVec2(parent.x - box, parent.y - box), ImVec2(parent.x + box, parent.y + box), col,
                          s * 0.03f);
        break;
    }
    case Icon::SpaceWorld:
        // A globe: the model's axes are the ground's.
        dl->AddCircle(c, r, col, 0, th);
        dl->AddEllipse(c, ImVec2(r, r * 0.36f), Fade(col, 0.7f), 0.0f, 0, th * 0.85f);
        dl->AddEllipse(c, ImVec2(r * 0.42f, r), Fade(col, 0.7f), 0.0f, 0, th * 0.85f);
        break;
    case Icon::SpaceView: {
        // A screen on its stand, the arrows along its right and up.
        const ImVec2 lo(c.x - r, c.y - r * 0.95f);
        const ImVec2 hi(c.x + r, c.y + r * 0.45f);
        dl->AddRect(lo, hi, col, r * 0.12f, ImDrawFlags_None, th);
        dl->AddLine(ImVec2(c.x, hi.y), ImVec2(c.x, c.y + r * 0.8f), col, th);
        dl->AddLine(ImVec2(c.x - r * 0.42f, c.y + r * 0.82f), ImVec2(c.x + r * 0.42f, c.y + r * 0.82f), col, th);
        axes(ImVec2(lo.x + r * 0.38f, hi.y - r * 0.3f), ImVec2(1.0f, 0.0f), r * 1.1f, r * 0.85f);
        break;
    }
    default:
        break;
    }
}

} // namespace whiteout::flakes::ui::glyphs
