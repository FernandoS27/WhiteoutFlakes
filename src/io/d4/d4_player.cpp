#include "io/d4/d4_player.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/player.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace whiteout::flakes::io {

namespace d4 = ::whiteout::sno::d4;

namespace {

constexpr const char* kCodes[kD4Slots] = {"trs", "leg", "glv", "bts", "hlm", "bdy"};
constexpr i32 kBodySlots[kD4Slots] = {8, 17, 16, 18, 7, 30};
constexpr i32 kPlayerSlots = 5; // all but the mount's
constexpr const char* kFormNames[kD4Forms] = {"human", "werebear", "werewolf"};
constexpr const char* kSlotNames[kD4Slots] = {"chest", "legs", "gloves", "boots", "helm", "barding"};
constexpr const char* kArmNames[kD4Arms] = {"main",      "off",      "bludgeoning", "slashing", "ranged",
                                            "dual_main", "dual_off", "back",        "trophy"};
constexpr i32 kArmBodySlots[kD4Arms] = {10, 9, 11, 12, 13, 14, 15, 22, 31};
constexpr i32 kDruid = 1, kBarbarian = 2, kRogue = 3; // PlayerClass

// Whether it carries more than one set of weapons, one of them in hand.
bool CarriesSets(const d4::Actor& actor) {
    return actor.playerClass == kBarbarian || actor.playerClass == kRogue;
}

// The outfit's entries and the words that name them.
struct NamedChoice {
    const char* word;
    sno::SnoGroup group;
    i32 D4PlayerDesc::*field;
};
constexpr NamedChoice kChoices[] = {
    {"face:", sno::SnoGroup::Face, &D4PlayerDesc::face},
    {"hair:", sno::SnoGroup::HairStyle, &D4PlayerDesc::hairStyle},
    {"beard:", sno::SnoGroup::FacialHair, &D4PlayerDesc::facialHair},
    {"jewelry:", sno::SnoGroup::Jewelry, &D4PlayerDesc::jewelry},
    {"hair_color:", sno::SnoGroup::HairColor, &D4PlayerDesc::hairColor},
    {"eyes:", sno::SnoGroup::EyeColor, &D4PlayerDesc::eyeColor},
    {"marking:", sno::SnoGroup::MarkingShape, &D4PlayerDesc::marking},
    {"marking_color:", sno::SnoGroup::MarkingColor, &D4PlayerDesc::markingColor},
    {"makeup:", sno::SnoGroup::Makeup, &D4PlayerDesc::makeup},
};

D4Form FormOf(const d4::Actor& actor, const D4PlayerDesc& desc) {
    return IsD4Druid(actor) ? desc.form : D4Form::Human;
}

// The customisation's styles (`ActorGfx_GetCustomizationStyles`), -1 unset.
struct Styles {
    i32 persona = -1, hair = -1, beard = -1, jewelry = -1, shell = -1;
    bool jewelryHideable = false;
};

// One sub-object's render entry, as far as dressing decides it.
struct Entry {
    u32 part = 0, chunk = 0, subObject = 0;
    bool visible = false; // 0x1
    bool shown = false;   // 0x100
    const d4::LookMaterial* soa = nullptr;
    i32 materialOverride = -1; // a stubble shell's
    i32 dye = -1;
    i32 slot = -1;
};

std::optional<i32> SlotIndexOfHash(u32 hash) {
    for (usize s = 0; s < kD4Slots; ++s)
        if (d4::hashLowerColon(kCodes[s]) == hash)
            return static_cast<i32>(s);
    return std::nullopt;
}

bool BadData(const sno::TocEntry& e) {
    return e.name.find("Bad Data") != std::string::npos;
}

// The first entry of @p group the class may use, skipping placeholders.
i32 FirstUsable(const d4::Game& game, sno::SnoGroup group, i32 playerClass) {
    for (const sno::TocEntry& e : game.toc().entriesForGroup(group)) {
        if (BadData(e))
            continue;
        const auto c = game.customization(e.snoId);
        if (c && (playerClass < 0 || playerClass >= 8 || c->usableByClass[static_cast<usize>(playerClass)]))
            return e.snoId;
    }
    return -1;
}

Styles StylesOf(const d4::Game& game, const d4::Actor& actor, const D4PlayerDesc& desc) {
    Styles s;
    const auto style = [&](i32 id) -> std::optional<d4::Customization> {
        return id >= 0 ? game.customization(id) : std::nullopt;
    };
    if (const auto c = style(desc.face))
        s.persona = static_cast<i32>(c->style);
    if (const auto c = style(desc.hairStyle))
        s.hair = static_cast<i32>(c->style);
    if (const auto c = style(desc.facialHair)) {
        // A female has no beard, only the female shell.
        const bool female = actor.gender == 1;
        s.beard = female ? -1 : static_cast<i32>(c->style);
        s.shell = female ? c->shellMaterialFemale : c->shellMaterialMale;
    }
    if (const auto c = style(desc.jewelry)) {
        s.jewelry = static_cast<i32>(c->style);
        s.jewelryHideable = c->hideable;
    }
    return s;
}

// The helm's HairAndBeardState (`ActorGfx_ApplyVisualEquipment` 0x140B295C0,
// `HairState_ApplyGenderOverride` 0x140B29430).
d4::HairState HairStateOf(const d4::Game& game, const d4::Actor& actor, i32 helm) {
    d4::HairState bare;
    bare.eye = 1;
    bare.mouth = 1;
    const auto item = helm >= 0 ? game.item(helm) : std::nullopt;
    const auto itemActor = item && item->actor >= 0 ? game.actor(item->actor) : std::nullopt;
    if (!itemActor || !itemActor->item)
        return bare;
    const d4::ActorItemData& data = *itemActor->item;
    const usize cls = static_cast<usize>(std::clamp(actor.playerClass, 0, 7));
    if (!data.useClassHair)
        return data.hairDefault;
    const d4::HairState& classState = data.classHair[cls];
    if (!data.useClassGenderHair)
        return classState;
    // Per field, 0 takes the class's value, 1 only on a male, 2 only on a female.
    const d4::HairState& codes = data.classGenderHair[cls];
    const bool female = actor.gender == 1;
    const auto take = [&](i32 code) { return code == 0 || (code == 1 && !female) || (code == 2 && female); };
    d4::HairState out = bare;
    if (take(codes.hair))
        out.hair = classState.hair;
    if (take(codes.beard))
        out.beard = classState.beard;
    if (take(codes.jewelry))
        out.jewelry = classState.jewelry;
    if (take(codes.persona))
        out.persona = classState.persona;
    if (take(codes.eye))
        out.eye = classState.eye;
    if (take(codes.mouth))
        out.mouth = classState.mouth;
    return out;
}

// Jewellery a helm hides: type 6 under any state past 1, type 7 under any
// but 0 and 2, when the entry allows it.
bool JewelryHidden(i32 type, i32 state, bool hideable) {
    const u32 s = static_cast<u32>(state);
    return hideable && (type == 6 ? s > 1u : (s & ~2u) != 0);
}

// The chunks a dressed actor draws: chunk 0 alone, unless the appearance's
// dwFlags has 0x80.
std::vector<usize> UsedChunks(const d4::Appearance& a) {
    std::vector<usize> out;
    for (usize c = 0; c < a.chunks.size() && (c == 0 || (a.flags & 0x80u)); ++c)
        out.push_back(c);
    return out;
}

// Render-entry bit 0x1: the SOA's visible bit or a cloth, unless the
// sub-object's own material is a persona material.
bool VisibleIn(const d4::Appearance& a, const d4::SubObject& so, const d4::LookMaterial* soa) {
    const bool persona = so.materialIndex >= 0 && static_cast<usize>(so.materialIndex) < a.materials.size() &&
                         a.materials[static_cast<usize>(so.materialIndex)].personaMaterial;
    return soa && (soa->visible() || soa->highQualityCloth != -1) && !persona;
}

bool LeftSide(D4Arm arm) {
    return arm == D4Arm::OffHand || arm == D4Arm::Slashing || arm == D4Arm::DualOff;
}

// `Item_GetAttachHardpoint` (0x1416BDF40): the hardpoint what is in @p arm
// rides, 0 for none. A stowed weapon hangs by its type's labels, a drawn one by
// its class.
u32 ArmHardpoint(const d4::ItemType& type, const d4::Actor* itemActor, D4Arm arm, bool stowed) {
    if (arm == D4Arm::Trophy)
        return itemActor && itemActor->item ? itemActor->item->attachHardpoint.hash : 0u;
    const auto has = [&](i32 label) {
        return std::find(type.labels.begin(), type.labels.end(), label) != type.labels.end();
    };
    const char* name = [&] {
        if (arm == D4Arm::Back)
            return "HP_chestBack";
        const bool left = LeftSide(arm);
        if (stowed) {
            if (has(15))
                return "HP_shieldSheath";
            if (has(13) || has(62))
                return "HP_staffSheath";
            if (has(7) || has(61))
                return "HP_poleSheath";
            if (has(46) && has(9))
                return "HP_2HScytheSheath";
            if (has(2) && has(9))
                return "HP_2hSwordSheath";
            if (has(59))
                return "HP_leftHipSheath_alt";
            const bool hip = has(8) && !has(76);
            if (left)
                return hip ? "HP_leftHipSheath" : "HP_leftBackSheath";
            return hip ? "HP_rightHipSheath" : "HP_rightBackSheath";
        }
        const bool offHand = arm == D4Arm::OffHand || arm == D4Arm::DualOff;
        switch (type.weaponClass) {
        case 0:
        case 1:
        case 2:
        case 5:
        case 8:
        case 34:
            return offHand ? "HP_leftWeapon" : "HP_rightWeapon";
        case 3:
        case 4:
        case 7:
        case 13:
        case 20:
        case 33:
            return "HP_rightWeapon";
        case 6:
            return "HP_leftWeapon";
        case 12:
            return offHand ? "HP_leftFist" : "HP_rightFist";
        default:
            break;
        }
        if (has(15))
            return "HP_shield";
        if (has(23))
            return "HP_leftWeapon";
        return offHand ? "HP_shield" : "HP_rightWeapon";
    }();
    return d4::hashLowerColon(name);
}

// `ApplyItemHardpointOffsets` (0x140B27D50): what worn @p itemId adds to the
// player's hardpoint @p hash. The item actor's offsets always apply; its
// type's, through @p filter (0: all), unless the actor's are a full hint.
void AddHardpointOffsets(const d4::Game& game, const d4::Actor& player, i32 itemId, u32 filter, u32 hash,
                         std::vector<d4::Prs>& out) {
    const auto item = itemId >= 0 ? game.item(itemId) : std::nullopt;
    if (!item)
        return;
    const usize cls = static_cast<usize>(std::clamp(player.playerClass, 0, 7));
    const bool female = player.gender == 1;
    const auto add = [&](const d4::HardpointOffsets& o, u32 only) {
        const auto& list = female ? o.female : o.male;
        for (const d4::HardpointOffset& h : list)
            if (h.link.hash == hash && (only == 0 || h.link.hash == only))
                out.push_back({h.rotation, h.offset});
        return !list.empty();
    };
    const auto itemActor = item->actor >= 0 ? game.actor(item->actor) : std::nullopt;
    bool hinted = false;
    if (itemActor && itemActor->item) {
        const d4::HardpointOffsets& o = itemActor->item->hardpointOffsets[cls];
        hinted = add(o, 0) && o.hinting;
    }
    if (hinted)
        return;
    if (const auto type = game.itemType(item->itemType))
        add(type->hardpointOffsets[cls], filter);
}

// What is in each equipment slot (`ActorGfx_EquipWeaponVisual` 0x140B28A80):
// the item's actor, or under the actor's override its class and gender's visual.
std::vector<D4Assembly::Attachment> Attachments(const d4::Game& game, const d4::Actor& wearer,
                                                const D4PlayerDesc& desc) {
    struct Held {
        D4Arm arm;
        d4::Item item;
        d4::ItemType type;
        std::optional<d4::Actor> actor;
        bool stowed;
        u32 hardpoint;
    };
    const bool mount = wearer.playerClass < 0;
    const bool sets = CarriesSets(wearer);
    const D4Arm inHand = desc.InHand(wearer);
    std::vector<Held> held;
    for (const D4Arm arm : D4ArmsOf(wearer)) {
        const i32 id = desc.Arm(arm);
        auto item = id >= 0 ? game.item(id) : std::nullopt;
        auto type = item ? game.itemType(item->itemType) : std::nullopt;
        if (!item || !type || item->actor < 0)
            continue;
        const bool stowed =
            desc.sheathed || (sets && arm != inHand && !(inHand == D4Arm::DualMain && arm == D4Arm::DualOff));
        auto actor = game.actor(item->actor);
        const u32 hardpoint = ArmHardpoint(*type, actor ? &*actor : nullptr, arm, stowed);
        held.push_back({arm, std::move(*item), std::move(*type), std::move(actor), stowed, hardpoint});
    }
    std::vector<D4Assembly::Attachment> out;
    const usize visualIndex = static_cast<usize>(std::clamp(wearer.playerClass, 0, 7)) * 2 + (wearer.gender == 0);
    for (const Held& h : held) {
        if (!h.hardpoint)
            continue;
        D4Assembly::Attachment a;
        a.arm = h.arm;
        a.actor = h.item.actor;
        a.hardpoint = h.hardpoint;
        if (mount) {
            // [my call] A trophy moves its own hardpoint alone, by the mount's kind.
            if (const usize kind = static_cast<usize>(std::max(wearer.mountType, 0)); h.actor && h.actor->item && kind < 4)
                for (const d4::HardpointOffset& o : h.actor->item->mountOffsets[kind])
                    if (o.link.hash == a.hardpoint)
                        a.offsets.push_back({o.rotation, o.offset});
            out.push_back(std::move(a));
            continue;
        }
        if (h.actor && h.actor->item && h.actor->item->visualOverride) {
            const auto& visuals = h.stowed ? h.actor->item->sheathed : h.actor->item->drawn;
            if (visualIndex < visuals.size() && visuals[visualIndex] >= 0)
                a.actor = visuals[visualIndex];
        }
        // Every worn item moves the player's hardpoints [inferred order: the
        // slots, then the equipment]; a stowed weapon's type only its sheath's.
        for (const D4PlayerDesc::Slot& s : desc.slots)
            AddHardpointOffsets(game, wearer, s.item, 0, a.hardpoint, a.offsets);
        for (const Held& o : held)
            AddHardpointOffsets(game, wearer, o.item.snoId, o.stowed ? o.hardpoint : 0, a.hardpoint, a.offsets);
        out.push_back(std::move(a));
    }
    return out;
}

class Dresser {
public:
    Dresser(const d4::Game& game, const d4::Actor& actor, const D4PlayerDesc& desc)
        : game_(game), actor_(actor), styles_(StylesOf(game, actor, desc)),
          hair_(HairStateOf(game, actor, desc.hideHelm ? -1 : desc.slots[static_cast<usize>(D4Slot::Helm)].item)) {
        asm_.form = FormOf(actor, desc);
        for (usize s = 0; s < kD4Slots; ++s) {
            const auto item = desc.slots[s].item >= 0 ? game.item(desc.slots[s].item) : std::nullopt;
            slotStyle_[s] = item ? static_cast<i32>(item->componentStyle) : 0;
            slotDye_[s] = desc.slots[s].dye;
        }
        if (desc.hideHelm)
            slotStyle_[static_cast<usize>(D4Slot::Helm)] = 0;
    }

