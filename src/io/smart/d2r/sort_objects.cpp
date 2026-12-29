#if WDX_ENABLE_D2R

// The objects one can use: a row is a unit file. The folder it is in tells its kind,
// and a list by hand corrects that; the game's table names the most of them.

#include "io/smart/d2r/d2r_part.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <array>
#include <map>

namespace whiteout::flakes::io::d2r::smart {

namespace {

constexpr std::string_view kObjectFolder = "data/hd/objects/";

constexpr std::string_view kGraves = "Bodies and graves", kLights = "Lights and fires", kWorship = "Statues and worship",
                           kContainers = "Containers", kFurniture = "Furniture", kTraps = "Traps and prisons",
                           kGrowths = "Monster growths", kWriting = "Books and writing", kTrades = "Tools and trades",
                           kSwitches = "Switches and portals", kGround = "Rocks and ground", kPlants = "Plants";

/// Where the objects of a folder of the game's go, or some that stand in a wrong one.
struct Kind {
    std::string_view levels[3];
    std::string_view names; ///< With blanks between.
};

constexpr Kind kFolders[] = {
    {{kObjects, "Weapons and armor", "Weapon and armor racks"}, "armor_weapons"},
    {{kObjects, kLights, "Braziers"}, "braziers"},
    {{kObjects, kGraves, "Coffins and sarcophagi"}, "caskets"},
    {{kObjects, kGraves, "Corpses"}, "characters"},
    {{kObjects, kGraves, "Bones and skulls"}, "env_skeletons"},
    {{kObjects, kContainers, "Chests"}, "chests"},
    {{kObjects, kContainers, "Hidden stashes"}, "env_pillars"},
    {{kObjects, kWorship, "Shrines"}, "shrines_healthmana shrines_other"},
    {{kObjects, kWorship, "Banners and flags"}, "standards"},
    {{kObjects, kSwitches, "Portals and waypoints"}, "waypoint_portals"},
    {{kBuildings, "Doors and gates"}, "doors"},
    {{kBuildings, "Wells and fountains"}, "fountains wells"},
    {{kNature, kGround, "Water and lava"}, "env_water"},
    {{kNature, kGround, "Rocks"}, "env_stone"},
};

constexpr Kind kNames[] = {
    {{"Characters", "Act II"}, "bar_patron_drinker bar_patron_gesturer bar_patron_turner"},
    {{"Characters", "Act V"}, "anya_yet_again"},
    {{kObjects, kWorship, "Statues"}, "colossal_statue_1 colossal_statue_2 colossal_statue_3 curly larry moe"},
    {{kObjects, kWorship, "Altars"}, "ancients_altar colossal_altar inside_altar town_act_3_gid_b_inn_altar "
                                     "forest_altar tainted_sun_shrine shrine_altar_"},
    {{kObjects, kWorship, "Obelisks, totems and standing stones"},
     "obelisk_1 obelisk_2 stone_alpha stone_beta stone_delta stone_gamma stone_lambda stone_theta steeg_stone"},
    {{kObjects, kWorship, "Effigies and charms"}, "gid_b_inn_decoy"},
    {{kObjects, kWriting, "Books"}, "arcane_tome lam_esens_tome tower_tome"},
    {{kObjects, kWriting, "Paintings and signs"}, "message_board"},
    {{kObjects, kSwitches, "Switches and levers"},
     "seven_tombs_receptacle beneath_the_city_lever diablo_seal_1 diablo_seal_2 diablo_seal_3 diablo_seal_4 "
     "diablo_seal_5 compelling_orb control_object"},
    {{kObjects, kSwitches, "Portals and waypoints"}, "eh_gate hell_gate duriel_portal dummy_ex_108 final_portal"},
    {{kObjects, kContainers, "Hidden stashes"}, "hidden_stash rock rock_c rock_d log goo_pile"},
    {{kObjects, kContainers, "Chests"}, "guild_vault exploding_chest_100 breakable_door"},
    {{kObjects, kContainers, "Barrels"}, "barrel_2 barrel barrel_3 barrel_exploding"},
    {{kObjects, kContainers, "Crates and boxes"}, "box_1 box_2 crate"},
    {{kObjects, kContainers, "Baskets, bags and sacks"}, "basket_1 basket_2 dungeon_basket"},
    {{kObjects, kContainers, "Jars, pots and urns"},
     "e_jar_1 e_jar_2 e_jar_3 ice_cave_evil_urn ice_cave_jar_1 ice_cave_jar_2 ice_cave_jar_3 ice_cave_jar_4 "
     "ice_cave_jar_5 jug_outdoor_1 jug_outdoor_2 urn_1 urn_2 urn_3 urn_4 urn_5"},
    {{kObjects, kFurniture, "Beds and pillows"}, "bed_1_act_1 bed_2_act_1 harem_bed"},
    {{kObjects, kFurniture, "Shelves and racks"}, "bookshelf_1 bookshelf_2 trophy_case"},
    {{kObjects, kFurniture, "Chairs and benches"}, "bench stool_act_1"},
    {{kObjects, kLights, "Candles"}, "candles_1 candles_2 more_candles chan"},
    {{kObjects, kLights, "Campfires and pyres"},
     "burning_pit ecfra funeral_pyre burning_logs rogue_bonfire e_burning_bodies_1 e_burning_pit"},
    {{kObjects, kTraps, "Traps and spikes"}, "floor_trap floor_trap_desert exploding_cow"},
    {{kObjects, kTraps, "Torture and execution"}, "crucifix_large_1"},
    {{kObjects, kTraps, "Cages"}, "gibbet caged_wussie_1"},
    {{kObjects, kTrades, "Smithing"}, "soul_stone_forge malus"},
    {{kObjects, kTrades, "Lumber and firewood"}, "woodpile_1_act_1 woodpile_2_act_1"},
    {{kObjects, kGraves, "Gravestones"}, "hole_in_ground"},
    {{kObjects, kGrowths, "Webs and cocoons"}, "cocoon_1 cocoon_2 web_tree_1 web_tree_2 web_tree_3 web_tree_4"},
    {{kObjects, kGrowths, "Eggs and nests"}, "sewer_rat_nest sewer_chest"},
    {{kObjects, "Treasure and trinkets", "Rubbish and clutter"}, "yeti_dung"},
    {{kBuildings, "Stairs, ladders and platforms"},
     "beneath_the_city_stairs unfolding_stair_left unfolding_stair_right mephisto_door"},
    {{kBuildings, "Bridges and docks"}, "mephisto_bridge hell_bridge"},
    {{kBuildings, "Pillars and columns"}, "e_pole mister_pole pillar_2 hell_object_2"},
    {{kNature, kPlants, "Trees"}, "inifuss_tree"},
    {{kNature, kPlants, "Dead wood, logs and branches"},
     "big_log_act_3 big_log_act_3_nw big_log_act_3_se water_log_1_act_3 water_log_2_act_3 water_log_3_act_3"},
    {{kNature, kGround, "Water and lava"},
     "river_1 river_2 river_3 river_4 river_5 fissure hell_lava_1 hell_lava_2 hell_lava_3"},
    {{kNature, kGround, "Rocks"},
     "dungeon_rock_pile rock_1_act_3 water_rock_1_act_3 water_rock_2_act_3 water_rock_girl_1_act_3 "
     "water_rock_girl_2_act_3 water_rock_girl_3_act_3"},
};

/// Our names, where the makers' own is a joke or says nothing.
constexpr std::array<std::string_view, 2> kOwnNames[] = {
    {"snow_debris", "Snow debris"},
    {"curly", "Talic, broken statue"},
    {"larry", "Madawc, broken statue"},
    {"moe", "Korlic, broken statue"},
    {"b_b_q", "Bunny on a spit"},
    {"chan", "Chandelier"},
    {"ecfra", "Camp fire"},
    {"eh_gate", "Hell gate"},
    {"e_shit", "Skulls and rocks"},
    {"e_stuff_2", "Skulls and rocks, siege"},
    {"e_flg", "Town flag"},
    {"gid_b_inn_decoy", "Gidbinn"},
    {"town_act_3_gid_b_inn_altar", "Gidbinn Altar"},
    {"caged_wussie_1", "Caged barbarian"},
    {"mister_pole", "Pole, snowy"},
    {"e_pole", "Pole"},
    {"w_um_pus", "Hidden stash"},
    {"steeg_stone", "Steeg Stone"},
    {"jack_in_the_box_1", "Burning soul"},
    {"jack_in_the_box_2", "Burning soul, second"},
    {"damned_v_1", "Trapped soul"},
    {"damned_v_2", "Trapped soul, second"},
    {"anya_yet_again", "Anya, breaking free"},
    {"bank", "Private stash"},
    {"wirt", "Wirt's body"},
    {"chest_bur_i_all", "Burial chest, left"},
    {"chest_burial_r", "Burial chest, right"},
    {"phallic_symbol_100", "Death pole"},
    {"phallic_symbol_101", "Death pole, second"},
    {"yet_another_tomb", "Temple tomb"},
    {"yet_another_dead_body", "Corpse, third"},
    {"dead_person", "Corpse"},
    {"dead_person_again", "Corpse, second"},
    {"dungeon_guy", "Dungeon corpse"},
    {"hell_object_2", "Hell pillar"},
    {"pillar_2", "Hell pillar, second"},
    {"not_kidding_last_portal", "Portal to Harrogath"},
    {"really_the_last_portal", "Portal to Destruction's End"},
    {"dummy_ex_107", "Keeper"},
    {"dummy_ex_109", "Man at the fire"},
    {"dummy_ex_108", "Portal to the Throne of Destruction"},
    {"final_portal", "Portal to the Worldstone Chamber"},
    {"e_swing", "Swinging heads"},
    {"snow_swing_heads", "Swinging heads, snowy"},
    {"rock", "Hiding rock"},
    {"goo_pile", "Goo pile"},
    {"log", "Hollow log"},
};

/// Words of the makers' names, as a title has them.
constexpr std::array<std::string_view, 2> kShown[] = {{"exp", "plains"}, {"baal", "Worldstone Keep"}, {"i", ""},
                                                      {"all", ""},       {"e", ""},                   {"bur", "burial"}};

template <usize N>
Strings LevelsIn(const Kind (&kinds)[N], std::string_view name) {
    Strings out;
    for (const Kind& kind : kinds)
        for (const std::string_view each : SplitAt(kind.names, " "))
            if (each == name && out.empty())
                for (const std::string_view level : kind.levels)
                    if (!level.empty())
                        out.emplace_back(level);
    return out;
}

std::string_view OwnName(std::string_view name) {
    for (const auto& [known, own] : kOwnNames)
        if (known == name)
            return own;
    return {};
}

class Sorter {
public:
    explicit Sorter(const Records& records) : records_(records) {}

