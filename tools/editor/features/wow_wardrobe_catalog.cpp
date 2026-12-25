#include "features/wow_wardrobe_catalog.h"

#include "features/wardrobe_text.h"
#include "io/progress.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <map>
#include <tuple>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wow = io::wow;
using Catalog = WowWardrobeCatalog;

/// ItemAppearance.DisplayType past the body's.
enum : u8 { kTypeWeapon = 11, kTypeRanged = 12, kTypeShield = 13, kTypeOffHand = 15 };
/// Item.InventoryType of what is held.
enum : u8 { kInvOneHand = 13, kInvTwoHand = 17, kInvMainHand = 21, kInvOffHand = 22 };
constexpr u32 kWarrior = 1;
/// Weapon subclasses a rule names.
enum : u8 { kAxe2H = 1, kMace2H = 5, kSword2H = 8, kWand = 19 };

/// What makes two looks the same shape: icon, models and geosets, and the look
/// itself where nothing is known of it.
using ShapeKey = std::tuple<u32, std::array<u32, 2>, std::array<i16, 6>, u32>;

bool ForClass(i32 classMask, u32 classId) {
    return classMask == -1 || classMask == 0 || classId == 0 ||
           (static_cast<u32>(classMask) >> (classId - 1) & 1u) != 0;
}

/// The places whose armour comes in cloth, leather, mail and plate.
bool HasArmourKinds(i32 place) {
    switch (static_cast<wow::WornSlot>(place == kWowLeftShoulder ? 1 : place)) {
    case wow::WornSlot::Shirt:
    case wow::WornSlot::Back:
    case wow::WornSlot::Tabard:
    case wow::WornSlot::MainHand:
    case wow::WornSlot::OffHand:
        return false;
    default:
        return true;
    }
}

/// A bit per DisplayType that goes there.
constexpr u32 TypesOf(i32 place) {
    if (place == kWowMainHand)
        return 1u << kTypeWeapon | 1u << kTypeRanged;
    if (place == kWowOffHand)
        return 1u << kTypeWeapon | 1u << kTypeShield | 1u << kTypeOffHand;
    return 1u << (place == kWowLeftShoulder ? 1 : place);
}

bool Contains(std::string_view text, const std::u32string& folded) {
    return Folded(text).find(folded) != std::u32string::npos;
}

/// @p name without what an outfit's words part on.
std::u32string Spoken(std::string_view name) {
    std::u32string out = Folded(name);
    std::erase_if(out, [](char32_t c) { return c == U',' || c == U':'; });
    return out;
}

std::string Stem(std::string path) {
    path.erase(0, path.find_last_of("\\/:") + 1);
    if (const usize dot = path.rfind('.'); dot != std::string::npos)
        path.resize(dot);
    return path;
}

} // namespace

std::shared_ptr<const Catalog> Catalog::Read(io::IContentProvider& provider, io::ProgressMonitor* progress) {
    io::ProgressMonitor inert;
    io::ProgressMonitor& m = progress ? *progress : inert;
    m.Begin("Wardrobe", 100);
    auto made = std::make_shared<Catalog>();
    {
        io::ProgressMonitor step = m.Split(55);
        if (!made->items_.Load(provider, &step))
            return nullptr;
    }
    {
        io::ProgressMonitor step = m.Split(35);
        auto equipment = std::make_shared<wow::EquipmentTables>();
        if (!equipment->Load(provider, &step))
            return nullptr;
        made->equipment_ = std::move(equipment);
    }
    if (!made->roster_.Load(provider))
        return nullptr;
    // What the files are called, where a listfile says: a search finds them.
    const std::vector<wow::ItemLook>& looks = made->items_.looks;
    made->files_.resize(looks.size());
    for (usize l = 0; l < looks.size(); ++l) {
        const wow::ItemDisplay* d = made->equipment_->Display(looks[l].display);
        if (!d)
            continue;
        u32 file = 0;
        for (const u32 resources : d->modelResources)
            if (file == 0 && resources != 0)
                file = made->equipment_->ModelFile(resources, 1, 0, 0, -1);
        if (const auto sections = made->equipment_->Sections(d->id); file == 0 && !sections.empty())
            file = made->equipment_->TextureFile(sections.front().resources, 1, 0, 0);
        for (const wow::ModelMaterial& material : made->equipment_->Materials(d->id))
            if (file == 0)
                file = made->equipment_->TextureFile(material.resources, 1, 0, 0);
        if (file != 0)
            made->files_[l] = Stem(provider.PathForFileId(file));
    }
    made->Finish();
    return made;
}

