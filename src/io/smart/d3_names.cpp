#include "io/smart/d3_names.h"

#include "io/smart/smart_diablo.h" // ActorType, IsHiddenName

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <span>

namespace whiteout::flakes::io {

namespace {

// Each table is read from the top, and the first row with a word that fits decides.
// The words of a row are parted by spaces: `goatman` is how a name begins, `*trap`
// is anywhere in it, `=diablo` is all of it.

struct Rule {
    D3Folder folder;
    std::string_view words;
};
struct PlaceRule {
    D3Text name;
    std::string_view words;
};

constexpr D3Folder In(SmartWord top, SmartWord in) {
    return {top, in, {}};
}
constexpr D3Folder Just(SmartWord top) {
    return {top, top, {}};
}
constexpr D3Folder Named(SmartWord top, std::string_view list, std::string_view key) {
    return {top, SmartWord::Other, {list, key}};
}

/// What has a monster's record. Traps and spawners have one too.
constexpr Rule kCreatures[] = {
    {Named(SmartWord::Cosmetics, "ItemTypeNames", "Pets"),
     "*cos_pet *vanitypet fallenhound_skeletal protossprobe taldarimprobe murlocbaby"},
    {In(SmartWord::Classes, SmartWord::RevivedMonsters), "necro_revive"},
    {In(SmartWord::Classes, SmartWord::Summons),
     "necro_golem necro_bone necro_command necro_corpse necro_simul necro_skel bloodgolem zombiedog "
     "gargantuan fetish wd_ witchdoctor_corpse witchdoctor_hex *spiritwalk giant toad companion_ dh_ boar "
     "ferret *lethaldecoy *mystically wizard_hydra twister_ arcaneenchanteddummy ancient_ hauntcreature "
     "monk_wave crusader_male_phalanx deathbro_ treasuregoblin_a_slave spiritnecro"},
    {Just(SmartWord::Classes),
     "barbarian_male barbarian_female crusader_male crusader_female demonhunter_male demonhunter_female "
     "monk_male monk_female witchdoctor_male witchdoctor_female wizard_male wizard_female necro_male "
     "necro_female zuwadza hunter_ dhunter_"},
    {In(SmartWord::Monsters, SmartWord::OtherBeasts), "bloodhawk tentaclelord"},
    {Named(SmartWord::Monsters, "LevelAreaNames", "A1_Random_Level01"),
     "tentaclebear tentaclehorse tentacleflower"},
    {In(SmartWord::Objects, SmartWord::Workshops),
     "blacksmith_anvil blacksmith_forge jeweler_ mystic_enchant mystic_identify crafting_ player_ kanaicube"},
    {In(SmartWord::Objects, SmartWord::Traps),
     "*trap *corruption_mine *ordnance_mine *forge *ballista *catapult *tesla *ordnance *floorpanel *furnace "
     "*hazard *grate *iron_maiden *geyser *ground_attack *turret *batteringram *guard_tower *clawbomb "
     "*corruption_ *deathorb *death_orb *giantdemonheart"},
    {In(SmartWord::Objects, SmartWord::Spawners),
     "*spawner *summoning *hellportal *swr_arch *cath_orb *scarab_spawn *hive_blocker *cave_larva *sewerlid "
     "*zolt_centerpiece"},
    {In(SmartWord::Monsters, SmartWord::Reapers),
     "dark_angel deathmaiden leaperangel sniperangel westmarchbrute westmarchranged westmarchhound_b "
     "westmarchhound_c =westmarchhound wraith ghost_dark westm_soul_summ floaterdemon"},
    {In(SmartWord::Monsters, SmartWord::Bosses),
     "=azmodan belial =butcher =diablo gluttony lordofdespair maghda =malthael malthael_spirit "
     "mistressofpain =skeletonking spider_unique bigred_unique assaultbeast =adria urzael =greed envy "
     "zoltunkulle d1_boss"},
    {In(SmartWord::Monsters, SmartWord::Skeletons), "*skeleton *skeletal gravedigger_warden"},
    {In(SmartWord::Monsters, SmartWord::TreasureGoblins), "treasuregoblin"},
    {In(SmartWord::Monsters, SmartWord::Fallen), "fallen"},
    {In(SmartWord::Monsters, SmartWord::Goatmen), "goatman goatmutant"},
    {In(SmartWord::Monsters, SmartWord::Spiders), "spider"},
    {In(SmartWord::Monsters, SmartWord::Cultists), "triune ad_triune templecultist d1_mage demonicritualist"},
    {In(SmartWord::Monsters, SmartWord::WoodWraiths), "woodwraith wickerman"},
    {In(SmartWord::Monsters, SmartWord::Zombies),
     "zombie_ zombiecrawler *zombie_ *zombiecrawler *zombieskinny unburied fastmummy ghoul grabbinghands"},
    {In(SmartWord::Monsters, SmartWord::Ghosts), "ghost *_ghost cryingghost"},
    {In(SmartWord::Characters, SmartWord::Angels), "angel_common angel_trooper imperius =hope =fate tyrael"},
    {In(SmartWord::Characters, SmartWord::Guards), "bastionskeepguard tristramguard caldeumguard guard_"},
    {In(SmartWord::Monsters, SmartWord::Humans),
     "graverobber cannibal vizjerei templarinq templargrand skular graveguard westmarch_traitor "
     "enchantress_sister *hexmaze_en_sister isendra farmambush oldnecromancer jondar *hermit bog_lastancient"},
    {Just(SmartWord::Characters),
     "ahmed asheara barbarian_kkg blacksmith =cain caravanleader childemperor desoto dixon edric enchantress "
     "generaltorion guilloqueen jeweler jornam leah lorath mayorfenan mystic ad_griswold ad_ogden ad_pepin "
     "priest queenleoric scoundrel sylvie =templar vidar westmarch_king zayl"},
    {In(SmartWord::Characters, SmartWord::Townspeople),
     "npc_human caldeum omninpc westmarch_male westmarch_wealthy westmarchfemale zakarum adventurer "
     "gravedigger child_ nephalemspirit nephalemleader catacomb_neph templarnpc pvp_vendor pvp_dueling"},
    {In(SmartWord::Monsters, SmartWord::Animals), "critter chicken =raven raven_front caout_raven ad_cow =rat"},
    {In(SmartWord::Monsters, SmartWord::OtherUndead), "dunedervish stitch"},
    {In(SmartWord::Objects, SmartWord::Breakables), "breakable_"},
    {In(SmartWord::Objects, SmartWord::OtherObjects),
     "*black_soulstone *smalltorch *angelstatue healthglyph shrine_ *waypoint"},
    {In(SmartWord::Monsters, SmartWord::OtherDemons),
     "angel_corrupt azmodanbodyguard bigred brickhouse coreelitedemon creepmob cryptchild demonfetus "
     "demontrooper demonflyer hoodednightmare malletdemon mastablasta monstrosity morlu sandling scaryeyes "
     "shadowvermin shepherd siege_wall snakeman naga soulripper succubus terrordemon thousandpounder "
     "templemonstrosity *sacrificemonster mermaid"},
};

/// What can be clicked, opened or broken.
constexpr Rule kThings[] = {
    {In(SmartWord::Objects, SmartWord::Workshops),
     "crafting_ blacksmith_l blacksmith_crafting mystic_l mystic_crafting jeweler_l jeweler_crafting"},
    {In(SmartWord::Objects, SmartWord::Corpses),
     "*corpse *skeleton_clicky *banishedskeleton *skeleton_chair beast_e caldeumguard_spear_c *burntbod "
     "body_ gore *prisoner *prisioner *stakea *stakeb *cult_y_guy *altar_guy tristramguards *horse_dead "
     "*horse_corpse *gibs *jail_pris *bodies *mummyrack *corruptedwallangel westm_ex *mummifieddemon *deadb "
     "*bogpeople_dead *skeleton_a_dead bastionskeepguard_"},
    {In(SmartWord::Objects, SmartWord::Traps),
     "*trap *corruption_mine *ordnance_mine *demonmine *forge *ballista *catapult *spike_spawn *tesla "
     "*hazard *ordnance *turret *batteringram *dropping_log *acid_attack *ground_attack *geyser "
     "*hanging_blade *firegrate"},
    {In(SmartWord::Objects, SmartWord::Chests),
     "*chest *hidden_cache *keepsake_box *satchel *sarcophagus *coffin"},
    {In(SmartWord::Objects, SmartWord::Spawners),
     "*spawner *spawn_ *eggsack *zombienest *raven_nest *ravenflyer_nest *cocoon *larva *_hive *ratvolcano "
     "*summoning"},
    {In(SmartWord::Objects, SmartWord::Signs),
     "*_sign *signpost *lore_ *lorebook *book_of_cain *lectern *lecturn *leah_diary *book_chest"},
    {In(SmartWord::Objects, SmartWord::Shrines),
     "*shrine *healthwell *healingwell *health_well *bloodwell *blessing *purification *altar *dervish_"},
    {In(SmartWord::Objects, SmartWord::Portals), "g_portal *portal *dungeon_stone"},
    {In(SmartWord::Objects, SmartWord::Switches), "*lever *switch *pressure_plate *beacon *activator"},
    {In(SmartWord::Objects, SmartWord::Containers),
     "*rack *barrel *urn_ *vase *crate *bookcase *book_shelf *bookshelf *jar_ *container *basket *_pot_ "
     "*cauldron *clicky *sack_ *bucket"},
    {In(SmartWord::Objects, SmartWord::Doors), "*door *gate *barricade *blocker *bridge *elevator"},
};
/// The first of these are so whoever draws them.
constexpr usize kAlwaysWorkshops = 1, kAlwaysCorpses = 2;

/// Where a piece of the world is.
constexpr PlaceRule kPlaces[] = {
    {{"General", "Brawling"}, "pvp_"},
    {{"LevelAreaNames", "A1_trOut_Leoric_Manor_Int"},
     "leoric_estate *leoric_manor *highlands_manor *manorskybox trout_leoric *leor_manor *manorb"},
    {{"LevelAreaNames", "A1_Random_Level01"}, "a1dun_random"},
    {{"LevelAreaNames", "A1_C6_SpiderCave_01_Entrance"}, "*dun_spider *spidercave"},
    {{"LevelAreaNames", "p1_TreasureRealm"}, "tgoblin greed"},
    {{"LevelAreaNames", "X1_Cesspools_01"}, "cesspools"},
    {{"LevelAreaNames", "p4_Forest_Snow_01"}, "forest_snow forest_ancient"},
    {{"LevelAreaNames", "x1_P2_Forest_Coast_Level_01"}, "forest_"},
    {{"LevelAreaNames", "A3_dun_ruins_frost_city_A_01"}, "ruins_"},
    {{"LevelAreaNames", "p6_Church_BC_01"}, "church_"},
    {{"LevelAreaNames", "A2_p6_Moor_01"}, "moor"},
    {{"LevelAreaNames", "X1_Pand_HexMaze"}, "*hexmaze *hexpillar"},
    {{"LevelAreaNames", "x1_Catacombs_Level02"}, "catacomb adria"},
    {{"LevelAreaNames", "X1_Abattoir_01"}, "abattoir"},
    {{"Zones", "A5Westmarch"}, "westm"},
    {{"Zones", "A5PandInt"}, "fortress malthael urzael death_orb"},
    {{"Zones", "A5PandExt"}, "pand heaven mega_orb battlefieldsbridge"},
    {{"Zones", "A5Bog"}, "bog *bogcave"},
    {{"Zones", "A1Highlands"}, "*highlands *goatman *goatmen"},
    {{"LevelAreaNames", "A1_trDun_Cave_Highlands_Random01_VendorRescue"},
     "trdun_cave caves_ cave_ a1dun_cave a1duncave ad_cave"},
    {{"Zones", "A1Halls"}, "a1dun_leor a1dunleor a1dun_jail leor_ *butcher trdun_leor"},
    {{"Zones", "A1Cemetary"}, "trdun_crypt a1dun_crypt crypt_ cemetary *graveyard"},
    {{"Zones", "A1Fields"},
     "*fields *festeringwoods *wilderness *tristramfield *tristamfield *cellar_trout *trout_cellar"},
    {{"Zones", "A1Tristram"}, "*tristram trout_old *townattack *town_attack *wortham *_retro trout_ *_trout"},
    {{"Zones", "A1Cathedral"}, "trdun a1dun_cath cath_ cata_ ad_cath ad_valor cat_"},
    {{"Zones", "A2ZoltunKulle"}, "*zolt uber"},
    {{"LevelAreaNames", "A2_c1Dun_Swr_Caldeum_01"}, "a2dun_swr a2dunswr *_swr"},
    {{"LevelAreaNames", "A2_dun_Aqd_Special_01"}, "a2dun_aqd a2dunaqd *_aqd"},
    {{"LevelAreaNames", "A2_caDun_CultistCave"}, "a2dun_cave a2duncave"},
    {{"Zones", "A2Oasis"}, "*oasis"},
    {{"Zones", "A2Boneyards"}, "*boneyard *caout_bones"},
    {{"Zones", "A2StingingWinds"}, "*stingingwinds desert_ *sandstorm *mining *caout_mine *militarywall *alcarnus"},
    {{"Zones", "A2Caldeum"}, "*cald caout *_caout a2dun a2"},
    {{"LevelAreaNames", "a3dun_IceCaves_Random_01"}, "a3dun_icecave a3dunicecave"},
    {{"Zones", "A3Crater"}, "a3dun_crater a3dun_azmodan *cratervista"},
    {{"Zones", "A3BastionKeep"}, "a3dun_rmpt a3dunrmpt a3dun_hub a3dun_vendor a3dun_wall"},
    {{"Zones", "A3BastionDungeon"}, "a3dun_keep a3dunkeep *a3dunkeep"},
    {{"Zones", "A3Battlefields"}, "a3 battlefield *a3_battle a3dun"},
    {{"LevelAreaNames", "A4_dun_Hell_Portal_01"}, "a4dun_hellportal"},
    {{"LevelAreaNames", "a4dun_Diablo_ShadowRealm_01"}, "a4dun_diablo a4dunspire_diablo diablo_arena"},
    {{"Zones", "A4Spire"}, "a4dun_spire a4dunspire spire a4dun_sigil *libraryoffate"},
    {{"Zones", "A4Gardens"}, "a4 gardensofhope 1000monster"},
};

/// Whose skill an effect is.
constexpr PlaceRule kSkills[] = {
    {{"Bnet_Classes", "Necromancer"}, "necro nm_ bloodcultist_no"},
    {{"Bnet_Classes", "Barbarian"},
     "barb ignorepain cleave_ whirlwind seismicslam overpower ancientspear hota_ battlerage waveforce_ leap_ "
     "warcry"},
    {{"Bnet_Classes", "Crusader"}, "crusader crushield circleofdeath cru_"},
    {{"Bnet_Classes", "DemonHunter"},
     "dh_ dhunter demonhunter shadowpower fanofknives spiketrap hunter_ archerline"},
    {{"Bnet_Classes", "Monk"}, "monk waveoflight sweepingwind dashingstrike emitter_monk mystically novafan"},
    {{"Bnet_Classes", "WitchDoctor"},
     "wd_ witchdoctor zombiebear zombiedog fetish gargantuan piranha hex_ spiritwalk horrify corpsespider "
     "locust firebats *piranha"},
    {{"Bnet_Classes", "Wizard"},
     "wizard arcaneorb arcane_orb disintegrate slowtime spectralshield hydra iceray fireball_ *wizard_ "
     "magicmissile electrocute blizzard_ rayoffrost arcanetorrent frostbolt archon twister energyarmor "
     "meteorstorm g_frostnova"},
    {{"General", "Hireling"}, "enchantress scoundrel templar"},
};

/// What an editor's marks and stand-ins draw.
constexpr std::string_view kMarks =
    "mrhardpoint hardpoint_ markerlocation symbol_ start_location exit_location axe_bad cube tod_bad "
    "jill_test pvp_melee pvp_ranged scrollscript corpsebomberdummy lanzuul_egg proximitytrigger "
    "designersphere interact_arrow camera conductormarker pink_marker spawnerdoughnut destroyselfwhen "
    "sound_object pcylinder checkpoint townportal_never bad_data default_char capsule flatworld";

constexpr std::string_view kEmitters = "emitter particle_emitter";

/// Effects of the screens and the menus.
constexpr std::string_view kInterface =
    "battlenet achievement bottombar levelup ui_ healthballplane manaballplane minimap tiered_ "
    "rifts_progress challenge_rifts openworld_lootrunobelisk_b_ui jobsdone waypoint_ console_ player_banner "
    "blizzcon 3_ skillswitch challengerift";

/// Beside the monsters' own names.
constexpr std::string_view kMonsterEffects =
    "bloodscratch gib monsteraffix lacuni crab sasquatch yeti wolf werewolf ratking portalguardian unique "
    "rockworm sand nightscream bogfam bogbl tentacle azmodan diablo butcher malthael greed skeleton goat "
    "demon grunt electric armorsc rat beast swarm quill corpulent angelcorrupt crowhound seamonster "
    "ice_porcupine darkangel molemutant chronodemon lieutenant grenadier bonearcher boss_ assault d1_ "
    "champion stitch wardenmissile g_monster cesspool_slime reflectsdamage event_stomach bloodcultist "
    "batswarm mysterioushermit";

bool Fits(std::string_view name, std::string_view word) {
    if (word.front() == '*')
        return name.find(word.substr(1)) != std::string_view::npos;
    if (word.front() == '=')
        return name == word.substr(1);
    return name.starts_with(word);
}

template <typename Pred>
bool AnyWord(std::string_view words, Pred&& pred) {
    for (usize at = 0; at < words.size();) {
        const usize end = std::min(words.find(' ', at), words.size());
        if (pred(words.substr(at, end - at)))
            return true;
        at = end + 1;
    }
    return false;
}

bool AnyFits(std::string_view name, std::string_view words) {
    return AnyWord(words, [&](std::string_view word) { return Fits(name, word); });
}

template <typename Row>
const Row* Find(std::span<const Row> rows, std::string_view name) {
    const auto at = std::find_if(rows.begin(), rows.end(), [&](const Row& row) { return AnyFits(name, row.words); });
    return at == rows.end() ? nullptr : &*at;
}

/// Pieces of a map are called by the sides they are open on, or their square:
/// `trDun_Cath_NSEW_02`, `caOut_StingingWinds_E02_S09`, `PvP_Map2_x04_y03`.
bool NamedAsPiece(std::string_view name) {
    const auto digits = [](std::string_view s) {
        return s.size() == 2 && std::isdigit(static_cast<unsigned char>(s[0])) &&
               std::isdigit(static_cast<unsigned char>(s[1]));
    };
    bool column = false;
    for (usize at = name.find('_'); at != std::string_view::npos;) {
        const usize end = name.find('_', at + 1);
        const std::string_view word = name.substr(at + 1, end == std::string_view::npos ? end : end - at - 1);
        if (word.empty()) {
            at = end;
            continue;
        }
        const usize sides = std::min(word.find_first_not_of("NSEW"), word.size());
        if ((sides == word.size() && sides <= 4 && end != std::string_view::npos) ||
            (sides == 1 && digits(word.substr(1, 2))) ||
            (column && word[0] == 'y' && digits(word.substr(1, 2))))
            return true;
        column = word[0] == 'x' && digits(word.substr(1));
        at = end;
    }
    return false;
}

std::optional<D3Folder> CosmeticFolder(std::string_view bare) {
    const bool wings = bare.find("_wings") != std::string_view::npos &&
                       (bare.find("cos_") != std::string_view::npos || AnyFits(bare, "hero_ lilith"));
    if (wings || AnyFits(bare, "*angelwings *bugwings"))
        return Named(SmartWord::Cosmetics, "ItemTypeNames", "Wings");
    if (AnyFits(bare, "*pennant =wodflag"))
        return Named(SmartWord::Cosmetics, "ItemTypeNames", "Pennants");
    if (AnyFits(bare, "*cos_pet"))
        return Named(SmartWord::Cosmetics, "ItemTypeNames", "Pets");
    return std::nullopt;
}

bool IsMonsterEffect(std::string_view bare) {
    if (AnyFits(bare, kMonsterEffects))
        return true;
    // Only how a name begins: much in a cathedral is the Skeleton King's.
    return std::any_of(std::begin(kCreatures), std::end(kCreatures), [&](const Rule& rule) {
        return (rule.folder.top == SmartWord::Monsters || rule.folder.top == SmartWord::Characters) &&
               AnyWord(rule.words, [&](std::string_view word) { return word.front() != '*' && Fits(bare, word); });
    });
}

/// None where the name does not say whose it is.
std::optional<D3Folder> EffectFolder(std::string_view bare) {
    if (const auto cosmetic = CosmeticFolder(bare))
        return cosmetic;
    if (AnyFits(bare, kInterface))
        return In(SmartWord::SkillsAndEffects, SmartWord::Interface);
    if (const Rule* rule = Find(std::span(kThings).first(kAlwaysWorkshops), bare))
        return rule->folder;
    if (const PlaceRule* skill = Find<PlaceRule>(kSkills, bare))
        return D3Folder{SmartWord::SkillsAndEffects, SmartWord::Other, skill->name};
    if (IsMonsterEffect(bare))
        return In(SmartWord::SkillsAndEffects, SmartWord::Monsters);
    if (const PlaceRule* place = Find<PlaceRule>(kPlaces, bare))
        return D3Folder{SmartWord::Scenery, SmartWord::Other, place->name};
    return std::nullopt;
}

D3Folder CreatureFolder(std::string_view bare, const D3Use& use, bool critter) {
    if (const Rule* rule = Find<Rule>(kCreatures, bare))
        return rule->folder;
    if (critter)
        return In(SmartWord::Monsters, SmartWord::Animals);
    switch (use.monster) {
    case 0:
        return In(SmartWord::Monsters, SmartWord::OtherUndead);
    case 1:
        return In(SmartWord::Monsters, SmartWord::OtherDemons);
    case 2:
    case 10: // Of Pandemonium
    case 12: // Blood golem
        return In(SmartWord::Monsters, SmartWord::OtherBeasts);
    case 3:
        return In(SmartWord::Monsters, SmartWord::Humans);
    default:
        return In(SmartWord::Monsters, SmartWord::OtherMonsters);
    }
}

/// An object whose name says nothing, by the kind its actors have. Doors and chests
/// are not among them: the game has altars and corpses there too.
SmartWord ObjectWord(i32 kind) {
    switch (kind) {
    case 56: // Breakable Door
    case 59: // Gate
        return SmartWord::Doors;
    case 23: // Breakable Chest: barrels and urns
        return SmartWord::Containers;
    case 48: // Destroyable Object
    case 60: // Destroy Self When Near: urns and webs
    case 63: // Reforming Destroyable
        return SmartWord::Breakables;
    case 44:
    case 57: // Switch
    case 58: // Pressure Plate
    case 78: // LootRun Switch
    case 80: // MultiClick
    case 81: // Weekly Challenge Switch
        return SmartWord::Switches;
    case 2:  // Portal
    case 11: // Town Portal
    case 12: // HearthPortal
    case 33: // Page Of Fate Portal
    case 47: // Secret Portal
    case 62: // Act Transition Object
    case 66: // Boss Portal
    case 69: // Return Point Portal
    case 70: // Dungeon Portal
    case 75: // Return Portal
        return SmartWord::Portals;
    case 9:  // HealingWell
    case 10: // PowerUp
    case 22:
    case 79: // PoolOfReflection
        return SmartWord::Shrines;
    case 8:  // Sign
    case 65: // Lore Chest
    case 71: // Identify All: the book of Cain
        return SmartWord::Signs;
    case 28: // Spawner
        return SmartWord::Spawners;
    default:
        return SmartWord::OtherObjects;
    }
}

} // namespace

std::string D3BareName(std::string_view name) {
    std::string out = LowerText(name);
    static constexpr std::array<std::string_view, 9> kPacks = {"ls_",         "ls2_",           "cg_",   "px_", "x1_",
                                                               "lost_souls_", "bounty_grounds_", "temp_", "lr_"};
    out.erase(0, std::min(out.find_first_not_of('_'), out.size()));
    for (bool cut = true; cut;) {
        cut = false;
        usize size = 0;
        const auto pack =
            std::find_if(kPacks.begin(), kPacks.end(), [&](std::string_view p) { return out.starts_with(p); });
        if (pack != kPacks.end()) {
            size = pack->size();
        } else if (out.starts_with("x1")) { // `x1hexmaze`
            size = 2;
        } else if (out.starts_with('p')) { // `p43_`
            const usize end = out.find_first_not_of("0123456789", 1);
            size = end != std::string::npos && end > 1 && out[end] == '_' ? end + 1 : 0;
        }
        if (size != 0 && size < out.size()) {
            out.erase(0, size);
            cut = true;
        }
    }
    return out;
}

bool IsD3Mark(std::string_view bare) {
    return bare.empty() || AnyFits(bare, kMarks);
}

bool IsD3Emitter(std::string_view bare) {
    return AnyFits(bare, kEmitters);
}

D3Folder D3FolderOf(std::string_view name, const D3Use& use) {
    const std::string bare = D3BareName(name);
    const auto has = [&](std::initializer_list<ActorType> types) {
        return std::any_of(types.begin(), types.end(),
                           [&](ActorType type) { return (use.types >> static_cast<u32>(type) & 1) != 0; });
    };
    if (IsHiddenName(name) || use.types == 1u << static_cast<u32>(ActorType::AxeSymbol))
        return Just(SmartWord::Placeholders);
    if (has({ActorType::Player}))
        return Just(SmartWord::Classes);
    // One of the brains is a monster's arm, the others the heroes of the login screen.
    if (has({ActorType::Monster, ActorType::Critter, ActorType::CustomBrain}))
        return CreatureFolder(bare, use, has({ActorType::Critter}));
    if (has({ActorType::Gizmo})) {
        const Rule* rule = Find<Rule>(kThings, bare);
        return rule ? rule->folder : In(SmartWord::Objects, ObjectWord(use.object));
    }
    if (has({ActorType::ServerProp, ActorType::Environment})) {
        // What a skill leaves behind is the skill's.
        const Rule* rule = Find(std::span(kThings).first(kAlwaysCorpses), bare);
        if (rule && !Find<PlaceRule>(kSkills, bare))
            return rule->folder;
        if (const PlaceRule* place = Find<PlaceRule>(kPlaces, bare))
            return {SmartWord::Scenery, SmartWord::Other, place->name};
        return EffectFolder(bare).value_or(In(SmartWord::Scenery, SmartWord::Props));
    }
    if (use.types != 0)
        return EffectFolder(bare).value_or(In(SmartWord::SkillsAndEffects, SmartWord::Other));
    if (use.scene || NamedAsPiece(name)) {
        const PlaceRule* place = Find<PlaceRule>(kPlaces, bare);
        return place ? D3Folder{SmartWord::MapPieces, SmartWord::Other, place->name} : Just(SmartWord::MapPieces);
    }
    if (const Rule* rule = Find<Rule>(kCreatures, bare))
        return rule->folder;
    return EffectFolder(bare).value_or(Just(SmartWord::Unplaced));
}

std::string D3WholeItem(std::string_view name) {
    static constexpr std::array<std::string_view, 25> kParts = {
        "barbm", "barbf", "cdrm", "cdrf",   "dhm", "dhf", "monkm", "monkf", "nmm",  "nmf",  "wdm", "wdf", "wizm",
        "wizf",  "barb",  "cdr",  "dh",     "monk", "wd", "wiz",   "m",     "f",    "flippy", "l", "r"};
    std::string out;
    for (std::string_view rest = name; !rest.empty();) {
        const usize cut = rest.find('_');
        std::string_view word = rest.substr(0, cut);
        rest = cut == std::string_view::npos ? std::string_view() : rest.substr(cut + 1);
        const std::string lower = LowerText(word);
        if (std::find(kParts.begin(), kParts.end(), lower) != kParts.end())
            continue;
        if (lower == "shoulderpad" || lower == "shl")
            word = "shoulderPads";
        if (!out.empty())
            out += '_';
        out += word;
    }
    return out;
}

std::string D3ItemFamily(std::string_view whole) {
    const std::string bare = D3BareName(whole);
    usize end = std::string::npos;
    for (const std::string_view after : {"_norm", "_nightmare", "_hell", "_season", "_promo", "_model", "_startscreen",
                                         "_shadowclone"})
        end = std::min(end, bare.find(after));
    return end == std::string::npos ? std::string() : bare.substr(0, end);
}

} // namespace whiteout::flakes::io
