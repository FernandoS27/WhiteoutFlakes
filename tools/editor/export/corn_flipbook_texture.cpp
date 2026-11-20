#include "corn_flipbook_texture.h"

#include "export_text.h"
#include "texture_bakes.h"

#include <whiteout/models/wem/materials/texture.h>
#include <whiteout/textures/dds/parser.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace whiteout::flakes {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

namespace {

/// A side of a cell, and of each of its mips, is whole blocks of this.
constexpr u32 kBlock = 4;
constexpr f64 kByte = 255.0;

/// The RGBA8 texel (@p x, @p y) of @p image's top level.
const u8* Texel(const tx::Texture& image, u32 x, u32 y) {
    return image.mipData(0).data() + (static_cast<std::size_t>(y) * image.width() + x) * 4;
}

} // namespace

const tx::Texture* CornFlipbookTextures::Source(const std::string& path) {
    std::lock_guard lock(mutex_);
    if (const auto it = decoded_.find(path); it != decoded_.end())
        return it->second ? &*it->second : nullptr;
    // As the storage names it: without the mod a renderer bakes into the path.
    std::string readable = path;
    const std::string lower = export_text::Lower(path);
    if (const std::size_t mod = lower.find(".w3mod/");
        lower.rfind('_', 0) == 0 && mod != std::string::npos)
        readable = path.substr(mod + 7);
    wem::TextureRef ref;
    ref.path = readable;
    ref.key = wem::TexturePath{readable};
    std::optional<tx::Texture>& slot = decoded_[path];
    slot = DecodeRgba8(provider_, ref);
    if (slot && (slot->width() == 0 || slot->height() == 0))
        slot.reset();
    return slot ? &*slot : nullptr;
}

std::optional<std::array<u32, 2>> CornFlipbookTextures::Size(const std::string& path) {
    const tx::Texture* source = Source(path);
    if (source == nullptr)
        return std::nullopt;
    return std::array<u32, 2>{source->width(), source->height()};
}

