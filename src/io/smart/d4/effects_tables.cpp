#if WDX_ENABLE_D4

#include "io/smart/d4/effects_tables.h"

#include <iterator>

namespace whiteout::flakes::io::d4::smart {

namespace {

constexpr EffectWordRow kClassRows[] = {
    {"Barbarian", "barb barbarian bar vfxbarb"},
    {"Druid", "druid dru duid vfxdruid"},
    {"Necromancer", "necro necromancer nec vfxnecro s05necro"},
    {"Rogue", "rogue rog vfxrogue"},
    {"Sorcerer", "sorc sorcerer sor socerer vfxsorc sorcererf sorcererm"},
    {"Spiritborn", "spi spiritborn spispirit"},
    {"Paladin", "pal paladin kni"},
    {"Warlock", "war warlock warl cwarlock classwarlock"},
};

constexpr EffectWordRow kAliasRows[] = {
    {"Barbarian", "flay=maim wrathoftheberserker=wrathoftheberserker dustdevil=dustdevils"},
    {"Druid", "shred=shred_new lightningstrike=lightningstrike wolves=wolfpack claw=claw"},
    {"Necromancer",
     "raiseskeletons=raiseskeleton bonewall=boneprison skeletonpriest=skeletonpriest_healing irongolem=golem "
     "bloodgolem=golem bonegolem=golem"},
    {"Rogue",
     "blindingsmoke=smokebomb penshot=penetratingshot imbuepoison=poisonimbue imbuecold=coldimbue "
     "imbueice=coldimbue imbuedice=coldimbue imbueshadow=shadowimbue concealment=stealth caltrop=caltrops"},
    {"Sorcerer",
     "familiar=familiar_attack chargedbolt=chargedbolt cracklingenergy=cracklingenergy_passive iceshard=iceshards "
     "iceblade=iceblades"},
    {"Spiritborn",
     "theeagle=eagle_ultimate centipedeult=centipede_ultimate soar=eagle_focus2 rocksplitter=gorilla_basic "
     "thegorilla=gorilla_ultimate jaguarult=jaguar_ultimate thehunter=jaguar_ultimate "
     "concussivestomp=gorilla_defensive2 armoredhide=gorilla_defensive1 crushinghand=gorilla_core "
     "toxicskin=centipede_focus jaguarcore=jaguar_core rake=jaguar_core scourge=centipede_defensive "
     "touchofdeath=centipede_potency payback=gorilla_potency witheringfist=centipede_basic "
     "jaguarbasic=jaguar_basic thrash=jaguar_basic vortex=eagle_focus ravager=jaguar_focus "
     "counterattack=jaguar_defensive eaglecore=eagle_core quillvolley=eagle_core razorwings=eagle_potency1 "
     "centipedesting=centipede_core stinger=centipede_core rushingclaw=jaguar_potency thunderspike=eagle_basic "
     "pestilence=swarm"},
    {"Paladin",
     "fistoftheheavens=heavensfury trinity=trinity lancedive=lancedive_old divinelance=impale "
     "discipleofjustice=disciple_of_justice arbiterofjustice=disciple_of_justice fallingstar=lancedive_old "
     "punish=punish advance=advance_lunge defiance=defensive_aura auradefiance=defensive_aura "
     "aurafanaticism=offensive_aura auraoffensive=offensive_aura auraholylight=holyshock_aura "
     "judgementspears=oath_judgement sunder=collapse"},
    {"Warlock",
     "tailstrike=tailwhip demonicbombardment=demonicbombard burningskull=burningskull blazingscream=burningskull "
     "chainprison=chaintotem hellfracture=fissure lavabomb=brimstoneorb terrorswarm=hellstorm "
     "torturedwretch=demondefender tortureddecoy=demondefender demonicsmash=ultimatebasic "
     "shadowdemonswarm=hellstorm lavaexplosion=demonicbombard hex=hexcast bigscarydemon=ultimatedemon "
     "eviscerate=eviscerateddebuff legion=summon_legion_demon vanguard=summon_vanguard_demon "
     "ritualist=summon_ritualist_demon manipulatordemon=summon_mastermind_demon sacrificelunatic=summon_lunatic "
     "sigilofshadow=sigilofshadows"},
};

constexpr EffectWordRow kOtherSkillRows[] = {
    {"Mounted attacks", "dismount mountdismount"},
    {"Class selection", "selectionscreen selectscreen selection classmenu"},
    {"Basic attack", "basicattack basic"},
    {"Shared", "cast genericcast genericbuff aoe shockwave taunt"},
    {"Arrows", "arrow"},
    {"Passives", "passive keypassive enchantment"},
};

constexpr EffectWeapon kWeaponRows[] = {
    {"Swords", "Sword", "sword swrod"},
    {"Maces", "Mace", "mace"},
    {"Daggers", "Dagger", "dagger"},
    {"Axes", "Axe", "axe"},
    {"Flails", "Flail", "flail"},
    {"Wands", "Wand", "wand"},
    {"Shields", "Shield", "shield"},
    {"Scythes", "Scythe", "scythe"},
    {"Focuses", "Focus", "offhandfocus offhandsfocus offhandssorc offhandsorc offhands"},
    {"Totems", "Totem", "offhandtotem"},
    {"Necromancer off-hands", "Off-hand", "offhandsnecro offhandsnec"},
    {"Two-handed maces", "Two-Handed Mace", "twohandmace towhandmace"},
    {"Two-handed axes", "Two-Handed Axe", "twohandaxe"},
    {"Two-handed swords", "Two-Handed Sword", "twohandsword twohandedsword"},
    {"Staves", "Staff", "twohandsorcstaff twohandedsorcstaff twohandsorcstuff"},
    {"Druid staves", "Druid Staff", "twohanddruidstaff"},
    {"Quarterstaves", "Quarterstaff", "twohandquarterstaff twohandquaterstaff"},
    {"Polearms", "Polearm", "twohandpolearm"},
    {"Glaives", "Glaive", "twohandglaive"},
    {"Crossbows", "Crossbow", "twohandcrossbow"},
    {"Bows", "Bow", "twohandbow"},
    {"Two-handed scythes", "Two-Handed Scythe", "twohandscythe"},
};

constexpr EffectWordRow kBossRows[] = {
    {"Lilith",
     "lilith p1|lilith p2|lilith boss|lilith|uberlilith|uber lilith|liliths lament|lilithslament|lilithlament|"
     "lilith s lament|lilith circleofdoom"},
    {"Inarius", "inarius|boss inarius|boss inairus|angel prop inarius"},
    {"Mephisto", "mephisto|mephistop|ubermephisto|uber mephisto|sightless mephisto"},
    {"Andariel", "andariel|andarial|egb andariel"},
    {"Duriel", "duriel|egb duriel|vfx duriel"},
    {"Astaroth", "astaroth|egb astaroth|astaroth boss"},
    {"Belial", "belial|egb belial|babybelial|baby belial|gigabelial|giga belial|bebybelial|bbelial"},
    {"Azmodan", "azmodan"},
    {"Bartuc", "bartuc|baruc"},
    {"Butcher",
     "butcher|vfx demon butcher|vfx butcher|demon butcher|demonbutcher|playerbutcher|player butcher|bossbutcher|"
     "turn into demon butcher|turnintodemonbutcher|butcher blast furnace|butcherblastfurnace"},
    {"Elias", "elias|egb elias"},
    {"Lord Zir", "lord zir|egb zir|zir"},
    {"Grigoire", "egb knight|grigoire"},
    {"Varshan", "varshan|malignant boss|s01 boss|s01 bossuber|babyvarshan"},
    {"Echo of Hatred", "echoinghatred|echoing hatred"},
    {"Urivar", "urivar|egb urivar"},
    {"Harbinger of Hatred", "harbinger|egb harbinger|harbinge"},
    {"Ashava", "ashava"},
    {"Wandering Death", "wanderingdeath|wandering death"},
    {"Avarice", "avarice|vfx treausebeast|treasurebeast|treasure beast|worldboss treasurebeast|vfxtreasurebeast"},
    {"Azmodan the World Boss", "azmodan world"},
    {"Abyss Lord", "abysslord|abyss lord|worldboss abysslord|worldboss abyss"},
    {"Kraken", "kraken"},
    {"Tyrant King", "tyrantking|tyrant king"},
    {"Rathma", "rathma"},
    {"Airidah", "airidah|aridah"},
    {"Ah Bulan", "ahbulan|ah bulan|fxahbulan"},
    {"Lycander", "lycander"},
    {"Akarat",
     "akarat|fym akarat|akaratlion|akaratpossesionbarb|akaratpossesionglobal|akaratpossesionvfxbarb|akaratlanding|"
     "nne akarat"},
    {"Amazon Queen", "amazonqueen|amazon queen|amazonqueenburst|amazonqueenss"},
    {"Amalgam of Rage", "amalgam|amalagam|amalgamofrage|amalgam of rage|egb amalgam"},
    {"Harmony", "harmony boss|harmony|harmonyboss"},
    {"Opal", "s15 opal|opal"},
    {"The Triad", "triad boss|triad a|triad b|triad c|triada|triadaboss|triad|traid|traid c"},
    {"Reaper",
     "reaperboss|reaper boss|reaperbossa|reaperbossb|s16 bossa|s16 boss|reapermaleboss|s14 reaper|s16 reaper|"
     "reapera|bossa"},
    {"Skeleton Boss", "skeleton boss"},
    {"Na-Krul", "nakrul|s15 nakrul"},
    {"Chicken Boss", "s12 chicken|s12 chickenlarge|chickenlarge"},
    {"Sea Hag", "seahag|sea hag|drowned seahag"},
    {"Vampire Boss", "vampire boss|s02 boss|boss vampire"},
    {"Snake Boss", "undercity snakeboss|snakeboss|snake queen|undercity sb"},
    {"Ghost Boss",
     "undercity ghostcasterboss|undercity ghostboss|ghostboss|ghostcasterboss|undercity boss|undercityboss"},
    {"Dungeon Hollow", "hollowdungeonboss|hollow dungeon boss"},
    {"Lacuni Boss", "lacuni boss|lacuni bozz"},
    {"Mesmerizer", "mesmerizer boss"},
    {"Malphas", "s03 boss|malphas"},
    {"Witch Bosses", "s07 casterboss|s07 meleeboss|s07 rangedboss|s07 boss"},
    {"Blood Maiden", "s04 helltideboss|helltideboss|s04 helltide boss|helltidebossspawn|bloodmaiden|blood maiden"},
    {"Council of Hatred", "unlucky council"},
    {"Dark Citadel", "x1 raid|vfxworld raid|raid khazra|raid|citadel|vfxmagehalls raid|zagral"},
    {"Horadric Boss", "horadric guardian boss|qst horadric guardian boss|vfx qst horadric guardian boss"},
    {"Tower Boss", "towerboss|tower boss"},
    {"Siegebeast", "siegebeast"},
    {"Shared", "egb shout|global boss|boss intro|boss generic"},
    {"Lokra, Lodrac and Locran", "lokra|lodrac|locran"},
    {"Tormented Bosses", "tormented"},
    {"Hydra", "council hydra"},
};

constexpr EffectWordRow kFamilyRows[] = {
    {"Skeletons",
     "skeleton|skeletonballista=Skeleton Ballista|skeletonshield=Skeleton Shield|shieldskeleton=Skeleton Shield|"
     "hibernal|blightfiend|necropolis guardian|acolyte death=Mounted Acolyte|acolytedeath=Mounted Acolyte|"
     "acolytedetah=Mounted Acolyte|grandfather"},
    {"Zombies",
     "zombie|zombiebrute=Zombie Brute|zombiemelee=Zombie|drowned zombie|mummy|mwh mummy=Mummy|headrotten|corpse bow"},
    {"Ghosts",
     "ghost|ghostcaster=Ghost Caster|ghostbrute=Ghost Brute|ghostrange=Ghost Archer|wraith|apparition|"
     "aparition=Apparition|tormented soul|reaper|spirit realm death"},
    {"Vampires",
     "vampire|bloodseeker|bloodseekers=Bloodseeker|vampire bat|s02 bat=Vampire Bat|vfxvampirecaster=Vampire Caster"},
    {"Werewolves", "werewolf|werewolfmelee=Werewolf|warg|sync warg=Warg"},
    {"Fallen", "fallen"},
    {"Goatmen",
     "goatman|goatmanabom=Goatman Abomination|goatman abom=Goatman Abomination|goatmanranged=Goatman Spearthrower|"
     "khazra|first khazra=First Khazra|firstkhazra=First Khazra"},
    {"Demons",
     "demon|succubus|megademon=Hell Lord|demon mega=Hell Lord|mega demon=Hell Lord|demon fingermage=Finger Mage|"
     "demon finger mage=Finger Mage|demonflyer=Demon Flyer|demon flyer=Demon Flyer|demonwyrm=Hellwyrm|hellwyrm|"
     "hell wurm=Hellwyrm|demon wurm=Hellwyrm|demon wyrm=Hellwyrm|demon council=Demon Council|"
     "demon counsil=Demon Council|council|council member=Demon Council|s05 council=Demon Council|"
     "demoncouncil=Demon Council|balrog|hellseeker|realmwalker|realm walker=Realmwalker|vfxdemon=Demon|"
     "vfxdemonwyrm=Hellwyrm|terrordemon|exarch|s14 exarch=Exarch|minionofdestruction=Minion of Destruction|"
     "s15 minionofdestruction=Minion of Destruction|moonlord=Moon Lord|s15 moonlord=Moon Lord|beast charge=Beast|"
     "beast wander=Beast|wildlife beast=Beast|doomsayer|wendigo|quill flayer|flayer"},
    {"Cultists", "cultist|triune|occultist priest|zagraal|snakecultist=Snake Cultist"},
    {"Bandits", "bandit|ironwolf|mercenary bandit"},
    {"Knights",
     "knight|knights|knightbrute=Knight Brute|knightcaster=Knight Caster|knightmelee=Knight|knighmelee=Knight|"
     "knight council=Knight Council|penitent|necropolis"},
    {"Cannibals", "cannibal|cannibalbrute=Cannibal Brute"},
    {"Drowned", "drowned|drown"},
    {"Spiders and insects",
     "spider|spiderhost=Spider Host|spider host|wasp|beetle|mosquito|cavebug=Cave Bug|cave bug|scorpion|insect|"
     "maggot|swarmer seed|fly|flywarrior=Fly Warrior|fly host=Fly Host|maggots|ant"},
    {"Snakes", "snake|serpent"},
    {"Golems and constructs",
     "golem|golemx2=Water Golem|stone golem=Stone Golem|water golem=Water Golem|watergolems=Water Golem|"
     "goldem=Golem|water goldem=Water Golem|x2golem=Water Golem|golem bramble=Bramble Golem|"
     "bramble brute=Bramble Golem|brute golemx2=Water Golem|construct|horadric guardian|s03 construct=Construct|"
     "guardian|shaper"},
    {"Hollows", "hollow|hollows|fxhollow=Hollow|vfxhollow=Hollow|hollowseed=Hollow|hollow seed"},
    {"Dregs", "dreg|pirate dreg=Dreg|pirates dreg=Dreg|chakhir"},
    {"Pirates", "pirate|pirates"},
    {"Morlu", "morlu|morluswarmer=Morlu Swarmer|twilight warding=Morlu"},
    {"Lacuni", "lacuni|vlacuni=Lacuni|lacuni demon"},
    {"Merfolk",
     "merfolk|lobstrosity|lostrosity=Lobstrosity|giantcrab=Giant Crab|giant crab|tidal witch|sea hag minion"},
    {"Amazons",
     "corrupt amazon|corruptamazon=Corrupted Amazon|amazoncorrupted=Corrupted Amazon|"
     "amazon corrupted=Corrupted Amazon|amazoncurrupted=Corrupted Amazon|amazon"},
    {"Wildlife",
     "wildlife|bear|wolf|quillrat=Quill Rat|quill rat|rat king=Rat King|ratking=Rat King|rhino|crab|badfrog=Frog|"
     "bad frog|woodwraith=Wood Wraith|wood wraith|leviathan|bloodhawk=Blood Hawk|blood hawk|eagle|bat|chimera|"
     "chimera lionsnake=Chimera|weirdchimera=Weird Chimera|chimeraweird=Weird Chimera|devourer|piranhas|"
     "lakelion=Lake Lion|cat|horse|harmony beast=Harmony Beast|harmonybeast=Harmony Beast|pufferfish|crocodile"},
    {"Treasure goblins", "treasure goblin|treasuregoblin=Treasure Goblin|goblin"},
    {"Monster affixes",
     "monster affix|affix dark shroud=Dark Shroud|monsteraffix=Affix|monteraffix=Affix|mondteraffix=Affix|"
     "monseraffix=Affix|monsteraffox=Affix|monsterffix=Affix|vfxmonsteraffix=Affix|visions=Affix|"
     "visions monster affix=Affix|boss affix=Boss Affix|bossaffix=Boss Affix|dungeon affix=Dungeon Affix|"
     "dungeonaffix=Dungeon Affix|vfx dungeon affix=Dungeon Affix|vfxdungeon=Dungeon Affix|"
     "electriclance=Lightning Lance|lightninglance=Lightning Lance|lightningenchanted=Affix|"
     "chillingwind=Chilling Wind|lightningstorm=Lightning Storm|lightning storm barrier=Lightning Storm|"
     "nightmaredungeon=Dungeon Affix|nightmaredungon=Dungeon Affix|nightmare dungeon=Dungeon Affix|"
     "dungeonaffliction=Dungeon Affix|malignant affix=Malignant|malignantaffix=Malignant|malginantaffix=Malignant|"
     "malignataffix=Malignant|malignant fodder=Malignant|chaos affix=Chaos Affix|bloodblister=Dungeon Affix|"
     "swordofdamocles=Dungeon Affix|suppressor=Affix|champion|monster champion=Champion|elite aura"},
};

constexpr EffectWordRow kAllyRows[] = {
    {"Aldkin",
     "merc cursedchild|npc merc cursedchild|npcmerc cursedchild|mercenary cursedchild|cursedchild|merc cursedcihld|"
     "mercernary cursedchild|cmc cursedchild|infernal demon"},
    {"Varyana",
     "merc berserkercrone|merc berserkercraone|merc berskercrone|npc merc berserkercrone|"
     "npc mercenary berserkercrone|berserkercrone|npc mercenary beserkercrone|npc merc beserkercrone|crone|"
     "berserker"},
    {"Raheir",
     "merc shieldbearer|npc merc shieldbearer|npc mercenary shieldbearer|mercenary shieldbearer|shieldbearer"},
    {"Subo",
     "merc bountyhunter|npcmerc bountyhunter|npc merc bountyhunter|npc merc bountyhuunter|"
     "npc mercenary bountyhunter|mercenary bountyhunter|bountyhunter|subo|merc subo"},
    {"Shared by mercenaries", "merc|npc merc|npc mercenary|npcmerc|mercenary|mercernary|merclevelup|merc levelup"},
    {"Story characters", "donan|lorath|yorin|neyrelle|nafain|taissa|prava"},
    {"Followers",
     "npc follower|follower|npc tyrael|tyrael|athulua npc tyrael|npc eru|cne eru|cne neyrelle|npc neyrelle|"
     "npc tyrantking|npc maka|npc donan|innersight|innersight tharra|npc akaratlion|npc istalking|vigo"},
};

constexpr EffectWordRow kSeasonRows[] = {
    {"Season 1: malignant hearts", "s01 malignantheart|s01 malignant|malignant"},
    {"Season 2: vampiric powers", "s02 bloodseals|s02 bloodseal|bloodseal|s02 vampirebite|s02 blisterorb"},
    {"Season 3: seneschal companion", "s03 buddy"},
    {"Season 5: Infernal Hordes", "s05 generic|s05 wellofhatred|s05 bone"},
    {"Season 7: witchcraft",
     "s07 witch|s7 witch|witch|witrch|s07 eldritch|s07 hex|s07 hexofechoes|s07 soulharvest|s07 psychewitchalter|"
     "s07 firebat|s07 piranhas|s07 auraoflament|s07 willowisp|s07 twilight|s07 bladeshot|s07 bladeimpact"},
    {"Season 8: boss powers",
     "s08 playerpower|s08 playerpowers|s08 playerpowergigabelial|s08 playerpowerbabybelial|s08 playerpowerbbelial|"
     "s08 playerpowerbelial|s08 collectiblebosspower|s08 collectablebosspower|s08 bosspower|s08 lilithbosspower"},
    {"Season 9: Horadric powers",
     "s09 horadricpower|s09 horadricpowers|s09 horadricpropulsion|s09 horadric propulsion|s09 horadricanomaly"},
    {"Season 10: chaos powers",
     "s10 chaosportal|s10 chaos|s10 chaosrift|s10 chaosriftprojectile|s10 cha0srift|s10 chaosroft|s10 buff|"
     "s10 damaging|s10 burstcast|s10 chaoticoffering"},
    {"Season 11: divine gifts",
     "s11 divineblessingcorrupt|s11 divineblessinggood|s11 devineblessingcorrupt|s11 sanctificationcharge"},
};

constexpr EffectOther kOtherRows[] = {
    {{"Effects", "Cinematics"}, "", "igc|t3 igc|icg"},
    {{"Effects", "Hits, deaths and states"}, "Getting hit",
     "actor gethit|player actor gethit|player gethit|actor directionalhit|player acotr gethit|floating hit|"
     "bloodsplash|bloodfx"},
    {{"Effects", "Hits, deaths and states"}, "Deaths",
     "global death|actor death|death|global deahkit|deathkit|smallcreatures death|insect small death|insectblood|"
     "insect blood|global insectblood|global blood|blood|deathspire|small creatures|s07 weapon death|s7 weapon|"
     "s7 weapondeath|s07 sword|corpsevfx"},
    {{"Effects", "Hits, deaths and states"}, "States and damage over time",
     "actor dot|player actor dot|global state|actor debuff|player actor debuff|actor combat|global hardcc|"
     "player buff|player global|global dot|actor omni|player actor|actor|player|global|globalfx|global healthlow|"
     "global healthmedium|damage resist|overpower|rupture bloodmist|playerghostedbuff|playerghostedbufffx|healing|"
     "test player"},
    {{"Effects", "Hits, deaths and states"}, "Footsteps",
     "surface|surfacevfx|surface mount|surface mnt|footstep|footsteps|accessibility footsteps"},
    {{"Effects", "Hits, deaths and states"}, "Resurrection", "resurrection|resurrect|spirit burstrope"},
    {{"Effects", "Hits, deaths and states"}, "Monsters appearing",
     "monstersummon|summonmonster|summoned|monster summon|monster spawn"},
    {{"Effects", "Interface and rewards"}, "Dropped items",
     "item flippy|itemflippy|flippy|g flippy|g goldflippy|g seedsofhateflippy|s02 flippy|s16 itemflippy|s15 flippy|"
     "s08 flippyglow|vfxitem flippy|vfxitems flippy|item|items|itemdrop|vfxitem|goldpickup|gold pickup|"
     "hatredpickup|s14 ow flippy|s04 flippy|s03 flippy|seasonal flippy|seasons|bp flippy|s11 lesserevil flippy|"
     "s11 lesserevils flippy|s6 item|coinflip|s12 bloodieditemflippy|s12 bloodieditems|s12 bloodieditem"},
    {{"Effects", "Interface and rewards"}, "Levelling up",
     "global levelup|globallevelup|levelup|merc levelup|x2 echoingchasmlevelup|x2 echoingchasm levelup|"
     "x1 undercitylevelup|warplans levelup|warplans|experience|experiencewell|x1 experiencewell|fxkit experience|"
     "global experiencewell"},
    {{"Effects", "Interface and rewards"}, "Menus and signs",
     "ui|vfx ui|npc ui|npcf ui|npch|store ui|bp ui|bp mock|bp vfx|bp|store bp|store|floatingtext|floating text|"
     "worldmarkerping|world ping|challenger ui|challenger|challengerseal|npc qst|npc priorityquestprogress|"
     "npc ltequestavailable|npc mainquestavailable|npc mainquestprogress|npc sidequestprogress|"
     "npc priorityquestavailable|npc seasonquestprogress|npc apsquestprogress|npc sidequestavailable|"
     "npc hasconversationread|console|controller|deathscreen|deathscreenplate|cpd|g fullscreen|g playerclicked|"
     "g thorns|screeneffect|damage numbers|combat|pvp prototype|traversal|rangedattack|portrait|crafting overlay|"
     "crafting|vendor|deathscreenplates|linefan"},
    {{"Effects", "Interface and rewards"}, "Leaderboard halos",
     "s14 leaderboard|s15 leaderboard|s16 leaderboard|leaderboard|x2 leaderboard|s12 killstreak|killstreak"},
    {{"Effects", "Interface and rewards"}, "Character screens",
     "campfire v2|campfire|frontend|characterselect|charactercreation|cc|ccenvironmentvfx|ccnafain|skybox|"
     "classlair|playerclass|mnt cc|vfx barm"},
    {{"Effects", "Interface and rewards"}, "Fishing", "fishing|x2 fishing"},
    {{"Effects", "Cosmetics", "Town portals"}, "Default and shared",
     "townportal|portal|townporal|portaltemplate|portalcore|portla|lportal|porta|genericremoteportal|"
     "wayfindingportal|summonscroll|escapescroll|portalbarb|portalcos|portalcosmetic|portalcosinarius|"
     "playhouseb portal|playhouse portal|sightlessskovos persistentopen|sightlessmephisto persistentopen|"
     "global waypoint|treasurerealm portal"},
    {{"Effects", "Cosmetics", "Emotes"}, "Shared", "emote|emotes|emot|emore|emotre|player emote|actor emotes"},
    {{"Effects", "Cosmetics", "Mounts"}, "Shared",
     "mount|mnt|vfx mnt|spectralhorse|spectralmount|fxshell mnt|cosmentic mnt"},
    {{"Effects", "Cosmetics", "Pets and wings"}, "", "cmp|cki|promo|follower pet|pet"},
    {{"Effects", "Cosmetics", "Mount trophies"}, "Shared", "trophy"},
    {{"Effects", "Cosmetics", "Headstones"}, "Shared", "headstone|headstoneion"},
    {{"Effects", "World", "Shrines and events"}, "Shrines",
     "shrine|trial shrine|trialshrine|twr|twr shrine|shine|lilithshrine|liliths shrine|worldfx lilithshrine|"
     "global lilithshrine|lilithshrineidleorb|akaratshrine|x1 collectibles akaratshrine|ancient jarofsouls|"
     "trail shrine|statue shrine|obelisk|demonic obelisk|silentmonolith|elementaltotem|worldfx"},
    {{"Effects", "World", "Shrines and events"}, "Local and dungeon events",
     "le|de|lte|lny|s04 event|altar of bishibosh|altar|echoingchasmchest|vfx echoingchasam|x2 echoingchasm|"
     "x2 echoingchasam|echoingchasmvfx|genericchest|chest|bounty|cursed scroll of chaos|cursed|incense|"
     "global incense|whisper|tree|orb|elixer|x1 consumable|x1 consummable|horadriccube|horadric|horadricportal|"
     "tower|thetower|memoryfragment|goodsigil|evilsigil|good|evil|drlg|trap|dungeon|bhv|healing well|wanderersrage|"
     "wanderers rage|xkit|fkkit|gizmo|crs|hatredshard|brazier damaging|s06 gizmo|kit|vfxquest"},
    {{"Effects", "World", "Shrines and events"}, "Local and dungeon events",
     "legion event|legion|s14 rupture|s14 ruptures|rupture|s05 reputation|s07 reputation|s14 motesofdeath|"
     "s14 rupturedeath"},
    {{"Skills", "Sorcerer"}, "Hydra", "hydra"},
    {{"Effects", "World", "Shrines and events"}, "Local and dungeon events",
     "x1 undercity eventchest|undercity eventchest"},
    {{"Effects", "World", "Quest scenes"}, "Lake of Mirrors", "lakeofmirrors|lakeofmirror|lakeom"},
    {{"Effects", "Monsters", "Other monsters"}, "Shared by monsters",
     "vfx monster summoner|vfx caster|vfx monster salt|monster statechanged|monster gamestate"},
    {{"Effects", "World", "Shrines and events"}, "Fields of Hatred", "pvp|dungeoninvasion|dungeon invasion"},
    {{"Effects", "World", "Shrines and events"}, "Hellgates and Infernal Hordes",
     "hellgate|bsk|s05 bsk|s05 hellgate|hellportal|hatetide|crawlinghatred|vfx bsk|helltide|s04 helltide"},
    {{"Effects", "World", "Ground decals"}, "",
     "decal spawner|decal spawn|spawned|blooddecal|bloodpool|hiddencache"},
    {{"Effects", "World", "Breaking things"}, "",
     "interactivevfx|interactivesvfx|interactivefx|propvfx destructible|prop vfx destructible|vfx destructible"},
    {{"Effects", "World", "Quest scenes"}, "",
     "qst|vfx qst|vfx quest|qstvfx|conv|vfx conv|quest|quests|vfx quests|csd|obj|wrld|memory|vfx cs"},
};

constexpr EffectWordRow kWorldRows[] = {
    {"Fire and embers",
     "fire flame flames burn burning ember embers brazier candle candles candleflame torch furnace campfire "
     "lantern bonfire ignite flameburst"},
    {"Lava", "lava magma lavafall lavafalls lavaflow lavablow volcanic volcano"},
    {"Water",
     "water waterfall waterfalls river ocean waves wave wavesplashes sea stream bubble bubbles splash ripple "
     "ripples waterspout waterstream rain drip drips underwater waterdirty pond shore boat liquid liquidsurface "
     "rapids fountain"},
    {"Snow and ice", "snow blizzard ice frost snowflakes icicle breath cold"},
    {"Smoke, steam and fog",
     "smoke fog mist steam fogcard fogpanner cloud clouds dungeoncloud haze vista vistacloud incense sporecloud "
     "fume fumes gas"},
    {"Dust, sand and leaves",
     "dust sand dustmotes motes leaves leaf foliage foliagetree tumbleweed rubble debris fallingrocks rocks salt "
     "ash ashes petals pollen dirt feather feathers paper paperscraps mud rock wood stone grass petal"},
    {"Blood and goo",
     "blood goo gore oil tar slime ooze pus corruption maggots flesh ferro ferropuddle ichor tendrils veins "
     "tendril acid sludge"},
    {"Animals and insects",
     "flies fly bats bat birds bird raven ravens crow crows fish tuna tunaschool tunaschooling seagull "
     "seagullflying seacritter rats moths moth butterflies butterfly insects bugs fireflies firefly spiders "
     "critter critters jellyfish crab schooling flyswarm locust grasshopper"},
    {"Light and magic",
     "light godray godrays glow lightning shimmer energy magic portal rune runes sigil spirit spiritrealm "
     "spiritfire spiritflame eclipse sun star stars beam barrier holy waypoint teleporter pylon mindscape "
     "sightless tear crystal lensflare solarblast hatred shield holydust orb shadow soul curse demonic electric "
     "electricity thunder lightningbolt aura spiritpyre"},
};

constexpr EffectWordRow kRegionRows[] = {
    {"Skovos",
     "skovos skov skartara askari oracle xanderos xanderosvault xanderosvaultbrazier firstborn adreona celestia "
     "philios athulua"},
    {"Scosglen", "scos scosglen scosglenhu"},
    {"Kehjistan", "kehj kehjistan"},
    {"Hawezar", "hawe hawezar"},
    {"Dry Steppes", "step drysteppes drysteppeshu"},
    {"Fractured Peaks", "frac fracturedpeaks fracturedpeakshu"},
    {"Nahantu", "naha nahantu kurast"},
    {"Kurast Undercity", "undercity"},
    {"Hell", "hell"},
    {"Vizjerei halls", "magehalls magehall"},
    {"Mindscape", "mindscape"},
    {"Sightless Eye", "sightlesseye sightless"},
    {"Spirit realm", "spiritrealm"},
    {"Tristram", "tristram"},
    {"Pandemonium", "pandem pandemonium"},
};

constexpr EffectWordRow kElementRows[] = {
    {"Fire", "fire flame flames ember embers flamethrower inferno"},
    {"Lava", "lava magma"},
    {"Cold", "cold ice frost frozen snow"},
    {"Lightning", "lightning electric electricity"},
    {"Poison", "poison acid toxic"},
    {"Shadow", "shadow dark curse shadows"},
    {"Blood", "blood gore"},
    {"Holy", "holy light angelic"},
    {"Demonic", "demonic hatred hell malignant ferro"},
    {"Physical", "physical phys dust"},
    {"Earth", "earth rock stone sand dirt mud bramble web wood salt"},
    {"Wind", "wind air"},
    {"Water", "water"},
    {"Spirit", "spirits spirit spectral whisper whispers ghost soul sg khazra"},
    {"Horadric", "horadric arcane sorc rune runes"},
    {"Bone", "bone bones"},
};

constexpr EffectWordRow kShapeRows[] = {
    {"Bursts", "burst explosion"},
    {"Lasting", "persistent"},
    {"Projectiles", "projectile"},
    {"Impacts", "impact"},
    {"Shields and barriers", "shield barrier"},
    {"Buffs", "buff buffs weapon charge transformation"},
};

} // namespace

constinit const std::span<const EffectWordRow> kEffectClasses = kClassRows;
constinit const std::span<const EffectWordRow> kEffectSkillAliases = kAliasRows;
constinit const std::span<const EffectWordRow> kEffectOtherSkills = kOtherSkillRows;
constinit const std::span<const EffectWeapon> kEffectWeapons = kWeaponRows;
constinit const std::span<const EffectWordRow> kEffectBosses = kBossRows;
constinit const std::span<const EffectWordRow> kEffectFamilies = kFamilyRows;
constinit const std::span<const EffectWordRow> kEffectAllies = kAllyRows;
constinit const std::span<const EffectWordRow> kEffectSeasonPowers = kSeasonRows;
constinit const std::span<const EffectOther> kEffectOthers = kOtherRows;
constinit const std::span<const EffectWordRow> kEffectKindsOfWorld = kWorldRows;
constinit const std::span<const EffectWordRow> kEffectRegions = kRegionRows;
constinit const std::span<const EffectWordRow> kEffectElements = kElementRows;
constinit const std::span<const EffectWordRow> kEffectShapes = kShapeRows;
static_assert(std::size(kClassRows) == kEffectClassCount && std::size(kAliasRows) == kEffectClassCount);

constinit const std::string_view kEffectWorldFirst =
    "environmentvfx|envvfx|env vfx|environmentfx|enviornment|enviromentvfx|environment|envfxkit|weathervfx|weather|"
    "weatheroverride|worldfxkit|worldfx|vfxworld|dustmotes|waterfall|water|fire|smoke|brazier|bubble|fogcard";

constinit const std::string_view kEffectKits =
    "fxkit|worldfxkit|vfx fxkit|damaging|harmless|tempfx fxkit|buff|fxmesh|shapedemissions|impact";

constinit const std::string_view kEffectJunk =
    "jbrophy|tempfx|fxsandbox|unapprovedasset|designertemp|greybox|blockout|hltest|oltest|fxkit template|donotuse|"
    "do not use|deprecated|axe bad data|debug|ideation|verbprototype|vfxschool|blizzcon|lighting lookdev|uv test|"
    "cubedummy|gizmoblockout|linefan";

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
