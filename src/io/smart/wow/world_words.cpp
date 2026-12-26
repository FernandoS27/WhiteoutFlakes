#include "io/smart/wow/world_words.h"

#include <algorithm>

namespace whiteout::flakes::io::wow::smart {

namespace {

struct KindRow {
    std::string_view group, name;
};
struct WordRow {
    std::string_view name;
    u8 strength;
    const char* words;
};
struct RoleRow {
    WordRole role;
    const char* words;
};

constexpr KindRow kKinds[] = {
    {"", ""}, // 0: none.
    {"Plants", "Trees"},
    {"Plants", "Dead wood"},
    {"Plants", "Roots"},
    {"Plants", "Bushes"},
    {"Plants", "Flowers"},
    {"Plants", "Grass and ferns"},
    {"Plants", "Vines and moss"},
    {"Plants", "Mushrooms"},
    {"Plants", "Water plants"},
    {"Plants", "Crops and gardens"},
    {"Plants", "Other plants"},
    {"Rocks and ground", "Rocks"},
    {"Rocks and ground", "Crystals"},
    {"Rocks and ground", "Ice and snow"},
    {"Rocks and ground", "Ground marks"},
    {"Rocks and ground", "Floors and roads"},
    {"Building parts", "Doors and gates"},
    {"Building parts", "Windows"},
    {"Building parts", "Walls"},
    {"Building parts", "Fences"},
    {"Building parts", "Pillars and arches"},
    {"Building parts", "Bridges, stairs and docks"},
    {"Building parts", "Beams, planks and bricks"},
    {"Building parts", "Houses and towers"},
    {"Building parts", "Tents and awnings"},
    {"Building parts", "Market stalls and shops"},
    {"Building parts", "Ruins and rubble"},
    {"Building parts", "Fountains and wells"},
    {"Furniture", "Seats"},
    {"Furniture", "Tables and desks"},
    {"Furniture", "Beds"},
    {"Furniture", "Shelves and cabinets"},
    {"Furniture", "Rugs, cloth and curtains"},
    {"Furniture", "Pictures and wall decoration"},
    {"Lights and fires", "Torches and braziers"},
    {"Lights and fires", "Lamps and lanterns"},
    {"Lights and fires", "Candles"},
    {"Lights and fires", "Campfires, stoves and ovens"},
    {"Containers", "Barrels and kegs"},
    {"Containers", "Crates and boxes"},
    {"Containers", "Chests"},
    {"Containers", "Sacks and baskets"},
    {"Containers", "Jars, vases and bottles"},
    {"Things to use", "Pots, buckets and kitchenware"},
    {"Things to use", "Food and drink"},
    {"Things to use", "Books and scrolls"},
    {"Things to use", "Tools and crafting"},
    {"Things to use", "Weapons and armour"},
    {"Things to use", "Toys, games and music"},
    {"Things to use", "Treasure and jewellery"},
    {"Things to use", "Fishing"},
    {"Signs and banners", "Signs and signposts"},
    {"Signs and banners", "Banners and flags"},
    {"Sacred things and graves", "Statues and monuments"},
    {"Sacred things and graves", "Altars and shrines"},
    {"Sacred things and graves", "Totems"},
    {"Sacred things and graves", "Graves and coffins"},
    {"Sacred things and graves", "Runes and magic devices"},
    {"Sacred things and graves", "Portals"},
    {"Machines, vehicles and war", "Machines and pipes"},
    {"Machines, vehicles and war", "Siege weapons, bombs and traps"},
    {"Machines, vehicles and war", "Carts, ships and vehicles"},
    {"Machines, vehicles and war", "Cages, chains and ropes"},
    {"Bodies, bones and nests", "Bones"},
    {"Bodies, bones and nests", "Eggs, nests and webs"},
    {"Bodies, bones and nests", "Bodies and remains"},
    {"Bodies, bones and nests", "Animals"},
    {"Bodies, bones and nests", "People and dummies"},
    {"Effects", "Waterfalls"},
    {"Effects", "Water and lava"},
    {"Effects", "Clouds, fog and smoke"},
    {"Effects", "Light rays and glows"},
    {"Effects", "Fire and lightning"},
    {"Effects", "Magic effects"},
    {"Gathering nodes", "Herbs"},
    {"Gathering nodes", "Ore"},
};

constexpr WordRow kPropWords[] = {
    {"Trees", 3,
     "tree-apple apple-tree"},
    {"Trees", 2,
     "tree trees treetop treetops palm palms palm-tree pine pines pine-tree oak willow birch cypress redwood "
     "sapling saplings megatree olive-tree cherry-tree xmas-tree christmas-tree conifer baobab mangrove treant "
     "treeline acacia dreamcatchertree tree-canopy canopy-tree tree-patch tree-bark tree-wall tree-hollow "
     "tree-base treebranchs evergreen fir spruce monkey-tree ocotillo cycad cedar treen azeroot"},
    {"Trees", 1,
     "canopy"},
    {"Dead wood", 2,
     "stump stumps tree-stump tree-trunk trunk trunks log logs branch branches treebranch tree-branches tree-log "
     "twig twigs driftwood deadwood dead-tree firewood bark wood-pile log-pile wood-cut log-stack wood-stack "
     "log-hollow kindling tree-stem treetrunk-root"},
    {"Roots", 2,
     "root roots tree-root tree-roots root-wall ultra-root root-thorns root-cluster"},
    {"Bushes", 3,
     "berry-bush bushblueberry"},
    {"Bushes", 2,
     "bush bushes shrub shrubs hedge hedges bramble brambles thorn thorns thorn-bush tumbleweed topiary hedge-wall "
     "bramble-root briar thicket underbrush bushy agave desert-brush paintbrush_plant hrub crag-bush"},
    {"Flowers", 2,
     "flower flowers rose roses sunflower lily lilies orchid tulip poppy lotus bloom blossom blossoms flower-bush "
     "flower-bed flower-patch flower-box flower-stem wild-flower petals petal bouquet dream-flower daisy lavender "
     "foxglove fire-flower hibiscus blue-bell blue-bells snapdragon wreath garland garlands flower-arch "
     "flower-wall morningglory marigold car-nation daffodil hydrangea fire-crest fang-heart bud buds dandilion "
     "fireweed dreamfoil"},
    {"Grass and ferns", 2,
     "grass grasses fern ferns reed reeds weed weeds weedy bulrush bulrushes cattail cattails tallgrass water-grass "
     "seagrass clover wheat hay haybale haybales hay-stack straw bamboo bamboo-patch grass-clump grass-patch "
     "grass-blade scrub sedge corn-field catail catails"},
    {"Vines and moss", 2,
     "vine vines ivy ivy-bush moss creeper creepers vine-clump vine-wall vine-hanging hanging-moss hanging-vine "
     "hanging-vines jungle-root glowvine liana tendril tendrils lichen bough foliage overgrowth greenery "
     "vegetation ivy-creep"},
    {"Mushrooms", 2,
     "mushroom mushrooms shroom shrooms fungus fungi fungal toadstool spore spores sporemound spore-mushroom "
     "mushroom-clump big-shroom spore-cap truffle mycelium fungus-cluster"},
    {"Water plants", 2,
     "coral corals kelp seaweed lilypad lilypads coral-bush anemone sea-urchin urchin sponge sponge-coral starfish "
     "seashell seashells shell shells conch barnacle barnacles barnacle-clump water-lily water-plant sea-plant "
     "algae pondscum clam clams oyster giant-clam nautilus shellfish polyp polyps bullkelp seafan reef mussel "
     "mussels seahorse lilly-pad lillypads lilly"},
    {"Crops and gardens", 3,
     "plantationgrapes plantation"},
    {"Crops and gardens", 2,
     "crop crops corn corn-stalk pumpkin pumpkins cabbage cabbages carrot carrots farm-crops farm-corn garden "
     "garden-bed trellis planter planters flower-pot flower-pots turnip turnips lettuce tomato tomatoes rice "
     "rice-plant grape-vine scarecrow plant-pot pottedplant pottedplants greenhouse gourd gourds melon melons "
     "watermelon watermelons squash cucumber hops vegetable vegetables seedling seedlings beanstalk window-box "
     "plant-box soil hay-wagon trough troughs pot-plant farm-group barley sugarcane mandrake cotton tobbaco "
     "tobacco vineyard"},
    {"Other plants", 2,
     "cactus cacti succulent pitcher-plant flytrap venusflytrap carnivorous carnivorousplant snapjaw lifebloom "
     "beanpod seed seeds pinecone pinecones acorn plant plants cliff-plant plant-cave wildgrowth growth epiphyte"},
    {"Other plants", 1,
     "leaf leaves aloe bulb bulbs pod pods stalk stalks sprout sprouts frond thistle nettle water-plants "
     "accent-plant plant-group plant-clump leaf-pile falling-leaves plantlife bigleafplant"},
    {"Rocks", 2,
     "rock rocks boulder boulders cliff cliffs cliff-rock stalagmite stalagmites stalactite stalactites pebble "
     "pebbles rock-cluster rock-pile rock-wall rock-pillar rock-arch rock-spire flat-rock flat-rocks floating-rock "
     "floating-rocks ground-rock large-rock coast-rock lava-rock obsidian-rock rock-rubble mossy-rock geode slate "
     "basalt volcano meteor meteorite asteroid sinkhole cave cavein cave-entrance sand-dune dune sandstone mesa "
     "butte hex-rock rockslide outcrop spires rock-spires rock-chunk monolith-rock geyser fissure crevice crater "
     "dirt-mound dirt-pile mound sand-pile mud-pile termite-mound stonehenge slab slabs volcanic-vent "
     "volcanic-vents stalagtite stalagtites striations slag"},
    {"Rocks", 1,
     "stone stones sand dirt chunk ledge mud"},
    {"Crystals", 2,
     "crystal crystals crystal-cluster crystal-rock crystal-block crystal-spire blue-crystal red-crystal "
     "green-crystal shard shards crystal-shard gemstone prism azerite azerite-cluster azerite-crystal azerite-rock"},
    {"Crystals", 1,
     "mineral minerals mineral-rocks mineral-rock phase-crystal crystalline"},
    {"Ice and snow", 2,
     "ice icicle icicles iceberg iceshard icewall ice-spike ice-crystal ice-block ice-chunk snow snowman snow-pile "
     "snowdrift snowball glacier glacial frozen-water icefloe ice-rock ice-pillar snow-mound ice-cliff"},
    {"Ice and snow", 1,
     "frost frozen icy"},
    {"Ground marks", 2,
     "decal decals foot-print footprints crack cracks ground-crack ground-cracks scorch scorchmark stain stains "
     "blood-stain splat splatter graffiti graffitti ground-patch ground-scorch magical-decals drawing skidmark "
     "bloodspatter hand-print glow-paint ground-decal pawprint marker indicator"},
    {"Floors and roads", 2,
     "floor floors tile tiles curb curbs curb-stones road-curb road-tile road roads path pathway cobblestone "
     "cobblestones cobble cobbles pavement mosaic paver pavers rail_road train-tracks track tracks mine-track "
     "rail-road floor-tile road-plank broken-road road-stone flag-stone grate grates drain manhole road-piece "
     "sidewalk paving floor-piece floor-pieces dais"},
    {"Doors and gates", 2,
     "door doors gate gates portcullis doorway doorways trap-door cell-door prison-door gateway floodgate hatch "
     "drawbridge door-frame door-gate gatehouse gate-door vault-door boss-door raid-door shutter shutters "
     "cave-door hangar-door door-knob curtain-door tollgate stone-door hinged-door"},
    {"Windows", 2,
     "window windows windowsill window-frame stained-glass skylight window-beam windowpane porthole"},
    {"Walls", 2,
     "wall walls barrier barriers wall-piece wall-pieces retainingwall seawall stonewall battlement battlements "
     "parapet rampart palisade railing railings hand-rail banister partition firewall water-wall ice-wallpiece "
     "buttress"},
    {"Walls", 1,
     "facade"},
    {"Fences", 2,
     "fence fences fencepost fence-gate picket fencing wood-fence farm-fence fence-section stockade refuge-pike "
     "pike pikes"},
    {"Pillars and arches", 2,
     "pillar pillars column columns arch arches archway archways pylon-pillar obelisk obelisks pedestal pedestals "
     "plinth colonnade spire"},
    {"Bridges, stairs and docks", 2,
     "bridge bridges stairs stair staircase steps ramp ramps ladder ladders boardwalk dock docks pier jetty "
     "walkway walkways catwalk scaffold scaffolding scaffoldings suspensionbridge gangplank footbridge stairway "
     "boarding elevator elevators lift platform platforms steppingstone steppingstones step-stones landing-pad "
     "aqueduct aquaduct"},
    {"Beams, planks and bricks", 2,
     "beams plank planks brick bricks wood-plank wooden-plank support supports rafter rafters brick-pile lumber "
     "lumber-pile timber boards girder strut truss roof roofs rooftop chimney smoke-stack roof-piece cross-beam "
     "wood-beam awning-post stake stakes stick sticks spool stone-pile shingles shingle trim rebar slats gutter "
     "wood-panel wood woods"},
    {"Beams, planks and bricks", 1,
     "pole poles post posts"},
    {"Houses and towers", 2,
     "tower towers house houses hut huts shed barracks building buildings windmill mill lighthouse cottage barn "
     "outhouse kiosk watchtower guard-tower mage-tower town-hall inn bunker fort fortress keep castle temple "
     "cathedral chapel church silo stable stables treehouse outpost longhouse steeple dome doghouse warehouse "
     "shack cabin"},
    {"Tents and awnings", 2,
     "tent tents awning awnings pavilion yurt teepee tipi tent-pole marquee umbrella parasol canopies tarp tarps "
     "sail sails gazebo pergola leanto hammock hammocks bamboo-canopy gazeebo gazibo shelter"},
    {"Market stalls and shops", 2,
     "stall stalls market-stall market-stalls vendor vendor-cart food-vendor shop-stall bazaar booth counter "
     "shop-front tent-bazaar market-cart counters bar-counter merchandise wares market-place goods market-stand "
     "marketstands"},
    {"Market stalls and shops", 1,
     "market shop"},
    {"Ruins and rubble", 2,
     "rubble debris ruin ruins ruin-piece wreckage rubble-pile debris-pile crumble shipwreck trash garbage "
     "trashpile junk junk-pile scrap scraps scrapheap scrapmetal rubbish litter shambles rubble-stone ruined-piece "
     "hexagon-rubble shatter debri flotsam"},
    {"Ruins and rubble", 1,
     "pile piles"},
    {"Fountains and wells", 2,
     "fountain fountains fountian well wells water-well birdbath basin moonwell font water-fountain pump water-pump "
     "hotspring spa cistern fontain jacuzzi bath hottub"},
    {"Seats", 3,
     "chair chairs bench benches stool stools throne thrones couch sofa arm-chair seat seats seating ottoman "
     "bar-stool pew pews chaise recliner footstool loveseat high-chair rockingchair wheel-chair bleacher bleachers "
     "beanbag"},
    {"Seats", 2,
     "cushion cushions"},
    {"Tables and desks", 3,
     "table tables desk desks end-table workbench nightstand table-top worktable round-table podium lectern "
     "tablecloth side-table tea-table war-table altar-table pool-table scribe-table alchemy-table game-table "
     "mission-table"},
    {"Beds", 3,
     "bed beds bedroll bedrolls cot cots bunk bunkbed mattress cradle crib petbed dogbed bedding bed-frame daybed "
     "sleeping-bag bed-post"},
    {"Beds", 2,
     "bed-side"},
    {"Shelves and cabinets", 3,
     "shelf shelves bookshelf bookshelves bookcase bookcases cabinet cabinets wardrobe dresser cupboard armoire "
     "book-rack hutch rack racks wine-rack coat-rack tool-rack dish-rack scroll-rack locker lockers drawer drawers "
     "wall-shelf shelving credenza side-board kitchen-cabinet closet hat-rack meat-rack dryingrack potion-rack "
     "cup-hook hanger vanity"},
    {"Rugs, cloth and curtains", 3,
     "rug rugs carpet carpets curtain curtains drape drapes drapery draperies drapery-set tapestry tapestries "
     "furrug bear-rug wall-tapestry"},
    {"Rugs, cloth and curtains", 2,
     "pillow pillows blanket blankets cloth quilt clothing clothes clothesline clothingline laundry fur furs pelt "
     "pelts hide hides leathers towel towels mat mats fabric fabrics yarn loom robe robes leather-skin boot boots "
     "hat hats shoe shoes glove gloves cloak linen textile textiles tanning-rack animal-hide silk mannequin tabard "
     "skirt buckle napkin saddle saddles leather papoose"},
    {"Pictures and wall decoration", 3,
     "painting paintings picture pictures portrait portraits mirror mirrors wallart wall-hanging poster posters "
     "mural murals wall-paper wall-scroll photo photograph plaque plaques tikimask canvas easel fresco relief "
     "wanted-poster wanted-board mask masks dreamcatcher dreamcatchers windchime windchimes chime chimes"},
    {"Pictures and wall decoration", 2,
     "trinket trinkets ornament ornaments charm charms trophy trophies knickknack knickknacks hanging-deco "
     "wall-deco effigy medallion hourglass clock clocks centerpiece figurine figurines wall-mounted mounted "
     "feather feathers screen screens talisman talismans trophytaxidermy"},
    {"Pictures and wall decoration", 1,
     "decoration decorations frame frames"},
    {"Torches and braziers", 3,
     "torch torches brazier braziers sconce sconces wall-torch torchlight fire-pot fire-bowl fire-pit "
     "standing-torch hanging-brazier torch-stand wall-torches tikitorch incense censer incense-burner braizer"},
    {"Torches and braziers", 2,
     "lighter"},
    {"Lamps and lanterns", 3,
     "lamp lamps lantern lanterns lamppost street-lamp street-light wall-lamp hanging-lamp lightpost candle-lantern "
     "chandelier chandeliers wall-light hanging-light floor-lamp desk-lamp lantern-hanging spotlight floodlight "
     "floodlights lightfixture string-lights lamp-shade string-light lightbulb desk-light table-lamp ceiling-light "
     "standing-light lava-lamp lampost lampposts table-light rope-light rope-lights crystal-light tablelights "
     "crystal-lights lantern-light ship-lantern"},
    {"Candles", 3,
     "candle candles candelabra candelabras candlestick candlesticks candleabra candlabra candleholder candelabrum "
     "candle-pile candle-cluster"},
    {"Campfires, stoves and ovens", 3,
     "campfire campfires bonfire bonfires fireplace fireplaces hearth stove stoves oven ovens cookfire grill "
     "barbecue firewood-pit cookstove furnace furnaces kiln cookpit griddle pyre cooking-fire cookfires"},
    {"Campfires, stoves and ovens", 2,
     "coal coals hotcoals bbq spit roaster"},
    {"Barrels and kegs", 3,
     "barrel barrels keg kegs barrel-stack keg-stack cask casks rain-barrel"},
    {"Crates and boxes", 3,
     "crate crates box boxes crate-stack package packages parcel parcels cargo luggage suitcase suitcases "
     "container containers present presents gift gifts gift-box crate-open crate-broken supply-stack supply-pile "
     "supplies supply freight pallet mailbox mail-boxes postbox post-boxes letter-box postbag toolbox jewelry-box "
     "jewel-box music-box lunchbox coffer strongbox storage-box bento cooler case cases storage dispensor "
     "dispenser"},
    {"Chests", 3,
     "treasure-chest footlocker lockbox chest chests vignette-chest trunk-chest treasure-box safe guild-vault"},
    {"Sacks and baskets", 3,
     "sack sacks bag bags basket baskets satchel backpack pouch grain-sack sandbag sandbags feedbag food-sack "
     "grain-basket duffelbag purse knapsack flourbag quiver"},
    {"Jars, vases and bottles", 3,
     "jar jars vase vases urn urns bottle bottles pottery pitcher pitchers amphora vial vials flask flasks jug "
     "jugs carafe beaker beakers decanter potion potions ink-bottle canister canisters canopicjar inkwell ink "
     "test-tube chemistry-set aquarium fish-tank fish-bowl terrarium perfume"},
    {"Jars, vases and bottles", 2,
     "glass"},
    {"Pots, buckets and kitchenware", 3,
     "pot pots cauldron cauldrons bucket buckets pail pails kettle teapot tea-kettle cookpot cooking-pot wok pan "
     "pans bowl bowls plate plates cup cups mug mugs goblet goblets tankard dish dishes tray trays platter "
     "platters utensil utensils spoon spoons fork forks ladle cutlery silverware teacup teacups teaset stein tub "
     "bathtub washtub washbasin sink vat vats skillet fryingpan cutting-board rollingpin dishware kitchenware "
     "glassware wine-glass chopsticks water-bucket cooking-tools stewpot saucepan chalice chalices lid lids"},
    {"Pots, buckets and kitchenware", 2,
     "cans hookah"},
    {"Pots, buckets and kitchenware", 1,
     "kitchen cooking"},
    {"Food and drink", 2,
     "food bread loaf cheese cheesewheel meat meats ham sausage sausages fruit fruits apple apples banana bananas "
     "grape grapes pear pears peach peaches lemon lemons berry berries cake cakes pie pies cookie cookies candy "
     "candies chocolate pastry pastries wine beer ale mead coffee tea juice milk soup stew noodles sushi dumpling "
     "dumplings steak roast roast-pig fish-plate food-plate plate-food fooditem pickle pickles onion onions potato "
     "potatoes pepper peppers garlic herb herbs spice spices sandwich pizza taco burger feast banquet "
     "pandarianbanquet honey jam butter cupcake cupcakes pretzel popcorn snack dinner lunch breakfast dessert "
     "donut donuts moon-cake keg-lunch cornucopia coconut coconuts pomegranate pomegranade fish-meat ribeye "
     "drumstick fruit-clump nuts bacon skewer skewers kebab kebabs drinks icecream salmon buffet doughnut brew"},
    {"Books and scrolls", 3,
     "book books scroll scrolls tome tomes scroll-stack book-stack paper papers parchment parchments letter "
     "letters note notes map maps manuscript journal newspaper book-pile scroll-pile document documents blueprint "
     "blueprints grimoire quill quills page pages book-open scrollcase book-stand map-board library-book contract "
     "contracts envelope folio atlas card cards ledger ledgers"},
    {"Books and scrolls", 2,
     "diagram diagrams esheet"},
    {"Books and scrolls", 1,
     "inscription library stationery"},
    {"Tools and crafting", 3,
     "anvil anvils forge grindstone grinding-wheel spinning-wheel sewing sewing-machine sewing-table kiln-tool "
     "tanning alchemy-set alchemy-lab drafting-set crucible"},
    {"Tools and crafting", 2,
     "hammer hammers tool tools shovel shovels pickaxe pickaxes pick saw saws rake rakes broom brooms mop "
     "wheelbarrow tongs chisel chisels wrench wrenches scythe sickle pitchfork hoe hoes needle scissors nail nails "
     "bellows ingot ingots ore ores ore-pile telescope microscope compass sextant globe magnifyingglass spyglass "
     "drawing-compass scales measure abacus paint paintbrush brush brushes palette ropecoil syringe bandage "
     "bandages stretcher firstaid bonesaw armillary armillary-sphere astrolabe orrery sundial rack-needle "
     "thread-spool thread mortar pestle mortar-pestle metal-bar metalbars spade mallet screwdriver whetstone "
     "wateringcan spigot meat-grinder grinder pliers chizel ignot ignots plow plough astronomy irrigation staple "
     "key keys whittling"},
    {"Tools and crafting", 1,
     "smithing blacksmithing leatherworking tailoring enchanting jewelcrafting alchemy engineering medical "
     "surgical barber-shop lumber-mill soulforge workshop saw-mill recipe"},
    {"Weapons and armour", 3,
     "weapon-rack weapon-racks armor-stand armor-rack weapon weapons armor armors sword-rack spear-rack shield-rack "
     "weapon-stack weapon-group weapon-pile weapon-crate weapon-stand gun-rack bow-rack"},
    {"Weapons and armour", 2,
     "sword swords axe axes spear spears shield shields mace maces dagger daggers knife knives staff staffs staves "
     "bow bows arrow arrows crossbow gun guns rifle rifles pistol polearm polearms halberd glaive glaives club "
     "clubs lance lances harpoon harpoons helm helms helmet helmets breastplate gauntlet gauntlets shoulder "
     "shoulders shoulderpad greatsword warglaive whip blade blades cuirass javelin trident tridents wand wands "
     "bullet bullets ammo cannonball cannonballs offhand firearm firearms throwingaxe scimitar warhammer sheath "
     "katana lshoulder rshoulder pauldron pauldrons bracers belt flail slingshot gorehowl frostmourne glave"},
    {"Toys, games and music", 3,
     "toy toys plush plushie plushies murloc-plush doll dolls teddybear rockinghorse board-game chess-board "
     "chess-piece chess dice kite puppet dart-board game-machine arcade jukebox carousel slotmachine puzzle "
     "tikitoy rumble-figure casino"},
    {"Toys, games and music", 2,
     "drum drums gong gongs lute harp piano organ flute guitar horninstrument bell bells instrument instruments "
     "violin mandolin balloon balloons firework fireworks firework-launcher game games confetti pinata simongame "
     "wickerman party-hat streamers easteregg jackolantern jackolanterns stocking stockings snowglobe tambourine "
     "bag-pipes maypole target-dummy training-dummy dummy dummies archerytarget beach-ball chips surfboard merrygo "
     "jousting soccer hoop dart darts nutcracker valentinesstreamers valentinesstreamersx streamer"},
    {"Toys, games and music", 1,
     "music party target targets"},
    {"Treasure and jewellery", 2,
     "treasure treasures coin coins coin-pile gold-pile gem gems jewel jewels jewelry necklace crown crowns loot "
     "treasure-pile gold-bar goldbars gembox relic relics idol idols amulet amulets scepter gold-coins pearl "
     "pearls diamond ruby sapphire topaz ring-jewel tiara gold-stack valuables loot-pile citrine opal saronite"},
    {"Fishing", 3,
     "fishing fishing-pole fishing-rod fish-school fish-rack fishing-net fish-barrel lobster-trap crab-trap "
     "crab-pot fishhook bobber fishing-bobber fishing-hook fishing-hut tacklebox"},
    {"Signs and signposts", 4,
     "sign signs signpost signposts shop-sign inn-sign hanging-sign standing-sign notice notice-board "
     "bulletin-board bulletin arrow-sign orc-sign dwarf-sign nightelf-sign undead-sign tauren-sign troll-sign "
     "signage bounty-board quest-board taskboard mission-board plotsalesign road-sign street-sign directionsign "
     "standing-signs human-sign gnome-sign waypost milestone"},
    {"Banners and flags", 4,
     "banner banners flag flags pennant pennants banner-pole flag-pole banner-hanging hanging-banner battle-flag "
     "banner-stand banner-standing warbanner battle-standard banner-long prayer-flag prayer-flags wall-banner "
     "bunting banner-set pvp-flags flag-poles ribbon ribbons"},
    {"Banners and flags", 2,
     "standard standards"},
    {"Statues and monuments", 3,
     "statue statues monument monuments bust sculpture sculptures gargoyle gargoyles statuette monolith monoliths "
     "statue-base mstatue memorial fstatue statue-ruined statue-head sphinx tablet tablets stone-tablet"},
    {"Altars and shrines", 3,
     "altar altars shrine shrines prayer-wheel lunar-shrine pulpit ritual-circle sacrifice offering offerings "
     "holy-font spirit-shrine"},
    {"Altars and shrines", 1,
     "ritual rituals"},
    {"Totems", 3,
     "totem totems totem-pole tauren-totem troll-totem"},
    {"Graves and coffins", 3,
     "grave graves gravestone gravestones tombstone tombstones tomb tombs headstone headstones coffin coffins "
     "sarcophagus casket crypt graveyard mausoleum cemetary cemetery burial funeral funeral-pyre hearse gibbet "
     "catacomb grave-marker noose grave-burst urn-funeral gallows phylactery"},
    {"Runes and magic devices", 2,
     "rune runes runestone runestones sigil sigils glyph glyphs orb orbs scrying-orb totem-rune waystone waystones "
     "arcane-orb conduit conduits hologram holograms rune-circle ward wards crystal-ball focus focusing-crystal "
     "keystone keystones hearthstone leyline magic-circle magical-device projector constellar relic-stand "
     "astral-orb void-orb manacrystal runeplate star-gate disc disk cipher nemagicimplement implement lock"},
    {"Runes and magic devices", 1,
     "magic arcane magical"},
    {"Portals", 3,
     "portal portals teleporter teleporters teleport-pad teleport dark-portal mage-portal translocator demon-gate "
     "legion-portal waygate portal-frame rift rifts timerift doodad-portal orderhall-portal"},
    {"Machines and pipes", 2,
     "machine machines machinery engine engines gear gears cog cogs pipe pipes console consoles generator boiler "
     "turbine valve lever levers switch button pylon pylons teslacoil battery batteries conveyor conveyor-belt "
     "crane cranes robot robots mechanical waterwheel wind-turbine antenna gizmo gadget gadgets computer monitor "
     "transformer device devices contraption terminal gauge gauges vent vents fan pulley winch smelter piston "
     "tubing tube tubes wire wires cable cables drill drills machine-part fueltank reactor capacitor "
     "transmogrifier gear-wheel cogwheel propeller powercore power-conduit sawblade buzzsaw control-panel "
     "control-console screw screws bolt bolts filter-fan felreaver tire tires hinge panel panels conveyer treads "
     "tesla knob workstation chargingstation pully automaton combiner diverter pistons exhaust sprocket extractor "
     "distiller essence-distiller"},
    {"Machines and pipes", 1,
     "wheel wheels"},
    {"Siege weapons, bombs and traps", 2,
     "cannon cannons ballista ballistas catapult catapults trebuchet siege-weapon siege-engine siege-tower "
     "batteringram demolisher turret turrets bomb bombs land-mine sea-mine dynamite explosive explosives tnt "
     "gunpowder powderkeg missile-launcher trap traps bear-trap spike-trap floor-spiketrap turret-trap spike "
     "spikes barricade barricades spiked-barricade blockade barrier-spikes war-machine rocket rockets "
     "rocket-launcher mousetrap stockades land-mines trench trenches grenade grenades balista munition munitions"},
    {"Carts, ships and vehicles", 2,
     "cart carts wagon wagons mine-cart mine-carts carriage carriages caravan sled sleigh chariot food-cart "
     "meat-wagon orc-wagon wagonwheel cart-wheel ship ships boat boats rowboat canoe raft rafts submarine zeppelin "
     "airship gunship anchor ship-wheel plane gyrocopter gnome-wing air-plane rigging mast masts hull galleon "
     "long-boat tank tanks vehicle vehicles motorcycle chopper flying-machine steam-tank locomotive train "
     "train-car trains bus palanquin shredder helicopter figurehead rudder oar oars paddle hotairballoon "
     "wing-glider glider sail-boat buoy gondola gondolas rickshaw coach"},
    {"Cages, chains and ropes", 2,
     "cage cages birdcage cage-door chain chains rope ropes hanging-rope hanging-chain shackle shackles manacle "
     "manacles ropecoils rope-hanging rope-bridge netting net nets fish-net hook hooks critter-cage prison-cell "
     "cell jail-cell stocks iron_maiden torture torture-rack guillotine leash rope_coil web-rope tether tethers"},
    {"Cages, chains and ropes", 1,
     "prison"},
    {"Bones", 2,
     "bone bones skull skulls skeleton skeletons ribcage ribs rib spine spines fossil fossils bone-pile skull-pile "
     "vertebrae tusk tusks jaw jawbone dragonbone dragonbones horn horns antler antlers carapace worm-skeleton "
     "femur skull-spike bonespike exoskeleton claw claws talon tooth teeth fang fangs dragonskull"},
    {"Eggs, nests and webs", 3,
     "spiderweb spiderwebs"},
    {"Eggs, nests and webs", 2,
     "egg eggs nest nests web webs webbing cobweb cobwebs cocoon cocoons hive beehive honeycomb spider-egg "
     "spider-eggs egg-sack eggsac eggsacs egg-cluster egg-pile dragon-egg dragon-eggs wasp-nest bird-nest larva "
     "web-bridge chrysalis roost incubator web-pathway bird-house perch"},
    {"Bodies and remains", 2,
     "corpse corpses bodies cadaver cadavers abom limb limbs carcass dead-body zombie mummy mummies bone-parts "
     "severed torso torsos intestines guts gore flesh organs brain heart hearts viscera entrails petrified-body "
     "deadsoul dead-fish spider-leg body-bag body-pile corpse-pile dragonhead dragonwing dragon-arm dragon-leg "
     "remains eyeball pustule pustules tumour tumor abcess abscess sinew mollusk husk husks seamonster"},
    {"Bodies and remains", 1,
     "head heads hand hands arm arms leg legs tail tails wing wings foot eye eyes body"},
    {"Animals", 2,
     "bird birds fish butterfly butter-flies bat bats crow crows raven seagull seagulls gull rat rats frog frogs "
     "toad snake snakes spider spiders critter crab crabs insect insects moth moths bee bees beetle beetles worm "
     "worms owl owls parrot parrots chicken chickens jellyfish shark whale turtle turtles dragonfly fly flies cat "
     "dog sheep pig pigs horse horses kodo gryphon ladybug dove doves vulture vultures eel squid octopus tentacle "
     "tentacles scarab scarabs lobster orange-bird sparrow duck ducks goose geese ant wyvern hippogryph wolf bear "
     "slug silithid swarm fly-swarm wasp wasps cow cows flamingo strider mule clefthoof bug bugs goat goats snail "
     "rooster direwolf bloodtick"},
    {"People and dummies", 2,
     "crowd soldier soldiers npc villager ghost-vfx shade prisoner construct-body audience spectators cultist-body "
     "human-male human-female mercenary golem protector armored-guard"},
    {"People and dummies", 1,
     "soul souls spirit spirits ghost ghosts"},
    {"Waterfalls", 3,
     "waterfall waterfalls custom-waterfall cityofgoldwaterfall fel-waterfall lava-fall lavafalls slime-fall "
     "slimefalls sand-fall sandfalls sand-waterfall custom-lavafalls customfallwide oil-fall bloodfall bloodfalls "
     "fall-splash water-stream waterfall-splash"},
    {"Water and lava", 2,
     "lava magma puddle puddles pool pools splash river soul-river bubbles bubble wave waves whirlpool vortex "
     "slime ooze sludge tar oil water-drip drip drips ripple ripples blood-pool mercury-pool tidal water-splash "
     "waterspout lava-fissure lavaflow lava-pool fluid acid goo spout muck water-plane waterplanes hotsprings"},
    {"Water and lava", 1,
     "water liquid blood swamp stream"},
    {"Clouds, fog and smoke", 3,
     "mattepaint mattepainting mattepaintings back-drop sky-dome skycube"},
    {"Clouds, fog and smoke", 2,
     "fog mist cloud clouds smoke steam base-cloud dust ash gas fume fumes sky-scene haze storm tornado cyclone "
     "sandstorm sky skybox star-field stars rainbow rain snowfall fall-off falling-snow embers ember dust-trail "
     "fog-distance fog-wall fog-bank cloud-bank nebula comet galaxy planet planets moon sun aurora smoke-plume "
     "pollen"},
    {"Clouds, fog and smoke", 1,
     "wind windblown"},
    {"Light rays and glows", 2,
     "lightray light-rays light-shaft lightshafts light-beam light-beams glow godray god-rays sun-beam sunray "
     "sun-rays moonbeam moonbeams light-cone glows sparkle sparkles particle particles particle-emitter fireflies "
     "firefly light-column light-glow light-flare gleam flare moonlight twinkle motes mote wisp wisps rays"},
    {"Light rays and glows", 1,
     "light lights lighting emitter shimmer"},
    {"Fire and lightning", 2,
     "fire fires flame flames lightning explosion explosions inferno wildfire fire-ring burning-ground electricity "
     "electric electrical spark sparks fireball firejet firestorm"},
    {"Magic effects", 2,
     "impact missile cast precast channel aura nova beam breath debuff buff areatrigger shockwave pulse "
     "force-field eruption explode dissolve despawn trail energy-trail shield-effect energy conenature nightwell"},
    {"Magic effects", 1,
     "fx vfx effect effects spell visual state ambient summon summoning anima empowered empoweredarea "
     "disintegration aoe"},
    {"Herbs", 3,
     "herbnode herbalismnode blindweed bruiseweed fadeleaf gromsblood liferoot nightshade mycobloom peacebloom "
     "swiftthistle foxflower everbloom marrowroot sanguithorn cinderbloom mistletoe"},
    {"Ore", 3,
     "miningnode oreseam mineralnode mineral-vein ore-vein mining-vein"},
    {"Ore", 2,
     "vein veins"},
};

constexpr WordRow kBuildingWords[] = {
    {"Ships and airships", 3,
     "ship ships boat boats zeppelin gunship airship submarine galleon rowboat canoe shipwreck battleship "
     "icebreaker destroyer gondola long-boat transport-ship ship-broken sky-ship raft train tram train-car subway "
     "zepplin vessel"},
    {"Elevators and moving platforms", 3,
     "elevator elevators lift"},
    {"Elevators and moving platforms", 2,
     "transport"},
    {"Caves and mines", 2,
     "cave caves mine cavern caverns tunnel tunnels grotto burrow den hive cave-entrance micro underground sewer "
     "sewers lair catacomb catacombs mine-shaft mine-cart"},
    {"Bridges, stairs and docks", 2,
     "bridge bridges dock docks pier stairs stair staircase staircases steps ramp ramps walkway walkways "
     "footbridge boardwalk catwalk aqueduct rope-bridge web-bridge scaffold scaffolding shipyard harbor jetty "
     "gangplank ladder ledge overpass scaffoldng thandol-span span"},
    {"Bridges, stairs and docks", 1,
     "platform platforms landing dais"},
    {"Temples, shrines and tombs", 2,
     "temple shrine altar chapel church cathedral abbey monastery monestary tomb crypt crypts mausoleum ziggurat "
     "pyramid obelisk moonwell graveyard sanctum pagoda necropolis sepulcher sarcophagus grave memorial statue "
     "sundial monument"},
    {"Towers, keeps and forts", 2,
     "tower towers spire lighthouse outpost guard-tower watchtower mage-tower turret keep castle fortress citadel "
     "fort bunker pylon silo windmill bell-tower stronghold garrison-keep"},
    {"Walls, gates and fences", 2,
     "wall walls gate gates gateway gatehouse barricade palisade fence fences battlement battlements barrier "
     "seawall retainingwall rock-wall great-wall wall-piece portcullis barrier-spikes entrance archway"},
    {"Houses and halls", 2,
     "house houses hut huts inn barracks town-hall farm barn stable stables hovel blacksmith dwelling longhouse "
     "shop workshop mill market storehouse armory warehouse cottage hall tavern lodge library greenhouse building "
     "buildings outhouse shed shack cabin farm-house lumber-mill treehouse menagerie auction-house bank "
     "salvage-yard kennel great-hall fishing-hut brew-house dojo dormitory school office hangar hotel mansion "
     "manor palace villa apartment bazaar roost aviary engineering tailoring enchanting jewelcrafting alchemy "
     "leatherworking blacksmithing inscription tannery smithy kitchen bath-house foundry factory pet-stables "
     "headquarters pueblo"},
    {"Houses and halls", 1,
     "town village horde alliance camp main-hall single double"},
    {"Tents, stalls and pavilions", 2,
     "tent tents gazebo pavilion awning stall yurt teepee canopy tent-bazaar market-stall booth kiosk tepee"},
    {"Arenas", 2,
     "arena coliseum fightingpit colosseum stadium race-track"},
    {"Rocks, cliffs and islands", 2,
     "rock rocks boulder boulders cliff cliffs mountain mesa crag island volcano stalagmite stalactite "
     "floating-rock floating-rocks rock-arch rock-pillar rock-spire large-rock hill mound butte sinkhole spike "
     "spikes stones asteroid terrain"},
    {"Rocks, cliffs and islands", 1,
     "floating stone arch"},
    {"Trees, roots and mushrooms", 2,
     "tree trees root roots trunk mushroom mushrooms tree-stump stump log branch bush vine tree-trunk ultra-root "
     "tree-bark dead-tree big-shroom tendril tendrils thorn thorns shroom leaf flower lightbloom hedge coral shell "
     "shells"},
    {"Ice and crystals", 2,
     "ice iceberg iceshard icicle crystal crystals glacier azerite ice-block"},
    {"Bones and remains", 2,
     "bone bones skull ribcage carcass sinew spine skeleton ribs"},
    {"Building parts", 2,
     "floor floors roof pillar pillars column columns arches dome ceiling window door doors beam beams support "
     "curb rail railing balcony plank grate panel tile corridor hallway chamber room trap-door doorway cap block "
     "structure shelf pipe pipes gable divider foundation girder deck trim corner planks brick bricks"},
    {"Building parts", 1,
     "module segment connector section interior piece prefab"},
    {"Ruins", 2,
     "ruins ruin-piece rubble debris shambles wreckage"},
    {"Ruins", 1,
     "ruin ruined broken destroyed collapsed"},
    {"Roads, water and gardens", 2,
     "road roads path garden fountain pool well canal dam waterfall lava water river street courtyard yard basin "
     "plaza district fissure crop crops sidewalk"},
    {"Portals and devices", 2,
     "portal dark-portal timerift machine crane cannon war-machine conduit teleporter ring gear cage prison jail "
     "statue-head cauldron forge"},
};

constexpr RoleRow kRoles[] = {
    {WordRole::Detail,
     "lod low lowpoly lowres nocollision nocol collision col noanim nofx noparticle noparticles nolight nolights "
     "unlit novfx hd static anim animated wmo"},
    {WordRole::State,
     "broken destroyed damaged damage intact burnt burned burning open opened closed opening empty depleted full "
     "used collapsed ruined wrecked cracked lit off on active inactive activated complete completed repaired "
     "frozen snow snowy winter wet dead dying clean dirty mossy withered fixed"},
    {WordRole::Size,
     "small large medium med big huge tiny mini giant short tall long wide narrow thin thick half double single "
     "triple xl sm lg extra"},
    {WordRole::Side,
     "left right top bottom end middle mid center front back side corner straight curved curve upper lower inner "
     "outer flat angled horizontal vertical round square"},
    {WordRole::Color,
     "red green blue yellow purple orange pink white black brown grey gray teal cyan aqua gold golden silver pale "
     "bright dark light"},
    {WordRole::Copy,
     "alt alternate var variant variation version new old copy mirror mirrored flipped scale scaled set piece "
     "pieces group cluster"},
};

constexpr const char* kOtherWords =
    "elemental-floaty strange-clickable sylvanas-phase "
    "a abandoned academy accent acherus activation aegwynn aerie aetherium afterlives aggra ahead ahnqiraj air "
    "akunda alchemist alotha alterac amani-troll amber amphitheater anchorage ancient ancients and andorhal anduin "
    "animaflow animal animation anthid antique antonidas anvilmar aquatic arak arakkoa arathi arathibg "
    "arathi-highlands arathor arcan arcantina archaeology archaeologyfind archimonde architect archive arden "
    "ardenweald argent argentcru argent-crusade argunite argus-raid armored armyoflight around arroc artifact "
    "artifact-hub artifacts artisan arugal ascension ashbringer ashenvale ashes ashran ashvane asset aster at atath "
    "atonement avatar awakening azeroth azjolnerub azora azr azrelf azshara azuremyst baby badlands balance ball "
    "balls banshee bar baradin barbarian-zone barbed barber barge barrage barrens base batch battle battlefield "
    "battle-glade battleground bay beach beacon beans beast beerfest before beholder bfd bg bilgewater billboard "
    "bin binding bindstone binoculars biodome bioluminescent birdfeeder bit bits bkfoundry blackfathom blackrock "
    "blackrock-foundry black-rook blackwing blade-sedge blast blasted bleedinghollow blight bling blocker blocks "
    "blood-dial bloodelf bloodhoof bloodknight bloodletting bloodmyst blood-troll bloody blow blowing blugren board "
    "bolar bolvar bonewastes booty-bay borean-tundra boss botanist bracer bracket brand brawl brawlers break "
    "breaker brewery brewfather brewfest brewing brewing-recipe brilliant broken-shore broker brokers bronzebeard "
    "bubbling build bundle bundled burning-blade burning-legion burning-steppes bushspriggy busted buster butchered "
    "bwonsamdi-dungeon cairne calendar camera campaign can canyon capsule captain captive car carnie carrier "
    "cartography carved carving caster casting castlenathria cataclysm catalyst catastrophic catcher caustic "
    "chained challenge channeling charcoal charred check cherry cherry-blossom chick chief chimera chromatic cinder "
    "cinderbrew circle city cityofgold clamps cleansing cloaking close cloud-serpent clump clutter coalescence "
    "coast coastal coaster cobalt coilfang coldarra collapse collapsing collar collector collectors cologne color "
    "colored colum combat command commander cone conquest consortium construction consul control controller "
    "conversion copper core corrupt corrupted corruption costume council counterweight covenant covered crafted "
    "crafting crashed creature crim crimson crossing crossroads crusader crystallized crystalsong cushioned cut "
    "cutlass cutter cutting daelin dalaran damned dandelion dangle darkhound dark-iron darkmaul darkmoon "
    "darkmoonfaire darkness darkshire darkshore dastardly dawns daylight deadmines deadwind death deathwing decay "
    "deco decor decorated decorative deepholm deepjinyu deepsea deepwinddunk delete delusion delve demon "
    "demon-hunter demonic denathrius denial denizen desert-troll design despair destiny destroy destruction detail "
    "devoured devouring difficult dirt-tile displacement display divide divided dnr dolly dominant dominated "
    "domination doodad doodads doomsday dormant draenei drafting dragon dragonblight dragon-cave dragonflight "
    "dragon-isles dragonkin dragonmaw dragons dread dreadlord dreaming dreamway dredger drink drinking dripping "
    "drogbar drone dropbox drops drowned druid druids druidsoftheflame drustvar drustvari dry dungeon durotar "
    "duskwood dwarf dwarven earthen eastern east-temple ebonhold edge eight elements elf elune elwynn emerald "
    "emerald-dream enchant enchanted endeavor ending engineer enter entryway environment epi eredar errant etching "
    "eternity event every excavation excavations executor explorersleague extended exterior extinguished extract "
    "extraction face fae faerie fall fallen falling farming fatescribe fel fel-ground felhound felomelorn felwood "
    "felwort female feral feralas festival field fig fight figure fin finger fingers finish firecracker firelands "
    "firmament fjord fl flake flakes flamethrower flashing flight flood flooded flowing flyable flying focusing "
    "fogger foods foothills footman for fordring forearm forest forest-troll forked formation forsaken "
    "fortification fortune fourth fracture fragment freehold freestanding friend from frostfire frost-giant "
    "frostsaber frostwolf frostwyrm frosty full-billboard fungarian furbolg furled furniture fxd fxg gadgetzan "
    "gallery general generic ghost-brewery ghostland ghostlands ghostly giants gilneas glassblower gloomsong "
    "glowing glowy glyphed gnoll gnome gnomeregan gob gob-hammer goblin god goldshire goldshire-inn gorefiend "
    "gorian gorok goroth grace grain grains grasslands grassy gravity great greench green-flight greymane grilled "
    "grimtotem grinding grizzlemaw grizzly-hills grommash gromthrone ground grounds grove guard guardian guild "
    "gundrak gynoth hagar hakkar halloween hallsofinfusion hanging harmony harpy hatchery hatchet heartbeat "
    "hearthglen heartwood held hellfire hellfirepeninsula herbalism herbalist heroes hex hexagon hfjord hidden "
    "hideout high highborne highland highlands highmaul highmaul-raid highmountain hills hillsbrad hinterlands "
    "holding hollow holorunes holy hooded hookshot horadric hostile housing howling-fjord hub human humanoid "
    "hunters hx hyjal icecrown ice-troll illidan impaled in indignation indoor industrial infiltration information "
    "innards inscribing insectoid inter inter-section ionic iron ironforge iron-horde isle isles itk jade "
    "jade-forest jaeden jailer jasmine jewelcraft jeweled judge juggernaut juicer junction jungle justice karazahn "
    "karazhanb karesh keeper kelly khadgar king kings kls knight kobold krick kunlaisummit kvaldir lab land lands "
    "lane laser lattice launcher lava-boss layer layered leafy legacy legendary legion level ley lightforged "
    "lightfused lightly link links lion loa loaded loading lochmodan lochmodan-stone locked lockpick lockpicking "
    "logging looking loop lord lordaeron lore lost lost-isles lover lrg lshape luminescence lvl macabre mage "
    "magenta magister magisters magnet magni maiden mail main maintenance making mal maldraxxus male male-scale "
    "malformed malfurion malorne mammoth mana manager manna maraudon marsh master masters mastery material "
    "materials matrix maw mechagnome mechagon medicine membrane memorial-fetish memory merchant mercury metal "
    "metallic metalworking milfoil mines miniature mining missiles mistcaller mists moat modan model mogushan "
    "molepeople molten monkey moonbrook moon-cultist moonglade moon-guard moonkin mooring mother motion mount "
    "mountains mounting mouth muffin mulch mulgore mullgore murloc museum naga-centaur nagrand nappa nation "
    "nazjatar nazjatar-raid nazmir-raid nd necromancy necrotic needles neltharionslair nerubian nerubians nether "
    "netherlight netherstorm neutral nexus nightborn night-elf nightfallen nightmare no nomoss non norgannon normal "
    "north northbattleground northern northrend northshire noshadow nosound noterrain npe nzj nzoth nzoth-raid "
    "oasis oathbinder obj object oblivion obscuring ocean of ofthe ogre ohn olive only onyxia orc orcclans orchard "
    "oregorger organic orgrimmar origination oshugun outdoor outdoors outland outside overflowing overhang "
    "overwhelming pad painted paladin pandaren pandaria pantheon panther parhelion parts pass passage patch "
    "path-blocker peaks peasant pendant performance personal pet petrified pet-stable phantom phoenix piercing "
    "pigmentgourd pit placard placeholder plagued plagueland plaguelands plains planetarium plateau player playing "
    "pln plug plunder pointer poison powder power practice precipice press pressure prg pride priest priestess "
    "primal primalist primalists princes print prismatic professions progenitor progress projectile projection "
    "promotion prop-agation prophet props protodrake proudmoore puffball pumping pumpkin-head pvp pyrite quarters "
    "queen quest quiet quilboar quillboar quiraj race ragdoll ragefire raid raid-low ranch rancor random ranger "
    "ranks rapids ratchet rating rattle razorfen razorwind reaver reborn rectangle recycle redridge removed rend "
    "repair replace research resonance resource resting return reverberating reverse rich ringingdeeps rings "
    "riplash rocky rod rolled rolling rolls rooted rootlands rotunda rounded row rugged runecarver runed rupturing "
    "saber saberon safety-deposit sage salad salt sandfury sands sandy sap sargeras sarkareth saron satyr saurfang "
    "scarlet scattered scithe scorched scorpion scraper scrapper scribe sea seafoam sea-giant sealed seapriest "
    "search searinggorge season seeker select semicircle sentence sentinel sepulcherofthefirstones sequoia serpent "
    "serpentine servant service set-decor sethrak sfx sha shaded shadow shadowmoon shadow-pan shaggy shaladrassil "
    "shaman shaohao shape shaped shaper sharp sharpening shattered shattered-hand shattering shattrath sheer shiny "
    "shipment shirt shock sholazar shoot shooting shoreline shores shotgun shout shrink sided sifter signal "
    "signature silithus silvermoon silvermyst silverpine simple sinlight sinstone sitting skin skinning skinny "
    "skyborne sky-city skyreach skywall slaughterhouse slice sliced slumber smash smasher smith smoked smokey "
    "smolder smoldering snakeoid sniper snobold snowflake solar soles solid sorrow soulkeeper soulrender sound "
    "source south southern southern-temple souvenir spacer spanish spanner spare sparkly spawner special speed "
    "sphere spiked spikey spiky spill spiral spiresofarrak sprig stack stacked stacks stained stamp stand standing "
    "star starting station stationary steamed steamer steaming steamwheedle steering stem still sting stock "
    "stomping stonehoof stonetalon stonewrought stopper stormfist stormheim storm-peaks storms stormsong stormwind "
    "story storyteller strand strands strangle strangler stranglethorn stranglethornruins strap streams stretched "
    "strike strikes strings strip strong succubus suffering sulfur sulfuron summer summerfest sunfury sunken "
    "sunstrider sunwell suppression suramar suramar-city suramar-raid swampofsorrow swampofsorrows swing swinging "
    "swirl swirly symbol system tackle talandra tan tanaan-jungle tanaris tangerine tangle tanner targe tattered "
    "tauren teldrassil teleportation temp tempest template temporal termite terokkar terra terrace "
    "terraceofeternity test testing tetra tharon the theater thedepths thera theramore therazane thermal thigh "
    "thing thornspeaker thorny thousand thousand-needles thrall thrash three threshold throw thrower thunder "
    "thunderbluff thunder-isle thunderlizard thunderlord thunderspine thunderwood tide tidestone tier tiered tilea "
    "tileb tilec tinker tip tirisfal tirisfallfallen tirisfallglade titan titanic titanium to toggle tomb-of-sargeras "
    "topped topper torghast torment torments tortured touch townlong tractor tradeskill trading-post trails trainer "
    "training trans transform transition transmog trapped trapper travel trial triangle triangulation trick trigger "
    "triumph troglodyte troll truesilver trumpet tshape tuber tundra turkey tuskarr twiggy twilight twilight-hammer "
    "twilight-highlands twilightsblade twilightshammer twinblades tyrhold uldaman ulduarraid ultra ultramarine "
    "umbral un unchained uncorrupted undead under undercity underrot underwater unfinished ungoro unk unknown "
    "unstable upright uprooted use ushape vale valentine valentines valentinesday valeofeternalblossoms valhallas "
    "valley valleyoffourwinds valor varian vault veb vebgrs veiled venthyr venture venturecompany verdant vermin "
    "verse vfw vibrant vindicator violet vision visions visitor visor void voidbound voidelf voidwalker voidwraith "
    "vol volatile volcanic voldun volume vrykul wal walking wanted war warband warden warfront warfronts warharness "
    "warlock warlord warm warning warrior warsong watchpost waters watha wax waycrest waypoint weaponry weather "
    "weeping weight west western westfall wetland wetlands whack whipper whisker whistle wild wild-elf wildelves "
    "wildervar wildfowl wildhammer wildlife winds windshear wintergrasp winter-orc winterspring winterveil witch "
    "witchdoctor witch-tree with withering without wizard wolvar wooden woodland working world wormhole worship "
    "wrath wrathguard wrathion wreck writer xlarge xmas yakwash young zangarmarsh zone zulaman zuldazar-raid "
    "zulgurub";

/// What a look is called after a word that is short for something.
struct WrittenRow {
    std::string_view word, written;
};
constexpr WrittenRow kWritten[] = {
    {"med", "medium"},                {"sm", "small"},                  {"lg", "large"},
    {"col", "collision"},             {"nocol", "no collision"},        {"nocollision", "no collision"},
    {"noanim", "no animation"},       {"nofx", "no effects"},           {"novfx", "no effects"},
    {"lod", "low detail"},            {"low", "low detail"},            {"lowpoly", "low detail"},
    {"lowres", "low detail"},         {"noparticle", "no particles"},   {"noparticles", "no particles"},
    {"nolight", "no light"},          {"nolights", "no light"},         {"hd", "HD"},
    {"wmo", "building file"},
};

/// `rockwall`: a hyphen in the table marks where a glued word shows a space.
std::string Unhyphened(std::string_view word) {
    std::string out;
    for (const char c : word)
        if (c != '-')
            out.push_back(c);
    return out;
}
std::string Spaced(std::string_view word) {
    std::string out(word);
    for (char& c : out)
        if (c == '-')
            c = ' ';
    return out;
}

/// @p text cut at every space, blank pieces dropped.
template <typename F>
void EachToken(std::string_view text, F&& each) {
    for (usize i = 0; i < text.size();) {
        const usize end = text.find(' ', i);
        const std::string_view token = text.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i);
        if (!token.empty())
            each(token);
        i = end == std::string_view::npos ? text.size() : end + 1;
    }
}

} // namespace

