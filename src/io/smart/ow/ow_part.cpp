#if WDX_ENABLE_OVERWATCH

#include "io/smart/ow/ow_part.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::io::overwatch {

namespace {

std::string Hex(const char* format, Guid value) {
    char out[24];
    std::snprintf(out, sizeof(out), format, static_cast<unsigned long long>(value));
    return out;
}

} // namespace

std::string Ours(std::string_view english) {
    return kOurs + std::string(english) + kOursEnd;
}

Names::Names(const StorageList& list, const Facts& facts) : at_(list.files.size(), kNoIndex) {
    if (!list.info.hasListfile)
        return;
    for (u32 file = 0; file < at_.size(); ++file) {
        std::string path = list.PathOf(file);
        if (path == OwDisplayPath(facts.guids[file]))
            continue;
        at_[file] = static_cast<u32>(rows_.size());
        Named& row = rows_.emplace_back(Named{std::move(path), {}});
        row.listed = ListedOf(row.path, facts.guids[file]);
    }
}

std::string Unnamed(Guid guid) {
    return Ours("Unnamed") + Hex(" %llX", guid & 0xFFFFFFFFFFFFull);
}

std::string SkinTitle(std::string_view skin) {
    if (!skin.starts_with("unk_"))
        return TitleOf(skin);
    std::string id(skin.substr(4));
    for (char& c : id)
        c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    return Ours("Unnamed") + ' ' + id;
}

std::string GivenTitle(const Sources& from, u32 file) {
    const Listed& listed = from.names.Of(file);
    if (listed.of != Listed::Of::Nothing || !from.names.Given(file))
        return TitleOf(listed.name);
    const std::string_view path = from.names.PathOf(file);
    const std::string_view name = path.substr(path.find_last_of("\\/") + 1);
    return TitleOf(name.substr(0, name.rfind('.')));
}

Row AsGiven(const Sources& from, u32 file, std::string_view top) {
    Row row;
    row.settled = true;
    if (!top.empty())
        row.levels.push_back(Ours(top));
    const std::string path = from.list.PathOf(file);
    for (usize at = 0, end; (end = path.find('\\', at)) != std::string::npos; at = end + 1)
        row.levels.push_back(path.substr(at, end - at));
    row.looks.push_back({file, {}});
    return row;
}

void AddRuns(const Sources& from, std::vector<u32> files, const std::vector<std::string>& levels, usize run,
             std::vector<Row>& rows) {
    const auto& guids = from.facts.guids;
    std::sort(files.begin(), files.end(), [&](u32 a, u32 b) { return guids[a] < guids[b]; });
    for (usize at = 0; at < files.size(); at += run) {
        const usize end = std::min(at + run, files.size());
        std::string name;
        if (files.size() > run)
            name = Hex("%05llX", ow::assetIndex(guids[files[at]])) + Hex(" - %05llX", ow::assetIndex(guids[files[end - 1]]));
        for (usize i = at; i < end; ++i) {
            Row row;
            row.settled = true;
            row.levels = levels;
            if (!name.empty())
                row.levels.push_back(name);
            row.looks.push_back({files[i], {}});
            rows.push_back(std::move(row));
        }
    }
}

} // namespace whiteout::flakes::io::overwatch

#endif // WDX_ENABLE_OVERWATCH
