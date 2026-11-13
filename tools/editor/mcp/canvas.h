#pragma once

// An RGBA8 picture drawn on the CPU (MCP_SERVER_PLAN.md M0.6, M2.6): the
// contact sheet's labels and triads, the selection drawn over a render, and
// the UV layout. Lines, fills, blended polygons and the 5x7 font; no device.

#include "mcp/sheet_font.h"
#include "whiteout/flakes/types.h"

#include <whiteout/textures/png/writer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::mcp {

struct Canvas {
    i32 width = 0;
    i32 height = 0;
    std::vector<u8> rgba;

    Canvas() = default;
    Canvas(i32 w, i32 h, const u8 (&background)[3]) : width(w), height(h) {
        rgba.assign(static_cast<usize>(w) * static_cast<usize>(h) * 4, 255);
        Fill(0, 0, w, h, background);
    }

    void Put(i32 x, i32 y, const u8 (&c)[3]) {
        if (x < 0 || y < 0 || x >= width || y >= height)
            return;
        u8* p = &rgba[(static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)) * 4];
        p[0] = c[0];
        p[1] = c[1];
        p[2] = c[2];
        p[3] = 255;
    }
    /// @p c over what is there, at @p alpha (0..1).
    void Blend(i32 x, i32 y, const u8 (&c)[3], f32 alpha) {
        if (x < 0 || y < 0 || x >= width || y >= height)
            return;
        u8* p = &rgba[(static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)) * 4];
        for (int i = 0; i < 3; ++i)
            p[i] = static_cast<u8>(std::lround(static_cast<f32>(p[i]) * (1.0f - alpha) + static_cast<f32>(c[i]) * alpha));
        p[3] = 255;
    }
    void Fill(i32 x0, i32 y0, i32 w, i32 h, const u8 (&c)[3]) {
        for (i32 y = y0; y < y0 + h; ++y)
            for (i32 x = x0; x < x0 + w; ++x)
                Put(x, y, c);
    }
    void Line(f32 x0, f32 y0, f32 x1, f32 y1, i32 thickness, const u8 (&c)[3]) {
        const f32 dx = x1 - x0;
        const f32 dy = y1 - y0;
        const i32 steps = static_cast<i32>((std::max)(std::abs(dx), std::abs(dy))) + 1;
        for (i32 i = 0; i <= steps; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(steps);
            const i32 x = static_cast<i32>(std::lround(x0 + dx * t));
            const i32 y = static_cast<i32>(std::lround(y0 + dy * t));
            Fill(x - thickness / 2, y - thickness / 2, thickness, thickness, c);
        }
    }
    /// The triangles of the fan over @p points (pixel space), each pixel whose
    /// centre lies inside handed to @p plot once per triangle covering it.
    template <class Plot>
    void FanPixels(std::span<const Vector2f> points, Plot&& plot) const {
        for (usize t = 1; t + 1 < points.size(); ++t) {
            const Vector2f a = points[0], b = points[t], c = points[t + 1];
            const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::abs(area) < 1e-6f)
                continue;
            const i32 x0 = (std::max)(0, static_cast<i32>(std::floor((std::min)({a.x, b.x, c.x}))));
            const i32 x1 = (std::min)(width - 1, static_cast<i32>(std::ceil((std::max)({a.x, b.x, c.x}))));
            const i32 y0 = (std::max)(0, static_cast<i32>(std::floor((std::min)({a.y, b.y, c.y}))));
            const i32 y1 = (std::min)(height - 1, static_cast<i32>(std::ceil((std::max)({a.y, b.y, c.y}))));
            for (i32 y = y0; y <= y1; ++y)
                for (i32 x = x0; x <= x1; ++x) {
                    const f32 px = static_cast<f32>(x) + 0.5f, py = static_cast<f32>(y) + 0.5f;
                    const f32 w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
                    const f32 w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
                    const f32 w2 = 1.0f - w0 - w1;
                    if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f)
                        plot(x, y);
                }
        }
    }
    /// Text with a one-pixel dark outline, so it reads over anything.
    void Text(i32 x, i32 y, const std::string& text, i32 scale, const u8 (&c)[3]) {
        static constexpr u8 kShadow[3] = {12, 12, 14};
        const i32 advance = 6 * scale;
        for (int pass = 0; pass < 2; ++pass) {
            i32 pen = x;
            for (char ch : text) {
                const Glyph glyph = SheetGlyph(ch);
                for (i32 row = 0; row < 7; ++row)
                    for (i32 col = 0; col < 5; ++col) {
                        if (!(glyph[static_cast<usize>(row)] & (0x10 >> col)))
                            continue;
                        const i32 px = pen + col * scale;
                        const i32 py = y + row * scale;
                        if (pass == 0)
                            Fill(px - 1, py - 1, scale + 2, scale + 2, kShadow);
                        else
                            Fill(px, py, scale, scale, c);
                    }
                pen += advance;
            }
        }
    }
    /// The picture as a PNG; empty when the encoder fails.
    std::vector<u8> Png() const {
        namespace tx = ::whiteout::textures;
        tx::Texture image =
            tx::Texture::create2D(tx::PixelFormat::RGBA8, static_cast<u32>(width), static_cast<u32>(height), 1);
        auto pixels = image.mipData(0);
        std::memcpy(pixels.data(), rgba.data(), (std::min)(pixels.size(), rgba.size()));
        tx::png::Writer writer;
        return writer.write(image);
    }
};

} // namespace whiteout::flakes::mcp
