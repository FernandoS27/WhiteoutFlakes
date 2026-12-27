#if WDX_ENABLE_D4

// The effects of what a player wears, rides and buys. Such names have the code of the
// thing, `mace_stor042`, and the game knows how it is called.

#include "io/smart/d4/effects_rules.h"

#include "io/smart/name_pattern.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

constexpr EffectLevels kEmotes{"Effects", "Cosmetics", "Emotes"};
constexpr EffectLevels kPets{"Effects", "Cosmetics", "Pets and wings"};
constexpr EffectLevels kTrophies{"Effects", "Cosmetics", "Mount trophies"};

const NamePattern& ClassCode() {
    static const NamePattern code(R"(^(bar|dru|nec|rog|sor|spi|pal|war|glo|gam)(\d{3})$)");
    return code;
}
const NamePattern& StoreCode() {
    static const NamePattern code(
        R"(^(stor|store|uniq|amor|dlux|chal|legn|lgnd|norm|prom|epic|cosm|sttor|tor|gam|armr|s)?(\d{2,3})(b?)$)");
    return code;
}
std::string_view ClassOfStoreCode(std::string_view code) {
    const std::string_view known = ClassOfCode(code);
    return known.empty() ? "All classes" : known;
}

template <usize N>
bool IsAmong(std::string_view word, const std::string_view (&list)[N]) {
    return std::find(std::begin(list), std::end(list), word) != std::end(list);
}
std::string_view WithoutZeros(std::string_view number) {
    return number.substr(std::min(number.find_first_not_of('0'), number.size()));
}
bool BeginsWithLetter(std::string_view low) {
    return !low.empty() && low[0] >= 'a' && low[0] <= 'z';
}
/// The code of something in the shop; some leave out its letters.
std::string WholeCode(std::string_view low) {
    return BeginsWithLetter(low) ? std::string(low) : EffectText("stor", low);
}
/// @brief The tokens whose place and small letters @p keep likes.
template <typename Keep>
std::vector<std::string> Only(const EffectTokens& name, Keep&& keep) {
    std::vector<std::string> out;
    for (usize i = 0; i < name.Size(); ++i)
        if (keep(i, std::string_view(name.low[i])))
            out.push_back(name.raw[i]);
    return out;
}

const EffectWeapon* WeaponOf(std::string_view low) {
    static const std::unordered_map<std::string_view, const EffectWeapon*> kKnown = [] {
        std::unordered_map<std::string_view, const EffectWeapon*> out;
        for (const EffectWeapon& weapon : kEffectWeapons)
            for (const std::string_view word : SplitAt(weapon.words, " "))
                out.emplace(word, &weapon);
        return out;
    }();
    const auto it = kKnown.find(low);
    return it == kKnown.end() ? nullptr : it->second;
}
/// How the items spell a kind of weapon.
std::string_view WeaponOfItems(std::string_view low) {
    static constexpr std::string_view kSpelled[][2] = {
        {"offhandsorc", "offhandssorc"},
        {"offhandsfocus", "offhandfocus"},
        {"offhandsnec", "offhandsnecro"},
        {"offhands", "offhandfocus"},
        {"swrod", "sword"},
        {"towhandmace", "twohandmace"},
        {"twohandedsword", "twohandsword"},
        {"twohandedsorcstaff", "twohandsorcstaff"},
        {"twohandsorcstuff", "twohandsorcstaff"},
        {"twohandquaterstaff", "twohandquarterstaff"},
    };
    for (const auto& [wrong, right] : kSpelled)
        if (low == wrong)
            return right;
    return low;
}

} // namespace

bool IsEffectStoreCode(std::string_view low) {
    return StoreCode().Starts(low);
}
bool IsEffectClassCode(std::string_view low) {
    return ClassCode().Starts(low);
}

