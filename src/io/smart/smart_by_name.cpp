#include "io/smart/smart_heroes.h"
#include "io/smart/smart_sc2.h"
#include "io/smart/smart_view.h"
#include "io/smart/smart_view_builder.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <array>

namespace whiteout::flakes::io {

namespace {

using Place = SmartPlace;

/// The next segment of @p path, taken off it.
std::string_view TakeSegment(std::string_view& path) {
    const usize cut = path.find('\\');
    const std::string_view out = path.substr(0, cut);
    path = cut == std::string_view::npos ? std::string_view() : path.substr(cut + 1);
    return out;
}

bool EndsWith(std::string_view s, std::string_view lower) {
    return s.size() >= lower.size() && CompareNames(s.substr(s.size() - lower.size()), lower) == 0;
}

/// `dede` as `deDE`; anything else as it is.
std::string LocaleName(std::string_view part) {
    std::string out(part);
    static constexpr std::array<std::string_view, 14> kLocales = {"dede", "engb", "enus", "eses", "esmx", "frfr", "itit",
                                                                  "kokr", "plpl", "ptbr", "ptpt", "ruru", "zhcn", "zhtw"};
    for (const std::string_view locale : kLocales)
        if (CompareNames(part, locale) == 0)
            for (usize i = 2; i < 4; ++i)
                out[i] = static_cast<char>(LowerAscii(out[i]) - ('a' - 'A'));
    return out;
}

std::string Capital(std::string_view s) {
    std::string out(s);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z')
        out[0] = static_cast<char>(out[0] - ('a' - 'A'));
    return out;
}

void AddMark(std::string& marks, std::string_view mark) {
    if (mark.empty())
        return;
    if (!marks.empty())
        marks += ' ';
    marks += mark;
}

// `mods\liberty.sc2mod\base.sc2assets\assets\units\terran\marine`: each mod is a
// tree of its own, and the game lays them over each other. What is before the
// last archive says which mod a file is from. Warcraft III's art, a mod like any
// other, shares no path with the rest and is a game of its own to whoever browses.
Place PlaceSc2(std::string_view path) {
    Place out;
    std::string mod;
    std::string_view rest = path, inside = path;
    bool war3 = false;
    while (!rest.empty()) {
        const std::string_view segment = TakeSegment(rest);
        const usize dot = segment.rfind('.');
        const std::string_view stem = segment.substr(0, dot);
        if (EndsWith(segment, ".sc2mod") || EndsWith(segment, ".sc2campaign") || EndsWith(segment, ".stormmod")) {
            war3 = war3 || CompareNames(stem, "war3") == 0;
            mod = CompareNames(stem, "heroes") == 0 || war3 ? std::string()
                  : CompareNames(stem.substr(0, 4), "nova") == 0 ? "Nova"
                                                                 : Capital(stem);
            out.source = mod;
            inside = rest;
        } else if (EndsWith(segment, ".sc2assets") || EndsWith(segment, ".sc2data") || EndsWith(segment, ".sc2maps") ||
                   EndsWith(segment, ".stormassets") || EndsWith(segment, ".stormdata") ||
                   EndsWith(segment, ".stormmaps")) {
            out.source = mod;
            const bool base = CompareNames(stem.substr(0, 4), "base") == 0;
            if (!base)
                AddMark(out.source, LocaleName(stem));
            out.rank = base ? 0 : 1;
            inside = rest;
        }
    }
    if (std::string_view after = inside; CompareNames(TakeSegment(after), "assets") == 0)
        inside = after;
    out.path = war3 ? "war3.mod\\" + std::string(inside) : std::string(inside);
    return out;
}

// `_hd.w3mod\_teen.w3mod\units\human\footman`: Reforged lays its art over the
// classic one's, path for path.
Place PlaceWc3(std::string_view path, const SmartWords& words) {
    Place out;
    std::string more;
    const char* tier = nullptr;
    const auto set = [&](SmartWord word, u32 rank) {
        tier = words[word].c_str();
        out.rank += rank;
    };
    for (;;) {
        std::string_view rest = path;
        std::string_view segment = TakeSegment(rest);
        std::string_view kind;
        if (!segment.empty() && segment[0] == '_' && !EndsWith(segment, ".w3mod") && !rest.empty()) {
            kind = segment;
            segment = TakeSegment(rest);
        }
        if (segment.empty() || !EndsWith(segment, ".w3mod") || (kind.empty() && segment[0] != '_'))
            break;
        path = rest;
        const std::string_view name = segment.substr(0, segment.size() - 6);
        if (!kind.empty()) {
            // `_tilesets\a.w3mod`, `_locales\dede.w3mod`.
            AddMark(more, CompareNames(kind, "_locales") == 0 ? LocaleName(name) : Capital(name));
            out.rank += 1;
        } else if (CompareNames(name, "_hd") == 0) {
            set(SmartWord::Reforged, 10);
        } else if (CompareNames(name, "_de") == 0) {
            set(SmartWord::Definitive, 20);
        } else if (CompareNames(name, "_deprecated") == 0) {
            set(SmartWord::Deprecated, 30);
        } else {
            AddMark(more, Capital(name.substr(1)));
            out.rank += 2;
        }
    }
    out.path = std::string(path);
    out.source = tier ? tier : words[SmartWord::Classic];
    AddMark(out.source, more);
    return out;
}

// Everything but a few old files is in `data\hd`.
Place PlaceD2r(std::string_view path) {
    Place out;
    std::string_view rest = path;
    if (CompareNames(TakeSegment(rest), "data") == 0) {
        path = rest;
        if (CompareNames(TakeSegment(rest), "hd") == 0)
            path = rest;
        else
            out.rank = 1;
    }
    out.path = std::string(path);
    return out;
}

template <typename F>
std::vector<Place> PlacesOf(const StorageView& raw, F&& placeOf) {
    std::vector<Place> places(raw.folders.size());
    for (u32 f = 0; f < raw.folders.size(); ++f)
        if (raw.folders[f].itemCount > 0)
            places[f] = placeOf(raw.PathOf(f));
    return places;
}

template <typename F>
StorageViewPtr JoinTrees(const StorageList& list, const SmartWords& words, bool note, F&& placeOf) {
    SmartViewBuilder out(list, words);
    const StorageView& raw = list.raw;
    std::vector<Place> places = PlacesOf(raw, placeOf);
    std::vector<u32> order;
    for (u32 f = 0; f < raw.folders.size(); ++f)
        if (raw.folders[f].itemCount > 0) {
            places[f].folder = out.Folders(0, places[f].path);
            order.push_back(f);
        }
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return places[a].rank < places[b].rank; });
    for (const u32 f : order) {
        const StorageFolder& folder = raw.folders[f];
        for (u32 file = folder.firstItem; file < folder.firstItem + folder.itemCount; ++file)
            out.Put(out.RowNamed(places[f].folder, list.Name(file)), file, places[f].source);
    }
    if (note)
        out.NoteVariants();
    return out.Finish(/*lift=*/true);
}

