#include "io/smart/smart_rows.h"

#include "io/name_filter.h" // LowerAscii
#include "io/smart/name_folders.h"
#include "io/smart/sc2_families.h" // Sc2NumberAt

#include <map>

namespace whiteout::flakes::io {

namespace {

/// More files than this that only a number tells apart are better looked through
/// as a folder.
constexpr usize kManyNumbers = 16;

} // namespace

std::string SmartRows::Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = LowerAscii(c);
    return out;
}

std::string_view SmartRows::Above(std::string_view folder) {
    const usize cut = folder.rfind('\\');
    return cut == std::string_view::npos ? std::string_view() : folder.substr(0, cut);
}

std::string_view SmartRows::Segment(std::string_view path, u32 at) {
    for (; at > 0; --at) {
        const usize cut = path.find('\\');
        if (cut == std::string_view::npos)
            return {};
        path.remove_prefix(cut + 1);
    }
    return path.substr(0, path.find('\\'));
}

std::string SmartRows::After(std::string_view stem, std::string_view look) {
    if (stem.size() > look.size() && stem.starts_with(look)) {
        stem.remove_prefix(look.size());
        while (stem.size() > 1 && stem[0] == '_')
            stem.remove_prefix(1);
    }
    return std::string(stem);
}

std::pair<u32, bool> SmartRows::Learn(const SmartPlace& place, u32 file) {
    std::string stem = Lower(NameStem(list_.Name(file)));
    const auto [it, fresh] = thingAt_.try_emplace(Lower(place.path) + '\\' + stem, static_cast<u32>(things_.size()));
    if (fresh)
        things_.push_back({place.path, std::move(stem), {}});
    things_[it->second].files.emplace_back(file, place.source);
    return {it->second, fresh};
}

void SmartRows::PutPlain(const SmartPlace& place, u32 file) {
    out_.Put(out_.RowNamed(out_.Folders(0, place.path), list_.Name(file)), file, place.source);
}

void SmartRows::Put(u32 folder, Row& row) {
    std::stable_sort(row.pieces.begin(), row.pieces.end(), [&](const Piece& a, const Piece& b) {
        return a.title.empty() != b.title.empty() ? a.title.empty() : a.title < b.title;
    });
    const Thing& main = things_[row.pieces.front().thing];
    std::string note;
    for (usize i = 0; i < main.files.size(); ++i)
        if (const std::string_view source = main.files[i].second;
            std::none_of(main.files.begin(), main.files.begin() + static_cast<isize>(i),
                         [&](const auto& before) { return before.second == source; })) {
            if (!note.empty() && !source.empty())
                note += ", ";
            note += source;
        }
    // Its own file's name says what a row is, but for a look that has parts and
    // no model, and for one of several with a number.
    const bool own = row.pieces.size() == 1 || row.pieces.front().title.empty();
    const u32 made = out_.Row(folder, own ? std::string_view() : std::string_view(row.name), note, row.rank);
    for (const Piece& piece : row.pieces) {
        const Thing& thing = things_[piece.thing];
        for (const auto& [file, source] : thing.files) {
            if (thing.files.size() == 1 || (source.empty() && !piece.title.empty()))
                out_.Put(made, file, piece.title);
            else if (piece.title.empty())
                out_.Put(made, file, source);
            else
                out_.Put(made, file, piece.title + " (" + std::string(source) + ")");
        }
    }
}

void SmartRows::PutNumbered(u32 folder, Row& row) {
    if (row.pieces.size() <= kManyNumbers) {
        Put(folder, row);
        return;
    }
    std::map<std::string, Row> numbers;
    for (Piece& piece : row.pieces) {
        const std::string& stem = things_[piece.thing].stem;
        const usize at = Sc2NumberAt(stem);
        Row& one = numbers[stem.substr(at)];
        one.name = row.name + stem.substr(at);
        one.pieces.push_back({piece.thing, stem == one.name ? std::string() : After(stem.substr(0, at), row.name)});
    }
    const u32 in = out_.Folder(folder, row.name);
    out_.Mark(in, StorageFolder::kUnit);
    for (auto& [number, one] : numbers)
        Put(in, one);
}

std::vector<SmartRows::Row> SmartRows::RowsByNumber(const std::vector<u32>& things) const {
    std::map<std::string, std::vector<u32>> byName;
    for (const u32 t : things)
        byName[things_[t].stem.substr(0, Sc2NumberAt(things_[t].stem))].push_back(t);
    std::vector<Row> rows;
    for (auto& [name, all] : byName) {
        Row row{name, {}};
        for (const u32 t : all)
            row.pieces.push_back({t, all.size() == 1 ? std::string() : After(things_[t].stem, name)});
        for (Piece& piece : row.pieces)
            if (piece.title == name)
                piece.title.clear();
        rows.push_back(std::move(row));
    }
    return rows;
}

} // namespace whiteout::flakes::io
