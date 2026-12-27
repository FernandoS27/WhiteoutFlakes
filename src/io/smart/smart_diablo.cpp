#include "io/smart/smart_diablo.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <array>

namespace whiteout::flakes::io {

namespace {

bool StartsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && CompareNames(s.substr(0, prefix.size()), prefix) == 0;
}

/// The top folders, in their order.
constexpr std::array kTops = {
    SmartWord::Classes, SmartWord::Monsters, SmartWord::Characters, SmartWord::Items,           SmartWord::Cosmetics,
    SmartWord::Objects, SmartWord::Scenery,  SmartWord::MapPieces,  SmartWord::SkillsAndEffects, SmartWord::Unplaced,
};

} // namespace

std::string_view FileStem(std::string_view name) {
    return name.substr(0, name.rfind('.'));
}

std::string LowerText(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(LowerAscii(c));
    return out;
}

bool IsHiddenName(std::string_view name) {
    if (StartsWith(name, "do_not_use") || StartsWith(name, "zztest") || StartsWith(name, "axe bad data"))
        return true;
    static constexpr std::array<std::string_view, 7> kFirst = {"test",        "blockout",  "gizmoblockout", "debug",
                                                               "placeholder", "prototype", "dnu"};
    const std::string_view first = name.substr(0, name.find_first_of("_ -"));
    return std::any_of(kFirst.begin(), kFirst.end(), [&](std::string_view w) { return CompareNames(first, w) == 0; });
}

DiabloView::DiabloView(const StorageList& list, const SmartWords& words) : list_(list), out_(list, words) {}

u32 DiabloView::Top(SmartWord word) {
    const auto at = std::find(kTops.begin(), kTops.end(), word);
    return out_.Folder(0, word, at == kTops.end() ? SmartViewBuilder::kByName : static_cast<u32>(at - kTops.begin()));
}

u32 DiabloView::Placeholders() {
    const u32 folder = out_.Folder(0, SmartWord::Placeholders, SmartViewBuilder::kLast + 1);
    out_.Mark(folder, StorageFolder::kPlaceholders);
    return folder;
}

u32 DiabloView::ItemFolder(std::string_view type, usize count) {
    constexpr usize kFew = 8;
    // `X2_EA_Key` is a type without a name.
    if (count < kFew || type.empty() || type.find('_') != std::string_view::npos)
        return In(SmartWord::Items, SmartWord::OtherItems, SmartViewBuilder::kLast);
    return In(SmartWord::Items, type);
}

void DiabloView::AddRow(u32 folder, std::string_view title, std::span<const Look> looks) {
    const u32 row = out_.Row(folder, title);
    for (const Look& look : looks)
        out_.Put(row, look.file, look.name);
}

void DiabloView::AddFile(u32 file, u32 folder) {
    if (IsHiddenName(list_.Name(file)))
        folder = Placeholders();
    out_.Put(out_.RowNamed(folder, list_.Name(file)), file);
}

StorageViewPtr DiabloView::Finish() {
    return out_.Finish(/*lift=*/false);
}

} // namespace whiteout::flakes::io
