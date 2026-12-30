#include "io/wow/item_catalogue.h"

#include "io/progress.h"
#include "io/wow/client_table.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <tuple>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

constexpr ClientTableRef kLookTable{"dbfilesclient/itemappearance.db2", 982462, 3};
constexpr ClientTableRef kWearerTable{"dbfilesclient/itemmodifiedappearance.db2", 982457, 6};
constexpr ClientTableRef kExtraTable{"dbfilesclient/itemmodifiedappearanceextra.db2", 1278399, 4};
constexpr ClientTableRef kItemTable{"dbfilesclient/item.db2", 841626, 6};
struct ItemFields {
    u32 sheathe = 4, icon = 7;
};
constexpr ClientTableRef kSparseTable{"dbfilesclient/itemsparse.db2", 1572924, 66};
struct SparseFields {
    u32 name = 4, expansion = 5, description = 35, classes = 51, quality = 66;
};
constexpr ClientTableRef kDescriptionTable{"dbfilesclient/itemnamedescription.db2", 1332559, 1};
constexpr ClientTableRef kSubclassTable{"dbfilesclient/itemsubclass.db2", 1261604, 4};
constexpr ClientTableRef kSetTable{"dbfilesclient/transmogset.db2", 1376213, 11};
constexpr ClientTableRef kSetGroupTable{"dbfilesclient/transmogsetgroup.db2", 1576116, 0};
constexpr ClientTableRef kSetItemTable{"dbfilesclient/transmogsetitem.db2", 1376212, 2};
constexpr ClientTableRef kItemSetTable{"dbfilesclient/itemset.db2", 1343609, 4};
constexpr ClientTableRef kIllusionTable{"dbfilesclient/transmogillusion.db2", 3580450, 4};
constexpr ClientTableRef kEnchantmentTable{"dbfilesclient/spellitemenchantment.db2", 1362771, 12};
struct EnchantmentFields {
    u32 icon = 16, visual = 22; ///< No icon at 0, where the name is.
};
constexpr ClientTableRef kDropTable{"dbfilesclient/journalencounteritem.db2", 1344467, 2};
constexpr ClientTableRef kEncounterTable{"dbfilesclient/journalencounter.db2", 1240336, 4};
constexpr ClientTableRef kInstanceTable{"dbfilesclient/journalinstance.db2", 1237438, 0};
constexpr ClientTableRef kWordTable{"dbfilesclient/globalstrings.db2", 1394440, 1};
constexpr u32 kTableCount = 16;

/// The words taken from GlobalStrings, by how their tags start.
constexpr std::string_view kWordPrefixes[] = {"EXPANSION_NAME", "PLAYER_DIFFICULTY"};

u32 U(const db::Row& row, u32 field, u32 index = 0) {
    return static_cast<u32>(row.getUInt(field, index));
}
i32 I(const db::Row& row, u32 field, u32 index = 0) {
    return static_cast<i32>(row.getInt(field, index));
}

ItemFields FieldsOfItem(const db::Table& table) {
    const auto& fields = table.fields();
    // Classic's ends with the damage it does, five of each.
    if (fields.back().arrayCount == 5) {
        return {.sheathe = 5, .icon = 10};
    }
    return fields.size() < 16 ? ItemFields{.icon = 6}
                              : ItemFields{}; // 12.1.7 put one before the icon.
}

SparseFields FieldsOfSparse(const db::Table& table) {
    // Classic's has its lists of ten before what retail has them after.
    return table.fields()[11].arrayCount == 10
               ? SparseFields{.expansion = 56, .description = 31, .classes = 48, .quality = 71}
               : SparseFields{};
}

EnchantmentFields FieldsOfEnchantment(const db::Table& table) {
    const usize count = table.fields().size();
    if (count == 22) { // Classic
        return {.icon = 0, .visual = 21};
    }
    return count == 23 ? EnchantmentFields{.icon = 6, .visual = 12}
                       : EnchantmentFields{}; // 23 before 12.1.7
}

template <class Fn>
void EachRow(const db::Table& table, const Fn& fn) {
    for (usize i = 0; i < table.rowCount(); ++i)
        if (const db::Row row = table.row(i); !row.isEncrypted())
            fn(row);
}

bool StartsWith(std::string_view s, std::string_view start) {
    return s.substr(0, start.size()) == start;
}

} // namespace