    std::optional<D4Assembly> Run(std::vector<std::string>* issues) {
        auto body = game_.appearance(actor_.appearance, issues);
        if (!body)
            return std::nullopt;
        // Entries point into the parts' materials: they never move.
        asm_.parts.reserve(actor_.nameInfosPerAppearance.size() + 1);
        loaded_.insert(actor_.appearance);
        AddPart(actor_.appearance, std::move(*body), 0);
        // The customisation's pieces and every slot's style-0 pieces, then
        // each worn style's. A mount dresses its body slot alone.
        std::vector<i32> slots;
        for (i32 s = 0; s < static_cast<i32>(kD4Slots); ++s)
            if (mount_ == (s == static_cast<i32>(D4Slot::MountBody)))
                slots.push_back(s);
        LoadSetPieces(0, -1, issues);
        for (const i32 s : slots)
            if (slotStyle_[s] != 0)
                LoadSetPieces(d4::hashLowerColon(kCodes[s]), slotStyle_[s], issues);
        personaSoa_ = PersonaSkinSoa();
        for (const i32 s : slots)
            ShowSlotStyle(s);
        if (!mount_)
            RefreshCustomization();
        return Finish();
    }

private:
    const d4::SubObject& SubObjectOf(const Entry& e) const {
        return asm_.parts[e.part].appearance.chunks[e.chunk].lods[0].subObjects[e.subObject];
    }

