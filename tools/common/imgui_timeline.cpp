#include "imgui_timeline.h"

#include "imgui_palette.h"
#include "imgui_zoom_wheel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

namespace whiteout::flakes::tools {

// ---- The arithmetic -----------------------------------------------------------

namespace timeline {

namespace {

/// How much of its clip the axis shows, in milliseconds, never zero.
f32 Span(const TimeAxis& axis) {
    return std::max(1.0f, axis.view.Whole() ? static_cast<f32>(axis.durationMs) : axis.view.toMs - axis.view.fromMs);
}
f32 From(const TimeAxis& axis) {
    return axis.view.Whole() ? 0.0f : axis.view.fromMs;
}

/// The least a bar is zoomed in to, in milliseconds.
constexpr f32 kNarrowestView = 50.0f;
/// The room FitView leaves at either end and ShowInView in from it, as parts of
/// what is shown.
constexpr f32 kFitRoom = 0.08f;
constexpr f32 kEdgeRoom = 0.04f;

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
    return axis.x0 + (axis.x1 - axis.x0) * ((ms - From(axis)) / Span(axis));
}

f32 XToMs(const TimeAxis& axis, f32 x) {
    const f32 width = axis.x1 - axis.x0;
    if (width <= 0.0f)
        return 0.0f;
    const f32 ms = From(axis) + (x - axis.x0) / width * Span(axis);
    return std::clamp(ms, 0.0f, static_cast<f32>(axis.durationMs));
}

TimeView ZoomView(const TimeView& view, u32 durationMs, f32 pivotMs, f32 factor) {
    const f32 whole = static_cast<f32>(durationMs);
    const f32 from = view.Whole() ? 0.0f : view.fromMs;
    const f32 span = view.Whole() ? whole : view.toMs - view.fromMs;
    if (span <= 0.0f || factor <= 0.0f)
        return view;
    const f32 wanted = std::max(span * factor, std::min(kNarrowestView, whole));
    if (wanted >= whole)
        return {};
    const f32 at = std::clamp((pivotMs - from) / span, 0.0f, 1.0f);
    const f32 start = std::clamp(pivotMs - at * wanted, 0.0f, whole - wanted);
    return {start, start + wanted};
}

TimeView PanView(const TimeView& view, u32 durationMs, f32 byMs) {
    const f32 whole = static_cast<f32>(durationMs);
    const f32 span = view.toMs - view.fromMs;
    if (view.Whole() || span >= whole)
        return {};
    const f32 start = std::clamp(view.fromMs + byMs, 0.0f, whole - span);
    return {start, start + span};
}

TimeView ShowInView(const TimeView& view, u32 durationMs, f32 ms) {
    if (view.Whole() || (ms >= view.fromMs && ms <= view.toMs))
        return view;
    const f32 room = (view.toMs - view.fromMs) * kEdgeRoom;
    return PanView(view, durationMs, ms < view.fromMs ? ms - room - view.fromMs : ms + room - view.toMs);
}

TimeView FitView(f32 fromMs, f32 toMs, u32 durationMs) {
    const f32 whole = static_cast<f32>(durationMs);
    const f32 lo = std::min(fromMs, toMs);
    const f32 hi = std::max(fromMs, toMs);
    const f32 span = std::max((hi - lo) * (1.0f + 2.0f * kFitRoom), std::min(kNarrowestView, whole));
    if (span >= whole)
        return {};
    const f32 start = std::clamp((lo + hi - span) * 0.5f, 0.0f, whole - span);
    return {start, start + span};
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

u32 LaneCount(u8 lanes) {
    u32 count = 0;
    for (u32 k = 0; k < 3; ++k)
        count += (lanes >> k) & 1u;
    return std::max(1u, count);
}

i32 LaneOf(u8 lanes, u32 kind) {
    if (kind >= 3 || !(lanes & (1u << kind)))
        return -1;
    i32 row = 0;
    for (u32 k = 0; k < kind; ++k)
        row += (lanes >> k) & 1;
    return row;
}

u32 RangeGripAt(const TimeAxis& axis, u32 fromMs, u32 toMs, f32 x, f32 radiusPx) {
    const f32 toFrom = std::abs(x - MsToX(axis, static_cast<f32>(fromMs)));
    const f32 toTo = std::abs(x - MsToX(axis, static_cast<f32>(toMs)));
    if (toTo <= radiusPx && toTo <= toFrom)
        return 2;
    if (toFrom <= radiusPx)
        return 1;
    return 0;
}

i32 RowAt(f32 y, f32 top, f32 rowH, i32 firstRow, i32 rowCount) {
    if (y < top || rowH <= 0.0f)
        return -1;
    const i32 row = firstRow + static_cast<i32>(std::floor((y - top) / rowH));
    return row < rowCount ? row : -1;
}

RowSpan RowsCrossed(f32 y0, f32 y1, f32 top, f32 rowH, i32 firstRow, i32 rowCount) {
    RowSpan span;
    const f32 low = std::min(y0, y1);
    const f32 high = std::max(y0, y1);
    if (rowCount <= 0 || rowH <= 0.0f || high < top)
        return span;
    const auto rowOf = [&](f32 y) {
        return std::clamp(firstRow + static_cast<i32>(std::floor((std::max(y, top) - top) / rowH)), 0, rowCount - 1);
    };
    span.first = rowOf(low);
    span.last = rowOf(high);
    return span;
}

f32 ScaleFactor(f32 pivotMs, f32 grabbedMs, f32 toMs) {
    const f32 span = grabbedMs - pivotMs;
    if (std::abs(span) < 1e-3f)
        return 1.0f;
    return std::max(0.0f, (toMs - pivotMs) / span);
}

} // namespace timeline

// ---- The widgets --------------------------------------------------------------

namespace {

using timeline::TimeAxis;

enum class Gesture : u8 { None, SliderScrub, RulerScrub, Pending, Marquee, Move, RangeGrip, RangeSweep, ScaleGrip, Pan };

struct GestureState {
    ImGuiID owner = 0;
    Gesture gesture = Gesture::None;
    f32 pressX = 0.0f;
    f32 pressY = 0.0f;
    f32 pressMs = 0.0f;
    /// The same, past the clip's ends too (`FreeMs`): where a move began.
    f32 pressFreeMs = 0.0f;
    i32 pressColumn = -1;
    /// The dope sheet's row the press was on.
    i32 pressRow = -1;
    bool pressSelected = false;
    bool ctrl = false;
    bool shift = false;
    /// A range grip's or a scale grip's drag: the end that stays where it was.
    f32 fixedMs = 0.0f;
    /// A scale grip's: the end in hand, as it was on the press.
    f32 grabbedMs = 0.0f;
};
GestureState s_gesture;

/// What the pointer is over on the track bar: the column, which lights from
/// dark each time the pointer reaches another, and the time a press on the
/// ruler would seek to, kept so its tag can fade where it last stood.
struct HoverState {
    ImGuiID owner = 0;
    i32 column = -1;
    f32 lit = 0.0f;
    f32 seekMs = 0.0f;
};
HoverState s_hover;

/// How far the pointer travels before a press on the keys is a drag.
constexpr f32 kDragThreshold = 4.0f;
/// The closest a frame ruler draws its minor ticks.
constexpr f32 kMinTickSpacing = 5.0f;
/// How long a thing under the pointer takes to light, in seconds.
constexpr f32 kLight = 0.10f;
/// How far either side of a range's end its grip takes a press, in pixels.
constexpr f32 kRangeGripPx = 5.0f;
/// How far behind a playing playhead its wake reaches, in pixels.
constexpr f32 kWake = 44.0f;

ImVec2 Add(ImVec2 a, ImVec2 b) {
    return ImVec2(a.x + b.x, a.y + b.y);
}

/// @p a on its way to @p b. The grounds are mixed to an opaque colour rather
/// than washed over what is under them: the hosts blend in linear light, where
/// a few percent of white over a dark ground comes out several times that.
ImU32 Mixed(ImU32 a, ImU32 b, f32 t) {
    const ImVec4 from = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 to = ImGui::ColorConvertU32ToFloat4(b);
    t = std::clamp(t, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
                                                 from.z + (to.z - from.z) * t, from.w + (to.w - from.w) * t));
}

ImU32 Faded(ImU32 col, f32 by) {
    const f32 a = static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) * std::clamp(by, 0.0f, 1.0f);
    return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);
}

