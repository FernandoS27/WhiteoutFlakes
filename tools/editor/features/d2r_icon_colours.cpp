#include "features/d2r_icon_colours.h"

#include <whiteout/models/d2r/item_colour.h>
#include <whiteout/models/gltf/json.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace json = ::whiteout::models::gltf::json;

constexpr const char* kSettings = "data/global/ui/layouts/globaldatahd.json";
constexpr std::string_view kIconFolder = "data/hd/global/ui/items/";

f32 ToLinear(f32 s) {
    return s < 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
}

f32 ToStored(f32 v) {
    const f32 s = v < 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return std::clamp(s, 0.0f, 1.0f);
}

/// A name in its place (`$EmptyColorRange`, the one there is) reaches nothing.
D2rIconColours::Window ReadWindow(const json::Value& v) {
    const auto range = [&](const char* name) {
        const json::Value& pair = v.arrayOf(name);
        return D2rIconColours::Window::Range{pair.at(0).asF32(), pair.at(1).asF32()};
    };
    return {range("hue"), range("saturation"), range("value")};
}

D2rIconColours::Shift ReadShift(const json::Value& v) {
    D2rIconColours::Shift out;
    for (usize i = 0; i < out.hsv.size(); ++i)
        out.hsv[i] = v.arrayOf("hsvTransform").at(i).asF32();
    for (usize i = 0; i < out.tint.size(); ++i)
        out.tint[i] = v.arrayOf("tintTransform").at(i).asF32();
    return out;
}

std::string AssetOf(const json::Value& path) {
    const std::string& name = path.asString();
    return name.starts_with(kIconFolder) ? name.substr(kIconFolder.size()) : name;
}

} // namespace

std::string StrictD2rJson(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool quoted = false;
    for (usize i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            out += c;
            if (c == '\\' && i + 1 < text.size())
                out += text[++i];
            else if (c == '"')
                quoted = false;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*')) {
            const bool line = text[i + 1] == '/';
            const usize end = text.find(line ? "\n" : "*/", i + 2);
            if (end == std::string_view::npos)
                break;
            i = line ? end : end + 1;
            continue;
        }
        if (c == ']' || c == '}') {
            const usize last = out.find_last_not_of(" \t\r\n");
            if (last != std::string::npos && out[last] == ',')
                out.resize(last);
        }
        quoted = c == '"';
        out += c;
    }
    return out;
}

std::shared_ptr<const D2rIconColours> D2rIconColours::Make(const D2rWardrobeCatalog::ReadFn& read) {
    const auto bytes = read(kSettings);
    if (!bytes)
        return nullptr;
    std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    const auto parsed = json::Parse(StrictD2rJson(text));
    if (!parsed.value)
        return nullptr;
    const json::Value& panels = parsed.value->arrayOf("children");
    for (usize i = 0; i < panels.size(); ++i) {
        const json::Value* fields = panels.at(i).find("fields");
        if (panels.at(i).stringOf("type") != "SpriteColoringHelper" || !fields)
            continue;
        auto out = std::make_shared<D2rIconColours>();
        for (usize w = 0; w < out->windows_.size(); ++w)
            out->windows_[w] = ReadWindow(fields->arrayOf("colorRange").at(w));
        for (usize s = 0; s < out->shifts_.size(); ++s)
            out->shifts_[s] = ReadShift(fields->arrayOf("colorTransform").at(s));
        const json::Value& windows = fields->arrayOf("colorRangeOverride");
        for (usize w = 0; w < windows.size(); ++w)
            out->ownWindows_.emplace(AssetOf(windows.at(w).at(0)), ReadWindow(windows.at(w).at(1)));
        const json::Value& shifts = fields->arrayOf("colorTransformOverride");
        for (usize s = 0; s < shifts.size(); ++s)
            if (const auto colour = models::d2r::itemColourOf(shifts.at(s).at(1).asString()))
                out->ownShifts_.emplace(std::pair{AssetOf(shifts.at(s).at(0)), *colour}, ReadShift(shifts.at(s).at(2)));
        return out;
    }
    return nullptr;
}

