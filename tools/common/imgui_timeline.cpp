#include "imgui_timeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

namespace whiteout::flakes::tools {

// ---- The arithmetic -----------------------------------------------------------

namespace timeline {

namespace {

/// The axis's length in milliseconds, never zero.
f32 Span(const TimeAxis& axis) {
    return std::max(1.0f, static_cast<f32>(axis.durationMs));
}

constexpr std::array<u32, 13> kMajorSteps = {10,   25,   50,    100,   250,   500,  1000,
                                             2000, 5000, 10000, 15000, 30000, 60000};

/// The frame ruler's steps: 1, 2, 5, 10, 20, 50, ... frames.
constexpr u32 kFrameSteps = 18;
u32 FrameStep(u32 i) {
    constexpr u32 kMantissa[3] = {1, 2, 5};
    u32 step = kMantissa[i % 3];
    for (u32 k = 0; k < i / 3; ++k)
        step *= 10;
    return step;
}

f32 PxPerFrame(const TimeAxis& axis, u32 fps) {
    return (axis.x1 - axis.x0) / Span(axis) * 1000.0f / static_cast<f32>(std::max(1u, fps));
}

} // namespace

f32 MsToX(const TimeAxis& axis, f32 ms) {
    return axis.x0 + (axis.x1 - axis.x0) * (ms / Span(axis));
}

f32 XToMs(const TimeAxis& axis, f32 x) {
    const f32 width = axis.x1 - axis.x0;
    if (width <= 0.0f)
        return 0.0f;
    const f32 ms = (x - axis.x0) / width * Span(axis);
    return std::clamp(ms, 0.0f, static_cast<f32>(axis.durationMs));
}

u32 MajorStepMs(const TimeAxis& axis, f32 minLabelPx) {
    const f32 pxPerMs = (axis.x1 - axis.x0) / Span(axis);
    for (const u32 step : kMajorSteps)
        if (static_cast<f32>(step) * pxPerMs >= minLabelPx)
            return step;
    return kMajorSteps.back();
}

u32 MinorDivisions(u32 majorStepMs) {
    // Every step on the ladder divides into whole milliseconds this way: a
    // quarter of a 1 or a 2, a fifth of a 5 or a 25, a third of 15 and 30.
    switch (majorStepMs) {
    case 25:
    case 250:
    case 50:
    case 500:
    case 5000:
    case 10:
        return 5;
    case 15000:
    case 30000:
        return 3;
    default:
        return 4;
    }
}

u32 MajorStepFrames(const TimeAxis& axis, u32 fps, f32 minLabelPx) {
    const f32 px = PxPerFrame(axis, fps);
    for (u32 i = 0; i < kFrameSteps; ++i)
        if (static_cast<f32>(FrameStep(i)) * px >= minLabelPx)
            return FrameStep(i);
    return FrameStep(kFrameSteps - 1);
}

u32 MinorStepFrames(const TimeAxis& axis, u32 fps, u32 majorFrames, f32 minTickPx) {
    const f32 px = PxPerFrame(axis, fps);
    for (u32 i = 0; i < kFrameSteps && FrameStep(i) < majorFrames; ++i)
        if (majorFrames % FrameStep(i) == 0 && static_cast<f32>(FrameStep(i)) * px >= minTickPx)
            return FrameStep(i);
    return std::max(1u, majorFrames);
}

u32 SnapMs(f32 ms, f32 stepMs, bool snap) {
    f32 t = std::max(ms, 0.0f);
    if (snap && stepMs > 0.0f)
        t = std::round(t / stepMs) * stepMs;
    return static_cast<u32>(std::lround(t));
}

u32 StepMs(u32 ms, i32 direction, f32 stepMs, bool snap, u32 durationMs) {
    if (direction == 0)
        return std::min(ms, durationMs);
    i64 next = static_cast<i64>(ms) + (direction > 0 ? 1 : -1);
    if (snap && stepMs > 0.0f) {
        // The next multiple of the step that lands on another whole
        // millisecond: 1/30 s lands on 33 and 67, and 33 is short of the first.
        const auto at = [&](i64 n) { return std::llround(static_cast<f64>(n) * stepMs); };
        i64 n = static_cast<i64>(std::floor(static_cast<f64>(ms) / stepMs));
        if (direction > 0) {
            while (at(n) <= static_cast<i64>(ms))
                ++n;
        } else {
            n += 2;
            while (at(n) >= static_cast<i64>(ms))
                --n;
        }
        next = at(n);
    }
    return static_cast<u32>(std::clamp<i64>(next, 0, durationMs));
}

i32 MoveOffsetMs(f32 rawOffsetMs, f32 stepMs, bool snap, u32 earliestMs, u32 latestMs,
                 u32 durationMs, u32 anchorMs) {
    f32 offset = rawOffsetMs;
    if (snap && stepMs > 0.0f) {
        const f32 anchor = static_cast<f32>(anchorMs);
        offset = std::round((anchor + offset) / stepMs) * stepMs - anchor;
    }
    const i64 whole = std::lround(offset);
    const i64 lo = -static_cast<i64>(earliestMs);
    const i64 hi = static_cast<i64>(durationMs) - static_cast<i64>(latestMs);
    return static_cast<i32>(std::clamp<i64>(whole, lo, std::max(lo, hi)));
}

i32 NearestColumn(const TimeAxis& axis, std::span<const u32> columnMs, f32 x, f32 radiusPx) {
    i32 best = -1;
    f32 bestDistance = radiusPx;
    for (usize i = 0; i < columnMs.size(); ++i) {
        const f32 distance = std::abs(MsToX(axis, static_cast<f32>(columnMs[i])) - x);
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = static_cast<i32>(i);
        }
    }
    return best;
}

std::vector<u32> KeyWidths(const TimeAxis& axis, std::span<const u32> columnMs, u32 maxWidthPx) {
    const u32 widest = std::max(1u, maxWidthPx);
    std::vector<u32> widths(columnMs.size(), widest);
    for (usize i = 0; i < columnMs.size(); ++i) {
        const f32 x = MsToX(axis, static_cast<f32>(columnMs[i]));
        f32 gap = static_cast<f32>(widest) + 1.0f;
        if (i > 0)
            gap = std::min(gap, x - MsToX(axis, static_cast<f32>(columnMs[i - 1])));
        if (i + 1 < columnMs.size())
            gap = std::min(gap, MsToX(axis, static_cast<f32>(columnMs[i + 1])) - x);
        // A pixel of background between neighbours, so each reads on its own.
        widths[i] = static_cast<u32>(std::clamp<f32>(std::floor(gap) - 1.0f, 1.0f, static_cast<f32>(widest)));
    }
    return widths;
}

ColumnRange ColumnsInRange(std::span<const u32> columnMs, f32 fromMs, f32 toMs) {
    const f32 lo = std::min(fromMs, toMs);
    const f32 hi = std::max(fromMs, toMs);
    ColumnRange range;
    range.first = static_cast<usize>(
        std::lower_bound(columnMs.begin(), columnMs.end(), lo,
                         [](u32 ms, f32 t) { return static_cast<f32>(ms) < t; }) -
        columnMs.begin());
    range.end = static_cast<usize>(
        std::upper_bound(columnMs.begin(), columnMs.end(), hi,
                         [](f32 t, u32 ms) { return t < static_cast<f32>(ms); }) -
        columnMs.begin());
    range.end = std::max(range.end, range.first);
    return range;
}

} // namespace timeline

