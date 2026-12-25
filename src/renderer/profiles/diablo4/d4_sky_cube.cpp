#include "renderer/profiles/diablo4/d4_sky_cube.h"

#include "renderer/profiles/diablo4/d4_game_constants.h"

#include <whiteout/common_types.h>
#include <whiteout/vector_types.h>

#include <algorithm>
#include <cmath>
#include <thread>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

constexpr f32 kPi = 3.14159265f;
constexpr f32 kY0 = 0.282095f; // the bands' basis constants
constexpr f32 kY1 = 0.488603f;

template <class Fn>
void ParallelFor(u32 count, Fn&& fn) {
    const u32 threads = std::clamp(std::thread::hardware_concurrency(), 1u, std::min(count, 8u));
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (u32 t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (u32 i = t; i < count; i += threads)
                fn(i);
        });
    for (std::thread& th : pool)
        th.join();
}

Vector3f Unit(const Vector3f& v) {
    const f32 l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 0.0f ? Vector3f{v.x / l, v.y / l, v.z / l} : Vector3f{0.0f, 0.0f, 1.0f};
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

void Add(Vector3f& to, const Vector3f& c, f32 w) {
    to.x += c.x * w;
    to.y += c.y * w;
    to.z += c.z * w;
}

// Unnormalised, through face @p f at (@p u, @p v) in -1..1, v down.
Vector3f FaceDirection(i32 f, f32 u, f32 v) {
    switch (f) {
    case 0: return {1.0f, -v, -u};
    case 1: return {-1.0f, -v, u};
    case 2: return {u, 1.0f, v};
    case 3: return {u, -1.0f, -v};
    case 4: return {u, -v, 1.0f};
    default: return {-u, -v, -1.0f};
    }
}

Vector3f TexelDirection(i32 face, i32 x, i32 y, i32 size) {
    const f32 n = static_cast<f32>(size);
    return Unit(FaceDirection(face, 2.0f * (static_cast<f32>(x) + 0.5f) / n - 1.0f,
                              2.0f * (static_cast<f32>(y) + 0.5f) / n - 1.0f));
}

struct Level {
    i32 size = 0;
    std::vector<Vector3f> texels; // six faces
};

Vector3f Read(const Level& l, const Vector3f& d) {
    const f32 ax = std::abs(d.x), ay = std::abs(d.y), az = std::abs(d.z);
    i32 face;
    f32 u, v, m;
    if (ax >= ay && ax >= az) {
        face = d.x > 0.0f ? 0 : 1;
        m = ax;
        u = d.x > 0.0f ? -d.z : d.z;
        v = -d.y;
    } else if (ay >= az) {
        face = d.y > 0.0f ? 2 : 3;
        m = ay;
        u = d.x;
        v = d.y > 0.0f ? d.z : -d.z;
    } else {
        face = d.z > 0.0f ? 4 : 5;
        m = az;
        u = d.z > 0.0f ? d.x : -d.x;
        v = -d.y;
    }
    const f32 last = static_cast<f32>(l.size - 1);
    const f32 px = std::clamp((u / m + 1.0f) * 0.5f * static_cast<f32>(l.size) - 0.5f, 0.0f, last);
    const f32 py = std::clamp((v / m + 1.0f) * 0.5f * static_cast<f32>(l.size) - 0.5f, 0.0f, last);
    const i32 x0 = static_cast<i32>(px), y0 = static_cast<i32>(py);
    const i32 x1 = std::min(x0 + 1, l.size - 1), y1 = std::min(y0 + 1, l.size - 1);
    const f32 fx = px - static_cast<f32>(x0), fy = py - static_cast<f32>(y0);
    const Vector3f* t = l.texels.data() + static_cast<usize>(face) * l.size * l.size;
    Vector3f out{0.0f, 0.0f, 0.0f};
    Add(out, t[y0 * l.size + x0], (1.0f - fx) * (1.0f - fy));
    Add(out, t[y0 * l.size + x1], fx * (1.0f - fy));
    Add(out, t[y1 * l.size + x0], (1.0f - fx) * fy);
    Add(out, t[y1 * l.size + x1], fx * fy);
    return out;
}

// The source and its halvings.
std::vector<Level> Halvings(std::span<const Vector3f> faces, i32 size) {
    std::vector<Level> levels;
    levels.push_back({size, {faces.begin(), faces.begin() + static_cast<std::ptrdiff_t>(6) * size * size}});
    while (levels.back().size > 1) {
        const Level& from = levels.back();
        Level to{from.size / 2, {}};
        to.texels.resize(static_cast<usize>(6) * to.size * to.size);
        for (i32 f = 0; f < 6; ++f) {
            const Vector3f* in = from.texels.data() + static_cast<usize>(f) * from.size * from.size;
            Vector3f* out = to.texels.data() + static_cast<usize>(f) * to.size * to.size;
            for (i32 y = 0; y < to.size; ++y)
                for (i32 x = 0; x < to.size; ++x) {
                    Vector3f sum{0.0f, 0.0f, 0.0f};
                    for (i32 k = 0; k < 4; ++k)
                        Add(sum, in[(2 * y + (k >> 1)) * from.size + 2 * x + (k & 1)], 0.25f);
                    out[y * to.size + x] = sum;
                }
        }
        levels.push_back(std::move(to));
    }
    return levels;
}

std::array<Vector4f, 3> Project(const Level& l) {
    f64 sum[3][4] = {};
    const f32 n = static_cast<f32>(l.size);
    const Vector3f* texel = l.texels.data();
    for (i32 f = 0; f < 6; ++f)
        for (i32 y = 0; y < l.size; ++y)
            for (i32 x = 0; x < l.size; ++x, ++texel) {
                const f32 u = 2.0f * (static_cast<f32>(x) + 0.5f) / n - 1.0f;
                const f32 v = 2.0f * (static_cast<f32>(y) + 0.5f) / n - 1.0f;
                const f32 r2 = 1.0f + u * u + v * v;
                const f32 solid = 4.0f / (n * n * r2 * std::sqrt(r2));
                const Vector3f d = Unit(FaceDirection(f, u, v));
                const f32 basis[4] = {kY0, -kY1 * d.y, kY1 * d.z, -kY1 * d.x};
                const f32 c[3] = {texel->x, texel->y, texel->z};
                for (i32 k = 0; k < 3; ++k)
                    for (i32 b = 0; b < 4; ++b)
                        sum[k][b] += static_cast<f64>(c[k]) * basis[b] * solid;
            }
    std::array<Vector4f, 3> rows;
    for (i32 k = 0; k < 3; ++k)
        rows[static_cast<usize>(k)] = {static_cast<f32>(sum[k][0]), static_cast<f32>(sum[k][1]),
                                       static_cast<f32>(sum[k][2]), static_cast<f32>(sum[k][3])};
    return rows;
}

// One GGX tap about +Z: the reflection of a view along the normal, its n.l,
// and the source level whose texel covers the tap's share of the lobe.
struct Tap {
    Vector3f l;
    f32 level;
};

std::vector<Tap> LobeTaps(f32 roughness, i32 sourceSize) {
    constexpr u32 kTaps = 128;
    const f32 a = roughness * roughness, a2 = a * a;
    const f32 texel = 4.0f * kPi / (6.0f * static_cast<f32>(sourceSize) * static_cast<f32>(sourceSize));
    std::vector<Tap> taps;
    taps.reserve(kTaps);
    for (u32 i = 0; i < kTaps; ++i) {
        u32 r = i;
        r = (r << 16) | (r >> 16);
        r = ((r & 0x00FF00FFu) << 8) | ((r & 0xFF00FF00u) >> 8);
        r = ((r & 0x0F0F0F0Fu) << 4) | ((r & 0xF0F0F0F0u) >> 4);
        r = ((r & 0x33333333u) << 2) | ((r & 0xCCCCCCCCu) >> 2);
        r = ((r & 0x55555555u) << 1) | ((r & 0xAAAAAAAAu) >> 1);
        const f32 phi = 2.0f * kPi * static_cast<f32>(r) * 2.3283064365386963e-10f;
        const f32 y = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kTaps);
        const f32 cosT = std::sqrt((1.0f - y) / ((a2 - 1.0f) * y + 1.0f));
        const f32 sinT = std::sqrt(std::max(1.0f - cosT * cosT, 0.0f));
        const Vector3f l{2.0f * cosT * sinT * std::cos(phi), 2.0f * cosT * sinT * std::sin(phi),
                         2.0f * cosT * cosT - 1.0f};
        if (l.z <= 0.0f)
            continue;
        const f32 d = (a2 - 1.0f) * cosT * cosT + 1.0f;
        const f32 pdf = a2 / (kPi * d * d) * 0.25f;
        taps.push_back({l, std::max(0.5f * std::log2(1.0f / (static_cast<f32>(kTaps) * pdf) / texel) + 1.0f, 0.0f)});
    }
    return taps;
}

