#include "imgui_clip_bars.h"

#include "imgui_palette.h"
#include "imgui_zoom_wheel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace whiteout::flakes::tools {

namespace clipbars {

f32 MsToX(const View& view, f64 ms) {
    const f64 span = std::max(view.t1 - view.t0, 1e-6);
    return view.x0 + static_cast<f32>((ms - view.t0) / span) * (view.x1 - view.x0);
}

f64 XToMs(const View& view, f32 x) {
    const f32 width = std::max(view.x1 - view.x0, 1.0f);
    return view.t0 + static_cast<f64>((x - view.x0) / width) * (view.t1 - view.t0);
}

void Zoom(View& view, f64 pivotMs, f64 factor) {
    const f64 span = view.t1 - view.t0;
    const f64 next = std::clamp(span * factor, 20.0, 600000.0);
    const f64 at = span > 0.0 ? (pivotMs - view.t0) / span : 0.5;
    view.t0 = pivotMs - at * next;
    view.t1 = view.t0 + next;
}

void Pan(View& view, f32 dx) {
    const f64 perPx = (view.t1 - view.t0) / std::max(view.x1 - view.x0, 1.0f);
    view.t0 -= dx * perPx;
    view.t1 -= dx * perPx;
}

void Fit(View& view, f64 t0, f64 t1, f32 margin) {
    const f64 span = std::max(t1 - t0, 100.0);
    view.t0 = t0 - span * margin;
    view.t1 = t0 + span * (1.0 + margin);
}

f64 MajorStepMs(const View& view, f32 minLabelPx) {
    static constexpr f64 kSteps[] = {1,    2,    5,    10,    20,    25,    50,    100,   200,   250,
                                     500,  1000, 2000, 5000,  10000, 15000, 30000, 60000, 120000, 300000};
    const f64 perPx = (view.t1 - view.t0) / std::max(view.x1 - view.x0, 1.0f);
    for (const f64 step : kSteps)
        if (step / perPx >= minLabelPx)
            return step;
    f64 step = kSteps[std::size(kSteps) - 1];
    while (step / perPx < minLabelPx)
        step *= 2.0;
    return step;
}

std::vector<f64> CycleEnds(const View& view, f64 startMs, f64 endMs, f64 cycleMs) {
    constexpr f64 kMinPx = 3.0;
    std::vector<f64> ends;
    const f64 perPx = (view.t1 - view.t0) / std::max(view.x1 - view.x0, 1.0f);
    if (!(perPx > 0.0) || !(cycleMs >= kMinPx * perPx))
        return ends;
    const f64 last = std::min(endMs - 0.5, view.t1);
    for (f64 n = std::max(1.0, std::ceil((view.t0 - startMs) / cycleMs)); startMs + n * cycleMs < last; n += 1.0)
        ends.push_back(startMs + n * cycleMs);
    return ends;
}

Snap Magnet(const View& view, f64 ms, std::span<const f64> edges, f32 radiusPx) {
    Snap best{ms, -1.0f};
    const f32 x = MsToX(view, ms);
    for (const f64 edge : edges) {
        const f32 px = std::abs(MsToX(view, edge) - x);
        if (px <= radiusPx && (best.px < 0.0f || px < best.px))
            best = Snap{edge, px};
    }
    return best;
}

} // namespace clipbars

namespace {

using clipbars::MsToX;
using clipbars::XToMs;

constexpr f32 kEdgePx = 5.0f;
constexpr f32 kMagnetPx = 8.0f;
constexpr f32 kClickSlack = 3.0f;

ImU32 WithAlpha(ImU32 color, f32 alpha) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    c.w *= alpha;
    return ImGui::ColorConvertFloat4ToU32(c);
}

ImU32 Shade(ImU32 color, f32 factor) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    c.x = std::min(c.x * factor, 1.0f);
    c.y = std::min(c.y * factor, 1.0f);
    c.z = std::min(c.z * factor, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(c);
}

/// Seconds as a ruler reads them: `1.25`, `10`.
void SecondsLabel(char* out, usize size, f64 ms) {
    std::snprintf(out, size, "%.3f", ms / 1000.0);
    char* end = out + std::strlen(out);
    while (end > out && end[-1] == '0')
        --end;
    if (end > out && end[-1] == '.')
        --end;
    *end = 0;
    // A tick a hair below zero reads as zero.
    if (std::strcmp(out, "-0") == 0) {
        out[0] = '0';
        out[1] = 0;
    }
}

