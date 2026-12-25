#include "features/d3_outfit.h"

#include "features/d3_visual_slots.h"
#include "features/wardrobe_text.h"
#include "io/d3/d3_weapon_class.h"

#include <algorithm>
#include <charconv>
#include <optional>

namespace whiteout::flakes {

using Catalog = D3WardrobeCatalog;

namespace {

constexpr usize kRight = 4, kLeft = 5;
constexpr i32 kLastDye = 22;

constexpr std::array<std::string_view, io::kD3WeaponClasses> kStances = {
    "unarmed",         "one_hand",         "one_hand_thrust", "two_hand",
    "two_hand_thrust", "staff",            "bow",             "crossbow",
    "wand",            "two_weapons",      "unarmed_orb",     "one_hand_orb",
    "one_hand_thrust_orb", "fist_and_weapon", "two_fists",    "fist",
    "two_hand_heavy",  "hand_crossbow",    "wand_orb",        "one_hand_shield",
    "one_hand_thrust_shield", "unarmed_shield", "two_hand_shield", "two_hand_thrust_shield",
    "staff_shield",    "flail",            "flail_shield",    "horse"};

bool IsBow(const Catalog::Item& item) {
    return item.type == "Bow" || item.type == "Crossbow" || item.type == "GenericBowWeapon";
}

bool IsShield(const Catalog::Item& item) {
    return item.type == "Shield" || item.type == "CrusaderShield";
}

/// Whether the left hand may hold @p left beside the two-hander @p right.
bool GoTogether(const Catalog::Item& right, const Catalog::Item& left, Catalog::PlayerClass cls) {
    return (IsBow(right) && left.type == "Quiver") || (cls == Catalog::PlayerClass::Crusader && IsShield(left));
}

std::optional<i32> DyeOf(const Catalog& catalog, std::string_view word) {
    i32 value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (error == std::errc{} && end == word.data() + word.size())
        return value >= 0 && value <= kLastDye ? std::optional(value) : std::nullopt;
    for (const Catalog::Dye& dye : catalog.Dyes())
        if (!dye.name.empty() && Folded(dye.name) == Folded(word))
            return dye.value;
    return std::nullopt;
}

/// The slot @p item takes when none was said: its first, or the left hand when
/// it goes there too and the right is not free.
std::optional<i32> SlotFor(const Catalog& catalog, const D3Worn& worn, const Catalog::Item& item) {
    for (const i32 slot : kD3SlotOrder) {
        if (!item.CanGo(static_cast<io::d3n::EVisualSlot>(slot)))
            continue;
        const Catalog::Item* right = catalog.Find(worn.slots[kRight].item);
        if (slot == static_cast<i32>(kRight) && right && !right->twoHanded && worn.slots[kLeft].item == 0 &&
            item.CanGo(io::d3n::EVisualSlot::LeftHand))
            return static_cast<i32>(kLeft);
        return slot;
    }
    return std::nullopt;
}

} // namespace

void D3PutOn(const Catalog& catalog, Catalog::PlayerClass cls, D3Worn& worn, i32 slot, u32 item) {
    const auto at = static_cast<usize>(slot);
    if (at >= worn.slots.size())
        return;
    worn.slots[at].item = item;
    const Catalog::Item* right = catalog.Find(worn.slots[kRight].item);
    const Catalog::Item* left = catalog.Find(worn.slots[kLeft].item);
    if (item == 0 || !IsD3Hand(slot) || !right || !left || !right->twoHanded || GoTogether(*right, *left, cls))
        return;
    worn.slots[at == kRight ? kLeft : kRight].item = 0;
}

void D3PutOn(const Catalog& catalog, Catalog::PlayerClass cls, D3Worn& worn, const Catalog::Set& set) {
    for (const i32 slot : kD3SlotOrder)
        if (const auto s = static_cast<usize>(slot); s < set.items.size() && set.items[s] != 0)
            D3PutOn(catalog, cls, worn, slot, set.items[s]);
}

void D3DyeAll(D3Worn& worn, i32 dye) {
    for (usize s = 0; s < worn.slots.size(); ++s)
        if (worn.slots[s].item != 0 && TakesD3Dye(static_cast<i32>(s)))
            worn.slots[s].dye = dye;
}

i32 D3StanceOf(const Catalog& catalog, Catalog::PlayerClass cls, const D3Worn& worn) {
    if (worn.stance >= 0)
        return worn.stance;
    if (worn.sheathed)
        return -1;
    const auto held = [&](usize slot) {
        const Catalog::Item* item = catalog.Find(worn.slots[slot].item);
        return item ? io::D3Held{true, item->holdType, item->type} : io::D3Held{};
    };
    return io::D3WeaponClassFor(cls, held(kRight), held(kLeft));
}

std::string_view D3StanceWord(i32 weaponClass) {
    return weaponClass >= 0 && static_cast<usize>(weaponClass) < kStances.size()
               ? kStances[static_cast<usize>(weaponClass)]
               : std::string_view{};
}

// ---- As text ---------------------------------------------------------------------

std::string D3Words(const Catalog& catalog, const D3Worn& worn) {
    std::string out;
    const auto word = [&](std::string_view key, std::string_view value) {
        out.append(out.empty() ? "" : ",").append(key).append(value);
    };
    for (const i32 slot : kD3SlotOrder) {
        const D3Worn::Slot& s = worn.slots[static_cast<usize>(slot)];
        const std::string key(kD3VisualSlots[static_cast<usize>(slot)].cliName);
        if (const Catalog::Item* item = catalog.Find(s.item))
            word(key + ":", item->name);
        if (s.dye != 0)
            word(key + "_dye:", std::to_string(s.dye));
    }
    if (worn.sheathed)
        word("sheathed", {});
    if (worn.stance >= 0)
        word("stance:", D3StanceWord(worn.stance));
    if (!worn.hair.empty())
        word("hair:", worn.hair);
    for (const std::string& extra : worn.extras)
        word("extra:", extra);
    return out;
}

D3Worn D3ParseWords(const Catalog& catalog, Catalog::PlayerClass cls, std::string_view words,
                    std::vector<std::string>* issues, const D3Worn& from) {
    D3Worn d = from;
    std::optional<i32> all; // `dye:`, once everything is on
    const auto issue = [&](std::string s) {
        if (issues)
            issues->push_back(std::move(s));
    };
    const auto wear = [&](i32 slot, std::string_view value) {
        const Catalog::Item* item = value == "none" ? nullptr : catalog.FindByName(value);
        if (!item && value != "none")
            issue("no item named '" + std::string(value) + "'");
        else if (item && !item->CanGo(static_cast<io::d3n::EVisualSlot>(slot)))
            issue("'" + item->name + "' does not go there: " +
                  std::string(kD3VisualSlots[static_cast<usize>(slot)].cliName));
        else
            D3PutOn(catalog, cls, d, slot, item ? item->gbid : 0);
    };
    while (!words.empty()) {
        const usize comma = words.find(',');
        const std::string_view word = words.substr(0, comma);
        words = comma == std::string_view::npos ? std::string_view{} : words.substr(comma + 1);
        const usize colon = word.find(':');
        const std::string_view key = colon == std::string_view::npos ? std::string_view{} : word.substr(0, colon);
        const std::string_view value = colon == std::string_view::npos ? word : word.substr(colon + 1);
        const bool dyed = key.ends_with("_dye");
        if (word.empty())
            continue;
        if (word == "bare") {
            d = {};
        } else if (word == "sheathed" || word == "unsheathed") {
            d.sheathed = word == "sheathed";
        } else if (key == "stance") {
            const auto at = std::find(kStances.begin(), kStances.end(), value);
            if (at == kStances.end() && value != "weapons")
                issue("no stance named '" + std::string(value) + "'");
            else
                d.stance = at == kStances.end() ? -1 : static_cast<i32>(at - kStances.begin());
        } else if (key == "hair") {
            d.hair = value == "helm" ? std::string_view{} : value;
        } else if (key == "extra") {
            if (std::find(d.extras.begin(), d.extras.end(), value) == d.extras.end())
                d.extras.emplace_back(value);
        } else if (key == "set") {
            const std::vector<Catalog::Set> sets = catalog.Sets(cls);
            const auto at = std::find_if(sets.begin(), sets.end(), [&](const Catalog::Set& s) {
                return Folded(s.key) == Folded(value) || Folded(s.name) == Folded(value);
            });
            if (at == sets.end())
                issue("this class has no set named '" + std::string(value) + "'");
            else
                D3PutOn(catalog, cls, d, *at);
        } else if (key == "dye" || dyed) {
            const auto dye = value == "none" ? std::optional(0) : DyeOf(catalog, value);
            const auto slot = dyed ? D3VisualSlotFromCliName(key.substr(0, key.size() - 4)) : std::nullopt;
            if (!dye)
                issue("no dye named '" + std::string(value) + "'");
            else if (dyed && (!slot || !TakesD3Dye(*slot)))
                issue("no slot that takes a dye is called '" + std::string(key.substr(0, key.size() - 4)) + "'");
            else if (slot)
                d.slots[static_cast<usize>(*slot)].dye = *dye;
            else
                all = dye;
        } else if (!key.empty()) {
            if (const auto slot = D3VisualSlotFromCliName(key))
                wear(*slot, value);
            else
                issue("no slot is called '" + std::string(key) + "'");
        } else {
            const Catalog::Item* item = catalog.FindByName(word);
            if (const auto slot = item ? SlotFor(catalog, d, *item) : std::nullopt)
                D3PutOn(catalog, cls, d, *slot, item->gbid);
            else
                issue("no item named '" + std::string(word) + "' that a slot or a hand wears");
        }
    }
    if (all)
        D3DyeAll(d, *all);
    return d;
}

} // namespace whiteout::flakes