    // `ActorGfx_InitPartSubObjects` (0x140F53E20) for a player, loaded by the
    // pass for @p passStyle.
    void AddPart(i32 snoId, d4::Appearance appearance, i32 passStyle) {
        const u32 part = static_cast<u32>(asm_.parts.size());
        const size_t look = actor_.defaultLook ? appearance.findLook(actor_.defaultLook) : 0;
        asm_.parts.push_back({snoId, std::move(appearance), look});
        const d4::Appearance& a = asm_.parts.back().appearance;
        for (const usize c : UsedChunks(a)) {
            if (a.chunks[c].lods.empty())
                continue;
            const auto& subObjects = a.chunks[c].lods[0].subObjects;
            for (usize s = 0; s < subObjects.size(); ++s) {
                const d4::SubObject& so = subObjects[s];
                Entry e{part, static_cast<u32>(c), static_cast<u32>(s)};
                e.soa = a.lookMaterial(so, look);
                e.visible = VisibleIn(a, so, e.soa);
                e.shown = InitiallyShown(so.nameInfo, passStyle);
                entries_.push_back(e);
            }
        }
    }

    bool InitiallyShown(const d4::NameInfo& n, i32 passStyle) const {
        const i32 persona = static_cast<i32>(n.persona);
        const i32 state = static_cast<i32>(n.state);
        if (mount_) {
            // A mount's barding at the pass's style; its other pieces always
            // (unless the rider's flags hide them, which nothing here sets).
            return n.type == 8 || (n.type == 5 && static_cast<i32>(n.style) == (passStyle < 0 ? 0 : passStyle));
        }
        switch (n.type) {
        case 1:
            return static_cast<i32>(n.style) == styles_.hair && hair_.hair != -1 && state == hair_.hair;
        case 2:
            return static_cast<i32>(n.style) == styles_.beard && hair_.beard != -1 && state == hair_.beard;
        case 3:
            return persona == styles_.persona;
        case 4:
            return persona == styles_.persona && styles_.shell != -1;
        case 5:
            return static_cast<i32>(n.style) == (passStyle < 0 ? 0 : passStyle);
        case 6:
        case 7:
            return static_cast<i32>(n.style) == styles_.jewelry &&
                   !JewelryHidden(n.type, hair_.jewelry, styles_.jewelryHideable);
        default:
            return false;
        }
    }

