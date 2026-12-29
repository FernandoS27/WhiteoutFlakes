#if WDX_ENABLE_D2R

#include "io/smart/d2r/units_names.h"

#include "io/smart/d2r/d2r_part.h"

#include <array>
#include <unordered_map>

namespace whiteout::flakes::io::d2r::smart {

namespace {

constexpr std::string_view kMonsters = "Monsters", kBosses = "Bosses", kCharacters = "Characters",
                           kUndead = "Undead", kDemons = "Demons", kPeoples = "Beast people",
                           kBeasts = "Animals and beasts", kHumans = "Human enemies", kAnimals = "Animals",
                           kTraps = "Traps and prisons";

/// The place of some units; levels[0] is the top folder.
struct UnitKind {
    std::string_view levels[4];
    std::string_view units; ///< With blanks between.
};
/// The families are ours: the game's tables tell demons from undead, and no more.
constexpr UnitKind kKinds[] = {
    {{kMonsters, kUndead, "Skeletons"}, "skeleton1 sk_archer1 skmage_cold1 skmage_fire1 skmage_ltng1 skmage_pois1"},
    {{kMonsters, kUndead, "Zombies"}, "zombie1 darkelder corpsefire reanimatedhorde1"},
    {{kMonsters, kUndead, "Mummies"}, "mummy1 unraveler1"},
    {{kMonsters, kUndead, "Vampires and mages"}, "vampire1 fingermage1"},
    {{kMonsters, kUndead, "Ghosts"}, "wraith1 willowisp1"},
    {{kMonsters, kUndead, "Knights"}, "doomknight1 doomknight2 doomknight3"},
    {{kMonsters, kUndead, "Undead fetishes"}, "bonefetish1"},
    {{kMonsters, kDemons, "Fallen"}, "fallen1 fallenshaman1"},
    {{kMonsters, kDemons, "Afflicted"}, "bighead1 blunderbore1 regurgitator1"},
    {{kMonsters, kDemons, "Balrogs"}, "megademon1 venomlord"},
    {{kMonsters, kDemons, "Vile kind"}, "vilechild1 vilemother1 painworm1 putriddefiler1"},
    {{kMonsters, kDemons, "Succubi"}, "succubus1 succubuswitch1"},
    {{kMonsters, kDemons, "Imps"}, "imp1"},
    {{kMonsters, kDemons, "Minions of Destruction"}, "baalminion1 baaltentacle1"},
    {{kMonsters, kDemons, "Enslaved"}, "minion1 suicideminion1 overseer1 minionspawner1 evilhut"},
    {{kMonsters, kDemons, "Council"}, "councilmember1 baalhighpriest"},
    {{kMonsters, kDemons, "Reanimated"}, "bloodlord1 deathmauler1"},
    {{kMonsters, kDemons, "Siege beasts"}, "siegebeast1"},
    {{kMonsters, kPeoples, "Goatmen"}, "goatman1"},
    {{kMonsters, kPeoples, "Fetishes"}, "fetish1 fetish11 fetishblow1 fetishshaman1"},
    {{kMonsters, kPeoples, "Cat people"}, "pantherwoman1 slinger1 slinger5"},
    {{kMonsters, kPeoples, "Snake people"}, "clawviper1"},
    {{kMonsters, kPeoples, "Frog people"}, "frogdemon1"},
    {{kMonsters, kPeoples, "Bovines"}, "hellbovine"},
    {{kMonsters, kBeasts}, "vulture1"},
    {{kMonsters, kBeasts, "Apes and yetis"}, "baboon1 baboon6 brute2 snowyeti1 thornhulk1 frozenhorror1"},
    {{kMonsters, kBeasts, "Birds and bats"}, "foulcrow1 crownest1 batdemon1"},
    {{kMonsters, kBeasts, "Quill rats"}, "quillrat1 quillbear1"},
    {{kMonsters, kBeasts, "Maggots"}, "sandmaggot1 maggotbaby1 maggotegg1 maggotqueen1"},
    {{kMonsters, kBeasts, "Insects and spiders"}, "arach1 scarab1 swarm1 mosquito1 sandleaper1"},
    {{kMonsters, kBeasts, "Tentacles"}, "tentacle1 tentaclehead1"},
    {{kMonsters, kHumans, "Corrupt rogues"}, "corruptrogue1 cr_archer1 cr_lancer1"},
    {{kMonsters, kHumans, "Sand raiders"}, "sandraider1"},
    {{kMonsters, kHumans, "Zakarumites"}, "zealot1 cantor1"},
    {{kMonsters, "Other"}, "flyingscimitar"},

    {{kBosses, "Great Evils"},
     "mephisto diablo baalcrab baalcrabstairs baalclone baalthrone baaltaunt andariel duriel mephistospirit"},
    {{kBosses, "Quest bosses"}, "izual bloodraven griswold radament summoner nihlathakboss smith hephasto cowking"},
    {{kBosses, "Ancients"}, "ancientbarb1 ancientbarb2 ancientbarb3 colossal1 colossal2 colossal3 uberancient1 "
                            "uberancient2 uberancient3"},

    {{kAllies, "Mercenaries"}, "act2hire act3hire act5hire1 roguehire"},
    {{kAllies, "Necromancer"}, "claygolem bloodgolem irongolem firegolem necroskeleton necromage"},
    {{kAllies, "Amazon"}, "valkyrie dopplezon"},
    {{kAllies, "Assassin"}, "shadowmaster shadowwarrior chargeboltsentry deathsentry infernosentry lightningsentry "
                            "wakeofdestruction bladecreeper"},
    {{kAllies, "Druid"}, "druidbear druidhawk spiritwolf spiritofbarbs cycleoflife plaguepoppy vinecreature wolf bear"},
    {{kAllies, "Warlock"}, "warbighead wargoatman warputriddefiler"},
    {{kAllies, "Sorceress"}, "hydra1 hydra2 hydra3"},
    {{kAllies, "Barbarian"}, "colbarbfrenzy colbarbthrow colbarbwhirl"},

    {{kSkills, "Necromancer", "Poison and Bone", "Bone Prison"}, "boneprison1 boneprison2 boneprison3 boneprison4"},
    {{kSkills, "Necromancer", "Poison and Bone", "Bone Wall"}, "bonewall"},

    {{kNature, kAnimals, "Livestock and wild animals"},
     "bat bird1 bird2 bunny chicken cow eagle horse parrot pig seagull snake camel"},
    {{kNature, kAnimals, "Insects and vermin"}, "bug larva maggot minispider rat scorpion"},
    {{kNature, kAnimals, "Fish and shellfish"}, "fish"},

    {{kObjects, kTraps, "Traps and spikes"},
     "trap-firebolt trap-horzmissile trap-lightning trap-melee trap-nova trap-poisoncloud trap-vertmissile firetower "
     "lightningspire gargoyletrap turret1 hellmeteor compellingorb"},
    {{kObjects, "Weapons and armor", "Siege weapons"}, "catapult1 catapultspotter1"},
    {{kObjects, "Bodies and graves", "Coffins and sarcophagi"}, "sarcophagus"},
    {{kObjects, "Bodies and graves", "Corpses"}, "trappedsoul1 trappedsoul2"},
    {{kBuildings, "Barricades and scaffolding"},
     "barricadedoor1 barricadedoor2 barricadetower barricadewall1 barricadewall2"},
    {{kBuildings, "Doors and gates"}, "prisondoor"},
    {{kBuildings, "Windows"}, "window1 window2"},

    {{kHidden, "Helpers the game never shows"},
     "invisospawner invisopet seventombs worldstoneeffect evilhole1 gorgon1 act2guard3"},

    {{kCharacters, "Act I"}, "akara charsi gheed kashya navi rogue1 rogue2 rogue3 warriv1 cain1"},
    {{kCharacters, "Act II"},
     "act2child act2female act2guard1 act2guard2 act2guard4 act2guard5 act2male act2vendor1 act2vendor2 atma cain2 "
     "drognan elzix fara geglash greiz jerhyn lysander meshif1 warriv2 tyrael1"},
    {{kCharacters, "Act III"},
     "act3female act3male alkor asheara cain3 hratli meshif2 natalya ormus darkwanderer"},
    {{kCharacters, "Act IV"}, "cain4 halbu jamella malachai tyrael2 izualghost"},
    {{kCharacters, "Act V"},
     "act5barb1 act5barb2 act5barb3 act5pow injuredbarb1 injuredbarb2 injuredbarb3 ancientstatue1 cain5 cain6 drehya "
     "drehyaiced larzuk malah nihlathak qual-kehk tyrael3"},
};

constexpr std::array<std::string_view, 2> kOwnNames[] = {
    {"act2child", "Lut Gholein child"},
    {"act2female", "Lut Gholein woman"},
    {"act2male", "Lut Gholein man"},
    {"act2guard1", "Lut Gholein guard"},
    {"act2guard4", "Lut Gholein guard, palace"},
    {"act2guard5", "Lut Gholein guard, harem"},
    {"act2vendor1", "Lut Gholein trader"},
    {"act2vendor2", "Lut Gholein trader, second"},
    {"act3female", "Kurast woman"},
    {"act3male", "Kurast man"},
    {"rogue1", "Rogue guard"},
    {"rogue3", "Rogue guard, archer"},
    {"injuredbarb1", "Injured barbarian"},
    {"injuredbarb2", "Injured barbarian, second"},
    {"injuredbarb3", "Injured barbarian, third"},
    {"bird1", "Bird"},
    {"bird2", "Bird, second"},
    {"mephistospirit", "Mephisto's spirit"},
    {"corpsefire", "Corpsefire"},
    {"hellmeteor", "Hell meteor"},
    {"minispider", "Spider"},
    {"bonewall", "Bone Wall"},
    {"ancientstatue1", "Ancients, statues"},
    {"uberancient1", "Talic, uber"},
    {"uberancient2", "Madawc, uber"},
    {"uberancient3", "Korlic, uber"},
    {"baalthrone", "Baal on his throne"},
    {"baaltaunt", "Baal, taunting"},
    {"baalclone", "Baal, clone"},
    {"baalcrabstairs", "Baal, on the stairs"},
    {"andariel", "Andariel"},
    {"skmage_cold1", "Returned Mage, cold"},
    {"skmage_fire1", "Returned Mage, fire"},
    {"skmage_ltng1", "Returned Mage, lightning"},
    {"skmage_pois1", "Returned Mage, poison"},
    {"fetish1", "Rat Man"},
    {"fetish11", "Rat Man, dancing"},
    {"fetishblow1", "Rat Man, blowgun"},
    {"councilmember1", "Council Member"},
    {"baalhighpriest", "Council Member of Baal"},
    {"slinger5", "Spear Cat, second"},
    {"warbighead", "Tainted of the warlock"},
    {"wargoatman", "Goatman of the warlock"},
    {"warputriddefiler", "Defiler of the warlock"},
    {"colossal1", "Colossal Ancient Talic"},
    {"colossal2", "Colossal Ancient Madawc"},
    {"colossal3", "Colossal Ancient Korlic"},
    {"catapultspotter1", "Catapult spotter"},
    {"act5pow", "Barbarian captive"},
    {"act5hire1", "Barbarian mercenary"},
    {"act2hire", "Desert Mercenary"},
    {"spiritofbarbs", "Druid spirits"},
    {"necroskeleton", "Skeleton of the necromancer"},
    {"necromage", "Skeletal Mage of the necromancer"},
    {"cowking", "The Cow King"},
    {"tentaclehead1", "Water Watcher, head"},
    {"tentacle1", "Water Watcher, tentacle"},
    {"drehyaiced", "Anya, frozen"},
    {"izualghost", "Izual, spirit"},
    {"nihlathakboss", "Nihlathak"},
    {"trap-firebolt", "Fire bolt trap"},
    {"trap-horzmissile", "Arrow trap, sideways"},
    {"trap-lightning", "Lightning trap"},
    {"trap-melee", "Blade trap"},
    {"trap-nova", "Nova trap"},
    {"trap-poisoncloud", "Poison cloud trap"},
    {"trap-vertmissile", "Arrow trap, upright"},
    {"warriv1", "Warriv"},
    {"flyingscimitar", "Flying Scimitar"},
    {"snake", "Snake"},
    {"worldstoneeffect", "Worldstone effect"},
};

} // namespace

Strings KindOfUnit(std::string_view unit) {
    static const auto kByUnit = [] {
        std::unordered_map<std::string_view, const UnitKind*> out;
        for (const UnitKind& kind : kKinds)
            for (const std::string_view each : SplitAt(kind.units, " "))
                out.emplace(each, &kind);
        return out;
    }();
    Strings out;
    if (const auto it = kByUnit.find(unit); it != kByUnit.end())
        for (const std::string_view level : it->second->levels)
            if (!level.empty())
                out.emplace_back(level);
    return out;
}

std::string_view OwnUnitName(std::string_view unit) {
    for (const auto& [known, name] : kOwnNames)
        if (unit == known)
            return name;
    return {};
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R
