#if WDX_ENABLE_D4

#include "io/smart/d4/world_words.h"

#include "io/smart/d4/d4_part.h"

#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <string>

namespace whiteout::flakes::io::d4::smart::world {

namespace {

constexpr std::string_view kKeeps = "Keeps and crypts", kAncients = "Ruins of the Ancients",
                           kZakarum = "Zakarum halls", kFirstborn = "Firstborn halls";

struct KitRow {
    Path path;
    /// What a name begins with, the longest wins. `+` marks one the name keeps.
    std::string_view words;
};
/// `_` in a word is a blank: it is two.
struct KindRow {
    Path kind;
    double strength;
    std::string_view words;
};
struct RoleRow {
    u16 role;
    std::string_view words;
};

/// Whose set a piece is of, by the front of its name.
constexpr KitRow kKits[] = {
    {{kRegions, kFractured, ""}, "frac fracturedpeakshu fracturdpeakshu freacturedpeakshu fracturedepeakshu "
     "fracturedpeakshuman fracturedpeaks paleextfrac"},
    {{kRegions, kScosglen, ""}, "scos scosglenhu scoslgenhu scoshu scosgelnhu scosgeln scosglen owyn"},
    {{kRegions, kSteppes, ""}, "step ste drysteppeshu drystepepshu drysteppes drysteppesbarb"},
    {{kRegions, kKehjistan, ""}, "kehj kehjistanhu kehji kehjhu kehjistan"},
    {{kRegions, kHawezar, ""}, "hawe hawehu hawezar hawezarhu"},
    {{kRegions, kNahantu, ""}, "naha tega tage tora kurast ubuntu nahantu act3 teg tege"},
    {{kRegions, kSkovos, ""}, "skov skvo amazon askari skovos x2_askari atanos athulua"},
    {{kRegions, kNahantu, "Kichuk"}, "kichuk"},
    {{kRegions, kNahantu, "Samuk"}, "samuk"},
    {{kRegions, kNahantu, "Samuk"}, "kurast_prop_samuk"},
    {{kRegions, kNahantu, "Travincal"}, "act3_travincal travincal"},
    {{kRegions, kNahantu, "Tiklan"}, "tora_buildings_tiklan"},
    {{kRegions, "Tristram", ""}, "tristram act1_tristram s15_tristram"},
    // Towns and strongholds that carry their name in front.
    {{kRegions, kScosglen, "Donan's estate"}, "donan_estate"},
    {{kRegions, kScosglen, "Eldhaime Keep"}, "eldhaime eldhaime_keep eldhaimekeep"},
    {{kRegions, kScosglen, "Cerrigar"}, "cerrigar"},
    {{kRegions, kSteppes, "Guulrahn"}, "guulrahn"},
    {{kRegions, kKehjistan, "Caldeum"}, "cald cald_bazaar"},
    {{kRegions, kSkovos, "Temis"}, "temis"},
    {{kRegions, kSkovos, "Skartara"}, "skartara"},
    {{kRegions, kScosglen, "Hope's Light"}, "hopeslight"},
    {{kRegions, kFractured, ""}, "cellar_frac camp_frac"},
    {{kRegions, kScosglen, ""}, "cellar_scos camp_scos calibelsmine weepingcairns"},
    {{kRegions, kSteppes, ""}, "cellar_step camp_step"},
    {{kRegions, kKehjistan, ""}, "cellar_kehj camp_kehj kahji wrld_s15_caldeum"},
    {{kRegions, kHawezar, ""}, "cellar_hawe camp_hawe"},
    {{kRegions, kNahantu, ""}, "cellar_naha sinproxy"},
    {{kRegions, kSkovos, ""}, "cellar_skov river_skovos river_lava forest_skovos coral saltwind cosmic skov_poi"},
    {{kRegions, kSteppes, "Guulrahn"}, "gulraagn"},
    // Caves.
    {{kDungeons, kCaves, "Shared cave pieces"}, "cave cavebase cave_base tora_cave_base cellar_cave"},
    {{kDungeons, kCaves, "Ice cave"}, "cave_ice caveice"},
    {{kDungeons, kCaves, "Mine"}, "cave_mine generic_mine"},
    {{kDungeons, kCaves, "Root cave"}, "cave_root cave_roots+"},
    {{kDungeons, kCaves, "Sand cave"}, "cave_sand cavesand ext_cavesand ext_cave"},
    {{kDungeons, kCaves, "Lava cave"}, "cave_lava"},
    {{kDungeons, kCaves, "Sea cave"}, "cave_coast"},
    {{kDungeons, kCaves, "Flooded cave"}, "cave_flooded flooded"},
    {{kDungeons, kCaves, "Cave tomb"}, "cave_tomb"},
    {{kDungeons, kCaves, "Insect hive"}, "cave_bug cavebug cave_grub"},
    {{kDungeons, kCaves, "Teganze cave"}, "cave_teg cave_tega"},
    {{kDungeons, kCaves, "Coral cave"}, "cave_coral"},
    {{kDungeons, kCaves, "Carcass"}, "cave_carcass cellar_carcass"},
    {{kDungeons, kCaves, "Tomb of Akarat"}, "cave_akarat"},
    // Keeps, crypts, prisons.
    {{kDungeons, kKeeps, "Shared keep pieces"}, "protodun protdun protodunkeep ext_protodun kehjprotodun "
     "kehj_protodun kehji_protodun s02_protodun"},
    {{kDungeons, kKeeps, "Keep"}, "protodun_keep ext_protodun_keep protodun_ext_keep kehj_protodun_keep"},
    {{kDungeons, kKeeps, "Crypt"}, "protodun_crypt kehj_protodun_crypt ext_protodun_crypt protodun_ext_crypt "
     "protdun_crypt crypt"},
    {{kDungeons, kKeeps, "Prison"}, "protodun_jail kehj_protodun_jail ext_protodun_jail protodun_ext_jail prison "
     "kehj_prison"},
    {{kDungeons, kKeeps, "Sewers"}, "protodun_sewer sewer sewers"},
    {{kDungeons, kKeeps, "Flooded keep"}, "protodun_flooded protodun_ext_flooded protodunkeep_flooded"},
    {{kDungeons, kKeeps, "Overgrown keep"}, "protodun_root protodun_ext_root ext_protodun_root"},
    {{kDungeons, kKeeps, "Southern keep"}, "protodun_south sodun kehj_protodun_south ext_protodun_south "
     "kehjprotodun_south sodun_palace"},
    {{kDungeons, kKeeps, "Library"}, "protodun_library"},
    {{kDungeons, kKeeps, "Black tomb"}, "protodun_blacktomb"},
    {{kDungeons, kKeeps, "Keep"}, "protodunkeep_scosglenhu"},
    // The ancients.
    {{kDungeons, kAncients, "Shared ruins pieces"}, "ancients ancient ext_ancients ancients_base ancient_ruins "
     "tora_ext_ancients tora_ext_ancients_base"},
    {{kDungeons, kAncients, "Blood ruins"}, "ancients_blood"},
    {{kDungeons, kAncients, "Sand ruins"}, "ancients_sand ancients_sands"},
    {{kDungeons, kAncients, "Old ruins"}, "ancients_ruins ancients_ruin"},
    {{kDungeons, kAncients, "Flooded ruins"}, "ancients_flooded ancient_flooded"},
    {{kDungeons, kAncients, "Necropolis"}, "ancient_necro ancient_rathma ancients_rathma ancients_trangoul "
     "ancient_necromancer"},
    // Zakarum.
    {{kDungeons, kZakarum, "Shared Zakarum pieces"}, "zak zakarum zakarumhu zak_base zak_ext zak_building "
     "zak_buildings ext_zak tega_zak frac_zak mona"},
    {{kDungeons, kZakarum, "Monastery"}, "zak_mona"},
    {{kDungeons, kZakarum, "Palace"}, "zak_palace"},
    {{kDungeons, kZakarum, "Dark cathedral"}, "zak_dark"},
    {{kDungeons, kZakarum, "Flooded monastery"}, "zakarum_flooded"},
    // Firstborn.
    {{kDungeons, kFirstborn, "Shared Firstborn pieces"}, "firstborn firstborn_skovos"},
    {{kDungeons, kFirstborn, "Pools of Creation"}, "firstborn_pools_of_creation"},
    {{kDungeons, kFirstborn, "Coral halls"}, "firstborn_coral"},
    {{kDungeons, kFirstborn, "Lava halls"}, "firstborn_lava"},
    {{kDungeons, kFirstborn, "Library of the Firstborn"}, "firstborn_library"},
    // Hell.
    {{kDungeons, kHell, "Hell"}, "hell bsk_hell bsk kehj_hell igc_hellgate igc_hellgateset hellgate"},
    {{kDungeons, kHell, "Hell fort"}, "hell_fort collections_hell_fort"},
    {{kDungeons, kHell, "Sightless Eye"}, "sightless sightlesseye s_eye sightless_skovos sightless_mephisto"},
    {{kDungeons, kHell, "Pandemonium"}, "pandem prop_pandem s14_rupture s16_prop_pandem s14_prop_pandem"},
    // Other dungeon sets.
    {{kDungeons, "Temple of the Triune", ""}, "temple temple_triune temple_base triune triune_base ext_triune "
     "ext_trune temple_template"},
    {{kDungeons, "Mage halls", ""}, "magehalls mage_halls mage ext_magehalls ext_mage horadric s03_magehalls "
     "s06_magehalls campaign_prop_magehall"},
    {{kDungeons, "Ziggurats", "Inside"}, "zigin zigin_kurast kurast_zig sb_zigin"},
    {{kDungeons, "Ziggurats", "Hatred"}, "zigin_hate kurast_zig_hate"},
    {{kDungeons, "Ziggurats", "Outside"}, "zigout zigout_naha s15_zigout"},
    {{kDungeons, "Kurast Undercity", ""}, "sewers_kurast kurast_canal s06_undercity undercity"},
    {{kDungeons, "The Dark Citadel", ""}, "raid_khazra raid first_khazra x1r_khazra x1_raid x1r"},
    {{kDungeons, "Ships", ""}, "ship ship_skovos skov_ship cellar_ship drown_ship interactive_ship"},
    {{kDungeons, "Askari city", ""}, "askari_city"},
    {{kDungeons, "Pale fortress", ""}, "pale_frac pale_scos pale paleext pale_cathedral tt_pale"},
    {{kDungeons, "Plain building kit", ""}, "uberkit"},
    {{kDungeons, "Vaults", ""}, "s03_vaults"},
    // Peoples and monsters.
    {{kPeoples, "Knights Penitent", ""}, "paleknight paleknights paleknighthu fracturedpeakshu_pale "
     "fracturedpeakshuman_pale fracturedpeakshu_paleknight s02_paleknight fracturedpeaks_human_pale"},
    {{kPeoples, "Druids", ""}, "scosglenhu_druid scos_druid scosgelnhu_druid scoshu_druid s11_prop_druid"},
    {{kPeoples, "Cannibals", ""}, "cannibal cannibals"},
    {{kPeoples, "Khazra", ""}, "goatman goatmen khazra"},
    {{kPeoples, "Fallen", ""}, "fallen drysteppes_fallen"},
    {{kPeoples, "Cultists", ""}, "cultist actor_cultist"},
    {{kPeoples, "Burnt Knights", ""}, "burntknights burntknight"},
    {{kPeoples, "Lacuni", ""}, "lacuni"},
    {{kPeoples, "Drowned", ""}, "drown drowned skov_drown actor_drown"},
    {{kPeoples, "Morlu", ""}, "morlu"},
    {{kPeoples, "Pirates", ""}, "pirates pirate amazon_prop_pirate"},
    {{kPeoples, "Dregs", ""}, "dregs dreg x1_dregs"},
    {{kPeoples, "Mephisto and hatred", ""}, "hatred hollows hollows_hatred naha_hatred global_hatred skov_hatred "
     "mephisto x1_harbinger harbinger mindscape minscape corruption ferrofluid"},
    {{kPeoples, "Red Church", ""}, "redchurch"},
    {{kPeoples, "Bandits", ""}, "bandit fracturedpeakshu_bandit de_hostage_bandit"},
    {{kPeoples, "Vampires", ""}, "vampire deadvampire s02_vampire s02"},
    {{kPeoples, "Snakes", ""}, "snake snake_cultist hawe_snaketemple hawe_snake hawe_marsh_snake"},
    {{kPeoples, "Spiders", ""}, "spider theme_spider"},
    {{kPeoples, "Beasts and undead", ""}, "werewolf fracturedpeakshu_werewolf quillrat quilrat zombie skeleton "
     "wildlife rat wasp global_wasp maggot bloated"},
    {{kPeoples, "Followers of Akarat", ""}, "akarat naha_akarat kurast_prop_akarat tega_akarat"},
    {{kPeoples, "Oracles", ""}, "oracle skov_oracle"},
    {{kPeoples, "Merfolk", ""}, "merfolk"},
    {{kPeoples, "Demons", ""}, "demonic hell_demonic warlair_demon"},
    {{kPeoples, "Inarius", ""}, "inarius"},
    {{kPeoples, "Bramble golems", ""}, "bramble bramblenest"},
    {{kPeoples, "Umbaru", ""}, "umbaru naha_umbaru"},
    {{kPeoples, "Malphas", ""}, "mal theme_mal"},
    // Seasons, menus, films.
    {{kSeasons, "Season 1", ""}, "s01 s1 cageofbinding+ s1_cageofbinding+"},
    {{kSeasons, "Season 3", ""}, "s03"},
    {{kSeasons, "Season 4", ""}, "s04"},
    {{kSeasons, "Season 5", ""}, "s05"},
    {{kSeasons, "Season 6", ""}, "s06"},
    {{kSeasons, "Season 7", ""}, "s07"},
    {{kSeasons, "Season 8", ""}, "s08"},
    {{kSeasons, "Season 9", ""}, "s09"},
    {{kSeasons, "Season 10", ""}, "s10"},
    {{kSeasons, "Season 11", ""}, "s11"},
    {{kSeasons, "Season 12", ""}, "s12"},
    {{kSeasons, "Season 14", ""}, "s14"},
    {{kSeasons, "Season 15", ""}, "s15 s15_triad s15_worldstone arreat triad harmony playhouse opal "
     "s15_playhouse s15_prop_playhouse"},
    {{kSeasons, "Season 16", ""}, "s16"},
    {{kSeasons, "World events", ""}, "le ze de de_eternaltorment"},
    {{kSeasons, "Midwinter event", ""}, "lte lte_hibernal lte_s02"},
    {{kSeasons, "Menus and character screens", ""}, "paperdoll_generic preview socialscreen frontend scenedev "
     "portrait paperdoll heroselect blizzcon2019 character collection collections loadingscreen wardrobe emote cl "
     "store fracturedpeakshu_collection paladin_characterselect"},
    {{kSeasons, "Menus and character screens", ""}, "sorlaor scenedevv warlair sorlair neclair barlair roglair "
     "drulair pallair spilair mountlair paladin spiritborn"},
    {{kSeasons, "Films", ""}, "igc coh"},
};

/// First words that name no place: they are dropped and the next kit counts.
constexpr std::string_view kBlankFronts = "actor ba bsk campaign cellar cmp conv csd de dgn drlg env ext generic "
    "global ideation igc le loc lte me merc phy phys prop props qst scenedev se te temp template test theme twn "
    "wrld x1 x2 ze";

/// Towns, strongholds and named places, anywhere in a name.
constexpr KitRow kPlaces[] = {
    {{kRegions, kFractured, "Kyovashad"}, "kyov kyovashad kyo"},
    {{kRegions, kFractured, "Kor Valar"}, "kor_valar korvalar"},
    {{kRegions, kFractured, "Nostrava"}, "nostrava"},
    {{kRegions, kFractured, "Nevesk"}, "nevesk"},
    {{kRegions, kFractured, "Malnok"}, "malnok malnok_post"},
    {{kRegions, kFractured, "Kor Dragan"}, "kordragan kor_dragan"},
    {{kRegions, kScosglen, "Cerrigar"}, "cerrigar"},
    {{kRegions, kScosglen, "Fingavel"}, "fingavel fin_gavel"},
    {{kRegions, kScosglen, "Corbach"}, "corbach"},
    {{kRegions, kScosglen, "Marowen"}, "marowen"},
    {{kRegions, kScosglen, "Eldhaime Keep"}, "eldhaime eldhaime_keep"},
    {{kRegions, kScosglen, "Hope's Light"}, "hopeslight hopes_light"},
    {{kRegions, kScosglen, "Donan's estate"}, "donan_estate"},
    {{kRegions, kScosglen, "Weeping Cairns"}, "weeping_cairns"},
    {{kRegions, kSteppes, "Ked Bardu"}, "ked_bardu kedbardu"},
    {{kRegions, kSteppes, "Farobru"}, "farobru"},
    {{kRegions, kSteppes, "Guulrahn"}, "guulrahn"},
    {{kRegions, kSteppes, "Onyx Watchtower"}, "onyx_watchtower onyxwatchtower"},
    {{kRegions, kSteppes, "Guulrahn"}, "stepcity step_city"},
    {{kRegions, kKehjistan, "Gea Kul"}, "geakul gea_kul"},
    {{kRegions, kKehjistan, "Caldeum"}, "cald caldeum"},
    {{kRegions, kKehjistan, "Alcarnus"}, "alcarnis alcarnus"},
    {{kRegions, kKehjistan, "Omath's Redoubt"}, "omaths omath"},
    {{kRegions, kKehjistan, "Elias's palace"}, "elias_palace eliaspalace"},
    {{kRegions, kKehjistan, "Mahjoob"}, "mahjoob"},
    {{kRegions, kHawezar, "Zarbinzet"}, "zarbinzet zarb"},
    {{kRegions, kKehjistan, "Orbei Monastery"}, "orbei"},
    {{kRegions, kHawezar, "Snake temple"}, "snaketemple snake_temple"},
    {{kRegions, kNahantu, "Travincal"}, "travincal"},
    {{kRegions, kNahantu, "Tiklan"}, "tiklan"},
    {{kRegions, kNahantu, "Samuk"}, "samuk"},
    {{kRegions, kNahantu, "Kichuk"}, "kichuk"},
    {{kRegions, kNahantu, "Kurast"}, "kura"},
    {{kRegions, kSkovos, "Temis"}, "temis"},
    {{kRegions, kSkovos, "Saltwind"}, "saltwind"},
    {{kRegions, kSkovos, "Celestia"}, "celestia"},
    {{kRegions, kSkovos, "Skartara"}, "skartara"},
    {{kRegions, kSkovos, "Atanos"}, "atanos"},
};

/// The things words name. 3 is a thing, 2 a part of a building or of the ground, 1 what something is made of
/// or a part of a thing. The strongest word of a name wins, among equals the last.
constexpr KindRow kKinds[] = {
    // Furniture.
    {{kObjects, "Furniture", "Tables and desks"}, 3, "lecturn table tables desk desks counter lectern tabletop "
     "tablebase podium workbench workstation pulpit bookstand easel"},
    {{kObjects, "Furniture", "Chairs and benches"}, 3, "couch sofa shair chair chairs bench benches stool stools "
     "throne thrones pew pews seat seats pouf"},
    {{kObjects, "Furniture", "Beds and pillows"}, 3, "bed beds bedroll bedding pillow pillows mattress cot blanket "
     "blankets bunk hammock cushion cushions quilt cradle crib"},
    {{kObjects, "Furniture", "Shelves and racks"}, 3, "shelf shelves bookshelf bookshelves bookcase rack racks "
     "shelve scrollshelf cooler itemracks hanger"},
    {{kObjects, "Furniture", "Cabinets and wardrobes"}, 3, "closet drobe display_case displaycase cabinet cabinets "
     "cabinetry wardrobe wardrobes dresser drawer drawers cupboard armoire buffet nightstand credenza furniture "
     "furnitures furnishing screens divider dividers mirror mirrors cabinetdoors bedroom easle clock pantry"},
    {{kObjects, "Furniture", "Rugs and curtains"}, 3, "rug rugs carpet carpets curtain curtains drape drapes "
     "drapery draperies tapestry tapestries mat blinds"},
    // Containers.
    {{kObjects, "Containers", "Barrels"}, 3, "barreltop barrel barrels keg kegs cask casks barreltall barrelsplit "
     "barrelbroken barrellid barrelplank barrelhalf"},
    {{kObjects, "Containers", "Crates and boxes"}, 3, "crate crates box boxes vendorbox cratebroken hawebox casket "
     "coffer lootbox jewelrybox parcel package cargo container containers"},
    {{kObjects, "Containers", "Chests"}, 3, "chest chests treasurechest stash cache lockbox storagechest metalchest "
     "woodchest"},
    {{kObjects, "Containers", "Jars, pots and urns"}, 3, "glass_jar jar jars pot pots urn urns vase vases ceramic "
     "ceramics pottery amphora ceramiccontainer ceramiccontainerbroken brasscontainer planter planters flowerpot "
     "cachepot urnlid largepot crypturns canister canisters pitcher pitchers jug jugs carafe"},
    {{kObjects, "Containers", "Baskets, bags and sacks"}, 3, "basket baskets bag bags sack sacks satchel backpack "
     "backpacks pouch burlap sandbag sandbags pack bodybag knapsack luggage"},
    {{kObjects, "Containers", "Buckets and tubs"}, 3, "bucket buckets tub tubs trough troughs basin basins vats "
     "washtub"},
    // Kitchen and food.
    {{kObjects, "Kitchen and food", "Food"}, 3, "cabage candy food foods bread loaf cheese fruit fruits vegetable "
     "vegetables apple apples apricot banana bananas orange pumpkin pumpkins corn onion onions carrot carrots "
     "potato potatoes garlic cabbage melon melons grape grapes pepper peppers meat meats ham sausage sausages steak "
     "honey honeycomb pie cake cupcake cookie treats spice spices mango date dates fig lollipop berries berry "
     "turnip beet radish artichoke lettuce tomato pomegranate pear lemon lime rice dough egg_basket roast bacon"},
    {{kObjects, "Kitchen and food", "Dishes and cutlery"}, 3, "bowl bowls cup cups cupmetal dish dishes mug mugs "
     "goblet goblets chalice tankard glasses fork forks spoon spoons ladle ladles pan pans tray trays platter "
     "platters utensil utensils cutlery diningkit teapot teapots tea kettle kettles saucer diningset silverware "
     "wineglass kitchentool kitchen_tool kitchen_wood kitchenwood whisk"},
    {{kObjects, "Kitchen and food", "Bottles"}, 3, "bottle bottles flask flasks vial vials decanter wine potion "
     "potions elixir jarbottle"},
    {{kObjects, "Kitchen and food", "Cauldrons and stoves"}, 3, "cauldron cauldrons stove stoves oven ovens "
     "kitchen_pot kitchenpot spit skillet grill smoker"},
    // Books and writing.
    {{kObjects, "Books and writing", "Books"}, 3, "bookset donanbook book books tome tomes lorebook openbook "
     "journal bible grimoire bookpile booklet"},
    {{kObjects, "Books and writing", "Scrolls and papers"}, 3, "donanscroll report scroll scrolls scrollsrolled "
     "scrollholder scrollrack paper papers letter letters map maps parchment note notes page pages receipt receipts "
     "contract document documents postcard drawing sketch sketches script poster ledger notice"},
    {{kObjects, "Books and writing", "Writing tools"}, 3, "chalk chalk_drawings donanpen quills ink inkwell "
     "caligraphy calligraphy pen scribe bookscribe scribedesk brushes abacus stationery"},
    {{kObjects, "Books and writing", "Paintings and signs"}, 3, "icon icons signpost painting paintings canvas "
     "plaque plaques zakarumsign signage zakarumsigns noticeboard billboard mailbox"},
    // Light and fire.
    {{kObjects, "Lights and fires", "Candles"}, 3, "candlabra candlepile candlee candlec candlef candle candles "
     "candelabra candleabra candelabras candleabras candleholder candlestick candled wax meltedwax votive votives "
     "votiveholders chandelier chandeliers votiveholder"},
    {{kObjects, "Lights and fires", "Torches and sconces"}, 3, "tourch torch torches sconce sconces torchholder"},
    {{kObjects, "Lights and fires", "Lamps and lanterns"}, 3, "lighting lantern lanterns lamp lamps lamppost "
     "lightpost lightsource lamplight streetlamp"},
    {{kObjects, "Lights and fires", "Lamps and lanterns"}, 1.6, "light lights"},
    {{kObjects, "Lights and fires", "Braziers"}, 3, "brazier braziers firebowl incense censer firepot thurible"},
    {{kObjects, "Lights and fires", "Campfires and pyres"}, 3, "campfire campfires firepit pyre pyres bonfire "
     "hearth fireplace coals coal ember embers ashes charcoal firewood"},
    {{kObjects, "Lights and fires", "Campfires and pyres"}, 1.8, "fire fires ash burning"},
    // Arms.
    {{kObjects, "Weapons and armor", "Weapons"}, 3, "shotel weapon weapons sword swords knife_blade axe axes mace "
     "maces spear spears bow bows crossbow crossbows arrow arrows dagger daggers halberd halberds polearm polearms "
     "lance lances javelin javelins quiver quivers staff staves whip club flail trident tridents glaive glaives "
     "pike pikes bolt bolts greatsword blade blades hilt dart warhammer morningstar pistol"},
    {{kObjects, "Weapons and armor", "Armor and shields"}, 3, "belt armor armour armors shield shields helmet "
     "helmets helm helms gauntlet gauntlets breastplate boot boots glove gloves armorpieces armorpiece roundshield "
     "mask masks pauldron greaves hat hats hood robe robes clothing clothes cloak chestplate shoe shoes sandal "
     "sandals mannequin uniform gear costume crown outfit"},
    {{kObjects, "Weapons and armor", "Weapon and armor racks"}, 3.5, "armory weaponrack weaponracks armorrack "
     "armorracks armorstand weaponstand weapon_rack armor_rack weapon_racks armor_racks weapon_stand armor_stand "
     "itemracks_armorrack itemracks_weaponrack weapons_rack"},
    {{kObjects, "Weapons and armor", "Training grounds"}, 3, "dummy dummies quintain target targets targetarrow "
     "trainingdummy practice"},
    {{kObjects, "Weapons and armor", "Siege weapons"}, 3, "ballista ballistas catapult catapults cannon cannons "
     "cannonball cannonballs trebuchet ram siege ballistadestroyed onager batteringram siegetower siege_tower"},
    // Tools and trades.
    {{kObjects, "Tools and trades", "Tools"}, 3, "crutch waterwheel caliper mallet pully tattootool knife knives "
     "tool tools hammer hammers shovel shovels saw saws rake rakes pitchfork pitchforks hoe chisel chisels broom "
     "brooms pickaxe pickaxes pick picks tongs pliers toolset toolbox pulley pulleys hoist hoists crank cranks "
     "clamp crane cranes grindstone cog cogs sickle scythe wrench nail nails file plow plough millstone grinder "
     "scale scales machine machinery gears lathe awl screw bellow spade crowbar"},
    {{kObjects, "Tools and trades", "Smithing"}, 3, "anvil anvils forge forges furnace furnaces bellows smelter "
     "smelting ingot ingots kiln crucible quench"},
    {{kObjects, "Tools and trades", "Mining"}, 3, "minecart minecarts ore ores oremound miner mineral minerals "
     "sluice miningsalt minesalt minevolcano harvestnode vein drill"},
    {{kObjects, "Tools and trades", "Fishing"}, 3, "fishing_trap netting nettings net nets fishnet fishingnet buoy "
     "buoys fishingrod harpoon harpoons oar oars paddle fishing_kit fish_rack fishing_rod fishing_container "
     "fishing_basket fishhook fishrack lobstertrap"},
    {{kObjects, "Tools and trades", "Farming"}, 3, "plowed plowed_field hay haybale haystack haystacks beehive "
     "beehives wheat straw crop crops scarecrow stable stables hayrack birdhouse coop henhouse apiary pigsty manger "
     "bale bales horseshoe saddle saddles yoke"},
    {{kObjects, "Tools and trades", "Lumber and firewood"}, 3, "billet lumber woodlog woodlogs woodpile offcut "
     "offcuts sawmill sawhorse woodlogpile timber woodcutter woodstack sawdust"},
    {{kObjects, "Tools and trades", "Alchemy and science"}, 3, "lens magnifying magnifiying mortar pestle science "
     "beaker retort distiller alembic telescope astrolabe orrery sextant armillary microscope anatomy lab "
     "laboratory apothecary globe specimen"},
    {{kObjects, "Tools and trades", "Cloth and leather work"}, 3, "loom looms spindle yarn thread spool dye tailor "
     "sewing jute skins"},
    {{kObjects, "Tools and trades", "Market stalls"}, 3, "stall stalls kiosk vendorplatform awning awnings shop "
     "bazaar vendorstand booth"},
    {{kObjects, "Tools and trades", "Games, toys and music"}, 3, "cards chess dice game games gamblekit gamble doll "
     "dolls toy toys teddy drum drums lute flute harp horn_instrument gong bell bells chime chimes windchime "
     "windchimes bellchime cowbell instrument lyre puppet tambourine guitar violin hornpipe hookah tarot"},
    // Worship.
    {{kObjects, "Statues and worship", "Statues"}, 3.3, "giant_set statue statues sphinx bust busts sculpture "
     "sculptures gargoyle gargoyles bigstatue bigstatuepart giantstatue statuehead colossus figurine figurines "
     "monument monuments memorial mannequinstatue statuette colossi"},
    {{kObjects, "Statues and worship", "Altars"}, 3, "altar altars stonealtar offeringtable sacrificialaltar"},
    {{kObjects, "Statues and worship", "Shrines"}, 3, "shrine shrines reliquary reliquaries relqiaries lostcache "
     "lost_cache triptych triptychs prayer prayerflag font fonts prayerwheel offering offerings reliquiary relic "
     "relics artifact artifacts holyrelic idol idols tabernacle pilgrimage totemic heirloom"},
    {{kObjects, "Statues and worship", "Obelisks, totems and standing stones"}, 3, "pentagram obelisk obelisks "
     "totem totems monolith monoliths menhir bloodstone standingstone standing_stone standing_stones runestone "
     "runestones wardstone wardstones pylon pylons cairn cairns stela stele stelae stupa stupas stickpylon "
     "demonictotems elementaltotem druidstone druid_stone spirit_stone keystone pillar_totem tablet tablets rune "
     "runes runic sigil sigils glyph glyphs pictograph tabletstone markerstone megalith"},
    {{kObjects, "Statues and worship", "Banners and flags"}, 3, "banner banners flag flags pennant pennants "
     "fleshbanner virtuebanner bunting garland garlands prayer_flag streamer"},
    {{kObjects, "Statues and worship", "Effigies and charms"}, 3, "effigy effigies charm charms fetish wicker "
     "strawman talisman dreamcatcher wreath"},
    // The dead.
    {{kObjects, "Bodies and graves", "Corpses"}, 3, "petrified petrified_bandit corpse corpses bodies cadaver "
     "cadavers dead_body deadbody villager victim victims humandebris impaledhuman crucified hanged charredbodies "
     "bodypile people peeps prisoner prisoners mummy mummies wrappedbody remains victimset carcass carcasses "
     "saltpeople deadvampire impaled skinned flayed frozenpeople hostage hangedman deadman wrapped_body "
     "frozen_people deadpeople"},
    {{kObjects, "Bodies and graves", "Bones and skulls"}, 3, "poses_armor skeleton_armor bone bones skull skulls "
     "skeleton skeletons ribcage ribcages rib ribs spine spines vertebra vertebrae femur mandible jaw jaws jawbone "
     "scapula boneyard skullbags skullpile longbone bonepile boneclutter tusk tusks antler antlers horn horns "
     "goatskull teeth tooth pelvis hips tibia ribbone bonemass clavicle whalebone necrobones sternum skulldisplay "
     "bonegroup ratskull animalskull deerskull fossil fossils skullrack"},
    {{kObjects, "Bodies and graves", "Gore and body parts"}, 3, "shed_skin gore gorepile guts gib gibs blood_pool "
     "bodyparts bodypart intestine intestines entrails organs heart hearts severed severedhead severedhand brain "
     "brains innards eyeball eyeballs viscera torso torsos"},
    {{kObjects, "Bodies and graves", "Coffins and sarcophagi"}, 3, "sarc coffin coffins sarcophagus sarcophagi "
     "sarcophage woodencoffin stonecoffin vampirecoffin coffinlid coffintop woodencoffintop bier crypturn"},
    {{kObjects, "Bodies and graves", "Gravestones"}, 3, "grave graves gravestone gravestones headstone headstones "
     "tombstone tombstones gravewood gravemarker cenotaph cemetery graveyard burial tombmarker"},
    // Monsters' work.
    {{kObjects, "Monster growths", "Webs and cocoons"}, 3, "web webs webbing webbings cobweb cobwebs cocoon cocoons "
     "fleshwebbing spiderweb silk fleshweb"},
    {{kObjects, "Monster growths", "Eggs and nests"}, 3, "egg eggs nest nests hive hives eggsac eggsacs "
     "flyeggsclump anthill anthills mudnest larva larvae spawn_pod burrow eggclump maggots hatchery"},
    {{kObjects, "Monster growths", "Flesh and growths"}, 3, "lipoma carrier bristles follicle goo flesh growth "
     "growths boil boils tumor tumors membrane membranes meatwall goop slime ichor pod pods demonpod sinew sinews "
     "alveoli mass corruption cyst cysts pustule tissue placenta blister ooze bile spitter fungal_growth flesh_wall "
     "rotgrowth soddengrowth malignant malignantheart infectedboil bubble bubbles sludge ferrofluid gross spores "
     "sac sacs sinewy hatespire corruptedroot drips soddenhair hair barnacle_ball"},
    {{kObjects, "Monster growths", "Tendrils and tubes"}, 3, "tendril tendrils tentacle tentacles tube tubes tubers "
     "tendrilcore hatred_vein veins"},
    {{kNature, "Animals", "Insects and vermin"}, 2.9, "maggot leech rat rats beetle beetles centipede centipedes "
     "millipede bug bugs worm worms grub grubs insect insects fly flies firefly beetlewing beetlebody beetlehead "
     "centipedebody scorpion ant ants wasp wasps butterfly snail wurm frog frogs"},
    {{kNature, "Animals", "Fish and shellfish"}, 2.9, "fish fishes tuna salmon trout cod herring eel plaice shrimp "
     "crab lobster mussels mussel clam clams oyster squid octopus starfish jellyfish urchin urchins dolphin shark "
     "stingray swordfish seahorse whale whales kraken"},
    {{kNature, "Animals", "Livestock and wild animals"}, 2.9, "rhino panther bird birds crow raven chicken chickens "
     "cow cows pig pigs goat goats sheep horse horses deer stag dog dogs cat cats wolf wolves bear bears rabbit "
     "rabbits animal animals ox camel elephant seagull turtle turtles dove duck owl bat bats lizard lion lions "
     "eagle creature creatures hoofs hoof"},
    // Traps and prisons.
    {{kObjects, "Traps and prisons", "Cages"}, 3, "cageof grabber cage cages gibbet gibbets birdcage enclosure "
     "stocks stockade hangingcage"},
    {{kObjects, "Traps and prisons", "Traps and spikes"}, 3, "caltrop trap traps spike spikes snare mine_trap "
     "spiketrap beartrap reaper stakes stake"},
    {{kObjects, "Traps and prisons", "Torture and execution"}, 3, "hangman torture guillotine gallows gallow "
     "pillory shackle shackles manacle manacles ironmaiden crucifix crucifixes crucifixion noose stretcher "
     "executioner interactives_rack impaler"},
    // Vehicles.
    {{kObjects, "Carts and boats", "Carts and wagons"}, 3, "palequin cart carts wagon wagons wheelbarrow "
     "wheelbarrows barrow barrows carriage carriages chariot chariots sledge sledges sled sleds wagonwheel "
     "wagonbody wagonroof vendorwagon vendorwagonroof vendorwagonbase caravan wheel wheels sleigh handcart "
     "palanquin litter"},
    {{kObjects, "Carts and boats", "Boats and ships"}, 3, "rowboat rowboats canoe canoes raft rafts shipwreck "
     "galley wreck sail sails mast masts rudder anchors rigging hull bow_ship figurehead gangplank helmwheel "
     "shipyard prow keel boatwreck crows_nest"},
    // Ropes and cloth.
    {{kObjects, "Ropes, chains and cloth", "Ropes"}, 2.8, "cable cables strap rope ropes knot knots cord cords "
     "twine string strings tether lashing lashings rope_coil persistentrope"},
    {{kObjects, "Ropes, chains and cloth", "Chains and hooks"}, 2.8, "chainlinks chain chains hook hooks chainlink "
     "meathook"},
    {{kObjects, "Ropes, chains and cloth", "Cloth and tarps"}, 2.8, "clothroll cloth cloths clothe tarp tarps sheet "
     "sheets rag rags bandage bandages linen linens laundry cloth_pile towel wrap"},
    // Things one uses.
    {{kObjects, "Switches and portals", "Switches and levers"}, 3, "pedastal switch switches lever levers "
     "pressureplate pressure_plate button buttons valve valves winch winches receptacle receptacles keyhole "
     "pedestal pedestals carryable carriable mechanism plinth chargeable socket lock locks key keys crystal_switch "
     "altar_switch interactible dial"},
    {{kObjects, "Switches and portals", "Portals and waypoints"}, 3, "portal portals waypoint waypoints teleporter "
     "teleporters gateway townportal waygate waypoint3 abyssportal"},
    {{kObjects, "Switches and portals", "Climbing points and ziplines"}, 3, "traversal zipline ziplines "
     "handoverhand hand_over"},
    {{kObjects, "Switches and portals", "Capture points and event objects"}, 3, "capturepoint capture_point beacon "
     "beacons objective well_of_hatred wellofhatred mirrorgizmo realmwalker"},
    // Treasure and small things.
    {{kObjects, "Treasure and trinkets", "Treasure"}, 3, "treasure treasures treasurepile gold_pile coin coins "
     "goldpile gem gems gemstone jewel jewels jewelry jewellery necklace necklaces amulet amulets medallion "
     "medallions pendant pendants trinket trinkets bracelet pearl pearls loot goldbar crown_jewels brooch locket"},
    {{kObjects, "Treasure and trinkets", "Rubbish and clutter"}, 2.4, "trash junk junkpile garbage clutter scrap "
     "scraps refuse bric belongings misc"},
    // Plants.
    {{kNature, "Plants", "Trees"}, 3, "foregroundtree treeof tree trees ash_tree canopy canopies treetrunk "
     "giant_tree sapling saplings treetop"},
    {{kNature, "Plants", "Trees"}, 2.85, "pine pines oak oaks birch birches beech beeches cypress cedar cedars "
     "juniper junipers palm palms willow poplar rowan spruce fir mangrove acacia baobab saxaul yew elm maple bamboo "
     "olive banyan ceiba kapok"},
    {{kNature, "Plants", "Dead wood, logs and branches"}, 2.9, "log logs stump stumps branch branches driftwood "
     "stick sticks twig twigs fallenpinelogs deadwood brushwood trunk trunks bloodywood bark brush"},
    {{kNature, "Plants", "Roots"}, 2.9, "root roots smallbranches giantroot rootwall"},
    {{kNature, "Plants", "Bushes and undergrowth"}, 3, "bush bushes shrub shrubs bracken fern ferns bramble "
     "brambles thorn thorns thicket hedge hedges undergrowth scrub scrubs sagebrush foliage_clump tumbleweed "
     "underbrush gorse heather sage agave aloe cactus cacti overgrowth"},
    {{kNature, "Plants", "Grass and reeds"}, 2.9, "grass grasses reed reeds weed weeds tuft tufts cattail cattails "
     "moss_grass sedge savanna_grass tundra_grass"},
    {{kNature, "Plants", "Flowers and herbs"}, 3, "flower flowers blossom blossoms bloom blooms falobloom "
     "faloblooms rose roses lily lilies petal petals lotus poppy lavender wisteria herb herbs navelwort dreamplant "
     "snapdragon tulip orchid daisy sunflower thistle"},
    {{kNature, "Plants", "Vines and ivy"}, 2.9, "vine vines ivy creeper demonvine creepers liana lianas"},
    {{kNature, "Plants", "Moss"}, 2.2, "mosspiles moss lichen mosshanging algae"},
    {{kNature, "Plants", "Mushrooms"}, 3, "mushroom mushrooms fungus fungi toadstool mushroomcap shroom shrooms "
     "cordyceps fairyinkcap"},
    {{kNature, "Plants", "Leaves and other plants"}, 2.5, "monstera leave elephantear catpalm plant plants leaf "
     "leaves sprout sprouts succulent stalk stalks bulb bulbs seed seeds"},
    {{kNature, "Plants", "Coral and sea plants"}, 2.9, "coral corals seaweed seaweeds kelp anemone barnacle "
     "barnacles sponge seafan shell shells seashell seashells clamshell"},
    // Rocks and ground.
    {{kNature, "Rocks and ground", "Rocks"}, 2.4, "rockslide rock rocks boulder boulders stones loosestone "
     "loose_stone rockwall rockface rockformation scree pebble pebbles lavarock cobbles smrock outcrop geoderock "
     "rockpile stonepile rock_pile stone_pile rockblocker slate_rock"},
    {{kNature, "Rocks and ground", "Cliffs"}, 2.6, "cliff cliffs cliffedge ledge ledges canyon_wall cliffwall crag "
     "ridge escarpment canyon_edge mountain mountains hill hills"},
    {{kNature, "Rocks and ground", "Stalagmites"}, 3, "stalagtite stalagtites stalagmite stalagmites stalactite "
     "stalactites stalagmites_mounds flowstone"},
    {{kNature, "Rocks and ground", "Crystals"}, 3, "soulstone soulstones crystal crystals geode geodes "
     "crystalformation geodecrystal worldstone crystal_shard amethyst quartz obsidian_shard saltcrystal"},
    {{kNature, "Rocks and ground", "Ice and snow"}, 2.3, "ice_shard ice_shards icicle icicles icechunks snowdrift "
     "snowbank avalanche snowavalanche snowpile iceberg glacier ice_sheet iceblock snow_drift snow_pile ice_chunk "
     "ice_wall ice_pillar ice"},
    {{kNature, "Rocks and ground", "Earth, mud and sand"}, 2.3, "peat tracks mud mudpile mudpiles dirt dirtpile "
     "dirtpiles sandpiles soil mound mounds sandpile dune dunes sand_pile dirt_pile dirt_mound mud_pile sand_drift "
     "drift gravel footprint footprints crater hole holes pit pits burrowhole clay_pile salt_pile saltpile terrain "
     "ground earth crack cracks fissure trench erosion ditch divots dirtmound sanddrift"},
    {{kNature, "Rocks and ground", "Water and lava"}, 2.6, "long_flow waterfall waterfalls water pond puddle "
     "puddles wavelet lava magma lavaflow lava_flow pool pools icefall waterplane oil cascade stream geyser vent "
     "vents"},
    {{kNature, "Rocks and ground", "Sky and backdrops"}, 2.6, "cloud clouds fog sky skybox stars backdrop "
     "background smoke mist horizon eclipse"},
    // Buildings.
    {{kBuildings, "Walls", ""}, 2, "wall walls wallcap brickwall stuccowall walltop wallsegment wallslab wallseg "
     "wallkit wallkitthin wallbase wallblend stonewall underwall crackedwall basicpiece waller wallpiece facade "
     "facades fascia rampart ramparts battlement battlements parapet parapets crenellation merlon walltrim "
     "palisadewall siding gable gables firstwall 2mwall seg segment infill plaster stucco wallchunk"},
    {{kBuildings, "Floors and paving", ""}, 2, "slated floor floors floorboard floorboards tile tiles tiling cobble "
     "cobblestone cobblestones paver pavers paving pavement road roads path pathway walkway walkways woodfloor "
     "floortile grate grates grating drain drains manhole flooring sidewalk decking plaza floor_grate catwalk "
     "catwalks street mosaic deck"},
    {{kBuildings, "Roofs and ceilings", ""}, 2.2, "roof roofs rooftop rooftops rooftile rooftilepoor rooftiles "
     "shingle shingles thatch dome domes ceiling ceilings ceilingwdg cupola eave eaves overhang ridgecap steeple "
     "spire spires chimney chimneys skylight rafter rafters"},
    {{kBuildings, "Pillars and columns", ""}, 2.2, "piilar expillar illar pillar pillars column columns pilaster "
     "pilasters post posts squarpillar squarepillars pillarbase pillartop pillardeco colonnade capital capitals "
     "pole poles halfpillar buttress buttresses pier piers"},
    {{kBuildings, "Stairs, ladders and platforms", ""}, 2.3, "stair stairs staircase staircases stairway stairways "
     "step steps ladder ladders ramp ramps platform platforms platfrom stairsclean bigstairs dais stage stages lift "
     "elevator scaffold landing terrace balcony balconies mezzanine bleacher"},
    {{kBuildings, "Doors and gates", ""}, 2.85, "door doors gate gates doorway doorways doorframe doorframes "
     "portcullis entrance entrances enterance entryway gatehouse porticulis hatch hatches trapdoor blockerdoor "
     "doorblocker cellardoor doorsmall entry doorhandle rivergate shutter_door archdoor vaultdoor threshold "
     "secretdoor hinge hinges manhole_cover"},
    {{kBuildings, "Windows", ""}, 2.7, "window windows shutter shutters stainedglass windowframe windowsill lattice "
     "lattices windowpane glasspane"},
    {{kBuildings, "Arches and vaults", ""}, 2.3, "arch arches archway archways ogee gothic_arch vaulting alcove "
     "alcoves niche niches lintel lintels cloister apse"},
    {{kBuildings, "Beams, planks and boards", ""}, 2.1, "beam beams plank planks board boards woodboard woodboards "
     "strut struts brace braces joist joists woodbeam bracket brackets woodbracket support supports woodsupport "
     "crossbeam frame frames framing girder prop_beam woodenbeam truss post_beam rod rods bar bars pipe pipes"},
    {{kBuildings, "Trims, reliefs and ornaments", ""}, 2.3, "trim trims cornice cornices moulding molding moldings "
     "deco decos decor decoration decorations ornament ornaments ornmament frieze fresco goldtrim metaltrim "
     "floortrim trimdeco trimtop trimb pediment pediments medalion lettering engraving finial finials emblem "
     "insignia connector connectortrim carving carvings symbol symbols endcap topper toppers corbel edging inlay "
     "inset rosette metal_plate ornament_plate deco_plate quoin decotrim panel panels accent accents filigree"},
    {{kBuildings, "Fences and railings", ""}, 2.5, "fence fences ironfence railing railings rail rails banister "
     "banisters bannister bannisters balluster baluster balusters balustrade fencing guardrail handrail picket "
     "stairrail"},
    {{kBuildings, "Barricades and scaffolding", ""}, 3.3, "barricade barricades rubblebarricade brokenbarricade "
     "palisade palisades scaffolding scaffoldings scaffolds blockade roadblock stakes_wall barrier barriers"},
    {{kBuildings, "Barricades and scaffolding", ""}, 2.6, "woodstructure blocker blockers"},
    {{kBuildings, "Houses, huts and tents", ""}, 3, "tent tents yurt yurts"},
    {{kBuildings, "Houses, huts and tents", ""}, 2, "house houses hut huts home cabin cottage building_stack shack "
     "shacks lean_to teepee hovel barn barns inn tavern lodge shed sheds outhouse granary dwelling longhouse "
     "cluster_house poorcluster windmill mill watermill manor barracks pavilion gazebo lodging hideout stablehouse"},
    {{kBuildings, "Towers and strongholds", ""}, 2, "minaret minarets temple keep"},
    {{kBuildings, "Towers and strongholds", ""}, 2, "tower towers turret turrets watchtower lookout castle church "
     "chapel mausoleum mausoleums lighthouse bastion citadel belltower guardtower sepulcher siegewall"},
    {{kBuildings, "Bridges and docks", ""}, 2.6, "bridge bridges dock docks jetty drawbridge bridgedestruction "
     "wharf harbor harbour ropebridge boardwalk quay"},
    {{kBuildings, "Bridges and docks", ""}, 3, "rope_bridge hanging_bridge"},
    {{kBuildings, "Wells and fountains", ""}, 2.8, "well wells fountain fountains cistern aqueduct wellbase "
     "birdbath bath baths"},
    {{kBuildings, "Rubble and debris", ""}, 2.2, "rubble debris debri wreckage collapse shrapnel destruction"},
    {{kBuildings, "Bricks and building stone", ""}, 1.4, "brick bricks innerbricks stone slab slabs block blocks "
     "cube"},
    // Trades: they name the workshop a thing is from, the thing itself counts first.
    {{kObjects, "Tools and trades", "Smithing"}, 1.9, "blacksmith blacksmithing blacksmiths smithing smith smithy"},
    {{kObjects, "Tools and trades", "Mining"}, 1.9, "mining mine"},
    {{kObjects, "Tools and trades", "Fishing"}, 1.9, "fishing fisherman"},
    {{kObjects, "Tools and trades", "Farming"}, 1.9, "farming farm ranch"},
    {{kObjects, "Tools and trades", "Alchemy and science"}, 1.9, "alchemy alchemist alchemists occultist "
     "potionvendor healer witch"},
    {{kObjects, "Tools and trades", "Cloth and leather work"}, 1.9, "tanner tannery"},
    {{kObjects, "Tools and trades", "Market stalls"}, 1.9, "market vendor vendors merchant merchants silversmith "
     "jeweler gambler butcher brewer brewery trade"},
    {{kObjects, "Kitchen and food", "Dishes and cutlery"}, 1.9, "kitchen"},
    // Weak words: they count when there is nothing better.
    {{kNature, "Plants", "Leaves and other plants"}, 1.3, "foliage leafy"},
    {{kNature, "Rocks and ground", "Earth, mud and sand"}, 1.2, "sand dust salt clay decal"},
    {{kNature, "Rocks and ground", "Ice and snow"}, 1.2, "snow"},
    {{kObjects, "Containers", "Jars, pots and urns"}, 1.8, "lid lids"},
    {{kBuildings, "Trims, reliefs and ornaments", ""}, 3.2, "relief reliefs mural murals bas"},
    {{kObjects, "Statues and worship", "Statues"}, 1.6, "baal mephisto inarius lilith baalset"},
    {{kObjects, "Tools and trades", "Cloth and leather work"}, 2.7, "leather wool fabric fabrics textile textiles"},
    {{kBuildings, "Stairs, ladders and platforms", ""}, 2.6, "amphitheater"},
    {{kObjects, "Tools and trades", "Cloth and leather work"}, 2.95, "hide hides fur furs pelt pelts"},
    {{kObjects, "Carts and boats", "Boats and ships"}, 2.85, "boat boats ship ships"},
    {{kObjects, "Carts and boats", "Boats and ships"}, 2.95, "anchor bowsprit"},
    {{kObjects, "Monster growths", "Flesh and growths"}, 2.3, "husk husks fat"},
    {{kObjects, "Bodies and graves", "Gore and body parts"}, 2.6, "limb limbs"},
    {{kObjects, "Tools and trades", "Market stalls"}, 3, "goods"},
    {{kNature, "Animals", "Fish and shellfish"}, 3, "pikefish"},
    {{kObjects, "Statues and worship", "Altars"}, 3, "altartree"},
    {{kBuildings, "Floors and paving", ""}, 3.1, "herringbone"},
    {{kNature, "Plants", "Roots"}, 2, "gnarled"},
    {{kObjects, "Books and writing", "Paintings and signs"}, 3.1, "sign signs"},
    {{kObjects, "Bodies and graves", "Corpses"}, 2.9, "body"},
    {{kObjects, "Bodies and graves", "Corpses"}, 2, "sacrifice"},
    {{kObjects, "Tools and trades", "Alchemy and science"}, 3.2, "gyroscope"},
    {{kObjects, "Kitchen and food", "Food"}, 2.9, "gourd gourds"},
    {{kBuildings, "Trims, reliefs and ornaments", ""}, 2, "plate plates"},
    {{kObjects, "Lights and fires", "Campfires and pyres"}, 2.3, "cooking"},
    {{kObjects, "Containers", "Crates and boxes"}, 2, "supplies"},
    {{kObjects, "Statues and worship", "Statues"}, 2, "posed"},
    {{kObjects, "Statues and worship", "Effigies and charms"}, 2, "trophy trophies"},
    {{kObjects, "Statues and worship", "Banners and flags"}, 2, "ribbon ribbons"},
    {{kObjects, "Tools and trades", "Tools"}, 2, "battery charger harvester station"},
    {{kObjects, "Furniture", "Cabinets and wardrobes"}, 1.8, "screen"},
    {{kNature, "Rocks and ground", "Water and lava"}, 1.3, "flow"},
    {{kNature, "Plants", "Coral and sea plants"}, 1.3, "fan ruffle"},
    {{kObjects, "Monster growths", "Flesh and growths"}, 2.3, "blob blobs"},
    {{kBuildings, "Bases, edges and other parts", ""}, 1.1, "sphere cone cylinder"},
    {{kObjects, "Treasure and trinkets", "Rubbish and clutter"}, 1.1, "destructibles pile clicky clickies"},
    {{kBuildings, "Rubble and debris", ""}, 1.9, "splinter splinters"},
    {{kBuildings, "Rubble and debris", ""}, 1.35, "ruin ruins shard shards"},
    {{kBuildings, "Bases, edges and other parts", ""}, 1.3, "base bases edge edges foundation foundations corner "
     "structure structures section circle cap caps partition quarter end lower upper center modules addon addons"},
    {{kObjects, "Bodies and graves", "Gore and body parts"}, 1.8, "skin rot decay"},
    {{kObjects, "Treasure and trinkets", "Treasure"}, 1.7, "ring rings feather"},
    {{kNature, "Rocks and ground", "Rocks"}, 1, "canyon tuff cave cavern volcanic volcano flat formation"},
    {{kObjects, "Bodies and graves", "Gore and body parts"}, 1.5, "hip wing wings chin leg legs arm arms hand hands "
     "foot feet head heads finger fingers eye eyes ear tongue bloody blood tail"},
    {{kObjects, "Tools and trades", "Metal, wood and glass pieces"}, 1.2, "metal wood wooden iron brass bronze "
     "copper steel silver gold glass"},
    {{kObjects, "Weapons and armor", "Armor and shields"}, 1.5, "militant soldier knight"},
    {{kObjects, "Bodies and graves", "Coffins and sarcophagi"}, 1.5, "tomb crypt"},
    {{kObjects, "Traps and prisons", "Cages"}, 1.5, "jail prison cell"},
    {{kObjects, "Weapons and armor", "Weapons"}, 1.5, "handle"},
    {{kObjects, "Furniture", "Shelves and racks"}, 1.6, "holder holders stand stands"},
};

constexpr RoleRow kRoles[] = {
    // Words that tell nothing.
    {Word::kNoise, "set prop props building buildings foliage hu human kit kits sets dyn any the of and a an env "
     "ext generic global mod modular client clone collections vista master doodad doodads thematic common static "
     "poi flex int qst lte igc csd cmp wrld twn items flippy pvp jhollar nscott ideation ctr con conv ccv tt ns ew "
     "ne nw se sw nsew nse nsw new sew cn tr"},
    // The state of a thing: another look of it, not another row.
    {Word::kState, "staticmesh client attach vat mb remesh stage p01 p02 non houopt testa testb dyn static "
     "destroyed destroy dest dmg dmged damage damaged broken brkn brk smashed shattered cracked chunk chunks piece "
     "pieces part parts frag fragment fragments snow snowy snowthick snowthin snowcovered thicksnow frosty frost "
     "sandy sand sanddust dusty dust mossy moss muddy mud ashy salt salty sunken overgrown burnt burned charred wet "
     "dry dirty clean bloody thick lit unlit on off open opened closed left right l r alt alternate optimized "
     "lowres nofade nonfade fade nocollision lod buoyant triggerchest trigger look lookb looka prefab fused ap sp "
     "pf anim anims animated vertanim idle cutscene cinematic cine temp tmp old new wip final ver version v var "
     "variant variants variation random rnd rand legacy destroyable destructible breakable arrangement arrangment "
     "multistage stages spawned dissolve fastdissolve vtex terrainshader lowerkit upperkit noshadow night day "
     "deform deformed flip flipped mirrored rotated slow fast optimised mapping unique hot s02 s03 s04 s05 s06 s07 "
     "s08 s09 s10 s11 s12 s14 s15 s16 x1 x2 prologue epilogue clickable clicky clickies tier hero heroes loot "
     "allfalling falling"},
    // States that belong to the thing before one of the next: `snow pile`, `lava flow`.
    {Word::kSurface, "snow sand mud moss salt dust blood bloody dry light"},
    {Word::kPile, "pile piles drift drifts mound mounds heap flow fall rock rocks hanging patch clump crystal "
     "people bank wall cave grass pool"},
    {Word::kSize, "small sml sm sma smal medium med md mid large lrg lg big huge giant xgiant xl xs tiny short tall "
     "long wide narrow thin low high little xlarge massive mini extra"},
    // With the sizes, what goes behind the thing in a title: `Wall, broken`.
    {Word::kAdjective, "broken destroyed damaged round square straight curved flat hanging open closed leaning "
     "standing empty full rolled stacked simple fancy burnt burned sunken overgrown angled corner single double "
     "half inner outer top bottom tilted folded static frozen"},
    // What covers the thing when it stands behind it: `barrel lava`, `shovel ichor`.
    {Word::kCover, "mirror coral lava hatred ichor snow sand moss mud salt ice blood corrupted corruption lightning "
     "poison shadow seaweed barnacles water algae fungus fungi fire ash ivy frost cold light salty flooded sunken "
     "netting snowy mossy"},
};

/// How a word is written in a title; an empty one is left out.
constexpr std::array<std::string_view, 2> kSpelled[] = {
    {"clicky", "heap to search"}, {"clickies", "heap to search"}, {"waterwheel", "water wheel"},
    {"impaledhuman", "corpse on a pike"}, {"piilar", "pillar"}, {"porticulis", "portcullis"},
    {"magnifiying", "magnifying"}, {"mld", ""}, {"id", ""}, {"villlage", "village"}, {"pikefish", "pike"},
    {"altartree", "altar tree"}, {"helmwheel", "ship wheel"}, {"hawe", "Hawezar"}, {"tega", "Teganze"},
    {"naha", "Nahantu"}, {"frac", "Fractured Peaks"}, {"scos", "Scosglen"}, {"kehj", "Kehjistan"}, {"skov", "Skovos"},
    {"step", "steppe"}, {"barb", "barbarian"}, {"zakarum", "Zakarum"}, {"zak", "Zakarum"}, {"kurast", "Kurast"},
    {"amazon", "Amazon"}, {"akarat", "Akarat"}, {"lilith", "Lilith"}, {"inarius", "Inarius"}, {"baal", "Baal"},
    {"mephisto", "Mephisto"}, {"diablo", "Diablo"}, {"potionvendor", "alchemist"}, {"kitchentool", "kitchen tool"},
    {"kitchenpot", "kitchen pot"}, {"elephantear", "elephant ear"}, {"cageof", "cage of binding"},
    {"plowed", "plowed field"}, {"displaycase", "display case"}, {"monsterwaves", "monster waves"},
    {"barreltop", "barrel top"}, {"pedastal", "pedestal"}, {"lecturn", "lectern"}, {"tourch", "torch"},
    {"cabage", "cabbage"}, {"stalagtite", "stalactite"}, {"palequin", "palanquin"}, {"candlabra", "candelabra"},
    {"leave", "leaves"}, {"treeof", "tree of"}, {"burtn", "burnt"}, {"illar", "pillar"}, {"ingle", "single"},
    {"expillar", "pillar"}, {"mosspiles", "moss piles"}, {"mosspile", "moss pile"}, {"pully", "pulley"},
    {"drobe", "wardrobe"}, {"sarc", "sarcophagus"}, {"donanbook", "book"}, {"donanscroll", "scroll"}, {"mona", ""},
    {"mir", ""}, {"houopt", ""}, {"testa", ""}, {"testb", ""}, {"rtc", ""}, {"seg", "segment"}, {"oct", "octagonal"},
    {"mx", ""}, {"grd", ""}, {"grp", "group"}, {"catpalm", "cat palm"}, {"sew", ""}, {"geo", ""}, {"sml", "small"},
    {"sm", "small"}, {"med", "medium"}, {"md", "medium"}, {"lrg", "large"}, {"lg", "large"}, {"btm", "bottom"},
    {"bot", "bottom"}, {"crn", "corner"}, {"cnr", "corner"}, {"str", "straight"}, {"platfrom", "platform"},
    {"debri", "debris"}, {"ornmament", "ornament"}, {"relqiaries", "reliquaries"}, {"outter", "outer"},
    {"squar", "square"}, {"rel", "relief"}, {"enterance", "entrance"}, {"candleabra", "candelabra"},
    {"caligraphy", "calligraphy"}, {"balluster", "baluster"}, {"bannister", "banister"}, {"furnitures", "furniture"},
    {"cath", "cathedral"}, {"cathedural", "cathedral"}, {"ramshackled", "ramshackle"}, {"diag", "diagonal"},
    {"lng", "long"}, {"sq", "square"}, {"rnd", "round"}, {"stor", ""}, {"brkn", "broken"}, {"deco", "ornament"},
    {"decor", "ornament"}, {"decos", "ornament"}, {"hum", ""}, {"cald", "Caldeum"}, {"kyov", ""}, {"kyo", ""},
};

/// Two words that are one.
constexpr std::array<std::string_view, 2> kJoined[] = {
    {"jarof souls", "jar"}, {"client effect", "client"}, {"water wheel", "waterwheel"}, {"bee hive", "beehive"},
    {"corpse pike", "impaledhuman"}, {"blood stone", "bloodstone"}, {"trash bread", "bread"}, {"rib cage", "ribcage"},
    {"fish pike", "pikefish"}, {"bow sprit", "bowsprit"}, {"altar tree", "altartree"},
    {"herring bone", "herringbone"}, {"ship wheel", "helmwheel"}, {"wagon body", "wagonbody"},
    {"brazier bowl", "brazier"}, {"fire bowl", "firebowl"}, {"reputation board", "noticeboard"},
    {"notice board", "noticeboard"}, {"bounty board", "noticeboard"}, {"quest board", "noticeboard"},
    {"vert anim", "vertanim"}, {"rock blocker", "rockblocker"}, {"potion vendor", "potionvendor"},
    {"chest plate", "chestplate"}, {"grave stone", "gravestone"}, {"grave markers", "gravemarker"},
    {"grave marker", "gravemarker"}, {"book scribe", "bookscribe"}, {"black smith", "blacksmith"},
    {"black smithing", "blacksmithing"}, {"wheel barrow", "wheelbarrow"}, {"candle stick", "candlestick"},
    {"candle stand", "candlestick"}, {"ink well", "inkwell"}, {"elephant ear", "elephantear"},
    {"cat palm", "catpalm"}, {"pot holes", "holes"}, {"brush wood", "brushwood"}, {"low rez", "lowres"},
    {"cageof binding", "cageof"}, {"plowed field", "plowed"}, {"petrified bandit", "petrified"},
    {"chalk drawings", "chalk"}, {"display case", "displaycase"}, {"monster waves", "monsterwaves"},
    {"low res", "lowres"}, {"kitchen tool", "kitchentool"}, {"kitchen tools", "kitchentool"},
    {"kitchen pot", "kitchenpot"}, {"fire wood", "firewood"}, {"drift wood", "driftwood"}, {"mine cart", "minecart"},
    {"proto dun", "keep"}, {"under world", "underworld"}, {"pick axe", "pickaxe"}, {"god rays", "light"},
    {"rope trap", "trap"}, {"work bench", "workbench"}, {"book shelf", "bookshelf"}, {"book case", "bookcase"},
    {"trap door", "trapdoor"}, {"door frame", "doorframe"}, {"window frame", "windowframe"}, {"door way", "doorway"},
    {"stair case", "staircase"}, {"stair way", "stairway"}, {"roof top", "rooftop"}, {"barrel top", "barreltop"},
    {"sand bag", "sandbag"}, {"sand bags", "sandbags"}, {"sand pile", "sandpile"}, {"snow pile", "snowpile"},
    {"mud pile", "mudpile"}, {"dirt pile", "dirtpile"}, {"stone pile", "stonepile"}, {"rock pile", "rockpile"},
    {"war rig", "wagon"}, {"bed roll", "bedroll"}, {"head stone", "headstone"}, {"cook fire", "campfire"},
    {"camp fire", "campfire"}, {"cookfire ashes", "campfire"},
};

/// What holds a thing, and what is held: `shelf vendor herb` and `bag food` are a
/// shelf and a bag, though the word behind is as strong.
constexpr std::string_view kHolds[] = {
    "Trees", "Food", "Shelves and racks", "Cabinets and wardrobes", "Tables and desks", "Baskets, bags and sacks",
    "Crates and boxes", "Barrels", "Buckets and tubs", "Jars, pots and urns", "Carts and wagons",
    "Dishes and cutlery", "Market stalls"};
constexpr std::string_view kHeld[] = {
    "Food", "Flowers and herbs", "Fish and shellfish", "Treasure", "Bottles", "Books", "Scrolls and papers",
    "Mushrooms", "Cloth and leather work", "Fishing"};

/// Pieces of glued words that name no kind and no state.
constexpr std::string_view kPieces = "half round square inner outer hanging top";

template <usize N>
bool IsAny(std::string_view name, const std::string_view (&names)[N]) {
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

/// `pressure_plate` of the tables is two words. The texts last as long as the program.
std::string_view WithBlank(std::string_view word) {
    if (word.find('_') == std::string_view::npos)
        return word;
    static std::deque<std::string> texts;
    std::string& text = texts.emplace_back(word);
    std::replace(text.begin(), text.end(), '_', ' ');
    return text;
}

} // namespace

const Words& Words::Get() {
    static const Words words;
    return words;
}

Words::Words() {
    words_.reserve(4000);
    const auto at = [&](std::string_view word) -> Word& {
        word = WithBlank(word);
        if (const usize blank = word.find(' '); blank != std::string_view::npos)
            words_[word.substr(0, blank)].roles |= Word::kFirstOfTwo;
        return words_[word];
    };
    for (const KindRow& row : kKinds)
        for (const std::string_view each : SplitAt(row.words, " ")) {
            Word& word = at(each);
            word.kind = row.kind;
            word.strength = row.strength;
            word.holds = IsAny(row.kind.sub, kHolds);
            word.held = IsAny(row.kind.sub, kHeld);
        }
    for (const RoleRow& row : kRoles)
        for (const std::string_view each : SplitAt(row.words, " "))
            at(each).roles |= row.role;
    for (const KitRow& row : kPlaces)
        for (const std::string_view each : SplitAt(row.words, " "))
            at(each).place = row.path;
    for (const auto& [word, shown] : kSpelled)
        at(word).shown = shown;
    for (const auto& [two, one] : kJoined)
        at(two).one = one;
    for (const std::string_view each : SplitAt(kPieces, " "))
        at(each).roles |= Word::kPiece;
    for (auto& [text, word] : words_) {
        if (text.find(' ') != std::string_view::npos)
            continue;
        if ((word.kind && text.size() > 2) || (word.Is(Word::kState | Word::kSize) && text.size() > 3))
            word.roles |= Word::kPiece;
        if (word.Is(Word::kPiece))
            longestPiece_ = std::max(longestPiece_, text.size());
    }

    for (const KitRow& row : kKits)
        for (std::string_view each : SplitAt(row.words, " ")) {
            const bool keeps = each.ends_with('+');
            each.remove_suffix(keeps ? 1 : 0);
            kits_[each] = {row.path, keeps};
            if (std::find(kitLengths_.begin(), kitLengths_.end(), each.size()) == kitLengths_.end())
                kitLengths_.push_back(each.size());
        }
    std::sort(kitLengths_.begin(), kitLengths_.end(), std::greater<>());
    blankFronts_ = SplitAt(kBlankFronts, " ");
}

const Word* Words::FindTwo(std::string_view first, std::string_view second) const {
    if (!Is(first, Word::kFirstOfTwo))
        return nullptr;
    std::string two(first);
    two += ' ';
    two += second;
    return Find(two);
}

void Words::Cut(std::string_view run, std::vector<std::string_view>& out) const {
    constexpr usize kShortestRun = 7, kShortestPiece = 3;
    if (run.size() < kShortestRun) {
        out.push_back(run);
        return;
    }
    // For every place in the run the fewest words that reach it, and where the last begins.
    struct Reach {
        usize words = 0, from = 0;
    };
    std::vector<Reach> reach(run.size() + 1);
    for (usize i = 0; i < run.size(); ++i) {
        if (i != 0 && reach[i].words == 0)
            continue;
        const usize last = std::min(run.size(), i + longestPiece_);
        for (usize j = i + kShortestPiece; j <= last; ++j)
            if ((reach[j].words == 0 || reach[j].words > reach[i].words + 1) &&
                Is(run.substr(i, j - i), Word::kPiece))
                reach[j] = {reach[i].words + 1, i};
    }
    const usize count = reach.back().words;
    if (count == 0) {
        out.push_back(run);
        return;
    }
    out.resize(out.size() + count);
    for (usize end = run.size(), i = out.size(); end != 0; end = reach[end].from)
        out[--i] = run.substr(reach[end].from, end - reach[end].from);
}

Words::Kit Words::KitOf(std::string_view name) const {
    // One word before the set may say nothing of a place, `Generic_Cave_Wall`. A
    // second one is dropped too, but no set is looked for behind it.
    constexpr int kFronts = 2;
    const std::string low = Lower(name);
    usize at = 0;
    for (int front = 0; front < kFronts; ++front) {
        const std::string_view rest = name.substr(at), small = std::string_view(low).substr(at);
        for (const usize size : kitLengths_) {
            // The word has to end there, but `CaveWall` ends one too.
            if (size > rest.size() || (size < rest.size() && IsSmall(rest[size]) && !IsDigit(rest[size - 1])))
                continue;
            const auto kit = kits_.find(small.substr(0, size));
            if (kit == kits_.end())
                continue;
            const std::string_view left = rest.substr(kit->second.keeps ? 0 : size);
            return {kit->second.path, left.substr(std::min(left.find_first_not_of("_ "), left.size()))};
        }
        usize end = 0;
        while (end < small.size() && IsSmall(small[end]))
            ++end;
        if (end != 0 && end < small.size() && IsDigit(small[end]))
            ++end;
        if (end == 0 || end == small.size() || (small[end] != '_' && small[end] != ' ') ||
            std::find(blankFronts_.begin(), blankFronts_.end(), small.substr(0, end)) == blankFronts_.end())
            break;
        at += end + 1;
    }
    return {{}, name.substr(at)};
}

} // namespace whiteout::flakes::io::d4::smart::world

#endif // WDX_ENABLE_D4