bool IsPlaceholderName(std::string_view name) {
    if (name.empty())
        return true;
    if (name.front() == '[' || StartsWith(name, "zz") || StartsWith(name, "ZZ") ||
        StartsWith(name, "QA") || StartsWith(name, "TEST") || StartsWith(name, "OLD") || StartsWith(name, "Monster -") || StartsWith(name, "Monster,"))
        return true;
    for (const std::string_view mark : {"[PH]", "(old)", "(OLD)", "Deprecated", "DEPRECATED",
                                        "(test)", "(TEST)", "[DNT]", "(DNT)", "Placeholder"})
        if (name.find(mark) != std::string_view::npos)
            return true;
    return false;
}

PooledText ItemCatalogue::Pool(std::string_view s) {
    const PooledText t{static_cast<u32>(text.size()), static_cast<u32>(s.size())};
    text.append(s);
    return t;
}

const ItemLook* ItemCatalogue::Look(u32 appearance) const {
    const auto it = std::lower_bound(looks.begin(), looks.end(), appearance,
                                     [](const ItemLook& l, u32 id) { return l.id < id; });
    return it != looks.end() && it->id == appearance ? &*it : nullptr;
}

const LookWearer* ItemCatalogue::Wearer(u32 id) const {
    const auto it = wearerAt_.find(id);
    return it == wearerAt_.end() ? nullptr : &wearers[it->second];
}

std::span<const LookWearer> ItemCatalogue::Wearers(const ItemLook& look) const {
    return std::span<const LookWearer>(wearers).subspan(look.first, look.count);
}

std::string_view ItemCatalogue::Description(u32 id) const {
    const auto it = descriptions.find(id);
    return it == descriptions.end() ? std::string_view{} : std::string_view(it->second);
}

std::string_view ItemCatalogue::Word(const std::string& tag) const {
    const auto it = words.find(tag);
    return it == words.end() ? std::string_view{} : std::string_view(it->second);
}

std::string_view ItemCatalogue::Subclass(u8 kind, u8 subclass) const {
    const auto it = subclasses.find(u32{kind} * 256 + subclass);
    return it == subclasses.end() ? std::string_view{} : std::string_view(it->second);
}

void ItemCatalogue::Index() {
    std::sort(looks.begin(), looks.end(),
              [](const ItemLook& a, const ItemLook& b) { return a.id < b.id; });
    // The one a player would know first: with a name, of the lowest version.
    std::sort(wearers.begin(), wearers.end(), [&](const LookWearer& a, const LookWearer& b) {
        const auto key = [&](const LookWearer& w) {
            const CatalogueItem& item = items[w.item];
            return std::tuple(w.appearance, !item.named || IsPlaceholderName(Text(item.name)),
                              item.id, w.id);
        };
        return key(a) < key(b);
    });
    wearerAt_.clear();
    wearerAt_.reserve(wearers.size());
    for (usize i = 0; i < wearers.size(); ++i)
        wearerAt_.emplace(wearers[i].id, static_cast<u32>(i));
    auto at = wearers.begin();
    for (ItemLook& look : looks) {
        while (at != wearers.end() && at->appearance < look.id)
            ++at;
        look.first = static_cast<u32>(at - wearers.begin());
        const auto begin = at;
        while (at != wearers.end() && at->appearance == look.id)
            ++at;
        look.count = static_cast<u32>(at - begin);
    }
}