#if WDX_ENABLE_M2
/// Whether @p build, `WOW-69587patch12.1.0_Retail`, has its tables as we read them.
/// Those of the Classic clients are others, and so were retail's before.
bool HasWowTables(std::string_view build) {
    constexpr std::string_view kPatch = "patch";
    constexpr u32 kFirst = 12;
    if (const usize at = build.find(kPatch); at != std::string_view::npos)
        build.remove_prefix(at + kPatch.size());
    u32 major = 0;
    for (const char c : build.substr(0, 3)) {
        if (c < '0' || c > '9')
            break;
        major = major * 10 + static_cast<u32>(c - '0');
    }
    return major >= kFirst;
}
#endif

/// The storage's own folders, with the long ones cut up.
StorageViewPtr CutLong(const StorageList& list, const SmartWords& words) {
    SmartViewBuilder out(list, words);
    const StorageView& raw = list.raw;
    std::vector<u32> made(raw.folders.size(), 0);
    for (u32 f = 0; f < raw.folders.size(); ++f) {
        const StorageFolder& folder = raw.folders[f];
        if (f != 0)
            made[f] = out.Folder(made[folder.parent], raw.FolderName(f));
        for (u32 file = folder.firstItem; file < folder.firstItem + folder.itemCount; ++file)
            out.Add(made[f], file);
    }
    return out.Finish(/*lift=*/false);
}

} // namespace

bool HasSmartView(const StorageInfo& info) {
    return (info.kind == StorageKind::Casc || info.kind == StorageKind::MpqSet) &&
           info.product != ProductId::Neutral;
}

bool SmartReadsGame(const StorageInfo& info) {
    if (info.kind != StorageKind::Casc)
        return false;
#if WDX_ENABLE_D2R
    if (info.product == ProductId::D2r)
        return true;
#endif
#if WDX_ENABLE_D3
    if (info.product == ProductId::D3)
        return true;
#endif
#if WDX_ENABLE_D4
    if (info.product == ProductId::D4)
        return true;
#endif
#if WDX_ENABLE_OVERWATCH
    if (info.product == ProductId::Overwatch)
        return true;
#endif
#if WDX_ENABLE_M2
    if (info.product == ProductId::Wow)
        return HasWowTables(info.build);
#endif
    return false;
}

StorageViewPtr SmartViewByName(const StorageList& list, const SmartWords& words) {
    if (!HasSmartView(list.info))
        return nullptr;
    switch (list.info.product) {
    case ProductId::Sc2:
        // Heroes names its files another way.
        return (list.info.heroes ? SmartViewOfHeroes : SmartViewOfSc2)(list, words, PlacesOf(list.raw, PlaceSc2));
    case ProductId::Wc3:
        // The classic archives hold one tier: a mark on every row would say nothing.
        return JoinTrees(list, words, list.info.kind == StorageKind::Casc,
                         [&](const std::string& path) { return PlaceWc3(path, words); });
    case ProductId::D2r:
        return JoinTrees(list, words, false, [](const std::string& path) { return PlaceD2r(path); });
    default:
        return CutLong(list, words);
    }
}

std::string SmartViewStamp(const SmartWords& words) {
    constexpr u32 kRules = 10; // One up when views are made otherwise.
    return std::to_string(kRules) + ' ' + std::to_string(words.Hash());
}

} // namespace whiteout::flakes::io
