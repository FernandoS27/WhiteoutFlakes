#include "io/smart/wow/effects_places.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <unordered_map>

namespace whiteout::flakes::io::wow::smart {

namespace {

/// What the files of an instance of the journal begin with.
struct InstanceRow {
    u32 instance;
    std::string_view words;
};
constexpr InstanceRow kInstances[] = {
    // Up to Wrath of the Lich King
    {742, "nefarian nefarianflamebreath"},
    {744, "cthuneeyeattack"},
    {750, "archimonde"},
    {751, "illidan"},
    {752, "sunwell"},
    {754, "naxxramas naxxramasstrike"},
    {758, "icecrown icecrownraid bloodqueen lichking"},
    {759, "ulduar kologarn yoggsaron"},
    {760, "onyxia"},
    {281, "nexus"},
    {285, "utgarde"},
    // Cataclysm
    {68, "vortexpinnacle"},
    {72, "chogall"},
    {73, "nefarian"},
    {78, "firelands firelandssky alysrazor"},
    {187, "deathwing dragonsoul"},
    // Mists of Pandaria
    {330, "shekzeer"},
    {362, "durumu horridon jinrokh leishen tortos"},
    {369, "blackfuse garrosh immerseus juggernaut malkorok nazgrim norushen paragon paragons shaofpride"},
    // Warlords of Draenor
    {457, "blackhand foundry gruul ironmaiden oregorger"},
    {476, "skyreach"},
    {477, "highmaul highmaulraid tectus"},
    {537, "nerzhul"},
    {547, "auchindoun"},
    {669, "archimonde corruptederedar felbreaker fellord gorefiend kilrogg mannoroth soulboundconstruct"},
    // Legion
    {707, "cordana"},
    {716, "eyeofazshara"},
    {721, "godking hymdall hyrja odyn"},
    {727, "helya"},
    {740, "blackrook"},
    {768, "cenarius nightmare pestilencedragon"},
    {786, "guldan guldanencounter nightborn suramarraid"},
    {860, "karazhan"},
    {861, "kvaldir"},
    {875, "fallenavatar feltitan kiljaeden tombofsargeras"},
    {900, "domatrax"},
    {945, "lura seatofthetriumvirate zuraal"},
    {946, "aggramar antorus deathtitan eonar portalkeeper shivarracoven varimathras"},
    // Battle for Azeroth
    {968, "priestessalunza volkaal yazma"},
    {1001, "councilocaptains freehold harlansweete skycapnkragg"},
    {1002, "toldagor"},
    {1030, "sethraliss templeofsethraliss"},
    {1031, "bloodgod discboss mother motherload mythrax taloc uldir"},
    {1036, "shrineofthestorm"},
    {1041, "kingsrest"},
    {1176, "jaina mekkatorque rastakhan vaultguardian zuldazarraid"},
    {1177, "shrineraid"},
    {1178, "kingmecha mechagon tonks"},
    {1179, "azshara deepsea nagacouncil nazjatarraid orgozoa theeternalpalace"},
    {1180, "darkhound ilgynothreborn nyalotha nzoth nzothmental nzothraid obsidiandestroyer visions wrathion"},
    // Shadowlands
    {1184, "tirnascithe"},
    {1185, "hallsofatonement"},
    {1187, "theaterofpain"},
    {1190, "raid1"},
    {1193, "domination raid2"},
    {1194, "brokercity tazaveshtheveiledmarket"},
    {1195, "raid3 sepulcher"},
    // Dragonflight
    {1196, "brackenhide"},
    {1197, "uldamanlegacyoftyr"},
    {1198, "nokhud"},
    {1199, "neltharus"},
    {1200, "broodkeeper voti"},
    {1201, "algethar"},
    {1202, "rubylifepools"},
    {1203, "azurevault"},
    {1204, "hallsofinfusion"},
    {1207, "amirdrassil"},
    {1208, "aberrus"},
    {1209, "bronzedungeon timeways"},
    // The War Within
    {1210, "darkflamecleft"},
    {1267, "prioryofthesacredflame"},
    {1268, "therookery"},
    {1269, "thestonevault"},
    {1270, "thedawnbreaker"},
    {1271, "arakaracityofechoes"},
    {1272, "cinderbrew cinderbrewmeadery"},
    {1273, "nerubarpalace"},
    {1296, "undermine undermineraid"},
    {1298, "operationfloodgate"},
    {1302, "manaforge manaforgeomega"},
    {1303, "ecodomealdani"},
    {71, "grimbatol"},
    // Midnight
    {1300, "magistersterrace"},
    {1304, "murderrow"},
    {1307, "thevoidspire"},
    {1308, "marchonqueldanas"},
    {1309, "theblindingvale"},
    {1311, "denofnalorakk"},
    {1313, "voidscararena"},
    {1314, "thedreamrift"},
    {1316, "nexuspointxenas"},
    {1320, "ulatekraid ulatekwall"},
    {1322, "altaroffangs"},
};

constexpr EffectZone kZones[] = {
    {"Teldrassil and Darnassus", 0, false, "teldrassil"},
    {"Stormwind", 0, false, "stormwind"},
    {"Orgrimmar", 0, false, "orgrimmar"},
    {"Zangarmarsh", 1, false, "zangarmarsh"},
    {"Dalaran", 2, false, "dalaran"},
    {"Proving Grounds", 4, true, "provinggrounds"},
    {"Garrison", 5, true, "garrison"},
    {"Argus", 6, false, "argus vindicaar"},
    {"Highmountain", 6, false, "highmountain"},
    {"Suramar", 6, false, "nightborne suramar"},
    {"Legion Invasions", 6, true, "legioninvasion"},
    {"Drustvar", 7, false, "drustvar"},
    {"Nazjatar", 7, false, "nazjatar"},
    {"Nazmir", 7, false, "nazmir"},
    {"Tiragarde and Kul Tiras coast", 7, false, "kultiran kultiras"},
    {"Vol'dun", 7, false, "voldun"},
    {"Zuldazar", 7, false, "zuldazar"},
    {"Island Expeditions", 7, true, "islands"},
    {"Warfronts", 7, true, "warfronts"},
    {"Ardenweald", 8, false, "ardenweald"},
    {"Bastion", 8, false, "bastion"},
    {"Korthia", 8, false, "korthia"},
    {"Maldraxxus", 8, false, "maldraxxus"},
    {"Oribos", 8, false, "oribos"},
    {"K'aresh", 10, false, "karesh"},
};

/// Words of bosses and places that are the names of quite other effects too.
constexpr std::string_view kCommon =
    "spell target generic missile impact water fire frost shadow arcane nature holy void fel light storm blood death "
    "stone earth golden silver council lord lady high king queen prince captain champion commander general guardian "
    "master raid dungeon class test rune custom visual element twilight explosion horde alliance ancient burning "
    "spirit soul crystal beast dragon demon eternal serpent warlord iron steel black white crimson venom plague bone "
    "flame flames ghost warden keeper hand hungering echo infinite lightning thunder corrupted hunter tree treant "
    "gate caster pack raiders restless heart bandit heads security engine unit sisters moon maiden maidens hellfire "
    "hellfirecitadel fear fill mantid sha explosion hurricane portal mageportal engy nova fireworks immolate "
    "weaponenchant target legion suramar voldun warfronts herald nazmir drustvar kultiras energy large small green "
    "blue shaman darkheart shield smoke wave wind wing storms burrow massive constellations crane";

bool IsCommon(std::string_view word) {
    static const WordRow kRow[] = {{1, kCommon}};
    static const WordTable kTable(kRow);
    return kTable.Find(word) != nullptr;
}

std::string_view WithoutThe(std::string_view text) {
    return text.starts_with("the") ? text.substr(3) : text;
}

std::string FamilyOf(std::string_view first, std::string_view second, u32 expansion) {
    std::string key(first);
    key += ' ';
    key += second;
    key += static_cast<char>('A' + (expansion <= 2 ? 0 : expansion));
    return key;
}

std::pair<u32, u32> Most(const std::map<u32, u32>& votes) {
    const auto it =
        std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return it == votes.end() ? std::pair<u32, u32>() : std::pair<u32, u32>(*it);
}

} // namespace

EffectPlaces::EffectPlaces(const Journal& journal, const SpellBook& spells, const Vocabulary& vocabulary)
    : journal_(journal), spells_(spells), vocabulary_(vocabulary) {
    for (const Journal::Instance& instance : journal.instances)
        instances_.push_back({Squeezed(instance.name), {}, {}, instance.id, 0, instance.expansion});
    for (const Journal::Encounter& encounter : journal.encounters) {
        const Journal::Instance* instance = journal.FindInstance(encounter.instance);
        if (!instance)
            continue;
        Named made{Squeezed(encounter.name), {}, {}, encounter.instance, encounter.id, instance->expansion};
        for (const std::string_view word : PartsOf(encounter.name, " ,"))
            made.words.push_back(Squeezed(word));
        for (usize from = 0; from < made.words.size(); ++from) {
            std::string run = made.words[from];
            for (usize to = from + 1; to < made.words.size(); ++to)
                made.runs.push_back(run += made.words[to]);
        }
        encounters_.push_back(std::move(made));
    }
    std::ranges::stable_sort(encounters_, {}, &Named::instance);
}

void EffectPlaces::Hear(const EffectName& name, u32 expansion, std::span<const SpellUse> users) {
    if (name.core.empty() || IsCommon(name.core[0]))
        return;
    // What so many spells show is nobody's own.
    constexpr usize kMany = 80;
    std::set<u32> encounters, instances;
    if (users.size() <= kMany)
        for (const SpellUse& use : users)
            for (const u32 id : spells_.EncountersOf(use.spell))
                if (const Journal::Encounter* encounter = journal_.FindEncounter(id))
                    if (const Journal::Instance* instance = journal_.FindInstance(encounter->instance);
                        instance && SameExpansion(instance->expansion, expansion)) {
                        encounters.insert(id);
                        instances.insert(instance->id);
                    }
    const auto hear = [&](std::string_view second) {
        Votes& votes = votes_[FamilyOf(name.core[0], second, expansion)];
        ++votes.files;
        votes.marked += name.expansion != 0;
        votes.heard += !instances.empty();
        for (const u32 id : encounters)
            ++votes.encounters[id];
        for (const u32 id : instances)
            ++votes.instances[id];
    };
    hear({});
    if (name.core.size() > 1)
        hear(name.core[1]);
}

void EffectPlaces::Close() {
    for (const auto& [family, votes] : votes_) {
        if (votes.files < 3)
            continue;
        // An ordinary word, or files without the mark of an expansion, need a clear majority.
        const bool ordinary = vocabulary_.CountOf(std::string_view(family).substr(0, family.find(' '))) > 60;
        const bool marked = votes.marked * 2 > votes.files;
        const u32 least = ordinary ? 3 : marked ? 2 : 4, percent = ordinary ? 60 : marked ? 30 : 40;
        const auto [instance, forInstance] = Most(votes.instances);
        const auto [encounter, forEncounter] = Most(votes.encounters);
        if (votes.heard >= least && votes.heard * 100 >= percent * votes.files &&
            forInstance * 100 >= votes.heard * 66)
            verdicts_[family] = {instance, forEncounter * 10 >= votes.heard * 6 ? encounter : 0};
    }
    votes_.clear();
}

EffectPlaces::Verdict EffectPlaces::VerdictOf(std::string_view first, std::string_view second, u32 expansion) const {
    const auto it = verdicts_.find(FamilyOf(first, second, expansion));
    return it == verdicts_.end() ? Verdict{} : it->second;
}

u32 EffectPlaces::InstanceOfWord(std::string_view word, u32 expansion) const {
    static const std::unordered_multimap<std::string_view, u32> kInstancesOf = [] {
        std::unordered_multimap<std::string_view, u32> out;
        for (const InstanceRow& row : kInstances)
            for (const std::string_view each : PartsOf(row.words, " "))
                out.emplace(each, row.instance);
        return out;
    }();
    // A boss may have been fought in two raids, and a raid's files may be of a later time.
    u32 nearest = 0, least = word.size() >= 6 ? kExpansions : 2;
    const auto [from, to] = kInstancesOf.equal_range(word);
    for (auto it = from; it != to; ++it) {
        const Journal::Instance* instance = journal_.FindInstance(it->second);
        if (!instance)
            continue;
        if (SameExpansion(instance->expansion, expansion))
            return it->second;
        const u32 apart = std::max(instance->expansion, expansion) - std::min(instance->expansion, expansion);
        if (apart < least) {
            least = apart;
            nearest = it->second;
        }
    }
    if (nearest != 0)
        return nearest;
    if (word.size() < 6 || IsCommon(word))
        return 0;
    const auto [known, fresh] = instanceOf_.try_emplace(std::string(word) + ' ' + std::to_string(expansion), 0);
    if (!fresh)
        return known->second;
    for (const Named& named : instances_)
        for (const std::string_view text : {std::string_view(named.text), WithoutThe(named.text)})
            // The whole of a long name is no other's: `11fx_midnight` was made for the next expansion.
            if ((text == word && word.size() >= 8) ||
                (SameExpansion(named.expansion, expansion) &&
                 (text.starts_with(word) || (text.size() > 7 && word.starts_with(text)))))
                return known->second = named.instance;
    return 0;
}

u32 EffectPlaces::EncounterOfWord(std::string_view word, u32 expansion, u32 instance) const {
    if (word.size() < 4 || IsCommon(word))
        return 0;
    std::string key(word);
    key += ' ' + std::to_string(instance) + ' ' + std::to_string(expansion);
    const auto [known, fresh] = encounterOf_.try_emplace(std::move(key), 0);
    if (!fresh)
        return known->second;
    u32& best = known->second;
    u32 bestScore = 0;
    const auto look = [&](const Named& named) {
        const std::string_view full = named.text, plain = WithoutThe(full);
        const auto begins = [&](std::string_view text) {
            return text == word ||
                   (word.size() >= 7 && !text.empty() && (text.starts_with(word) || word.starts_with(text)));
        };
        const auto startsWord = [&](const std::string& part) { return part.size() > 4 && word.starts_with(part); };
        u32 score = 0;
        if (begins(full) || begins(plain))
            score = 3;
        else if (std::ranges::find(named.words, word) != named.words.end() ||
                 (word.size() >= 6 && std::ranges::find(named.runs, word) != named.runs.end()))
            score = 2;
        else if (instance != 0 && std::ranges::any_of(named.words, startsWord))
            score = 1;
        if (score > bestScore) {
            bestScore = score;
            best = named.encounter;
        }
    };
    if (instance != 0) {
        const auto [from, to] = std::ranges::equal_range(encounters_, instance, {}, &Named::instance);
        std::for_each(from, to, look);
    } else {
        for (const Named& named : encounters_)
            if (SameExpansion(named.expansion, expansion))
                look(named);
    }
    return best;
}

EffectPlace EffectPlaces::Of(const EffectName& name, u32 expansion) const {
    EffectPlace out;
    if (name.core.empty())
        return out;
    const std::string_view first = name.core[0];
    const std::string_view second = name.core.size() > 1 ? name.core[1] : std::string_view();
    out.words = 1;

    // The raids of the Shadowlands were numbered: `raid1_council`.
    std::string numbered;
    if (first == "raid" && expansion == 8)
        if (const usize at = name.stem.find("raid"); at + 4 < name.stem.size())
            numbered = name.stem.substr(at, 5);
    const Verdict all = VerdictOf(first, {}, expansion), pair = VerdictOf(first, second, expansion);
    out.instance = InstanceOfWord(numbered.empty() ? first : std::string_view(numbered), expansion);
    if (out.instance == 0 && name.core.size() > 1 && (name.expansion != 0 || first.size() >= 8))
        for (const EffectZone& zone : kZones)
            if (const auto words = PartsOf(zone.words, " ");
                std::find(words.begin(), words.end(), first) != words.end()) {
                out.zone = &zone;
                return out;
            }
    if (out.instance == 0 && first.size() >= 5)
        out.encounter = EncounterOfWord(first, expansion, 0);
    if (out.instance == 0 && out.encounter == 0)
        out.instance = all.instance != 0 ? all.instance : pair.instance;
    if (out.instance == 0 && out.encounter == 0 && second.size() >= 5 && vocabulary_.CountOf(second) < 150)
        out.encounter = EncounterOfWord(second, expansion, 0);
    if (out.encounter != 0) {
        out.instance = journal_.FindEncounter(out.encounter)->instance;
        return out;
    }
    if (out.instance != 0) {
        for (usize i = 1; i < std::min<usize>(name.core.size(), 3) && out.encounter == 0; ++i)
            out.encounter = EncounterOfWord(name.core[i], expansion, out.instance);
        // `jaina` said the raid, and is the boss; `mechagon` is the place's own name.
        if (out.encounter == 0 &&
            Squeezed(journal_.FindInstance(out.instance)->name).find(first) == std::string::npos)
            out.encounter = EncounterOfWord(first, expansion, out.instance);
        for (const Verdict& verdict : {pair, all})
            if (out.encounter == 0 && verdict.instance == out.instance)
                out.encounter = verdict.encounter;
        return out;
    }
    out.words = 0;
    return out;
}

EffectPlace EffectPlaces::OfSpell(u32 spelling, u32 expansion, std::span<const SpellUse> users) const {
    EffectPlace out;
    for (const SpellUse& use : users) {
        if (spells_.SpellingOf(use.spell) != spelling)
            continue;
        for (const u32 id : spells_.EncountersOf(use.spell)) {
            const Journal::Encounter* encounter = journal_.FindEncounter(id);
            const Journal::Instance* instance = encounter ? journal_.FindInstance(encounter->instance) : nullptr;
            if (!instance || instance->expansion != expansion)
                continue;
            if (out.instance != 0 && out.instance != instance->id)
                return {};
            out.instance = instance->id;
            out.encounter = out.encounter == 0 ? id : std::min(out.encounter, id);
        }
    }
    return out;
}

} // namespace whiteout::flakes::io::wow::smart