    // `ActorGfx_LoadSetPiecesForSlotStyle`: @p slotHash 0 loads what the
    // customisation asks for and every slot's pieces of @p style.
    void LoadSetPieces(u32 slotHash, i32 style, std::vector<std::string>* issues) {
        if (style == -1)
            style = 0;
        for (const auto& [app, infos] : actor_.nameInfosPerAppearance) {
            if (app == -1 || loaded_.contains(app))
                continue;
            bool want = false;
            for (const d4::NameInfo& n : infos) {
                if (slotHash != 0 && n.type != 5)
                    continue;
                const i32 nStyle = static_cast<i32>(n.style);
                const i32 persona = static_cast<i32>(n.persona);
                const i32 state = static_cast<i32>(n.state);
                switch (n.type) {
                case 1:
                    want = nStyle == styles_.hair && hair_.hair != -1 && state == hair_.hair;
                    break;
                case 2:
                    want = nStyle == styles_.beard && hair_.beard != -1 && state == hair_.beard;
                    break;
                case 3:
                    want = persona == styles_.persona;
                    break;
                case 4:
                    want = persona == styles_.persona && styles_.shell != -1;
                    break;
                case 5:
                    want = nStyle == style && (slotHash == 0 || n.slotHash == slotHash);
                    break;
                case 6:
                case 7:
                    want = nStyle == styles_.jewelry && !JewelryHidden(n.type, hair_.jewelry, styles_.jewelryHideable);
                    break;
                case 8:
                    want = true;
                    break;
                default:
                    break;
                }
                if (want)
                    break;
            }
            if (!want)
                continue;
            loaded_.insert(app);
            auto appearance = game_.appearance(app, issues);
            if (appearance)
                AddPart(app, std::move(*appearance), style);
        }
    }

    // `ActorGfx_GetPersonaSkinSOA` (0x140F52970): the first part's material
    // marked persona whose persona is the face's, at that part's look.
    const d4::LookMaterial* PersonaSkinSoa() const {
        if (styles_.persona < 0)
            return nullptr;
        for (const D4Assembly::Part& p : asm_.parts)
            for (const d4::AppearanceMaterial& m : p.appearance.materials)
                if (m.personaMaterial && static_cast<i32>(m.persona) == styles_.persona)
                    return p.look < m.looks.size() ? &m.looks[p.look] : nullptr;
        return nullptr;
    }

    // `ActorGfx_ShowSlotStyle` with `ActorGfx_PartitionSlotSubObjects`
    // (0x140F50D80), per part.
    void ShowSlotStyle(i32 slot) {
        const u32 hash = d4::hashLowerColon(kCodes[slot]);
        i32 style = slotStyle_[slot];
        constexpr i32 kFallback = 0;
        for (;;) {
            usize shownCount = 0;
            for (u32 part = 0; part < asm_.parts.size(); ++part) {
                std::vector<Entry*> shown, hidden, conditional;
                for (Entry& e : entries_) {
                    if (e.part != part || e.chunk != 0)
                        continue;
                    const d4::NameInfo& n = SubObjectOf(e).nameInfo;
                    if (n.type != 5 || n.slotHash != hash)
                        continue;
                    if (static_cast<i32>(n.style) != style) {
                        hidden.push_back(&e);
                        continue;
                    }
                    if (!(n.flags & 2u)) {
                        shown.push_back(&e);
                        continue;
                    }
                    // A conditional piece needs another slot's style.
                    const auto other = SlotIndexOfHash(n.conditionSlot);
                    if (!other)
                        continue;
                    if (slotStyle_[*other] != static_cast<i32>(n.conditionStyle)) {
                        hidden.push_back(&e);
                        continue;
                    }
                    shown.push_back(&e);
                    conditional.push_back(&e);
                }
                // A conditional piece replaces the shown piece of its detail.
                for (Entry* c : conditional) {
                    const d4::SubObject& cs = SubObjectOf(*c);
                    const auto it = std::find_if(shown.begin(), shown.end(), [&](Entry* p) {
                        const d4::SubObject& ps = SubObjectOf(*p);
                        return p != c && ps.hasCloth == cs.hasCloth && ps.nameInfo.detailHash == cs.nameInfo.detailHash &&
                               ps.nameInfo.style == cs.nameInfo.style && ps.nameInfo.slotHash == cs.nameInfo.slotHash;
                    });
                    if (it != shown.end()) {
                        hidden.push_back(*it);
                        shown.erase(it);
                    }
                }
                for (Entry* e : shown) {
                    e->shown = true;
                    if ((SubObjectOf(*e).nameInfo.flags & 1u) && personaSoa_)
                        e->soa = personaSoa_;
                    e->dye = slotDye_[slot];
                    e->slot = slot;
                }
                for (Entry* e : hidden)
                    e->shown = false;
                shownCount += shown.size();
            }
            if (style == kFallback || shownCount != 0) {
                if (shownCount == 0)
                    asm_.empty.push_back(static_cast<D4Slot>(slot));
                return;
            }
            char line[64];
            std::snprintf(line, sizeof line, "slot:%s style:%03d", kCodes[slot], style);
            asm_.missing.emplace_back(line);
            style = kFallback;
        }
    }

