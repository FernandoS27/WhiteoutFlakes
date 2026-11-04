#include "imgui_curves.h"

#include "imgui_palette.h"

#include "imgui_timeline.h"
#include "imgui_zoom_wheel.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

namespace whiteout::flakes::tools {

// ---- The arithmetic -----------------------------------------------------------

namespace curves {

namespace {

f64 TimeSpan(const View& view) {
    return std::max(view.t1 - view.t0, 1e-6);
}

f64 ValueSpan(const View& view) {
    const f64 span = view.v1 - view.v0;
    return std::abs(span) < 1e-12 ? (span < 0.0 ? -1e-12 : 1e-12) : span;
}

f32 SegmentDistance(ImVec2 a, ImVec2 b, ImVec2 p) {
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    const f32 length = dx * dx + dy * dy;
    f32 t = length > 0.0f ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const f32 x = a.x + dx * t - p.x;
    const f32 y = a.y + dy * t - p.y;
    return std::sqrt(x * x + y * y);
}

} // namespace

f32 TimeToX(const View& view, f64 ms) {
    return view.x0 + static_cast<f32>((view.x1 - view.x0) * ((ms - view.t0) / TimeSpan(view)));
}

f64 XToTime(const View& view, f32 x) {
    const f32 width = view.x1 - view.x0;
    if (width <= 0.0f)
        return view.t0;
    return view.t0 + static_cast<f64>(x - view.x0) / width * TimeSpan(view);
}

f32 ValueToY(const View& view, f64 value) {
    return view.y1 - static_cast<f32>((view.y1 - view.y0) * ((value - view.v0) / ValueSpan(view)));
}

f64 YToValue(const View& view, f32 y) {
    const f32 height = view.y1 - view.y0;
    if (height <= 0.0f)
        return view.v0;
    return view.v0 + static_cast<f64>(view.y1 - y) / height * ValueSpan(view);
}

f64 ValueStep(const View& view, f32 minPx) {
    const f64 perPx = std::abs(ValueSpan(view)) / std::max(1.0f, view.y1 - view.y0);
    const f64 raw = std::max(perPx * minPx, 1e-12);
    const f64 decade = std::pow(10.0, std::floor(std::log10(raw)));
    for (const f64 m : {1.0, 2.0, 5.0, 10.0})
        if (m * decade >= raw * (1.0 - 1e-9))
            return m * decade;
    return 10.0 * decade;
}

Normal NormalOf(f64 lo, f64 hi) {
    Normal normal;
    const f64 span = hi - lo;
    if (!(span > 1e-9)) {
        normal.scale = 1.0;
        normal.offset = lo;
        return normal;
    }
    normal.scale = 2.0 / span;
    normal.offset = (lo + hi) * 0.5;
    return normal;
}

f64 ToNormal(const Normal& normal, f64 value) {
    return (value - normal.offset) * normal.scale;
}

f64 FromNormal(const Normal& normal, f64 n) {
    return n / normal.scale + normal.offset;
}

f64 HandleMs(f64 keyMs, f64 spanMs, bool out) {
    return out ? keyMs + spanMs / 3.0 : keyMs - spanMs / 3.0;
}

void ZoomTime(View& view, f64 pivotMs, f64 factor) {
    if (!(factor > 0.0))
        return;
    view.t0 = pivotMs + (view.t0 - pivotMs) * factor;
    view.t1 = pivotMs + (view.t1 - pivotMs) * factor;
}

void ZoomValue(View& view, f64 pivotValue, f64 factor) {
    if (!(factor > 0.0))
        return;
    view.v0 = pivotValue + (view.v0 - pivotValue) * factor;
    view.v1 = pivotValue + (view.v1 - pivotValue) * factor;
}

void Pan(View& view, f32 dx, f32 dy) {
    const f64 dt = -static_cast<f64>(dx) * TimeSpan(view) / std::max(1.0f, view.x1 - view.x0);
    const f64 dv = static_cast<f64>(dy) * ValueSpan(view) / std::max(1.0f, view.y1 - view.y0);
    view.t0 += dt;
    view.t1 += dt;
    view.v0 += dv;
    view.v1 += dv;
}

void Fit(View& view, f64 t0, f64 t1, f64 lo, f64 hi, f32 margin) {
    f64 tspan = std::max(t1 - t0, 1.0);
    view.t0 = t0 - tspan * margin;
    view.t1 = t0 + tspan + tspan * margin;
    f64 vspan = hi - lo;
    if (!(vspan > 1e-6)) {
        // A flat curve, a key alone: opened out around it.
        const f64 open = std::max(std::abs(lo), 1.0) * 0.5;
        lo -= open;
        hi += open;
        vspan = hi - lo;
    }
    view.v0 = lo - vspan * margin;
    view.v1 = hi + vspan * margin;
}

i32 Nearest(std::span<const ImVec2> points, ImVec2 p, f32 radius) {
    i32 best = -1;
    f32 bestDistance = radius * radius;
    for (usize i = 0; i < points.size(); ++i) {
        const f32 dx = points[i].x - p.x;
        const f32 dy = points[i].y - p.y;
        const f32 distance = dx * dx + dy * dy;
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = static_cast<i32>(i);
        }
    }
    return best;
}

f32 DistanceToPolyline(std::span<const ImVec2> line, ImVec2 p) {
    if (line.empty())
        return 1e30f;
    if (line.size() == 1)
        return SegmentDistance(line[0], line[0], p);
    f32 best = 1e30f;
    for (usize i = 0; i + 1 < line.size(); ++i)
        best = std::min(best, SegmentDistance(line[i], line[i + 1], p));
    return best;
}

} // namespace curves

