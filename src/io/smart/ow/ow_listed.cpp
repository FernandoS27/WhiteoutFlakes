#if WDX_ENABLE_OVERWATCH

#include "io/smart/ow/ow_listed.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace whiteout::flakes::io::overwatch {

namespace {

/// What a texture's name can end in but for `map_<crc>` and `graph07`, a numbered map of an artist's graph.
constexpr std::string_view kRoles[] = {
    "albedospecular", "ao", "bakedshadow", "baseao", "basecolor", "baseemissive", "basemask",
    "basenormal", "baseoverlay", "baseoverlaynormal", "baseroughness", "basesubsurface",
    "basethickness", "clothcolor", "cloudglow", "clouds", "coatgloss", "coatnormal", "color",
    "corneanormal", "curtain", "curves", "detail", "detailmask", "diffusecolor", "dyemask",
    "dyeshades", "emissivecolor", "emissivemap", "furcolor", "furnoise", "glassbump", "glasspaint",
    "glassramp", "glintcube", "glints", "glitter", "goldmask", "iriscolor", "irisnormal",
    "layercolor", "layerheight", "layernormal", "layerpacked", "leafcolor", "logocolor",
    "logonormal", "logoocclusion", "logoopacity", "logopacked", "lowerglints", "noiseoffset",
    "normal", "normalmap", "opacity", "overlay", "overlayao", "overlaynormal", "owncube",
    "ownshadow", "packed", "palette", "paletteindex", "paletteshade", "palettetiles", "pupilmask",
    "relief", "rimmask", "room", "shimmercolors", "shimmercurve", "shimmermask", "shimmernoise",
    "skincolor", "skincurvature", "skindiffusion", "skinemissive", "skinscatter", "skymap",
    "skypicture", "softmask", "softopacity", "sparkle", "starcolors", "starmask", "stars",
    "stranddetail", "stranddirection", "strandmask", "strandnoise", "strandtile", "teamcolor",
    "teamdyeindex", "teamdyeshares", "teamglasspaint", "tintcolor", "tintmap", "tintmask",
    "unlitcolor", "watergloss", "windoffset", "windowemissive", "windsandouter",
};

bool AllOf(std::string_view s, std::string_view chars) {
    return !s.empty() && s.find_first_not_of(chars) == std::string_view::npos;
}
bool IsNumber(std::string_view s) {
    return AllOf(s, "0123456789");
}
bool IsHex(std::string_view s) {
    return AllOf(s, "0123456789abcdef");
}

bool IsRole(std::string_view word) {
    if (word.size() == 7 && word.starts_with("graph"))
        return IsNumber(word.substr(5));
    return std::binary_search(std::begin(kRoles), std::end(kRoles), word);
}

/// The last word of @p name, and @p name without it.
std::string_view LastWord(std::string_view name) {
    return name.substr(name.rfind('_') + 1);
}
std::string_view WithoutLast(std::string_view name) {
    const usize at = name.rfind('_');
    return at == std::string_view::npos ? std::string_view() : name.substr(0, at);
}

/// `ana_sakura_body` without the `ana` it is in the folder of.
bool Drop(std::string_view& name, std::string_view folder) {
    if (folder.empty() || !name.starts_with(folder))
        return false;
    if (name.size() == folder.size())
        name = {};
    else if (name[folder.size()] == '_')
        name.remove_prefix(folder.size() + 1);
    else
        return false;
    return true;
}

/// The role a texture's name ends in, taken off it.
void TakeRole(Listed& out) {
    std::string_view name = out.name;
    // A material may have several of one: `packed_02`.
    if (const std::string_view last = LastWord(name); last.size() == 2 && IsNumber(last))
        name = WithoutLast(name);
    const std::string_view last = LastWord(name);
    std::string_view left = WithoutLast(name);
    if (last.size() == 8 && IsHex(last) && LastWord(left) == "map")
        left = WithoutLast(left);
    else if (!IsRole(last))
        return;
    out.role = out.name.substr(left.empty() ? 0 : left.size() + 1);
    out.name = left;
    if (const std::string_view m = LastWord(left); m.size() > 1 && m[0] == 'm' && IsNumber(m.substr(1))) {
        out.material = static_cast<u32>(std::strtoul(std::string(m.substr(1)).c_str(), nullptr, 10));
        out.name = WithoutLast(left);
    }
}

} // namespace

