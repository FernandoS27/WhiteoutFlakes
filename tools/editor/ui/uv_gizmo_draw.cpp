#include "ui/uv_gizmo_draw.h"

#include "ui/color_theme.h"
#include "ui/uv_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace whiteout::flakes::uv_gizmo {

namespace {

ImU32 Themed(const ui::Rgba& c, int alpha) {
    return IM_COL32(static_cast<int>(c.r * 255.0f + 0.5f), static_cast<int>(c.g * 255.0f + 0.5f),
                    static_cast<int>(c.b * 255.0f + 0.5f), alpha);
}
/// The gizmo in the 3D view's colours: U and V as its X and Y, and the handle
/// under the pointer as its handle in hand.
ImU32 AxisU(i32 alpha = 235) {
    return Themed(ui::Colors().axis[0], alpha);
}
ImU32 AxisV(i32 alpha = 235) {
    return Themed(ui::Colors().axis[1], alpha);
}
ImU32 GizmoHot(i32 alpha = 255) {
    return Themed(ui::Colors().active, alpha);
}
constexpr ImU32 kGizmo = IM_COL32(255, 255, 255, 220);
constexpr ImU32 kGizmoBox = IM_COL32(255, 255, 255, 110);
constexpr ImU32 kGizmoBand = IM_COL32(255, 255, 255, 38);
constexpr ImU32 kGizmoCentre = IM_COL32(235, 236, 242, 235);
constexpr ImU32 kGizmoRim = IM_COL32(20, 22, 26, 200);
constexpr ImU32 kPlate = IM_COL32(18, 20, 26, 220);
constexpr ImU32 kPlateText = IM_COL32(242, 242, 246, 255);
constexpr ImU32 kCursorRed = IM_COL32(235, 80, 70, 255);
constexpr f32 kPi = 3.14159265358979f;

ImVec2 Im(const Vector2f& v) {
    return ImVec2(v.x, v.y);
}

/// A frame's two readings: a point and a direction on screen. A straight frame
/// hands both back untouched, so a box along the screen draws as it always has.
struct Onto {
    const Frame& frame;
    bool straight;

    explicit Onto(const Frame& f) : frame(f), straight(f.Straight()) {}
    ImVec2 operator()(const Vector2f& p) const {
        return straight ? Im(p) : Im(frame.At(p));
    }
    ImVec2 Way(ImVec2 dir) const {
        return straight ? dir
                        : ImVec2(frame.x.x * dir.x + frame.y.x * dir.y, frame.x.y * dir.x + frame.y.y * dir.y);
    }
};

} // namespace

Mode ModeOf(Handle handle) {
    switch (handle) {
    case Handle::Ring:
    case Handle::Knob:
        return Mode::Rotate;
    case Handle::Corner:
    case Handle::Side:
        return Mode::Scale;
    default:
        return Mode::Move;
    }
}

ImGuiMouseCursor CursorOf(const Hit& hit) {
    switch (hit.handle) {
    case Handle::Centre:
    case Handle::Inside:
        return ImGuiMouseCursor_ResizeAll;
    case Handle::AxisU:
        return ImGuiMouseCursor_ResizeEW;
    case Handle::AxisV:
        return ImGuiMouseCursor_ResizeNS;
    case Handle::Ring:
    case Handle::Knob:
        return ImGuiMouseCursor_Hand;
    case Handle::Corner:
        return (hit.index & 1u) ? ImGuiMouseCursor_ResizeNESW : ImGuiMouseCursor_ResizeNWSE;
    case Handle::Side:
        return SideAxis(hit.index) == 0 ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS;
    default:
        return ImGuiMouseCursor_Arrow;
    }
}