std::shared_ptr<const Catalog> Catalog::Make(Items items, std::shared_ptr<const wow::EquipmentTables> equipment,
                                             wow::CharacterRoster roster) {
    auto made = std::make_shared<Catalog>();
    made->items_ = std::move(items);
    made->equipment_ = std::move(equipment);
    made->roster_ = std::move(roster);
    made->files_.resize(made->items_.looks.size());
    made->Finish();
    return made;
}

void Catalog::Finish() {
    const std::vector<wow::ItemLook>& looks = items_.looks;

    // ---- Shapes ------------------------------------------------------------
    std::map<ShapeKey, u32> shapes;
    shapeOf_.resize(looks.size());
    for (u32 l = 0; l < looks.size(); ++l) {
        const wow::ItemLook& look = looks[l];
        const wow::ItemDisplay* d = equipment_->Display(look.display);
        // One that shows nothing that is known is a shape of its own.
        const ShapeKey key = d ? ShapeKey(look.icon, d->modelResources, d->geoset, 0) : ShapeKey(look.icon, {}, {}, look.id);
        shapeOf_[l] = shapes.emplace(key, static_cast<u32>(shapes.size())).first->second;
        if (look.type < byType_.size() && look.count > 0)
            byType_[look.type].push_back(l);
    }
    for (std::vector<u32>& type : byType_)
        std::stable_sort(type.begin(), type.end(), [&](u32 a, u32 b) { return looks[a].order > looks[b].order; });

    // ---- Sets --------------------------------------------------------------
    std::unordered_map<u32, u32> at; // By set id.
    for (u32 s = 0; s < items_.sets.size(); ++s)
        at.emplace(items_.sets[s].id, s);
    std::map<u32, std::vector<u32>> families; // By the first one's index.
    for (u32 s = 0; s < items_.sets.size(); ++s) {
        const wow::ItemSet& set = items_.sets[s];
        for (const u32 piece : set.pieces)
            if (const Wearer* w = items_.Wearer(piece))
                setsByLook_.emplace_back(w->appearance, s);
        const auto parent = set.parent != 0 ? at.find(set.parent) : at.end();
        // The makers' own, "[DNT] ... All Items", are for no one to see.
        if (!set.pieces.empty() && !wow::IsPlaceholderName(set.name))
            families[parent != at.end() ? parent->second : s].push_back(s);
    }
    std::sort(setsByLook_.begin(), setsByLook_.end());
    setsByLook_.erase(std::unique(setsByLook_.begin(), setsByLook_.end()), setsByLook_.end());
    for (auto& [first, versions] : families) {
        const wow::ItemSet& base = items_.sets[first];
        std::stable_sort(versions.begin(), versions.end(),
                         [&](u32 a, u32 b) { return items_.sets[a].order < items_.sets[b].order; });
        Set set;
        set.expansion = static_cast<i32>(base.expansion);
        if (const auto group = items_.setGroups.find(base.group); group != items_.setGroups.end())
            set.place = group->second;
        for (const u32 v : versions) {
            const auto pieces = Pieces(items_.sets[v]);
            set.pieces = std::max<usize>(set.pieces, std::count_if(pieces.begin(), pieces.end(), [](u32 p) { return p != 0; }));
            // No class of its own is every one's.
            set.classMask |= items_.sets[v].classMask != 0 ? items_.sets[v].classMask : -1;
        }
        set.versions = std::move(versions);
        sets_.push_back(std::move(set));
    }
    std::stable_sort(sets_.begin(), sets_.end(), [&](const Set& a, const Set& b) {
        const auto key = [&](const Set& s) {
            const wow::ItemSet& first = items_.sets[s.versions.front()];
            return std::tuple(s.expansion, first.patch, first.order);
        };
        return key(a) > key(b);
    });

    // ---- The rest ----------------------------------------------------------
    std::vector<i16> modifier(items_.items.size(), -1);
    several_.assign(items_.items.size(), false);
    for (const Wearer& w : items_.wearers) {
        if (modifier[w.item] >= 0 && modifier[w.item] != w.modifier)
            several_[w.item] = true;
        modifier[w.item] = w.modifier;
    }
    for (u32 e = 0; e < items_.enchants.size(); ++e)
        if (!items_.enchants[e].name.empty() && items_.enchants[e].visual != 0)
            enchants_.push_back(e);
    std::stable_sort(enchants_.begin(), enchants_.end(),
                     [&](u32 a, u32 b) { return items_.enchants[a].name < items_.enchants[b].name; });
    while (!items_.Word("EXPANSION_NAME" + std::to_string(expansions_)).empty())
        ++expansions_;

    const auto keep = [&](const wow::AtlasPiece& piece) {
        if (piece.file != 0)
            pieces_.push_back(piece);
    };
    for (const u32 sex : {0u, 1u}) {
        for (const wow::RosterRace& race : roster_.races) {
            keep(roster_.Portrait(race.file, sex));
            keep(roster_.Portrait(race.file + kWowVisage, sex));
        }
        keep(roster_.BodySign(sex, false));
        keep(roster_.BodySign(sex, true));
    }
    for (const wow::RosterGroup& group : roster_.groups) {
        keep(group.icon);
        keep(group.iconChosen);
    }
    for (const std::string_view slot : kWowGlyphs)
        keep(roster_.Piece("transmog-gearslot-unassigned-" + std::string(slot) + "-2x"));
    keep(roster_.Piece("transmog-icon-hidden-2x"));
    for (const char* form : {"bear", "cat", "moonkin", "travel", "aquatic", "flight", "treant"})
        keep(roster_.Piece(std::string("charactercreate-druidform-") + form));
}