Listed ListedOf(std::string_view path, ow::Guid guid) {
    Listed out;
    std::array<std::string_view, 6> parts;
    usize count = 0;
    for (usize at = 0; count < parts.size();) {
        const usize end = std::min(path.find_first_of("\\/", at), path.size());
        parts[count++] = path.substr(at, end - at);
        if (end == path.size())
            break;
        at = end + 1;
        if (count == parts.size())
            return out;
    }
    std::string_view name = parts[count - 1].substr(0, parts[count - 1].rfind('.'));
    usize folders = count - 1;
    if (folders == 0)
        return out;
    const std::string_view top = parts[0];
    const bool texture = path.ends_with(".txtr");
    if (texture && parts[folders - 1] == "textures")
        --folders;
    if (ow::assetType(guid) == ow::AssetType::Animation &&
        std::find(parts.begin(), parts.begin() + folders, "animations") != parts.begin() + folders) {
        out.of = Listed::Of::Clip;
        out.name = name;
        return out;
    }
    if (top == "heroes" && folders >= 2) {
        const bool npc = parts[1] == "npc";
        const usize own = npc ? 2 : 1;
        if (folders <= own || folders > own + 2)
            return out;
        out.of = npc ? Listed::Of::Npc : Listed::Of::Hero;
        out.place = parts[own];
        if (folders == own + 2)
            out.skin = parts[own + 1];
        Drop(name, out.place);
        Drop(name, out.skin);
    } else if (top == "weapon_charms" && folders == 1) {
        out.of = Listed::Of::Charm;
    } else if (top == "souvenirs" && folders == 1) {
        out.of = Listed::Of::Souvenir;
    } else if (top == "maps" && folders == 3) {
        out.of = Listed::Of::World;
        out.place = parts[1] == "shared" ? std::string_view() : parts[1];
        out.category = parts[2];
    } else if (top == "unplaced" && folders == 2) {
        out.of = Listed::Of::World;
        out.category = parts[1];
    } else if (top == "surfaces" && folders == 2) {
        out.of = Listed::Of::Surface;
        out.category = parts[1];
    } else {
        return out;
    }
    out.name = name;
    // Without a better one, a file has its own number for a name.
    char number[24];
    std::snprintf(number, sizeof(number), "%llx", static_cast<unsigned long long>(guid & 0xFFFFFFFFFFFFull));
    if (texture) {
        if (const std::string_view last = LastWord(out.name); last == number) {
            out.id = last;
            out.name = WithoutLast(out.name);
        }
        TakeRole(out);
    }
    if (out.of == Listed::Of::Surface) {
        if (const std::string_view last = LastWord(out.name); IsHex(last)) {
            out.id = last;
            out.name = WithoutLast(out.name);
        }
    } else {
        // Copies of one name are numbered, a number of what is copied before that.
        const std::string_view numbered = out.name;
        while (IsNumber(LastWord(out.name)) && LastWord(out.name).size() <= 3)
            out.name = WithoutLast(out.name);
        out.number = numbered.substr(std::min(out.name.size() + (out.name.empty() ? 0 : 1), numbered.size()));
        if (LastWord(out.name) == number)
            out.name = WithoutLast(out.name);
    }
    if (Drop(out.name, "unk"))
        out.unsure = true;
    return out;
}

std::string TitleOf(std::string_view name) {
    std::string out(name);
    std::replace(out.begin(), out.end(), '_', ' ');
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z')
        out[0] = static_cast<char>(out[0] - 'a' + 'A');
    return out;
}

} // namespace whiteout::flakes::io::overwatch

#endif // WDX_ENABLE_OVERWATCH
