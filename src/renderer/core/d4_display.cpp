#include "core/d4_display.h"

#include <whiteout/common_types.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::core {

namespace {

constexpr i32 kN = kD4ClutSize;

f32 Saturate(f32 v) {
    return std::clamp(v, 0.0f, 1.0f);
}

// postfx_identity_lut's texel i, the inverse of the lookup's encode in half
// floats. The file's values scatter within 0.5% of these (an approximate exp2
// where it was made). Through the display that is 0.06/255 on average, but up
// to 2.5/255 where a saturated colour's least channel nears black.
f32 IdentityTexel(i32 i) {
    const f32 v = std::exp2(static_cast<f32>(i) * (20.0f / 63.0f) - 10.0f) - 1.0f / 1024.0f;
    return f16::from_float(v).to_float();
}

// Where a linear, clamped read at @p u lands: the lower texel and the weight
// of the next.
void Tap(f32 u, i32& j, i32& j1, f32& t) {
    const f32 p = std::clamp(u * static_cast<f32>(kN) - 0.5f, 0.0f, static_cast<f32>(kN - 1));
    j = static_cast<i32>(p);
    j1 = std::min(j + 1, kN - 1);
    t = p - static_cast<f32>(j);
}

// The shoulder at the SDR default T 0.5.
f32 Shoulder(f32 x) {
    constexpr f32 kT = 0.5f;
    if (x < kT)
        return x;
    return (1.0f - std::exp2((x - kT) / (1.0f - kT) * -1.442695f)) * (1.0f - kT) + kT;
}

// `main_cs_build_CLUT_BT709` on one input. The grading tables are the identity
// and the colour-blind matrix is off, so @p g is the identity table's read;
// the exposure factor and the final pow's exponent are 1.
void ClutTexel(const f32 g[3], f32 out[3]) {
    const f32 c[3] = {
        std::max(1.6605f * g[0] + -0.5877f * g[1] + -0.0728f * g[2], 0.0f),
        std::max(-0.1246f * g[0] + 1.133f * g[1] + -0.0084f * g[2], 0.0f),
        std::max(-0.0182f * g[0] + -0.1006f * g[1] + 1.1187f * g[2], 0.0f),
    };
    const f32 luma = c[0] * 0.2126f + c[1] * 0.7152f + c[2] * 0.0722f;
    const f32 scale = luma > 0.0f ? Shoulder(luma) / luma : 0.0f;
    for (i32 k = 0; k < 3; ++k) {
        const f32 each = Shoulder(c[k]);
        out[k] = Saturate((c[k] * scale - each) * 0.66f + each);
    }
}

std::vector<u16> BuildClut() {
    f32 row[kN], g[kN];
    for (i32 i = 0; i < kN; ++i)
        row[i] = IdentityTexel(i);
    // The builder reads the identity table at i / 63, between texel centres.
    for (i32 i = 0; i < kN; ++i) {
        i32 j = 0, j1 = 0;
        f32 t = 0.0f;
        Tap(static_cast<f32>(i) / static_cast<f32>(kN - 1), j, j1, t);
        g[i] = row[j] * (1.0f - t) + row[j1] * t;
    }
    std::vector<u16> table(static_cast<usize>(kN) * kN * kN * 4);
    usize at = 0;
    const u16 one = f16::from_float(1.0f).raw;
    for (i32 z = 0; z < kN; ++z)
        for (i32 y = 0; y < kN; ++y)
            for (i32 x = 0; x < kN; ++x) {
                const f32 in[3] = {g[x], g[y], g[z]};
                f32 c[3];
                ClutTexel(in, c);
                table[at++] = f16::from_float(c[0]).raw;
                table[at++] = f16::from_float(c[1]).raw;
                table[at++] = f16::from_float(c[2]).raw;
                table[at++] = one;
            }
    return table;
}

// A linear, clamped read of a 64³ RGBA half table at @p u: the display map's
// of the CLUT, and the builder's of a grading table.
void ReadClut(std::span<const u16> table, const f32 u[3], f32 out[3]) {
    i32 lo[3], hi[3];
    f32 w[3];
    for (i32 k = 0; k < 3; ++k)
        Tap(u[k], lo[k], hi[k], w[k]);
    out[0] = out[1] = out[2] = 0.0f;
    for (i32 corner = 0; corner < 8; ++corner) {
        f32 weight = 1.0f;
        i32 at[3];
        for (i32 k = 0; k < 3; ++k) {
            const bool up = (corner >> k) & 1;
            at[k] = up ? hi[k] : lo[k];
            weight *= up ? w[k] : 1.0f - w[k];
        }
        const usize texel = ((static_cast<usize>(at[2]) * kN + at[1]) * kN + at[0]) * 4;
        for (i32 k = 0; k < 3; ++k)
            out[k] += weight * f16::from_raw(table[texel + k]).to_float();
    }
}

} // namespace

const std::vector<u16>& D4Clut() {
    static const std::vector<u16> table = BuildClut();
    return table;
}

