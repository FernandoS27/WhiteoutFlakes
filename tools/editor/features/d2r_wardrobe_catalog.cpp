#include "features/d2r_wardrobe_catalog.h"

#include "features/wardrobe_text.h"

#include <whiteout/models/d2r/item_colour.h>
#include <whiteout/models/d2r/parser.h>
#include <whiteout/models/gltf/json.h>

#include <algorithm>
#include <cstdlib>
#include <span>
#include <tuple>

namespace whiteout::flakes {

namespace d2r = ::whiteout::models::d2r;
namespace json = ::whiteout::models::gltf::json;
using Catalog = D2rWardrobeCatalog;

namespace {

constexpr std::array<const char*, Catalog::kClasses> kClassCodes = {"ama", "sor", "nec", "pal",
                                                                    "bar", "dru", "ass", "war"};
constexpr std::array<const char*, Catalog::kClasses> kClassNames = {
    "Amazon", "Sorceress", "Necromancer", "Paladin", "Barbarian", "Druid", "Assassin", "Warlock"};
constexpr i32 kBarbarian = 4, kAssassin = 6;
/// Its place in the inventory's numbering of a held item: 6 is the left hand.
constexpr i32 kLeftComponent = 6;

std::string Lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return out;
}

i32 ClassOf(std::string_view code) {
    const auto at = std::find(kClassCodes.begin(), kClassCodes.end(), code);
    return at == kClassCodes.end() ? -1 : static_cast<i32>(at - kClassCodes.begin());
}

/// One of the game's tables: a row a line, tabs between, the names on the first.
class Table {
public:
    Table(const Catalog::ReadFn& read, const char* name) {
        const auto bytes = read(std::string("data/global/excel/") + name + ".txt");
        if (!bytes)
            return;
        text_.assign(bytes->begin(), bytes->end());
        std::string_view rest = text_;
        if (rest.starts_with("\xEF\xBB\xBF"))
            rest.remove_prefix(3);
        while (!rest.empty()) {
            const usize end = rest.find('\n');
            std::string_view line = rest.substr(0, end);
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
            if (line.ends_with('\r'))
                line.remove_suffix(1);
            std::vector<std::string_view> cells;
            for (usize at = 0; at != std::string_view::npos;) {
                const usize tab = line.find('\t', at);
                cells.push_back(line.substr(at, tab == std::string_view::npos ? tab : tab - at));
                at = tab == std::string_view::npos ? tab : tab + 1;
            }
            if (columns_.empty())
                for (usize c = 0; c < cells.size(); ++c)
                    columns_.emplace(cells[c], c);
            else if (!cells.front().empty())
                rows_.push_back(std::move(cells));
        }
    }
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;

    usize Rows() const {
        return rows_.size();
    }
    std::string_view Text(usize row, std::string_view column) const {
        const auto c = columns_.find(column);
        return c == columns_.end() || c->second >= rows_[row].size() ? std::string_view{} : rows_[row][c->second];
    }
    i32 Number(usize row, std::string_view column) const {
        return std::atoi(std::string(Text(row, column)).c_str());
    }

private:
    std::string text_;
    std::unordered_map<std::string_view, usize> columns_;
    std::vector<std::vector<std::string_view>> rows_;
};

json::Value ReadJson(const Catalog::ReadFn& read, const char* path) {
    const auto bytes = read(path);
    if (!bytes)
        return {};
    std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    auto parsed = json::Parse(text);
    return parsed.value ? std::move(*parsed.value) : json::Value{};
}

/// A list of objects of one member each, by that member's name.
std::unordered_map<std::string, const json::Value*> ByMember(const json::Value& list) {
    std::unordered_map<std::string, const json::Value*> out;
    for (usize i = 0; i < list.size(); ++i)
        for (usize m = 0; m < list.at(i).size(); ++m)
            out.emplace(list.at(i).memberAt(m).key, &list.at(i).memberAt(m).value);
    return out;
}

/// What the lists of uniques and set items call a table's row: letters and
/// digits in lower case, an apostrophe left out, the rest one underscore.
std::string AssetKey(std::string_view index) {
    std::string out;
    for (const char c : Lower(index)) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            out += c;
        else if (c != '\'' && !out.empty() && out.back() != '_')
            out += '_';
    }
    while (out.ends_with('_'))
        out.pop_back();
    return out;
}

