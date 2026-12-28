#pragma once

// ============================================================================
// A map of Overwatch's as pixels to calculate with: what ow_wem_maps.cpp and
// ow_color_work.cpp read them through.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::ow_maps {

using Rgba = std::array<f32, 4>; ///< As stored, 0..1.

inline f32 ToLinear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline f32 ToSrgb(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

/// @p f over 0..1 in steps a 16th of a byte's.
template <class F>
std::vector<f32> TableOf(F f) {
    std::vector<f32> out(4081);
    for (usize i = 0; i < out.size(); ++i)
        out[i] = f(static_cast<f32>(i) / 4080.0f);
    return out;
}

inline f32 Look(const std::vector<f32>& table, f32 at) {
    return table[static_cast<usize>(std::clamp(at, 0.0f, 1.0f) * 4080.0f + 0.5f)];
}

/// A map's largest mip within @p maxSize (0: its largest) as RGBA8.
struct Image {
    textures::Texture texture;
    std::span<const u8> texels;
    u32 mip = 0;
    bool isSrgb = false;

    Image(textures::Texture&& from, u32 maxSize) : texture(std::move(from)), isSrgb(texture.isSrgb()) {
        texture.format(textures::PixelFormat::RGBA8);
        while (maxSize != 0 && mip + 1 < texture.mipCount() && std::max(width(), height()) > maxSize)
            ++mip;
        texels = std::as_const(texture).mipData(mip);
    }
    u32 width() const {
        return std::max(texture.width() >> mip, 1u);
    }
    u32 height() const {
        return std::max(texture.height() >> mip, 1u);
    }
    /// It repeats.
    const u8* texel(i64 x, i64 y) const {
        const i64 w = width(), h = height();
        return texels.data() + static_cast<usize>((((y % h) + h) % h) * w + ((x % w) + w) % w) * 4;
    }
    /// The map at texel (@p x, @p y) of an image @p w by @p h over the same UVs.
    Rgba at(u32 x, u32 y, u32 w, u32 h) const {
        Rgba out;
        if (w == width() && h == height()) {
            const u8* t = texels.data() + (static_cast<usize>(y) * w + x) * 4;
            for (int c = 0; c < 4; ++c)
                out[c] = t[c] / 255.0f;
            return out;
        }
        return at({(static_cast<f32>(x) + 0.5f) / w, (static_cast<f32>(y) + 0.5f) / h});
    }
    Rgba at(const Vector2f& uv) const {
        const f32 u = uv.x * width() - 0.5f, v = uv.y * height() - 0.5f;
        const i64 i = static_cast<i64>(std::floor(u)), j = static_cast<i64>(std::floor(v));
        return Mixed(texel(i, j), texel(i + 1, j), texel(i, j + 1), texel(i + 1, j + 1), u - std::floor(u),
                     v - std::floor(v));
    }
    /// As @ref at, but it ends at its edges.
    Rgba clamped(const Vector2f& uv) const {
        const f32 u = uv.x * width() - 0.5f, v = uv.y * height() - 0.5f;
        const i64 i = static_cast<i64>(std::floor(u)), j = static_cast<i64>(std::floor(v));
        const i64 right = static_cast<i64>(width()) - 1, bottom = static_cast<i64>(height()) - 1;
        const auto in = [&](i64 x, i64 y) {
            return texel(std::clamp<i64>(x, 0, right), std::clamp<i64>(y, 0, bottom));
        };
        return Mixed(in(i, j), in(i + 1, j), in(i, j + 1), in(i + 1, j + 1), u - std::floor(u), v - std::floor(v));
    }

private:
    static Rgba Mixed(const u8* a, const u8* b, const u8* c, const u8* d, f32 u, f32 v) {
        Rgba out;
        for (int k = 0; k < 4; ++k) {
            const f32 top = a[k] + (b[k] - a[k]) * u;
            const f32 bottom = c[k] + (d[k] - c[k]) * u;
            out[k] = (top + (bottom - top) * v) / 255.0f;
        }
        return out;
    }
};

/// A texel as a shader has it: linear, if the map's format says sRGB.
inline Rgba Seen(const Image& map, const Rgba& stored) {
    if (!map.isSrgb)
        return stored;
    static const std::vector<f32> kLinear = TableOf(ToLinear);
    return {Look(kLinear, stored[0]), Look(kLinear, stored[1]), Look(kLinear, stored[2]), stored[3]};
}

} // namespace whiteout::flakes::io::ow_maps
