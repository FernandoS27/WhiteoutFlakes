#include "ui/uv_gizmo.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>

namespace whiteout::flakes::uv_gizmo {

namespace {

constexpr f32 kPi = 3.14159265358979f;
/// In pixels at 100 % display scale.
constexpr f32 kMinHalf = 18.0f;
constexpr f32 kGrip = 5.0f;
/// Past a handle's edge, still on it.
constexpr f32 kSlack = 3.0f;
constexpr f32 kAxisPick = 6.0f;
constexpr f32 kRingPick = 7.0f;
constexpr f32 kArrow = 64.0f;
/// All's arrow at its shortest: a shaft and a head still.
constexpr f32 kArrowShort = 34.0f;
/// Past the arrow's tip: its letter, which grabs it too.
constexpr f32 kLetter = 14.0f;
/// Between All's arrow and the side handle it points at.
constexpr f32 kClear = 4.0f;
constexpr f32 kRingMin = 40.0f;
constexpr f32 kRingPad = 14.0f;
constexpr f32 kMinScale = 0.01f;
constexpr f32 kKnob = 8.0f;
/// From the top side to the knob's centre: clear of Scale's side handle.
constexpr f32 kStem = 30.0f;

/// The arrow along @p axis that ends, letter and all, short of the side's handle.
f32 ArrowInside(const Layout& layout, u8 axis) {
    const f32 half = (axis == 0 ? layout.high.x - layout.low.x : layout.high.y - layout.low.y) * 0.5f;
    return half - layout.grip - (kSlack + kLetter + kClear) * layout.dpi;
}

} // namespace

Layout LayoutOf(const Vector2f& low, const Vector2f& high, const Vector2f& canvas, f32 dpi, const Vector2f& origin) {
    Layout out;
    out.dpi = dpi;
    out.centre = Vector2f{(low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f};
    out.pivot = out.centre;
    const f32 hx = std::max(std::abs(high.x - low.x) * 0.5f, kMinHalf * dpi);
    const f32 hy = std::max(std::abs(high.y - low.y) * 0.5f, kMinHalf * dpi);
    out.low = Vector2f{out.centre.x - hx, out.centre.y - hy};
    out.high = Vector2f{out.centre.x + hx, out.centre.y + hy};
    out.grip = kGrip * dpi;
    out.arrow = kArrow * dpi;
    // Round the box, unless that is off the canvas: a ring nobody can reach is
    // no handle.
    const f32 reach = 0.45f * std::min(canvas.x, canvas.y);
    out.ring = std::max(kRingMin * dpi, std::min(std::sqrt(hx * hx + hy * hy) + kRingPad * dpi, reach));
    // Over the top side, pulled onto the canvas where the box runs off it.
    out.knobRadius = kKnob * dpi;
    const f32 inset = out.knobRadius + kSlack * dpi;
    const f32 left = origin.x + inset;
    const f32 right = std::max(left, origin.x + canvas.x - inset);
    out.knob = Vector2f{std::clamp(out.centre.x, left, right), std::max(out.low.y - kStem * dpi, origin.y + inset)};
    return out;
}

Vector2f CornerOf(const Layout& layout, u8 index) {
    switch (index & 3u) {
    case 0:
        return layout.low;
    case 1:
        return Vector2f{layout.high.x, layout.low.y};
    case 2:
        return layout.high;
    default:
        return Vector2f{layout.low.x, layout.high.y};
    }
}

Vector2f SideOf(const Layout& layout, u8 index) {
    switch (index & 3u) {
    case 0:
        return Vector2f{layout.centre.x, layout.low.y};
    case 1:
        return Vector2f{layout.high.x, layout.centre.y};
    case 2:
        return Vector2f{layout.centre.x, layout.high.y};
    default:
        return Vector2f{layout.low.x, layout.centre.y};
    }
}

f32 ArrowOf(const Layout& layout, Mode mode, u8 axis) {
    if (mode != Mode::All)
        return layout.arrow;
    return std::clamp(ArrowInside(layout, axis), kArrowShort * layout.dpi, layout.arrow);
}

bool SidesStand(const Layout& layout, Mode mode, u8 axis) {
    if (mode == Mode::All)
        return ArrowInside(layout, axis) >= kArrowShort * layout.dpi;
    return mode == Mode::Scale;
}

Hit HandleAt(const Layout& layout, Mode mode, const Vector2f& p) {
    const f32 slack = kSlack * layout.dpi;
    const auto on = [&](const Vector2f& q, f32 half) {
        return std::abs(p.x - q.x) <= half && std::abs(p.y - q.y) <= half;
    };
    if (mode == Mode::Rotate) {
        const f32 rx = p.x - layout.pivot.x;
        const f32 ry = p.y - layout.pivot.y;
        if (std::abs(std::sqrt(rx * rx + ry * ry) - layout.ring) <= kRingPick * layout.dpi)
            return {Handle::Ring};
        return {};
    }
    const bool move = mode != Mode::Scale;
    const bool scale = mode != Mode::Move;
    // The centre before the arrows that start at it; All's arrows end short of
    // the sides they point at, so its handles never lie on one another.
    if (move && on(layout.centre, layout.grip * 1.4f + slack))
        return {Handle::Centre};
    if (scale) {
        for (u8 i = 0; i < 4; ++i)
            if (on(CornerOf(layout, i), layout.grip + slack))
                return {Handle::Corner, i};
        for (u8 i = 0; i < 4; ++i)
            if (SidesStand(layout, mode, SideAxis(i)) && on(SideOf(layout, i), layout.grip + slack))
                return {Handle::Side, i};
    }
    if (move) {
        const f32 dx = p.x - layout.centre.x;
        const f32 dy = p.y - layout.centre.y;
        const f32 pick = kAxisPick * layout.dpi;
        const f32 letter = kLetter * layout.dpi;
        if (dx >= 0.0f && dx <= ArrowOf(layout, mode, 0) + letter && std::abs(dy) <= pick)
            return {Handle::AxisU};
        if (dy >= 0.0f && dy <= ArrowOf(layout, mode, 1) + letter && std::abs(dx) <= pick)
            return {Handle::AxisV};
    }
    const f32 kx = p.x - layout.knob.x;
    const f32 ky = p.y - layout.knob.y;
    if (kx * kx + ky * ky <= (layout.knobRadius + slack) * (layout.knobRadius + slack))
        return {Handle::Knob};
    // The box last: a press inside it moves, and a click there still picks.
    if (move && p.x >= layout.low.x && p.x <= layout.high.x && p.y >= layout.low.y && p.y <= layout.high.y)
        return {Handle::Inside};
    return {};
}

Vector2f MoveDelta(Handle handle, const Vector2f& press, const Vector2f& now, bool dominant) {
    const Vector2f d{now.x - press.x, now.y - press.y};
    if (handle == Handle::AxisU)
        return Vector2f{d.x, 0.0f};
    if (handle == Handle::AxisV)
        return Vector2f{0.0f, d.y};
    if (dominant)
        return std::abs(d.x) >= std::abs(d.y) ? Vector2f{d.x, 0.0f} : Vector2f{0.0f, d.y};
    return d;
}

f32 Turn(f32 total, const Vector2f& pivot, const Vector2f& before, const Vector2f& now) {
    const Vector2f a{before.x - pivot.x, before.y - pivot.y};
    const Vector2f b{now.x - pivot.x, now.y - pivot.y};
    // On the pivot the angle is anything: held.
    if (a.length_squared() <= 0.0f || b.length_squared() <= 0.0f)
        return total;
    f32 step = std::atan2(b.y, b.x) - std::atan2(a.y, a.x);
    if (step > kPi)
        step -= 2.0f * kPi;
    else if (step < -kPi)
        step += 2.0f * kPi;
    return total + step;
}

f32 SnapTurn(f32 radians, f32 step) {
    return step > 0.0f ? std::round(radians / step) * step : radians;
}

Vector2f ScaleFactors(const Hit& hit, const Vector2f& pivot, const Vector2f& press, const Vector2f& now, bool free,
                      f32 snap) {
    const Vector2f from{press.x - pivot.x, press.y - pivot.y};
    const Vector2f to{now.x - pivot.x, now.y - pivot.y};
    // The box is grown round its handles, so a grab is never on the pivot's
    // own line; the guard is for a caller that grabs there anyway.
    const auto ratio = [](f32 there, f32 here) { return std::abs(here) > 1e-12f ? there / here : 1.0f; };
    const auto settle = [snap](f32 factor) {
        if (snap > 0.0f)
            factor = std::round(factor / snap) * snap;
        return std::max(factor, kMinScale);
    };
    if (hit.handle == Handle::Corner) {
        if (free)
            return Vector2f{settle(ratio(to.x, from.x)), settle(ratio(to.y, from.y))};
        // Along the diagonal the corner was grabbed on.
        const f32 s = settle(ratio(to.dot(from), from.dot(from)));
        return Vector2f{s, s};
    }
    if (hit.handle == Handle::Side)
        return SideAxis(hit.index) == 0 ? Vector2f{settle(ratio(to.x, from.x)), 1.0f}
                                        : Vector2f{1.0f, settle(ratio(to.y, from.y))};
    return Vector2f{1.0f, 1.0f};
}

Typed ParseTyped(const char* text) {
    Typed out;
    if (!text)
        return out;
    const char* at = text;
    const auto skip = [&]() {
        while (*at == ' ' || *at == '\t' || *at == ',')
            ++at;
    };
    skip();
    std::string word;
    while (std::isalpha(static_cast<unsigned char>(*at)))
        word += static_cast<char>(std::tolower(static_cast<unsigned char>(*at++)));
    f32 numbers[2] = {0.0f, 0.0f};
    u32 count = 0;
    for (skip(); *at != '\0' && count < 2; skip()) {
        char* end = nullptr;
        const f32 value = std::strtof(at, &end);
        if (end == at || !std::isfinite(value))
            return {};
        numbers[count++] = value;
        at = end;
    }
    if (*at != '\0' || count == 0)
        return {};
    if (word == "m" || word == "move") {
        out.kind = Typed::Kind::Move;
        out.delta = Vector2f{numbers[0], count > 1 ? numbers[1] : 0.0f};
    } else if ((word == "r" || word == "rotate") && count == 1) {
        out.kind = Typed::Kind::Rotate;
        out.radians = -numbers[0] * kPi / 180.0f;
    } else if (word == "s" || word == "scale") {
        const Vector2f k{numbers[0], count > 1 ? numbers[1] : numbers[0]};
        if (std::abs(k.x) < 1e-6f || std::abs(k.y) < 1e-6f)
            return {};
        out.kind = Typed::Kind::Scale;
        out.scale = k;
    }
    return out;
}

} // namespace whiteout::flakes::uv_gizmo
