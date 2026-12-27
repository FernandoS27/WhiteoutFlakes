#if WDX_ENABLE_D4

#include "io/smart/d4/creatures_names.h"

#include "io/smart/name_pattern.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

using Letters = NamePattern::Letters;
using NamedWord = std::pair<std::string_view, std::string_view>;

/// The first family that has a word is the one, so the order counts.
struct FamilyWords {
    Family family;
    std::string_view words; ///< What a word of the name begins with.
};
constexpr FamilyWords kFamilies[] = {
    {{"Demons", "Treasure goblins"}, "treasuregoblin"},
    {{"Demons", "Realmwalkers"}, "realmwalker"},
    {{"Undead", "Skeletons"}, "skeleton"},
    {{"Undead", "Mummies"}, "greatermummy"},
    {{"Undead", "Zombies"}, "zombie"},
    {{"Undead", "Ghosts"}, "ghost"},
    {{"Undead", "Vampires"}, "vampire redcloakedhorror"},
    {{"Undead", "Drowned"}, "drown seahag kraken"},
    {{"Undead", "Mummies"}, "wendigo"},
    {{"Demons", "Fallen"}, "fallen"},
    {{"Demons", "Morlu"}, "morlu"},
    {{"Demons", "Demons"},
     "baalminion succubus demon hydra terrordemon lobstrosity chaosbringer minionofdestruction exarch"},
    {{"Beast people", "Flayers"}, "fetish flayer"},
    {{"Hollows and constructs", "Hollows"}, "hollow"},
    {{"Hollows and constructs", "Golems and constructs"}, "golem construct guardian buddy"},
    {{"Hollows and constructs", "Wood wraiths"}, "woodwraith wraith"},
    {{"Beast people", "Goatmen"}, "goatman"},
    {{"Beast people", "Khazra"}, "khazra"},
    {{"Beast people", "Werewolves"}, "werewolf warg"},
    {{"Beast people", "Lacuni"}, "lacuni"},
    {{"Beast people", "Chimeras"}, "chimera"},
    {{"Beast people", "Merfolk"}, "merfolk"},
    {{"Beast people", "Cow people"}, "harmony opal"},
    {{"Beast people", "Snakes"}, "snake"},
    {{"Human enemies", "Cannibals"}, "cannibal"},
    {{"Undead", "Vampires"}, "grandfather"},
    {{"Human enemies", "Knights"}, "burnt knight"},
    {{"Human enemies", "Cultists"}, "cultist deathcultist"},
    {{"Human enemies", "Bandits"}, "bandit raider"},
    {{"Human enemies", "Dregs"}, "dreg"},
    {{"Human enemies", "Pirates"}, "pirate"},
    {{"Human enemies", "Corrupted Amazons"}, "corruptamazon"},
    {{"Human enemies", "Seekers"}, "bloodseeker hellseeker"},
    {{"Insects and spiders", "Spiders"}, "spider"},
    {{"Insects and spiders", "Scorpions"}, "scorpion"},
    {{"Insects and spiders", "Flies and maggots"}, "fly maggot wasp mosquito"},
    {{"Insects and spiders", "Beetles"}, "najabeetle"},
    {{"Insects and spiders", "Scorpions"}, "tormentedstinger"},
    {{"Beast people", "Sand dwellers"}, "sanddweller"},
};

constexpr NamedWord kRegions[] = {
    {"frac", "Fractured Peaks"}, {"scos", "Scosglen"},  {"scosglen", "Scosglen"}, {"drys", "Dry Steppes"},
    {"step", "Dry Steppes"},     {"kehj", "Kehjistan"}, {"hawe", "Hawezar"},      {"naha", "Nahantu"},
    {"umba", "Nahantu"},         {"tega", "Nahantu"},   {"skov", "Skovos"},       {"aska", "Skovos"},
    {"amaz", "Skovos"},          {"amazon", "Skovos"},  {"hell", "Hell"},         {"steppes", "Dry Steppes"},
    {"x1", "Nahantu"},           {"x2", "Skovos"},      {"temis", "Skovos"},      {"kurast", "Nahantu"},
};

constexpr NamedWord kTrades[] = {
    {"vendor_weapon", "Weapon vendor"},
    {"vendor_armor", "Armor vendor"},
    {"blacksmith", "Blacksmith"},
    {"healer", "Healer"},
    {"jeweler", "Jeweler"},
    {"occultist", "Occultist"},
    {"alchemist", "Alchemist"},
    {"stable", "Stable master"},
    {"vendor", "Vendor"},
    {"innkeep", "Innkeeper"},
    {"guard", "Guard"},
    {"priest", "Priest"},
};