// ---- What a look is ------------------------------------------------------------

Catalog::Kind Catalog::SourceOf(const Wearer& wearer) {
    using wow::ItemSource;
    switch (wearer.source) {
    case ItemSource::Boss:
        return Kind::Boss;
    case ItemSource::Quest:
        return Kind::Quest;
    case ItemSource::Vendor:
        return Kind::Vendor;
    case ItemSource::WorldDrop:
        return Kind::WorldDrop;
    case ItemSource::Achievement:
        return Kind::Achievement;
    case ItemSource::Profession:
        return Kind::Profession;
    case ItemSource::TradingPost:
        return Kind::TradingPost;
    case ItemSource::HiddenUntilCollected:
    case ItemSource::CannotCollect:
    case ItemSource::NotForTransmog:
        return Kind::NotCollected;
    default:
        return Kind::Other;
    }
}

Catalog::Kind Catalog::QualityOf(const wow::CatalogueItem& item) {
    const i32 above = std::clamp<i32>(item.quality, 1, 7) - 1;
    return static_cast<Kind>(static_cast<i32>(Kind::Common) + above);
}

u8 Catalog::SubclassOf(const Items& items, const Wearer& wearer) {
    return wearer.weaponSubclass != 0xFF ? wearer.weaponSubclass : items.Item(wearer).subclass;
}

u8 Catalog::InventoryTypeOf(const Items& items, const Wearer& wearer) {
    return wearer.inventoryType != 0xFF && wearer.inventoryType != 0 ? wearer.inventoryType
                                                                    : items.Item(wearer).inventoryType;
}

u8 Catalog::SheatheOf(const Items& items, const Wearer& wearer) {
    return wearer.sheathe != 0 ? wearer.sheathe : items.Item(wearer).sheathe;
}

bool Catalog::TwoHanded(const Wearer& wearer) const {
    return InventoryTypeOf(items_, wearer) == kInvTwoHand ||
           (LookOf(wearer).type == kTypeRanged && SubclassOf(items_, wearer) != kWand);
}

std::string Catalog::VersionOf(const Wearer& wearer) const {
    // Its set says which it is, and the right one of the sets that have the
    // look is the one with this very item.
    const std::vector<u32> with = SetsWith(wearer);
    for (const bool same : {true, false})
        for (const u32 s : with) {
            const wow::ItemSet& set = items_.sets[s];
            if (set.description == 0 ||
                (same && std::find(set.pieces.begin(), set.pieces.end(), wearer.id) == set.pieces.end()))
                continue;
            return std::string(items_.Description(set.description));
        }
    if (const std::string_view own = items_.Description(items_.Item(wearer).description); !own.empty())
        return std::string(own);
    // ItemAppearanceModifier: 0 normal, 1 heroic, 3 mythic, 4 raid finder.
    const char* word = wearer.modifier == 0   ? "PLAYER_DIFFICULTY1"
                       : wearer.modifier == 1 ? "PLAYER_DIFFICULTY2"
                       : wearer.modifier == 3 ? "PLAYER_DIFFICULTY6"
                       : wearer.modifier == 4 ? "PLAYER_DIFFICULTY3"
                                              : nullptr;
    // One version alone of an item is just that item.
    return word && several_[wearer.item] ? std::string(items_.Word(word)) : std::string{};
}

