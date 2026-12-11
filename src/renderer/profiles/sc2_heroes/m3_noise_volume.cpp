#include "renderer/profiles/sc2_heroes/m3_noise_volume.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

namespace {

/// The game's LCG (NoiseTable_Generate, 0x100D69460).
struct Lcg {
    u32 state = 0;
    u32 Next() {
        state = state * 214013u + 2531011u;
        return state;
    }
    /// A table draw: [-1, 1) in steps of 1/256.
    f32 Draw() {
        return static_cast<f32>(static_cast<i32>((Next() >> 16) & 0x1FFu) - 256) * 0.00390625f;
    }
};

/// What noise3 reads of NoiseTable_Generate's table: the permutation and the
/// 3D gradients, each with its 258-entry wrap copy.
struct PerlinTable {
    u32 seed = 0;
    u8 perm[514] = {};
    f32 grad3[514][3] = {};
};

/// rsqrtss and one Newton step, as the table normalises; from an exact root the
/// step changes nothing.
f32 InverseLength(f32 len2) {
    const f32 inv = 1.0f / std::sqrt(len2);
    return (inv * -0.5f) * ((len2 * inv) * inv + -3.0f);
}

PerlinTable MakePerlinTable(u32 seed) {
    PerlinTable t;
    t.seed = seed;
    Lcg rng{seed};
    for (u32 i = 0; i < 256; ++i) {
        t.perm[i] = static_cast<u8>(i);
        // The 1D and 2D gradients noise3 never reads; their draws still move
        // the stream.
        (void)rng.Draw();
        f32 x = rng.Draw();
        f32 y = rng.Draw();
        if (x == 0.0f && y == 0.0f) {
            x = rng.Draw();
            y = rng.Draw();
        }
        f32* g = t.grad3[i];
        g[0] = rng.Draw();
        g[1] = rng.Draw();
        g[2] = rng.Draw();
        if (g[0] == 0.0f && g[1] == 0.0f && g[2] == 0.0f) {
            g[0] = rng.Draw();
            g[1] = rng.Draw();
            g[2] = rng.Draw();
        }
        const f32 n = InverseLength(g[2] * g[2] + (g[1] * g[1] + g[0] * g[0]));
        g[0] *= n;
        g[1] *= n;
        g[2] *= n;
    }
    for (u32 i = 255; i >= 1; --i)
        std::swap(t.perm[i], t.perm[(rng.Next() >> 16) & 0xFFu]);
    for (u32 j = 0; j < 258; ++j) {
        t.perm[256 + j] = t.perm[j];
        std::copy(t.grad3[j], t.grad3[j] + 3, t.grad3[256 + j]);
    }
    return t;
}

/// noise3 (0x100D69F60): Ken Perlin's reference noise, its lattice offset by
/// 4096 and the seed added into every permutation index. The operations keep
/// the game's order.
f32 Noise3(const PerlinTable& t, f32 x, f32 y, f32 z) {
    const f32 tx = x + 4096.0f;
    const i32 bx = static_cast<i32>(tx);
    const f32 rx0 = tx - static_cast<f32>(bx);
    const f32 rx1 = rx0 + -1.0f;
    const f32 ty = y + 4096.0f;
    const i32 by = static_cast<i32>(ty);
    const f32 ry0 = ty - static_cast<f32>(by);
    const f32 ry1 = ry0 + -1.0f;
    const f32 tz = z + 4096.0f;
    const i32 bz = static_cast<i32>(tz);
    const u32 bz0 = static_cast<u8>(bz);
    const u32 bz1 = static_cast<u8>(bz + 1);
    const f32 rz0 = tz - static_cast<f32>(bz);
    const f32 rz1 = -1.0f + rz0;

    const u32 s = t.seed;
    const u32 i = t.perm[static_cast<u8>(s + static_cast<u32>(bx))];
    const u32 j = t.perm[static_cast<u8>(s + static_cast<u32>(bx) + 1u)];
    const u32 yb = static_cast<u32>(by) + s;
    const u32 b00 = t.perm[static_cast<u8>(yb + i)];
    const u32 b10 = t.perm[static_cast<u8>(yb + j)];
    const u32 b01 = t.perm[static_cast<u8>(i + yb + 1u)];
    const u32 b11 = t.perm[static_cast<u8>(j + yb + 1u)];

    const f32 sx = (-2.0f * rx0 + 3.0f) * (rx0 * rx0);
    const f32 sy = (3.0f - (ry0 + ry0)) * (ry0 * ry0);
    const f32 sz = (3.0f - (rz0 + rz0)) * (rz0 * rz0);
    const auto g = [&](u32 k) { return t.grad3[k]; };

    const f32* q = g(b00 + bz0);
    const f32 u0 = q[2] * rz0 + (q[1] * ry0 + q[0] * rx0);
    q = g(b10 + bz0);
    const f32 a = ((q[2] * rz0 + q[1] * ry0) + (q[0] * rx1 - u0)) * sx + u0;
    q = g(b01 + bz0);
    const f32 u1 = q[2] * rz0 + (q[1] * ry1 + q[0] * rx0);
    q = g(b11 + bz0);
    const f32 c = ((u1 - a) + (((rz0 * q[2]) + (q[1] * ry1)) + ((q[0] * rx1) - u1)) * sx) * sy + a;

    q = g(bz1 + b00);
    const f32 u2 = q[2] * rz1 + (q[1] * ry0 + q[0] * rx0);
    q = g(bz1 + b10);
    const f32 b = ((q[2] * rz1 + ry0 * q[1]) + (q[0] * rx1 - u2)) * sx + u2;
    q = g(bz1 + b01);
    const f32 u3 = q[2] * rz1 + (q[1] * ry1 + rx0 * q[0]);
    q = g(bz1 + b11);
    return ((b - c) + ((u3 - b) + (((rz1 * q[2]) + (ry1 * q[1])) + ((rx1 * q[0]) - u3)) * sx) * sy) * sz + c;
}

/// 0x1028C0D70: ln of the largest side, rounded, octaves of |noise3|, each
/// weighted by the amplitude and by 1 - z; the frequency starts at 2.2 and
/// grows by 2.2 an octave.
f32 Fractal(const PerlinTable& t, const u32 (&size)[3], f32 amplitude, f32 persistence, f32 x, f32 y, f32 z) {
    const f32 big = std::max(std::max(std::log(static_cast<f32>(size[2])), std::log(static_cast<f32>(size[0]))),
                             std::log(static_cast<f32>(size[1])));
    const i32 octaves = big <= 0.0f ? -static_cast<i32>(0.5f - big) : static_cast<i32>(big + 0.5f);
    const f32 fade = 1.0f - z;
    f32 sum = 0.0f;
    f32 amp = amplitude;
    f32 f = 2.2f;
    for (i32 o = 0; o < octaves; ++o) {
        const f32 n = Noise3(t, f * x, f * y, f * z);
        sum = sum + (amp * fade) * std::fabs(n);
        amp = amp * persistence;
        f = f * 2.2f;
    }
    return sum;
}

} // namespace