    // `ActorGfx_RefreshCustomizationVisibility`, on chunk 0.
    void RefreshCustomization() {
        const i32 persona = styles_.persona;
        for (Entry& e : entries_) {
            if (e.chunk != 0)
                continue;
            const d4::NameInfo& n = SubObjectOf(e).nameInfo;
            const bool personaMatch = static_cast<i32>(n.persona) == persona;
            const i32 style = static_cast<i32>(n.style);
            const i32 state = static_cast<i32>(n.state);
            switch (n.type) {
            case 1:
                e.shown = style == styles_.hair && hair_.hair != -1 && state == hair_.hair;
                break;
            case 2:
                e.shown = style == styles_.beard && hair_.beard == 0 && state == 0;
                break;
            case 3:
                e.shown = personaMatch && hair_.persona == 0;
                break;
            case 4:
                e.materialOverride = styles_.shell;
                e.shown = personaMatch && styles_.shell != -1 && hair_.beard != 1;
                break;
            case 6:
            case 7:
                e.shown = style == styles_.jewelry && !JewelryHidden(n.type, hair_.jewelry, styles_.jewelryHideable);
                break;
            case 9:
            case 10: {
                const i32 s = n.type == 9 ? hair_.eye : hair_.mouth;
                e.shown = personaMatch && !(s == -1 || (s == 0 && hair_.persona == -1));
                break;
            }
            default:
                break;
            }
            if ((n.flags & 1u) && personaSoa_) {
                e.soa = personaSoa_;
                e.materialOverride = -1;
            }
        }
    }

    D4Assembly Finish() {
        for (const Entry& e : entries_) {
            const d4::SubObject& so = SubObjectOf(e);
            if (!e.visible || !e.soa || (so.nameInfo.type != 0 && !e.shown))
                continue;
            // [my call] The form rule for the druid alone: the draw applies it
            // under a flag of its pass I did not trace, and only a druid has a form.
            if (IsD4Druid(actor_) && !D4FormShows(asm_.form, asm_.form, e.soa->flags, so.nameInfo.type != 0))
                continue;
            const i32 material = e.materialOverride >= 0 ? e.materialOverride : e.soa->materialFor(actor_.variantType);
            // A cloth's own mesh has no material: it moves the bones the shown
            // mesh is skinned to.
            if (material < 0 && e.soa->cloth < 0)
                continue;
            asm_.pieces.push_back(
                {e.part, e.chunk, e.subObject, material, e.soa->effectGroup, e.dye, e.slot, e.soa->cloth, e.soa->flags});
        }
        return std::move(asm_);
    }

    const d4::Game& game_;
    const d4::Actor& actor_;
    bool mount_ = actor_.mountType >= 0 && actor_.playerClass < 0;
    Styles styles_;
    d4::HairState hair_;
    i32 slotStyle_[kD4Slots]{};
    i32 slotDye_[kD4Slots]{};
    std::set<i32> loaded_;
    const d4::LookMaterial* personaSoa_ = nullptr;
    std::vector<Entry> entries_;
    D4Assembly asm_;
};

// The NPC component types, in `off_1425E1910`'s order.
constexpr const char* kNpcCodes[4] = {"hed", "trs", "leg", "hlm"};

std::optional<usize> NpcTypeOfHash(u32 hash) {
    for (usize t = 0; t < 4; ++t)
        if (d4::hashLowerColon(kNpcCodes[t]) == hash)
            return t;
    return std::nullopt;
}

} // namespace

std::optional<D4Assembly> AssembleD4Npc(const d4::Game& game, const d4::Actor& actor, i32 look,
                                        std::vector<std::string>* issues) {
    if (!actor.npc)
        return std::nullopt;
    const auto set = game.npcComponentSet(actor.npc->componentSet, issues);
    auto body = game.appearance(actor.appearance, issues);
    if (!set || !body)
        return std::nullopt;
    // `ActorGfx_ApplyNPCLook` (0x140F53230): a generated look, else each
    // type's first component, where the game draws them at random.
    std::array<u32, 4> component{};
    std::array<i32, 4> dye{-1, -1, -1, -1};
    if (!actor.npc->looks.empty()) {
        const auto& l = actor.npc->looks[static_cast<usize>(std::clamp(look, 0, static_cast<i32>(actor.npc->looks.size()) - 1))];
        component = l.components;
        dye = l.dyes;
    } else {
        for (usize t = 0; t < 4; ++t)
            if (!set->componentIdsPerType[t].empty())
                component[t] = set->componentIdsPerType[t][0];
    }
    const auto chosen = [&](const d4::NameInfo& n) -> std::optional<usize> {
        const auto t = n.type != 0 ? NpcTypeOfHash(n.slotHash) : std::nullopt;
        return t && component[*t] != 0 ? t : std::nullopt;
    };

    D4Assembly out;
    const auto addPart = [&](i32 id, d4::Appearance a) {
        const size_t look = actor.defaultLook ? a.findLook(actor.defaultLook) : 0;
        out.parts.push_back({id, std::move(a), look});
    };
    addPart(actor.appearance, std::move(*body));
    // The set's appearances that carry a chosen component.
    for (const i32 id : set->appearances) {
        auto a = game.appearance(id, issues);
        if (!a)
            continue;
        bool wanted = false;
        for (const usize c : UsedChunks(*a)) {
            if (a->chunks[c].lods.empty())
                continue;
            for (const d4::SubObject& so : a->chunks[c].lods[0].subObjects) {
                const auto t = chosen(so.nameInfo);
                wanted |= t && so.nameInfo.npcComponentNameHash == component[*t];
            }
        }
        if (wanted)
            addPart(id, std::move(*a));
    }

    // `ActorGfx_ApplyNPCComponents` (0x140F57540) and
    // `ActorGfx_InitComponentSubObjects` (0x140F52B20), per part.
    for (u32 p = 0; p < out.parts.size(); ++p) {
        const D4Assembly::Part& part = out.parts[p];
        const d4::Appearance& a = part.appearance;
        for (const usize c : UsedChunks(a)) {
            if (a.chunks[c].lods.empty())
                continue;
            const auto& subObjects = a.chunks[c].lods[0].subObjects;
            struct Shown {
                usize s;
                i32 dye;
            };
            std::vector<Shown> shown;
            std::vector<usize> conditional;
            for (usize s = 0; s < subObjects.size(); ++s) {
                const d4::NameInfo& n = subObjects[s].nameInfo;
                if (n.type == 0) {
                    shown.push_back({s, -1});
                    continue;
                }
                const auto t = chosen(n);
                if (!t || n.npcComponentNameHash != component[*t])
                    continue;
                if (!(n.flags & 2u)) {
                    shown.push_back({s, dye[*t]});
                    continue;
                }
                // A conditional piece needs another type's component, and
                // wears that type's dye.
                const auto other = NpcTypeOfHash(n.conditionSlot);
                if (!other || component[*other] != n.conditionComponent)
                    continue;
                shown.push_back({s, dye[*other]});
                conditional.push_back(s);
            }
            // A conditional piece replaces the shown piece of its kind.
            for (const usize cs : conditional) {
                const d4::SubObject& co = subObjects[cs];
                const auto it = std::find_if(shown.begin(), shown.end(), [&](const Shown& x) {
                    const d4::SubObject& so = subObjects[x.s];
                    return x.s != cs && so.nameInfo.type != 0 && so.hasCloth == co.hasCloth &&
                           so.nameInfo.detailHash == co.nameInfo.detailHash &&
                           so.nameInfo.npcComponentNameHash == co.nameInfo.npcComponentNameHash &&
                           so.nameInfo.slotHash == co.nameInfo.slotHash && so.materialIndex == co.materialIndex;
                });
                if (it != shown.end())
                    shown.erase(it);
            }
            for (const Shown& x : shown) {
                const d4::SubObject& so = subObjects[x.s];
                const d4::LookMaterial* soa = a.lookMaterial(so, part.look);
                if (!soa || !(soa->visible() || soa->highQualityCloth != -1))
                    continue;
                const i32 material = soa->materialFor(actor.variantType);
                if (material >= 0 || soa->cloth >= 0)
                    out.pieces.push_back({p, static_cast<u32>(c), static_cast<u32>(x.s), material, soa->effectGroup,
                                          x.dye, -1, soa->cloth, soa->flags});
            }
        }
    }
    return out;
}