void Draw(ImDrawList* dl, const Layout& g, const Paint& paint) {
    const Onto onto(paint.frame);
    const Hit hot = paint.hot;
    const f32 dpi = g.dpi;
    const Vector2f c = g.centre;
    // A handle that does not grab keeps its place and loses most of its ink.
    const auto inkOf = [&](Mode of, ImU32 ink) {
        if (!(paint.dim & DimBit(of)))
            return ink;
        const ImU32 alpha = ((ink >> IM_COL32_A_SHIFT) & 0xFFu) * 35u / 100u;
        return (ink & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
    };
    const ImVec2 about = onto(g.pivot);
    // A drag draws its own handles alone, at the lengths the tool gave them.
    const Mode tool = paint.tool;
    const Mode mode = paint.dragging ? ModeOf(paint.drag.handle) : tool;
    // The handle under the pointer is heavier as well as yellow, as the 3D
    // view's is: a colour change alone is the cue hardest to see on a texture.
    const f32 stroke = 2.2f * dpi;
    const f32 hotStroke = 3.4f * dpi;
    // Everything over a dark rim, so it reads on a selection's orange and on
    // a light texture alike.
    const f32 rim = 2.0f * dpi;
    const auto line = [&](ImVec2 a, ImVec2 b, ImU32 ink, f32 width) {
        dl->AddLine(a, b, kGizmoRim, width + rim);
        dl->AddLine(a, b, ink, width);
    };
    const auto triangle = [&](ImVec2 a, ImVec2 b, ImVec2 e, ImU32 ink) {
        dl->AddTriangle(a, b, e, kGizmoRim, rim);
        dl->AddTriangleFilled(a, b, e, ink);
    };
    const auto grip = [&](const Vector2f& at, f32 half, ImU32 ink) {
        if (onto.straight) {
            dl->AddRectFilled(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), ink);
            dl->AddRect(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), kGizmoRim, 0.0f, 0,
                        1.0f * dpi);
            return;
        }
        const ImVec2 q[4] = {onto(Vector2f{at.x - half, at.y - half}), onto(Vector2f{at.x + half, at.y - half}),
                             onto(Vector2f{at.x + half, at.y + half}), onto(Vector2f{at.x - half, at.y + half})};
        dl->AddQuadFilled(q[0], q[1], q[2], q[3], ink);
        dl->AddQuad(q[0], q[1], q[2], q[3], kGizmoRim, 1.0f * dpi);
    };
    const auto pivot = [&](ImVec2 at) {
        const f32 r = 5.0f * dpi;
        line(ImVec2(at.x - r, at.y), ImVec2(at.x + r, at.y), kGizmo, 1.5f * dpi);
        line(ImVec2(at.x, at.y - r), ImVec2(at.x, at.y + r), kGizmo, 1.5f * dpi);
    };
    // What moves; lit where a press inside the box moves it.
    if (mode != Mode::Rotate) {
        const bool inside = hot.handle == Handle::Inside;
        const ImU32 ink = inside ? GizmoHot() : kGizmoBox;
        const f32 width = (inside ? 2.0f : 1.0f) * dpi;
        if (onto.straight)
            dl->AddRect(Im(g.low), Im(g.high), ink, 0.0f, 0, width);
        else
            dl->AddQuad(onto(g.low), onto(Vector2f{g.high.x, g.low.y}), onto(g.high), onto(Vector2f{g.low.x, g.high.y}),
                        ink, width);
    }
    const auto moveHandles = [&] {
        const auto arrow = [&](Vector2f dir, f32 length, ImU32 rest, bool on, const char* letter) {
            const ImU32 ink = inkOf(Mode::Move, on ? GizmoHot() : rest);
            const f32 grow = on ? 1.2f : 1.0f;
            const f32 head = 11.0f * dpi * grow;
            const f32 wing = 5.0f * dpi * grow;
            const f32 start = g.grip * 1.4f + 2.0f * dpi;
            const Vector2f tip{c.x + dir.x * length, c.y + dir.y * length};
            const Vector2f base{tip.x - dir.x * head, tip.y - dir.y * head};
            line(onto(Vector2f{c.x + dir.x * start, c.y + dir.y * start}), onto(base), ink, on ? hotStroke : stroke);
            const Vector2f n{-dir.y, dir.x};
            triangle(onto(tip), onto(Vector2f{base.x + n.x * wing, base.y + n.y * wing}),
                     onto(Vector2f{base.x - n.x * wing, base.y - n.y * wing}), ink);
            // The axis's letter past the head: which way U runs reads without
            // knowing the colours.
            const ImVec2 size = ImGui::CalcTextSize(letter);
            const f32 gap = 4.0f * dpi;
            const ImVec2 end = onto(tip);
            const ImVec2 way = onto.Way(Im(dir));
            const ImVec2 at(end.x + way.x * (gap + size.x * 0.5f) - size.x * 0.5f,
                            end.y + way.y * (gap + size.y * 0.5f) - size.y * 0.5f);
            for (const ImVec2 by : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1)})
                dl->AddText(ImVec2(at.x + by.x * dpi, at.y + by.y * dpi), kGizmoRim, letter);
            dl->AddText(at, ink, letter);
        };
        arrow(Vector2f{1.0f, 0.0f}, ArrowOf(g, tool, 0), AxisU(), hot.handle == Handle::AxisU, "U");
        arrow(Vector2f{0.0f, 1.0f}, ArrowOf(g, tool, 1), AxisV(), hot.handle == Handle::AxisV, "V");
        const bool on = hot.handle == Handle::Centre;
        grip(c, g.grip * 1.4f * (on ? 1.2f : 1.0f), inkOf(Mode::Move, on ? GizmoHot() : kGizmoCentre));
    };
    const auto scaleHandles = [&] {
        for (u8 i = 0; i < 4; ++i) {
            const bool on = hot.handle == Handle::Corner && hot.index == i;
            grip(CornerOf(g, i), g.grip * (on ? 1.3f : 1.0f), inkOf(Mode::Scale, on ? GizmoHot() : kGizmo));
        }
        // A side is its axis's colour: it stretches that one alone.
        for (u8 i = 0; i < 4; ++i) {
            if (!SidesStand(g, mode, SideAxis(i)))
                continue;
            const bool on = hot.handle == Handle::Side && hot.index == i;
            const ImU32 rest = SideAxis(i) == 0 ? AxisU() : AxisV();
            grip(SideOf(g, i), g.grip * 0.85f * (on ? 1.3f : 1.0f), inkOf(Mode::Scale, on ? GizmoHot() : rest));
        }
    };
    switch (mode) {
    case Mode::All:
        // The pivot off the box is the 2D cursor, which draws itself.
        scaleHandles();
        moveHandles();
        break;
    case Mode::Move:
        moveHandles();
        break;
    case Mode::Rotate: {
        const bool on = hot.handle == Handle::Ring || hot.handle == Handle::Knob;
        const ImU32 ink = inkOf(Mode::Rotate, on ? GizmoHot() : kGizmo);
        const f32 width = on ? hotStroke : stroke;
        // A band as wide as the ring's reach: something to take hold of, not
        // a hairline over the texture.
        dl->AddCircle(about, g.ring, on ? GizmoHot(64) : kGizmoBand, 72, 14.0f * dpi);
        dl->AddCircle(about, g.ring, kGizmoRim, 72, width + rim);
        dl->AddCircle(about, g.ring, ink, 72, width);
        if (!paint.dragging) {
            // The way it goes: a heavier arc up to the right with a head at
            // each end, as a turn is drawn everywhere.
            const f32 from = -65.0f * kPi / 180.0f;
            const f32 to = -25.0f * kPi / 180.0f;
            for (const auto& [colour, thickness] : {std::pair{kGizmoRim, width + 1.5f * dpi + rim},
                                                    std::pair{ink, width + 1.5f * dpi}}) {
                dl->PathArcTo(about, g.ring, from, to, 12);
                dl->PathStroke(colour, 0, thickness);
            }
            for (const auto& [angle, way] : {std::pair{from, -1.0f}, std::pair{to, 1.0f}}) {
                const ImVec2 at(about.x + std::cos(angle) * g.ring, about.y + std::sin(angle) * g.ring);
                const ImVec2 along(-std::sin(angle) * way, std::cos(angle) * way);
                const ImVec2 out(std::cos(angle), std::sin(angle));
                const f32 length = 10.0f * dpi;
                const f32 wing = 6.0f * dpi;
                triangle(ImVec2(at.x + along.x * length, at.y + along.y * length),
                         ImVec2(at.x + out.x * wing, at.y + out.y * wing),
                         ImVec2(at.x - out.x * wing, at.y - out.y * wing), ink);
            }
        }
        pivot(about);
        break;
    }
    case Mode::Scale:
        scaleHandles();
        pivot(about);
        break;
    }
    // Rotate's knob over the box wherever there is no ring, so a turn is one
    // drag away: on a stem from the top side, a turning arrow on a dark disc.
    if (!paint.dragging && mode != Mode::Rotate) {
        const bool on = hot.handle == Handle::Knob;
        const ImU32 ink = inkOf(Mode::Rotate, on ? GizmoHot() : kGizmo);
        const ImVec2 k = onto(g.knob);
        const f32 r = g.knobRadius * (on ? 1.2f : 1.0f);
        if (g.knob.y + r < g.low.y)
            line(onto(Vector2f{g.knob.x, g.low.y}), onto(Vector2f{g.knob.x, g.knob.y + r}), kGizmoBox, 1.0f * dpi);
        dl->AddCircleFilled(k, r, kGizmoRim, 24);
        dl->AddCircle(k, r, ink, 24, (on ? 1.6f : 1.0f) * dpi);
        const f32 arc = r * 0.55f;
        const f32 from = -0.95f * kPi;
        const f32 to = 0.45f * kPi;
        dl->PathArcTo(k, arc, from, to, 16);
        dl->PathStroke(ink, 0, 1.8f * dpi);
        const ImVec2 at(k.x + std::cos(to) * arc, k.y + std::sin(to) * arc);
        const ImVec2 along(-std::sin(to), std::cos(to));
        const ImVec2 out(std::cos(to), std::sin(to));
        const f32 length = 3.5f * dpi;
        const f32 wing = 3.0f * dpi;
        dl->AddTriangleFilled(ImVec2(at.x + along.x * length, at.y + along.y * length),
                              ImVec2(at.x + out.x * wing, at.y + out.y * wing),
                              ImVec2(at.x - out.x * wing, at.y - out.y * wing), ink);
    }
}