// ---- The graph ----------------------------------------------------------------

namespace {

using curves::View;

/// How far the pointer travels before a press is a drag.
constexpr f32 kDragThreshold = 4.0f;
/// How near a curve an Add click lands on it.
constexpr f32 kLineRadius = 6.0f;

ImU32 Faded(ImU32 col, f32 alpha) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(col);
    c.w *= alpha;
    return ImGui::ColorConvertFloat4ToU32(c);
}

void FormatSeconds(char* out, usize size, f64 ms) {
    std::snprintf(out, size, "%g", ms / 1000.0);
}

void FormatValue(char* out, usize size, f64 value, f64 step) {
    // As many decimals as the step needs, and no more.
    const i32 decimals = step >= 1.0 ? 0 : std::min(6, static_cast<i32>(std::ceil(-std::log10(step))));
    std::snprintf(out, size, "%.*f", decimals, std::abs(value) < step * 1e-6 ? 0.0 : value);
}

/// A line drawn in dashes of @p on pixels with @p off between.
void DashedLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, f32 thickness, f32 on, f32 off) {
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    const f32 length = std::sqrt(dx * dx + dy * dy);
    if (length <= 0.0f)
        return;
    for (f32 s = 0.0f; s < length; s += on + off) {
        const f32 e = std::min(s + on, length);
        dl->AddLine(ImVec2(a.x + dx * s / length, a.y + dy * s / length),
                    ImVec2(a.x + dx * e / length, a.y + dy * e / length), col, thickness);
    }
}

/// The name of a curve or a rest line, and the point on it the name is read
/// against: where it comes into view.
struct Tag {
    const char* text;
    ImVec2 anchor;
    ImU32 color;
    /// Its curve is under the pointer: it is placed first, and drawn bright.
    bool hot;
};

/// How much of @p a and @p b is the same from the start, cut back to the last
/// space in it: the words two names share, and none of a word they do not.
usize SharedWords(const char* a, const char* b) {
    usize same = 0;
    usize words = 0;
    while (a[same] != '\0' && a[same] == b[same]) {
        if (a[same] == ' ')
            words = same + 1;
        ++same;
    }
    return a[same] == '\0' && b[same] == '\0' ? same : words;
}

