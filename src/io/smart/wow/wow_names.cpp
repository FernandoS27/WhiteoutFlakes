#include "io/smart/wow/wow_names.h"
#include "io/smart/wow/wow_part.h"

#include "io/name_filter.h" // LowerAscii

#include <array>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

namespace {

struct SourceTable {
    const char* name;
    u32 fileId;
    u32 field;
};

/// In the order of NameSource.
constexpr std::array<SourceTable, static_cast<usize>(NameSource::Count)> kSources = {{
    {"journalinstance", 1237438, 0},
    {"map", 1349477, 1},
    {"areatable", 1353545, 1},
    {"chrraces", 1305311, 2},
    {"chrclasses", 1361031, 0},
    {"creaturetype", 1131315, 0},
    {"itemsubclass", 1261604, 0},
    {"itemsubclass", 1261604, 1},
    {"decorcategory", 6247348, 0},
    {"decorsubcategory", 6247357, 0},
    {"faction", 1361972, 0},
    {"holidaynames", 996359, 0},
    {"skillline", 1240935, 0},
}};

/// `The Deadmines` and `the deadmines` are one name to a reader.
std::string Folded(std::string_view text) {
    std::string out;
    for (const char c : text)
        out.push_back(static_cast<char>(LowerAscii(c)));
    return out.starts_with("the ") ? out.substr(4) : out;
}

} // namespace

Names::Names(const SmartWords& words, const ClientTables& tables) {
    const auto know = [&](std::string_view english, std::string_view shown) {
        const NameId id = Text(shown);
        own_.emplace(english, id);
        english_.try_emplace(id, english);
    };
    for (const SmartNameRow& row : OwnNameRows())
        know(row.english, words.Name(row.english));

    std::array<std::unordered_map<u32, std::string_view>, kSources.size()> wanted;
    for (const GameNameRow& row : GameNameRows())
        wanted[static_cast<usize>(row.source)].emplace(row.id, row.english);
    for (usize source = 0; source < kSources.size(); ++source) {
        if (wanted[source].empty())
            continue;
        const SourceTable& from = kSources[source];
        if (const auto table = tables.Open(from.name, from.fileId, from.field))
            EachRow(*table, [&](const db::Row& row) {
                const auto it = wanted[source].find(row.id());
                if (it == wanted[source].end())
                    return;
                const std::string_view text = S(row, from.field);
                // In English the game writes some of them `Like This`, and we do not.
                know(it->second, text.empty() || Folded(text) == Folded(it->second) ? it->second : text);
            });
    }
    for (const GameNameRow& row : GameNameRows())
        if (!own_.contains(row.english))
            know(row.english, row.english);
}

NameId Names::Text(std::string_view text) {
    if (text.empty())
        return 0;
    if (const auto it = idOf_.find(text); it != idOf_.end())
        return it->second;
    const NameId id = static_cast<NameId>(texts_.size());
    texts_.emplace_back(text);
    idOf_.emplace(texts_.back(), id);
    return id;
}

NameId Names::Own(std::string_view english) {
    if (english.empty())
        return 0;
    if (const auto it = own_.find(english); it != own_.end())
        return it->second;
    missing_.emplace_back(english);
    const NameId id = Text(english);
    own_.emplace(asked_.emplace_back(english), id);
    english_.try_emplace(id, asked_.back());
    return id;
}

std::string_view Names::English(NameId id) const {
    const auto it = english_.find(id);
    return it == english_.end() ? View(id) : it->second;
}

} // namespace whiteout::flakes::io::wow::smart