    std::vector<Row> Run() {
        const auto [first, last] = records_.In(kObjectFolder);
        for (u32 file = first; file < last; ++file)
            if (const auto path = records_.Folders(file); path.size() > 4 && path.back().ends_with(".model"))
                pieces_[std::string(Without(path[4], "_lod0.model"))].push_back(file);
        ReadTables();
        for (const NamedValues& object : records_.Index("objects"))
            Add(object.name, object.values.front());
        for (const auto& [name, models] : pieces_) {
            Row& row = made_.emplace_back().row;
            row.file = models.front();
            row.levels = {std::string(kHidden), std::string(kNoUnit)};
            row.title = Speak(WordsOf(name));
            for (const u32 model : models)
                row.looks.push_back({model, PartLabel(records_.FileName(model))});
            row.words = {name};
        }
        return Joined();
    }

private:
    struct Made {
        Row row;
        std::string like; ///< The name without side and number; empty for one by itself.
    };

    void ReadTables() {
        const Table& objects = records_.Of("objects");
        for (usize i = 0; i < objects.Count(); ++i)
            objects_.insert_or_assign(Fold(objects.At(i)["Class"]), objects.At(i));
        for (const NamedValues& object : records_.Index("objects"))
            if (const auto it = objects_.find(Fold(object.name)); it != objects_.end())
                ++named_[records_.Name(it->second["Name"])];
        const Table& presets = records_.Of("objpreset");
        for (usize i = 0; i < presets.Count(); ++i) {
            const std::string_view object = presets.At(i)["ObjectClass"], act = presets.At(i)["Act"];
            if (object.empty() || act.size() != 1 || ActName(act[0]).empty())
                continue;
            std::string& acts = acts_[Fold(object)];
            if (acts.find(act[0]) == std::string::npos)
                acts += act;
        }
    }

