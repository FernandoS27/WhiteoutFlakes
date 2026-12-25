#include "renderer/profiles/diablo4/d4_light_rig.h"

#include "core/d4_display.h"
#include "renderer/profiles/diablo4/d4_weather_light.h"

#include <whiteout/common_types.h>

#include <algorithm>
#include <cmath>
#include <thread>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

constexpr f32 kDegrees = 3.14159265f / 180.0f;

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

constexpr i32 kGameSize = 256;
constexpr u32 kSamples = 1024;
constexpr i32 kN = kD4SplitSumSize;

f32 Saturate(f32 v) {
    return std::clamp(v, 0.0f, 1.0f);
}

// `Hammersley1024`'s texel i, read at its centre: the radical inverse and
// (i + 0.5) / 1024.
f32 RadicalInverse(u32 i) {
    u32 r = 0;
    for (u32 b = 0; b < 10; ++b)
        r |= ((i >> b) & 1u) << (9 - b);
    return static_cast<f32>(r) / static_cast<f32>(kSamples);
}

// `main_ps_splitsum` down one column of its 256^2 target (roughness @p r):
// UE4's split sum with k = max(r^2, 0.001) / 2, as half floats.
void SplitSumColumn(f32 r, f32* out, i32 stride) {
    const f32 a = r * r;
    const f32 k = std::max(a, 0.001f) * 0.5f;
    // H = (sin t sin phi, -sin t cos phi, cos t) against V in the xz plane.
    f32 hx[kSamples], hz[kSamples];
    for (u32 i = 0; i < kSamples; ++i) {
        const f32 y = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kSamples);
        const f32 cosT = std::sqrt((1.0f - y) / ((a * a - 1.0f) * y + 1.0f));
        hx[i] = std::sqrt(1.0f - cosT * cosT) * std::sin(RadicalInverse(i) * 6.2831855f);
        hz[i] = cosT;
    }
    for (i32 row = 0; row < kGameSize; ++row) {
        const f32 nov = (static_cast<f32>(row) + 0.5f) / static_cast<f32>(kGameSize);
        const f32 vx = std::sqrt(1.0f - nov * nov);
        const f32 g1v = nov / (nov * (1.0f - k) + k);
        f32 sa = 0.0f, sb = 0.0f;
        for (u32 i = 0; i < kSamples; ++i) {
            const f32 voh = vx * hx[i] + nov * hz[i];
            const f32 nol = Saturate(2.0f * voh * hz[i] - nov);
            if (nol <= 0.0f)
                continue;
            const f32 v = Saturate(voh);
            const f32 gVis = g1v * v * (nol / (nol * (1.0f - k) + k)) / (Saturate(hz[i]) * nov);
            const f32 c = 1.0f - v;
            const f32 fc = c * c * c * c * c;
            sa += (1.0f - fc) * gVis;
            sb += fc * gVis;
        }
        out[row * stride] = f16::from_float(sa / static_cast<f32>(kSamples)).to_float();
        out[row * stride + 1] = f16::from_float(sb / static_cast<f32>(kSamples)).to_float();
    }
}

// A linear, clamped read of an n x n table of pairs at (u, v).
void Bilinear(const f32* t, i32 n, f32 u, f32 v, f32 out[2]) {
    const f32 px = std::clamp(u * static_cast<f32>(n) - 0.5f, 0.0f, static_cast<f32>(n - 1));
    const f32 py = std::clamp(v * static_cast<f32>(n) - 0.5f, 0.0f, static_cast<f32>(n - 1));
    const i32 x0 = static_cast<i32>(px), y0 = static_cast<i32>(py);
    const i32 x1 = std::min(x0 + 1, n - 1), y1 = std::min(y0 + 1, n - 1);
    const f32 fx = px - static_cast<f32>(x0), fy = py - static_cast<f32>(y0);
    for (i32 c = 0; c < 2; ++c) {
        const auto at = [&](i32 x, i32 y) { return t[(y * n + x) * 2 + c]; };
        out[c] = (at(x0, y0) * (1.0f - fx) + at(x1, y0) * fx) * (1.0f - fy) +
                 (at(x0, y1) * (1.0f - fx) + at(x1, y1) * fx) * fy;
    }
}

std::vector<u32> BuildSplitSum() {
    std::vector<f32> game(static_cast<usize>(kGameSize) * kGameSize * 2);
    ParallelFor(kGameSize, [&](u32 x) {
        SplitSumColumn((static_cast<f32>(x) + 0.5f) / static_cast<f32>(kGameSize), game.data() + x * 2,
                       kGameSize * 2);
    });
    std::vector<u32> table(static_cast<usize>(kN) * kN);
    for (i32 j = 0; j < kN; ++j)
        for (i32 i = 0; i < kN; ++i) {
            const f32 t = (static_cast<f32>(j) + 0.5f) / static_cast<f32>(kN);
            f32 ab[2];
            Bilinear(game.data(), kGameSize, (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kN), t * t, ab);
            table[static_cast<usize>(j) * kN + i] =
                u32{f16::from_float(ab[0]).raw} | (u32{f16::from_float(ab[1]).raw} << 16);
        }
    return table;
}

} // namespace

Vector3f D4LightDirection(const Vector3f& back, f32 azimuthDeg, f32 altitudeDeg) {
    const f32 a = azimuthDeg * kDegrees;
    const f32 e = altitudeDeg * kDegrees;
    const f32 c = std::cos(a), s = std::sin(a);
    const Vector3f h{back.x * c - back.y * s, back.x * s + back.y * c, 0.0f};
    return {h.x * std::cos(e), h.y * std::cos(e), std::sin(e)};
}

