#include "features/wow_outfit.h"

#include "features/wardrobe_text.h"
#include "io/wow/character_appearance.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wow = io::wow;
using Catalog = WowWardrobeCatalog;
using Wearer = Catalog::Wearer;

/// Item.InventoryType of what is held.
enum : u8 { kInvShield = 14, kInvBow = 15, kInvTwoHand = 17 };
/// Weapon subclasses.
enum : u8 {
    kAxe2H = 1,
    kBow = 2,
    kGun = 3,
    kMace2H = 5,
    kPolearm = 6,
    kSword2H = 8,
    kStaff = 10,
    kSpear = 17,
    kCrossbow = 18,
    kWand = 19,
    kFishingPole = 20
};
constexpr u32 kWarrior = 1;
constexpr i32 kShirt = 2, kTabard = 10, kShoulders = 1;

/// Which part of @ref kWowSlotOrder each of the game's numbers is; the second
/// shoulder and the hands' own are apart.
constexpr std::array<i32, 17> kTextPlaces = {0, 1, kWowLeftShoulder, 9, 3, 2, 10, 7, 8, 4, 5, 6, kWowMainHand, -1, -2,
                                             kWowOffHand, -3};
constexpr std::string_view kTextStart = "/customset v1 ";
/// SpellShapeshiftForm ids.
constexpr std::array<std::pair<u32, std::string_view>, 7> kForms = {{{1, "cat"},
                                                                     {3, "travel"},
                                                                     {4, "aquatic"},
                                                                     {5, "bear"},
                                                                     {27, "flight"},
                                                                     {31, "moonkin"},
                                                                     {36, "treant"}}};
constexpr std::array<std::string_view, 4> kSheatheWords = {"default", "back", "side", "hidden"};

const Wearer* At(const Catalog& catalog, const WowWorn& worn, i32 place) {
    const u32 id = worn.items[static_cast<usize>(place)];
    return id != 0 ? catalog.All().Wearer(id) : nullptr;
}

/// Whether it takes both hands of @p classId.
bool TakesBoth(const Catalog& catalog, const Wearer& w, u32 classId) {
    if (!catalog.TwoHanded(w))
        return false;
    const u8 is = Catalog::SubclassOf(catalog.All(), w);
    return classId != kWarrior || !(is == kAxe2H || is == kMace2H || is == kSword2H);
}

template <class T> bool Number(std::string_view text, T& out) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
    return error == std::errc{} && end == text.data() + text.size() && !text.empty();
}

std::string_view Trim(std::string_view s) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!s.empty() && space(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && space(s.back()))
        s.remove_suffix(1);
    return s;
}

/// The words of an outfit, `key` and `value`, without the game's own text.
struct Word {
    std::string_view whole, key, value;
};
std::vector<Word> Split(std::string_view words, std::string& kept) {
    kept = std::string(words);
    if (const usize at = kept.find(kTextStart); at != std::string::npos) {
        usize end = at + kTextStart.size();
        while (end < kept.size() && (kept[end] == ',' || kept[end] == '-' || kept[end] == ' ' ||
                                     (kept[end] >= '0' && kept[end] <= '9')))
            ++end;
        // A comma after the last number parts it from the word that follows.
        kept.replace(at, end - at, ",");
    }
    std::vector<Word> out;
    std::string_view rest = kept;
    while (!rest.empty()) {
        const usize comma = rest.find(',');
        const std::string_view word = Trim(rest.substr(0, comma));
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        if (word.empty())
            continue;
        const usize colon = word.find(':');
        out.push_back({word, Trim(word.substr(0, colon)),
                       colon == std::string_view::npos ? std::string_view{} : Trim(word.substr(colon + 1))});
    }
    return out;
}

bool Same(std::string_view a, std::string_view b) {
    return Folded(a) == Folded(b);
}

/// @p name as an outfit's words can have it.
std::string Speakable(std::string_view name) {
    std::string out(name);
    std::erase_if(out, [](char c) { return c == ',' || c == ':'; });
    return out;
}

const Wearer* Find(const Catalog& catalog, std::string_view value) {
    u32 id = 0;
    if (Number(value, id))
        return catalog.All().Wearer(id);
    if (value.size() > 1 && value.front() == 'i') {
        const usize stroke = value.find('/');
        i32 modifier = -1;
        if (Number(value.substr(1, stroke == std::string_view::npos ? stroke : stroke - 1), id) &&
            (stroke == std::string_view::npos || Number(value.substr(stroke + 1), modifier)))
            return catalog.OfItem(id, modifier);
    }
    return catalog.ByName(value);
}

