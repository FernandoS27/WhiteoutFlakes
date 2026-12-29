#include "io/browse_type.h"

#include "io/d4/d4_paths.h"
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_paths.h"
#endif

#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

namespace {

std::string ToLower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + ('a' - 'A'));
    return s;
}

// `…_NNN` or `…_NNN_lodN`: the listfile's names for a root's group files.
bool IsWmoGroupName(std::string_view stem) {
    const auto digits = [](std::string_view s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
    };
    if (stem.size() > 5 && stem[stem.size() - 5] == '_' && (stem[stem.size() - 4] == 'l' ||
                                                             stem[stem.size() - 4] == 'L') &&
        (stem[stem.size() - 3] == 'o' || stem[stem.size() - 3] == 'O') &&
        (stem[stem.size() - 2] == 'd' || stem[stem.size() - 2] == 'D') &&
        digits(stem.substr(stem.size() - 1)))
        stem.remove_suffix(5);
    return stem.size() > 4 && stem[stem.size() - 4] == '_' && digits(stem.substr(stem.size() - 3));
}

// `<name>_lodN` with N anything but 0.
bool IsLesserLodName(std::string_view stem) {
    const auto lod = stem.rfind("_lod");
    if (lod == std::string_view::npos || lod + 4 >= stem.size())
        return false;
    const std::string_view n = stem.substr(lod + 4);
    return std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
           n.find_first_not_of('0') != std::string_view::npos;
}

// Whether a `.json` under `data/hd/` is a unit file: one thing of the game with its
// models and effects. Only the folder says so without reading it, and the end of its
// name where the makers keep a unit's other files beside it.
bool IsD2rUnitPath(std::string_view path) {
    const std::string lower = ToLower(std::string(path));
    std::vector<std::string_view> segs;
    for (std::string_view rest = lower; !rest.empty();) {
        const usize cut = std::min(rest.find_first_of("/\\:"), rest.size());
        if (cut != 0)
            segs.push_back(rest.substr(0, cut));
        rest.remove_prefix(std::min(cut + 1, rest.size()));
    }
    usize in = 0;
    while (in + 1 < segs.size() && !(segs[in] == "data" && segs[in + 1] == "hd"))
        ++in;
    if (in + 4 > segs.size())
        return false;
    const std::span<const std::string_view> at = std::span(segs).subspan(in + 2);
    const std::string_view stem = at.back().substr(0, at.back().rfind('.'));
    for (const std::string_view other : {"_state_machine", "_statemachine", "_sw", "_variant", "_drop"})
        if (stem.ends_with(other))
            return false;
    if (stem.find("_flip") != std::string_view::npos)
        return false;
    if (at[0] == "character")
        return at.size() == 3 && (at[1] == "enemy" || at[1] == "npc" || at[1] == "player");
    if (at[0] == "objects")
        return at.size() == 3;
    if (at[0] == "missiles")
        return at.size() == 2 && stem != "missiles"; // That one lists the others.
    return at[0] == "items" && at.size() > 3 && (at[1] == "armor" || at[1] == "weapon" || at[1] == "misc");
}

// Diablo IV's tier folder (`meta`, `payload`, `paylow`, `paymed`, `child`) and
// group folder, from `base:<tier>\<Group>\<name>` or the same with the root
// dropped for display; empty when the path is not shaped so.
struct D4Folders {
    std::string tier, group;
};
D4Folders D4FoldersOf(std::string_view path) {
    if (D4IsCascPath(path))
        path.remove_prefix(kD4CascRoot.size());
    const auto tierEnd = path.find_first_of("/\\");
    if (tierEnd == std::string_view::npos)
        return {};
    const std::string tier = ToLower(std::string(path.substr(0, tierEnd)));
    if (tier != "meta" && tier != "payload" && tier != "paylow" && tier != "paymed" && tier != "child")
        return {};
    const std::string_view rest = path.substr(tierEnd + 1);
    const auto groupEnd = rest.find_first_of("/\\");
    if (groupEnd == std::string_view::npos)
        return {};
    return {tier, ToLower(std::string(rest.substr(0, groupEnd)))};
}

} // namespace