Vector3f ReadLevel(const std::vector<Level>& levels, const Vector3f& d, f32 level) {
    const f32 top = std::min(level, static_cast<f32>(levels.size() - 1));
    const usize lo = static_cast<usize>(top);
    const usize hi = std::min(lo + 1, levels.size() - 1);
    const f32 t = top - static_cast<f32>(lo);
    Vector3f out{0.0f, 0.0f, 0.0f};
    Add(out, Read(levels[lo], d), 1.0f - t);
    if (t > 0.0f)
        Add(out, Read(levels[hi], d), t);
    return out;
}

Vector3f Blurred(const std::vector<Level>& levels, const std::vector<Tap>& taps, const Vector3f& n) {
    const Vector3f up = std::abs(n.z) < 0.999f ? Vector3f{0.0f, 0.0f, 1.0f} : Vector3f{1.0f, 0.0f, 0.0f};
    const Vector3f x = Unit({up.y * n.z - up.z * n.y, up.z * n.x - up.x * n.z, up.x * n.y - up.y * n.x});
    const Vector3f y{n.y * x.z - n.z * x.y, n.z * x.x - n.x * x.z, n.x * x.y - n.y * x.x};
    Vector3f sum{0.0f, 0.0f, 0.0f};
    f32 weight = 0.0f;
    for (const Tap& t : taps) {
        const Vector3f d{x.x * t.l.x + y.x * t.l.y + n.x * t.l.z, x.y * t.l.x + y.y * t.l.y + n.y * t.l.z,
                         x.z * t.l.x + y.z * t.l.y + n.z * t.l.z};
        Add(sum, ReadLevel(levels, d, t.level), t.l.z);
        weight += t.l.z;
    }
    const f32 k = weight > 0.0f ? 1.0f / weight : 0.0f;
    return {sum.x * k, sum.y * k, sum.z * k};
}