struct Geometry {
    ImVec2 at;
    ImVec2 size;
    f32 rulerBottom = 0.0f;
    f32 rowHeight = 0.0f;

    f32 RowTop(i32 row) const {
        return rulerBottom + static_cast<f32>(row) * rowHeight;
    }
    ImVec2 BarMin(const clipbars::View& view, i32 row, const ClipBar& bar) const {
        return ImVec2(MsToX(view, bar.startMs), RowTop(row) + 3.0f);
    }
    ImVec2 BarMax(const clipbars::View& view, i32 row, const ClipBar& bar) const {
        return ImVec2(std::max(MsToX(view, bar.endMs), MsToX(view, bar.startMs) + 2.0f),
                      RowTop(row) + rowHeight - 3.0f);
    }
};

i32 RowOf(std::span<const ClipBar> bars, i32 index) {
    const i32 row = bars[static_cast<usize>(index)].row;
    return row >= 0 ? row : index;
}

/// A marker's glyph, half its width either side of its moment.
constexpr f32 kMarkerPx = 6.0f;

/// The part of row @p row's bar under @p p.
BarPart HitBar(const Geometry& g, const clipbars::View& view, i32 row, const ClipBar& bar, ImVec2 p) {
    const ImVec2 lo = g.BarMin(view, row, bar);
    const ImVec2 hi = g.BarMax(view, row, bar);
    if (bar.marker) {
        const f32 x = MsToX(view, bar.startMs);
        return p.y >= lo.y && p.y <= hi.y && std::abs(p.x - x) <= kMarkerPx ? BarPart::Body : BarPart::None;
    }
    if (p.y < lo.y || p.y > hi.y || p.x < lo.x - kEdgePx || p.x > hi.x + kEdgePx)
        return BarPart::None;
    // The blend handles ride the bar's top edge.
    if (bar.blends && p.y < lo.y + (hi.y - lo.y) * 0.45f) {
        const f32 in = MsToX(view, bar.startMs + bar.blendInMs);
        const f32 out = MsToX(view, bar.endMs - bar.blendOutMs);
        if (bar.blendsIn && std::abs(p.x - in) <= kEdgePx && p.x > lo.x + 1.0f)
            return BarPart::BlendIn;
        if (std::abs(p.x - out) <= kEdgePx && p.x < hi.x - 1.0f)
            return BarPart::BlendOut;
    }
    if (bar.startEdge && std::abs(p.x - lo.x) <= kEdgePx)
        return BarPart::Start;
    if (bar.endEdge && std::abs(p.x - hi.x) <= kEdgePx)
        return BarPart::End;
    if (p.x >= lo.x && p.x <= hi.x)
        return BarPart::Body;
    return BarPart::None;
}

void DrawRuler(ImDrawList* dl, const Geometry& g, const clipbars::View& view, const ClipBarsInput& in) {
    const ImVec2 lo = g.at;
    const ImVec2 hi(g.at.x + g.size.x, g.rulerBottom);
    dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const f64 major = clipbars::MajorStepMs(view, in.minLabelSpacing);
    const f64 minor = major / (major >= 1000.0 && std::fmod(major, 5000.0) != 0.0 ? 4.0 : 5.0);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 grid = ImGui::GetColorU32(ImGuiCol_Border, 0.35f);
    const f64 first = std::floor(view.t0 / minor) * minor;
    for (f64 t = first; t <= view.t1; t += minor) {
        const f32 x = MsToX(view, t);
        const bool isMajor = std::abs(std::remainder(t, major)) < minor * 0.01;
        dl->AddLine(ImVec2(x, hi.y - (isMajor ? 7.0f : 3.0f)), ImVec2(x, hi.y), ink);
        if (!isMajor)
            continue;
        dl->AddLine(ImVec2(x, hi.y), ImVec2(x, g.at.y + g.size.y), grid);
        char label[32];
        SecondsLabel(label, sizeof(label), t);
        dl->AddText(ImVec2(x + 3.0f, lo.y + 1.0f), ink, label);
    }
    dl->AddLine(ImVec2(lo.x, hi.y - 0.5f), ImVec2(hi.x, hi.y - 0.5f), ImGui::GetColorU32(ImGuiCol_Border));
}