const wow::ItemSet* FindSet(const Catalog& catalog, std::string_view value) {
    u32 id = 0;
    const bool number = Number(value, id);
    const std::vector<wow::ItemSet>& sets = catalog.All().sets;
    const auto it = std::find_if(sets.begin(), sets.end(), [&](const wow::ItemSet& set) {
        return number ? set.id == id : Same(Speakable(set.name), value);
    });
    return it != sets.end() ? &*it : nullptr;
}

std::optional<i32> PlaceOf(std::string_view key) {
    for (i32 place = 0; place < kWowLeftShoulder; ++place)
        if (key == kWowGlyphs[static_cast<usize>(place)])
            return place;
    return key == "leftshoulder" ? std::optional<i32>(kWowLeftShoulder) : std::nullopt;
}

const wow::EnchantLook* FindEnchant(const Catalog& catalog, std::string_view value) {
    u32 id = 0;
    if (Number(value, id))
        return catalog.Enchant(id);
    for (const u32 e : catalog.Enchants())
        if (Same(Speakable(catalog.All().enchants[e].name), value))
            return &catalog.All().enchants[e];
    return nullptr;
}

/// `option<id>` or an option's name.
const wow::CustomizationOption* FindOption(const wow::ChrModelInfo& body, std::string_view key) {
    u32 id = 0;
    if (key.starts_with("option") && Number(key.substr(6), id)) {
        for (const auto& option : body.options)
            if (option.id == id)
                return &option;
        return nullptr;
    }
    for (const auto& option : body.options)
        if (Same(Speakable(WowPlainName(option.name)), key))
            return &option;
    return nullptr;
}

/// A choice by its id, its name, or its place in the list counted from 1.
u32 FindChoice(const wow::CustomizationOption& option, std::string_view value) {
    u32 number = 0;
    const bool counted = Number(value, number);
    for (const auto& choice : option.choices)
        if (counted ? choice.id == number : !choice.name.empty() && Same(Speakable(choice.name), value))
            return choice.id;
    if (counted && number >= 1 && number <= option.choices.size())
        return option.choices[number - 1].id;
    return 0;
}

const wow::RosterRace* FindRace(const Catalog& catalog, std::string_view value) {
    // A Worgen's human body is a race of its own, called Human too.
    for (const wow::RosterRace& race : catalog.Roster().races)
        if (race.playable && (Same(race.file, value) || Same(race.name, value)))
            return &race;
    return nullptr;
}

const wow::RosterClass* FindClass(const Catalog& catalog, std::string_view value) {
    for (const wow::RosterClass& cls : catalog.Roster().classes)
        if (Same(cls.file, value) || Same(cls.name, value))
            return &cls;
    return nullptr;
}

} // namespace

// ---- What goes where -----------------------------------------------------------

void WowPutOn(const Catalog& catalog, WowWorn& worn, i32 place, u32 wearer) {
    const Wearer* w = wearer != 0 ? catalog.All().Wearer(wearer) : nullptr;
    if (wearer != 0 && !w)
        return;
    worn.items[static_cast<usize>(place)] = wearer;
    if (!w || !IsWowHand(place))
        return;
    const i32 other = place == kWowMainHand ? kWowOffHand : kWowMainHand;
    const Wearer* there = At(catalog, worn, other);
    if (TakesBoth(catalog, *w, worn.classId) || (there && TakesBoth(catalog, *there, worn.classId)))
        worn.items[static_cast<usize>(other)] = 0;
}

void WowPutOn(const Catalog& catalog, WowWorn& worn, const wow::ItemSet& set, bool leaveOthers) {
    const auto pieces = catalog.Pieces(set);
    for (i32 place = 0; place < static_cast<i32>(kWowPlaces); ++place) {
        const u32 piece = pieces[static_cast<usize>(place)];
        const bool other = IsWowHand(place) || place == kShirt || place == kTabard;
        if (other ? !leaveOthers : piece != 0)
            WowPutOn(catalog, worn, place, piece);
    }
    // A set's shoulders are a pair.
    if (pieces[kShoulders] != 0)
        worn.items[kWowLeftShoulder] = 0;
}

void WowUndress(WowWorn& worn) {
    worn.items = {};
    worn.enchants = {};
}

usize WowHeldAt(const Catalog& catalog, const WowWorn& worn, i32 hand) {
    const Wearer* w = At(catalog, worn, hand);
    const bool bow = w && Catalog::InventoryTypeOf(catalog.All(), *w) == kInvBow;
    return hand == kWowOffHand || bow ? 1 : 0;
}

