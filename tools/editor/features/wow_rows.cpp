#include "features/wow_rows.h"

#include "io/wow/character_appearance.h"
#include "localization.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wow = io::wow;
using Catalog = WowWardrobeCatalog;
using Wearer = Catalog::Wearer;
using Cell = Wardrobe::Cell;

/// Armour subclasses: cloth, leather, mail, plate. A shield's is above a
/// weapon's in a hand's kinds.
constexpr i32 kCloth = 1, kPlate = 4;
constexpr u8 kArmourKinds = 32;

bool TakesArmourKind(i32 place) {
    // What is of no kind, or cloth whoever wears it.
    return !IsWowHand(place) && place != static_cast<i32>(wow::WornSlot::Shirt) &&
           place != static_cast<i32>(wow::WornSlot::Back) && place != static_cast<i32>(wow::WornSlot::Tabard);
}

i32 OwnArmour(const Catalog& catalog, const WowWardrobeState& state) {
    const wow::RosterClass* cls = catalog.Roster().Class(state.worn.classId);
    return cls && cls->armour != 0 ? cls->armour : -1;
}

usize Hand(i32 place) {
    return place == kWowMainHand ? 0 : 1;
}

/// The categories of the face and the hair, whichever race's.
bool IsHead(u32 group) {
    constexpr std::array<u32, 14> kHead = {2, 3, 4, 13, 14, 15, 16, 17, 18, 19, 20, 31, 32, 34};
    return std::find(kHead.begin(), kHead.end(), group) != kHead.end();
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
    return s;
}

} // namespace

const std::array<const char*, Catalog::kKinds> kWowKindKeys = {
    "wow_wardrobe.kind.other",      "wow_wardrobe.kind.boss",       "wow_wardrobe.kind.quest",
    "wow_wardrobe.kind.vendor",     "wow_wardrobe.kind.world_drop", "wow_wardrobe.kind.achievement",
    "wow_wardrobe.kind.profession", "wow_wardrobe.kind.trading_post", "wow_wardrobe.kind.not_collected",
    "wow_wardrobe.kind.common",     "wow_wardrobe.kind.uncommon",   "wow_wardrobe.kind.rare",
    "wow_wardrobe.kind.epic",       "wow_wardrobe.kind.legendary",  "wow_wardrobe.kind.artifact",
    "wow_wardrobe.kind.heirloom",   "wow_wardrobe.kind.placeholder"};

const std::array<const char*, kWowPlaces> kWowPlaceKeys = {
    "wow_wardrobe.head", "wardrobe.shoulders", "wow_wardrobe.shirt", "wardrobe.chest",
    "wow_wardrobe.waist", "wardrobe.legs", "wow_wardrobe.feet", "wow_wardrobe.wrist",
    "wow_wardrobe.hands", "wow_wardrobe.back", "wow_wardrobe.tabard", "wardrobe.main_hand",
    "wardrobe.off_hand", "wow_wardrobe.left_shoulder"};

// ---- Looks -----------------------------------------------------------------------

Cell WowCellOf(const Catalog& catalog, const Wearer& wearer) {
    const wow::CatalogueItem& item = catalog.All().Item(wearer);
    Cell c;
    c.id = static_cast<i32>(wearer.id);
    c.word = std::to_string(wearer.id);
    c.name = std::string(catalog.NameOf(wearer));
    c.icon = catalog.LookOf(wearer).icon;
    c.quality = 10 + item.quality;
    c.kind = static_cast<u8>(Catalog::SourceOf(wearer));
    return c;
}

void WowTell(const Catalog& catalog, Cell& cell) {
    const Wearer* w = cell.id > 0 ? catalog.All().Wearer(static_cast<u32>(cell.id)) : nullptr;
    if (!w)
        return;
    const wow::CatalogueItem& item = catalog.All().Item(*w);
    cell.file = catalog.FileOf(*w);
    cell.note = catalog.VersionOf(*w);
    if (const std::vector<u32> sets = catalog.SetsWith(*w); !sets.empty())
        cell.set = catalog.All().sets[sets.front()].name;
    const std::string kind(catalog.All().Subclass(item.kind, Catalog::SubclassOf(catalog.All(), *w)));
    const std::string number = std::to_string(item.id);
    cell.facts.clear();
    cell.facts.push_back(kind.empty() ? i18n::Formatted("wow_wardrobe.item.number", number)
                                      : i18n::Formatted("wow_wardrobe.item", kind, number));
    if (std::string drop = catalog.DropOf(*w); !drop.empty())
        cell.facts.push_back(std::move(drop));
    cell.also.clear();
    for (const Wearer& other : catalog.All().Wearers(catalog.LookOf(*w))) {
        std::string name(catalog.NameOf(other));
        if (!name.empty() && name != cell.name && std::find(cell.also.begin(), cell.also.end(), name) == cell.also.end())
            cell.also.push_back(std::move(name));
    }
}

