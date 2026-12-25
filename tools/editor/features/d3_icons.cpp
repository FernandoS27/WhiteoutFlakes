#include "features/d3_icons.h"

#include <whiteout/textures/tex/parser.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace whiteout::flakes {

std::vector<IconImage> CutD3Icons(const D3WardrobeCatalog& catalog, const D3WardrobeCatalog::ReadFn& read, i32 atlas,
                                  std::span<const u32> handles, i32 maxEdge) {
    std::vector<IconImage> out;
    for (const u32 h : handles)
        out.push_back({h});
    const auto bytes = read(catalog.AtlasPath(atlas));
    if (!bytes)
        return out;
    ::whiteout::textures::tex::Parser parser;
    auto texture = parser.parse(*bytes);
    if (!texture)
        return out;
    texture->format(::whiteout::textures::PixelFormat::RGBA8);
    const i32 w = static_cast<i32>(texture->width()), h = static_cast<i32>(texture->height());
    const std::span<const u8> pixels = texture->mipData(0);
    if (w <= 0 || h <= 0 || pixels.size() < static_cast<usize>(w) * h * 4)
        return out;
    for (IconImage& icon : out) {
        const D3WardrobeCatalog::Frame* f = catalog.FrameOf(icon.handle);
        if (!f)
            continue;
        const auto at = [](f32 t, i32 size) {
            return std::clamp(static_cast<i32>(std::lround(t * static_cast<f32>(size))), 0, size);
        };
        const i32 x0 = at(f->u0, w), x1 = at(f->u1, w), y0 = at(f->v0, h), y1 = at(f->v1, h);
        if (x1 > x0 && y1 > y0)
            CutIcon(icon, pixels, w, x0, y0, x1 - x0, y1 - y0, maxEdge);
    }
    return out;
}

std::unique_ptr<IconReader> MakeD3IconReader(std::shared_ptr<const D3WardrobeCatalog> catalog,
                                             D3WardrobeCatalog::ReadFn read, i32 maxEdge) {
    return std::make_unique<IconReader>(
        [catalog](u32 handle) {
            const D3WardrobeCatalog::Frame* f = catalog->FrameOf(handle);
            return f ? f->atlas : -1;
        },
        [catalog, read = std::move(read), maxEdge](i32 atlas, std::span<const u32> handles) {
            return CutD3Icons(*catalog, read, atlas, handles, maxEdge);
        });
}

} // namespace whiteout::flakes
