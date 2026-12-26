#include "io/smart/wow/creatures_words.h"

#include "io/name_filter.h" // LowerAscii

namespace whiteout::flakes::io::wow::smart {

namespace {

/// What the file names are made of. A word made of two is here only where the two
/// would say something else: a `pitlord` is no lord of a pit.
constexpr std::string_view kWords =
    "abdomen abomination abyssal acid aether aggramar air airship akama akilzon alakir alert alex alexstrasa "
    "alexstrasza algalon alglon alleria alliance alora alpaca alt amalgam amani amanthul amber ammunae amount "
    "ancient anduin angel anger animal anims anji annihilator anniversary anomaly ansurek ant antelope anubisath "
    "anvil ape apocalyptic apothecary apprentice aqir aquatic arakkoa arathi arator araz arbiter arcane archdruid "
    "archer archery archimonde architect archon arctic ardenweald arfus argent argus arm armadillo armed armor "
    "armored arrow arthas artifact ascendant ash ashenvale ashflare ashvane aspirant assassin astronomer athissa "
    "atramedes attendant aussie automaton autumnlight avenging axe axolotl azerite azir azmerloth azshara azsharan "
    "azurgoz baboon baby back backpack backplate bag baine bake baked ball ballista balloon balloonbox balls band "
    "bandit baneling banner banshee barad barbecued baron base basic basilisk bastion bat batch battle battleguard "
    "battlepet battlesaur beaky beam bear beast beaver bee beetle behemoth beholder bell bernard berserker big bio "
    "bird birds birth black blackhand blackrock blacksmith bladefist blades blaumeux blind blingtron blistercreep "
    "blizzard blizzcon block blood bloodbound bloodelf bloodhoof bloodknight bloodtick bloodtotem bloom blue boar "
    "boastful boat body bog bogbeast bolt bolvar bomb bomber bombot bone boneguard bonfire book boralus borer boss "
    "bot botani botanist boulder bound bounty bracers brain brass brawler breaker brew brewfest brinthe broken "
    "broker bromach brontosaurus bronze bronzebeard broom broomstick brown brownie brutallus brute bubble buff bug "
    "builder bull bulldog bunch bunny burden buried burning burnt bush but butcher butterfly buzzard bwonsamdi cage "
    "calia caller camel candle cannon cannonball canoe canopy captain captured capybara car caravan card "
    "carnivorous carpet carriage carrion carrionbird cart caster cat cataclysm catapult caterpillar cathedral "
    "cauldron cave celestial cenarius centaur center centurion ceros chain chains chameleon chaos char charger chef "
    "chen chess chest chicken chieftain chihuahua chiji child chimaera chimera chinese chogall chopper chromatic "
    "chromie citizen clam clan clans classic claw cleft clefthoof clefthoove clickable clockwork closed cloud "
    "cloudhide cluster cobra cockatrice cockroach cocoon coldwraith collapsing collar collision colossus combat "
    "commander companion compy condor constellar construct construction consumptor cook copter coral cordana core "
    "corehound corgi cork corn corrupt corrupted cosmic costume council councilor cow crab crack craft crane crate "
    "crawler crawling creature creeper crewman cricket critter croc crocodile crocolisk crow crowd crusader crypt "
    "cryptfiend cryptlord crystal crystalline crystalsong cthun cub cupid custom cute cutter cycle damaged danath "
    "dancer dark darkfallen darkhound darkmoon darkshade darkshore darkspear darkwatcher darkwell dartfrog dawn "
    "dazar dead deadeye death deathguard deathwing deck decomposer decoration deep deepearth deepflayer deepholm "
    "deepsea deepstrider deer defense demo demolisher demon den denathrius derek desert dessicus destroyed "
    "destroyer detective devil devilsaur devos devourer diablo diemetradon dimensional dimensius dinosaur dipped "
    "dire direhorn direwolf disc disciple diseased disguise disguised distiller diurna djaradin djinn doberman doe dog "
    "doll "
    "dolphin domino doomguard doomlord doomplate doragosa dorithur double doubt dps dracthyr draenei draenor dragon "
    "dragonbreath dragonfly dragonhawk dragonkite dragonman dragonspawn dragonturtle dragonwhelp draka drake "
    "drakeadon drakerider drakks drakonid dread dreadguard dreadlord dreadraven dream dreamsaber dredger dress "
    "drifter drill drip drive drogbar drone druid drumset drust drustvar dryad dryder duck dummy dungeon durotan "
    "dwarf dwarven eagle earth earthen earthshaker ebyssian edge eel egg eirich elder electric elekk elemental "
    "elementalist elementium elephant elf elisande elite emberthal emerald emerge emperor empowered empress "
    "enchanted encrypted energetic engine engineer enlightened ent entangling eonar epic eranog eredar escape "
    "ethereal etherial ettin eversong evil evolved explorer extractor eye eyeball eyestalk eyris face faceless "
    "facelessone facemask faeriedragon faerin faire falcon falcosaur fall falling familiar fandral fangs farmer fat "
    "faun fawn fear feasel feathered fel felbat felbeast felboar felbroken feldrake felfx felguard felhound "
    "felhunter feline fell felorc felreaver felsiege felstalker female feral ferret ferry fetish fez fied fiery "
    "fight finduin fire firebee firecat firefly firehawk firelight fish fisherman fixer flag flame flames flamingo "
    "flat flayer flesh fleshbeast flier flight flipper floating flower fluffy fly flyer flying focusing fog folded "
    "folk follow fomor footman footsoldier force forest forgeweaver form forsaken foul fox fractillus freezer freia "
    "frenzy frog frogduck front frost frostwolf frostwurm frostwyrm fuel fungal fungarian funsized furbolg fury "
    "future fyrakk gallywix garden gargoyle garrison garrosh gas gatekeeper gazelle gazlowe geargrinder geist gem "
    "general generic genesaur genn geode ghost ghostly ghoul giant gift gilgoblin gilneas giraffe giro gladiator "
    "glaive glaivethrower glider globe glove glowing glump gnarlroot gnoll gnome gnomebot goat goblin god gold "
    "golden goldfish golem golganneth goliath gong goo goose gorefiend goren gorgon gorgrond gorilla gorloc gorm "
    "grand grandvizier grave great greater green greench grell grey greymane grief grimtotem gripping grommash "
    "grommloc gronn gronnling ground grouper grove grovecrawler gruffhorn grunt gruntling gryphon guard guardian "
    "guarm guldan gull gun gymer gyro gyrocopter hag hair hakkar halazzi half hallowsend hammer hammerhead hamster "
    "hand hanging hannan harandar haranir hare harkoa harness harpoon harpy harronir harvest has hatchling hatred "
    "haunt hawk hawkstrider hd head headless heads heal healer healing heart hearthstone heavy hedgehog helheim "
    "hellfire hellhound helm helmet helya helyra herald hermit hex high highmaul highmountain hippo hippocampus "
    "hippogryph hivemind hmtauren hobgoblin hodir hog hogger hole holiday hologram holy home honorguard hood hopper "
    "hopping hoptallus horde horisath hornswog horror horse horseman hostile hot hotrod hound hover howler howling "
    "hozen hozu huf hufm huge hulk hulked hulkedorc hum human huml humm humn hums hunter hydra hydroling hyena ice "
    "iceberg icecrown icewall igc igira illidan illidans imp inarius incubus infernal infested infinite ink "
    "inquisitor insect invisibility invisible iridikron iron ironhorde isiset isle isles jade jaguar jailer jaina "
    "janalai jaw jellyfish jeweled jimothy jinyu jiro jormungar journal jubei juggernaut jungle junker kaelthas "
    "kaiju kakapo kalecgos kaliri karesh kargath karsh katherine kathune keeper keepers keg kelp kelthuzad kezan "
    "kezzak khadgar khan khazgoroth kid kiljaeden kill killer kilrog kilrogg king kings kirin kite kithix kitten "
    "kitty kleia knight kobold kobyss kodo kodobeast koloarml koloarmr kologarn komodo korkron korthazz koto kraken "
    "krakken kul kultiran kun kurog kvaldir kyrian lady ladybug ladyvashj lake lamp land landro lantern large "
    "larodar larva lasher last lava lavaworm leafbug leech left leg legacy legion legionnaire legs lesser lethon "
    "leviathan liadrin lich lieutenant life lifebinder light lightbloom lightforged lightning lil lili lilian lion "
    "liquid living lizard loa loan lobster lobstrok locust locuswalker log loot lootable lord lore lorthemar lost "
    "lothar louse love low lowpoly lowres lumbermill lunar lure lynx lyssabel mace machine madscientist mage "
    "magehunter maggot magi magic magical magistrix magma magnaron magnataur magni magtheridon maiev makrura "
    "malacrass maldraxxus male malfurion malganis malorne malygos mammoth man mana manafiend manawyrm mandible "
    "mandrake mannoroth manta mantid maria marine marmoset marmot marshal mask mastiff mathias matron maw mawrat "
    "mawroach mech mecha mechacycle mechagnome mechagon mechanical mechano mechanostrider mechastrider mechsuit "
    "medium medivh megalow mekkatorque melee menethil merchant merciless mercury merithra meteor mid midnight miev "
    "millhouse mimic mimiron mine minecart mini minion minister minstrel missile mist moarg mobat mock mod mograine "
    "mogu moira mole molten monk monkey monster monstrosity monstrous moon moonkin moose morchie moth mother "
    "motorcycle mount mountain mountaingiant mounted mouse mouth muehzala mukleech mule multi mummy murkastrasza "
    "murky murloc murmur murozond muru mushan mushroom muskox mutant mystic mythic naaru naazindhri naga naked "
    "nathanos nathrezim native nature naxx nazjar nazmir necro necromancer nefarian nekzali neltharion nemesis "
    "neptulon nerubian nerzhul nether netherdragon netherdrake netherstorm netherwing new newt nexus nhallish nian "
    "nightbane nightborne nightelf nightfallen nightmare nightsaber nikki noarmor noble noeffect noflag nofx non "
    "noname noparticles norgannon northrend nozdormu npc nut nymph nymue nzoth oarsman object objects observer "
    "obsidian octopus odyn of ogre ogremage ogrila ogron oil old one only onyx onyxia ooze open opossum oracle orb "
    "orc orca orchid orcs ordos orgrim oribos origin original ornate orweyna ostrich otter outland overcharged "
    "overfiend overlord owl owlbear owlcat ox oxen pack pain paladin palanquin pale panda pandaren pangolin panther "
    "panthera paper paragon parrot past peacekeeper peacock peasant pegasus pelagos pen penguin peon perotharn "
    "pestilence pet petal phantom phoenix pick pig piglet pigman pigmy pile pillar pinecone pink pirate pit pitlord "
    "pixie pixiu plague plain plane plank plant plate plated plushie pod podling poison poisonmist polarbear "
    "polymorphed pony ponytail pool popper porcupine portal posessed positioner possessed potadpole potatoad "
    "pounder power prairie prariedog present prey pride priest priestess primal primalist prime primordial primus "
    "prince princess progenitor projected projection prop prophet protector proto protodragon protodrake proudmoore "
    "pterodactyl pterois pterrodax pterrordax pudge pufferfish pug pummeler pumpkin pup purple pvp pygmy pyrogryph "
    "python qiraj qiraji queen queens quest quilen quilin quillboar quiraj raal rabbit raccoon racer rage ragnaros "
    "ragnoros raid rajah rakazodu ram raptor raptorial rashok rastakhan raszageth rat ravager raven ravencrest ray "
    "razorscale realm reanimated reaver red redemption reeves refti reindeer remora ren renathal renzik repair "
    "resin revenant revendreth rexxar rhino ribbon rickshaw rider riding rifleman rift right rim ringworm rionthus "
    "risen river roach road roamer robe robot roc rock rocket rockworm rogg rogue rolled rolypoly romogg roots rose "
    "rostrum rowboat ruby ruia rune runebear rusted rutaani sabellian saber saberon sabertooth sabre sabretooth "
    "saddle sage saint salamander salhadaar sand sandbox sandpiper sandstorm sandworm sapper saptor sargeras "
    "sarkareth sash satyr saurfang saurok saurolophus saw sawblade scaled scarab scarlet scientist scorchtail "
    "scorpid scorpion scourge scroll scrying sdr sea seagull seahorse seal sealion seamonster seat seawitch "
    "security seduction seesaw senegos sentinel sentry serpent sessile setesh sethrak sha shade shadebeast shaded "
    "shadow shadowflame shadowguard shadowlands shadowmoon shadowstalker shaggy shale shaman shandris shannox "
    "shaohao shark shattered sheep sher shield ship shirenk shivan shivarra shoveltusk shredder shrimp siberian "
    "side siege silithid silk silkworm silver simple sindragosa sinestra single sinstone siren skardyn skeletal "
    "skeleton skiff skipper skitterling skull skunk skyborne skywall slag sled sleigh slime slith sloth slow slug "
    "small smith smoke smolderon snail snake snakeoid snapdragon snaplizard snobold snow snowflake snowman solar "
    "solarflare soldier solid solo somnowl sorceress sorted soul soulbinder souls soulscribe sound sous space spark "
    "spawn spawnling speaker spear special specter spectral spell spellbreaker spells spice spider spiderling "
    "spidertank spiked spikes spiky spine spirit spitter splash spooky spore sporebat sporeling spring sprite "
    "square squid squire squirrel sszorak stack stag stage stagecoach staghelm stalk stalker stand standard star "
    "stasis state statue stave steam steamtank steed steel steelbender steward stinger stingray stone stoneforged "
    "storm stormcrow stormforged stormpike stormrage stormshield stormsong stormstout stream strider submarine "
    "succubus suit sulfur summer sun sunflower sunwalker super suramar surfboard surrender survey swallow swamp "
    "swan swarm swarmer swarmmother swashbuckler swift sword sylvanas symbol tabard tadpole taerar tail talanji "
    "talbuk tallstrider tame tank tarantula tarasek tarecgosa target taunka tauren taxi tectus temp tenders tendril "
    "tentacle terenas teron terra terrier terror terrorguard terros tess test thadrion thalyssra tharazun "
    "thaurissan the therazane thick thief thin thor thorn thorum thrall threshadon thresher throngus thrower "
    "thunder thunderaan thunderking thunderlizard tichondrius tick tidal tier tiger tigon tiki time tindral "
    "tinkerer tiny titan title toad tocho tol tolvir tongue tonk toothed toothless top tor torch tormentor tornado "
    "torso tortollan totem toucan toxic toy traditional transform transformed transport travel travelers treant "
    "treasure tree trex triceratops trigore trike trilobite tripod trogg troglodyte troll truesilver tsunami "
    "turalyon turkey turnip turret turtle tusk tuskarr twig twilight twilights twin twisted tyr tyrael tyrande "
    "ulatek uldum ultraxion umbric unarmed unbound undead underground underlight undermine underrot unicorn "
    "unsorted upper ursoc uther utility uvmap valeera valentines valkier valkyr vampire vampirebat vampyr vapor var "
    "varanqul varian varimathras vashj vashnik vault vehicle velen venari vendor venom vereesa vermin verming "
    "vertical vicious vigo vine viper virmen visage void voidcaller voidcrawler voidforged voidlord voidstone "
    "voidtouched voidwalker voidwraith volcoross voljin voodoo vortex voss vrykul vulpera vulpin vulture vyranoth "
    "wagon wailing war warbeast ward warden warforged warg warhorse warlock warlord warp warpstalker warrior "
    "warspear warthog wasp watcher water waycrest wealth weapon well wendigo were whack whale whelp white wicker "
    "wickerbeast wickerman wight wights wild willow wind window windrunner winds windserpent wing winged winston "
    "winter wisp witch withered wizard wolf wolfhawk wolpertinger wolvar wombat wood wooden woodpecker wooly worg "
    "worgen worm worse wounded wraith wrath wrathguard wrathion wrench writhe wrynn wurm wyrm wyrmtongue wyvern "
    "xalatath xalzaix xavius xuen yak yaungol yaunka year yellow yeti ymiron yoggsaron young yrel ysera zandalari "
    "zangarmarsh zebra zekhan zeliek zeppelin zergling ziggurat zippelin zombie zombified zone zovaal zul zuldrak "
    "zuljan zuljarra zuljin";

constexpr usize kLongestWord = 18;

} // namespace

bool IsOneOf(std::string_view word, std::string_view list) {
    bool found = false;
    EachWord(list, [&](std::string_view each) { found = found || each == word; });
    return found;
}

bool IsNameless(std::string_view stem) {
    return stem.find_first_not_of("0123456789") == std::string_view::npos || stem.starts_with("encrypted");
}

CreatureWords::CreatureWords() : cutter_([this](std::string_view word) { return Cost(word); }, kLongestWord) {
    EachWord(kWords, [&](std::string_view word) { own_.insert(word); });
}

void CreatureWords::Learn(std::string_view name) {
    std::string word;
    bool plain = true;
    const auto done = [&] {
        if (plain && word.size() > 2)
            learned_.insert(word);
        word.clear();
        plain = true;
    };
    for (const char each : name) {
        const char c = static_cast<char>(LowerAscii(each));
        if (c == ' ' || c == '-')
            done();
        else if (c >= 'a' && c <= 'z')
            word.push_back(c);
        else if (c != '\'' && c != ',')
            plain = false; // No file name has it.
    }
    done();
}

// Two words of ours are cheaper than one of the game's, `dream` `stag` than
// `Dreamstag`, and that one is cheaper than what nobody knows. The short ones are
// in too many words by chance.
double CreatureWords::Cost(std::string_view word) const {
    const double few = word.size() < 4 ? 3.0 : 0.0;
    if (own_.contains(word))
        return 9.0 + few;
    if (learned_.contains(word))
        return 19.0 + few;
    return 16.0 + 3.2 * static_cast<double>(word.size());
}

WordList CreatureWords::Of(std::string_view stem) const {
    WordList out;
    for (const std::string_view run : RunsOf(stem)) {
        if (run.size() < 3 || IsNumber(run)) {
            out.push_back(run);
            continue;
        }
        usize at = 0;
        for (const std::string& word : cutter_.Cut(run)) {
            out.push_back(run.substr(at, word.size()));
            at += word.size();
        }
    }
    return out;
}

} // namespace whiteout::flakes::io::wow::smart