std::string Catalog::DropOf(const Wearer& wearer) const {
    const auto it = items_.encounters.find(items_.Item(wearer).encounter);
    if (it == items_.encounters.end())
        return {};
    return it->second.place.empty() ? it->second.name : it->second.name + ", " + it->second.place;
}

u32 Catalog::LookIndex(const Wearer& wearer) const {
    return static_cast<u32>(items_.Look(wearer.appearance) - items_.looks.data());
}

const std::string& Catalog::FileOf(const Wearer& wearer) const {
    return files_[LookIndex(wearer)];
}

u32 Catalog::DisplayOf(u32 wearer) const {
    const Wearer* w = wearer != 0 ? items_.Wearer(wearer) : nullptr;
    return w ? LookOf(*w).display : 0;
}

const Catalog::Wearer* Catalog::OfItem(u32 itemId, i32 modifier) const {
    const Wearer* best = nullptr;
    for (const Wearer& w : items_.wearers)
        if (items_.Item(w).id == itemId && (modifier < 0 ? !best || w.modifier < best->modifier : w.modifier == modifier))
            best = &w;
    return best;
}

const Catalog::Wearer* Catalog::ByName(std::string_view name) const {
    const std::u32string want = Spoken(name);
    const Wearer* best = nullptr;
    for (const Wearer& w : items_.wearers)
        if (items_.Item(w).named && (!best || w.id < best->id) && Spoken(NameOf(w)) == want)
            best = &w;
    return best;
}

// ---- The lists -------------------------------------------------------------------

bool Catalog::GoesOn(const Wearer& wearer, i32 place, u32 classId) const {
    const u8 type = LookOf(wearer).type;
    if ((TypesOf(place) >> type & 1u) == 0)
        return false;
    if (type != kTypeWeapon)
        return true;
    const u8 inv = InventoryTypeOf(items_, wearer);
    if (place == kWowMainHand)
        return inv != kInvOffHand;
    // Titan's Grip: a warrior holds an axe, a mace or a sword of the large
    // ones in each hand.
    const u8 is = SubclassOf(items_, wearer);
    return inv == kInvOneHand || inv == kInvOffHand ||
           (inv == kInvTwoHand && classId == kWarrior && (is == kAxe2H || is == kMace2H || is == kSword2H));
}

bool Catalog::Shown(const Wearer& w, const Query& q, const std::u32string& search, u32 itemNumber) const {
    const wow::CatalogueItem& item = items_.Item(w);
    const auto asked = [&](Kind kind) { return (q.kinds >> static_cast<u32>(kind) & 1u) != 0; };
    if (!asked(SourceOf(w)) || !asked(QualityOf(item)) || (!q.everyClass && !ForClass(item.classMask, q.classId)) ||
        (q.expansion >= 0 && item.expansion != q.expansion))
        return false;
    if (q.subclass >= 0) {
        const u8 is = SubclassOf(items_, w);
        // Cosmetic armour and that of no kind goes with every kind.
        const bool any = !IsWowHand(q.place) && (item.kind != wow::kItemArmour || is == 0 || is == 5);
        const bool shield = q.place == kWowOffHand && item.kind == wow::kItemArmour;
        // The off hand's armour by its own numbers, above the weapons'.
        if (!any && (shield ? is + 32 : is) != q.subclass)
            return false;
    }
    if (!asked(Kind::Placeholder) && (!item.named || wow::IsPlaceholderName(items_.Text(item.name))))
        return false;
    if (search.empty() || (itemNumber != 0 && item.id == itemNumber))
        return true;
    if (Contains(items_.Text(item.name), search) || Contains(FileOf(w), search) || Contains(DropOf(w), search))
        return true;
    for (const u32 s : SetsWith(w))
        if (Contains(items_.sets[s].name, search))
            return true;
    return false;
}