wow::CharacterOutfit WowOutfitOf(const Catalog& catalog, const WowWorn& worn, u32 barred) {
    wow::CharacterOutfit out;
    const auto display = [&](i32 place) {
        return (barred >> std::min(place == kWowLeftShoulder ? kShoulders : place, 31) & 1u) != 0
                   ? 0
                   : catalog.DisplayOf(worn.items[static_cast<usize>(place)]);
    };
    for (i32 place = 0; place < static_cast<i32>(wow::kBodySlots); ++place)
        out.display[static_cast<usize>(place)] = display(place);
    out.leftShoulder = display(kWowLeftShoulder);
    for (const i32 hand : {kWowMainHand, kWowOffHand}) {
        const Wearer* w = At(catalog, worn, hand);
        if (!w)
            continue;
        const u8 inventory = Catalog::InventoryTypeOf(catalog.All(), *w);
        const usize at = WowHeldAt(catalog, worn, hand);
        wow::HeldItem& held = out.held[at];
        held.display = catalog.LookOf(*w).display;
        held.grip = inventory == kInvShield ? 0 : at == 0 ? 1 : 2;
        held.sheathed = worn.sheathed;
        // The game asks a weapon's kind of the item, not of how it is shown.
        held.sheath = wow::SheathPlace(Catalog::SheatheOf(catalog.All(), *w), static_cast<wow::SheathChoice>(worn.sheathe),
                                       catalog.All().Item(*w).kind, Catalog::SubclassOf(catalog.All(), *w));
        if (catalog.All().Item(*w).kind == wow::kItemWeapon)
            held.subclass = static_cast<i8>(Catalog::SubclassOf(catalog.All(), *w));
        if (const wow::EnchantLook* e = catalog.Enchant(worn.enchants[hand == kWowMainHand ? 0 : 1]))
            held.visual = e->visual;
    }
    return out;
}

u16 WowReadyAnimation(const Catalog& catalog, const WowWorn& worn) {
    // AnimationData: Stand, and one a way to hold a weapon.
    enum : u16 { kStand = 0, kReady1H = 26, kReady2H = 27, kReady2HLong = 28, kReadyBow = 29, kReadyRifle = 48 };
    const Wearer* main = At(catalog, worn, kWowMainHand);
    const Wearer* w = main ? main : At(catalog, worn, kWowOffHand);
    if (worn.sheathed || !w || catalog.All().Item(*w).kind != wow::kItemWeapon)
        return kStand;
    switch (Catalog::SubclassOf(catalog.All(), *w)) {
    case kBow:
        return kReadyBow;
    case kGun:
    case kCrossbow:
        return kReadyRifle;
    case kPolearm:
    case kStaff:
    case kSpear:
        return kReady2HLong;
    case kAxe2H:
    case kMace2H:
    case kSword2H:
        // Two of them are held as two one-handers.
        return worn.items[kWowOffHand] != 0 ? kReady1H : kReady2H;
    case kFishingPole:
        return kStand;
    default:
        return kReady1H;
    }
}

// ---- The body --------------------------------------------------------------------

std::string_view WowPlainName(std::string_view name) {
    if (const usize remark = name.find(" ("); remark != std::string_view::npos && remark > 0)
        name = name.substr(0, remark);
    return name;
}

const wow::CustomizationChoice* WowMadeOf(const WowWorn& worn, const wow::CustomizationOption& option) {
    for (const auto& choice : option.choices)
        if (std::binary_search(worn.choices.begin(), worn.choices.end(), choice.id))
            return &choice;
    return nullptr;
}

void WowChoose(WowWorn& worn, const wow::ChrModelInfo& body, const wow::CustomizationOption& option, u32 choice,
               i32 raceBit) {
    std::erase_if(worn.choices, [&](u32 made) {
        return std::any_of(option.choices.begin(), option.choices.end(), [&](const auto& c) { return c.id == made; });
    });
    if (choice == 0)
        return;
    const std::vector<u32> shown = wow::ShownChoices(body, worn.choices, worn.classId, raceBit);
    if (std::find(shown.begin(), shown.end(), choice) == shown.end())
        worn.choices.insert(std::lower_bound(worn.choices.begin(), worn.choices.end(), choice), choice);
}

u32 WowFormOf(std::string_view word) {
    const auto it = std::find_if(kForms.begin(), kForms.end(), [&](const auto& f) { return f.second == word; });
    return it != kForms.end() ? it->first : 0;
}

std::string WowFormWord(u32 form) {
    const auto it = std::find_if(kForms.begin(), kForms.end(), [&](const auto& f) { return f.first == form; });
    return it != kForms.end() ? std::string(it->second) : std::string{};
}