/// A small triangle pointing left (@p dir -1) or right (+1) with its tip at @p tip.
void Arrow(ImDrawList* dl, ImVec2 tip, f32 size, f32 dir, ImU32 color) {
    dl->AddTriangleFilled(tip, ImVec2(tip.x - dir * size, tip.y - size * 0.7f),
                          ImVec2(tip.x - dir * size, tip.y + size * 0.7f), color);
}

/// @p x, or the first whole number of @p step on from it that is in sight of @p left.
f32 InSight(f32 x, f32 step, f32 left) {
    return x + std::floor(std::max(left - x, 0.0f) / step) * step;
}

/// A dashed rectangle: what a derived bar is outlined with, between @p left and @p right.
void DashedRect(ImDrawList* dl, ImVec2 lo, ImVec2 hi, f32 left, f32 right, ImU32 color) {
    constexpr f32 kDash = 4.0f;
    for (f32 x = InSight(lo.x, kDash * 2.0f, left); x < std::min(hi.x, right); x += kDash * 2.0f) {
        dl->AddLine(ImVec2(x, lo.y), ImVec2(std::min(x + kDash, hi.x), lo.y), color);
        dl->AddLine(ImVec2(x, hi.y), ImVec2(std::min(x + kDash, hi.x), hi.y), color);
    }
    for (f32 y = lo.y; y < hi.y; y += kDash * 2.0f) {
        dl->AddLine(ImVec2(lo.x, y), ImVec2(lo.x, std::min(y + kDash, hi.y)), color);
        dl->AddLine(ImVec2(hi.x, y), ImVec2(hi.x, std::min(y + kDash, hi.y)), color);
    }
}