BrowseType BrowseTypeOfFile(std::string_view fileName) {
#if WDX_ENABLE_OVERWATCH
    // Ahead of the extensions: one of them, `.model`, is another game's too.
    if (OwIsCascPath(fileName)) {
        switch (ow::assetType(ow::guidOfPath(fileName))) {
        case ow::AssetType::Hero:
        case ow::AssetType::Skin:
            return BrowseType::OwHero;
        case ow::AssetType::Model:
        case ow::AssetType::HeroModel:
            return BrowseType::OwModel;
        case ow::AssetType::Texture:
            return BrowseType::Textures;
        default:
            return BrowseType::None;
        }
    }
#endif
    const auto dot = fileName.find_last_of('.');
    if (dot == std::string_view::npos)
        return BrowseType::None;
    const std::string ext = ToLower(std::string(fileName.substr(dot + 1)));
    if (ext == "mdx" || ext == "mdl")
        return BrowseType::Models;
    if (ext == "pkb" || ext == "pkfx")
        return BrowseType::Effects;
    if (ext == "particles")
        return BrowseType::D2rEffect;
    if (ext == "m2")
        return BrowseType::M2;
    // A root only: its groups, `<root>_NNN.wmo` and `<root>_NNN_lodN.wmo`, are
    // pieces the root loads, not models of their own.
    if (ext == "wmo")
        return IsWmoGroupName(fileName.substr(0, dot)) ? BrowseType::None : BrowseType::Wmo;
    if (ext == "m3")
        return BrowseType::M3;
    if (ext == "m3a")
        return BrowseType::M3Anims;
    // Both halves of a Diablo III drawable: the `.acr` is what a host names,
    // the `.app` is what actually holds geometry and is worth opening alone.
    // Diablo IV's are the same, in the meta tier: the other tiers hold the same
    // names again as bulk data.
    if (ext == "acr" || ext == "app") {
        const D4Folders d4 = D4FoldersOf(fileName);
        return d4.tier.empty() || d4.tier == "meta" ? BrowseType::Actor : BrowseType::None;
    }
    // A Diablo IV particle system opens alone, and so does an effect group.
    // Diablo III's are named by id and have no tier, so they stay out.
    if (ext == "prt" || ext == "efg")
        return D4FoldersOf(fileName).tier == "meta" ? BrowseType::Actor : BrowseType::None;
    // Diablo IV's textures, by their meta file. Diablo III's `.tex` is named by
    // id, and is not browsed.
    if (ext == "tex") {
        const D4Folders d4 = D4FoldersOf(fileName);
        return d4.tier == "meta" && d4.group == "texture" ? BrowseType::Textures : BrowseType::None;
    }
    // The image containers Blizzard actually ships, and the ones the texture
    // parsers dispatch on. `.png` / `.tif` are deliberately absent: nothing in
    // a shipped archive is one, so listing them would only ever surface a
    // user's own loose files in a Folder browse.
    if (ext == "blp" || ext == "dds" || ext == "tga")
        return BrowseType::Textures;
    // An actor ships under either name; a model stores the first for both.
    if (ext == "facefx" || ext == "facefx_ingame")
        return BrowseType::FaceFx;
    if (ext == "texture")
        return BrowseType::Textures;
    if (ext == "model")
        return IsLesserLodName(fileName.substr(0, dot)) ? BrowseType::None : BrowseType::D2rModel;
    if (ext == "json")
        return IsD2rUnitPath(fileName) ? BrowseType::D2rUnit : BrowseType::None;
    return BrowseType::None;
}

BrowseType BrowseTypesFor(ProductId game) {
    // Every product ships textures, so Textures is in every set below. What
    // keeps that from making each tree an order of magnitude larger is
    // StorageBrowser::SetOpenTypes: a host that shows one kind walks for one.
    switch (game) {
    case ProductId::Wc3:
        return BrowseType::Models | BrowseType::Effects | BrowseType::Textures | BrowseType::FaceFx;
    case ProductId::Wow:
        // `.m2`, `.wmo` roots and textures. A WoW install also ships `.adt`
        // and the rest of a world, none of which this draws, so offering a
        // filter for them would be offering an empty grid.
        return BrowseType::M2 | BrowseType::Wmo | BrowseType::Textures;
    case ProductId::Sc2:
        return BrowseType::M3 | BrowseType::Textures | BrowseType::M3Anims;
    case ProductId::D3:
        return BrowseType::Actor | BrowseType::Textures;
    case ProductId::D2r:
        return BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect | BrowseType::Textures;
    case ProductId::D4:
        return BrowseType::Actor | BrowseType::Textures;
    case ProductId::Overwatch:
        return BrowseType::OwHero | BrowseType::OwModel | BrowseType::Textures;
    default:
        // Nobody said, which is what a loose folder is: show everything rather
        // than guess which half of a mixed directory was meant.
        return BrowseType::Models | BrowseType::Effects | BrowseType::M2 | BrowseType::Wmo |
               BrowseType::M3 | BrowseType::Actor | BrowseType::Textures | BrowseType::FaceFx |
               BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect | BrowseType::OwHero |
               BrowseType::OwModel | BrowseType::M3Anims;
    }
}

BrowseType DefaultEnabledTypes(BrowseType available) {
    const BrowseType drawables = available & ~(BrowseType::Textures | BrowseType::FaceFx | BrowseType::M3Anims);
    // A browse walked for images alone is a texture picker; there, hiding them
    // leaves nothing to pick.
    return Any(drawables) ? drawables : available;
}

const char* BrowseTypeLabel(BrowseType one) {
    switch (one) {
    case BrowseType::Models:
        return "Models (.mdx/.mdl)";
    case BrowseType::Effects:
        return "Effects (.pkb/.pkfx)";
    case BrowseType::M2:
        return "Models (.m2)";
    case BrowseType::Wmo:
        return "World objects (.wmo)";
    case BrowseType::M3:
        return "Models (.m3)";
    case BrowseType::Actor:
        return "Actors (.acr/.app)";
    case BrowseType::Textures:
        return "Textures"; // one checkbox for every game's image container
    case BrowseType::FaceFx:
        return "FaceFX actors (.facefx)";
    case BrowseType::M3Anims:
        return "Animations (.m3a)";
    case BrowseType::D2rModel:
        return "Models (.model)";
    case BrowseType::D2rUnit:
        return "Units (.json)";
    case BrowseType::D2rEffect:
        return "Effects (.particles)";
    case BrowseType::OwHero:
        return "Heroes";
    case BrowseType::OwModel:
        return "Models (.model)";
    default:
        return "";
    }
}

} // namespace whiteout::flakes::io