// ---- The widgets --------------------------------------------------------------

namespace {

using timeline::TimeAxis;

enum class Gesture : u8 { None, SliderScrub, RulerScrub, Pending, Marquee, Move };

struct GestureState {
    ImGuiID owner = 0;
    Gesture gesture = Gesture::None;
    f32 pressX = 0.0f;
    f32 pressMs = 0.0f;
    i32 pressColumn = -1;
    bool pressSelected = false;
    bool ctrl = false;
    bool shift = false;
};
GestureState s_gesture;

/// How far the pointer travels before a press on the keys is a drag.
constexpr f32 kDragThreshold = 4.0f;
/// The closest a frame ruler draws its minor ticks.
constexpr f32 kMinTickSpacing = 5.0f;

ImVec2 Add(ImVec2 a, ImVec2 b) {
    return ImVec2(a.x + b.x, a.y + b.y);
}

/// @p ms as the ruler labels it: seconds, with no trailing zeros.
void FormatSeconds(char* out, usize size, u32 ms) {
    std::snprintf(out, size, "%g", static_cast<double>(ms) / 1000.0);
}

} // namespace

TimeSliderResult TimeSlider(const char* id, u32 playheadMs, u32 durationMs, const char* label,
                            ImVec2 size) {
    TimeSliderResult result;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1 = Add(p0, size);
    ImGui::InvisibleButton(id, size);
    const ImGuiID self = ImGui::GetItemID();
    result.hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();

    const f32 arrowW = size.y;
    const f32 groove0 = p0.x + arrowW;
    const f32 groove1 = std::max(p1.x - arrowW, groove0 + 1.0f);
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 labelW = ImGui::CalcTextSize(label).x;
    const f32 handleW =
        std::clamp(labelW + style.FramePadding.x * 2.0f, size.y * 3.0f, groove1 - groove0);
    const TimeAxis axis{groove0 + handleW * 0.5f, groove1 - handleW * 0.5f, durationMs};
    const ImVec2 mouse = ImGui::GetIO().MousePos;

    if (ImGui::IsItemActivated()) {
        result.pressed = true;
        if (mouse.x < groove0) {
            result.step = -1;
        } else if (mouse.x > groove1) {
            result.step = 1;
        } else {
            s_gesture = {};
            s_gesture.owner = self;
            s_gesture.gesture = Gesture::SliderScrub;
        }
    }
    if (s_gesture.owner == self && s_gesture.gesture == Gesture::SliderScrub) {
        if (active) {
            result.seek = true;
            result.ms = timeline::XToMs(axis, mouse.x);
        } else {
            s_gesture = {};
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 rounding = style.FrameRounding;
    dl->AddRectFilled(ImVec2(groove0, p0.y), ImVec2(groove1, p1.y),
                      ImGui::GetColorU32(ImGuiCol_FrameBg), rounding);
    // The arrows at either end, which step the playhead.
    const f32 half = size.y * 0.22f;
    const f32 cy = (p0.y + p1.y) * 0.5f;
    const bool overBack = result.hovered && mouse.x < groove0;
    const bool overOn = result.hovered && mouse.x > groove1;
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 lit = ImGui::GetColorU32(ImGuiCol_Text);
    const f32 backX = p0.x + arrowW * 0.5f;
    const f32 onX = p1.x - arrowW * 0.5f;
    dl->AddTriangleFilled(ImVec2(backX - half, cy), ImVec2(backX + half * 0.7f, cy - half),
                          ImVec2(backX + half * 0.7f, cy + half), overBack ? lit : dim);
    dl->AddTriangleFilled(ImVec2(onX + half, cy), ImVec2(onX - half * 0.7f, cy + half),
                          ImVec2(onX - half * 0.7f, cy - half), overOn ? lit : dim);

    // The handle is the playhead, labelled with where it is.
    const f32 hx = timeline::MsToX(axis, static_cast<f32>(std::min(playheadMs, durationMs)));
    const ImVec2 h0(hx - handleW * 0.5f, p0.y + 1.0f);
    const ImVec2 h1(hx + handleW * 0.5f, p1.y - 1.0f);
    const bool grabbing = s_gesture.owner == self && s_gesture.gesture == Gesture::SliderScrub;
    dl->AddRectFilled(h0, h1,
                      ImGui::GetColorU32(grabbing ? ImGuiCol_ButtonActive
                                                  : (result.hovered ? ImGuiCol_ButtonHovered
                                                                    : ImGuiCol_Button)),
                      rounding);
    dl->AddText(ImVec2(std::floor(hx - labelW * 0.5f),
                       std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)),
                lit, label);
    return result;
}

TrackBarResult TrackBar(const char* id, u32 playheadMs, u32 durationMs,
                        std::span<const TimelineColumn> columns, const TrackBarStyle& style,
                        ImVec2 size) {
    TrackBarResult result;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1 = Add(p0, size);
    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImGuiID self = ImGui::GetItemID();
    result.hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    // The keys at either end are drawn whole, so the axis stops short of them.
    const f32 keyHalf = std::clamp(size.y * 0.09f, 3.0f, 6.0f);
    const TimeAxis axis{p0.x + keyHalf + 2.0f, p1.x - keyHalf - 2.0f, durationMs};
    const f32 rulerBottom = p0.y + std::min(style.rulerHeight, size.y);
    std::vector<u32> times;
    times.reserve(columns.size());
    for (const TimelineColumn& column : columns)
        times.push_back(column.ms);
    const bool inKeys = result.hovered && mouse.y >= rulerBottom;
    if (inKeys)
        result.hoveredColumn = timeline::NearestColumn(axis, times, mouse.x, keyHalf + 2.0f);

    // ---- Input ----
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        result.pressed = true;
        s_gesture = {};
        s_gesture.owner = self;
        s_gesture.pressX = mouse.x;
        s_gesture.pressMs = timeline::XToMs(axis, mouse.x);
        s_gesture.ctrl = io.KeyCtrl;
        s_gesture.shift = io.KeyShift;
        if (mouse.y < rulerBottom || !style.editable) {
            s_gesture.gesture = Gesture::RulerScrub;
        } else {
            s_gesture.gesture = Gesture::Pending;
            s_gesture.pressColumn = result.hoveredColumn;
            s_gesture.pressSelected =
                result.hoveredColumn >= 0 && columns[static_cast<usize>(result.hoveredColumn)].selected;
        }
    }
    if (result.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        result.pressed = true;
        result.rightClicked = true;
        result.rightClickedColumn = style.editable ? result.hoveredColumn : -1;
        result.ctrl = io.KeyCtrl;
        result.shift = io.KeyShift;
    }
    if (style.editable && inKeys && result.hoveredColumn >= 0 &&
        ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        result.doubleClickedColumn = result.hoveredColumn;

    const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (s_gesture.owner == self) {
        const f32 msPerPx =
            std::max(1.0f, static_cast<f32>(durationMs)) / std::max(1.0f, axis.x1 - axis.x0);
        switch (s_gesture.gesture) {
        case Gesture::RulerScrub:
            if (held) {
                result.seek = true;
                result.seekMs = timeline::XToMs(axis, mouse.x);
            } else {
                s_gesture = {};
            }
            break;
        case Gesture::Pending:
            if (!held) {
                if (s_gesture.pressColumn >= 0)
                    result.clickedColumn = s_gesture.pressColumn;
                else
                    result.clickedEmpty = true;
                result.ctrl = s_gesture.ctrl;
                result.shift = s_gesture.shift;
                s_gesture = {};
            } else if (std::abs(mouse.x - s_gesture.pressX) > kDragThreshold) {
                // Ctrl at the press makes the gesture a selection and never a
                // move (§6.2); a drag off an unselected column or an empty
                // stretch is a marquee.
                if (s_gesture.pressColumn >= 0 && s_gesture.pressSelected && !s_gesture.ctrl) {
                    s_gesture.gesture = Gesture::Move;
                    result.moveBegan = true;
                    result.moveColumn = s_gesture.pressColumn;
                } else {
                    s_gesture.gesture = Gesture::Marquee;
                }
            }
            break;
        default:
            break;
        }
        if (s_gesture.owner == self && s_gesture.gesture == Gesture::Move) {
            result.moving = true;
            result.copy = s_gesture.shift;
            result.invertSnap = io.KeyCtrl;
            result.moveMs = (mouse.x - s_gesture.pressX) * msPerPx;
            if (!held) {
                result.moveEnded = true;
                s_gesture = {};
            }
        } else if (s_gesture.owner == self && s_gesture.gesture == Gesture::Marquee) {
            result.marquee = true;
            result.ctrl = s_gesture.ctrl;
            result.shift = s_gesture.shift;
            result.marqueeFromMs = s_gesture.pressMs;
            result.marqueeToMs = timeline::XToMs(axis, mouse.x);
            if (!held) {
                result.marqueeEnded = true;
                s_gesture = {};
            }
        }
    }

    // ---- Drawing ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, ImVec2(p1.x, rulerBottom), ImGui::GetColorU32(ImGuiCol_FrameBg));
    dl->AddRectFilled(ImVec2(p0.x, rulerBottom), p1, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.55f));

    // The ruler: minor ticks, and a labelled major one every step, in seconds
    // or in frames.
    const ImU32 tick = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const f32 rulerH = rulerBottom - p0.y;
    const auto drawTick = [&](f32 ms, const char* label) {
        const f32 x = std::floor(timeline::MsToX(axis, ms)) + 0.5f;
        dl->AddLine(ImVec2(x, rulerBottom - (label ? rulerH * 0.55f : rulerH * 0.25f)),
                    ImVec2(x, rulerBottom), tick);
        if (label)
            dl->AddText(ImVec2(x + 2.0f, p0.y), tick, label);
    };
    char text[24];
    if (style.fps > 0) {
        const u32 major = timeline::MajorStepFrames(axis, style.fps, style.minLabelSpacing);
        const u32 minor = timeline::MinorStepFrames(axis, style.fps, major, kMinTickSpacing);
        const u64 frames = static_cast<u64>(durationMs) * style.fps / 1000;
        for (u64 f = 0; f <= frames; f += minor) {
            const bool isMajor = f % major == 0;
            if (isMajor)
                std::snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(f));
            drawTick(static_cast<f32>(static_cast<f64>(f) * 1000.0 / style.fps), isMajor ? text : nullptr);
        }
    } else {
        const u32 major = timeline::MajorStepMs(axis, style.minLabelSpacing);
        const u32 minor = std::max(1u, major / timeline::MinorDivisions(major));
        for (u32 t = 0; t <= durationMs; t += minor) {
            const bool isMajor = t % major == 0;
            if (isMajor)
                FormatSeconds(text, sizeof(text), t);
            drawTick(static_cast<f32>(t), isMajor ? text : nullptr);
            if (durationMs - t < minor)
                break;
        }
    }

    // The columns: a key's colour is what it holds, in stripes when it holds
    // more than one kind, white when selected. Close keys narrow, down to a
    // line each, as Max draws them.
    const f32 keyTop = rulerBottom + (p1.y - rulerBottom) * 0.2f;
    const f32 keyBottom = p1.y - (p1.y - rulerBottom) * 0.2f;
    const std::vector<u32> widths =
        timeline::KeyWidths(axis, times, static_cast<u32>(std::lround(keyHalf * 2.0f)));
    for (usize c = 0; c < columns.size(); ++c) {
        const TimelineColumn& column = columns[c];
        const u32 w = widths[c];
        const f32 left = std::floor(timeline::MsToX(axis, static_cast<f32>(column.ms))) -
                         static_cast<f32>((w - 1) / 2);
        const ImVec2 k0(left, keyTop);
        const ImVec2 k1(left + static_cast<f32>(w), keyBottom);
        if (column.selected) {
            dl->AddRectFilled(k0, k1, style.selected, 1.0f);
        } else {
            i32 kinds[3];
            i32 count = 0;
            for (i32 k = 0; k < 3; ++k)
                if (column.kinds & (1u << k))
                    kinds[count++] = k;
            if (count == 0)
                kinds[count++] = 0;
            // Side by side while there is room for each, stacked once there is not.
            const bool across = w >= 3u * static_cast<u32>(count);
            const f32 stripe = (across ? k1.x - k0.x : k1.y - k0.y) / static_cast<f32>(count);
            for (i32 i = 0; i < count; ++i) {
                const f32 a = stripe * static_cast<f32>(i);
                const f32 b = stripe * static_cast<f32>(i + 1);
                dl->AddRectFilled(across ? ImVec2(k0.x + a, k0.y) : ImVec2(k0.x, k0.y + a),
                                  across ? ImVec2(k0.x + b, k1.y) : ImVec2(k1.x, k0.y + b),
                                  style.kinds[kinds[i]]);
            }
        }
        if (column.overwritten)
            dl->AddRect(ImVec2(k0.x - 2.0f, k0.y - 2.0f), ImVec2(k1.x + 2.0f, k1.y + 2.0f),
                        style.overwrite, 1.0f, 0, 2.0f);
    }

    const f32 textH = ImGui::GetTextLineHeight();
    const f32 keysMid = (rulerBottom + p1.y) * 0.5f;
    if (columns.empty() && style.emptyText) {
        const f32 w = ImGui::CalcTextSize(style.emptyText).x;
        dl->AddText(ImVec2(std::floor((p0.x + p1.x - w) * 0.5f), std::floor(keysMid - textH * 0.5f)),
                    tick, style.emptyText);
    }
    if (style.note) {
        const f32 w = ImGui::CalcTextSize(style.note).x;
        dl->AddText(ImVec2(std::floor(p1.x - w - 6.0f), std::floor(keysMid - textH * 0.5f)), tick,
                    style.note);
    }

    if (result.marquee) {
        const f32 a = timeline::MsToX(axis, result.marqueeFromMs);
        const f32 b = timeline::MsToX(axis, result.marqueeToMs);
        const ImVec2 m0(std::min(a, b), rulerBottom + 1.0f);
        const ImVec2 m1(std::max(a, b), p1.y - 1.0f);
        dl->AddRectFilled(m0, m1, ImGui::GetColorU32(ImGuiCol_ButtonActive, 0.18f));
        dl->AddRect(m0, m1, ImGui::GetColorU32(ImGuiCol_ButtonActive, 0.7f));
    }

    // The playhead, through the ruler and the keys, with its mark on the ruler.
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const f32 px = std::floor(timeline::MsToX(axis, static_cast<f32>(std::min(playheadMs, durationMs)))) + 0.5f;
    dl->AddLine(ImVec2(px, p0.y), ImVec2(px, p1.y), accent, 2.0f);
    const f32 mark = std::max(3.0f, rulerH * 0.3f);
    dl->AddTriangleFilled(ImVec2(px - mark, p0.y), ImVec2(px + mark, p0.y), ImVec2(px, p0.y + mark),
                          accent);
    dl->PopClipRect();
    return result;
}

void ResetTrackBar() {
    s_gesture = {};
}

bool TrackBarIsDragging() {
    return s_gesture.gesture == Gesture::SliderScrub || s_gesture.gesture == Gesture::RulerScrub ||
           s_gesture.gesture == Gesture::Marquee || s_gesture.gesture == Gesture::Move;
}

} // namespace whiteout::flakes::tools