bool ItemCatalogue::Load(IContentProvider& provider, ProgressMonitor* progress) {
    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    m.Begin("Item catalogue", kTableCount + 4);
    const auto read = [&](const ClientTableRef& ref, u32 cost = 1) -> std::optional<db::Table> {
        if (m.Cancelled())
            return std::nullopt;
        m.Note(ref.path);
        auto table = ReadClientTable(provider, ref);
        m.Worked(cost);
        return table;
    };
    *this = {};

    // ---- Looks, and who wears them -----------------------------------------
    const auto lookRows = read(kLookTable);
    const auto wearerRows = read(kWearerTable);
    const auto itemRows = read(kItemTable);
    if (!lookRows || !wearerRows || !itemRows)
        return false;
    looks.reserve(lookRows->rowCount());
    EachRow(*lookRows, [&](const db::Row& row) {
        looks.push_back({row.id(), U(row, 1), U(row, 2), I(row, 3), static_cast<u8>(U(row, 0))});
    });

    std::unordered_map<u32, u32> itemAt; // Item id → index into `items`
    itemAt.reserve(wearerRows->rowCount());
    wearers.reserve(wearerRows->rowCount());
    EachRow(*wearerRows, [&](const db::Row& row) {
        LookWearer w;
        w.id = U(row, 0);
        w.modifier = static_cast<u8>(U(row, 2));
        w.appearance = U(row, 3);
        w.source = static_cast<ItemSource>(U(row, 5));
        if (w.appearance == 0)
            return;
        const auto [it, added] = itemAt.try_emplace(U(row, 1), static_cast<u32>(items.size()));
        if (added)
            items.emplace_back().id = it->first;
        w.item = it->second;
        wearers.push_back(w);
    });
    std::vector<u32> itemIcon(items.size());
    const ItemFields ofItem = FieldsOfItem(*itemRows);
    EachRow(*itemRows, [&](const db::Row& row) {
        const auto it = itemAt.find(row.id());
        if (it == itemAt.end())
            return;
        CatalogueItem& item = items[it->second];
        item.kind = static_cast<u8>(U(row, 0));
        item.subclass = static_cast<u8>(U(row, 1));
        item.inventoryType = static_cast<u8>(U(row, 3));
        item.sheathe = static_cast<u8>(U(row, ofItem.sheathe));
        itemIcon[it->second] = U(row, ofItem.icon);
    });
    // A look without an icon of its own has its item's.
    for (const LookWearer& w : wearers)
        if (const u32 icon = itemIcon[w.item]; icon != 0) {
            const auto look = std::lower_bound(
                looks.begin(), looks.end(), w.appearance,
                [](const ItemLook& l, u32 id) { return l.id < id; });
            if (look != looks.end() && look->id == w.appearance && look->icon == 0)
                look->icon = icon;
        }
    if (const auto table = read(kExtraTable)) {
        std::unordered_map<u32, u32> at;
        for (usize i = 0; i < wearers.size(); ++i)
            at.emplace(wearers[i].id, static_cast<u32>(i));
        EachRow(*table, [&](const db::Row& row) {
            const auto it = at.find(row.id());
            if (it == at.end())
                return;
            LookWearer& w = wearers[it->second];
            w.sheathe = static_cast<u8>(U(row, 2));
            if (const i32 kind = I(row, 3); kind >= 0)
                w.weaponSubclass = static_cast<u8>(kind);
            if (const i32 type = I(row, 4); type >= 0)
                w.inventoryType = static_cast<u8>(type);
        });
    }

    // ---- The items themselves ----------------------------------------------
    if (auto table = read(kSparseTable, 4)) {
        // Its records carry their text between their fields; without this the
        // fields after a text are read from the wrong place.
        table->setTextFields({0, 1, 2, 3, 4});
        const SparseFields at = FieldsOfSparse(*table);
        text.reserve(6u << 20);
        EachRow(*table, [&](const db::Row& row) {
            const auto found = itemAt.find(row.id());
            if (found == itemAt.end())
                return;
            CatalogueItem& item = items[found->second];
            item.name = Pool(row.getString(at.name));
            if (const i32 expansion = I(row, at.expansion); expansion >= 0)
                item.expansion = static_cast<u8>(expansion);
            item.description = static_cast<u16>(U(row, at.description));
            item.classMask = I(row, at.classes);
            item.quality = static_cast<u8>(U(row, at.quality));
            item.named = item.name.size != 0;
        });
        text.shrink_to_fit();
    }
    if (const auto table = read(kDescriptionTable))
        EachRow(*table, [&](const db::Row& row) {
            descriptions.emplace(row.id(), std::string(row.getString(0)));
        });
    if (const auto table = read(kSubclassTable))
        EachRow(*table, [&](const db::Row& row) {
            const std::string_view many = row.getString(1);
            subclasses.emplace(U(row, 3) * 256 + U(row, 4),
                               std::string(many.empty() ? row.getString(0) : many));
        });

    // ---- Sets ----------------------------------------------------------------
    if (const auto table = read(kSetTable)) {
        sets.reserve(table->rowCount());
        EachRow(*table, [&](const db::Row& row) {
            ItemSet s;
            s.id = row.id();
            s.name = std::string(row.getString(0));
            s.classMask = I(row, 2);
            s.flags = U(row, 4);
            s.group = U(row, 5);
            s.description = U(row, 6);
            s.parent = U(row, 7);
            s.expansion = U(row, 9);
            s.patch = U(row, 10);
            s.order = I(row, 11);
            sets.push_back(std::move(s));
        });
    }
    if (const auto table = read(kSetGroupTable))
        EachRow(*table, [&](const db::Row& row) {
            setGroups.emplace(row.id(), std::string(row.getString(0)));
        });
    if (const auto table = read(kSetItemTable)) {
        std::unordered_map<u32, u32> at;
        for (usize i = 0; i < sets.size(); ++i)
            at.emplace(sets[i].id, static_cast<u32>(i));
        EachRow(*table, [&, field = FieldsBesideId(*table)](const db::Row& row) {
            const auto it = at.find(U(row, field(0)));
            if (it == at.end())
                return;
            std::vector<u32>& pieces = sets[it->second].pieces;
            // Flag 1 marks the piece of a slot that has several.
            pieces.insert((U(row, field(2)) & 1) ? pieces.begin() : pieces.end(), U(row, field(1)));
        });
    }

    // A client without any, as Classic Era is, still has sets of items.
    if (sets.empty() && !m.Cancelled()) {
        if (const auto table = ReadClientTable(provider, kItemSetTable)) {
            std::unordered_map<u32, const LookWearer*> first; // By item, of its lowest version.
            for (const LookWearer& w : wearers) {
                const auto [it, added] = first.try_emplace(w.item, &w);
                if (!added && w.modifier < it->second->modifier) {
                    it->second = &w;
                }
            }
            EachRow(*table, [&](const db::Row& row) {
                ItemSet s;
                s.id = row.id();
                s.name = std::string(row.getString(0));
                s.classMask = -1;
                s.order = static_cast<i32>(row.id());
                for (u32 i = 0; i < table->fields()[4].arrayCount; i++) {
                    const auto item = itemAt.find(U(row, 4, i));
                    const auto worn = item != itemAt.end() ? first.find(item->second) : first.end();
                    if (worn == first.end()) {
                        continue;
                    }
                    const CatalogueItem& of = items[item->second];
                    s.classMask &= of.classMask;
                    s.expansion = std::max<u32>(s.expansion, of.expansion);
                    s.pieces.push_back(worn->second->id);
                }
                sets.push_back(std::move(s));
            });
        }
    }

    // ---- Enchant looks ---------------------------------------------------------
    if (const auto table = read(kIllusionTable))
        EachRow(*table, [&](const db::Row& row) {
            EnchantLook e;
            e.id = row.id();
            e.enchantment = U(row, 3);
            e.flags = U(row, 4);
            enchants.push_back(std::move(e));
        });
    if (const auto table = read(kEnchantmentTable)) {
        const EnchantmentFields at = FieldsOfEnchantment(*table);
        for (EnchantLook& e : enchants)
            if (const auto row = table->findById(e.enchantment); row && !row->isEncrypted()) {
                e.name = std::string(row->getString(0));
                e.icon = at.icon != 0 ? U(*row, at.icon) : 0;
                e.visual = U(*row, at.visual);
            }
    }

    // ---- Who drops what ----------------------------------------------------------
    if (const auto encounterRows = read(kEncounterTable)) {
        std::unordered_map<u32, std::string> places;
        if (const auto table = read(kInstanceTable))
            EachRow(*table, [&](const db::Row& row) {
                places.emplace(row.id(), std::string(row.getString(0)));
            });
        EachRow(*encounterRows, [&](const db::Row& row) {
            const auto place = places.find(U(row, 4));
            encounters.emplace(row.id(),
                               Encounter{std::string(row.getString(0)),
                                         place == places.end() ? std::string{} : place->second});
        });
        if (const auto table = read(kDropTable))
            EachRow(*table, [&](const db::Row& row) {
                const auto it = itemAt.find(U(row, 2));
                if (it != itemAt.end() && items[it->second].encounter == 0)
                    items[it->second].encounter = static_cast<u16>(U(row, 1));
            });
    }
    if (const auto table = read(kWordTable))
        EachRow(*table, [&](const db::Row& row) {
            const std::string_view tag = row.getString(0);
            if (std::any_of(std::begin(kWordPrefixes), std::end(kWordPrefixes),
                            [&](std::string_view p) { return StartsWith(tag, p); }))
                words.emplace(std::string(tag), std::string(row.getString(1)));
        });
    if (m.Cancelled()) {
        *this = {};
        return false;
    }
    Index();
    std::printf("[wow] item catalogue: %zu looks, %zu items, %zu sets, %zu enchant looks\n",
                looks.size(), items.size(), sets.size(), enchants.size());
    return true;
}

} // namespace whiteout::flakes::io::wow
