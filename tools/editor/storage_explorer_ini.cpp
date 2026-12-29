#include "storage_explorer_ini.h"

#include "ini_file.h"
#include "settings_ini.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

using ini::IniMap;
using ini::ParseFloat;
using ini::ParseInt;

namespace {

constexpr const char* kSection = "StorageExplorer";

std::string Key(const char* k) {
    return std::string(kSection) + "." + k;
}

// The keys, in the order the change key concatenates them.
constexpr const char* kKeys[] = {"View",     "Game",     "Types",     "Folder", "Filter",
                                 "Selected", "IconSize", "TreeSplit", "Raw",    "Placeholders",
                                 "Builds"};
// Lists: `Favourite1=`, `Favourite2=`, ...
constexpr const char* kFavourite = "Favourite";
constexpr const char* kRecent = "Recent";

// What the mask used to be written under, back when a browse listed images by
// default (io::DefaultEnabledTypes). Every such file records a mask WITH
// Textures in it that no user ever chose, and restoring one would put the
// images back. So the key is not read - only dropped, so the file stops
// carrying an answer to a question nobody asks any more.
constexpr const char* kLegacyTypesKey = "BrowseTypes";

// Stable strings rather than the enum values: ProductId is an ABI enum whose
// numbering is not a promise the ini should depend on. Same spellings as
// LoadIoProduct's, so a reader of the file sees one vocabulary — plus "hots",
// which is a browse target rather than a product (Heroes of the Storm shares
// ProductId::Sc2 with StarCraft II and is a separate install). One key rather
// than a second boolean one: what the panel was browsing is one answer, and it
// keeps it one field.
const char* GameName(ProductId game, bool heroes) {
    if (game == ProductId::Sc2 && heroes)
        return "hots";
    switch (game) {
    case ProductId::Wow:
        return "wow";
    case ProductId::Sc2:
        return "sc2";
    case ProductId::D3:
        return "d3";
    case ProductId::D2r:
        return "d2r";
    case ProductId::D4:
        return "d4";
    case ProductId::Overwatch:
        return "ow";
    case ProductId::Wc3:
        return "wc3";
    default:
        return ""; // Neutral: a hand-picked folder, which no game name describes
    }
}

bool HeroesFromName(const std::string& name) {
    return name == "hots";
}

ProductId GameFromName(const std::string& name) {
    if (name == "hots")
        return ProductId::Sc2;
    if (name == "wow")
        return ProductId::Wow;
    if (name == "sc2")
        return ProductId::Sc2;
    if (name == "d3")
        return ProductId::D3;
    if (name == "d2r")
        return ProductId::D2r;
    if (name == "d4")
        return ProductId::D4;
    if (name == "ow")
        return ProductId::Overwatch;
    if (name == "wc3")
        return ProductId::Wc3;
    return ProductId::Neutral;
}

using Mark = tools::ExplorerMark;

const char* KindName(Mark::Kind kind) {
    return kind == Mark::Kind::File ? "file" : kind == Mark::Kind::SmartFolder ? "smart" : "raw";
}

// `sc2|smart|units\zerg`, and `ow|file:c00000000001a2b|heroes\ana` for a file with
// an id. The path comes last: it may hold anything.
std::string MarkText(const Mark& mark) {
    std::string out = std::string(GameName(mark.target.game, mark.target.heroes)) + '|' + KindName(mark.kind);
    if (mark.id != 0) {
        char hex[16];
        out.append(":").append(hex, std::to_chars(hex, hex + sizeof(hex), mark.id, 16).ptr);
    }
    return out + '|' + mark.path;
}

std::optional<Mark> MarkFrom(const std::string& text) {
    const auto a = text.find('|');
    const auto b = a == std::string::npos ? a : text.find('|', a + 1);
    if (b == std::string::npos || b + 1 == text.size())
        return std::nullopt;
    const std::string game = text.substr(0, a);
    std::string kind = text.substr(a + 1, b - a - 1);
    Mark mark{{GameFromName(game), HeroesFromName(game)}, Mark::Kind::File, text.substr(b + 1)};
    if (mark.target.game == ProductId::Neutral)
        return std::nullopt;
    if (const auto colon = kind.find(':'); colon != std::string::npos) {
        std::from_chars(kind.data() + colon + 1, kind.data() + kind.size(), mark.id, 16);
        kind.resize(colon);
    }
    if (kind == KindName(Mark::Kind::SmartFolder))
        mark.kind = Mark::Kind::SmartFolder;
    else if (kind == KindName(Mark::Kind::RawFolder))
        mark.kind = Mark::Kind::RawFolder;
    else if (kind != KindName(Mark::Kind::File))
        return std::nullopt;
    return mark;
}

void WriteMarks(IniMap& ini, const char* name, const std::vector<Mark>& marks) {
    usize n = 0;
    for (const Mark& mark : marks)
        if (mark.target.game != ProductId::Neutral)
            ini.Set(Key(name) + std::to_string(++n), MarkText(mark));
    // A shorter list leaves none of a longer one's.
    while (ini.values.erase(Key(name) + std::to_string(++n)) != 0) {
    }
}

std::vector<Mark> ReadMarks(const IniMap& ini, const char* name) {
    std::vector<Mark> out;
    for (usize n = 1;; ++n) {
        const std::string* line = ini.Get(Key(name) + std::to_string(n));
        if (!line)
            return out;
        if (std::optional<Mark> mark = MarkFrom(*line))
            out.push_back(std::move(*mark));
    }
}

/// The values of a comma-separated line.
std::vector<std::string> ReadList(const IniMap& ini, const char* name) {
    std::vector<std::string> out;
    const std::string* line = ini.Get(Key(name));
    for (usize at = 0; line && at < line->size();) {
        const usize end = std::min(line->find(',', at), line->size());
        out.push_back(line->substr(at, end - at));
        at = end + 1;
    }
    return out;
}

void WriteState(IniMap& ini, const tools::ExplorerState& st) {
    ini.Set(Key("View"), st.view == tools::ExplorerView::Tree ? "tree" : "grid");
    ini.Set(Key("Game"), GameName(st.game, st.heroes));
    ini.Set(Key("Types"), ini::ToString(static_cast<u32>(st.browseTypes)));
    ini.values.erase(Key(kLegacyTypesKey));
    ini.Set(Key("Folder"), st.folder);
    ini.Set(Key("Filter"), st.filter);
    ini.Set(Key("Selected"), st.selected);
    // Whole pixels: both are sizes a user drags, and three decimals of a
    // splitter position would rewrite the file for a mouse tremor.
    ini.Set(Key("IconSize"), ini::FloatToString(st.iconSize, 0));
    ini.Set(Key("TreeSplit"), ini::FloatToString(st.treeSplit, 0));
    std::string raw;
    for (const tools::BrowseTarget& target : st.raw)
        if (const char* name = GameName(target.game, target.heroes); *name)
            raw += (raw.empty() ? "" : ",") + std::string(name);
    ini.Set(Key("Raw"), raw);
    // `wow:wow,wow:wowxptr`
    std::string builds;
    for (const tools::ExplorerBuild& build : st.builds)
        if (const char* name = GameName(build.target.game, build.target.heroes); *name)
            builds += (builds.empty() ? "" : ",") + std::string(name) + ":" + build.product;
    ini.Set(Key("Builds"), builds);
    ini.Set(Key("Placeholders"), st.placeholders ? "1" : "0");
    WriteMarks(ini, kFavourite, st.favourites);
    WriteMarks(ini, kRecent, st.recent);
}

} // namespace

