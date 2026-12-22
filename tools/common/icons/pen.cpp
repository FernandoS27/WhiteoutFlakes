#include "pen.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::ui::icons {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kMiddle = 8.0f;

/// To a whole number, a half away from zero, so what mirrors on the grid still
/// mirrors in pixels.
f32 Whole(f32 v) {
    return v < 0.0f ? -std::floor(-v + 0.5f) : std::floor(v + 0.5f);
}

/// Where the middle of a line @p weight wide goes, for its outer edge to lie on
/// a whole pixel. One through the icon's own middle stays there, both sides alike.
f32 OuterEdgeWhole(f32 v, f32 weight) {
    if (std::abs(v) < 0.01f)
        return 0.0f;
    const f32 to = Whole(std::abs(v) + weight * 0.5f) - weight * 0.5f;
    return v < 0.0f ? -to : to;
}

/// @p points with each turn rounded by @p radius.
ImVector<ImVec2> Rounded(const ImVector<ImVec2>& points, f32 radius, bool closed) {
    const i32 n = points.Size;
    ImVector<ImVec2> out;
    const auto add = [&out](ImVec2 at) {
        // Two turns that meet share a point, and a line of no length has no
        // side to be drawn on.
        if (out.empty() || std::abs(out.back().x - at.x) + std::abs(out.back().y - at.y) > 0.01f)
            out.push_back(at);
    };
    for (i32 i = 0; i < n; ++i) {
        const ImVec2 b = points[i];
        if (!closed && (i == 0 || i == n - 1)) {
            add(b);
            continue;
        }
        const auto toward = [&](const ImVec2& q) {
            const f32 dx = q.x - b.x, dy = q.y - b.y;
            const f32 len = std::sqrt(dx * dx + dy * dy);
            const f32 k = std::min(radius, len * 0.5f) / std::max(len, 0.001f);
            return ImVec2(b.x + dx * k, b.y + dy * k);
        };
        const ImVec2 in = toward(points[(i + n - 1) % n]), to = toward(points[(i + 1) % n]);
        // A cubic whose two handles make a right angle's turn a quarter circle.
        constexpr f32 kHandle = 0.5523f;
        const ImVec2 h0(in.x + (b.x - in.x) * kHandle, in.y + (b.y - in.y) * kHandle);
        const ImVec2 h1(to.x + (b.x - to.x) * kHandle, to.y + (b.y - to.y) * kHandle);
        constexpr i32 kSteps = 8;
        for (i32 s = 0; s <= kSteps; ++s) {
            const f32 t = static_cast<f32>(s) / static_cast<f32>(kSteps), u = 1.0f - t;
            const f32 k0 = u * u * u, k1 = 3.0f * u * u * t, k2 = 3.0f * u * t * t, k3 = t * t * t;
            add(ImVec2(k0 * in.x + k1 * h0.x + k2 * h1.x + k3 * to.x,
                       k0 * in.y + k1 * h0.y + k2 * h1.y + k3 * to.y));
        }
    }
    if (closed && out.Size > 1 &&
        std::abs(out.front().x - out.back().x) + std::abs(out.front().y - out.back().y) <= 0.01f)
        out.pop_back();
    return out;
}

} // namespace

Pen::Pen(ImDrawList* dl, ImVec2 centre, f32 size, const IconPaint& paint, IconRole role)
    : dl_(dl), centre_(centre), unit_(size / 16.0f),
      colours_{paint.ink, paint.quiet, paint.mark[static_cast<usize>(role)]} {}

f32 Pen::Weight(f32 units) const {
    // Half pixels: whole ones alone would make a line a third too heavy at one
    // size and a third too light at the next.
    return std::max(1.0f, std::floor(units * unit_ * 2.0f + 0.5f) * 0.5f);
}

ImVec2 Pen::Free(Pt p) const {
    return ImVec2(centre_.x + (p.x - kMiddle) * unit_, centre_.y + (p.y - kMiddle) * unit_);
}

ImVec2 Pen::OnLine(Pt p, f32 weight) const {
    return ImVec2(centre_.x + OuterEdgeWhole((p.x - kMiddle) * unit_, weight),
                  centre_.y + OuterEdgeWhole((p.y - kMiddle) * unit_, weight));
}

