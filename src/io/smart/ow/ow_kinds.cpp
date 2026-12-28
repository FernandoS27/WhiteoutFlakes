#if WDX_ENABLE_OVERWATCH

#include "io/smart/ow/ow_kinds.h"

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <iterator>
#include <span>
#include <unordered_map>

namespace whiteout::flakes::io::overwatch {

namespace {

/// @p words has @p word among its words, which spaces part.
bool Has(std::string_view words, std::string_view word) {
    for (usize at = words.find(word); at != std::string_view::npos; at = words.find(word, at + 1)) {
        const usize end = at + word.size();
        if ((at == 0 || words[at - 1] == ' ') && (end == words.size() || words[end] == ' '))
            return true;
    }
    return false;
}

struct Group {
    std::string_view category, group;
};
constexpr Group kGroups[] = {
    {"architecture", "Buildings"},
    {"buildings", "Buildings"},
    {"machines", "Machines and pipes"},
    {"shapes", "Plain shapes"},
    {"decor", "Decoration"},
    {"furniture", "Furniture"},
    {"signs", "Signs and banners"},
    {"containers", "Containers"},
    {"terrain", "Terrain"},
    {"lights", "Lights and fires"},
    {"food", "Food and drink"},
    {"plants", "Plants"},
    {"rocks", "Rocks"},
    {"vehicles", "Vehicles"},
    {"tools", "Weapons and tools"},
    {"characters", "People, robots and animals"},
    {"backdrops", "Sky and backdrops"},
    {"effects", "Effects"},
};

/// A name begins with what the thing is.
struct Words {
    std::string_view category, words, kind;
};
constexpr Words kKinds[] = {
    {"architecture", "wall panel block", "Walls"},
    {"architecture", "pillar column pilaster post", "Pillars and columns"},
    {"architecture", "trim cornice ledge", "Trims, reliefs and ornaments"},
    {"architecture", "floor", "Floors"},
    {"architecture", "platform ramp stairs", "Stairs, ladders and platforms"},
    {"architecture", "doorway", "Doorways"},
    {"architecture", "archway arch ring", "Arches and vaults"},
    {"architecture", "door gate", "Doors and gates"},
    {"architecture", "roof ceiling chimney gable", "Roofs and ceilings"},
    {"architecture", "awning", "Tents and awnings"},
    {"architecture", "window", "Windows"},
    {"architecture", "railing fence balcony", "Fences and railings"},
    {"architecture", "beam", "Beams, planks and boards"},
    {"architecture", "scaffold", "Barricades and scaffolding"},
    {"architecture", "bridge", "Bridges and docks"},
    {"architecture", "facade", "House fronts"},
    {"architecture", "interior", "Interiors"},
    {"architecture", "pylon", "Pillars and columns"},
    {"architecture", "walkway", "Stairs, ladders and platforms"},

    {"buildings", "house hut building", "Houses and halls"},
    {"buildings", "tower chimney", "Towers"},
    {"buildings", "skyscraper", "Skyscrapers"},
    {"buildings", "facade", "House fronts"},
    {"buildings", "interior", "Interiors"},
    {"buildings", "shop booth", "Market stalls and shops"},
    {"buildings", "temple shrine pyramid", "Temples, shrines and tombs"},
    {"buildings", "ruin pieces", "Ruins"},
    {"buildings", "roof", "Roofs and ceilings"},
    {"buildings", "tent", "Tents and awnings"},
    {"buildings", "stadium warehouse station structure facility platform tank", "Other buildings"},

    {"machines", "pipe vent duct fan tube hatch hydrant heater", "Pipes and vents"},
    {"machines", "tank canister cylinder barrel capsule fridge freezer box cabinet", "Tanks and canisters"},
    {"machines", "cable bracket chain holder", "Cables and brackets"},
    {"machines", "machine generator engine turbine machinery piston gear centrifuge pump motor pod unit wheel orb", "Engines and generators"},
    {"machines",
     "console computer monitor panel device tablet phone gamepad radio lever switch control server keyboard screen "
     "pad gadget payphone scale stand",
     "Computers and consoles"},
    {"machines", "antenna pylon pole post posts tower dish pillar column beam", "Antennas and pylons"},
    {"machines", "crane conveyor arm lift elevator winch", "Cranes and conveyors"},
    {"machines", "kiosk dispenser vending coffee arcade drink popcorn washing cash register booth", "Vending machines and kiosks"},
    {"machines", "speaker camera microphone horn", "Speakers and cameras"},
    {"machines", "robot drone turret", "Robots"},

    {"shapes", "strip strips bar rod rods pole tube beam spike", "Strips and bars"},
    {"shapes", "plane planes panel slab frame", "Panels and planes"},
    {"shapes", "block blocks wedge cube box", "Blocks and wedges"},
    {"shapes", "ring sphere cylinder cone cones disc discs dome bowl blob drop mound dish barrel spool", "Round shapes"},
    {"shapes", "pieces blades blade star petals gem heart", "Loose pieces"},

    {"decor", "statue bust sculpture monument obelisk snowman figurine", "Statues and monuments"},
    {"decor", "ornament emblem finial shield mask relief medallion plaque trim niche pedestal frame panel",
     "Emblems and ornaments"},
    {"decor", "toy ball instrument drum drumstick guitar model plush record card cards piano horn swing seesaw dice doll", "Games, toys and music"},
    {"decor",
     "gift garland balloon balloons confetti firework firecrackers bunting wreath pumpkin pinata cobweb gravestone "
     "coffin cutout snowflake bauble candy string",
     "Parties and holidays"},
    {"decor", "book books paper newspaper newspapers scroll envelope", "Books and papers"},
    {"decor", "cloth clothes mannequin hat helmet shirt dress sandal glasses umbrella banner rug armor shoes boot apron "
              "curtain drapes", "Clothes and cloth"},
    {"decor", "painting decal clock mirror", "Pictures and wall decoration"},
    {"decor", "fountain basin", "Fountains and wells"},
    {"decor", "bell shrine urn lantern", "Altars and shrines"},
    {"decor", "coin trophy ingot vase fan hookah medal banknote keys crown globe buoy anchor", "Treasure and trinkets"},

    {"furniture", "counter table desk console lectern tablecloth", "Tables and desks"},
    {"furniture", "chair bench stool sofa seat swing hammock float", "Chairs and benches"},
    {"furniture", "shelf cabinet rack locker stand hook holder", "Shelves and cabinets"},
    {"furniture", "curtain cushion rug cloth pillow blanket towel umbrella tent", "Rugs, cloth and curtains"},
    {"furniture", "bed", "Beds"},
    {"furniture",
     "sink toilet tap bathtub fireplace stove grill clock fridge sponge planter board chalkboard screen cart",
     "Household things"},
    {"furniture", "booth stall", "Market stalls and shops"},

    {"signs", "sign target board mark panel wall", "Signs"},
    {"signs", "decal", "Decals"},
    {"signs", "banner flag", "Banners and flags"},
    {"signs", "screen", "Screens"},
    {"signs", "poster billboard", "Posters and billboards"},

    {"containers", "box crate case suitcase safe pallet container coffin cooler rack", "Crates and boxes"},
    {"containers", "canister barrel tin can cans spool tube", "Barrels and canisters"},
    {"containers", "bin bucket", "Bins and buckets"},
    {"containers", "pot bottle vase jar planter cup urn beaker lid", "Jars, vases and bottles"},
    {"containers", "bag basket pouch pile tray", "Baskets, bags and sacks"},

    {"terrain", "ground grass sand decal", "Ground"},
    {"terrain", "pavement floor", "Floors and paving"},
    {"terrain", "road bridge", "Roads"},
    {"terrain", "snow ice", "Ice and snow"},
    {"terrain", "water", "Water"},

    {"lights", "lamp panel lights string ring", "Lamps"},
    {"lights", "lantern", "Lanterns"},
    {"lights", "streetlamp pylon", "Street lamps"},
    {"lights", "spotlight", "Spotlights"},
    {"lights", "neon sign", "Neon lights"},
    {"lights", "candle candles candelabra chandelier brazier torch", "Candles and chandeliers"},

    {"food",
     "bowl plate tray pot pan teapot dish jar steamer shaker knife spoon fork ladle board kettle cloche tagine "
     "chopsticks tap dispenser bucket basket wok mortar napkin box goblet tankard",
     "Dishes and cutlery"},
    {"food", "cup cups mug glass drink bottle can tea teacup", "Drinks"},

    {"plants", "tree trees palm stump log", "Trees"},
    {"plants", "leaves fern vine ivy bamboo cactus agave plant stick hay ring coral", "Leaves and other plants"},
    {"plants", "bush hedge", "Bushes and shrubs"},
    {"plants", "grass", "Grass and reeds"},
    {"plants", "flower", "Flowers"},
    {"plants", "planter", "Planters"},
    {"plants", "pumpkin", "Food"},

    {"rocks", "rock boulder stalactite block disc panel", "Stones and boulders"},
    {"rocks", "rubble", "Rubble and debris"},
    {"rocks", "cliff mountain", "Cliffs"},
    {"rocks", "ice crystal icicle", "Ice and crystals"},

    {"vehicles", "car truck van bus forklift vehicle engine windshield wheel robot", "Cars and trucks"},
    {"vehicles", "cart bike sled sleigh skateboard", "Carts and bikes"},
    {"vehicles", "aircraft drone helicopter", "Aircraft"},
    {"vehicles", "boat ship yacht gondola", "Boats and ships"},
    {"vehicles", "train tram", "Trains and trams"},

    {"tools",
     "sword gun weapon knife spear rifle axe bomb arrow rocket staff missile grenade mace shield cannon cannonball "
     "dart dagger sickle pistol scythe bow shell dynamite turret health cartridge trap",
     "Weapons"},
    {"tools",
     "ball dumbbell barbell equipment fishing punching glove curling paddle basketball golf bat bola weight exercise "
     "pushup surfboard skate goggles carabiner lifebuoy life",
     "Sports gear"},
    {"tools", "decal", "Tools"},

    {"characters", "robot arm omnic head hand leg", "Robots"},
    {"characters", "person", "People"},
    {"characters", "animal bird fish", "Animals"},

    {"backdrops", "mountain cliff ground terrain hill island terraces", "Mountains"},
    {"backdrops",
     "skyline skyscraper tower houses facade city town building roofs bridge temple dam opera ferris scaffold wall "
     "platform track room",
     "City skylines"},
    {"backdrops", "dome plane backdrop panel screen", "Skies"},
};
/// Of a category for what its words above leave.
constexpr Group kRest[] = {
    {"food", "Food"},
    {"tools", "Tools"},
    {"signs", "Signs"},
};

constexpr Group kMaterials[] = {
    {"stone marble sandstone granite cobble cobblestone masonry limestone rock", "Stone"},
    {"wood wooden plank planks log logs bamboo timber", "Wood"},
    {"metal steel iron rusty corrugated copper brass scrap", "Metal"},
    {"brick bricks", "Brick"},
    {"plaster stucco adobe clay", "Plaster"},
    {"glass", "Glass"},
    {"tile tiles tiled", "Tiles"},
    {"concrete", "Concrete"},
    {"tech futuristic hover scifi hologram", "Futuristic"},
};

/// Of what is made of nothing in particular, the form.
constexpr Group kForms[] = {
    {"window windows door doorway doorways archway shutter shopfront balcony", "With doors and windows"},
    {"frame frames framed lattice grate truss slats slatted rail grid", "Frames and lattices"},
    {"curved round rounded arched arch arches arcade arcaded bent elbow bend ring dome domed oval", "Curved and round"},
    {"corner corners", "Corners"},
    {"base cap capital pedestal capped top post bracket", "Bases and tops"},
    {"broken pieces ruin ruined scattered cluster debris", "Loose pieces"},
    {"panel panels panelled slab block blocks", "Panels and blocks"},
    {"long thin low strip outline narrow", "Long and thin"},
};
constexpr std::string_view kFormed[] = {"architecture", "machines", "shapes"};

constexpr Group kSurfaces[] = {
    {"trim", "Trims, reliefs and ornaments"},
    {"atlas", "Shared sheets"},
    {"plain", "Plain colours"},
    {"metal", "Metal"},
    {"rust", "Metal"},
    {"stone", "Stone"},
    {"marble", "Stone"},
    {"rock", "Stone"},
    {"crystal", "Stone"},
    {"concrete", "Concrete"},
    {"plaster", "Plaster"},
    {"paint", "Plaster"},
    {"wood", "Wood"},
    {"bark", "Wood"},
    {"tile", "Tiles"},
    {"rooftile", "Tiles"},
    {"window", "Windows"},
    {"glass", "Windows"},
    {"door", "Doors and gates"},
    {"facade", "House fronts"},
    {"pattern", "Patterns"},
    {"fabric", "Patterns"},
    {"leather", "Patterns"},
    {"lines", "Patterns"},
    {"circuit", "Patterns"},
    {"ring", "Patterns"},
    {"straw", "Patterns"},
    {"wax", "Patterns"},
    {"paper", "Patterns"},
    {"sign", "Signs and banners"},
    {"decal", "Signs and banners"},
    {"screen", "Signs and banners"},
    {"letters", "Signs and banners"},
    {"logo", "Signs and banners"},
    {"brick", "Brick"},
    {"ground", "Ground"},
    {"grass", "Ground"},
    {"sand", "Ground"},
    {"snow", "Ice and snow"},
    {"ice", "Ice and snow"},
    {"water", "Water"},
    {"wave", "Water"},
    {"ripple", "Water"},
    {"foliage", "Plants"},
    {"gradient", "Colour ramps"},
    {"glow", "Glow"},
    {"lightning", "Glow"},
    {"fire", "Glow"},
    {"smoke", "Glow"},
    {"noise", "Noise and wear"},
    {"grime", "Noise and wear"},
    {"scratches", "Noise and wear"},
    {"crack", "Noise and wear"},
    {"shadow", "Noise and wear"},
    {"mask", "Mask"},
    {"eye", "Eyes, hair and skin"},
    {"hair", "Eyes, hair and skin"},
    {"fur", "Eyes, hair and skin"},
    {"skin", "Eyes, hair and skin"},
    {"face", "Eyes, hair and skin"},
    {"scales", "Eyes, hair and skin"},
    {"feather", "Eyes, hair and skin"},
    {"room", "Rooms and curtains"},
    {"curtain", "Rooms and curtains"},
    {"crowd", "Rooms and curtains"},
    {"sky", "Skies"},
    {"star", "Skies"},
    {"cube", "Skies"},
};

struct Role {
    std::string_view roles, name;
};
/// What shows a thing best comes first.
constexpr Role kRoles[] = {
    {"basecolor color diffusecolor albedospecular skincolor iriscolor leafcolor furcolor unlitcolor teamcolor "
     "logocolor layercolor clothcolor baseoverlay overlay",
     "Colour"},
    {"basenormal normal normalmap corneanormal irisnormal layernormal logonormal coatnormal baseoverlaynormal "
     "overlaynormal",
     "Normal map"},
    {"packed layerpacked logopacked", "Packed map"},
    {"baseemissive emissivemap emissivecolor windowemissive skinemissive", "Glow"},
    {"baseao ao overlayao logoocclusion", "Occlusion"},
    {"opacity softopacity logoopacity", "Opacity"},
    {"basemask rimmask dyemask pupilmask strandmask tintmask detailmask goldmask shimmermask softmask starmask", "Mask"},
    {"tintmap tintcolor", "Tint"},
    {"stranddirection strandnoise strandtile stranddetail furnoise", "Hair strands"},
};

const Role* FindRole(std::string_view role) {
    // The number of one of several is no part of it.
    role = role.substr(0, role.find('_'));
    for (const Role& row : kRoles)
        if (Has(row.roles, role))
            return &row;
    return nullptr;
}

} // namespace

Kind KindOf(std::string_view category, std::string_view name) {
    static const auto kindOf = [] {
        std::unordered_map<std::string_view, std::unordered_map<std::string_view, std::string_view>> out;
        for (const Words& row : kKinds)
            for (usize at = 0; at < row.words.size();) {
                const usize end = std::min(row.words.find(' ', at), row.words.size());
                out[row.category].emplace(row.words.substr(at, end - at), row.kind);
                at = end + 1;
            }
        return out;
    }();
    Kind out;
    for (const Group& row : kGroups)
        if (row.category == category)
            out.group = row.group;
    if (out.group.empty())
        return out;
    const usize first = std::min(name.find('_'), name.size());
    if (const auto words = kindOf.find(category); words != kindOf.end())
        if (const auto it = words->second.find(name.substr(0, first)); it != words->second.end())
            out.kind = it->second;
    if (out.kind.empty())
        for (const Group& row : kRest)
            if (row.category == category)
                out.kind = row.group;
    const auto find = [&](std::span<const Group> among) {
        for (usize at = first + 1; at < name.size();) {
            const usize end = std::min(name.find('_', at), name.size());
            for (const Group& row : among)
                if (Has(row.category, name.substr(at, end - at)))
                    return row.group;
            at = end + 1;
        }
        return std::string_view();
    };
    out.material = find(kMaterials);
    if (out.material.empty() && std::find(std::begin(kFormed), std::end(kFormed), category) != std::end(kFormed))
        out.material = find(kForms);
    // A window is a window, and only a wall one with one in it.
    if (out.material == out.kind || (out.material == kForms[0].group && out.kind != "Walls"))
        out.material = {};
    return out;
}

std::string_view SurfaceOf(std::string_view category) {
    for (const Group& row : kSurfaces)
        if (row.category == category)
            return row.group;
    return "Other surfaces";
}

std::string_view RoleOf(std::string_view role) {
    const Role* row = FindRole(role);
    return row ? row->name : std::string_view();
}

int RankOf(std::string_view role) {
    const Role* row = FindRole(role);
    return static_cast<int>((row ? row : std::end(kRoles)) - std::begin(kRoles));
}

} // namespace whiteout::flakes::io::overwatch

#endif // WDX_ENABLE_OVERWATCH