/// Draw @p tags inside `[lo, hi]`, none over another, each on a plate with its
/// curve's colour down its edge.
///
/// Curves that come into view at one point — a scale's three, all at 1 — would
/// print their names on top of each other, so they share one tag: the words
/// they have in common, then what is each one's own in its own colour, as
/// "Scale · X Y Z". A tag stands left of its point where there is room, which is
/// the stretch before the animation, and clear of every key; otherwise above
/// the curve. One that finds another already there takes the row above or below
/// and keeps a line back to its curve, and one with no room near its curve is
/// not drawn at all: hovering the curve still says its name.
void DrawTags(ImDrawList* dl, const std::vector<Tag>& tags, ImVec2 lo, ImVec2 hi, f32 textHeight) {
    struct Group {
        std::vector<usize> members;
        ImVec2 anchor;
        usize shared;
        bool hot;
    };
    std::vector<Group> groups;
    for (usize t = 0; t < tags.size(); ++t) {
        const Tag& tag = tags[t];
        Group* home = nullptr;
        for (Group& group : groups) {
            const char* first = tags[group.members.front()].text;
            if (std::abs(group.anchor.x - tag.anchor.x) > 2.5f || std::abs(group.anchor.y - tag.anchor.y) > 2.5f ||
                SharedWords(first, tag.text) == 0)
                continue;
            home = &group;
            break;
        }
        if (!home) {
            groups.push_back({{t}, tag.anchor, std::strlen(tag.text), tag.hot});
            continue;
        }
        // The same name twice is one name.
        const bool twice = std::any_of(home->members.begin(), home->members.end(),
                                       [&](usize m) { return std::strcmp(tags[m].text, tag.text) == 0; });
        if (!twice) {
            home->shared = std::min(home->shared, SharedWords(tags[home->members.front()].text, tag.text));
            home->members.push_back(t);
        }
        home->hot = home->hot || tag.hot;
    }
    // The hot one first, so it is the one that keeps its place; then top down.
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return a.hot != b.hot ? a.hot : a.anchor.y < b.anchor.y;
    });

    constexpr f32 kPadX = 5.0f;
    constexpr f32 kBar = 2.0f;
    const f32 row = textHeight + 3.0f;
    const f32 space = ImGui::CalcTextSize(" ").x;
    const ImU32 plate = Faded(ui::WellPlate(), 0.88f);
    const ImU32 plain = ui::WellInk();
    std::vector<ImVec4> placed;
    placed.reserve(groups.size());
    for (const Group& group : groups) {
        const bool one = group.members.size() == 1;
        const char* first = tags[group.members.front()].text;
        const usize shared = one ? 0 : group.shared;
        f32 width = kPadX * 2.0f + kBar + ImGui::CalcTextSize(first, first + shared).x;
        for (usize m = 0; m < group.members.size(); ++m)
            width += ImGui::CalcTextSize(tags[group.members[m]].text + shared).x + (m > 0 ? space : 0.0f);

        // Left of its point and level with it where that fits; else above it.
        const bool beside = group.anchor.x - width - 8.0f >= lo.x;
        const f32 x = beside ? group.anchor.x - width - 8.0f
                             : std::min(group.anchor.x + 6.0f, std::max(lo.x, hi.x - width));
        const f32 wanted = std::clamp(beside ? group.anchor.y - row * 0.5f : group.anchor.y - row - 4.0f, lo.y,
                                      std::max(lo.y, hi.y - row));
        // That row, then the one above and the one below it, and no further:
        // a name two rows off its curve is read against another.
        f32 y = -1.0f;
        for (const f32 offset : {0.0f, -row, row}) {
            const f32 at = wanted + offset;
            if (y >= 0.0f || at < lo.y || at + row > hi.y)
                continue;
            const bool taken = std::any_of(placed.begin(), placed.end(), [&](const ImVec4& other) {
                return x < other.z && x + width > other.x && at < other.w && at + row > other.y;
            });
            if (!taken)
                y = at;
        }
        if (y < 0.0f)
            continue;
        placed.emplace_back(x, y, x + width, y + row);

        const ImVec2 tagLo(x, y);
        const ImVec2 tagHi(x + width, y + row - 1.0f);
        const ImU32 colour = tags[group.members.front()].color;
        if (y != wanted)
            dl->AddLine(ImVec2(beside ? tagHi.x : tagLo.x, (tagLo.y + tagHi.y) * 0.5f), group.anchor,
                        Faded(colour, 0.55f), 1.0f);
        dl->AddRectFilled(tagLo, tagHi, plate, 3.0f);
        // The edge: its curve's colour, or one stripe for each curve it names.
        const f32 stripe = (tagHi.y - tagLo.y) / static_cast<f32>(group.members.size());
        for (usize m = 0; m < group.members.size(); ++m)
            dl->AddRectFilled(ImVec2(tagLo.x, tagLo.y + stripe * static_cast<f32>(m)),
                              ImVec2(tagLo.x + kBar, tagLo.y + stripe * static_cast<f32>(m + 1)),
                              tags[group.members[m]].color);
        f32 pen = tagLo.x + kBar + kPadX;
        if (shared > 0) {
            dl->AddText(ImVec2(pen, y + 1.0f), Faded(plain, group.hot ? 1.0f : 0.8f), first, first + shared);
            pen += ImGui::CalcTextSize(first, first + shared).x;
        }
        for (usize m = 0; m < group.members.size(); ++m) {
            const Tag& tag = tags[group.members[m]];
            if (m > 0)
                pen += space;
            dl->AddText(ImVec2(pen, y + 1.0f), tag.hot && one ? plain : Faded(tag.color, 0.95f), tag.text + shared);
            pen += ImGui::CalcTextSize(tag.text + shared).x;
        }
    }
}

} // namespace