/// The names of one language. Some say their gender for the grammar around
/// them (`[ms]Helm`), one form after another: the first is the name.
class Names {
public:
    Names(const Catalog::ReadFn& read, const char* file, std::string_view locale) {
        const json::Value list = ReadJson(read, file);
        for (usize i = 0; i < list.size(); ++i) {
            const json::Value& entry = list.at(i);
            std::string_view text = entry.stringOf(locale);
            if (text.empty())
                text = entry.stringOf("enUS");
            if (text.starts_with('['))
                text.remove_prefix(std::min(text.find(']') + 1, text.size()));
            names_.emplace(entry.stringOf("Key"), text.substr(0, text.find('[')));
        }
    }
    std::string Of(std::string_view key) const {
        const auto it = names_.find(std::string(key));
        return it == names_.end() || it->second.empty() ? std::string(key) : it->second;
    }

private:
    std::unordered_map<std::string, std::string> names_;
};

/// The item types, each with those it is one of.
class Types {
public:
    explicit Types(const Table& table) : table_(table) {
        for (usize r = 0; r < table.Rows(); ++r)
            rows_.emplace(table.Text(r, "Code"), r);
    }
    /// @p type and what it is one of, nearest first.
    std::vector<usize> Of(std::string_view type) const {
        std::vector<usize> out;
        std::vector<std::string_view> todo{type};
        for (usize i = 0; i < todo.size(); ++i) {
            const auto it = rows_.find(todo[i]);
            if (it == rows_.end() || std::find(out.begin(), out.end(), it->second) != out.end())
                continue;
            out.push_back(it->second);
            todo.push_back(table_.Text(it->second, "Equiv1"));
            todo.push_back(table_.Text(it->second, "Equiv2"));
        }
        return out;
    }
    bool Is(std::string_view type, std::string_view ancestor) const {
        const std::vector<usize> all = Of(type);
        return std::any_of(all.begin(), all.end(),
                           [&](usize r) { return table_.Text(r, "Code") == ancestor; });
    }
    /// The first that says anything in @p column.
    std::string_view First(std::string_view type, std::string_view column) const {
        for (const usize r : Of(type))
            if (const std::string_view text = table_.Text(r, column); !text.empty())
                return text;
        return {};
    }

private:
    const Table& table_;
    std::unordered_map<std::string_view, usize> rows_;
};

/// What of an item is seen: its model, or an armour's weights, and its colour.
auto LookKey(const Catalog::Item& item) {
    const bool coloured = item.colour >= 0 && d2r::takesItemColour(item.material);
    return std::tuple(item.sort, item.sort == Catalog::Sort::Armour ? std::string_view{} : std::string_view(item.asset),
                      item.weights, coloured ? item.material : 0, coloured ? item.colour : -1);
}

} // namespace

// ---- Reading ---------------------------------------------------------------------

