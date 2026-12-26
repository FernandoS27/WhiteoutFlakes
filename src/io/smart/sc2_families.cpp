#include "io/smart/sc2_families.h"

#include <algorithm>
#include <array>
#include <utility>

namespace whiteout::flakes::io {

namespace {

constexpr usize kNone = std::string_view::npos;

/// What a file is of a look, where it is not the look itself.
constexpr std::array<std::string_view, 12> kParts = {"death",    "ragdoll",  "placement", "warpin", "warpout",  "holounit",
                                                     "portrait", "prtmdl",   "birth",     "build",  "detonate", "transit"};
/// Skins and origins that come before the unit's name. Longer ones first.
constexpr std::array<std::string_view, 25> kSkins = {
    "purifier_hologram_warpin", "ai_champion_hologram", "hologram_skin", "blizzcon2017", "blizzcon17",
    "briefingportrait", "frontiers", "purifier", "taldarim", "shakuras", "blackops", "taldarm", "nerazim",
    "carbot", "golden", "shadow", "arcade", "stone", "aiur", "void", "smx1", "smx2", "coop", "dark", "dom"};
/// Words written onto a unit's name with nothing between.
constexpr std::array<std::string_view, 34> kOnto = {
    "mercenary", "upgrade", "hero", "morph", "egg", "cocoon", "spawn", "flyer", "transport", "remastered", "golden",
    "assault", "fighter", "sieged", "tank", "hellbat", "arcade", "taldarim", "purifier", "low", "mp", "xpreward",
    "classic", "female", "open", "empty", "lowered", "detached", "burrow", "unburrowed", "swarm",
    "spirit", "echo", "killsquad"};
/// First words many units have that are none themselves.
constexpr std::array<std::string_view, 21> kNoUnit = {"zerg", "protoss", "terran", "hologram", "ai", "xelnaga", "pickup",
                                                      "infested", "primal", "space", "mirahorner", "moebius", "moebiuslab",
                                                      "jarbanminor", "elsecaro", "korhal", "umojan", "generic", "sc2",
                                                      "warpin", "purifier_hologram"};
/// Files called what the unit was before it got its name, and that. The game's unit
/// data says so: its `Oracle` draws `purifiermp`, and its skins are `oracle_golden`.
constexpr std::array<std::pair<std::string_view, std::string_view>, 12> kOldNames = {{
    {"purifiermp", "oracle"},
    {"snakecaster", "viper"},
    {"symbiote", "broodling"},
    {"swarmhostspawn", "locust"},
    {"tank", "siegetank"},
    {"thorce", "thor"},
    {"thorwrecked", "thor"},
    {"odinwrecked", "odin"},
    {"purifiermatrix", "mothership"},
    {"roboticssupportbay", "roboticsbay"},
    {"protossshield_battery", "shieldbattery"},
    {"hybrid_zerg_advanced", "hybrid"},
}};
/// A name this long is not the start of an unrelated one.
constexpr usize kLongName = 6;

bool Digit(char c) {
    return c >= '0' && c <= '9';
}

template <usize N>
bool StartsWithOne(std::string_view s, const std::array<std::string_view, N>& words) {
    return std::any_of(words.begin(), words.end(), [&](std::string_view word) { return s.starts_with(word); });
}

bool NamesUnit(std::string_view name) {
    return std::find(kNoUnit.begin(), kNoUnit.end(), name) == kNoUnit.end() &&
           std::find(kSkins.begin(), kSkins.end(), name) == kSkins.end();
}

} // namespace

Sc2Name SplitSc2Name(std::string_view stem) {
    usize at = stem.size();
    for (const std::string_view word : kParts)
        for (usize i = stem.find(word, 2); i < at; i = stem.find(word, i + 1))
            if (word != "build" || !stem.substr(i).starts_with("building"))
                at = i;
    usize end = at;
    while (end > 0 && stem[end - 1] == '_')
        --end;
    // `protossbuild` is no part of a protoss.
    if (at == stem.size() || end < 2 || !NamesUnit(stem.substr(0, end)))
        return {stem, {}};
    return {stem.substr(0, end), stem.substr(at)};
}

usize Sc2NumberAt(std::string_view stem) {
    const usize n = stem.size();
    return n > 3 && Digit(stem[n - 1]) && Digit(stem[n - 2]) && stem[n - 3] == '_' && stem[n - 4] != '_' ? n - 3 : n;
}

std::string_view WithoutSc2Skin(std::string_view name, std::string_view* skin) {
    for (const std::string_view word : kSkins)
        if (name.starts_with(word)) {
            std::string_view rest = name.substr(word.size());
            if (!rest.empty() && rest[0] == '_')
                rest.remove_prefix(1);
            if (skin)
                *skin = word;
            return rest;
        }
    return {};
}

void Sc2Words::Learn(std::string_view stem) {
    std::vector<std::string_view> words;
    for (usize i = 0; i < stem.size();) {
        usize end = i;
        while (end < stem.size() && stem[end] != '_' && !Digit(stem[end]))
            ++end;
        if (const std::string_view word = stem.substr(i, end - i);
            word.size() >= 3 && std::find(words.begin(), words.end(), word) == words.end())
            words.push_back(word);
        i = end + 1;
    }
    for (const std::string_view word : words)
        ++seen_[std::string(word)];
}

bool Sc2Words::Known(std::string_view word) const {
    const auto it = seen_.find(std::string(word));
    return it != seen_.end() && it->second > 1;
}

bool Sc2Words::Follows(std::string_view name, std::string_view base, bool loose) const {
    if (name.size() <= base.size() || !name.starts_with(base))
        return false;
    const std::string_view rest = name.substr(base.size());
    if (rest[0] == '_' || Digit(rest[0]) || (rest.size() > 2 && rest.starts_with("ex") && Digit(rest[2])))
        return true;
    if (!loose)
        return false;
    if (base.size() >= kLongName || StartsWithOne(rest, kOnto))
        return true;
    for (usize n = 3; n <= rest.size(); ++n)
        if (Known(rest.substr(0, n)))
            return true;
    return false;
}

void Sc2Families::Add(std::string_view look, u32 place) {
    if (at_.try_emplace(std::string(look), static_cast<u32>(looks_.size())).second)
        looks_.push_back({std::string(look), place});
}

void Sc2Families::Join(u32 family, u32 into) {
    for (Look& look : looks_)
        if (look.family == family)
            look.family = into;
}

void Sc2Families::Make() {
    // A first word several share is a family too, though none is called just that:
    // there is an `oracle_golden` and an `oracle_taldarim`, and no `oracle`.
    std::unordered_map<std::string, u32> firsts;
    for (const Look& look : looks_)
        if (const usize cut = look.name.find('_'); cut != kNone && cut >= 3)
            ++firsts[look.name.substr(0, cut)];
    const usize files = looks_.size();
    std::vector<Look> made;
    for (const auto& [name, count] : firsts) {
        if (at_.count(name) != 0 || !NamesUnit(name))
            continue;
        const bool more = count > 1 || std::any_of(looks_.begin(), looks_.end(), [&](const Look& look) {
            return look.name.size() > name.size() && look.name.starts_with(name) &&
                   StartsWithOne(std::string_view(look.name).substr(name.size()), kOnto);
        });
        // `dark_templar_pylon` is no reason for a family of the dark, and
        // `spider_a` for none where a shorter name has them already.
        const bool taken = std::any_of(looks_.begin(), looks_.end(), [&](const Look& look) {
            return NamesUnit(look.name) && words_->Follows(name, look.name, true);
        });
        if (more && !taken)
            made.push_back({name, 0, 0, false});
    }
    looks_.insert(looks_.end(), made.begin(), made.end());
    std::sort(looks_.begin(), looks_.end(), [](const Look& a, const Look& b) {
        return a.name.size() != b.name.size() ? a.name.size() < b.name.size() : a.name < b.name;
    });
    at_.clear();
    for (u32 i = 0; i < looks_.size(); ++i) {
        at_.emplace(looks_[i].name, i);
        looks_[i].family = i;
    }
    // Where most of a family that has no model of its own are.
    if (looks_.size() != files)
        for (Look& family : looks_)
            if (!family.file) {
                i32 balance = 0;
                for (const Look& look : looks_)
                    if (look.file && look.name.starts_with(family.name))
                        balance += look.place == 0 ? 1 : -1;
                family.place = balance >= 0 ? 0 : 1;
            }

    // A look goes to the shortest name it goes on from. What is written onto a
    // unit's name is only its own among units: a `ghostacademy` is no ghost.
    const auto goesOn = [&](std::string_view name, const Look& look, const Look& from) {
        return words_->Follows(name, from.name, look.place == from.place);
    };
    for (u32 i = 0; i < looks_.size(); ++i) {
        if (!NamesUnit(looks_[i].name))
            continue;
        for (u32 f = 0; f < i; ++f)
            if (looks_[f].family == f && NamesUnit(looks_[f].name) && goesOn(looks_[i].name, looks_[i], looks_[f])) {
                looks_[i].family = f;
                break;
            }
    }
    for (u32 i = 0; i < looks_.size(); ++i)
        looks_[i].heads = looks_[i].family == i && NamesUnit(looks_[i].name);
    for (const auto& [old, name] : kOldNames) {
        const auto was = at_.find(std::string(old)), is = at_.find(std::string(name));
        if (was == at_.end() || is == at_.end())
            continue;
        const u32 family = looks_[is->second].family;
        for (Look& look : looks_)
            if (look.name == old || words_->Follows(look.name, old, true))
                look.family = family;
        looks_[was->second].heads = true;
        // Its portrait has the unit's name.
        if (!looks_[is->second].file)
            is->second = was->second;
    }
    // Then those whose skin comes first: `hologram_skin_adept`, `arcadecarrier`.
    // The dark have units of their own, which skins of theirs tell: `darkcolossus`
    // is a colossus, and `darkarchon` no archon.
    std::vector<u32> size(looks_.size(), 0);
    for (const Look& look : looks_)
        ++size[look.family];
    for (const bool apart : {true, false})
        for (u32 i = 0; i < looks_.size(); ++i) {
            const Look& look = looks_[i];
            if (look.family != i || !look.file)
                continue;
            std::string_view skin;
            const std::string_view rest = WithoutSc2Skin(look.name, &skin);
            if (rest.empty() || (look.name[skin.size()] == '_') != apart || (!apart && skin == "dark" && size[i] > 1))
                continue;
            for (u32 f = 0; f < looks_.size(); ++f) {
                const Look& to = looks_[f];
                if (to.family == i || (rest != to.name && (!to.heads || !goesOn(rest, look, to))))
                    continue;
                if (std::string_view word; !WithoutSc2Skin(to.name, &word).empty() && to.name[word.size()] == '_')
                    continue;
                size[to.family] += size[i];
                size[i] = 0;
                looks_[i].heads = false;
                Join(i, to.family);
                break;
            }
        }
}

u32 Sc2Families::Find(std::string_view name) const {
    const auto it = at_.find(std::string(name));
    return it == at_.end() || !looks_[it->second].file ? kNoLook : it->second;
}

u32 Sc2Families::LookOf(std::string_view name) const {
    for (u32 i = static_cast<u32>(looks_.size()); i-- > 0;)
        if (looks_[i].file && (looks_[i].name == name || words_->Follows(name, looks_[i].name, true)))
            return i;
    return kNoLook;
}

u32 Sc2Families::FamilyOf(std::string_view name) const {
    for (std::string_view rest = name; !rest.empty(); rest = WithoutSc2Skin(rest))
        for (u32 i = static_cast<u32>(looks_.size()); i-- > 0;)
            if (looks_[i].heads && (looks_[i].name == rest || words_->Follows(rest, looks_[i].name, true)))
                return looks_[i].family;
    return kNoLook;
}

} // namespace whiteout::flakes::io
