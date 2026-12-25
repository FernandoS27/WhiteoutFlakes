#include "features/d2r_icons.h"

#include <whiteout/textures/d2r_texture/sprite.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace sprites = ::whiteout::textures::d2r_texture;
using Catalog = D2rWardrobeCatalog;

std::optional<sprites::Sprite> ReadSprite(const Catalog::ReadFn& read, const std::string& asset) {
    // One that comes in several pictures has them numbered from one.
    for (const char* tail : {".sprite", "1.sprite"})
        if (const auto bytes = read("data/hd/global/ui/items/" + asset + tail))
            if (auto sprite = sprites::parseSprite(*bytes))
                return sprite;
    return std::nullopt;
}

} // namespace

std::vector<IconImage> CutD2rIcons(const Catalog& catalog, const D2rIconColours* colours, const Catalog::ReadFn& read,
                                   std::span<const u32> handles, i32 maxEdge) {
    std::vector<IconImage> out;
    for (const u32 h : handles)
        out.push_back({h});
    const Catalog::Item* first = handles.empty() ? nullptr : catalog.OfIcon(handles.front()).item;
    auto sprite = first ? ReadSprite(read, first->asset) : std::nullopt;
    if (!sprite)
        return out;
    sprite->sheet.format(::whiteout::textures::PixelFormat::RGBA8);
    const i32 w = static_cast<i32>(sprite->sheet.width()), h = static_cast<i32>(sprite->sheet.height());
    const std::span<const u8> pixels = sprite->sheet.mipData(0);
    const i32 frame = std::min(static_cast<i32>(sprite->frameWidth), w);
    if (frame <= 0 || h <= 0 || pixels.size() < static_cast<usize>(w) * h * 4)
        return out;
    for (IconImage& icon : out) {
        CutIcon(icon, pixels, w, 0, 0, frame, h, maxEdge);
        if (const Catalog::Icon of = catalog.OfIcon(icon.handle); of.item && colours)
            colours->Apply(icon, of.item->asset, of.item->iconMaterial, of.colour);
    }
    return out;
}

std::unique_ptr<IconReader> MakeD2rIconReader(std::shared_ptr<const Catalog> catalog, Catalog::ReadFn read,
                                              i32 maxEdge) {
    // The number of an icon's sprite is that of the first item with its model.
    std::map<std::string_view, i32> firsts;
    std::vector<i32> sheets;
    for (const Catalog::Item& item : catalog->Items())
        sheets.push_back(firsts.emplace(item.asset, static_cast<i32>(sheets.size())).first->second);
    // Read with the first icon, by whichever thread that falls to.
    struct Colours {
        std::once_flag once;
        std::shared_ptr<const D2rIconColours> read;
    };
    return std::make_unique<IconReader>(
        [catalog, sheets = std::move(sheets)](u32 handle) {
            const Catalog::Item* item = catalog->OfIcon(handle).item;
            return item ? sheets[catalog->IndexOf(*item)] : -1;
        },
        [catalog, read = std::move(read), maxEdge, colours = std::make_shared<Colours>()](
            i32, std::span<const u32> handles) {
            std::call_once(colours->once, [&] { colours->read = D2rIconColours::Make(read); });
            return CutD2rIcons(*catalog, colours->read.get(), read, handles, maxEdge);
        });
}

} // namespace whiteout::flakes
