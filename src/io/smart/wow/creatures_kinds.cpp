#include "io/smart/wow/creatures_kinds.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <iterator>

namespace whiteout::flakes::io::wow::smart {

namespace {

constexpr CreatureKind kKinds[] = {
    {"Wolves and worgs", CreatureType::Beast,
     "wolf worg warg frostwolf direwolf deathwarg frostwolfpup"},
    {"Dogs, hounds and hyenas", CreatureType::Beast,
     "dog hound pug corgi mastiff bulldog doberman terrier hyena darkhound guarm hellhound pup bernard chihuahua "
     "aussie arfus"},
    {"Foxes", CreatureType::Beast,
     "fox vulpin"},
    {"Cats", CreatureType::Beast,
     "cat tiger lion panther panthera lynx saber sabre nightsaber tigon dreamsaber kitty kitten sabertooth jaguar "
     "feline owlcat harkoa catbroker"},
    {"Bears and pandas", CreatureType::Beast,
     "bear runebear panda"},
    {"Boars and pigs", CreatureType::Beast,
     "boar felboar pig warthog hog piglet"},
    {"Horses", CreatureType::Beast,
     "horse steed unicorn charger warhorse mule zebra pegasus kirin pony"},
    {"Deer, moose and antelope", CreatureType::Beast,
     "stag moose deer doe fawn gazelle talbuk reindeer moosebull antelope"},
    {"Goats, sheep and cattle", CreatureType::Beast,
     "ram sheep goat cow bull ox oxen yak muskox alpaca camel giraffe"},
    {"Elephants, rhinos and kodos", CreatureType::Beast,
     "elekk mammoth elephant rhino hippo clefthoof clefthoove shoveltusk kodo kodobeast mushan mushanbeast "
     "gruffhorn riverbeast thunderlizard giantbeast"},
    {"Small animals", CreatureType::Beast,
     "rat mawrat mouse squirrel rabbit beaver mole porcupine hedgehog skunk ferret raccoon armadillo otter "
     "capybara sloth wombat prairiedog prariedog marmot hamster hare opossum pangolin wolpertinger bunny"},
    {"Apes and monkeys", CreatureType::Beast,
     "gorilla monkey marmoset ape baboon"},
    {"Bats", CreatureType::Beast,
     "bat vampirebat mobat"},
    {"Eagles, owls and ravens", CreatureType::Beast,
     "eagle owl wolfhawk vulture carrionbird condor raven stormcrow kaliri dreadraven hawk roc falcon crow buzzard "
     "warbird"},
    {"Other birds", CreatureType::Beast,
     "parrot frogduck crane chicken duck goose turkey peacock penguin gull seagull swallow kakapo woodpecker "
     "sandpiper toucan bird tallstrider hawkstrider strider cockatrice deepstrider flamingo ostrich swan"},
    {"Phoenixes", CreatureType::Beast,
     "phoenix firehawk"},
    {"Gryphons", CreatureType::Beast,
     "gryphon pyrogryph"},
    {"Hippogryphs", CreatureType::Beast,
     "hippogryph"},
    {"Wyverns", CreatureType::Beast,
     "wyvern windrider"},
    {"Raptors", CreatureType::Beast,
     "raptor saptor compy"},
    {"Dinosaurs", CreatureType::Beast,
     "devilsaur trex triceratops pterrordax pterodactyl pterrodax direhorn diemetradon brontosaurus saurolophus "
     "falcosaur dinosaur battlesaur"},
    {"Crocodiles and lizards", CreatureType::Beast,
     "crocodile crocolisk basilisk lizard salamander chameleon snapdragon snaplizard warpstalker komodo thornmaw "
     "komododragon threshadon frenzy rockflayer drakks deepflayer"},
    {"Frogs and toads", CreatureType::Beast,
     "frog toad axolotl newt dartfrog hornswog hopper tadpole potadpole potatoad"},
    {"Turtles", CreatureType::Beast,
     "turtle dragonturtle"},
    {"Snakes and serpents", CreatureType::Beast,
     "snake python cobra viper serpent windserpent snakeoid"},
    {"Hydras, chimaeras and core hounds", CreatureType::Beast,
     "hydra chimera chimaera corehound"},
    {"Crabs and shellfish", CreatureType::Beast,
     "crab crawler lobster trilobite lobstrok shrimp clam eyeballclam"},
    {"Fish and sea animals", CreatureType::Beast,
     "fish shark ray stingray manta whale orca dolphin seal sealion seahorse hippocampus jellyfish octopus squid "
     "krakken kraken remora pufferfish goldfish grouper pterois seamonster leviathan eel"},
    {"Spiders and scorpions", CreatureType::Beast,
     "spider tarantula scorpion scorpid spiderling annihilator scorchtail"},
    {"Insects", CreatureType::Beast,
     "beetle bee firebee wasp moth butterfly firefly dragonfly fly cricket roach cockroach mawroach ladybug bug "
     "tick bloodtick louse ant scarab larva ~swarm caterpillar locust ravager stinger insect silkworm caveborer "
     "grovecrawler morchie leafbug waterstrider"},
    {"Worms, snails and slugs", CreatureType::Beast,
     "worm lavaworm ringworm snail slug jormungar sandworm rockworm leech maggot sandreaver wurm"},
    {"Yetis and saberon", CreatureType::Beast,
     "yeti wendigo saberon"},
    {"Dragons", CreatureType::Dragonkin,
     "dragon wyrm nightbane frostwyrm frostwurm"},
    {"Drakes", CreatureType::Dragonkin,
     "drake"},
    {"Whelps", CreatureType::Dragonkin,
     "whelp dragonwhelp"},
    {"Proto-drakes", CreatureType::Dragonkin,
     "protodragon protodrake"},
    {"Nether drakes", CreatureType::Dragonkin,
     "netherdrake netherdragon netherwing"},
    {"Cloud serpents", CreatureType::Dragonkin,
     "jadeserpent cloudserpent pandarenserpent celestialserpent chinesedragon flyingserpent"},
    {"Faerie dragons", CreatureType::Dragonkin,
     "faeriedragon"},
    {"Dragonhawks", CreatureType::Dragonkin,
     "dragonhawk"},
    {"Dragonspawn and drakonids", CreatureType::Dragonkin,
     "dragonspawn drakonid dragonman footsoldier drakeadon"},
    {"Dracthyr", CreatureType::Dragonkin,
     "dracthyr"},
    {"Imps", CreatureType::Demon,
     "imp"},
    {"Felhounds and felstalkers", CreatureType::Demon,
     "felhunter felhound felstalker felbeast"},
    {"Felbats", CreatureType::Demon,
     "felbat"},
    {"Pit lords", CreatureType::Demon,
     "pitlord"},
    {"Dreadlords", CreatureType::Demon,
     "dreadlord nathrezim"},
    {"Eredar and jailers", CreatureType::Demon,
     "eredar inquisitor jailer fellord"},
    {"Succubi, incubi and shivarra", CreatureType::Demon,
     "succubus incubus shivarra shivan"},
    {"Felguards, doomguards and mo'arg", CreatureType::Demon,
     "felguard doomguard wrathguard terrorguard doomlord moarg abyssal"},
    {"Infernals", CreatureType::Demon,
     "infernal"},
    {"Observers and beholders", CreatureType::Demon,
     "observer beholder kilrogg overfiend darkmooneye"},
    {"Wyrmtongues", CreatureType::Demon,
     "wyrmtongue"},
    {"Demon hunters", CreatureType::Demon,
     "demonhunter demonform"},
    {"Satyrs", CreatureType::Demon,
     "satyr"},
    {"Other demons", CreatureType::Demon,
     "~demon felreaver ~berserker"},
    {"Fire elementals", CreatureType::Elemental,
     "lavaman ~~lava firespirit flameorb ~magma"},
    {"Water and ice elementals", CreatureType::Elemental,
     "waterelemental tsunami waterspirit hydroling ~~ice icewall snowflake"},
    {"Air elementals", CreatureType::Elemental,
     "airelemental airspirit djinn tornado sandstorm vortex vapor warpstorm"},
    {"Earth elementals", CreatureType::Elemental,
     "earthelemental crystalfury geode terros ~earth"},
    {"Other elementals", CreatureType::Elemental,
     "elemental revenant ascendant elementalist wisp anomaly"},
    {"Slimes and oozes", CreatureType::Elemental,
     "slime ooze goo ~bubble slimegiant"},
    {"Totems", CreatureType::Elemental,
     "totem"},
    {"Treants and ancients", CreatureType::Elemental,
     "treant ~ancient ent treefolk treeform botanist wickerbeast wickerman swamppet genesaur ~tree"},
    {"Plants and fungi", CreatureType::Elemental,
     "lasher ~flower plant sporebat sporecreature podling mandrake vine mushroom botani bogbeast swampbeast fungal "
     "thorn orchid sporeling fungarian ~corn turnip rolypoly roots gnarlroot ~bloom ~rose larodar fungalgiant "
     "fungalstrider"},
    {"Giants", CreatureType::Giant,
     "giant mountaingiant fomor goren stormgiant"},
    {"Gronn and ettins", CreatureType::Giant,
     "gronn ettin gronnling"},
    {"Ogres and ogron", CreatureType::Giant,
     "ogre ogron ogremage"},
    {"Titans and keepers", CreatureType::Giant,
     "~titan ~watcher stonekeeper stonewatcher ~keepers titanconstruct"},
    {"Skeletons", CreatureType::Undead,
     "skeleton ~~skeletal boneguard ~~bone ~skull"},
    {"Zombies, ghouls and geists", CreatureType::Undead,
     "zombie withered ghoul geist mummy"},
    {"Ghosts and spirits", CreatureType::Undead,
     "~~ghost wraith banshee shade ~~spirit ~~ghostly ~~spectral phantom kvaldir specter"},
    {"Abominations and flesh giants", CreatureType::Undead,
     "abomination fleshgolem fleshbeast ~~flesh fleshgiant"},
    {"Liches and necromancers", CreatureType::Undead,
     "lich necromancer"},
    {"Val'kyr", CreatureType::Undead,
     "valkier valkyr"},
    {"Death knights", CreatureType::Undead,
     "deathknight darkrider mountedknight"},
    {"Gargoyles", CreatureType::Undead,
     "gargoyle"},
    {"Maldraxxus and the Maw", CreatureType::Undead,
     "~maldraxxus mawguard ~~maw"},
    {"Humans", CreatureType::Humanoid,
     "~human ~arathi madscientist hum huf ~kultiran humm huml humn hums hufm minstrel cupid spicewitch"},
    {"Dwarves and earthen", CreatureType::Humanoid,
     "dwarf ~earthen"},
    {"Night elves and nightborne", CreatureType::Humanoid,
     "nightelf nightborne nightfallen"},
    {"Blood elves and high elves", CreatureType::Humanoid,
     "bloodelf highelf voidelf felelf crackelf"},
    {"Gnomes", CreatureType::Humanoid,
     "gnome mechagnome"},
    {"Goblins and hobgoblins", CreatureType::Humanoid,
     "goblin hobgoblin gilgoblin"},
    {"Draenei and broken", CreatureType::Humanoid,
     "draenei ~broken lostone ~lightforged"},
    {"Orcs", CreatureType::Humanoid,
     "~orc felorc ~brute grunt gruntling"},
    {"Tauren and taunka", CreatureType::Humanoid,
     "tauren taunka yaunka yaungol"},
    {"Trolls", CreatureType::Humanoid,
     "troll zandalari pygmy trollwhelp"},
    {"Worgen", CreatureType::Humanoid,
     "worgen"},
    {"Pandaren", CreatureType::Humanoid,
     "pandaren"},
    {"Undead people", CreatureType::Humanoid,
     "scourge deathguard dreadguard ~forsaken"},
    {"Vulpera and sethrak", CreatureType::Humanoid,
     "vulpera sethrak"},
    {"Vrykul and drust", CreatureType::Humanoid,
     "vrykul drustvar drust"},
    {"Venthyr", CreatureType::Humanoid,
     "vampire dredger vampyr"},
    {"Kyrians", CreatureType::Humanoid,
     "kyrian aspirant ~steward"},
    {"Arakkoa and harpies", CreatureType::Humanoid,
     "arakkoa harpy ravenlord"},
    {"Centaurs, dryads and keepers", CreatureType::Humanoid,
     "centaur dryad nymph magnataur ~keeper dryder"},
    {"Furbolgs and moonkin", CreatureType::Humanoid,
     "furbolg moonkin owlbear"},
    {"Gnolls and kobolds", CreatureType::Humanoid,
     "gnoll kobold"},
    {"Murlocs and gorlocs", CreatureType::Humanoid,
     "murloc gorloc ~oracle wolvar"},
    {"Naga", CreatureType::Humanoid,
     "naga siren"},
    {"Makrura, jinyu and tortollans", CreatureType::Humanoid,
     "makrura jinyu seawitch tortollan kobyss"},
    {"Mantid, aqir and silithid", CreatureType::Humanoid,
     "mantid aqir silithid qiraj anubisath battleguard twinemperor obsidiandestroyer tolvir silithidtank"},
    {"Mogu and saurok", CreatureType::Humanoid,
     "mogu saurok quilin quilen"},
    {"Nerubians", CreatureType::Humanoid,
     "nerubian cryptfiend cryptlord"},
    {"Ethereals and brokers", CreatureType::Humanoid,
     "ethereal etherial broker"},
    {"Quilboar", CreatureType::Humanoid,
     "quillboar"},
    {"Hozen and virmen", CreatureType::Humanoid,
     "hozu hozen verming"},
    {"Tuskarr", CreatureType::Humanoid,
     "tuskarr"},
    {"Haranir and rutaani", CreatureType::Humanoid,
     "harronir haranir rutaani"},
    {"Fauns, sprites and fae", CreatureType::Humanoid,
     "faun sprite pixie grell"},
    {"Druid forms", CreatureType::Humanoid, ""},
    {"Primalists and djaradin", CreatureType::Humanoid,
     "djaradin ~primalist"},
    {"Drogbar and troggs", CreatureType::Humanoid,
     "drogbar trogg troglodyte"},
    {"Golems and constructs", CreatureType::Mechanical,
     "golem construct automaton colossus juggernaut centurion steelwarhorse"},
    {"Robots", CreatureType::Mechanical,
     "robot bot mechastrider mechagnomestrider blingtron mechagon mechanostrider"},
    {"Shredders and mechs", CreatureType::Mechanical,
     "shredder mech pummeler reaver ~suit goliath"},
    {"Tanks and siege engines", CreatureType::Mechanical,
     "tank ~siege turret cannon catapult demolisher siegevehicle ~warmachine siegeengine spidertank steamtank "
     "steamtonk harpoon ballista siegeweapon glaivethrower extractor ~gun cannonball minespider mine siegeengineer"},
    {"Flying machines and airships", CreatureType::Mechanical,
     "gyrocopter zeppelin zippelin airship ~balloon flyingmachine ~rocket bomber hovercraft glider copter"},
    {"Boats and ships", CreatureType::Mechanical,
     "ship boat rowboat canoe submarine skiff riverboat surfboard"},
    {"Cars, bikes and carts", CreatureType::Mechanical,
     "car trike chopper motorcycle hotrod minecart cart racer caravan stagecoach rickshaw sled sleigh wagon "
     "mechacycle cycle molemachine palanquin"},
    {"Carpets, brooms and books", CreatureType::Mechanical,
     "carpet broom ~disc ~book ~kite cloudmount dragonkite"},
    {"Old gods and tentacles", CreatureType::Aberration,
     "tentacle nzoth kathune yoggsaron oldgod eyeball ~~eye eyestalk bloodgod ulatek hivemind"},
    {"Faceless ones", CreatureType::Aberration,
     "faceless facelessone"},
    {"Sha", CreatureType::Aberration,
     "sha"},
    {"Void creatures", CreatureType::Aberration,
     "~~void voidwraith voidwalker voidlord naaru voidelemental voidcaller voidterror voidgod voidcrawler "
     "voidcreeper shadebeast devourer cosmic voidflyer voidforged voidtendril shadowelemental"},
    {"Mana creatures", CreatureType::Aberration,
     "manafiend manawyrm manawurm manashade"},
    {"Other aberrations", CreatureType::Aberration,
     "~mutant ~decomposer pigman consumptor"},
    {"Helpers and tests", CreatureType::Thing,
     "invisible greysquare ~target ~test positioner ~dummy ~~fog"},
    {"Crystals, portals and orbs", CreatureType::Thing,
     "~~crystal portal ~~orb blackhole meteor ~~star ~rift timerift voidstone ~egg cocoon iceberg iceblock "
     "fireblock dragonegg targetdummy"},
    {"Signs and banners", CreatureType::Thing,
     "~~banner titlecard ~~flag"},
    {"Weapons and tools", CreatureType::Thing,
     "hammer ~saw wrench ~~hand ~glaive ~torch pen cauldron ~plate ~~claw"},
    {"Household things", CreatureType::Thing,
     "candle lantern ~chest ~~toy plushie statue snowman pumpkin crate keg anvil chess tikimask ~mask ~cloud cork "
     "~pool ~scroll costume"},
};

struct KindRule {
    std::string_view kind;
    std::string_view words;
};

/// Those whose names say nothing else. `*jaina` is of the story, and `genn=genngreymane`
/// are two spellings of one.
constexpr KindRule kIndividuals[] = {
    {"Titans and keepers",
     "aggramar amanthul eonar golganneth khazgoroth norgannon sargeras freia hodir thorum mimiron odyn tyr isiset "
     "ammunae setesh rajah athissa lifebindergift tharazun thelastarchitect vigo"},
    {"Dragons",
     "*alexstrasza=alexstrasa=ladyalexstrasza=ladyalexstrasa *kalecgos malygos *nozdormu *ysera=yseravisage "
     "*deathwing deathwingcorrupted *neltharion *murozond *ultraxion onyxiaundead *merithra *vyranoth *sindragosa "
     "*senegos thadrion doragosa *emberthal *raszageth volcoross eranog *fyrakk=fyrakkvisage *ebyssian *sabellian "
     "*wrathion"},
    {"Dracthyr",
     "*sarkareth=sarkarethtransformed"},
    {"Primalists and djaradin",
     "*iridikron"},
    {"Humans",
     "*anduin *jaina *khadgar *medivh *turalyon *arator *varian=kingvarianwrynn *caliamenethil *uther "
     "*terenas=terenasmenethil *arthas=arthasundead *bolvar *danath *katherineproudmoore *derekproudmoore "
     "*ladyashvane *ladywaycrest=lordwaycrest *faerinlothar *tess scarletcrusaderheavy scarletcrusaderlight "
     "souschef boralusguard *lilianvoss headlesshorseman piratebaron legionrifleman boastfulsquire"},
    {"Worgen",
     "*genn=genngreymane"},
    {"Blood elves and high elves",
     "*alleria *sylvanas=ladysylvanas=ladysylvanaswindrunner *vereesa *kaelthas *liadrin *lorthemar *valeera "
     "*nathanos *umbric *dorithur *lyssabeldawnpetal"},
    {"Night elves and nightborne",
     "*illidan=illidandark *tyrande *malfurion=malfurionstormrage *maiev *shandris *fandralstaghelm "
     "*thalyssra *grandmagistrixelisande *cordana=miev=felcordana archdruid warden *kithix"},
    {"Dwarves and earthen",
     "*magnibronzebeard=magni *moira=moirathaurissan thaurissan forgeweaveraraz skardyn highspeakerbrinthe "
     "highspeakereirich"},
    {"Gnomes",
     "*mekkatorque *chromie sapper"},
    {"Goblins and hobgoblins",
     "*gallywix *gazlowe *renzik *nikkithefixer"},
    {"Orcs",
     "*thrall *garrosh *grommash *grommloc *durotan *guldan *nerzhul *kargath=kargathbladefist *saurfang *rexxar "
     "*blackhand *killrogg=kilrogg gorefiend *terongorefiend hulkedorc shattered"},
    {"Tauren and taunka",
     "*bainebloodhoof=baine grimtotem"},
    {"Trolls",
     "*voljin *zekhan *zul *zuljan *zuljarra *zuljin *bwonsamdi *kingrastakhan *talanji=princesstalanji hakkar "
     "muehzala *lordmalacrass=malacrass nekzali kingdazar rakazodu varanqul"},
    {"Pandaren",
     "*chenstormstout=chen *shaohao *lili"},
    {"Murlocs and gorlocs",
     "murkastrasza murky finduin"},
    {"Naga",
     "*azshara *ladyvashj *ladynazjar"},
    {"Haranir and rutaani",
     "*orweyna *hannan *ruia elderigira elderrashok"},
    {"Vrykul and drust",
     "kingymiron helyra eyris horisath"},
    {"Ethereals and brokers",
     "*locuswalker *venari *azir *nexuskingsalhadaar=salhadaar soulbindernaazindhri *soulscribe attendantoribos"},
    {"Eredar and jailers",
     "*archimonde *kiljaeden perotharn"},
    {"Draenei and broken",
     "*velen *akama lightmother"},
    {"Dreadlords",
     "*varimathras *malganis"},
    {"Satyrs",
     "*xavius"},
    {"Pit lords",
     "brutallus reanimatedmannoroth"},
    {"Other demons",
     "xalzaix diablo *lordkezzak"},
    {"Venthyr",
     "*denathrius *protodenathrius"},
    {"Kyrians",
     "*kleia *pelagos archon *arbiter"},
    {"Maldraxxus and the Maw",
     "*primus *protoprimus *draka soulengine wellofsouls *mawjailer"},
    {"Fauns, sprites and fae",
     "*winterqueen *protowinterqueen *nymue brownie tenders"},
    {"Liches and necromancers",
     "*kelthuzad coldwraith wight"},
    {"Death knights",
     "darkofknight *mograine"},
    {"Nerubians",
     "*queenansurek blistercreep"},
    {"Centaurs, dryads and keepers",
     "*cenarius grovemanfemale grovemanmale"},
    {"Fire elementals",
     "ragnaros *smolderon babyragnoros"},
    {"Water and ice elementals",
     "frostlord neptulon shirenkboss tidalguardian"},
    {"Air elementals",
     "alakir thunderaan murmur wailingwindscreature"},
    {"Earth elementals",
     "therazane rageofazshara heartofthemountain fractillus tectus crystallinemonster"},
    {"Ogres and ogron",
     "chogall romogg"},
    {"Gronn and ettins",
     "magnaron"},
    {"Void creatures",
     "dimensius=dimensiusboss *xalatath muru"},
    {"Gnolls and kobolds",
     "hogger snobold mukleech"},
    {"Mantid, aqir and silithid",
     "quirajgladiator quirajprophet mercilessone"},
};

/// Files whose words mislead or mean nothing, by how the name begins: `nian$` is all
/// of it, and `*druidcat` is anywhere in `folder/name`. The first that fits decides.
constexpr KindRule kBeginnings[] = {
    {"Druid forms",
     "*druidbear *druidcat *druidowlbear *druidflight *druidtravel *druidaquatic *druidtree *orca_druid "
     "*stormcrowdruid *fandralfire"},
    {"Horses",
     "alliancepvpmount hhmount hhgroundmount inariusmount dkmount nightmare$ gorgon101 warlockmount paladinmount "
     "tyraelmount terongorefiend_mounted"},
    {"Wolves and worgs",
     "hordepvpmount"},
    {"Dogs, hounds and hyenas",
     "undeadbeast nian$ hyena2goblin"},
    {"Cats",
     "dhmount$ firecatmount monk_xuen_low monkmount suramarmount feasel viciousgoldenking pixiu"},
    {"Bears and pandas",
     "lilursoc"},
    {"Observers and beholders",
     "*eyeofkilrog"},
    {"Faceless ones",
     "facelessgeneral"},
    {"Demon hunters",
     "dhmale dhfemale"},
    {"Fish and sea animals",
     "leviathan"},
    {"Signs and banners",
     "battlestandard"},
    {"Bats",
     "30thbatmount"},
    {"Felbats",
     "battaxi dhmount2"},
    {"Small animals",
     "jimothy pineconecritter"},
    {"Deer, moose and antelope",
     "malorne$ kareshroamer"},
    {"Eagles, owls and ravens",
     "huntermount roguemount priestmount mawexpansionflier"},
    {"Other birds",
     "kareshflyer monk_chiji blindcaveskipper somnowlloa"},
    {"Apes and monkeys",
     "babywinston"},
    {"Boars and pigs",
     "encrypted06"},
    {"Gryphons",
     "encrypted21"},
    {"Hippogryphs",
     "hippogryphmount"},
    {"Wyverns",
     "encrypted22"},
    {"Faerie dragons",
     "encrypted08"},
    {"Crocodiles and lizards",
     "crocsun"},
    {"Snakes and serpents",
     "slith twinfangs sszorak"},
    {"Crabs and shellfish",
     "crabtuskarrmount"},
    {"Insects",
     "baneling zerglingpet"},
    {"Worms, snails and slugs",
     "boggorm writhes stalkermount$ stalker$ viciousgorm"},
    {"Dragons",
     "rionthus nutraal warriormount diurna voiddragonmount encrypted16"},
    {"Drakes",
     "kaijugladiatormount"},
    {"Dragonspawn and drakonids",
     "tarasek"},
    {"Fire elementals",
     "solarflare amalgamofrage 8fx_generic_fire creature_burningash"},
    {"Air elementals",
     "shamanmount lightningbolt balllightning"},
    {"Slimes and oozes",
     "greaterslime creature_goo_orb"},
    {"Totems",
     "monsterlure voljin_serpentward"},
    {"Treants and ancients",
     "forceofnature"},
    {"Plants and fungi",
     "tripod"},
    {"Titans and keepers",
     "darkwatcher kologarn koloarm algalon"},
    {"Val'kyr",
     "avengingangel tyraelpet"},
    {"Ghosts and spirits",
     "shadowlandssoul ferryman lillianssoul"},
    {"Liches and necromancers",
     "mininaxx ministerofdeath"},
    {"Humans",
     "landro alliancerider witch$ renfiretongue platoonorcs kunautumnlight anjiautumnlight"},
    {"Orcs",
     "horderider warlord$ trm_garrison_h"},
    {"Tauren and taunka",
     "tochocloudhide tauren_mountedcanoe"},
    {"Hozen and virmen",
     "sherpa hoptallus"},
    {"Vulpera and sethrak",
     "refti"},
    {"Vrykul and drust",
     "gatekeeper runesmith"},
    {"Draenei and broken",
     "felbroken"},
    {"Drogbar and troggs",
     "bromach"},
    {"Primalists and djaradin",
     "karshsteelbender"},
    {"Dreadlords",
     "dreadqueen"},
    {"Eredar and jailers",
     "trigore barbecuedzovaal"},
    {"Venthyr",
     "bloodqueen bloodboundhorror"},
    {"Naga",
     "ashvanemonstrosity"},
    {"Shredders and mechs",
     "geargrinder dronecallerboss giro"},
    {"Golems and constructs",
     "progenitorbot protobot councilsentinelboss chessmount automaton"},
    {"Robots",
     "gnomebot2 onearmedbandit encrypted17"},
    {"Tanks and siege engines",
     "azeritewarmachine creature_6ih_ironhorde_warmachine alliancebomb ograid_engine 6du_hellfireraid_felsiege "
     "*gnomespidertank/ *flameleviathan"},
    {"Flying machines and airships",
     "airshipmount goblinhotairballoon"},
    {"Carpets, brooms and books",
     "magemount hearthstonemount paperairplane"},
    {"Cars, bikes and carts",
     "drivemount encrypted05"},
    {"Goats, sheep and cattle",
     "brewfestmount encrypted14"},
    {"Void creatures",
     "nhallish lifeburden"},
    {"Old gods and tentacles",
     "vaultguardian vashnik creature_grippinghatred nzothworm yoggsaron"},
    {"Mana creatures",
     "magehunter arcanefamiliar"},
    {"Fauns, sprites and fae",
     "firedancer"},
    {"Household things",
     "band_drumset snowkid nightmarebellpet tikiman mimicpresent voodoodoll blackrockv2_shieldgong creature_seesaw "
     "11fx_winterholiday 6hu_lumbermill exp10_20anniversary igc_queensgift igc_sash"},
    {"Crystals, portals and orbs",
     "powerspark fireforceshield dragonbreath_sinestra 10xpashflake primalistorb creature_scourgecrystal "
     "creature_nagadistiller creature_etherealstorm dragonlavaorb corrupted_deathwing_missile"},
    {"Helpers and tests",
     "sandbox_horsefire uvmap"},
    {"Weapons and tools",
     "repairbeam"},
};

/// What an elemental is of. The first with a word of the name decides.
constexpr KindRule kElements[] = {
    {"Fire elementals", "fire lava magma flame molten fel burning"},
    {"Water and ice elementals", "water ice frost snow kelp tide tidal sea oil acid mercury hydro"},
    {"Air elementals", "air wind storm lightning thunder sky cloud"},
    {"Earth elementals", "earth stone rock crystal sand azerite slag magnetic heart"},
};

std::string_view Singular(std::string_view word) {
    return word.ends_with('s') ? word.substr(0, word.size() - 1) : std::string_view();
}

} // namespace

std::string_view FolderOf(CreatureType type) {
    static constexpr std::string_view kNames[] = {
        "Beasts", "Dragonkin", "Demons",     "Elementals",  "Giants",
        "Undead", "Humanoids", "Mechanical", "Aberrations", "Objects and effects"};
    static_assert(std::size(kNames) == static_cast<usize>(CreatureType::Count));
    return kNames[static_cast<usize>(type)];
}

std::string_view RestOf(CreatureType type) {
    static constexpr std::string_view kNames[] = {
        "Other beasts", "Other dragonkin", "Other demons",     "Other elementals",  "Other giants",
        "Other undead", "Other humanoids", "Other mechanical", "Other aberrations", kHelpers};
    static_assert(std::size(kNames) == static_cast<usize>(CreatureType::Count));
    return kNames[static_cast<usize>(type)];
}

std::optional<CreatureType> CreatureTypeOfGame(u32 id) {
    switch (id) {
    case 1:
    case 8: // Critter
        return CreatureType::Beast;
    case 2:
        return CreatureType::Dragonkin;
    case 3:
        return CreatureType::Demon;
    case 4:
        return CreatureType::Elemental;
    case 5:
        return CreatureType::Giant;
    case 6:
        return CreatureType::Undead;
    case 7:
        return CreatureType::Humanoid;
    case 9:
        return CreatureType::Mechanical;
    case 15:
        return CreatureType::Aberration;
    default:
        return std::nullopt;
    }
}

const CreatureKind* CreatureKinds::Named(std::string_view name) {
    const auto it =
        std::find_if(std::begin(kKinds), std::end(kKinds), [&](const CreatureKind& kind) { return kind.name == name; });
    return it == std::end(kKinds) ? nullptr : it;
}

CreatureKinds::CreatureKinds(const CreatureWords& words) : words_(words) {
    for (const CreatureKind& kind : kKinds)
        EachWord(kind.words, [&](std::string_view word) {
            const usize weak = word.find_first_not_of('~');
            meaning_.emplace(word.substr(weak), Meaning{&kind, static_cast<u8>(weak)});
        });
    for (const KindRule& rule : kIndividuals)
        EachWord(rule.words, [&](std::string_view word) {
            const bool story = word.starts_with('*');
            word.remove_prefix(story ? 1 : 0);
            const std::string_view name = word.substr(0, word.find('='));
            for (std::string_view rest = word; !rest.empty();) {
                const usize end = std::min(rest.find('='), rest.size());
                individuals_.emplace(rest.substr(0, end), Individual{Named(rule.kind), name, story});
                rest.remove_prefix(std::min(end + 1, rest.size()));
            }
        });
    for (const KindRule& rule : kBeginnings)
        EachWord(rule.words, [&](std::string_view word) { beginnings_.push_back({word, Named(rule.kind)}); });
}

std::string_view CreatureKinds::Known(std::string_view word) const {
    if (const auto it = meaning_.find(word); it != meaning_.end())
        return it->first;
    const auto it = meaning_.find(Singular(word));
    return it == meaning_.end() ? std::string_view() : it->first;
}

const CreatureKind* CreatureKinds::OfWord(std::string_view word) const {
    const auto it = meaning_.find(word);
    return it == meaning_.end() ? nullptr : it->second.kind;
}

CreatureKinds::Said CreatureKinds::SaidBy(WordSpan words) const {
    Said said;
    std::string both;
    for (usize i = 0; i < words.size(); ++i) {
        if (i + 1 < words.size()) {
            both.assign(words[i]).append(words[i + 1]);
            if (const auto it = meaning_.find(both); it != meaning_.end() && it->second.weak == 0) {
                said.strong = it->first;
                ++i;
                continue;
            }
        }
        const std::string_view word = Known(words[i]);
        if (word.empty())
            continue;
        const u8 weak = meaning_.find(word)->second.weak;
        if (weak == 0)
            said.strong = word;
        else if (weak == 1 || said.weak.empty() || meaning_.find(said.weak)->second.weak > 1)
            said.weak = word;
    }
    return said;
}

std::string_view CreatureKinds::KindWord(WordSpan words) const {
    return SaidBy(words).strong;
}

const Individual* CreatureKinds::WhoIs(WordSpan words) const {
    WordList named;
    std::copy_if(words.begin(), words.end(), std::back_inserter(named),
                 [](std::string_view word) { return !IsNumber(word); });
    constexpr usize kMostWords = 4;
    std::string name;
    for (usize count = std::min(kMostWords, named.size()); count > 0; --count)
        for (usize from = 0; from + count <= named.size(); ++from) {
            name.clear();
            for (usize i = from; i < from + count; ++i)
                name += named[i];
            if (const auto it = individuals_.find(name); it != individuals_.end())
                return &it->second;
        }
    return nullptr;
}

const CreatureKind* CreatureKinds::OfText(std::string_view text) const {
    std::string small;
    for (const char c : text)
        if (c != '\'')
            small.push_back(static_cast<char>(LowerAscii(c)));
    const Said said = SaidBy(words_.Of(small));
    return OfWord(said.strong.empty() ? said.weak : said.strong);
}

const CreatureKind* CreatureKinds::OfFile(std::string_view folder, std::string_view stem) const {
    std::string whole(folder);
    whole.append("/").append(stem);
    for (const Beginning& each : beginnings_) {
        const std::string_view name = each.name;
        if (name.starts_with('*') ? whole.find(name.substr(1)) != std::string::npos
            : name.ends_with('$') ? stem == name.substr(0, name.size() - 1)
                                  : stem.starts_with(name))
            return each.kind;
    }
    const WordList own = words_.Of(stem), above = words_.Of(folder);
    // A mechanical wolf is a machine.
    for (const std::string_view word : own)
        if (IsOneOf(word, "mechanical mechano mecha clockwork robot robo"))
            return Named("Robots");
    for (const WordList* words : {&own, &above}) {
        const Said said = SaidBy(*words);
        const Individual* who = said.strong.empty() ? WhoIs(*words) : nullptr;
        const CreatureKind* kind = who ? who->kind : OfWord(said.strong.empty() ? said.weak : said.strong);
        if (!kind)
            continue;
        if (kind->name == "Other elementals")
            for (const KindRule& element : kElements)
                if (std::any_of(own.begin(), own.end(),
                                [&](std::string_view word) { return IsOneOf(word, element.words); }))
                    return Named(element.kind);
        return kind;
    }
    return nullptr;
}

} // namespace whiteout::flakes::io::wow::smart