Cell WowVersionCell(const Catalog& catalog, const Wearer& wearer, usize number) {
    Cell c = WowCellOf(catalog, wearer);
    // By which version it is; its own name is in what is told of it.
    if (std::string version = catalog.VersionOf(wearer); !version.empty())
        c.name = std::move(version);
    else
        c.name = std::to_string(number);
    c.icon = catalog.PaletteOf(wearer);
    return c;
}

Cell WowEnchantCell(const wow::EnchantLook& enchant) {
    Cell c;
    c.id = static_cast<i32>(enchant.enchantment);
    c.word = std::to_string(enchant.enchantment);
    c.name = enchant.name;
    c.icon = enchant.icon;
    return c;
}

// ---- The menus over a list ---------------------------------------------------------

std::vector<Wardrobe::Filter> WowFilters(const Catalog& catalog, const WowWardrobeState& state, i32 place,
                                         std::span<const u8> weapons) {
    std::vector<Wardrobe::Filter> out;
    const Catalog::Items& items = catalog.All();
    if (place != Wardrobe::kSets && IsWowHand(place)) {
        Wardrobe::Filter f{.id = kWowFilterKind, .tip = "wow_wardrobe.filter.weapon.tip"};
        f.names.push_back(i18n::tr("wow_wardrobe.filter.weapon.all"));
        for (const u8 k : weapons) {
            f.names.emplace_back(items.Subclass(k < kArmourKinds ? wow::kItemWeapon : wow::kItemArmour, k % kArmourKinds));
            if (k == state.weapon[Hand(place)])
                f.now = static_cast<i32>(f.names.size()) - 1;
        }
        out.push_back(std::move(f));
    } else if (place != Wardrobe::kSets && TakesArmourKind(place)) {
        Wardrobe::Filter f{.id = kWowFilterKind, .tip = "wow_wardrobe.filter.armour.tip"};
        f.names.push_back(i18n::tr("wow_wardrobe.filter.armour.all"));
        for (i32 k = kCloth; k <= kPlate; ++k)
            f.names.emplace_back(items.Subclass(wow::kItemArmour, static_cast<u8>(k)));
        f.now = std::max(state.armour == WowWardrobeState::kOwnArmour ? OwnArmour(catalog, state) : state.armour, 0);
        out.push_back(std::move(f));
    }

    const wow::RosterClass* cls = catalog.Roster().Class(state.worn.classId);
    Wardrobe::Filter who{.id = kWowFilterClass, .tip = "wow_wardrobe.filter.class.tip"};
    who.names = {cls ? cls->name : std::string(), i18n::tr("wow_wardrobe.filter.class.all")};
    who.now = state.everyClass ? 1 : 0;
    out.push_back(std::move(who));

    Wardrobe::Filter when{.id = kWowFilterExpansion, .tip = "wow_wardrobe.filter.expansion.tip"};
    when.names.push_back(i18n::tr("wow_wardrobe.filter.expansion.all"));
    // The newest first, as the lists are.
    for (i32 e = catalog.Expansions() - 1; e >= 0; --e)
        when.names.push_back(catalog.ExpansionName(e));
    when.now = state.expansion < 0 ? 0 : catalog.Expansions() - state.expansion;
    out.push_back(std::move(when));

    if (place == Wardrobe::kSets) {
        Wardrobe::Filter small{.id = kWowFilterSmall, .tip = "wow_wardrobe.filter.small.tip"};
        small.names = {i18n::tr("wow_wardrobe.filter.small.no"), i18n::tr("wow_wardrobe.filter.small.yes")};
        small.now = state.smallSets ? 1 : 0;
        out.push_back(std::move(small));
    }
    return out;
}

