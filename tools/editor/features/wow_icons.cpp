#include "features/wow_icons.h"

#include "renderer/model/model_source_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>

namespace whiteout::flakes {

namespace {

using Catalog = WowWardrobeCatalog;

struct Picture {
    std::vector<u8> rgba;
    i32 width = 0, height = 0;
};

Picture ReadPicture(const WowReadFn& read, u32 file) {
    Picture out;
    const auto bytes = read(file);
    const std::string ext = bytes ? renderer::model::SniffTextureExtension(*bytes) : std::string{};
    if (ext.empty() || !renderer::model::DecodeToRGBA8(*bytes, ext, out.rgba, out.width, out.height) ||
        out.rgba.size() < static_cast<usize>(out.width) * static_cast<usize>(out.height) * 4)
        return {};
    return out;
}

/// An empty place's picture is a dark relief in a frame, and a sign is drawn faded:
/// without the frame, and lighter by what the fading takes.
void CutPlacePicture(IconImage& icon, const Picture& picture, i32 maxEdge) {
    const i32 frame = picture.width / 12;
    CutIcon(icon, picture.rgba, picture.width, frame, frame, picture.width - 2 * frame,
            picture.height - 2 * frame, maxEdge);
    for (usize i = 0; i < icon.pixels.size(); i++) {
        if (i % 4 != 3) {
            icon.pixels[i] = static_cast<u8>(std::min(icon.pixels[i] * 3, 255));
        }
    }
}

/// A strip of the look's colours, three bands with nothing between them.
void DrawPalette(IconImage& icon, const Catalog& catalog, const WowReadFn& read) {
    constexpr i32 kSample = 64, kWidth = 48, kHeight = 12;
    std::vector<u8> pixels;
    for (const u32 file : catalog.PaletteFiles(icon.handle)) {
        const Picture picture = ReadPicture(read, file);
        if (picture.width <= 0)
            continue;
        IconImage small;
        CutIcon(small, picture.rgba, picture.width, 0, 0, picture.width, picture.height, kSample);
        pixels.insert(pixels.end(), small.pixels.begin(), small.pixels.end());
    }
    const std::vector<std::array<u8, 3>> colours = MainColours(pixels, 3);
    if (colours.empty())
        return;
    icon.width = kWidth;
    icon.height = kHeight;
    icon.pixels.resize(static_cast<usize>(kWidth) * kHeight * 4);
    for (i32 y = 0; y < kHeight; ++y)
        for (i32 x = 0; x < kWidth; ++x) {
            const auto& c = colours[static_cast<usize>(x) * colours.size() / kWidth];
            u8* p = &icon.pixels[static_cast<usize>(y * kWidth + x) * 4];
            p[0] = c[0], p[1] = c[1], p[2] = c[2], p[3] = 255;
        }
}

} // namespace

std::vector<std::array<u8, 3>> MainColours(std::span<const u8> pixels, usize most) {
    struct Bin {
        u32 count = 0;
        std::array<u32, 3> sum{};
    };
    std::map<u32, Bin> bins;
    for (usize i = 0; i + 3 < pixels.size(); i += 4) {
        if (pixels[i + 3] < 100)
            continue;
        const u32 key = static_cast<u32>(pixels[i] >> 5) << 6 | static_cast<u32>(pixels[i + 1] >> 5) << 3 |
                        static_cast<u32>(pixels[i + 2] >> 5);
        Bin& bin = bins[key];
        ++bin.count;
        for (usize c = 0; c < 3; ++c)
            bin.sum[c] += pixels[i + c];
    }
    std::vector<std::pair<f32, std::array<u8, 3>>> ranked;
    for (const auto& [key, bin] : bins) {
        std::array<u8, 3> colour{};
        for (usize c = 0; c < 3; ++c)
            colour[c] = static_cast<u8>(bin.sum[c] / bin.count);
        const auto [lo, hi] = std::minmax({colour[0], colour[1], colour[2]});
        const f32 light = static_cast<f32>(lo + hi) / 510.0f;
        const f32 range = static_cast<f32>(hi - lo) / 255.0f;
        const f32 strong = range / std::max(1.0f - std::abs(2.0f * light - 1.0f), 0.01f);
        // A strong colour that is nearly black or white is not seen as one.
        const f32 seen = strong * std::min(1.0f, light * 4.0f) * std::min(1.0f, (1.0f - light) * 3.0f);
        ranked.push_back({static_cast<f32>(bin.count) * (0.06f + seen) * (0.15f + std::min(light, 0.6f)), colour});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::array<u8, 3>> out;
    for (const auto& [weight, colour] : ranked) {
        if (out.size() == most)
            break;
        const bool like = std::any_of(out.begin(), out.end(), [&](const std::array<u8, 3>& o) {
            return std::abs(o[0] - colour[0]) + std::abs(o[1] - colour[1]) + std::abs(o[2] - colour[2]) <= 70;
        });
        if (!like)
            out.push_back(colour);
    }
    return out;
}

std::unique_ptr<IconReader> MakeWowIconReader(std::shared_ptr<const Catalog> catalog, WowReadFn read, i32 maxEdge) {
    // An atlas is read once for every piece of it on screen; anything else is
    // an image of its own. A sheet's number is its file's, or the look's whose
    // colours it is, apart from any file's.
    return std::make_unique<IconReader>(
        [catalog](u32 handle) {
            if (const io::wow::AtlasPiece* piece = catalog->PieceOf(handle))
                return static_cast<i32>(piece->file);
            return handle != 0 ? static_cast<i32>(handle) : -1;
        },
        [catalog, read = std::move(read), maxEdge](i32, std::span<const u32> handles) {
            std::vector<IconImage> out;
            Picture sheet;
            for (const u32 handle : handles) {
                IconImage& icon = out.emplace_back();
                icon.handle = handle;
                const io::wow::AtlasPiece* piece = catalog->PieceOf(handle);
                if (!piece && (handle & Catalog::kPaletteHandle) != 0) {
                    DrawPalette(icon, *catalog, read);
                    continue;
                }
                if (sheet.width == 0)
                    sheet = ReadPicture(read, piece ? piece->file : handle);
                if (!piece && sheet.width > 0 && catalog->Roster().IsPlacePicture(handle)) {
                    CutPlacePicture(icon, sheet, maxEdge);
                    continue;
                }
                const i32 x = piece ? piece->x : 0, y = piece ? piece->y : 0;
                const i32 w = piece ? piece->width : sheet.width, h = piece ? piece->height : sheet.height;
                if (sheet.width > 0 && x + w <= sheet.width && y + h <= sheet.height)
                    CutIcon(icon, sheet.rgba, sheet.width, x, y, w, h, maxEdge);
            }
            return out;
        });
}

} // namespace whiteout::flakes