ImVector<ImVec2> Pen::OnGrid(Points points, f32 weight, bool closed) const {
    // Only what is level or upright goes to a pixel's edge. A slope has none to
    // go to, and moving its ends would bend it.
    const Pt* p = points.at;
    const i32 n = points.count;
    ImVector<ImVec2> at;
    for (i32 i = 0; i < n; ++i) {
        bool level = false, upright = false;
        for (const i32 j : {i - 1, i + 1}) {
            if (!closed && (j < 0 || j >= n))
                continue;
            const Pt& q = p[(j + n) % n];
            level |= q.y == p[i].y;
            upright |= q.x == p[i].x;
        }
        const ImVec2 free = Free(p[i]), line = OnLine(p[i], weight), edge = OnLine(p[i], 0.0f);
        ImVec2 out(upright ? line.x : free.x, level ? line.y : free.y);
        if (!closed && (i == 0 || i == n - 1)) {
            // Where a line stops is an edge, not a middle.
            if (level && !upright)
                out.x = edge.x;
            if (upright && !level)
                out.y = edge.y;
        }
        at.push_back(out);
    }
    return at;
}

void Pen::Stroke(ImVector<ImVec2>& at, Tone tone, f32 weight, bool closed) {
    if (at.Size < 2)
        return;
    const ImU32 col = Of(tone);
    if (!closed) {
        // Round ends, inside the length asked for.
        const f32 r = weight * 0.5f;
        const auto pull = [r](ImVec2& end, const ImVec2& next) {
            const f32 dx = next.x - end.x, dy = next.y - end.y;
            const f32 len = std::sqrt(dx * dx + dy * dy);
            const f32 k = std::min(r, len * 0.5f) / std::max(len, 0.001f);
            end.x += dx * k;
            end.y += dy * k;
        };
        pull(at.front(), at[1]);
        pull(at.back(), at[at.Size - 2]);
        dl_->AddCircleFilled(at.front(), r, col, 16);
        dl_->AddCircleFilled(at.back(), r, col, 16);
        // No longer than it is wide: the ends are all of it.
        if (at.Size == 2 && std::abs(at[0].x - at[1].x) + std::abs(at[0].y - at[1].y) < 0.01f)
            return;
    }
    // Geometry alone: the atlas's baked lines come in whole widths only, and a
    // test that draws without an atlas has none.
    const ImDrawListFlags flags = dl_->Flags;
    dl_->Flags =
        (flags | ImDrawListFlags_AntiAliasedLines) & ~ImDrawListFlags_AntiAliasedLinesUseTex;
    dl_->AddPolyline(at.Data, at.Size, col, closed ? ImDrawFlags_Closed : ImDrawFlags_None, weight);
    dl_->Flags = flags;
}

void Pen::FillShape(ImVector<ImVec2>& at, Tone tone) {
    // Dear ImGui softens a filled shape's edge outwards only when its points
    // run clockwise.
    f32 area = 0.0f;
    for (i32 i = 0; i < at.Size; ++i) {
        const ImVec2 a = at[i], b = at[(i + 1) % at.Size];
        area += a.x * b.y - b.x * a.y;
    }
    if (area < 0.0f)
        std::reverse(at.begin(), at.end());
    dl_->AddConcavePolyFilled(at.Data, at.Size, Of(tone));
}

void Pen::Path(Points points, Tone tone, f32 corner, f32 width) {
    const f32 weight = Weight(width);
    ImVector<ImVec2> at = Rounded(OnGrid(points, weight, false), corner * unit_, false);
    Stroke(at, tone, weight, false);
}

void Pen::Loop(Points points, Tone tone, f32 corner, f32 width) {
    const f32 weight = Weight(width);
    ImVector<ImVec2> at = Rounded(OnGrid(points, weight, true), corner * unit_, true);
    Stroke(at, tone, weight, true);
}

void Pen::Frame(f32 x0, f32 y0, f32 x1, f32 y1, Tone tone, f32 corner, f32 width) {
    const f32 weight = Weight(width), in = weight * 0.5f;
    const ImVec2 lo = OnLine({x0, y0}, 0.0f), hi = OnLine({x1, y1}, 0.0f);
    ImVector<ImVec2> at;
    at.push_back(ImVec2(lo.x + in, lo.y + in));
    at.push_back(ImVec2(hi.x - in, lo.y + in));
    at.push_back(ImVec2(hi.x - in, hi.y - in));
    at.push_back(ImVec2(lo.x + in, hi.y - in));
    at = Rounded(at, corner * unit_, true);
    Stroke(at, tone, weight, true);
}

void Pen::Ring(f32 x, f32 y, f32 radius, Tone tone, f32 width) {
    Arc(x, y, radius, radius, 0.0f, 360.0f, tone, width);
}