CurveGraphResult CurveGraph(const char* id, const CurveGraphInput& in, CurveGraphState& state, ImVec2 size) {
    CurveGraphResult result;
    ImGuiIO& io = ImGui::GetIO();
    const f32 lanes = static_cast<f32>(in.lanes.size());
    const bool fill = in.lanesFill && !in.lanes.empty();
    size.x = std::max(size.x, 32.0f);
    size.y = std::max(size.y, in.rulerHeight + in.laneHeight * lanes + (fill ? 0.0f : 32.0f));
    const f32 laneHeight = fill ? (size.y - in.rulerHeight) / lanes : in.laneHeight;
    const f32 lanesHeight = laneHeight * lanes;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    result.hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = io.MousePos;
    const ImGuiStyle& style = ImGui::GetStyle();

    // The rectangles: the ruler along the top, the graph under it with the
    // lanes of marks along its top, and the value labels down its left side
    // when there are any.
    const f32 labelWidth =
        in.valueLabels && !fill ? ImGui::CalcTextSize("-0000.00").x + style.ItemInnerSpacing.x : 0.0f;
    const ImVec2 rulerMin = origin;
    const ImVec2 rulerMax(origin.x + size.x, origin.y + in.rulerHeight);
    const ImVec2 graphMin(origin.x, rulerMax.y);
    const ImVec2 graphMax(origin.x + size.x, origin.y + size.y);
    const f32 lanesMax = graphMin.y + lanesHeight;
    View& view = state.view;
    view.x0 = graphMin.x + labelWidth;
    view.x1 = std::max(graphMax.x - 4.0f, view.x0 + 1.0f);
    view.y0 = lanesMax + 6.0f;
    view.y1 = std::max(graphMax.y - 6.0f, view.y0 + 1.0f);
    const f32 radius = in.dotRadius;

    // ---- The pointer ----
    std::vector<ImVec2> dotPx(in.dots.size());
    for (usize i = 0; i < in.dots.size(); ++i)
        dotPx[i] = ImVec2(curves::TimeToX(view, in.dots[i].ms), curves::ValueToY(view, in.dots[i].value));
    std::vector<ImVec2> grabbable = dotPx;
    for (usize i = 0; i < in.dots.size(); ++i)
        if (in.dots[i].dimmed)
            grabbable[i] = ImVec2(-1e9f, -1e9f);
    std::vector<ImVec2> markPx(in.marks.size());
    std::vector<ImVec2> markGrab(in.marks.size());
    for (usize i = 0; i < in.marks.size(); ++i) {
        markPx[i] = ImVec2(curves::TimeToX(view, in.marks[i].ms),
                           graphMin.y + (static_cast<f32>(in.marks[i].lane) + 0.5f) * laneHeight);
        markGrab[i] = in.marks[i].dimmed ? ImVec2(-1e9f, -1e9f) : markPx[i];
    }
    const auto laneAt = [&](f32 y) {
        return y >= graphMin.y && y < lanesMax
                   ? std::min(static_cast<i32>((y - graphMin.y) / laneHeight), static_cast<i32>(in.lanes.size()) - 1)
                   : -1;
    };
    std::vector<ImVec2> handlePx(in.handles.size());
    for (usize i = 0; i < in.handles.size(); ++i)
        handlePx[i] = ImVec2(curves::TimeToX(view, in.handles[i].ms), curves::ValueToY(view, in.handles[i].value));
    // Every line's pixels end to end in one buffer, so a frame with many curves
    // is one allocation rather than one per curve; each line's own stretch is
    // `linePx[l]`, and its box is kept for the hover test to reject it by.
    usize total = 0;
    for (const CurveLine& line : in.lines)
        total += line.points.size();
    std::vector<ImVec2> pointPx;
    pointPx.reserve(total);
    std::vector<std::span<const ImVec2>> linePx(in.lines.size());
    std::vector<ImVec4> lineBox(in.lines.size());
    for (usize l = 0; l < in.lines.size(); ++l) {
        const usize first = pointPx.size();
        ImVec4 box(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (const ImVec2& p : in.lines[l].points) {
            const ImVec2 at(curves::TimeToX(view, p.x), curves::ValueToY(view, p.y));
            pointPx.push_back(at);
            box.x = std::min(box.x, at.x);
            box.y = std::min(box.y, at.y);
            box.z = std::max(box.z, at.x);
            box.w = std::max(box.w, at.y);
        }
        linePx[l] = std::span<const ImVec2>(pointPx).subspan(first, pointPx.size() - first);
        lineBox[l] = box;
    }
    const bool inGraph = mouse.y >= graphMin.y;
    const i32 lane = laneAt(mouse.y);
    if (result.hovered && lane >= 0)
        result.hoveredMark = curves::Nearest(markPx, mouse, radius + 3.0f);

    if (result.hovered && state.drag == CurveGraphState::Drag::None && inGraph && lane < 0) {
        f32 best = kLineRadius;
        for (usize l = 0; l < linePx.size(); ++l) {
            const ImVec4& box = lineBox[l];
            if (mouse.x < box.x - kLineRadius || mouse.x > box.z + kLineRadius ||
                mouse.y < box.y - kLineRadius || mouse.y > box.w + kLineRadius)
                continue;
            const f32 d = curves::DistanceToPolyline(linePx[l], mouse);
            if (d <= best) {
                best = d;
                result.hoveredLine = static_cast<i32>(l);
            }
        }
        for (usize r = 0; r < in.rests.size(); ++r)
            if (std::abs(curves::ValueToY(view, in.rests[r].value) - mouse.y) <= kLineRadius)
                result.hoveredRest = static_cast<i32>(r);
    }

    // Zoom and pan: the wheel zooms time about the pointer, with Ctrl the values
    // (CURVE §10); the middle button pans.
    if (result.hovered && io.MouseWheel != 0.0f) {
        const f64 factor = std::pow(0.85, static_cast<f64>(ui::ZoomWheel()));
        if (io.KeyCtrl)
            curves::ZoomValue(view, curves::YToValue(view, mouse.y), factor);
        else
            curves::ZoomTime(view, curves::XToTime(view, mouse.x), factor);
    }
    if (result.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
        state.drag = CurveGraphState::Drag::Pan;
    }
    if (state.drag == CurveGraphState::Drag::Pan) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle))
            curves::Pan(view, io.MouseDelta.x, io.MouseDelta.y);
        else
            state.drag = CurveGraphState::Drag::None;
    }

    if (result.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && state.drag == CurveGraphState::Drag::None) {
        result.pressed = true;
        state.pressAt = mouse;
        state.pressTravelled = false;
        state.pressCtrl = io.KeyCtrl;
        state.pressShift = io.KeyShift;
        state.pressMs = static_cast<f32>(curves::XToTime(view, mouse.x));
        state.pressValue = static_cast<f32>(curves::YToValue(view, mouse.y));
        state.pressDot = state.pressMark = state.pressHandle = state.pressLine = -1;
        const i32 mark = in.editable && lane >= 0 ? curves::Nearest(markGrab, mouse, radius + 3.0f) : -1;
        if (!inGraph) {
            state.drag = CurveGraphState::Drag::Scrub;
        } else if (mark >= 0) {
            state.drag = CurveGraphState::Drag::Press;
            state.pressMark = mark;
        } else if (lane >= 0 && in.addMode && in.editable && !io.KeyCtrl) {
            state.drag = CurveGraphState::Drag::Add;
            result.add = true;
            result.addMs = state.pressMs;
            result.addLane = lane;
        } else if (lane >= 0) {
            state.drag = CurveGraphState::Drag::Marquee;
        } else {
            const i32 handle = in.editable ? curves::Nearest(handlePx, mouse, radius + 3.0f) : -1;
            const i32 dot = in.editable ? curves::Nearest(grabbable, mouse, radius + 3.0f) : -1;
            if (handle >= 0 && !io.KeyCtrl) {
                state.drag = CurveGraphState::Drag::Handle;
                state.pressHandle = handle;
                result.handleBegan = true;
            } else if (dot >= 0) {
                state.drag = CurveGraphState::Drag::Press;
                state.pressDot = dot;
            } else if (in.addMode && in.editable && !io.KeyCtrl &&
                       (result.hoveredLine >= 0 || result.hoveredRest >= 0)) {
                state.drag = CurveGraphState::Drag::Add;
                state.pressLine = result.hoveredLine;
                result.add = true;
                result.addMs = state.pressMs;
                result.addValue = state.pressValue;
                result.addLine = result.hoveredLine;
                result.addRest = result.hoveredLine >= 0 ? -1 : result.hoveredRest;
            } else {
                state.drag = CurveGraphState::Drag::Marquee;
            }
        }
    }
    if (result.hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && inGraph && in.editable) {
        const i32 dot = curves::Nearest(grabbable, mouse, radius + 3.0f);
        if (dot >= 0)
            result.doubleClickedDot = dot;
    }
    if (result.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        result.rightClicked = true;
        if (lane >= 0)
            result.rightClickedMark = curves::Nearest(markGrab, mouse, radius + 3.0f);
        else
            result.rightClickedDot = curves::Nearest(grabbable, mouse, radius + 3.0f);
    }

    const f32 travelX = mouse.x - state.pressAt.x;
    const f32 travelY = mouse.y - state.pressAt.y;
    const bool travelled = std::sqrt(travelX * travelX + travelY * travelY) > kDragThreshold;
    // Latched, so a drag that comes back over its press does not stop mid-way.
    state.pressTravelled = state.pressTravelled || travelled;
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool drags = state.drag == CurveGraphState::Drag::Move || state.drag == CurveGraphState::Drag::Handle ||
                       state.drag == CurveGraphState::Drag::Add;
    if (drags && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        result.cancelled = true;
        state.drag = CurveGraphState::Drag::None;
    }
    result.ctrl = state.pressCtrl;
    result.shift = state.pressShift;
    switch (state.drag) {
    case CurveGraphState::Drag::Scrub:
        result.seek = true;
        result.seekMs = std::clamp(static_cast<f32>(curves::XToTime(view, mouse.x)), 0.0f,
                                   static_cast<f32>(in.durationMs));
        if (!down)
            state.drag = CurveGraphState::Drag::None;
        break;
    case CurveGraphState::Drag::Press:
        if (!down) {
            result.clickedDot = state.pressDot;
            result.clickedMark = state.pressMark;
            state.drag = CurveGraphState::Drag::None;
            break;
        }
        if (!travelled)
            break;
        // A Ctrl press is a selection, whatever it lands on (ANIM §6.2).
        if (state.pressCtrl) {
            state.drag = CurveGraphState::Drag::Marquee;
            break;
        }
        state.drag = CurveGraphState::Drag::Move;
        result.moveBegan = true;
        [[fallthrough]];
    case CurveGraphState::Drag::Move:
    case CurveGraphState::Drag::Add:
        result.moveDot = state.pressDot;
        result.moveMark = state.pressMark;
        result.copy = state.pressShift;
        result.invertSnap = io.KeyCtrl;
        result.moveMs = static_cast<f32>(curves::XToTime(view, mouse.x)) - state.pressMs;
        result.moveValue = static_cast<f32>(curves::YToValue(view, mouse.y)) - state.pressValue;
        result.moving = state.drag == CurveGraphState::Drag::Move || state.pressTravelled;
        if (!down) {
            result.moveEnded = true;
            state.drag = CurveGraphState::Drag::None;
        }
        break;
    case CurveGraphState::Drag::Handle:
        // Only once it has moved: a bare click on a handle is a click, and it
        // must not come back as a tangent written to its old value (§5.4).
        result.handleDragging = state.pressTravelled;
        result.handle = state.pressHandle;
        result.handleValue = static_cast<f32>(curves::YToValue(view, mouse.y));
        result.broken = state.pressShift;
        if (!down) {
            result.handleEnded = true;
            state.drag = CurveGraphState::Drag::None;
        }
        break;
    case CurveGraphState::Drag::Marquee:
        if (travelled) {
            result.marquee = true;
            result.marqueeMs0 = state.pressMs;
            result.marqueeMs1 = static_cast<f32>(curves::XToTime(view, mouse.x));
            result.marqueeValue0 = state.pressValue;
            result.marqueeValue1 = static_cast<f32>(curves::YToValue(view, mouse.y));
            // The lanes the box crosses: every one between its top and bottom.
            const f32 top = std::max(std::min(state.pressAt.y, mouse.y), graphMin.y);
            const f32 bottom = std::min(std::max(state.pressAt.y, mouse.y), lanesMax - 0.5f);
            if (top <= bottom && !in.lanes.empty()) {
                result.marqueeLane0 = laneAt(top);
                result.marqueeLane1 = laneAt(bottom);
            }
        }
        if (!down) {
            if (travelled)
                result.marqueeEnded = true;
            else
                result.clickedEmpty = true;
            state.drag = CurveGraphState::Drag::None;
        }
        break;
    default:
        break;
    }

    // ---- The picture ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // The graph is a canvas, dark under either interface, and what is on it is
    // in a well's ink; the ruler over it is the interface's own.
    const ImU32 ground = ui::CanvasColor();
    const ImU32 dim = ui::WellInkQuiet();
    const ImU32 rulerInk = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 grid = Faded(dim, 0.25f);
    dl->AddRectFilled(graphMin, graphMax, ground);
    dl->AddRectFilled(rulerMin, rulerMax, ImGui::GetColorU32(ImGuiCol_TitleBg));

    // The ruler: the timeline's own ladder.
    const f64 span = std::max(view.t1 - view.t0, 1.0);
    const timeline::TimeAxis axis{view.x0, view.x1, static_cast<u32>(std::min(span, 4.0e9))};
    const u32 majorMs = std::max(1u, timeline::MajorStepMs(axis, in.minLabelSpacing));
    const i64 divisions = std::max(1u, timeline::MinorDivisions(majorMs));
    const f64 minor = static_cast<f64>(majorMs) / static_cast<f64>(divisions);
    dl->PushClipRect(ImVec2(view.x0, rulerMin.y), ImVec2(graphMax.x, graphMax.y), true);
    const i64 first = static_cast<i64>(std::ceil(view.t0 / minor));
    const i64 last = static_cast<i64>(std::floor(view.t1 / minor));
    // A minor tick under a label reads as one more character of it ("10."), so
    // none is drawn there.
    f32 labelEnd = view.x0;
    for (i64 i = first; i <= last && i - first < 4000; ++i) {
        const f64 t = static_cast<f64>(i) * minor;
        const f32 x = curves::TimeToX(view, t);
        const bool isMajor = i % divisions == 0;
        if (!isMajor && x < labelEnd)
            continue;
        dl->AddLine(ImVec2(x, rulerMax.y - (isMajor ? in.rulerHeight * 0.45f : in.rulerHeight * 0.2f)),
                    ImVec2(x, rulerMax.y), rulerInk);
        if (isMajor) {
            char label[32];
            FormatSeconds(label, sizeof(label), t);
            dl->AddText(ImVec2(x + 3.0f, rulerMin.y + 1.0f), rulerInk, label);
            labelEnd = x + 3.0f + ImGui::CalcTextSize(label).x + 3.0f;
            dl->AddLine(ImVec2(x, graphMin.y), ImVec2(x, graphMax.y), grid);
        }
    }
    dl->PopClipRect();

    // The value grid, and its labels down the left: none under lanes alone.
    const f64 step = curves::ValueStep(view, 24.0f);
    const f64 vlo = std::min(view.v0, view.v1);
    const f64 vhi = std::max(view.v0, view.v1);
    for (f64 v = std::ceil(vlo / step) * step; !fill && v <= vhi; v += step) {
        const f32 y = curves::ValueToY(view, v);
        if (y < lanesMax || y > graphMax.y)
            continue;
        dl->AddLine(ImVec2(view.x0, y), ImVec2(graphMax.x, y), std::abs(v) < step * 1e-6 ? Faded(dim, 0.55f) : grid);
        if (in.valueLabels) {
            char label[32];
            FormatValue(label, sizeof(label), v, step);
            const f32 w = ImGui::CalcTextSize(label).x;
            dl->AddText(ImVec2(view.x0 - w - style.ItemInnerSpacing.x, y - ImGui::GetTextLineHeight() * 0.5f), dim,
                        label);
        }
    }

    dl->PushClipRect(ImVec2(view.x0, graphMin.y), graphMax, true);
    // The lanes, each a strip with its name at its left; their marks' lines
    // run down through the curves.
    for (usize l = 0; l < in.lanes.size(); ++l) {
        const f32 top = graphMin.y + laneHeight * static_cast<f32>(l);
        dl->AddRectFilled(ImVec2(view.x0, top), ImVec2(graphMax.x, top + laneHeight),
                          l % 2 ? IM_COL32(0, 0, 0, 30) : IM_COL32(0, 0, 0, 50));
        // A tall lane is named at its top, clear of the marks along its middle.
        const f32 textTop = fill ? 3.0f : (laneHeight - ImGui::GetTextLineHeight()) * 0.5f;
        if (in.lanes[l].label)
            dl->AddText(ImVec2(view.x0 + 4.0f, top + textTop), dim, in.lanes[l].label);
        if (fill && l > 0)
            dl->AddLine(ImVec2(view.x0, top), ImVec2(graphMax.x, top), Faded(dim, 0.5f));
    }
    if (!in.lanes.empty() && !fill)
        dl->AddLine(ImVec2(view.x0, lanesMax), ImVec2(graphMax.x, lanesMax), Faded(dim, 0.5f));
    // A mark's line: down through the curves, or through its own lane alone.
    for (usize i = 0; i < in.marks.size(); ++i) {
        const f32 top = fill ? graphMin.y + laneHeight * static_cast<f32>(in.marks[i].lane) : lanesMax;
        dl->AddLine(ImVec2(markPx[i].x, top), ImVec2(markPx[i].x, fill ? top + laneHeight : graphMax.y),
                    Faded(in.marks[i].color, in.marks[i].selected ? 0.45f : 0.2f));
    }
    dl->PopClipRect();
    dl->PushClipRect(ImVec2(view.x0, fill ? graphMin.y : lanesMax), graphMax, true);
    // Nothing plays outside the animation (CURVE §4.1).
    const ImU32 outside = IM_COL32(0, 0, 0, 70);
    const f32 startX = curves::TimeToX(view, 0.0);
    const f32 endX = curves::TimeToX(view, static_cast<f64>(in.durationMs));
    if (startX > view.x0)
        dl->AddRectFilled(ImVec2(view.x0, graphMin.y), ImVec2(startX, graphMax.y), outside);
    if (endX < graphMax.x)
        dl->AddRectFilled(ImVec2(endX, graphMin.y), ImVec2(graphMax.x, graphMax.y), outside);
    for (const CurveBand& band : in.bands) {
        const f32 a = curves::TimeToX(view, band.fromMs);
        const f32 b = curves::TimeToX(view, band.toMs);
        if (band.bottom)
            dl->AddRectFilled(ImVec2(a, graphMax.y - 7.0f), ImVec2(b, graphMax.y - 1.0f), band.color);
        else
            dl->AddRectFilled(ImVec2(a, graphMin.y), ImVec2(b, graphMax.y), band.color);
    }
    // The names of the rest lines and the curves are drawn once all of them are
    // known, so that two which would land on each other can be told apart.
    std::vector<Tag> tags;
    const f32 textHeight = ImGui::GetTextLineHeight();
    for (usize r = 0; r < in.rests.size(); ++r) {
        const CurveRest& rest = in.rests[r];
        const f32 y = curves::ValueToY(view, rest.value);
        const bool hot = static_cast<i32>(r) == result.hoveredRest;
        const ImU32 col = hot ? rest.color : Faded(rest.color, 0.7f);
        DashedLine(dl, ImVec2(std::max(startX, view.x0), y), ImVec2(std::min(endX, graphMax.x), y), col, 1.5f, 7.0f,
                   5.0f);
        if (rest.label && *rest.label)
            tags.push_back({rest.label, ImVec2(std::max(startX, view.x0), y), rest.color, hot});
    }
    // The curves: solid where their keys bound them, dotted elsewhere. The one
    // under the pointer goes down last, over the rest.
    const auto drawLine = [&](usize l) {
        const CurveLine& line = in.lines[l];
        const std::span<const ImVec2>& px = linePx[l];
        const bool hot = static_cast<i32>(l) == result.hoveredLine;
        const ImU32 col = line.dimmed ? Faded(line.color, 0.35f) : line.color;
        const f32 thickness = hot ? 2.2f : 1.5f;
        for (usize i = 0; i + 1 < px.size(); ++i) {
            const f32 mid = (line.points[i].x + line.points[i + 1].x) * 0.5f;
            const bool solid = mid >= line.solidFromMs && mid <= line.solidToMs;
            if (solid)
                dl->AddLine(px[i], px[i + 1], col, thickness);
            else
                DashedLine(dl, px[i], px[i + 1], Faded(col, 0.8f), thickness, 2.0f, 3.0f);
        }
        if (line.label && *line.label && !px.empty()) {
            ImVec2 at = px.front();
            for (const ImVec2& p : px)
                if (p.x >= view.x0 + 2.0f) {
                    at = p;
                    break;
                }
            tags.push_back({line.label, ImVec2(std::max(at.x, view.x0), at.y), col, hot});
        }
    };
    for (usize l = 0; l < in.lines.size(); ++l)
        if (static_cast<i32>(l) != result.hoveredLine)
            drawLine(l);
    if (result.hoveredLine >= 0 && static_cast<usize>(result.hoveredLine) < in.lines.size())
        drawLine(static_cast<usize>(result.hoveredLine));
    DrawTags(dl, tags, ImVec2(view.x0 + 2.0f, lanesMax + 2.0f), ImVec2(graphMax.x - 2.0f, graphMax.y - 2.0f),
             textHeight);
    // Handles, then dots over them.
    for (usize i = 0; i < in.handles.size(); ++i) {
        const CurveHandle& handle = in.handles[i];
        const ImVec2 key(curves::TimeToX(view, handle.keyMs), curves::ValueToY(view, handle.keyValue));
        dl->AddLine(key, handlePx[i], Faded(handle.color, 0.8f), 1.0f);
        const f32 h = radius * 0.8f;
        dl->AddRectFilled(ImVec2(handlePx[i].x - h, handlePx[i].y - h), ImVec2(handlePx[i].x + h, handlePx[i].y + h),
                          handle.color);
    }
    // A key takes the room its nearest neighbour on the same curve leaves it:
    // at full size where there is room, and down to a point where there is not,
    // so a curve keyed every frame is not a string of beads. The selected ones
    // are drawn whole, and over the rest.
    for (usize i = 0; i < in.dots.size(); ++i) {
        const CurveDot& dot = in.dots[i];
        if (dot.selected)
            continue;
        f32 room = FLT_MAX;
        for (const usize other : {i - 1, i + 1}) {
            if (dot.line < 0 || other >= in.dots.size() || in.dots[other].line != dot.line)
                continue;
            const f32 dx = dotPx[other].x - dotPx[i].x;
            const f32 dy = dotPx[other].y - dotPx[i].y;
            room = std::min(room, std::sqrt(dx * dx + dy * dy));
        }
        const f32 r = std::clamp(room * 0.38f, 1.5f, radius);
        const ImU32 col = dot.dimmed ? Faded(dot.color, 0.35f) : dot.color;
        if (r < radius * 0.75f) {
            dl->AddCircleFilled(dotPx[i], r, col);
        } else {
            dl->AddCircleFilled(dotPx[i], r, ground);
            dl->AddCircle(dotPx[i], r, col, 0, 1.6f);
        }
    }
    for (usize i = 0; i < in.dots.size(); ++i) {
        const CurveDot& dot = in.dots[i];
        if (!dot.selected)
            continue;
        dl->AddCircleFilled(dotPx[i], radius + 1.0f, IM_COL32_WHITE);
        dl->AddCircleFilled(dotPx[i], radius - 0.5f, dot.dimmed ? Faded(dot.color, 0.35f) : dot.color);
    }
    dl->PopClipRect();
    dl->PushClipRect(ImVec2(view.x0, graphMin.y), graphMax, true);
    // Marks over their lanes, each a diamond, filled when selected.
    for (usize i = 0; i < in.marks.size(); ++i) {
        const CurveMark& mark = in.marks[i];
        const ImVec2 c = markPx[i];
        const f32 r = radius + (static_cast<i32>(i) == result.hoveredMark ? 1.5f : 1.0f);
        const ImU32 col = mark.dimmed ? Faded(mark.color, 0.35f) : mark.color;
        const ImVec2 top(c.x, c.y - r), right(c.x + r, c.y), bottom(c.x, c.y + r), left(c.x - r, c.y);
        if (mark.selected) {
            const f32 o = r + 1.5f;
            dl->AddQuadFilled(ImVec2(c.x, c.y - o), ImVec2(c.x + o, c.y), ImVec2(c.x, c.y + o), ImVec2(c.x - o, c.y),
                              IM_COL32_WHITE);
            dl->AddQuadFilled(top, right, bottom, left, col);
        } else {
            dl->AddQuadFilled(top, right, bottom, left, ground);
            dl->AddQuad(top, right, bottom, left, col, 1.6f);
        }
    }
    if (result.marquee) {
        const ImVec2 a(std::min(state.pressAt.x, mouse.x), std::min(state.pressAt.y, mouse.y));
        const ImVec2 b(std::max(state.pressAt.x, mouse.x), std::max(state.pressAt.y, mouse.y));
        dl->AddRectFilled(a, b, IM_COL32(120, 170, 255, 40));
        dl->AddRect(a, b, IM_COL32(120, 170, 255, 200));
    }
    if (in.note) {
        const ImVec2 w = ImGui::CalcTextSize(in.note);
        dl->AddText(ImVec2((view.x0 + graphMax.x - w.x) * 0.5f, (lanesMax + graphMax.y - w.y) * 0.5f), dim, in.note);
    }
    dl->PopClipRect();

    // The playhead through the ruler and the graph.
    const f32 playX = curves::TimeToX(view, in.playheadMs);
    if (playX >= view.x0 && playX <= graphMax.x) {
        const ImU32 play = IM_COL32(60, 150, 255, 255);
        dl->AddLine(ImVec2(playX, rulerMin.y), ImVec2(playX, graphMax.y), play, 1.5f);
        dl->AddTriangleFilled(ImVec2(playX - 5.0f, rulerMin.y), ImVec2(playX + 5.0f, rulerMin.y),
                              ImVec2(playX, rulerMin.y + 6.0f), play);
    }
    dl->AddRect(graphMin, graphMax, ImGui::GetColorU32(ImGuiCol_Border));
    return result;
}

} // namespace whiteout::flakes::tools