bool IsD4Npc(const d4::Actor& actor) {
    return actor.npc && actor.npc->componentSet >= 0;
}

const char* D4SlotCode(D4Slot slot) {
    return kCodes[static_cast<usize>(slot)];
}

i32 D4BodySlot(D4Slot slot) {
    return kBodySlots[static_cast<usize>(slot)];
}

std::optional<D4Slot> D4SlotOfBodySlot(i32 bodySlot) {
    for (usize s = 0; s < kD4Slots; ++s)
        if (kBodySlots[s] == bodySlot)
            return static_cast<D4Slot>(s);
    return std::nullopt;
}

const char* D4SlotName(D4Slot slot) {
    return kSlotNames[static_cast<usize>(slot)];
}

const char* D4ArmName(D4Arm arm) {
    return kArmNames[static_cast<usize>(arm)];
}

i32 D4BodySlot(D4Arm arm) {
    return kArmBodySlots[static_cast<usize>(arm)];
}

std::span<const D4Arm> D4ArmsOf(const d4::Actor& actor) {
    // 0x1428A36F0, 0x1428A3708, 0x1428A36C8 and 0x1428A36D8.
    static constexpr D4Arm kOfBarbarian[] = {D4Arm::Bludgeoning, D4Arm::Slashing, D4Arm::DualMain, D4Arm::DualOff,
                                             D4Arm::Back};
    static constexpr D4Arm kOfRogue[] = {D4Arm::Ranged, D4Arm::DualMain, D4Arm::DualOff, D4Arm::Back};
    static constexpr D4Arm kOfOthers[] = {D4Arm::MainHand, D4Arm::OffHand, D4Arm::Back};
    static constexpr D4Arm kOfMount[] = {D4Arm::Trophy};
    if (actor.playerClass < 0)
        return actor.mountType >= 0 ? std::span<const D4Arm>(kOfMount) : std::span<const D4Arm>{};
    if (actor.playerClass == kBarbarian)
        return kOfBarbarian;
    return actor.playerClass == kRogue ? std::span<const D4Arm>(kOfRogue) : std::span<const D4Arm>(kOfOthers);
}

bool IsD4Druid(const d4::Actor& actor) {
    return actor.playerClass == kDruid;
}

const char* D4FormName(D4Form form) {
    return kFormNames[static_cast<usize>(form)];
}

i32 D4FormWeaponClass(D4Form form) {
    switch (form) {
    case D4Form::Werebear:
        return 23;
    case D4Form::Werewolf:
        return 24;
    default:
        return 0;
    }
}

bool D4FormShows(D4Form form, D4Form from, u32 lookFlags, bool notBody) {
    const i32 a = static_cast<i32>(form), b = static_cast<i32>(from);
    const bool human = lookFlags & 0x20000u, bear = lookFlags & 0x40000u, wolf = lookFlags & 0x80000u;
    // A gib piece shows only while the form changes.
    const bool still = !(lookFlags & 0x100000u) || a != b;
    if (((human || notBody) && a != 0 && b != 0) || (bear && wolf && a != 1 && b != 1 && a != 2 && b != 2))
        return false;
    if (bear && !wolf)
        return (a == 1 || b == 1) && still;
    if (wolf)
        return (bear || a == 2 || b == 2) && still;
    return still;
}

bool D4PlayerDesc::SameShape(const D4PlayerDesc& o) const {
    D4PlayerDesc d = o;
    for (usize s = 0; s < kD4Slots; ++s)
        d.slots[s].dye = slots[s].dye;
    d.skin = skin;
    d.hairColor = hairColor;
    d.eyeColor = eyeColor;
    d.marking = marking;
    d.markingColor = markingColor;
    d.makeup = makeup;
    return d == *this;
}

D4Arm D4PlayerDesc::InHand(const d4::Actor& actor) const {
    const std::span<const D4Arm> has = D4ArmsOf(actor);
    const auto weapon = [&](D4Arm a) { return a != D4Arm::Back && a != D4Arm::Trophy && Arm(a) >= 0; };
    if (std::find(has.begin(), has.end(), drawn) != has.end() && weapon(drawn))
        return drawn;
    for (const D4Arm a : has)
        if (weapon(a))
            return a == D4Arm::DualOff ? D4Arm::DualMain : a;
    return has.empty() ? D4Arm::MainHand : has.front();
}