    std::string TitleOf(const std::string& name, std::string_view given) const {
        if (const std::string_view own = OwnName(name); !own.empty())
            return std::string(own);
        if (const auto it = named_.find(given); !given.empty() && it != named_.end() && it->second == 1)
            return std::string(given);
        static const NamePattern kAct("_act_\\d");
        Strings words = WordsOf(Like(kAct.Replace(name, "")));
        for (std::string& word : words)
            for (const auto& [known, shown] : kShown)
                if (word == known) {
                    word = shown;
                    break;
                }
        std::string title = Speak(words);
        // `Chest large` for what the game calls a Large Chest.
        const usize blank = title.find(' ');
        if (!given.empty() && blank != std::string::npos &&
            Lower(title.substr(0, blank)) == Lower(given.substr(given.rfind(' ') + 1)))
            title.insert(blank, ",");
        return title;
    }

    /// Without the side and the number behind.
    static std::string Like(std::string_view name) {
        static const NamePattern kEnd("(_l|_r|_left|_right)?(_\\d+)?(_l|_r|_left|_right)?$");
        return kEnd.Replace(name, "", 1);
    }

    void Add(const std::string& name, std::string_view folder) {
        std::string path = D2rFolder(folder);
        const std::string kind = path.substr(path.rfind('/') + 1);
        const u32 file = records_.Find(path + '/' + name + ".json");
        if (file == kNoIndex)
            return;
        std::vector<u32> models, effects;
        if (const auto it = pieces_.find(name); it != pieces_.end()) {
            models = std::move(it->second);
            pieces_.erase(it);
        }
        for (const u32 part : records_.PartsOf(file)) {
            if (records_.Path(part).ends_with(".particles"))
                effects.push_back(part);
            else if (records_.Path(part).starts_with(kObjectFolder) &&
                     std::find(models.begin(), models.end(), part) == models.end())
                models.push_back(part);
        }
        const auto known = objects_.find(Fold(name));
        const std::string_view given = known == objects_.end() ? "" : records_.Name(known->second["Name"]);
        std::string acts = acts_.contains(Fold(name)) ? acts_.at(Fold(name)) : std::string();
        std::sort(acts.begin(), acts.end());

        Strings levels = LevelsIn(kNames, name);
        if (levels.empty())
            levels = LevelsIn(kFolders, kind);
        const bool brazier = kind == "braziers";
        if (models.empty()) {
            if (effects.empty())
                levels = {std::string(kHidden), "Objects that show nothing"};
            else
                levels = {std::string(kEffects), std::string(kObjects)};
            if (!effects.empty() && brazier)
                levels.emplace_back("Torches and fires");
        } else if (brazier && name.find("torch") != std::string::npos) {
            levels = {std::string(kObjects), std::string(kLights), "Torches and sconces"};
        } else if (levels.empty()) {
            levels = {std::string(kObjects), "Other objects"};
        }

        Made& made = made_.emplace_back();
        Row& row = made.row;
        row.file = file;
        row.title = Capital(TitleOf(name, given));
        if (OwnName(name).empty())
            made.like = Like(name);
        for (const char act : acts)
            if (acts.size() < 5) // One of every act is of none.
                row.note += (row.note.empty() ? "" : ", ") + std::string(ActName(act));
        for (const u32 model : models)
            row.looks.push_back({model, PartLabel(records_.FileName(model))});
        for (const u32 effect : effects)
            row.looks.push_back({effect, EffectLabel(records_.FileName(effect))});
        row.words = {std::string(given), Replaced(name, "_", " ")};
        if (known != objects_.end()) {
            std::string_view says = known->second["*Description"];
            if (says.empty())
                says = known->second["Description - not loaded"];
            const usize first = says.find_first_not_of('"');
            if (first != std::string_view::npos)
                row.words.emplace_back(says.substr(first, says.find_last_not_of('"') + 1 - first));
        }
        for (const char act : acts)
            row.words.emplace_back(ActName(act));
        row.words.insert(row.words.end(), levels.begin() + 1, levels.end());
        row.levels = std::move(levels);
        row.tag = TagOf(name);
    }