// ---- As text ---------------------------------------------------------------------

std::string WowWords(const Catalog& catalog, const WowWho& who, const WowWorn& worn, const WowBodies& bodies) {
    std::string out;
    const auto say = [&](std::string_view key, std::string_view value = {}) {
        if (!out.empty())
            out += ',';
        out += key;
        if (!value.empty())
            out.append(":").append(value);
    };
    const auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
        return s;
    };
    if (const wow::RosterRace* race = catalog.Roster().Race(who.race)) {
        say("race", lower(race->file));
        say("body", who.sex == 0 ? "1" : "2");
    }
    if (!who.form.empty())
        say("form", who.form);
    if (const wow::RosterClass* cls = catalog.Roster().Class(worn.classId))
        say("class", lower(cls->file));
    for (const wow::ChrModelInfo* body : {bodies.body, bodies.animal}) {
        if (!body)
            continue;
        for (const auto& option : body->options)
            if (const auto* choice = WowMadeOf(worn, option))
                say("option" + std::to_string(option.id), std::to_string(choice->id));
    }
    for (const i32 place : kWowSlotOrder) {
        if (const u32 id = worn.items[static_cast<usize>(place)]; id != 0)
            say(kWowGlyphs[static_cast<usize>(place)], std::to_string(id));
        if (const u32 left = worn.items[kWowLeftShoulder]; place == kShoulders && left != 0)
            say("leftshoulder", std::to_string(left));
        if (IsWowHand(place))
            if (const u32 enchant = worn.enchants[place == kWowMainHand ? 0 : 1]; enchant != 0)
                say(std::string(kWowGlyphs[static_cast<usize>(place)]) + "_enchant", std::to_string(enchant));
    }
    if (worn.sheathed)
        say("sheathed");
    if (worn.sheathe != 0)
        say("sheathe", kSheatheWords[worn.sheathe]);
    return out;
}

WowWho WowWhoOf(const Catalog& catalog, std::string_view words, std::vector<std::string>* issues, const WowWho& from) {
    WowWho who = from;
    std::string kept;
    for (const Word& word : Split(words, kept)) {
        if (word.key == "race") {
            const wow::RosterRace* race = FindRace(catalog, word.value);
            if (race) {
                // Another race stands in its own body.
                if (race->id != who.race)
                    who.form.clear();
                who.race = race->id;
            } else if (issues)
                issues->push_back("no race '" + std::string(word.value) + "'");
        } else if (word.key == "body") {
            if (word.value == "1" || word.value == "2")
                who.sex = word.value == "2" ? 1 : 0;
            else if (issues)
                issues->push_back("body is 1 or 2");
        } else if (word.key == "form") {
            who.form = word.value == "none" ? std::string{} : std::string(word.value);
        }
    }
    return who;
}