void WowSetFilter(const Catalog& catalog, WowWardrobeState& state, i32 place, std::span<const u8> weapons, i32 filter,
                  i32 value) {
    switch (filter) {
    case kWowFilterKind:
        if (IsWowHand(place))
            state.weapon[Hand(place)] =
                value > 0 && static_cast<usize>(value) <= weapons.size() ? weapons[static_cast<usize>(value) - 1] : -1;
        else
            // The class's own goes on being that when the class changes.
            state.armour = value <= 0                             ? -1
                           : value == OwnArmour(catalog, state) ? WowWardrobeState::kOwnArmour
                                                                  : std::min(value, kPlate);
        break;
    case kWowFilterClass:
        state.everyClass = value != 0;
        break;
    case kWowFilterExpansion:
        state.expansion = value <= 0 ? -1 : std::max(catalog.Expansions() - value, 0);
        break;
    case kWowFilterSmall:
        state.smallSets = value != 0;
        break;
    default:
        break;
    }
}

Catalog::Query WowQueryOf(const Catalog& catalog, const WowWardrobeState& state, i32 place) {
    Catalog::Query q;
    q.place = place;
    q.classId = state.worn.classId;
    q.everyClass = state.everyClass;
    q.expansion = state.expansion;
    if (IsWowHand(place))
        q.subclass = state.weapon[Hand(place)];
    else if (TakesArmourKind(place))
        q.subclass = state.armour == WowWardrobeState::kOwnArmour ? OwnArmour(catalog, state) : state.armour;
    return q;
}

// ---- Sets --------------------------------------------------------------------------

std::vector<Wardrobe::SetEntry> WowSetEntries(const Catalog& catalog, const WowWardrobeState& state,
                                              std::string_view search) {
    std::vector<Wardrobe::SetEntry> out;
    const u32 classId = state.everyClass ? 0 : state.worn.classId;
    for (const Catalog::Set* set : catalog.Sets(classId, state.expansion, state.smallSets, search)) {
        Wardrobe::SetEntry entry;
        entry.heading = catalog.ExpansionName(set->expansion);
        entry.place = std::string(set->place);
        for (const u32 v : set->versions) {
            const wow::ItemSet& version = catalog.All().sets[v];
            // A version of another class's is a set of that class's.
            if (classId != 0 && version.classMask != 0 &&
                (static_cast<u32>(version.classMask) >> (classId - 1) & 1u) == 0)
                continue;
            const auto pieces = catalog.Pieces(version);
            const auto any = std::find_if(pieces.begin(), pieces.end(), [](u32 p) { return p != 0; });
            const u32 shown = pieces[static_cast<usize>(wow::WornSlot::Chest)] != 0
                                  ? pieces[static_cast<usize>(wow::WornSlot::Chest)]
                              : any != pieces.end() ? *any
                                                    : 0;
            const Wearer* w = shown != 0 ? catalog.All().Wearer(shown) : nullptr;
            Cell c;
            c.id = static_cast<i32>(version.id);
            c.word = std::to_string(version.id);
            c.set = version.name;
            c.name = catalog.SetVersionOf(version);
            if (c.name.empty())
                c.name = std::to_string(entry.versions.size() + 1);
            c.icon = w ? catalog.PaletteOf(*w) : 0;
            if (entry.versions.empty()) {
                entry.id = c.id;
                entry.name = version.name;
                entry.icon = w ? catalog.LookOf(*w).icon : 0;
            }
            entry.versions.push_back(std::move(c));
        }
        if (!entry.versions.empty())
            out.push_back(std::move(entry));
    }
    return out;
}

const wow::ItemSet* WowSetById(const Catalog& catalog, u32 id) {
    const std::vector<wow::ItemSet>& sets = catalog.All().sets;
    const auto it = std::find_if(sets.begin(), sets.end(), [&](const wow::ItemSet& s) { return s.id == id; });
    return it != sets.end() ? &*it : nullptr;
}

std::string WowSetName(const Catalog& catalog, const wow::ItemSet& set) {
    const std::string version = catalog.SetVersionOf(set);
    return version.empty() ? set.name : set.name + " (" + version + ")";
}

