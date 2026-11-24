#include "io/sc2/sc2_event_data.h"

#include "io/progress.h"
#include "io/sc2/gamedata_xml.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>
#include <utility>

namespace whiteout::flakes::io {

namespace {

/// The mod or campaign a listed path is under: `liberty.sc2mod` of
/// `mods/liberty.sc2mod/base.sc2data/gamedata/sounddata.xml`.
std::string_view SourceOf(std::string_view path) {
    const usize base = path.find("/base.");
    if (base == std::string_view::npos || base == 0)
        return {};
    const usize slash = path.rfind('/', base - 1);
    const usize from = slash == std::string_view::npos ? 0 : slash + 1;
    return path.substr(from, base - from);
}

bool LessAnyCase(const EventRow& a, const EventRow& b) {
    return std::lexicographical_compare(a.code.begin(), a.code.end(), b.code.begin(), b.code.end(), [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y));
    });
}

/// @p rows once each by option, the first kept, sorted.
void Settle(std::vector<EventRow>& rows) {
    std::unordered_set<std::string> seen;
    std::erase_if(rows, [&](const EventRow& row) { return !seen.insert(row.code).second; });
    std::stable_sort(rows.begin(), rows.end(), LessAnyCase);
}

} // namespace

std::vector<std::string> GameDataIds(std::string_view xml, std::string_view element) {
    using namespace gamedata;
    std::string_view catalog = xml;
    if (const auto root = NextTag(xml, 0); root && root->name == "Catalog")
        catalog = root->body;
    std::vector<std::string> ids;
    for (usize at = 0; auto tag = NextTag(catalog, at); at = tag->end) {
        if (tag->name != element)
            continue;
        const auto id = Attr(tag->attrs, "id");
        if (!id || id->empty() || id->find("##") != kNpos)
            continue;
        if (const auto def = Attr(tag->attrs, "default"); def && *def == "1")
            continue;
        ids.emplace_back(*id);
    }
    return ids;
}

Sc2EventLists ReadSc2EventLists(IContentProvider& provider, bool heroes, ProgressMonitor* progress) {
    if (progress)
        progress->Begin("Listing the game's files");
    const std::string_view data = heroes ? ".stormdata/gamedata/" : ".sc2data/gamedata/";
    const std::string_view assets = heroes ? ".stormassets/assets/splats/" : ".sc2assets/assets/splats/";
    const std::string_view map = heroes ? ".stormmap/" : ".sc2map/";

    Sc2EventLists lists;
    std::vector<EventRow>& splats = lists.rows[static_cast<usize>(Sc2EventList::Splats)];
    std::vector<std::string> catalogs;
    // Lowercased, `/` between folders.
    for (std::string& path : provider.ListFiles({}, /*recursive*/ true)) {
        if (path.find(map) != std::string::npos)
            continue;
        if (const usize at = path.find(assets); at != std::string::npos && path.ends_with(".m3")) {
            const std::string_view source = SourceOf(path);
            splats.push_back({path.substr(at + assets.size()), {}, std::string(source), false});
        } else if (path.find(data) != std::string::npos &&
                   (path.ends_with("/sounddata.xml") || path.ends_with("/lightdata.xml"))) {
            catalogs.push_back(std::move(path));
        }
    }
    // The base mods name a record first, so their name is the one a row shows.
    std::sort(catalogs.begin(), catalogs.end(), [](const std::string& a, const std::string& b) {
        const bool modA = a.starts_with("mods/"), modB = b.starts_with("mods/");
        return modA != modB ? modA : a < b;
    });

    if (progress)
        progress->Begin("Reading the game's sounds and lights", catalogs.size());
    for (const std::string& path : catalogs) {
        if (progress && progress->Cancelled())
            break;
        const bool sounds = path.ends_with("/sounddata.xml");
        const auto bytes = provider.ReadFile(path);
        if (progress)
            progress->Worked(1);
        if (!bytes || bytes->empty())
            continue;
        const std::string source(SourceOf(path));
        std::vector<EventRow>& rows =
            lists.rows[static_cast<usize>(sounds ? Sc2EventList::Sounds : Sc2EventList::Lights)];
        for (std::string& id : GameDataIds(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()),
                                           sounds ? "CSound" : "CLight"))
            rows.push_back({std::move(id), {}, source, false});
    }
    for (std::vector<EventRow>& rows : lists.rows)
        Settle(rows);
    return lists;
}

} // namespace whiteout::flakes::io