M3NoiseVolume M3RandomNoiseVolume() {
    M3NoiseVolume v;
    v.width = v.height = v.depth = 32;
    v.rgba.resize(static_cast<usize>(32) * 32 * 32 * 4);
    Lcg rng;
    // The game writes each voxel's bytes 2, 1, 0, 3 in that order.
    for (usize p = 0; p < v.rgba.size(); p += 4)
        for (const usize b : {2u, 1u, 0u, 3u})
            v.rgba[p + b] = static_cast<u8>((rng.Next() >> 16) & 0xFFu);
    return v;
}

M3NoiseVolume M3PerlinNoiseVolume(f32 amplitude, f32 persistence) {
    // InitFunc_3824's size; 0x102826F40 floors each side at 4.
    const u32 size[3] = {64, 64, 32};
    M3NoiseVolume v;
    v.width = size[0];
    v.height = size[1];
    v.depth = size[2];
    v.rgba.resize(static_cast<usize>(v.width) * v.height * v.depth * 4);
    const PerlinTable table = MakePerlinTable(0);
    const auto n = [&](f32 x, f32 y, f32 z) { return Fractal(table, size, amplitude, persistence, x, y, z); };
    const f32 sx = static_cast<f32>(size[0]) + -1.0f;
    const f32 sy = static_cast<f32>(size[1]) + -1.0f;
    const f32 sz = static_cast<f32>(size[2]) + -1.0f;
    usize at = 0;
    for (u32 zi = 0; zi < v.depth; ++zi) {
        const f32 tz = static_cast<f32>(zi) / sz;
        const f32 iz = 1.0f - tz;
        const f32 tz1 = tz + -1.0f;
        for (u32 yi = 0; yi < v.height; ++yi) {
            const f32 ty = static_cast<f32>(yi) / sy;
            const f32 iy = 1.0f - ty;
            const f32 ty1 = ty + -1.0f;
            for (u32 xi = 0; xi < v.width; ++xi) {
                const f32 tx = static_cast<f32>(static_cast<i32>(xi)) / sx;
                const f32 ix = 1.0f - tx;
                const f32 tx1 = tx + -1.0f;
                // The fractal blended across the unit cube from its eight
                // corners, each corner's copy shifted by one (0x1028C08D0).
                f32 front = n(tx, ty, tz) * ix;
                front = (n(tx1, ty, tz) * tx + front) * iy;
                const f32 b = n(tx1, ty1, tz) * tx;
                front = ((n(tx, ty1, tz) * ix + b) * ty + front) * iz;
                const f32 c = n(tx, ty, tz1) * ix;
                const f32 d = n(tx1, ty, tz1) * tx;
                const f32 e = n(tx1, ty1, tz1) * tx;
                const f32 f = n(tx, ty1, tz1);
                const f32 value = (((d + c) * iy + (f * ix + e) * ty) * tz + front) * 255.0f;
                // minss, a truncation, and zero below zero or for a NaN.
                const u8 grey = value >= 0.0f ? static_cast<u8>(static_cast<i32>(std::fmin(value, 255.0f))) : u8{0};
                v.rgba[at++] = grey;
                v.rgba[at++] = grey;
                v.rgba[at++] = grey;
                v.rgba[at++] = grey;
            }
        }
    }
    return v;
}

u32 M3NoiseAtlasColumns(u32 depth) {
    return std::clamp(depth, 1u, 8u);
}

std::vector<u8> M3NoiseAtlas(const M3NoiseVolume& volume, u32 columns) {
    columns = std::max(columns, 1u);
    const u32 rows = (volume.depth + columns - 1) / columns;
    const usize width = static_cast<usize>(volume.width) * columns;
    std::vector<u8> out(width * volume.height * rows * 4, 0);
    const usize row = static_cast<usize>(volume.width) * 4;
    for (u32 z = 0; z < volume.depth; ++z) {
        const usize ox = static_cast<usize>(z % columns) * volume.width;
        const usize oy = static_cast<usize>(z / columns) * volume.height;
        for (u32 y = 0; y < volume.height; ++y) {
            const u8* src = volume.rgba.data() + ((static_cast<usize>(z) * volume.height + y) * row);
            std::copy(src, src + row, out.data() + ((oy + y) * width + ox) * 4);
        }
    }
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
