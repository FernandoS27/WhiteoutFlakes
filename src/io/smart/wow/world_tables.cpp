#include "io/smart/wow/world_tables.h"

#include "io/progress.h"
#include "io/wow/item_catalogue.h" // IsPlaceholderName

#include <algorithm>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

namespace {

bool IsRealName(std::string_view name) {
    if (IsPlaceholderName(name) || name.starts_with("Test "))
        return false;
    for (const std::string_view mark : {"DNT", "AUTOGEN", "DO NOT USE", "DONT USE"})
        if (name.find(mark) != std::string_view::npos)
            return false;
    return true;
}

/// @p name without the designers' marks: `[DNT] Orgrimmar Wall` is `Orgrimmar Wall`.
std::string WithoutMarks(std::string_view name) {
    std::string out(name);
    for (usize open = out.find('['); open != std::string::npos; open = out.find('[', open)) {
        const usize close = out.find(']', open);
        if (close == std::string::npos)
            break;
        out.erase(open, close + 1 - open);
    }
    const usize first = out.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : out.substr(first, out.find_last_not_of(' ') + 1 - first);
}

/// The names of @p table, whose field 0 is one and field 1 its id.
std::unordered_map<u32, NameId> NamesById(Part& part, const char* table, u32 fileId) {
    std::unordered_map<u32, NameId> out;
    if (const auto rows = part.tables.Open(table, fileId, 1))
        EachRow(*rows, [&](const db::Row& row) { out.emplace(row.id(), part.names.Text(S(row, 0))); });
    return out;
}

} // namespace

void WorldTables::Load(Part& part, const std::unordered_set<u32>& worldIds) {
    LoadDecor(part);
    LoadHouses(part);
    LoadGarrison(part.tables);
    if (!part.progress.Cancelled())
        LoadCreatures(part.tables, worldIds);
}

void WorldTables::LoadDecor(Part& part) {
    const auto categories = NamesById(part, "decorcategory", 6247348);
    const NameId other = part.names.Own("Other");
    std::unordered_map<u32, Decor::Shelf> shelves;
    if (const auto table = part.tables.Open("decorsubcategory", 6247357, 3))
        EachRow(*table, [&](const db::Row& row) {
            const auto category = categories.find(U(row, 3));
            shelves[row.id()] = {category == categories.end() ? other : category->second, part.names.Text(S(row, 0))};
        });
    std::unordered_map<u32, std::vector<Decor::Shelf>> shelvesOf;
    if (const auto table = part.tables.Open("decorxdecorsubcategory", 6247358, 2))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto shelf = shelves.find(U(row, 2)); shelf != shelves.end() && shelf->second.part)
                shelvesOf[U(row, 1)].push_back(shelf->second);
        });
    if (const auto table = part.tables.Open("housedecor", 5149691, 7))
        EachRow(*table, [&](const db::Row& row) {
            const u32 file = U(row, 7);
            const std::string_view name = S(row, 0);
            const bool real = IsRealName(name);
            const auto [it, fresh] = decor.try_emplace(file);
            if (file == 0 || (!fresh && (it->second.real || !real)))
                return;
            it->second = {real ? std::string(name) : WithoutMarks(name), real, shelvesOf[row.id()]};
        });
}

void WorldTables::LoadHouses(Part& part) {
    const auto houses = NamesById(part, "houseexteriorwmodata", 6931309);
    const auto parts = NamesById(part, "exteriorcomponenttype", 6931308);
    const NameId other = part.names.Own("Other"), anyTheme = part.names.Own("Any theme");
    const auto nameOr = [](const std::unordered_map<u32, NameId>& names, u32 id, NameId none) {
        const auto it = names.find(id);
        return it == names.end() || !it->second ? none : it->second;
    };
    if (const auto table = part.tables.Open("exteriorcomponent", 6931305, 9))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 file = U(row, 6))
                exteriors[file] = {nameOr(houses, U(row, 4), other), nameOr(parts, U(row, 9), other),
                                   IsRealName(S(row, 0)) ? std::string(S(row, 0)) : std::string()};
        });
    const auto themes = NamesById(part, "housetheme", 6998392);
    if (const auto table = part.tables.Open("roomcomponentoption", 5503433, 3))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 file = U(row, 3))
                rooms[file] = nameOr(themes, U(row, 2), anyTheme);
        });
    if (const auto table = part.tables.Open("roomcomponent", 5503432, 4))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 file = U(row, 4))
                rooms.try_emplace(file, anyTheme);
        });
}

// A building is an object of the world, an object has a display, and that a file.
void WorldTables::LoadGarrison(const ClientTables& tables) {
    std::unordered_map<u32, std::string> nameOfObject;
    if (const auto table = tables.Open("garrbuilding", 929747, 7))
        EachRow(*table, [&](const db::Row& row) {
            for (const u32 side : {0u, 1u})
                if (const u32 object = U(row, 6 + side); object && !S(row, side).empty())
                    nameOfObject.try_emplace(object, S(row, side));
        });
    if (nameOfObject.empty())
        return;
    std::unordered_map<u32, std::vector<std::pair<u32, const std::string*>>> objectsOfDisplay;
    if (const auto table = tables.Open("gameobjects", 841620, 5))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto it = nameOfObject.find(row.id()); it != nameOfObject.end())
                objectsOfDisplay[U(row, 5)].emplace_back(it->first, &it->second);
        });
    // Of several the first: later ones borrow a building that was there.
    std::unordered_map<u32, u32> firstObject;
    if (const auto table = tables.Open("gameobjectdisplayinfo", 1266277, 1))
        EachRow(*table, [&](const db::Row& row) {
            const auto objects = objectsOfDisplay.find(row.id());
            const u32 file = U(row, 1);
            if (objects == objectsOfDisplay.end() || !file)
                return;
            for (const auto& [object, name] : objects->second)
                if (const auto [it, fresh] = firstObject.try_emplace(file, object); fresh || object < it->second) {
                    it->second = object;
                    garrison[file] = *name;
                }
        });
}

void WorldTables::LoadCreatures(const ClientTables& tables, const std::unordered_set<u32>& worldIds) {
    std::unordered_map<u32, u32> fileOfModel, fileOfDisplay;
    if (const auto table = tables.Open("creaturemodeldata", 1365368, 2))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 file = U(row, 2); worldIds.contains(file))
                fileOfModel.emplace(row.id(), file);
        });
    if (const auto table = tables.Open("creaturedisplayinfo", 1108759, 1))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto it = fileOfModel.find(U(row, 1)); it != fileOfModel.end())
                fileOfDisplay.emplace(row.id(), it->second);
        });
    if (const auto table = tables.Open("creature", 841631, 8))
        EachRow(*table, [&](const db::Row& row) {
            for (u32 i = 0; i < 4; ++i) {
                const auto it = fileOfDisplay.find(U(row, 8, i));
                if (it == fileOfDisplay.end())
                    continue;
                // `|A:...|a` is a picture in the text.
                const std::string_view name = S(row, 0).substr(0, S(row, 0).find(" |A"));
                std::vector<std::string>& known = creatures[it->second];
                if (IsRealName(name) && std::find(known.begin(), known.end(), name) == known.end())
                    known.emplace_back(name);
            }
        });
}

} // namespace whiteout::flakes::io::wow::smart