void DrawBar(ImDrawList* dl, const Geometry& g, const clipbars::View& view, i32 row, const ClipBar& bar,
             bool hoveredRow, BarPart hoveredPart, bool dragging) {
    const ImVec2 lo = g.BarMin(view, row, bar);
    const ImVec2 hi = g.BarMax(view, row, bar);
    const f32 alpha = bar.dimmed ? 0.35f : 1.0f;
    const f32 rounding = 3.0f;
    // A moment: a diamond on it, and its label after.
    if (bar.marker) {
        const f32 x = MsToX(view, bar.startMs);
        const f32 mid = (lo.y + hi.y) * 0.5f;
        const f32 r = std::min(kMarkerPx, (hi.y - lo.y) * 0.5f);
        const ImU32 ink = WithAlpha(bar.color, alpha);
        dl->AddQuadFilled(ImVec2(x, mid - r), ImVec2(x + r, mid), ImVec2(x, mid + r), ImVec2(x - r, mid), ink);
        if (bar.selected || hoveredRow)
            dl->AddQuad(ImVec2(x, mid - r), ImVec2(x + r, mid), ImVec2(x, mid + r), ImVec2(x - r, mid),
                        IM_COL32(255, 255, 255, 255), bar.selected ? 2.0f : 1.0f);
        if (bar.label)
            dl->AddText(ImVec2(x + r + 3.0f, mid - ImGui::GetTextLineHeight() * 0.5f), WithAlpha(IM_COL32(255, 255, 255, 255), alpha),
                        bar.label);
        return;
    }
    const ImU32 fill = WithAlpha(bar.color, (bar.derived ? 0.38f : 0.78f) * alpha);
    dl->AddRectFilled(lo, hi, fill, rounding);
    dl->PushClipRect(lo, hi, true);
    const f32 left = g.at.x;
    const f32 right = g.at.x + g.size.x;

    // Where it holds: hatched, past its first cycle.
    if (bar.hold && bar.cycleMs > 0.0) {
        const f32 from = MsToX(view, bar.startMs + bar.cycleMs);
        if (from < hi.x) {
            dl->AddRectFilled(ImVec2(from, lo.y), hi, WithAlpha(IM_COL32(0, 0, 0, 255), 0.25f * alpha));
            const f32 h = hi.y - lo.y;
            for (f32 x = InSight(from - h, 7.0f, left - h); x < std::min(hi.x, right); x += 7.0f)
                dl->AddLine(ImVec2(std::max(x, from), lo.y + std::max(0.0f, from - x)), ImVec2(x + h, hi.y),
                            WithAlpha(IM_COL32(255, 255, 255, 255), 0.18f * alpha));
        }
    }
    // Each cycle's end.
    if (!bar.hold && bar.cycleMs > 0.0) {
        for (const f64 t : clipbars::CycleEnds(view, bar.startMs, bar.endMs, bar.cycleMs)) {
            const f32 x = MsToX(view, t);
            dl->AddLine(ImVec2(x, lo.y + 2.0f), ImVec2(x, hi.y - 2.0f),
                        WithAlpha(IM_COL32(255, 255, 255, 255), 0.45f * alpha), 1.5f);
        }
    }
    // How strongly it lays: a line inside the bar, filled below.
    if (bar.strength.size() >= 2) {
        const f32 top = lo.y + 2.0f;
        const f32 bottom = hi.y - 1.0f;
        std::vector<ImVec2> line;
        line.reserve(bar.strength.size());
        for (const ImVec2& p : bar.strength)
            line.emplace_back(MsToX(view, p.x), bottom - std::clamp(p.y, 0.0f, 1.0f) * (bottom - top));
        const ImU32 under = WithAlpha(IM_COL32(255, 255, 255, 255), 0.10f * alpha);
        for (usize i = 1; i < line.size(); ++i)
            dl->AddQuadFilled(line[i - 1], line[i], ImVec2(line[i].x, bottom), ImVec2(line[i - 1].x, bottom), under);
        dl->AddPolyline(line.data(), static_cast<int>(line.size()),
                        WithAlpha(IM_COL32(255, 255, 255, 255), 0.55f * alpha), 0, 1.25f);
    }
    // The label, and the badges after it.
    f32 textX = lo.x + 5.0f;
    const ImU32 ink = WithAlpha(IM_COL32(255, 255, 255, 255), alpha);
    const f32 badge = std::floor((hi.y - lo.y) * 0.22f);
    const f32 mid = (lo.y + hi.y) * 0.5f;
    if (bar.reversed) {
        Arrow(dl, ImVec2(textX, mid), badge, -1.0f, ink);
        Arrow(dl, ImVec2(textX + badge, mid), badge, -1.0f, ink);
        textX += badge * 2.0f + 5.0f;
    }
    if (bar.mirrored) {
        // Two triangles back to back across a line: the reflection.
        dl->AddLine(ImVec2(textX + badge + 1.0f, mid - badge), ImVec2(textX + badge + 1.0f, mid + badge), ink);
        Arrow(dl, ImVec2(textX, mid), badge, -1.0f, ink);
        Arrow(dl, ImVec2(textX + badge * 2.0f + 2.0f, mid), badge, 1.0f, ink);
        textX += badge * 2.0f + 8.0f;
    }
    if (bar.label)
        dl->AddText(ImVec2(textX, mid - ImGui::GetTextLineHeight() * 0.5f), ink, bar.label);
    dl->PopClipRect();

    // The outline: the selection white, else a darker edge; dashed for a
    // derived bar.
    if (bar.derived && !bar.selected)
        DashedRect(dl, lo, hi, left, right, WithAlpha(Shade(bar.color, 1.3f), alpha));
    else
        dl->AddRect(lo, hi, bar.selected ? WithAlpha(IM_COL32(255, 255, 255, 255), alpha) : Shade(bar.color, 0.55f),
                    rounding, 0, bar.selected ? 2.0f : 1.0f);
    // The ends a drag takes, lit while the pointer is on them.
    const ImU32 lit = IM_COL32(255, 255, 255, 230);
    if (hoveredRow && (hoveredPart == BarPart::Start || hoveredPart == BarPart::End)) {
        const f32 x = hoveredPart == BarPart::Start ? lo.x : hi.x;
        dl->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), lit, 3.0f);
    }
    // The blend handles: where each blend ends on the top edge, shown on the
    // row the pointer or the selection is on.
    if (bar.blends && (hoveredRow || bar.selected || dragging)) {
        const f32 size = std::max(4.0f, badge * 1.2f);
        const f32 in = std::max(MsToX(view, bar.startMs + bar.blendInMs), lo.x + size * 0.5f);
        const f32 out = std::min(MsToX(view, bar.endMs - bar.blendOutMs), hi.x - size * 0.5f);
        for (const auto& [x, part] : {std::pair{in, BarPart::BlendIn}, std::pair{out, BarPart::BlendOut}}) {
            if (part == BarPart::BlendIn && !bar.blendsIn)
                continue;
            const bool on = hoveredRow && hoveredPart == part;
            dl->AddTriangleFilled(ImVec2(x - size * 0.5f, lo.y), ImVec2(x + size * 0.5f, lo.y),
                                  ImVec2(x, lo.y + size * 0.8f), on ? lit : WithAlpha(lit, 0.7f * alpha));
        }
    }
}

} // namespace