std::vector<Catalog::Shape> Catalog::Shapes(const Query& q) const {
    const std::u32string search = Folded(q.search);
    u32 number = 0;
    std::from_chars(q.search.data(), q.search.data() + q.search.size(), number);
    // Every version of a shape that has one asked for: a search picks the
    // shape, not its colours.
    Query wide = q;
    wide.search.clear();
    wide.expansion = -1;
    wide.kinds |= kSourceKinds | kQualityKinds;

    std::vector<Shape> out;
    std::unordered_map<u32, u32> at;
    std::vector<u32> looks;
    for (usize type = 0; type < byType_.size(); ++type)
        if ((TypesOf(q.place) >> type & 1u) != 0)
            looks.insert(looks.end(), byType_[type].begin(), byType_[type].end());
    if (IsWowHand(q.place))
        std::stable_sort(looks.begin(), looks.end(),
                         [&](u32 a, u32 b) { return items_.looks[a].order > items_.looks[b].order; });
    for (const bool asked : {true, false})
        for (const u32 l : looks) {
            const auto shape = at.find(shapeOf_[l]);
            if (asked == (shape != at.end()))
                continue;
            for (const Wearer& w : items_.Wearers(items_.looks[l])) {
                if (!GoesOn(w, q.place, q.classId) ||
                    !(asked ? Shown(w, q, search, number) : Shown(w, wide, {}, 0)))
                    continue;
                if (asked) {
                    at.emplace(shapeOf_[l], static_cast<u32>(out.size()));
                    out.push_back({w.id, {}});
                } else {
                    std::vector<u32>& versions = out[shape->second].versions;
                    // The one that stands for the shape stands for its look too.
                    const Wearer* first = items_.Wearer(out[shape->second].wearer);
                    versions.push_back(first->appearance == w.appearance ? first->id : w.id);
                }
                break;
            }
        }
    return out;
}

std::vector<u32> Catalog::Versions(const Wearer& wearer, i32 place, u32 classId, bool everyClass) const {
    std::vector<u32> out;
    const u32 shape = ShapeOf(wearer);
    const u8 type = LookOf(wearer).type;
    if (type >= byType_.size())
        return out;
    for (const u32 l : byType_[type]) {
        if (shapeOf_[l] != shape)
            continue;
        const auto wearers = items_.Wearers(items_.looks[l]);
        const auto it = std::find_if(wearers.begin(), wearers.end(), [&](const Wearer& w) {
            return GoesOn(w, place, classId) && (everyClass || ForClass(items_.Item(w).classMask, classId));
        });
        // What is worn is one of them, whoever may wear it.
        if (items_.looks[l].id == wearer.appearance)
            out.push_back(wearer.id);
        else if (it != wearers.end())
            out.push_back(it->id);
    }
    return out;
}

std::vector<u8> Catalog::WeaponKinds(i32 hand) const {
    u64 has = 0;
    for (usize type = 0; type < byType_.size(); ++type)
        for (const u32 l : byType_[type]) {
            if ((TypesOf(hand) >> type & 1u) == 0)
                break;
            const Wearer& w = items_.Wearers(items_.looks[l]).front();
            if (const u8 is = SubclassOf(items_, w); is < 32 && GoesOn(w, hand, kWarrior))
                has |= 1ull << (items_.Item(w).kind == wow::kItemArmour ? is + 32 : is);
        }
    std::vector<u8> out;
    for (u8 k = 0; k < 64; ++k)
        if ((has >> k & 1) != 0)
            out.push_back(k);
    const auto name = [&](u8 k) { return items_.Subclass(k < 32 ? wow::kItemWeapon : wow::kItemArmour, k % 32); };
    std::erase_if(out, [&](u8 k) { return name(k).empty(); });
    std::stable_sort(out.begin(), out.end(), [&](u8 a, u8 b) { return name(a) < name(b); });
    return out;
}

// ---- Sets ------------------------------------------------------------------------

std::vector<u32> Catalog::SetsWith(const Wearer& wearer) const {
    std::vector<u32> out;
    for (auto it = std::lower_bound(setsByLook_.begin(), setsByLook_.end(), std::pair(wearer.appearance, 0u));
         it != setsByLook_.end() && it->first == wearer.appearance; ++it)
        out.push_back(it->second);
    return out;
}