D4LightRig D4ViewerLightRig(const Vector3f& eye, const Vector3f& target, const D4WeatherLight& weather) {
    // The game's camera stands at azimuth 45° from what it shows, and a light
    // comes from the opposite of the way it travels.
    constexpr f32 kGameBack = 45.0f;
    constexpr f32 kFromTravel = 180.0f - kGameBack;
    Vector3f back{eye.x - target.x, eye.y - target.y, 0.0f};
    const f32 l = std::sqrt(back.x * back.x + back.y * back.y);
    // Straight down the up axis has no horizontal: face the model's front.
    back = l > 1e-6f ? Vector3f{back.x / l, back.y / l, 0.0f} : Vector3f{1.0f, 0.0f, 0.0f};
    const auto direct = [&](const D4WeatherLight::Direct& d) {
        return D4LightRig::Direct{D4LightDirection(back, d.azimuth + kFromTravel, d.altitude), d.color};
    };

    D4LightRig rig;
    rig.sunDir = D4LightDirection(back, weather.sunAzimuth + kFromTravel, weather.sunAltitude);
    rig.sunTint = weather.sunTint;
    rig.sunIntensity = weather.sunIntensity;
    rig.timeOfDay = weather.timeOfDay;
    rig.sunColor = {rig.sunTint.x * rig.sunIntensity, rig.sunTint.y * rig.sunIntensity,
                    rig.sunTint.z * rig.sunIntensity};
    for (usize i = 0; i < 2; ++i) {
        rig.hero[i] = direct(weather.hero[i]);
        rig.monster[i] = direct(weather.monster[i]);
    }
    rig.sky = weather.sky;
    rig.skyScale = weather.skyScale;
    rig.skyTurn = std::atan2(back.y, back.x) - kGameBack * kDegrees;
    if (weather.sky)
        rig.ambient = D4TurnedSh(weather.sky->sh, rig.skyTurn, weather.skyScale);
    return rig;
}

const D4WeatherLight& D4DefaultWeatherLight() {
    static const D4WeatherLight light = [] {
        D4WeatherLight w;
        w.sunAltitude = 50.0f;
        w.sunAzimuth = 355.0f;
        w.sunIntensity = 12.0f;
        w.hero[0] = {47.0f, -59.0f, {20.0f, 20.0f, 20.0f}};
        w.hero[1] = {45.0f, 218.0f, {5.0f, 5.0f, 5.0f}};
        w.exposure = core::kD4WeatherExposure;
        w.whiteLevel = core::kD4WhiteLevel;
        w.sky = D4ScatteredSky(D4LightDirection({1.0f, 0.0f, 0.0f}, w.sunAzimuth + 180.0f, w.sunAltitude));
        w.skyScale = {w.sunIntensity, w.sunIntensity, w.sunIntensity};
        return w;
    }();
    return light;
}

D4KeyShadow D4KeyShadowFrame(const Vector3f& center, f32 radius, const Vector3f& sunDir, i32 resolution) {
    const f32 len = std::sqrt(sunDir.x * sunDir.x + sunDir.y * sunDir.y + sunDir.z * sunDir.z);
    const Vector3f toLight = len > 1e-6f ? Vector3f{sunDir.x / len, sunDir.y / len, sunDir.z / len}
                                         : Vector3f{0.0f, 0.0f, 1.0f};
    const f32 r = std::max(radius, 1e-3f);
    const f32 res = static_cast<f32>(std::max(resolution, 1));
    D4KeyShadow f;
    f.texel = 2.0f * r / res;
    f.halfExtent = r;
    const Vector3f eye{center.x + toLight.x * 2.0f * r, center.y + toLight.y * 2.0f * r,
                       center.z + toLight.z * 2.0f * r};
    const Vector3f up = std::abs(toLight.z) < 0.95f ? Vector3f{0.0f, 0.0f, 1.0f} : Vector3f{0.0f, 1.0f, 0.0f};
    f.view = Matrix44f::look_at_lh_sgcompat(eye, center, up);
    f.view.data[3][0] = std::round(f.view.data[3][0] / f.texel) * f.texel;
    f.view.data[3][1] = std::round(f.view.data[3][1] / f.texel) * f.texel;
    // The sphere's depth from the eye, two radii out, to its far side.
    Matrix44f p{};
    p.data[0][0] = 1.0f / f.halfExtent;
    p.data[1][1] = 1.0f / f.halfExtent;
    p.data[2][2] = 1.0f / (4.0f * r);
    p.data[3][3] = 1.0f;
    f.proj = p;
    return f;
}

const std::vector<u32>& D4SplitSumTable() {
    static const std::vector<u32> table = BuildSplitSum();
    return table;
}

void D4SplitSumRead(f32 roughness, f32 nov, f32 out[2]) {
    const std::vector<u32>& packed = D4SplitSumTable();
    std::vector<f32> t(packed.size() * 2);
    for (usize k = 0; k < packed.size(); ++k) {
        t[k * 2] = f16::from_raw(static_cast<u16>(packed[k] & 0xFFFFu)).to_float();
        t[k * 2 + 1] = f16::from_raw(static_cast<u16>(packed[k] >> 16)).to_float();
    }
    Bilinear(t.data(), kN, roughness, std::sqrt(Saturate(nov)), out);
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