void Pen::Arc(f32 x, f32 y, f32 rx, f32 ry, f32 from, f32 to, Tone tone, f32 width) {
    const f32 span = to - from;
    const bool closed = std::abs(span) >= 360.0f;
    const i32 steps = std::max(4, static_cast<i32>(std::ceil(std::abs(span) / 9.0f)));
    ImVector<ImVec2> at;
    for (i32 i = 0; i < steps + (closed ? 0 : 1); ++i) {
        const f32 a = (from + span * static_cast<f32>(i) / static_cast<f32>(steps)) * kPi / 180.0f;
        at.push_back(Free({x + std::cos(a) * rx, y + std::sin(a) * ry}));
    }
    Stroke(at, tone, Weight(width), closed);
}

void Pen::Curve(Points points, Tone tone, f32 width) {
    // Catmull-Rom, each end standing in for the point past it.
    const Pt* p = points.at;
    const i32 n = points.count;
    constexpr i32 kSteps = 8;
    ImVector<ImVec2> at;
    for (i32 i = 0; i + 1 < n; ++i) {
        const Pt a = p[std::max(i - 1, 0)], b = p[i], c = p[i + 1], d = p[std::min(i + 2, n - 1)];
        for (i32 s = i == 0 ? 0 : 1; s <= kSteps; ++s) {
            const f32 t = static_cast<f32>(s) / static_cast<f32>(kSteps);
            const auto on = [t](f32 v0, f32 v1, f32 v2, f32 v3) {
                return 0.5f * (2.0f * v1 + (v2 - v0) * t +
                               (2.0f * v0 - 5.0f * v1 + 4.0f * v2 - v3) * t * t +
                               (3.0f * v1 - v0 - 3.0f * v2 + v3) * t * t * t);
            };
            at.push_back(Free({on(a.x, b.x, c.x, d.x), on(a.y, b.y, c.y, d.y)}));
        }
    }
    Stroke(at, tone, Weight(width), false);
}

void Pen::Fill(Points points, Tone tone, f32 corner) {
    ImVector<ImVec2> at = Rounded(OnGrid(points, 0.0f, true), corner * unit_, true);
    FillShape(at, tone);
}