WowWorn WowParseWords(const Catalog& catalog, std::string_view words, const WowBodies& bodies,
                      std::vector<std::string>* issues, const WowWorn& from) {
    WowWorn worn = from;
    const auto wrong = [&](std::string issue) {
        if (issues)
            issues->push_back(std::move(issue));
    };
    std::string kept;
    const std::vector<Word> split = Split(words, kept);
    const auto quoted = [](std::string_view s) { return "'" + std::string(s) + "'"; };

    // Who first: a warrior's hands hold more, and a class's words come in any order.
    for (const Word& word : split)
        if (word.key == "class") {
            if (const wow::RosterClass* cls = FindClass(catalog, word.value))
                worn.classId = cls->id;
            else
                wrong("no class " + quoted(word.value));
        } else if (word.whole == "bare") {
            WowUndress(worn);
        } else if (word.key == "set") {
            if (const wow::ItemSet* set = FindSet(catalog, word.value))
                WowPutOn(catalog, worn, *set, /*leaveOthers=*/true);
            else
                wrong("no set " + quoted(word.value));
        }
    WowReadGameText(catalog, words, worn, issues);

    for (const Word& word : split) {
        const std::string_view key = word.key, value = word.value;
        if (key == "race" || key == "body" || key == "form" || key == "class" || key == "set" || word.whole == "bare")
            continue;
        if (const auto place = PlaceOf(key)) {
            const Wearer* w = value == "none" ? nullptr : Find(catalog, value);
            if (value != "none" && !w)
                wrong(std::string(key) + ": no item " + quoted(value));
            else if (w && !catalog.GoesOn(*w, *place, worn.classId))
                wrong(std::string(key) + ": " + quoted(catalog.NameOf(*w)) + " is not worn there");
            else
                WowPutOn(catalog, worn, *place, w ? w->id : 0);
            continue;
        }
        bool enchanted = false;
        for (const i32 hand : {kWowMainHand, kWowOffHand})
            for (const char* end : {"_enchant", "_dye"})
                if (key == std::string(kWowGlyphs[static_cast<usize>(hand)]) + end) {
                    enchanted = true;
                    const wow::EnchantLook* e = value == "none" ? nullptr : FindEnchant(catalog, value);
                    if (value == "none" || e)
                        worn.enchants[hand == kWowMainHand ? 0 : 1] = e ? e->enchantment : 0;
                    else
                        wrong("no enchant look " + quoted(value));
                }
        if (enchanted)
            continue;
        if (word.whole == "sheathed" || word.whole == "unsheathed") {
            worn.sheathed = word.whole == "sheathed";
            continue;
        }
        if (key == "sheathe") {
            const auto it = std::find(kSheatheWords.begin(), kSheatheWords.end(), value);
            if (it != kSheatheWords.end())
                worn.sheathe = static_cast<u8>(it - kSheatheWords.begin());
            else
                wrong("sheathe is default, back, side or hidden");
            continue;
        }
        const wow::ChrModelInfo* of = nullptr;
        const wow::CustomizationOption* option = nullptr;
        // An animal's before the body's of the same name.
        for (const wow::ChrModelInfo* body : {bodies.animal, bodies.body})
            if (body && !option && (option = FindOption(*body, key)))
                of = body;
        if (option) {
            const u32 choice = value == "default" ? 0 : FindChoice(*option, value);
            if (choice != 0 || value == "default")
                WowChoose(worn, *of, *option, choice, of == bodies.animal ? bodies.raceBit : -1);
            else
                wrong(std::string(key) + ": no choice " + quoted(value));
        } else {
            wrong("no word " + quoted(word.whole));
        }
    }
    return worn;
}

std::string WowGameText(const Catalog& catalog, const WowWorn& worn) {
    std::string out(kTextStart);
    const Wearer* main = At(catalog, worn, kWowMainHand);
    // A Legion artifact's two halves are one look there, which none here is.
    const bool artifact = main && Catalog::QualityOf(catalog.All().Item(*main)) == Catalog::Kind::Artifact;
    for (usize i = 0; i < kTextPlaces.size(); ++i) {
        const i32 place = kTextPlaces[i];
        i64 number = 0;
        if (place >= 0)
            number = worn.items[static_cast<usize>(place)];
        else if (place == -1)
            number = artifact ? 0 : -1;
        else
            number = worn.enchants[place == -2 ? 0 : 1];
        out.append(i == 0 ? "" : ",").append(std::to_string(number));
    }
    return out;
}

bool WowReadGameText(const Catalog& catalog, std::string_view text, WowWorn& worn, std::vector<std::string>* issues) {
    const usize at = text.find(kTextStart);
    if (at == std::string_view::npos)
        return false;
    std::array<i64, kTextPlaces.size()> numbers{};
    std::string_view rest = text.substr(at + kTextStart.size());
    usize read = 0;
    for (; read < numbers.size(); ++read) {
        rest = Trim(rest);
        const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), numbers[read]);
        if (error != std::errc{})
            break;
        rest.remove_prefix(static_cast<usize>(end - rest.data()));
        if (read + 1 < numbers.size()) {
            if (rest.empty() || rest.front() != ',')
                break;
            rest.remove_prefix(1);
        }
    }
    if (read != numbers.size()) {
        if (issues)
            issues->push_back("the game's outfit text has 17 numbers");
        return false;
    }
    WowUndress(worn);
    for (usize i = 0; i < numbers.size(); ++i) {
        const i32 place = kTextPlaces[i];
        // The game reads one below nothing as nothing: a hand the other's pairs.
        const u32 id = numbers[i] > 0 && numbers[i] <= 0x7FFFFFFF ? static_cast<u32>(numbers[i]) : 0;
        if (id == 0 || place == -1)
            continue;
        if (place < 0) {
            worn.enchants[place == -2 ? 0 : 1] = catalog.Enchant(id) ? id : 0;
        } else if (const Wearer* w = catalog.All().Wearer(id); w && catalog.GoesOn(*w, place, worn.classId)) {
            WowPutOn(catalog, worn, place, id);
        } else if (issues) {
            issues->push_back("look " + std::to_string(id) + " is not of this install, or not worn there");
        }
    }
    return true;
}

} // namespace whiteout::flakes