/// How far a thing is lit, 0-1, one frame nearer @p on. Kept in the window's
/// storage under @p key, and settled at once without @p motion.
f32 Lit(ImGuiID key, bool on, bool motion) {
    ImGuiStorage* memory = ImGui::GetStateStorage();
    const f32 target = on ? 1.0f : 0.0f;
    f32 value = memory->GetFloat(key, 0.0f);
    if (!motion) {
        value = target;
    } else {
        const f32 step = ImGui::GetIO().DeltaTime / kLight;
        value = target > value ? std::min(target, value + step) : std::max(target, value - step);
    }
    memory->SetFloat(key, value);
    return value * value * (3.0f - 2.0f * value);
}

/// The time under @p x, past either end of the clip too: what a drag has
/// travelled, whatever the bar has been moved along by meanwhile.
f32 FreeMs(const TimeAxis& axis, f32 x) {
    const f32 at0 = timeline::MsToX(axis, 0.0f);
    const f32 perMs = timeline::MsToX(axis, 1000.0f) - at0;
    return (x - at0) * 1000.0f / std::max(1e-6f, perMs);
}

/// What the pointer asks of the stretch shown, into @p result: the wheel (when it
/// @p zooms where the pointer is), a middle drag, and any other drag in hand
/// taken past either end, which brings on what lies there.
void SteerView(const TimeAxis& axis, ImGuiID self, bool zooms, TrackBarResult& result) {
    const ImGuiIO& io = ImGui::GetIO();
    const f32 mouseX = io.MousePos.x;
    const f32 msPerPx = FreeMs(axis, axis.x0 + 1.0f) - FreeMs(axis, axis.x0);
    const f32 shown = msPerPx * (axis.x1 - axis.x0);
    timeline::TimeView view = axis.view;
    if (result.hovered) {
        // Shift lays the wheel on its side, as ImGui's own scrolling has it.
        const f32 along = io.MouseWheelRequestAxisSwap ? io.MouseWheel : io.MouseWheelH;
        if (along != 0.0f)
            view = timeline::PanView(view, axis.durationMs, -along * 0.12f * shown);
        else if (zooms && io.MouseWheel != 0.0f)
            view = timeline::ZoomView(view, axis.durationMs, timeline::XToMs(axis, mouseX),
                                      std::pow(0.85f, ui::ZoomWheel()));
        if (s_gesture.gesture == Gesture::None && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
            s_gesture = {};
            s_gesture.owner = self;
            s_gesture.gesture = Gesture::Pan;
        }
    }
    if (s_gesture.owner == self && s_gesture.gesture == Gesture::Pan) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            view = timeline::PanView(view, axis.durationMs, -io.MouseDelta.x * msPerPx);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        } else {
            s_gesture = {};
        }
    } else if (s_gesture.owner == self && s_gesture.gesture != Gesture::None && s_gesture.gesture != Gesture::Pending) {
        const f32 past = mouseX < axis.x0 ? mouseX - axis.x0 : std::max(0.0f, mouseX - axis.x1);
        if (past != 0.0f)
            view = timeline::PanView(view, axis.durationMs,
                                     std::clamp(past, -80.0f, 80.0f) * msPerPx * std::min(io.DeltaTime * 6.0f, 1.0f));
    }
    result.viewChanged = !(view == axis.view);
    result.view = view;
}

/// @p ms as the ruler labels it: seconds, with no trailing zeros.
void FormatSeconds(char* out, usize size, u32 ms) {
    std::snprintf(out, size, "%g", static_cast<double>(ms) / 1000.0);
}

/// @p ms as the pointer's tag reads it, in the ruler's unit: seconds to the
/// millisecond, or a frame, whole when @p ms is the millisecond it lands on.
void FormatPointerTime(char* out, usize size, u32 ms, u32 fps) {
    if (fps == 0) {
        std::snprintf(out, size, "%.3f", static_cast<double>(ms) / 1000.0);
        return;
    }
    const f64 frame = static_cast<f64>(ms) * fps / 1000.0;
    const f64 whole = std::round(frame);
    const bool onFrame = std::llround(whole * 1000.0 / fps) == static_cast<i64>(ms);
    std::snprintf(out, size, onFrame ? "%.0f" : "%.2f", onFrame ? whole : frame);
}