std::vector<Wardrobe::SetPiece> WowSetPieces(const Catalog& catalog, const wow::ItemSet& set, const WowWorn& worn) {
    std::vector<Wardrobe::SetPiece> out;
    const auto pieces = catalog.Pieces(set);
    for (const i32 place : kWowSlotOrder) {
        const u32 piece = pieces[static_cast<usize>(place)];
        const Wearer* w = piece != 0 ? catalog.All().Wearer(piece) : nullptr;
        if (!w)
            continue;
        const u32 id = worn.items[static_cast<usize>(place)];
        const Wearer* has = id != 0 ? catalog.All().Wearer(id) : nullptr;
        out.push_back({place, kWowPlaceKeys[static_cast<usize>(place)], WowCellOf(catalog, *w),
                       has && has->appearance == w->appearance});
    }
    return out;
}

const wow::ItemSet* WowSetAt(const Catalog& catalog, const WowWorn& worn, i32 place) {
    const u32 id = worn.items[static_cast<usize>(place)];
    const Wearer* w = id != 0 ? catalog.All().Wearer(id) : nullptr;
    const wow::ItemSet* best = nullptr;
    i32 most = -1;
    for (const u32 s : w ? catalog.SetsWith(*w) : std::vector<u32>{}) {
        const wow::ItemSet& set = catalog.All().sets[s];
        const std::vector<Wardrobe::SetPiece> pieces = WowSetPieces(catalog, set, worn);
        const i32 on = static_cast<i32>(std::count_if(pieces.begin(), pieces.end(), [](const auto& p) { return p.worn; }));
        // Of two that share the look, the one with this very item.
        const bool same = std::find(set.pieces.begin(), set.pieces.end(), id) != set.pieces.end();
        if (const i32 weight = on * 2 + (same ? 1 : 0); weight > most) {
            most = weight;
            best = &set;
        }
    }
    return best;
}

// ---- Bodies ------------------------------------------------------------------------

WowBodyOf WowRaceOfBody(const wow::CharacterRoster& roster, const wow::ChrCustomizationTable& tables,
                        const wow::ChrModelInfo& body) {
    for (const bool second : {false, true})
        for (const wow::RosterRace& race : roster.races) {
            const u32 id = second ? race.otherForm : race.id;
            if (!race.playable || id == 0)
                continue;
            for (const u32 sex : {0u, 1u})
                if (const wow::ChrModelInfo* model = tables.ModelForRace(id, sex); model && model->id == body.id)
                    return {&race, second};
        }
    return {};
}

const wow::ChrModelInfo* WowBodyFor(const wow::CharacterRoster& roster, const wow::ChrCustomizationTable& tables,
                                    u32 race, u32 sex, bool second) {
    const wow::RosterRace* of = roster.Race(race);
    const u32 id = of && second && of->otherForm != 0 ? of->otherForm : race;
    const wow::ChrModelInfo* model = tables.ModelForRace(id, sex);
    return model ? model : tables.ModelForRace(id, sex ^ 1u);
}

std::vector<WowWardrobe::RaceRow> WowRaces(const Catalog& catalog, const wow::ChrCustomizationTable& tables, u32 sex) {
    std::vector<WowWardrobe::RaceRow> out;
    std::map<u32, usize> rows; // By model: a race of both sides is two in the tables.
    for (const wow::RosterRace& race : catalog.Roster().races) {
        const wow::ChrModelInfo* body = race.playable ? tables.ModelForRace(race.id, 0) : nullptr;
        if (!body || body->modelFileId == 0)
            continue;
        const auto [at, fresh] = rows.emplace(body->id, out.size());
        if (!fresh) {
            if (out[at->second].side != race.side)
                out[at->second].side = 2;
            continue;
        }
        out.push_back({static_cast<i32>(race.id), race.name,
                       catalog.PieceHandle(catalog.Roster().Portrait(race, sex)), race.side});
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.side != b.side ? a.side < b.side : a.name < b.name;
    });
    return out;
}

WowWardrobe::FormRow WowOtherForm(const Catalog& catalog, const wow::RosterRace& race, u32 sex) {
    WowWardrobe::FormRow row;
    const wow::RosterRace* other = catalog.Roster().Race(race.otherForm);
    if (!other)
        return row;
    const bool named = other->file != race.file;
    row.word = named ? Lower(other->file) : "visage";
    row.name = other->name;
    // A Worgen's is a Human to a player, whatever the tables have for it.
    for (const wow::RosterRace& r : catalog.Roster().races)
        if (named && r.playable && r.file == other->file)
            row.name = r.name;
    row.icon = catalog.PieceHandle(catalog.Roster().Portrait(named ? *other : race, sex));
    return row;
}