std::shared_ptr<const Catalog> Catalog::Make(const ReadFn& read, std::string_view locale) {
    auto out = std::make_shared<Catalog>();
    if (!read)
        return out;
    const Table typeTable(read, "itemtypes");
    const Types types(typeTable);
    const Names names(read, "data/local/lng/strings/item-names.json", locale);
    const Names words(read, "data/local/lng/strings/ui.json", locale);
    for (usize c = 0; c < kClasses; ++c)
        out->classes_[c] = words.Of(kClassNames[c]);
    if (const auto bytes = read("data/hd/global/palette/itemtransforms.json"))
        if (auto parsed = d2r::Parser().parseItemTransforms(*bytes))
            out->colours_ = std::make_shared<const d2r::ItemTransforms>(std::move(*parsed));

    // What anything is made of: the armour and weapon tables' rows.
    const json::Value assets = ReadJson(read, "data/hd/items/items.json");
    const auto assetOf = ByMember(assets);
    struct Upgrades {
        std::string_view uber, ultra;
    };
    std::vector<Upgrades> upgrades;
    const auto add = [&](Item item) {
        out->byKey_.emplace(Lower(item.key), static_cast<u32>(out->items_.size()));
        out->items_.push_back(std::move(item));
    };
    const auto addPlain = [&](const Table& table, bool weapon) {
        for (usize r = 0; r < table.Rows(); ++r) {
            const std::string code(table.Text(r, "code"));
            const std::string_view type = table.Text(r, "type");
            const std::string_view place = types.First(type, "BodyLoc1");
            const auto asset = assetOf.find(code);
            const bool held = place == "rarm";
            if (code.empty() || asset == assetOf.end() || !(held || place == "head" || place == "tors") ||
                types.Is(type, "tpot"))
                continue;
            Item item;
            item.key = code;
            item.name = names.Of(table.Text(r, "namestr"));
            item.asset = std::string(weapon ? "weapon/" : "armor/") + asset->second->stringOf("asset");
            item.plain = static_cast<u32>(out->items_.size());
            item.sort = place == "head" ? Sort::Helm : place == "tors" ? Sort::Armour : weapon ? Sort::Weapon : Sort::Shield;
            if (const i32 cls = ClassOf(types.First(type, "Class")); cls >= 0)
                item.classes = 1u << cls;
            item.material = table.Number(r, "Transform");
            item.iconMaterial = table.Number(r, "InvTrans");
            if (item.sort == Sort::Armour) {
                constexpr std::array<const char*, 6> kColumns = {"Torso", "Legs", "rArm", "lArm", "rSPad", "lSPad"};
                for (usize p = 0; p < kColumns.size(); ++p)
                    item.weights[p] = static_cast<u8>(std::clamp(table.Number(r, kColumns[p]), 0, 2));
            }
            item.grimoire = types.Is(type, "grim");
            if (weapon) {
                item.stance = table.Text(r, "wclass");
                item.stanceBoth = table.Text(r, "2handedwclass");
                item.twoHanded = table.Number(r, "2handed") != 0;
                item.eitherHand = table.Number(r, "1or2handed") != 0;
                item.bow = table.Number(r, "component") == kLeftComponent;
                item.melee = types.Is(type, "mele");
                item.claw = types.Is(type, "h2h");
            }
            upgrades.push_back({table.Text(r, "ubercode"), table.Text(r, "ultracode")});
            add(std::move(item));
        }
    };
    const Table armour(read, "armor"), weapons(read, "weapons");
    addPlain(armour, false);
    addPlain(weapons, true);

    // The uniques and the sets' items: a plain one with a name, a colour and
    // often a model of its own.
    const auto& codes = d2r::itemColourCodes();
    const auto colourOf = [&](std::string_view code) {
        const auto at = std::find(codes.begin(), codes.end(), code);
        return at == codes.end() ? -1 : static_cast<i32>(at - codes.begin());
    };
    const auto addNamed = [&](const Table& table, Kind kind, const char* list, const char* base) {
        const json::Value own = ReadJson(read, list);
        const auto ownOf = ByMember(own);
        for (usize r = 0; r < table.Rows(); ++r) {
            const auto plain = out->byKey_.find(std::string(table.Text(r, base)));
            // One that never drops shares its name with the one that does.
            if (plain == out->byKey_.end() || table.Text(r, "spawnable") == "0")
                continue;
            Item item = out->items_[plain->second];
            item.key = table.Text(r, "index");
            item.name = names.Of(item.key);
            item.kind = kind;
            item.colour = colourOf(table.Text(r, "chrtransform"));
            item.iconColour = colourOf(table.Text(r, "invtransform"));
            if (const auto it = ownOf.find(AssetKey(item.key)); it != ownOf.end()) {
                const Upgrades& up = upgrades[plain->second];
                const std::string& code = out->items_[plain->second].key;
                const std::string& asset =
                    it->second->stringOf(code == up.ultra ? "ultra" : code == up.uber ? "uber" : "normal");
                if (!asset.empty())
                    item.asset = item.asset.substr(0, item.asset.find('/') + 1) + asset;
            }
            if (kind == Kind::Set)
                for (usize s = 0; s < out->sets_.size(); ++s)
                    if (out->sets_[s].key == table.Text(r, "set")) {
                        item.set = static_cast<i32>(s);
                        out->sets_[s].items.push_back(static_cast<u32>(out->items_.size()));
                    }
            add(std::move(item));
        }
    };
    const Table uniques(read, "uniqueitems"), sets(read, "sets"), setItems(read, "setitems");
    for (usize r = 0; r < sets.Rows(); ++r)
        if (const std::string_view name = sets.Text(r, "name"); !name.empty())
            out->sets_.push_back({std::string(sets.Text(r, "index")), names.Of(name), ClassOf(sets.Text(r, "UIClass")), {}});
    addNamed(uniques, Kind::Unique, "data/hd/items/uniques.json", "code");
    addNamed(setItems, Kind::Set, "data/hd/items/sets.json", "item");
    return out;
}