void DrawDragFeedback(ImDrawList* dl, const Layout& g, const DragPaint& paint) {
    const Onto onto(paint.frame);
    const f32 dpi = g.dpi;
    const Mode mode = ModeOf(paint.drag.handle);
    // Where it began, dashed, so the change reads against it.
    if (mode != Mode::Rotate) {
        const Vector2f a = paint.pressLow;
        const Vector2f b = paint.pressHigh;
        const ImVec2 q[4] = {onto(a), onto(Vector2f{b.x, a.y}), onto(b), onto(Vector2f{a.x, b.y})};
        for (const auto& [from, to] :
             {std::pair{q[0], q[1]}, std::pair{q[1], q[2]}, std::pair{q[2], q[3]}, std::pair{q[3], q[0]}})
            ui::DashedLine(dl, from, to, kGizmoBox, 1.0f * dpi);
    }
    // An axis move's axis across the canvas, through the middle of where the
    // drag began.
    if (paint.drag.handle == Handle::AxisU || paint.drag.handle == Handle::AxisV) {
        const bool u = paint.drag.handle == Handle::AxisU;
        const ImVec2 at = onto(paint.pressCentre);
        const ImU32 ink = u ? AxisU(90) : AxisV(90);
        if (onto.straight) {
            if (u)
                dl->AddLine(ImVec2(paint.canvasMin.x, at.y), ImVec2(paint.canvasMax.x, at.y), ink, 1.0f * dpi);
            else
                dl->AddLine(ImVec2(at.x, paint.canvasMin.y), ImVec2(at.x, paint.canvasMax.y), ink, 1.0f * dpi);
        } else {
            // Long enough to leave the canvas either way; its clip ends it.
            const f32 reach = (paint.canvasMax.x - paint.canvasMin.x) + (paint.canvasMax.y - paint.canvasMin.y);
            const ImVec2 way = onto.Way(u ? ImVec2(1.0f, 0.0f) : ImVec2(0.0f, 1.0f));
            dl->AddLine(ImVec2(at.x - way.x * reach, at.y - way.y * reach),
                        ImVec2(at.x + way.x * reach, at.y + way.y * reach), ink, 1.0f * dpi);
        }
    }
    // The turn so far, from where the ring was grabbed.
    if (mode == Mode::Rotate && std::abs(paint.turn) > 1e-4f) {
        const f32 grabbed = paint.grabbed;
        const ImVec2 c = onto(g.pivot);
        const i32 slices = std::max(2, static_cast<i32>(std::abs(paint.turn) / (2.0f * kPi) * 72.0f) + 1);
        dl->PathLineTo(c);
        for (i32 i = 0; i <= slices; ++i) {
            const f32 angle = grabbed + paint.turn * (static_cast<f32>(i) / static_cast<f32>(slices));
            dl->PathLineTo(ImVec2(c.x + std::cos(angle) * g.ring, c.y + std::sin(angle) * g.ring));
        }
        dl->PathFillConcave(GizmoHot(64));
        for (const f32 angle : {grabbed, grabbed + paint.turn})
            dl->AddLine(ImVec2(c.x + std::cos(angle) * g.ring * 0.8f, c.y + std::sin(angle) * g.ring * 0.8f),
                        ImVec2(c.x + std::cos(angle) * g.ring * 1.15f, c.y + std::sin(angle) * g.ring * 1.15f),
                        GizmoHot(), 2.0f * dpi);
    }
    // What it has done, beside the pointer.
    const char* text = paint.text;
    const ImVec2 size = ImGui::CalcTextSize(text);
    const f32 pad = 4.0f * dpi;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImVec2 at(std::min(mouse.x + 18.0f * dpi, paint.canvasMax.x - size.x - pad),
                    std::min(mouse.y + 14.0f * dpi, paint.canvasMax.y - size.y - pad));
    dl->AddRectFilled(ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + size.x + pad, at.y + size.y + pad), kPlate,
                      3.0f * dpi);
    dl->AddText(at, kPlateText, text);
}