void Pen::Box(f32 x0, f32 y0, f32 x1, f32 y1, Tone tone, f32 corner) {
    Fill({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, tone, corner);
}

void Pen::Dot(f32 x, f32 y, f32 radius, Tone tone) {
    dl_->AddCircleFilled(Free({x, y}), radius * unit_, Of(tone), 28);
}

void Pen::Oval(f32 x, f32 y, f32 rx, f32 ry, Tone tone) {
    constexpr i32 kSides = 36;
    ImVector<ImVec2> at;
    for (i32 i = 0; i < kSides; ++i) {
        const f32 a = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(kSides);
        at.push_back(Free({x + std::cos(a) * rx, y + std::sin(a) * ry}));
    }
    FillShape(at, tone);
}

void Pen::Spark(f32 x, f32 y, f32 radius, Tone tone) {
    // Each side a quarter circle's worth of curve towards the middle.
    constexpr i32 kSide = 8;
    ImVector<ImVec2> at;
    for (i32 q = 0; q < 4; ++q) {
        const f32 a = kPi * 0.5f * static_cast<f32>(q);
        const Pt from{std::cos(a), std::sin(a)}, to{-std::sin(a), std::cos(a)};
        const Pt in{(from.x + to.x) * 0.16f, (from.y + to.y) * 0.16f};
        for (i32 i = 0; i < kSide; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(kSide), u = 1.0f - t;
            const f32 k0 = u * u, k1 = 2.0f * u * t, k2 = t * t;
            at.push_back(Free({x + (k0 * from.x + k1 * in.x + k2 * to.x) * radius,
                               y + (k0 * from.y + k1 * in.y + k2 * to.y) * radius}));
        }
    }
    FillShape(at, tone);
}

void Pen::Head(Pt tip, f32 dx, f32 dy, Tone tone, f32 reach, f32 width) {
    const f32 len = std::sqrt(dx * dx + dy * dy);
    dx /= len;
    dy /= len;
    const f32 weight = Weight(width);
    ImVec2 at = Free(tip);
    const ImVec2 line = OnLine(tip, weight), edge = OnLine(tip, 0.0f);
    // On the same pixels as a line that runs into it.
    if (dy == 0.0f)
        at = ImVec2(edge.x, line.y);
    else if (dx == 0.0f)
        at = ImVec2(line.x, edge.y);
    // The two arms meet a little short of the tip, which their own width fills.
    at.x -= dx * weight * 0.6f;
    at.y -= dy * weight * 0.6f;
    const f32 r = reach * unit_;
    ImVector<ImVec2> arms;
    arms.push_back(ImVec2(at.x - dx * r - dy * r, at.y - dy * r + dx * r));
    arms.push_back(at);
    arms.push_back(ImVec2(at.x - dx * r + dy * r, at.y - dy * r - dx * r));
    arms = Rounded(arms, 0.35f * unit_, false);
    Stroke(arms, tone, weight, false);
}

void Pen::Wedge(Pt tip, f32 dx, f32 dy, Tone tone, f32 width, f32 length) {
    const f32 len = std::sqrt(dx * dx + dy * dy);
    dx /= len;
    dy /= len;
    const f32 half = width * 0.5f;
    const Pt foot{tip.x - dx * length, tip.y - dy * length};
    Fill({tip, {foot.x - dy * half, foot.y + dx * half}, {foot.x + dy * half, foot.y - dx * half}},
         tone, 0.5f);
}

void Pen::Arrow(Pt from, Pt to, Tone tone, f32 reach, f32 width) {
    const f32 dx = to.x - from.x, dy = to.y - from.y;
    const f32 len = std::sqrt(dx * dx + dy * dy);
    const Pt foot{to.x - dx / len * width * 0.4f, to.y - dy / len * width * 0.4f};
    Path({from, foot}, tone, 0.0f, width);
    Head(to, dx, dy, tone, reach, width);
}

void Pen::Bone(Pt a, Pt b, Tone tone, f32 knuckle) {
    const f32 dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
    const Pt along{dx / len * knuckle, dy / len * knuckle};
    const Pt out{-along.y * 0.8f, along.x * 0.8f};
    const Pt from{a.x + along.x, a.y + along.y}, to{b.x - along.x, b.y - along.y};
    Path({from, to}, tone, 0.0f, knuckle * 1.35f);
    for (const Pt& end : {from, to})
        for (const f32 side : {-1.0f, 1.0f})
            Dot(end.x + out.x * side, end.y + out.y * side, knuckle, tone);
}

void Pen::Capsule(Pt a, Pt b, f32 radius, Tone tone, f32 width) {
    const f32 weight = Weight(width), r = radius * unit_ - weight * 0.5f;
    const f32 turn = std::atan2(b.y - a.y, b.x - a.x);
    constexpr i32 kHalf = 14;
    ImVector<ImVec2> at;
    for (const bool far : {true, false}) {
        const ImVec2 mid = Free(far ? b : a);
        for (i32 i = 0; i <= kHalf; ++i) {
            const f32 t =
                turn + kPi * ((far ? -0.5f : 0.5f) + static_cast<f32>(i) / static_cast<f32>(kHalf));
            at.push_back(ImVec2(mid.x + std::cos(t) * r, mid.y + std::sin(t) * r));
        }
    }
    Stroke(at, tone, weight, true);
}

void Pen::Plus(f32 x, f32 y, Tone tone, f32 reach) {
    const f32 half = Weight(kBold) * 0.5f / unit_;
    const f32 a = half, b = reach;
    Fill({{x - a, y - b},
          {x + a, y - b},
          {x + a, y - a},
          {x + b, y - a},
          {x + b, y + a},
          {x + a, y + a},
          {x + a, y + b},
          {x - a, y + b},
          {x - a, y + a},
          {x - b, y + a},
          {x - b, y - a},
          {x - a, y - a}},
         tone, 0.5f);
}

void Pen::Marquee(Tone tone) {
    constexpr f32 lo = 1.65f, hi = 14.35f, arm = 3.4f;
    Path({{lo, lo + arm}, {lo, lo}, {lo + arm, lo}}, tone, kCorner);
    Path({{hi - arm, lo}, {hi, lo}, {hi, lo + arm}}, tone, kCorner);
    Path({{hi, hi - arm}, {hi, hi}, {hi - arm, hi}}, tone, kCorner);
    Path({{lo + arm, hi}, {lo, hi}, {lo, hi - arm}}, tone, kCorner);
    for (const f32 a : {lo, hi}) {
        Path({{6.4f, a}, {9.6f, a}}, tone);
        Path({{a, 6.4f}, {a, 9.6f}}, tone);
    }
}

void Pen::Cursor(Pt tip) {
    Fill({tip,
          {tip.x + 8.4f, tip.y + 3.6f},
          {tip.x + 4.7f, tip.y + 5.0f},
          {tip.x + 3.4f, tip.y + 8.8f}},
         Tone::Ink, 0.4f);
}

} // namespace whiteout::flakes::ui::icons
