#if WDX_ENABLE_D2R

#include "io/smart/d2r/world_names.h"

#include "io/smart/name_pattern.h"

#include <algorithm>
#include <array>

namespace whiteout::flakes::io::d2r::smart {

namespace {

using world_words::Path;

/// `act1`, `court`, `Cloisters`. The game calls the fifth act its expansion.
constexpr std::array<std::string_view, 3> kAreas[] = {
    {"act1", "barracks", "Barracks and Jail"},
    {"act1", "catacomb", "Catacombs"},
    {"act1", "catacombs", "Catacombs"},
    {"act1", "cathedrl", "Cathedral"},
    {"act1", "cathedral", "Cathedral"},
    {"act1", "caves", "Caves"},
    {"act1", "court", "Cloisters"},
    {"act1", "courtyard", "Cloisters"},
    {"act1", "crypt", "Crypts"},
    {"act1", "crypts", "Crypts"},
    {"act1", "graveyard", "Burial Grounds"},
    {"act1", "monastry", "Monastery Gate"},
    {"act1", "monastery", "Monastery Gate"},
    {"act1", "outdoors", "Wilderness"},
    {"act1", "town", "Rogue Encampment"},
    {"act1", "tristram", "Tristram"},
    {"act2", "arcane", "Arcane Sanctuary"},
    {"act2", "bigcliff", "Canyon of the Magi"},
    {"act2", "maggot", "Maggot Lair"},
    {"act2", "outdoors", "Desert"},
    {"act2", "palace", "Palace and cellars"},
    {"act2", "ruin", "Desert ruins"},
    {"act2", "sewer", "Sewers of Lut Gholein"},
    {"act2", "tomb", "Tombs"},
    {"act2", "town", "Lut Gholein"},
    {"act3", "docktown", "Kurast Docks"},
    {"act3", "jungle", "Jungle"},
    {"act3", "jungle_dungeon", "Flayer Dungeon"},
    {"act3", "kurast", "Kurast"},
    {"act3", "sewer", "Sewers of Kurast"},
    {"act3", "spider", "Spider Cavern"},
    {"act3", "temple", "Temples of Kurast"},
    {"act3", "travincal", "Travincal and Durance of Hate"},
    {"act4", "diab", "Chaos Sanctuary"},
    {"act4", "fort", "The Pandemonium Fortress"},
    {"act4", "lava", "River of Flame"},
    {"act4", "mesa", "Plains of hell"},
    {"act4", "expansion", "Hells of Act V"},
    {"expansion", "baallair", "Worldstone Keep"},
    {"expansion", "icecave", "Ice caves"},
    {"expansion", "mountaintop", "Arreat Summit"},
    {"expansion", "ruins", "Barbarian ruins"},
    {"expansion", "siege", "Bloody Foothills and highlands"},
    {"expansion", "snowprops", "Bloody Foothills and highlands"},
    {"expansion", "town", "Harrogath"},
    {"expansion", "wildtemple", "Nihlathak's Temple"},
};

constexpr std::string_view kAreaWords = "expanion catabomb";
constexpr std::string_view kNoise =
    "act expansion garden exp global prop props decorator grunge model models env common kit set sets staged variant "
    "variants grounding grounded combined cstm rmo pf bl dressed setdressed setdressing catacombiterations generic "
    "prefab prefabs misc";

/// Words this game has beside those of all, or that are something else here.
struct KindRow {
    Path kind;
    double strength;
    std::string_view words; ///< `a_b` is two words.
};
constexpr std::string_view kGround = "Rocks and ground", kPlants = "Plants", kGraves = "Bodies and graves",
                           kLights = "Lights and fires", kTrades = "Tools and trades", kWorship = "Statues and worship",
                           kFurniture = "Furniture", kTraps = "Traps and prisons", kTrinkets = "Treasure and trinkets",
                           kGrowths = "Monster growths";
constexpr KindRow kKinds[] = {
    {{kObjects, kLights, "Braziers"}, 3, "brazier"},
    {{kBuildings, "Walls", ""}, 2, "wallskirt wallskirts wallpikes doublealcovewall singlealcovewall endwallb endwall wallconvert"},
    {{kBuildings, "Rubble and debris", ""}, 2.2, "rubbleskirt rubblesmall rubblemedium rubblelarge brickpile"},
    {{kBuildings, "Fences and railings", ""}, 2.6, "straightrail railfence spearwall vaultfence"},
    {{kBuildings, "Floors and paving", ""}, 2, "floormodel floors walkway mat mats"},
    {{kBuildings, "Arches and vaults", ""}, 2.3, "archundertrim underarch archs transept"},
    {{kNature, kGround, "Water and lava"}, 2.7,
     "puddlestones puddlewall river riverbank canal sewage lavaplane lavaflow floodmodel riverice rive rivn rivs rivw "
     "lavae lavan lavas lavaw rivns oasis lake lakebank swamp dryflow ocean waterflow sewerne sewernw flow"},
    {{kNature, kGround, "Ice and snow"}, 2.35,
     "icicle icicles icesheets floatingice snowskirt microsnow slush icewall snowmound snow"},
    {{kNature, kGround, "Cliffs"}, 2.65, "cliffwall undercliff rockwall ridge slope hills hill cliffs range ranges"},
    {{kNature, kGround, "Earth, mud and sand"}, 2.35,
     "skirt dune dunes crater trench dirt muck scum grime terrainmask tracks"},
    {{kObjects, kFurniture, "Cabinets and wardrobes"}, 3, "cabient cabinet"},
    {{kObjects, kLights, "Candles"}, 3, "candelabra candle"},
    {{kObjects, kLights, "Campfires and pyres"}, 3, "firepit campfire fireplace"},
    {{kObjects, kGraves, "Bones and skulls"}, 2.95, "skullpile bonepile bones bone skulls"},
    {{kObjects, kGraves, "Corpses"}, 3.05, "corpse bodies body mummy"},
    {{kObjects, kGraves, "Gore and body parts"}, 2.9, "blooddrips bloodstain bloodstreak spurts splatter bloodbath gore"},
    {{kObjects, kGraves, "Gore and body parts"}, 1.5, "blood bloody"},
    {{kObjects, kGraves, "Gravestones"}, 3, "headstone headstones"},
    {{kObjects, kTrades, "Market stalls"}, 1.9, "shop shops market"},
    {{kObjects, kTrades, "Market stalls"}, 3, "dryrack"},
    {{kObjects, kTrades, "Lumber and firewood"}, 2.6, "lumberpile splintered woodchip woodscattered"},
    {{kObjects, kWorship, "Banners and flags"}, 3, "bonebanner flagpole"},
    {{kObjects, kFurniture, "Rugs and curtains"}, 3,
     "carpet rug catlongrug catflatrug curtain rugs runnerrug catrug tassel baldachin"},
    {{kObjects, "Ropes, chains and cloth", "Cloth and tarps"}, 2.8, "canvas twizzler hide"},
    {{kObjects, kTraps, "Torture and execution"}, 2.8, "torture ritual largecross bloodtrough"},
    {{kObjects, kTraps, "Traps and spikes"}, 2.6, "spike spikes pike pikes stake"},
    {{kBuildings, "Houses, huts and tents", ""}, 2, "cottage cottages villa slums building tavern shack farm farms"},
    {{kBuildings, "Towers and strongholds", ""}, 2, "fort forts fortress pyramid pyramids"},
    {{kBuildings, "Pillars and columns", ""}, 2.2, "pillarskulls pillarbase underpillar spikedcolumn columns"},
    {{kBuildings, "Bridges and docks", ""}, 2.75, "baalbridge bridge cstmbridge dock dam pier"},
    {{kBuildings, "Doors and gates", ""}, 2.85, "celldoor gate gates archdoor"},
    {{kNature, kPlants, "Leaves and other plants"}, 2.6, "snowgumleaf snowgumleafcluster elephant_ears elephant_ear"},
    {{kNature, kPlants, "Trees"}, 2.9,
     "treeline treewall treetrunk bristlecone bristlekit sapling saplings treetrunks alder cinchona"},
    {{kNature, kPlants, "Bushes and undergrowth"}, 2.86, "dogwood witchhazel hawthorn shad seedling hellgrowth epiphyte"},
    {{kNature, kPlants, "Flowers and herbs"}, 2.9, "cosmos poppies clover tulips anthurium tulip"},
    {{kNature, kPlants, "Mushrooms"}, 3, "inkcap mushroom mushrooms"},
    {{kNature, kGround, "Rocks"}, 2.3, "fieldstone rocksnow snowrock stones stonepatch riverrocks"},
    {{kNature, kGround, "Rocks"}, 1.6, "cave outcrop"},
    {{kObjects, kWorship, "Obelisks, totems and standing stones"}, 2.9, "tablet rune runes sigil obelisk marker"},
    {{kObjects, "Switches and portals", "Portals and waypoints"}, 3, "hellportal waypoint warp portals portal hellportals"},
    {{kBuildings, "Stairs, ladders and platforms", ""}, 2.6, "egress stair stairs underpass upstairs stairset dias dais"},
    {{kNature, kGround, "Crystals"}, 2, "crystals crystalflame heroes"},
    {{kObjects, kTrinkets, "Treasure"}, 3, "gidbinn jewelry jewel treasure"},
    {{kObjects, "Kitchen and food", "Food"}, 3, "bbq fruit meat potato plantain food"},
    {{kObjects, kGrowths, "Webs and cocoons"}, 2.97, "cobweb cobwebs web webs webbed spiderweb"},
    {{kObjects, kGrowths, "Flesh and growths"}, 2.6, "ooze oozes glob slime goop"},
    {{kObjects, kWorship, "Shrines"}, 3, "offering offerings idol incense"},
    {{kObjects, "Books and writing", "Scrolls and papers"}, 3, "drawings pages scrolls"},
    {{kBuildings, "Trims, reliefs and ornaments", ""}, 2.3, "mural murals floortrim floorpattern bordertrim borders"},
    {{kObjects, kTrinkets, "Rubbish and clutter"}, 1.8, "clutter junk decor"},
    {{kBuildings, "Rubble and debris", ""}, 1.8, "debris rubble"},
    {{kObjects, kLights, "Lamps and lanterns"}, 3, "lanturn"},
    {{kBuildings, "Stairs, ladders and platforms", ""}, 2.4, "downstairs deadend deadends"},
    {{kNature, kGround, "Water and lava"}, 2.4, "lavasplatter kits island islands"},
    {{kNature, kGround, "Earth, mud and sand"}, 1.2, "grunge damage marking dark"},
    {{kObjects, "Weapons and armor", "Weapons"}, 3, "scimitar sabre"},
    {{kObjects, kTrades, "Tools"}, 2.8, "choppingblock weight"},
    {{kNature, kPlants, "Leaves and other plants"}, 2.9, "pottedplant snakeweed"},
    {{kObjects, kGraves, "Bones and skulls"}, 3, "armfull shoulderblade"},
    {{kObjects, kGraves, "Corpses"}, 3, "corpsetortured queen"},
    {{kObjects, kTrinkets, "Rubbish and clutter"}, 2.4, "feathers loops mount"},
    {{kObjects, kWorship, "Statues"}, 1.4, "viper duriel"},
    {{kObjects, kTrades, "Market stalls"}, 1.3, "alkor asheara camp pallette"},
    {{kBuildings, "Trims, reliefs and ornaments", ""}, 2, "curb"},
};
/// Words that name a kind in other games, and none here.
constexpr std::string_view kNoKinds = "act base theme side level seg sm ground sun sand stage kit light";

} // namespace

std::string_view ActOfFolder(std::string_view folder) {
    if (folder == "expansion" || folder == "garden" || folder == "exp")
        return ActName('5');
    return folder.size() == 4 && folder.starts_with("act") ? ActName(folder[3]) : std::string_view();
}

Area AreaOf(std::string_view act, std::string_view folder, std::string_view more) {
    static const NamePattern kDungeon("dungeon|dung|pyg"), kBoth("^(act\\d|expansion|expanion)_([a-z]+)");
    const auto find = [](std::string_view in, std::string_view name) -> std::string_view {
        for (const auto& [known, area, shown] : kAreas)
            if (known == in && area == name)
                return shown;
        return {};
    };
    if (act == "act5")
        act = "expansion";
    if (const std::string_view name = find(act, folder); !name.empty())
        return {ActOfFolder(act), folder == "jungle" && kDungeon.In(more) ? find(act, "jungle_dungeon") : name};
    // `act2_tomb` in the folder of another act.
    if (const auto both = kBoth.Find(folder)) {
        const std::string_view its = (*both)[1].starts_with('e') ? "expansion" : (*both)[1];
        if (!find(its, (*both)[2]).empty())
            return AreaOf(its, (*both)[2], folder);
    }
    return {ActOfFolder(act), {}};
}

WorldWords::WorldWords() {
    for (const KindRow& row : kKinds)
        for (const std::string_view each : SplitAt(row.words, " ")) {
            world_words::Word& word = At(each);
            word.kind = row.kind;
            word.strength = row.strength;
        }
    for (const std::string_view each : SplitAt(kNoKinds, " "))
        At(each).kind = {};
}

const WorldWords& WorldWords::Get() {
    static const WorldWords kWords;
    return kWords;
}

WorldWords::Kind WorldWords::KindOf(std::span<const std::string> words) const {
    Kind best;
    const auto take = [&](const world_words::Word* word) {
        if (word && word->kind && word->strength >= best.strength)
            best = {word->kind, word->strength};
    };
    for (usize i = 0; i < words.size(); ++i) {
        take(Find(words[i]));
        if (i + 1 < words.size())
            take(FindTwo(words[i], words[i + 1]));
        else
            take(Find(words[i]));
    }
    return best;
}

Strings WorldWords::Cut(std::span<const std::string> words) const {
    Strings out;
    std::vector<std::string_view> parts;
    for (const std::string& word : words) {
        if (Names(word)) {
            out.push_back(word);
            continue;
        }
        parts.clear();
        Words::Cut(word, parts);
        out.insert(out.end(), parts.begin(), parts.end());
    }
    return out;
}

void WorldWords::DropNoise(Strings& words) {
    static const std::unordered_set<std::string_view> kSilent = [] {
        std::unordered_set<std::string_view> out;
        for (const std::string_view list : {kNoise, kAreaWords})
            for (const std::string_view word : SplitAt(list, " "))
                out.insert(word);
        for (const auto& area : kAreas)
            out.insert(area[1]);
        return out;
    }();
    std::erase_if(words, [](const std::string& word) { return kSilent.contains(word); });
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R