ClipBarsResult ClipBars(const char* id, const ClipBarsInput& in, ClipBarsState& state, ImVec2 size) {
    ClipBarsResult out;
    ImGui::PushID(id);
    Geometry g;
    g.at = ImGui::GetCursorScreenPos();
    g.size = ImVec2(std::max(size.x, 8.0f), std::max(size.y, in.rulerHeight + 4.0f));
    g.rulerBottom = g.at.y + in.rulerHeight;
    g.rowHeight = in.rowHeight;
    ImGui::InvisibleButton("##clipbars", g.size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    out.hovered = hovered;
    clipbars::View& view = state.view;
    view.x0 = g.at.x;
    view.x1 = g.at.x + g.size.x;
    if (!state.fitted) {
        f64 end = in.lengthMs;
        f64 start = 0.0;
        for (const ClipBar& bar : in.rows) {
            end = std::max(end, bar.endMs);
            start = std::min(start, bar.startMs);
        }
        clipbars::Fit(view, start, end, 0.03f);
        state.fitted = true;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const i32 bars = static_cast<i32>(in.rows.size());
    const i32 rows = in.rowCount >= 0 ? in.rowCount : bars;

    // Under the pointer: the row, and the bar on it.
    if (hovered && mouse.y >= g.rulerBottom) {
        const i32 lane = static_cast<i32>(std::floor((mouse.y - g.rulerBottom) / g.rowHeight));
        if (lane >= 0 && lane < rows)
            out.hoveredLane = lane;
    }
    if (hovered && state.drag == ClipBarsState::Drag::None && out.hoveredLane >= 0) {
        // The last drawn wins, as it is the one on top.
        for (i32 b = bars - 1; b >= 0; --b) {
            if (RowOf(in.rows, b) != out.hoveredLane)
                continue;
            const BarPart part = HitBar(g, view, out.hoveredLane, in.rows[static_cast<usize>(b)], mouse);
            if (part != BarPart::None) {
                out.hoveredRow = b;
                out.hoveredPart = part;
                break;
            }
        }
    }
    // The dragged bar, while this frame's list still has it: an owner that
    // builds its bars from what the drag edits may have one fewer.
    if (state.drag == ClipBarsState::Drag::Bar && state.row < bars) {
        out.hoveredRow = state.row;
        out.hoveredPart = state.part;
    }
    // What a drag of each part will do, told by the pointer; a derived bar
    // takes none.
    const bool derivedHovered = out.hoveredRow >= 0 && in.rows[static_cast<usize>(out.hoveredRow)].derived;
    if (in.editable && !derivedHovered &&
        (out.hoveredPart == BarPart::Start || out.hoveredPart == BarPart::End ||
         out.hoveredPart == BarPart::BlendIn || out.hoveredPart == BarPart::BlendOut))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    else if (in.editable && !derivedHovered && out.hoveredPart == BarPart::Body && out.hoveredRow >= 0 &&
             in.rows[static_cast<usize>(out.hoveredRow)].movable)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    // The view: the wheel zooms about the pointer, Shift+wheel and a middle
    // drag pan.
    if (hovered && io.MouseWheel != 0.0f) {
        if (io.KeyShift)
            clipbars::Pan(view, io.MouseWheel * 40.0f);
        else
            clipbars::Zoom(view, XToMs(view, mouse.x), std::pow(0.85, static_cast<f64>(ui::ZoomWheel())));
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
        state.drag = ClipBarsState::Drag::Pan;
    if (state.drag == ClipBarsState::Drag::Pan) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle))
            clipbars::Pan(view, io.MouseDelta.x);
        else
            state.drag = ClipBarsState::Drag::None;
    }
    if (in.fromZero && view.t0 < 0.0) {
        view.t1 -= view.t0;
        view.t0 = 0.0;
    }

    const auto seekAt = [&](f32 x) {
        out.seek = true;
        out.seekMs = static_cast<f32>(std::clamp(XToMs(view, x), 0.0, static_cast<f64>(in.lengthMs)));
    };
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        state.pressAt = mouse;
        state.shift = io.KeyShift;
        if (out.hoveredRow >= 0 && (in.editable || in.rows[static_cast<usize>(out.hoveredRow)].derived)) {
            // A derived bar is pressed for its click alone: it never drags.
            state.drag = ClipBarsState::Drag::Press;
            state.row = out.hoveredRow;
            state.part = out.hoveredPart;
            state.pressed = in.rows[static_cast<usize>(out.hoveredRow)];
            if (state.pressed.derived || !in.editable)
                state.part = BarPart::None;
        } else if (out.hoveredRow >= 0) {
            out.clicked = out.hoveredRow;
        } else {
            state.drag = ClipBarsState::Drag::Scrub;
            out.clickedRow = out.hoveredLane;
            seekAt(mouse.x);
        }
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && out.hoveredRow >= 0)
        out.doubleClicked = out.hoveredRow;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && state.drag == ClipBarsState::Drag::None) {
        out.rightClickedMs = static_cast<f32>(XToMs(view, mouse.x));
        out.rightClickedRow = out.hoveredLane;
        if (out.hoveredRow >= 0)
            out.rightClicked = out.hoveredRow;
        else
            out.rightClickedEmpty = true;
    }
    if (state.drag == ClipBarsState::Drag::Scrub) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
            seekAt(mouse.x);
        else
            state.drag = ClipBarsState::Drag::None;
    }

    if (state.drag == ClipBarsState::Drag::Press || state.drag == ClipBarsState::Drag::Bar) {
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const ClipBar& from = state.pressed;
        bool dragPart = state.part != BarPart::None && (state.part != BarPart::Body || from.movable);
        if (state.drag == ClipBarsState::Drag::Press && down && dragPart) {
            const f32 dx = mouse.x - state.pressAt.x;
            const f32 dy = mouse.y - state.pressAt.y;
            if (dx * dx + dy * dy > kClickSlack * kClickSlack) {
                state.drag = ClipBarsState::Drag::Bar;
                out.began = true;
            }
        }
        if (state.drag == ClipBarsState::Drag::Bar) {
            const f64 delta = XToMs(view, mouse.x) - XToMs(view, state.pressAt.x);
            // Every edge a moved end may land on: the other bars', the
            // playhead and the output's ends.
            std::vector<f64> edges{0.0, static_cast<f64>(in.lengthMs), static_cast<f64>(in.playheadMs)};
            for (i32 r = 0; r < bars; ++r)
                if (r != state.row) {
                    edges.push_back(in.rows[static_cast<usize>(r)].startMs);
                    edges.push_back(in.rows[static_cast<usize>(r)].endMs);
                }
            const bool magnet = !io.KeyCtrl;
            state.snapped = false;
            const auto caught = [&](const clipbars::Snap& snap) {
                if (snap.px >= 0.0f) {
                    state.snapped = true;
                    state.snapMs = snap.ms;
                }
                return snap.ms;
            };
            out.part = state.part;
            out.row = state.row;
            out.rescale = state.shift;
            out.startMs = from.startMs;
            out.endMs = from.endMs;
            out.blendInMs = from.blendInMs;
            out.blendOutMs = from.blendOutMs;
            const f64 length = from.endMs - from.startMs;
            switch (state.part) {
            case BarPart::Body: {
                f64 shift = delta;
                if (magnet) {
                    const clipbars::Snap a = clipbars::Magnet(view, from.startMs + delta, edges, kMagnetPx);
                    const clipbars::Snap b = clipbars::Magnet(view, from.endMs + delta, edges, kMagnetPx);
                    if (a.px >= 0.0f && (b.px < 0.0f || a.px <= b.px))
                        shift = caught(a) - from.startMs;
                    else if (b.px >= 0.0f)
                        shift = caught(b) - from.endMs;
                }
                out.startMs = from.startMs + shift;
                out.endMs = from.endMs + shift;
                // Onto another row that takes it.
                if (from.reorderable && mouse.y >= g.rulerBottom && in.rowCount < 0) {
                    const i32 over = std::clamp(static_cast<i32>(std::floor((mouse.y - g.rulerBottom) / g.rowHeight)),
                                                0, rows - 1);
                    if (over != state.row && in.rows[static_cast<usize>(over)].reorderable)
                        out.targetRow = over;
                }
                break;
            }
            case BarPart::Start: {
                f64 at = from.startMs + delta;
                if (magnet)
                    at = caught(clipbars::Magnet(view, at, edges, kMagnetPx));
                out.startMs = std::min(at, from.endMs - 1.0);
                break;
            }
            case BarPart::End: {
                f64 at = from.endMs + delta;
                if (magnet)
                    at = caught(clipbars::Magnet(view, at, edges, kMagnetPx));
                out.endMs = std::max(at, from.startMs + 1.0);
                break;
            }
            case BarPart::BlendIn:
                out.blendInMs = std::clamp(from.blendInMs + delta, 0.0, length);
                break;
            case BarPart::BlendOut:
                out.blendOutMs = std::clamp(from.blendOutMs - delta, 0.0, length);
                break;
            case BarPart::None:
                break;
            }
            if (!down) {
                out.ended = true;
                state.drag = ClipBarsState::Drag::None;
                state.snapped = false;
            } else {
                out.moving = true;
                if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                    out.moving = false;
                    out.cancelled = true;
                    out.targetRow = -1;
                    state.drag = ClipBarsState::Drag::None;
                    state.snapped = false;
                }
            }
        } else if (!down) {
            // Released where it was pressed: a click.
            out.clicked = state.row;
            state.drag = ClipBarsState::Drag::None;
        }
    }

    // ---- Drawing ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(g.at.x + g.size.x, g.at.y + g.size.y);
    dl->PushClipRect(g.at, end, true);
    // The bars carry white labels and edges, so their ground stays a dark one.
    dl->AddRectFilled(ImVec2(g.at.x, g.rulerBottom), end, ui::StripColor());
    for (i32 r = 0; r < rows; ++r)
        if (r % 2 == 1)
            dl->AddRectFilled(ImVec2(g.at.x, g.RowTop(r)), ImVec2(end.x, g.RowTop(r) + g.rowHeight),
                              ui::StripRowColor());
    // Outside the output: before its start and past its end.
    const ImU32 outside = IM_COL32(0, 0, 0, 70);
    const f32 zeroX = MsToX(view, 0.0);
    const f32 lengthX = MsToX(view, in.lengthMs);
    if (zeroX > g.at.x)
        dl->AddRectFilled(ImVec2(g.at.x, g.rulerBottom), ImVec2(zeroX, end.y), outside);
    if (lengthX < end.x)
        dl->AddRectFilled(ImVec2(lengthX, g.rulerBottom), end, outside);
    DrawRuler(dl, g, view, in);
    const bool dragging = state.drag == ClipBarsState::Drag::Bar;
    // The row a dragged bar would change places with, and where it would sit.
    if (dragging && out.targetRow >= 0) {
        const f32 top = g.RowTop(out.targetRow);
        dl->AddRectFilled(ImVec2(g.at.x, top), ImVec2(end.x, top + g.rowHeight), IM_COL32(255, 255, 255, 22));
        ClipBar ghost = state.pressed;
        ghost.startMs = out.startMs;
        ghost.endMs = out.endMs;
        dl->AddRect(g.BarMin(view, out.targetRow, ghost), g.BarMax(view, out.targetRow, ghost),
                    IM_COL32(255, 255, 255, 160), 3.0f, 0, 1.5f);
    }
    for (i32 b = 0; b < bars; ++b)
        DrawBar(dl, g, view, RowOf(in.rows, b), in.rows[static_cast<usize>(b)], out.hoveredRow == b, out.hoveredPart,
                dragging && state.row == b);
    // The edge the magnet caught, through every row.
    if (dragging && state.snapped) {
        const f32 x = MsToX(view, state.snapMs);
        for (f32 y = g.rulerBottom; y < end.y; y += 6.0f)
            dl->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + 3.0f, end.y)), IM_COL32(255, 220, 90, 220), 1.0f);
    }
    // The playhead: a line through every row, and its flag on the ruler.
    const f32 px = MsToX(view, in.playheadMs);
    const ImU32 red = IM_COL32(230, 40, 40, 255);
    dl->AddLine(ImVec2(px, g.at.y), ImVec2(px, end.y), red, 2.0f);
    const f32 flag = std::floor(in.rulerHeight * 0.4f);
    dl->AddTriangleFilled(ImVec2(px - flag, g.at.y), ImVec2(px + flag, g.at.y), ImVec2(px, g.at.y + flag * 1.4f), red);
    if (in.note) {
        const ImVec2 text = ImGui::CalcTextSize(in.note);
        dl->AddText(ImVec2(g.at.x + (g.size.x - text.x) * 0.5f, g.rulerBottom + (end.y - g.rulerBottom - text.y) * 0.5f),
                    ui::WellInkQuiet(), in.note);
    }
    dl->PopClipRect();
    ImGui::PopID();
    return out;
}

} // namespace whiteout::flakes::tools
