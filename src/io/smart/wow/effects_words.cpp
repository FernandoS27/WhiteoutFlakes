#include "io/smart/wow/effects_words.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

namespace whiteout::flakes::io::wow::smart {

namespace {

constexpr u32 E(Element element) {
    return static_cast<u32>(element);
}

constexpr WordRow kElements[] = {
    {E(Element::Fel),
     "fel felfire felflame felstorm felblade demonic demon demons doom chaos chaotic legion infernal hellfire "
     "felguard imp imps metamorphosis eyebeam felburst felnova felshock illidari dreadlord eredar nathrezim "
     "soulfire immolationaura havoc sargeras kiljaeden antorus felhound felhunter felforge"},
    {E(Element::Void),
     "void null entropy entropic cosmic abyss abyssal netherstorm voidform voidtouched oldgod nzoth yogg cthun "
     "nyalotha twilight umbral dimensius blackhole devouring devour singularity oblivion tentacle tentacles "
     "insanity insane madness faceless ethereal darkstar xalatath voidbolt voidelf gravity corruption corrupted "
     "corrupting nullification gravitational"},
    {E(Element::Shadow),
     "shadow shadows shadowy dark darkness curse cursed curses shadowflame shadowbolt shade shades night nightmare "
     "hex hexed haunt haunting agony gloom dusk eclipse black dread terror fear nether malefic malediction "
     "hexblade shadowmeld umbra banish evil sinister drain siphon witch voodoo mojo jinx"},
    {E(Element::Fire),
     "fire flame flames flaming firestorm fireball firebolt fireblast firenova flamestrike burn burning burns "
     "ember embers lava magma molten blaze blazing inferno scorch scorching scorched incinerate immolate "
     "immolation pyro pyroblast heat heated combust combustion volcano volcanic eruption meteor meteors cinder "
     "cinders ash ashes ashen sear searing smolder smoldering ignite ignition phoenix dragonbreath flamebreath "
     "hearth torch bonfire campfire brazier slag napalm wildfire conflagrate conflagration backdraft ragnaros "
     "firelands heatwave char charred scald candle furnace kindle livingbomb hot flameshock lavaburst lavaflow "
     "lavalash flamethrower firebrand sunfire rainoffire spitfire fiery"},
    {E(Element::Frost),
     "frost ice icy icicle frozen freeze freezing frostbolt frostfire snow snowball snowstorm snowflake blizzard "
     "chill chilling chilled cold glacial hail winter wintry frostbite iceberg icebolt iceblock icebarrier "
     "icelance froststrike howlingblast frostorb hoarfrost permafrost arctic frigid icecrown lichking cryo "
     "coldsnap subzero frostmourne deepfreeze"},
    {E(Element::Arcane),
     "arcane mana spellfire arcanic magic magical mage portal portals teleport teleportation rune runes runic "
     "astral polymorph evocation spellblade leyline ley nightborne nightwell enchant enchanted enchantment "
     "enchanting dispel spellsteal counterspell kirintor dalaran telemancy blink timewarp timelord time temporal "
     "chrono chronomatic hourglass bronze titan titans titanic constellar constellation constellations celestial "
     "star stars starfall starsurge starfire moonfire moon lunar cosmos orrery invisibility invisible illusion "
     "mirrorimage magi warp nexus conjure alter arcaneshot barrage sorcery wizard scry"},
    {E(Element::Holy),
     "holy light lightbeam divine sacred radiant radiance solar sun sunwell smite blessing bless blessed heal "
     "healing heals healed prayer renew renewing resurrect resurrection consecrate consecration judgment judgement "
     "avenger avengers crusader crusade templar naaru anduin priestess benediction penance angelic angel holynova "
     "halo beacon lightforged lightwell seraphim sanctify sanctified sanctuary spiritofredemption hope dawn "
     "dawnbreaker luminous glory verdict exorcism absolve absolution salvation kyrian ascended ascension aegis "
     "purify purifying cleanse cleansing guardianspirit flashheal lightbloom blinding"},
    {E(Element::Nature),
     "nature natural leaf leaves leafy vine vines thorn thorns thorny root roots rooted entangling entangle "
     "bramble brambles spore spores mushroom mushrooms fungal fungus plant plants wild wildgrowth grove seed seeds "
     "bloom blooming blossom blossoms flower flowers petal petals tree trees treant dream emerald druid moss "
     "pollen lifebloom rejuvenation regrowth swiftmend barkskin verdant growth fairy faerie fae nightfae "
     "ardenweald drust botani podling swarm insect insects bug bugs bees bee moth butterfly butterflies wasp wasps "
     "locust locusts beetle beetles lifebinder ysera cenarius jungle swamp typhoon autumn spring amirdrassil web "
     "webs spider spiders cocoon silk scarab nerubian bamboo grass dreamwalker"},
    {E(Element::Poison),
     "poison poisoned poisonous venom venomous toxic toxin toxins acid acidic slime slimy ooze oozing gas goo goop "
     "sludge plague plagued plaguebearer disease diseased pestilence pestilent putrid rot rotting rotten contagion "
     "infected infection infest infested infestation noxious bile vile virulent spit vomit stench blight blighted "
     "radiation radioactive caustic corrosive corrosion chemical alchemist mutagen festering amber stinky fumes "
     "mucus snot muck ichor tar oil"},
    {E(Element::Lightning),
     "lightning thunder thunderous thunderstorm storm storms stormy stormstrike electric electrical electricity "
     "electrify electrocute shock shocking static spark sparks sparky chainlightning lightningbolt lightningshield "
     "lightningstrike volt voltaic tesla thunderclap thorim ascendance ballightning stormsage stormcaller "
     "stormkeeper stormbringer raszageth overcharge overload conductor ionized galvanic zap plasma energize"},
    {E(Element::Wind),
     "wind winds crosswinds windy tornado tornadoes cyclone cyclones whirlwind hurricane gust gale galeforce air "
     "breeze zephyr tempest twister windfury windwalker windrush updraft aerial cloud clouds cloudy skyfury "
     "jetstream windshear"},
    {E(Element::Water),
     "water watery bubble bubbles bubbling tidal tide tides wave waves tsunami rain rainy raindrop splash "
     "splashing whirlpool riptide geyser aqua aquatic sea ocean mist mists misty vapor steam hydro jinyu torrent "
     "river surge drown drowning flood naga nazjatar azshara kultiras tidesage waterfall waterspout brine brackish "
     "kvaldir healingrain deluge jets fish fishing healingtide ink"},
    {E(Element::Earth),
     "earth earthen earthquake rock rocks rocky stone stones boulder boulders sand sandy sandstorm dust dusty "
     "dustcloud dustfall crystal crystals crystalline quake mud muddy dirt mountain gravel shale shard shards "
     "petrify petrified petrification tremor fissure stalagmite stalactite rubble debris ground groundcrack crack "
     "cracks crackle upheaval burrow burrowearth burrowing dig digging spike spikes obsidian basalt granite "
     "sinkhole geode gem gems diamond ruby sapphire topaz avalanche landslide lodestone earthshock earthspike "
     "earthshield earthgrab desert goren drogbar"},
    {E(Element::Blood),
     "blood bloody bleed bleeding gore gory sanguine hemorrhage hemo heartstrike bloodboil bloodlust bloodthirst "
     "flesh fleshy vampiric vampire venthyr crimson exsanguinate deathstrike bloodsplat bloodtroll bloodworm "
     "bloodgod ghuun lacerate wound wounds gorefiend mutilate eviscerate entrails guts maim rend"},
    {E(Element::Death),
     "death deathknight necro necrotic necromancy necromancer necrolord undead bone bones boney bonestorm skeleton "
     "skeletal ghost ghosts ghostly spectral spirit spirits soul souls wraith banshee grave graves tomb crypt "
     "corpse corpses reaper reaping deathanddecay deathcoil deathgrip ghoul ghouls unholy lich maldraxxus "
     "maldraxxi anima maw mawsworn jailer torghast domination stygian torment tormented bastion ancestor ancestral "
     "ancestors apparition wail haunted phantom phantasm scourge runeforge gargoyle darksoul soulshard soulstone "
     "afterlife kelthuzad ossuary marrow"},
    {E(Element::Sha),
     "sha shaofpride pride shamask shaofanger"},
    {E(Element::ChiAndJade),
     "jade chi chitorpedo chiburst zen brew keg beer monk jadeserpent xuen yulon niuzao chiji celestials pandaren "
     "pandaria mogu mantid pandarian xuenlightning"},
    {E(Element::Machine),
     "mech mechanical mechagon mechagnome robot robotic goblin gnome gnomish gnomeregan engineer engineering "
     "engineers gear gears rocket rockets bomb bombs bomber explosive explosives explosion explosions "
     "explode exploding mine mines dynamite grenade grenades turret laser lasers gun guns gunshot cannon cannons "
     "cannonball bullet bullets shell artillery mortar shrapnel saw sawblade drill motor machine tank mekkatorque "
     "blackfuse gallywix undermine firearm firearms flamer flak scrap nitro turbo detonate detonation detonator "
     "shotgun rifle ammo ammunition munition blastwire hologram holographic scan scanner robo construct powder "
     "gunpowder xplosion tnt xray circuit"},
    {E(Element::Strikes),
     "slash slashes slashing sword swords axe axes blade blades bladestorm arrow arrows cleave cleaving strike "
     "strikes shout roar whirl spear spears dagger daggers knife knives fanofknives throw throwing shuriken "
     "shurikens kick kicks punch punches slap fist fists bash slam smash shield shields shieldwall shieldslam "
     "pierce piercing impale sweeping warcry war warrior warbreaker mortalstrike execute glaive glaives glaivetoss "
     "javelin chain chains hook hooks net trap traps whip claw claws bite swipe hammer hammers mace shot shots "
     "volley multishot aimedshot steadyshot stun dazed daze stunned knockback parry dodge rampage enrage rage fury "
     "berserk berserker heroic heroicstrike colossus sunder overpower taunt battle battleshout recklessness bola "
     "lance scythe polearm crossbow bow quiver stab swing slice boomerang melee"},
    {E(Element::Smoke),
     "smoke smoky smokebomb fog foggy haze dustfog fume soot dungeonfog fogvolume stealth vanish"},
    {E(Element::Food),
     "food feast drink drinking cook cooking soup stew cake pie banquet pandarianbanquet thanksgiving wine ale "
     "mead coffee tea turkey bread cheese meat noodle noodles chef oven grill portablepartyplatterdesserts candy "
     "chocolate dessert desserts"},
    {E(Element::Parties),
     "firework fireworks confetti balloon balloons party holiday holidays love heartflower valentine present "
     "presents gift gifts pumpkin halloween hallowsend winterveil brewfest noblegarden egg eggs easter lantern "
     "lanterns festival carnival darkmoon birthday anniversary music musical note notes dance dancing celebration "
     "cheer confettis ribbonpole maypole midsummer trick treat"},
};

/// Words of file names that the game's own names have not, or hardly.
constexpr std::string_view kMoreWords =
    "wedge valentine valentines christmas mass footstep snowflake centered hoofprint thruster ampoule lumbermill "
    "shannox djinn gloomy pathetic devastation station outland roman candle wave extra projected skybox arrak "
    "ashran billboard mesh puffy buffet waterfall doodad platform destroyed target shaded unshaded banner statue "
    "eagle spotting dashed circle square magnify ray feldspar falloff woke elbow shoulder gauntlet helm caustic "
    "caustics immerge emerge captured node council transition visual effect state start end loop small large long "
    "short left right front back top bottom floor ceiling wall door corner ring orb pulse trail glow "
    "stylized beastial detention shamanistic absorbtion vengeance incanters jailers";

/// The small words of a title.
constexpr std::string_view kSmall[] = {"of", "the", "and", "to", "in", "a", "at", "on", "by", "for", "with"};
/// Words of two letters that names are cut by: others would cut everything.
constexpr std::string_view kShort[] = {"of", "to", "in", "a", "at", "on", "by", "up", "no"};

template <usize N>
bool IsOneOf(const std::string_view (&words)[N], std::string_view word) {
    return std::find(std::begin(words), std::end(words), word) != std::end(words);
}
bool IsNumber(std::string_view word) {
    return word.find_first_not_of("0123456789") == std::string_view::npos;
}

constexpr usize kLongestWord = 20;

} // namespace

// ---- Elements --------------------------------------------------------------

std::string_view ElementName(Element element) {
    static constexpr std::string_view kNames[] = {
        "Other effects", "Fel",
        "Sha",           "Void",
        "Blood",         "Poison",
        "Lightning",     "Frost",
        "Fire",          "Holy",
        "Arcane",        "Nature",
        "Water",         "Shadow",
        "Death",         "Wind",
        "Earth",         "Chi and jade",
        "Machine",       "Weapons and strikes",
        "Smoke, fog and dust", "Food and drink",
        "Parties and holidays",
    };
    static_assert(std::size(kNames) == static_cast<usize>(Element::Count));
    return kNames[E(element)];
}

Element ElementOfSchools(u32 schools) {
    struct SchoolRow {
        u32 schools;
        Element element;
    };
    // One bit each, and the mixes that have a name of their own.
    static constexpr SchoolRow kSchools[] = {
        {2, Element::Holy},    {4, Element::Fire},    {8, Element::Nature},      {16, Element::Frost},
        {32, Element::Shadow}, {64, Element::Arcane}, {6, Element::Holy},        {12, Element::Fire},
        {20, Element::Frost},  {24, Element::Frost},  {36, Element::Fire},       {48, Element::Shadow},
        {72, Element::Nature}, {10, Element::Holy},   {34, Element::Holy},       {40, Element::Shadow},
        {80, Element::Frost},  {68, Element::Fire},   {66, Element::Holy},       {96, Element::Shadow},
        {106, Element::Void},  {124, Element::Fel},   {126, Element::Fel},       {28, Element::Lightning},
    };
    const auto it = std::find_if(std::begin(kSchools), std::end(kSchools),
                                 [&](const SchoolRow& row) { return row.schools == schools; });
    return it == std::end(kSchools) ? Element::None : it->element;
}

Element ElementOfWords(std::span<const std::string> words) {
    static const WordTable kTable(kElements);
    std::array<u32, static_cast<usize>(Element::Count)> counts{};
    u32 best = 0;
    for (const std::string& word : words)
        if (const u32* element = kTable.Find(word); element && ++counts[*element] > counts[best])
            best = *element;
    for (u32 element = 1; element < E(Element::Wind); ++element)
        if (counts[element] != 0)
            return static_cast<Element>(element);
    return static_cast<Element>(best);
}

// ---- WordTable -------------------------------------------------------------

WordTable::WordTable(std::span<const WordRow> rows) {
    for (const WordRow& row : rows)
        for (const std::string_view word : PartsOf(row.words, " "))
            values_.try_emplace(word, row.value);
}

// ---- Vocabulary ------------------------------------------------------------

Vocabulary::Vocabulary() : cutter_([this](std::string_view word) { return CostOf(word); }, kLongestWord) {}

void Vocabulary::Learn(std::string_view name) {
    std::string word;
    const auto add = [&] {
        if (!word.empty())
            ++At(word).count;
        word.clear();
    };
    for (const char each : name)
        if (const char c = static_cast<char>(LowerAscii(each)); c >= 'a' && c <= 'z')
            word.push_back(c);
        else if (c != '\'')
            add();
    add();
}

Vocabulary::Word& Vocabulary::At(std::string_view word) {
    const u32 fresh = static_cast<u32>(words_.size());
    const u32 at = index_.FindOrAdd(word, fresh, [&](u32 number) { return std::string_view(words_[number].text); });
    if (at == fresh)
        words_.push_back({std::string(word)});
    return words_[at];
}

void Vocabulary::Close() {
    double total = 0.0;
    for (Word& word : words_) {
        // What only one name has is often a typing mistake, or two words in one.
        if (word.text.size() > 2 ? word.count < 2 : !IsOneOf(kShort, word.text))
            word.count = 0;
        total += word.count;
    }
    const auto price = [&](Word& word) { word.cost = 2.5 - std::log(word.count / total); };
    for (Word& word : words_)
        if (word.count != 0)
            price(word);

    // File names are English in every language of the game, so our own words help.
    const auto know = [&](std::string_view text) {
        if (Word& word = At(text); word.count == 0) {
            word.count = 2;
            price(word);
        }
    };
    std::ranges::for_each(kShort, know);
    std::ranges::for_each(PartsOf(kMoreWords, " "), know);
    // The short ones first: `flamestrike` is no word where `flame` and `strike` are.
    std::vector<std::string_view> own;
    for (const WordRow& row : kElements)
        std::ranges::copy(PartsOf(row.words, " "), std::back_inserter(own));
    std::ranges::stable_sort(own, {}, &std::string_view::size);
    const WordCutter trial([this](std::string_view word) { return CostOf(word); }, kLongestWord);
    for (const std::string_view word : own)
        if (!std::ranges::all_of(trial.Cut(word), [&](const std::string& piece) { return CountOf(piece) != 0; }))
            know(word);
}

u32 Vocabulary::CountOf(std::string_view word) const {
    return Find(word).count;
}

double Vocabulary::CostOf(std::string_view word) const {
    if (const Word& known = Find(word); known.count != 0)
        return known.cost;
    return IsNumber(word) ? 4.0 : 12.0 + 5.5 * static_cast<double>(word.size());
}

std::vector<std::string> Vocabulary::Cut(std::string_view run) const {
    std::vector<std::string> out;
    bool open = false; // The last piece is of what is no word.
    for (const std::string& piece : cutter_.Cut(run)) {
        const bool known = IsNumber(piece) || CountOf(piece) != 0;
        if (open && !known)
            out.back() += piece;
        else
            out.push_back(piece);
        open = !known;
    }
    return out;
}

// ---- Titles ----------------------------------------------------------------

std::string Titled(std::span<const std::string> words) {
    std::string out;
    for (const std::string& word : words) {
        const usize start = out.size() + (out.empty() ? 0 : 1);
        if (!out.empty())
            out += ' ';
        out += word;
        if ((start == 0 || !IsOneOf(kSmall, word)) && word[0] >= 'a' && word[0] <= 'z')
            out[start] = static_cast<char>(word[0] - 'a' + 'A');
    }
    return out;
}

std::string TitledStem(std::string_view stem) {
    const std::vector<std::string_view> parts = PartsOf(stem, "_");
    return Titled(std::vector<std::string>(parts.begin(), parts.end()));
}

std::vector<std::string_view> PartsOf(std::string_view text, std::string_view marks) {
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const usize end = std::min(text.find_first_of(marks), text.size());
        if (end != 0)
            out.push_back(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return out;
}

} // namespace whiteout::flakes::io::wow::smart