EncodedTexture CornFlipbookTextures::Write(const corn_fit::LifeFlipbook& flipbook, f64& drift) {
    drift = 0.0;
    EncodedTexture failed;
    const tx::Texture* source = Source(flipbook.texture);
    if (source == nullptr || flipbook.Cells() == 0 || flipbook.from.size() != flipbook.Cells() ||
        flipbook.multiply.size() != flipbook.Cells()) {
        failed.problem = "its texture did not decode";
        return failed;
    }
    const std::array<u32, 2> cell =
        corn_fit::FlipbookCellSize(flipbook, {source->width(), source->height()});
    const u32 atlasColumns = std::max(flipbook.atlasColumns, 1u);
    const u32 atlasRows = std::max(flipbook.atlasRows, 1u);
    const u32 sourceW = source->width() / atlasColumns, sourceH = source->height() / atlasRows;
    u32 levels = 1;
    for (std::array<u32, 2> c = cell; c[0] > kBlock && c[1] > kBlock; c = {c[0] / 2, c[1] / 2})
        ++levels;
    const u32 width = flipbook.columns * cell[0], height = flipbook.rows * cell[1];
    tx::Texture made = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, levels);
    // Level 0: each cell its source cell, each texel the mean of what it covers,
    // times the cell's multiply.
    {
        const std::span<u8> px = made.mipData(0);
        for (u32 c = 0; c < flipbook.Cells(); ++c) {
            const u32 from = flipbook.from[c];
            const u32 fx = (from % atlasColumns) * sourceW, fy = (from / atlasColumns) * sourceH;
            const u32 cx = (c % flipbook.columns) * cell[0], cy = (c / flipbook.columns) * cell[1];
            const std::array<f32, 4>& m = flipbook.multiply[c];
            for (u32 y = 0; y < cell[1]; ++y)
                for (u32 x = 0; x < cell[0]; ++x) {
                    const u32 x0 = x * sourceW / cell[0], y0 = y * sourceH / cell[1];
                    const u32 x1 = std::max(x0 + 1, (x + 1) * sourceW / cell[0]);
                    const u32 y1 = std::max(y0 + 1, (y + 1) * sourceH / cell[1]);
                    std::array<f64, 4> sum{};
                    for (u32 sy = y0; sy < y1; ++sy)
                        for (u32 sx = x0; sx < x1; ++sx) {
                            const u8* t = Texel(*source, fx + sx, fy + sy);
                            for (std::size_t k = 0; k < 4; ++k)
                                sum[k] += t[k];
                        }
                    const f64 n = static_cast<f64>((x1 - x0) * (y1 - y0));
                    u8* out = px.data() + (static_cast<std::size_t>(cy + y) * width + cx + x) * 4;
                    for (std::size_t k = 0; k < 4; ++k)
                        out[k] = static_cast<u8>(std::clamp(std::lround(sum[k] / n * m[k]), 0L,
                                                            static_cast<long>(kByte)));
                }
        }
    }
    // Each further level halves each cell from the one before, cell by cell.
    for (u32 level = 1; level < levels; ++level) {
        const std::span<const u8> above = std::as_const(made).mipData(level - 1);
        const std::span<u8> px = made.mipData(level);
        const u32 w = width >> level, aboveW = width >> (level - 1);
        for (u32 y = 0; y < (height >> level); ++y)
            for (u32 x = 0; x < w; ++x)
                for (std::size_t k = 0; k < 4; ++k) {
                    u32 sum = 0;
                    for (u32 dy = 0; dy < 2; ++dy)
                        for (u32 dx = 0; dx < 2; ++dx)
                            sum +=
                                above[(static_cast<std::size_t>(2 * y + dy) * aboveW + 2 * x + dx) *
                                          4 +
                                      k];
                    px[(static_cast<std::size_t>(y) * w + x) * 4 + k] =
                        static_cast<u8>((sum + 2) / 4);
                }
    }
    // Each cell's means, before and after the compression's round trip.
    const auto means = [&](const tx::Texture& image) {
        std::vector<std::array<f64, 4>> out(flipbook.Cells(), std::array<f64, 4>{});
        for (u32 c = 0; c < flipbook.Cells(); ++c) {
            const u32 cx = (c % flipbook.columns) * cell[0], cy = (c / flipbook.columns) * cell[1];
            for (u32 y = 0; y < cell[1]; ++y)
                for (u32 x = 0; x < cell[0]; ++x) {
                    const u8* t = Texel(image, cx + x, cy + y);
                    for (std::size_t k = 0; k < 4; ++k)
                        out[c][k] += t[k] / (kByte * cell[0] * cell[1]);
                }
        }
        return out;
    };
    const std::vector<std::array<f64, 4>> wanted = means(made);
    EncodedTexture encoded =
        EncodeBaked(BakedTexture::WithAuthoredChain(std::move(made), tx::PixelFormat::BC3));
    if (!encoded)
        return encoded;
    std::optional<tx::Texture> back = tx::dds::Parser().parse(std::span<const u8>(encoded.bytes));
    if (back && back->width() == width && back->height() == height) {
        back->format(tx::PixelFormat::RGBA8);
        const std::vector<std::array<f64, 4>> got = means(*back);
        // Against the brightest cell, as Rule A judges a colour by its peak.
        f64 light = 0.0, coverage = 0.0;
        for (const std::array<f64, 4>& w : wanted) {
            light = std::max({light, w[0], w[1], w[2]});
            coverage = std::max(coverage, w[3]);
        }
        for (u32 c = 0; c < flipbook.Cells(); ++c) {
            for (std::size_t k = 0; k < 3 && light > 0.0; ++k)
                drift = std::max(drift, std::abs(got[c][k] - wanted[c][k]) / light);
            if (coverage > 0.0)
                drift = std::max(drift, std::abs(got[c][3] - wanted[c][3]) / coverage);
        }
    }
    return encoded;
}

} // namespace whiteout::flakes