f32 SmoothCurve(f32 t) {
    return t * t * (3.0f - 2.0f * t);
}

f32 Saturate(f32 v) {
    return std::clamp(v, 0.0f, 1.0f);
}

// `sky::scatter` toward @p dir from the ground, by the rows it reads. Without
// the sun's disc, which the sun's own light stands for [inferred: a probe's
// capture hides it, clearing 67.w].
Vector3f Scatter(const D4CbStatic& cb, const Vector3f& dir) {
    const Vector4f &ramp = cb[58], &rayleighShare = cb[59], &mieShare = cb[60], &shell = cb[61], &fog = cb[62],
                   &air = cb[63], &rayleighTint = cb[64], &mieTint = cb[65], &horizon = cb[66], &sunColor = cb[67];
    const Vector3f sunDir{cb[69].x, cb[69].y, cb[69].z};
    const f32 mu = Dot(dir, sunDir);
    const f32 rise = shell.x * Saturate(dir.z);
    const f32 rayLength = (std::sqrt(rise * rise + shell.w) - rise) * 0.99999f;
    const i32 samples = static_cast<i32>(horizon.z);
    const f32 step = rayLength / static_cast<f32>(samples);
    const f32 extinction[3] = {air.x, air.y, air.z};
    const f32 rayleighOf[3] = {rayleighShare.x, rayleighShare.y, rayleighShare.z};
    const f32 mieOf[3] = {mieShare.x, mieShare.y, mieShare.z};
    const f32 rayleigh = (mu * mu + 1.0f) * 0.059683103f;
    const f32 mie = std::pow(rayleighShare.w * mu + mieShare.w, -1.5f) * ramp.w;
    f32 out[3];
    for (i32 c = 0; c < 3; ++c) {
        const f32 stepThrough = std::exp(step * extinction[c]);
        const f32 stepScatter = 1.0f - stepThrough;
        f32 through = 1.0f, rayleighSum = 0.0f, mieSum = 0.0f;
        for (i32 k = 0; k <= samples; ++k) {
            const f32 t = static_cast<f32>(k) * step;
            const Vector3f p{dir.x * t, dir.y * t, dir.z * t + shell.x};
            const f32 below = shell.y - Dot(p, p);
            const f32 toSun = shell.x + t * mu; // as the program has it
            const f32 sunRay = std::sqrt(std::max(below + toSun * toSun, 0.0f)) - toSun;
            const f32 lit = std::exp(extinction[c] * sunRay) * through;
            rayleighSum += stepScatter * rayleigh * rayleighOf[c] * lit;
            mieSum += lit * (mie * stepScatter * mieOf[c]);
            through *= stepThrough;
        }
        const f32 tint[2] = {c == 0 ? mieTint.x : c == 1 ? mieTint.y : mieTint.z,
                             c == 0 ? rayleighTint.x : c == 1 ? rayleighTint.y : rayleighTint.z};
        const f32 sun = fog.w * (c == 0 ? sunColor.x : c == 1 ? sunColor.y : sunColor.z);
        const f32 scattered = sun * (tint[0] * mieSum + tint[1] * rayleighSum);
        const f32 haze = c == 0 ? fog.x : c == 1 ? fog.y : fog.z;
        const f32 lift = 1.0f - SmoothCurve(Saturate(dir.z / horizon.y));
        out[c] = (haze - scattered) * (air.w * lift) + scattered;
    }
    return {out[0], out[1], out[2]};
}

} // namespace