bool D4PlayerDesc::Wear(const d4::Game& game, const d4::Actor& actor, i32 id, std::optional<D4Arm>* where) {
    const auto item = id >= 0 ? game.item(id) : std::nullopt;
    const auto type = item ? game.itemType(item->itemType) : std::nullopt;
    if (!type)
        return false;
    for (const i32 bodySlot : type->bodySlots)
        if (const auto slot = D4SlotOfBodySlot(bodySlot)) {
            slots[static_cast<usize>(*slot)].item = id;
            return true;
        }
    if (item->actor < 0)
        return false;
    std::vector<D4Arm> fits;
    for (const D4Arm a : D4ArmsOf(actor))
        if (std::find(type->bodySlots.begin(), type->bodySlots.end(), D4BodySlot(a)) != type->bodySlots.end())
            fits.push_back(a);
    if (fits.empty() && actor.playerClass >= 0)
        fits = CarriesSets(actor) ? std::vector{D4Arm::DualMain, D4Arm::DualOff}
                                  : std::vector{D4Arm::MainHand, D4Arm::OffHand};
    if (fits.empty())
        return false;
    const auto empty = std::find_if(fits.begin(), fits.end(), [&](D4Arm a) { return Arm(a) < 0; });
    const D4Arm arm = empty == fits.end() ? fits.back() : *empty;
    arms[static_cast<usize>(arm)] = id;
    if (where)
        *where = arm;
    return true;
}

D4PlayerDesc D4PlayerDesc::Bare(const d4::Game& game, const d4::Actor& actor) {
    D4PlayerDesc d;
    if (actor.playerClass < 0)
        return d;
    d.face = FirstUsable(game, sno::SnoGroup::Face, actor.playerClass);
    d.hairStyle = FirstUsable(game, sno::SnoGroup::HairStyle, actor.playerClass);
    return d;
}

std::optional<d4::PlayerClass> D4ClassOf(const d4::Game& game, const d4::Actor& actor) {
    if (actor.playerClass < 0)
        return std::nullopt;
    for (const sno::TocEntry& e : game.toc().entriesForGroup(sno::SnoGroup::PlayerClass))
        if (auto pc = game.playerClass(e.snoId); pc && (pc->actorMale == actor.snoId || pc->actorFemale == actor.snoId))
            return pc;
    return std::nullopt;
}

std::shared_ptr<const D4PlayerDesc> D4PlayerDesc::ParseFor(const d4::Game& game, std::string_view actorPath,
                                                           std::string_view spec, std::vector<std::string>* issues) {
    std::string name(actorPath.substr(actorPath.find_last_of("\\/:") + 1));
    name = name.substr(0, name.rfind('.'));
    const sno::TocEntry* e = game.find(sno::SnoGroup::Actor, name);
    const auto actor = e ? game.actor(e->snoId) : std::nullopt;
    if (!actor) {
        if (issues)
            issues->push_back("no Diablo IV actor is named '" + name + "'");
        return nullptr;
    }
    return std::make_shared<const D4PlayerDesc>(Parse(game, *actor, spec, issues));
}

D4PlayerDesc D4PlayerDesc::Parse(const d4::Game& game, const d4::Actor& actor, std::string_view spec,
                                 std::vector<std::string>* issues, const D4PlayerDesc* over) {
    D4PlayerDesc d = over ? *over : Bare(game, actor);
    const auto issue = [&](const std::string& s) {
        if (issues)
            issues->push_back(s);
    };
    i32 dye = -1;
    bool drawn = false; // a word said which weapon is in hand
    const auto hold = [&](D4Arm arm) {
        if (!drawn && arm != D4Arm::Back && arm != D4Arm::Trophy)
            d.drawn = arm == D4Arm::DualOff ? D4Arm::DualMain : arm, drawn = true;
    };
    while (!spec.empty()) {
        const usize comma = spec.find(',');
        const std::string word(spec.substr(0, comma));
        spec = comma == std::string_view::npos ? std::string_view{} : spec.substr(comma + 1);
        if (word.empty())
            continue;
        const usize colon = word.find(':');
        const std::string value = colon == std::string::npos ? std::string{} : word.substr(colon + 1);
        const auto choice = std::find_if(std::begin(kChoices), std::end(kChoices), [&](const NamedChoice& c) {
            return colon != std::string::npos && std::string_view(word).substr(0, colon + 1) == c.word;
        });
        const std::string key = colon == std::string::npos ? std::string{} : word.substr(0, colon);
        const auto arm = std::find(std::begin(kArmNames), std::end(kArmNames), std::string_view(key));
        const usize dyed = key.ends_with("_dye") ? key.size() - 4 : key.size();
        const auto body = std::find(std::begin(kSlotNames), std::end(kSlotNames), std::string_view(key).substr(0, dyed));
        if (word == "bare") {
            const i32 look = d.npcLook;
            d = Bare(game, actor);
            d.npcLook = look;
        } else if (word == "sheathed" || word == "unsheathed") {
            d.sheathed = word == "sheathed";
        } else if (word == "hide_helm" || word == "show_helm") {
            d.hideHelm = word == "hide_helm";
        } else if (choice != std::end(kChoices)) {
            const sno::TocEntry* e = game.find(choice->group, value);
            if (!e && value != "none")
                issue("no " + key + " named '" + value + "'");
            d.*(choice->field) = e ? e->snoId : -1;
        } else if (body != std::end(kSlotNames)) {
            Slot& slot = d.slots[static_cast<usize>(body - std::begin(kSlotNames))];
            const bool item = dyed == key.size();
            const sno::TocEntry* e = game.find(item ? sno::SnoGroup::Item : sno::SnoGroup::Dye, value);
            if (!e && value != "none")
                issue(std::string(item ? "no item" : "no dye") + " named '" + value + "'");
            (item ? slot.item : slot.dye) = e ? e->snoId : -1;
        } else if (word == "skin:none") {
            d.skin = -1;
        } else if (word.rfind("skin:", 0) == 0) {
            d.skin = std::atoi(value.c_str());
            if (d.skin < 0 || static_cast<usize>(d.skin) >= actor.skinColors.size()) {
                issue("no skin " + value);
                d.skin = -1;
            }
        } else if (word.rfind("draw:", 0) == 0) {
            const auto it = std::find(std::begin(kArmNames), std::end(kArmNames), std::string_view(value));
            if (it == std::end(kArmNames))
                issue("no weapon slot " + word);
            else
                d.drawn = static_cast<D4Arm>(it - std::begin(kArmNames)), drawn = true;
        } else if (arm != std::end(kArmNames)) {
            const D4Arm slot = static_cast<D4Arm>(arm - std::begin(kArmNames));
            const auto has = D4ArmsOf(actor);
            const sno::TocEntry* e = game.find(sno::SnoGroup::Item, value);
            if (std::find(has.begin(), has.end(), slot) == has.end())
                issue(std::string("it has no slot ") + *arm);
            else if (!e && value != "none")
                issue("no item named '" + value + "'");
            else if (d.arms[static_cast<usize>(slot)] = e ? e->snoId : -1; e)
                hold(slot);
        } else if (word.rfind("tier:", 0) == 0) {
            const auto pc = D4ClassOf(game, actor);
            const i32 t = std::atoi(word.c_str() + 5);
            if (!pc || t < 0 || static_cast<usize>(t) >= pc->tiers.size()) {
                issue("no outfit " + word);
                continue;
            }
            const D4PlayerDesc tier = Tier(game, actor, pc->tiers[static_cast<usize>(t)]);
            d.slots = tier.slots;
            d.arms = tier.arms;
        } else if (word.rfind("look:", 0) == 0) {
            d.npcLook = std::atoi(word.c_str() + 5);
        } else if (word.rfind("form:", 0) == 0) {
            const auto name = std::string_view(word).substr(5);
            const auto it = std::find(std::begin(kFormNames), std::end(kFormNames), name);
            if (it == std::end(kFormNames))
                issue("no form " + word);
            else
                d.form = static_cast<D4Form>(it - std::begin(kFormNames));
        } else if (word.rfind("dye:", 0) == 0) {
            const sno::TocEntry* e = game.find(sno::SnoGroup::Dye, word.substr(4));
            if (!e)
                issue("no dye named '" + word.substr(4) + "'");
            dye = e ? e->snoId : -1;
        } else {
            const sno::TocEntry* e = game.find(sno::SnoGroup::Item, word);
            std::optional<D4Arm> at;
            const bool worn = e && d.Wear(game, actor, e->snoId, &at);
            if (at)
                hold(*at);
            if (!worn)
                issue("no item named '" + word + "' that a slot or a hand wears");
        }
    }
    if (dye >= 0)
        for (Slot& s : d.slots)
            if (s.item >= 0)
                s.dye = dye;
    return d;
}