tools::ExplorerState LoadStorageExplorerState() {
    IniMap ini;
    ini.Load(SettingsIniPath());
    tools::ExplorerState st;
    if (auto* s = ini.Get(Key("View")))
        st.view = (*s == "tree") ? tools::ExplorerView::Tree : tools::ExplorerView::Grid;
    if (auto* s = ini.Get(Key("Game"))) {
        st.game = GameFromName(*s);
        st.heroes = HeroesFromName(*s);
    }
    if (auto* s = ini.Get(Key("Types"))) {
        i32 v = 0;
        // 0 stays BrowseType::None, which the panel reads as "not recorded" and
        // leaves the game's own default in place — an empty mask would restore
        // a panel that is browsing for nothing.
        if (ParseInt(*s, v) && v > 0)
            st.browseTypes = static_cast<io::BrowseType>(static_cast<u32>(v));
    }
    if (auto* s = ini.Get(Key("Folder")))
        st.folder = *s;
    if (auto* s = ini.Get(Key("Filter")))
        st.filter = *s;
    if (auto* s = ini.Get(Key("Selected")))
        st.selected = *s;
    if (auto* s = ini.Get(Key("IconSize"))) {
        f32 v = 0.0f;
        if (ParseFloat(*s, v))
            st.iconSize = v;
    }
    if (auto* s = ini.Get(Key("TreeSplit"))) {
        f32 v = 0.0f;
        if (ParseFloat(*s, v))
            st.treeSplit = v;
    }
    for (const std::string& name : ReadList(ini, "Raw"))
        if (const ProductId game = GameFromName(name); game != ProductId::Neutral)
            st.raw.push_back({game, HeroesFromName(name)});
    for (const std::string& build : ReadList(ini, "Builds")) {
        const usize colon = build.find(':');
        const std::string name = build.substr(0, colon);
        if (const ProductId game = GameFromName(name);
            game != ProductId::Neutral && colon != std::string::npos && colon + 1 < build.size())
            st.builds.push_back({{game, HeroesFromName(name)}, build.substr(colon + 1)});
    }
    if (auto* s = ini.Get(Key("Placeholders")))
        st.placeholders = *s == "1";
    st.favourites = ReadMarks(ini, kFavourite);
    st.recent = ReadMarks(ini, kRecent);
    return st;
}

void SaveStorageExplorerState(const tools::ExplorerState& state) {
    const std::filesystem::path path = SettingsIniPath();
    // Round-trip the file so writing this section doesn't drop Display or IO.
    IniMap ini;
    ini.Load(path);
    WriteState(ini, state);
    ini.Save(path);
}

std::string ExplorerStateKey(const tools::ExplorerState& state) {
    // Built through WriteState, so a key that matches means a write that would
    // change nothing — including the rounding, which is what stops a splitter
    // drag from rewriting the file for a sub-pixel move.
    IniMap ini;
    WriteState(ini, state);
    std::string key;
    for (const char* k : kKeys) {
        if (auto* v = ini.Get(Key(k)))
            key += *v;
        key += '\n'; // a folder may contain anything else a separator could be
    }
    for (const std::vector<Mark>* marks : {&state.favourites, &state.recent}) {
        for (const Mark& mark : *marks)
            key += MarkText(mark) + '\n';
        key += '\n';
    }
    return key;
}

} // namespace whiteout::flakes
