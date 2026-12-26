// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "reflection_cube.h"

#include "color_math.h"

#if WDX_ENABLE_D4
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_weather.h"
#include "renderer/profiles/diablo4/d4_sky_cube.h"
#include "renderer/profiles/diablo4/d4_weather_light.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_environment.h"
#include "io/ow/ow_texture.h"
#endif

#include <whiteout/textures/environment_map.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;

/// The mean light of the reflection, linear: Reforged's day probe's, which the
/// Warcraft III conversion writes for the same light.
constexpr f32 kMeanLight = 0.39f;
/// Where highlights start to be compressed, so the sun does not clip flat.
constexpr f32 kKnee = 0.6f;

/// A cube in high dynamic range: RGBA floats by face, then level.
struct HdrCube {
    u32 size = 0;
    u32 levels = 0;
    std::vector<std::vector<f32>> faces; ///< Of @ref levels each.

    std::vector<f32>& At(u32 face, u32 level) {
        return faces[face * levels + level];
    }
};

/// @p cube as sRGB bytes, its largest level's mean light at kMeanLight.
tx::Texture Toned(HdrCube& cube) {
    f64 light = 0.0;
    usize texels = 0;
    for (u32 face = 0; face < 6; ++face) {
        const std::vector<f32>& px = cube.At(face, 0);
        for (usize i = 0; i + 3 < px.size(); i += 4, ++texels)
            light += color::Rec709Luminance(px[i], px[i + 1], px[i + 2]);
    }
    const f32 scale = light > 0.0 ? static_cast<f32>(kMeanLight * static_cast<f64>(texels) / light) : 1.0f;
    tx::Texture out = tx::Texture::createCube(tx::PixelFormat::RGBA8, cube.size, cube.levels);
    out.setSrgb(true);
    for (u32 face = 0; face < 6; ++face)
        for (u32 level = 0; level < cube.levels; ++level) {
            const std::vector<f32>& from = cube.At(face, level);
            const std::span<u8> to = out.mipData(level, face);
            for (usize i = 0; i + 3 < std::min(from.size(), to.size()); i += 4) {
                f32 rgb[3] = {std::max(from[i], 0.0f) * scale, std::max(from[i + 1], 0.0f) * scale,
                              std::max(from[i + 2], 0.0f) * scale};
                // The three together, which keeps the hue.
                const f32 peak = std::max({rgb[0], rgb[1], rgb[2]});
                const f32 held =
                    peak <= kKnee ? 1.0f
                                  : (kKnee + (1.0f - kKnee) * (1.0f - std::exp((kKnee - peak) / (1.0f - kKnee)))) / peak;
                for (int c = 0; c < 3; ++c)
                    to[i + c] = color::UnitToByte(color::LinearToSrgb(rgb[c] * held));
                to[i + 3] = 255;
            }
        }
    return out;
}

/// The cube in Direct3D's face order and Z up, from axes @p sourceFromTarget.
std::optional<BakedTexture> Written(HdrCube& cube, const std::array<f32, 9>& sourceFromTarget) {
    std::optional<tx::Texture> turned = tx::env::CubeFromCube(Toned(cube), 0, sourceFromTarget);
    if (!turned)
        return std::nullopt;
    return BakedTexture::WithAuthoredChain(std::move(*turned), tx::PixelFormat::BC1);
}

#if WDX_ENABLE_D4
f32 FromHalf(u16 half) {
    const u32 exponent = (half >> 10) & 31, mantissa = half & 1023;
    const f32 value = exponent == 0 ? std::ldexp(static_cast<f32>(mantissa), -24)
                                    : std::ldexp(static_cast<f32>(mantissa + 1024), static_cast<int>(exponent) - 25);
    return (half & 0x8000) != 0 ? -value : value;
}

std::optional<BakedTexture> DiabloSky(io::IContentProvider* provider) {
    using renderer::profiles::diablo4::D4SkyCube;
    io::D4AssetCache cache(provider);
    cache.SharedGame();
    io::D4Weathers weathers;
    constexpr u32 kNoon = 12 * 60;
    const renderer::profiles::diablo4::D4WeatherLight& light = weathers.Light(cache, {}, kNoon);
    if (light.sky == nullptr)
        return std::nullopt;
    HdrCube cube;
    cube.size = D4SkyCube::kSize;
    cube.levels = D4SkyCube::kMips;
    const f32 tint[3] = {light.skyScale.x, light.skyScale.y, light.skyScale.z};
    const bool tinted = tint[0] > 0.0f || tint[1] > 0.0f || tint[2] > 0.0f;
    usize at = 0;
    for (u32 face = 0; face < 6; ++face)
        for (u32 level = 0; level < cube.levels; ++level) {
            const u32 side = std::max(cube.size >> level, 1u);
            std::vector<f32>& px = cube.faces.emplace_back(static_cast<usize>(side) * side * 4, 1.0f);
            if (at + px.size() > light.sky->texels.size())
                return std::nullopt;
            for (usize i = 0; i < px.size(); ++i, ++at)
                px[i] = FromHalf(light.sky->texels[at]) * (tinted && i % 4 != 3 ? tint[i % 4] : 1.0f);
        }
    // The game's world is Z up, as the target's.
    return Written(cube, {1, 0, 0, 0, 1, 0, 0, 0, 1});
}
#endif

#if WDX_ENABLE_OVERWATCH
std::optional<BakedTexture> OverwatchMap(io::IContentProvider* provider) {
    const io::OwEnvironment environment = io::OwReadEnvironment(provider);
    if (provider == nullptr || environment.reflections.empty())
        return std::nullopt;
    const auto bundle = io::OwReadTexture(*provider, environment.reflections);
    std::optional<tx::Texture> read = bundle ? io::OwDecodeTexture(*bundle) : std::nullopt;
    if (!read || read->layerCount() != 6 || read->width() != read->height())
        return std::nullopt;
    read->format(tx::PixelFormat::RGBA32F);
    HdrCube cube;
    cube.size = read->width();
    cube.levels = read->mipCount();
    for (u32 face = 0; face < 6; ++face)
        for (u32 level = 0; level < cube.levels; ++level) {
            const std::span<const u8> bytes = std::as_const(*read).mipData(level, face);
            std::vector<f32>& px = cube.faces.emplace_back(bytes.size() / sizeof(f32));
            std::memcpy(px.data(), bytes.data(), px.size() * sizeof(f32));
        }
    // The game's Y is up, and its cubes are looked up with Z turned round
    // (ow_standard.slang).
    return Written(cube, {0, 1, 0, 0, 0, 1, -1, 0, 0});
}
#endif

} // namespace

std::optional<BakedTexture> ReflectionCube(SourceGame game, io::IContentProvider* provider) {
    switch (game) {
    case SourceGame::DiabloIV:
#if WDX_ENABLE_D4
        return DiabloSky(provider);
#else
        break;
#endif
    case SourceGame::Overwatch:
#if WDX_ENABLE_OVERWATCH
        return OverwatchMap(provider);
#else
        break;
#endif
    case SourceGame::Other:
        break;
    }
    (void)provider;
    return std::nullopt;
}

} // namespace whiteout::flakes