std::shared_ptr<const D4SkyCube> D4MakeSkyCube(std::span<const Vector3f> faces, i32 size) {
    if (size < 1 || faces.size() < static_cast<usize>(6) * size * size)
        return nullptr;
    const std::vector<Level> levels = Halvings(faces, size);
    auto cube = std::make_shared<D4SkyCube>();
    const auto level = std::find_if(levels.begin(), levels.end(), [](const Level& l) { return l.size <= 64; });
    cube->sh = Project(*level);

    std::array<usize, D4SkyCube::kMips> mipAt{};
    usize face = 0;
    for (i32 m = 0; m < D4SkyCube::kMips; ++m) {
        mipAt[static_cast<usize>(m)] = face;
        const usize s = static_cast<usize>(D4SkyCube::kSize >> m);
        face += s * s * 4;
    }
    cube->texels.resize(face * 6);
    // Mip 0 is a mirror's: the source at the cube's size.
    const f32 mirror = std::log2(static_cast<f32>(size) / static_cast<f32>(D4SkyCube::kSize));
    for (i32 m = 0; m < D4SkyCube::kMips; ++m) {
        const i32 s = D4SkyCube::kSize >> m;
        const std::vector<Tap> taps =
            m == 0 ? std::vector<Tap>{} : LobeTaps(static_cast<f32>(m) / static_cast<f32>(D4SkyCube::kMips - 1), size);
        ParallelFor(static_cast<u32>(6 * s), [&](u32 row) {
            const i32 f = static_cast<i32>(row) / s, y = static_cast<i32>(row) % s;
            u16* out = cube->texels.data() + face * static_cast<usize>(f) + mipAt[static_cast<usize>(m)] +
                       static_cast<usize>(y) * s * 4;
            for (i32 x = 0; x < s; ++x) {
                const Vector3f d = TexelDirection(f, x, y, s);
                const Vector3f c = m == 0 ? ReadLevel(levels, d, std::max(mirror, 0.0f)) : Blurred(levels, taps, d);
                *out++ = f16::from_float(std::min(c.x, 65504.0f)).raw;
                *out++ = f16::from_float(std::min(c.y, 65504.0f)).raw;
                *out++ = f16::from_float(std::min(c.z, 65504.0f)).raw;
                *out++ = f16::from_float(1.0f).raw;
            }
        });
    }
    return cube;
}