/// The ruler from @p p0 down to @p rulerBottom: minor ticks, and a labelled
/// major one every step, in seconds or in frames. A major tick runs on down to
/// @p bottom as a faint rule, so a key is read against the time over it.
void DrawRuler(ImDrawList* dl, const TimeAxis& axis, ImVec2 p0, f32 rulerBottom, f32 bottom,
               const TrackBarStyle& style, ImU32 rulerGround, ImU32 well, ImU32 wellInk) {
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 minorTick = Mixed(rulerGround, ink, 0.28f);
    const ImU32 majorTick = Mixed(rulerGround, ink, 0.55f);
    const ImU32 labelInk = Mixed(rulerGround, ink, 0.78f);
    const ImU32 rule = Mixed(well, wellInk, 0.13f);
    const f32 rulerH = rulerBottom - p0.y;
    // What the axis shows, from the major tick before it: its label may reach in.
    const u32 first = static_cast<u32>(timeline::XToMs(axis, p0.x));
    const u32 last = static_cast<u32>(std::ceil(timeline::XToMs(axis, axis.x1 + (axis.x0 - p0.x))));
    const auto drawTick = [&](f32 ms, const char* label) {
        const f32 x = std::floor(timeline::MsToX(axis, ms)) + 0.5f;
        dl->AddLine(ImVec2(x, rulerBottom - (label ? rulerH * 0.5f : rulerH * 0.25f)),
                    ImVec2(x, rulerBottom), label ? majorTick : minorTick);
        if (label) {
            dl->AddLine(ImVec2(x, rulerBottom), ImVec2(x, bottom), rule);
            dl->AddText(ImVec2(x + 3.0f, p0.y), labelInk, label);
        }
    };
    char text[24];
    if (style.fps > 0) {
        const u32 major = timeline::MajorStepFrames(axis, style.fps, style.minLabelSpacing);
        const u32 minor = timeline::MinorStepFrames(axis, style.fps, major, kMinTickSpacing);
        const u64 frames = static_cast<u64>(last) * style.fps / 1000;
        for (u64 f = static_cast<u64>(first) * style.fps / 1000 / major * major; f <= frames; f += minor) {
            const bool isMajor = f % major == 0;
            if (isMajor)
                std::snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(f));
            drawTick(static_cast<f32>(static_cast<f64>(f) * 1000.0 / style.fps), isMajor ? text : nullptr);
        }
    } else {
        const u32 major = timeline::MajorStepMs(axis, style.minLabelSpacing);
        const u32 minor = std::max(1u, major / timeline::MinorDivisions(major));
        for (u32 t = first / major * major; t <= last; t += minor) {
            const bool isMajor = t % major == 0;
            if (isMajor)
                FormatSeconds(text, sizeof(text), t);
            drawTick(static_cast<f32>(t), isMajor ? text : nullptr);
            if (last - t < minor)
                break;
        }
    }
}

/// The playhead, through the ruler and what is under it: a head on the ruler
/// to find it by and to take hold of, and a wake behind it while it runs. Then,
/// while @p seeks, where a press would put it and the time there.
void DrawPlayhead(ImDrawList* dl, const TimeAxis& axis, ImVec2 p0, f32 rulerBottom, ImVec2 p1,
                  const TrackBarStyle& style, ImGuiID self, u32 playheadMs, bool scrubbing, bool seeks, f32 mouseX,
                  ImU32 well, ImU32 wellInk) {
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const u32 durationMs = axis.durationMs;
    const f32 rulerH = rulerBottom - p0.y;
    const f32 px = std::floor(timeline::MsToX(axis, static_cast<f32>(std::min(playheadMs, durationMs)))) + 0.5f;
    if (style.playing && px > p0.x) {
        const f32 from = std::max(p0.x, px - kWake);
        const ImU32 clear = Faded(accent, 0.0f);
        const ImU32 full = Faded(accent, 0.38f);
        dl->AddRectFilledMultiColor(ImVec2(from, rulerBottom), ImVec2(px, p1.y), clear, full, full, clear);
    }
    dl->AddLine(ImVec2(px, p0.y), ImVec2(px, p1.y), accent, 2.0f);
    const f32 headHalf = std::max(4.0f, std::floor(rulerH * 0.32f));
    const f32 shoulder = p0.y + std::floor(rulerH * 0.5f);
    const ImVec2 head[5] = {ImVec2(px - headHalf, p0.y), ImVec2(px + headHalf, p0.y), ImVec2(px + headHalf, shoulder),
                            ImVec2(px, shoulder + headHalf), ImVec2(px - headHalf, shoulder)};
    dl->AddConvexPolyFilled(head, 5, scrubbing ? Mixed(accent, IM_COL32_WHITE, 0.30f) : accent);
    dl->AddPolyline(head, 5, Mixed(accent, IM_COL32_BLACK, 0.45f), ImDrawFlags_Closed, 1.0f);

    if (seeks)
        s_hover.seekMs = static_cast<f32>(
            std::min(timeline::SnapMs(timeline::XToMs(axis, mouseX), style.hoverStepMs, style.hoverStepMs > 0.0f),
                     durationMs));
    if (const f32 shown = Lit(self + 1u, seeks, style.motion); shown > 0.0f) {
        char text[24];
        const f32 gx = std::floor(timeline::MsToX(axis, s_hover.seekMs)) + 0.5f;
        dl->AddLine(ImVec2(gx, p0.y), ImVec2(gx, rulerBottom), Faded(ink, 0.5f * shown));
        dl->AddLine(ImVec2(gx, rulerBottom), ImVec2(gx, p1.y), Faded(wellInk, 0.5f * shown));
        FormatPointerTime(text, sizeof(text), static_cast<u32>(s_hover.seekMs), style.fps);
        const ImVec2 textSize = ImGui::CalcTextSize(text);
        const f32 tagW = textSize.x + 10.0f;
        const f32 x0 = std::clamp(std::floor(gx - tagW * 0.5f), p0.x + 1.0f, std::max(p0.x + 1.0f, p1.x - 1.0f - tagW));
        const ImVec2 t0(x0, p0.y + 1.0f);
        const ImVec2 t1(x0 + tagW, rulerBottom - 1.0f);
        // A dark tag under either interface: it stands over the ruler's own text.
        const ImU32 tag = ui::LightInterface() ? well : Mixed(ground, IM_COL32_BLACK, 0.55f);
        dl->AddRectFilled(t0, t1, Faded(tag, shown), 3.0f);
        dl->AddRect(t0, t1, Faded(Mixed(accent, wellInk, 0.30f), shown), 3.0f);
        dl->AddText(ImVec2(x0 + 5.0f, std::floor((t0.y + t1.y - textSize.y) * 0.5f)), Faded(wellInk, shown), text);
    }
}

} // namespace