std::vector<WowWardrobe::FormRow> WowForms(const Catalog& catalog, const wow::ChrCustomizationTable& tables,
                                           const wow::RosterRace& race, u32 sex, u32 classId) {
    std::vector<WowWardrobe::FormRow> out;
    out.push_back({{}, race.name, catalog.PieceHandle(catalog.Roster().Portrait(race, sex))});
    if (race.otherForm != 0 && WowBodyFor(catalog.Roster(), tables, race.id, 0, true))
        out.push_back(WowOtherForm(catalog, race, sex));
    std::vector<const wow::RosterGroup*> animals;
    for (const wow::RosterGroup& group : catalog.Roster().groups)
        if (classId == kWowDruid && !WowFormWord(group.form).empty() && tables.ModelForForm(group.form))
            animals.push_back(&group);
    std::stable_sort(animals.begin(), animals.end(),
                     [](const wow::RosterGroup* a, const wow::RosterGroup* b) { return a->order < b->order; });
    for (const wow::RosterGroup* group : animals)
        out.push_back({WowFormWord(group->form), group->name, catalog.PieceHandle(group->icon)});
    if (out.size() < 2)
        out.clear();
    return out;
}

namespace {

/// @p option as the panel has it, with the choices of @p classId.
WowWardrobe::BodyOption RowOf(const wow::CustomizationOption& option, std::span<const u32> shown, u32 classId) {
    WowWardrobe::BodyOption row;
    row.id = option.id;
    row.name = std::string(WowPlainName(option.name));
    row.group = option.categoryId;
    row.now = -1;
    for (const wow::CustomizationChoice& choice : option.choices) {
        if (!choice.requirement.Allows(classId))
            continue;
        Cell c;
        c.id = static_cast<i32>(choice.id);
        c.name = choice.name;
        for (const u32 argb : choice.swatch)
            if (argb != 0)
                c.swatch[c.swatches++] = {static_cast<u8>(argb >> 16), static_cast<u8>(argb >> 8),
                                          static_cast<u8>(argb), 255};
        if (std::find(shown.begin(), shown.end(), choice.id) != shown.end())
            row.now = static_cast<i32>(row.choices.size());
        row.choices.push_back(std::move(c));
    }
    row.toggle = option.toggle && row.choices.size() == 2;
    return row;
}

} // namespace

std::vector<WowWardrobe::BodyOption> WowBodyOptions(const wow::CharacterRoster& roster, const wow::ChrModelInfo& body,
                                                    const WowWorn& worn) {
    struct Sorted {
        i32 group;
        u32 order;
        WowWardrobe::BodyOption option;
    };
    std::vector<Sorted> found;
    const std::vector<u32> shown = wow::ShownChoices(body, worn.choices, worn.classId);
    for (const wow::CustomizationOption& option : body.options) {
        const wow::RosterGroup* group = roster.Group(option.categoryId);
        // An animal's own are there while it is one.
        if (group && group->form != 0)
            continue;
        WowWardrobe::BodyOption row = RowOf(option, shown, worn.classId);
        if (row.choices.size() < 2)
            continue;
        found.push_back({group ? group->order : 0x7FFFFFFF, option.orderIndex, std::move(row)});
    }
    std::stable_sort(found.begin(), found.end(), [](const Sorted& a, const Sorted& b) {
        return std::tuple(a.group, a.option.group, a.order) < std::tuple(b.group, b.option.group, b.order);
    });
    std::vector<WowWardrobe::BodyOption> out;
    for (Sorted& s : found)
        out.push_back(std::move(s.option));
    return out;
}