std::string D4PlayerDesc::Words(const d4::Game& game, const d4::Actor& actor) const {
    std::string out;
    const auto word = [&](std::string_view key, std::string_view value) {
        if (!out.empty())
            out += ',';
        out.append(key).append(value);
    };
    const auto named = [&](const std::string& key, i32 snoId) {
        const sno::TocEntry* e = snoId >= 0 ? game.find(snoId) : nullptr;
        word(key, e ? std::string_view(e->name) : std::string_view("none"));
    };
    if (actor.npc)
        word("look:", std::to_string(npcLook));
    if (!IsD4Dressed(actor))
        return out;
    if (actor.playerClass >= 0) {
        // The face and the hair Bare chooses are said too: another install's
        // first one may be another.
        for (const NamedChoice& c : kChoices)
            if (this->*(c.field) >= 0 || c.field == &D4PlayerDesc::face || c.field == &D4PlayerDesc::hairStyle)
                named(c.word, this->*(c.field));
        if (skin >= 0)
            word("skin:", std::to_string(skin));
        if (IsD4Druid(actor) && form != D4Form::Human)
            word("form:", D4FormName(form));
    }
    for (usize s = 0; s < kD4Slots; ++s) {
        if (slots[s].item >= 0)
            named(std::string(kSlotNames[s]) + ":", slots[s].item);
        if (slots[s].dye >= 0)
            named(std::string(kSlotNames[s]) + "_dye:", slots[s].dye);
    }
    bool armed = false;
    for (const D4Arm arm : D4ArmsOf(actor))
        if (Arm(arm) >= 0) {
            named(std::string(D4ArmName(arm)) + ":", Arm(arm));
            armed |= arm != D4Arm::Back && arm != D4Arm::Trophy;
        }
    if (armed && CarriesSets(actor))
        word("draw:", D4ArmName(InHand(actor)));
    if (sheathed)
        word("sheathed", {});
    if (hideHelm)
        word("hide_helm", {});
    return out;
}

D4PlayerDesc D4PlayerDesc::Tier(const d4::Game& game, const d4::Actor& actor, const d4::ItemTier& tier) {
    D4PlayerDesc d = Bare(game, actor);
    const auto wear = [&](D4Slot s, i32 item) { d.slots[static_cast<usize>(s)] = {item, tier.dye}; };
    wear(D4Slot::Helm, tier.head);
    wear(D4Slot::Chest, tier.torso);
    wear(D4Slot::Boots, tier.feet);
    wear(D4Slot::Gloves, tier.hands);
    wear(D4Slot::Legs, tier.legs);
    const i32 oneHand = tier.mainHand >= 0 ? tier.mainHand : tier.oneHandMain;
    if (oneHand >= 0) {
        d.Wear(game, actor, oneHand);
        d.arms[static_cast<usize>(CarriesSets(actor) ? D4Arm::DualOff : D4Arm::OffHand)] =
            tier.offHand >= 0 ? tier.offHand : tier.oneHandOff;
    } else {
        for (const i32 twoHand : {tier.twoHandSlash, tier.twoHandBlunt, tier.twoHandRanged})
            if (twoHand >= 0 && d.Wear(game, actor, twoHand))
                break;
    }
    return d;
}

bool IsD4Dressed(const d4::Actor& actor) {
    return (actor.playerClass >= 0 || actor.mountType >= 0) && !actor.nameInfosPerAppearance.empty();
}

std::optional<D4Assembly> AssembleD4Player(const d4::Game& game, const d4::Actor& actor, const D4PlayerDesc& desc,
                                           std::vector<std::string>* issues) {
    auto out = Dresser(game, actor, desc).Run(issues);
    // [my call] A beast wears no equipment, as a shapeshifted druid shows none.
    if (out && out->form == D4Form::Human)
        out->attachments = Attachments(game, actor, desc);
    return out;
}

} // namespace whiteout::flakes::io