/// `legendary_sorc_141_buff`, `2HSword_Unique_Barb_002`, `orb_defensive_rogue_001`.
std::optional<EffectPlace> EffectRules::ItemPower(const EffectTokens& name) const {
    static constexpr std::string_view kLegendary[] = {"legendary", "legnedary", "lengendary", "legendar",
                                                      "vfxlegendary"};
    static constexpr std::string_view kOrbs[] = {"defensive", "offensive", "rare", "utility"};
    static constexpr std::string_view kSlots[] = {
        "1haxe", "1hmace", "1hsword",  "2haxe", "2hmace", "2hstaff", "2hsword", "amulet", "boots", "bow",
        "chest", "crossbow", "cub2",   "gloves", "helm",  "legs",    "mace2h",  "pants",  "ring",  "shield"};
    static constexpr std::string_view kMoreSlots[] = {
        "1hdagger",  "2hbow",    "2hglaive", "2hquarterstaff", "focus",    "wand",      "1hwand",
        "2hpolearm", "1hscythe", "2hscythe", "1hfocus",        "1hshield", "2hcrossbow"};
    static constexpr std::string_view kPrefixes[] = {"", "x1_", "x2_"};
    static const NamePattern numbered(R"(^\d{2,3}[a-z]?$)");

    const auto& low = name.low;
    for (usize i = 0; i < std::min<usize>(low.size(), 4) && i + 1 < low.size(); ++i) {
        const bool isLegendary = IsAmong(low[i], kLegendary), isUnique = low[i] == "unique";
        if (!isLegendary && !isUnique && !(i != 0 && low[i - 1] == "orb" && IsAmong(low[i], kOrbs)))
            continue;
        const std::string& owner = low[i + 1];
        const int ofClass = EffectClassOf(owner);
        usize at = i + 1;
        while (at < std::min(i + 5, low.size()) && !numbered.Starts(low[at]))
            ++at;
        const bool hasNumber = at < std::min(i + 5, low.size());
        if (!hasNumber && ofClass < 0 && !isUnique)
            continue;
        const std::string number = hasNumber ? low[at] : std::string();

        std::string title;
        if (isUnique) {
            const std::string_view slot = i != 0 && IsAmong(low[i - 1], kSlots) ? low[i - 1] : std::string_view();
            const auto find = [&](std::string_view prefix, std::string_view of) {
                if (title.empty())
                    title = NameIn(EffectText("item_", prefix, of, "_unique_", owner, "_", number));
            };
            for (const std::string_view prefix : kPrefixes) {
                if (!slot.empty())
                    find(prefix, slot);
                else if (hasNumber)
                    for (const std::string_view of : kSlots)
                        find(prefix, of);
                for (const std::string_view of : kMoreSlots)
                    find(prefix, of);
            }
        } else if (isLegendary) {
            const std::string of = EffectText("legendary_", owner, "_", number);
            for (const std::string& list : {EffectText("power_", of), EffectText("power_x1_", of),
                                            EffectText("power_", of, "_x1"), EffectText("power_", of, "_x2")})
                if (title.empty())
                    title = NameIn(list);
            if (title.empty()) { // The affix has the name: `of Burning Rage`, `Accelerating`.
                static constexpr std::string_view kShort[][2] = {
                    {"barbarian", "barb"}, {"necromancer", "necro"}, {"sorcerer", "sorc"}, {"all", "generic"}};
                std::string_view spelled = owner;
                for (const auto& [full, brief] : kShort)
                    if (owner == full)
                        spelled = brief;
                for (const std::string_view who : {std::string_view(owner), spelled})
                    for (const std::string_view prefix : kPrefixes) {
                        if (title.empty())
                            title = NameIn(EffectText("affix_", prefix, "legendary_", who, "_", number));
                        if (title.empty())
                            title = NameIn(EffectText("affix_legendary_", who, "_", number, "_",
                                                      prefix.empty() ? "x1" : prefix.substr(0, 2)));
                    }
                if (!title.empty())
                    title = Lower(title).starts_with("of ") ? "Aspect " + title : title + " Aspect";
            }
        }
        const std::string_view what = isUnique ? "Unique item" : isLegendary ? "Legendary power" : "Malignant orb";
        if (title.empty())
            title = hasNumber ? EffectText(what, " ", WithoutZeros(number)) : EffectText("Unnamed ", Lower(what), "s");
        EffectPlace place;
        place.levels = {"Skills", ofClass < 0 ? "All classes" : kEffectClasses[static_cast<usize>(ofClass)].name, {}};
        place.heading = isUnique ? "Unique items" : isLegendary ? "Legendary powers" : "Malignant hearts";
        place.thing = std::move(title);
        place.pieces = PiecesFrom(name.raw, hasNumber ? at + 1 : i + 2);
        place.key = EffectText(what, std::string_view(owner).substr(0, 3), number);
        return place;
    }
    return std::nullopt;
}