    static std::string D2rFolder(std::string_view folder) {
        std::string out = Lower(Replaced(folder, "\\", "/"));
        out.erase(0, std::min(out.find_first_not_of('/'), out.size()));
        while (out.ends_with('/'))
            out.pop_back();
        return out.starts_with("data/") ? out : std::string(kObjectFolder) + out;
    }

    static std::string TagOf(const std::string& name) {
        static const NamePattern kAct("act_\\d");
        Strings which = Numbers(kAct.Replace(name, ""));
        if (name.ends_with("_l") || name.ends_with("_left"))
            which.insert(which.begin(), "left");
        else if (name.ends_with("_r") || name.ends_with("_right"))
            which.insert(which.begin(), "right");
        const std::string label = Label(which);
        return label.empty() ? "First" : label;
    }

    /// Left and right, the first and the second: one row.
    std::vector<Row> Joined() {
        std::vector<Row> out;
        std::map<std::pair<Strings, std::string>, usize> at;
        std::vector<std::vector<Row::Look>> parts;
        for (Made& made : made_) {
            Row& row = made.row;
            row.area = Row::Area::Objects;
            const auto [it, fresh] =
                made.like.empty() ? std::pair(at.end(), true) : at.try_emplace({row.levels, made.like}, out.size());
            if (fresh) {
                parts.push_back(std::move(row.looks));
                row.looks.clear();
                out.push_back(std::move(row));
                continue;
            }
            Row& first = out[it->second];
            first.looks.push_back({row.file, row.tag});
            std::vector<Row::Look>& all = parts[it->second];
            all.insert(all.end(), std::make_move_iterator(row.looks.begin()), std::make_move_iterator(row.looks.end()));
            for (const std::string& word : row.words)
                AddNew(first.words, word);
        }
        for (usize i = 0; i < out.size(); ++i)
            out[i].looks.insert(out[i].looks.end(), parts[i].begin(), parts[i].end());
        return out;
    }

    const Records& records_;
    std::vector<Made> made_;
    std::map<std::string, std::vector<u32>> pieces_; ///< Models by the object whose folder they are in.
    std::unordered_map<std::string, Table::Row> objects_;
    std::unordered_map<std::string_view, u32> named_; ///< How many have a name.
    std::unordered_map<std::string, std::string> acts_;
};

} // namespace

std::vector<Row> SortObjects(const Records& records) {
    return Sorter(records).Run();
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R
