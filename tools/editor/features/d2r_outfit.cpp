#include "features/d2r_outfit.h"

#include "features/wardrobe_text.h"

#include <whiteout/models/d2r/item_colour.h>

#include <algorithm>

namespace whiteout::flakes {

namespace d2r = ::whiteout::models::d2r;
using Catalog = D2rWardrobeCatalog;
using Item = Catalog::Item;

namespace {

constexpr usize kRight = static_cast<usize>(D2rPlace::Right), kLeft = static_cast<usize>(D2rPlace::Left);
constexpr i32 kBarbarian = 4, kAssassin = 6, kWarlock = 7;
/// Where a character file hangs what is held (models::d2r::AttachLocation).
constexpr i32 kHeadAt = 0, kRightHandAt = 5, kLeftHandAt = 6, kShieldAt = 7;

const Item* At(const Catalog& catalog, const D2rWorn& worn, usize place) {
    return catalog.Find(worn.slots[place].item);
}

bool IsWeapon(const Item* item) {
    return item && item->sort == Catalog::Sort::Weapon;
}

/// Whether @p cls has no hand left beside it.
bool NeedsBoth(const Item& item, i32 cls) {
    return item.twoHanded && !(item.eitherHand && cls == kBarbarian);
}

/// Whether @p cls holds the two at once (0x140283490).
bool GoTogether(const Item& right, const Item& left, i32 cls) {
    if (IsWeapon(&left))
        return cls == kBarbarian ? !NeedsBoth(right, cls) && !NeedsBoth(left, cls) && !right.bow
                                 : cls == kAssassin && right.claw && left.claw;
    // A Warlock reads from a grimoire beside a pole or a staff.
    return !NeedsBoth(right, cls) || (cls == kWarlock && right.melee && left.grimoire);
}

/// A Barbarian's stance with two weapons, each a swing or a thrust.
std::string_view Two(const Item& right, const Item& left) {
    const auto thrusts = [](const Item& i) { return i.stance == "1ht"; };
    const auto swings = [](const Item& i) { return i.stance == "1hs"; };
    if (thrusts(right) && (thrusts(left) || swings(left)))
        return thrusts(left) ? "1jt" : "1st";
    return swings(right) && thrusts(left) ? "1js" : "1ss";
}

/// The place @p item takes when none was said: a second weapon goes in the
/// left hand when the right one holds the first.
std::optional<D2rPlace> PlaceFor(const Catalog& catalog, i32 cls, const D2rWorn& worn, const Item& item) {
    const Item* right = At(catalog, worn, kRight);
    if (Catalog::CanGo(item, cls, D2rPlace::Left) &&
        (!IsWeapon(&item) || (right && worn.slots[kLeft].item.empty() && GoTogether(*right, item, cls))))
        return D2rPlace::Left;
    for (const D2rPlace place : {D2rPlace::Head, D2rPlace::Body, D2rPlace::Right})
        if (Catalog::CanGo(item, cls, place))
            return place;
    return std::nullopt;
}

} // namespace

void D2rPutOn(const Catalog& catalog, i32 cls, D2rWorn& worn, D2rPlace place, const Item* item) {
    const auto at = static_cast<usize>(place);
    worn.slots[at].item = item ? item->key : std::string{};
    if (!item || !IsD2rHand(at))
        return;
    const usize other = at == kRight ? kLeft : kRight;
    const Item* held = At(catalog, worn, other);
    if (held && !(at == kRight ? GoTogether(*item, *held, cls) : GoTogether(*held, *item, cls)))
        worn.slots[other] = {};
}

void D2rPutOn(const Catalog& catalog, i32 cls, D2rWorn& worn, const Catalog::Set& set) {
    // Its first weapon takes the right hand whatever is in it.
    bool armed = false;
    for (const u32 i : set.items) {
        const Item& item = catalog.Items()[i];
        if (IsWeapon(&item) && !armed && Catalog::CanGo(item, cls, D2rPlace::Right)) {
            armed = true;
            worn.slots[kLeft] = {};
            D2rPutOn(catalog, cls, worn, D2rPlace::Right, &item);
        } else if (const auto place = PlaceFor(catalog, cls, worn, item); place && !(IsWeapon(&item) && *place == D2rPlace::Right)) {
            D2rPutOn(catalog, cls, worn, *place, &item);
        }
    }
}

void D2rColourAll(const Catalog& catalog, D2rWorn& worn, i32 colour) {
    for (D2rWorn::Slot& slot : worn.slots)
        if (const Item* item = catalog.Find(slot.item); item && d2r::takesItemColour(item->material))
            slot.colour = colour;
}

std::string D2rStanceOf(const Catalog& catalog, i32 cls, const D2rWorn& worn) {
    // 0x1402D0300.
    const Item* right = At(catalog, worn, kRight);
    const Item* left = At(catalog, worn, kLeft);
    if (IsWeapon(right) && IsWeapon(left))
        return cls == kAssassin ? "ht2" : std::string(Two(*right, *left));
    const Item* weapon = IsWeapon(right) ? right : IsWeapon(left) ? left : nullptr;
    if (!weapon)
        return "hth";
    const bool alone = !right || !left;
    return (alone ? weapon->twoHanded : NeedsBoth(*weapon, cls)) ? weapon->stanceBoth : weapon->stance;
}

io::D2rOutfit D2rOutfitOf(const Catalog& catalog, i32 cls, const D2rWorn& worn) {
    io::D2rOutfit out;
    const auto tint = [&](i32 location, const Item& item, i32 colour) {
        if (const i32 c = colour >= 0 ? colour : item.colour; c >= 0 && d2r::takesItemColour(item.material))
            out.tints[location] = {item.material, c};
    };
    const auto hang = [&](i32 location, const Item& item, i32 colour) {
        out.items[location] = "data/hd/items/" + item.asset + ".json";
        tint(location, item, colour);
    };
    std::array<u8, 6> weights{};
    for (usize p = 0; p < kD2rPlaces; ++p) {
        const Item* item = At(catalog, worn, p);
        if (!item)
            continue;
        const i32 colour = worn.slots[p].colour;
        switch (static_cast<D2rPlace>(p)) {
        case D2rPlace::Head:
            hang(kHeadAt, *item, colour);
            break;
        case D2rPlace::Body:
            weights = item->weights;
            tint(io::kD2rBodyLocation, *item, colour);
            break;
        case D2rPlace::Right:
            hang(item->bow ? kLeftHandAt : kRightHandAt, *item, colour);
            break;
        case D2rPlace::Left:
            hang(IsWeapon(item) ? kLeftHandAt : kShieldAt, *item, colour);
            break;
        }
    }
    constexpr std::array<const char*, 3> kWeights = {"lit", "med", "hvy"};
    for (usize p = 0; p < kD2rBodyParts.size(); ++p)
        out.parts[kD2rBodyParts[p]] = kWeights[std::min<usize>(weights[p], 2)];
    out.weaponClass = worn.stance.empty() ? D2rStanceOf(catalog, cls, worn) : worn.stance;
    out.travels = worn.travels;
    return out;
}

// ---- As text ---------------------------------------------------------------------

std::string D2rWords(const D2rWorn& worn) {
    std::string out;
    const auto word = [&](std::string_view key, std::string_view value) {
        out.append(out.empty() ? "" : ",").append(key).append(value);
    };
    for (usize p = 0; p < kD2rPlaces; ++p) {
        const std::string key(kD2rPlaceWords[p]);
        if (!worn.slots[p].item.empty())
            word(key + ":", worn.slots[p].item);
        if (worn.slots[p].colour >= 0)
            word(key + "_dye:", d2r::itemColourCodes()[static_cast<usize>(worn.slots[p].colour)]);
    }
    if (!worn.stance.empty())
        word("stance:", worn.stance);
    if (worn.travels)
        word("travel", {});
    return out;
}

D2rWorn D2rParseWords(const Catalog& catalog, i32 cls, std::string_view words, std::vector<std::string>* issues,
                      const D2rWorn& from) {
    D2rWorn d = from;
    std::optional<i32> all; // `dye:`, once everything is on
    const auto issue = [&](std::string s) {
        if (issues)
            issues->push_back(std::move(s));
    };
    const auto placeOf = [](std::string_view word) -> std::optional<D2rPlace> {
        const auto at = std::find(kD2rPlaceWords.begin(), kD2rPlaceWords.end(), word);
        return at == kD2rPlaceWords.end() ? std::nullopt
                                          : std::optional(static_cast<D2rPlace>(at - kD2rPlaceWords.begin()));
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
        } else if (word == "travel" || word == "in_place") {
            d.travels = word == "travel";
        } else if (key == "stance") {
            // Which ones there are is the character's to say.
            d.stance = value == "weapons" ? std::string_view{} : value;
        } else if (key == "set") {
            const auto at = std::find_if(catalog.Sets().begin(), catalog.Sets().end(), [&](const Catalog::Set& s) {
                return Folded(s.key) == Folded(value) || Folded(s.name) == Folded(value);
            });
            if (at == catalog.Sets().end())
                issue("no set is named '" + std::string(value) + "'");
            else
                D2rPutOn(catalog, cls, d, *at);
        } else if (key == "dye" || dyed) {
            const auto colour = value == "none" ? std::optional(-1) : d2r::itemColourOf(value);
            const auto place = dyed ? placeOf(key.substr(0, key.size() - 4)) : std::nullopt;
            if (!colour)
                issue("no colour is called '" + std::string(value) + "'");
            else if (dyed && !place)
                issue("no slot is called '" + std::string(key.substr(0, key.size() - 4)) + "'");
            else if (place)
                d.slots[static_cast<usize>(*place)].colour = *colour;
            else
                all = colour;
        } else if (const auto place = placeOf(key)) {
            const Item* item = value == "none" ? nullptr : catalog.Find(value);
            if (!item && value != "none")
                issue("no item is named '" + std::string(value) + "'");
            else if (item && !Catalog::CanGo(*item, cls, *place))
                issue("this class does not wear '" + item->key + "' there: " + std::string(key));
            else
                D2rPutOn(catalog, cls, d, *place, item);
        } else if (!key.empty()) {
            issue("no slot is called '" + std::string(key) + "'");
        } else {
            const Item* item = catalog.Find(word);
            if (const auto free = item ? PlaceFor(catalog, cls, d, *item) : std::nullopt)
                D2rPutOn(catalog, cls, d, *free, item);
            else
                issue("no item is named '" + std::string(word) + "' that this class wears");
        }
    }
    if (all)
        D2rColourAll(catalog, d, *all);
    return d;
}

} // namespace whiteout::flakes