std::optional<EffectPlace> EffectRules::Cosmetic(EffectTokens name) const {
    if (std::any_of(name.low.begin(), name.low.end(),
                    [](const std::string& low) { return low.find("emote") != std::string::npos; })) {
        const std::string flat = name.Joined(0, name.Size(), "_");
        // One emote of a season, made of the effects of every class.
        static const NamePattern ofSeason(R"(_emote_stor_s0?(\d+)_0?(\d+)$)");
        if (const auto m = ofSeason.Find(flat)) {
            name.raw.resize(name.Size() - 4);
            return EffectPlace{kEmotes, "All classes", EffectText("Season ", (*m)[1], " emote ", (*m)[2]),
                               {{}, std::move(name.raw)}, EffectText("emotes", (*m)[1], (*m)[2])};
        }
        // `sorM_emotes_025`
        static const NamePattern ofClass(
            R"(^(emotes?_)?(bar|dru|nec|rog|sor|spi|pal|war)(b|id|ro|ue|c)?[mf]?_(emotes?_)?(stor_?)?(\d{3})(?=_|$))");
        if (const auto m = ofClass.FindAtStart(flat)) {
            const auto taken = std::count((*m)[0].begin(), (*m)[0].end(), '_') + 1;
            std::vector<std::string> raw = {"emote", EffectText((*m)[2], (*m)[6])};
            for (std::string& token : name.From(static_cast<usize>(taken)))
                raw.push_back(std::move(token));
            name = EffectTokens(std::move(raw));
        }
    }
    for (const auto rule : {&EffectRules::OfWeapon, &EffectRules::OfArmor, &EffectRules::OfStoreCode,
                            &EffectRules::OfMount, &EffectRules::OfPet})
        if (auto place = (this->*rule)(name))
            return place;
    return std::nullopt;
}

/// `twoHandMace_stor042_flame`
std::optional<EffectPlace> EffectRules::OfWeapon(const EffectTokens& name) const {
    const auto& low = name.low;
    for (usize i = 0; i < std::min<usize>(low.size(), 4); ++i) {
        const EffectWeapon* weapon = WeaponOf(low[i]);
        if (!weapon)
            continue;
        for (const usize at : {i + 1, i - 1, i - 2}) { // Below 0 is past the end, too.
            if (at >= low.size() || !(StoreCode().Starts(low[at]) || ClassCode().Starts(low[at])))
                continue;
            const bool ofClass = ClassCode().Starts(low[at]);
            if (ofClass && low[0].starts_with("emote"))
                return std::nullopt;
            const std::string code = WholeCode(low[at]);
            const std::string_view kind = WeaponOfItems(low[i]);
            std::string title;
            if (!ofClass)
                for (const std::string_view list : {"item_", "storeproduct_"})
                    if (title.empty())
                        title = NameIn(EffectText(list, kind, "_", code));
            if (title.empty()) {
                std::string number = code;
                std::erase_if(number, [](char c) { return c < '0' || c > '9'; });
                title = EffectText(weapon->one, " ", WithoutZeros(number));
            }
            auto label = Only(name, [&](usize k, std::string_view l) { return k != i && k != at && l != "stor"; });
            return EffectPlace{{"Effects", "Cosmetics", "Weapons"}, std::string(weapon->name), std::move(title),
                               {{}, std::move(label)}, EffectText(kind, code)};
        }
    }
    return std::nullopt;
}