// ---- Asking ----------------------------------------------------------------------

const Catalog::Item* Catalog::Find(std::string_view keyOrName) const {
    if (keyOrName.empty())
        return nullptr;
    if (const auto it = byKey_.find(Lower(keyOrName)); it != byKey_.end())
        return &items_[it->second];
    const std::u32string name = Folded(keyOrName);
    const auto it = std::find_if(items_.begin(), items_.end(), [&](const Item& i) { return Folded(i.name) == name; });
    return it == items_.end() ? nullptr : &*it;
}

bool Catalog::CanGo(const Item& item, i32 cls, D2rPlace place) {
    if ((item.classes >> static_cast<u32>(cls) & 1u) == 0)
        return false;
    switch (place) {
    case D2rPlace::Head:
        return item.sort == Sort::Helm;
    case D2rPlace::Body:
        return item.sort == Sort::Armour;
    case D2rPlace::Right:
        return item.sort == Sort::Weapon;
    case D2rPlace::Left:
        return item.sort == Sort::Shield ||
               (item.sort == Sort::Weapon &&
                (cls == kBarbarian ? !item.twoHanded || item.eitherHand : cls == kAssassin && item.claw));
    }
    return false;
}

bool Catalog::SameLook(const Item& a, const Item& b) {
    return LookKey(a) == LookKey(b);
}

std::vector<Catalog::Look> Catalog::Looks(i32 cls, D2rPlace place) const {
    std::vector<Look> out;
    for (u32 i = 0; i < items_.size(); ++i) {
        if (!CanGo(items_[i], cls, place))
            continue;
        // A few hundred at most.
        const auto same = std::find_if(out.begin(), out.end(),
                                       [&](const Look& l) { return SameLook(items_[l.item], items_[i]); });
        if (same == out.end())
            out.push_back({i, {}});
        else
            same->also.push_back(i);
    }
    return out;
}

i32 Catalog::LookOf(const std::vector<Look>& looks, const Item& item) const {
    const auto at =
        std::find_if(looks.begin(), looks.end(), [&](const Look& l) { return SameLook(items_[l.item], item); });
    return at == looks.end() ? -1 : static_cast<i32>(at - looks.begin());
}

bool Catalog::SetFor(const Set& set, i32 cls) const {
    return (set.cls < 0 || set.cls == cls) && std::any_of(set.items.begin(), set.items.end(), [&](u32 i) {
               return (items_[i].classes >> static_cast<u32>(cls) & 1u) != 0;
           });
}

// ---- Icons -----------------------------------------------------------------------

namespace {
/// Apart from the other games' handles, which are hashes and record numbers:
/// this, then a byte for the colour (0 for the item's own), then the item.
constexpr u32 kIconBase = 0xD2000000u;
constexpr u32 kIconItems = 0x10000u;
} // namespace

u32 Catalog::IconOf(const Item& item, i32 colour) const {
    const u32 i = IndexOf(item);
    return i < kIconItems ? kIconBase + static_cast<u32>(colour + 1) * kIconItems + i : 0;
}

Catalog::Icon Catalog::OfIcon(u32 handle) const {
    const u32 of = handle - kIconBase, i = of % kIconItems, colour = of / kIconItems;
    if (handle < kIconBase || i >= items_.size() || colour > kColours)
        return {};
    return {&items_[i], colour == 0 ? items_[i].iconColour : static_cast<i32>(colour) - 1};
}

} // namespace whiteout::flakes
