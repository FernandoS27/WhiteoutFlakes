#if WDX_ENABLE_D4

#include "io/smart/d4/world_words.h"

#include "io/smart/d4/d4_part.h"

#include <algorithm>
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

} // namespace

const Words& Words::Get() {
    static const Words words;
    return words;
}

Words::Words() {
    for (const KitRow& row : kPlaces)
        for (const std::string_view each : SplitAt(row.words, " "))
            At(each).place = row.path;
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
