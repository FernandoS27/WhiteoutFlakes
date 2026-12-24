#include "features/d4_wardrobe_lists.h"

#include "io/d4/d4_animation.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>

#include <algorithm>
#include <iterator>

namespace whiteout::flakes {

namespace d4 = ::whiteout::sno::d4;
using Catalog = D4WardrobeCatalog;
using Cell = D4Wardrobe::Cell;
using io::D4Arm;
using io::D4PlayerDesc;

static_assert(D4Wardrobe::kHelm == d4slot::kHelm && D4Wardrobe::kChest == d4slot::kChest &&
              D4Wardrobe::kOffHand == d4slot::kOffHand && D4Wardrobe::kMainHand == d4slot::kMainHand &&
              D4Wardrobe::kBludgeoning == d4slot::kBludgeoning && D4Wardrobe::kSlashing == d4slot::kSlashing &&
              D4Wardrobe::kRanged == d4slot::kRanged && D4Wardrobe::kDualMain == d4slot::kDualMain &&
              D4Wardrobe::kDualOff == d4slot::kDualOff && D4Wardrobe::kGloves == d4slot::kGloves &&
              D4Wardrobe::kLegs == d4slot::kLegs && D4Wardrobe::kBoots == d4slot::kBoots &&
              D4Wardrobe::kBack == d4slot::kBack && D4Wardrobe::kBarding == d4slot::kBarding &&
              D4Wardrobe::kTrophy == d4slot::kTrophy);
static_assert(D4Wardrobe::kOrigins == Catalog::kOrigins &&
              static_cast<int>(D4Wardrobe::Origin::Achievement) == static_cast<int>(Catalog::Origin::Achievement));

namespace {

std::string FileOf(const d4::Game& game, i32 snoId) {
    const sno::TocEntry* e = snoId >= 0 ? game.find(snoId) : nullptr;
    return e ? e->name : std::string{};
}

std::optional<D4Arm> ArmAt(i32 slot) {
    for (usize a = 0; a < io::kD4Arms; ++a)
        if (io::D4BodySlot(static_cast<D4Arm>(a)) == slot)
            return static_cast<D4Arm>(a);
    return std::nullopt;
}

bool Hangs(D4Arm arm) {
    return arm == D4Arm::Back || arm == D4Arm::Trophy;
}

// The weapon class of @p item's type, -1 for none; and whether it takes both
// hands: the classes its own anim sets hold in two.
i32 WeaponClassOf(const d4::Game& game, i32 item) {
    const auto it = item >= 0 ? game.item(item) : std::nullopt;
    const auto type = it ? game.itemType(it->itemType) : std::nullopt;
    return type ? type->weaponClass : -1;
}

bool TwoHanded(i32 weaponClass) {
    // Sword, polearm, staff, bow, crossbow, axe and mace, glaive.
    constexpr i32 kClasses[] = {3, 4, 5, 6, 7, 13, 33};
    return std::find(std::begin(kClasses), std::end(kClasses), weaponClass) != std::end(kClasses);
}

Cell CellOf(const Catalog::Item& item, i32 playerClass, bool female) {
    Cell c;
    c.id = item.snoId;
    c.name = item.name;
    c.file = item.file;
    c.icon = item.IconFor(playerClass, female);
    c.quality = item.quality;
    c.origin = static_cast<D4Wardrobe::Origin>(item.origin);
    return c;
}

Catalog::Body CatalogBody(D4Wardrobe::Body body) {
    switch (body) {
    case D4Wardrobe::Body::Face:
        return Catalog::Body::Face;
    case D4Wardrobe::Body::Hair:
        return Catalog::Body::HairStyle;
    case D4Wardrobe::Body::HairColor:
        return Catalog::Body::HairColor;
    case D4Wardrobe::Body::Eyes:
        return Catalog::Body::EyeColor;
    case D4Wardrobe::Body::Beard:
        return Catalog::Body::FacialHair;
    case D4Wardrobe::Body::Marking:
        return Catalog::Body::Marking;
    case D4Wardrobe::Body::MarkingColor:
        return Catalog::Body::MarkingColor;
    case D4Wardrobe::Body::Makeup:
        return Catalog::Body::Makeup;
    default:
        return Catalog::Body::Jewelry;
    }
}

bool ForClass(const Catalog::Choice& c, i32 playerClass) {
    return playerClass < 0 || playerClass >= 8 || (c.classes >> playerClass & 1) != 0;
}

} // namespace

bool D4Wearer::Female() const {
    return actor.gender == 1;
}

// ---- The outfit by the wardrobe's ids -------------------------------------------

i32* D4ItemAt(D4PlayerDesc& outfit, i32 slot) {
    if (const auto body = io::D4SlotOfBodySlot(slot))
        return &outfit.slots[static_cast<usize>(*body)].item;
    if (const auto arm = ArmAt(slot))
        return &outfit.arms[static_cast<usize>(*arm)];
    return nullptr;
}

i32 D4ItemAt(const D4PlayerDesc& outfit, i32 slot) {
    const i32* at = D4ItemAt(const_cast<D4PlayerDesc&>(outfit), slot);
    return at ? *at : -1;
}

i32& D4BodyAt(D4PlayerDesc& d, D4Wardrobe::Body body) {
    switch (body) {
    case D4Wardrobe::Body::Face:
        return d.face;
    case D4Wardrobe::Body::Skin:
        return d.skin;
    case D4Wardrobe::Body::Hair:
        return d.hairStyle;
    case D4Wardrobe::Body::HairColor:
        return d.hairColor;
    case D4Wardrobe::Body::Eyes:
        return d.eyeColor;
    case D4Wardrobe::Body::Beard:
        return d.facialHair;
    case D4Wardrobe::Body::Marking:
        return d.marking;
    case D4Wardrobe::Body::MarkingColor:
        return d.markingColor;
    case D4Wardrobe::Body::Makeup:
        return d.makeup;
    default:
        return d.jewelry;
    }
}

std::vector<i32> D4SlotsOf(const d4::Actor& actor) {
    std::vector<i32> out;
    if (!io::IsD4Dressed(actor))
        return out;
    if (actor.playerClass >= 0)
        out.assign(d4slot::kArmour.begin(), d4slot::kArmour.end());
    else
        out.push_back(d4slot::kBarding);
    for (const D4Arm arm : io::D4ArmsOf(actor))
        out.push_back(io::D4BodySlot(arm));
    return out;
}

u32 D4SlotGlyph(i32 slot) {
    // Frames of `2DUI_PaperDoll_EmptySlotIcons`, but for the back, which the
    // game has no empty icon for.
    switch (slot) {
    case d4slot::kHelm:
        return 2097253991u;
    case d4slot::kChest:
    case d4slot::kBack:
        return 504514508u;
    case d4slot::kGloves:
        return 489775491u;
    case d4slot::kLegs:
        return 2097397952u;
    case d4slot::kBoots:
        return 2097182265u;
    case d4slot::kMainHand:
        return 743389578u;
    case d4slot::kOffHand:
        return 3139094953u;
    case d4slot::kRanged:
        return 1093193533u;
    case d4slot::kBludgeoning:
        return 1012551676u;
    case d4slot::kSlashing:
        return 2133231140u;
    case d4slot::kDualMain:
    case d4slot::kDualOff:
        return 2706185087u;
    case d4slot::kBarding:
        return 4252024800u;
    case d4slot::kTrophy:
        return 737685126u;
    default:
        return 0;
    }
}

const char* D4SlotWord(i32 slot) {
    if (const auto body = io::D4SlotOfBodySlot(slot))
        return io::D4SlotName(*body);
    const auto arm = ArmAt(slot);
    return arm ? io::D4ArmName(*arm) : "";
}

// ---- Cells -----------------------------------------------------------------------

Cell D4ItemCell(const D4Wearer& who, i32 item) {
    if (const Catalog::Item* it = who.catalog ? who.catalog->Find(item) : nullptr)
        return CellOf(*it, who.actor.playerClass, who.Female());
    Cell c;
    c.id = item;
    c.file = FileOf(who.game, item);
    return c;
}

Cell D4DyeCell(const D4Wearer& who, i32 dye) {
    Cell c;
    c.id = dye;
    c.file = FileOf(who.game, dye);
    if (who.catalog)
        for (const Catalog::Pigment& p : who.catalog->Pigments())
            if (p.snoId == dye) {
                c.name = p.name;
                c.swatches = 4;
                c.swatch = p.swatch;
            }
    return c;
}

std::vector<Catalog::Look> D4LooksAt(const D4Wearer& who, i32 slot) {
    if (!who.catalog)
        return {};
    if (who.actor.playerClass < 0)
        return who.catalog->MountLooks(who.actor, slot);
    return who.catalog->Looks(who.actor.playerClass, slot);
}

std::vector<Cell> D4LookCells(const D4Wearer& who, i32 slot, std::string_view search, u32 origins) {
    std::vector<Cell> out;
    const std::vector<Catalog::Look> looks = D4LooksAt(who, slot);
    static const std::vector<Catalog::Set> kNoSets;
    const std::vector<Catalog::Set>& sets =
        who.catalog && who.actor.playerClass >= 0 ? who.catalog->Sets(who.actor.playerClass) : kNoSets;
    for (const Catalog::Look& look : looks) {
        const Catalog::Item& item = who.catalog->Items()[look.item];
        const std::string& set = look.set >= 0 ? sets[static_cast<usize>(look.set)].name : std::string{};
        if ((origins >> static_cast<u32>(item.origin) & 1u) == 0 || !Catalog::Matches(item, set, search))
            continue;
        Cell c = CellOf(item, who.actor.playerClass, who.Female());
        c.set = set;
        out.push_back(std::move(c));
    }
    return out;
}

std::vector<Cell> D4BodyCells(const D4Wearer& who, D4Wardrobe::Body body) {
    std::vector<Cell> out;
    if (who.actor.playerClass < 0)
        return out;
    if (body == D4Wardrobe::Body::Skin) {
        for (usize s = 0; s < who.actor.skinColors.size(); ++s) {
            const d4::SkinColor& skin = who.actor.skinColors[s];
            // The last is what the game's own interface draws its hair icons on.
            if (skin.label.find("Preview") != std::string::npos)
                continue;
            Cell c;
            c.id = static_cast<i32>(s);
            c.file = skin.label;
            c.swatches = 1;
            c.swatch[0] = skin.display;
            out.push_back(std::move(c));
        }
        return out;
    }
    if (!who.catalog)
        return out;
    for (const Catalog::Choice& choice : who.catalog->Choices(CatalogBody(body))) {
        if (!ForClass(choice, who.actor.playerClass))
            continue;
        Cell c;
        c.id = choice.snoId;
        c.file = choice.file;
        c.name = who.Female() && !choice.nameFemale.empty() ? choice.nameFemale : choice.name;
        c.icon = choice.icons[static_cast<usize>(std::min(who.actor.playerClass, 7))].of(who.Female());
        c.origin = static_cast<D4Wardrobe::Origin>(choice.origin);
        c.swatches = choice.swatches;
        std::copy(choice.swatch.begin(), choice.swatch.end(), c.swatch.begin());
        out.push_back(std::move(c));
    }
    return out;
}

Cell D4IconicCell(const D4Wearer& who, const d4::IconicLook& look) {
    const auto of = [&](D4Wardrobe::Body body, i32 id) {
        const std::vector<Cell> all = D4BodyCells(who, body);
        const auto at = std::find_if(all.begin(), all.end(), [&](const Cell& c) { return c.id == id; });
        return at != all.end() ? *at : Cell{};
    };
    Cell c = of(D4Wardrobe::Body::Hair, look.hairStyle);
    const Cell hair = of(D4Wardrobe::Body::HairColor, look.hairColor);
    const Cell skin = of(D4Wardrobe::Body::Skin, look.skin);
    c.swatches = 2;
    c.swatch[0] = hair.swatches > 0 ? hair.swatch[hair.swatches / 2] : std::array<u8, 4>{255, 255, 255, 255};
    c.swatch[1] = skin.swatches > 0 ? skin.swatch[0] : std::array<u8, 4>{};
    return c;
}

// ---- Outfits ---------------------------------------------------------------------

void D4PutOn(const D4Wearer& who, D4PlayerDesc& d, i32 slot, i32 item) {
    i32* at = D4ItemAt(d, slot);
    if (!at)
        return;
    *at = item;
    const auto arm = ArmAt(slot);
    if (!arm || Hangs(*arm) || item < 0)
        return;
    d.drawn = *arm == D4Arm::DualOff ? D4Arm::DualMain : *arm == D4Arm::OffHand ? D4Arm::MainHand : *arm;
    i32& main = d.arms[static_cast<usize>(D4Arm::MainHand)];
    i32& off = d.arms[static_cast<usize>(D4Arm::OffHand)];
    if (*arm == D4Arm::MainHand && TwoHanded(WeaponClassOf(who.game, item)))
        off = -1;
    else if (*arm == D4Arm::OffHand && TwoHanded(WeaponClassOf(who.game, main)))
        main = -1;
}

D4PlayerDesc D4IconicOutfit(const D4Wearer& who, const d4::IconicLook& look, io::D4Form form) {
    D4PlayerDesc d = D4PlayerDesc::Tier(who.game, who.actor, look.tier);
    if (look.face >= 0)
        d.face = look.face;
    if (look.hairStyle >= 0)
        d.hairStyle = look.hairStyle;
    d.facialHair = look.facialHair;
    d.jewelry = look.jewelry;
    d.makeup = look.makeup;
    d.marking = look.markingShape;
    d.markingColor = look.markingColor;
    d.hairColor = look.hairColor;
    d.eyeColor = look.eyeColor;
    d.skin = look.skin >= 0 && static_cast<usize>(look.skin) < who.actor.skinColors.size() ? look.skin : -1;
    d.form = form;
    return d;
}

D4PlayerDesc D4RandomOutfit(const D4Wearer& who, std::mt19937& rng, io::D4Form form) {
    using Body = D4Wardrobe::Body;
    D4PlayerDesc d = D4PlayerDesc::Bare(who.game, who.actor);
    d.form = form;
    if (!who.catalog)
        return d;
    const auto chance = [&](i32 percent) { return static_cast<i32>(rng() % 100) < percent; };
    const auto pick = [&](const std::vector<i32>& ids) { return ids.empty() ? -1 : ids[rng() % ids.size()]; };
    const auto choose = [&](Body body) {
        std::vector<i32> all, creation;
        for (const Catalog::Choice& c : who.catalog->Choices(CatalogBody(body))) {
            if (!ForClass(c, who.actor.playerClass))
                continue;
            all.push_back(c.snoId);
            if (c.creation)
                creation.push_back(c.snoId);
        }
        return pick(creation.empty() ? all : creation);
    };
    d.face = choose(Body::Face);
    d.hairStyle = choose(Body::Hair);
    d.hairColor = choose(Body::HairColor);
    d.eyeColor = choose(Body::Eyes);
    if (const std::vector<Cell> skins = D4BodyCells(who, Body::Skin); !skins.empty())
        d.skin = skins[rng() % skins.size()].id;
    if (chance(50))
        d.facialHair = choose(Body::Beard);
    if (chance(40)) {
        d.marking = choose(Body::Marking);
        d.markingColor = choose(Body::MarkingColor);
    }
    if (chance(40))
        d.makeup = choose(Body::Makeup);
    if (chance(40))
        d.jewelry = choose(Body::Jewelry);

    // The looks with an icon: the others are the game's leftovers.
    const auto items = [&](i32 slot, auto&& keep) {
        std::vector<i32> out;
        for (const Catalog::Look& look : D4LooksAt(who, slot)) {
            const Catalog::Item& item = who.catalog->Items()[look.item];
            if (item.IconFor(who.actor.playerClass, who.Female()) != 0 && keep(item))
                out.push_back(item.snoId);
        }
        return out;
    };
    const auto any = [](const Catalog::Item&) { return true; };
    std::vector<const Catalog::Set*> whole;
    for (const Catalog::Set& set : who.catalog->Sets(who.actor.playerClass))
        if (std::find(set.items.begin(), set.items.end(), -1) == set.items.end())
            whole.push_back(&set);
    const Catalog::Set* set = !whole.empty() && chance(70) ? whole[rng() % whole.size()] : nullptr;
    for (usize s = 0; s < d4slot::kArmour.size(); ++s)
        if (i32* at = D4ItemAt(d, d4slot::kArmour[s]))
            *at = set ? set->items[s] : pick(items(d4slot::kArmour[s], any));
    if (const auto& pigments = who.catalog->Pigments(); !pigments.empty() && chance(50)) {
        const i32 dye = pigments[rng() % pigments.size()].snoId;
        for (D4PlayerDesc::Slot& slot : d.slots)
            slot.dye = slot.item >= 0 ? dye : -1;
    }

    std::vector<D4Arm> weapons;
    for (const D4Arm arm : io::D4ArmsOf(who.actor))
        if (!Hangs(arm) && arm != D4Arm::OffHand && arm != D4Arm::DualOff)
            weapons.push_back(arm);
    if (weapons.empty())
        return d;
    const D4Arm arm = weapons[rng() % weapons.size()];
    const i32 weapon = pick(items(io::D4BodySlot(arm), any));
    D4PutOn(who, d, io::D4BodySlot(arm), weapon);
    if (arm == D4Arm::DualMain) {
        // A pair of one kind.
        const Catalog::Item* first = who.catalog->Find(weapon);
        d.arms[static_cast<usize>(D4Arm::DualOff)] = pick(items(
            d4slot::kDualOff, [&](const Catalog::Item& item) { return first && item.type == first->type; }));
    } else if (arm == D4Arm::MainHand && !TwoHanded(WeaponClassOf(who.game, weapon)) && chance(75)) {
        // What only the off hand holds: a shield, a focus, a totem.
        d.arms[static_cast<usize>(D4Arm::OffHand)] = pick(items(d4slot::kOffHand, [](const Catalog::Item& item) {
            return (item.slots >> d4slot::kMainHand & 1u) == 0;
        }));
    }
    return d;
}

// ---- The wardrobe's idles --------------------------------------------------------

i32 D4StanceClass(i32 mainHand, i32 offHand) {
    // One-handed 1, dagger 2, wand 8, shield 14, focus 31, totem 32. The pairs'
    // numbers go by the anim sets that list them (`rog_skills_dwtt` 29,
    // `nec_1hsShd_ui_wardrobe` 14 28 15, `sor_wndOh_ui_wardrobe` 27, ...).
    constexpr i32 kDagger = 2, kWand = 8;
    if (TwoHanded(mainHand) || offHand < 0)
        return std::max(mainHand, 0);
    if (TwoHanded(offHand))
        return offHand;
    const bool shield = offHand == 14 || offHand == 15 || offHand == 16;
    const bool focus = offHand == 31 || offHand == 32;
    if (mainHand < 0)
        return shield ? 16 : focus ? 25 : offHand;
    if (shield)
        return mainHand == kDagger ? 15 : mainHand == kWand ? 28 : 14;
    if (focus)
        return mainHand == kDagger ? 30 : mainHand == kWand ? 27 : 26;
    return mainHand == kDagger && offHand == kDagger ? 29 : 9;
}

i32 D4StandSequence(const D4Wearer& who, const D4PlayerDesc& outfit, const io::D4Animation& clips) {
    if (outfit.form != io::D4Form::Human && io::IsD4Druid(who.actor))
        return -1;
    i32 main = -1, off = -1;
    if (!outfit.sheathed) {
        const D4Arm arm = outfit.InHand(who.actor);
        main = WeaponClassOf(who.game, outfit.Arm(arm));
        if (arm == D4Arm::MainHand)
            off = WeaponClassOf(who.game, outfit.Arm(D4Arm::OffHand));
        else if (arm == D4Arm::DualMain)
            off = WeaponClassOf(who.game, outfit.Arm(D4Arm::DualOff));
    }
    for (const i32 cls : {D4StanceClass(main, off), std::max(main, 0), 0}) {
        for (usize s = 0; s < who.actor.animSets.size(); ++s) {
            if (FileOf(who.game, who.actor.animSets[s]).find("ui_wardrobe") == std::string::npos)
                continue;
            const auto set = who.game.animSet(who.actor.animSets[s]);
            // One that lists no class is the empty hands'.
            if (!set || !(set->weaponClasses.empty()
                              ? cls == 0
                              : std::find(set->weaponClasses.begin(), set->weaponClasses.end(), cls) !=
                                    set->weaponClasses.end()))
                continue;
            i32 first = -1;
            const auto sequences = clips.Sequences();
            for (usize q = 0; q < sequences.size(); ++q) {
                if (sequences[q].set != static_cast<i32>(s))
                    continue;
                if (sequences[q].name.find("Neutral") != std::string::npos)
                    return static_cast<i32>(q);
                first = first < 0 ? static_cast<i32>(q) : first;
            }
            if (first >= 0)
                return first;
        }
    }
    return -1;
}

} // namespace whiteout::flakes
