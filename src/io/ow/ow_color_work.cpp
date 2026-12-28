#include "io/ow/ow_color_work.h"

#include "io/ow/ow_map_image.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <optional>

namespace whiteout::flakes::io {

namespace {

using Desc = OwSurfaceDesc;
using Does = OwColorWork::Does;
using ow_maps::Image;
using ow_maps::Rgba;

constexpr f32 kShare = 1.0f / 255.0f;

f32 Mix(f32 a, f32 b, f32 t) {
    return a + (b - a) * t;
}

Vector3f Mix(const Vector3f& a, const Vector3f& b, f32 t) {
    return a + (b - a) * t;
}

Vector3f Rgb(const Vector4f& v) {
    return {v.x, v.y, v.z};
}

Vector3f Rgb(const Rgba& v) {
    return {v[0], v[1], v[2]};
}

f32 Saturate(f32 v) {
    return std::clamp(v, 0.0f, 1.0f);
}

/// A ramp of a dye at a grey (OwHairDesc::Ramp).
Vector3f Ramp(const Vector4f& offset, const Vector4f& slope, f32 grey) {
    return Rgb(slope) * Saturate(grey * slope.w + offset.w) + Rgb(offset);
}

void Add(std::vector<f32>& to, std::initializer_list<f32> values) {
    to.insert(to.end(), values);
}

void Add(std::vector<f32>& to, const Vector4f& row) {
    Add(to, {row.x, row.y, row.z, row.w});
}

/// Where @p map lies on what @p base is stretched over; apart unless it repeats whole times.
OwColorWork::Map Laid(const OwMap& map, const OwMap& base, std::string path) {
    OwColorWork::Map out;
    out.path = std::move(path);
    const auto along = [&](f32 scale, f32 offset, f32 under, f32 underOffset, f32& outScale, f32& outOffset) {
        if (under == 0.0f)
            return false;
        outScale = scale / under;
        outOffset = offset - underOffset * outScale;
        const f32 whole = std::round(outScale);
        if (std::fabs(outScale - whole) > 1e-3f || whole == 0.0f)
            return false;
        outScale = whole;
        return true;
    };
    out.apart = map.uvSet != base.uvSet ||
                !along(map.scale.x, map.offset.x, base.scale.x, base.offset.x, out.scale.x, out.offset.x) ||
                !along(map.scale.y, map.offset.y, base.scale.y, base.offset.y, out.scale.y, out.offset.y);
    if (out.apart)
        out.scale = {1.0f, 1.0f}, out.offset = {0.0f, 0.0f};
    return out;
}

} // namespace

// ---- What a surface has -----------------------------------------------------------

OwColorWork OwColorWorkOf(const Desc& desc, OwLayerPart part, Desc::Map base,
                          const std::function<std::string(Desc::Map)>& pathOf) {
    OwColorWork work;
    const auto put = [&](std::initializer_list<Desc::Map> maps) {
        usize at = 0;
        for (const Desc::Map map : maps)
            work.maps[at++] = Laid(desc.maps[map], desc.maps[base], pathOf(map));
    };
    const bool gear = desc.kind == Desc::Kind::Standard && desc.gear.dressed;
    if (gear && desc.gear.dyed) {
        work.does = Does::Dyes;
        put({Desc::kGearDyes, Desc::kDyeShades});
        for (const Vector4f& row : desc.gear.dyes)
            Add(work.numbers, row);
    } else if (desc.team.on && (gear || desc.kind == Desc::Kind::Skin)) {
        work.does = Does::Team;
        put({Desc::kTeamIndex, Desc::kTeamShade, Desc::kTeamShares});
        for (const OwTeamDyes::Dye& dye : desc.team.dyes) {
            for (const OwHairDesc::Ramp& ramp : dye.ramps)
                Add(work.numbers, ramp.offset), Add(work.numbers, ramp.slope);
            Add(work.numbers, {dye.shade.x, dye.shade.y, dye.shade.z, dye.kink});
            Add(work.numbers, {dye.reflectance, 0.0f, 0.0f, 0.0f});
        }
    } else if (gear && desc.gear.palette) {
        work.does = Does::Palette;
        put({Desc::kPaletteIndex, Desc::kPalette, Desc::kPaletteTiles, Desc::kPaletteShade});
        for (const Vector4f& row : desc.gear.dyes)
            Add(work.numbers, row);
    } else if (desc.kind == Desc::Kind::Standard && !gear && desc.window.pane) {
        work.does = Does::Room;
        put({Desc::kRoom, Desc::kCurtain});
        const OwWindowDesc& window = desc.window;
        Add(work.numbers, {window.room.tint.x, window.room.tint.y, window.room.tint.z, window.room.glow});
        Add(work.numbers, {window.curtain.tint.x, window.curtain.tint.y, window.curtain.tint.z, window.curtain.glow});
        Add(work.numbers, {window.lightByRoom ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f});
    } else if (desc.kind == Desc::Kind::Standard && !gear) {
        using Overlay = Desc::Layers::Overlay;
        const Desc::Layers& layers = desc.layers;
        const bool over = layers.overlay == Overlay::Both ||
                          layers.overlay == (part == OwLayerPart::Upper ? Overlay::Second : Overlay::First);
        const f32 brightness = part == OwLayerPart::Upper ? layers.brightness : 1.0f;
        if (over)
            put({Desc::kOverlayColor});
        if (layers.overlay != Overlay::None || layers.upper || desc.maps[Desc::kGlossFactor])
            if (std::string path = pathOf(Desc::kGlossFactor); !path.empty())
                work.maps[1] = Laid(desc.maps[Desc::kGlossFactor], desc.maps[base], std::move(path));
        if (work.maps[0].path.empty() && work.maps[1].path.empty() && brightness == 1.0f)
            return {};
        work.does = Does::Overlay;
        Add(work.numbers, {brightness, layers.glossFactor, layers.glossFactorIsGamma ? 1.0f : 0.0f, 0.0f});
        return work;
    } else if (desc.kind == Desc::Kind::Glass && desc.glass.team != OwGlassDesc::Team::None) {
        work.does = Does::Glass;
        put({Desc::kGlassPaint});
        for (const OwHairDesc::Ramp& ramp : desc.glass.ramps)
            Add(work.numbers, ramp.offset), Add(work.numbers, ramp.slope);
        Add(work.numbers, {desc.glass.kink, 0.0f, 0.0f, 0.0f});
    } else {
        return {};
    }
    // All but a room are nothing without any one of their maps.
    const usize needed = work.does == Does::Dyes ? 2 : work.does == Does::Team ? 3 : work.does == Does::Palette ? 4 : 1;
    for (usize i = 0; i < needed; ++i)
        if (work.maps[i].path.empty())
            return {};
    return work;
}

// ---- As text ----------------------------------------------------------------------
//
// `<what>|<path>|<numbers>` and so on for all four maps, then the numbers of the work, all
// as the bits of floats.

namespace {

constexpr const char* kNames[] = {"", "dyes", "palette", "team", "overlay", "room", "glass"};

void Write(std::string& to, f32 value) {
    char out[9] = {' '};
    const u32 bits = std::bit_cast<u32>(value);
    for (int i = 0; i < 8; ++i)
        out[1 + i] = "0123456789abcdef"[(bits >> (28 - 4 * i)) & 15u];
    to.append(out, sizeof(out));
}

/// The numbers of @p text; nothing when it is something else.
std::optional<std::vector<f32>> Numbers(std::string_view text) {
    std::vector<f32> out;
    if (text.size() % 9 != 0)
        return std::nullopt;
    for (usize at = 0; at < text.size(); at += 9) {
        u32 bits = 0;
        const char* const end = text.data() + at + 9;
        const auto [stop, error] = std::from_chars(text.data() + at + 1, end, bits, 16);
        if (text[at] != ' ' || error != std::errc{} || stop != end || !std::isfinite(std::bit_cast<f32>(bits)))
            return std::nullopt;
        out.push_back(std::bit_cast<f32>(bits));
    }
    return out;
}

} // namespace

std::string OwColorWorkText(const OwColorWork& work) {
    if (!work)
        return {};
    std::string out = kNames[static_cast<usize>(work.does)];
    for (const OwColorWork::Map& map : work.maps) {
        out += "|" + map.path + "|";
        if (!map.path.empty())
            for (const f32 value : {map.scale.x, map.scale.y, map.offset.x, map.offset.y, map.apart ? 1.0f : 0.0f})
                Write(out, value);
    }
    out += "|";
    for (const f32 value : work.numbers)
        Write(out, value);
    return out;
}

OwColorWork OwColorWorkOfText(std::string_view text) {
    std::vector<std::string_view> parts;
    for (usize at = 0; at <= text.size();) {
        const usize end = std::min(text.find('|', at), text.size());
        parts.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    OwColorWork work;
    if (parts.size() != 2 + 2 * work.maps.size())
        return {};
    for (usize i = 1; i < std::size(kNames); ++i)
        if (parts[0] == kNames[i])
            work.does = static_cast<Does>(i);
    for (usize i = 0; i < work.maps.size(); ++i) {
        OwColorWork::Map& map = work.maps[i];
        map.path = parts[1 + 2 * i];
        const auto place = Numbers(parts[2 + 2 * i]);
        if (map.path.empty())
            continue;
        if (!place || place->size() != 5)
            return {};
        map.scale = {(*place)[0], (*place)[1]};
        map.offset = {(*place)[2], (*place)[3]};
        map.apart = (*place)[4] != 0.0f;
    }
    auto numbers = Numbers(parts.back());
    if (!numbers || numbers->size() % 4 != 0)
        return {};
    work.numbers = std::move(*numbers);
    return work;
}

// ---- Done to a texel --------------------------------------------------------------
//
// ow_gear.slang's OwDyeGear and OwPaletteColor, ow_team.slang's OwWearTeam, and
// ow_material.slang's OwAddLayers, OwAddRoom and OwReadGlass, as far as they do not depend
// on where the eye is.

OwColorWorker::OwColorWorker(OwColorWork work, const Read& read) : work_(std::move(work)), ready_(true) {
    for (usize i = 0; i < images_.size(); ++i) {
        if (work_.maps[i].path.empty())
            continue;
        images_[i] = read(work_.maps[i].path);
        if (!images_[i]) {
            ready_ = false;
            return;
        }
        if (!work_.maps[i].apart)
            continue;
        const Image& image = *images_[i];
        const usize texels = usize{image.width()} * image.height(), step = std::max<usize>(texels / 65536, 1);
        std::array<f64, 4> sum{};
        f64 count = 0.0;
        for (usize t = 0; t < texels; t += step, count += 1.0) {
            const u8* const from = image.texels.data() + t * 4;
            const Rgba seen = Seen(image, {from[0] * kShare, from[1] * kShare, from[2] * kShare, from[3] * kShare});
            for (usize c = 0; c < sum.size(); ++c)
                sum[c] += seen[c];
        }
        for (usize c = 0; c < sum.size(); ++c)
            means_[i][c] = static_cast<f32>(sum[c] / count);
    }
}

OwColorWorker::~OwColorWorker() = default;
OwColorWorker::OwColorWorker(OwColorWorker&&) noexcept = default;
OwColorWorker& OwColorWorker::operator=(OwColorWorker&&) noexcept = default;

u32 OwColorWorker::width() const {
    u32 out = 0;
    for (usize i = 0; i < images_.size(); ++i)
        if (images_[i] && !work_.maps[i].apart && work_.does != Does::Palette && work_.does != Does::Team)
            out = std::max(out, images_[i]->width());
    // Of these two only the greys are a picture; the rest are lists.
    if (work_.does == Does::Palette && images_[3])
        out = images_[3]->width();
    if (work_.does == Does::Team && images_[1])
        out = images_[1]->width();
    return out;
}

u32 OwColorWorker::height() const {
    u32 out = 0;
    for (usize i = 0; i < images_.size(); ++i)
        if (images_[i] && !work_.maps[i].apart && work_.does != Does::Palette && work_.does != Does::Team)
            out = std::max(out, images_[i]->height());
    if (work_.does == Does::Palette && images_[3])
        out = images_[3]->height();
    if (work_.does == Does::Team && images_[1])
        out = images_[1]->height();
    return out;
}

Rgba OwColorWorker::See(usize map, const Vector2f& uv) const {
    const OwColorWork::Map& at = work_.maps[map];
    if (!images_[map])
        return {0.0f, 0.0f, 0.0f, 0.0f};
    if (at.apart)
        return means_[map];
    return Seen(*images_[map], images_[map]->at({uv.x * at.scale.x + at.offset.x, uv.y * at.scale.y + at.offset.y}));
}

Vector4f OwColorWorker::Row(usize row) const {
    const usize at = row * 4;
    if (at + 4 > work_.numbers.size())
        return {0.0f, 0.0f, 0.0f, 0.0f};
    return {work_.numbers[at], work_.numbers[at + 1], work_.numbers[at + 2], work_.numbers[at + 3]};
}

void OwColorWorker::WearDyes(const Vector2f& uv, OwWorkedTexel& texel) const {
    constexpr usize kRows = 12;
    const Rgba mask = See(0, uv), shades = See(1, uv);
    for (usize i = 0; i < 3; ++i) {
        const usize row = i * kRows;
        const f32 there = mask[i];
        const Vector4f brings = Row(row + 6), much = Row(row + 7);
        const usize over = shades[0] > brings.x ? 2 : 0;
        Vector3f color = Ramp(Row(row + over), Row(row + over + 1), shades[0]);
        color = Mix(color, Rgb(Row(row + 4)), Row(row + 4).w * shades[1]);
        color = Mix(color, Rgb(Row(row + 5)), Row(row + 5).w * shades[2]);
        texel.color = Mix(texel.color, color, there);
        texel.gloss = Mix(texel.gloss, brings.y, much.x * there);
        texel.reflectance = Mix(texel.reflectance, brings.z, much.y * there);
        const Vector4f share = Row(row + 8), factor = Row(row + 9), less = Row(row + 10);
        texel.gloss *= Mix(1.0f, factor.x - less.x * shades[1], share.x * there);
        texel.gloss *= Mix(1.0f, factor.y - less.y * shades[2], share.y * there);
        texel.reflectance *= Mix(1.0f, factor.z - less.z * shades[1], share.z * there);
        texel.reflectance *= Mix(1.0f, factor.w - less.w * shades[2], share.w * there);
    }
}

namespace {

/// The texel of @p map that @p uv is in, and where in it.
std::array<int, 4> Numbered(const Image& map, const Vector2f& uv, Vector2f& within) {
    const f32 x = (uv.x - std::floor(uv.x)) * map.width(), y = (uv.y - std::floor(uv.y)) * map.height();
    within = {x - std::floor(x), y - std::floor(y)};
    const u8* const at = map.texel(static_cast<i64>(x), static_cast<i64>(y));
    return {at[0], at[1], at[2], at[3]};
}

} // namespace

void OwColorWorker::WearPalette(const Vector2f& uv, OwWorkedTexel& texel) const {
    Vector2f within;
    const std::array<int, 4> index = Numbered(*images_[0], uv, within);
    if (index[0] == 0 && index[1] == 0)
        return;
    const usize row = static_cast<usize>(index[0] & 127);
    if ((index[0] & 128) == 0) {
        const Image& tiles = *images_[2];
        const Vector2f at{(static_cast<f32>(index[1]) * 12.0f + 2.5f + within.x * 8.0f) / tiles.width(),
                          ((static_cast<f32>(row) - 1.0f) * 12.0f + 2.5f + within.y * 8.0f) / tiles.height()};
        const Rgba tile = Seen(tiles, tiles.clamped(at));
        texel.color = Rgb(tile);
        texel.reflectance = tile[3];
        return;
    }
    const Rgba shade = See(3, uv);
    const Image& palette = *images_[1];
    const Rgba ramp = Seen(palette, palette.clamped({shade[0], (static_cast<f32>(row) * 4.0f + 1.0f) * 0.03125f}));
    texel.color = Mix(Rgb(ramp), Rgb(Row(std::min<usize>(row, 47))), (shade[1] + shade[2]) * 0.5f);
    texel.reflectance = static_cast<f32>(index[1]) * kShare;
}

void OwColorWorker::WearTeam(const Vector2f& uv, OwWorkedTexel& texel) const {
    constexpr usize kRows = 6;
    constexpr f32 kTile = 10.0f; // The shares' texels along V; its layers lie under one another.
    Vector2f within;
    const std::array<int, 4> index = Numbered(*images_[0], uv, within);
    if (index == std::array<int, 4>{})
        return;
    const Rgba shades = See(1, uv);
    Vector3f color{0.0f, 0.0f, 0.0f};
    f32 reflectance = 0.0f;
    const auto add = [&](int dye, f32 share) {
        const usize row = static_cast<usize>(dye) * kRows;
        const Vector4f shade = Row(row + 4);
        const usize over = shades[0] > shade.w ? 2 : 0;
        color = color + Mix(Ramp(Row(row + over), Row(row + over + 1), shades[0]), Rgb(shade), shades[1]) * share;
        reflectance += Row(row + 5).x * share;
    };
    if ((index[2] & 64) != 0) {
        add(index[0] & 7, 1.0f);
    } else {
        const Image& map = *images_[2];
        const f32 u = static_cast<f32>(index[2] & 63) * 0.02f + 0.003f + within.x * 0.016f;
        const f32 v = static_cast<f32>(index[3]) + 0.125f + within.y * 0.666667f;
        const Rgba shares = Seen(map, map.clamped({u, v * kTile / static_cast<f32>(map.height())}));
        // Four numbers of four bits, 0 for none; or first what lies under them, and three.
        const int packed = index[0] | (index[1] << 8);
        const bool dyed = (index[2] & 128) != 0;
        const std::array<int, 4> number =
            dyed ? std::array<int, 4>{(packed >> 3) & 7, (packed >> 6) & 7, (packed >> 9) & 7, packed >> 12}
                 : std::array<int, 4>{packed & 15, (packed >> 4) & 15, (packed >> 8) & 15, packed >> 12};
        f32 rest = 1.0f;
        for (usize i = 0; i < number.size(); ++i) {
            const f32 share = number[i] != 0 ? shares[i] : 0.0f;
            add(dyed ? number[i] & 7 : std::clamp(number[i] - 1, 0, 7), share);
            rest -= share;
        }
        if (dyed) {
            add(packed & 7, rest);
        } else {
            color = color + texel.color * rest;
            reflectance += texel.reflectance * rest;
        }
    }
    texel.color = color;
    texel.reflectance = reflectance;
}

void OwColorWorker::Do(const Vector2f& uv, OwWorkedTexel& texel) const {
    switch (work_.does) {
    case Does::Nothing:
        return;
    case Does::Dyes:
        return WearDyes(uv, texel);
    case Does::Palette:
        return WearPalette(uv, texel);
    case Does::Team:
        return WearTeam(uv, texel);
    case Does::Overlay: {
        const Vector4f how = Row(0);
        const Vector3f over = images_[0] ? Rgb(See(0, uv)) * 2.0f : Vector3f{1.0f, 1.0f, 1.0f};
        texel.color = Vector3f{texel.color.x * over.x, texel.color.y * over.y, texel.color.z * over.z} * how.x;
        if (images_[1]) {
            const f32 factor = See(1, uv)[0];
            texel.gloss = Saturate(texel.gloss * how.y * (how.z != 0.0f ? std::pow(factor, 2.2f) : factor));
        }
        return;
    }
    case Does::Room: {
        const Vector4f roomTint = Row(0), curtainTint = Row(1);
        const Rgba room = See(0, uv), curtain = See(1, uv);
        const auto tinted = [](const Rgba& c, const Vector4f& by) {
            return Vector3f{c[0] * by.x, c[1] * by.y, c[2] * by.z};
        };
        const f32 pane = 1.0f - texel.alpha;
        texel.color = Mix(texel.color, Mix(tinted(room, roomTint), tinted(curtain, curtainTint), curtain[3]), pane);
        if (Row(2).x != 0.0f)
            texel.light *= pane * Mix(roomTint.w * room[0], curtainTint.w * curtain[3], curtain[3]);
        return;
    }
    case Does::Glass: {
        const f32 grey = See(0, uv)[0];
        const usize over = grey > Row(4).x ? 2 : 0;
        texel.color = Ramp(Row(over), Row(over + 1), grey);
        return;
    }
    }
}

} // namespace whiteout::flakes::io