std::array<u32, kWowPlaces> Catalog::Pieces(const wow::ItemSet& set) const {
    std::array<u32, kWowPlaces> out{};
    // The main piece of each place comes first.
    for (const u32 piece : set.pieces) {
        const Wearer* w = items_.Wearer(piece);
        if (!w)
            continue;
        const u8 type = LookOf(*w).type;
        usize place = type;
        if (type >= wow::kBodySlots)
            place = GoesOn(*w, kWowMainHand, 0) && out[kWowMainHand] == 0 ? kWowMainHand : kWowOffHand;
        if (out[place] == 0)
            out[place] = piece;
    }
    return out;
}

std::string Catalog::SetVersionOf(const wow::ItemSet& set) const {
    return std::string(items_.Description(set.description));
}

std::vector<const Catalog::Set*> Catalog::Sets(u32 classId, i32 expansion, bool small, std::string_view search) const {
    const std::u32string want = Folded(search);
    std::vector<const Set*> out;
    for (const Set& set : sets_) {
        if (!ForClass(set.classMask, classId) || (expansion >= 0 && set.expansion != expansion) ||
            (!small && set.pieces < kWholeSet))
            continue;
        bool found = want.empty() || Contains(set.place, want);
        for (usize v = 0; !found && v < set.versions.size(); ++v) {
            const wow::ItemSet& version = items_.sets[set.versions[v]];
            found = Contains(version.name, want);
            for (usize p = 0; !found && p < version.pieces.size(); ++p)
                if (const Wearer* w = items_.Wearer(version.pieces[p]))
                    found = Contains(NameOf(*w), want);
        }
        if (found)
            out.push_back(&set);
    }
    return out;
}

const wow::EnchantLook* Catalog::Enchant(u32 enchantment) const {
    const auto it = std::find_if(items_.enchants.begin(), items_.enchants.end(),
                                 [&](const wow::EnchantLook& e) { return e.enchantment == enchantment; });
    return enchantment != 0 && it != items_.enchants.end() ? &*it : nullptr;
}

std::string Catalog::ExpansionName(i32 expansion) const {
    return std::string(items_.Word("EXPANSION_NAME" + std::to_string(expansion)));
}

// ---- Pictures --------------------------------------------------------------------

u32 Catalog::GlyphOf(std::string_view slot) const {
    return PieceHandle(roster_.Piece("transmog-gearslot-unassigned-" + std::string(slot) + "-2x"));
}

u32 Catalog::HiddenGlyph() const {
    return PieceHandle(roster_.Piece("transmog-icon-hidden-2x"));
}

u32 Catalog::PieceHandle(const wow::AtlasPiece& piece) const {
    const auto it = std::find_if(pieces_.begin(), pieces_.end(), [&](const wow::AtlasPiece& p) {
        return p.file == piece.file && p.x == piece.x && p.y == piece.y;
    });
    return piece.file != 0 && it != pieces_.end() ? kPieceHandle | static_cast<u32>(it - pieces_.begin()) : 0;
}

const wow::AtlasPiece* Catalog::PieceOf(u32 handle) const {
    const u32 index = handle & ~kPieceHandle;
    return (handle & kPieceHandle) != 0 && index < pieces_.size() ? &pieces_[index] : nullptr;
}

u32 Catalog::PaletteOf(const Wearer& wearer) const {
    const u32 handle = kPaletteHandle | LookIndex(wearer);
    return PaletteFiles(handle).empty() ? 0 : handle;
}

std::vector<u32> Catalog::PaletteFiles(u32 handle) const {
    const u32 index = handle & ~kPaletteHandle;
    std::vector<u32> out;
    const wow::ItemDisplay* d = index < items_.looks.size() ? equipment_->Display(items_.looks[index].display) : nullptr;
    if (!d)
        return out;
    const auto add = [&](u32 resources) {
        if (const u32 file = equipment_->TextureFile(resources, 1, 0, 0); file != 0)
            out.push_back(file);
    };
    // The item's own picture on its models, then what is on the trunk of the
    // body: two are enough to tell its colours by.
    for (const wow::ModelMaterial& material : equipment_->Materials(d->id))
        if (material.textureType == 2 && out.empty())
            add(material.resources);
    const usize most = out.size() + 2;
    for (const wow::SectionMaterial& section : equipment_->Sections(d->id))
        if (section.section >= 3 && section.section <= 5 && out.size() < most)
            add(section.resources);
    if (out.empty())
        for (const wow::SectionMaterial& section : equipment_->Sections(d->id))
            if (out.size() < 2)
                add(section.resources);
    return out;
}

} // namespace whiteout::flakes
