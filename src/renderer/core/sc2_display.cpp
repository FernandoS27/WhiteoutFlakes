#include "core/sc2_display.h"

#include "core/display_inverse.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::core {

namespace {

constexpr i32 kN = kSc2GradeSize;
constexpr f32 kThird = 1.0f / 3.0f;

// 0 for what is not a number, as the game's comparisons leave it.
f32 Saturate(f32 v) {
    return v >= 0.0f ? std::min(v, 1.0f) : 0.0f;
}

// Hue in turns, held in [0, 1] with both ends allowed.
f32 WrapHue(f32 h) {
    while (h < 0.0f)
        h += 1.0f;
    while (h > 1.0f)
        h -= 1.0f;
    return h;
}

void ToHsl(const f32 c[3], f32& h, f32& s, f32& l) {
    const f32 lo = std::min({c[0], c[1], c[2]});
    const f32 hi = std::max({c[0], c[1], c[2]});
    const f32 span = hi - lo;
    l = 0.5f * (hi + lo);
    h = s = 0.0f;
    if (span == 0.0f)
        return;
    s = span / (l < 0.5f ? hi + lo : (2.0f - hi) - lo);
    if (hi == c[0])
        h = (c[1] - c[2]) / span;
    else if (hi == c[1])
        h = (c[2] - c[0]) / span + 2.0f;
    else
        h = (c[0] - c[1]) / span + 4.0f;
    h = WrapHue(h * (1.0f / 6.0f));
}

void FromHsl(f32 h, f32 s, f32 l, f32 out[3]) {
    if (s == 0.0f) {
        out[0] = out[1] = out[2] = l;
        return;
    }
    const f32 top = l >= 0.5f ? (l + s) - s * l : (s + 1.0f) * l;
    const f32 bottom = (l + l) - top;
    const f32 at[3] = {h + kThird, h, h - kThird};
    for (i32 k = 0; k < 3; ++k) {
        const f32 t = WrapHue(at[k]);
        if (6.0f * t < 1.0f)
            out[k] = (top - bottom) * 6.0f * t + bottom;
        else if (t + t < 1.0f)
            out[k] = top;
        else if (3.0f * t < 2.0f)
            out[k] = (top - bottom) * 6.0f * (2.0f * kThird - t) + bottom;
        else
            out[k] = bottom;
    }
}

// Where the shader's read lands on one axis: the lower cell and the weight of
// the next. hdr.fx adds half a cell to the colour, so 0 is the first cell's
// middle; the last cell holds from 240 / 256 up.
void Tap(f32 v, i32& lo, i32& hi, f32& w) {
    const f32 at = std::min(Saturate(v) * static_cast<f32>(kN), static_cast<f32>(kN - 1));
    lo = static_cast<i32>(at);
    hi = std::min(lo + 1, kN - 1);
    w = at - static_cast<f32>(lo);
}

} // namespace

void Sc2GradeColor(const Sc2Grade& g, const f32 in[3], f32 out[3]) {
    f32 h, s, l;
    ToHsl(in, h, s, l);
    // The levels, on the lightness: an input gamma under 1 brightens, up to a
    // power of 10, and one over 1 darkens.
    const f32 t = Saturate((l - g.inputLow) / (g.inputHigh - g.inputLow));
    f32 power = g.inputGamma;
    if (power < 1.0f)
        power = (1.0f - power) * 9.0f + 1.0f;
    else if (power > 1.0f)
        power = (1.0f - power) * (1.0f / 9.0f) + 1.0f;
    const f32 levelled =
        ((g.outputHigh - g.outputLow) * static_cast<f32>(std::pow(static_cast<f64>(t), static_cast<f64>(power))) + g.outputLow) *
        g.brightness;
    l = static_cast<f32>(std::pow(static_cast<f64>(levelled), static_cast<f64>(g.contrast)));
    if (!g.colorize) {
        h += g.hue;
        s += g.saturation;
        l += g.lightness;
    }
    f32 whole;
    h = std::modf(std::abs(h), &whole);
    l = Saturate(l);
    FromHsl(h, Saturate(s), l, out);
    if (g.colorize) {
        f32 tint[3];
        FromHsl(g.hue, g.saturation, Saturate(g.lightness + l), tint);
        for (i32 k = 0; k < 3; ++k)
            out[k] = tint[k] * g.blend + out[k] * (1.0f - g.blend);
    }
    for (i32 k = 0; k < 3; ++k)
        out[k] = Saturate(out[k]);
}

Sc2GradeTable::Sc2GradeTable(const Sc2Grade& of) : grade(of), texels(static_cast<usize>(kN) * kN * kN * 4) {
    constexpr f32 kStep = 16.0f / 255.0f;
    usize at = 0;
    for (i32 b = 0; b < kN; ++b)
        for (i32 g = 0; g < kN; ++g)
            for (i32 r = 0; r < kN; ++r) {
                const f32 in[3] = {static_cast<f32>(r) * kStep, static_cast<f32>(g) * kStep, static_cast<f32>(b) * kStep};
                f32 c[3];
                Sc2GradeColor(grade, in, c);
                for (const f32 v : c)
                    texels[at++] = static_cast<u8>(std::floor(v * 255.0f + 0.5f));
                texels[at++] = 255;
            }
}

void Sc2GradeTable::Apply(const f32 in[3], f32 out[3]) const {
    i32 lo[3], hi[3];
    f32 w[3];
    for (i32 k = 0; k < 3; ++k)
        Tap(in[k], lo[k], hi[k], w[k]);
    out[0] = out[1] = out[2] = 0.0f;
    for (i32 corner = 0; corner < 8; ++corner) {
        f32 weight = 1.0f / 255.0f;
        i32 at[3];
        for (i32 k = 0; k < 3; ++k) {
            const bool up = (corner >> k) & 1;
            at[k] = up ? hi[k] : lo[k];
            weight *= up ? w[k] : 1.0f - w[k];
        }
        const usize texel = ((static_cast<usize>(at[2]) * kN + at[1]) * kN + at[0]) * 4;
        for (i32 k = 0; k < 3; ++k)
            out[k] += weight * static_cast<f32>(texels[texel + k]);
    }
}

void Sc2GradeTable::Invert(const f32 d[3], f32 out[3]) const {
    // The map is flat past its last cell.
    constexpr f32 kCeiling = static_cast<f32>(kN - 1) / static_cast<f32>(kN);
    f32 target[3];
    for (i32 k = 0; k < 3; ++k) {
        target[k] = Saturate(d[k]);
        out[k] = std::min(target[k], kCeiling);
    }
    InvertDisplay([this](const f32 x[3], f32 got[3]) { Apply(x, got); }, target, kCeiling, out);
}

} // namespace whiteout::flakes::renderer::core
