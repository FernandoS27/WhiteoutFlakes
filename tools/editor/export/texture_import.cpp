// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "texture_import.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;

constexpr u32 kLargest = 4096;

bool PowerOfTwo(u32 n) {
    return n != 0 && (n & (n - 1)) == 0;
}

u32 Below(u32 n) {
    u32 p = 1;
    while (p * 2 <= n && p < kLargest)
        p *= 2;
    return p;
}

u32 Above(u32 n) {
    u32 p = 1;
    while (p < n && p < kLargest)
        p *= 2;
    return p;
}

u32 Nearest(u32 n) {
    const u32 below = Below(n);
    const u32 above = Above(n);
    return n - below <= above - n ? below : above;
}

std::string Size(u32 width, u32 height) {
    return std::to_string(width) + "x" + std::to_string(height);
}

u8 Byte(f32 v) {
    return static_cast<u8>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

} // namespace

std::string TextureSizeProblem(u32 width, u32 height) {
    if (PowerOfTwo(width) && PowerOfTwo(height) && width <= kLargest && height <= kLargest)
        return {};
    const std::string nearest = Size(Nearest(width), Nearest(height));
    const std::string down = Size(Below(width), Below(height));
    const std::string up = Size(Above(width), Above(height));
    std::string text = Size(width, height) + " is not a size the games take: each side a power of two, " +
                       std::to_string(kLargest) + " at most. The nearest is " + nearest;
    if (down != nearest)
        text += "; smaller, " + down;
    if (up != nearest && up != down)
        text += "; larger, " + up;
    return text + ".";
}

tx::Texture MakeFlatTexture(u32 width, u32 height, const Vector4f& from, const Vector4f& to, bool gradient,
                            bool vertical) {
    tx::Texture texture = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    const std::span<u8> pixels = texture.mipData(0);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const u32 along = vertical ? y : x;
            const u32 span = vertical ? height : width;
            const f32 t = gradient && span > 1 ? static_cast<f32>(along) / static_cast<f32>(span - 1) : 0.0f;
            u8* texel = pixels.data() + (static_cast<usize>(y) * width + x) * 4;
            texel[0] = Byte(from.x + (to.x - from.x) * t);
            texel[1] = Byte(from.y + (to.y - from.y) * t);
            texel[2] = Byte(from.z + (to.z - from.z) * t);
            texel[3] = Byte(from.w + (to.w - from.w) * t);
        }
    }
    return texture;
}

EncodedTexture EncodeImportedTexture(const tx::Texture& source, std::string_view extension) {
    EncodedTexture out;
    out.problem = TextureSizeProblem(source.width(), source.height());
    if (!out.problem.empty())
        return out;
    if (extension == ".blp")
        return EncodeClassicBlp(source);
    if (extension == ".dds")
        return EncodeGameDds(source);
    out.problem = "'" + std::string(extension) + "' is not a container a model reads: .blp or .dds";
    return out;
}

} // namespace whiteout::flakes