std::vector<u16> D4BuildClut(std::span<const u16> grading) {
    std::vector<u16> table(static_cast<usize>(kN) * kN * kN * 4);
    if (grading.size() < table.size())
        return {};
    usize at = 0;
    const u16 one = f16::from_float(1.0f).raw;
    constexpr f32 kStep = 1.0f / static_cast<f32>(kN - 1);
    for (i32 z = 0; z < kN; ++z)
        for (i32 y = 0; y < kN; ++y)
            for (i32 x = 0; x < kN; ++x) {
                const f32 u[3] = {static_cast<f32>(x) * kStep, static_cast<f32>(y) * kStep, static_cast<f32>(z) * kStep};
                f32 g[3], c[3];
                ReadClut(grading, u, g);
                ClutTexel(g, c);
                table[at++] = f16::from_float(c[0]).raw;
                table[at++] = f16::from_float(c[1]).raw;
                table[at++] = f16::from_float(c[2]).raw;
                table[at++] = one;
            }
    return table;
}

void D4Display(const f32 x[3], f32 out[3]) {
    D4Display(D4Clut(), x, out);
}

void D4Display(std::span<const u16> table, const f32 x[3], f32 out[3], f32 whiteLevel) {
    // The white level, with no bloom: the brightest channel held at the level.
    const f32 k = Saturate(1.0f - whiteLevel / (std::max({x[0], x[1], x[2]}) + 0.001f));
    f32 c[3];
    for (i32 i = 0; i < 3; ++i)
        c[i] = std::max(x[i] - k * x[i] + k * kD4BloomPreserve * x[i], 0.0f);
    // BT.709 -> BT.2020, then the table's coordinate.
    const f32 wide[3] = {
        0.6274f * c[0] + 0.3293f * c[1] + 0.0433f * c[2],
        0.0691f * c[0] + 0.9195f * c[1] + 0.0114f * c[2],
        0.0164f * c[0] + 0.088f * c[1] + 0.8956f * c[2],
    };
    f32 u[3];
    for (i32 i = 0; i < 3; ++i)
        u[i] = Saturate((std::log2(wide[i] + 1.0f / 1024.0f) + 10.0f) * 0.05f);
    ReadClut(table, u, out);
}

void D4DisplayInverse(const f32 d[3], f32 out[3]) {
    D4DisplayInverse(D4Clut(), d, out, kD4WhiteLevel);
}

void D4DisplayInverse(std::span<const u16> table, const f32 d[3], f32 out[3], f32 whiteLevel) {
    f32 target[3];
    for (i32 k = 0; k < 3; ++k) {
        target[k] = std::clamp(d[k], 0.0f, 0.995f);
        out[k] = target[k];
    }
    // Newton with the three slopes of each channel: near the ceiling the shoulder
    // on luma ties them together, and there it is next to flat, so a step is a
    // doubling at most and one that ends further off is halved.
    constexpr f32 kCeiling = 6.0f;
    const auto offBy = [&](const f32 x[3], f32 err[3]) {
        f32 got[3];
        D4Display(table, x, got, whiteLevel);
        f32 most = 0.0f;
        for (i32 k = 0; k < 3; ++k) {
            err[k] = target[k] - got[k];
            most = std::max(most, std::abs(err[k]));
        }
        return most;
    };
    f32 err[3];
    f32 off = offBy(out, err);
    for (i32 it = 0; it < 32 && off > 1e-5f; ++it) {
        f32 slope[3][3];
        for (i32 c = 0; c < 3; ++c) {
            f32 nudged[3] = {out[0], out[1], out[2]}, moved[3];
            const f32 h = std::max(out[c] * 1e-2f, 1e-5f);
            nudged[c] += h;
            offBy(nudged, moved);
            for (i32 k = 0; k < 3; ++k)
                slope[k][c] = (err[k] - moved[k]) / h + (k == c ? 1e-3f : 0.0f);
        }
        const auto minor = [&](i32 r, i32 c) {
            const i32 r1 = (r + 1) % 3, r2 = (r + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
            return slope[r1][c1] * slope[r2][c2] - slope[r1][c2] * slope[r2][c1];
        };
        const f32 det = slope[0][0] * minor(0, 0) + slope[0][1] * minor(0, 1) + slope[0][2] * minor(0, 2);
        if (std::abs(det) < 1e-12f)
            break;
        f32 step[3];
        for (i32 c = 0; c < 3; ++c)
            step[c] = (minor(0, c) * err[0] + minor(1, c) * err[1] + minor(2, c) * err[2]) / det;
        bool better = false;
        for (f32 part = 1.0f; part > 0.01f && !better; part *= 0.5f) {
            f32 next[3], nextErr[3];
            for (i32 k = 0; k < 3; ++k)
                next[k] = std::clamp(out[k] + part * step[k], out[k] * 0.5f, std::min(out[k] * 2.0f + 0.01f, kCeiling));
            const f32 nextOff = offBy(next, nextErr);
            if (nextOff >= off)
                continue;
            better = true;
            off = nextOff;
            std::copy(next, next + 3, out);
            std::copy(nextErr, nextErr + 3, err);
        }
        if (!better)
            break;
    }
}

} // namespace whiteout::flakes::renderer::core