const NamePattern& Persons() {
    static const NamePattern persons(
        R"((akarat|astaroth|donan|lorath|neyrelle|lilith|inarius|elias|vigo|yorin|taissa|taisa|tyrael|erudagger|eru|)"
        R"(raheir|magnus|devmir|vani|urivar|tyrantking|mephisto|rathma|airidah|nafain|hadriel|lycander|ormus|prava|)"
        R"(monk|oracle|harbinger|heraldofhatred|amazonqueen))",
        Letters::AnyCase);
    return persons;
}

bool Has(std::string_view text, std::string_view word) {
    return text.find(word) != std::string_view::npos;
}

} // namespace

std::vector<std::string> SmallWords(std::string_view name) {
    std::vector<std::string> out;
    for (const std::string_view word : SplitAt(name, "_ "))
        out.push_back(Lower(word));
    return out;
}

std::string SpacedName(std::string_view name) {
    std::string out;
    for (const char c : name) {
        if (c >= 'A' && c <= 'Z' && !out.empty() && out.back() >= 'a' && out.back() <= 'z')
            out += ' ';
        out += c;
    }
    return out;
}

std::string ReadableName(std::string_view name) {
    static const NamePattern noise(R"(\b(0\d|phys|dyn|temp|v\d|base\d*|igc|npc|npc[MFCH]|qst|mob)\b)",
                                   Letters::AnyCase);
    std::string out(name);
    std::replace(out.begin(), out.end(), '_', ' ');
    return Capital(Tidy(noise.Replace(SpacedName(out), "")));
}

bool IsGoodTitle(std::string_view title) {
    static const NamePattern standIn(R"(^PH\b|^\[PH|_|\{|^Pet Name$|\?\?)");
    const auto letters = std::count_if(title.begin(), title.end(), [](char c) { return (c & 0xC0) != 0x80; });
    return letters > 0 && letters < 48 && !standIn.In(title);
}