std::string DragText(const Hit& hit, const Vector2f& delta, f32 turn, const Vector2f& scale) {
    // "\xC3\x97" is the multiplication sign and "\xC2\xB0" the degree sign.
    char text[64];
    switch (ModeOf(hit.handle)) {
    case Mode::Move:
        if (hit.handle == Handle::AxisU)
            std::snprintf(text, sizeof(text), "U %+.4f", delta.x);
        else if (hit.handle == Handle::AxisV)
            std::snprintf(text, sizeof(text), "V %+.4f", delta.y);
        else
            std::snprintf(text, sizeof(text), "U %+.4f  V %+.4f", delta.x, delta.y);
        break;
    case Mode::Rotate:
        // Anticlockwise on screen is positive, as an angle is read; v runs
        // down, so that is the transform's negative.
        std::snprintf(text, sizeof(text), "%+.1f\xC2\xB0", -turn * 180.0f / kPi);
        break;
    default:
        if (hit.handle == Handle::Side) {
            const bool u = SideAxis(hit.index) == 0;
            std::snprintf(text, sizeof(text), "%s \xC3\x97%.3f", u ? "U" : "V", u ? scale.x : scale.y);
        } else if (scale.x == scale.y) {
            std::snprintf(text, sizeof(text), "\xC3\x97%.3f", scale.x);
        } else {
            std::snprintf(text, sizeof(text), "U \xC3\x97%.3f  V \xC3\x97%.3f", scale.x, scale.y);
        }
        break;
    }
    return text;
}

void DrawCursor(ImDrawList* dl, ImVec2 c, f32 dpi) {
    const f32 r = 7.0f * dpi;
    dl->AddCircle(c, r, kGizmoRim, 24, 4.0f * dpi);
    for (u32 i = 0; i < 8; ++i) {
        const f32 a0 = static_cast<f32>(i) * kPi / 4.0f;
        dl->PathArcTo(c, r, a0, a0 + kPi / 4.0f, 4);
        dl->PathStroke((i & 1u) ? kGizmo : kCursorRed, 0, 2.0f * dpi);
    }
    for (const ImVec2 d : {ImVec2(1, 0), ImVec2(-1, 0), ImVec2(0, 1), ImVec2(0, -1)})
        dl->AddLine(ImVec2(c.x + d.x * r * 0.4f, c.y + d.y * r * 0.4f), ImVec2(c.x + d.x * r * 1.6f, c.y + d.y * r * 1.6f),
                    kGizmo, 1.0f * dpi);
}

} // namespace whiteout::flakes::uv_gizmo