WorldWords::WorldWords() {
    const auto make = [&](std::string_view word) -> KnownWord& {
        const std::string whole = Unhyphened(word);
        KnownWord& known = words_[texts_.emplace_back(whole)];
        if (known.shown.empty())
            known.shown = word.find('-') == std::string_view::npos ? std::string_view(texts_.back())
                                                                    : texts_.emplace_back(Spaced(word));
        return known;
    };

    kindGroup_.push_back({});
    kindName_.push_back({});
    for (const KindRow& row : kKinds) {
        if (row.name.empty())
            continue;
        kindIndex_.emplace(row.name, static_cast<u16>(kindName_.size()));
        kindGroup_.push_back(row.group);
        kindName_.push_back(row.name);
    }
    for (const WordRow& row : kPropWords) {
        const auto it = kindIndex_.find(std::string(row.name));
        if (it == kindIndex_.end())
            continue;
        EachToken(row.words, [&](std::string_view word) {
            KnownWord& known = make(word);
            known.kind = it->second;
            known.kindStrength = row.strength;
        });
    }
    // 0 is none, here too: an unset field would otherwise say the first one.
    buildingName_.push_back({});
    std::unordered_map<std::string, u16> buildingIndex;
    for (const WordRow& row : kBuildingWords) {
        const auto [it, fresh] =
            buildingIndex.try_emplace(std::string(row.name), static_cast<u16>(buildingName_.size()));
        if (fresh)
            buildingName_.push_back(row.name);
        EachToken(row.words, [&](std::string_view word) {
            KnownWord& known = make(word);
            known.building = it->second;
            known.buildingStrength = row.strength;
        });
    }
    for (const RoleRow& row : kRoles)
        EachToken(row.words, [&](std::string_view word) { make(word).role = row.role; });
    for (const WrittenRow& row : kWritten)
        make(row.word).shown = row.written;
    EachToken(kOtherWords, [&](std::string_view word) { make(word); });

    for (const auto& [word, known] : words_)
        longest_ = std::max(longest_, word.size());
    cutter_.emplace([this](std::string_view piece) { return Cost(piece); }, longest_);
}