D2rIconColours::Window D2rIconColours::WindowOf(std::string_view asset, i32 material) const {
    if (const auto own = ownWindows_.find(asset); own != ownWindows_.end())
        return own->second;
    return material >= 0 && static_cast<usize>(material) < windows_.size() ? windows_[static_cast<usize>(material)]
                                                                           : Window{};
}

D2rIconColours::Shift D2rIconColours::ShiftOf(std::string_view asset, i32 colour) const {
    if (const auto own = ownShifts_.find(std::pair{std::string(asset), colour}); own != ownShifts_.end())
        return own->second;
    return colour >= 0 && static_cast<usize>(colour) < shifts_.size() ? shifts_[static_cast<usize>(colour)] : Shift{};
}

// The interface's coloured sprite shader (ps_ui_p, UI_DRAW_MODE 4).
std::array<f32, 3> D2rIconColours::Coloured(const std::array<f32, 3>& rgb, const Window& window, const Shift& shift) {
    const auto [r, g, b] = rgb;
    const f32 most = std::max({r, g, b}), range = most - std::min({r, g, b});
    f32 hue = 0.0f, saturation = 0.0f;
    if (range != 0.0f) {
        const auto off = [&](f32 v) { return ((most - v) / 6.0f + range * 0.5f) / range; };
        hue = r == most   ? off(b) - off(g)
              : g == most ? 1.0f / 3.0f + off(r) - off(b)
                          : 2.0f / 3.0f + off(g) - off(r);
        hue -= std::floor(hue);
        saturation = range / most;
    }
    const auto within = [](f32 v, const Window::Range& range) {
        const f32 off = std::abs(v - range.middle);
        return std::min(off, 1.0f - off) < range.reach;
    };
    if (!within(hue, window.hue) || !within(saturation, window.saturation) || !within(most, window.value))
        return rgb;

    hue += shift.hsv[0];
    hue -= std::floor(hue);
    const f32 s = saturation * (1.0f + shift.hsv[1]), v = most * (1.0f + shift.hsv[2]);
    const f32 sector = std::floor(hue * 6.0f), part = hue * 6.0f - sector;
    const f32 p = v * (1.0f - s), q = v * (1.0f - s * part), t = v * (1.0f - s * (1.0f - part));
    std::array<f32, 3> out = s == 0.0f        ? std::array{v, v, v}
                             : sector == 0.0f ? std::array{v, t, p}
                             : sector == 1.0f ? std::array{q, v, p}
                             : sector == 2.0f ? std::array{p, v, t}
                             : sector == 3.0f ? std::array{p, q, v}
                             : sector == 4.0f ? std::array{t, p, v}
                                              : std::array{v, p, q};
    for (usize i = 0; i < out.size(); ++i) {
        const f32 lit = ToLinear(out[i]);
        out[i] = ToStored(lit + shift.tint[3] * (lit * ToLinear(shift.tint[i]) - lit));
    }
    return out;
}

void D2rIconColours::Apply(IconImage& image, std::string_view asset, i32 material, i32 colour) const {
    if (!models::d2r::takesItemColour(material) || colour < 0)
        return;
    const Window window = WindowOf(asset, material);
    const Shift shift = ShiftOf(asset, colour);
    for (usize p = 0; p + 4 <= image.pixels.size(); p += 4) {
        u8* texel = &image.pixels[p];
        if (texel[3] == 0)
            continue;
        const auto rgb = Coloured({texel[0] / 255.0f, texel[1] / 255.0f, texel[2] / 255.0f}, window, shift);
        for (usize i = 0; i < rgb.size(); ++i)
            texel[i] = static_cast<u8>(std::lround(rgb[i] * 255.0f));
    }
}

} // namespace whiteout::flakes