std::vector<WowWardrobe::BodyOption> WowFormOptions(const wow::CharacterRoster& roster, const wow::ChrModelInfo& animal,
                                                    u32 form, const WowWorn& worn, i32 raceBit) {
    std::vector<WowWardrobe::BodyOption> out;
    const auto group = std::find_if(roster.groups.begin(), roster.groups.end(),
                                    [&](const wow::RosterGroup& g) { return g.form == form; });
    const std::vector<u32> shown = wow::ShownChoices(animal, worn.choices, worn.classId, raceBit);
    for (const wow::CustomizationOption& option : animal.options) {
        // What goes with another look does nothing on this one.
        if (option.settled || !option.requirement.Fits(shown))
            continue;
        WowWardrobe::BodyOption row = RowOf(option, shown, worn.classId);
        // The tables scatter one animal over groups of the body's.
        row.group = group != roster.groups.end() ? group->id : 0;
        if (out.empty()) {
            // The looks: each race has its "White", and its own come first.
            const auto requirementOf = [&](const Cell& c) -> const wow::ChoiceRequirement& {
                return std::find_if(option.choices.begin(), option.choices.end(), [&](const auto& choice) {
                           return choice.id == static_cast<u32>(c.id);
                       })->requirement;
            };
            const i32 now = row.now >= 0 ? row.choices[static_cast<usize>(row.now)].id : -1;
            std::stable_partition(row.choices.begin(), row.choices.end(), [&](const Cell& c) {
                return requirementOf(c).AllowsRace(raceBit);
            });
            std::map<std::string, usize> named;
            for (const Cell& c : row.choices)
                ++named[c.name];
            for (Cell& c : row.choices) {
                c.swatches = 0; // By name: half of them have no colour.
                if (named[c.name] < 2)
                    continue;
                const wow::ChoiceRequirement& r = requirementOf(c);
                const auto of = std::find_if(roster.races.begin(), roster.races.end(), [&](const wow::RosterRace& race) {
                    return race.bit >= 0 && r.raceMask != 0 && r.AllowsRace(race.bit);
                });
                if (of != roster.races.end())
                    c.name = i18n::Formatted("wow_wardrobe.look_of", c.name, of->name);
            }
            for (usize i = 0; i < row.choices.size(); ++i)
                if (row.choices[i].id == now)
                    row.now = static_cast<i32>(i);
        }
        if (row.choices.size() > 1)
            out.push_back(std::move(row));
    }
    return out;
}

std::vector<WowWardrobe::Group> WowGroups(const Catalog& catalog, std::span<const WowWardrobe::BodyOption> options) {
    std::vector<WowWardrobe::Group> out;
    for (const WowWardrobe::BodyOption& option : options) {
        if (!out.empty() && out.back().id == option.group)
            continue;
        const wow::RosterGroup* group = catalog.Roster().Group(option.group);
        if (!group)
            continue;
        out.push_back({group->id, std::string(WowPlainName(group->name)), catalog.PieceHandle(group->icon),
                       catalog.PieceHandle(group->iconChosen), IsHead(group->id)});
    }
    return out;
}

WowWorn WowCarriedOver(const WowWorn& worn, const wow::ChrModelInfo& from, const wow::ChrModelInfo& to) {
    WowWorn out = worn;
    for (const wow::CustomizationOption& option : from.options)
        WowChoose(out, from, option, 0);
    for (const wow::CustomizationOption& option : to.options) {
        const auto was = std::find_if(from.options.begin(), from.options.end(), [&](const auto& o) {
            return WowPlainName(o.name) == WowPlainName(option.name);
        });
        const wow::CustomizationChoice* made = was != from.options.end() ? WowMadeOf(worn, *was) : nullptr;
        if (!made)
            continue;
        const auto place = static_cast<usize>(made - was->choices.data());
        const auto named = std::find_if(option.choices.begin(), option.choices.end(), [&](const auto& c) {
            return !c.name.empty() && c.name == made->name;
        });
        const wow::CustomizationChoice* now = named != option.choices.end()   ? &*named
                                              : place < option.choices.size() ? &option.choices[place]
                                                                              : nullptr;
        if (now && now->requirement.Allows(worn.classId))
            WowChoose(out, to, option, now->id);
    }
    return out;
}

void WowDropBarred(WowWorn& worn, const wow::ChrModelInfo& body) {
    std::erase_if(worn.choices, [&](u32 made) {
        for (const wow::CustomizationOption& option : body.options)
            for (const wow::CustomizationChoice& choice : option.choices)
                if (choice.id == made)
                    return !choice.requirement.Allows(worn.classId);
        return false;
    });
}

} // namespace whiteout::flakes