std::shared_ptr<const D4SkyCube> D4ScatteredSky(const Vector3f& toSun) {
    D4GameView view;
    view.sunDir = Unit(toSun);
    view.sunTint = {1.0f, 1.0f, 1.0f};
    view.sunIntensity = 1.0f;
    D4CbStatic cb{};
    FillD4GameStatic(cb, view);

    constexpr i32 n = 64;
    std::vector<Vector3f> faces(static_cast<usize>(6) * n * n);
    ParallelFor(static_cast<u32>(6 * n), [&](u32 row) {
        const i32 f = static_cast<i32>(row) / n, y = static_cast<i32>(row) % n;
        for (i32 x = 0; x < n; ++x) {
            const Vector3f d = TexelDirection(f, x, y, n);
            faces[static_cast<usize>(row) * n + x] = d.z > 0.0f ? Scatter(cb, d) : Vector3f{0.0f, 0.0f, 0.0f};
        }
    });
    // The ground's light: the sky's over the upper half, and the sun's.
    constexpr f32 kAlbedo = 0.18f;
    f64 lit[3] = {};
    for (i32 f = 0; f < 6; ++f)
        for (i32 y = 0; y < n; ++y)
            for (i32 x = 0; x < n; ++x) {
                const f32 u = 2.0f * (static_cast<f32>(x) + 0.5f) / n - 1.0f;
                const f32 v = 2.0f * (static_cast<f32>(y) + 0.5f) / n - 1.0f;
                const f32 r2 = 1.0f + u * u + v * v;
                const f32 up = TexelDirection(f, x, y, n).z;
                if (up <= 0.0f)
                    continue;
                const f32 w = up * 4.0f / (n * n * r2 * std::sqrt(r2));
                const Vector3f& c = faces[(static_cast<usize>(f) * n + y) * n + x];
                lit[0] += static_cast<f64>(c.x) * w;
                lit[1] += static_cast<f64>(c.y) * w;
                lit[2] += static_cast<f64>(c.z) * w;
            }
    const f32 sun = std::max(view.sunDir.z, 0.0f);
    const auto bounced = [&](f64 sky) { return (static_cast<f32>(sky) + sun) * kAlbedo / kPi; };
    const Vector3f ground{bounced(lit[0]), bounced(lit[1]), bounced(lit[2])};
    // The sky sinks into it over the band the program fades by.
    const f32 depth = std::max(cb[66].x, 1e-4f);
    for (i32 f = 0; f < 6; ++f)
        for (i32 y = 0; y < n; ++y)
            for (i32 x = 0; x < n; ++x) {
                const Vector3f d = TexelDirection(f, x, y, n);
                if (d.z > 0.0f)
                    continue;
                const f32 sink = SmoothCurve(Saturate(-d.z / depth));
                Vector3f& c = faces[(static_cast<usize>(f) * n + y) * n + x];
                c = Scatter(cb, d);
                c = {c.x + (ground.x - c.x) * sink, c.y + (ground.y - c.y) * sink, c.z + (ground.z - c.z) * sink};
            }
    return D4MakeSkyCube(faces, n);
}

std::array<Vector4f, 3> D4TurnedSh(const std::array<Vector4f, 3>& sh, f32 angle, const Vector3f& scale) {
    const f32 c = std::cos(angle), s = std::sin(angle);
    const f32 k[3] = {scale.x, scale.y, scale.z};
    std::array<Vector4f, 3> out;
    for (usize i = 0; i < 3; ++i) {
        // (.w, .y) are minus the band's x and y, and turn as a vector does.
        const Vector4f& r = sh[i];
        out[i] = {r.x * k[i], (r.w * s + r.y * c) * k[i], r.z * k[i], (r.w * c - r.y * s) * k[i]};
    }
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