Family FamilyOfWords(std::span<const std::string> words) {
    for (const FamilyWords& family : kFamilies)
        for (std::string_view rest = family.words; !rest.empty();) {
            const usize end = std::min(rest.find(' '), rest.size());
            for (const std::string& word : words)
                if (word.starts_with(rest.substr(0, end)))
                    return family.family;
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
    return {};
}

std::array<std::string_view, 2> FamilyOfName(std::string_view name) {
    std::vector<std::string> words = SmallWords(name);
    words.resize(std::min<usize>(words.size(), 2));
    const Family family = FamilyOfWords(words);
    return {family.heading, family.folder};
}

std::string_view RegionInName(std::string_view name) {
    for (const std::string& word : SmallWords(name))
        for (const auto& [code, region] : kRegions)
            if (word == code)
                return region;
    return {};
}

std::string PersonIn(std::string_view text) {
    static constexpr NamedWord kSpelled[] = {
        {"taisa", "Taissa"},
        {"erudagger", "Eru"},
        {"amazonqueen", "Amazon queen"},
        {"heraldofhatred", "Herald of Hatred"},
        {"harbinger", "Harbinger of Hatred"},
        {"tyrantking", "Tyrant King"},
    };
    const auto match = Persons().Find(text);
    if (!match)
        return {};
    const std::string low = Lower((*match)[0]);
    for (const auto& [known, name] : kSpelled)
        if (low == known)
            return std::string(name);
    return Capital(low);
}

bool IsPersonName(std::string_view text) {
    return Persons().Whole(text);
}

std::string_view TradeOf(std::string_view name) {
    const std::string low = Lower(name);
    for (const auto& [word, trade] : kTrades)
        if (Has(low, word))
            return trade;
    return {};
}

std::string WithoutSkin(std::string_view low) {
    static const NamePattern skin(
        R"(_(brambles_red|brambles|firechains?|hatred|malignant|spikechain|toxified|vines|apparition(_temp)?|)"
        R"(drowned_01|rockify|blood_dump|look_\w+|baselook|forced-lod-0|remesh)$)");
    return skin.Replace(skin.Replace(low, ""), "");
}

bool IsBossName(std::string_view low) {
    static const NamePattern boss(
        R"((^|_)(boss|uber|giga|worldboss|sboss|procgenboss|t3boss|t4boss)(_|$)|)"
        R"((^|_)(andariel|duriel|lilith|mephisto|mephistophase\w*|belial|azmodan|astaroth|inarius|harbinger|urivar|)"
        R"(triad|nakrul|nihlathak|bartuc|^amalgam|_uber_amalgam|uber_amalgam|kraken_head|lobstrosity|)"
        R"(necropolis_guardian|abysslord|treasurebeast|wanderingdeath|ahbulan|tyrantking|leviathan_tentacle|rathma))");
    return boss.In(low);
}

bool IsHalfBoss(std::string_view low) {
    return Has(low, "miniboss") || Has(low, "_boss_ghost") || Has(low, "boss_variant");
}

bool IsBossFamily(std::string_view family) {
    static const NamePattern boss(
        R"(^(act_boss|world_boss|dungeon_boss|camp_boss|boss_|egb_|s\d\d_boss|triadbosses|harbinger of hatred|inarius|)"
        R"(ahbulan|amalgam|s11_azmodan|s15_opal_boss|x1_raid_final_boss|x1_raid_soulingstomp|demon_council_member|)"
        R"(x2_unluckycouncil|s12_butcher|qst_horadric_guardian_boss|warplans_bosses))",
        Letters::AnyCase);
    return boss.In(family);
}

std::string_view BossHeading(std::string_view low, std::string_view families) {
    static const NamePattern ofSeason(R"(^s\d\d_)"), seasonFamily(R"(\bs\d\d_|triad|season)");
    static const NamePattern actFamily("act_boss|inarius|harbinger");
    static const NamePattern ofAct("andariel|duriel|lilith|mephisto|astaroth|inarius|elias|urivar|harbinger");
    if (Has(low, "worldboss") || Has(families, "world_boss") || Has(families, "realmwalker"))
        return "World bosses";
    if (ofSeason.In(low) || seasonFamily.In(families) || Has(low, "triad"))
        return "Season bosses";
    return actFamily.In(families) || ofAct.In(low) ? "Campaign bosses" : "Dungeon bosses";
}

bool IsTestThing(std::string_view low) {
    static const NamePattern test(
        R"(^mount_hardpoint|(^|_)(test|techarttest|smoketest|blockout|designkit|scenedev|ideation|stortemplate|)"
        R"(targetdummy|lookdev|designertemp|nscott)(_|$)|^gizmoblockout|^axe bad data|^mrhardpoint|^ext_mrhardpoint|)"
        R"(hardpoint_monster|^emitter$|shadow_casting|^symbol_|^locatormarker)");
    return test.In(low);
}

bool IsMarker(std::string_view low) {
    static const NamePattern marker(
        R"((axe bad data|.*mrhardpoint|symbol_|gizmoblockout|locatormarker|emitter$|hardpoint_monster|stortemplate|)"
        R"(shadow_casting|gizmolocation|vfxemitter|mount_hardpoint))");
    return marker.Starts(low);
}

bool IsPropName(std::string_view low) {
    static const NamePattern prop(
        R"((^|_)(prop|dyn|building|statue|sign|blockout|pillar|door|chest|totem|obelisk|spire|pylon|anvil|sludge|)"
        R"(switch|footbridge|ballista|trap|waller|navmesh|navproxy|cage|bell|well|shrine|plane|tree|geyser|crater|)"
        R"(debris|rock|catapult|table|board|bonepile|gorehead|gore|altar|crate|vendorcrate|corpse|urn|sacredseal|)"
        R"(soulstone|t3coffin|coffin|mirror|frozenpeople|saltpeople|people|ward|gate|liftingbridge|egg|eggs|)"
        R"(eggsclump|flyegg\w*|bloodnest|pegboard|chair|siegetower|brazier|spiritbrazier)(_|$|\d))");
    return prop.In(low);
}

bool IsEffectName(std::string_view low) {
    static const NamePattern effect(
        R"((emitter|projectile|_orb$|_beam|hardpoint|locatormarker|gizmolocation|symbol_|spawned_decal|)"
        R"(invisible_cube|emptyactor|actor_empty|_obelisk_0|lightningpulse|lightningtotem|bloodbubble|mephistobubble|)"
        R"(gaze|smash|breath_monster|tornado|lavabomb|bonewall|_bone_wall|bone_shards|boneshards|chainpillar|)"
        R"(fireorbs|blister|spike|sac(k)?s$|spawnpool|_bloodbubble|spawner))");
    return effect.In(low);
}

bool IsSpecialWord(std::string_view word) {
    static const NamePattern special(
        R"((unique|qst|quest|boss|corpse|serverprop|bsk|usz|egb|fym|s\d\d|x\d|owc|dgn|cmp|camp|le|ld|de|eh|mjd|sec|)"
        R"(wotd|igc|lte|bounty|event|summon|summoned|druid|necromancer|warlock|merc|elite|minion|npc|smp|realmwalker|)"
        R"(chaos|test|noncombat|friendly|follower|dead|campfire|emote|aether|elias|airidah|triad|helltide|vampzone|)"
        R"(hatred|infected|ue\d*|hf|clienteffect|2hpolearm|1hshield|twr|pvp|noteleport|spawn|mount|hell)$)");
    return special.Starts(word);
}

int ElementOf(std::string_view word) {
    static constexpr std::pair<std::string_view, int> kElements[] = {
        {"phys", 0},      {"fire", 3},   {"cold", 4}, {"poison", 5},
        {"lightning", 6}, {"shadow", 7}, {"holy", 8}, {"spectral", 8},
    };
    for (const auto& [name, order] : kElements)
        if (word == name)
            return order;
    return -1;
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