TimeSliderResult TimeSlider(const char* id, u32 playheadMs, u32 durationMs, const char* label,
                            ImVec2 size, bool motion, timeline::TimeView view) {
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
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const f32 cy = (p0.y + p1.y) * 0.5f;
    const f32 hx = timeline::MsToX(axis, static_cast<f32>(std::min(playheadMs, durationMs)));
    const bool overBack = result.hovered && mouse.x < groove0;
    const bool overOn = result.hovered && mouse.x > groove1;
    const bool grabbing = s_gesture.owner == self && s_gesture.gesture == Gesture::SliderScrub;

    // The groove: a well sunk into the strip, filled as far as the playhead has
    // come, so how much of the animation is behind it reads at a glance.
    const f32 inset = std::floor(size.y * 0.22f);
    const ImVec2 g0(groove0, p0.y + inset);
    const ImVec2 g1(groove1, p1.y - inset);
    const f32 grooveRound = (g1.y - g0.y) * 0.5f;
    const ImU32 well = ui::Sunk(ground);
    dl->AddRectFilled(g0, g1, well, grooveRound);
    if (hx > g0.x + grooveRound)
        dl->AddRectFilled(g0, ImVec2(hx, g1.y), Mixed(well, accent, 0.30f), grooveRound, ImDrawFlags_RoundCornersLeft);

    // What the bar under it shows of the clip, while that is a part.
    if (!view.Whole())
        dl->AddRectFilled(ImVec2(std::floor(timeline::MsToX(axis, view.fromMs)), p1.y - 2.0f),
                          ImVec2(std::ceil(timeline::MsToX(axis, view.toMs)), p1.y), Mixed(ground, accent, 0.75f), 1.0f);

    // The arrows at either end, which step the playhead.
    const auto arrow = [&](f32 x, f32 dir, f32 lit) {
        if (lit > 0.0f)
            dl->AddCircleFilled(ImVec2(x, cy), size.y * 0.46f,
                                Mixed(ground, ImGui::GetColorU32(ImGuiCol_ButtonHovered), lit * 0.30f), 20);
        const f32 half = size.y * 0.22f;
        dl->AddTriangleFilled(ImVec2(x + dir * half, cy), ImVec2(x - dir * half * 0.7f, cy + dir * half),
                              ImVec2(x - dir * half * 0.7f, cy - dir * half), Mixed(dim, ink, lit));
    };
    arrow(p0.x + arrowW * 0.5f, -1.0f, Lit(self + 1u, overBack, motion));
    arrow(p1.x - arrowW * 0.5f, 1.0f, Lit(self + 2u, overOn, motion));

    // The handle is the playhead, labelled with where it is.
    const f32 hot = Lit(self + 3u, grabbing || (result.hovered && !overBack && !overOn), motion);
    const ImVec2 h0(hx - handleW * 0.5f, p0.y + 1.0f);
    const ImVec2 h1(hx + handleW * 0.5f, p1.y - 1.0f);
    const f32 handleRound = (h1.y - h0.y) * 0.5f;
    const ImU32 body = grabbing ? accent : Mixed(ImGui::GetColorU32(ImGuiCol_Button), accent, 0.28f + 0.32f * hot);
    dl->AddRectFilled(h0, h1, body, handleRound);
    dl->AddRect(h0, h1, Mixed(body, IM_COL32_WHITE, 0.16f + 0.34f * hot), handleRound);
    dl->AddText(ImVec2(std::floor(hx - labelW * 0.5f),
                       std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)),
                ink, label);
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
    const TimeAxis axis{p0.x + keyHalf + 2.0f, p1.x - keyHalf - 2.0f, durationMs, style.view};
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
        s_gesture.pressFreeMs = FreeMs(axis, mouse.x);
        s_gesture.ctrl = io.KeyCtrl;
        s_gesture.shift = io.KeyShift;
        const u32 grip = style.ranged && mouse.y < rulerBottom
                             ? timeline::RangeGripAt(axis, style.rangeFromMs, style.rangeToMs, mouse.x, kRangeGripPx)
                             : 0;
        if (mouse.y < rulerBottom && io.KeyAlt) {
            s_gesture.gesture = Gesture::RangeSweep;
        } else if (grip != 0) {
            s_gesture.gesture = Gesture::RangeGrip;
            s_gesture.fixedMs = static_cast<f32>(grip == 1 ? style.rangeToMs : style.rangeFromMs);
        } else if (mouse.y < rulerBottom || !style.editable) {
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
    // A double click on the range's band clears it, and drops the scrub its
    // second press began.
    if (style.ranged && result.hovered && mouse.y < rulerBottom && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
        mouse.x >= timeline::MsToX(axis, static_cast<f32>(style.rangeFromMs)) &&
        mouse.x <= timeline::MsToX(axis, static_cast<f32>(style.rangeToMs))) {
        result.rangeCleared = true;
        s_gesture = {};
    }

    const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (s_gesture.owner == self) {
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
        case Gesture::RangeGrip:
        case Gesture::RangeSweep: {
            const f32 at = timeline::XToMs(axis, mouse.x);
            const f32 other = s_gesture.gesture == Gesture::RangeGrip ? s_gesture.fixedMs : s_gesture.pressMs;
            result.rangeChanged = true;
            result.rangeFromMs = std::min(other, at);
            result.rangeToMs = std::max(other, at);
            if (!held) {
                result.rangeEnded = true;
                s_gesture = {};
            }
            break;
        }
        default:
            break;
        }
        if (s_gesture.owner == self && s_gesture.gesture == Gesture::Move) {
            result.moving = true;
            result.copy = s_gesture.shift;
            result.invertSnap = io.KeyCtrl;
            result.moveMs = FreeMs(axis, mouse.x) - s_gesture.pressFreeMs;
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

    SteerView(axis, self, true, result);

    // ---- Drawing ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, p1, true);
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    // The ruler stands a shade proud of the strip and the keys lie in a well
    // under it, so the two bands part without a rule between them.
    const ImU32 rulerGround = Mixed(ground, ink, 0.08f);
    const ImU32 well = ui::WellColor();
    // What is drawn on the well is in its ink, which is the interface's own
    // only under the dark one.
    const ImU32 wellInk = ui::WellInk();
    dl->AddRectFilled(p0, ImVec2(p1.x, rulerBottom), rulerGround);
    dl->AddRectFilled(ImVec2(p0.x, rulerBottom), p1, well);

    // The play range: a band on the ruler between its ends. While a grip or a
    // sweep is in hand, where the pointer has it.
    const bool showRange = result.rangeChanged || (style.ranged && style.rangeFromMs < style.rangeToMs);
    const f32 rangeX0 =
        std::floor(timeline::MsToX(axis, result.rangeChanged ? result.rangeFromMs : static_cast<f32>(style.rangeFromMs))) +
        0.5f;
    const f32 rangeX1 =
        std::floor(timeline::MsToX(axis, result.rangeChanged ? result.rangeToMs : static_cast<f32>(style.rangeToMs))) +
        0.5f;
    if (showRange)
        dl->AddRectFilled(ImVec2(rangeX0, p0.y), ImVec2(rangeX1, rulerBottom), Mixed(rulerGround, accent, 0.30f));

    // The lanes: one for each kind shown, a breath of its colour, so an empty
    // one still says what would be keyed there.
    const u32 laneCount = timeline::LaneCount(style.lanes);
    const f32 bandH = p1.y - rulerBottom;
    const f32 laneH = std::max(
        2.0f, std::floor((bandH - 6.0f - static_cast<f32>(laneCount - 1)) / static_cast<f32>(laneCount)));
    const f32 lanesH = laneH * static_cast<f32>(laneCount) + static_cast<f32>(laneCount - 1);
    const f32 lanesTop = rulerBottom + std::floor((bandH - lanesH) * 0.5f);
    const auto laneTop = [&](i32 row) { return lanesTop + static_cast<f32>(row) * (laneH + 1.0f); };
    for (u32 k = 0; k < 3; ++k)
        if (const i32 row = timeline::LaneOf(style.lanes, k); row >= 0)
            dl->AddRectFilled(ImVec2(p0.x + 2.0f, laneTop(row)), ImVec2(p1.x - 2.0f, laneTop(row) + laneH),
                              Mixed(well, style.kinds[k], 0.14f), 2.0f);

    DrawRuler(dl, axis, p0, rulerBottom, p1.y, style, rulerGround, well, wellInk);
    const ImU32 quiet = ui::WellInkQuiet();

    // The column under the pointer lights from dark, and not while a drag is
    // under way: the pointer is then carrying something, not choosing.
    const bool choosing = s_gesture.gesture == Gesture::None || s_gesture.gesture == Gesture::Pending;
    const i32 hotColumn = choosing ? result.hoveredColumn : -1;
    if (s_hover.owner != self || s_hover.column != hotColumn) {
        s_hover.owner = self;
        s_hover.column = hotColumn;
        s_hover.lit = 0.0f;
    }
    s_hover.lit = style.motion ? std::min(1.0f, s_hover.lit + io.DeltaTime / kLight) : 1.0f;

    // The columns: a key is a mark in its kind's lane, in that kind's colour,
    // and white when selected. Close keys narrow, down to a line each, as Max
    // draws them. What stands behind a column says what it is to the pointer:
    // the accent for a selected one, a lift for the one a click would take.
    const std::vector<u32> widths =
        timeline::KeyWidths(axis, times, static_cast<u32>(std::lround(keyHalf * 2.0f)));
    for (usize c = 0; c < columns.size(); ++c) {
        const TimelineColumn& column = columns[c];
        const f32 w = static_cast<f32>(widths[c]);
        const f32 left = std::floor(timeline::MsToX(axis, static_cast<f32>(column.ms))) -
                         static_cast<f32>((widths[c] - 1) / 2);
        const bool hot = static_cast<i32>(c) == hotColumn;
        const ImVec2 b0(left - 2.0f, rulerBottom + 1.0f);
        const ImVec2 b1(left + w + 2.0f, p1.y - 1.0f);
        if (column.selected)
            dl->AddRectFilled(b0, b1, Mixed(well, accent, 0.40f), 2.0f);
        else if (hot)
            dl->AddRectFilled(b0, b1, Mixed(well, wellInk, 0.24f * s_hover.lit), 2.0f);
        const f32 round = w >= 4.0f ? 1.5f : 0.0f;
        bool drawn = false;
        for (u32 k = 0; k < 3; ++k) {
            const i32 row = (column.kinds & (1u << k)) ? timeline::LaneOf(style.lanes, k) : -1;
            if (row < 0)
                continue;
            const ImU32 col = column.selected ? style.selected
                                              : hot ? Mixed(style.kinds[k], IM_COL32_WHITE, 0.45f * s_hover.lit)
                                                    : style.kinds[k];
            dl->AddRectFilled(ImVec2(left, laneTop(row) + 1.0f), ImVec2(left + w, laneTop(row) + laneH - 1.0f),
                              col, round);
            drawn = true;
        }
        // A column of no kind the lanes show still has to be somewhere.
        if (!drawn)
            dl->AddRectFilled(ImVec2(left, lanesTop + 1.0f), ImVec2(left + w, lanesTop + lanesH - 1.0f),
                              column.selected ? style.selected : style.kinds[0], round);
        if (column.overwritten)
            dl->AddRect(ImVec2(left - 2.0f, lanesTop - 1.0f), ImVec2(left + w + 2.0f, lanesTop + lanesH + 1.0f),
                        style.overwrite, 1.0f, 0, 2.0f);
    }

    if (showRange) {
        // The keys outside the range sink toward the well, and each end stands
        // through the ruler as a grip, lit under the pointer or in hand. A
        // grip's reach is the same lit or not.
        const ImU32 shade = Faded(well, 0.55f);
        if (rangeX0 > p0.x)
            dl->AddRectFilled(ImVec2(p0.x, rulerBottom), ImVec2(rangeX0, p1.y), shade);
        if (rangeX1 < p1.x)
            dl->AddRectFilled(ImVec2(rangeX1, rulerBottom), p1, shade);
        const bool gripping = s_gesture.owner == self &&
                              (s_gesture.gesture == Gesture::RangeGrip || s_gesture.gesture == Gesture::RangeSweep);
        const u32 overGrip =
            result.hovered && mouse.y < rulerBottom && s_gesture.gesture == Gesture::None && style.ranged
                ? timeline::RangeGripAt(axis, style.rangeFromMs, style.rangeToMs, mouse.x, kRangeGripPx)
                : 0;
        if (overGrip != 0 || gripping)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        for (u32 end = 1; end <= 2; ++end) {
            const f32 x = end == 1 ? rangeX0 : rangeX1;
            const f32 lit = Lit(self + 4u + end, gripping || overGrip == end, style.motion);
            dl->AddRectFilled(ImVec2(x - 1.5f, p0.y), ImVec2(x + 1.5f, rulerBottom),
                              Mixed(accent, IM_COL32_WHITE, 0.35f * lit));
            dl->AddLine(ImVec2(x, rulerBottom), ImVec2(x, p1.y), Faded(accent, 0.55f));
        }
    }

    const f32 textH = ImGui::GetTextLineHeight();
    const f32 keysMid = (rulerBottom + p1.y) * 0.5f;
    if (columns.empty() && style.emptyText) {
        const f32 w = ImGui::CalcTextSize(style.emptyText).x;
        dl->AddText(ImVec2(std::floor((p0.x + p1.x - w) * 0.5f), std::floor(keysMid - textH * 0.5f)),
                    quiet, style.emptyText);
    }
    if (style.note) {
        // On a plate: the keys run under where it stands.
        const f32 w = ImGui::CalcTextSize(style.note).x;
        const ImVec2 at(std::floor(p1.x - w - 8.0f), std::floor(keysMid - textH * 0.5f));
        dl->AddRectFilled(ImVec2(at.x - 5.0f, at.y - 1.0f), ImVec2(at.x + w + 5.0f, at.y + textH + 1.0f), well,
                          3.0f);
        dl->AddText(at, Mixed(ui::LightInterface() ? well : rulerGround, wellInk, 0.78f), style.note);
    }

    if (result.marquee) {
        const f32 a = timeline::MsToX(axis, result.marqueeFromMs);
        const f32 b = timeline::MsToX(axis, result.marqueeToMs);
        const ImVec2 m0(std::min(a, b), rulerBottom + 1.0f);
        const ImVec2 m1(std::max(a, b), p1.y - 1.0f);
        dl->AddRectFilled(m0, m1, Faded(accent, 0.18f), 2.0f);
        dl->AddRect(m0, m1, Faded(accent, 0.8f), 2.0f);
    }

    DrawPlayhead(dl, axis, p0, rulerBottom, p1, style, self, playheadMs,
                 s_gesture.owner == self && s_gesture.gesture == Gesture::RulerScrub,
                 result.hovered && s_gesture.gesture == Gesture::None && (mouse.y < rulerBottom || !style.editable),
                 mouse.x, well, wellInk);
    dl->PopClipRect();
    return result;
}

// ---- The dope sheet ---------------------------------------------------------

KeyRowsResult KeyRows(const char* id, u32 playheadMs, u32 durationMs,
                      std::span<const std::span<const TimelineColumn>> rows, const KeyRowsStyle& sheet, ImVec2 size) {
    KeyRowsResult out;
    TrackBarResult& result = out.bar;
    const TrackBarStyle& style = sheet.bar;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1 = Add(p0, size);
    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImGuiID self = ImGui::GetItemID();
    result.hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    const f32 rowH = std::max(sheet.rowHeight, 6.0f);
    const f32 keyHalf = std::clamp(std::floor(rowH * 0.30f), 3.0f, 6.0f);
    const TimeAxis axis{p0.x + keyHalf + 2.0f, p1.x - keyHalf - 2.0f, durationMs, style.view};
    const f32 rulerBottom = p0.y + std::min(style.rulerHeight, size.y);
    const i32 rowCount = static_cast<i32>(rows.size());
    const i32 firstRow = std::clamp(sheet.firstRow, 0, std::max(0, rowCount - 1));
    const auto timesOf = [&](i32 row) {
        std::vector<u32> times;
        if (row >= 0 && row < rowCount)
            for (const TimelineColumn& column : rows[static_cast<usize>(row)])
                times.push_back(column.ms);
        return times;
    };
    const bool inRows = result.hovered && mouse.y >= rulerBottom;
    if (inRows) {
        out.hoveredRow = timeline::RowAt(mouse.y, rulerBottom, rowH, firstRow, rowCount);
        if (out.hoveredRow >= 0)
            result.hoveredColumn = timeline::NearestColumn(axis, timesOf(out.hoveredRow), mouse.x, keyHalf + 2.0f);
    }
    const bool scalable = sheet.scalable && style.editable && sheet.selectionFromMs < sheet.selectionToMs;

    // ---- Input ----
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        result.pressed = true;
        s_gesture = {};
        s_gesture.owner = self;
        s_gesture.pressX = mouse.x;
        s_gesture.pressY = mouse.y;
        s_gesture.pressMs = timeline::XToMs(axis, mouse.x);
        s_gesture.pressFreeMs = FreeMs(axis, mouse.x);
        s_gesture.ctrl = io.KeyCtrl;
        s_gesture.shift = io.KeyShift;
        const bool onRuler = mouse.y < rulerBottom;
        const u32 grip = style.ranged && onRuler
                             ? timeline::RangeGripAt(axis, style.rangeFromMs, style.rangeToMs, mouse.x, kRangeGripPx)
                             : 0;
        const u32 scaleGrip =
            scalable && onRuler && grip == 0
                ? timeline::RangeGripAt(axis, sheet.selectionFromMs, sheet.selectionToMs, mouse.x, kRangeGripPx)
                : 0;
        if (onRuler && io.KeyAlt) {
            s_gesture.gesture = Gesture::RangeSweep;
        } else if (grip != 0) {
            s_gesture.gesture = Gesture::RangeGrip;
            s_gesture.fixedMs = static_cast<f32>(grip == 1 ? style.rangeToMs : style.rangeFromMs);
        } else if (scaleGrip != 0) {
            // The other end stays; the grabbed one follows the pointer.
            s_gesture.gesture = Gesture::ScaleGrip;
            s_gesture.fixedMs = static_cast<f32>(scaleGrip == 1 ? sheet.selectionToMs : sheet.selectionFromMs);
            s_gesture.grabbedMs = static_cast<f32>(scaleGrip == 1 ? sheet.selectionFromMs : sheet.selectionToMs);
            out.scaleBegan = true;
        } else if (onRuler || !style.editable) {
            s_gesture.gesture = Gesture::RulerScrub;
        } else {
            s_gesture.gesture = Gesture::Pending;
            s_gesture.pressColumn = result.hoveredColumn;
            s_gesture.pressRow = out.hoveredRow;
            s_gesture.pressSelected = out.hoveredRow >= 0 && result.hoveredColumn >= 0 &&
                                      rows[static_cast<usize>(out.hoveredRow)][static_cast<usize>(result.hoveredColumn)]
                                          .selected;
        }
    }
    if (result.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        result.pressed = true;
        result.rightClicked = true;
        result.rightClickedColumn = style.editable ? result.hoveredColumn : -1;
        out.rightClickedRow = out.hoveredRow;
        result.ctrl = io.KeyCtrl;
        result.shift = io.KeyShift;
    }
    if (style.editable && inRows && result.hoveredColumn >= 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        result.doubleClickedColumn = result.hoveredColumn;
        out.doubleClickedRow = out.hoveredRow;
    }
    if (style.ranged && result.hovered && mouse.y < rulerBottom && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
        mouse.x >= timeline::MsToX(axis, static_cast<f32>(style.rangeFromMs)) &&
        mouse.x <= timeline::MsToX(axis, static_cast<f32>(style.rangeToMs))) {
        result.rangeCleared = true;
        s_gesture = {};
    }
    // A notch of the wheel is a row; over the ruler, and with Ctrl, it zooms.
    const bool wheelZooms = !inRows || io.KeyCtrl;
    if (!wheelZooms && !io.MouseWheelRequestAxisSwap && io.MouseWheel != 0.0f)
        out.scrollRows = -static_cast<i32>(std::lround(io.MouseWheel));

    const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (s_gesture.owner == self) {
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
                if (s_gesture.pressColumn >= 0) {
                    result.clickedColumn = s_gesture.pressColumn;
                    out.clickedRow = s_gesture.pressRow;
                } else {
                    result.clickedEmpty = true;
                }
                result.ctrl = s_gesture.ctrl;
                result.shift = s_gesture.shift;
                s_gesture = {};
            } else if (std::abs(mouse.x - s_gesture.pressX) > kDragThreshold ||
                       std::abs(mouse.y - s_gesture.pressY) > kDragThreshold) {
                if (s_gesture.pressColumn >= 0 && s_gesture.pressSelected && !s_gesture.ctrl) {
                    s_gesture.gesture = Gesture::Move;
                    result.moveBegan = true;
                    result.moveColumn = s_gesture.pressColumn;
                    out.moveRow = s_gesture.pressRow;
                } else {
                    s_gesture.gesture = Gesture::Marquee;
                }
            }
            break;
        case Gesture::RangeGrip:
        case Gesture::RangeSweep: {
            const f32 at = timeline::XToMs(axis, mouse.x);
            const f32 other = s_gesture.gesture == Gesture::RangeGrip ? s_gesture.fixedMs : s_gesture.pressMs;
            result.rangeChanged = true;
            result.rangeFromMs = std::min(other, at);
            result.rangeToMs = std::max(other, at);
            if (!held) {
                result.rangeEnded = true;
                s_gesture = {};
            }
            break;
        }
        case Gesture::ScaleGrip:
            out.scaling = true;
            out.scalePivotMs = static_cast<u32>(std::lround(s_gesture.fixedMs));
            out.scaleFactor = timeline::ScaleFactor(s_gesture.fixedMs, s_gesture.grabbedMs, timeline::XToMs(axis, mouse.x));
            result.invertSnap = io.KeyCtrl;
            if (!held) {
                out.scaleEnded = true;
                s_gesture = {};
            }
            break;
        default:
            break;
        }
        if (s_gesture.owner == self && s_gesture.gesture == Gesture::Move) {
            result.moving = true;
            result.copy = s_gesture.shift;
            result.invertSnap = io.KeyCtrl;
            result.moveMs = FreeMs(axis, mouse.x) - s_gesture.pressFreeMs;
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
            out.marqueeRows = timeline::RowsCrossed(s_gesture.pressY, mouse.y, rulerBottom, rowH, firstRow, rowCount);
            if (!held) {
                result.marqueeEnded = true;
                s_gesture = {};
            }
        }
    }

    SteerView(axis, self, wheelZooms, result);

    // ---- Drawing ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, p1, true);
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const ImU32 rulerGround = Mixed(ground, ink, 0.08f);
    const ImU32 well = ui::WellColor();
    const ImU32 wellInk = ui::WellInk();
    dl->AddRectFilled(p0, ImVec2(p1.x, rulerBottom), rulerGround);
    dl->AddRectFilled(ImVec2(p0.x, rulerBottom), p1, well);

    const bool showRange = result.rangeChanged || (style.ranged && style.rangeFromMs < style.rangeToMs);
    const f32 rangeX0 =
        std::floor(timeline::MsToX(axis, result.rangeChanged ? result.rangeFromMs : static_cast<f32>(style.rangeFromMs))) +
        0.5f;
    const f32 rangeX1 =
        std::floor(timeline::MsToX(axis, result.rangeChanged ? result.rangeToMs : static_cast<f32>(style.rangeToMs))) +
        0.5f;
    if (showRange)
        dl->AddRectFilled(ImVec2(rangeX0, p0.y), ImVec2(rangeX1, rulerBottom), Mixed(rulerGround, accent, 0.30f));

    // The rows: the summary a shade proud of the rest, the rest striped, so a
    // key is read along its row.
    const i32 shown = static_cast<i32>(std::ceil((p1.y - rulerBottom) / rowH));
    const auto rowTop = [&](i32 row) { return rulerBottom + static_cast<f32>(row - firstRow) * rowH; };
    for (i32 r = firstRow; r < rowCount && r < firstRow + shown; ++r) {
        const f32 y0 = rowTop(r);
        const f32 shade = r == 0 ? 0.09f : (r % 2 == 0 ? 0.035f : 0.0f);
        if (shade > 0.0f)
            dl->AddRectFilled(ImVec2(p0.x, y0), ImVec2(p1.x, y0 + rowH), Mixed(well, wellInk, shade));
    }
    DrawRuler(dl, axis, p0, rulerBottom, p1.y, style, rulerGround, well, wellInk);

    // The key under the pointer lights from dark, as the track bar's column does.
    const bool choosing = s_gesture.gesture == Gesture::None || s_gesture.gesture == Gesture::Pending;
    const i32 hot = choosing && out.hoveredRow >= 0 && result.hoveredColumn >= 0
                        ? (out.hoveredRow << 16) | result.hoveredColumn
                        : -1;
    if (s_hover.owner != self || s_hover.column != hot) {
        s_hover.owner = self;
        s_hover.column = hot;
        s_hover.lit = 0.0f;
    }
    s_hover.lit = style.motion ? std::min(1.0f, s_hover.lit + io.DeltaTime / kLight) : 1.0f;

    // The keys: a diamond each, in its first kind's colour or the well's ink,
    // white when selected; close keys narrow to a line, as the bar's do.
    for (i32 r = firstRow; r < rowCount && r < firstRow + shown; ++r) {
        const std::span<const TimelineColumn> columns = rows[static_cast<usize>(r)];
        const std::vector<u32> times = timesOf(r);
        const std::vector<u32> widths = timeline::KeyWidths(axis, times, static_cast<u32>(keyHalf * 2.0f));
        const f32 cy = std::floor(rowTop(r) + rowH * 0.5f) + 0.5f;
        for (usize c = 0; c < columns.size(); ++c) {
            const TimelineColumn& column = columns[c];
            const f32 x = std::floor(timeline::MsToX(axis, static_cast<f32>(column.ms))) + 0.5f;
            const bool lit = hot == ((r << 16) | static_cast<i32>(c));
            ImU32 col = wellInk;
            for (u32 k = 0; k < 3; ++k)
                if (column.kinds & (1u << k)) {
                    col = style.kinds[k];
                    break;
                }
            if (column.kinds == 0)
                col = Mixed(well, wellInk, 0.75f);
            if (column.selected)
                col = style.selected;
            else if (lit)
                col = Mixed(col, IM_COL32_WHITE, 0.45f * s_hover.lit);
            const f32 half = std::min(keyHalf, std::max(1.0f, static_cast<f32>(widths[c]) * 0.5f));
            if (column.selected)
                dl->AddRectFilled(ImVec2(x - half - 2.0f, rowTop(r) + 1.0f), ImVec2(x + half + 2.0f, rowTop(r) + rowH - 1.0f),
                                  Mixed(well, accent, 0.40f), 2.0f);
            if (half >= 2.5f) {
                const ImVec2 d[4] = {ImVec2(x, cy - half), ImVec2(x + half, cy), ImVec2(x, cy + half), ImVec2(x - half, cy)};
                dl->AddConvexPolyFilled(d, 4, col);
            } else {
                dl->AddLine(ImVec2(x, cy - keyHalf), ImVec2(x, cy + keyHalf), col, 1.0f);
            }
            if (column.overwritten)
                dl->AddRect(ImVec2(x - half - 2.0f, cy - half - 2.0f), ImVec2(x + half + 2.0f, cy + half + 2.0f),
                            style.overwrite, 1.0f, 0, 2.0f);
        }
    }

    if (showRange) {
        const ImU32 shadeOut = Faded(well, 0.55f);
        if (rangeX0 > p0.x)
            dl->AddRectFilled(ImVec2(p0.x, rulerBottom), ImVec2(rangeX0, p1.y), shadeOut);
        if (rangeX1 < p1.x)
            dl->AddRectFilled(ImVec2(rangeX1, rulerBottom), p1, shadeOut);
        const bool gripping = s_gesture.owner == self &&
                              (s_gesture.gesture == Gesture::RangeGrip || s_gesture.gesture == Gesture::RangeSweep);
        const u32 overGrip =
            result.hovered && mouse.y < rulerBottom && s_gesture.gesture == Gesture::None && style.ranged
                ? timeline::RangeGripAt(axis, style.rangeFromMs, style.rangeToMs, mouse.x, kRangeGripPx)
                : 0;
        if (overGrip != 0 || gripping)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        for (u32 end = 1; end <= 2; ++end) {
            const f32 x = end == 1 ? rangeX0 : rangeX1;
            const f32 lit = Lit(self + 4u + end, gripping || overGrip == end, style.motion);
            dl->AddRectFilled(ImVec2(x - 1.5f, p0.y), ImVec2(x + 1.5f, rulerBottom),
                              Mixed(accent, IM_COL32_WHITE, 0.35f * lit));
            dl->AddLine(ImVec2(x, rulerBottom), ImVec2(x, p1.y), Faded(accent, 0.55f));
        }
    }

    // The selection's scale grips (T3's D5): a bracket on the ruler's lower
    // half at its first and last key, lit under the pointer or in hand. Their
    // reach is the range grips', and the same lit or not.
    if (scalable) {
        const bool scaling = s_gesture.owner == self && s_gesture.gesture == Gesture::ScaleGrip;
        const u32 over = result.hovered && mouse.y < rulerBottom && s_gesture.gesture == Gesture::None
                             ? timeline::RangeGripAt(axis, sheet.selectionFromMs, sheet.selectionToMs, mouse.x, kRangeGripPx)
                             : 0;
        if (over != 0 || scaling)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        const f32 mid = std::floor((p0.y + rulerBottom) * 0.5f);
        for (u32 end = 1; end <= 2; ++end) {
            const f32 x = std::floor(timeline::MsToX(axis, static_cast<f32>(end == 1 ? sheet.selectionFromMs
                                                                                    : sheet.selectionToMs))) + 0.5f;
            const f32 lit = Lit(self + 8u + end, scaling || over == end, style.motion);
            const ImU32 col = Mixed(style.selected, accent, 0.5f - 0.5f * lit);
            const f32 dir = end == 1 ? 1.0f : -1.0f;
            dl->AddLine(ImVec2(x, mid), ImVec2(x, rulerBottom), col, 2.0f);
            dl->AddLine(ImVec2(x, mid), ImVec2(x + dir * 4.0f, mid), col, 2.0f);
            dl->AddLine(ImVec2(x, rulerBottom - 1.0f), ImVec2(x + dir * 4.0f, rulerBottom - 1.0f), col, 2.0f);
        }
    }

    if (result.marquee) {
        const f32 a = timeline::MsToX(axis, result.marqueeFromMs);
        const f32 b = timeline::MsToX(axis, result.marqueeToMs);
        const f32 top = out.marqueeRows.first <= out.marqueeRows.last ? std::max(rulerBottom, rowTop(out.marqueeRows.first))
                                                                       : rulerBottom;
        const f32 bottom = out.marqueeRows.first <= out.marqueeRows.last
                               ? std::min(p1.y, rowTop(out.marqueeRows.last) + rowH)
                               : rulerBottom;
        const ImVec2 m0(std::min(a, b), top + 1.0f);
        const ImVec2 m1(std::max(a, b), std::max(top + 1.0f, bottom - 1.0f));
        dl->AddRectFilled(m0, m1, Faded(accent, 0.18f), 2.0f);
        dl->AddRect(m0, m1, Faded(accent, 0.8f), 2.0f);
    }

    DrawPlayhead(dl, axis, p0, rulerBottom, p1, style, self, playheadMs,
                 s_gesture.owner == self && s_gesture.gesture == Gesture::RulerScrub,
                 result.hovered && s_gesture.gesture == Gesture::None && (mouse.y < rulerBottom || !style.editable),
                 mouse.x, well, wellInk);
    dl->PopClipRect();
    return out;
}


void ResetTrackBar() {
    s_gesture = {};
}

bool TrackBarIsDragging() {
    return s_gesture.gesture == Gesture::SliderScrub || s_gesture.gesture == Gesture::RulerScrub ||
           s_gesture.gesture == Gesture::Marquee || s_gesture.gesture == Gesture::Move ||
           s_gesture.gesture == Gesture::RangeGrip || s_gesture.gesture == Gesture::RangeSweep ||
           s_gesture.gesture == Gesture::ScaleGrip;
}

} // namespace whiteout::flakes::tools