/// `barM_stor204_HLM`
std::optional<EffectPlace> EffectRules::OfArmor(const EffectTokens& name) const {
    static const NamePattern wearer(
        R"(^(bar|dru|nec|rog|sor|spi|pal|war|barb|druid|necro|rogue|sorc|sorcerer|spif|warlock)([mf]?)$)");
    const auto& low = name.low;
    for (usize i = 0; i < std::min<usize>(low.size(), 3) && i + 1 < low.size(); ++i) {
        const auto m = wearer.FindAtStart(low[i]);
        const auto code = m ? StoreCode().FindAtStart(low[i + 1]) : std::nullopt;
        if (!code || (low[i].size() > 4 && (*m)[2].empty() && i + 2 >= low.size()))
            continue;
        const std::string_view who = (*m)[1].substr(0, 3), number = (*code)[2];
        std::string title;
        for (const std::string_view list :
             {"storeproduct_bundle_harmor_", "storeproduct_harmor_", "storeproduct_bundle_bparmor_"})
            if (title.empty())
                title = NameIn(EffectText(list, who, "_stor", number));
        const std::string heading(ClassOfStoreCode(who));
        if (title.empty())
            title = EffectText(heading, " armor ", WithoutZeros(number));
        return EffectPlace{{"Effects", "Cosmetics", "Armor"}, heading, std::move(title),
                           {{}, name.From(i + 2)}, EffectText(who, "armor", number)};
    }
    return std::nullopt;
}

/// `portal_glo025_stor`, `emote_bar034_stor`, `headstone_glo010`, `trophy_glo034`.
std::optional<EffectPlace> EffectRules::OfStoreCode(const EffectTokens& name) const {
    static constexpr std::string_view kOwnWords[] = {
        "stor",   "emote",  "emot",    "emotes", "emotre",    "emore",        "portal", "townportal",
        "portla", "porta",  "lportal", "trophy", "headstone", "headstoneion", "x2",     "ea"};
    const auto& low = name.low;
    for (usize i = 0; i < std::min<usize>(low.size(), 5); ++i) {
        const auto m = ClassCode().FindAtStart(low[i]);
        if (!m)
            continue;
        const auto says = [&](std::string_view what) {
            return std::any_of(low.begin(), low.begin() + static_cast<std::ptrdiff_t>(std::min(i + 3, low.size())),
                               [&](const std::string& each) { return each.find(what) != std::string::npos; });
        };
        std::string_view kind;
        EffectLevels levels = kEmotes;
        std::string lists[3];
        const auto list = [&](std::string_view prefix, std::string_view end = "_stor") {
            return EffectText(prefix, low[i], end);
        };
        if (says("headstone")) {
            kind = "headstone", levels.last = "Headstones";
            lists[0] = list("storeproduct_headstone_"), lists[1] = list("actor_headstone_");
        } else if (says("trophy")) {
            kind = "trophy", levels = kTrophies;
            lists[0] = list("storeproduct_trophy_"), lists[1] = list("item_trophy_");
        } else if (says("portal")) {
            kind = "portal", levels.last = "Town portals";
            lists[0] = list("portal_portal_"), lists[1] = list("storeproduct_portal_"),
            lists[2] = list("portal_portal_", "_stor_01");
        } else if (says("emot") || !low[i].starts_with("glo")) {
            kind = "emote";
            lists[0] = list("emote_emote_"), lists[1] = list("storeproduct_emote_");
        } else {
            continue;
        }
        std::string title;
        for (const std::string& each : lists)
            if (title.empty() && !each.empty())
                title = NameIn(each);
        const std::string who(ClassOfStoreCode((*m)[1]));
        if (title.empty())
            title = EffectText(who, " ", kind, " ", WithoutZeros((*m)[2]));
        auto own = Only(name, [&](usize k, std::string_view l) { return k != i && !IsAmong(l, kOwnWords); });
        EffectPlace place{levels, kind == "portal" ? title : who, title, {}, EffectText(kind, low[i])};
        if (kind == "trophy" || kind == "headstone")
            place.pieces.label = std::move(own);
        else
            place.pieces = PiecesFrom(own, 0);
        return place;
    }
    return std::nullopt;
}