const KnownWord* WorldWords::Find(std::string_view word) const {
    const auto it = words_.find(word);
    return it == words_.end() ? nullptr : &it->second;
}

u16 WorldWords::KindOf(std::string_view name) const {
    const auto it = kindIndex_.find(std::string(name));
    return it == kindIndex_.end() ? 0 : it->second;
}

double WorldWords::Cost(std::string_view piece) const {
    if (piece.size() >= 3 && Find(piece))
        return 1.0 + (piece.size() == 3 ? 0.6 : 0.0);
    return 2.0 + 0.8 * static_cast<double>(piece.size()) + (piece.size() <= 2 ? 2.5 : 0.0);
}

const WorldWords::RunInfo& WorldWords::CutWhole(std::string_view run) const {
    if (const auto it = cache_.find(std::string(run)); it != cache_.end())
        return it->second;
    RunInfo info;
    if (const auto whole = words_.find(run); whole != words_.end())
        info.pieces.push_back({whole->first, &whole->second});
    else {
        info.allKnown = !run.empty();
        for (const std::string_view piece : cutter_->Cut(run)) {
            const KnownWord* known = piece.size() >= 3 ? Find(piece) : nullptr;
            info.pieces.push_back({piece, known});
            info.allKnown = info.allKnown && known;
        }
    }
    return cache_.emplace(std::string(run), std::move(info)).first->second;
}

const std::vector<WorldWords::Piece>& WorldWords::Cut(std::string_view run) const {
    const RunInfo& whole = CutWhole(run);
    if (run.size() > 4 && !whole.allKnown) {
        static constexpr std::string_view kLast = "abcdefs";
        if (kLast.find(run.back()) != std::string_view::npos) {
            const RunInfo& shorter = CutWhole(run.substr(0, run.size() - 1));
            if (shorter.allKnown)
                return shorter.pieces;
        }
    }
    return whole.pieces;
}

} // namespace whiteout::flakes::io::wow::smart