/// `mnt_stor008_cat`, `mnt_uniq36_trophy`, `mnt_amor225_horse_stor`.
std::optional<EffectPlace> EffectRules::OfMount(const EffectTokens& name) const {
    static constexpr std::string_view kBegins[] = {"mnt", "mount", "vfx", "mountarmor"};
    static constexpr std::string_view kKinds[] = {"trophy", "cat", "horse", "chimera", "bear", "wolf"};
    static constexpr std::string_view kAsked[] = {"horse", "cat", "chimera", "trophy"};
    static const NamePattern numbered(R"(^(armor|amor|uniq|dlux|chal|legn|prom|dtp|tour|pvp|crft)[a-z]*\d+$)");
    const auto& low = name.low;
    if (!IsAmong(low[0], kBegins) && !(low.size() > 1 && (low[1] == "mnt" || low[1] == "mount")))
        return std::nullopt;
    usize at = 0;
    while (at < std::min<usize>(low.size(), 4) && !StoreCode().Starts(low[at]) && !numbered.Starts(low[at]))
        ++at;
    const auto begin = low.begin(), found = begin + static_cast<std::ptrdiff_t>(at);
    if (at >= std::min<usize>(low.size(), 4) || (low[0] != "mount" && std::find(begin, found, "mnt") == found))
        return std::nullopt;

    const std::string code = WholeCode(low[at]);
    const auto isOf = [&](std::string_view kind) {
        return std::any_of(found, low.end(), [&](const std::string& each) { return each.starts_with(kind); });
    };
    const auto known = std::find_if(std::begin(kKinds), std::end(kKinds), isOf);
    const std::string_view kind = known == std::end(kKinds) ? std::string_view() : *known;
    std::string title;
    for (const std::string_view asked : kind.empty() ? std::span<const std::string_view>(kAsked)
                                                     : std::span<const std::string_view>(&kind, 1)) {
        const std::string of = EffectText("mnt_", code, "_", asked);
        for (const std::string& list : {EffectText("item_", of), EffectText("actor_", of),
                                        EffectText("item_", of, "_stor"), EffectText("storeproduct_", of)})
            if (title.empty())
                title = NameIn(list);
    }
    auto own = Only(name, [&](usize k, std::string_view l) {
        return k > at && l != "stor" && (kind.empty() || !l.starts_with(kind));
    });
    if (kind == "trophy")
        return EffectPlace{kTrophies, code.starts_with("stor") ? "Store" : "Found in the game",
                           title.empty() ? EffectText("Mount trophy ", code) : std::move(title),
                           {{}, std::move(own)}, EffectText("trophy", code)};
    return EffectPlace{{"Effects", "Cosmetics", "Mounts"},
                       kind == "cat"       ? "Cats"
                       : kind == "horse"   ? "Horses"
                       : kind == "chimera" ? "Chimeras"
                                           : "Other mounts",
                       title.empty() ? EffectText("Mount ", code) : std::move(title), PiecesFrom(own, 0),
                       EffectText("mnt", code, kind)};
}

/// `cmp_stor011_wolf`
std::optional<EffectPlace> EffectRules::OfPet(const EffectTokens& name) const {
    const auto& low = name.low;
    if (low[0] != "cmp" || low.size() < 2)
        return std::nullopt;
    const bool hasCode = StoreCode().Starts(low[1]) || low[1].starts_with("base");
    const std::string_view kind = low.size() > 2 ? std::string_view(low[2]) : std::string_view();
    std::string title;
    if (hasCode)
        title = NameIn(EffectText("actor_cmp_", low[1], "_", kind));
    if (title.empty())
        title = EffectText("Pet ", words_.Title(words_.Cut(name.raw[hasCode && low.size() > 2 ? 2 : 1])));
    EffectPieces pieces = PiecesFrom(name.raw, 2);
    if (hasCode && !pieces.stem.empty()) // The kind.
        pieces.stem.erase(pieces.stem.begin());
    return EffectPlace{kPets, std::nullopt, std::move(title), std::move(pieces), EffectText("cmp", low[1], kind)};
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
